// Editing helpers: approve, generalized draft (--sync), retire, and enroll.
#pragma once

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <vector>

#include "core/inventory.hpp"
#include "engine/matrix.hpp"
#include "parsers/dispatch.hpp"

inline Json first_profile_with_matrix(string& name) {
    for (const auto& entry : fs::directory_iterator(layout().profiles_dir())) {
        if (entry.path().extension() != ".json") continue;
        Json p = Json::parse(read_file(entry.path()));
        if (p.contains("matrix")) {
            name = entry.path().stem().string();
            return p;
        }
    }
    throw UsageError("MC201", "no profile declares a matrix");
}

inline int approve(const string& name, const std::set<string>& only, const string& reason) {
    identifier(name);
    if (reason.find_first_not_of(" \t\r\n") == string::npos)
        throw UsageError("MC105", "approve requires a non-empty --reason <msg>");
    const fs::path file = layout().profile_path(name);
    if (!fs::exists(file)) throw UsageError("MC101", "unknown profile '" + name + "'" + available_profiles_suffix());
    Json p = Json::parse(read_file(file));
    if (!p.contains("requires") || !p.at("requires").is_object())
        throw UsageError("MC208", "policy requires must be an object");
    for (const auto& key : only) {
        if (!p.at("requires").contains(key))
            throw UsageError("MC101", cat_str("task '", key, "' is not required by profile '", name, "'"));
    }

    Json task_changes = Json::object();
    std::vector<string> changed;
    for (const auto& [key, req] : p.at("requires").items()) {
        if (!only.empty() && !only.contains(key)) continue;
        const Json job = task(key);
        const string want = contract_pin(job);
        const string old_pin = req.value("pin", string{});
        if (old_pin != want) {
            task_changes[key] = {{"old_pin", old_pin},
                                 {"new_pin", want},
                                 {"files", contract_file_hashes(job)}};
            p["requires"][key]["pin"] = want;
            changed.emplace_back(key);
        }
    }
    bool matrix_changed = false;
    string old_matrix_sha, new_matrix_sha;
    if (p.contains("matrix") && only.empty()) {
        new_matrix_sha = bundle_pin(p.at("matrix"));
        old_matrix_sha = p.at("matrix").value("sha256", string{});
        if (old_matrix_sha != new_matrix_sha) {
            p["matrix"]["sha256"] = new_matrix_sha;
            changed.emplace_back("matrix");
            matrix_changed = true;
        }
    }
    if (changed.empty()) {
        std::cout << name << ": nothing to approve\n";
        return 0;
    }

    const char* env_ni = std::getenv("TDDMATHCHECK_APPROVE_NONINTERACTIVE");
    const bool noninteractive = (env_ni != nullptr && string(env_ni) == "1");
    if (!noninteractive) {
        if (isatty(STDIN_FILENO) == 0)
            throw UsageError("MC105", "approve requires an interactive terminal (TTY)");
        std::cerr << "profile: " << name << '\n' << "reason:  " << reason << '\n';
        for (const auto& [key, info] : task_changes.items()) {
            const string old_p = info.at("old_pin").get<string>();
            const string new_p = info.at("new_pin").get<string>();
            std::cerr << "  task   " << key << "  "
                      << (old_p.size() > 12 ? old_p.substr(0, 12) : old_p) << " -> "
                      << (new_p.size() > 12 ? new_p.substr(0, 12) : new_p) << '\n';
        }
        if (matrix_changed) {
            std::cerr << "  matrix "
                      << (old_matrix_sha.size() > 12 ? old_matrix_sha.substr(0, 12) : old_matrix_sha) << " -> "
                      << (new_matrix_sha.size() > 12 ? new_matrix_sha.substr(0, 12) : new_matrix_sha) << '\n';
        }
        std::cerr << "Approve these policy changes? [y/N]: " << std::flush;
        string answer;
        if (!std::getline(std::cin, answer)) throw UsageError("MC105", "approval aborted");
        for (char& ch : answer) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (answer != "y" && answer != "yes") throw UsageError("MC105", "approval aborted");
    }

    write_json(file, p);
    Json audit = {{"schema", 1},
                  {"approved_at", iso_time(std::time(nullptr))},
                  {"profile", name},
                  {"reason", reason},
                  {"mode", noninteractive ? "noninteractive" : "interactive"},
                  {"tasks", task_changes}};
    if (matrix_changed) {
        audit["matrix"] = {{"old_sha256", old_matrix_sha}, {"new_sha256", new_matrix_sha}};
    }
    const fs::path approvals = layout().approvals_file();
    if (!approvals.parent_path().empty()) fs::create_directories(approvals.parent_path());
    try {
        std::ofstream out;
        out.exceptions(std::ios::badbit | std::ios::failbit);
        out.open(approvals, std::ios::app | std::ios::binary);
        out << audit.dump() << '\n';
        out.close();
    } catch (const std::exception& e) {
        throw InternalError("MC501", cat_str("cannot append ", approvals.string(), ": ", e.what()));
    }

    for (const auto& item : changed) std::cout << name << ": approved " << item << "\n";
    std::cout << "recorded approval in " << approvals.string() << "\n";
    return 0;
}

inline int draft(const string& key, bool sync_matrix = false) {
    identifier(key);
    const fs::path tp = layout().task_path(key);
    if (!fs::exists(tp))
        throw UsageError("MC206", "unknown task '" + key + "'" + available_tasks_suffix());
    const Json job = task(key);
    const string backend = job.at("backend").get<string>();
    if (!is_inventory_backend(backend))
        throw UsageError("MC101", key + ": only inventory-backed test backends support draft");
    const fs::path inventory = relative_file(job.at("params").at("inventory").get<string>());
    const fs::path stage = fs::path(layout().draft_dir) / key;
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

    if (is_builtin_backend(backend)) {
        const BuiltinRunOutcome run = run_builtin_runner(job, stage, true);
        if (!run.parsed) {
            links_guard.cleanup();
            prune_staged_inputs(stage, inputs);
            throw UsageError("MC403", key + ": harness failed (" + run.reason + "), see " +
                                          (stage / "run.log").string());
        }
    } else {
        const int rc = execute(stage, fs::absolute(adapter(job)), job.at("seconds").get<unsigned>());
        if (rc != 0) {
            links_guard.cleanup();
            prune_staged_inputs(stage, inputs);
            throw UsageError("MC403", key + ": harness exited " + std::to_string(rc) + ", see " +
                                          (stage / "run.log").string());
        }
    }
    links_guard.cleanup();
    prune_staged_inputs(stage, inputs);

    const string inv_scope = job.at("params").at("scope").get<string>();
    const Json produced = Json::parse(read_file(stage / "cases.json"));
    std::map<string, std::vector<string>> existing_bindings;
    std::map<string, std::vector<string>> existing_entries;
    if (fs::exists(inventory)) {
        const Json old_inv = load_doc(inventory);
        for (const auto& item : load_inventory_entries(old_inv, old_inv.value("scope", inv_scope)))
            existing_bindings[item.id] = item.requirements;
        existing_entries = load_inventory_suite_entries(old_inv);
    }

    Json matrix_doc;
    std::set<string> matrix_live_ids;
    std::set<string> matrix_retired_ids;
    const fs::path matrix_path = layout().matrix_file();
    const bool has_matrix = sync_matrix && fs::exists(matrix_path);
    if (has_matrix) {
        matrix_doc = load_doc(matrix_path);
        for (const auto& row : matrix_doc.value("requirements", Json::array())) {
            matrix_live_ids.insert(row.at("id").get<string>());
        }
        const fs::path retired_path = layout().retired_file();
        if (fs::exists(retired_path)) {
            std::istringstream rlines(read_file(retired_path));
            for (string line; std::getline(rlines, line);) {
                if (line.find_first_not_of(" \t\r") == string::npos) continue;
                try {
                    const Json entry = Json::parse(line);
                    if (entry.is_object() && entry.contains("id") && entry.at("id").is_string()) {
                        matrix_retired_ids.insert(entry.at("id").get<string>());
                    }
                } catch (const std::exception&) {
                    continue;
                }
            }
        }
    }

    auto extract_observed_reqs = [](const Json& item) -> std::vector<string> {
        std::vector<string> raw;
        if (item.contains("spec_ids") && !item.at("spec_ids").empty()) {
            for (const auto& r : item.at("spec_ids")) raw.push_back(r.get<string>());
        } else if (item.contains("spec_id") && item.at("spec_id").is_string() &&
                   !item.at("spec_id").get<string>().empty()) {
            raw.push_back(item.at("spec_id").get<string>());
        }
        std::vector<string> uniq_reqs;
        std::set<string> seen;
        for (const auto& r : raw) {
            identifier(r);
            if (seen.insert(r).second) uniq_reqs.push_back(r);
        }
        return uniq_reqs;
    };

    std::map<string, string> suite_to_req;
    std::map<string, size_t> suite_counts;
    std::map<string, size_t> explicit_req_counts;
    for (const auto& item : produced.at("cases")) {
        const string suite = item.value("suite", string("default"));
        suite_counts[suite]++;
        for (const auto& r : extract_observed_reqs(item)) {
            explicit_req_counts[r]++;
        }
    }

    auto resolve_suite_req = [&](const string& suite) -> string {
        if (suite_to_req.contains(suite)) return suite_to_req.at(suite);
        const string base = sanitize_req_id(suite);
        string cand = base;
        // Avoid colliding with another suite mapping to the same sanitized name in this draft.
        auto used_by_other = [&](const string& r) {
            return std::ranges::any_of(suite_to_req, [&](const auto& kv) {
                return kv.first != suite && kv.second == r;
            });
        };
        size_t n = 2;
        while (used_by_other(cand)) cand = base + "-" + std::to_string(n++);
        suite_to_req[suite] = cand;
        return cand;
    };

    struct DraftBindingConflict {
        string case_id;
        std::vector<string> expected;
        std::vector<string> observed;
    };
    std::vector<DraftBindingConflict> binding_conflicts;
    std::vector<std::pair<string, string>> retired_conflicts;

    std::vector<InventoryEntry> entries;
    size_t added = 0, kept = 0, reqs_added = 0;
    for (const auto& item : produced.at("cases")) {
        const string cid = item.at("id").get<string>();
        const std::vector<string> obs_reqs = extract_observed_reqs(item);
        std::vector<string> reqs;
        if (existing_bindings.contains(cid)) {
            reqs = existing_bindings.at(cid);
            ++kept;
            if (!obs_reqs.empty()) {
                std::vector<string> exp_sorted = reqs;
                std::vector<string> obs_sorted = obs_reqs;
                std::ranges::sort(exp_sorted);
                std::ranges::sort(obs_sorted);
                if (exp_sorted != obs_sorted) {
                    binding_conflicts.push_back({cid, std::move(exp_sorted), std::move(obs_sorted)});
                }
            }
        } else if (!obs_reqs.empty()) {
            reqs = obs_reqs;
            if (has_matrix) {
                for (const auto& req_id : reqs) {
                    if (matrix_retired_ids.contains(req_id)) {
                        retired_conflicts.emplace_back(cid, req_id);
                    } else if (!matrix_live_ids.contains(req_id)) {
                        matrix_live_ids.insert(req_id);
                        const size_t ncases = explicit_req_counts[req_id];
                        matrix_doc["requirements"].push_back(
                            {{"id", req_id},
                             {"title", cat_str("Requirement ", req_id, " (", std::to_string(ncases),
                                               ncases == 1 ? " case)" : " cases)")}});
                        ++reqs_added;
                    }
                }
            }
            ++added;
        } else {
            const string suite = item.value("suite", string("default"));
            const string req_id = resolve_suite_req(suite);
            reqs.push_back(req_id);
            if (has_matrix && !matrix_live_ids.contains(req_id)) {
                matrix_live_ids.insert(req_id);
                const size_t ncases = suite_counts[suite];
                matrix_doc["requirements"].push_back(
                    {{"id", req_id},
                     {"title", cat_str("Suite ", suite, " (", std::to_string(ncases), ncases == 1 ? " case)" : " cases)")}});
                ++reqs_added;
            }
            ++added;
        }
        entries.push_back({cid, std::move(reqs)});
    }

    if (!inventory.parent_path().empty()) fs::create_directories(inventory.parent_path());
    const string out_scope = produced.value("scope", inv_scope);
    const Json out_inv = (layout().modern && is_builtin_backend(backend))
                             ? make_compact_inventory(out_scope, entries, existing_entries)
                             : make_flat_inventory(out_scope, entries);
    write_json(inventory, out_inv);
    if (has_matrix && reqs_added > 0) write_json(matrix_path, matrix_doc);

    std::cout << key << ": drafted " << entries.size() << " cases into " << inventory.string()
              << " (" << added << " new, " << kept << " preserved)\n";
    if (reqs_added > 0) {
        std::cout << key << ": added " << reqs_added << " requirement(s) into " << matrix_path.string() << '\n';
    }
    if (!binding_conflicts.empty() || !retired_conflicts.empty()) {
        for (const auto& c : binding_conflicts) {
            std::cerr << inventory.string() << ": error[MC207]: binding conflict for '" << c.case_id
                      << "': inventory expects [" << join_string_array(Json(c.expected)) << "] but test emits ["
                      << join_string_array(Json(c.observed)) << "]\n"
                      << "  note[MC207]: verify will report wrong-binding until the inventory binding or test tag is "
                         "reconciled\n";
        }
        for (const auto& [cid, rid] : retired_conflicts) {
            std::cerr << inventory.string() << ": error[MC207]: case '" << cid << "' emits retired requirement '"
                      << rid << "'\n"
                      << "  note[MC207]: replace with an active requirement ID in the test tag\n";
        }
        return 1;
    }
    std::cout << "review the diff; policy pin updates require explicit human review\n";
    return 0;
}

inline int retire(const string& id) {
    identifier(id);
    string prof;
    Json p = first_profile_with_matrix(prof);
    const Json& rule = p.at("matrix");
    const fs::path catalog = relative_file(rule.at("file").get<string>());
    const fs::path retired = relative_file(rule.at("retired").get<string>());
    const string before = bundle_pin(rule);

    Json matrix = Json::parse(read_file(catalog));
    Json rows = Json::array(), kept = Json::array();
    bool found = false;
    for (const auto& row : matrix.at("requirements")) {
        if (row.at("id") == id) {
            rows = row;
            found = true;
        } else {
            kept.push_back(row);
        }
    }
    if (!found) throw UsageError("MC202", "no such requirement: " + id);
    for (const auto& [col, decl] : matrix.at("columns").items()) {
        if (decl.contains("requirements")) {
            for (const auto& r : decl.at("requirements")) {
                if (r == id) {
                    string msg = col;
                    msg += " still binds ";
                    msg += id;
                    msg += "; unbind it first";
                    throw UsageError("MC208", msg);
                }
            }
        }
        if (decl.contains("inventory")) {
            const fs::path inv_path = relative_file(decl.at("inventory").get<string>());
            if (fs::exists(inv_path)) {
                const Json inv = load_doc(inv_path);
                for (const auto& item : load_inventory_entries(inv, inv.value("scope", string{}))) {
                    for (const auto& r : item.requirements) {
                        if (r == id) {
                            string msg = col;
                            msg += " inventory still binds ";
                            msg += id;
                            msg += "; unbind it first";
                            throw UsageError("MC207", msg);
                        }
                    }
                }
            }
        }
    }
    for (const auto& entry : fs::directory_iterator(layout().profiles_dir())) {
        if (entry.path().extension() != ".json") continue;
        const Json prof_doc = Json::parse(read_file(entry.path()));
        if (prof_doc.contains("matrix") && prof_doc.at("matrix").contains("required")) {
            for (const auto& r : prof_doc.at("matrix").at("required")) {
                if (r == id)
                    throw UsageError("MC208", "profile " + entry.path().stem().string() + " still requires " + id +
                                                "; remove it from matrix.required first");
            }
        }
    }
    if (fs::exists(retired)) {
        std::istringstream lines(read_file(retired));
        for (string line; std::getline(lines, line);) {
            if (line.find_first_not_of(" \t\r") == string::npos) continue;
            if (Json::parse(line).at("id") == id)
                throw UsageError("MC203", "requirement already retired: " + id);
        }
    }

    std::stringstream appended;
    appended << "{\"id\":" << Json(id).dump() << ",\"title\":" << rows.at("title").dump()
             << ",\"retired_after\":" << Json(before).dump() << "}\n";
    try {
        std::ofstream out;
        out.exceptions(std::ios::badbit | std::ios::failbit);
        out.open(retired, std::ios::app | std::ios::binary);
        out << appended.str();
        out.close();
    } catch (const std::exception& e) {
        throw InternalError("MC501", string("cannot append ") + retired.string() + ": " + e.what());
    }

    matrix["requirements"] = kept;
    write_json(catalog, matrix);
    std::cout << "retired " << id << " from " << catalog.string() << "\n"
              << "policy catalog pin for '" << prof << "' is now stale and requires explicit human review\n";
    return 0;
}

inline int enroll_requirement(const string& id, const string& title, const std::set<string>& tasks) {
    identifier(id);
    if (title.find_first_not_of(" \t\r\n") == string::npos)
        throw UsageError("MC202", "requirement title must not be empty");
    string prof;
    Json p = first_profile_with_matrix(prof);
    const fs::path catalog = relative_file(p.at("matrix").at("file").get<string>());
    Json matrix = Json::parse(read_file(catalog));
    for (const auto& row : matrix.at("requirements"))
        if (row.at("id") == id) throw UsageError("MC202", "requirement already exists: " + id);
    matrix["requirements"].push_back({{"id", id}, {"title", title}});
    for (const auto& task_id : tasks) {
        if (!matrix.at("columns").contains(task_id)) throw UsageError("MC208", "no such task column: " + task_id);
        auto& decl = matrix["columns"][task_id];
        if (decl.contains("inventory"))
            throw UsageError("MC208",
                             task_id + " binds through its inventory; add the requirement to the case inventory instead");
        if (!decl.contains("requirements")) decl["requirements"] = Json::array();
        decl["requirements"].push_back(id);
    }
    write_json(catalog, matrix);
    std::cout << "enrolled " << id << " into " << catalog.string();
    if (!tasks.empty()) {
        std::cout << ", bound to ";
        for (const auto& t : tasks) std::cout << t << " ";
    }
    std::cout << "\npolicy catalog pin for '" << prof << "' is now stale and requires explicit human review\n";
    return 0;
}
