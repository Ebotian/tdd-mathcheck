// Zero-intrusion brownfield adoption into .tddmc/ sidecar with top-level suite drafting and DAG capture.
#pragma once

#include <map>
#include <set>
#include <string>
#include <vector>

#include "core/inventory.hpp"
#include "dag/collectors.hpp"
#include "engine/brief.hpp"
#include "engine/check.hpp"
#include "parsers/dispatch.hpp"

namespace adopt_detail {

struct EcosystemPlan {
    string ecosystem;
    string backend;
    string command;
    string report_file;
    std::vector<string> contracts;
    std::vector<string> subjects;
    std::vector<string> workspace_links;
    std::vector<string> tools;
    std::vector<string> env;
    unsigned seconds = 120;
    bool isolate_cargo_target = false;
};

inline bool glob_nonempty(const string& pat) {
    return !expand_path_specs(Json::array({pat}), "adopt", true).empty();
}

inline void add_if_exists(std::vector<string>& list, const string& path) {
    if (fs::exists(path)) list.push_back(path);
}

inline string detect_ecosystem(const string& from_eco) {
    if (!from_eco.empty()) {
        if (from_eco == "bun" || from_eco == "pytest" || from_eco == "go" || from_eco == "cargo") {
            return from_eco;
        }
        throw UsageError("MC101", "unsupported ecosystem '" + from_eco + "' (expected: bun, pytest, go, cargo)");
    }
    if (fs::exists("bun.lock") || fs::exists("bun.lockb")) return "bun";
    if (fs::exists("Cargo.toml")) return "cargo";
    if (fs::exists("go.mod")) return "go";
    if (fs::exists("pyproject.toml") || fs::exists("pytest.ini") ||
        glob_nonempty("tests/**/test_*.py") || glob_nonempty("test_*.py")) {
        return "pytest";
    }
    if (fs::exists("package.json")) return "bun";
    throw UsageError("MC101", "cannot auto-detect ecosystem (pass --from bun|pytest|go|cargo)");
}

inline EcosystemPlan build_plan(const string& eco) {
    EcosystemPlan plan;
    plan.ecosystem = eco;
    plan.env = {"PATH", "LANG", "LC_ALL"};

    std::set<string> covered_tests;
    auto add_test_glob_if_new = [&](const char* pat) {
        const auto hits = expand_path_specs(Json::array({pat}), "adopt", true);
        bool adds_new = false;
        for (const auto& h : hits) {
            if (covered_tests.insert(h).second) adds_new = true;
        }
        if (adds_new) plan.contracts.emplace_back(pat);
    };

    if (eco == "bun") {
        plan.backend = "junit";
        plan.command = "bun test --reporter=junit --reporter-outfile=junit.xml";
        plan.report_file = "junit.xml";
        plan.tools = {"bash", "timeout", "bun"};
        add_if_exists(plan.contracts, "package.json");
        add_if_exists(plan.contracts, "bun.lock");
        add_if_exists(plan.contracts, "bun.lockb");
        add_if_exists(plan.contracts, "tsconfig.json");
        for (const char* pat : {"test/**/*.test.ts", "test/**/*.spec.ts", "tests/**/*.test.ts",
                                "tests/**/*.spec.ts", "src/**/*.test.ts", "src/**/*.spec.ts",
                                "*.test.ts", "*.spec.ts"}) {
            add_test_glob_if_new(pat);
        }
        if (covered_tests.empty()) {
            add_test_glob_if_new("**/*.test.ts");
            add_test_glob_if_new("**/*.spec.ts");
        }
        if (glob_nonempty("src/**/*.ts")) {
            plan.subjects.emplace_back("src/**/*.ts");
        } else if (glob_nonempty("**/*.ts")) {
            plan.subjects.emplace_back("**/*.ts");
        } else if (glob_nonempty("**/*.js")) {
            plan.subjects.emplace_back("**/*.js");
        }
        plan.subjects.emplace_back("!test/**");
        plan.subjects.emplace_back("!tests/**");
        plan.subjects.emplace_back("!**/*.test.*");
        plan.subjects.emplace_back("!**/*.spec.*");
        if (fs::is_directory("node_modules")) plan.workspace_links.emplace_back("node_modules");
    } else if (eco == "pytest") {
        plan.backend = "junit";
        plan.report_file = "junit.xml";
        if (fs::exists(".venv/bin/python")) {
            plan.command = ".venv/bin/python -m pytest -q --junitxml=junit.xml";
            plan.tools = {"bash", "timeout"};
        } else if (fs::exists(".venv/bin/pytest")) {
            plan.command = ".venv/bin/pytest -q --junitxml=junit.xml";
            plan.tools = {"bash", "timeout"};
        } else {
            plan.command = "python3 -m pytest -q --junitxml=junit.xml";
            plan.tools = {"bash", "timeout", "python3", "pytest"};
        }
        plan.env.emplace_back("PYTHONPATH");
        add_if_exists(plan.contracts, "pyproject.toml");
        add_if_exists(plan.contracts, "uv.lock");
        add_if_exists(plan.contracts, "pytest.ini");
        add_if_exists(plan.contracts, "requirements.txt");
        for (const char* pat : {"tests/**/*.py", "test/**/*.py", "test_*.py", "*_test.py"}) {
            add_test_glob_if_new(pat);
        }
        if (covered_tests.empty()) add_test_glob_if_new("**/*_test.py");
        plan.subjects.emplace_back("**/*.py");
        plan.subjects.emplace_back("!tests/**");
        plan.subjects.emplace_back("!test/**");
        plan.subjects.emplace_back("!test_*.py");
        plan.subjects.emplace_back("!**/*_test.py");
        if (fs::is_directory(".venv")) plan.workspace_links.emplace_back(".venv");
    } else if (eco == "go") {
        plan.backend = "go-test";
        plan.command = "go test -json ./...";
        plan.tools = {"bash", "timeout", "go"};
        plan.env.emplace_back("GOPATH");
        plan.env.emplace_back("GOCACHE");
        plan.env.emplace_back("GOMODCACHE");
        add_if_exists(plan.contracts, "go.mod");
        add_if_exists(plan.contracts, "go.sum");
        if (glob_nonempty("**/*_test.go")) plan.contracts.emplace_back("**/*_test.go");
        plan.subjects.emplace_back("**/*.go");
        plan.subjects.emplace_back("!**/*_test.go");
    } else if (eco == "cargo") {
        plan.backend = "cargo-test";
        plan.command = "cargo test";
        plan.tools = {"bash", "timeout", "cargo"};
        plan.env.emplace_back("CARGO_HOME");
        plan.env.emplace_back("RUSTUP_HOME");
        plan.isolate_cargo_target = true;
        add_if_exists(plan.contracts, "Cargo.toml");
        add_if_exists(plan.contracts, "Cargo.lock");
        if (glob_nonempty("tests/**/*.rs")) plan.contracts.emplace_back("tests/**/*.rs");
        if (glob_nonempty("src/**/*.rs")) plan.subjects.emplace_back("src/**/*.rs");
        else plan.subjects.emplace_back("**/*.rs");
        plan.subjects.emplace_back("!tests/**");
    }

    plan.contracts.emplace_back(".tddmc/inventories/unit.json");
    return plan;
}

inline Json make_task_json(const EcosystemPlan& plan) {
    Json params = {{"command", plan.command},
                   {"scope", "unit"},
                   {"inventory", ".tddmc/inventories/unit.json"}};
    if (!plan.report_file.empty()) params["report_file"] = plan.report_file;
    if (plan.isolate_cargo_target) params["isolate_cargo_target"] = true;

    Json job = {
        {"schema", 1},
        {"id", "unit"},
        {"backend", plan.backend},
        {"statement", "All adopted test suites in " + plan.ecosystem + " are accounted for and pass."},
        {"scope", {{"ecosystem", plan.ecosystem}, {"coverage", "complete"}}},
        {"assumptions", {"Tests execute cleanly in staged isolation with read-only dependency mounts."}},
        {"contracts", plan.contracts},
        {"subjects", plan.subjects},
        {"params", params},
        {"tools", plan.tools},
        {"env", plan.env},
        {"seconds", plan.seconds}};
    if (!plan.workspace_links.empty()) job["workspace_links"] = plan.workspace_links;
    return job;
}

}  // namespace adopt_detail

inline int adopt_project(const fs::path& dir, const string& from_eco, int bin_mode) {
    const fs::path target = fs::absolute(dir).lexically_normal();
    if (fs::exists(target) && !fs::is_directory(target))
        throw UsageError("MC101", "target is not a directory: " + dir.string());
    if (!fs::exists(target))
        throw UsageError("MC101", "target directory does not exist: " + dir.string());

    const fs::path sidecar = target / ".tddmc";
    if (fs::exists(sidecar / "manifest.json"))
        throw UsageError("MC101", "already adopted: " + (sidecar / "manifest.json").string());

    LayoutGuard guard;
    fs::current_path(target);
    set_layout(make_modern_layout());

    const string eco = adopt_detail::detect_ecosystem(from_eco);
    const adopt_detail::EcosystemPlan plan = adopt_detail::build_plan(eco);

    const auto file_perms = fs::perms::owner_read | fs::perms::owner_write |
                            fs::perms::group_read | fs::perms::others_read;
    const auto exec_perms = file_perms | fs::perms::owner_exec |
                            fs::perms::group_exec | fs::perms::others_exec;

    fs::create_directories(sidecar / "profiles");
    fs::create_directories(sidecar / "tasks");
    fs::create_directories(sidecar / "inventories");
    fs::create_directories(sidecar / "adapters");
    fs::create_directories(sidecar / "run");

    write_file(sidecar / "manifest.json",
               "{\"schema\":1,\"tool\":\"tddmathcheck\",\"version\":\"" TDDMATHCHECK_VERSION
               "\",\"layout\":\"tddmc\"}\n");
    fs::permissions(sidecar / "manifest.json", file_perms, fs::perm_options::replace);
    write_file(sidecar / ".gitignore", "run/\n");
    fs::permissions(sidecar / ".gitignore", file_perms, fs::perm_options::replace);
    write_file(sidecar / "retired.jsonl", "");
    write_file(sidecar / "approvals.jsonl", "");

    if (bin_mode > 0) {
        const fs::path bin_dst = sidecar / "bin/tddmathcheck";
        fs::create_directories(bin_dst.parent_path());
        write_file(bin_dst, read_file("/proc/self/exe"));
        fs::permissions(bin_dst, exec_perms, fs::perm_options::replace);
    }

    // Create placeholder inventory so declared contracts resolve during staging.
    write_json(sidecar / "inventories/unit.json", {{"scope", "unit"}, {"cases", Json::array()}});
    const Json job = adopt_detail::make_task_json(plan);
    write_json(sidecar / "tasks/unit.json", job);

    // Stage and execute once in draft mode to discover cases and top-level suites.
    const fs::path stage = fs::path(layout().draft_dir) / "unit";
    fs::remove_all(stage);
    fs::create_directories(stage);
    const Json inputs = identity(job, stage);
    std::set<string> occupied;
    for (const auto& [fname, h] : inputs.at("files").items()) {
        (void)h;
        occupied.insert(fname);
    }
    WorkspaceLinksGuard links_guard;
    links_guard.stage_links(job, stage, occupied);
    write_file(stage / "task.json", job.dump(2));

    const BuiltinRunOutcome run = run_builtin_runner(job, stage, true);
    links_guard.cleanup();
    prune_staged_inputs(stage, inputs);
    if (!run.parsed) {
        throw UsageError("MC403", "adopt test discovery failed (" + run.reason + "), see " +
                                      (stage / "run.log").string());
    }

    // Aggregate observed cases by explicit [REQ:ID] tags or top-level suite into matrix requirements & inventory.
    std::vector<string> suite_order;
    std::set<string> seen_suites;
    std::set<string> suites_needing_default;
    for (const auto& c : run.observed.cases) {
        const string s = c.suite.empty() ? "default" : c.suite;
        if (seen_suites.insert(s).second) suite_order.push_back(s);
        if (c.spec_ids.empty()) suites_needing_default.insert(s);
    }

    std::set<string> used_suite_reqs;
    std::map<string, string> suite_to_req;
    std::map<string, string> req_suite_name;
    for (const auto& s : suite_order) {
        if (!suites_needing_default.contains(s)) continue;
        const string base = sanitize_req_id(s);
        string req_id = base;
        size_t n = 2;
        while (!used_suite_reqs.insert(req_id).second) req_id = base + "-" + std::to_string(n++);
        suite_to_req[s] = req_id;
        req_suite_name[req_id] = s;
    }

    std::vector<string> req_order;
    std::set<string> req_seen;
    std::map<string, size_t> req_case_count;
    std::vector<InventoryEntry> inv_entries;
    inv_entries.reserve(run.observed.cases.size());
    for (const auto& c : run.observed.cases) {
        std::vector<string> reqs;
        if (!c.spec_ids.empty()) {
            std::set<string> uniq;
            for (const auto& r : c.spec_ids) {
                identifier(r);
                if (uniq.insert(r).second) reqs.push_back(r);
            }
        } else {
            const string s = c.suite.empty() ? "default" : c.suite;
            reqs.push_back(suite_to_req.at(s));
        }
        for (const auto& r : reqs) {
            if (req_seen.insert(r).second) req_order.push_back(r);
            ++req_case_count[r];
        }
        inv_entries.push_back({c.id, std::move(reqs)});
    }

    Json requirements = Json::array();
    Json required_ids = Json::array();
    for (const auto& req_id : req_order) {
        const size_t ncases = req_case_count[req_id];
        const string count_str = cat_str(" (", std::to_string(ncases), ncases == 1 ? " case)" : " cases)");
        const string title = req_suite_name.contains(req_id)
                                 ? cat_str("Suite ", req_suite_name.at(req_id), count_str)
                                 : cat_str("Requirement ", req_id, count_str);
        requirements.push_back({{"id", req_id}, {"title", title}});
        required_ids.push_back(req_id);
    }

    const Json inv_json = make_compact_inventory("unit", inv_entries);
    const Json self_check = evaluate_inventory(inv_json, run.observed, "unit");
    const string check_outcome = self_check.value("outcome", string{});
    if (check_outcome == "invalid-report" || !self_check.value("missing", Json::array()).empty() ||
        !self_check.value("extra", Json::array()).empty() ||
        !self_check.value("rebound", Json::array()).empty()) {
        const string reason = self_check.value("reason", check_outcome);
        throw UsageError("MC207", "adopt inventory self-check failed: " + reason);
    }

    write_json(sidecar / "inventories/unit.json", inv_json);
    const Json matrix_doc = {
        {"schema", 1},
        {"requirements", requirements},
        {"columns", {{"unit", {{"inventory", ".tddmc/inventories/unit.json"}}}}}};
    write_json(sidecar / "matrix.json", matrix_doc);

    // Collect read-only dependency DAG after inventory is written so suite nodes bind to req IDs.
    const DependencyGraph dag = collect_project_dag(eco);
    if (!dag.nodes.empty()) {
        write_json(sidecar / "graph.json", graph_to_json(dag));
    }

    // Leave pins explicitly empty so human review + `approve` freezes the contract.
    const Json local_profile = {
        {"schema", 1},
        {"requires", {{"unit", {{"kind", "tested"}, {"pin", ""}}}}},
        {"matrix", {{"file", ".tddmc/matrix.json"},
                    {"retired", ".tddmc/retired.jsonl"},
                    {"sha256", ""},
                    {"required", required_ids}}}};
    write_json(sidecar / "profiles/local.json", local_profile);
    write_file(sidecar / "prime.txt", prime_text());
    fs::permissions(sidecar / "prime.txt", file_perms, fs::perm_options::replace);

    std::cout << "adopted " << eco << " project into " << (dir == "." ? ".tddmc/" : (dir / ".tddmc/").string()) << '\n'
              << "  task       unit (" << plan.backend << ")\n"
              << "  suites     " << requirements.size()
              << (requirements.size() == 1 ? " requirement, " : " requirements, ") << inv_entries.size()
              << (inv_entries.size() == 1 ? " case drafted\n" : " cases drafted\n");
    if (!dag.nodes.empty()) {
        std::cout << "  dag        " << dag.nodes.size() << " nodes (" << dag.generator << "), acyclic="
                  << (dag.acyclic ? "yes" : "no") << '\n';
    }
    std::cout << "  next       review .tddmc/matrix.json then run:\n"
              << "             " << (dir == "." ? "" : "cd " + dir.string() + " && ")
              << "tddmathcheck approve local --reason \"freeze initial contract\"\n";
    return 0;
}
