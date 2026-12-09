// Common data types for built-in test output parsing and requirement ID normalization.
#pragma once

#include <cctype>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "core/io.hpp"

struct ObservedCase {
    string id;
    string suite;
    string status;  // passed | failed | skipped
    string message;
    std::vector<string> spec_ids;
};

struct ObservedReport {
    string scope;
    string coverage = "complete";  // complete | partial
    std::vector<ObservedCase> cases;
};

inline string strip_known_test_affixes(string s) {
    // Strip trailing file path extensions and common test suffixes.
    for (const string_view ext : {".test.ts", ".spec.ts", ".test.tsx", ".spec.tsx", ".test.js", ".spec.js",
                                  ".test.mjs", ".test.py", "_test.go", "_test.rs", ".ts", ".tsx", ".js", ".py", ".rs"}) {
        if (s.size() > ext.size() && s.ends_with(ext)) {
            s.erase(s.size() - ext.size());
            break;
        }
    }
    if (s.starts_with("test_") && s.size() > 5) s.erase(0, 5);
    if (s.ends_with("_test") && s.size() > 5) s.erase(s.size() - 5);
    return s;
}

inline string sanitize_req_id(std::string_view raw_suite) {
    string s = trim_ws(raw_suite);
    if (s.empty()) return "CORE";
    // Take filename or meaningful tail for filesystem paths.
    if (s.contains('/')) {
        const size_t slash = s.rfind('/');
        const string tail = s.substr(slash + 1);
        if (!tail.empty()) s = tail;
    }
    s = strip_known_test_affixes(s);
    if (s.starts_with("tests.")) s.erase(0, 6);
    if (s.starts_with("test.")) s.erase(0, 5);

    string out;
    bool prev_dash = false;
    for (unsigned char ch : s) {
        if (std::isalnum(ch) != 0) {
            out.push_back(static_cast<char>(std::toupper(ch)));
            prev_dash = false;
        } else if (!prev_dash && !out.empty()) {
            out.push_back('-');
            prev_dash = true;
        }
    }
    while (!out.empty() && out.back() == '-') out.pop_back();
    if (out.empty()) return "CORE";
    return out;
}

inline std::vector<string> extract_inline_spec_ids(std::string_view text) {
    static constexpr std::string_view kPrefix = "[REQ:";
    std::vector<string> ids;
    std::set<string> seen;
    size_t pos = 0;
    while (pos < text.size()) {
        const size_t open = text.find(kPrefix, pos);
        if (open == std::string_view::npos) break;
        const size_t body_start = open + kPrefix.size();
        const size_t close = text.find(']', body_start);
        if (close == std::string_view::npos) break;

        const std::string_view payload = text.substr(body_start, close - body_start);
        const size_t nested = payload.find('[');
        if (nested != std::string_view::npos) {
            pos = body_start + nested;
            continue;
        }

        if (!payload.empty()) {
            std::vector<string> parsed;
            bool all_valid = true;
            size_t tok_start = 0;
            while (tok_start <= payload.size()) {
                const size_t comma = payload.find(',', tok_start);
                const size_t tok_end = (comma == std::string_view::npos) ? payload.size() : comma;
                const std::string_view token = payload.substr(tok_start, tok_end - tok_start);
                if (!is_valid_identifier(token)) {
                    all_valid = false;
                    break;
                }
                parsed.emplace_back(token);
                if (comma == std::string_view::npos) break;
                tok_start = comma + 1;
            }
            if (all_valid) {
                for (auto& id : parsed) {
                    if (seen.insert(id).second) ids.push_back(std::move(id));
                }
            }
        }
        pos = close + 1;
    }
    return ids;
}

inline Json observed_report_to_json(const ObservedReport& rep) {
    Json cases = Json::array();
    for (const auto& c : rep.cases) {
        Json item = {{"id", c.id}, {"suite", c.suite}, {"status", c.status}};
        if (!c.message.empty()) item["message"] = c.message;
        if (!c.spec_ids.empty()) item["spec_ids"] = c.spec_ids;
        cases.push_back(std::move(item));
    }
    return {{"scope", rep.scope}, {"coverage", rep.coverage}, {"cases", std::move(cases)}};
}
