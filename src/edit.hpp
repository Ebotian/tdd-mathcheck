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
    throw runtime_error("no profile declares a matrix");
}

int approve(const string& name, const std::set<string>& only) {
    identifier(name);
    const fs::path file = fs::path("config/profiles") / (name + ".json");
    if (!fs::exists(file)) throw runtime_error("unknown profile '" + name + "'" + available_profiles_suffix());
    Json p = Json::parse(read_file(file));
    std::vector<string> changed;
    for (const auto& [key, req] : p.at("requires").items()) {
        if (!only.empty() && !only.contains(key)) continue;
        const string want = contract_pin(task(key));
        if (req.value("pin", string{}) != want) {
            p["requires"][key]["pin"] = want;
            changed.emplace_back(key);
        }
    }
    if (p.contains("matrix") && only.empty()) {
        const string want = bundle_pin(p.at("matrix"));
        if (p.at("matrix").value("sha256", string{}) != want) {
            p["matrix"]["sha256"] = want;
            changed.emplace_back("matrix");
        }
    }
    if (changed.empty()) {
        std::cout << name << ": nothing to approve\n";
        return 0;
    }
    write_json(file, p);
    for (const auto& item : changed) std::cout << name << ": approved " << item << "\n";
    return 0;
}

int draft(const string& key) {
    identifier(key);
    if (!fs::exists(fs::path("config/tasks") / (key + ".json")))
        throw runtime_error("unknown task '" + key + "'" + available_tasks_suffix());
    const Json job = task(key);
    if (job.at("backend") != "cases") throw runtime_error(key + ": only the cases backend has a draftable inventory");
    const fs::path inventory = relative_file(job.at("params").at("inventory").get<string>());
    const fs::path stage = fs::path(".build/draft") / key;
    fs::remove_all(stage);
    identity(job, stage);
    write_file(stage / "task.json", job.dump(2));
    const int rc = execute(stage, fs::absolute(adapter(job)), job.at("seconds").get<unsigned>());
    if (rc != 0) throw runtime_error(key + ": harness exited " + std::to_string(rc) + ", see " + (stage / "run.log").string());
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
              << "review the diff, then: mathcheck approve <profile>\n";
    return 0;
}

int retire(const string& id) {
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
    if (!found) throw runtime_error("no such requirement: " + id);
    for (const auto& [col, decl] : matrix.at("columns").items()) {
        if (decl.contains("requirements")) {
            for (const auto& r : decl.at("requirements")) {
                if (r == id) {
                    string msg = col;
                    msg += " still binds ";
                    msg += id;
                    msg += "; unbind it first";
                    throw runtime_error(msg);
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
                                    throw runtime_error(msg);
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
                    throw runtime_error("profile " + entry.path().stem().string() + " still requires " + id +
                                        "; remove it from matrix.required first");
            }
        }
    }
    if (fs::exists(retired)) {
        std::istringstream lines(read_file(retired));
        for (string line; std::getline(lines, line);) {
            if (line.find_first_not_of(" \t\r") == string::npos) continue;
            if (Json::parse(line).at("id") == id)
                throw runtime_error("requirement already retired: " + id);
        }
    }

    std::stringstream appended;
    appended << "{\"id\":" << Json(id).dump() << ",\"title\":" << rows.at("title").dump()
             << ",\"retired_after\":" << Json(before).dump() << "}\n";
    std::ofstream out(retired, std::ios::app | std::ios::binary);
    out << appended.str();
    out.close();

    matrix["requirements"] = kept;
    write_json(catalog, matrix);
    std::cout << "retired " << id << " from " << catalog.string() << "\n"
              << "next: mathcheck approve " << prof << "\n";
    return 0;
}

int require_add(const string& id, const string& title, const std::set<string>& tasks) {
    string prof;
    Json p = first_profile_with_matrix(prof);
    const fs::path catalog = relative_file(p.at("matrix").at("file").get<string>());
    Json matrix = Json::parse(read_file(catalog));
    for (const auto& row : matrix.at("requirements"))
        if (row.at("id") == id) throw runtime_error("requirement already exists: " + id);
    matrix["requirements"].push_back({{"id", id}, {"title", title}});
    for (const auto& task_id : tasks) {
        if (!matrix.at("columns").contains(task_id)) throw runtime_error("no such task column: " + task_id);
        auto& decl = matrix["columns"][task_id];
        if (decl.contains("inventory"))
            throw runtime_error(task_id + " binds through its inventory; add the requirement to the case inventory instead");
        if (!decl.contains("requirements")) decl["requirements"] = Json::array();
        decl["requirements"].push_back(id);
    }
    write_json(catalog, matrix);
    std::cout << "added " << id << " to " << catalog.string();
    if (!tasks.empty()) {
        std::cout << ", bound to ";
        for (const auto& t : tasks) std::cout << t << " ";
    }
    std::cout << "\nnext: mathcheck approve " << prof << "\n";
    return 0;
}
