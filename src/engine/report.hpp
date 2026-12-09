// Projections of one evidence run: merged report view, trace with DAG subgraph, and graph CLI.
#pragma once

#include <iomanip>
#include <set>
#include <vector>

#include "dag/collectors.hpp"
#include "dag/compact.hpp"

inline Json report_view(const Json& run, const string& profile, int status) {
    const bool accepted = run.value("accepted_at_run", false);
    Json tasks = Json::array();
    Json case_groups = Json::array();
    Json problems = Json::array();
    size_t accepted_count = 0;
    for (const auto& [key, value] : run.at("tasks").items()) {
        tasks.push_back({{"id", key},
                         {"outcome", value.value("outcome", "unknown")},
                         {"source", value.value("source", "unknown")},
                         {"scope", value.value("scope", Json::object())},
                         {"reason", value.contains("reason") ? value.at("reason") : Json(nullptr)},
                         {"observed_at", value.contains("observed_unix")
                                             ? Json(iso_time(value.at("observed_unix").get<long long>()))
                                             : Json(nullptr)},
                         {"origin", value.contains("origin") ? value.at("origin") : Json(nullptr)}});
        if (is_inventory_backend(value.value("backend", string{})))
            case_groups.push_back({{"id", key},
                                   {"outcome", value.value("outcome", "unknown")},
                                   {"assessment", value.contains("assessment") ? value.at("assessment") : Json(nullptr)}});
        if (value.value("accepted_at_run", false)) ++accepted_count;
        else problems.push_back(key + " - " + value.value("outcome", "unknown"));
    }
    const Json matrix = run.contains("matrix") ? run.at("matrix") : Json(nullptr);
    if (matrix.is_object()) {
        if (matrix.contains("error")) problems.push_back(matrix.at("error"));
        if (matrix.contains("gaps"))
            for (const auto& gap : matrix.at("gaps")) problems.push_back("Required row: " + gap.get<string>());
    }
    if (accepted && status != 0) problems.push_back("Evidence changed since execution; run verification again.");
    Json out = {{"meta", {{"profile", profile}, {"run", run.value("run", "?")}}},
                {"gate", (accepted && status == 0) ? "passed" : "blocked"},
                {"counts", {{"total", tasks.size()}, {"accepted", accepted_count}}},
                {"case_groups", case_groups},
                {"matrix", matrix},
                {"tasks", tasks},
                {"problems", problems}};
    if (run.contains("graph")) out["graph"] = run.at("graph");
    return out;
}

inline int publish_report(const string& profile, int status) {
    const fs::path runs = runs_dir();
    fs::path pointer = runs / ("latest-" + profile);
    Json view;
    if (fs::exists(pointer)) {
        const string run_id = trim_newlines(read_file(pointer));
        const fs::path dir = runs / run_id;
        const fs::path file = dir / "report.json";
        if (fs::exists(file)) view = report_view(Json::parse(read_file(file)), profile, status);
    }
    if (view.is_null())
        view = {{"meta", {{"profile", profile}, {"run", "incomplete"}}},
                {"gate", "blocked"},
                {"counts", {{"accepted", 0}, {"total", 0}}},
                {"problems", {"No completed run. See terminal diagnostics."}},
                {"matrix", nullptr},
                {"case_groups", Json::array()},
                {"tasks", Json::array()}};
    const fs::path out = layout().merged_report;
    const fs::path tmp = layout().merged_report + ".tmp";
    if (!out.parent_path().empty()) fs::create_directories(out.parent_path());
    write_file(tmp, view.dump(2) + "\n");
    fs::rename(tmp, out);
    return 0;
}

inline DependencyGraph load_trace_dag(const Json& run) {
    if (run.contains("graph") && run.at("graph").is_object()) {
        return graph_from_json(run.at("graph"));
    }
    if (fs::exists(layout().graph_file)) {
        return graph_from_json(load_doc(layout().graph_file));
    }
    return DependencyGraph{};
}

inline int trace(const string& profile, const string& id, bool json_out, bool agent_mode = false) {
    const fs::path runs = runs_dir();
    const fs::path pointer = runs / ("latest-" + profile);
    if (!fs::exists(pointer)) {
        emit_diagnostic(std::cerr,
                        {"MC401",
                         "tddmathcheck",
                         "",
                         "no verification run for profile '" + profile + "'",
                         {},
                         "tddmathcheck verify " + profile,
                         id.empty() ? ("tddmathcheck trace " + profile)
                                    : cat_str("tddmathcheck trace ", profile, " ", id)});
        return 2;
    }
    string run_id = trim_newlines(read_file(pointer));
    const fs::path dir = runs / run_id;
    if (!fs::exists(dir / "report.json"))
        throw UsageError("MC401", "incomplete verification run '" + run_id + "'");
    const Json run = Json::parse(read_file(dir / "report.json"));
    if (!run.contains("matrix")) throw UsageError("MC202", "no matrix configured in run report");
    const Json& matrix = run.at("matrix");
    if (matrix.contains("error")) throw UsageError("MC405", matrix.at("error").get<string>());

    const DependencyGraph dag = load_trace_dag(run);

    auto origin = [&](const string& key) -> Json {
        const auto& value = run.at("tasks").at(key);
        return value.contains("origin") ? value.at("origin") : Json(nullptr);
    };

    Json out;
    if (id.empty()) {
        Json rows = Json::object();
        for (const auto& [key, row] : matrix.at("rows").items()) rows[key] = row.at("state");
        out = {{"profile", profile},
               {"run", run.value("run", "?")},
               {"accepted_at_run", run.value("accepted_at_run", false)},
               {"required_gaps", matrix.value("gaps", Json::array())},
               {"rows", rows}};
        if (!dag.nodes.empty()) {
            out["dag"] = {{"acyclic", dag.acyclic}, {"topo_order", dag.topo_order}};
        }
        if (json_out) {
            std::cout << out.dump(2) << '\n';
            return 0;
        }
        if (agent_mode) {
            std::cout << "@TRACE profile=" << profile << " run=" << run.value("run", "?")
                      << " accepted=" << (run.value("accepted_at_run", false) ? "yes" : "no") << '\n';
            for (const auto& [key, st] : rows.items()) {
                std::cout << "@ROW   " << key << "=" << st.get<string>() << '\n';
            }
            return 0;
        }
        std::cout << "profile   " << profile << '\n'
                  << "run       " << run.value("run", "?") << '\n'
                  << "accepted  " << (run.value("accepted_at_run", false) ? "yes" : "no") << '\n'
                  << "gaps      " << (out.at("required_gaps").empty() ? "none" : join_string_array(out.at("required_gaps")))
                  << "\n\n"
                  << "rows\n";
        for (const auto& [key, st] : rows.items())
            std::cout << "  " << std::left << std::setw(14) << key << st.get<string>() << '\n';
        std::cout << std::right;
        return 0;
    }

    if (matrix.at("rows").contains(id)) {
        const Json row = matrix.at("rows").at(id);
        Json edges = Json::array();
        for (const auto& edge : row.at("edges")) {
            Json enriched = edge;
            enriched["evidence"] = origin(edge.at("task").get<string>());
            edges.push_back(enriched);
        }
        out = {{"edges", edges},
               {"required", row.value("required", false)},
               {"state", row.at("state")},
               {"title", row.at("title")}};
        if (!dag.nodes.empty()) {
            const auto starts = suite_nodes_for_requirement(dag, id);
            const GraphSubgraph sub = transitive_deps(dag, starts);
            out["dag_modules"] = sub.modules;
            out["dag_files"] = sub.files;
        }
        if (json_out) {
            std::cout << out.dump(2) << '\n';
            return 0;
        }
        if (agent_mode) {
            std::cout << "@REQ   " << id << " state=" << row.at("state").get<string>()
                      << " required=" << (row.value("required", false) ? "yes" : "no") << '\n';
            if (out.contains("dag_files") && !out.at("dag_files").empty()) {
                std::cout << "@RW    " << join_string_array(out.at("dag_files")) << '\n';
            }
            for (const auto& e : edges) {
                if (e.at("state") == "supported") continue;
                std::cout << "@EDGE  task=" << e.at("task").get<string>()
                          << " case=" << e.value("case", string("-"))
                          << " state=" << e.at("state").get<string>() << '\n';
            }
            return 0;
        }
        std::cout << "requirement  " << id << '\n'
                  << "state        " << row.at("state").get<string>() << '\n'
                  << "required     " << (row.value("required", false) ? "yes" : "no") << '\n'
                  << "title        " << row.at("title").get<string>() << '\n';
        if (out.contains("dag_modules") && !out.at("dag_modules").empty()) {
            std::cout << "dag_modules  " << join_string_array(out.at("dag_modules")) << '\n'
                      << "dag_files    " << join_string_array(out.at("dag_files")) << '\n';
        }
        std::cout << "edges\n";
        if (edges.empty()) {
            std::cout << "  none\n";
        } else {
            for (const auto& e : edges) {
                std::cout << "  task=" << e.at("task").get<string>();
                if (e.contains("case") && e.at("case").is_string())
                    std::cout << "  case=" << e.at("case").get<string>();
                std::cout << "  state=" << e.at("state").get<string>();
                if (e.contains("evidence") && e.at("evidence").is_string())
                    std::cout << "  evidence=" << e.at("evidence").get<string>();
                std::cout << '\n';
            }
        }
        return 0;
    }

    if (matrix.at("columns").contains(id)) {
        out = matrix.at("columns").at(id);
        out["origin"] = origin(id);
        const auto& value = run.at("tasks").at(id);
        out["observed_unix"] = value.contains("observed_unix") ? value.at("observed_unix") : Json(nullptr);
        out["assessment"] = value.contains("assessment") ? value.at("assessment") : Json(nullptr);
        if (!dag.nodes.empty()) {
            std::set<string> req_set;
            for (const auto& e : out.at("edges")) req_set.insert(e.at("requirement").get<string>());
            std::vector<string> starts;
            for (const auto& req_id : req_set) {
                auto s = suite_nodes_for_requirement(dag, req_id);
                starts.insert(starts.end(), s.begin(), s.end());
            }
            const GraphSubgraph sub = transitive_deps(dag, starts);
            out["dag_modules"] = sub.modules;
            out["dag_files"] = sub.files;
        }
        if (json_out) {
            std::cout << out.dump(2) << '\n';
            return 0;
        }
        if (agent_mode) {
            std::cout << "@TASK  " << id << " outcome=" << out.at("outcome").get<string>() << '\n';
            if (out.contains("dag_files") && !out.at("dag_files").empty()) {
                std::cout << "@RW    " << join_string_array(out.at("dag_files")) << '\n';
            }
            return 0;
        }
        std::cout << "task      " << id << '\n'
                  << "method    " << out.at("method").get<string>() << '\n'
                  << "active    " << (out.value("active", false) ? "yes" : "no") << '\n'
                  << "outcome   " << out.at("outcome").get<string>() << '\n'
                  << "origin    " << (out.at("origin").is_string() ? out.at("origin").get<string>() : string("none")) << '\n';
        if (out.contains("dag_modules") && !out.at("dag_modules").empty()) {
            std::cout << "dag_modules  " << join_string_array(out.at("dag_modules")) << '\n';
        }
        std::cout << "edges\n";
        if (out.at("edges").empty()) {
            std::cout << "  none\n";
        } else {
            for (const auto& e : out.at("edges")) {
                std::cout << "  requirement=" << e.at("requirement").get<string>();
                if (e.contains("case") && e.at("case").is_string())
                    std::cout << "  case=" << e.at("case").get<string>();
                std::cout << "  state=" << e.at("state").get<string>() << '\n';
            }
        }
        return 0;
    }

    throw UsageError("MC101", "unknown requirement or task: " + id);
}

inline int graph_cli(bool refresh, bool json_out, bool agent_mode = false) {
    DependencyGraph g;
    if (refresh || !fs::exists(layout().graph_file)) {
        g = collect_project_dag();
        if (refresh && !g.nodes.empty()) {
            fs::create_directories(fs::path(layout().graph_file).parent_path());
            write_json(layout().graph_file, graph_to_json(g));
        }
    } else {
        g = graph_from_json(load_doc(layout().graph_file));
    }

    const Json j = graph_to_json(g);
    if (json_out) {
        std::cout << j.dump(2) << '\n';
        return 0;
    }
    if (agent_mode) {
        std::cout << "@GRAPH acyclic=" << (g.acyclic ? "yes" : "no") << " nodes=" << g.nodes.size()
                  << " generator=" << (g.generator.empty() ? "none" : g.generator) << '\n';
        if (!g.nodes.empty()) std::cout << "@DAG   " << format_compact_dag(g) << '\n';
        if (!g.cycles.empty()) {
            std::cout << "@CYCLE ";
            for (size_t i = 0; i < g.cycles.front().size(); ++i) {
                if (i > 0) std::cout << " -> ";
                std::cout << g.cycles.front()[i];
            }
            std::cout << '\n';
        }
        return 0;
    }
    std::cout << "generator   " << (g.generator.empty() ? "none" : g.generator) << '\n'
              << "acyclic     " << (g.acyclic ? "yes" : "no") << '\n'
              << "nodes       " << g.nodes.size() << '\n'
              << "topo_order  " << join_string_array(j.at("topo_order")) << '\n';
    if (!g.cycles.empty()) {
        std::cout << "cycles\n";
        for (const auto& c : g.cycles) {
            std::cout << "  ";
            for (size_t i = 0; i < c.size(); ++i) std::cout << (i ? " -> " : "") << c[i];
            std::cout << '\n';
        }
    }
    const auto orphans = orphan_modules(g);
    if (!orphans.empty()) {
        std::cout << "orphans     ";
        for (size_t i = 0; i < orphans.size(); ++i) std::cout << (i ? ", " : "") << orphans[i];
        std::cout << '\n';
    }
    return 0;
}
