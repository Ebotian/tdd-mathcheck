// Core error types, diagnostics, filesystem helpers, and subprocess execution.
#pragma once

#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <nlohmann/json.hpp>
#include <ranges>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/sha256.hpp"

namespace fs = std::filesystem;
using Json = nlohmann::json;
using std::runtime_error;
using std::string;
using std::string_view;

#ifndef TDDMATHCHECK_VERSION
#define TDDMATHCHECK_VERSION "dev"
#endif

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

struct Diagnostic {
    string code;
    string where;
    string task;
    string what;
    std::vector<string> notes;
    string fix;
    string repro;
};

template <typename... Args>
inline string cat_str(Args&&... args) {
    string out;
    (out.append(std::forward<Args>(args)), ...);
    return out;
}

inline string trim_newlines(string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    return s;
}

inline string trim_ws(std::string_view sv) {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) sv.remove_prefix(1);
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) sv.remove_suffix(1);
    return string(sv);
}

inline string read_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw InternalError("MC501", "cannot read " + path.string());
    std::ostringstream data;
    data << in.rdbuf();
    if (in.bad()) throw InternalError("MC501", "read failed " + path.string());
    return data.str();
}

inline void write_file(const fs::path& path, string_view data) {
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

inline void write_json(const fs::path& path, const Json& value) {
    const fs::path tmp = path.string() + ".tmp";
    write_file(tmp, value.dump(2) + "\n");
    fs::rename(tmp, path);
}

inline Json load_doc(const fs::path& path) { return Json::parse(read_file(path)); }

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

inline string join_set(const std::set<string>& values) {
    string out;
    for (const auto& v : values) out += (out.empty() ? "" : " ") + v;
    return out;
}

inline bool is_valid_identifier(std::string_view id) {
    return !id.empty() && id != "." && id != ".." &&
           id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789+-_.") ==
               std::string_view::npos;
}

inline void identifier(const string& id) {
    if (!is_valid_identifier(id))
        throw UsageError("MC102", "invalid identifier: " + id);
}

inline fs::path relative_file(const string& name) {
    fs::path p(name);
    if (p.empty() || p.is_absolute() || p.lexically_normal() != p ||
        *p.begin() == ".." || *p.begin() == ".build")
        throw UsageError("MC102", "expected project-relative file: " + name);
    return p;
}

inline std::set<string> distinct_names(const Json& values) {
    if (!values.is_array()) throw UsageError("MC202", "expected an array of IDs");
    std::set<string> names;
    for (const auto& v : values) {
        string id = v.get<string>();
        identifier(id);
        if (!names.insert(id).second) throw UsageError("MC202", "duplicate ID: " + id);
    }
    return names;
}

inline fs::path executable(const string& name) {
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

inline int run_capture(const string& command, string& out) {
    FILE* pipe = popen((command + " 2>/dev/null").c_str(), "r");
    if (!pipe) return -1;
    std::array<char, 4096> buf{};
    out.clear();
    while (std::fgets(buf.data(), static_cast<int>(buf.size()), pipe)) out += buf.data();
    const int status = pclose(pipe);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

// timeout owns the process group and sends KILL if a backend ignores TERM.
inline int execute(const fs::path& stage, const fs::path& script, unsigned seconds) {
    string limit = std::to_string(seconds);
    const auto timeout = executable("timeout"), bash = executable("bash");
    if (timeout.empty() || bash.empty())
        throw InternalError("MC502", "required execution tools (timeout, bash) missing from PATH");
    fs::path log = stage / "run.log";
    int fd = open(log.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) throw InternalError("MC502", "cannot open run log");
    pid_t child = fork();
    if (child < 0) {
        close(fd);
        throw InternalError("MC502", "fork failed");
    }
    if (child == 0) {
        if (chdir(stage.c_str()) || dup2(fd, STDOUT_FILENO) < 0 || dup2(fd, STDERR_FILENO) < 0) _exit(126);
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

inline int execute_command(const fs::path& stage, const string& command, unsigned seconds,
                           const std::map<string, string>& env_overrides = {}) {
    string limit = std::to_string(seconds);
    const auto timeout = executable("timeout"), bash = executable("bash");
    if (timeout.empty() || bash.empty())
        throw InternalError("MC502", "required execution tools (timeout, bash) missing from PATH");
    fs::path stdout_log = stage / "stdout.log";
    fs::path stderr_log = stage / "stderr.log";
    int out_fd = open(stdout_log.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (out_fd < 0) throw InternalError("MC502", "cannot open stdout log");
    int err_fd = open(stderr_log.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (err_fd < 0) {
        close(out_fd);
        throw InternalError("MC502", "cannot open stderr log");
    }
    pid_t child = fork();
    if (child < 0) {
        close(out_fd);
        close(err_fd);
        throw InternalError("MC502", "fork failed");
    }
    if (child == 0) {
        if (chdir(stage.c_str()) || dup2(out_fd, STDOUT_FILENO) < 0 || dup2(err_fd, STDERR_FILENO) < 0)
            _exit(126);
        close(out_fd);
        close(err_fd);
        for (const auto& [k, v] : env_overrides) setenv(k.c_str(), v.c_str(), 1);
        execl(timeout.c_str(), "timeout", "-k", "2s", limit.c_str(), bash.c_str(), "-c",
              command.c_str(), static_cast<char*>(nullptr));
        _exit(127);
    }
    close(out_fd);
    close(err_fd);
    int status{};
    while (waitpid(child, &status, 0) < 0) {
        if (errno != EINTR) throw InternalError("MC502", "waitpid failed");
    }
    string combined;
    if (fs::exists(stderr_log)) combined += read_file(stderr_log);
    if (fs::exists(stdout_log)) {
        if (!combined.empty() && combined.back() != '\n') combined.push_back('\n');
        combined += read_file(stdout_log);
    }
    write_file(stage / "run.log", combined);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

inline string log_tail(const fs::path& log, size_t max_lines = 3) {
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

inline void emit_diagnostic(std::ostream& os, const Diagnostic& d, const char* indent = "") {
    os << indent << d.where << ": error[" << d.code << "]: " << d.what << '\n';
    for (const auto& note : d.notes)
        os << indent << "  note[" << d.code << "]: " << note << '\n';
    if (!d.fix.empty())
        os << indent << "  fix[" << d.code << "]: " << d.fix << '\n';
    if (!d.repro.empty())
        os << indent << "  repro[" << d.code << "]: " << d.repro << '\n';
}

inline Json diagnostic_to_json(const Diagnostic& d) {
    Json item = {{"code", d.code}, {"where", d.where}, {"what", d.what}};
    if (!d.task.empty()) item["task"] = d.task;
    if (!d.notes.empty()) item["notes"] = d.notes;
    if (!d.fix.empty()) item["fix"] = d.fix;
    if (!d.repro.empty()) item["repro"] = d.repro;
    return item;
}
