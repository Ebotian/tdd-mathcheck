// Embedded negative fixtures. Runs anywhere, reads no project files.

void put(const string& path, const string& data) {
    const auto parent = fs::path(path).parent_path();
    if (!parent.empty()) fs::create_directories(parent);
    write_file(path, data);
}

Json base_task() {
    return Json::parse(R"({"schema":1,"id":"ob","backend":"cases",
      "statement":"a case passes",
      "scope":{"module":"m","coverage":"complete","case_source":"sub.sh"},
      "assumptions":["fixture"],"contracts":["inv.json","config/adapters/cases.jq"],
      "subjects":["sub.sh"],
      "params":{"entry":"sub.sh","scope":"m","inventory":"inv.json"},
      "tools":["bash","jq"],"env":["PATH"],"seconds":5})");
}

void repin();

string build_base() {
    put("config/adapters/cases.sh", "#!/bin/sh\nexit 0\n");
    put("config/adapters/cases.jq", ".\n");
    put("sub.sh", "#!/bin/sh\nexit 0\n");
    put("inv.json", R"({"scope":"m","cases":[{"id":"c1","requirements":["R-1"]}]})");
    put("config/matrix.json",
        R"({"schema":1,"requirements":[{"id":"R-1","title":"one"}],"columns":{"ob":{"inventory":"inv.json"}}})");
    put("config/retired.jsonl", "");
    Json job = base_task();
    put("config/tasks/ob.json", job.dump(2));
    repin();
    return job.dump(2);
}

void repin() {
    Json job = Json::parse(read_file("config/tasks/ob.json"));
    const string pin = contract_pin(job);
    const string catalog = read_file("config/matrix.json");
    const string retired = fs::exists("config/retired.jsonl") ? read_file("config/retired.jsonl") : string{};
    Json policy = {{"schema", 1},
                   {"requires", {{"ob", {{"kind", "tested"}, {"pin", pin}}}}},
                   {"matrix", {{"file", "config/matrix.json"},
                               {"retired", "config/retired.jsonl"},
                               {"sha256", sha256(catalog + retired)},
                               {"required", {"R-1"}}}}};
    put("config/profiles/p.json", policy.dump(2));
}

string messages(const std::vector<Problem>& problems) {
    string out;
    for (const auto& problem : problems) {
        out += problem.where + ": [" + problem.code + "] " + problem.what + "\n";
        for (const auto& note : problem.notes) out += "  note: " + note + "\n";
        if (!problem.fix.empty()) out += "  fix: " + problem.fix + "\n";
        if (!problem.repro.empty()) out += "  repro: " + problem.repro + "\n";
    }
    return out;
}

int selftest() {
    const fs::path origin = fs::current_path();
    int failed = 0;

    auto run_mod = [&](const string& name, const string& mod, const std::function<void()>& mutate,
                       bool repin_after, const string& needle, const string& forbid = "") {
        const string pattern = (fs::temp_directory_path() / "tddmathcheck-selftest-XXXXXX").string();
        std::vector<char> buffer(pattern.begin(), pattern.end());
        buffer.push_back('\0');
        if (!mkdtemp(buffer.data())) throw InternalError("MC501", "cannot create fixture directory");
        const fs::path dir(buffer.data());
        bool ok = false;
        string seen;
        try {
            fs::current_path(dir);
            build_base();
            if (mutate) mutate();
            if (repin_after) repin();
            seen = messages(run_checks(mod).problems);
            ok = needle.empty() ? seen.empty() : seen.contains(needle);
            if (ok && !forbid.empty() && seen.contains(forbid)) ok = false;
        } catch (const std::exception& e) {
            seen = string("exception: ") + e.what();
            ok = false;
        }
        fs::current_path(origin);
        fs::remove_all(dir);
        std::cout << (ok ? "  ok    " : "  FAIL  ") << name;
        if (!ok) {
            std::cout << "   expected " << (needle.empty() ? "no problem" : "\"" + needle + "\"");
            if (!forbid.empty()) std::cout << " without \"" << forbid << "\"";
            if (!seen.empty()) std::cout << "\n        got: " << seen;
            ++failed;
        }
        std::cout << "\n";
    };
    auto run = [&](const string& name, const std::function<void()>& mutate, bool repin_after,
                   const string& needle, const string& forbid = "") {
        run_mod(name, "", mutate, repin_after, needle, forbid);
    };

    std::cout << "tddmathcheck " TDDMATHCHECK_VERSION << "  selftest\n";
    std::cout << "coherence checks against embedded fixtures\n";

    run("valid fixture passes", {}, true, "");
    run("duplicate row", [] {
        put("config/matrix.json",
            R"({"schema":1,"requirements":[{"id":"R-1","title":"one"},{"id":"R-1","title":"two"}],"columns":{"ob":{"inventory":"inv.json"}}})");
    }, true, "duplicate row");
    run("row without an task", [] {
        put("config/matrix.json",
            R"({"schema":1,"requirements":[{"id":"R-1","title":"one"}],"columns":{"ghost":{"requirements":["R-1"]}}})");
    }, true, "matrix column has no task");
    run("required row is absent", [] {
        put("config/matrix.json",
            R"({"schema":1,"requirements":[{"id":"R-1","title":"one"}],"columns":{"ob":{"inventory":"inv.json"}}})");
        Json policy = Json::parse(read_file("config/profiles/p.json"));
        policy["matrix"]["required"] = {"R-9"};
        put("config/profiles/p.json", policy.dump(2));
    }, false, "required row is not in the catalog");
    run("inventory is not a contract", [] {
        Json job = base_task();
        job["contracts"] = {"config/adapters/cases.jq"};
        put("config/tasks/ob.json", job.dump(2));
    }, true, "inventory must be an approved contract");
    run("declared input missing", [] {
        fs::remove("inv.json");
    }, false, "missing input inv.json");
    run("stale catalog pin", [] {
        put("config/matrix.json",
            R"({"schema":1,"requirements":[{"id":"R-1","title":"one"}],"columns":{"ob":{"inventory":"inv.json"}},"extra":1})");
    }, false, "requirement catalog pin mismatch", "approve");
    run("adapter missing", [] {
        fs::remove("config/adapters/cases.sh");
    }, false, "no adapter");
    run("task identity mismatch", [] {
        Json job = base_task();
        job["id"] = "other";
        put("config/tasks/ob.json", job.dump(2));
    }, false, "bad task identity");
    run("both live and retired", [] {
        put("config/retired.jsonl",
            R"({"id":"R-1","title":"one","retired_after":")" + string(64, '0') + "\"}\n");
    }, true, "both live and retired");
    run("duplicate tombstone", [] {
        const string line = R"({"id":"R-OLD","title":"old","retired_after":")" + string(64, '0') + "\"}\n";
        put("config/retired.jsonl", line + line);
    }, true, "duplicate tombstone");
    run("inventory scope mismatch", [] {
        put("inv.json", R"({"scope":"wrong","cases":[{"id":"c1","requirements":["R-1"]}]})");
    }, true, "inventory scope mismatch");
    run("inventory binds retired requirement", [] {
        put("config/retired.jsonl",
            R"({"id":"R-OLD","title":"old","retired_after":")" + string(64, '0') + "\"}\n");
        put("inv.json", R"({"scope":"m","cases":[{"id":"c1","requirements":["R-OLD"]}]})");
    }, true, "binds retired requirement");
    run("inventory binds unknown requirement", [] {
        put("inv.json", R"({"scope":"m","cases":[{"id":"c1","requirements":["R-404"]}]})");
    }, true, "binds unknown requirement");
    run("unmapped task in profile", [] {
        Json job = base_task();
        job["id"] = "extra";
        put("config/tasks/extra.json", job.dump(2));
        Json policy = Json::parse(read_file("config/profiles/p.json"));
        policy["requires"]["extra"] = {{"kind", "tested"}, {"pin", contract_pin(job)}};
        put("config/profiles/p.json", policy.dump(2));
    }, false, "unmapped task: extra");
    run_mod("module isolation: registry ignores stale pin", "registry", [] {
        put("sub.sh", "#!/bin/sh\necho changed\n");
    }, false, "");
    run_mod("module isolation: version catches mismatch", "version", [] {
        put("tddmathcheck.json", R"({"schema":1,"tool":"tddmathcheck","version":"0.0.0"})");
    }, false, "template was generated for tddmathcheck 0.0.0");
    run("contract pin mismatch omits approve hint", [] {
        put("inv.json", R"({"scope":"m","cases":[{"id":"c1","requirements":["R-1"]},{"id":"c2","requirements":["R-1"]}]})");
    }, false, "MC301", "approve");
    run("contract pin mismatch repro uses check policies", [] {
        put("inv.json", R"({"scope":"m","cases":[{"id":"c1","requirements":["R-1"]},{"id":"c2","requirements":["R-1"]}]})");
    }, false, "repro: tddmathcheck check policies", "approve");
    run("stale catalog pin repro uses check policies", [] {
        put("config/matrix.json",
            R"({"schema":1,"requirements":[{"id":"R-1","title":"one"}],"columns":{"ob":{"inventory":"inv.json"}},"extra":1})");
    }, false, "repro: tddmathcheck check policies", "approve");
    run("cases task requires cases.jq contract", [] {
        Json job = base_task();
        job["contracts"] = {"inv.json"};
        put("config/tasks/ob.json", job.dump(2));
    }, true, "cases task must declare config/adapters/cases.jq in contracts");
    run("contract and subject overlap rejected", [] {
        Json job = base_task();
        job["contracts"].push_back("sub.sh");
        put("config/tasks/ob.json", job.dump(2));
    }, true, "declared in both contracts and subjects");
    run("invalid approval audit log entry rejected", [] {
        put("config/approvals.jsonl", "{\"schema\":1,\"profile\":\"p\",\"reason\":\"\"}\n");
    }, false, "MC205");

    std::cout << (failed == 0 ? "selftest: ok\n" : "selftest: FAILED\n");
    return failed == 0 ? 0 : 1;
}
