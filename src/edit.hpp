// Editing helpers. Every JSON in config/ can be written by a command instead of
// by hand; the human supplies the judgment as arguments and reviews the diff.

void write_json(const fs::path& path, const Json& value) {
    const fs::path tmp = path.string() + ".tmp";
    write_file(tmp, value.dump(2) + "\n");
    fs::rename(tmp, path);
}

Json first_profile_with_matrix(string& name) {
    for (const auto& entry : fs::directory_iterator("config/profiles")) {
        if (entry.path().extension() != ".json") continue;
        Json p = Json::parse(read_file(entry.path()));
        if (p.contains("matrix")) {
            name = entry.path().stem().string();
            return p;
        }
    }
    throw UsageError("MC201", "no profile declares a matrix");
}

int approve(const string& name, const std::set<string>& only, const string& reason) {
    identifier(name);
    if (reason.find_first_not_of(" \t\r\n") == string::npos)
        throw UsageError("MC105", "approve requires a non-empty --reason <msg>");
    const fs::path file = fs::path("config/profiles") / (name + ".json");
    if (!fs::exists(file)) throw UsageError("MC101", "unknown profile '" + name + "'" + available_profiles_suffix());
    Json p = Json::parse(read_file(file));
    if (!p.contains("requires") || !p.at("requires").is_object())
        throw UsageError("MC208", "policy requires must be an object");
    for (const auto& key : only) {
        if (!p.at("requires").contains(key))
            throw UsageError("MC101", cat_str("task '", key, "' is not required by profile '", name, "'"));
    }

    Json task_changes = Json::object();
    std::vector<string> changed;
    for (const auto& [key, req] : p.at("requires").items()) {
        if (!only.empty() && !only.contains(key)) continue;
        const Json job = task(key);
        const string want = contract_pin(job);
        const string old_pin = req.value("pin", string{});
        if (old_pin != want) {
            task_changes[key] = {{"old_pin", old_pin},
                                 {"new_pin", want},
                                 {"files", contract_file_hashes(job)}};
            p["requires"][key]["pin"] = want;
            changed.emplace_back(key);
        }
    }
    bool matrix_changed = false;
    string old_matrix_sha, new_matrix_sha;
    if (p.contains("matrix") && only.empty()) {
        new_matrix_sha = bundle_pin(p.at("matrix"));
        old_matrix_sha = p.at("matrix").value("sha256", string{});
        if (old_matrix_sha != new_matrix_sha) {
            p["matrix"]["sha256"] = new_matrix_sha;
            changed.emplace_back("matrix");
            matrix_changed = true;
        }
    }
    if (changed.empty()) {
        std::cout << name << ": nothing to approve\n";
        return 0;
    }

    const char* env_ni = std::getenv("TDDMATHCHECK_APPROVE_NONINTERACTIVE");
    const bool noninteractive = (env_ni != nullptr && string(env_ni) == "1");
    if (!noninteractive) {
        if (isatty(STDIN_FILENO) == 0)
            throw UsageError("MC105", "approve requires an interactive terminal (TTY)");
        std::cerr << "profile: " << name << '\n'
                  << "reason:  " << reason << '\n';
        for (const auto& [key, info] : task_changes.items()) {
            const string old_p = info.at("old_pin").get<string>();
            const string new_p = info.at("new_pin").get<string>();
            std::cerr << "  task   " << key << "  "
                      << (old_p.size() > 12 ? old_p.substr(0, 12) : old_p) << " -> "
                      << (new_p.size() > 12 ? new_p.substr(0, 12) : new_p) << '\n';
        }
        if (matrix_changed) {
            std::cerr << "  matrix "
                      << (old_matrix_sha.size() > 12 ? old_matrix_sha.substr(0, 12) : old_matrix_sha) << " -> "
                      << (new_matrix_sha.size() > 12 ? new_matrix_sha.substr(0, 12) : new_matrix_sha) << '\n';
        }
        std::cerr << "Approve these policy changes? [y/N]: " << std::flush;
        string answer;
        if (!std::getline(std::cin, answer))
            throw UsageError("MC105", "approval aborted");
        for (char& ch : answer) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (answer != "y" && answer != "yes")
            throw UsageError("MC105", "approval aborted");
    }

    write_json(file, p);
    Json audit = {{"schema", 1},
                  {"approved_at", iso_time(std::time(nullptr))},
                  {"profile", name},
                  {"reason", reason},
                  {"mode", noninteractive ? "noninteractive" : "interactive"},
                  {"tasks", task_changes}};
    if (matrix_changed) {
        audit["matrix"] = {{"old_sha256", old_matrix_sha}, {"new_sha256", new_matrix_sha}};
    }
    fs::create_directories("config");
    try {
        std::ofstream out;
        out.exceptions(std::ios::badbit | std::ios::failbit);
        out.open("config/approvals.jsonl", std::ios::app | std::ios::binary);
        out << audit.dump() << '\n';
        out.close();
    } catch (const std::exception& e) {
        throw InternalError("MC501", string("cannot append config/approvals.jsonl: ") + e.what());
    }

    for (const auto& item : changed) std::cout << name << ": approved " << item << "\n";
    std::cout << "recorded approval in config/approvals.jsonl\n";
    return 0;
}

int draft(const string& key) {
    identifier(key);
    if (!fs::exists(fs::path("config/tasks") / (key + ".json")))
        throw UsageError("MC206", "unknown task '" + key + "'" + available_tasks_suffix());
    const Json job = task(key);
    if (job.at("backend") != "cases") throw UsageError("MC101", key + ": only the cases backend has a draftable inventory");
    const fs::path inventory = relative_file(job.at("params").at("inventory").get<string>());
    const fs::path stage = fs::path(".build/draft") / key;
    fs::remove_all(stage);
    identity(job, stage);
    write_file(stage / "task.json", job.dump(2));
    const int rc = execute(stage, fs::absolute(adapter(job)), job.at("seconds").get<unsigned>());
    if (rc != 0) throw UsageError("MC403", key + ": harness exited " + std::to_string(rc) + ", see " + (stage / "run.log").string());
    const Json produced = Json::parse(read_file(stage / "cases.json"));
    std::set<string> already;
    if (fs::exists(inventory)) {
        for (const auto& item : Json::parse(read_file(inventory)).at("cases"))
            already.insert(item.at("id").get<string>());
    }
    Json cases = Json::array();
    size_t added = 0, kept = 0;
    for (const auto& item : produced.at("cases")) {
        Json entry = {{"id", item.at("id")}};
        if (item.contains("spec_ids")) entry["requirements"] = item.at("spec_ids");
        else entry["requirements"] = Json::array({item.at("spec_id")});
        cases.push_back(entry);
        if (already.contains(item.at("id").get<string>())) ++kept;
        else ++added;
    }
    write_json(inventory, {{"scope", produced.value("scope", "")}, {"cases", cases}});
    std::cout << key << ": drafted " << cases.size() << " cases into " << inventory.string()
              << " (" << added << " new, " << kept << " already approved)\n"
              << "review the diff; policy pin updates require explicit human review\n";
    return 0;
}

int retire(const string& id) {
    identifier(id);
    string prof;
    Json p = first_profile_with_matrix(prof);
    const Json& rule = p.at("matrix");
    const fs::path catalog = relative_file(rule.at("file").get<string>());
    const fs::path retired = relative_file(rule.at("retired").get<string>());
    const string before = bundle_pin(rule);

    Json matrix = Json::parse(read_file(catalog));
    Json rows = Json::array(), kept = Json::array();
    bool found = false;
    for (const auto& row : matrix.at("requirements")) {
        if (row.at("id") == id) {
            rows = row;
            found = true;
        } else {
            kept.push_back(row);
        }
    }
    if (!found) throw UsageError("MC202", "no such requirement: " + id);
    for (const auto& [col, decl] : matrix.at("columns").items()) {
        if (decl.contains("requirements")) {
            for (const auto& r : decl.at("requirements")) {
                if (r == id) {
                    string msg = col;
                    msg += " still binds ";
                    msg += id;
                    msg += "; unbind it first";
                    throw UsageError("MC208", msg);
                }
            }
        }
        if (decl.contains("inventory")) {
            const fs::path inv_path = relative_file(decl.at("inventory").get<string>());
            if (fs::exists(inv_path)) {
                const Json inv = load_doc(inv_path);
                if (inv.contains("cases") && inv.at("cases").is_array()) {
                    for (const auto& item : inv.at("cases")) {
                        if (item.contains("requirements") && item.at("requirements").is_array()) {
                            for (const auto& r : item.at("requirements")) {
                                if (r == id) {
                                    string msg = col;
                                    msg += " inventory still binds ";
                                    msg += id;
                                    msg += "; unbind it first";
                                    throw UsageError("MC207", msg);
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    for (const auto& entry : fs::directory_iterator("config/profiles")) {
        if (entry.path().extension() != ".json") continue;
        const Json prof_doc = Json::parse(read_file(entry.path()));
        if (prof_doc.contains("matrix") && prof_doc.at("matrix").contains("required")) {
            for (const auto& r : prof_doc.at("matrix").at("required")) {
                if (r == id)
                    throw UsageError("MC208", "profile " + entry.path().stem().string() + " still requires " + id +
                                                "; remove it from matrix.required first");
            }
        }
    }
    if (fs::exists(retired)) {
        std::istringstream lines(read_file(retired));
        for (string line; std::getline(lines, line);) {
            if (line.find_first_not_of(" \t\r") == string::npos) continue;
            if (Json::parse(line).at("id") == id)
                throw UsageError("MC203", "requirement already retired: " + id);
        }
    }

    std::stringstream appended;
    appended << "{\"id\":" << Json(id).dump() << ",\"title\":" << rows.at("title").dump()
             << ",\"retired_after\":" << Json(before).dump() << "}\n";
    try {
        std::ofstream out;
        out.exceptions(std::ios::badbit | std::ios::failbit);
        out.open(retired, std::ios::app | std::ios::binary);
        out << appended.str();
        out.close();
    } catch (const std::exception& e) {
        throw InternalError("MC501", string("cannot append ") + retired.string() + ": " + e.what());
    }

    matrix["requirements"] = kept;
    write_json(catalog, matrix);
    std::cout << "retired " << id << " from " << catalog.string() << "\n"
              << "policy catalog pin for '" << prof << "' is now stale and requires explicit human review\n";
    return 0;
}

int enroll_requirement(const string& id, const string& title, const std::set<string>& tasks) {
    identifier(id);
    if (title.find_first_not_of(" \t\r\n") == string::npos)
        throw UsageError("MC202", "requirement title must not be empty");
    string prof;
    Json p = first_profile_with_matrix(prof);
    const fs::path catalog = relative_file(p.at("matrix").at("file").get<string>());
    Json matrix = Json::parse(read_file(catalog));
    for (const auto& row : matrix.at("requirements"))
        if (row.at("id") == id) throw UsageError("MC202", "requirement already exists: " + id);
    matrix["requirements"].push_back({{"id", id}, {"title", title}});
    for (const auto& task_id : tasks) {
        if (!matrix.at("columns").contains(task_id)) throw UsageError("MC208", "no such task column: " + task_id);
        auto& decl = matrix["columns"][task_id];
        if (decl.contains("inventory"))
            throw UsageError("MC208", task_id + " binds through its inventory; add the requirement to the case inventory instead");
        if (!decl.contains("requirements")) decl["requirements"] = Json::array();
        decl["requirements"].push_back(id);
    }
    write_json(catalog, matrix);
    std::cout << "enrolled " << id << " into " << catalog.string();
    if (!tasks.empty()) {
        std::cout << ", bound to ";
        for (const auto& t : tasks) std::cout << t << " ";
    }
    std::cout << "\npolicy catalog pin for '" << prof << "' is now stale and requires explicit human review\n";
    return 0;
}
