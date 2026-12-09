// Zero-dependency strict JUnit XML parser for bun test, pytest, cargo-nextest, etc.
#pragma once

#include <algorithm>
#include <cctype>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "parsers/types.hpp"

namespace junit_detail {

inline string decode_entities(std::string_view sv) {
    string out;
    out.reserve(sv.size());
    for (size_t i = 0; i < sv.size(); ++i) {
        if (sv[i] != '&') {
            out.push_back(sv[i]);
            continue;
        }
        const size_t semi = sv.find(';', i + 1);
        if (semi == std::string_view::npos || semi - i > 12) {
            out.push_back(sv[i]);
            continue;
        }
        const auto ent = sv.substr(i + 1, semi - i - 1);
        if (ent == "amp") {
            out.push_back('&');
        } else if (ent == "lt") {
            out.push_back('<');
        } else if (ent == "gt") {
            out.push_back('>');
        } else if (ent == "quot") {
            out.push_back('"');
        } else if (ent == "apos") {
            out.push_back('\'');
        } else if (!ent.empty() && ent[0] == '#') {
            unsigned long code = 0;
            bool ok = true;
            if (ent.size() > 1 && (ent[1] == 'x' || ent[1] == 'X')) {
                for (size_t k = 2; k < ent.size(); ++k) {
                    if (std::isxdigit(static_cast<unsigned char>(ent[k])) == 0) { ok = false; break; }
                }
                if (ok && ent.size() > 2) code = std::strtoul(string(ent.substr(2)).c_str(), nullptr, 16);
                else ok = false;
            } else {
                for (size_t k = 1; k < ent.size(); ++k) {
                    if (std::isdigit(static_cast<unsigned char>(ent[k])) == 0) { ok = false; break; }
                }
                if (ok && ent.size() > 1) code = std::strtoul(string(ent.substr(1)).c_str(), nullptr, 10);
                else ok = false;
            }
            if (ok && code > 0 && code < 128) out.push_back(static_cast<char>(code));
            else out.append(sv.substr(i, semi - i + 1));
        } else {
            out.append(sv.substr(i, semi - i + 1));
        }
        i = semi;
    }
    return out;
}

inline bool is_generic_suite_name(std::string_view name) {
    return name.empty() || name == "pytest" || name == "testsuites" || name == "root" ||
           name == "all" || name == "tests" || name == "default";
}

inline string suite_from_classname(std::string_view classname) {
    string s = trim_ws(classname);
    if (s.empty()) return {};
    // For dotted python classnames like tests.test_math.TestMath, keep module prefix tests.test_math
    if (!s.contains('/') && s.contains('.')) {
        const size_t first = s.find('.');
        const size_t second = s.find('.', first + 1);
        if (second != string::npos) return s.substr(0, second);
    }
    return s;
}

struct XmlNode {
    string tag;
    std::map<string, string> attrs;
    string text;
    std::vector<size_t> children;
};

struct XmlCursor {
    std::string_view src;
    size_t pos = 0;

    void skip_ws() {
        while (pos < src.size() && std::isspace(static_cast<unsigned char>(src[pos])) != 0) ++pos;
    }

    bool skip_trivia() {
        while (pos < src.size()) {
            skip_ws();
            if (src.substr(pos).starts_with("<?")) {
                const size_t end = src.find("?>", pos + 2);
                if (end == std::string_view::npos) throw UsageError("MC403", "unterminated XML processing instruction");
                pos = end + 2;
            } else if (src.substr(pos).starts_with("<!--")) {
                const size_t end = src.find("-->", pos + 4);
                if (end == std::string_view::npos) throw UsageError("MC403", "unterminated XML comment");
                pos = end + 3;
            } else if (src.substr(pos).starts_with("<!DOCTYPE")) {
                const size_t end = src.find('>', pos + 9);
                if (end == std::string_view::npos) throw UsageError("MC403", "unterminated XML DOCTYPE");
                pos = end + 1;
            } else {
                break;
            }
        }
        return pos < src.size();
    }

    string parse_name() {
        const size_t start = pos;
        while (pos < src.size()) {
            const char ch = src[pos];
            if (std::isalnum(static_cast<unsigned char>(ch)) != 0 || ch == '_' || ch == '-' || ch == ':' || ch == '.') {
                ++pos;
            } else {
                break;
            }
        }
        if (pos == start) throw UsageError("MC403", "expected XML identifier");
        return string(src.substr(start, pos - start));
    }

    std::vector<XmlNode> parse_arena() {
        std::vector<XmlNode> arena;
        std::vector<size_t> stack;
        auto parse_open_tag = [&] -> std::pair<XmlNode, bool> {
            if (!skip_trivia() || src[pos] != '<') throw UsageError("MC403", "expected '<' in JUnit XML");
            ++pos;
            XmlNode node;
            node.tag = parse_name();
            while (true) {
                skip_ws();
                if (pos >= src.size()) throw UsageError("MC403", "unterminated XML start tag: " + node.tag);
                if (src.substr(pos).starts_with("/>")) {
                    pos += 2;
                    return {std::move(node), true};
                }
                if (src[pos] == '>') {
                    ++pos;
                    return {std::move(node), false};
                }
                const string key = parse_name();
                skip_ws();
                if (pos >= src.size() || src[pos] != '=') throw UsageError("MC403", "expected '=' after XML attribute");
                ++pos;
                skip_ws();
                if (pos >= src.size() || (src[pos] != '"' && src[pos] != '\''))
                    throw UsageError("MC403", "expected quoted XML attribute value");
                const char quote = src[pos++];
                const size_t val_start = pos;
                while (pos < src.size() && src[pos] != quote) ++pos;
                if (pos >= src.size()) throw UsageError("MC403", "unterminated XML attribute value");
                node.attrs[key] = decode_entities(src.substr(val_start, pos - val_start));
                ++pos;
            }
        };

        auto [first, first_closed] = parse_open_tag();
        arena.push_back(std::move(first));
        if (first_closed) return arena;
        stack.push_back(0);

        while (!stack.empty()) {
            const size_t cur_idx = stack.back();
            if (pos >= src.size()) throw UsageError("MC403", "unclosed XML element: " + arena[cur_idx].tag);
            if (src.substr(pos).starts_with("<![CDATA[")) {
                const size_t end = src.find("]]>", pos + 9);
                if (end == std::string_view::npos) throw UsageError("MC403", "unterminated XML CDATA");
                arena[cur_idx].text.append(src.substr(pos + 9, end - (pos + 9)));
                pos = end + 3;
            } else if (src.substr(pos).starts_with("<!--")) {
                const size_t end = src.find("-->", pos + 4);
                if (end == std::string_view::npos) throw UsageError("MC403", "unterminated XML comment");
                pos = end + 3;
            } else if (src.substr(pos).starts_with("</")) {
                pos += 2;
                const string close_tag = parse_name();
                skip_ws();
                if (pos >= src.size() || src[pos] != '>' || close_tag != arena[cur_idx].tag)
                    throw UsageError("MC403", "mismatched XML closing tag: " + close_tag);
                ++pos;
                stack.pop_back();
                if (stack.empty()) return arena;
            } else if (src[pos] == '<') {
                auto [child, closed] = parse_open_tag();
                const size_t child_idx = arena.size();
                arena.push_back(std::move(child));
                arena[cur_idx].children.push_back(child_idx);
                if (!closed) stack.push_back(child_idx);
            } else {
                const size_t text_start = pos;
                while (pos < src.size() && src[pos] != '<') ++pos;
                arena[cur_idx].text.append(decode_entities(src.substr(text_start, pos - text_start)));
            }
        }
        throw UsageError("MC403", "unclosed XML element");
    }
};

inline void collect_cases(const std::vector<XmlNode>& arena, std::vector<ObservedCase>& out,
                          std::set<string>& used_ids) {
    struct Entry {
        size_t idx;
        string top_suite;
    };
    std::vector<Entry> work;
    work.push_back({0, ""});

    while (!work.empty()) {
        Entry cur = std::move(work.back());
        work.pop_back();
        const XmlNode& node = arena[cur.idx];
        const string& top_suite = cur.top_suite;

        if (node.tag == "testsuite") {
            string next_suite = top_suite;
            if (next_suite.empty()) {
                auto it_file = node.attrs.find("file");
                auto it_name = node.attrs.find("name");
                if (it_file != node.attrs.end() && !trim_ws(it_file->second).empty()) {
                    next_suite = trim_ws(it_file->second);
                } else if (it_name != node.attrs.end() && !is_generic_suite_name(trim_ws(it_name->second))) {
                    next_suite = trim_ws(it_name->second);
                }
            }
            for (const size_t child_idx : std::views::reverse(node.children)) {
                work.push_back({child_idx, next_suite});
            }
            continue;
        }
        if (node.tag == "testcase") {
            const string tc_name = trim_ws(node.attrs.contains("name") ? node.attrs.at("name") : string{});
            const string tc_class = trim_ws(node.attrs.contains("classname") ? node.attrs.at("classname") : string{});
            const string tc_file = trim_ws(node.attrs.contains("file") ? node.attrs.at("file") : string{});
            string suite = top_suite;
            if (suite.empty()) {
                if (!tc_file.empty()) suite = tc_file;
                else if (!tc_class.empty()) suite = suite_from_classname(tc_class);
                else suite = "default";
            }
            string case_id = tc_name.empty() ? tc_class : cat_str(suite, "::", tc_name);
            if (case_id.empty()) case_id = "unnamed";
            if (used_ids.contains(case_id)) {
                const string qualified = cat_str(suite, "::", tc_class, "::", tc_name);
                if (!tc_class.empty() && !used_ids.contains(qualified)) {
                    case_id = qualified;
                } else {
                    size_t suffix = 2;
                    while (used_ids.contains(cat_str(case_id, "#", std::to_string(suffix)))) ++suffix;
                    case_id = cat_str(case_id, "#", std::to_string(suffix));
                }
            }
            used_ids.insert(case_id);

            string status = "passed";
            string message;
            std::vector<string> spec_ids = extract_inline_spec_ids(tc_name);

            for (const size_t child_idx : node.children) {
                const XmlNode& child = arena[child_idx];
                if (child.tag == "failure" || child.tag == "error") {
                    status = "failed";
                    string msg = child.attrs.contains("message") ? trim_ws(child.attrs.at("message")) : string{};
                    string body = trim_ws(child.text);
                    if (!msg.empty()) {
                        message = msg;
                    } else if (!body.empty()) {
                        const size_t nl = body.find('\n');
                        message = nl == string::npos ? body.substr(0, 200) : body.substr(0, std::min<size_t>(nl, 200));
                    }
                } else if (child.tag == "skipped") {
                    if (status != "failed") status = "skipped";
                    if (message.empty() && child.attrs.contains("message"))
                        message = trim_ws(child.attrs.at("message"));
                } else if (child.tag == "properties") {
                    for (const size_t prop_idx : child.children) {
                        const XmlNode& prop = arena[prop_idx];
                        if (prop.tag == "property" && prop.attrs.contains("name") &&
                            prop.attrs.at("name") == "spec_id" && prop.attrs.contains("value")) {
                            const string val = trim_ws(prop.attrs.at("value"));
                            if (!val.empty() && std::ranges::find(spec_ids, val) == spec_ids.end()) {
                                spec_ids.push_back(val);
                            }
                        }
                    }
                }
            }
            out.push_back({case_id, suite, status, message, std::move(spec_ids)});
            continue;
        }
        for (const size_t child_idx : std::views::reverse(node.children)) {
            work.push_back({child_idx, top_suite});
        }
    }
}

}  // namespace junit_detail

inline ObservedReport parse_junit_xml(std::string_view xml, const string& scope) {
    junit_detail::XmlCursor cursor{xml, 0};
    if (!cursor.skip_trivia()) throw UsageError("MC403", "empty JUnit XML report");
    const std::vector<junit_detail::XmlNode> arena = cursor.parse_arena();
    const junit_detail::XmlNode& root = arena.front();
    if (root.tag != "testsuites" && root.tag != "testsuite") {
        throw UsageError("MC403", "unexpected JUnit XML root element: " + root.tag);
    }
    ObservedReport rep;
    rep.scope = scope;
    rep.coverage = "complete";
    std::set<string> used_ids;
    junit_detail::collect_cases(arena, rep.cases, used_ids);
    return rep;
}
