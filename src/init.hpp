// Project scaffolder embedding the starter template inside the driver binary.
#pragma once

#include "embedded_template.hpp"

struct CwdGuard {
    fs::path prev;
    ~CwdGuard() {
        std::error_code ec;
        fs::current_path(prev, ec);
    }
};

inline int init_project(const fs::path& dir, int bin_mode) {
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
        CwdGuard guard{fs::current_path()};
        fs::current_path(target);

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
