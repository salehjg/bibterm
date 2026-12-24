// Backup, restore and cleaning up. The client does the copying (client/backup.cpp), so a backup can be on
// another machine than the data.

#include <sys/stat.h>

#include <ctime>

#include "core/versions.hpp"
#include "engine/engine.hpp"

namespace bt {

// The contents that items refer to, now or at any time in their history.
static std::set<std::string> contents(Database& db, bool history) {
    std::set<std::string> out;
    auto row = db.sql.query(std::string("SELECT json FROM record WHERE kind = 'item'") +
                            (history ? " UNION ALL SELECT json FROM change WHERE kind = 'item'" : ""));
    while (row.step()) {
        const json item = json::parse(row.str(0), nullptr, false);
        if (!item.is_object()) continue;  // removed, or damaged and reported by check
        for (auto& file : item.value("files", json::array()))
            for (auto& version : file["versions"]) out.insert(version["hash"]);
    }
    return out;
}

// ---------- Backup ----------

json Engine::snapshot(const fs::path& target) {
    db_.sql.run("VACUUM INTO ?", target.string());
    json problems = json::array(), counts = json::object(), files = json::array();
    int64_t last = 0;
    {
        Database copy(target);
        for (auto changes = copy.changes(0, 1000); !changes.empty(); changes = copy.changes(last, 1000)) {
            for (auto& change : changes)
                if (change.sum != change.digest())
                    problems.push_back("change " + std::to_string(change.seq) + " is damaged");
            last = changes.back().seq;
        }
        auto row = copy.sql.query("SELECT kind, id, json, sum FROM record");
        while (row.step()) {
            counts[row.str(0)] = counts.value(row.str(0), 0) + 1;
            if (sha256(row.str(2)) != row.str(3))
                problems.push_back(row.str(0) + " " + row.str(1) + " is damaged");
        }
        const auto needed = contents(copy, false);
        for (auto& hash : contents(copy, true))
            if (files_.has(hash))
                files.push_back({{"hash", hash}, {"size", fs::file_size(files_.path(hash))}});
            else if (needed.contains(hash))
                problems.push_back("the file with the content " + hash + " is missing");
    }
    {
        Sqlite copy(target);
        copy.exec("PRAGMA journal_mode = DELETE");  // a single file is easier to keep together
    }
    return {{"format", 1},
            {"time", now()},
            {"data", identity()},
            {"last", last},
            {"counts", counts},
            {"files", files},
            {"problems", problems},
            {"hash", sha256_of_file(target)},
            {"size", fs::file_size(target)}};
}

// `probe` is a new file in the target. If it can be seen here, the target is on this machine.
json Engine::check_backup_place(const fs::path& folder, const std::string& probe) {
    std::error_code error;
    if (!fs::exists(folder / fs::path(probe).filename(), error)) return {{"same_disk", false}};
    const fs::path target = fs::canonical(folder), data = fs::canonical(data_);
    auto inside = [](const fs::path& inner, const fs::path& outer) {
        const fs::path relative = inner.lexically_relative(outer);
        return !relative.empty() && *relative.begin() != "..";
    };
    if (inside(target, data) || inside(data, target))
        throw Error("invalid", "a backup must be outside the data folder and must not contain it");
    struct stat a{}, b{};
    if (stat(target.c_str(), &a) != 0 || stat(data.c_str(), &b) != 0) fail_errno("cannot read the folder");
    return {{"same_disk", a.st_dev == b.st_dev}};
}

void Engine::backup_done(int64_t last) {
    write_file(data_ / "last-backup.json",
               text({{"time", now()}, {"seconds", std::time(nullptr)}, {"device", device}, {"last", last}}));
}

json Engine::backup_status() {
    json out{{"changes", db_.last_change()}};
    if (!fs::exists(data_ / "last-backup.json")) return out;
    const json last = json::parse(read_file(data_ / "last-backup.json"));
    out["time"] = last["time"];
    out["device"] = last["device"];
    out["days"] = (std::time(nullptr) - last["seconds"].get<int64_t>()) / 86400;
    out["changes"] = db_.last_change() - last["last"].get<int64_t>();
    return out;
}

// ---------- Restore ----------

// New data has nothing but the default records and perhaps settings.
void Engine::require_new() {
    auto used = db_.sql.query(
        "SELECT 1 FROM change WHERE kind IN ('item', 'collection', 'search') "
        "OR (kind <> 'setting' AND device <> 'bibterm') LIMIT 1");
    if (used.step())
        throw Error("conflict",
                    "this library is in use. Restore into a new data folder: bibterm-engine init --data DIR");
}

json Engine::restore(const fs::path& snapshot) {
    db_.sql.run("ATTACH ? AS backup", snapshot.string());
    {
        Transaction transaction(db_.sql);
        require_new();
        // If this stops halfway, the journal is written again from whichever database is there.
        journal_.clear();
        for (std::string table : {"record", "change"})
            db_.sql.exec("DELETE FROM main." + table + "; INSERT INTO main." + table +
                         " SELECT * FROM backup." + table);
        transaction.commit();
    }
    db_.sql.exec("DETACH backup");
    journal_.clear();  // another client may have started one in the meantime
    index_.rebuild();
    catch_up();
    json missing = json::array();
    for (auto& hash : contents(db_, false))
        if (!files_.has(hash)) missing.push_back(hash);
    return {{"items", search("", "title", 0, 0)["total"]}, {"missing", missing}};
}

// ---------- Cleaning up ----------

json Engine::prune(bool really) {
    json versions = json::array();
    std::set<std::string> used;
    write([&] {
        for (auto& item : db_.find("item")) {
            json kept = item;
            for (auto& file : kept["files"]) {
                const auto current = current_versions(file);
                if (current.size() == 1) {  // to settle a conflict, the older versions are needed
                    for (auto& version : file["versions"])
                        if (version["id"] != current[0]["id"])
                            versions.push_back({{"citekey", item["citekey"]},
                                                {"name", file["name"]},
                                                {"time", version["time"]},
                                                {"size", version["size"]}});
                    file["versions"] = json::array({current[0]});
                }
                for (auto& version : file["versions"]) used.insert(version["hash"]);
            }
            if (really && kept != item) save("item", kept);
        }
        return true;
    });
    // Only now, when no record refers to them any more. The transaction keeps others from adding records.
    Transaction transaction(db_.sql);
    if (really) used = contents(db_, false);
    const FileStore::Unused unused = files_.unused(used, really);
    if (really) {
        documents_.forget_removed();
        std::set<std::string> texts;
        for (auto& item : db_.find("item"))
            for (auto& source : text_sources(item)) texts.insert(source.key);
        passages_.forget_if([&](const std::string& key) { return !texts.contains(key); });
    }
    return {{"versions", versions}, {"contents", unused.count}, {"bytes", unused.bytes}};
}

}  // namespace bt
