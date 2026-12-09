// Native `cargo test` stdout parser (top-level suite = test target / crate).
#pragma once

#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>

#include "parsers/types.hpp"

namespace cargo_detail {

inline string parse_suite_header(std::string_view line) {
    // e.g. "     Running unittests src/lib.rs (target/...)"
    // e.g. "     Running tests/core_test.rs (target/...)"
    // e.g. "   Doc-tests my_crate"
    const string trimmed = trim_ws(line);
    if (trimmed.starts_with("Running ")) {
        string rest = trim_ws(trimmed.substr(8));
        const size_t paren = rest.rfind(" (");
        if (paren != string::npos) rest = trim_ws(rest.substr(0, paren));
        if (rest.starts_with("unittests ")) rest = trim_ws(rest.substr(10));
        if (!rest.empty()) return rest;
    }
    if (trimmed.starts_with("Doc-tests ")) {
        return "doctests:" + trim_ws(trimmed.substr(10));
    }
    return {};
}

}  // namespace cargo_detail

inline ObservedReport parse_cargo_test(std::string_view output, const string& scope) {
    ObservedReport rep;
    rep.scope = scope;
    rep.coverage = "complete";

    std::istringstream in{string(output)};
    string current_suite = "lib";
    std::set<string> used_ids;
    std::map<string, string> failure_msgs;
    string active_failure_test;
    bool in_failures_stdout = false;
    bool saw_result = false;

    for (string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const string suite_hdr = cargo_detail::parse_suite_header(line);
        if (!suite_hdr.empty()) {
            current_suite = suite_hdr;
            in_failures_stdout = false;
            active_failure_test.clear();
            continue;
        }
        if (line == "failures:") {
            in_failures_stdout = true;
            active_failure_test.clear();
            continue;
        }
        if (in_failures_stdout) {
            if (line.starts_with("---- ") && line.ends_with(" stdout ----")) {
                active_failure_test = trim_ws(line.substr(5, line.size() - 17));
                continue;
            }
            if (line.starts_with("test result:")) {
                in_failures_stdout = false;
                active_failure_test.clear();
                continue;
            }
            if (!active_failure_test.empty() && !trim_ws(line).empty() &&
                !failure_msgs.contains(active_failure_test)) {
                failure_msgs[active_failure_test] = trim_ws(line).substr(0, 200);
            }
            continue;
        }
        if (line.starts_with("test ")) {
            const size_t dots = line.rfind(" ... ");
            if (dots == string::npos || dots <= 5) continue;
            const string raw_name = trim_ws(line.substr(5, dots - 5));
            const string outcome = trim_ws(line.substr(dots + 5));
            string status;
            if (outcome == "ok") status = "passed";
            else if (outcome == "FAILED") status = "failed";
            else if (outcome == "ignored") status = "skipped";
            else continue;

            saw_result = true;
            string case_id = cat_str(current_suite, "::", raw_name);
            if (used_ids.contains(case_id)) {
                size_t suffix = 2;
                while (used_ids.contains(case_id + "#" + std::to_string(suffix))) ++suffix;
                case_id += "#" + std::to_string(suffix);
            }
            used_ids.insert(case_id);
            rep.cases.push_back({case_id, current_suite, status, "", extract_inline_spec_ids(raw_name)});
        }
    }

    if (!saw_result) throw UsageError("MC403", "no cargo test cases found in output");
    for (auto& c : rep.cases) {
        if (c.status == "failed") {
            const size_t sep = c.id.rfind("::");
            const string raw_name = sep == string::npos ? c.id : c.id.substr(sep + 2);
            if (failure_msgs.contains(raw_name)) c.message = failure_msgs.at(raw_name);
        }
    }
    return rep;
}
