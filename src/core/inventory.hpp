// Compact schema-2 inventory (grouped by top-level suite) with schema-1 backward compatibility.
#pragma once

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "core/io.hpp"

struct InventoryEntry {
    string id;
    std::vector<string> requirements;
};

inline std::vector<InventoryEntry> load_inventory_entries(const Json& inv, const string& expected_scope) {
    if (!inv.is_object() || inv.value("scope", string{}) != expected_scope) {
        throw UsageError("MC207", "invalid inventory scope");
    }

    std::vector<InventoryEntry> entries;
    std::set<string> seen_ids;

    auto add_entry = [&](const string& cid, const Json& req_arr) {
        if (cid.empty()) throw UsageError("MC207", "empty case id");
        if (!seen_ids.insert(cid).second) throw UsageError("MC207", "duplicate case id: " + cid);
        auto reqs = distinct_names(req_arr);
        if (reqs.empty()) throw UsageError("MC207", "case has empty requirements: " + cid);
        entries.push_back({cid, {reqs.begin(), reqs.end()}});
    };

    if (inv.value("schema", 1) == 2) {
        if (!inv.contains("suites") || !inv.at("suites").is_object()) {
            throw UsageError("MC207", "schema-2 inventory requires suites object");
        }
        for (const auto& [suite_name, group] : inv.at("suites").items()) {
            if (!group.is_object() || !group.contains("req") || !group.contains("cases") ||
                !group.at("cases").is_array()) {
                throw UsageError("MC207", "invalid suite group in inventory: " + suite_name);
            }
            if (group.contains("entry")) {
                if (!group.at("entry").is_array()) {
                    throw UsageError("MC207", "suite entry must be an array: " + suite_name);
                }
                for (const auto& ep : group.at("entry")) {
                    relative_file(ep.get<string>());
                }
            }
            const auto reqs = distinct_names(group.at("req"));
            if (reqs.empty()) throw UsageError("MC207", "suite has empty requirements: " + suite_name);
            const std::vector<string> req_vec(reqs.begin(), reqs.end());
            for (const auto& c : group.at("cases")) {
                const string cname = c.get<string>();
                if (cname.empty()) throw UsageError("MC207", "empty case name in suite: " + suite_name);
                const string full_id = cat_str(suite_name, "::", cname);
                if (!seen_ids.insert(full_id).second) {
                    throw UsageError("MC207", "duplicate case id: " + full_id);
                }
                entries.push_back({full_id, req_vec});
            }
        }
        if (inv.contains("overrides")) {
            if (!inv.at("overrides").is_array()) {
                throw UsageError("MC207", "overrides must be an array");
            }
            for (const auto& item : inv.at("overrides")) {
                if (!item.is_object()) throw UsageError("MC207", "invalid override entry");
                const Json& req_arr = item.contains("req") ? item.at("req") : item.at("requirements");
                add_entry(item.at("id").get<string>(), req_arr);
            }
        }
        return entries;
    }

    if (!inv.contains("cases") || !inv.at("cases").is_array()) {
        throw UsageError("MC207", "cases must be an array");
    }
    for (const auto& item : inv.at("cases")) {
        if (!item.is_object()) throw UsageError("MC207", "invalid case entry");
        add_entry(item.at("id").get<string>(), item.at("requirements"));
    }
    return entries;
}

inline Json make_flat_inventory(const string& scope, const std::vector<InventoryEntry>& entries) {
    Json cases = Json::array();
    for (const auto& e : entries) {
        cases.push_back({{"id", e.id}, {"requirements", e.requirements}});
    }
    return {{"scope", scope}, {"cases", std::move(cases)}};
}

inline std::map<string, std::vector<string>> load_inventory_suite_entries(const Json& inv) {
    std::map<string, std::vector<string>> out;
    if (!inv.is_object() || inv.value("schema", 1) != 2 || !inv.contains("suites") ||
        !inv.at("suites").is_object()) {
        return out;
    }
    for (const auto& [suite_name, group] : inv.at("suites").items()) {
        if (!group.is_object() || !group.contains("entry") || !group.at("entry").is_array()) continue;
        std::vector<string> paths;
        for (const auto& ep : group.at("entry")) {
            if (ep.is_string()) paths.push_back(relative_file(ep.get<string>()).generic_string());
        }
        if (!paths.empty()) out[suite_name] = std::move(paths);
    }
    return out;
}

inline Json make_compact_inventory(const string& scope, const std::vector<InventoryEntry>& entries,
                                   const std::map<string, std::vector<string>>& suite_entries = {}) {
    struct SuiteBucket {
        std::map<std::vector<string>, std::vector<string>> by_req;
    };
    std::map<string, SuiteBucket> suites;
    std::vector<InventoryEntry> overrides;

    for (const auto& e : entries) {
        const size_t sep = e.id.find("::");
        if (sep == string::npos || sep == 0 || sep + 2 >= e.id.size()) {
            overrides.push_back(e);
            continue;
        }
        const string suite = e.id.substr(0, sep);
        const string cname = e.id.substr(sep + 2);
        std::vector<string> sorted_reqs = e.requirements;
        std::ranges::sort(sorted_reqs);
        suites[suite].by_req[sorted_reqs].push_back(cname);
    }

    Json suites_json = Json::object();
    for (const auto& [suite, bucket] : suites) {
        // Pick the requirement vector with the most cases as the suite's primary binding.
        auto best = bucket.by_req.begin();
        for (auto it = bucket.by_req.begin(); it != bucket.by_req.end(); ++it) {
            if (it->second.size() > best->second.size()) best = it;
        }
        Json suite_obj = {{"req", best->first}, {"cases", best->second}};
        if (suite_entries.contains(suite) && !suite_entries.at(suite).empty()) {
            suite_obj["entry"] = suite_entries.at(suite);
        }
        suites_json[suite] = std::move(suite_obj);
        for (const auto& [reqs, cnames] : bucket.by_req) {
            if (reqs == best->first) continue;
            for (const auto& cname : cnames) {
                overrides.push_back({cat_str(suite, "::", cname), reqs});
            }
        }
    }

    Json out = {{"schema", 2}, {"scope", scope}, {"suites", std::move(suites_json)}};
    if (!overrides.empty()) {
        Json ov = Json::array();
        for (const auto& e : overrides) ov.push_back({{"id", e.id}, {"req", e.requirements}});
        out["overrides"] = std::move(ov);
    }
    return out;
}
