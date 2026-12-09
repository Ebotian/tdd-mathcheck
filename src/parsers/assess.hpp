// Generic inventory evaluator mirroring cases.jq semantics with optional spec_ids verification.
#pragma once

#include <algorithm>
#include <map>
#include <set>
#include <vector>

#include "core/inventory.hpp"
#include "parsers/types.hpp"

inline Json make_invalid_assessment(const string& reason) {
    return {{"outcome", "invalid-report"},
            {"reason", reason},
            {"cases", Json::array()},
            {"missing", Json::array()},
            {"extra", Json::array()},
            {"rebound", Json::array()}};
}

inline Json evaluate_inventory(const Json& inventory, const ObservedReport& observed, const string& expected_scope) {
    std::vector<InventoryEntry> inv_entries;
    std::set<string> inv_ids;
    try {
        inv_entries = load_inventory_entries(inventory, expected_scope);
        for (const auto& e : inv_entries) inv_ids.insert(e.id);
    } catch (const std::exception&) {
        return make_invalid_assessment("invalid approved inventory");
    }

    if (observed.scope != expected_scope || (observed.coverage != "complete" && observed.coverage != "partial")) {
        return make_invalid_assessment("invalid scope, coverage or cases");
    }

    std::map<string, ObservedCase> seen;
    for (const auto& c : observed.cases) {
        if (c.id.empty() || (c.status != "passed" && c.status != "failed" && c.status != "skipped")) {
            return make_invalid_assessment("invalid case, requirement binding, status or duplicate ID");
        }
        if (!seen.emplace(c.id, c).second) {
            return make_invalid_assessment("invalid case, requirement binding, status or duplicate ID");
        }
        if (!c.spec_ids.empty()) {
            std::set<string> uniq;
            for (const auto& s : c.spec_ids) {
                if (s.empty() || !uniq.insert(s).second) {
                    return make_invalid_assessment("invalid case, requirement binding, status or duplicate ID");
                }
            }
        }
    }

    std::vector<string> missing;
    std::vector<string> extra;
    Json rebound = Json::array();
    std::map<string, Json> rebound_by_id;

    for (const auto& id : inv_ids) {
        if (!seen.contains(id)) missing.push_back(id);
    }
    for (const auto& [id, c] : seen) {
        (void)c;
        if (!inv_ids.contains(id)) extra.push_back(id);
    }

    Json assessed_cases = Json::array();
    bool any_failed = false;
    bool any_skipped = false;

    for (const auto& item : inv_entries) {
        const string& cid = item.id;
        const Json exp_reqs_json = item.requirements;
        std::vector<string> exp_sorted = item.requirements;
        std::ranges::sort(exp_sorted);

        auto it = seen.find(cid);
        if (it == seen.end()) {
            assessed_cases.push_back({{"id", cid},
                                      {"requirements", exp_reqs_json},
                                      {"message", nullptr},
                                      {"status", "missing"}});
            continue;
        }

        const ObservedCase& actual = it->second;
        bool is_rebound = false;
        if (!actual.spec_ids.empty()) {
            std::vector<string> act_sorted = actual.spec_ids;
            std::ranges::sort(act_sorted);
            if (act_sorted != exp_sorted) {
                is_rebound = true;
                Json r_entry = {{"id", cid}, {"expected", exp_reqs_json}, {"actual", act_sorted}};
                rebound.push_back(r_entry);
                rebound_by_id[cid] = std::move(r_entry);
            }
        }

        string status = is_rebound ? "wrong-binding" : actual.status;
        if (status == "failed") any_failed = true;
        if (status == "skipped") any_skipped = true;
        assessed_cases.push_back({{"id", cid},
                                  {"requirements", exp_reqs_json},
                                  {"message", actual.message.empty() ? Json(nullptr) : Json(actual.message)},
                                  {"status", status}});
    }

    string outcome;
    if (!extra.empty() || !rebound.empty() || (observed.coverage == "complete" && !missing.empty())) {
        outcome = "inventory-mismatch";
    } else if (any_failed) {
        outcome = "counterexample";
    } else if (observed.coverage == "partial") {
        outcome = "partial";
    } else if (any_skipped) {
        outcome = "skipped";
    } else {
        outcome = "tested";
    }

    return {{"coverage", observed.coverage},
            {"missing", missing},
            {"extra", extra},
            {"rebound", rebound},
            {"cases", std::move(assessed_cases)},
            {"outcome", outcome}};
}
