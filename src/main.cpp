#include <algorithm>
// POSIX host driver. Verification backends are ordinary, trusted executables.
#include <nlohmann/json.hpp>
#include "sha256.hpp"
#include <sys/file.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <unistd.h>
#include <array>
#include <cerrno>
#include <charconv>
#include <ctime>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <ranges>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using Json = nlohmann::json;
using std::string;
using std::runtime_error;
inline fs::path runs_dir() { return ".build/evidence"; }

string read_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw runtime_error("cannot read " + path.string());
    std::ostringstream data;
    data << in.rdbuf();
    if (in.bad()) throw runtime_error("read failed " + path.string());
    return data.str();
}

void write_file(const fs::path& path, const string& data) {
    std::ofstream out;
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.open(path, std::ios::binary);
    out << data;
    out.close();
}

#ifndef MATHCHECK_VERSION
#define MATHCHECK_VERSION "dev"
#endif

void identifier(const string& id) {
    if (id.empty() || id == "." || id == ".." ||
        id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789+-_.") != string::npos)
        throw runtime_error("invalid identifier: " + id);
}

fs::path relative_file(const string& name) {
    fs::path p(name);
    if (p.empty() || p.is_absolute() || p.lexically_normal() != p ||
        *p.begin() == ".." || *p.begin() == ".build")
        throw runtime_error("expected project-relative file: " + name);
    return p;
}

fs::path executable(const string& name) {
    identifier(name);
    const char* raw_path = std::getenv("PATH");
    std::istringstream search(raw_path != nullptr ? raw_path : "");
    string dir;
    while (std::getline(search, dir, ':')) {
        const auto p = fs::absolute(fs::path(dir) / name);
        if (fs::is_regular_file(p) && access(p.c_str(), X_OK) == 0) return p;
    }
    return {};
}

Json task(const string& id) {
    identifier(id);
    Json job = Json::parse(read_file(fs::path("config/tasks") / (id + ".json")));
    if (job.at("id") != id || job.at("schema") != 1) throw runtime_error("bad task identity");
    identifier(job.at("backend").get<string>());
    return job;
}

fs::path adapter(const Json& job) {
    return fs::path("config/adapters") / (job.at("backend").get<string>() + ".sh");
}

Json declared_inputs(const Json& job) {
    Json names = job.at("contracts");
    for (const auto& f : job.at("subjects")) names.push_back(f);
    names.push_back(adapter(job).string());
    return names;
}

// The policy approves the proposition, its bounds, the harness and the adapter.
// Subject bytes may change without policy edits, but must then be verified again.
string contract_pin(const Json& job) {
    Json pinned = job;
    for (const auto& f : job.at("contracts")) {
        const auto name = f.get<string>();
        pinned["contractHashes"][name] = sha256(read_file(relative_file(name)));
    }
    pinned["adapterHash"] = sha256(read_file(adapter(job)));
    return sha256(pinned.dump());
}

Json identity(const Json& job, const fs::path& stage = {}) {
    Json files = Json::object(), tools = Json::object(), env = Json::object();
    for (const auto& f : declared_inputs(job)) {
        string name = f.get<string>();
        const auto path = relative_file(name);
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
        else tools[name] = {{"path",bin.string()}, {"sha256",sha256(read_file(bin))}};
    }
    for (const auto& k : job.at("env")) {
        const char* value = std::getenv(k.get_ref<const string&>().c_str());
        env[k.get<string>()] = value ? Json(sha256(value)) : Json(nullptr);
    }
    if (const char* lock = std::getenv("MATHCHECK_TOOLCHAIN_LOCK"))
        env["toolchain_lock_sha256"] = sha256(read_file(lock));
    return {{"task",sha256(job.dump())},{"files",files},{"tools",tools},{"env",env},
            {"driver",sha256(read_file("/proc/self/exe"))}};
}

// timeout owns the process group and sends KILL if a backend ignores TERM.
int execute(const fs::path& stage, const fs::path& script, unsigned seconds) {
    string limit = std::to_string(seconds);
    const auto timeout = executable("timeout"), bash = executable("bash");
    fs::path log = stage / "run.log";
    int fd = open(log.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) throw runtime_error("cannot open run log");
    pid_t child = fork();
    if (child < 0) { close(fd); throw runtime_error("fork failed"); }
    if (child == 0) {
        if (chdir(stage.c_str()) || dup2(fd, STDOUT_FILENO) < 0 || dup2(fd, STDERR_FILENO) < 0)
            _exit(126);
        close(fd);
        execl(timeout.c_str(), "timeout", "-k", "2s", limit.c_str(), bash.c_str(),
              script.c_str(), static_cast<char*>(nullptr));
        _exit(127);
    }
    close(fd);
    int status{};
    while (waitpid(child, &status, 0) < 0) {
        if (errno != EINTR) throw runtime_error("waitpid failed");
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

std::vector<string> list_stems(const fs::path& dir) {
    std::vector<string> names;
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return names;
    for (const auto& entry : fs::directory_iterator(dir, ec))
        if (entry.path().extension() == ".json") names.emplace_back(entry.path().stem().string());
    std::ranges::sort(names);
    return names;
}

string format_available(const char* prefix, const std::vector<string>& names) {
    if (names.empty()) return {};
    string out = prefix;
    for (size_t i = 0; i < names.size(); ++i) {
        if (i > 0) out += ", ";
        out += names[i];
    }
    out += ')';
    return out;
}

string available_profiles_suffix() {
    return format_available(" (available profiles: ", list_stems("config/profiles"));
}

string available_tasks_suffix() {
    return format_available(" (available tasks: ", list_stems("config/tasks"));
}

Json profile(const string& name) {
    identifier(name);
    const fs::path file = fs::path("config/profiles") / (name + ".json");
    if (!fs::exists(file))
        throw runtime_error("unknown profile '" + name + "'" + available_profiles_suffix());
    Json p = Json::parse(read_file(file));
    if (p.at("schema") != 1 || !p.at("requires").is_object() || p.at("requires").empty())
        throw runtime_error("policy must require at least one task");
    return p;
}

string log_tail(const fs::path& log, size_t max_lines = 3) {
    if (!fs::exists(log)) return {};
    std::istringstream lines(read_file(log));
    std::vector<string> tail;
    for (string line; std::getline(lines, line);)
        if (!line.empty()) tail.push_back(line);
    const size_t first = tail.size() > max_lines ? tail.size() - max_lines : 0;
    string out;
    for (size_t i = first; i < tail.size(); ++i)
        out += (out.empty() ? "" : " | ") + tail[i].substr(0, 160);
    return out;
}

void seal_readonly(const fs::path& target) {
    const auto ro = fs::perms::owner_read | fs::perms::group_read | fs::perms::others_read;
    if (fs::is_regular_file(target)) {
        fs::permissions(target, ro, fs::perm_options::replace);
    } else if (fs::is_directory(target)) {
        for (const auto& entry : fs::recursive_directory_iterator(target)) {
            if (entry.is_regular_file()) fs::permissions(entry.path(), ro, fs::perm_options::replace);
        }
    }
}

Json observe(const Json& job, const fs::path& stage, const Json& requirement) {
    fs::create_directories(stage);
    Json result = {{"claim",job.at("statement")},{"scope",job.at("scope")},
                   {"assumptions",job.at("assumptions")},{"backend",job.at("backend")},
                   {"pin",contract_pin(job)},{"outcome","unapproved"}};
    if (result.at("pin") != requirement.at("pin")) return result;
    const auto inputs = identity(job, stage);
    result["identity"] = inputs;
    for (const auto& [name, bin] : inputs.at("tools").items()) {
        if (bin.is_null()) {
            result["outcome"] = "unavailable";
            result["reason"] = "missing " + name;
            return result;
        }
    }
    write_file(stage / "task.json", job.dump(2));
    const unsigned seconds = job.at("seconds").get<unsigned>();
    if (seconds == 0 || seconds > 3600) throw runtime_error("invalid timeout");
    int rc = execute(stage, adapter(job), seconds);
    result["exit"] = rc;
    if (rc == 124 || rc == 137) {
        result["outcome"] = "timeout";
        result["reason"] = "timed out after " + std::to_string(seconds) + "s";
    } else if (rc != 0) {
        result["outcome"] = "tool-error";
        const string tail = log_tail(stage / "run.log");
        result["reason"] = "exit " + std::to_string(rc) + (tail.empty() ? "" : ": " + tail);
    } else {
        string verdict = read_file(stage / "verdict");
        if (verdict.ends_with('\n')) verdict.pop_back();
        identifier(verdict);
        result["outcome"] = verdict;
    }
    if (job.at("backend")=="cases" && fs::is_regular_file(stage / "assessment.json")) {
        result["assessment"] = Json::parse(read_file(stage / "assessment.json"));
        if (!result.contains("reason") && result["assessment"].contains("reason") &&
            result["assessment"]["reason"].is_string()) {
            result["reason"] = result["assessment"]["reason"];
        }
    }
    if (identity(job) != inputs) result["outcome"] = "changed-during-run";
    return result;
}

bool accepted(const Json& evidence, const Json& requirement) {
    return evidence.at("outcome") == requirement.at("kind") &&
           evidence.at("pin") == requirement.at("pin");
}

// Reserve failures globally. A plugin may add a new positive kind.
void validate_requirement(const Json& req) {
    static const std::set<string> failures = {"unapproved","unavailable","timeout","tool-error",
        "changed-during-run","unknown","counterexample","vacuous","insufficient-bound",
        "open-assumptions","invalid-report","inventory-mismatch","skipped","partial","stale","missing-evidence"};
    string kind = req.at("kind").get<string>();
    identifier(kind);
    if (failures.contains(kind)) throw runtime_error("policy accepts a failure outcome: " + kind);
}

string new_run() {
    string pattern = (runs_dir() / "run-XXXXXX").string();
    if (!mkdtemp(pattern.data())) throw runtime_error("cannot allocate run directory");
    return fs::path(pattern).filename().string();
}

Json artifact_hashes(const fs::path& dir) {
    Json hashes = Json::object();
    for (const auto& entry : fs::recursive_directory_iterator(dir)) {
        if (entry.is_regular_file()) {
            auto name = fs::relative(entry.path(), dir).generic_string();
            hashes[name] = sha256(read_file(entry.path()));
        }
    }
    return hashes;
}

std::vector<string> stale_reasons(const Json& old, const Json& job, const Json& req,
                                       const string& binding, const string& prof_name) {
    std::vector<string> reasons;
    const string approved_pin = req.at("pin").get<string>();
    const string cur_pin = contract_pin(job);
    if (cur_pin != approved_pin)
        reasons.push_back("contract pin changed (run: mathcheck approve " + prof_name + " " +
                          job.at("id").get<string>() + ")");
    if (old.value("pin", string{}) != approved_pin)
        reasons.emplace_back("recorded pin differs from approved policy");
    if (old.value("outcome", string{}) != req.at("kind").get<string>())
        reasons.push_back("outcome is " + old.value("outcome", string("?")) + ", expected " +
                          req.at("kind").get<string>());
    if (old.value("binding", string{}) != binding)
        reasons.emplace_back("requirement binding changed");

    if (!old.contains("identity") || !old.at("identity").is_object()) {
        reasons.emplace_back("missing identity snapshot");
        return reasons;
    }
    const Json& old_id = old.at("identity");
    const Json cur_id = identity(job);
    if (old_id.value("task", string{}) != cur_id.value("task", string{}))
        reasons.emplace_back("task definition changed");
    if (old_id.value("driver", string{}) != cur_id.value("driver", string{}))
        reasons.emplace_back("mathcheck binary changed");

    auto file_role = [&](const string& path) -> string {
        const auto& subs = job.at("subjects");
        if (std::ranges::any_of(subs, [&](const auto& s) { return s == path; })) return "subject";
        const auto& cons = job.at("contracts");
        if (std::ranges::any_of(cons, [&](const auto& c) { return c == path; })) return "contract";
        return "adapter";
    };
    const Json& old_files = old_id.at("files");
    const Json& cur_files = cur_id.at("files");
    for (const auto& [f, h] : cur_files.items()) {
        if (!old_files.contains(f) || old_files.at(f) != h)
            reasons.push_back(file_role(f) + " changed: " + f);
    }
    for (const auto& [f, h] : old_files.items()) {
        (void)h;
        if (!cur_files.contains(f)) reasons.push_back("input removed: " + f);
    }

    const Json& old_tools = old_id.at("tools");
    const Json& cur_tools = cur_id.at("tools");
    for (const auto& [t, info] : cur_tools.items()) {
        if (!old_tools.contains(t) || old_tools.at(t) != info)
            reasons.push_back("tool changed: " + t);
    }
    const Json& old_env = old_id.at("env");
    const Json& cur_env = cur_id.at("env");
    for (const auto& [k, v] : cur_env.items()) {
        if (!old_env.contains(k) || old_env.at(k) != v)
            reasons.push_back("env changed: " + k);
    }
    for (const auto& [k, v] : old_env.items()) {
        (void)v;
        if (!cur_env.contains(k)) reasons.push_back("env unset: " + k);
    }

    const string origin = old.value("origin", string{});
    if (origin.empty()) {
        reasons.emplace_back("missing origin run id");
        return reasons;
    }
    identifier(origin);
    const fs::path dir = runs_dir() / origin / job.at("id").get<string>();
    if (!fs::is_directory(dir)) {
        reasons.push_back("missing evidence directory: " + dir.string());
        return reasons;
    }
    const Json& old_arts = old.at("artifacts");
    const Json cur_arts = artifact_hashes(dir);
    for (const auto& [k, h] : old_arts.items()) {
        if (!cur_arts.contains(k)) reasons.push_back("artifact missing: " + k);
        else if (cur_arts.at(k) != h) reasons.push_back("artifact modified: " + k);
    }
    for (const auto& [k, h] : cur_arts.items()) {
        (void)h;
        if (!old_arts.contains(k)) reasons.push_back("unexpected artifact: " + k);
    }
    return reasons;
}

#include "matrix.hpp"
#include "check.hpp"
#include "selftest.hpp"
#include "report.hpp"
#include "edit.hpp"
#include "init.hpp"

int verify(const string& name, const Json& p, bool reuse) {
    const fs::path runs = runs_dir();
    string id = new_run();
    auto dir = runs / id;
    auto latest = runs / ("latest-" + name);
    Json prior = Json::object();
    if (reuse && std::getenv("MATHCHECK_TOOLCHAIN_LOCK") && fs::exists(latest)) {
        try {
            auto previous = read_file(latest);
            identifier(previous);
            auto saved = Json::parse(read_file(runs / previous / "report.json"));
            prior = saved.at("tasks");
        } catch (const std::exception&) {
            // An interrupted or unreadable attempt has no reusable evidence.
            prior = Json::object();
        }
    }
    write_file(dir / "pointer", id);
    fs::rename(dir / "pointer", latest);
    Json report = {{"schema",1},{"profile",name},{"policy",sha256(p.dump())},{"run",id},
                   {"started_unix",std::time(nullptr)},{"tasks",Json::object()}};
    bool ok = true;
    for (const auto& [key,req] : p.at("requires").items()) {
        identifier(key);
        Json evidence;
        try {
            validate_requirement(req);
            auto job = task(key);
            const string binding = binding_key(p, key);
            bool usable = false;
            if (prior.contains(key)) {
                try { usable = stale_reasons(prior.at(key), job, req, binding, name).empty(); }
                catch (const std::exception&) { usable = false; }
            }
            if (usable) {
                evidence = prior.at(key);
                evidence["source"] = "reused";
            } else {
                evidence = observe(job, dir / key, req);
                evidence["binding"] = binding;
                evidence["source"] = "executed";
                evidence["origin"] = id;
                evidence["observed_unix"] = std::time(nullptr);
                evidence["artifacts"] = artifact_hashes(dir / key);
                seal_readonly(dir / key);
            }
        } catch (const std::exception& e) {
            evidence = {{"outcome","tool-error"},{"reason",e.what()},{"pin",""}};
        }
        bool pass = accepted(evidence, req);
        ok &= pass;
        evidence["accepted_at_run"] = pass;
        if (!pass) {
            std::cerr << "  details: " << (dir/key) << '\n';
            if (evidence.contains("reason") && evidence.at("reason").is_string())
                std::cerr << "  reason: " << evidence.at("reason").get<string>() << '\n';
            if (evidence.contains("assessment")) {
                const auto& a = evidence.at("assessment");
                for (const auto* field : {"missing","extra","rebound"})
                    if (a.contains(field) && !a.at(field).empty())
                        std::cerr << "  " << field << ": " << a.at(field) << '\n';
                if (a.contains("cases") && a.at("cases").is_array()) {
                    for (const auto& c : a.at("cases")) {
                        if (c.value("status", string{}) == "failed") {
                            std::cerr << "  failed: " << c.value("id", string{});
                            if (c.contains("message") && c.at("message").is_string())
                                std::cerr << " (" << c.at("message").get<string>() << ")";
                            std::cerr << '\n';
                        }
                    }
                }
            }
        }
        std::cout << (pass ? "OK      " : "BLOCKED ") << key << "  " << evidence.at("outcome")
                  << (evidence.contains("reason") ? "  " + evidence["reason"].get<string>() : "")
                  << '\n' << std::flush;
        report["tasks"][key] = std::move(evidence);
    }
    if (p.contains("matrix")) {
        try {
            auto matrix = trace_matrix(p,report.at("tasks"));
            if (!matrix.at("accepted").get<bool>()) {
                std::cerr << "Required rows lack support: " << matrix.at("gaps") << '\n';
                ok = false;
            }
            report["matrix"] = std::move(matrix);
        } catch (const std::exception& e) {
            report["matrix"] = {{"accepted",false},{"error",e.what()}};
            std::cerr << "Invalid matrix: " << e.what() << '\n';
            ok = false;
        }
    }
    report["finished_unix"] = std::time(nullptr);
    report["accepted_at_run"] = ok;
    write_file(dir / "report.tmp", report.dump(2) + "\n");
    fs::rename(dir / "report.tmp", dir / "report.json");
    seal_readonly(dir / "report.json");
    std::cout << dir / "report.json" << '\n';
    return ok ? 0 : 1;
}

int gate(const string& name, const Json& p, bool json_out) {
    const fs::path runs = runs_dir();
    string run = read_file(runs / ("latest-" + name));
    identifier(run);
    Json report = Json::parse(read_file(runs / run / "report.json"));
    bool ok = true;
    bool policy_stale = report.value("policy", string{}) != sha256(p.dump()) ||
                        report.value("profile", string{}) != name;
    if (policy_stale) ok = false;

    Json task_reasons = Json::object();
    for (const auto& [key, req] : p.at("requires").items()) {
        std::vector<string> reasons;
        try {
            validate_requirement(req);
            const Json job = task(key);
            if (!report.contains("tasks") || !report.at("tasks").contains(key)) {
                reasons.emplace_back("missing task record in run " + run);
            } else {
                const Json& old = report.at("tasks").at(key);
                reasons = stale_reasons(old, job, req, binding_key(p, key), name);
            }
        } catch (const std::exception& e) {
            reasons.emplace_back(e.what());
        }
        if (!reasons.empty()) {
            ok = false;
            task_reasons[key] = reasons;
        }
    }

    string matrix_error;
    Json matrix_gaps = Json::array();
    if (p.contains("matrix")) {
        try {
            auto matrix = trace_matrix(p, report.at("tasks"));
            if (matrix != report.value("matrix", Json::object())) {
                matrix_error = "requirements matrix changed since run " + run;
                ok = false;
            }
            if (!matrix.at("accepted").get<bool>()) {
                matrix_gaps = matrix.at("gaps");
                ok = false;
            }
        } catch (const std::exception& e) {
            matrix_error = e.what();
            ok = false;
        }
    }

    if (json_out) {
        Json out = {{"profile", name},
                    {"run", run},
                    {"gate", ok ? "passed" : "blocked"},
                    {"policy_stale", policy_stale},
                    {"tasks", task_reasons},
                    {"matrix_error", matrix_error.empty() ? Json(nullptr) : Json(matrix_error)},
                    {"matrix_gaps", matrix_gaps}};
        std::cout << out.dump(2) << '\n';
        return ok ? 0 : 1;
    }

    if (policy_stale)
        std::cerr << "blocked or stale policy: profile " << name << " changed since run " << run
                  << " (run: mathcheck verify " << name << ")\n";
    for (const auto& [key, reasons] : task_reasons.items()) {
        std::cerr << "blocked or stale: " << key << '\n';
        for (const auto& r : reasons) std::cerr << "  - " << r.get<string>() << '\n';
    }
    if (!matrix_error.empty()) std::cerr << "blocked or stale: " << matrix_error << '\n';
    if (!matrix_gaps.empty()) std::cerr << "required rows lack support: " << matrix_gaps << '\n';
    return ok ? 0 : 1;
}

void print_help() {
    std::cout <<
        "mathcheck " MATHCHECK_VERSION " - spec-flow contract and evidence driver\n\n"
        "Usage:\n"
        "  mathcheck [-C DIR] <command> [args...]\n\n"
        "Project setup & standalone commands (run anywhere):\n"
        "  init [DIR] [--bin|--no-bin]  Create a starter project root (Makefile, App.typ, config/, src/)\n"
        "  --selftest                   Run embedded coherence self-tests\n"
        "  --version | -V               Print version and driver SHA-256\n"
        "  --help | -h | help [CMD]     Show general or command-specific help\n\n"
        "Project commands (auto-locate nearest project root):\n"
        "  check [MODULE] [--strict] [--json]\n"
        "                               Static checks (version | registry | tasks | policies | capability)\n"
        "  verify PROFILE               Execute tasks and record sealed evidence\n"
        "  refresh PROFILE              Re-execute only stale tasks (requires MATHCHECK_TOOLCHAIN_LOCK)\n"
        "  gate PROFILE [--json]        Verify latest run evidence still matches current files\n"
        "  report PROFILE [RC]          Write .build/merged.json from latest run\n"
        "  trace PROFILE [ID]           Inspect evidence edges for a requirement or task\n"
        "  pins [TASK...]               Print current contract fingerprints\n"
        "  approve PROFILE [TASK...]    Approve current task and matrix fingerprints\n"
        "  draft TASK                   Draft config/inventories/<module>.json from a cases run\n"
        "  require add ID TITLE [TASK...]  Add a requirement to config/matrix.json\n"
        "  retire ID                    Retire an unbound requirement into config/retired.jsonl\n\n"
        "Global options:\n"
        "  -C, --directory DIR          Change directory before running command\n\n"
        "Exit codes: 0 = ok/passed, 1 = check/gate blocked, 2 = usage/configuration error\n";
}

void print_command_help(const string& cmd) {
    if (cmd.empty()) { print_help(); return; }
    if (cmd == "init") {
        std::cout << "Usage: mathcheck init [DIR] [--bin|--no-bin]\n\n"
                     "Create a starter project root in DIR (default: '.').\n"
                     "  --bin     Always bundle ./bin/mathcheck\n"
                     "  --no-bin  Do not bundle ./bin/mathcheck\n";
    } else if (cmd == "check") {
        std::cout << "Usage: mathcheck check [MODULE] [--strict] [--json]\n\n"
                     "Run static coherence, registry, task, policy, and capability checks.\n"
                     "  Modules: version | registry | tasks | policies | capability\n"
                     "  --strict  Fail on incomplete capability or unreferenced tasks\n"
                     "  --json    Emit structured JSON report\n";
    } else if (cmd == "verify") {
        std::cout << "Usage: mathcheck verify PROFILE\n\n"
                     "Execute all tasks required by PROFILE, seal evidence read-only, and run gate.\n";
    } else if (cmd == "refresh") {
        std::cout << "Usage: mathcheck refresh PROFILE\n\n"
                     "Re-execute only stale tasks; reuses prior evidence when MATHCHECK_TOOLCHAIN_LOCK is set.\n";
    } else if (cmd == "gate") {
        std::cout << "Usage: mathcheck gate PROFILE [--json]\n\n"
                     "Verify latest run evidence for PROFILE still matches current files and policy.\n";
    } else if (cmd == "report") {
        std::cout << "Usage: mathcheck report PROFILE [EXIT_STATUS]\n\n"
                     "Project latest run report for PROFILE into .build/merged.json.\n";
    } else if (cmd == "trace") {
        std::cout << "Usage: mathcheck trace PROFILE [ID]\n\n"
                     "Inspect requirement or task evidence edges from latest PROFILE run.\n";
    } else if (cmd == "pins") {
        std::cout << "Usage: mathcheck pins [TASK...]\n\n"
                     "Print current contract SHA-256 fingerprints for all or selected tasks.\n";
    } else if (cmd == "approve") {
        std::cout << "Usage: mathcheck approve PROFILE [TASK...]\n\n"
                     "Update approved task pins (and matrix.sha256 when no TASK filter is given) in PROFILE.\n";
    } else if (cmd == "draft") {
        std::cout << "Usage: mathcheck draft TASK\n\n"
                     "Run a cases task and write the observed case inventory into config/inventories/.\n";
    } else if (cmd == "require") {
        std::cout << "Usage: mathcheck require add ID TITLE [TASK...]\n\n"
                     "Add requirement ID with TITLE to config/matrix.json and bind non-cases TASK columns.\n";
    } else if (cmd == "retire") {
        std::cout << "Usage: mathcheck retire ID\n\n"
                     "Move an unbound requirement ID into config/retired.jsonl tombstone registry.\n";
    } else if (cmd == "selftest" || cmd == "--selftest") {
        std::cout << "Usage: mathcheck --selftest\n\n"
                     "Run embedded coherence self-tests in an isolated temporary directory.\n";
    } else {
        throw runtime_error("unknown command '" + cmd + "' (run 'mathcheck --help' for usage)");
    }
}

bool locate_project_root() {
    std::error_code ec;
    fs::path cur = fs::current_path(ec);
    if (ec) return false;
    while (!cur.empty()) {
        if (fs::is_directory(cur / "config", ec) && fs::is_directory(cur / "config/profiles", ec)) {
            fs::current_path(cur, ec);
            return !ec;
        }
        if (fs::exists(cur / "mathcheck.json", ec) || fs::is_directory(cur / "config", ec))
            return false;
        const fs::path parent = cur.parent_path();
        if (parent == cur) break;
        cur = parent;
    }
    return false;
}

void require_project_root(bool found) {
    if (!found)
        throw runtime_error("not in a mathcheck project (no config/profiles found; run 'mathcheck init [dir]' to create one)");
}

int parse_exit_code(const string& s) {
    int value = 0;
    const char* end = s.data() + s.size();
    const auto [ptr, ec] = std::from_chars(s.data(), end, value);
    if (ec != std::errc{} || ptr != end)
        throw runtime_error("invalid exit status: " + s);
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
            if (pos + 1 >= args.size())
                throw runtime_error("option " + a + " requires a directory");
            fs::current_path(args[pos + 1]);
            pos += 2;
        } else if (a.starts_with("--directory=")) {
            const string dir = a.substr(12);
            if (dir.empty()) throw runtime_error("option --directory requires a directory");
            fs::current_path(dir);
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
        if (args.size() != 1) throw runtime_error("usage: mathcheck --version");
        std::cout << "mathcheck " MATHCHECK_VERSION << '\n'
                  << "driver sha256 " << sha256(read_file("/proc/self/exe")) << '\n';
        return 0;
    }
    if (cmd == "--help" || cmd == "-h" || cmd == "help") {
        if (args.size() > 2) throw runtime_error("usage: mathcheck help [command]");
        print_command_help(args.size() == 2 ? args[1] : string{});
        return 0;
    }
    for (size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "--help" || args[i] == "-h") {
            print_command_help(cmd);
            return 0;
        }
    }
    if (cmd == "--selftest" || cmd == "selftest") {
        if (args.size() != 1) throw runtime_error("usage: mathcheck --selftest");
        return selftest();
    }
    if (cmd == "init") {
        fs::path dir = ".";
        bool has_dir = false;
        int bin_mode = 0;
        for (size_t i = 1; i < args.size(); ++i) {
            const string& arg = args[i];
            if (arg == "--bin") {
                if (bin_mode < 0) throw runtime_error("conflicting flags: --bin and --no-bin");
                bin_mode = 1;
            } else if (arg == "--no-bin") {
                if (bin_mode > 0) throw runtime_error("conflicting flags: --bin and --no-bin");
                bin_mode = -1;
            } else if (!arg.empty() && arg[0] != '-' && !has_dir) {
                dir = arg;
                has_dir = true;
            } else {
                throw runtime_error("usage: mathcheck init [dir] [--bin|--no-bin]");
            }
        }
        return init_project(dir, bin_mode);
    }

    static const std::set<string> project_cmds = {
        "check", "verify", "refresh", "gate", "report", "trace", "pins", "approve", "draft", "retire", "require"
    };
    if (!project_cmds.contains(cmd)) {
        if (!cmd.empty() && cmd[0] == '-')
            throw runtime_error("unknown option '" + cmd + "' (run 'mathcheck --help' for usage)");
        throw runtime_error("unknown command '" + cmd + "' (run 'mathcheck --help' for usage)");
    }

    const bool in_project = locate_project_root();

    if (cmd == "check") {
        string mod;
        bool strict = false, json_out = false;
        for (size_t i = 1; i < args.size(); ++i) {
            const string& arg = args[i];
            if (arg == "--strict") strict = true;
            else if (arg == "--json") json_out = true;
            else if (!arg.empty() && arg[0] != '-' && mod.empty()) mod = arg;
            else throw runtime_error("usage: mathcheck check [module] [--strict] [--json]");
        }
        require_project_root(in_project);
        return check_cli(mod, strict, json_out);
    }
    if (cmd == "pins") {
        std::set<string> only;
        for (size_t i = 1; i < args.size(); ++i) {
            if (args[i].empty() || args[i][0] == '-')
                throw runtime_error("usage: mathcheck pins [task...]");
            only.insert(args[i]);
        }
        require_project_root(in_project);
        Json pins = Json::object();
        for (const auto& entry : fs::directory_iterator("config/tasks")) {
            if (entry.path().extension() != ".json") continue;
            const string key = entry.path().stem().string();
            if (!only.empty() && !only.contains(key)) continue;
            pins[key] = contract_pin(task(key));
        }
        for (const auto& key : only) {
            if (!pins.contains(key))
                throw runtime_error("unknown task '" + key + "'" + available_tasks_suffix());
        }
        std::cout << pins.dump(2) << '\n';
        return 0;
    }
    if (cmd == "approve") {
        if (args.size() < 2 || args[1].empty() || args[1][0] == '-')
            throw runtime_error("usage: mathcheck approve <profile> [task...]" + available_profiles_suffix());
        require_project_root(in_project);
        std::set<string> only(args.begin() + 2, args.end());
        return approve(args[1], only);
    }
    if (cmd == "require") {
        if (args.size() < 4 || args[1] != "add")
            throw runtime_error("usage: mathcheck require add <id> <title> [task...]");
        require_project_root(in_project);
        std::set<string> tasks(args.begin() + 4, args.end());
        return require_add(args[2], args[3], tasks);
    }
    if (cmd == "draft") {
        if (args.size() != 2 || args[1].empty() || args[1][0] == '-')
            throw runtime_error("usage: mathcheck draft <task>" + available_tasks_suffix());
        require_project_root(in_project);
        return draft(args[1]);
    }
    if (cmd == "retire") {
        if (args.size() != 2 || args[1].empty() || args[1][0] == '-')
            throw runtime_error("usage: mathcheck retire <id>");
        require_project_root(in_project);
        return retire(args[1]);
    }
    if (cmd == "report") {
        if (args.size() < 2 || args.size() > 3 || args[1].empty() || args[1][0] == '-')
            throw runtime_error("usage: mathcheck report <profile> [exit_status]" + available_profiles_suffix());
        require_project_root(in_project);
        return publish_report(args[1], args.size() == 3 ? parse_exit_code(args[2]) : 0);
    }
    if (cmd == "trace") {
        if (args.size() < 2 || args.size() > 3 || args[1].empty() || args[1][0] == '-')
            throw runtime_error("usage: mathcheck trace <profile> [id]" + available_profiles_suffix());
        require_project_root(in_project);
        return trace(args[1], args.size() == 3 ? args[2] : string{});
    }
    if (cmd == "gate") {
        string prof;
        bool json_out = false;
        for (size_t i = 1; i < args.size(); ++i) {
            if (args[i] == "--json") json_out = true;
            else if (!args[i].empty() && args[i][0] != '-' && prof.empty()) prof = args[i];
            else throw runtime_error("usage: mathcheck gate <profile> [--json]" + available_profiles_suffix());
        }
        if (prof.empty())
            throw runtime_error("usage: mathcheck gate <profile> [--json]" + available_profiles_suffix());
        require_project_root(in_project);
        auto p = profile(prof);
        const fs::path runs = runs_dir();
        fs::create_directories(runs);
        int lock = open((runs / "lock").c_str(), O_CREAT | O_RDWR, 0600);
        if (lock < 0 || flock(lock, LOCK_EX) != 0) throw runtime_error("cannot lock evidence store");
        return gate(prof, p, json_out);
    }

    // verify | refresh
    if (args.size() != 2 || args[1].empty() || args[1][0] == '-')
        throw runtime_error("usage: mathcheck " + cmd + " <profile>" + available_profiles_suffix());
    require_project_root(in_project);
    auto p = profile(args[1]);
    const fs::path runs = runs_dir();
    fs::create_directories(runs);
    int lock = open((runs / "lock").c_str(), O_CREAT | O_RDWR, 0600);
    if (lock < 0 || flock(lock, LOCK_EX) != 0) throw runtime_error("cannot lock evidence store");
    int result = verify(args[1], p, cmd == "refresh");
    return result == 0 ? gate(args[1], p, false) : result;
} catch (const std::exception& e) {
    std::cerr << "mathcheck: " << e.what() << '\n';
    return 2;
}
