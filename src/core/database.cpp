#include "core/database.hpp"

namespace bt {

std::string Change::digest() const {
    return sha256(std::to_string(seq) + "\n" + time + "\n" + device + "\n" + kind + "\n" + id + "\n" +
                  record);
}

Database::Database(const fs::path& path) : sql(path) {
    sql.exec(R"(
        CREATE TABLE IF NOT EXISTS record (
            kind TEXT NOT NULL, id TEXT NOT NULL, citekey TEXT UNIQUE, json TEXT NOT NULL, sum TEXT NOT NULL,
            PRIMARY KEY (kind, id)) WITHOUT ROWID;
        CREATE TABLE IF NOT EXISTS change (
            seq INTEGER PRIMARY KEY, time TEXT NOT NULL, device TEXT NOT NULL,
            kind TEXT NOT NULL, id TEXT NOT NULL, json TEXT NOT NULL, sum TEXT NOT NULL);
        CREATE INDEX IF NOT EXISTS change_record ON change (kind, id);
    )");
}

static json checked(const std::string& kind, const std::string& id, const std::string& record,
                    const std::string& sum) {
    if (sha256(record) != sum)
        throw Error("damaged", kind + " " + id + " is damaged; run: bibterm check --repair");
    return json::parse(record);
}

std::optional<json> Database::get(const std::string& kind, const std::string& id) {
    auto row = sql.query("SELECT json, sum FROM record WHERE kind = ? AND id = ?", kind, id);
    if (!row.step()) return std::nullopt;
    return checked(kind, id, row.str(0), row.str(1));
}

std::vector<json> Database::find(const std::string& kind, const std::string& condition,
                                 const std::vector<std::string>& values) {
    auto row = sql.query("SELECT id, json, sum FROM record WHERE kind = ? AND (" + condition + ")", kind);
    for (auto& value : values) row.bind(value);
    std::vector<json> out;
    while (row.step()) out.push_back(checked(kind, row.str(0), row.str(1), row.str(2)));
    return out;
}

std::string Database::setting(const std::string& name) {
    const json value = get("setting", "main").value_or(json::object()).value(name, json());
    return value.is_string() ? value.get<std::string>() : value.is_null() ? "" : text(value);
}

json Database::put(const std::string& kind, json record, const std::string& device) {
    record["rev"] = record.value("rev", 0) + 1;
    record["modified"] = now();
    std::string id = record.at("id"), data = text(record);
    write(kind, record, data);
    log(kind, id, data, device);
    return record;
}

// Not INSERT OR REPLACE: that would delete another item with the same citation key.
void Database::write(const std::string& kind, const json& record, const std::string& data) {
    const std::string id = record.at("id"), citekey = kind == "item" ? record.value("citekey", id) : "";
    sql.run(
        "INSERT INTO record VALUES (?, ?, nullif(?, ''), ?, ?) ON CONFLICT (kind, id) DO UPDATE "
        "SET citekey = excluded.citekey, json = excluded.json, sum = excluded.sum",
        kind, id, citekey, data, sha256(data));
}

void Database::remove(const std::string& kind, const std::string& id, const std::string& device) {
    sql.run("DELETE FROM record WHERE kind = ? AND id = ?", kind, id);
    log(kind, id, "null", device);
}

void Database::log(const std::string& kind, const std::string& id, const std::string& record,
                   const std::string& device) {
    Change change{last_change() + 1, now(), device, kind, id, record, ""};
    change.sum = change.digest();
    restore_change(change);
}

int64_t Database::last_change() {
    auto row = sql.query("SELECT max(seq) FROM change");
    row.step();
    return row.num(0);
}

static std::vector<Change> read_changes(Statement row) {
    std::vector<Change> out;
    while (row.step())
        out.push_back({row.num(0), row.str(1), row.str(2), row.str(3), row.str(4), row.str(5), row.str(6)});
    return out;
}

std::vector<Change> Database::changes(int64_t after, int limit) {
    return read_changes(sql.query("SELECT * FROM change WHERE seq > ? ORDER BY seq LIMIT ?", after, limit));
}

std::vector<Change> Database::history(const std::string& kind, const std::string& id) {
    return read_changes(sql.query("SELECT * FROM change WHERE kind = ? AND id = ? ORDER BY seq", kind, id));
}

void Database::restore_change(const Change& c) {
    sql.run("INSERT OR REPLACE INTO change VALUES (?, ?, ?, ?, ?, ?, ?)", c.seq, c.time, c.device, c.kind,
            c.id, c.record, c.sum);
}

void Database::restore_record(const Change& c) {
    if (c.record == "null") {
        sql.run("DELETE FROM record WHERE kind = ? AND id = ?", c.kind, c.id);
        return;
    }
    json record = json::parse(c.record);
    try {
        write(c.kind, record, c.record);
    } catch (const Error& e) {
        if (e.code != "conflict") throw;
        record["citekey"] = record.at("citekey").get<std::string>() + "-" + c.id;
        put(c.kind, record, "repair");
    }
}

std::vector<int64_t> Database::latest_changes() {
    std::vector<int64_t> out;
    auto row = sql.query("SELECT max(seq) FROM change GROUP BY kind, id ORDER BY 1");
    while (row.step()) out.push_back(row.num(0));
    return out;
}

}  // namespace bt
