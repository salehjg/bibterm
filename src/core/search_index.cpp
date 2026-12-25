#include "core/search_index.hpp"

#include <algorithm>
#include <map>
#include <set>

#include "core/fold.hpp"
#include "core/versions.hpp"

namespace bt {

static constexpr int kVersion = 3;  // raise it when the tables below change; the index is then rebuilt

static std::unique_ptr<Sqlite> open_index(const fs::path& path) {
    auto sql = std::make_unique<Sqlite>(path, false);
    auto version = [&] {
        auto row = sql->query("PRAGMA user_version");
        row.step();
        return row.num(0);
    };
    if (version() != kVersion) {
        Transaction transaction(*sql);
        if (version() != kVersion) {  // another engine may have been faster
            sql->exec(R"(
                DROP TABLE IF EXISTS item; DROP TABLE IF EXISTS words; DROP TABLE IF EXISTS state;
                DROP TABLE IF EXISTS task;
                CREATE TABLE item (rowid INTEGER PRIMARY KEY, id TEXT UNIQUE, library TEXT, type TEXT, citekey TEXT,
                    title TEXT, author TEXT, date TEXT, added TEXT, modified TEXT, trashed INT, conflict INT, json TEXT,
                    by_title TEXT, by_author TEXT, by_journal TEXT);
                CREATE VIRTUAL TABLE words USING fts5(title, author, other, note, text,
                    content='', contentless_delete=1, tokenize='unicode61 remove_diacritics 2');
                CREATE TABLE task (item TEXT, kind TEXT, key TEXT, name TEXT, after INT, PRIMARY KEY (item, kind, key));
                CREATE TABLE state (last_change INT);
                INSERT INTO state VALUES (0);)");
            sql->exec("PRAGMA user_version = " + std::to_string(kVersion));
        }
        transaction.commit();
    }
    return sql;
}

SearchIndex::SearchIndex(const fs::path& path, Database& db, const FileStore& files,
                         const Documents& documents, Passages& passages)
    : path_(path), db_(db), files_(files), documents_(documents), passages_(passages) {
    try {
        FileLock lock(path_.string() + ".lock");
        sql_ = open_index(path_);
    } catch (const Error& e) {
        if (e.code != "damaged") throw;
        rebuild();
    }
}

// Other engines may still have the old file open. They go on using it, which is fine: it has no name any
// more.
void SearchIndex::rebuild() {
    {
        FileLock lock(path_.string() + ".lock");
        sql_.reset();
        for (auto suffix : {"", "-wal", "-shm"}) fs::remove(path_.string() + suffix);
        sql_ = open_index(path_);
    }
    update();
}

// The index is only a cache: if it is damaged, make a new one and try again.
template <class F>
auto SearchIndex::healing(F&& action) {
    try {
        return action();
    } catch (const Error& e) {
        if (e.code != "damaged") throw;
    } catch (const json::parse_error&) {
    }
    rebuild();
    return action();
}

void SearchIndex::catch_up() {
    healing([&] { update(); });
}

void SearchIndex::update() {
    auto last = [&] {
        auto row = sql_->query("SELECT last_change FROM state");
        row.step();
        return row.num(0);
    };
    const int64_t target = db_.last_change();
    if (last() == target) return;
    Transaction transaction(*sql_);
    int64_t from = last();
    if (from > target) from = 0;  // the database was replaced by an older one
    if (from == 0)
        sql_->exec("DELETE FROM item; DELETE FROM task; INSERT INTO words(words) VALUES ('delete-all');");
    auto row = db_.sql.query("SELECT DISTINCT id FROM change WHERE seq > ? AND kind = 'item'", from);
    while (row.step()) index(row.str(0));
    sql_->run("UPDATE state SET last_change = ?", target);
    transaction.commit();
}

static std::string joined(const json& value) {
    if (value.is_string()) return value;
    if (!value.is_array()) return value.is_null() ? "" : text(value);
    std::string out;
    for (auto& part : value) out += (out.empty() ? "" : "; ") + joined(part);
    return out;
}

// The text of the notes, or of all other files. What has not been read yet becomes a task.
std::string SearchIndex::file_text(const json& item, bool notes) {
    std::string out;
    for (auto& file : item.at("files")) {
        if ((file.at("role") == "note") != notes) continue;
        for (auto& version : current_versions(file)) {
            const std::string hash = version.at("hash"), name = file.at("name");
            if (!files_.has(hash)) continue;
            if (notes) {
                out += read_file(files_.path(hash)) + "\n";
            } else if (documents_.has_text(hash)) {
                const json text = documents_.text(hash);
                for (auto& page : text.at("pages")) out += page.get<std::string>() + "\n";
            } else if (Documents::readable(name)) {
                sql_->run("INSERT OR IGNORE INTO task VALUES (?, 'text', ?, ?, 0)",
                          item.at("id").get<std::string>(), hash, name);
            }
        }
    }
    return out;
}

void SearchIndex::index(const std::string& id) {
    std::optional<json> item;
    try {
        item = db_.get("item", id);
    } catch (const Error& e) {
        if (e.code != "damaged") throw;
        return;  // keep what the index has, if anything; one damaged item must not stop the others
    }
    int64_t rowid = 0;
    if (auto row = sql_->query("SELECT rowid FROM item WHERE id = ?", id); row.step()) rowid = row.num(0);
    if (rowid) {
        sql_->run("DELETE FROM words WHERE rowid = ?", rowid);
        sql_->run("DELETE FROM item WHERE rowid = ?", rowid);
    }
    sql_->run("DELETE FROM task WHERE item = ? AND after = 0", id);
    if (!item) {
        sql_->run("DELETE FROM task WHERE item = ?", id);
        return;
    }
    if (item->value("lookup", json::object()).value("status", "") == "retry")
        sql_->run("INSERT OR IGNORE INTO task VALUES (?, 'lookup', '', '', 0)", id);
    else
        sql_->run("DELETE FROM task WHERE item = ? AND kind = 'lookup'", id);
    for (auto& source : text_sources(*item))
        if ((source.file.is_null() ||
             (source.note ? files_.has(source.key) : documents_.has_text(source.key))) &&
            passages_.missing(source.key))
            sql_->run("INSERT OR IGNORE INTO task VALUES (?, 'passages', ?, ?, 0)", id, source.key,
                      source.name);
    const json& fields = item->at("fields");
    auto field = [&](const char* name) { return fields.contains(name) ? joined(fields.at(name)) : ""; };
    std::string other = item->value("citekey", "") + "\n" + joined(item->at("tags"));
    for (auto& [name, value] : fields.items())
        if (name != "title" && name != "author") other += "\n" + joined(value);
    bool conflict =
        std::ranges::any_of(item->at("files"), [](auto& f) { return current_versions(f).size() > 1; });
    sql_->run(
        "INSERT INTO item (id, library, type, citekey, title, author, date, added, modified, trashed, "
        "conflict, json, by_title, by_author, by_journal) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)",
        id, item->value("library", ""), item->value("type", ""), item->value("citekey", ""), field("title"),
        field("author"), field("date"), item->value("created", ""), item->value("modified", ""),
        item->value("trashed", false) ? 1 : 0, conflict ? 1 : 0, text(*item), sort_key(field("title")),
        sort_key(field("author")), sort_key(field(fields.contains("journal") ? "journal" : "booktitle")));
    sql_->run(
        "INSERT INTO words (rowid, title, author, other, note, text) "
        "VALUES ((SELECT rowid FROM item WHERE id = ?), ?, ?, ?, ?, ?)",
        id, field("title"), field("author"), other, file_text(*item, true), file_text(*item, false));
}

static Statement select(Sqlite& sql, const std::string& before, const Query& query,
                        const std::string& after) {
    Statement row = sql.query(before + " WHERE " + query.condition + " " + after);
    for (auto& value : query.values) row.bind(value);
    return row;
}

json SearchIndex::search(const Query& query, const std::string& sort, int limit, int offset) {
    static const std::map<std::string, std::string> columns{
        {"title", "by_title"}, {"author", "by_author"},  {"journal", "by_journal"}, {"date", "date"},
        {"added", "added"},    {"modified", "modified"}, {"citekey", "citekey"},    {"type", "type"}};
    const bool descending = sort.starts_with('-');
    const auto found = columns.find(sort.substr(descending));
    if (found == columns.end()) throw Error("invalid", "cannot sort by " + sort.substr(descending));
    const std::string column = found->second;
    return healing([&]() -> json {
        json items = json::array();
        auto row = select(*sql_, "SELECT json FROM item", query,
                          "ORDER BY " + column + " = '', " + column + " COLLATE NOCASE" +
                              (descending ? " DESC" : "") +  // those without it come last either way
                              ", citekey, rowid LIMIT ? OFFSET ?");
        row.bind(limit, offset);
        while (row.step()) items.push_back(json::parse(row.str(0)));
        auto total = select(*sql_, "SELECT count(*) FROM item", query, "");
        total.step();
        return {{"total", total.num(0)}, {"items", items}};
    });
}

std::vector<std::pair<std::string, std::string>> SearchIndex::memberships() {
    return healing([&] {
        std::vector<std::pair<std::string, std::string>> out;
        auto row = sql_->query(
            "SELECT item.id, e.value FROM item, json_each(item.json, '$.collections') AS e "
            "WHERE NOT item.trashed");
        while (row.step()) out.emplace_back(row.str(0), row.str(1));
        return out;
    });
}

json SearchIndex::count(const Query& query, const std::string& by) {
    static const std::map<std::string, std::pair<std::string, std::string>> sources{
        // what to count: {table to join, expression}
        {"type", {"", "item.type"}},
        {"library", {"", "item.library"}},
        {"year", {"", "substr(item.date, 1, 4)"}},
        {"tag", {", json_each(item.json, '$.tags') AS e", "e.value"}},
        {"collection", {", json_each(item.json, '$.collections') AS e", "e.value"}},
        {"field", {", json_each(item.json, '$.fields') AS e", "e.key"}}};
    auto source = sources.find(by);
    if (source == sources.end()) throw Error("invalid", "cannot count by " + by);
    auto& [join, value] = source->second;
    return healing([&, &join = join, &value = value] {
        // Filter first, so that names in the condition cannot clash with those of json_each.
        auto row =
            select(*sql_, "SELECT " + value + ", count(*) FROM (SELECT type, library, date, json FROM item",
                   query, ") AS item" + join + " GROUP BY 1 ORDER BY 2 DESC, 1");
        json out = json::array();
        while (row.step())
            if (!row.str(0).empty()) out.push_back({{"value", row.str(0)}, {"count", row.num(1)}});
        return out;
    });
}

// ---------- Tasks ----------

std::optional<json> SearchIndex::next_task() {
    return healing([&]() -> std::optional<json> {
        auto row = sql_->query(
            "SELECT item, kind, key, name FROM task WHERE after <= unixepoch() "
            "ORDER BY kind = 'passages', kind, rowid LIMIT 1");
        if (!row.step()) return std::nullopt;
        return json{{"item", row.str(0)}, {"kind", row.str(1)}, {"key", row.str(2)}, {"name", row.str(3)}};
    });
}

void SearchIndex::postpone(const json& task, int seconds) {
    healing([&] {
        sql_->run("INSERT OR REPLACE INTO task VALUES (?, ?, ?, ?, unixepoch() + ?)",
                  task["item"].get<std::string>(), task["kind"].get<std::string>(),
                  task["key"].get<std::string>(), task["name"].get<std::string>(), seconds);
    });
}

void SearchIndex::postpone_all(const std::string& kind, int seconds) {
    healing([&] { sql_->run("UPDATE task SET after = unixepoch() + ? WHERE kind = ?", seconds, kind); });
}

void SearchIndex::refresh(const std::string& id) {
    healing([&] {
        Transaction transaction(*sql_);
        index(id);
        sql_->run("DELETE FROM task WHERE item = ? AND kind = 'text' AND after > 0", id);
        transaction.commit();
    });
}

json SearchIndex::tasks() {
    return healing([&]() -> json {
        json out{{"text", 0}, {"lookup", 0}, {"passages", 0}};
        auto row = sql_->query("SELECT kind, count(*) FROM task GROUP BY kind");
        while (row.step()) out[row.str(0)] = row.num(1);
        return out;
    });
}

}  // namespace bt
