// Thin CLI router & global argument parsing.
#include <sys/file.h>

#include <charconv>

#include "commands/adopt.hpp"
#include "commands/edit.hpp"
#include "commands/init.hpp"
#include "commands/selftest.hpp"
#include "engine/report.hpp"
#include "engine/scope.hpp"
#include "engine/verify.hpp"

void print_help() {
    std::cout <<
        "tddmathcheck " TDDMATHCHECK_VERSION " - spec-flow contract and evidence driver\n\n"
        "Usage:\n"
        "  tddmathcheck [-C DIR] <command> [args...]\n\n"
        "Project setup & standalone commands (run anywhere):\n"
        "  init [DIR] [--bare] [--bin|--no-bin]\n"
        "                               Create starter project or bare .tddmc/ sidecar\n"
        "  adopt [DIR] [--from ECO] [--bin|--no-bin]\n"
        "                               Adopt existing bun/pytest/go/cargo repo into .tddmc/\n"
        "  prime                        Print zero-shot Flash agent protocol card (<150 tokens)\n"
        "  --selftest                   Run embedded coherence & unit self-tests\n"
        "  --version | -V               Print version and driver SHA-256\n"
        "  --help | -h | help [CMD]     Show general or command-specific help\n\n"
        "Project commands (auto-locate .tddmc/manifest.json or config/profiles):\n"
        "  check [MODULE] [--strict] [--json]\n"
        "                               Static checks (version | registry | tasks | policies | capability)\n"
        "  verify PROFILE [--json] [--no-report]\n"
        "                               Execute tasks, record sealed evidence, and update merged report\n"
        "  refresh PROFILE [--json] [--no-report]\n"
        "                               Re-execute only stale tasks (requires TDDMATHCHECK_TOOLCHAIN_LOCK)\n"
        "  gate PROFILE [--json]        Verify latest run evidence still matches current files\n"
        "  report PROFILE [RC]          Write merged report from latest run\n"
        "  brief PROFILE [--max-failures N] [--json]\n"
        "                               Emit compact action-focused 1D agent brief (query only; exits 0 even if BLOCKED)\n"
        "  trace PROFILE [ID] [--json]  Inspect evidence edges and DAG modules for requirement or task\n"
        "  graph [--refresh] [--json]   Inspect or refresh project dependency DAG\n"
        "  pins [TASK...] [--json]      Print current contract fingerprints\n"
        "  scope [PROFILE] [--json]     Export protected read-only and subject path boundaries\n"
        "  approve PROFILE [TASK...] --reason MSG\n"
        "                               Approve current task and matrix fingerprints (TTY + audit log)\n"
        "  draft TASK [--sync]          Draft inventory (and optionally sync matrix) from test run\n"
        "  enroll ID TITLE [TASK...]    Add a requirement to matrix.json\n"
        "  retire ID                    Retire an unbound requirement into retired.jsonl\n\n"
        "Global options:\n"
        "  -C, --directory DIR          Change directory before running command\n\n"
        "Exit codes: 0 = ok/passed, 1 = check/gate blocked, 2 = usage/configuration error, 3 = internal error\n";
}

void print_command_help(const string& cmd) {
    if (cmd.empty()) {
        print_help();
        return;
    }
    if (cmd == "init") {
        std::cout << "Usage: tddmathcheck init [DIR] [--bare] [--bin|--no-bin]\n\n"
                     "Create a starter project root or a bare .tddmc/ sidecar in DIR (default: '.').\n"
                     "  --bare    Create only minimal .tddmc/ sidecar without touching root files\n"
                     "  --bin     Always bundle tddmathcheck binary\n"
                     "  --no-bin  Do not bundle tddmathcheck binary\n";
    } else if (cmd == "adopt") {
        std::cout << "Usage: tddmathcheck adopt [DIR] [--from bun|pytest|go|cargo] [--bin|--no-bin]\n\n"
                     "Adopt an existing repository without modifying any existing project files.\n"
                     "Generates .tddmc/ sidecar, drafts top-level suite requirements, and captures DAG.\n";
    } else if (cmd == "check") {
        std::cout << "Usage: tddmathcheck check [MODULE] [--strict] [--json]\n\n"
                     "Run static coherence, registry, task, policy, and capability checks.\n"
                     "  Modules: version | registry | tasks | policies | capability\n"
                     "  --strict  Fail on incomplete capability or unreferenced tasks\n"
                     "  --json    Emit structured JSON report\n";
    } else if (cmd == "verify") {
        std::cout << "Usage: tddmathcheck verify PROFILE [--json] [--no-report]\n\n"
                     "Execute all tasks required by PROFILE, seal evidence, run gate, and write merged report.\n";
    } else if (cmd == "refresh") {
        std::cout << "Usage: tddmathcheck refresh PROFILE [--json] [--no-report]\n\n"
                     "Re-execute only stale tasks; reuses prior evidence when TDDMATHCHECK_TOOLCHAIN_LOCK is set.\n";
    } else if (cmd == "gate") {
        std::cout << "Usage: tddmathcheck gate PROFILE [--json]\n\n"
                     "Verify latest run evidence for PROFILE still matches current files and policy.\n";
    } else if (cmd == "report") {
        std::cout << "Usage: tddmathcheck report PROFILE [EXIT_STATUS]\n\n"
                     "Project latest run report for PROFILE into merged.json.\n";
    } else if (cmd == "brief") {
        std::cout << "Usage: tddmathcheck brief <profile> [--max-failures N] [--json]\n\n"
                     "Emit action-focused 1D context brief and refresh brief.txt.\n"
                     "Pure query command: always exits 0 even when @STATE is BLOCKED (use gate/verify for exit code 1).\n";
    } else if (cmd == "prime") {
        std::cout << "Usage: tddmathcheck prime\n\n"
                     "Print compact zero-shot Flash agent protocol card.\n";
    } else if (cmd == "trace") {
        std::cout << "Usage: tddmathcheck trace PROFILE [ID] [--json]\n\n"
                     "Inspect requirement or task evidence edges and DAG module subgraph.\n";
    } else if (cmd == "graph") {
        std::cout << "Usage: tddmathcheck graph [--refresh] [--json]\n\n"
                     "Inspect saved dependency DAG or recompute it read-only (--refresh).\n";
    } else if (cmd == "pins") {
        std::cout << "Usage: tddmathcheck pins [TASK...] [--json]\n\n"
                     "Print current contract SHA-256 fingerprints for all or selected tasks.\n";
    } else if (cmd == "scope") {
        std::cout << "Usage: tddmathcheck scope [PROFILE] [--json]\n\n"
                     "Export read-only protected policy/contract/adapter paths and writable subject paths.\n";
    } else if (cmd == "approve") {
        std::cout << "Usage: tddmathcheck approve PROFILE [TASK...] --reason MSG\n\n"
                     "Explicitly approve current task pins (and matrix.sha256 when no TASK filter is given).\n"
                     "Requires an interactive terminal confirmation and appends to approvals.jsonl.\n";
    } else if (cmd == "draft") {
        std::cout << "Usage: tddmathcheck draft TASK [--sync]\n\n"
                     "Run an inventory-backed test task and update its case inventory (--sync adds new suites to matrix.json).\n";
    } else if (cmd == "enroll") {
        std::cout << "Usage: tddmathcheck enroll ID TITLE [TASK...]\n\n"
                     "Add requirement ID with TITLE to matrix.json and bind non-inventory TASK columns.\n";
    } else if (cmd == "retire") {
        std::cout << "Usage: tddmathcheck retire ID\n\n"
                     "Move an unbound requirement ID into retired.jsonl tombstone registry.\n";
    } else if (cmd == "selftest" || cmd == "--selftest") {
        std::cout << "Usage: tddmathcheck --selftest\n\n"
                     "Run embedded coherence & unit self-tests in an isolated temporary directory.\n";
    } else {
        throw UsageError("MC101", "unknown command '" + cmd + "' (run 'tddmathcheck --help' for usage)");
    }
}

int parse_exit_code(const string& s) {
    int value = 0;
    const char* end = s.data() + s.size();
    const auto [ptr, ec] = std::from_chars(s.data(), end, value);
    if (ec != std::errc{} || ptr != end) throw UsageError("MC101", "invalid exit status: " + s);
    return value;
}

int main(int argc, char** argv) try {
    std::vector<string> args;
    args.reserve(static_cast<size_t>(argc > 0 ? argc - 1 : 0));
    for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);

    size_t pos = 0;
    while (pos < args.size()) {
        const string& a = args[pos];
        if (a == "-C" || a == "--directory") {
            if (pos + 1 >= args.size()) throw UsageError("MC101", "option " + a + " requires a directory");
            std::error_code ec;
            fs::current_path(args[pos + 1], ec);
            if (ec) throw UsageError("MC101", "cannot change directory to " + args[pos + 1] + ": " + ec.message());
            pos += 2;
        } else if (a.starts_with("--directory=")) {
            const string dir = a.substr(12);
            if (dir.empty()) throw UsageError("MC101", "option --directory requires a directory");
            std::error_code ec;
            fs::current_path(dir, ec);
            if (ec) throw UsageError("MC101", "cannot change directory to " + dir + ": " + ec.message());
            pos += 1;
        } else {
            break;
        }
    }
    args.erase(args.begin(), args.begin() + static_cast<std::ptrdiff_t>(pos));

    if (args.empty()) {
        print_help();
        return 0;
    }

    const string& cmd = args[0];
    if (cmd == "--version" || cmd == "-V" || cmd == "version") {
        if (args.size() != 1) throw UsageError("MC101", "usage: tddmathcheck --version");
        std::cout << "tddmathcheck " TDDMATHCHECK_VERSION << '\n'
                  << "driver sha256 " << sha256(read_file("/proc/self/exe")) << '\n';
        return 0;
    }
    if (cmd == "--help" || cmd == "-h" || cmd == "help") {
        if (args.size() > 2) throw UsageError("MC101", "usage: tddmathcheck help [command]");
        print_command_help(args.size() == 2 ? args[1] : string{});
        return 0;
    }
    for (size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "--help" || args[i] == "-h") {
            print_command_help(cmd);
            return 0;
        }
    }
    if (cmd == "prime") {
        if (args.size() != 1) throw UsageError("MC101", "usage: tddmathcheck prime");
        return prime_cli();
    }
    if (cmd == "--selftest" || cmd == "selftest") {
        if (args.size() != 1) throw UsageError("MC101", "usage: tddmathcheck --selftest");
        return selftest();
    }
    if (cmd == "init") {
        fs::path dir = ".";
        bool has_dir = false;
        bool bare = false;
        int bin_mode = 0;
        for (size_t i = 1; i < args.size(); ++i) {
            const string& arg = args[i];
            if (arg == "--bare") {
                bare = true;
            } else if (arg == "--bin") {
                if (bin_mode < 0) throw UsageError("MC101", "conflicting flags: --bin and --no-bin");
                bin_mode = 1;
            } else if (arg == "--no-bin") {
                if (bin_mode > 0) throw UsageError("MC101", "conflicting flags: --bin and --no-bin");
                bin_mode = -1;
            } else if (!arg.empty() && arg[0] != '-' && !has_dir) {
                dir = arg;
                has_dir = true;
            } else {
                throw UsageError("MC101", "usage: tddmathcheck init [dir] [--bare] [--bin|--no-bin]");
            }
        }
        return init_project(dir, bin_mode, bare);
    }
    if (cmd == "adopt") {
        fs::path dir = ".";
        bool has_dir = false;
        string from_eco;
        int bin_mode = -1;
        for (size_t i = 1; i < args.size(); ++i) {
            const string& arg = args[i];
            if (arg == "--from") {
                if (i + 1 >= args.size()) throw UsageError("MC101", "option --from requires an ecosystem");
                from_eco = args[++i];
            } else if (arg.starts_with("--from=")) {
                from_eco = arg.substr(7);
            } else if (arg == "--bin") {
                if (bin_mode > 0 && bin_mode != 1) throw UsageError("MC101", "conflicting flags");
                bin_mode = 1;
            } else if (arg == "--no-bin") {
                bin_mode = -1;
            } else if (!arg.empty() && arg[0] != '-' && !has_dir) {
                dir = arg;
                has_dir = true;
            } else {
                throw UsageError("MC101", "usage: tddmathcheck adopt [dir] [--from bun|pytest|go|cargo] [--bin|--no-bin]");
            }
        }
        return adopt_project(dir, from_eco, bin_mode);
    }

    static const std::set<string> project_cmds = {
        "check", "verify", "refresh", "gate", "report", "trace", "graph",
        "brief", "pins", "scope", "approve", "draft", "retire", "enroll"};
    if (!project_cmds.contains(cmd)) {
        if (!cmd.empty() && cmd[0] == '-')
            throw UsageError("MC101", "unknown option '" + cmd + "' (run 'tddmathcheck --help' for usage)");
        throw UsageError("MC101", "unknown command '" + cmd + "' (run 'tddmathcheck --help' for usage)");
    }

    const bool in_project = locate_project_root();

    if (cmd == "brief") {
        string prof;
        size_t max_failures = 5;
        bool json_out = false;
        for (size_t i = 1; i < args.size(); ++i) {
            const string& arg = args[i];
            if (arg == "--json") {
                json_out = true;
            } else if (arg == "--max-failures") {
                if (i + 1 >= args.size()) throw UsageError("MC101", "option --max-failures requires a number");
                max_failures = static_cast<size_t>(std::max(1, parse_exit_code(args[++i])));
            } else if (!arg.empty() && arg[0] != '-' && prof.empty()) {
                prof = arg;
            } else {
                throw UsageError("MC101", "usage: tddmathcheck brief <profile> [--max-failures N] [--json]" +
                                                 available_profiles_suffix());
            }
        }
        if (prof.empty())
            throw UsageError("MC101", "usage: tddmathcheck brief <profile> [--max-failures N] [--json]" +
                                             available_profiles_suffix());
        require_project_root(in_project);
        return brief_cli(prof, max_failures, json_out);
    }
    if (cmd == "check") {
        string mod;
        bool strict = false, json_out = false, flag_agent = false, flag_verbose = false;
        for (size_t i = 1; i < args.size(); ++i) {
            const string& arg = args[i];
            if (arg == "--strict") strict = true;
            else if (arg == "--json") json_out = true;
            else if (arg == "--agent") flag_agent = true;
            else if (arg == "--verbose") flag_verbose = true;
            else if (!arg.empty() && arg[0] != '-' && mod.empty()) mod = arg;
            else throw UsageError("MC101", "usage: tddmathcheck check [module] [--strict] [--json] [--agent|--verbose]");
        }
        require_project_root(in_project);
        const bool agent_mode = flag_agent || (layout().modern && !flag_verbose);
        return check_cli(mod, strict, json_out, agent_mode);
    }
    if (cmd == "graph") {
        bool refresh = false, json_out = false, flag_agent = false, flag_verbose = false;
        for (size_t i = 1; i < args.size(); ++i) {
            if (args[i] == "--refresh") refresh = true;
            else if (args[i] == "--json") json_out = true;
            else if (args[i] == "--agent") flag_agent = true;
            else if (args[i] == "--verbose") flag_verbose = true;
            else throw UsageError("MC101", "usage: tddmathcheck graph [--refresh] [--json] [--agent|--verbose]");
        }
        require_project_root(in_project);
        const bool agent_mode = flag_agent || (layout().modern && !flag_verbose);
        return graph_cli(refresh, json_out, agent_mode);
    }
    if (cmd == "pins") {
        std::set<string> only;
        bool json_out = false;
        for (size_t i = 1; i < args.size(); ++i) {
            if (args[i] == "--json") json_out = true;
            else if (!args[i].empty() && args[i][0] != '-') only.insert(args[i]);
            else throw UsageError("MC101", "usage: tddmathcheck pins [task...] [--json]");
        }
        require_project_root(in_project);
        Json pins = Json::object();
        if (fs::is_directory(layout().tasks_dir())) {
            for (const auto& entry : fs::directory_iterator(layout().tasks_dir())) {
                if (entry.path().extension() != ".json") continue;
                const string key = entry.path().stem().string();
                if (!only.empty() && !only.contains(key)) continue;
                pins[key] = contract_pin(task(key));
            }
        }
        for (const auto& key : only) {
            if (!pins.contains(key))
                throw UsageError("MC206", "unknown task '" + key + "'" + available_tasks_suffix());
        }
        if (json_out) {
            std::cout << pins.dump(2) << '\n';
        } else {
            for (const auto& [k, v] : pins.items()) std::cout << k << "  " << v.get<string>() << '\n';
        }
        return 0;
    }
    if (cmd == "scope") {
        string prof;
        bool json_out = false, flag_agent = false, flag_verbose = false;
        for (size_t i = 1; i < args.size(); ++i) {
            if (args[i] == "--json") json_out = true;
            else if (args[i] == "--agent") flag_agent = true;
            else if (args[i] == "--verbose") flag_verbose = true;
            else if (!args[i].empty() && args[i][0] != '-' && prof.empty()) prof = args[i];
            else throw UsageError("MC101", "usage: tddmathcheck scope [profile] [--json] [--agent|--verbose]" + available_profiles_suffix());
        }
        require_project_root(in_project);
        const bool agent_mode = flag_agent || (layout().modern && !flag_verbose);
        return scope_cli(prof, json_out, agent_mode);
    }
    if (cmd == "approve") {
        string prof, reason;
        std::set<string> only;
        for (size_t i = 1; i < args.size(); ++i) {
            const string& arg = args[i];
            if (arg == "--reason") {
                if (i + 1 >= args.size()) throw UsageError("MC105", "option --reason requires a message");
                reason = args[++i];
            } else if (arg.starts_with("--reason=")) {
                reason = arg.substr(9);
            } else if (!arg.empty() && arg[0] != '-') {
                if (prof.empty()) prof = arg;
                else only.insert(arg);
            } else {
                throw UsageError("MC101", "usage: tddmathcheck approve <profile> [task...] --reason <msg>" +
                                                 available_profiles_suffix());
            }
        }
        if (prof.empty())
            throw UsageError("MC101", "usage: tddmathcheck approve <profile> [task...] --reason <msg>" +
                                             available_profiles_suffix());
        require_project_root(in_project);
        return approve(prof, only, reason);
    }
    if (cmd == "enroll") {
        if (args.size() < 3 || args[1].empty() || args[1][0] == '-' || args[2].empty() || args[2][0] == '-')
            throw UsageError("MC101", "usage: tddmathcheck enroll <id> <title> [task...]");
        require_project_root(in_project);
        std::set<string> tasks;
        for (size_t i = 3; i < args.size(); ++i) {
            if (args[i].empty() || args[i][0] == '-')
                throw UsageError("MC101", "usage: tddmathcheck enroll <id> <title> [task...]");
            tasks.insert(args[i]);
        }
        return enroll_requirement(args[1], args[2], tasks);
    }
    if (cmd == "draft") {
        string key;
        bool sync_matrix = false;
        for (size_t i = 1; i < args.size(); ++i) {
            if (args[i] == "--sync") sync_matrix = true;
            else if (!args[i].empty() && args[i][0] != '-' && key.empty()) key = args[i];
            else throw UsageError("MC101", "usage: tddmathcheck draft <task> [--sync]" + available_tasks_suffix());
        }
        if (key.empty())
            throw UsageError("MC101", "usage: tddmathcheck draft <task> [--sync]" + available_tasks_suffix());
        require_project_root(in_project);
        return draft(key, sync_matrix);
    }
    if (cmd == "retire") {
        if (args.size() != 2 || args[1].empty() || args[1][0] == '-')
            throw UsageError("MC101", "usage: tddmathcheck retire <id>");
        require_project_root(in_project);
        return retire(args[1]);
    }
    if (cmd == "report") {
        if (args.size() < 2 || args.size() > 3 || args[1].empty() || args[1][0] == '-')
            throw UsageError("MC101", "usage: tddmathcheck report <profile> [exit_status]" + available_profiles_suffix());
        require_project_root(in_project);
        return publish_report(args[1], args.size() == 3 ? parse_exit_code(args[2]) : 0);
    }
    if (cmd == "trace") {
        string prof, id;
        bool json_out = false, flag_agent = false, flag_verbose = false;
        for (size_t i = 1; i < args.size(); ++i) {
            const string& arg = args[i];
            if (arg == "--json") {
                json_out = true;
            } else if (arg == "--agent") {
                flag_agent = true;
            } else if (arg == "--verbose") {
                flag_verbose = true;
            } else if (!arg.empty() && arg[0] != '-') {
                if (prof.empty()) prof = arg;
                else if (id.empty()) id = arg;
                else throw UsageError("MC101", "usage: tddmathcheck trace <profile> [id] [--json] [--agent|--verbose]" +
                                                 available_profiles_suffix());
            } else {
                throw UsageError("MC101", "usage: tddmathcheck trace <profile> [id] [--json] [--agent|--verbose]" +
                                                 available_profiles_suffix());
            }
        }
        if (prof.empty())
            throw UsageError("MC101", "usage: tddmathcheck trace <profile> [id] [--json] [--agent|--verbose]" +
                                             available_profiles_suffix());
        require_project_root(in_project);
        const bool agent_mode = flag_agent || (layout().modern && !flag_verbose);
        return trace(prof, id, json_out, agent_mode);
    }
    if (cmd == "gate") {
        string prof;
        bool json_out = false, flag_agent = false, flag_verbose = false;
        for (size_t i = 1; i < args.size(); ++i) {
            if (args[i] == "--json") json_out = true;
            else if (args[i] == "--agent") flag_agent = true;
            else if (args[i] == "--verbose") flag_verbose = true;
            else if (!args[i].empty() && args[i][0] != '-' && prof.empty()) prof = args[i];
            else throw UsageError("MC101", "usage: tddmathcheck gate <profile> [--json] [--agent|--verbose]" + available_profiles_suffix());
        }
        if (prof.empty())
            throw UsageError("MC101", "usage: tddmathcheck gate <profile> [--json] [--agent|--verbose]" + available_profiles_suffix());
        require_project_root(in_project);
        auto p = profile(prof);
        const fs::path runs = runs_dir();
        fs::create_directories(runs);
        int lock = open((runs / "lock").c_str(), O_CREAT | O_RDWR, 0600);
        if (lock < 0 || flock(lock, LOCK_EX) != 0) throw InternalError("MC502", "cannot lock evidence store");
        const bool agent_mode = flag_agent || (layout().modern && !flag_verbose);
        return gate(prof, p, json_out, nullptr, agent_mode);
    }

    // verify | refresh
    string prof;
    bool json_out = false, no_report = false, flag_agent = false, flag_verbose = false;
    for (size_t i = 1; i < args.size(); ++i) {
        const string& arg = args[i];
        if (arg == "--json") json_out = true;
        else if (arg == "--no-report") no_report = true;
        else if (arg == "--agent") flag_agent = true;
        else if (arg == "--verbose") flag_verbose = true;
        else if (!arg.empty() && arg[0] != '-' && prof.empty()) prof = arg;
        else throw UsageError("MC101", "usage: tddmathcheck " + cmd + " <profile> [--json] [--no-report] [--agent|--verbose]" +
                                         available_profiles_suffix());
    }
    if (prof.empty())
        throw UsageError("MC101", "usage: tddmathcheck " + cmd + " <profile> [--json] [--no-report] [--agent|--verbose]" +
                                         available_profiles_suffix());
    require_project_root(in_project);
    auto p = profile(prof);
    const fs::path runs = runs_dir();
    fs::create_directories(runs);
    int lock = open((runs / "lock").c_str(), O_CREAT | O_RDWR, 0600);
    if (lock < 0 || flock(lock, LOCK_EX) != 0) throw InternalError("MC502", "cannot lock evidence store");
    const bool agent_mode = flag_agent || (layout().modern && !flag_verbose);
    int result = 1;
    Json summary;
    try {
        result = verify(prof, p, cmd == "refresh", json_out, json_out ? &summary : nullptr, agent_mode);
        if (result == 0) {
            Json gate_summary;
            const bool suppress_gate_print = json_out || agent_mode;
            result = gate(prof, p, false, suppress_gate_print ? &gate_summary : nullptr, false);
            if (json_out) {
                summary["gate"] = gate_summary.at("gate");
                summary["ok"] = (result == 0);
                for (const auto& d : gate_summary.at("diagnostics")) summary["diagnostics"].push_back(d);
            }
        }
    } catch (...) {
        if (!no_report) {
            try {
                publish_report(prof, 2);
            } catch (const std::exception& e) {
                std::cerr << "tddmathcheck: warning: failed to update merged report: " << e.what() << '\n';
            }
        }
        throw;
    }
    if (!no_report) {
        publish_report(prof, result);
        if (json_out) summary["merged_report"] = layout().merged_report;
    }
    if (json_out) std::cout << summary.dump(2) << '\n';
    return result;
} catch (const UsageError& e) {
    std::cerr << "tddmathcheck: error[" << e.code << "]: " << e.what() << '\n';
    return 2;
} catch (const Json::exception& e) {
    std::cerr << "tddmathcheck: error[MC200]: " << e.what() << '\n';
    return 2;
} catch (const InternalError& e) {
    std::cerr << "tddmathcheck: error[" << e.code << "]: " << e.what() << '\n';
    return 3;
} catch (const std::exception& e) {
    std::cerr << "tddmathcheck: error[MC500]: " << e.what() << '\n';
    return 3;
}
