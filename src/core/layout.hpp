// Dual project layout (.tddmc/ sidecar vs legacy config/ + .build/).
#pragma once

#include <system_error>

#include "core/io.hpp"

struct ProjectLayout {
    bool modern = false;
    string base_dir = "config";
    string manifest_file = "tddmathcheck.json";
    string runs_dir = ".build/evidence";
    string merged_report = ".build/merged.json";
    string draft_dir = ".build/draft";
    string cache_dir = ".build/cache";
    string graph_file = "config/graph.json";

    [[nodiscard]] string profiles_dir() const { return base_dir + "/profiles"; }
    [[nodiscard]] string tasks_dir() const { return base_dir + "/tasks"; }
    [[nodiscard]] string inventories_dir() const { return base_dir + "/inventories"; }
    [[nodiscard]] string adapters_dir() const { return base_dir + "/adapters"; }
    [[nodiscard]] string matrix_file() const { return base_dir + "/matrix.json"; }
    [[nodiscard]] string retired_file() const { return base_dir + "/retired.jsonl"; }
    [[nodiscard]] string approvals_file() const { return base_dir + "/approvals.jsonl"; }

    [[nodiscard]] string profile_path(const string& name) const { return profiles_dir() + "/" + name + ".json"; }
    [[nodiscard]] string task_path(const string& id) const { return tasks_dir() + "/" + id + ".json"; }
    [[nodiscard]] string adapter_script(const string& backend) const {
        return adapters_dir() + "/" + backend + ".sh";
    }
    [[nodiscard]] string adapter_probe(const string& backend) const {
        return adapters_dir() + "/" + backend + ".probe";
    }
};

inline ProjectLayout make_legacy_layout() { return ProjectLayout{}; }

inline ProjectLayout make_modern_layout() {
    ProjectLayout l;
    l.modern = true;
    l.base_dir = ".tddmc";
    l.manifest_file = ".tddmc/manifest.json";
    l.runs_dir = ".tddmc/run/evidence";
    l.merged_report = ".tddmc/run/merged.json";
    l.draft_dir = ".tddmc/run/draft";
    l.cache_dir = ".tddmc/run/cache";
    l.graph_file = ".tddmc/graph.json";
    return l;
}

inline ProjectLayout& mutable_layout() {
    static ProjectLayout current = make_legacy_layout();
    return current;
}

inline const ProjectLayout& layout() { return mutable_layout(); }

inline void set_layout(const ProjectLayout& l) { mutable_layout() = l; }

inline fs::path runs_dir() { return layout().runs_dir; }

struct LayoutGuard {
    fs::path prev_cwd;
    ProjectLayout prev_layout;
    LayoutGuard() : prev_cwd(fs::current_path()), prev_layout(layout()) {}
    ~LayoutGuard() {
        std::error_code ec;
        fs::current_path(prev_cwd, ec);
        set_layout(prev_layout);
    }
    LayoutGuard(const LayoutGuard&) = delete;
    LayoutGuard& operator=(const LayoutGuard&) = delete;
};

inline bool locate_project_root() {
    std::error_code ec;
    fs::path cur = fs::current_path(ec);
    if (ec) return false;
    while (!cur.empty()) {
        if (fs::exists(cur / ".tddmc" / "manifest.json", ec)) {
            fs::current_path(cur, ec);
            if (!ec) set_layout(make_modern_layout());
            return !ec;
        }
        if (fs::is_directory(cur / "config", ec) && fs::is_directory(cur / "config/profiles", ec)) {
            fs::current_path(cur, ec);
            if (!ec) set_layout(make_legacy_layout());
            return !ec;
        }
        if (fs::exists(cur / "tddmathcheck.json", ec) || fs::is_directory(cur / "config", ec)) return false;
        const fs::path parent = cur.parent_path();
        if (parent == cur) break;
        cur = parent;
    }
    return false;
}

inline void require_project_root(bool found) {
    if (!found) {
        throw UsageError("MC103",
                         "not in a tddmathcheck project (no .tddmc/manifest.json or config/profiles found; run "
                         "'tddmathcheck init [dir]' or 'tddmathcheck adopt [dir]')");
    }
}

inline std::vector<string> list_stems(const fs::path& dir) {
    std::vector<string> names;
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return names;
    for (const auto& entry : fs::directory_iterator(dir, ec))
        if (entry.path().extension() == ".json") names.emplace_back(entry.path().stem().string());
    std::ranges::sort(names);
    return names;
}

inline string format_available(const char* prefix, const std::vector<string>& names) {
    if (names.empty()) return {};
    string out = prefix;
    for (size_t i = 0; i < names.size(); ++i) {
        if (i > 0) out += ", ";
        out += names[i];
    }
    out += ')';
    return out;
}

inline string available_profiles_suffix() {
    return format_available(" (available profiles: ", list_stems(layout().profiles_dir()));
}

inline string available_tasks_suffix() {
    return format_available(" (available tasks: ", list_stems(layout().tasks_dir()));
}
