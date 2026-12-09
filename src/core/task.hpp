// Task definitions, input/glob resolution, dual contract pinning, workspace_links, and staging.
#pragma once

#include <algorithm>
#include <set>
#include <vector>

#include "core/glob.hpp"
#include "core/layout.hpp"

inline bool is_builtin_backend(const string& backend) {
    return backend == "junit" || backend == "tap" || backend == "go-test" || backend == "cargo-test";
}

inline bool is_inventory_backend(const string& backend) {
    return backend == "cases" || is_builtin_backend(backend);
}

inline Json task(const string& id) {
    identifier(id);
    const fs::path file = layout().task_path(id);
    if (!fs::exists(file))
        throw UsageError("MC206", "unknown task '" + id + "'" + available_tasks_suffix());
    Json job = Json::parse(read_file(file));
    if (job.at("id") != id || job.at("schema") != 1)
        throw UsageError("MC206", "bad task identity: " + id);
    identifier(job.at("backend").get<string>());
    return job;
}

inline fs::path adapter(const Json& job) {
    return layout().adapter_script(job.at("backend").get<string>());
}

inline std::vector<string> resolve_contracts(const Json& job, bool allow_empty_glob = false,
                                             bool require_literal_exists = true) {
    return expand_path_specs(job.at("contracts"), "contracts", allow_empty_glob, require_literal_exists);
}

inline std::vector<string> resolve_subjects(const Json& job, bool allow_empty_glob = false,
                                            bool require_literal_exists = true) {
    return expand_path_specs(job.at("subjects"), "subjects", allow_empty_glob, require_literal_exists);
}

inline void assert_no_contract_subject_overlap(const std::vector<string>& contracts,
                                               const std::vector<string>& subjects) {
    std::set<string> cset(contracts.begin(), contracts.end());
    for (const auto& s : subjects) {
        if (cset.contains(s)) {
            throw UsageError("MC206", "path declared in both contracts and subjects: " + s);
        }
    }
}

inline Json declared_inputs(const Json& job) {
    const auto contracts = resolve_contracts(job);
    const auto subjects = resolve_subjects(job);
    assert_no_contract_subject_overlap(contracts, subjects);
    Json names = Json::array();
    for (const auto& c : contracts) names.push_back(c);
    for (const auto& s : subjects) names.push_back(s);
    const string backend = job.at("backend").get<string>();
    if (!is_builtin_backend(backend)) names.push_back(adapter(job).generic_string());
    return names;
}

// The policy approves the proposition, its bounds, the contract files, and the adapter.
// Subjects (and subject glob patterns) may evolve without policy edits, then must be re-verified.
inline string contract_pin(const Json& job) {
    Json pinned = job;
    const auto contracts = resolve_contracts(job);
    Json ch = Json::object();
    for (const auto& name : contracts) {
        const fs::path p = relative_file(name);
        if (!fs::exists(p)) throw UsageError("MC206", "missing contract file: " + name);
        ch[name] = sha256(read_file(p));
    }
    pinned["contractHashes"] = std::move(ch);
    const string backend = job.at("backend").get<string>();
    if (is_builtin_backend(backend)) {
        pinned["adapterHash"] = "builtin:" + backend + ":v1";
    } else {
        const fs::path adp = adapter(job);
        if (!fs::exists(adp)) throw UsageError("MC206", "missing adapter: " + adp.string());
        pinned["adapterHash"] = sha256(read_file(adp));
    }
    return sha256(pinned.dump());
}

inline Json contract_file_hashes(const Json& job) {
    Json hashes = Json::object();
    const string id = job.at("id").get<string>();
    const fs::path tp = layout().task_path(id);
    if (!fs::exists(tp)) throw UsageError("MC206", "missing task file: " + tp.string());
    hashes[tp.generic_string()] = sha256(read_file(tp));
    for (const auto& name : resolve_contracts(job)) {
        const fs::path p = relative_file(name);
        if (!fs::exists(p)) throw UsageError("MC206", "missing contract file: " + name);
        hashes[name] = sha256(read_file(p));
    }
    const string backend = job.at("backend").get<string>();
    if (!is_builtin_backend(backend)) {
        const fs::path adp = adapter(job);
        if (!fs::exists(adp)) throw UsageError("MC206", "missing adapter: " + adp.string());
        hashes[adp.generic_string()] = sha256(read_file(adp));
    }
    return hashes;
}

struct WorkspaceLinksGuard {
    std::vector<fs::path> created_links;

    WorkspaceLinksGuard() = default;
    WorkspaceLinksGuard(const WorkspaceLinksGuard&) = delete;
    WorkspaceLinksGuard& operator=(const WorkspaceLinksGuard&) = delete;

    void stage_links(const Json& job, const fs::path& stage, const std::set<string>& occupied_paths) {
        if (stage.empty() || !job.contains("workspace_links")) return;
        const auto& links = job.at("workspace_links");
        if (!links.is_array()) throw UsageError("MC206", "workspace_links must be an array");
        std::error_code ec;
        for (const auto& item : links) {
            const string raw = item.get<string>();
            const fs::path rel = relative_file(raw);
            const string rel_str = rel.generic_string();
            if (occupied_paths.contains(rel_str))
                throw UsageError("MC206", "workspace_link collides with declared input: " + rel_str);
            if (!fs::exists(rel, ec)) continue;  // optional dependency dir absent on clean clone
            const fs::path dst = stage / rel;
            if (fs::exists(dst, ec) || fs::is_symlink(dst, ec)) continue;
            if (!dst.parent_path().empty()) fs::create_directories(dst.parent_path(), ec);
            const fs::path target = fs::absolute(rel);
            fs::create_symlink(target, dst, ec);
            if (ec) throw InternalError("MC501", cat_str("cannot stage workspace_link ", rel_str, ": ", ec.message()));
            created_links.push_back(dst);
        }
    }

    void cleanup() {
        std::error_code ec;
        for (const auto& created_link : std::views::reverse(created_links)) {
            if (fs::is_symlink(created_link, ec)) fs::remove(created_link, ec);
        }
        created_links.clear();
    }

    ~WorkspaceLinksGuard() { cleanup(); }
};

inline Json identity(const Json& job, const fs::path& stage = {}) {
    Json files = Json::object(), tools = Json::object(), env = Json::object();
    for (const auto& f : declared_inputs(job)) {
        string name = f.get<string>();
        const auto path = relative_file(name);
        if (!fs::exists(path)) throw UsageError("MC206", "missing input file: " + name);
        const string bytes = read_file(path);
        files[name] = sha256(bytes);
        if (!stage.empty()) {
            fs::create_directories((stage / path).parent_path());
            write_file(stage / path, bytes);
            if (access(path.c_str(), X_OK) == 0) {
                fs::permissions(stage / path,
                                fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec,
                                fs::perm_options::add);
            }
        }
    }
    for (const auto& t : job.at("tools")) {
        string name = t.get<string>();
        auto bin = executable(name);
        if (bin.empty()) tools[name] = nullptr;
        else tools[name] = {{"path", bin.string()}, {"sha256", sha256(read_file(bin))}};
    }
    for (const auto& k : job.at("env")) {
        const char* value = std::getenv(k.get_ref<const string&>().c_str());
        env[k.get<string>()] = value ? Json(sha256(value)) : Json(nullptr);
    }
    if (const char* lock = std::getenv("TDDMATHCHECK_TOOLCHAIN_LOCK")) {
        if (!fs::exists(lock)) throw UsageError("MC101", string("toolchain lock file does not exist: ") + lock);
        env["toolchain_lock_sha256"] = sha256(read_file(lock));
    }
    return {{"task", sha256(job.dump())},
            {"files", files},
            {"tools", tools},
            {"env", env},
            {"driver", sha256(read_file("/proc/self/exe"))}};
}

inline Json profile(const string& name) {
    identifier(name);
    const fs::path file = layout().profile_path(name);
    if (!fs::exists(file))
        throw UsageError("MC101", "unknown profile '" + name + "'" + available_profiles_suffix());
    Json p = Json::parse(read_file(file));
    if (p.at("schema") != 1 || !p.at("requires").is_object() || p.at("requires").empty())
        throw UsageError("MC208", "policy must require at least one task");
    return p;
}

inline bool accepted(const Json& evidence, const Json& requirement) {
    return evidence.at("outcome") == requirement.at("kind") &&
           evidence.at("pin") == requirement.at("pin");
}

// Reserve failures globally. A plugin may add a new positive kind.
inline void validate_requirement(const Json& req) {
    static const std::set<string> failures = {
        "unapproved", "unavailable", "timeout", "tool-error", "changed-during-run", "unknown",
        "counterexample", "vacuous", "insufficient-bound", "open-assumptions", "invalid-report",
        "inventory-mismatch", "skipped", "partial", "stale", "missing-evidence"};
    string kind = req.at("kind").get<string>();
    identifier(kind);
    if (failures.contains(kind)) throw UsageError("MC208", "policy accepts a failure outcome: " + kind);
}

inline string new_run() {
    string pattern = (runs_dir() / "run-XXXXXX").string();
    if (!mkdtemp(pattern.data())) throw InternalError("MC501", "cannot allocate run directory");
    return fs::path(pattern).filename().string();
}

inline void seal_readonly(const fs::path& target) {
    const auto ro = fs::perms::owner_read | fs::perms::group_read | fs::perms::others_read;
    std::error_code ec;
    if (fs::is_symlink(target, ec)) return;
    if (fs::is_regular_file(target, ec)) {
        fs::permissions(target, ro, fs::perm_options::replace);
    } else if (fs::is_directory(target, ec)) {
        fs::recursive_directory_iterator it(target, fs::directory_options::skip_permission_denied, ec);
        for (const fs::recursive_directory_iterator end; it != end; it.increment(ec)) {
            if (it->is_symlink(ec)) {
                if (it->is_directory(ec)) it.disable_recursion_pending();
                continue;
            }
            if (it->is_regular_file(ec)) fs::permissions(it->path(), ro, fs::perm_options::replace);
        }
    }
}

inline Json artifact_hashes(const fs::path& dir) {
    Json hashes = Json::object();
    std::error_code ec;
    fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec);
    for (const fs::recursive_directory_iterator end; it != end; it.increment(ec)) {
        if (it->is_symlink(ec)) {
            if (it->is_directory(ec)) it.disable_recursion_pending();
            continue;
        }
        if (it->is_regular_file(ec)) {
            auto name = fs::relative(it->path(), dir).generic_string();
            hashes[name] = sha256(read_file(it->path()));
        }
    }
    return hashes;
}

inline void prune_staged_inputs(const fs::path& stage, const Json& inputs) {
    if (stage.empty() || !inputs.contains("files") || !inputs.at("files").is_object()) return;
    std::error_code ec;
    for (const auto& [name, h] : inputs.at("files").items()) {
        (void)h;
        const fs::path staged_file = stage / relative_file(name);
        if (fs::exists(staged_file, ec) || fs::is_symlink(staged_file, ec)) {
            fs::remove(staged_file, ec);
        }
    }
    std::vector<fs::path> dirs;
    fs::recursive_directory_iterator it(stage, fs::directory_options::skip_permission_denied, ec);
    for (const fs::recursive_directory_iterator end; it != end; it.increment(ec)) {
        if (it->is_directory(ec) && !it->is_symlink(ec)) dirs.push_back(it->path());
    }
    std::ranges::sort(dirs, [](const fs::path& a, const fs::path& b) {
        return a.native().size() > b.native().size();
    });
    for (const auto& d : dirs) {
        if (fs::is_empty(d, ec)) fs::remove(d, ec);
    }
}
