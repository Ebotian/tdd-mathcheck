// Zero-dependency TAP 13/14 parser with # Subtest: top-level suite tracking.
#pragma once

#include <cctype>
#include <set>
#include <sstream>
#include <string>
#include <string_view>

#include "parsers/types.hpp"

inline ObservedReport parse_tap(std::string_view text, const string& scope) {
    ObservedReport rep;
    rep.scope = scope;
    rep.coverage = "complete";

    std::istringstream in{string(text)};
    string current_suite = "default";
    std::set<string> used_ids;
    bool saw_tap_line = false;
    bool in_yaml = false;

    for (string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;

        // Track top-level subtest headers before indented lines.
        if (line.starts_with("# Subtest:")) {
            const string sub = trim_ws(line.substr(10));
            if (!sub.empty()) current_suite = sub;
            saw_tap_line = true;
            in_yaml = false;
            continue;
        }
        if (line.starts_with("TAP version ")) {
            saw_tap_line = true;
            continue;
        }
        // Skip indented subtest bodies and YAML diagnostic blocks for top-level suite clarity.
        if (line.front() == ' ' || line.front() == '\t') {
            if (in_yaml) {
                if (trim_ws(line) == "...") {
                    in_yaml = false;
                } else if (!rep.cases.empty() && rep.cases.back().status == "failed" &&
                           rep.cases.back().message.empty()) {
                    const string t = trim_ws(line);
                    if (t.starts_with("message:")) rep.cases.back().message = trim_ws(t.substr(8));
                }
            }
            continue;
        }
        in_yaml = false;

        if (std::isdigit(static_cast<unsigned char>(line.front())) != 0 && line.contains("..")) {
            saw_tap_line = true;
            continue;
        }

        if (line.starts_with('#')) {
            if (!rep.cases.empty() && rep.cases.back().status == "failed" && rep.cases.back().message.empty()) {
                const string diag = trim_ws(line.substr(1));
                if (!diag.empty() && !diag.starts_with("tests ") && !diag.starts_with("pass ") &&
                    !diag.starts_with("fail ") && !diag.starts_with("skipped ")) {
                    rep.cases.back().message = diag.substr(0, 200);
                }
            }
            continue;
        }

        bool is_ok = false;
        size_t rest_pos = 0;
        if (line.starts_with("ok ") || line == "ok") {
            is_ok = true;
            rest_pos = line.size() > 2 ? 3 : 2;
        } else if (line.starts_with("not ok ") || line == "not ok") {
            is_ok = false;
            rest_pos = line.size() > 6 ? 7 : 6;
        } else {
            continue;
        }
        saw_tap_line = true;

        string rest = trim_ws(line.substr(rest_pos));
        // Strip optional leading test number.
        size_t num_end = 0;
        while (num_end < rest.size() && std::isdigit(static_cast<unsigned char>(rest[num_end])) != 0) ++num_end;
        if (num_end > 0 && (num_end == rest.size() || std::isspace(static_cast<unsigned char>(rest[num_end])) != 0)) {
            rest = trim_ws(rest.substr(num_end));
        }
        if (rest.starts_with("- ")) rest = trim_ws(rest.substr(2));

        string directive;
        string desc = rest;
        const size_t hash = rest.find('#');
        if (hash != string::npos) {
            directive = trim_ws(rest.substr(hash + 1));
            desc = trim_ws(rest.substr(0, hash));
        }
        if (desc.empty()) desc = "case-" + std::to_string(rep.cases.size() + 1);

        string status = is_ok ? "passed" : "failed";
        string dir_upper = directive;
        for (char& ch : dir_upper) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        if (dir_upper.starts_with("SKIP") || dir_upper.starts_with("TODO")) status = "skipped";

        string case_id = cat_str(current_suite, "::", desc);
        if (used_ids.contains(case_id)) {
            size_t suffix = 2;
            while (used_ids.contains(case_id + "#" + std::to_string(suffix))) ++suffix;
            case_id += "#" + std::to_string(suffix);
        }
        used_ids.insert(case_id);
        rep.cases.push_back({case_id, current_suite, status, status == "failed" ? directive : string{},
                             extract_inline_spec_ids(desc)});
    }

    if (!saw_tap_line) throw UsageError("MC403", "no TAP test lines found");
    return rep;
}
