// Dependency DAG model, deterministic Kahn topological sort, Tarjan SCC cycles, and impact queries.
#pragma once

#include <algorithm>
#include <map>
#include <set>
#include <stack>
#include <string>
#include <utility>
#include <vector>

#include "core/io.hpp"

struct GraphNode {
    string id;
    string kind = "module";  // "module" | "suite"
    string requirement;      // populated for suite nodes when bound
    std::vector<string> files;
    std::vector<string> deps;
};

struct DependencyGraph {
    string generator;
    bool acyclic = true;
    std::vector<string> topo_order;
    std::vector<std::vector<string>> cycles;
    std::map<string, GraphNode> nodes;
};

struct GraphSubgraph {
    std::vector<string> modules;
    std::vector<string> files;
};

struct GraphDiff {
    std::vector<string> added_nodes;
    std::vector<string> removed_nodes;
    std::vector<std::pair<string, string>> added_edges;
    std::vector<std::pair<string, string>> removed_edges;
    std::vector<std::vector<string>> new_cycles;

    [[nodiscard]] bool empty() const {
        return added_nodes.empty() && removed_nodes.empty() &&
               added_edges.empty() && removed_edges.empty() && new_cycles.empty();
    }
};

inline void finalize_graph(DependencyGraph& g) {
    // Normalize node fields and filter edges to known nodes.
    for (auto& [id, node] : g.nodes) {
        node.id = id;
        std::set<string> uniq_files(node.files.begin(), node.files.end());
        node.files.assign(uniq_files.begin(), uniq_files.end());

        std::set<string> uniq_deps;
        for (const auto& d : node.deps) {
            if (g.nodes.contains(d)) uniq_deps.insert(d);
        }
        node.deps.assign(uniq_deps.begin(), uniq_deps.end());
    }

    // Deterministic Kahn topological sort: dependencies appear before dependents.
    std::map<string, size_t> in_degree;
    std::map<string, std::vector<string>> dependents;
    for (const auto& [id, node] : g.nodes) {
        in_degree[id] = node.deps.size();
        for (const auto& dep : node.deps) {
            dependents[dep].push_back(id);
        }
    }

    std::set<string> ready;
    for (const auto& [id, deg] : in_degree) {
        if (deg == 0) ready.insert(id);
    }

    g.topo_order.clear();
    while (!ready.empty()) {
        const string cur = *ready.begin();
        ready.erase(ready.begin());
        g.topo_order.push_back(cur);
        for (const auto& nxt : dependents[cur]) {
            if (--in_degree[nxt] == 0) ready.insert(nxt);
        }
    }

    // Iterative Tarjan SCC for deterministic cycle reporting.
    g.cycles.clear();
    std::map<string, int> index_of;
    std::map<string, int> lowlink;
    std::set<string> on_stack;
    std::vector<string> scc_stack;
    int next_index = 0;

    struct Frame {
        string v;
        size_t dep_idx = 0;
    };

    for (const auto& [root_id, root_node] : g.nodes) {
        (void)root_node;
        if (index_of.contains(root_id)) continue;

        std::vector<Frame> call_stack;
        index_of[root_id] = lowlink[root_id] = next_index++;
        scc_stack.push_back(root_id);
        on_stack.insert(root_id);
        call_stack.push_back({root_id, 0});

        while (!call_stack.empty()) {
            Frame& top = call_stack.back();
            const auto& deps = g.nodes.at(top.v).deps;
            if (top.dep_idx < deps.size()) {
                const string& w = deps[top.dep_idx++];
                if (!index_of.contains(w)) {
                    index_of[w] = lowlink[w] = next_index++;
                    scc_stack.push_back(w);
                    on_stack.insert(w);
                    call_stack.push_back({w, 0});
                } else if (on_stack.contains(w)) {
                    lowlink[top.v] = std::min(lowlink[top.v], index_of[w]);
                }
                continue;
            }

            const string v = top.v;
            call_stack.pop_back();
            if (!call_stack.empty()) {
                const string& parent = call_stack.back().v;
                lowlink[parent] = std::min(lowlink[parent], lowlink[v]);
            }

            if (lowlink[v] == index_of[v]) {
                std::vector<string> scc;
                while (true) {
                    const string w = scc_stack.back();
                    scc_stack.pop_back();
                    on_stack.erase(w);
                    scc.push_back(w);
                    if (w == v) break;
                }
                bool self_loop = false;
                if (scc.size() == 1) {
                    const auto& self_deps = g.nodes.at(scc[0]).deps;
                    self_loop = std::ranges::find(self_deps, scc[0]) != self_deps.end();
                }
                if (scc.size() > 1 || self_loop) {
                    std::ranges::sort(scc);
                    g.cycles.push_back(std::move(scc));
                }
            }
        }
    }
    std::ranges::sort(g.cycles);
    g.acyclic = g.cycles.empty();
}

inline GraphSubgraph transitive_deps(const DependencyGraph& g, const std::vector<string>& start_ids) {
    std::set<string> visited;
    std::vector<string> queue;
    for (const auto& id : start_ids) {
        if (g.nodes.contains(id) && visited.insert(id).second) queue.push_back(id);
    }
    for (size_t i = 0; i < queue.size(); ++i) {
        const auto& cur = queue[i];
        for (const auto& dep : g.nodes.at(cur).deps) {
            if (g.nodes.contains(dep) && visited.insert(dep).second) queue.push_back(dep);
        }
    }

    std::set<string> modules;
    std::set<string> files;
    for (const auto& id : visited) {
        const auto& node = g.nodes.at(id);
        if (node.kind == "module") {
            modules.insert(id);
            files.insert(node.files.begin(), node.files.end());
        }
    }
    return {{modules.begin(), modules.end()}, {files.begin(), files.end()}};
}

inline std::vector<string> reverse_affected(const DependencyGraph& g, const std::vector<string>& changed_ids) {
    std::map<string, std::vector<string>> rev;
    for (const auto& [id, node] : g.nodes) {
        for (const auto& dep : node.deps) rev[dep].push_back(id);
    }
    std::set<string> visited;
    std::vector<string> queue;
    for (const auto& id : changed_ids) {
        if (g.nodes.contains(id) && visited.insert(id).second) queue.push_back(id);
    }
    for (size_t i = 0; i < queue.size(); ++i) {
        for (const auto& up : rev[queue[i]]) {
            if (visited.insert(up).second) queue.push_back(up);
        }
    }
    return {visited.begin(), visited.end()};
}

inline std::vector<string> orphan_modules(const DependencyGraph& g) {
    std::vector<string> suites;
    for (const auto& [id, node] : g.nodes) {
        if (node.kind == "suite") suites.push_back(id);
    }
    const GraphSubgraph covered = transitive_deps(g, suites);
    const std::set<string> cov_set(covered.modules.begin(), covered.modules.end());
    std::vector<string> orphans;
    for (const auto& [id, node] : g.nodes) {
        if (node.kind == "module" && !cov_set.contains(id)) orphans.push_back(id);
    }
    return orphans;
}

inline GraphDiff diff_graphs(const DependencyGraph& baseline, const DependencyGraph& current) {
    GraphDiff diff;
    for (const auto& [id, node] : current.nodes) {
        (void)node;
        if (!baseline.nodes.contains(id)) diff.added_nodes.push_back(id);
    }
    for (const auto& [id, node] : baseline.nodes) {
        (void)node;
        if (!current.nodes.contains(id)) diff.removed_nodes.push_back(id);
    }
    std::set<std::pair<string, string>> base_edges, cur_edges;
    for (const auto& [id, node] : baseline.nodes) {
        for (const auto& d : node.deps) base_edges.emplace(id, d);
    }
    for (const auto& [id, node] : current.nodes) {
        for (const auto& d : node.deps) cur_edges.emplace(id, d);
    }
    for (const auto& e : cur_edges) {
        if (!base_edges.contains(e)) diff.added_edges.push_back(e);
    }
    for (const auto& e : base_edges) {
        if (!cur_edges.contains(e)) diff.removed_edges.push_back(e);
    }
    std::set<std::vector<string>> base_cycles(baseline.cycles.begin(), baseline.cycles.end());
    for (const auto& c : current.cycles) {
        if (!base_cycles.contains(c)) diff.new_cycles.push_back(c);
    }
    return diff;
}

inline Json graph_to_json(const DependencyGraph& g) {
    Json nodes_json = Json::object();
    for (const auto& [id, node] : g.nodes) {
        Json nj = {{"kind", node.kind}, {"files", node.files}, {"deps", node.deps}};
        if (!node.requirement.empty()) nj["requirement"] = node.requirement;
        nodes_json[id] = std::move(nj);
    }
    return {{"schema", 1},
            {"generator", g.generator},
            {"acyclic", g.acyclic},
            {"topo_order", g.topo_order},
            {"cycles", g.cycles},
            {"orphans", orphan_modules(g)},
            {"nodes", std::move(nodes_json)}};
}

inline DependencyGraph graph_from_json(const Json& j) {
    DependencyGraph g;
    g.generator = j.value("generator", string{});
    if (j.contains("nodes") && j.at("nodes").is_object()) {
        for (const auto& [id, nj] : j.at("nodes").items()) {
            GraphNode node;
            node.id = id;
            node.kind = nj.value("kind", string("module"));
            node.requirement = nj.value("requirement", string{});
            if (nj.contains("files") && nj.at("files").is_array()) {
                for (const auto& f : nj.at("files")) node.files.push_back(f.get<string>());
            }
            if (nj.contains("deps") && nj.at("deps").is_array()) {
                for (const auto& d : nj.at("deps")) node.deps.push_back(d.get<string>());
            }
            g.nodes[id] = std::move(node);
        }
    }
    finalize_graph(g);
    return g;
}

inline std::vector<string> suite_nodes_for_requirement(const DependencyGraph& g, const string& req_id) {
    std::vector<string> ids;
    for (const auto& [id, node] : g.nodes) {
        if (node.kind == "suite" && node.requirement == req_id) ids.push_back(id);
    }
    return ids;
}
