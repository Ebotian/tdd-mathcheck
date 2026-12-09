// Read-only trust-boundary export for external harnesses (with glob awareness).
#pragma once

#include <set>

#include "core/task.hpp"

inline Json to_json_array(const std::set<string>& items) {
    Json arr = Json::array();
    for (const auto& item : items) arr.push_back(item);
    return arr;
}

inline int scope_cli(const string& prof_filter, bool json_out, bool agent_mode = false) {
    std::set<string> policy_paths;
    std::set<string> task_paths;
    std::set<string> adapter_paths;
    std::set<string> contract_paths;
    std::set<string> contract_globs;
    std::set<string> runtime_paths;
    std::set<string> subject_candidates;
    std::set<string> subject_globs;
    const std::set<string> evidence_paths = {layout().runs_dir};

    if (fs::exists(layout().manifest_file)) policy_paths.insert(layout().manifest_file);
    policy_paths.insert(layout().approvals_file());

    std::map<string, Json> selected_profiles;
    if (!prof_filter.empty()) {
        selected_profiles[prof_filter] = profile(prof_filter);
        policy_paths.insert(layout().profile_path(prof_filter));
    } else if (fs::is_directory(layout().profiles_dir())) {
        for (const auto& entry : fs::directory_iterator(layout().profiles_dir())) {
            if (entry.path().extension() != ".json") continue;
            const string name = entry.path().stem().string();
            policy_paths.insert(layout().profile_path(name));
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

    if (prof_filter.empty() && fs::is_directory(layout().tasks_dir())) {
        for (const auto& entry : fs::directory_iterator(layout().tasks_dir())) {
            if (entry.path().extension() == ".json")
                selected_tasks.insert(entry.path().stem().string());
        }
    }
    if (prof_filter.empty()) {
        if (fs::exists(layout().matrix_file())) policy_paths.insert(layout().matrix_file());
        if (fs::exists(layout().retired_file())) policy_paths.insert(layout().retired_file());
        if (fs::exists(layout().graph_file)) policy_paths.insert(layout().graph_file);
    }

    for (const auto& key : selected_tasks) {
        const Json job = task(key);
        task_paths.insert(layout().task_path(key));
        const string backend = job.at("backend").get<string>();
        if (!is_builtin_backend(backend)) {
            adapter_paths.insert(layout().adapter_script(backend));
            const fs::path probe = layout().adapter_probe(backend);
            if (fs::exists(probe)) adapter_paths.insert(probe.generic_string());
        }
        for (const auto& c : job.at("contracts")) {
            const string s = c.get<string>();
            if (is_glob_pattern(s)) contract_globs.insert(s);
        }
        for (const auto& c : resolve_contracts(job, true, false)) {
            contract_paths.insert(relative_file(c).generic_string());
        }
        for (const auto& s : job.at("subjects")) {
            const string pat = s.get<string>();
            if (is_glob_pattern(pat)) subject_globs.insert(pat);
        }
        for (const auto& s : resolve_subjects(job, true, false)) {
            subject_candidates.insert(relative_file(s).generic_string());
        }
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
            {"layout", layout().modern ? "tddmc" : "legacy"},
            {"root", fs::current_path().generic_string()},
            {"profile", prof_filter.empty() ? Json(nullptr) : Json(prof_filter)},
            {"protected",
             {{"policy", to_json_array(policy_paths)},
              {"tasks", to_json_array(task_paths)},
              {"adapters", to_json_array(adapter_paths)},
              {"contracts", to_json_array(contract_paths)},
              {"contract_globs", to_json_array(contract_globs)},
              {"runtime", to_json_array(runtime_paths)},
              {"evidence", to_json_array(evidence_paths)}}},
            {"readonly_paths", to_json_array(readonly_paths)},
            {"subject_globs", to_json_array(subject_globs)},
            {"subjects", to_json_array(subjects)},
        };
        std::cout << out.dump(2) << '\n';
        return 0;
    }

    if (agent_mode) {
        std::cout << "@RW   ";
        if (!subject_globs.empty()) {
            for (const auto& g : subject_globs) std::cout << ' ' << g;
        } else {
            for (const auto& s : subjects) std::cout << ' ' << s;
        }
        std::cout << '\n' << "@RO   ";
        std::cout << ' ' << (layout().modern ? ".tddmc/**" : "config/**");
        for (const auto& g : contract_globs) std::cout << ' ' << g;
        std::cout << '\n';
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
    if (!contract_globs.empty()) print_group("protected.contract_globs", contract_globs);
    if (!runtime_paths.empty()) print_group("protected.runtime", runtime_paths);
    print_group("protected.evidence", evidence_paths);
    std::cout << '\n';
    if (!subject_globs.empty()) print_group("subject_globs", subject_globs);
    print_group("subjects", subjects);
    return 0;
}
