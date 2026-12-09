// Transitive reduction, causal-mask integer DAG encoding, and root-cause failure ranking.
#pragma once

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "dag/graph.hpp"

struct FailingItem {
    string req;
    string task;
    string case_id;
    string suite;
    string message;
};

struct RootCauseAnalysis {
    std::vector<FailingItem> root_causes;
    std::vector<string> cascade_reqs;
    std::map<string, std::vector<string>> cascade_by_root;
};

inline DependencyGraph transitive_reduction(const DependencyGraph& g) {
    DependencyGraph out = g;
    std::map<string, size_t> cycle_group;
    for (size_t i = 0; i < g.cycles.size(); ++i) {
        for (const auto& id : g.cycles[i]) cycle_group[id] = i;
    }
    auto same_cycle = [&](const string& a, const string& b) {
        return cycle_group.contains(a) && cycle_group.contains(b) && cycle_group.at(a) == cycle_group.at(b);
    };

    for (auto& [u, node] : out.nodes) {
        std::vector<string> kept;
        for (const auto& w : node.deps) {
            if (u == w || same_cycle(u, w)) {
                kept.push_back(w);
                continue;
            }
            // Check if w is reachable from u via any other direct dependency v != w.
            std::set<string> visited;
            std::vector<string> queue;
            for (const auto& v : node.deps) {
                if (v != w && g.nodes.contains(v) && visited.insert(v).second) queue.push_back(v);
            }
            bool reachable_indirectly = false;
            for (size_t qi = 0; qi < queue.size() && !reachable_indirectly; ++qi) {
                const string& cur = queue[qi];
                if (cur == w) {
                    reachable_indirectly = true;
                    break;
                }
                for (const auto& nxt : g.nodes.at(cur).deps) {
                    if (g.nodes.contains(nxt) && visited.insert(nxt).second) queue.push_back(nxt);
                }
            }
            if (!reachable_indirectly) kept.push_back(w);
        }
        node.deps = std::move(kept);
    }
    finalize_graph(out);
    return out;
}

inline std::vector<string> compact_dag_lines(const DependencyGraph& g,
                                             const std::set<string>& node_filter = {}) {
    if (g.nodes.empty()) return {};
    const DependencyGraph tr = transitive_reduction(g);

    std::vector<string> ordered;
    std::set<string> seen;
    for (const auto& id : tr.topo_order) {
        if (node_filter.empty() || node_filter.contains(id)) {
            ordered.push_back(id);
            seen.insert(id);
        }
    }
    for (const auto& [id, node] : tr.nodes) {
        (void)node;
        if (!seen.contains(id) && (node_filter.empty() || node_filter.contains(id))) {
            ordered.push_back(id);
            seen.insert(id);
        }
    }

    std::map<string, size_t> idx_of;
    for (size_t i = 0; i < ordered.size(); ++i) idx_of[ordered[i]] = i;

    std::vector<string> tokens;
    tokens.reserve(ordered.size());
    for (size_t i = 0; i < ordered.size(); ++i) {
        const auto& node = tr.nodes.at(ordered[i]);
        string tok = cat_str(std::to_string(i), ":", ordered[i]);
        if (node.kind == "suite" && !node.requirement.empty()) {
            tok += cat_str("[", node.requirement, "]");
        }
        std::vector<size_t> dep_idxs;
        for (const auto& d : node.deps) {
            if (idx_of.contains(d)) dep_idxs.push_back(idx_of.at(d));
        }
        std::ranges::sort(dep_idxs);
        if (!dep_idxs.empty()) {
            tok += '<';
            for (size_t k = 0; k < dep_idxs.size(); ++k) {
                if (k > 0) tok += ',';
                tok += std::to_string(dep_idxs[k]);
            }
        }
        tokens.push_back(std::move(tok));
    }
    return tokens;
}

inline string format_compact_dag(const DependencyGraph& g, const std::set<string>& node_filter = {}) {
    const auto tokens = compact_dag_lines(g, node_filter);
    string out;
    for (size_t i = 0; i < tokens.size(); ++i) {
        if (i > 0) out += " | ";
        out += tokens[i];
    }
    return out;
}

inline RootCauseAnalysis rank_root_causes(const DependencyGraph& g, const std::vector<FailingItem>& failures) {
    RootCauseAnalysis res;
    if (failures.empty()) return res;
    if (g.nodes.empty()) {
        res.root_causes = failures;
        return res;
    }

    std::map<string, size_t> rank_of;
    for (size_t i = 0; i < g.topo_order.size(); ++i) rank_of[g.topo_order[i]] = i;
    const size_t max_rank = g.topo_order.size() + 1;

    struct FailureInfo {
        std::set<string> direct_mods;
        std::set<string> trans_mods;
        size_t min_rank = 0;
    };
    std::vector<FailureInfo> infos(failures.size());

    for (size_t i = 0; i < failures.size(); ++i) {
        const auto& f = failures[i];
        std::vector<string> suites = f.req.empty() ? std::vector<string>{}
                                                 : suite_nodes_for_requirement(g, f.req);
        if (suites.empty() && !f.suite.empty()) {
            const string cand = "suite:" + f.suite;
            if (g.nodes.contains(cand)) suites.push_back(cand);
        }
        for (const auto& sn : suites) {
            if (!g.nodes.contains(sn)) continue;
            for (const auto& d : g.nodes.at(sn).deps) {
                if (g.nodes.contains(d) && g.nodes.at(d).kind == "module") infos[i].direct_mods.insert(d);
            }
        }
        const GraphSubgraph sub = transitive_deps(g, suites);
        infos[i].trans_mods.insert(sub.modules.begin(), sub.modules.end());
        size_t best = max_rank;
        for (const auto& m : infos[i].direct_mods) {
            if (rank_of.contains(m)) best = std::min(best, rank_of.at(m));
        }
        if (best == max_rank) {
            for (const auto& m : infos[i].trans_mods) {
                if (rank_of.contains(m)) best = std::min(best, rank_of.at(m));
            }
        }
        infos[i].min_rank = best;
    }

    std::vector<int> caused_by(failures.size(), -1);
    for (size_t b = 0; b < failures.size(); ++b) {
        if (infos[b].trans_mods.empty()) continue;
        for (size_t a = 0; a < failures.size(); ++a) {
            if (a == b || infos[a].direct_mods.empty()) continue;
            if (failures[a].req == failures[b].req && !failures[a].req.empty()) continue;
            if (infos[a].min_rank >= infos[b].min_rank) continue;
            const bool subset = std::ranges::all_of(infos[a].direct_mods, [&](const string& m) {
                return infos[b].trans_mods.contains(m);
            });
            if (subset && (caused_by[b] < 0 || infos[a].min_rank < infos[static_cast<size_t>(caused_by[b])].min_rank)) {
                caused_by[b] = static_cast<int>(a);
            }
        }
    }

    std::vector<size_t> root_idxs;
    std::set<string> cascade_set;
    for (size_t i = 0; i < failures.size(); ++i) {
        if (caused_by[i] < 0) {
            root_idxs.push_back(i);
        } else {
            const string& root_req = failures[static_cast<size_t>(caused_by[i])].req;
            const string& cas_req = failures[i].req;
            if (!cas_req.empty()) {
                cascade_set.insert(cas_req);
                if (!root_req.empty()) res.cascade_by_root[root_req].push_back(cas_req);
            }
        }
    }

    std::ranges::sort(root_idxs, [&](size_t a, size_t b) {
        if (infos[a].min_rank != infos[b].min_rank) return infos[a].min_rank < infos[b].min_rank;
        if (failures[a].req != failures[b].req) return failures[a].req < failures[b].req;
        return failures[a].case_id < failures[b].case_id;
    });

    for (const size_t idx : root_idxs) res.root_causes.push_back(failures[idx]);
    res.cascade_reqs.assign(cascade_set.begin(), cascade_set.end());
    return res;
}
