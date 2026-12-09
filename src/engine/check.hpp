// Modular static coherence, registry integrity, capability, and DAG topology checks.
// Never writes evidence, never judges truth.
#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <iterator>
#include <ranges>
#include <string_view>
#include <utility>

#include "core/inventory.hpp"
#include "dag/collectors.hpp"
#include "engine/matrix.hpp"
#include "parsers/types.hpp"

struct Problem {
    string code;
    string module;
    string where;
    string what;
    std::vector<string> notes;
    string repro;
    string fix;

    Problem(string code_in, string module_in, string where_in, string what_in,
            std::vector<string> notes_in = {}, string repro_in = {}, string fix_in = {})
        : code(std::move(code_in)),
          module(std::move(module_in)),
          where(std::move(where_in)),
          what(std::move(what_in)),
          notes(std::move(notes_in)),
          repro(std::move(repro_in)),
          fix(std::move(fix_in)) {}
};

struct Notice {
    string module;
    string where;
    string what;
};

struct Probe {
    int rc = -1;
    string detail;
};

struct Capability {
    string state;  // missing | probe-failed | probed-ok | present-unprobed | invalid
    string detail;
};

struct CheckContext {
    std::map<string, Json> profiles;
    std::map<string, Json> tasks;
    std::map<string, string> task_errors;
    string catalog_file = layout().matrix_file();
    string retired_file = layout().retired_file();
    string approvals_file = layout().approvals_file();
    bool has_declared_matrix = false;
    bool registry_disagreed = false;
    Json catalog = Json::object();
    bool catalog_valid = false;
    std::map<string, string> live_titles;
    std::set<string> live_ids;
    std::set<string> retired_ids;
    std::set<string> referenced_tasks;
    std::map<string, Capability> task_capabilities;
    std::map<string, std::pair<size_t, size_t>> profile_runnable;
    std::map<string, std::vector<std::pair<string, Capability>>> profile_blocked;
    DependencyGraph dag;
    size_t tombstones = 0;
    size_t required_count = 0;
    bool capability_incomplete = false;
    bool has_unreferenced = false;
    bool has_git_repo = false;
    string git_repo_prefix;
    bool has_git_head = false;
};

struct CheckReport {
    std::vector<Problem> problems;
    std::vector<Notice> notices;
    CheckContext ctx;
};

inline string shell_safe_path(const string& name) {
    if (name.empty() ||
        name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._/-") != string::npos)
        throw runtime_error("invalid path in policy: " + name);
    return name;
}

inline bool git_show_head(const string& repo_prefix, const string& path, string& out) {
    if (executable("git").empty()) return false;
    const string full = repo_prefix + shell_safe_path(path);
    return run_capture("git show \"HEAD:" + full + "\"", out) == 0;
}

inline bool is_hex64(const string& s) {
    return s.size() == 64 &&
           std::ranges::all_of(s, [](unsigned char c) { return std::isxdigit(c) != 0; });
}

inline Probe run_probe(const fs::path& script, unsigned seconds) {
    Probe result;
    string pattern = (fs::temp_directory_path() / "tddmathcheck-probe-XXXXXX").string();
    std::vector<char> buffer(pattern.begin(), pattern.end());
    buffer.push_back('\0');
    if (!mkdtemp(buffer.data())) return result;
    const string dir(buffer.data());
    try {
        result.rc = execute(dir, fs::absolute(script), seconds);
        const fs::path log = fs::path(dir) / "run.log";
        if (fs::exists(log)) {
            std::istringstream lines(read_file(log));
            std::vector<string> tail;
            for (string line; std::getline(lines, line);)
                if (!line.empty()) tail.push_back(line);
            const size_t first = tail.size() > 3 ? tail.size() - 3 : 0;
            for (size_t i = first; i < tail.size(); ++i)
                result.detail += (result.detail.empty() ? "" : "\n      ") + tail[i].substr(0, 160);
        }
    } catch (const std::exception&) {
        result.rc = -1;
    }
    fs::remove_all(dir);
    return result;
}

inline std::map<string, Json> collect_policies() {
    std::map<string, Json> profiles;
    const fs::path prof_dir = layout().profiles_dir();
    if (!fs::is_directory(prof_dir)) return profiles;
    std::vector<fs::path> paths;
    for (const auto& entry : fs::directory_iterator(prof_dir))
        if (entry.path().extension() == ".json") paths.push_back(entry.path());
    std::ranges::sort(paths);
    for (const auto& p : paths) {
        const string name = p.stem().string();
        try {
            profiles[name] = Json::parse(read_file(p));
        } catch (const std::exception& e) {
            throw runtime_error(layout().profile_path(name) + ": " + e.what());
        }
    }
    return profiles;
}

inline size_t count_lines(const fs::path& file) {
    if (file.empty() || !fs::exists(file)) return 0;
    std::istringstream lines(read_file(file));
    size_t n = 0;
    for (string line; std::getline(lines, line);)
        if (line.find_first_not_of(" \t\r") != string::npos) ++n;
    return n;
}

inline void prepare_context(CheckContext& ctx) {
    ctx.profiles = collect_policies();
    std::set<std::pair<string, string>> declared;
    for (const auto& [name, p] : ctx.profiles) {
        (void)name;
        if (p.contains("requires") && p.at("requires").is_object()) {
            for (const auto& [k, v] : p.at("requires").items()) {
                (void)v;
                ctx.referenced_tasks.insert(k);
            }
        }
        if (!p.contains("matrix") || !p.at("matrix").is_object()) continue;
        const auto& m = p.at("matrix");
        const string file = m.value("file", string{});
        const string retired = m.value("retired", string{});
        declared.insert({file, retired});
        if (!ctx.has_declared_matrix) {
            ctx.catalog_file = file;
            ctx.retired_file = retired;
            if (m.contains("required") && m.at("required").is_array())
                ctx.required_count = m.at("required").size();
            ctx.has_declared_matrix = true;
        }
    }
    if (declared.size() > 1) ctx.registry_disagreed = true;

    if (!ctx.catalog_file.empty() && fs::exists(ctx.catalog_file)) {
        try {
            ctx.catalog = Json::parse(read_file(ctx.catalog_file));
            if (ctx.catalog.value("schema", 0) == 1 && ctx.catalog.contains("requirements") &&
                ctx.catalog.at("requirements").is_array() && ctx.catalog.contains("columns") &&
                ctx.catalog.at("columns").is_object()) {
                ctx.catalog_valid = true;
                for (const auto& row : ctx.catalog.at("requirements")) {
                    if (!row.is_object()) continue;
                    const string id = row.value("id", string{});
                    const string title = row.value("title", string{});
                    if (!id.empty()) {
                        ctx.live_ids.insert(id);
                        ctx.live_titles[id] = title;
                    }
                }
                for (const auto& [col, decl] : ctx.catalog.at("columns").items()) {
                    (void)decl;
                    ctx.referenced_tasks.insert(col);
                }
            }
        } catch (const std::exception&) {
            ctx.catalog_valid = false;
        }
    }

    if (!ctx.retired_file.empty() && fs::exists(ctx.retired_file)) {
        ctx.tombstones = count_lines(ctx.retired_file);
        std::istringstream lines(read_file(ctx.retired_file));
        for (string line; std::getline(lines, line);) {
            if (line.find_first_not_of(" \t\r") == string::npos) continue;
            try {
                const Json entry = Json::parse(line);
                if (entry.is_object() && entry.contains("id") && entry.at("id").is_string())
                    ctx.retired_ids.insert(entry.at("id").get<string>());
            } catch (const std::exception&) {
                continue;
            }
        }
    }

    if (fs::is_directory(layout().tasks_dir())) {
        std::vector<fs::path> task_paths;
        for (const auto& entry : fs::directory_iterator(layout().tasks_dir()))
            if (entry.path().extension() == ".json") task_paths.push_back(entry.path());
        std::ranges::sort(task_paths);
        for (const auto& path : task_paths) {
            const string key = path.stem().string();
            try {
                ctx.tasks[key] = task(key);
            } catch (const std::exception& e) {
                ctx.task_errors[key] = e.what();
            }
        }
    }

    string repo_prefix;
    if (!executable("git").empty() && run_capture("git rev-parse --show-prefix", repo_prefix) == 0) {
        ctx.has_git_repo = true;
        ctx.git_repo_prefix = trim_newlines(repo_prefix);
    }
}

inline void check_version(CheckReport& rep) {
    const string manifest = layout().manifest_file;
    if (!fs::exists(manifest)) return;
    try {
        const Json declared = Json::parse(read_file(manifest));
        if (declared.value("schema", 0) != 1) {
            rep.problems.push_back({"MC104", "version", manifest, "schema must be 1", {}, ""});
            return;
        }
        const string tool = declared.value("tool", string{});
        if (!tool.empty() && tool != "tddmathcheck") {
            rep.problems.push_back({"MC104", "version", manifest,
                                    "manifest tool must be 'tddmathcheck', got '" + tool + "'", {}, ""});
            return;
        }
        const string want = declared.value("version", string{});
        if (!want.empty() && want != TDDMATHCHECK_VERSION) {
            rep.problems.push_back({"MC104", "version", manifest,
                                    "template was generated for tddmathcheck " + want + ", this is " +
                                        TDDMATHCHECK_VERSION,
                                    {"upgrade or install matching tddmathcheck version"}, ""});
        }
    } catch (const std::exception& e) {
        rep.problems.push_back({"MC104", "version", manifest, e.what(), {}, ""});
    }
}

inline void compute_head_drift(CheckReport& rep, const string& repo_prefix, const Json& prev_cat,
                               const std::set<string>& prev_retired_ids) {
    const auto& ctx = rep.ctx;
    std::map<string, string> prev_titles;
    for (const auto& row : prev_cat.at("requirements"))
        if (row.is_object() && row.contains("id") && row.contains("title"))
            prev_titles[row.at("id").get<string>()] = row.at("title").get<string>();

    for (const auto& [id, title] : ctx.live_titles) {
        if (!prev_titles.contains(id))
            rep.notices.push_back({"registry", ctx.catalog_file, "drift vs HEAD: added requirement " + id});
        else if (prev_titles.at(id) != title)
            rep.notices.push_back({"registry", ctx.catalog_file, "drift vs HEAD: retitled requirement " + id});
    }
    for (const auto& id : ctx.retired_ids) {
        if (!prev_retired_ids.contains(id))
            rep.notices.push_back({"registry", ctx.retired_file, "drift vs HEAD: retired requirement " + id});
    }

    if (prev_cat.contains("columns") && prev_cat.at("columns").is_object() && ctx.catalog_valid) {
        const auto& prev_cols = prev_cat.at("columns");
        const auto& cur_cols = ctx.catalog.at("columns");
        for (const auto& [col, decl] : cur_cols.items()) {
            if (!prev_cols.contains(col))
                rep.notices.push_back({"registry", ctx.catalog_file, "drift vs HEAD: added column " + col});
            else if (prev_cols.at(col) != decl)
                rep.notices.push_back({"registry", ctx.catalog_file, "drift vs HEAD: modified column " + col});
            if (decl.contains("inventory") && decl.at("inventory").is_string()) {
                const string inv_path = decl.at("inventory").get<string>();
                string prev_inv_bytes;
                if (!fs::exists(inv_path)) continue;
                if (!git_show_head(repo_prefix, inv_path, prev_inv_bytes)) {
                    rep.notices.push_back({"registry", inv_path, "drift vs HEAD: new inventory"});
                } else {
                    try {
                        const Json prev_inv = Json::parse(prev_inv_bytes);
                        const Json cur_inv = Json::parse(read_file(inv_path));
                        if (prev_inv != cur_inv) {
                            std::map<string, Json> prev_cases, cur_cases;
                            for (const auto& c : prev_inv.value("cases", Json::array()))
                                prev_cases[c.value("id", string{})] = c.value("requirements", Json::array());
                            for (const auto& c : cur_inv.value("cases", Json::array()))
                                cur_cases[c.value("id", string{})] = c.value("requirements", Json::array());
                            for (const auto& [cid, reqs] : cur_cases) {
                                if (!prev_cases.contains(cid))
                                    rep.notices.push_back({"registry", inv_path, "drift vs HEAD: added case " + cid});
                                else if (prev_cases.at(cid) != reqs)
                                    rep.notices.push_back({"registry", inv_path, "drift vs HEAD: rebound case " + cid});
                            }
                            for (const auto& [cid, reqs] : prev_cases) {
                                (void)reqs;
                                if (!cur_cases.contains(cid))
                                    rep.notices.push_back({"registry", inv_path, "drift vs HEAD: removed case " + cid});
                            }
                        }
                    } catch (const std::exception&) {
                        continue;
                    }
                }
            }
        }
        for (const auto& [col, decl] : prev_cols.items()) {
            (void)decl;
            if (!cur_cols.contains(col))
                rep.notices.push_back({"registry", ctx.catalog_file, "drift vs HEAD: removed column " + col});
        }
    }

    for (const auto& [name, p] : ctx.profiles) {
        const string path = layout().profile_path(name);
        string prev_prof_bytes;
        if (!git_show_head(repo_prefix, path, prev_prof_bytes)) {
            rep.notices.push_back({"registry", path, "drift vs HEAD: new profile"});
            continue;
        }
        try {
            const Json prev_p = Json::parse(prev_prof_bytes);
            if (prev_p == p) continue;
            if (prev_p.contains("matrix") && p.contains("matrix") &&
                prev_p.at("matrix").value("required", Json::array()) != p.at("matrix").value("required", Json::array())) {
                rep.notices.push_back({"registry", path, "drift vs HEAD: matrix.required changed"});
            }
            const Json prev_reqs = prev_p.value("requires", Json::object());
            const Json cur_reqs = p.value("requires", Json::object());
            for (const auto& [k, v] : cur_reqs.items()) {
                if (!prev_reqs.contains(k))
                    rep.notices.push_back({"registry", path, "drift vs HEAD: added required task " + k});
                else if (prev_reqs.at(k) != v)
                    rep.notices.push_back({"registry", path, "drift vs HEAD: updated approval for " + k});
            }
            for (const auto& [k, v] : prev_reqs.items()) {
                (void)v;
                if (!cur_reqs.contains(k))
                    rep.notices.push_back({"registry", path, "drift vs HEAD: removed task " + k});
            }
        } catch (const std::exception&) {
            continue;
        }
    }
}

inline void check_registry(CheckReport& rep) {
    auto& ctx = rep.ctx;
    if (ctx.registry_disagreed) {
        rep.problems.push_back({"MC201", "registry", layout().profiles_dir(),
                                "profiles disagree on the requirement registry",
                                {"align matrix.file and matrix.retired across all profiles"}, ""});
        return;
    }

    string cur_approvals;
    if (fs::exists(ctx.approvals_file)) {
        try {
            cur_approvals = read_file(ctx.approvals_file);
            std::istringstream lines(cur_approvals);
            size_t lineno = 0;
            for (string line; std::getline(lines, line);) {
                ++lineno;
                if (line.find_first_not_of(" \t\r") == string::npos) continue;
                try {
                    const Json entry = Json::parse(line);
                    if (!entry.is_object() || entry.value("schema", 0) != 1 ||
                        entry.value("approved_at", string{}).empty() ||
                        entry.value("profile", string{}).empty() ||
                        entry.value("reason", string{}).find_first_not_of(" \t\r\n") == string::npos ||
                        !entry.contains("tasks") || !entry.at("tasks").is_object()) {
                        rep.problems.push_back({"MC205", "registry", ctx.approvals_file,
                                                "invalid approval entry at line " + std::to_string(lineno), {}, ""});
                    } else {
                        identifier(entry.at("profile").get<string>());
                    }
                } catch (const std::exception& e) {
                    rep.problems.push_back({"MC205", "registry", ctx.approvals_file,
                                            "invalid approval entry at line " + std::to_string(lineno) + ": " + e.what(),
                                            {}, ""});
                }
            }
        } catch (const std::exception& e) {
            rep.problems.push_back({"MC205", "registry", ctx.approvals_file, e.what(), {}, ""});
        }
    }

    if (ctx.has_git_repo) {
        string prev_approvals;
        if (git_show_head(ctx.git_repo_prefix, ctx.approvals_file, prev_approvals) && !prev_approvals.empty()) {
            if (!cur_approvals.starts_with(prev_approvals)) {
                rep.problems.push_back({"MC205", "registry", ctx.approvals_file,
                                        "approval audit log entries were edited, reordered or removed",
                                        {"restore existing lines of " + ctx.approvals_file + " from HEAD"},
                                        "tddmathcheck check registry"});
            } else if (cur_approvals != prev_approvals) {
                rep.notices.push_back({"registry", ctx.approvals_file, "drift vs HEAD: appended approval entry"});
            }
        }
    }

    if (!ctx.has_declared_matrix && !fs::exists(ctx.catalog_file)) return;

    if (ctx.catalog_file.empty() || !fs::exists(ctx.catalog_file)) {
        rep.problems.push_back({"MC201", "registry", layout().profiles_dir(),
                                "missing requirement catalog: " + ctx.catalog_file, {}, ""});
        return;
    }

    std::set<string> live;
    try {
        const Json catalog = Json::parse(read_file(ctx.catalog_file));
        if (catalog.value("schema", 0) != 1 || !catalog.contains("requirements") ||
            !catalog.at("requirements").is_array() || !catalog.contains("columns") ||
            !catalog.at("columns").is_object()) {
            rep.problems.push_back({"MC202", "registry", ctx.catalog_file, "invalid requirement catalog shape", {}, ""});
            return;
        }
        for (const auto& row : catalog.at("requirements")) {
            try {
                const string id = row.at("id").get<string>();
                identifier(id);
                if (!live.insert(id).second)
                    rep.problems.push_back({"MC202", "registry", ctx.catalog_file, "duplicate row " + id, {}, ""});
                if (row.at("title").get<string>().empty())
                    rep.problems.push_back({"MC202", "registry", ctx.catalog_file, "empty title for row " + id, {}, ""});
            } catch (const std::exception& e) {
                rep.problems.push_back({"MC202", "registry", ctx.catalog_file, e.what(), {}, ""});
            }
        }
    } catch (const std::exception& e) {
        rep.problems.push_back({"MC202", "registry", ctx.catalog_file, e.what(), {}, ""});
        return;
    }

    std::set<string> gone;
    string cur_retired;
    if (!ctx.retired_file.empty() && fs::exists(ctx.retired_file)) {
        try {
            relative_file(ctx.retired_file);
            cur_retired = read_file(ctx.retired_file);
            std::istringstream lines(cur_retired);
            size_t lineno = 0;
            for (string line; std::getline(lines, line);) {
                ++lineno;
                if (line.find_first_not_of(" \t\r") == string::npos) continue;
                try {
                    const Json entry = Json::parse(line);
                    const string id = entry.at("id").get<string>();
                    identifier(id);
                    const string title = entry.at("title").get<string>();
                    const string after = entry.at("retired_after").get<string>();
                    if (title.empty() || !is_hex64(after)) {
                        rep.problems.push_back({"MC203", "registry", ctx.retired_file,
                                                "invalid tombstone at line " + std::to_string(lineno), {}, ""});
                    }
                    if (!gone.insert(id).second) {
                        rep.problems.push_back({"MC203", "registry", ctx.retired_file,
                                                "duplicate tombstone " + id, {}, ""});
                    }
                } catch (const std::exception& e) {
                    rep.problems.push_back({"MC203", "registry", ctx.retired_file,
                                            "invalid tombstone at line " + std::to_string(lineno) + ": " + e.what(),
                                            {}, ""});
                }
            }
        } catch (const std::exception& e) {
            rep.problems.push_back({"MC203", "registry", ctx.retired_file, e.what(), {}, ""});
        }
    }

    std::set<string> both;
    std::ranges::set_intersection(live, gone, std::inserter(both, both.end()));
    if (!both.empty()) {
        rep.problems.push_back({"MC203", "registry", ctx.catalog_file, "both live and retired: " + join_set(both),
                                {"remove retired ID from live catalog or create a new ID"}, ""});
    }

    if (ctx.has_git_repo) {
        string prev_catalog;
        if (git_show_head(ctx.git_repo_prefix, ctx.catalog_file, prev_catalog) && !prev_catalog.empty()) {
            ctx.has_git_head = true;
            string prev_retired;
            if (!ctx.retired_file.empty()) git_show_head(ctx.git_repo_prefix, ctx.retired_file, prev_retired);

            if (!cur_retired.starts_with(prev_retired)) {
                rep.problems.push_back({"MC203", "registry", ctx.retired_file,
                                        "approved tombstones were edited, reordered or removed",
                                        {"restore existing lines of " + ctx.retired_file + " from HEAD"},
                                        "tddmathcheck check registry"});
            }

            try {
                const Json prev_cat = Json::parse(prev_catalog);
                std::set<string> prev_live, prev_gone;
                for (const auto& item : prev_cat.at("requirements")) prev_live.insert(item.at("id").get<string>());
                std::istringstream plines(prev_retired);
                for (string line; std::getline(plines, line);) {
                    if (line.find_first_not_of(" \t\r") == string::npos) continue;
                    prev_gone.insert(Json::parse(line).at("id").get<string>());
                }

                std::set<string> before = prev_live;
                before.insert(prev_gone.begin(), prev_gone.end());
                std::set<string> now = live;
                now.insert(gone.begin(), gone.end());
                std::set<string> lost;
                std::ranges::set_difference(before, now, std::inserter(lost, lost.end()));
                if (!lost.empty()) {
                    rep.problems.push_back({"MC204", "registry", ctx.catalog_file,
                                            "requirement id vanished without retirement: " + join_set(lost),
                                            {"restore from HEAD and use: tddmathcheck retire <id>"}, ""});
                }
                compute_head_drift(rep, ctx.git_repo_prefix, prev_cat, prev_gone);
            } catch (const std::exception& e) {
                rep.problems.push_back({"MC202", "registry", ctx.catalog_file,
                                        string("HEAD comparison failed: ") + e.what(), {}, ""});
            }
        }
    }
}

inline void validate_inventory_static(CheckReport& rep, const string& where, const Json& job, const string& inv_path) {
    const auto& ctx = rep.ctx;
    try {
        relative_file(inv_path);
        const Json inv = load_doc(inv_path);
        const string expected_scope = job.at("params").at("scope").get<string>();
        if (inv.value("scope", string{}) != expected_scope) {
            rep.problems.push_back({"MC207", "tasks", where,
                                    "inventory scope mismatch: expected " + expected_scope + ", got " +
                                        inv.value("scope", string{}),
                                    {}, ""});
            return;
        }
        const string backend = job.at("backend").get<string>();
        const bool check_inline = is_builtin_backend(backend);
        const auto entries = load_inventory_entries(inv, expected_scope);
        for (const auto& item : entries) {
            if (ctx.catalog_valid) {
                for (const auto& req_id : item.requirements) {
                    if (ctx.retired_ids.contains(req_id)) {
                        rep.problems.push_back({"MC207", "tasks", inv_path,
                                                cat_str("case ", item.id, " binds retired requirement ", req_id),
                                                {"remove binding or replace with an active requirement"}, ""});
                    } else if (!ctx.live_ids.contains(req_id)) {
                        rep.problems.push_back({"MC207", "tasks", inv_path,
                                                cat_str("case ", item.id, " binds unknown requirement ", req_id),
                                                {cat_str("enroll requirement with: tddmathcheck enroll ", req_id, " <title>")}, ""});
                    }
                }
            }
            if (check_inline) {
                const size_t sep = item.id.find("::");
                const std::string_view case_name =
                    (sep == string::npos) ? std::string_view(item.id) : std::string_view(item.id).substr(sep + 2);
                auto inline_ids = extract_inline_spec_ids(case_name);
                if (!inline_ids.empty()) {
                    std::ranges::sort(inline_ids);
                    std::vector<string> exp_sorted = item.requirements;
                    std::ranges::sort(exp_sorted);
                    const bool conflict = (backend == "junit")
                                              ? !std::ranges::includes(exp_sorted, inline_ids)
                                              : (exp_sorted != inline_ids);
                    if (conflict) {
                        rep.problems.push_back(
                            {"MC207",
                             "tasks",
                             inv_path,
                             cat_str("case ", item.id, " inline binding [", join_string_array(Json(inline_ids)),
                                     "] conflicts with inventory binding [", join_string_array(Json(exp_sorted)),
                                     "]"),
                             {"align inventory binding with inline [REQ:ID] tag or update the test name"},
                             "tddmathcheck check tasks"});
                    }
                }
            }
        }
    } catch (const std::exception& e) {
        rep.problems.push_back({"MC207", "tasks", inv_path, string("invalid inventory: ") + e.what(), {}, ""});
    }
}

inline void check_tasks(CheckReport& rep) {
    auto& ctx = rep.ctx;
    for (const auto& [key, err] : ctx.task_errors) {
        rep.problems.push_back({"MC206", "tasks", layout().task_path(key), err, {}, ""});
    }
    for (const auto& [key, job] : ctx.tasks) {
        const string where = layout().task_path(key);
        if (!ctx.referenced_tasks.contains(key)) {
            ctx.has_unreferenced = true;
            rep.notices.push_back({"tasks", where, "unreferenced task (not in matrix or any profile)"});
        }
        try {
            const string backend = job.at("backend").get<string>();
            if (!is_builtin_backend(backend)) {
                const fs::path adp = adapter(job);
                if (!fs::exists(adp))
                    rep.problems.push_back({"MC206", "tasks", where, "no adapter " + adp.string(), {}, ""});
            }

            const auto contracts = resolve_contracts(job, false, false);
            const auto subjects = resolve_subjects(job, false, false);
            assert_no_contract_subject_overlap(contracts, subjects);
            std::set<string> contract_set(contracts.begin(), contracts.end());
            std::set<string> input_set(contracts.begin(), contracts.end());
            input_set.insert(subjects.begin(), subjects.end());
            if (!is_builtin_backend(backend)) input_set.insert(adapter(job).generic_string());

            for (const auto& file : input_set) {
                relative_file(file);
                if (!fs::exists(file))
                    rep.problems.push_back({"MC206", "tasks", where, "missing input " + file, {}, ""});
            }
            if (job.contains("workspace_links")) {
                if (!job.at("workspace_links").is_array()) {
                    rep.problems.push_back({"MC206", "tasks", where, "workspace_links must be an array", {}, ""});
                } else {
                    for (const auto& link : job.at("workspace_links")) {
                        const string lstr = link.get<string>();
                        const string norm = relative_file(lstr).generic_string();
                        if (input_set.contains(norm)) {
                            rep.problems.push_back({"MC206", "tasks", where,
                                                    "workspace_link collides with declared input: " + norm, {}, ""});
                        }
                    }
                }
            }

            const auto& params = job.at("params");
            for (const char* name_of : {"entry", "dir", "inventory", "model"}) {
                if (!params.contains(name_of)) continue;
                const string value = params.at(name_of).get<string>();
                if (!fs::exists(value))
                    rep.problems.push_back({"MC206", "tasks", where,
                                            string("params.") + name_of + " does not exist: " + value, {}, ""});
            }
            if (params.contains("claim")) {
                const string claim = params.at("claim").get<string>();
                const fs::path as_path(claim);
                const bool path_like = claim.contains('/') || as_path.has_extension();
                fs::path resolved = as_path;
                if (!path_like && params.contains("dir"))
                    resolved = fs::path(params.at("dir").get<string>()) / (claim + ".v");
                if (!fs::exists(resolved))
                    rep.problems.push_back({"MC206", "tasks", where,
                                            "params.claim does not exist: " + resolved.string(), {}, ""});
            }
            if (params.contains("units") && params.contains("dir")) {
                for (const auto& unit : params.at("units")) {
                    const fs::path file = fs::path(params.at("dir").get<string>()) / (unit.get<string>() + ".v");
                    if (!fs::exists(file))
                        rep.problems.push_back({"MC206", "tasks", where, "missing unit " + file.string(), {}, ""});
                }
            }

            if (backend == "cases") {
                const string cases_jq = layout().adapters_dir() + "/cases.jq";
                if (!contract_set.contains(cases_jq)) {
                    rep.problems.push_back({"MC206", "tasks", where,
                                            "cases task must declare " + cases_jq + " in contracts",
                                            {cat_str("add ", cases_jq, " to contracts in ", where)}, ""});
                }
            }
            if (is_builtin_backend(backend)) {
                if (!params.contains("command") || !params.at("command").is_string() ||
                    params.at("command").get<string>().empty()) {
                    rep.problems.push_back({"MC206", "tasks", where,
                                            backend + " task must declare non-empty params.command", {}, ""});
                }
                if (backend == "junit" && (!params.contains("report_file") || !params.at("report_file").is_string() ||
                                           params.at("report_file").get<string>().empty())) {
                    rep.problems.push_back({"MC206", "tasks", where,
                                            "junit task must declare params.report_file", {}, ""});
                }
            }
            if (is_inventory_backend(backend)) {
                if (!params.contains("inventory") || !params.contains("scope")) {
                    rep.problems.push_back({"MC206", "tasks", where,
                                            backend + " task must declare params.inventory and params.scope", {}, ""});
                } else {
                    const string inv_path = params.at("inventory").get<string>();
                    if (!contract_set.contains(inv_path)) {
                        rep.problems.push_back({"MC206", "tasks", where, "inventory must be an approved contract",
                                                {cat_str("add ", inv_path, " to contracts in ", where)}, ""});
                    }
                    if (fs::exists(inv_path)) validate_inventory_static(rep, where, job, inv_path);
                }
            }
        } catch (const std::exception& e) {
            rep.problems.push_back({"MC206", "tasks", where, e.what(), {}, ""});
        }
    }
}

inline std::string_view pin_file_role(const Json& job, const string& path) {
    if (path.starts_with(layout().tasks_dir() + "/")) return "task";
    if (!is_builtin_backend(job.at("backend").get<string>()) && path == adapter(job).generic_string())
        return "adapter";
    return "contract";
}

inline std::vector<string> detect_contract_changes(const CheckContext& ctx, const string& prof_name,
                                                   const string& key, const Json& job, const string& approved_pin) {
    std::vector<string> notes;
    try {
        const Json cur = contract_file_hashes(job);

        if (fs::exists(ctx.approvals_file)) {
            Json matched_files;
            std::istringstream lines(read_file(ctx.approvals_file));
            for (string line; std::getline(lines, line);) {
                if (line.find_first_not_of(" \t\r") == string::npos) continue;
                try {
                    const Json entry = Json::parse(line);
                    if (entry.value("profile", string{}) == prof_name && entry.contains("tasks") &&
                        entry.at("tasks").contains(key)) {
                        const auto& t = entry.at("tasks").at(key);
                        if (t.value("new_pin", string{}) == approved_pin && t.contains("files") &&
                            t.at("files").is_object()) {
                            matched_files = t.at("files");
                        }
                    }
                } catch (const std::exception&) {
                    continue;
                }
            }
            if (matched_files.is_object()) {
                for (const auto& [path, h] : cur.items()) {
                    if (!matched_files.contains(path))
                        notes.push_back(cat_str("added ", pin_file_role(job, path), " '", path, "'"));
                    else if (matched_files.at(path) != h)
                        notes.push_back(cat_str("modified ", pin_file_role(job, path), " '", path, "'"));
                }
                for (const auto& [path, h] : matched_files.items()) {
                    (void)h;
                    if (!cur.contains(path))
                        notes.push_back(cat_str("removed ", pin_file_role(job, path), " '", path, "'"));
                }
                if (!notes.empty()) return notes;
            }
        }

        const fs::path latest_file = runs_dir() / ("latest-" + prof_name);
        if (fs::exists(latest_file)) {
            string run_id = trim_newlines(read_file(latest_file));
            const fs::path rep_file = runs_dir() / run_id / "report.json";
            if (fs::exists(rep_file)) {
                const Json saved = Json::parse(read_file(rep_file));
                if (saved.contains("tasks") && saved.at("tasks").contains(key)) {
                    const Json& old = saved.at("tasks").at(key);
                    if (old.value("pin", string{}) == approved_pin && old.contains("identity") &&
                        old.at("identity").is_object()) {
                        const Json& old_id = old.at("identity");
                        const string tp = layout().task_path(key);
                        if (old_id.value("task", string{}) != sha256(job.dump()))
                            notes.push_back(cat_str("modified task '", tp, "'"));
                        const Json& old_files = old_id.at("files");
                        for (const auto& [path, h] : cur.items()) {
                            if (path == tp) continue;
                            if (!old_files.contains(path) || old_files.at(path) != h)
                                notes.push_back(cat_str("modified ", pin_file_role(job, path), " '", path, "'"));
                        }
                        if (!notes.empty()) return notes;
                    }
                }
            }
        }

        if (ctx.has_git_repo) {
            for (const auto& [path, h] : cur.items()) {
                string prev;
                if (git_show_head(ctx.git_repo_prefix, path, prev) && h.get<string>() != sha256(prev))
                    notes.push_back(cat_str("modified ", pin_file_role(job, path), " '", path, "'"));
            }
        }
    } catch (const std::exception&) {
        return notes;
    }
    return notes;
}

inline void check_policies(CheckReport& rep) {
    const auto& ctx = rep.ctx;

    if (ctx.profiles.empty() && layout().modern) {
        rep.notices.push_back({"policies", layout().profiles_dir(), "no profiles configured yet"});
    }

    if (ctx.catalog_valid) {
        for (const auto& [col, decl] : ctx.catalog.at("columns").items()) {
            const string where = ctx.catalog_file;
            if (!ctx.tasks.contains(col)) {
                if (!ctx.task_errors.contains(col))
                    rep.problems.push_back({"MC208", "policies", where, "matrix column has no task: " + col, {}, ""});
                continue;
            }
            const Json& job = ctx.tasks.at(col);
            const string backend = job.at("backend").get<string>();
            if (is_inventory_backend(backend)) {
                if (!decl.contains("inventory") || decl.contains("requirements")) {
                    rep.problems.push_back({"MC208", "policies", where,
                                            cat_str(col, ": ", backend, " column must bind via inventory only"), {}, ""});
                    continue;
                }
                const string inventory = decl.at("inventory").get<string>();
                try {
                    const auto contracts = resolve_contracts(job, true, false);
                    if (std::ranges::find(contracts, inventory) == contracts.end())
                        rep.problems.push_back({"MC208", "policies", where,
                                                col + ": inventory must be an approved contract", {}, ""});
                } catch (const std::exception&) {
                    rep.problems.push_back({"MC208", "policies", where,
                                            col + ": inventory must be an approved contract", {}, ""});
                }
                if (!job.at("params").contains("inventory") || job.at("params").at("inventory") != inventory)
                    rep.problems.push_back({"MC208", "policies", where,
                                            col + ": params.inventory must name the same file", {}, ""});
            } else {
                if (decl.contains("inventory") || !decl.contains("requirements")) {
                    rep.problems.push_back({"MC208", "policies", where, col + ": invalid or absent bindings", {}, ""});
                    continue;
                }
                try {
                    auto bindings = distinct_names(decl.at("requirements"));
                    if (bindings.empty())
                        rep.problems.push_back({"MC208", "policies", where, col + ": empty bindings", {}, ""});
                    for (const auto& req_id : bindings) {
                        if (ctx.retired_ids.contains(req_id))
                            rep.problems.push_back({"MC208", "policies", where,
                                                    cat_str(col, " binds retired requirement ", req_id), {}, ""});
                        else if (!ctx.live_ids.contains(req_id))
                            rep.problems.push_back({"MC208", "policies", where,
                                                    cat_str(col, " binds unknown requirement ", req_id), {}, ""});
                    }
                } catch (const std::exception& e) {
                    rep.problems.push_back({"MC208", "policies", where, col + ": " + e.what(), {}, ""});
                }
            }
        }
    }

    for (const auto& [name, p] : ctx.profiles) {
        const string where = layout().profile_path(name);
        if (p.value("schema", 0) != 1)
            rep.problems.push_back({"MC208", "policies", where, "schema must be 1", {}, ""});
        if (!p.contains("requires") || !p.at("requires").is_object()) {
            rep.problems.push_back({"MC208", "policies", where, "requires must be an object", {}, ""});
            continue;
        }
        if (p.at("requires").empty())
            rep.problems.push_back({"MC208", "policies", where, "requires is empty", {}, ""});

        for (const auto& [key, req] : p.at("requires").items()) {
            if (!fs::exists(layout().task_path(key))) {
                rep.problems.push_back({"MC208", "policies", where, key + ": no task file", {}, ""});
                continue;
            }
            if (!ctx.tasks.contains(key)) continue;
            const Json& job = ctx.tasks.at(key);
            try {
                validate_requirement(req);
            } catch (const std::exception& e) {
                rep.problems.push_back({"MC208", "policies", where, key + ": " + e.what(), {}, ""});
            }
            try {
                const string pin = contract_pin(job);
                const string approved = req.value("pin", string{});
                if (approved.empty()) {
                    rep.problems.emplace_back("MC301", "policies", where,
                                              "contract pin not yet frozen '" + key + "'",
                                              std::vector<string>{"initial policy freeze requires explicit human review"},
                                              "tddmathcheck check policies");
                } else if (approved != pin) {
                    std::vector<string> notes = detect_contract_changes(ctx, name, key, job, approved);
                    notes.emplace_back("policy pin updates require explicit human review");
                    rep.problems.emplace_back("MC301", "policies", where,
                                              "contract pin mismatch '" + key + "'",
                                              std::move(notes),
                                              "tddmathcheck check policies");
                }
            } catch (const std::exception& e) {
                rep.problems.push_back({"MC208", "policies", where, key + ": cannot pin: " + e.what(), {}, ""});
            }
            if (p.contains("matrix") && ctx.catalog_valid && !ctx.catalog.at("columns").contains(key)) {
                rep.problems.push_back({"MC208", "policies", where, "unmapped task: " + key,
                                        {"add " + key + " to columns in " + ctx.catalog_file}, ""});
            }
        }

        if (p.value("strict_dag", false) && !ctx.dag.nodes.empty() && !ctx.dag.acyclic) {
            rep.problems.push_back({"MC407", "policies", where, "dependency graph contains cycle", {}, ""});
        }

        if (!p.contains("matrix")) continue;
        try {
            const auto& m = p.at("matrix");
            const string approved_m = m.value("sha256", string{});
            if (approved_m.empty()) {
                rep.problems.push_back({"MC302", "policies", where,
                                        "requirement catalog pin not yet frozen",
                                        {"initial policy freeze requires explicit human review"},
                                        "tddmathcheck check policies"});
            } else if (bundle_pin(m) != approved_m) {
                rep.problems.push_back({"MC302", "policies", where,
                                        "requirement catalog pin mismatch",
                                        {"policy pin updates require explicit human review"},
                                        "tddmathcheck check policies"});
            }
            if (ctx.catalog_valid && m.contains("required") && m.at("required").is_array()) {
                for (const auto& item : m.at("required")) {
                    const string id = item.get<string>();
                    if (!ctx.live_ids.contains(id))
                        rep.problems.push_back({"MC208", "policies", where,
                                                "required row is not in the catalog: " + id, {}, ""});
                }
            }
        } catch (const std::exception& e) {
            rep.problems.push_back({"MC208", "policies", where, e.what(), {}, ""});
        }
    }
}

inline Capability capability_of(const Json& job) {
    for (const auto& tool : job.at("tools"))
        if (executable(tool.get<string>()).empty())
            return {"missing", "missing tool " + tool.get<string>()};
    const string backend = job.at("backend").get<string>();
    if (is_builtin_backend(backend)) return {"probed-ok", "builtin " + backend + " runner"};
    const fs::path file = layout().adapter_probe(backend);
    if (!fs::exists(file)) return {"present-unprobed", "no " + file.string()};
    Probe result = run_probe(file, 30);
    return {result.rc == 0 ? "probed-ok" : "probe-failed", result.detail};
}

inline void check_capability(CheckReport& rep) {
    auto& ctx = rep.ctx;
    for (const auto& [name, p] : ctx.profiles) {
        if (!p.contains("requires") || !p.at("requires").is_object()) continue;
        size_t total = p.at("requires").size(), runnable = 0;
        std::vector<std::pair<string, Capability>> blocked;
        for (const auto& [key, req] : p.at("requires").items()) {
            (void)req;
            if (!ctx.task_capabilities.contains(key)) {
                if (ctx.tasks.contains(key))
                    ctx.task_capabilities[key] = capability_of(ctx.tasks.at(key));
                else if (ctx.task_errors.contains(key))
                    ctx.task_capabilities[key] = {"invalid", ctx.task_errors.at(key)};
                else
                    ctx.task_capabilities[key] = {"invalid", "no task file"};
            }
            const Capability& state = ctx.task_capabilities.at(key);
            if (state.state == "probed-ok") ++runnable;
            else blocked.emplace_back(key, state);
        }
        ctx.profile_runnable[name] = {runnable, total};
        if (runnable != total) ctx.capability_incomplete = true;
        ctx.profile_blocked[name] = std::move(blocked);
    }
}

inline void collect_dag_notices(CheckReport& rep) {
    auto& ctx = rep.ctx;
    if (ctx.dag.nodes.empty()) return;
    const string gwhere = layout().graph_file;
    if (!ctx.dag.acyclic) {
        rep.notices.push_back({"dag", gwhere,
                               "dependency cycle detected (" + std::to_string(ctx.dag.cycles.size()) + " SCC)"});
    }
    const auto orphans = orphan_modules(ctx.dag);
    if (!orphans.empty()) {
        string list;
        for (size_t i = 0; i < orphans.size() && i < 5; ++i) {
            if (i > 0) list += ", ";
            list += orphans[i];
        }
        if (orphans.size() > 5) list += ", ...";
        rep.notices.push_back({"dag", gwhere, "untested module nodes: " + list});
    }
    if (fs::exists(layout().graph_file)) {
        try {
            const DependencyGraph saved = graph_from_json(load_doc(layout().graph_file));
            const GraphDiff diff = diff_graphs(saved, ctx.dag);
            if (!diff.empty()) {
                rep.notices.push_back({"dag", gwhere,
                                       "topology drift vs saved graph (+" + std::to_string(diff.added_edges.size()) +
                                           "/-" + std::to_string(diff.removed_edges.size()) + " edges)"});
            }
        } catch (const std::exception&) {
            rep.notices.push_back({"dag", gwhere, "saved graph unreadable"});
        }
    }
}

inline CheckReport run_checks(const string& module_filter) {
    CheckReport rep;
    prepare_context(rep.ctx);
    const bool all = module_filter.empty();
    if ((all || module_filter == "policies" || module_filter == "dag") &&
        (layout().modern || fs::exists(layout().graph_file))) {
        rep.ctx.dag = collect_project_dag();
        collect_dag_notices(rep);
    }
    if (all || module_filter == "version") check_version(rep);
    if (all || module_filter == "registry") check_registry(rep);
    if (all || module_filter == "tasks") check_tasks(rep);
    if (all || module_filter == "policies") check_policies(rep);
    if (all || module_filter == "capability") check_capability(rep);
    return rep;
}

inline bool is_check_module(const string& name) {
    return name == "version" || name == "registry" || name == "tasks" ||
           name == "policies" || name == "capability";
}

inline int check_cli(const string& module_filter, bool strict, bool json_out, bool agent_mode = false) {
    if (!module_filter.empty() && !is_check_module(module_filter))
        throw UsageError("MC101", "unknown check module: " + module_filter +
                                  " (expected: version, registry, tasks, policies, capability)");

    CheckReport rep = run_checks(module_filter);
    const auto& ctx = rep.ctx;
    const bool all = module_filter.empty();

    if (strict) {
        if (ctx.has_unreferenced && (all || module_filter == "tasks")) {
            for (const auto& n : rep.notices) {
                if (n.module == "tasks") {
                    rep.problems.push_back({"MC406", "tasks", n.where, n.what, {}, ""});
                }
            }
        }
        if (ctx.capability_incomplete && (all || module_filter == "capability")) {
            for (const auto& [name, counts] : ctx.profile_runnable) {
                if (counts.first != counts.second) {
                    rep.problems.push_back({"MC406", "capability", layout().profile_path(name),
                                            "incomplete capability (" + std::to_string(counts.first) + "/" +
                                                std::to_string(counts.second) + " runnable)",
                                            {}, ""});
                }
            }
        }
    }

    auto module_ok = [&](const string& mod) -> bool {
        for (const auto& p : rep.problems)
            if (p.module == mod) return false;
        if (strict && mod == "capability" && ctx.capability_incomplete) return false;
        if (strict && mod == "tasks" && ctx.has_unreferenced) return false;
        return true;
    };

    const bool ok = rep.problems.empty() &&
                    (!strict || ((!ctx.capability_incomplete || (!all && module_filter != "capability")) &&
                                 (!ctx.has_unreferenced || (!all && module_filter != "tasks"))));

    if (json_out) {
        Json probs = Json::array();
        for (const auto& p : rep.problems) {
            Json item = {{"code", p.code}, {"module", p.module}, {"where", p.where}, {"what", p.what}};
            if (!p.notes.empty()) item["notes"] = p.notes;
            if (!p.fix.empty()) item["fix"] = p.fix;
            if (!p.repro.empty()) item["repro"] = p.repro;
            probs.push_back(std::move(item));
        }
        Json drift = Json::array(), unref = Json::array(), dag_notices = Json::array();
        for (const auto& n : rep.notices) {
            Json item = {{"module", n.module}, {"where", n.where}, {"what", n.what}};
            if (n.module == "registry") drift.push_back(std::move(item));
            else if (n.module == "dag") dag_notices.push_back(std::move(item));
            else unref.push_back(std::move(item));
        }
        Json caps = Json::object();
        for (const auto& [name, counts] : ctx.profile_runnable) {
            Json blocked = Json::array();
            for (const auto& [task_id, st] : ctx.profile_blocked.at(name))
                blocked.push_back({{"task", task_id}, {"state", st.state}, {"detail", st.detail}});
            caps[name] = {{"runnable", counts.first}, {"total", counts.second}, {"blocked", blocked}};
        }
        Json mods = Json::object();
        for (const auto* mod : {"version", "registry", "tasks", "policies", "capability"})
            if (all || module_filter == mod) mods[mod] = module_ok(mod) ? "ok" : "failed";
        Json out = {{"tool", "tddmathcheck"},
                    {"version", TDDMATHCHECK_VERSION},
                    {"self", sha256(read_file("/proc/self/exe"))},
                    {"strict", strict},
                    {"ok", ok},
                    {"modules", mods},
                    {"project", {{"catalog", ctx.catalog_file},
                                 {"rows", ctx.live_ids.size()},
                                 {"required", ctx.required_count},
                                 {"tombstones", ctx.tombstones},
                                 {"tasks", ctx.tasks.size() + ctx.task_errors.size()},
                                 {"git_head", ctx.has_git_head}}},
                    {"problems", probs},
                    {"drift", drift},
                    {"unreferenced", unref},
                    {"dag", dag_notices},
                    {"capability", caps}};
        std::cout << out.dump(2) << '\n';
        return ok ? 0 : 1;
    }

    if (agent_mode) {
        std::cout << "@STATE " << (ok ? "PASS" : "BLOCKED") << " check=" << (module_filter.empty() ? "all" : module_filter)
                  << " rows=" << ctx.live_ids.size() << " tasks=" << (ctx.tasks.size() + ctx.task_errors.size()) << '\n';
        for (const auto& p : rep.problems) {
            std::cout << "@ERR   [" << p.code << "] " << p.where << ": " << p.what << '\n';
        }
        bool has_pin_drift = false;
        bool has_pending_freeze = false;
        bool has_cycle = false;
        for (const auto& p : rep.problems) {
            if (p.code == "MC301" || p.code == "MC302") {
                if (p.what.contains("not yet frozen")) has_pending_freeze = true;
                else has_pin_drift = true;
            }
            if (p.code == "MC407") has_cycle = true;
        }
        if (has_pin_drift) {
            std::cout << "@ACTION STOP_HUMAN_REVIEW | Contract or catalog pin changed. Stop and report @ERR to human.\n";
        } else if (has_pending_freeze) {
            std::cout << "@ACTION STOP_INITIAL_FREEZE | Initial contract not yet frozen. Ask human to review and lock policy.\n";
        } else if (has_cycle) {
            std::cout << "@ACTION BREAK_CYCLE | Remove dependency cycle, then run: tddmathcheck check\n";
        } else if (!ok) {
            std::cout << "@ACTION FIX_CONFIG | Resolve @ERR, then run: tddmathcheck check\n";
        } else {
            std::cout << "@ACTION DONE | Static coherence checks passed.\n";
        }
        return ok ? 0 : 1;
    }

    std::cout << "tddmathcheck " TDDMATHCHECK_VERSION << "  self " << sha256(read_file("/proc/self/exe"))
              << "\n\nproject\n";
    std::cout << "  catalog      " << ctx.catalog_file << "   " << ctx.live_ids.size() << " rows, "
              << ctx.required_count << " required\n";
    std::cout << "  tombstones   " << ctx.tombstones << "\n";
    std::cout << "  policies     ";
    for (const auto& [name, p] : ctx.profiles) {
        (void)p;
        std::cout << name << " ";
    }
    std::cout << "\n  tasks        " << (ctx.tasks.size() + ctx.task_errors.size()) << "\n\n";

    std::cout << "modules\n";
    for (const auto* mod : {"version", "registry", "tasks", "policies", "capability"}) {
        if (!all && module_filter != mod) continue;
        std::cout << "  " << std::left << std::setw(12) << mod << (module_ok(mod) ? "ok" : "FAILED") << "\n";
    }
    std::cout << std::right << "\n";

    std::cout << "coherence    " << (rep.problems.empty() ? "ok" : "FAILED") << "\n";
    for (const auto& p : rep.problems) {
        std::cout << "  " << p.where << ": error[" << p.code << "]: " << p.what << "\n";
        for (const auto& note : p.notes)
            std::cout << "    note[" << p.code << "]: " << note << "\n";
        if (!p.fix.empty())
            std::cout << "    fix[" << p.code << "]: " << p.fix << "\n";
        if (!p.repro.empty())
            std::cout << "    repro[" << p.code << "]: " << p.repro << "\n";
    }
    if (!rep.problems.empty()) std::cout << "\n";

    std::vector<Notice> drift_list, unref_list, dag_list;
    for (const auto& n : rep.notices) {
        if (n.module == "registry") drift_list.push_back(n);
        else if (n.module == "dag") dag_list.push_back(n);
        else unref_list.push_back(n);
    }
    if (!drift_list.empty()) {
        std::cout << "drift vs HEAD\n";
        for (const auto& n : drift_list) std::cout << "  " << n.where << ": " << n.what << "\n";
        std::cout << "\n";
    }
    if (!unref_list.empty()) {
        std::cout << "unreferenced\n";
        for (const auto& n : unref_list) std::cout << "  " << n.where << ": " << n.what << "\n";
        std::cout << "\n";
    }
    if (!dag_list.empty()) {
        std::cout << "topology\n";
        for (const auto& n : dag_list) std::cout << "  " << n.where << ": " << n.what << "\n";
        std::cout << "\n";
    }

    if (all || module_filter == "capability") {
        std::cout << "capability\n";
        if (ctx.profiles.empty()) std::cout << "  no profiles declared\n";
        for (const auto& [name, p] : ctx.profiles) {
            if (!p.contains("requires") || !p.at("requires").is_object()) continue;
            const auto& [runnable, total] = ctx.profile_runnable.at(name);
            std::cout << "  " << name << "  " << runnable << "/" << total << " runnable";
            if (p.contains("matrix") && p.at("matrix").contains("required"))
                std::cout << "   " << p.at("matrix").at("required").size() << " required";
            std::cout << "\n";
            for (const auto& [key, state] : ctx.profile_blocked.at(name)) {
                std::cout << "    " << key << "  " << state.state << "\n";
                if (!state.detail.empty()) std::cout << "      " << state.detail << "\n";
            }
        }
        std::cout << "\n";
    }

    std::cout << "this describes capability, not truth.\n";
    return ok ? 0 : 1;
}
