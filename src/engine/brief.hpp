// Action-focused 1D context brief and zero-shot Flash prime card.
#pragma once

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "dag/collectors.hpp"
#include "dag/compact.hpp"
#include "engine/matrix.hpp"

inline string_view prime_text() {
    return "@TDDMC   Contract-locked verification driver. Read .tddmc/run/brief.txt or run:\n"
           "@CMD     tddmathcheck brief <profile> | verify <profile> | gate <profile> | trace <profile> <REQ>\n"
           "@RULE    Edit @RW files only. Never edit @RO, tests, lockfiles, or .tddmc/.\n"
           "@POLICY\n"
           "  PASS         -> @ACTION DONE (stop; report pass)\n"
           "  MC403        -> @ACTION EDIT_RW_AND_VERIFY (fix @FAIL in @RW, run verify <profile>)\n"
           "  MC404        -> @ACTION RUN_VERIFY (stale evidence; run verify <profile>)\n"
           "  MC407        -> @ACTION BREAK_CYCLE (remove @CYCLE import in @RW, run verify <profile>)\n"
           "  MC301|MC302  -> @ACTION STOP_HUMAN_REVIEW (contract/catalog drift or @RO mismatch; stop & report)\n";
}

inline int prime_cli() {
    std::cout << prime_text();
    return 0;
}

inline string_view sidecar_brief_path() {
    return layout().modern ? ".tddmc/run/brief.txt" : ".build/brief.txt";
}

inline void write_sidecar_brief(const string& brief_text) {
    const fs::path dst = sidecar_brief_path();
    const fs::path tmp = dst.string() + ".tmp";
    if (!dst.parent_path().empty()) fs::create_directories(dst.parent_path());
    write_file(tmp, brief_text);
    fs::rename(tmp, dst);
}

inline string build_agent_brief(const string& prof_name, const Json& policy, const Json* run_report,
                                const Json* gate_summary, const DependencyGraph& dag,
                                size_t max_failures = 5) {
    bool ok = true;
    string run_id = "none";
    size_t tasks_total = policy.at("requires").size();
    size_t tasks_ok = 0;
    size_t cases_total = 0;
    size_t cases_passed = 0;

    std::vector<FailingItem> failures;
    std::vector<string> drift_items;
    std::vector<string> pending_items;
    std::vector<string> stale_msgs;
    bool has_pin_drift = false;
    bool has_pending_freeze = false;
    bool has_cycle_err = false;
    bool has_stale = false;
    bool has_wrong_binding = false;
    bool has_inventory_mismatch = false;
    bool has_rw_failure = false;
    bool report_policy_stale = false;

    if (run_report != nullptr && run_report->is_object()) {
        run_id = run_report->value("run", string("?"));
        ok = run_report->value("accepted_at_run", false);
        if (run_report->contains("policy") && run_report->at("policy").is_string() &&
            run_report->at("policy").get<string>() != sha256(policy.dump())) {
            report_policy_stale = true;
            has_stale = true;
        }
        const auto& tasks_obj = run_report->value("tasks", Json::object());
        for (const auto& [key, req] : policy.at("requires").items()) {
            (void)req;
            if (!tasks_obj.contains(key)) continue;
            const auto& ev = tasks_obj.at(key);
            if (ev.value("accepted_at_run", false)) ++tasks_ok;

            const string outcome = ev.value("outcome", string("unknown"));
            if (outcome == "inventory-mismatch") has_inventory_mismatch = true;
            if (outcome == "unapproved") {
                const string approved = req.value("pin", string{});
                if (approved.empty()) {
                    has_pending_freeze = true;
                    const string tag = cat_str("MC301:", key, " (not yet frozen)");
                    if (std::ranges::find(pending_items, tag) == pending_items.end()) pending_items.push_back(tag);
                } else {
                    has_pin_drift = true;
                    drift_items.push_back(cat_str("MC301:", key));
                }
            }

            if (ev.contains("assessment") && ev.at("assessment").is_object()) {
                const auto& a = ev.at("assessment");
                std::map<string, string> rebound_detail;
                for (const auto& rb : a.value("rebound", Json::array())) {
                    if (!rb.is_object()) continue;
                    const string rid = rb.value("id", string{});
                    if (rid.empty()) continue;
                    has_wrong_binding = true;
                    const string exp_s = join_string_array(rb.value("expected", Json::array()));
                    const string act_s = join_string_array(rb.value("actual", Json::array()));
                    rebound_detail[rid] = cat_str("wrong-binding (expected [", exp_s, "], actual [", act_s, "])");
                }
                if (a.contains("cases") && a.at("cases").is_array()) {
                    for (const auto& c : a.at("cases")) {
                        ++cases_total;
                        const string st = c.value("status", string{});
                        if (st == "passed") {
                            ++cases_passed;
                        } else if (st == "failed" || st == "missing" || st == "wrong-binding" || st == "skipped") {
                            if (st == "failed") has_rw_failure = true;
                            if (st == "wrong-binding") has_wrong_binding = true;
                            const string cid = c.value("id", string{});
                            const size_t sep = cid.find("::");
                            const string suite = sep == string::npos ? string{} : cid.substr(0, sep);
                            string req_id;
                            if (c.contains("requirements") && c.at("requirements").is_array() &&
                                !c.at("requirements").empty()) {
                                req_id = c.at("requirements").front().get<string>();
                            }
                            string msg = st;
                            if (st == "wrong-binding" && rebound_detail.contains(cid)) {
                                msg = rebound_detail.at(cid);
                            } else if (c.contains("message") && c.at("message").is_string()) {
                                msg = c.at("message").get<string>();
                            }
                            failures.push_back({req_id, key, cid, suite, msg});
                        }
                    }
                }
                if (outcome == "inventory-mismatch") {
                    for (const auto& ex : a.value("extra", Json::array())) {
                        failures.push_back({"", key, ex.get<string>(), "", "extra case not in inventory"});
                    }
                }
            } else if (!ev.value("accepted_at_run", false) && outcome != "unapproved") {
                has_rw_failure = true;
                const string reason = (ev.contains("reason") && ev.at("reason").is_string())
                                          ? ev.at("reason").get<string>()
                                          : outcome;
                failures.push_back({"", key, "", "", reason});
            }
        }
        if (run_report->contains("matrix") && run_report->at("matrix").is_object()) {
            const auto& m = run_report->at("matrix");
            if (m.contains("error") && m.at("error").is_string()) {
                const string merr = m.at("error").get<string>();
                if (merr.contains("not yet frozen")) {
                    has_pending_freeze = true;
                    if (std::ranges::find(pending_items, "MC302:matrix (not yet frozen)") == pending_items.end())
                        pending_items.emplace_back("MC302:matrix (not yet frozen)");
                } else if (merr.contains("pin mismatch")) {
                    has_pin_drift = true;
                    drift_items.emplace_back("MC302:matrix");
                }
            }
        }
    } else {
        ok = false;
        has_stale = true;
    }

    if (gate_summary != nullptr && gate_summary->is_object()) {
        if (gate_summary->value("gate", string("blocked")) != "passed") ok = false;
        if (gate_summary->value("policy_stale", false)) report_policy_stale = true;
        for (const auto& d : gate_summary->value("diagnostics", Json::array())) {
            const string code = d.value("code", string{});
            const string what = d.value("what", string{});
            if (code == "MC301" || code == "MC302") {
                if (what.contains("not yet frozen")) {
                    has_pending_freeze = true;
                    const string tag = cat_str(code, ": ", what);
                    if (std::ranges::find(pending_items, tag) == pending_items.end()) pending_items.push_back(tag);
                } else {
                    has_pin_drift = true;
                    drift_items.push_back(cat_str(code, ": ", what));
                }
            } else if (code == "MC407") {
                has_cycle_err = true;
            } else if (code == "MC401" || code == "MC402" || code == "MC404") {
                has_stale = true;
                if (stale_msgs.size() < 3) stale_msgs.push_back(what);
            }
        }
    }

    // Also inspect live pin status directly from policy so drift is always visible even before verify.
    for (const auto& [key, req] : policy.at("requires").items()) {
        try {
            const Json job = task(key);
            const string approved = req.value("pin", string{});
            if (approved.empty()) {
                has_pending_freeze = true;
                const string tag = cat_str("MC301:", key, " (not yet frozen)");
                if (std::ranges::find(pending_items, tag) == pending_items.end()) pending_items.push_back(tag);
            } else if (contract_pin(job) != approved) {
                has_pin_drift = true;
                const string tag = cat_str("MC301:", key);
                if (std::ranges::find(drift_items, tag) == drift_items.end()) drift_items.push_back(tag);
            }
        } catch (const std::exception&) {
            continue;
        }
    }
    if (policy.contains("matrix")) {
        try {
            const auto& m = policy.at("matrix");
            const string approved_m = m.value("sha256", string{});
            if (approved_m.empty()) {
                has_pending_freeze = true;
                if (std::ranges::find(pending_items, "MC302:matrix (not yet frozen)") == pending_items.end())
                    pending_items.emplace_back("MC302:matrix (not yet frozen)");
            } else if (bundle_pin(m) != approved_m) {
                has_pin_drift = true;
                if (std::ranges::find(drift_items, "MC302:matrix") == drift_items.end())
                    drift_items.emplace_back("MC302:matrix");
            }
        } catch (const std::exception&) {
            has_pin_drift = true;
        }
    }
    if (policy.value("strict_dag", false) && !dag.nodes.empty() && !dag.acyclic) {
        has_cycle_err = true;
        ok = false;
    }

    if (has_pin_drift || has_pending_freeze || has_cycle_err || has_stale || !failures.empty()) ok = false;

    const RootCauseAnalysis rca = rank_root_causes(dag, failures);

    // Build compact @RW and @RO boundaries.
    std::set<string> rw_globs;
    std::set<string> rw_literals;
    std::set<string> ro_compact;
    ro_compact.insert(layout().modern ? ".tddmc/**" : "config/**");

    for (const auto& [key, req] : policy.at("requires").items()) {
        (void)req;
        try {
            const Json job = task(key);
            for (const auto& s : job.at("subjects")) {
                const string pat = s.get<string>();
                if (is_glob_pattern(pat)) rw_globs.insert(pat);
                else rw_literals.insert(pat);
            }
            for (const auto& c : job.at("contracts")) {
                const string pat = c.get<string>();
                if (pat.starts_with(layout().base_dir + "/")) continue;
                ro_compact.insert(pat);
            }
        } catch (const std::exception&) {
            continue;
        }
    }

    std::set<string> rw_focus_files;
    std::set<string> dag_focus_nodes;
    if (!dag.nodes.empty() && !rca.root_causes.empty()) {
        for (size_t i = 0; i < rca.root_causes.size() && i < max_failures; ++i) {
            const auto& f = rca.root_causes[i];
            auto suites = f.req.empty() ? std::vector<string>{} : suite_nodes_for_requirement(dag, f.req);
            if (suites.empty() && !f.suite.empty() && dag.nodes.contains("suite:" + f.suite)) {
                suites.push_back("suite:" + f.suite);
            }
            for (const auto& sn : suites) dag_focus_nodes.insert(sn);
            const GraphSubgraph sub = transitive_deps(dag, suites);
            for (const auto& m : sub.modules) dag_focus_nodes.insert(m);
            for (const auto& file : sub.files) rw_focus_files.insert(file);
        }
    }

    std::ostringstream out;
    out << "@STATE " << (ok ? "PASS" : "BLOCKED") << " profile=" << prof_name << " run=" << run_id
        << " tasks=" << tasks_ok << "/" << tasks_total;
    if (cases_total > 0) out << " cases=" << cases_passed << "/" << cases_total;
    out << '\n';

    out << "@RULE  Edit @RW only. @RO and pins are human-owned; never bypass policy.\n";

    if (!drift_items.empty()) {
        out << "@DRIFT ";
        for (size_t i = 0; i < drift_items.size() && i < 6; ++i) {
            if (i > 0) out << " | ";
            out << drift_items[i];
        }
        if (drift_items.size() > 6) out << " (+" << (drift_items.size() - 6) << " more)";
        out << '\n';
    }
    if (!pending_items.empty()) {
        out << "@PENDING ";
        for (size_t i = 0; i < pending_items.size() && i < 6; ++i) {
            if (i > 0) out << " | ";
            out << pending_items[i];
        }
        if (pending_items.size() > 6) out << " (+" << (pending_items.size() - 6) << " more)";
        out << '\n';
    }

    if (!dag.nodes.empty()) {
        if (!dag_focus_nodes.empty()) {
            out << "@DAG   " << format_compact_dag(dag, dag_focus_nodes) << '\n';
        } else if (dag.nodes.size() <= 8) {
            out << "@DAG   " << format_compact_dag(dag) << '\n';
        } else {
            out << "@DAG   acyclic=" << (dag.acyclic ? "yes" : "no") << " nodes=" << dag.nodes.size()
                << " generator=" << (dag.generator.empty() ? "none" : dag.generator) << '\n';
        }
    }

    if (!dag.cycles.empty()) {
        out << "@CYCLE ";
        for (size_t i = 0; i < dag.cycles.front().size(); ++i) {
            if (i > 0) out << " -> ";
            out << dag.cycles.front()[i];
        }
        if (dag.cycles.size() > 1) out << " (+" << (dag.cycles.size() - 1) << " more SCC)";
        out << '\n';
    }

    const size_t shown = std::min(max_failures, rca.root_causes.size());
    for (size_t i = 0; i < shown; ++i) {
        const auto& f = rca.root_causes[i];
        out << "@FAIL  " << (i + 1) << ".";
        if (!f.req.empty()) out << " req=" << f.req;
        if (!f.task.empty()) out << " task=" << f.task;
        if (!f.case_id.empty()) out << " case=" << f.case_id;
        if (!f.message.empty()) out << " | msg: " << f.message.substr(0, 140);
        out << '\n';
    }
    if (rca.root_causes.size() > shown) {
        out << "@FAIL  (+" << (rca.root_causes.size() - shown)
            << " more root failures; run: tddmathcheck trace " << prof_name << ")\n";
    }
    if (!rca.cascade_reqs.empty()) {
        out << "@CASCADE " << rca.cascade_reqs.size() << " downstream suite(s) folded: ";
        for (size_t i = 0; i < rca.cascade_reqs.size() && i < 8; ++i) {
            if (i > 0) out << ", ";
            out << rca.cascade_reqs[i];
        }
        if (rca.cascade_reqs.size() > 8) out << ", ...";
        out << '\n';
    }
    if (rca.root_causes.empty() && !stale_msgs.empty() && !has_pin_drift) {
        out << "@STALE " << stale_msgs.front() << '\n';
    }

    out << "@RW    ";
    if (!rw_focus_files.empty()) {
        size_t count = 0;
        for (const auto& f : rw_focus_files) {
            if (count >= 10) {
                out << " (+" << (rw_focus_files.size() - count) << " more)";
                break;
            }
            if (count > 0) out << ' ';
            out << f;
            ++count;
        }
    } else if (!rw_literals.empty()) {
        size_t count = 0;
        for (const auto& f : rw_literals) {
            if (count >= 8) {
                out << " (+" << (rw_literals.size() - count) << " more)";
                break;
            }
            if (count > 0) out << ' ';
            out << f;
            ++count;
        }
    } else {
        out << "(see globs)";
    }
    if (!rw_globs.empty()) {
        out << " (globs:";
        for (const auto& g : rw_globs) out << ' ' << g;
        out << ')';
    }
    out << '\n';

    out << "@RO    ";
    size_t ro_i = 0;
    for (const auto& r : ro_compact) {
        if (ro_i >= 10) {
            out << " (+" << (ro_compact.size() - ro_i) << " more)";
            break;
        }
        if (ro_i > 0) out << ' ';
        out << r;
        ++ro_i;
    }
    out << '\n';

    if (has_pin_drift) {
        out << "@ACTION STOP_HUMAN_REVIEW | Contract or catalog pin changed. Stop and report @DRIFT to human.\n";
    } else if (has_pending_freeze) {
        out << "@ACTION STOP_INITIAL_FREEZE | Initial contract not yet frozen. Ask human to review and lock policy.\n";
    } else if (has_cycle_err) {
        out << "@ACTION BREAK_CYCLE | Remove @CYCLE import in @RW, then run: tddmathcheck verify " << prof_name << '\n';
    } else if (report_policy_stale) {
        out << "@ACTION RUN_VERIFY | Policy updated since last run. Run: tddmathcheck verify " << prof_name << '\n';
    } else if (has_wrong_binding) {
        out << "@ACTION STOP_HUMAN_REVIEW | Requirement binding conflict in @RO test or inventory. Stop and report "
               "@FAIL to human.\n";
    } else if (has_inventory_mismatch && !has_rw_failure) {
        out << "@ACTION STOP_HUMAN_REVIEW | Test inventory mismatch in @RO test or inventory. Stop and report "
               "@FAIL to human.\n";
    } else if (!rca.root_causes.empty()) {
        out << "@ACTION EDIT_RW_AND_VERIFY | Fix @FAIL in @RW, then run: tddmathcheck verify " << prof_name << '\n';
    } else if (has_stale || !ok) {
        out << "@ACTION RUN_VERIFY | Run: tddmathcheck verify " << prof_name << '\n';
    } else {
        out << "@ACTION DONE | Gate passed. Report completion.\n";
    }

    return out.str();
}

inline int brief_cli(const string& prof_name, size_t max_failures, bool json_out) {
    const Json p = profile(prof_name);
    const fs::path latest_file = runs_dir() / ("latest-" + prof_name);
    Json run_report;
    bool has_run = false;
    if (fs::exists(latest_file)) {
        const string run_id = trim_newlines(read_file(latest_file));
        const fs::path rep_path = runs_dir() / run_id / "report.json";
        if (fs::exists(rep_path)) {
            run_report = Json::parse(read_file(rep_path));
            has_run = true;
        }
    }

    DependencyGraph dag;
    if (has_run && run_report.contains("graph") && run_report.at("graph").is_object()) {
        dag = graph_from_json(run_report.at("graph"));
    } else if (fs::exists(layout().graph_file)) {
        dag = graph_from_json(load_doc(layout().graph_file));
    } else if (layout().modern) {
        dag = collect_project_dag();
    }

    const string text = build_agent_brief(prof_name, p, has_run ? &run_report : nullptr, nullptr, dag, max_failures);
    write_sidecar_brief(text);
    if (json_out) {
        Json out = {{"profile", prof_name},
                    {"brief_file", string(sidecar_brief_path())},
                    {"brief", text}};
        std::cout << out.dump(2) << '\n';
    } else {
        std::cout << text;
    }
    return 0;
}
