// Task execution observation, stale-evidence attribution, topological verify(), and gate().
#pragma once

#include <algorithm>
#include <map>
#include <set>
#include <vector>

#include "dag/collectors.hpp"
#include "engine/brief.hpp"
#include "engine/matrix.hpp"
#include "parsers/dispatch.hpp"

struct StaleReason {
    string code;
    string message;
};

inline Json observe(const Json& job, const fs::path& stage, const Json& requirement) {
    fs::create_directories(stage);
    const string backend = job.at("backend").get<string>();
    Json result = {{"claim", job.at("statement")},
                   {"scope", job.at("scope")},
                   {"assumptions", job.at("assumptions")},
                   {"backend", backend},
                   {"pin", contract_pin(job)},
                   {"outcome", "unapproved"}};
    if (result.at("pin") != requirement.at("pin")) return result;

    const auto inputs = identity(job, stage);
    result["identity"] = inputs;
    for (const auto& [name, bin] : inputs.at("tools").items()) {
        if (bin.is_null()) {
            result["outcome"] = "unavailable";
            result["reason"] = "missing " + name;
            return result;
        }
    }

    std::set<string> occupied;
    for (const auto& [fname, h] : inputs.at("files").items()) {
        (void)h;
        occupied.insert(fname);
    }
    WorkspaceLinksGuard links_guard;
    links_guard.stage_links(job, stage, occupied);

    write_file(stage / "task.json", job.dump(2));

    if (is_builtin_backend(backend)) {
        const BuiltinRunOutcome run = run_builtin_runner(job, stage, false);
        result["exit"] = run.exit_code;
        result["outcome"] = run.outcome;
        if (!run.reason.empty()) result["reason"] = run.reason;
        if (!run.assessment.is_null()) result["assessment"] = run.assessment;
    } else {
        const unsigned seconds = job.at("seconds").get<unsigned>();
        if (seconds == 0 || seconds > 3600) throw UsageError("MC206", "invalid timeout");
        int rc = execute(stage, adapter(job), seconds);
        result["exit"] = rc;
        if (rc == 124 || rc == 137) {
            result["outcome"] = "timeout";
            result["reason"] = "timed out after " + std::to_string(seconds) + "s";
        } else if (rc != 0) {
            result["outcome"] = "tool-error";
            const string tail = log_tail(stage / "run.log");
            result["reason"] = "exit " + std::to_string(rc) + (tail.empty() ? "" : ": " + tail);
        } else {
            string verdict = read_file(stage / "verdict");
            if (verdict.ends_with('\n')) verdict.pop_back();
            identifier(verdict);
            result["outcome"] = verdict;
        }
        if (backend == "cases" && fs::is_regular_file(stage / "assessment.json")) {
            result["assessment"] = Json::parse(read_file(stage / "assessment.json"));
            if (!result.contains("reason") && result["assessment"].contains("reason") &&
                result["assessment"]["reason"].is_string()) {
                result["reason"] = result["assessment"]["reason"];
            }
        }
    }

    links_guard.cleanup();
    if (identity(job) != inputs) result["outcome"] = "changed-during-run";
    return result;
}

inline std::vector<StaleReason> stale_reasons(const Json& old, const Json& job, const Json& req,
                                               const string& binding) {
    std::vector<StaleReason> reasons;
    const string approved_pin = req.at("pin").get<string>();
    const string cur_pin = contract_pin(job);
    if (approved_pin.empty()) reasons.push_back({"MC301", "contract pin not yet frozen"});
    else if (cur_pin != approved_pin) reasons.push_back({"MC301", "contract pin mismatch"});
    if (old.value("pin", string{}) != approved_pin)
        reasons.push_back({"MC404", "recorded pin differs from approved policy"});
    if (old.value("outcome", string{}) != req.at("kind").get<string>())
        reasons.push_back({"MC403", "outcome is " + old.value("outcome", string("?")) + ", expected " +
                                        req.at("kind").get<string>()});
    if (old.value("binding", string{}) != binding) reasons.push_back({"MC404", "requirement binding changed"});

    if (!old.contains("identity") || !old.at("identity").is_object()) {
        reasons.push_back({"MC404", "missing identity snapshot"});
        return reasons;
    }
    const Json& old_id = old.at("identity");
    const Json cur_id = identity(job);
    if (old_id.value("task", string{}) != cur_id.value("task", string{}))
        reasons.push_back({"MC404", "task definition changed"});
    if (old_id.value("driver", string{}) != cur_id.value("driver", string{}))
        reasons.push_back({"MC404", "tddmathcheck binary changed"});

    const auto subs_vec = resolve_subjects(job, true);
    const auto cons_vec = resolve_contracts(job, true);
    const std::set<string> subs_set(subs_vec.begin(), subs_vec.end());
    const std::set<string> cons_set(cons_vec.begin(), cons_vec.end());
    auto file_role = [&](const string& path) -> string {
        if (subs_set.contains(path)) return "subject";
        if (cons_set.contains(path)) return "contract";
        return "adapter";
    };

    const Json& old_files = old_id.at("files");
    const Json& cur_files = cur_id.at("files");
    for (const auto& [f, h] : cur_files.items()) {
        if (!old_files.contains(f)) reasons.push_back({"MC404", file_role(f) + " added: " + f});
        else if (old_files.at(f) != h) reasons.push_back({"MC404", file_role(f) + " changed: " + f});
    }
    for (const auto& [f, h] : old_files.items()) {
        (void)h;
        if (!cur_files.contains(f)) reasons.push_back({"MC404", "input removed: " + f});
    }

    const Json& old_tools = old_id.at("tools");
    const Json& cur_tools = cur_id.at("tools");
    for (const auto& [t, info] : cur_tools.items()) {
        if (!old_tools.contains(t) || old_tools.at(t) != info)
            reasons.push_back({"MC404", "tool changed: " + t});
    }
    const Json& old_env = old_id.at("env");
    const Json& cur_env = cur_id.at("env");
    for (const auto& [k, v] : cur_env.items()) {
        if (!old_env.contains(k) || old_env.at(k) != v) reasons.push_back({"MC404", "env changed: " + k});
    }
    for (const auto& [k, v] : old_env.items()) {
        (void)v;
        if (!cur_env.contains(k)) reasons.push_back({"MC404", "env unset: " + k});
    }

    const string origin = old.value("origin", string{});
    if (origin.empty()) {
        reasons.push_back({"MC401", "missing origin run id"});
        return reasons;
    }
    identifier(origin);
    const fs::path dir = runs_dir() / origin / job.at("id").get<string>();
    if (!fs::is_directory(dir)) {
        reasons.push_back({"MC401", "missing evidence directory: " + dir.string()});
        return reasons;
    }
    const Json& old_arts = old.at("artifacts");
    const Json cur_arts = artifact_hashes(dir);
    for (const auto& [k, h] : old_arts.items()) {
        if (!cur_arts.contains(k)) reasons.push_back({"MC404", "artifact missing: " + k});
        else if (cur_arts.at(k) != h) reasons.push_back({"MC404", "artifact modified: " + k});
    }
    for (const auto& [k, h] : cur_arts.items()) {
        (void)h;
        if (!old_arts.contains(k)) reasons.push_back({"MC404", "unexpected artifact: " + k});
    }
    return reasons;
}

inline std::vector<string> order_tasks_topologically(const Json& requires_obj, const DependencyGraph& dag) {
    std::vector<string> keys;
    for (const auto& [key, req] : requires_obj.items()) {
        (void)req;
        keys.push_back(key);
    }
    if (dag.topo_order.empty()) return keys;

    std::map<string, size_t> rank;
    for (size_t i = 0; i < dag.topo_order.size(); ++i) rank[dag.topo_order[i]] = i;

    auto task_rank = [&](const string& key) -> size_t {
        size_t best = dag.topo_order.size();
        try {
            const Json job = task(key);
            const auto subs = resolve_subjects(job, true);
            const std::set<string> sub_set(subs.begin(), subs.end());
            for (const auto& [nid, node] : dag.nodes) {
                if (!rank.contains(nid)) continue;
                for (const auto& f : node.files) {
                    if (sub_set.contains(f)) best = std::min(best, rank.at(nid));
                }
            }
        } catch (const std::exception&) {
            return best;
        }
        return best;
    };

    std::map<string, size_t> task_ranks;
    for (const auto& k : keys) task_ranks[k] = task_rank(k);
    std::ranges::sort(keys, [&](const string& a, const string& b) {
        if (task_ranks[a] != task_ranks[b]) return task_ranks[a] < task_ranks[b];
        return a < b;
    });
    return keys;
}

inline int verify(const string& name, const Json& p, bool reuse, bool json_out, Json* summary_out = nullptr,
                  bool agent_mode = false) {
    const fs::path runs = runs_dir();
    string id = new_run();
    auto dir = runs / id;
    auto latest = runs / ("latest-" + name);
    Json prior = Json::object();
    if (reuse && std::getenv("TDDMATHCHECK_TOOLCHAIN_LOCK") && fs::exists(latest)) {
        try {
            auto previous = read_file(latest);
            previous = trim_newlines(previous);
            identifier(previous);
            auto saved = Json::parse(read_file(runs / previous / "report.json"));
            prior = saved.at("tasks");
        } catch (const std::exception&) {
            prior = Json::object();
        }
    }
    write_file(dir / "pointer", id);
    fs::rename(dir / "pointer", latest);

    const DependencyGraph live_dag = collect_project_dag();
    const std::vector<string> task_order = order_tasks_topologically(p.at("requires"), live_dag);

    Json report = {{"schema", 1},
                   {"profile", name},
                   {"policy", sha256(p.dump())},
                   {"run", id},
                   {"started_unix", std::time(nullptr)},
                   {"tasks", Json::object()}};
    if (!live_dag.nodes.empty()) {
        Json gjson = graph_to_json(live_dag);
        if (fs::exists(layout().graph_file)) {
            try {
                const DependencyGraph saved_dag = graph_from_json(load_doc(layout().graph_file));
                const GraphDiff diff = diff_graphs(saved_dag, live_dag);
                gjson["drift"] = {{"changed", !diff.empty()},
                                  {"added_nodes", diff.added_nodes},
                                  {"removed_nodes", diff.removed_nodes},
                                  {"new_cycles", diff.new_cycles}};
            } catch (const std::exception&) {
                gjson["drift"] = {{"changed", true}};
            }
        }
        report["graph"] = std::move(gjson);
    }

    Json diagnostics = Json::array();
    bool ok = true;
    const string prof_where = layout().profile_path(name);
    for (const auto& key : task_order) {
        const Json& req = p.at("requires").at(key);
        identifier(key);
        Json evidence;
        try {
            validate_requirement(req);
            auto job = task(key);
            const string binding = binding_key(p, key);
            bool usable = false;
            if (prior.contains(key)) {
                try {
                    usable = stale_reasons(prior.at(key), job, req, binding).empty();
                } catch (const std::exception&) {
                    usable = false;
                }
            }
            if (usable) {
                evidence = prior.at(key);
                evidence["source"] = "reused";
            } else {
                evidence = observe(job, dir / key, req);
                evidence["binding"] = binding;
                evidence["source"] = "executed";
                evidence["origin"] = id;
                evidence["observed_unix"] = std::time(nullptr);
                evidence["artifacts"] = artifact_hashes(dir / key);
                seal_readonly(dir / key);
            }
        } catch (const std::exception& e) {
            evidence = {{"outcome", "tool-error"}, {"reason", e.what()}, {"pin", ""}};
        }
        bool pass = accepted(evidence, req);
        ok &= pass;
        evidence["accepted_at_run"] = pass;
        const string outcome = evidence.value("outcome", string("unknown"));
        const string reason_str = (evidence.contains("reason") && evidence.at("reason").is_string())
                                      ? evidence.at("reason").get<string>()
                                      : string{};
        if (!pass) {
            const string code = (outcome == "unapproved") ? "MC301" : "MC403";
            const bool unfrozen = (outcome == "unapproved") && req.value("pin", string{}).empty();
            const string what = (outcome == "unapproved")
                                    ? cat_str(unfrozen ? "contract pin not yet frozen '" : "contract pin mismatch '",
                                              key, "'")
                                    : cat_str("task '", key, "' outcome=", outcome,
                                              reason_str.empty() ? string{} : cat_str(": ", reason_str));
            Json diag = {{"code", code}, {"where", prof_where}, {"task", key}, {"what", what}};
            if (outcome == "unapproved") {
                diag["notes"] = Json::array({unfrozen ? "initial policy freeze requires explicit human review"
                                                      : "policy pin updates require explicit human review"});
            }
            diagnostics.push_back(std::move(diag));
            if (!json_out && !summary_out && !agent_mode) {
                if (outcome == "unapproved") {
                    std::cerr << prof_where << ": error[MC301]: "
                              << (unfrozen ? "contract pin not yet frozen '" : "contract pin mismatch '") << key
                              << "'\n"
                              << "  note[MC301]: "
                              << (unfrozen ? "initial policy freeze requires explicit human review\n"
                                           : "policy pin updates require explicit human review\n");
                } else {
                    std::cerr << prof_where << ": error[" << code << "]: task '" << key
                              << "' outcome=" << outcome << '\n';
                }
                std::cerr << "  details: " << (dir / key).string() << '\n';
                if (!reason_str.empty()) std::cerr << "  reason: " << reason_str << '\n';
                if (evidence.contains("assessment")) {
                    const auto& a = evidence.at("assessment");
                    for (const auto* field : {"missing", "extra"}) {
                        if (a.contains(field) && !a.at(field).empty())
                            std::cerr << "  " << field << ": " << join_string_array(a.at(field)) << '\n';
                    }
                    if (a.contains("rebound") && a.at("rebound").is_array()) {
                        for (const auto& rb : a.at("rebound")) {
                            if (!rb.is_object()) continue;
                            std::cerr << "  rebound: " << rb.value("id", string{})
                                      << " (expected [" << join_string_array(rb.value("expected", Json::array()))
                                      << "], actual [" << join_string_array(rb.value("actual", Json::array()))
                                      << "])\n";
                        }
                    }
                    if (a.contains("cases") && a.at("cases").is_array()) {
                        for (const auto& c : a.at("cases")) {
                            if (c.value("status", string{}) == "failed") {
                                std::cerr << "  failed: " << c.value("id", string{});
                                if (c.contains("message") && c.at("message").is_string())
                                    std::cerr << " (" << c.at("message").get<string>() << ")";
                                std::cerr << '\n';
                            }
                        }
                    }
                }
            }
        }
        if (!json_out && !summary_out && !agent_mode) {
            std::cout << (pass ? "OK      " : "BLOCKED ") << key << "  " << outcome
                      << (reason_str.empty() ? "" : "  " + reason_str) << '\n'
                      << std::flush;
        }
        report["tasks"][key] = std::move(evidence);
    }

    if (p.value("strict_dag", false) && !live_dag.nodes.empty() && !live_dag.acyclic) {
        ok = false;
        diagnostics.push_back({{"code", "MC407"},
                               {"where", prof_where},
                               {"what", "dependency graph contains cycle"}});
        if (!json_out && !summary_out && !agent_mode) {
            std::cerr << prof_where << ": error[MC407]: dependency graph contains cycle\n";
        }
    }

    if (p.contains("matrix")) {
        const string matrix_where = layout().matrix_file();
        try {
            auto matrix = trace_matrix(p, report.at("tasks"));
            if (!matrix.at("accepted").get<bool>()) {
                const string gap_list = join_string_array(matrix.at("gaps"));
                diagnostics.push_back({{"code", "MC405"},
                                       {"where", matrix_where},
                                       {"what", "required rows lack support: " + gap_list}});
                if (!json_out && !summary_out && !agent_mode)
                    std::cerr << matrix_where << ": error[MC405]: required rows lack support: " << gap_list << '\n';
                ok = false;
            }
            report["matrix"] = std::move(matrix);
        } catch (const CodedError& e) {
            report["matrix"] = {{"accepted", false}, {"error", e.what()}};
            Json diag = {{"code", e.code}, {"where", matrix_where}, {"what", e.what()}};
            if (e.code == "MC302") diag["notes"] = Json::array({"policy pin updates require explicit human review"});
            diagnostics.push_back(std::move(diag));
            if (!json_out && !summary_out && !agent_mode) {
                std::cerr << matrix_where << ": error[" << e.code << "]: " << e.what() << '\n';
                if (e.code == "MC302")
                    std::cerr << "  note[MC302]: policy pin updates require explicit human review\n";
            }
            ok = false;
        } catch (const std::exception& e) {
            report["matrix"] = {{"accepted", false}, {"error", e.what()}};
            diagnostics.push_back({{"code", "MC405"}, {"where", matrix_where}, {"what", e.what()}});
            if (!json_out && !summary_out && !agent_mode)
                std::cerr << matrix_where << ": error[MC405]: " << e.what() << '\n';
            ok = false;
        }
    }

    report["finished_unix"] = std::time(nullptr);
    report["accepted_at_run"] = ok;
    write_file(dir / "report.tmp", report.dump(2) + "\n");
    fs::rename(dir / "report.tmp", dir / "report.json");
    seal_readonly(dir / "report.json");
    const string brief_text = build_agent_brief(name, p, &report, nullptr, live_dag);
    write_sidecar_brief(brief_text);
    if (summary_out) {
        *summary_out = {{"tool", "tddmathcheck"},
                        {"version", TDDMATHCHECK_VERSION},
                        {"profile", name},
                        {"run", id},
                        {"report", (dir / "report.json").string()},
                        {"ok", ok},
                        {"gate", ok ? "passed" : "blocked"},
                        {"tasks", report.at("tasks")},
                        {"matrix", report.contains("matrix") ? report.at("matrix") : Json(nullptr)},
                        {"graph", report.contains("graph") ? report.at("graph") : Json(nullptr)},
                        {"diagnostics", diagnostics}};
    } else if (json_out) {
        Json out = {{"tool", "tddmathcheck"},
                    {"version", TDDMATHCHECK_VERSION},
                    {"profile", name},
                    {"run", id},
                    {"report", (dir / "report.json").string()},
                    {"ok", ok},
                    {"gate", ok ? "passed" : "blocked"},
                    {"tasks", report.at("tasks")},
                    {"matrix", report.contains("matrix") ? report.at("matrix") : Json(nullptr)},
                    {"graph", report.contains("graph") ? report.at("graph") : Json(nullptr)},
                    {"diagnostics", diagnostics}};
        std::cout << out.dump(2) << '\n';
    } else if (agent_mode) {
        std::cout << brief_text;
    } else {
        std::cout << "report: " << (dir / "report.json").string() << '\n';
    }
    return ok ? 0 : 1;
}

inline int gate(const string& name, const Json& p, bool json_out, Json* summary_out = nullptr,
                bool agent_mode = false) {
    const fs::path runs = runs_dir();
    const fs::path latest_file = runs / ("latest-" + name);
    const string prof_where = layout().profile_path(name);
    const string matrix_where = layout().matrix_file();
    Json diagnostics = Json::array();
    if (!fs::exists(latest_file)) {
        const Diagnostic diag{"MC401",
                              prof_where,
                              "",
                              "no verification run for profile '" + name + "'",
                              {},
                              "tddmathcheck verify " + name,
                              "tddmathcheck gate " + name};
        diagnostics.push_back(diagnostic_to_json(diag));
        if (summary_out) {
            *summary_out = {{"profile", name},
                            {"run", nullptr},
                            {"gate", "blocked"},
                            {"policy_stale", false},
                            {"tasks", Json::object()},
                            {"matrix_error", nullptr},
                            {"matrix_gaps", Json::array()},
                            {"diagnostics", diagnostics}};
        } else if (json_out) {
            Json out = {{"profile", name},
                        {"run", nullptr},
                        {"gate", "blocked"},
                        {"policy_stale", false},
                        {"tasks", Json::object()},
                        {"matrix_error", nullptr},
                        {"matrix_gaps", Json::array()},
                        {"diagnostics", diagnostics}};
            std::cout << out.dump(2) << '\n';
        } else {
            emit_diagnostic(std::cerr, diag);
        }
        return 1;
    }
    string run = trim_newlines(read_file(latest_file));
    identifier(run);
    const fs::path report_path = runs / run / "report.json";
    if (!fs::exists(report_path)) {
        const Diagnostic diag{"MC401",
                              prof_where,
                              "",
                              "incomplete verification run '" + run + "'",
                              {},
                              "tddmathcheck verify " + name,
                              "tddmathcheck gate " + name};
        diagnostics.push_back(diagnostic_to_json(diag));
        if (summary_out) {
            *summary_out = {{"profile", name},
                            {"run", run},
                            {"gate", "blocked"},
                            {"policy_stale", false},
                            {"tasks", Json::object()},
                            {"matrix_error", nullptr},
                            {"matrix_gaps", Json::array()},
                            {"diagnostics", diagnostics}};
        } else if (json_out) {
            Json out = {{"profile", name},
                        {"run", run},
                        {"gate", "blocked"},
                        {"policy_stale", false},
                        {"tasks", Json::object()},
                        {"matrix_error", nullptr},
                        {"matrix_gaps", Json::array()},
                        {"diagnostics", diagnostics}};
            std::cout << out.dump(2) << '\n';
        } else {
            emit_diagnostic(std::cerr, diag);
        }
        return 1;
    }

    Json report = Json::parse(read_file(report_path));
    bool ok = true;
    bool policy_stale = report.value("policy", string{}) != sha256(p.dump()) ||
                        report.value("profile", string{}) != name;
    if (policy_stale) ok = false;

    Json task_reasons = Json::object();
    std::map<string, std::vector<StaleReason>> task_stale;
    for (const auto& [key, req] : p.at("requires").items()) {
        std::vector<StaleReason> reasons;
        try {
            validate_requirement(req);
            const Json job = task(key);
            if (!report.contains("tasks") || !report.at("tasks").contains(key)) {
                reasons.push_back({"MC401", "missing task record in run " + run});
            } else {
                const Json& old = report.at("tasks").at(key);
                reasons = stale_reasons(old, job, req, binding_key(p, key));
            }
        } catch (const CodedError& e) {
            reasons.push_back({e.code, e.what()});
        } catch (const std::exception& e) {
            reasons.push_back({"MC404", e.what()});
        }
        if (!reasons.empty()) {
            ok = false;
            Json arr = Json::array();
            for (const auto& r : reasons) arr.push_back(r.message);
            task_reasons[key] = std::move(arr);
            task_stale[key] = std::move(reasons);
        }
    }

    string matrix_error;
    string matrix_error_code = "MC405";
    Json matrix_gaps = Json::array();
    if (p.contains("matrix")) {
        try {
            auto matrix = trace_matrix(p, report.at("tasks"));
            if (matrix != report.value("matrix", Json::object())) {
                matrix_error = "requirements matrix changed since run " + run;
                ok = false;
            }
            if (!matrix.at("accepted").get<bool>()) {
                matrix_gaps = matrix.at("gaps");
                ok = false;
            }
        } catch (const CodedError& e) {
            matrix_error = e.what();
            matrix_error_code = e.code;
            ok = false;
        } catch (const std::exception& e) {
            matrix_error = e.what();
            ok = false;
        }
    }

    bool any_pin_mismatch = (matrix_error_code == "MC302");
    for (const auto& entry : task_stale) {
        for (const auto& r : entry.second) {
            if (r.code == "MC301" || r.code == "MC302") {
                any_pin_mismatch = true;
                break;
            }
        }
        if (any_pin_mismatch) break;
    }

    const string gate_repro = "tddmathcheck gate " + name;
    const string verify_fix = "tddmathcheck verify " + name;
    std::vector<Diagnostic> diag_list;
    if (policy_stale) {
        Diagnostic d{"MC402", prof_where, "", "profile changed since run " + run, {}, "", gate_repro};
        if (!any_pin_mismatch) d.fix = verify_fix;
        else d.notes = {"re-running verify applies only when contract and catalog pins match policy"};
        diag_list.push_back(std::move(d));
    }
    for (const auto& [key, reasons] : task_stale) {
        for (const auto& r : reasons) {
            Diagnostic d{r.code, prof_where, key, "", {}, "", gate_repro};
            if (r.code == "MC301") {
                d.what = cat_str(r.message, " '", key, "'");
                d.notes = {r.message.contains("not yet frozen") ? "initial policy freeze requires explicit human review"
                                                                : "policy pin updates require explicit human review"};
            } else if (r.code == "MC302") {
                d.what = cat_str(key, ": ", r.message);
                d.notes = {r.message.contains("not yet frozen") ? "initial policy freeze requires explicit human review"
                                                                : "policy pin updates require explicit human review"};
            } else if (r.code == "MC404" || r.code == "MC401") {
                d.what = cat_str(key, ": ", r.message);
                if (!any_pin_mismatch) d.fix = verify_fix;
                else d.notes = {"re-running verify applies only when contract and catalog pins match policy"};
            } else if (r.code == "MC403") {
                d.what = cat_str(key, ": ", r.message);
                if (!any_pin_mismatch)
                    d.notes = {"resolve the failed task outcome before re-running 'tddmathcheck verify " + name + "'"};
                else
                    d.notes = {"re-running verify applies only when contract and catalog pins match policy"};
            } else {
                d.what = cat_str(key, ": ", r.message);
            }
            diag_list.push_back(std::move(d));
        }
    }
    if (!matrix_error.empty()) {
        Diagnostic d{matrix_error_code, matrix_where, "", matrix_error, {}, "", gate_repro};
        if (matrix_error_code == "MC302")
            d.notes = {"policy pin updates require explicit human review"};
        else if (!any_pin_mismatch && matrix_error_code == "MC405" &&
                 matrix_error.starts_with("requirements matrix changed"))
            d.fix = verify_fix;
        diag_list.push_back(std::move(d));
    }
    if (!matrix_gaps.empty()) {
        diag_list.push_back({"MC405",
                             matrix_where,
                             "",
                             "required rows lack support: " + join_string_array(matrix_gaps),
                             {},
                             "",
                             gate_repro});
    }
    for (const auto& d : diag_list) diagnostics.push_back(diagnostic_to_json(d));

    Json gate_obj = {{"profile", name},
                     {"run", run},
                     {"gate", ok ? "passed" : "blocked"},
                     {"policy_stale", policy_stale},
                     {"tasks", task_reasons},
                     {"matrix_error", matrix_error.empty() ? Json(nullptr) : Json(matrix_error)},
                     {"matrix_gaps", matrix_gaps},
                     {"diagnostics", diagnostics}};
    DependencyGraph gate_dag;
    if (report.contains("graph") && report.at("graph").is_object()) {
        gate_dag = graph_from_json(report.at("graph"));
    } else if (fs::exists(layout().graph_file)) {
        gate_dag = graph_from_json(load_doc(layout().graph_file));
    }
    const string brief_text = build_agent_brief(name, p, &report, &gate_obj, gate_dag);
    write_sidecar_brief(brief_text);

    if (summary_out) {
        *summary_out = std::move(gate_obj);
        return ok ? 0 : 1;
    }

    if (json_out) {
        std::cout << gate_obj.dump(2) << '\n';
        return ok ? 0 : 1;
    }

    if (agent_mode) {
        std::cout << brief_text;
        return ok ? 0 : 1;
    }

    if (ok) {
        std::cout << "OK gate " << name << " run=" << run << '\n';
        return 0;
    }

    for (const auto& d : diag_list) emit_diagnostic(std::cerr, d);
    return 1;
}
