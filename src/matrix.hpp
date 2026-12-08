// Materialize both directions from one set of approved edges. Absent cells have
// no relation. Each populated cell retains the observed method and its bounds.
Json load_doc(const fs::path& path) { return Json::parse(read_file(path)); }

std::set<string> distinct_names(const Json& values) {
    if (!values.is_array()) throw UsageError("MC202", "expected an array of IDs");
    std::set<string> names;
    for (const auto& v : values) {
        string id = v.get<string>();
        identifier(id);
        if (!names.insert(id).second) throw UsageError("MC202", "duplicate ID: " + id);
    }
    return names;
}

// The pin covers the catalog and the retirement registry together: appending a
// tombstone is a policy-visible change, removing one is not a change at all.
string bundle_pin(const Json& rule) {
    const fs::path file = relative_file(rule.at("file").get<string>());
    if (!fs::exists(file)) throw UsageError("MC201", "missing requirement catalog: " + file.string());
    string bytes = read_file(file);
    if (rule.contains("retired")) {
        const auto ret = relative_file(rule.at("retired").get<string>());
        if (fs::exists(ret)) bytes += read_file(ret);
    }
    return sha256(bytes);
}

string catalog_bytes(const Json& rule) {
    const fs::path file = relative_file(rule.at("file").get<string>());
    if (!fs::exists(file)) throw UsageError("MC201", "missing requirement catalog: " + file.string());
    string catalog = read_file(file);
    if (bundle_pin(rule) != rule.at("sha256").get<string>())
        throw UsageError("MC302", "requirement catalog pin mismatch");
    return catalog;
}

Json trace_matrix(const Json& policy, const Json& observations) {
    const auto& rule = policy.at("matrix");
    Json catalog = Json::parse(catalog_bytes(rule));
    if (catalog.at("schema") != 1 || !catalog.at("requirements").is_array() ||
        !catalog.at("columns").is_object()) throw UsageError("MC202", "invalid requirement catalog");
    auto mandatory = distinct_names(rule.at("required"));
    Json rows = Json::object(), columns = Json::object(), gaps = Json::array();
    for (const auto& entry : catalog.at("requirements")) {
        string id = entry.at("id").get<string>(), title = entry.at("title").get<string>();
        identifier(id);
        if (rows.contains(id) || title.empty()) throw UsageError("MC202", "duplicate or invalid row: " + id);
        rows[id] = {{"title", title},{"required",mandatory.contains(id)},{"edges",Json::array()}};
    }
    for (const auto& id : mandatory)
        if (!rows.contains(id)) throw UsageError("MC208", "unknown required row: " + id);
    for (const auto& [id,req] : policy.at("requires").items())
        if (!catalog.at("columns").contains(id)) throw UsageError("MC208", "unmapped task: " + id);

    for (const auto& [col,decl] : catalog.at("columns").items()) {
        const Json job = task(col);
        const bool active = policy.at("requires").contains(col);
        const Json observed = active ? observations.at(col) : Json::object();
        const string outcome = observed.value("outcome", string("outside-profile"));
        const bool accepted_here = observed.value("accepted_at_run", false);
        Json edges = Json::array();
        auto link = [&](const string& row, const string& case_id, const string& state) {
            if (!rows.contains(row)) {
                string msg = col;
                msg += ": unknown requirement ";
                msg += row;
                throw UsageError("MC207", msg);
            }
            Json edge = {{"requirement",row},{"task",col},{"state",state}};
            if (!case_id.empty()) edge["case"] = case_id;
            edges.push_back(edge);
            rows.at(row).at("edges").push_back(std::move(edge));
        };
        if (job.at("backend") == "cases") {
            string file = decl.at("inventory").get<string>();
            if (decl.contains("requirements") || job.at("params").at("inventory") != file ||
                std::find(job.at("contracts").begin(),job.at("contracts").end(),file)==job.at("contracts").end())
                throw UsageError("MC208", col + ": inventory must be an approved contract");
            const fs::path inv_path = relative_file(file);
            if (!fs::exists(inv_path)) throw UsageError("MC207", cat_str(col, ": missing inventory ", file));
            Json inventory = load_doc(inv_path);
            if (inventory.at("scope") != job.at("params").at("scope") || !inventory.at("cases").is_array())
                throw UsageError("MC207", col + ": invalid case inventory");
            std::set<string> seen;
            std::map<string,string> verdicts;
            if (observed.contains("assessment"))
                for (const auto& c : observed.at("assessment").at("cases"))
                    verdicts.emplace(c.at("id").get<string>(),c.at("status").get<string>());
            for (const auto& item : inventory.at("cases")) {
                const string id = item.at("id").get<string>();
                auto bindings = distinct_names(item.at("requirements"));
                if (id.empty() || !seen.insert(id).second || bindings.empty()) {
                    string msg = col;
                    msg += ": duplicate, empty or unbound case ";
                    msg += id;
                    throw UsageError("MC207", msg);
                }
                string state = outcome;
                if (verdicts.contains(id)) {
                    const auto& v = verdicts.at(id);
                    // A known failed case is a counterexample even in a partial batch.
                    const bool assessed = outcome=="tested" || outcome=="counterexample" ||
                        outcome=="skipped" || outcome=="partial" || outcome=="inventory-mismatch";
                    if (assessed && v=="failed") state="counterexample";
                    else if (assessed && v!="passed") state=v;
                    else if (assessed && (accepted_here || outcome=="skipped" || outcome=="counterexample"))
                        state = (observed.at("assessment").value("coverage","")=="complete") ? "supported" : "partial";
                }
                for (const auto& r : bindings) link(r, id, state);
            }
        } else {
            auto bindings = distinct_names(decl.at("requirements"));
            if (bindings.empty() || decl.contains("inventory")) throw UsageError("MC208", col + ": invalid or absent bindings");
            string state = accepted_here ? "supported" : outcome;
            if (!accepted_here && outcome=="counterexample") state="task-counterexample";
            if (!accepted_here && outcome=="supported") state="unaccepted";
            for (const auto& r : bindings) link(r, "", state);
        }
        columns[col]={{"active",active},{"outcome",outcome},{"scope",job.at("scope")},
                      {"method",job.at("backend")},{"edges",std::move(edges)}};
    }
    for (const auto& [id,row] : rows.items()) {
        const auto& edges = row.at("edges");
        auto count = [&](const string& state) {
            return std::ranges::count_if(edges,[&](const Json& e){ return e.at("state")==state; });
        };
        const auto total = static_cast<std::ptrdiff_t>(edges.size());
        string state;
        if (edges.empty()) state="uncovered";
        else if (count("outside-profile")==total) state="outside-profile";
        else if (count("counterexample")) state="counterexample";
        else if (count("supported")==total) state="supported";
        else if (count("outside-profile")+count("supported")==total) state="partial-profile";
        else state="open";
        row["state"]=state;
        if (row.at("required")==true && state!="supported") gaps.push_back(id);
    }
    return {{"rows",rows},{"columns",columns},{"gaps",gaps},{"accepted",gaps.empty()}};
}

// Tie reuse to the meanings of the rows reached by this column. A change to an
// unrelated requirement can update the policy without invalidating every run.
string binding_key(const Json& policy, const string& id) {
    if (!policy.contains("matrix")) return {};
    const auto& rule = policy.at("matrix");
    const Json catalog = Json::parse(catalog_bytes(rule));
    const auto& col = catalog.at("columns").at(id);
    std::set<string> linked;
    if (col.contains("inventory")) {
        auto inv = load_doc(relative_file(col.at("inventory").get<string>()));
        for (const auto& item : inv.at("cases")) {
            auto ids = distinct_names(item.at("requirements"));
            linked.insert(ids.begin(),ids.end());
        }
    } else {
        linked = distinct_names(col.at("requirements"));
    }
    Json semantics = {{"column",col},{"rows",Json::object()}};
    for (const auto& row : catalog.at("requirements")) {
        string key = row.at("id").get<string>();
        if (linked.contains(key)) semantics["rows"][key] = row;
    }
    return sha256(semantics.dump());
}
