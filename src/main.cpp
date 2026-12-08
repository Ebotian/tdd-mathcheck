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

struct CodedError : runtime_error {
    string code;
    CodedError(string err_code, const string& msg) : runtime_error(msg), code(std::move(err_code)) {}
};
struct UsageError : CodedError {
    using CodedError::CodedError;
};
struct InternalError : CodedError {
    using CodedError::CodedError;
};

template <typename... Args>
inline string cat_str(Args&&... args) {
    string out;
    (out.append(std::forward<Args>(args)), ...);
    return out;
}

string read_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw InternalError("MC501", "cannot read " + path.string());
    std::ostringstream data;
    data << in.rdbuf();
    if (in.bad()) throw InternalError("MC501", "read failed " + path.string());
    return data.str();
}

void write_file(const fs::path& path, const string& data) {
    try {
        std::ofstream out;
        out.exceptions(std::ios::badbit | std::ios::failbit);
        out.open(path, std::ios::binary);
        out << data;
        out.close();
    } catch (const std::exception& e) {
        throw InternalError("MC501", cat_str("cannot write ", path.string(), ": ", e.what()));
    }
}

#ifndef TDDMATHCHECK_VERSION
#define TDDMATHCHECK_VERSION "dev"
#endif

inline string iso_time(long long unix_seconds) {
    auto stamp = static_cast<std::time_t>(unix_seconds);
    std::tm parts{};
    gmtime_r(&stamp, &parts);
    std::array<char, 32> buffer{};
    std::strftime(buffer.data(), buffer.size(), "%Y-%m-%dT%H:%M:%SZ", &parts);
    return buffer.data();
}

inline string join_string_array(const Json& arr) {
    string out;
    if (!arr.is_array()) return out;
    for (const auto& item : arr) {
        if (!item.is_string()) continue;
        if (!out.empty()) out += ", ";
        out += item.get_ref<const string&>();
    }
    return out;
}

void identifier(const string& id) {
    if (id.empty() || id == "." || id == ".." ||
        id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789+-_.") != string::npos)
        throw UsageError("MC102", "invalid identifier: " + id);
}

fs::path relative_file(const string& name) {
    fs::path p(name);
    if (p.empty() || p.is_absolute() || p.lexically_normal() != p ||
        *p.begin() == ".." || *p.begin() == ".build")
        throw UsageError("MC102", "expected project-relative file: " + name);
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

Json task(const string& id) {
    identifier(id);
    const fs::path file = fs::path("config/tasks") / (id + ".json");
    if (!fs::exists(file))
        throw UsageError("MC206", "unknown task '" + id + "'" + available_tasks_suffix());
    Json job = Json::parse(read_file(file));
    if (job.at("id") != id || job.at("schema") != 1)
        throw UsageError("MC206", "bad task identity: " + id);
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
        const fs::path p = relative_file(name);
        if (!fs::exists(p)) throw UsageError("MC206", "missing contract file: " + name);
        pinned["contractHashes"][name] = sha256(read_file(p));
    }
    const fs::path adp = adapter(job);
    if (!fs::exists(adp)) throw UsageError("MC206", "missing adapter: " + adp.string());
    pinned["adapterHash"] = sha256(read_file(adp));
    return sha256(pinned.dump());
}

Json contract_file_hashes(const Json& job) {
    Json hashes = Json::object();
    const string id = job.at("id").get<string>();
    const fs::path task_path = fs::path("config/tasks") / (id + ".json");
    if (!fs::exists(task_path)) throw UsageError("MC206", "missing task file: " + task_path.string());
    hashes[task_path.generic_string()] = sha256(read_file(task_path));
    for (const auto& f : job.at("contracts")) {
        const auto name = f.get<string>();
        const fs::path p = relative_file(name);
        if (!fs::exists(p)) throw UsageError("MC206", "missing contract file: " + name);
        hashes[name] = sha256(read_file(p));
    }
    const fs::path adp = adapter(job);
    if (!fs::exists(adp)) throw UsageError("MC206", "missing adapter: " + adp.string());
    hashes[adp.generic_string()] = sha256(read_file(adp));
    return hashes;
}

Json identity(const Json& job, const fs::path& stage = {}) {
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
        else tools[name] = {{"path",bin.string()}, {"sha256",sha256(read_file(bin))}};
    }
    for (const auto& k : job.at("env")) {
        const char* value = std::getenv(k.get_ref<const string&>().c_str());
        env[k.get<string>()] = value ? Json(sha256(value)) : Json(nullptr);
    }
    if (const char* lock = std::getenv("TDDMATHCHECK_TOOLCHAIN_LOCK")) {
        if (!fs::exists(lock)) throw UsageError("MC101", string("toolchain lock file does not exist: ") + lock);
        env["toolchain_lock_sha256"] = sha256(read_file(lock));
    }
    return {{"task",sha256(job.dump())},{"files",files},{"tools",tools},{"env",env},
            {"driver",sha256(read_file("/proc/self/exe"))}};
}

// timeout owns the process group and sends KILL if a backend ignores TERM.
int execute(const fs::path& stage, const fs::path& script, unsigned seconds) {
    string limit = std::to_string(seconds);
    const auto timeout = executable("timeout"), bash = executable("bash");
    if (timeout.empty() || bash.empty())
        throw InternalError("MC502", "required execution tools (timeout, bash) missing from PATH");
    fs::path log = stage / "run.log";
    int fd = open(log.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) throw InternalError("MC502", "cannot open run log");
    pid_t child = fork();
    if (child < 0) { close(fd); throw InternalError("MC502", "fork failed"); }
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
        if (errno != EINTR) throw InternalError("MC502", "waitpid failed");
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

Json profile(const string& name) {
    identifier(name);
    const fs::path file = fs::path("config/profiles") / (name + ".json");
    if (!fs::exists(file))
        throw UsageError("MC101", "unknown profile '" + name + "'" + available_profiles_suffix());
    Json p = Json::parse(read_file(file));
    if (p.at("schema") != 1 || !p.at("requires").is_object() || p.at("requires").empty())
        throw UsageError("MC208", "policy must require at least one task");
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
    if (seconds == 0 || seconds > 3600) throw UsageError("MC206", "invalid timeout");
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
    if (failures.contains(kind)) throw UsageError("MC208", "policy accepts a failure outcome: " + kind);
}

string new_run() {
    string pattern = (runs_dir() / "run-XXXXXX").string();
    if (!mkdtemp(pattern.data())) throw InternalError("MC501", "cannot allocate run directory");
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

struct StaleReason {
    string code;
    string message;
};

std::vector<StaleReason> stale_reasons(const Json& old, const Json& job, const Json& req,
                                       const string& binding) {
    std::vector<StaleReason> reasons;
    const string approved_pin = req.at("pin").get<string>();
    const string cur_pin = contract_pin(job);
    if (cur_pin != approved_pin)
        reasons.push_back({"MC301", "contract pin mismatch"});
    if (old.value("pin", string{}) != approved_pin)
        reasons.push_back({"MC404", "recorded pin differs from approved policy"});
    if (old.value("outcome", string{}) != req.at("kind").get<string>())
        reasons.push_back({"MC403", "outcome is " + old.value("outcome", string("?")) + ", expected " +
                                        req.at("kind").get<string>()});
    if (old.value("binding", string{}) != binding)
        reasons.push_back({"MC404", "requirement binding changed"});

    if (!old.contains("identity") || !old.at("identity").is_object()) {
        reasons.push_back({"MC404", "missing identity snapshot"});
        return reasons;
    }
    const Json& old_id = old.at("identity");
    const Json cur_id = identity(job);
    if (old_id.value("task", string{}) != cur_id.value("task", string{}))
        reasons.push_back({"MC404", "task definition changed"});
    if (old_id.value("driver", string{}) != cur_id.value("driver", string{}))
        reasons.push_back({"MC404", "tddmathcheck binary changed"});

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
            reasons.push_back({"MC404", file_role(f) + " changed: " + f});
    }
    for (const auto& [f, h] : old_files.items()) {
        (void)h;
        if (!cur_files.contains(f)) reasons.push_back({"MC404", "input removed: " + f});
    }

    const Json& old_tools = old_id.at("tools");
    const Json& cur_tools = cur_id.at("tools");
    for (const auto& [t, info] : cur_tools.items()) {
        if (!old_tools.contains(t) || old_tools.at(t) != info)
            reasons.push_back({"MC404", "tool changed: " + t});
    }
    const Json& old_env = old_id.at("env");
    const Json& cur_env = cur_id.at("env");
    for (const auto& [k, v] : cur_env.items()) {
        if (!old_env.contains(k) || old_env.at(k) != v)
            reasons.push_back({"MC404", "env changed: " + k});
    }
    for (const auto& [k, v] : old_env.items()) {
        (void)v;
        if (!cur_env.contains(k)) reasons.push_back({"MC404", "env unset: " + k});
    }

    const string origin = old.value("origin", string{});
    if (origin.empty()) {
        reasons.push_back({"MC401", "missing origin run id"});
        return reasons;
    }
    identifier(origin);
    const fs::path dir = runs_dir() / origin / job.at("id").get<string>();
    if (!fs::is_directory(dir)) {
        reasons.push_back({"MC401", "missing evidence directory: " + dir.string()});
        return reasons;
    }
    const Json& old_arts = old.at("artifacts");
    const Json cur_arts = artifact_hashes(dir);
    for (const auto& [k, h] : old_arts.items()) {
        if (!cur_arts.contains(k)) reasons.push_back({"MC404", "artifact missing: " + k});
        else if (cur_arts.at(k) != h) reasons.push_back({"MC404", "artifact modified: " + k});
    }
    for (const auto& [k, h] : cur_arts.items()) {
        (void)h;
        if (!old_arts.contains(k)) reasons.push_back({"MC404", "unexpected artifact: " + k});
    }
    return reasons;
}

struct Diagnostic {
    string code;
    string where;
    string task;
    string what;
    std::vector<string> notes;
    string fix;
    string repro;
};

void emit_diagnostic(std::ostream& os, const Diagnostic& d, const char* indent = "") {
    os << indent << d.where << ": error[" << d.code << "]: " << d.what << '\n';
    for (const auto& note : d.notes)
        os << indent << "  note[" << d.code << "]: " << note << '\n';
    if (!d.fix.empty())
        os << indent << "  fix[" << d.code << "]: " << d.fix << '\n';
    if (!d.repro.empty())
        os << indent << "  repro[" << d.code << "]: " << d.repro << '\n';
}

Json diagnostic_to_json(const Diagnostic& d) {
    Json item = {{"code", d.code}, {"where", d.where}, {"what", d.what}};
    if (!d.task.empty()) item["task"] = d.task;
    if (!d.notes.empty()) item["notes"] = d.notes;
    if (!d.fix.empty()) item["fix"] = d.fix;
    if (!d.repro.empty()) item["repro"] = d.repro;
    return item;
}

#include "matrix.hpp"
#include "check.hpp"
#include "selftest.hpp"
#include "report.hpp"
#include "edit.hpp"
#include "scope.hpp"
#include "init.hpp"

int verify(const string& name, const Json& p, bool reuse, bool json_out, Json* summary_out = nullptr) {
    const fs::path runs = runs_dir();
    string id = new_run();
    auto dir = runs / id;
    auto latest = runs / ("latest-" + name);
    Json prior = Json::object();
    if (reuse && std::getenv("TDDMATHCHECK_TOOLCHAIN_LOCK") && fs::exists(latest)) {
        try {
            auto previous = read_file(latest);
            while (!previous.empty() && (previous.back() == '\n' || previous.back() == '\r')) previous.pop_back();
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
    Json diagnostics = Json::array();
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
                try { usable = stale_reasons(prior.at(key), job, req, binding).empty(); }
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
        const string outcome = evidence.value("outcome", string("unknown"));
        const string reason_str = (evidence.contains("reason") && evidence.at("reason").is_string())
                                      ? evidence.at("reason").get<string>()
                                      : string{};
        if (!pass) {
            const string code = (outcome == "unapproved") ? "MC301" : "MC403";
            const string what = (outcome == "unapproved")
                                    ? cat_str("contract pin mismatch '", key, "'")
                                    : cat_str("task '", key, "' outcome=", outcome,
                                              reason_str.empty() ? string{} : cat_str(": ", reason_str));
            Json diag = {{"code", code},
                         {"where", "config/profiles/" + name + ".json"},
                         {"task", key},
                         {"what", what}};
            if (outcome == "unapproved")
                diag["notes"] = Json::array({"policy pin updates require explicit human review"});
            diagnostics.push_back(std::move(diag));
            if (!json_out && !summary_out) {
                if (outcome == "unapproved") {
                    std::cerr << "config/profiles/" << name << ".json: error[MC301]: contract pin mismatch '" << key
                              << "'\n"
                              << "  note[MC301]: policy pin updates require explicit human review\n";
                } else {
                    std::cerr << "config/profiles/" << name << ".json: error[" << code << "]: task '" << key
                              << "' outcome=" << outcome << '\n';
                }
                std::cerr << "  details: " << (dir / key).string() << '\n';
                if (!reason_str.empty())
                    std::cerr << "  reason: " << reason_str << '\n';
                if (evidence.contains("assessment")) {
                    const auto& a = evidence.at("assessment");
                    for (const auto* field : {"missing","extra","rebound"}) {
                        if (a.contains(field) && !a.at(field).empty())
                            std::cerr << "  " << field << ": " << join_string_array(a.at(field)) << '\n';
                    }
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
        }
        if (!json_out && !summary_out) {
            std::cout << (pass ? "OK      " : "BLOCKED ") << key << "  " << outcome
                      << (reason_str.empty() ? "" : "  " + reason_str)
                      << '\n' << std::flush;
        }
        report["tasks"][key] = std::move(evidence);
    }
    if (p.contains("matrix")) {
        try {
            auto matrix = trace_matrix(p, report.at("tasks"));
            if (!matrix.at("accepted").get<bool>()) {
                const string gap_list = join_string_array(matrix.at("gaps"));
                diagnostics.push_back({{"code", "MC405"},
                                       {"where", "config/matrix.json"},
                                       {"what", "required rows lack support: " + gap_list}});
                if (!json_out && !summary_out)
                    std::cerr << "config/matrix.json: error[MC405]: required rows lack support: " << gap_list << '\n';
                ok = false;
            }
            report["matrix"] = std::move(matrix);
        } catch (const CodedError& e) {
            report["matrix"] = {{"accepted",false},{"error",e.what()}};
            Json diag = {{"code", e.code}, {"where", "config/matrix.json"}, {"what", e.what()}};
            if (e.code == "MC302")
                diag["notes"] = Json::array({"policy pin updates require explicit human review"});
            diagnostics.push_back(std::move(diag));
            if (!json_out && !summary_out) {
                std::cerr << "config/matrix.json: error[" << e.code << "]: " << e.what() << '\n';
                if (e.code == "MC302")
                    std::cerr << "  note[MC302]: policy pin updates require explicit human review\n";
            }
            ok = false;
        } catch (const std::exception& e) {
            report["matrix"] = {{"accepted",false},{"error",e.what()}};
            diagnostics.push_back({{"code", "MC405"}, {"where", "config/matrix.json"}, {"what", e.what()}});
            if (!json_out && !summary_out)
                std::cerr << "config/matrix.json: error[MC405]: " << e.what() << '\n';
            ok = false;
        }
    }
    report["finished_unix"] = std::time(nullptr);
    report["accepted_at_run"] = ok;
    write_file(dir / "report.tmp", report.dump(2) + "\n");
    fs::rename(dir / "report.tmp", dir / "report.json");
    seal_readonly(dir / "report.json");
    if (summary_out) {
        *summary_out = {{"tool", "tddmathcheck"},
                        {"version", TDDMATHCHECK_VERSION},
                        {"profile", name},
                        {"run", id},
                        {"report", (dir / "report.json").string()},
                        {"ok", ok},
                        {"gate", ok ? "passed" : "blocked"},
                        {"tasks", report.at("tasks")},
                        {"matrix", report.contains("matrix") ? report.at("matrix") : Json(nullptr)},
                        {"diagnostics", diagnostics}};
    } else if (json_out) {
        Json out = {{"tool", "tddmathcheck"},
                    {"version", TDDMATHCHECK_VERSION},
                    {"profile", name},
                    {"run", id},
                    {"report", (dir / "report.json").string()},
                    {"ok", ok},
                    {"gate", ok ? "passed" : "blocked"},
                    {"tasks", report.at("tasks")},
                    {"matrix", report.contains("matrix") ? report.at("matrix") : Json(nullptr)},
                    {"diagnostics", diagnostics}};
        std::cout << out.dump(2) << '\n';
    } else {
        std::cout << "report: " << (dir / "report.json").string() << '\n';
    }
    return ok ? 0 : 1;
}

int gate(const string& name, const Json& p, bool json_out, Json* summary_out = nullptr) {
    const fs::path runs = runs_dir();
    const fs::path latest_file = runs / ("latest-" + name);
    Json diagnostics = Json::array();
    if (!fs::exists(latest_file)) {
        const Diagnostic diag{"MC401",
                              "config/profiles/" + name + ".json",
                              "",
                              "no verification run for profile '" + name + "'",
                              {},
                              "tddmathcheck verify " + name,
                              "tddmathcheck gate " + name};
        diagnostics.push_back(diagnostic_to_json(diag));
        if (summary_out) {
            *summary_out = {{"profile", name}, {"run", nullptr}, {"gate", "blocked"},
                            {"policy_stale", false}, {"tasks", Json::object()},
                            {"matrix_error", nullptr}, {"matrix_gaps", Json::array()},
                            {"diagnostics", diagnostics}};
        } else if (json_out) {
            Json out = {{"profile", name}, {"run", nullptr}, {"gate", "blocked"},
                        {"policy_stale", false}, {"tasks", Json::object()},
                        {"matrix_error", nullptr}, {"matrix_gaps", Json::array()},
                        {"diagnostics", diagnostics}};
            std::cout << out.dump(2) << '\n';
        } else {
            emit_diagnostic(std::cerr, diag);
        }
        return 1;
    }
    string run = read_file(latest_file);
    while (!run.empty() && (run.back() == '\n' || run.back() == '\r')) run.pop_back();
    identifier(run);
    const fs::path report_path = runs / run / "report.json";
    if (!fs::exists(report_path)) {
        const Diagnostic diag{"MC401",
                              "config/profiles/" + name + ".json",
                              "",
                              "incomplete verification run '" + run + "'",
                              {},
                              "tddmathcheck verify " + name,
                              "tddmathcheck gate " + name};
        diagnostics.push_back(diagnostic_to_json(diag));
        if (summary_out) {
            *summary_out = {{"profile", name}, {"run", run}, {"gate", "blocked"},
                            {"policy_stale", false}, {"tasks", Json::object()},
                            {"matrix_error", nullptr}, {"matrix_gaps", Json::array()},
                            {"diagnostics", diagnostics}};
        } else if (json_out) {
            Json out = {{"profile", name}, {"run", run}, {"gate", "blocked"},
                        {"policy_stale", false}, {"tasks", Json::object()},
                        {"matrix_error", nullptr}, {"matrix_gaps", Json::array()},
                        {"diagnostics", diagnostics}};
            std::cout << out.dump(2) << '\n';
        } else {
            emit_diagnostic(std::cerr, diag);
        }
        return 1;
    }

    Json report = Json::parse(read_file(report_path));
    bool ok = true;
    bool policy_stale = report.value("policy", string{}) != sha256(p.dump()) ||
                        report.value("profile", string{}) != name;
    if (policy_stale) ok = false;

    Json task_reasons = Json::object();
    std::map<string, std::vector<StaleReason>> task_stale;
    for (const auto& [key, req] : p.at("requires").items()) {
        std::vector<StaleReason> reasons;
        try {
            validate_requirement(req);
            const Json job = task(key);
            if (!report.contains("tasks") || !report.at("tasks").contains(key)) {
                reasons.push_back({"MC401", "missing task record in run " + run});
            } else {
                const Json& old = report.at("tasks").at(key);
                reasons = stale_reasons(old, job, req, binding_key(p, key));
            }
        } catch (const CodedError& e) {
            reasons.push_back({e.code, e.what()});
        } catch (const std::exception& e) {
            reasons.push_back({"MC404", e.what()});
        }
        if (!reasons.empty()) {
            ok = false;
            Json arr = Json::array();
            for (const auto& r : reasons) arr.push_back(r.message);
            task_reasons[key] = std::move(arr);
            task_stale[key] = std::move(reasons);
        }
    }

    string matrix_error;
    string matrix_error_code = "MC405";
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
        } catch (const CodedError& e) {
            matrix_error = e.what();
            matrix_error_code = e.code;
            ok = false;
        } catch (const std::exception& e) {
            matrix_error = e.what();
            ok = false;
        }
    }

    bool any_pin_mismatch = (matrix_error_code == "MC302");
    for (const auto& entry : task_stale) {
        for (const auto& r : entry.second) {
            if (r.code == "MC301" || r.code == "MC302") {
                any_pin_mismatch = true;
                break;
            }
        }
        if (any_pin_mismatch) break;
    }

    const string prof_where = "config/profiles/" + name + ".json";
    const string gate_repro = "tddmathcheck gate " + name;
    const string verify_fix = "tddmathcheck verify " + name;
    std::vector<Diagnostic> diag_list;
    if (policy_stale) {
        Diagnostic d{"MC402", prof_where, "", "profile changed since run " + run, {}, "", gate_repro};
        if (!any_pin_mismatch) d.fix = verify_fix;
        else d.notes = {"re-running verify applies only when contract and catalog pins match policy"};
        diag_list.push_back(std::move(d));
    }
    for (const auto& [key, reasons] : task_stale) {
        for (const auto& r : reasons) {
            Diagnostic d{r.code, prof_where, key, "", {}, "", gate_repro};
            if (r.code == "MC301") {
                d.what = cat_str("contract pin mismatch '", key, "'");
                d.notes = {"policy pin updates require explicit human review"};
            } else if (r.code == "MC302") {
                d.what = cat_str(key, ": ", r.message);
                d.notes = {"policy pin updates require explicit human review"};
            } else if (r.code == "MC404" || r.code == "MC401") {
                d.what = cat_str(key, ": ", r.message);
                if (!any_pin_mismatch) d.fix = verify_fix;
                else d.notes = {"re-running verify applies only when contract and catalog pins match policy"};
            } else if (r.code == "MC403") {
                d.what = cat_str(key, ": ", r.message);
                if (!any_pin_mismatch)
                    d.notes = {"resolve the failed task outcome before re-running 'tddmathcheck verify " + name + "'"};
                else
                    d.notes = {"re-running verify applies only when contract and catalog pins match policy"};
            } else {
                d.what = cat_str(key, ": ", r.message);
            }
            diag_list.push_back(std::move(d));
        }
    }
    if (!matrix_error.empty()) {
        Diagnostic d{matrix_error_code, "config/matrix.json", "", matrix_error, {}, "", gate_repro};
        if (matrix_error_code == "MC302")
            d.notes = {"policy pin updates require explicit human review"};
        else if (!any_pin_mismatch && matrix_error_code == "MC405" &&
                 matrix_error.starts_with("requirements matrix changed"))
            d.fix = verify_fix;
        diag_list.push_back(std::move(d));
    }
    if (!matrix_gaps.empty()) {
        diag_list.push_back({"MC405", "config/matrix.json", "",
                             "required rows lack support: " + join_string_array(matrix_gaps), {}, "", gate_repro});
    }
    for (const auto& d : diag_list) diagnostics.push_back(diagnostic_to_json(d));

    if (summary_out) {
        *summary_out = {{"profile", name},
                        {"run", run},
                        {"gate", ok ? "passed" : "blocked"},
                        {"policy_stale", policy_stale},
                        {"tasks", task_reasons},
                        {"matrix_error", matrix_error.empty() ? Json(nullptr) : Json(matrix_error)},
                        {"matrix_gaps", matrix_gaps},
                        {"diagnostics", diagnostics}};
        return ok ? 0 : 1;
    }

    if (json_out) {
        Json out = {{"profile", name},
                    {"run", run},
                    {"gate", ok ? "passed" : "blocked"},
                    {"policy_stale", policy_stale},
                    {"tasks", task_reasons},
                    {"matrix_error", matrix_error.empty() ? Json(nullptr) : Json(matrix_error)},
                    {"matrix_gaps", matrix_gaps},
                    {"diagnostics", diagnostics}};
        std::cout << out.dump(2) << '\n';
        return ok ? 0 : 1;
    }

    if (ok) {
        std::cout << "OK gate " << name << " run=" << run << '\n';
        return 0;
    }

    for (const auto& d : diag_list) emit_diagnostic(std::cerr, d);
    return 1;
}

void print_help() {
    std::cout <<
        "tddmathcheck " TDDMATHCHECK_VERSION " - spec-flow contract and evidence driver\n\n"
        "Usage:\n"
        "  tddmathcheck [-C DIR] <command> [args...]\n\n"
        "Project setup & standalone commands (run anywhere):\n"
        "  init [DIR] [--bin|--no-bin]  Create a starter project root (Makefile, App.typ, config/, src/)\n"
        "  --selftest                   Run embedded coherence self-tests\n"
        "  --version | -V               Print version and driver SHA-256\n"
        "  --help | -h | help [CMD]     Show general or command-specific help\n\n"
        "Project commands (auto-locate nearest project root):\n"
        "  check [MODULE] [--strict] [--json]\n"
        "                               Static checks (version | registry | tasks | policies | capability)\n"
        "  verify PROFILE [--json] [--no-report]\n"
        "                               Execute tasks, record sealed evidence, and update .build/merged.json\n"
        "  refresh PROFILE [--json] [--no-report]\n"
        "                               Re-execute only stale tasks (requires TDDMATHCHECK_TOOLCHAIN_LOCK)\n"
        "  gate PROFILE [--json]        Verify latest run evidence still matches current files\n"
        "  report PROFILE [RC]          Write .build/merged.json from latest run\n"
        "  trace PROFILE [ID] [--json]  Inspect evidence edges for a requirement or task\n"
        "  pins [TASK...] [--json]      Print current contract fingerprints\n"
        "  scope [PROFILE] [--json]     Export protected read-only and subject path boundaries\n"
        "  approve PROFILE [TASK...] --reason MSG\n"
        "                               Approve current task and matrix fingerprints (TTY + audit log)\n"
        "  draft TASK                   Draft config/inventories/<module>.json from a cases run\n"
        "  enroll ID TITLE [TASK...]    Add a requirement to config/matrix.json\n"
        "  retire ID                    Retire an unbound requirement into config/retired.jsonl\n\n"
        "Global options:\n"
        "  -C, --directory DIR          Change directory before running command\n\n"
        "Exit codes: 0 = ok/passed, 1 = check/gate blocked, 2 = usage/configuration error, 3 = internal error\n";
}

void print_command_help(const string& cmd) {
    if (cmd.empty()) { print_help(); return; }
    if (cmd == "init") {
        std::cout << "Usage: tddmathcheck init [DIR] [--bin|--no-bin]\n\n"
                     "Create a starter project root in DIR (default: '.').\n"
                     "  --bin     Always bundle ./bin/tddmathcheck\n"
                     "  --no-bin  Do not bundle ./bin/tddmathcheck\n";
    } else if (cmd == "check") {
        std::cout << "Usage: tddmathcheck check [MODULE] [--strict] [--json]\n\n"
                     "Run static coherence, registry, task, policy, and capability checks.\n"
                     "  Modules: version | registry | tasks | policies | capability\n"
                     "  --strict  Fail on incomplete capability or unreferenced tasks\n"
                     "  --json    Emit structured JSON report\n";
    } else if (cmd == "verify") {
        std::cout << "Usage: tddmathcheck verify PROFILE [--json] [--no-report]\n\n"
                     "Execute all tasks required by PROFILE, seal evidence, run gate, and write .build/merged.json.\n";
    } else if (cmd == "refresh") {
        std::cout << "Usage: tddmathcheck refresh PROFILE [--json] [--no-report]\n\n"
                     "Re-execute only stale tasks; reuses prior evidence when TDDMATHCHECK_TOOLCHAIN_LOCK is set.\n";
    } else if (cmd == "gate") {
        std::cout << "Usage: tddmathcheck gate PROFILE [--json]\n\n"
                     "Verify latest run evidence for PROFILE still matches current files and policy.\n";
    } else if (cmd == "report") {
        std::cout << "Usage: tddmathcheck report PROFILE [EXIT_STATUS]\n\n"
                     "Project latest run report for PROFILE into .build/merged.json.\n";
    } else if (cmd == "trace") {
        std::cout << "Usage: tddmathcheck trace PROFILE [ID] [--json]\n\n"
                     "Inspect requirement or task evidence edges from latest PROFILE run.\n";
    } else if (cmd == "pins") {
        std::cout << "Usage: tddmathcheck pins [TASK...] [--json]\n\n"
                     "Print current contract SHA-256 fingerprints for all or selected tasks.\n";
    } else if (cmd == "scope") {
        std::cout << "Usage: tddmathcheck scope [PROFILE] [--json]\n\n"
                     "Export read-only protected policy/contract/adapter paths and writable subject paths.\n";
    } else if (cmd == "approve") {
        std::cout << "Usage: tddmathcheck approve PROFILE [TASK...] --reason MSG\n\n"
                     "Explicitly approve current task pins (and matrix.sha256 when no TASK filter is given).\n"
                     "Requires an interactive terminal confirmation and appends to config/approvals.jsonl.\n";
    } else if (cmd == "draft") {
        std::cout << "Usage: tddmathcheck draft TASK\n\n"
                     "Run a cases task and write the observed case inventory into config/inventories/.\n";
    } else if (cmd == "enroll") {
        std::cout << "Usage: tddmathcheck enroll ID TITLE [TASK...]\n\n"
                     "Add requirement ID with TITLE to config/matrix.json and bind non-cases TASK columns.\n";
    } else if (cmd == "retire") {
        std::cout << "Usage: tddmathcheck retire ID\n\n"
                     "Move an unbound requirement ID into config/retired.jsonl tombstone registry.\n";
    } else if (cmd == "selftest" || cmd == "--selftest") {
        std::cout << "Usage: tddmathcheck --selftest\n\n"
                     "Run embedded coherence self-tests in an isolated temporary directory.\n";
    } else {
        throw UsageError("MC101", "unknown command '" + cmd + "' (run 'tddmathcheck --help' for usage)");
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
        if (fs::exists(cur / "tddmathcheck.json", ec) || fs::is_directory(cur / "config", ec))
            return false;
        const fs::path parent = cur.parent_path();
        if (parent == cur) break;
        cur = parent;
    }
    return false;
}

void require_project_root(bool found) {
    if (!found)
        throw UsageError("MC103", "not in a tddmathcheck project (no config/profiles found; run 'tddmathcheck init [dir]' to create one)");
}

int parse_exit_code(const string& s) {
    int value = 0;
    const char* end = s.data() + s.size();
    const auto [ptr, ec] = std::from_chars(s.data(), end, value);
    if (ec != std::errc{} || ptr != end)
        throw UsageError("MC101", "invalid exit status: " + s);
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
                throw UsageError("MC101", "option " + a + " requires a directory");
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
    if (cmd == "--selftest" || cmd == "selftest") {
        if (args.size() != 1) throw UsageError("MC101", "usage: tddmathcheck --selftest");
        return selftest();
    }
    if (cmd == "init") {
        fs::path dir = ".";
        bool has_dir = false;
        int bin_mode = 0;
        for (size_t i = 1; i < args.size(); ++i) {
            const string& arg = args[i];
            if (arg == "--bin") {
                if (bin_mode < 0) throw UsageError("MC101", "conflicting flags: --bin and --no-bin");
                bin_mode = 1;
            } else if (arg == "--no-bin") {
                if (bin_mode > 0) throw UsageError("MC101", "conflicting flags: --bin and --no-bin");
                bin_mode = -1;
            } else if (!arg.empty() && arg[0] != '-' && !has_dir) {
                dir = arg;
                has_dir = true;
            } else {
                throw UsageError("MC101", "usage: tddmathcheck init [dir] [--bin|--no-bin]");
            }
        }
        return init_project(dir, bin_mode);
    }

    static const std::set<string> project_cmds = {
        "check", "verify", "refresh", "gate", "report", "trace", "pins", "scope", "approve", "draft", "retire", "enroll"
    };
    if (!project_cmds.contains(cmd)) {
        if (!cmd.empty() && cmd[0] == '-')
            throw UsageError("MC101", "unknown option '" + cmd + "' (run 'tddmathcheck --help' for usage)");
        throw UsageError("MC101", "unknown command '" + cmd + "' (run 'tddmathcheck --help' for usage)");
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
            else throw UsageError("MC101", "usage: tddmathcheck check [module] [--strict] [--json]");
        }
        require_project_root(in_project);
        return check_cli(mod, strict, json_out);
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
        if (fs::is_directory("config/tasks")) {
            for (const auto& entry : fs::directory_iterator("config/tasks")) {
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
            for (const auto& [k, v] : pins.items())
                std::cout << k << "  " << v.get<string>() << '\n';
        }
        return 0;
    }
    if (cmd == "scope") {
        string prof;
        bool json_out = false;
        for (size_t i = 1; i < args.size(); ++i) {
            if (args[i] == "--json") json_out = true;
            else if (!args[i].empty() && args[i][0] != '-' && prof.empty()) prof = args[i];
            else throw UsageError("MC101", "usage: tddmathcheck scope [profile] [--json]" + available_profiles_suffix());
        }
        require_project_root(in_project);
        return scope_cli(prof, json_out);
    }
    if (cmd == "approve") {
        string prof, reason;
        std::set<string> only;
        for (size_t i = 1; i < args.size(); ++i) {
            const string& arg = args[i];
            if (arg == "--reason") {
                if (i + 1 >= args.size())
                    throw UsageError("MC105", "option --reason requires a message");
                reason = args[++i];
            } else if (arg.starts_with("--reason=")) {
                reason = arg.substr(9);
            } else if (!arg.empty() && arg[0] != '-') {
                if (prof.empty()) prof = arg;
                else only.insert(arg);
            } else {
                throw UsageError("MC101", "usage: tddmathcheck approve <profile> [task...] --reason <msg>" + available_profiles_suffix());
            }
        }
        if (prof.empty())
            throw UsageError("MC101", "usage: tddmathcheck approve <profile> [task...] --reason <msg>" + available_profiles_suffix());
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
        if (args.size() != 2 || args[1].empty() || args[1][0] == '-')
            throw UsageError("MC101", "usage: tddmathcheck draft <task>" + available_tasks_suffix());
        require_project_root(in_project);
        return draft(args[1]);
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
        bool json_out = false;
        for (size_t i = 1; i < args.size(); ++i) {
            const string& arg = args[i];
            if (arg == "--json") {
                json_out = true;
            } else if (!arg.empty() && arg[0] != '-') {
                if (prof.empty()) prof = arg;
                else if (id.empty()) id = arg;
                else throw UsageError("MC101", "usage: tddmathcheck trace <profile> [id] [--json]" + available_profiles_suffix());
            } else {
                throw UsageError("MC101", "usage: tddmathcheck trace <profile> [id] [--json]" + available_profiles_suffix());
            }
        }
        if (prof.empty())
            throw UsageError("MC101", "usage: tddmathcheck trace <profile> [id] [--json]" + available_profiles_suffix());
        require_project_root(in_project);
        return trace(prof, id, json_out);
    }
    if (cmd == "gate") {
        string prof;
        bool json_out = false;
        for (size_t i = 1; i < args.size(); ++i) {
            if (args[i] == "--json") json_out = true;
            else if (!args[i].empty() && args[i][0] != '-' && prof.empty()) prof = args[i];
            else throw UsageError("MC101", "usage: tddmathcheck gate <profile> [--json]" + available_profiles_suffix());
        }
        if (prof.empty())
            throw UsageError("MC101", "usage: tddmathcheck gate <profile> [--json]" + available_profiles_suffix());
        require_project_root(in_project);
        auto p = profile(prof);
        const fs::path runs = runs_dir();
        fs::create_directories(runs);
        int lock = open((runs / "lock").c_str(), O_CREAT | O_RDWR, 0600);
        if (lock < 0 || flock(lock, LOCK_EX) != 0) throw InternalError("MC502", "cannot lock evidence store");
        return gate(prof, p, json_out);
    }

    // verify | refresh
    string prof;
    bool json_out = false, no_report = false;
    for (size_t i = 1; i < args.size(); ++i) {
        const string& arg = args[i];
        if (arg == "--json") json_out = true;
        else if (arg == "--no-report") no_report = true;
        else if (!arg.empty() && arg[0] != '-' && prof.empty()) prof = arg;
        else throw UsageError("MC101", "usage: tddmathcheck " + cmd + " <profile> [--json] [--no-report]" + available_profiles_suffix());
    }
    if (prof.empty())
        throw UsageError("MC101", "usage: tddmathcheck " + cmd + " <profile> [--json] [--no-report]" + available_profiles_suffix());
    require_project_root(in_project);
    auto p = profile(prof);
    const fs::path runs = runs_dir();
    fs::create_directories(runs);
    int lock = open((runs / "lock").c_str(), O_CREAT | O_RDWR, 0600);
    if (lock < 0 || flock(lock, LOCK_EX) != 0) throw InternalError("MC502", "cannot lock evidence store");
    int result = 1;
    Json summary;
    try {
        result = verify(prof, p, cmd == "refresh", json_out, json_out ? &summary : nullptr);
        if (result == 0) {
            Json gate_summary;
            result = gate(prof, p, false, json_out ? &gate_summary : nullptr);
            if (json_out) {
                summary["gate"] = gate_summary.at("gate");
                summary["ok"] = (result == 0);
                for (const auto& d : gate_summary.at("diagnostics"))
                    summary["diagnostics"].push_back(d);
            }
        }
    } catch (...) {
        if (!no_report) {
            try {
                publish_report(prof, 2);
            } catch (const std::exception& e) {
                std::cerr << "tddmathcheck: warning: failed to update .build/merged.json: " << e.what() << '\n';
            }
        }
        throw;
    }
    if (!no_report) {
        publish_report(prof, result);
        if (json_out) summary["merged_report"] = ".build/merged.json";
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
