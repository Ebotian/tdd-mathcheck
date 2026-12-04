// Projections of one evidence run: the document view and the query surface.

string iso_time(long long unix_seconds) {
    auto stamp = static_cast<std::time_t>(unix_seconds);
    std::tm parts{};
    gmtime_r(&stamp, &parts);
    std::array<char, 32> buffer{};
    std::strftime(buffer.data(), buffer.size(), "%Y-%m-%dT%H:%M:%SZ", &parts);
    return buffer.data();
}

Json report_view(const Json& run, const string& profile, int status) {
    const bool accepted = run.value("accepted_at_run", false);
    Json tasks = Json::array();
    Json case_groups = Json::array();
    Json problems = Json::array();
    size_t accepted_count = 0;
    for (const auto& [key, value] : run.at("tasks").items()) {
        tasks.push_back({{"id", key},
                               {"outcome", value.value("outcome", "unknown")},
                               {"source", value.value("source", "unknown")},
                               {"scope", value.value("scope", Json::object())},
                               {"reason", value.contains("reason") ? value.at("reason") : Json(nullptr)},
                               {"observed_at", value.contains("observed_unix")
                                                   ? Json(iso_time(value.at("observed_unix").get<long long>()))
                                                   : Json(nullptr)},
                               {"origin", value.contains("origin") ? value.at("origin") : Json(nullptr)}});
        if (value.value("backend", string{}) == "cases")
            case_groups.push_back({{"id", key},
                                   {"outcome", value.value("outcome", "unknown")},
                                   {"assessment", value.contains("assessment") ? value.at("assessment")
                                                                              : Json(nullptr)}});
        if (value.value("accepted_at_run", false)) ++accepted_count;
        else problems.push_back(key + " — " + value.value("outcome", "unknown"));
    }
    const Json matrix = run.contains("matrix") ? run.at("matrix") : Json(nullptr);
    if (matrix.is_object()) {
        if (matrix.contains("error")) problems.push_back(matrix.at("error"));
        if (matrix.contains("gaps"))
            for (const auto& gap : matrix.at("gaps")) problems.push_back("Required row: " + gap.get<string>());
    }
    if (accepted && status != 0) problems.push_back("Evidence changed since execution; run verification again.");
    return {{"meta", {{"profile", profile}, {"run", run.value("run", "?")}}},
            {"gate", (accepted && status == 0) ? "passed" : "blocked"},
            {"counts", {{"total", tasks.size()}, {"accepted", accepted_count}}},
            {"case_groups", case_groups},
            {"matrix", matrix},
            {"tasks", tasks},
            {"problems", problems}};
}

int publish_report(const string& profile, int status) {
    const fs::path runs = ".build/evidence";
    fs::path pointer = runs / ("latest-" + profile);
    Json view;
    if (fs::exists(pointer)) {
        const fs::path dir = runs / read_file(pointer).substr(0, read_file(pointer).find('\n'));
        const fs::path file = dir / "report.json";
        if (fs::exists(file)) view = report_view(Json::parse(read_file(file)), profile, status);
    }
    if (view.is_null())
        view = {{"meta", {{"profile", profile}, {"run", "incomplete"}}},
                {"gate", "blocked"},
                {"counts", {{"accepted", 0}, {"total", 0}}},
                {"problems", {"No completed run. See terminal diagnostics."}},
                {"matrix", nullptr},
                {"case_groups", Json::array()},
                {"tasks", Json::array()}};
    const fs::path out = ".build/merged.json";
    const fs::path tmp = ".build/merged.json.tmp";
    fs::create_directories(".build");
    write_file(tmp, view.dump(2) + "\n");
    fs::rename(tmp, out);
    return 0;
}

int trace(const string& profile, const string& id) {
    const fs::path runs = ".build/evidence";
    const fs::path pointer = runs / ("latest-" + profile);
    if (!fs::exists(pointer)) {
        std::cerr << "No " << profile << " run. Run make verify PROFILE=" << profile << ".\n";
        return 2;
    }
    const fs::path dir = runs / read_file(pointer).substr(0, read_file(pointer).find('\n'));
    const Json run = Json::parse(read_file(dir / "report.json"));
    if (!run.contains("matrix")) throw runtime_error("No matrix configured");
    const Json& matrix = run.at("matrix");
    if (matrix.contains("error")) throw runtime_error(matrix.at("error").get<string>());

    auto origin = [&](const string& key) -> Json {
        const auto& value = run.at("tasks").at(key);
        return value.contains("origin") ? value.at("origin") : Json(nullptr);
    };

    Json out;
    if (id.empty()) {
        Json rows = Json::object();
        for (const auto& [key, row] : matrix.at("rows").items()) rows[key] = row.at("state");
        out = {{"profile", profile},
               {"run", run.value("run", "?")},
               {"accepted_at_run", run.value("accepted_at_run", false)},
               {"required_gaps", matrix.value("gaps", Json::array())},
               {"rows", rows}};
    } else if (matrix.at("rows").contains(id)) {
        const Json row = matrix.at("rows").at(id);
        Json edges = Json::array();
        for (const auto& edge : row.at("edges")) {
            Json enriched = edge;
            enriched["evidence"] = origin(edge.at("task").get<string>());
            edges.push_back(enriched);
        }
        out = {{"edges", edges},
               {"required", row.value("required", false)},
               {"state", row.at("state")},
               {"title", row.at("title")}};
    } else if (matrix.at("columns").contains(id)) {
        out = matrix.at("columns").at(id);
        out["origin"] = origin(id);
        const auto& value = run.at("tasks").at(id);
        out["observed_unix"] = value.contains("observed_unix") ? value.at("observed_unix") : Json(nullptr);
        out["assessment"] = value.contains("assessment") ? value.at("assessment") : Json(nullptr);
    } else {
        throw runtime_error("Unknown requirement or task: " + id);
    }
    std::cout << out.dump(2) << '\n';
    return 0;
}
