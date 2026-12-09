// Project scaffolder: legacy starter template and zero-intrusion --bare .tddmc/ skeleton.
#pragma once

#include "engine/check.hpp"
#include "embedded_template.hpp"

inline int init_bare_project(const fs::path& dir, int bin_mode) {
    const fs::path target = fs::absolute(dir).lexically_normal();
    if (fs::exists(target) && !fs::is_directory(target))
        throw UsageError("MC101", "target is not a directory: " + dir.string());

    const fs::path sidecar = target / ".tddmc";
    if (fs::exists(sidecar / "manifest.json"))
        throw UsageError("MC101", "refusing to overwrite existing project: " + (sidecar / "manifest.json").string());

    const auto file_perms = fs::perms::owner_read | fs::perms::owner_write |
                            fs::perms::group_read | fs::perms::others_read;
    const auto exec_perms = file_perms | fs::perms::owner_exec |
                            fs::perms::group_exec | fs::perms::others_exec;

    fs::create_directories(sidecar / "profiles");
    fs::create_directories(sidecar / "tasks");
    fs::create_directories(sidecar / "inventories");
    fs::create_directories(sidecar / "adapters");
    fs::create_directories(sidecar / "run");

    const fs::path manifest = sidecar / "manifest.json";
    write_file(manifest, "{\"schema\":1,\"tool\":\"tddmathcheck\",\"version\":\"" TDDMATHCHECK_VERSION
                         "\",\"layout\":\"tddmc\"}\n");
    fs::permissions(manifest, file_perms, fs::perm_options::replace);

    const fs::path gi = sidecar / ".gitignore";
    if (!fs::exists(gi)) {
        write_file(gi, "run/\n");
        fs::permissions(gi, file_perms, fs::perm_options::replace);
    }

    const fs::path matrix = sidecar / "matrix.json";
    if (!fs::exists(matrix)) {
        write_file(matrix, "{\n  \"schema\": 1,\n  \"requirements\": [],\n  \"columns\": {}\n}\n");
        fs::permissions(matrix, file_perms, fs::perm_options::replace);
    }

    for (const char* log_name : {"retired.jsonl", "approvals.jsonl"}) {
        const fs::path p = sidecar / log_name;
        if (!fs::exists(p)) {
            write_file(p, "");
            fs::permissions(p, file_perms, fs::perm_options::replace);
        }
    }

    bool staged_bin = false;
    if (bin_mode > 0) {
        const string self_bytes = read_file("/proc/self/exe");
        const fs::path bin_dst = sidecar / "bin/tddmathcheck";
        fs::create_directories(bin_dst.parent_path());
        write_file(bin_dst, self_bytes);
        fs::permissions(bin_dst, exec_perms, fs::perm_options::replace);
        staged_bin = true;
    }

    {
        LayoutGuard guard;
        fs::current_path(target);
        set_layout(make_modern_layout());
        const CheckReport rep = run_checks("");
        if (!rep.problems.empty())
            throw InternalError("MC500", "generated bare project failed coherence check: " + rep.problems.front().what);
    }

    std::cout << "initialized bare .tddmc/ sidecar in " << dir.string() << '\n';
    if (staged_bin) std::cout << "  bundled .tddmc/bin/tddmathcheck (" << TDDMATHCHECK_VERSION << ")\n";
    std::cout << "  next: " << (dir == "." ? "" : "cd " + dir.string() + " && ")
              << "tddmathcheck check\n";
    return 0;
}

inline int init_project(const fs::path& dir, int bin_mode, bool bare = false) {
    if (bare) return init_bare_project(dir, bin_mode);

    const fs::path target = fs::absolute(dir).lexically_normal();
    if (fs::exists(target) && !fs::is_directory(target))
        throw UsageError("MC101", "target is not a directory: " + dir.string());

    const string self_bytes = read_file("/proc/self/exe");
    const string self_sha = sha256(self_bytes);
    bool stage_bin = false;
    if (bin_mode > 0) {
        stage_bin = true;
    } else if (bin_mode == 0) {
        const fs::path on_path = executable("tddmathcheck");
        stage_bin = on_path.empty() || sha256(read_file(on_path)) != self_sha;
    }

    auto check_absent = [&](const fs::path& rel) {
        const fs::path p = target / rel;
        if (fs::exists(p) || fs::is_symlink(p))
            throw UsageError("MC101", "refusing to overwrite existing file: " + p.string());
    };
    for (const auto& item : EMBEDDED_TEMPLATE) check_absent(item.path);
    check_absent("tddmathcheck.json");
    check_absent("config/profiles/local.json");
    if (stage_bin) check_absent("bin/tddmathcheck");

    const auto file_perms = fs::perms::owner_read | fs::perms::owner_write |
                            fs::perms::group_read | fs::perms::others_read;
    const auto exec_perms = file_perms | fs::perms::owner_exec |
                            fs::perms::group_exec | fs::perms::others_exec;

    fs::create_directories(target);
    for (const auto& item : EMBEDDED_TEMPLATE) {
        const fs::path dst = target / item.path;
        fs::create_directories(dst.parent_path());
        write_file(dst, item.content);
        fs::permissions(dst, item.executable ? exec_perms : file_perms, fs::perm_options::replace);
    }

    const fs::path manifest = target / "tddmathcheck.json";
    write_file(manifest, "{\"schema\":1,\"tool\":\"tddmathcheck\",\"version\":\"" TDDMATHCHECK_VERSION "\"}\n");
    fs::permissions(manifest, file_perms, fs::perm_options::replace);

    if (stage_bin) {
        const fs::path bin_dst = target / "bin/tddmathcheck";
        fs::create_directories(bin_dst.parent_path());
        write_file(bin_dst, self_bytes);
        fs::permissions(bin_dst, exec_perms, fs::perm_options::replace);
    }

    {
        LayoutGuard guard;
        fs::current_path(target);
        set_layout(make_legacy_layout());

        const string pin = contract_pin(task("hello.behavior"));
        const string matrix_sha = sha256(read_file("config/matrix.json") + read_file("config/retired.jsonl"));
        const Json policy = {
            {"schema", 1},
            {"requires", {{"hello.behavior", {{"kind", "tested"}, {"pin", pin}}}}},
            {"matrix", {{"file", "config/matrix.json"},
                        {"retired", "config/retired.jsonl"},
                        {"sha256", matrix_sha},
                        {"required", {"HELLO-01"}}}}};
        fs::create_directories("config/profiles");
        write_json("config/profiles/local.json", policy);
        fs::permissions("config/profiles/local.json", file_perms, fs::perm_options::replace);

        const CheckReport rep = run_checks("");
        if (!rep.problems.empty())
            throw InternalError("MC500", "generated project failed coherence check: " + rep.problems.front().what);
    }

    std::cout << "initialized spec-flow project in " << dir.string() << '\n';
    if (stage_bin) std::cout << "  bundled ./bin/tddmathcheck (" << TDDMATHCHECK_VERSION << ")\n";
    std::cout << "  next: " << (dir == "." ? "" : "cd " + dir.string() + " && ") << "make verify\n";
    return 0;
}
