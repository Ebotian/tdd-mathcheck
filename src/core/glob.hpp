// Controlled deterministic glob expansion (*, **, ?, !exclude).
#pragma once

#include <algorithm>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "core/io.hpp"

namespace glob_detail {

inline std::vector<string> split_segments(std::string_view p) {
    std::vector<string> segs;
    size_t pos = 0;
    while (pos <= p.size()) {
        size_t slash = p.find('/', pos);
        if (slash == std::string_view::npos) {
            if (pos < p.size()) segs.emplace_back(p.substr(pos));
            break;
        }
        if (slash > pos) segs.emplace_back(p.substr(pos, slash - pos));
        pos = slash + 1;
    }
    return segs;
}

inline bool match_segment(std::string_view pat, std::string_view text) {
    size_t pi = 0, ti = 0, star_pi = string::npos, star_ti = 0;
    while (ti < text.size()) {
        if (pi < pat.size() && (pat[pi] == '?' || pat[pi] == text[ti])) {
            ++pi;
            ++ti;
        } else if (pi < pat.size() && pat[pi] == '*') {
            star_pi = pi++;
            star_ti = ti;
        } else if (star_pi != string::npos) {
            pi = star_pi + 1;
            ti = ++star_ti;
        } else {
            return false;
        }
    }
    while (pi < pat.size() && pat[pi] == '*') ++pi;
    return pi == pat.size();
}

inline bool match_segments(const std::vector<string>& pat, size_t pi, const std::vector<string>& path, size_t si) {
    size_t star_pi = string::npos;
    size_t star_si = 0;
    while (si < path.size()) {
        if (pi < pat.size() && pat[pi] == "**") {
            while (pi + 1 < pat.size() && pat[pi + 1] == "**") ++pi;
            star_pi = pi++;
            star_si = si;
        } else if (pi < pat.size() && match_segment(pat[pi], path[si])) {
            ++pi;
            ++si;
        } else if (star_pi != string::npos) {
            pi = star_pi + 1;
            si = ++star_si;
        } else {
            return false;
        }
    }
    while (pi < pat.size() && pat[pi] == "**") ++pi;
    return pi == pat.size();
}

inline bool is_internal_or_ignored_dir(const fs::path& rel) {
    const auto segs = split_segments(rel.generic_string());
    if (segs.empty()) return false;
    if (segs[0] == ".git" || segs[0] == ".build" || segs[0] == "node_modules" ||
        segs[0] == ".venv" || segs[0] == "target" || segs[0] == "__pycache__" ||
        segs[0] == ".pytest_cache") {
        return true;
    }
    if (segs.size() >= 2 && segs[0] == ".tddmc" && segs[1] == "run") return true;
    return false;
}

inline void validate_pattern_safety(const string& raw, string_view body) {
    if (body.empty()) throw UsageError("MC102", "empty glob pattern: " + raw);
    if (body.front() == '/') throw UsageError("MC102", "glob pattern must be project-relative: " + raw);
    const auto segs = split_segments(body);
    if (segs.empty()) throw UsageError("MC102", "invalid glob pattern: " + raw);
    for (const auto& s : segs) {
        if (s == ".." || s == ".")
            throw UsageError("MC102", "glob pattern cannot contain '.' or '..': " + raw);
    }
    if (segs[0] == ".git" || segs[0] == ".build")
        throw UsageError("MC102", "glob pattern cannot target internal directory: " + raw);
    if (segs.size() >= 2 && segs[0] == ".tddmc" && segs[1] == "run")
        throw UsageError("MC102", "glob pattern cannot target .tddmc/run: " + raw);
}

inline fs::path anchor_root(const std::vector<string>& segs) {
    fs::path anchor;
    for (const auto& s : segs) {
        if (s.contains('*') || s.contains('?')) break;
        anchor /= s;
    }
    return anchor;
}

inline bool is_within_root(const fs::path& root_canon, const fs::path& candidate) {
    std::error_code ec;
    const fs::path target = fs::weakly_canonical(candidate, ec);
    if (ec) return false;
    auto it_r = root_canon.begin(), it_t = target.begin();
    for (; it_r != root_canon.end() && it_t != target.end(); ++it_r, ++it_t) {
        if (*it_r != *it_t) return false;
    }
    return it_r == root_canon.end();
}

}  // namespace glob_detail

inline bool is_glob_pattern(std::string_view s) {
    if (!s.empty() && s.front() == '!') return true;
    return s.contains('*') || s.contains('?');
}

inline bool glob_match(std::string_view pattern, std::string_view rel_path) {
    return glob_detail::match_segments(glob_detail::split_segments(pattern), 0,
                                       glob_detail::split_segments(rel_path), 0);
}

inline std::vector<string> expand_path_specs(const Json& specs, const char* role_label,
                                                bool allow_empty_glob = false,
                                                bool require_literal_exists = true) {
    if (!specs.is_array()) throw UsageError("MC206", cat_str(role_label, " must be an array"));
    std::set<string> matched;
    std::error_code ec;
    const fs::path root_canon = fs::weakly_canonical(fs::current_path(), ec);
    if (ec) throw InternalError("MC501", "cannot canonicalize project root");

    auto scan_pattern = [&](const string& pattern) {
        const auto segs = glob_detail::split_segments(pattern);
        const fs::path anchor = glob_detail::anchor_root(segs);
        const fs::path start = anchor.empty() ? fs::path(".") : anchor;
        if (!fs::exists(start, ec)) return std::vector<string>{};
        if (fs::is_regular_file(start, ec)) {
            if (!glob_detail::is_within_root(root_canon, start))
                throw UsageError("MC102", "path escapes project root: " + pattern);
            const string rel = start.lexically_normal().generic_string();
            if (glob_match(pattern, rel)) return std::vector<string>{rel};
            return std::vector<string>{};
        }
        if (!fs::is_directory(start, ec)) return std::vector<string>{};

        std::vector<string> found;
        fs::recursive_directory_iterator it(start, fs::directory_options::skip_permission_denied, ec);
        for (const fs::recursive_directory_iterator end; it != end; it.increment(ec)) {
            if (ec) {
                ec.clear();
                continue;
            }
            const fs::path rel = it->path().lexically_relative(".");
            if (it->is_symlink(ec) && !glob_detail::is_within_root(root_canon, it->path())) {
                if (it->is_directory(ec)) it.disable_recursion_pending();
                continue;
            }
            if (it->is_directory(ec)) {
                if (glob_detail::is_internal_or_ignored_dir(rel)) {
                    it.disable_recursion_pending();
                }
                continue;
            }
            if (!it->is_regular_file(ec)) continue;
            const string rel_str = rel.generic_string();
            if (glob_detail::is_internal_or_ignored_dir(rel)) continue;
            if (!glob_detail::is_within_root(root_canon, it->path())) continue;
            if (glob_match(pattern, rel_str)) found.push_back(rel_str);
        }
        return found;
    };

    for (const auto& entry : specs) {
        if (!entry.is_string()) throw UsageError("MC206", cat_str(role_label, " entries must be strings"));
        const string spec = entry.get<string>();
        if (!is_glob_pattern(spec)) {
            const fs::path rel = relative_file(spec);
            if (require_literal_exists && !fs::exists(rel))
                throw UsageError("MC206", "missing input file: " + spec);
            if (fs::exists(rel) && !glob_detail::is_within_root(root_canon, rel))
                throw UsageError("MC102", "path escapes project root: " + spec);
            matched.insert(rel.generic_string());
            continue;
        }
        if (spec.front() == '!') {
            const string pat = spec.substr(1);
            glob_detail::validate_pattern_safety(spec, pat);
            for (auto it = matched.begin(); it != matched.end();) {
                if (glob_match(pat, *it)) it = matched.erase(it);
                else ++it;
            }
            continue;
        }
        glob_detail::validate_pattern_safety(spec, spec);
        const auto hits = scan_pattern(spec);
        if (hits.empty() && !allow_empty_glob) {
            throw UsageError("MC206", "glob matched no files: " + spec);
        }
        matched.insert(hits.begin(), hits.end());
    }

    // std::set<string> already orders deterministically in UTF-8 byte order.
    return {matched.begin(), matched.end()};
}
