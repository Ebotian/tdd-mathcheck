// Unified built-in test runner dispatch (junit, tap, go-test, cargo-test).
#pragma once

#include <map>
#include <string>

#include "core/task.hpp"
#include "parsers/assess.hpp"
#include "parsers/cargo_test.hpp"
#include "parsers/go_test.hpp"
#include "parsers/junit.hpp"
#include "parsers/tap.hpp"

inline ObservedReport parse_builtin_output(const string& backend, const fs::path& stage, const Json& params,
                                           const string& scope) {
    if (backend == "junit") {
        const string report_rel = params.at("report_file").get<string>();
        const fs::path report_path = stage / relative_file(report_rel);
        if (!fs::exists(report_path))
            throw UsageError("MC403", "missing JUnit report file: " + report_rel);
        return parse_junit_xml(read_file(report_path), scope);
    }
    const fs::path stdout_path = stage / "stdout.log";
    if (!fs::exists(stdout_path)) throw UsageError("MC403", "missing test stdout log");
    const string out_bytes = read_file(stdout_path);
    if (backend == "tap") return parse_tap(out_bytes, scope);
    if (backend == "go-test") return parse_go_test_json(out_bytes, scope);
    if (backend == "cargo-test") return parse_cargo_test(out_bytes, scope);
    throw UsageError("MC206", "unsupported builtin backend: " + backend);
}

struct BuiltinRunOutcome {
    int exit_code = 0;
    string outcome;
    string reason;
    ObservedReport observed;
    Json assessment;
    bool parsed = false;
};

inline BuiltinRunOutcome run_builtin_runner(const Json& job, const fs::path& stage, bool draft_mode) {
    BuiltinRunOutcome res;
    const string backend = job.at("backend").get<string>();
    const auto& params = job.at("params");
    const string command = params.at("command").get<string>();
    const string scope = params.at("scope").get<string>();
    const unsigned seconds = job.at("seconds").get<unsigned>();
    if (seconds == 0 || seconds > 3600) throw UsageError("MC206", "invalid timeout");

    std::map<string, string> env_overrides;
    if (backend == "cargo-test" || params.value("isolate_cargo_target", false)) {
        const fs::path cargo_cache = fs::absolute(layout().cache_dir) / "cargo";
        fs::create_directories(cargo_cache);
        env_overrides["CARGO_TARGET_DIR"] = cargo_cache.string();
    }
    if (params.contains("env_overrides") && params.at("env_overrides").is_object()) {
        for (const auto& [k, v] : params.at("env_overrides").items()) {
            if (v.is_string()) env_overrides[k] = v.get<string>();
        }
    }

    res.exit_code = execute_command(stage, command, seconds, env_overrides);
    if (res.exit_code == 124 || res.exit_code == 137) {
        res.outcome = "timeout";
        res.reason = "timed out after " + std::to_string(seconds) + "s";
        return res;
    }

    try {
        res.observed = parse_builtin_output(backend, stage, params, scope);
        res.parsed = true;
    } catch (const std::exception& e) {
        if (res.exit_code != 0) {
            res.outcome = "tool-error";
            string tail = log_tail(stage / "stderr.log");
            if (tail.empty()) tail = log_tail(stage / "run.log");
            res.reason = "exit " + std::to_string(res.exit_code) + (tail.empty() ? "" : ": " + tail);
        } else {
            res.outcome = "invalid-report";
            res.reason = e.what();
        }
        return res;
    }

    write_json(stage / "cases.json", observed_report_to_json(res.observed));
    if (draft_mode) {
        res.outcome = "tested";
        write_file(stage / "verdict", "tested\n");
        return res;
    }

    const fs::path inv_path = relative_file(params.at("inventory").get<string>());
    if (!fs::exists(inv_path)) {
        res.outcome = "invalid-report";
        res.reason = "missing inventory: " + inv_path.string();
        return res;
    }
    const Json inv = load_doc(inv_path);
    res.assessment = evaluate_inventory(inv, res.observed, scope);
    write_json(stage / "assessment.json", res.assessment);
    res.outcome = res.assessment.at("outcome").get<string>();
    if (res.assessment.contains("reason") && res.assessment.at("reason").is_string()) {
        res.reason = res.assessment.at("reason").get<string>();
    }
    write_file(stage / "verdict", res.outcome + "\n");
    return res;
}
