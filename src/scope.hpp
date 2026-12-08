// Read-only trust-boundary export for external harnesses.
#pragma once

#include <algorithm>
#include <set>

inline Json to_json_array(const std::set<string>& items) {
    Json arr = Json::array();
    for (const auto& item : items) arr.push_back(item);
    return arr;
}

inline int scope_cli(const string& prof_filter, bool json_out) {
    std::set<string> policy_paths;
    std::set<string> task_paths;
    std::set<string> adapter_paths;
    std::set<string> contract_paths;
    std::set<string> runtime_paths;
    std::set<string> subject_candidates;
    const std::set<string> evidence_paths = {".build/evidence"};

    if (fs::exists("tddmathcheck.json")) policy_paths.insert("tddmathcheck.json");
    policy_paths.insert("config/approvals.jsonl");

    std::map<string, Json> selected_profiles;
    if (!prof_filter.empty()) {
        selected_profiles[prof_filter] = profile(prof_filter);
        policy_paths.insert("config/profiles/" + prof_filter + ".json");
    } else if (fs::is_directory("config/profiles")) {
        for (const auto& entry : fs::directory_iterator("config/profiles")) {
            if (entry.path().extension() != ".json") continue;
            const string name = entry.path().stem().string();
            policy_paths.insert("config/profiles/" + name + ".json");
            selected_profiles[name] = profile(name);
        }
    }

    std::set<string> selected_tasks;
    for (const auto& [name, p] : selected_profiles) {
        (void)name;
        if (p.contains("matrix") && p.at("matrix").is_object()) {
            const auto& m = p.at("matrix");
            if (m.contains("file") && m.at("file").is_string()) {
                const string mf = m.at("file").get<string>();
                if (!mf.empty()) policy_paths.insert(relative_file(mf).generic_string());
            }
            if (m.contains("retired") && m.at("retired").is_string()) {
                const string rf = m.at("retired").get<string>();
                if (!rf.empty()) policy_paths.insert(relative_file(rf).generic_string());
            }
        }
        if (p.contains("requires") && p.at("requires").is_object()) {
            for (const auto& [key, req] : p.at("requires").items()) {
                (void)req;
                selected_tasks.insert(key);
            }
        }
    }

    if (prof_filter.empty() && fs::is_directory("config/tasks")) {
        for (const auto& entry : fs::directory_iterator("config/tasks")) {
            if (entry.path().extension() == ".json")
                selected_tasks.insert(entry.path().stem().string());
        }
    }
    if (prof_filter.empty()) {
        if (fs::exists("config/matrix.json")) policy_paths.insert("config/matrix.json");
        if (fs::exists("config/retired.jsonl")) policy_paths.insert("config/retired.jsonl");
    }

    for (const auto& key : selected_tasks) {
        const Json job = task(key);
        task_paths.insert("config/tasks/" + key + ".json");
        const string backend = job.at("backend").get<string>();
        adapter_paths.insert((fs::path("config/adapters") / (backend + ".sh")).generic_string());
        const fs::path probe = fs::path("config/adapters") / (backend + ".probe");
        if (fs::exists(probe)) adapter_paths.insert(probe.generic_string());
        for (const auto& c : job.at("contracts"))
            contract_paths.insert(relative_file(c.get<string>()).generic_string());
        for (const auto& s : job.at("subjects"))
            subject_candidates.insert(relative_file(s.get<string>()).generic_string());
    }

    if (fs::exists("bin/tddmathcheck")) runtime_paths.insert("bin/tddmathcheck");

    std::set<string> readonly_paths;
    readonly_paths.insert(policy_paths.begin(), policy_paths.end());
    readonly_paths.insert(task_paths.begin(), task_paths.end());
    readonly_paths.insert(adapter_paths.begin(), adapter_paths.end());
    readonly_paths.insert(contract_paths.begin(), contract_paths.end());
    readonly_paths.insert(runtime_paths.begin(), runtime_paths.end());

    std::set<string> subjects;
    for (const auto& s : subject_candidates) {
        if (!readonly_paths.contains(s)) subjects.insert(s);
    }

    if (json_out) {
        Json out = {
            {"schema", 1},
            {"tool", "tddmathcheck"},
            {"root", fs::current_path().generic_string()},
            {"profile", prof_filter.empty() ? Json(nullptr) : Json(prof_filter)},
            {"protected",
             {{"policy", to_json_array(policy_paths)},
              {"tasks", to_json_array(task_paths)},
              {"adapters", to_json_array(adapter_paths)},
              {"contracts", to_json_array(contract_paths)},
              {"runtime", to_json_array(runtime_paths)},
              {"evidence", to_json_array(evidence_paths)}}},
            {"readonly_paths", to_json_array(readonly_paths)},
            {"subjects", to_json_array(subjects)},
        };
        std::cout << out.dump(2) << '\n';
        return 0;
    }

    auto print_group = [](const char* label, const std::set<string>& items) {
        std::cout << label << '\n';
        if (items.empty()) {
            std::cout << "  (none)\n";
            return;
        }
        for (const auto& item : items) std::cout << "  " << item << '\n';
    };

    std::cout << "scope     " << (prof_filter.empty() ? "all" : prof_filter) << '\n'
              << "root      " << fs::current_path().generic_string() << "\n\n";
    print_group("protected.policy", policy_paths);
    print_group("protected.tasks", task_paths);
    print_group("protected.adapters", adapter_paths);
    print_group("protected.contracts", contract_paths);
    if (!runtime_paths.empty()) print_group("protected.runtime", runtime_paths);
    print_group("protected.evidence", evidence_paths);
    std::cout << '\n';
    print_group("subjects", subjects);
    return 0;
}
