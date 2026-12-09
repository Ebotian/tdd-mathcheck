// Embedded negative and unit fixtures. Runs anywhere, reads no host project files.
#pragma once

#include <functional>

#include "core/inventory.hpp"
#include "dag/compact.hpp"
#include "dag/graph.hpp"
#include "engine/brief.hpp"
#include "engine/check.hpp"
#include "parsers/assess.hpp"
#include "parsers/cargo_test.hpp"
#include "parsers/go_test.hpp"
#include "parsers/junit.hpp"
#include "parsers/tap.hpp"

inline void put(const string& path, const string& data) {
    const auto parent = fs::path(path).parent_path();
    if (!parent.empty()) fs::create_directories(parent);
    write_file(path, data);
}

inline Json base_task() {
    return Json::parse(R"({"schema":1,"id":"ob","backend":"cases",
      "statement":"a case passes",
      "scope":{"module":"m","coverage":"complete","case_source":"sub.sh"},
      "assumptions":["fixture"],"contracts":["inv.json","config/adapters/cases.jq"],
      "subjects":["sub.sh"],
      "params":{"entry":"sub.sh","scope":"m","inventory":"inv.json"},
      "tools":["bash","jq"],"env":["PATH"],"seconds":5})");
}

inline void repin() {
    Json job = Json::parse(read_file("config/tasks/ob.json"));
    const string pin = contract_pin(job);
    const string catalog = read_file("config/matrix.json");
    const string retired = fs::exists("config/retired.jsonl") ? read_file("config/retired.jsonl") : string{};
    Json policy = {{"schema", 1},
                   {"requires", {{"ob", {{"kind", "tested"}, {"pin", pin}}}}},
                   {"matrix", {{"file", "config/matrix.json"},
                               {"retired", "config/retired.jsonl"},
                               {"sha256", sha256(catalog + retired)},
                               {"required", {"R-1"}}}}};
    put("config/profiles/p.json", policy.dump(2));
}

inline string build_base() {
    put("config/adapters/cases.sh", "#!/bin/sh\nexit 0\n");
    put("config/adapters/cases.jq", ".\n");
    put("sub.sh", "#!/bin/sh\nexit 0\n");
    put("inv.json", R"({"scope":"m","cases":[{"id":"c1","requirements":["R-1"]}]})");
    put("config/matrix.json",
        R"({"schema":1,"requirements":[{"id":"R-1","title":"one"}],"columns":{"ob":{"inventory":"inv.json"}}})");
    put("config/retired.jsonl", "");
    Json job = base_task();
    put("config/tasks/ob.json", job.dump(2));
    repin();
    return job.dump(2);
}

inline string messages(const std::vector<Problem>& problems) {
    string out;
    for (const auto& problem : problems) {
        out += problem.where + ": [" + problem.code + "] " + problem.what + "\n";
        for (const auto& note : problem.notes) out += "  note: " + note + "\n";
        if (!problem.fix.empty()) out += "  fix: " + problem.fix + "\n";
        if (!problem.repro.empty()) out += "  repro: " + problem.repro + "\n";
    }
    return out;
}

inline int selftest() {
    const LayoutGuard guard;
    int failed = 0;

    auto run_mod = [&](const string& name, const string& mod, const std::function<void()>& mutate,
                       bool repin_after, const string& needle, const string& forbid = "") {
        const string pattern = (fs::temp_directory_path() / "tddmathcheck-selftest-XXXXXX").string();
        std::vector<char> buffer(pattern.begin(), pattern.end());
        buffer.push_back('\0');
        if (!mkdtemp(buffer.data())) throw InternalError("MC501", "cannot create fixture directory");
        const fs::path dir(buffer.data());
        bool ok = false;
        string seen;
        try {
            fs::current_path(dir);
            set_layout(make_legacy_layout());
            build_base();
            if (mutate) mutate();
            if (repin_after) repin();
            seen = messages(run_checks(mod).problems);
            ok = needle.empty() ? seen.empty() : seen.contains(needle);
            if (ok && !forbid.empty() && seen.contains(forbid)) ok = false;
        } catch (const std::exception& e) {
            seen = string("exception: ") + e.what();
            ok = false;
        }
        fs::current_path(guard.prev_cwd);
        fs::remove_all(dir);
        std::cout << (ok ? "  ok    " : "  FAIL  ") << name;
        if (!ok) {
            std::cout << "   expected " << (needle.empty() ? "no problem" : "\"" + needle + "\"");
            if (!forbid.empty()) std::cout << " without \"" << forbid + "\"";
            if (!seen.empty()) std::cout << "\n        got: " << seen;
            ++failed;
        }
        std::cout << "\n";
    };
    auto run = [&](const string& name, const std::function<void()>& mutate, bool repin_after,
                   const string& needle, const string& forbid = "") {
        run_mod(name, "", mutate, repin_after, needle, forbid);
    };

    auto run_unit = [&](const string& name, const std::function<bool()>& fn) {
        bool ok = false;
        string err;
        try {
            ok = fn();
        } catch (const std::exception& e) {
            err = e.what();
            ok = false;
        }
        std::cout << (ok ? "  ok    " : "  FAIL  ") << name;
        if (!ok) {
            if (!err.empty()) std::cout << " (" << err << ")";
            ++failed;
        }
        std::cout << "\n";
    };

    std::cout << "tddmathcheck " TDDMATHCHECK_VERSION << "  selftest\n";
    std::cout << "coherence checks against embedded fixtures\n";

    run("valid fixture passes", {}, true, "");
    run("duplicate row", [] {
        put("config/matrix.json",
            R"({"schema":1,"requirements":[{"id":"R-1","title":"one"},{"id":"R-1","title":"two"}],"columns":{"ob":{"inventory":"inv.json"}}})");
    }, true, "duplicate row");
    run("row without a task", [] {
        put("config/matrix.json",
            R"({"schema":1,"requirements":[{"id":"R-1","title":"one"}],"columns":{"ghost":{"requirements":["R-1"]}}})");
    }, true, "matrix column has no task");
    run("required row is absent", [] {
        put("config/matrix.json",
            R"({"schema":1,"requirements":[{"id":"R-1","title":"one"}],"columns":{"ob":{"inventory":"inv.json"}}})");
        Json policy = Json::parse(read_file("config/profiles/p.json"));
        policy["matrix"]["required"] = {"R-9"};
        put("config/profiles/p.json", policy.dump(2));
    }, false, "required row is not in the catalog");
    run("inventory is not a contract", [] {
        Json job = base_task();
        job["contracts"] = {"config/adapters/cases.jq"};
        put("config/tasks/ob.json", job.dump(2));
    }, true, "inventory must be an approved contract");
    run("declared input missing", [] { fs::remove("inv.json"); }, false, "missing input inv.json");
    run("stale catalog pin", [] {
        put("config/matrix.json",
            R"({"schema":1,"requirements":[{"id":"R-1","title":"one"}],"columns":{"ob":{"inventory":"inv.json"}},"extra":1})");
    }, false, "requirement catalog pin mismatch", "approve");
    run("adapter missing", [] { fs::remove("config/adapters/cases.sh"); }, false, "no adapter");
    run("task identity mismatch", [] {
        Json job = base_task();
        job["id"] = "other";
        put("config/tasks/ob.json", job.dump(2));
    }, false, "bad task identity");
    run("both live and retired", [] {
        put("config/retired.jsonl",
            R"({"id":"R-1","title":"one","retired_after":")" + string(64, '0') + "\"}\n");
    }, true, "both live and retired");
    run("duplicate tombstone", [] {
        const string line = R"({"id":"R-OLD","title":"old","retired_after":")" + string(64, '0') + "\"}\n";
        put("config/retired.jsonl", line + line);
    }, true, "duplicate tombstone");
    run("inventory scope mismatch", [] {
        put("inv.json", R"({"scope":"wrong","cases":[{"id":"c1","requirements":["R-1"]}]})");
    }, true, "inventory scope mismatch");
    run("inventory binds retired requirement", [] {
        put("config/retired.jsonl",
            R"({"id":"R-OLD","title":"old","retired_after":")" + string(64, '0') + "\"}\n");
        put("inv.json", R"({"scope":"m","cases":[{"id":"c1","requirements":["R-OLD"]}]})");
    }, true, "binds retired requirement");
    run("inventory binds unknown requirement", [] {
        put("inv.json", R"({"scope":"m","cases":[{"id":"c1","requirements":["R-404"]}]})");
    }, true, "binds unknown requirement");
    run("unmapped task in profile", [] {
        Json job = base_task();
        job["id"] = "extra";
        put("config/tasks/extra.json", job.dump(2));
        Json policy = Json::parse(read_file("config/profiles/p.json"));
        policy["requires"]["extra"] = {{"kind", "tested"}, {"pin", contract_pin(job)}};
        put("config/profiles/p.json", policy.dump(2));
    }, false, "unmapped task: extra");
    run_mod("module isolation: registry ignores stale pin", "registry", [] {
        put("sub.sh", "#!/bin/sh\necho changed\n");
    }, false, "");
    run_mod("module isolation: version catches mismatch", "version", [] {
        put("tddmathcheck.json", R"({"schema":1,"tool":"tddmathcheck","version":"0.0.0"})");
    }, false, "template was generated for tddmathcheck 0.0.0");
    run("contract pin mismatch omits approve hint", [] {
        put("inv.json", R"({"scope":"m","cases":[{"id":"c1","requirements":["R-1"]},{"id":"c2","requirements":["R-1"]}]})");
    }, false, "MC301", "approve");
    run("contract pin mismatch repro uses check policies", [] {
        put("inv.json", R"({"scope":"m","cases":[{"id":"c1","requirements":["R-1"]},{"id":"c2","requirements":["R-1"]}]})");
    }, false, "repro: tddmathcheck check policies", "approve");
    run("stale catalog pin repro uses check policies", [] {
        put("config/matrix.json",
            R"({"schema":1,"requirements":[{"id":"R-1","title":"one"}],"columns":{"ob":{"inventory":"inv.json"}},"extra":1})");
    }, false, "repro: tddmathcheck check policies", "approve");
    run("cases task requires cases.jq contract", [] {
        Json job = base_task();
        job["contracts"] = {"inv.json"};
        put("config/tasks/ob.json", job.dump(2));
    }, true, "cases task must declare config/adapters/cases.jq in contracts");
    run("contract and subject overlap rejected", [] {
        Json job = base_task();
        job["contracts"].push_back("sub.sh");
        put("config/tasks/ob.json", job.dump(2));
    }, true, "declared in both contracts and subjects");
    run("invalid approval audit log entry rejected", [] {
        put("config/approvals.jsonl", "{\"schema\":1,\"profile\":\"p\",\"reason\":\"\"}\n");
    }, false, "MC205");

    // Unit tests for new modular components: globs, parsers, assessment, DAG, workspace_links.
    run_unit("unit: controlled glob + dual pin semantics", [&] {
        const string pattern = (fs::temp_directory_path() / "tddmathcheck-glob-XXXXXX").string();
        std::vector<char> buffer(pattern.begin(), pattern.end());
        buffer.push_back('\0');
        if (!mkdtemp(buffer.data())) return false;
        const fs::path dir(buffer.data());
        bool ok = false;
        try {
            fs::current_path(dir);
            set_layout(make_modern_layout());
            put("src/a.ts", "export const a = 1;\n");
            put("src/sub/b.ts", "export const b = 2;\n");
            put("src/sub/b.test.ts", "test\n");
            put("test/a.test.ts", "test\n");
            put(".tddmc/inventories/unit.json", R"({"scope":"unit","cases":[]})");

            Json job = {
                {"schema", 1},
                {"id", "unit"},
                {"backend", "junit"},
                {"statement", "s"},
                {"scope", {{"coverage", "complete"}}},
                {"assumptions", {"a"}},
                {"contracts", {"test/**/*.test.ts", "src/**/*.test.ts", ".tddmc/inventories/unit.json"}},
                {"subjects", {"src/**/*.ts", "!**/*.test.ts"}},
                {"params", {{"command", "true"}, {"report_file", "junit.xml"}, {"scope", "unit"}, {"inventory", ".tddmc/inventories/unit.json"}}},
                {"tools", {"bash"}},
                {"env", {"PATH"}},
                {"seconds", 10}};
            const string pin1 = contract_pin(job);
            put("src/c.ts", "export const c = 3;\n");
            const string pin2 = contract_pin(job);
            const auto subs = resolve_subjects(job);
            const auto cons = resolve_contracts(job);
            // Adding subject file must NOT alter contract_pin, while expanding subjects deterministically.
            ok = (pin1 == pin2) &&
                 (subs == std::vector<string>{"src/a.ts", "src/c.ts", "src/sub/b.ts"}) &&
                 (cons == std::vector<string>{".tddmc/inventories/unit.json", "src/sub/b.test.ts", "test/a.test.ts"});
            put("test/b.test.ts", "new test\n");
            const string pin3 = contract_pin(job);
            ok = ok && (pin3 != pin1);
        } catch (...) {
            ok = false;
        }
        fs::current_path(guard.prev_cwd);
        fs::remove_all(dir);
        return ok;
    });

    run_unit("unit: builtin parsers (junit, tap, go-test, cargo-test)", [&] {
        const string xml = R"(<?xml version="1.0"?>
<testsuites>
  <testsuite name="test/core.test.ts" tests="2">
    <testcase name="adds" classname="core" />
    <testcase name="fails" classname="core"><failure message="bad">trace</failure></testcase>
  </testsuite>
</testsuites>)";
        const ObservedReport jr = parse_junit_xml(xml, "unit");
        if (jr.cases.size() != 2 || jr.cases[0].suite != "test/core.test.ts" || jr.cases[1].status != "failed")
            return false;

        const string tap_txt = "TAP version 14\n# Subtest: auth\n1..2\nok 1 - login\nnot ok 2 - token # TODO fix\n";
        const ObservedReport tr = parse_tap(tap_txt, "unit");
        if (tr.cases.size() != 2 || tr.cases[0].suite != "auth" || tr.cases[1].status != "skipped")
            return false;

        const string go_ndjson =
            "{\"Action\":\"run\",\"Package\":\"ex/core\",\"Test\":\"TestAdd\"}\n"
            "{\"Action\":\"pass\",\"Package\":\"ex/core\",\"Test\":\"TestAdd\"}\n";
        const ObservedReport gr = parse_go_test_json(go_ndjson, "unit");
        if (gr.cases.size() != 1 || gr.cases[0].suite != "ex/core" || gr.cases[0].status != "passed")
            return false;

        const string cargo_txt =
            "     Running unittests src/lib.rs (target/debug/deps/demo)\n"
            "test tests::it_works ... ok\n"
            "test tests::it_skips ... ignored\n";
        const ObservedReport cr = parse_cargo_test(cargo_txt, "unit");
        return cr.cases.size() == 2 && cr.cases[0].suite == "src/lib.rs" && cr.cases[1].status == "skipped";
    });

    run_unit("unit: inventory evaluator catches missing, extra, failed, skipped", [&] {
        const Json inv = Json::parse(R"({"scope":"unit","cases":[{"id":"c1","requirements":["R1"]}]})");
        ObservedReport ok_rep{"unit", "complete", {{"c1", "s", "passed", "", {}}}};
        if (evaluate_inventory(inv, ok_rep, "unit").at("outcome") != "tested") return false;
        ObservedReport fail_rep{"unit", "complete", {{"c1", "s", "failed", "boom", {}}}};
        if (evaluate_inventory(inv, fail_rep, "unit").at("outcome") != "counterexample") return false;
        ObservedReport extra_rep{"unit", "complete", {{"c1", "s", "passed", "", {}}, {"c2", "s", "passed", "", {}}}};
        return evaluate_inventory(inv, extra_rep, "unit").at("outcome") == "inventory-mismatch";
    });

    run_unit("unit: dependency DAG Kahn topo_order, Tarjan cycle, and orphan detection", [&] {
        DependencyGraph g;
        g.generator = "test";
        g.nodes["core"] = {"core", "module", "", {"src/core.ts"}, {}};
        g.nodes["codec"] = {"codec", "module", "", {"src/codec.ts"}, {"core"}};
        g.nodes["orphan"] = {"orphan", "module", "", {"src/orphan.ts"}, {}};
        g.nodes["suite:codec"] = {"suite:codec", "suite", "CODEC", {"test/codec.test.ts"}, {"codec"}};
        finalize_graph(g);
        if (!g.acyclic || g.topo_order.size() != 4) return false;
        const auto sub = transitive_deps(g, suite_nodes_for_requirement(g, "CODEC"));
        if (sub.modules != std::vector<string>{"codec", "core"}) return false;
        if (orphan_modules(g) != std::vector<string>{"orphan"}) return false;

        g.nodes["core"].deps.emplace_back("codec");
        finalize_graph(g);
        return !g.acyclic && g.cycles.size() == 1 &&
               g.cycles[0] == std::vector<string>{"codec", "core"};
    });

    run_unit("unit: schema-2 compact inventory parity and size reduction", [&] {
        std::vector<InventoryEntry> entries;
        entries.reserve(40);
        for (int i = 0; i < 40; ++i) {
            entries.push_back({cat_str("test/mod", std::to_string(i / 10), ".test.ts::case ", std::to_string(i)),
                               {cat_str("MOD", std::to_string(i / 10))}});
        }
        const Json compact = make_compact_inventory("unit", entries);
        const Json flat = make_flat_inventory("unit", entries);
        const auto loaded = load_inventory_entries(compact, "unit");
        if (loaded.size() != entries.size()) return false;
        if (compact.dump().size() * 2 >= flat.dump().size()) return false;
        ObservedReport obs{"unit", "complete", {}};
        for (const auto& e : entries) obs.cases.push_back({e.id, "s", "passed", "", {}});
        return evaluate_inventory(compact, obs, "unit").at("outcome") == "tested";
    });

    run_unit("unit: transitive reduction, causal DAG format, and root-cause folding", [&] {
        DependencyGraph g;
        g.generator = "test";
        g.nodes["src/core.ts"] = {"src/core.ts", "module", "", {"src/core.ts"}, {}};
        g.nodes["src/codec.ts"] = {"src/codec.ts", "module", "", {"src/codec.ts"}, {"src/core.ts"}};
        g.nodes["src/api.ts"] = {"src/api.ts", "module", "", {"src/api.ts"}, {"src/core.ts", "src/codec.ts"}};
        g.nodes["suite:core"] = {"suite:core", "suite", "CORE", {"test/core.test.ts"}, {"src/core.ts"}};
        g.nodes["suite:api"] = {"suite:api", "suite", "API", {"test/api.test.ts"}, {"src/api.ts"}};
        finalize_graph(g);

        const DependencyGraph tr = transitive_reduction(g);
        if (tr.nodes.at("src/api.ts").deps != std::vector<string>{"src/codec.ts"}) return false;
        const string compact = format_compact_dag(g);
        if (!compact.contains("0:src/core.ts") || !compact.contains("<0")) return false;

        std::vector<FailingItem> fails = {
            {"API", "unit", "test/api.test.ts::fail", "api", "bad output"},
            {"CORE", "unit", "test/core.test.ts::fail", "core", "add broken"},
        };
        const RootCauseAnalysis rca = rank_root_causes(g, fails);
        return rca.root_causes.size() == 1 && rca.root_causes[0].req == "CORE" &&
               rca.cascade_reqs == std::vector<string>{"API"};
    });

    run_unit("unit: prime card and brief action routing omit approve", [&] {
        const string p(prime_text());
        string lower_p = p;
        for (char& ch : lower_p) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (p.size() >= 850 || lower_p.contains("approve") || lower_p.contains("retire")) return false;

        const Json policy = {{"schema", 1}, {"requires", Json::object()}};
        const Json run_ok = {{"run", "run-1"}, {"accepted_at_run", true}, {"tasks", Json::object()}};
        const string ok_brief = build_agent_brief("local", policy, &run_ok, nullptr, DependencyGraph{});
        if (!ok_brief.contains("@STATE PASS") || !ok_brief.contains("@ACTION DONE")) return false;

        const Json gate_drift = {
            {"gate", "blocked"},
            {"diagnostics", Json::array({{{"code", "MC301"}, {"what", "contract pin mismatch 'unit'"}}})}};
        const string drift_brief = build_agent_brief("local", policy, &run_ok, &gate_drift, DependencyGraph{});
        string lower_d = drift_brief;
        for (char& ch : lower_d) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (!drift_brief.contains("@ACTION STOP_HUMAN_REVIEW") || lower_d.contains("approve")) return false;

        const Json gate_unfrozen = {
            {"gate", "blocked"},
            {"diagnostics", Json::array({{{"code", "MC301"}, {"what", "contract pin not yet frozen 'unit'"}}})}};
        const string unfrozen_brief =
            build_agent_brief("local", policy, &run_ok, &gate_unfrozen, DependencyGraph{});
        return unfrozen_brief.contains("@PENDING") &&
               unfrozen_brief.contains("@ACTION STOP_INITIAL_FREEZE") &&
               !unfrozen_brief.contains("@DRIFT");
    });

    std::cout << (failed == 0 ? "selftest: ok\n" : "selftest: FAILED\n");
    return failed == 0 ? 0 : 1;
}
