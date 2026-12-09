// Native `go test -json` NDJSON parser (top-level suite = package path).
#pragma once

#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "parsers/types.hpp"

inline ObservedReport parse_go_test_json(std::string_view ndjson, const string& scope) {
    ObservedReport rep;
    rep.scope = scope;
    rep.coverage = "complete";

    struct Accum {
        string package;
        string test;
        string output;
        string status;
    };

    std::vector<string> order;
    std::map<string, Accum> by_id;
    bool saw_event = false;

    std::istringstream in{string(ndjson)};
    for (string line; std::getline(in, line);) {
        if (trim_ws(line).empty()) continue;
        Json ev;
        try {
            ev = Json::parse(line);
        } catch (const std::exception&) {
            continue;
        }
        if (!ev.is_object() || !ev.contains("Action")) continue;
        saw_event = true;
        if (!ev.contains("Test") || !ev.at("Test").is_string()) continue;
        const string test_name = ev.at("Test").get<string>();
        if (test_name.empty()) continue;
        const string pkg = ev.value("Package", string("default"));
        const string key = cat_str(pkg, "::", test_name);
        if (!by_id.contains(key)) {
            order.push_back(key);
            by_id[key] = {pkg, test_name, "", ""};
        }
        Accum& acc = by_id[key];
        const string action = ev.value("Action", string{});
        if (action == "output" && ev.contains("Output") && ev.at("Output").is_string()) {
            const string out_line = trim_ws(ev.at("Output").get<string>());
            if (!out_line.empty() && !out_line.starts_with("=== RUN") && !out_line.starts_with("--- PASS") &&
                !out_line.starts_with("--- FAIL") && !out_line.starts_with("--- SKIP")) {
                if (!acc.output.empty()) acc.output += " | ";
                acc.output += out_line;
                if (acc.output.size() > 220) acc.output.resize(220);
            }
        } else if (action == "pass") {
            acc.status = "passed";
        } else if (action == "fail") {
            acc.status = "failed";
        } else if (action == "skip") {
            acc.status = "skipped";
        }
    }

    if (!saw_event) throw UsageError("MC403", "no go test -json events found");

    // In Go, subtests (TestFoo/Sub) also trigger parent TestFoo outcome; keep leaf tests and non-parent tests.
    std::set<string> has_subtests;
    for (const auto& key : order) {
        const auto& acc = by_id.at(key);
        const size_t slash = acc.test.rfind('/');
        if (slash != string::npos) {
            has_subtests.insert(acc.package + "::" + acc.test.substr(0, slash));
        }
    }

    for (const auto& key : order) {
        const auto& acc = by_id.at(key);
        if (acc.status.empty()) continue;
        if (has_subtests.contains(key) && acc.status != "failed") continue;
        rep.cases.push_back({key, acc.package, acc.status, acc.status == "failed" ? acc.output : string{},
                             extract_inline_spec_ids(acc.test)});
    }
    return rep;
}
