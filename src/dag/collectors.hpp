// Zero-intrusion read-only dependency DAG collectors for Cargo, Go, TypeScript/JS, and Python.
#pragma once

#include <algorithm>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "core/inventory.hpp"
#include "core/task.hpp"
#include "dag/graph.hpp"
#include "parsers/types.hpp"

namespace dag_detail {

inline std::vector<Json> parse_concatenated_json(std::string_view text) {
    std::vector<Json> docs;
    size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i])) != 0) ++i;
        if (i >= text.size()) break;
        if (text[i] != '{') {
            ++i;
            continue;
        }
        const size_t start = i;
        int depth = 0;
        bool in_str = false;
        bool esc = false;
        for (; i < text.size(); ++i) {
            const char ch = text[i];
            if (in_str) {
                if (esc) esc = false;
                else if (ch == '\\') esc = true;
                else if (ch == '"') in_str = false;
                continue;
            }
            if (ch == '"') {
                in_str = true;
            } else if (ch == '{') {
                ++depth;
            } else if (ch == '}') {
                --depth;
                if (depth == 0) {
                    ++i;
                    break;
                }
            }
        }
        if (depth == 0) {
            try {
                docs.push_back(Json::parse(text.substr(start, i - start)));
            } catch (const std::exception&) {
                continue;
            }
        }
    }
    return docs;
}

inline string shell_quote(std::string_view s) {
    string out = "'";
    for (char ch : s) {
        if (ch == '\'') out += "'\\''";
        else out.push_back(ch);
    }
    out.push_back('\'');
    return out;
}

inline std::vector<string> extract_ts_relative_specifiers(const string& content) {
    std::vector<string> specs;
    // Scan string literals following from / import( / require(.
    std::istringstream in(content);
    bool in_block_comment = false;
    for (string line; std::getline(in, line);) {
        string clean;
        clean.reserve(line.size());
        for (size_t i = 0; i < line.size(); ++i) {
            if (in_block_comment) {
                if (i + 1 < line.size() && line[i] == '*' && line[i + 1] == '/') {
                    in_block_comment = false;
                    ++i;
                }
                continue;
            }
            if (i + 1 < line.size() && line[i] == '/' && line[i + 1] == '*') {
                in_block_comment = true;
                ++i;
                continue;
            }
            if (i + 1 < line.size() && line[i] == '/' && line[i + 1] == '/') break;
            clean.push_back(line[i]);
        }

        auto find_quoted = [&](size_t pos) {
            while (pos < clean.size() && (clean[pos] == ' ' || clean[pos] == '\t')) ++pos;
            if (pos >= clean.size() || (clean[pos] != '\'' && clean[pos] != '"')) return;
            const char q = clean[pos++];
            const size_t end = clean.find(q, pos);
            if (end == string::npos) return;
            const string spec = clean.substr(pos, end - pos);
            if (spec.starts_with("./") || spec.starts_with("../")) specs.push_back(spec);
        };

        for (size_t p = 0; p < clean.size();) {
            const size_t from_pos = clean.find("from", p);
            if (from_pos == string::npos) break;
            const bool left_ok = (from_pos == 0 || std::isalnum(static_cast<unsigned char>(clean[from_pos - 1])) == 0);
            const bool right_ok =
                (from_pos + 4 < clean.size() &&
                 std::isalnum(static_cast<unsigned char>(clean[from_pos + 4])) == 0);
            if (left_ok && right_ok) find_quoted(from_pos + 4);
            p = from_pos + 4;
        }
        for (const char* call : {"import(", "require("}) {
            const size_t clen = std::char_traits<char>::length(call);
            for (size_t p = 0; p < clean.size();) {
                const size_t hit = clean.find(call, p);
                if (hit == string::npos) break;
                find_quoted(hit + clen);
                p = hit + clen;
            }
        }
    }
    return specs;
}

inline string resolve_ts_import(const fs::path& importer, const string& spec,
                                const std::set<string>& known_files) {
    const fs::path base = (importer.parent_path() / spec).lexically_normal();
    string base_str = base.generic_string();
    if (known_files.contains(base_str)) return base_str;
    for (const char* ext : {".ts", ".tsx", ".js", ".jsx", ".mjs", ".mts", "/index.ts", "/index.tsx", "/index.js"}) {
        const string cand = base_str + ext;
        if (known_files.contains(cand)) return cand;
    }
    // TypeScript ESM imports often write './foo.js' pointing to './foo.ts'.
    if (base_str.ends_with(".js")) {
        const string ts_cand = base_str.substr(0, base_str.size() - 3) + ".ts";
        if (known_files.contains(ts_cand)) return ts_cand;
    }
    return {};
}

inline bool is_ts_file(const string& path) {
    return path.ends_with(".ts") || path.ends_with(".tsx") || path.ends_with(".js") ||
           path.ends_with(".jsx") || path.ends_with(".mjs") || path.ends_with(".mts");
}

inline bool is_test_like_file(const string& path) {
    return path.contains(".test.") || path.contains(".spec.") || path.starts_with("test/") ||
           path.starts_with("tests/") || path.ends_with("_test.py") || path.ends_with("_test.go") ||
           path.ends_with("_test.rs");
}

inline std::map<string, string> load_suite_requirements_from_inventories() {
    std::map<string, string> suite_reqs;
    std::error_code ec;
    if (!fs::is_directory(layout().inventories_dir(), ec)) return suite_reqs;
    for (const auto& entry : fs::directory_iterator(layout().inventories_dir(), ec)) {
        if (entry.path().extension() != ".json") continue;
        try {
            const Json inv = load_doc(entry.path());
            for (const auto& item : load_inventory_entries(inv, inv.value("scope", string{}))) {
                const size_t sep = item.id.find("::");
                if (sep == string::npos) continue;
                const string raw_suite = item.id.substr(0, sep);
                if (!item.requirements.empty() && !suite_reqs.contains(raw_suite)) {
                    suite_reqs[raw_suite] = item.requirements.front();
                }
            }
        } catch (const std::exception&) {
            continue;
        }
    }
    return suite_reqs;
}

inline std::map<string, std::vector<string>> load_explicit_suite_entries() {
    std::map<string, std::vector<string>> entries;
    std::error_code ec;
    if (!fs::is_directory(layout().inventories_dir(), ec)) return entries;
    for (const auto& entry : fs::directory_iterator(layout().inventories_dir(), ec)) {
        if (entry.path().extension() != ".json") continue;
        try {
            const Json inv = load_doc(entry.path());
            for (const auto& [suite, paths] : load_inventory_suite_entries(inv)) {
                auto& dst = entries[suite];
                dst.insert(dst.end(), paths.begin(), paths.end());
            }
        } catch (const std::exception&) {
            continue;
        }
    }
    return entries;
}

inline void attach_explicit_suite_entries(DependencyGraph& g) {
    const auto explicit_entries = load_explicit_suite_entries();
    if (explicit_entries.empty()) return;
    for (auto& [id, node] : g.nodes) {
        if (node.kind != "suite") continue;
        for (const auto& [suite_name, entry_paths] : explicit_entries) {
            if (id != "suite:" + suite_name &&
                std::ranges::find(node.files, suite_name) == node.files.end()) {
                continue;
            }
            for (const auto& ep : entry_paths) {
                if (g.nodes.contains(ep)) {
                    node.deps.push_back(ep);
                    continue;
                }
                for (const auto& [mid, mnode] : g.nodes) {
                    if (mnode.kind == "module" &&
                        std::ranges::find(mnode.files, ep) != mnode.files.end()) {
                        node.deps.push_back(mid);
                    }
                }
            }
        }
    }
}

inline std::vector<string> extract_quoted_subject_refs(const string& content, const fs::path& importer,
                                                       const std::set<string>& subjects_set) {
    std::vector<string> refs;
    for (size_t i = 0; i < content.size(); ++i) {
        const char q = content[i];
        if (q != '\'' && q != '"' && q != '`') continue;
        const size_t end = content.find(q, i + 1);
        if (end == string::npos) break;
        const string lit = content.substr(i + 1, end - i - 1);
        i = end;
        if (lit.empty() || lit.size() > 160 || lit.contains('\n')) continue;
        if (subjects_set.contains(lit)) {
            refs.push_back(lit);
            continue;
        }
        if (lit.starts_with("./") || lit.starts_with("../")) {
            const string rel = (importer.parent_path() / lit).lexically_normal().generic_string();
            if (subjects_set.contains(rel)) refs.push_back(rel);
        }
    }
    return refs;
}

inline std::vector<string> collect_all_task_files(bool subjects_only, bool contracts_only) {
    std::set<string> files;
    for (const auto& tname : list_stems(layout().tasks_dir())) {
        try {
            const Json job = task(tname);
            if (!contracts_only) {
                for (const auto& f : resolve_subjects(job, true)) files.insert(f);
            }
            if (!subjects_only) {
                for (const auto& f : resolve_contracts(job, true)) files.insert(f);
            }
        } catch (const std::exception&) {
            continue;
        }
    }
    return {files.begin(), files.end()};
}

inline DependencyGraph collect_cargo_dag() {
    DependencyGraph g;
    g.generator = "cargo-metadata";
    string out;
    if (executable("cargo").empty() || run_capture("cargo metadata --format-version 1 --no-deps", out) != 0) {
        return g;
    }
    Json meta;
    try {
        meta = Json::parse(out);
    } catch (const std::exception&) {
        return g;
    }
    const fs::path root_canon = fs::weakly_canonical(fs::current_path());
    auto rel_path = [&](const string& abs) -> string {
        std::error_code ec;
        const fs::path rel = fs::relative(fs::weakly_canonical(abs, ec), root_canon, ec);
        return ec ? abs : rel.generic_string();
    };

    std::set<string> workspace_ids;
    for (const auto& id : meta.value("workspace_members", Json::array())) {
        if (id.is_string()) workspace_ids.insert(id.get<string>());
    }

    std::set<string> member_names;
    for (const auto& pkg : meta.value("packages", Json::array())) {
        const string pid = pkg.value("id", string{});
        if (!workspace_ids.empty() && !workspace_ids.contains(pid)) continue;
        member_names.insert(pkg.value("name", string{}));
    }

    const auto suite_reqs = load_suite_requirements_from_inventories();

    for (const auto& pkg : meta.value("packages", Json::array())) {
        const string pid = pkg.value("id", string{});
        if (!workspace_ids.empty() && !workspace_ids.contains(pid)) continue;
        const string pkg_name = pkg.value("name", string{});

        GraphNode mod_node;
        mod_node.id = pkg_name;
        mod_node.kind = "module";

        for (const auto& dep : pkg.value("dependencies", Json::array())) {
            const string dname = dep.value("name", string{});
            const string kind = dep.contains("kind") && dep.at("kind").is_string() ? dep.at("kind").get<string>() : "";
            if ((kind.empty() || kind == "normal") && member_names.contains(dname)) {
                mod_node.deps.push_back(dname);
            }
        }

        std::vector<GraphNode> test_suites;
        for (const auto& tgt : pkg.value("targets", Json::array())) {
            const string src_rel = rel_path(tgt.value("src_path", string{}));
            bool is_test = false;
            for (const auto& k : tgt.value("kind", Json::array())) {
                if (k == "test") is_test = true;
            }
            if (is_test) {
                GraphNode suite_node;
                suite_node.id = "suite:" + src_rel;
                suite_node.kind = "suite";
                suite_node.files.push_back(src_rel);
                suite_node.deps.push_back(pkg_name);
                if (suite_reqs.contains(src_rel)) suite_node.requirement = suite_reqs.at(src_rel);
                else suite_node.requirement = sanitize_req_id(src_rel);
                test_suites.push_back(std::move(suite_node));
            } else {
                mod_node.files.push_back(src_rel);
            }
        }
        if (test_suites.empty() && !mod_node.files.empty()) {
            // Unit tests live inside src/lib.rs or src/main.rs.
            const string primary = mod_node.files.front();
            GraphNode suite_node;
            suite_node.id = "suite:" + primary;
            suite_node.kind = "suite";
            suite_node.files.push_back(primary);
            suite_node.deps.push_back(pkg_name);
            if (suite_reqs.contains(primary)) suite_node.requirement = suite_reqs.at(primary);
            else suite_node.requirement = sanitize_req_id(primary);
            test_suites.push_back(std::move(suite_node));
        }

        g.nodes[mod_node.id] = std::move(mod_node);
        for (auto& sn : test_suites) g.nodes[sn.id] = std::move(sn);
    }

    attach_explicit_suite_entries(g);
    finalize_graph(g);
    return g;
}

inline DependencyGraph collect_go_dag() {
    DependencyGraph g;
    g.generator = "go-list";
    string out;
    if (executable("go").empty() || run_capture("go list -json ./...", out) != 0) {
        return g;
    }
    const auto pkgs = parse_concatenated_json(out);
    if (pkgs.empty()) return g;

    string mod_prefix;
    std::set<string> internal_import_paths;
    for (const auto& p : pkgs) {
        if (p.contains("Module") && p.at("Module").is_object()) {
            mod_prefix = p.at("Module").value("Path", string{});
        }
        const string ip = p.value("ImportPath", string{});
        if (!ip.empty()) internal_import_paths.insert(ip);
    }

    auto short_pkg = [&](const string& ip) -> string {
        if (!mod_prefix.empty() && ip == mod_prefix) return "root";
        if (!mod_prefix.empty() && ip.starts_with(mod_prefix + "/")) return ip.substr(mod_prefix.size() + 1);
        return ip;
    };

    const fs::path root_canon = fs::weakly_canonical(fs::current_path());
    auto rel_dir = [&](const string& abs) -> string {
        std::error_code ec;
        const fs::path rel = fs::relative(fs::weakly_canonical(abs, ec), root_canon, ec);
        if (ec || rel.empty() || rel == ".") return "";
        return rel.generic_string();
    };
    const auto suite_reqs = load_suite_requirements_from_inventories();

    for (const auto& p : pkgs) {
        const string ip = p.value("ImportPath", string{});
        if (ip.empty()) continue;
        const string mod_id = short_pkg(ip);
        const string dir_rel = rel_dir(p.value("Dir", string{}));

        auto join_rel = [&](const string& file) -> string {
            return dir_rel.empty() ? file : cat_str(dir_rel, "/", file);
        };

        if (p.contains("GoFiles") && p.at("GoFiles").is_array() && !p.at("GoFiles").empty()) {
            GraphNode node;
            node.id = mod_id;
            node.kind = "module";
            for (const auto& f : p.at("GoFiles")) node.files.push_back(join_rel(f.get<string>()));
            for (const auto& imp : p.value("Imports", Json::array())) {
                const string imp_s = imp.get<string>();
                if (internal_import_paths.contains(imp_s) && imp_s != ip) {
                    node.deps.push_back(short_pkg(imp_s));
                }
            }
            g.nodes[mod_id] = std::move(node);
        }

        const bool has_tests = (p.contains("TestGoFiles") && !p.at("TestGoFiles").empty()) ||
                               (p.contains("XTestGoFiles") && !p.at("XTestGoFiles").empty());
        if (has_tests) {
            GraphNode snode;
            snode.id = "suite:" + mod_id;
            snode.kind = "suite";
            for (const auto& f : p.value("TestGoFiles", Json::array())) snode.files.push_back(join_rel(f.get<string>()));
            for (const auto& f : p.value("XTestGoFiles", Json::array())) snode.files.push_back(join_rel(f.get<string>()));
            if (g.nodes.contains(mod_id)) snode.deps.push_back(mod_id);
            for (const char* field : {"Imports", "TestImports", "XTestImports"}) {
                for (const auto& imp : p.value(field, Json::array())) {
                    const string imp_s = imp.get<string>();
                    if (internal_import_paths.contains(imp_s)) snode.deps.push_back(short_pkg(imp_s));
                }
            }
            if (suite_reqs.contains(ip)) snode.requirement = suite_reqs.at(ip);
            else snode.requirement = sanitize_req_id(mod_id);
            g.nodes[snode.id] = std::move(snode);
        }
    }

    attach_explicit_suite_entries(g);
    finalize_graph(g);
    return g;
}

inline DependencyGraph collect_ts_dag(const std::vector<string>& extra_files = {}) {
    DependencyGraph g;
    g.generator = "ts-import";

    std::set<string> subjects_set;
    std::set<string> contracts_set;
    for (const auto& f : collect_all_task_files(true, false)) {
        if (is_ts_file(f)) subjects_set.insert(f);
    }
    for (const auto& f : collect_all_task_files(false, true)) {
        if (is_ts_file(f)) contracts_set.insert(f);
    }
    for (const auto& f : extra_files) {
        if (!is_ts_file(f)) continue;
        if (is_test_like_file(f)) contracts_set.insert(f);
        else subjects_set.insert(f);
    }

    if (subjects_set.empty() && contracts_set.empty()) {
        std::error_code ec;
        const Json default_globs = Json::array({"**/*.ts", "**/*.tsx", "**/*.js", "**/*.mjs"});
        for (const auto& f : expand_path_specs(default_globs, "dag", true)) {
            if (is_test_like_file(f)) contracts_set.insert(f);
            else subjects_set.insert(f);
        }
    }

    std::set<string> all_files;
    all_files.insert(subjects_set.begin(), subjects_set.end());
    all_files.insert(contracts_set.begin(), contracts_set.end());
    if (all_files.empty()) return g;

    const auto suite_reqs = load_suite_requirements_from_inventories();

    for (const auto& f : subjects_set) {
        GraphNode node;
        node.id = f;
        node.kind = "module";
        node.files.push_back(f);
        for (const auto& spec : extract_ts_relative_specifiers(read_file(f))) {
            const string target = resolve_ts_import(f, spec, all_files);
            if (!target.empty() && target != f) node.deps.push_back(target);
        }
        g.nodes[f] = std::move(node);
    }

    for (const auto& f : contracts_set) {
        if (!is_test_like_file(f)) continue;
        GraphNode node;
        node.id = "suite:" + f;
        node.kind = "suite";
        node.files.push_back(f);
        if (suite_reqs.contains(f)) node.requirement = suite_reqs.at(f);
        else node.requirement = sanitize_req_id(f);
        const string body = read_file(f);
        for (const auto& spec : extract_ts_relative_specifiers(body)) {
            const string target = resolve_ts_import(f, spec, all_files);
            if (!target.empty()) {
                node.deps.push_back(subjects_set.contains(target) ? target : ("suite:" + target));
            }
        }
        if (node.deps.empty()) {
            for (const auto& ref : extract_quoted_subject_refs(body, f, subjects_set)) {
                node.deps.push_back(ref);
            }
        }
        g.nodes[node.id] = std::move(node);
    }

    attach_explicit_suite_entries(g);
    finalize_graph(g);
    return g;
}

inline DependencyGraph collect_python_dag(const std::vector<string>& extra_files = {}) {
    DependencyGraph g;
    g.generator = "py-ast";
    if (executable("python3").empty()) return g;

    std::set<string> py_files;
    for (const auto& f : collect_all_task_files(false, false)) {
        if (f.ends_with(".py")) py_files.insert(f);
    }
    for (const auto& f : extra_files) {
        if (f.ends_with(".py")) py_files.insert(f);
    }
    if (py_files.empty()) {
        for (const auto& f : expand_path_specs(Json::array({"**/*.py"}), "dag", true)) {
            py_files.insert(f);
        }
    }
    if (py_files.empty()) return g;

    static constexpr const char* kPyAstScript = R"PY(
import ast, json, os, sys
files = sorted(set(sys.argv[1:]))
mod_map = {}
for f in files:
    norm = f.replace("\\", "/")
    if norm.endswith("/__init__.py"):
        mod = norm[:-12].replace("/", ".")
    elif norm.endswith(".py"):
        mod = norm[:-3].replace("/", ".")
    else:
        continue
    mod_map[mod] = norm
nodes = {}
for f in files:
    norm = f.replace("\\", "/")
    pkg_parts = norm.split("/")[:-1]
    deps = set()
    try:
        tree = ast.parse(open(norm, "r", encoding="utf-8").read(), filename=norm)
    except Exception:
        tree = None
    if tree is not None:
        for node in ast.walk(tree):
            if isinstance(node, ast.Import):
                for alias in node.names:
                    name = alias.name
                    parts = name.split(".")
                    for k in range(len(parts), 0, -1):
                        cand = ".".join(parts[:k])
                        if cand in mod_map and mod_map[cand] != norm:
                            deps.add(mod_map[cand])
                            break
            elif isinstance(node, ast.ImportFrom):
                base = []
                if node.level > 0:
                    up = node.level - 1
                    base = pkg_parts[:-up] if up > 0 else list(pkg_parts)
                    if node.module:
                        base.extend(node.module.split("."))
                elif node.module:
                    base = node.module.split(".")
                cands = []
                if base:
                    cands.append(".".join(base))
                    for alias in node.names:
                        cands.append(".".join(base + [alias.name]))
                for cand in cands:
                    if cand in mod_map and mod_map[cand] != norm:
                        deps.add(mod_map[cand])
    nodes[norm] = sorted(deps)
print(json.dumps(nodes))
)PY";

    string cmd = "python3 -c " + shell_quote(kPyAstScript);
    for (const auto& f : py_files) {
        cmd += ' ';
        cmd += shell_quote(f);
    }
    string out;
    if (run_capture(cmd, out) != 0 || trim_ws(out).empty()) return g;

    Json parsed;
    try {
        parsed = Json::parse(out);
    } catch (const std::exception&) {
        return g;
    }

    const auto suite_reqs = load_suite_requirements_from_inventories();
    auto is_py_test = [](const string& path) {
        const string name = fs::path(path).filename().string();
        return name.starts_with("test_") || name.ends_with("_test.py") ||
               path.starts_with("tests/") || path.starts_with("test/");
    };

    std::set<string> test_files;
    for (const auto& f : py_files) {
        if (is_py_test(f)) test_files.insert(f);
    }

    std::set<string> py_subjects;
    for (const auto& f : py_files) {
        if (!test_files.contains(f)) py_subjects.insert(f);
    }

    for (const auto& [file, deps] : parsed.items()) {
        if (test_files.contains(file)) {
            GraphNode snode;
            snode.id = "suite:" + file;
            snode.kind = "suite";
            snode.files.push_back(file);
            // Match pytest classname (e.g., tests.test_math) as well as file path.
            string dotted = file;
            if (dotted.ends_with(".py")) dotted.erase(dotted.size() - 3);
            std::ranges::replace(dotted, '/', '.');
            if (suite_reqs.contains(dotted)) snode.requirement = suite_reqs.at(dotted);
            else if (suite_reqs.contains(file)) snode.requirement = suite_reqs.at(file);
            else snode.requirement = sanitize_req_id(file);
            for (const auto& d : deps) {
                const string ds = d.get<string>();
                snode.deps.push_back(test_files.contains(ds) ? ("suite:" + ds) : ds);
            }
            if (snode.deps.empty()) {
                for (const auto& ref : extract_quoted_subject_refs(read_file(file), file, py_subjects)) {
                    snode.deps.push_back(ref);
                }
            }
            g.nodes[snode.id] = std::move(snode);
        } else {
            GraphNode mnode;
            mnode.id = file;
            mnode.kind = "module";
            mnode.files.push_back(file);
            for (const auto& d : deps) mnode.deps.push_back(d.get<string>());
            g.nodes[mnode.id] = std::move(mnode);
        }
    }

    attach_explicit_suite_entries(g);
    finalize_graph(g);
    return g;
}

}  // namespace dag_detail

inline string_view detect_dag_ecosystem_hint() {
    if (fs::exists("Cargo.toml")) return "cargo";
    if (fs::exists("go.mod")) return "go";
    if (fs::exists("package.json") || fs::exists("bun.lock") || fs::exists("bun.lockb")) return "bun";
    if (fs::exists("pyproject.toml") || fs::exists("pytest.ini") || fs::exists("requirements.txt")) return "pytest";

    // Inspect task backends if manifest files weren't matched.
    for (const auto& key : list_stems(layout().tasks_dir())) {
        try {
            const string b = task(key).value("backend", string{});
            if (b == "cargo-test") return "cargo";
            if (b == "go-test") return "go";
        } catch (const std::exception&) {
            continue;
        }
    }
    return {};
}

inline DependencyGraph collect_project_dag(const string& eco_hint = {},
                                           const std::vector<string>& extra_files = {}) {
    string eco = eco_hint.empty() ? string(detect_dag_ecosystem_hint()) : eco_hint;
    if (eco == "cargo") return dag_detail::collect_cargo_dag();
    if (eco == "go") return dag_detail::collect_go_dag();
    if (eco == "bun" || eco == "ts") return dag_detail::collect_ts_dag(extra_files);
    if (eco == "pytest" || eco == "python") return dag_detail::collect_python_dag(extra_files);

    // Fallback: try TS or Python if task files exist.
    auto ts = dag_detail::collect_ts_dag(extra_files);
    if (!ts.nodes.empty()) return ts;
    auto py = dag_detail::collect_python_dag(extra_files);
    if (!py.nodes.empty()) return py;
    return DependencyGraph{};
}
