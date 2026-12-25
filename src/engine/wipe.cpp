// Deleting everything. Whenever this stops, the library is either as it was or empty, and what is left on the
// disk of an emptied one is removed when it is opened the next time.

#include "engine/engine.hpp"

namespace bt {

// It has the identity that the data gets by this. So it shows whether the database was emptied or not.
static const std::string kNote = "wiping.json";

// What somebody should know before, and the words that confirm it. A damaged record counts, too.
static json what_is_there(Database& db) {
    auto row = db.sql.query(
        "SELECT count(*), sum(iif(json_valid(json), ifnull(json_extract(json, '$.trashed'), 0), 0)), "
        "sum(iif(json_valid(json), json_array_length(json, '$.files'), 0)), "
        "(SELECT count(*) FROM record WHERE kind = 'collection') FROM record WHERE kind = 'item'");
    row.step();
    const int64_t items = row.num(0);
    return {{"items", items},
            {"trashed", row.num(1)},
            {"files", row.num(2)},
            {"collections", row.num(3)},
            {"confirm", "delete " + std::to_string(items) + (items == 1 ? " item" : " items")}};
}

json Engine::wipe(const std::string& confirm) {
    if (confirm.empty()) return what_is_there(db_);
    remove_unfinished();
    const FileLock no_move(data_ / kMoveLock, FileLock::exclusive_soon);
    const FileLock nobody_opens(data_ / kOpening);  // before everything is gone
    const std::string id = new_id();
    json wiped;
    {
        Transaction transaction(db_.sql);
        require_place();
        wiped = what_is_there(db_);
        if (wiped["confirm"] != confirm)
            throw Error("invalid", "nothing was deleted. The words for deleting everything here are: " +
                                       wiped["confirm"].get<std::string>());
        write_file(data_ / kNote, json{{"identity", id}}.dump() + "\n");
        // The numbers of the changes go on, so that nobody takes the new ones for old ones.
        const int64_t last = db_.last_change();
        db_.sql.exec("DELETE FROM record");
        add_defaults();
        set_identity(id);
        db_.sql.run("DELETE FROM change WHERE seq <= ?", last);
        transaction.commit();
    }
    opened_as_ = id;
    try {
        remove_remains();
    } catch (const std::exception& e) {
        throw Error("failed",
                    "the library is empty now, but not everything could be removed from the disk: " +
                        std::string(e.what()) + ". This is tried again when bibterm starts");
    }
    return wiped;
}

// If this could not be done at once, there may be new items already. They keep everything.
void Engine::remove_remains() {
    {
        Transaction nobody_adds(db_.sql);
        files_.unused(contents(db_, true), true, std::chrono::hours(0));
    }
    // Only now: whoever is still reading a document removes its text if the content is gone.
    documents_.forget_removed();
    passages_.clear();
    index_.rebuild();
    journal_.clear();
    std::vector<fs::path> rest;
    auto add = [&](const fs::path& folder, const std::string& start) {
        for (auto& entry : fs::directory_iterator(folder))
            if (entry.path().filename().string().starts_with(start)) rest.push_back(entry.path());
    };
    for (auto start : {"bibterm.db.damaged-", "rebuild-", "damaged-", "last-backup.json"}) add(data_, start);
    add(data_ / "journal", "damaged-");
    add(data_ / "cache", "snapshot-");
    for (auto& path : rest) fs::remove_all(path);

    // Deleted records are still in the file until it is written again.
    db_.sql.exec("VACUUM");
    auto row = db_.sql.query("PRAGMA wal_checkpoint(TRUNCATE)");
    if (row.step() && row.num(0) != 0) throw Error("failed", "another program is still reading the database");
    catch_up();
    fs::remove(data_ / kNote);
}

void Engine::finish_wipe() {
    if (!fs::exists(data_ / kNote)) return;
    try {
        if (json::parse(read_file(data_ / kNote)).at("identity") == identity())
            remove_remains();
        else
            fs::remove(data_ / kNote);  // it stopped before anything was deleted
    } catch (const std::exception& e) {
        std::fprintf(stderr, "bibterm-engine: warning: %s\n", e.what());
    }
}

}  // namespace bt
