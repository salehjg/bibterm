// Finding and repairing damage. The history exists twice (database and journal) and every record is also the
// last entry of its history, so one damaged copy can be replaced from another.

#include <algorithm>
#include <map>

#include "engine/engine.hpp"

namespace bt {

json Engine::check(bool repair) {
    json problems = json::array();
    auto report = [&](const std::string& problem, bool repairable) {
        problems.push_back({{"problem", problem}, {"repaired", repair && repairable}});
    };
    bool journal_ok = true;
    {
        Transaction transaction(db_.sql);  // keeps other clients from writing in the meantime
        try {
            journal_.catch_up();  // another client may have been about to do this
        } catch (const Error&) {  // the reason is found below
        }

        auto structure = db_.sql.query("PRAGMA integrity_check");
        while (structure.step())
            if (structure.str(0) != "ok")
                report("database structure: " + structure.str(0) + "; run: bibterm-engine rebuild", false);
        if (!problems.empty()) return {{"problems", problems}};  // writing into it could make it worse

        // The history, compared with the journal. Lists of sequence numbers, in order.
        std::vector<int64_t> intact, damaged, copied;
        for (int64_t last = 0;;) {
            const auto changes = db_.changes(last, 1000);
            if (changes.empty()) break;
            for (auto& change : changes)
                (change.sum == change.digest() ? intact : damaged).push_back(change.seq);
            last = changes.back().seq;
        }
        Journal::read(data_ / "journal", [&](const Change* change, const std::string& place) {
            if (!change) {
                report("journal line " + place + " is damaged", true);
                journal_ok = false;
                return;
            }
            copied.push_back(change->seq);
            if (std::ranges::binary_search(intact, change->seq)) return;
            report("change " + std::to_string(change->seq) + " is damaged or missing in the database", true);
            std::erase(damaged, change->seq);
            if (repair) db_.restore_change(*change);
        });
        std::ranges::sort(copied);
        if (journal_ok && !std::ranges::includes(copied, intact)) {
            report("the journal is incomplete", true);
            journal_ok = false;
        }
        for (int64_t seq : damaged) {
            report("change " + std::to_string(seq) + " is damaged in both copies and is lost", false);
            if (repair) db_.sql.run("DELETE FROM change WHERE seq = ?", seq);
        }

        // The records, compared with the newest entry of their history.
        auto adopt = [&](const std::string& kind, const std::string& id, const std::string& record) {
            report(kind + " " + id + " is newer than its history", true);
            if (repair) db_.put(kind, json::parse(record), "repair");
        };
        for (int64_t seq : db_.latest_changes()) {
            const Change change = db_.changes(seq - 1, 1).at(0);
            auto row = db_.sql.query("SELECT json, sum FROM record WHERE kind = ? AND id = ?", change.kind,
                                     change.id);
            const std::string record = row.step() ? row.str(0) : "null",
                              sum = record == "null" ? sha256(record) : row.str(1);
            const bool trusted = change.sum == change.digest(), good = sum == sha256(record);
            if (good && (record == change.record || !trusted))
                continue;  // a damaged change was reported above
            if (good && record != "null") {
                adopt(change.kind, change.id, record);
                continue;
            }
            report(change.kind + " " + change.id + " is damaged", trusted);
            if (repair && trusted) db_.restore_record(change);
        }

        // Records whose whole history was lost.
        auto row = db_.sql.query(
            "SELECT kind, id, json, sum FROM record r WHERE NOT EXISTS "
            "(SELECT 1 FROM change c WHERE c.kind = r.kind AND c.id = r.id)");
        std::vector<std::array<std::string, 4>> orphans;
        while (row.step()) orphans.push_back({row.str(0), row.str(1), row.str(2), row.str(3)});
        for (auto& [kind, id, record, sum] : orphans) {
            if (sum == sha256(record)) {
                adopt(kind, id, record);
                continue;
            }
            const std::string rest = "damaged-" + new_id() + ".txt";
            report(kind + " " + id + " is damaged in all copies" +
                       (repair ? "; what is left of it is in " + rest : ""),
                   false);
            if (!repair) continue;
            write_file(data_ / rest, record);
            db_.sql.run("DELETE FROM record WHERE kind = ? AND id = ?", kind, id);
        }
        if (repair) transaction.commit();
    }
    if (repair && !journal_ok) journal_.rebuild();
    if (repair) index_.rebuild();
    catch_up();

    // Files can only be repaired from a backup, so here they are only reported.
    size_t items = 0;
    std::map<std::string, std::string> files;  // hash -> where it is used
    auto row = db_.sql.query("SELECT id FROM record WHERE kind = 'item'");
    for (; row.step(); ++items) try {
            const json item = db_.get("item", row.str(0)).value();
            for (auto& file : item["files"])
                for (auto& version : file["versions"])
                    files.emplace(version["hash"], item["citekey"].get<std::string>() + ": " +
                                                       file["name"].get<std::string>());
        } catch (const Error&) {  // a damaged record, reported above
        }
    json lost = json::array();
    for (auto& [hash, place] : files) {
        const bool there = files_.has(hash);
        if (there && files_.intact(hash)) continue;
        report((there ? "file damaged: " : "file missing: ") + place, false);
        lost.push_back({{"hash", hash}, {"problem", problems.back()["problem"]}});
    }
    return {{"problems", problems}, {"items", items}, {"files", files.size()}, {"lost", lost}};
}

}  // namespace bt
