#include "core/sqlite.hpp"

#include <sqlite3.h>

namespace bt {

static void check(sqlite3* db, int result) {
    if (result == SQLITE_OK || result == SQLITE_ROW || result == SQLITE_DONE) return;
    std::string message = db ? sqlite3_errmsg(db) : sqlite3_errstr(result);
    const int code = result & 0xff;
    const bool bad_record = message == "malformed JSON",
               bad_file = code == SQLITE_CORRUPT || code == SQLITE_NOTADB;
    const bool damaged = bad_record || bad_file;
    if (bad_record) message += "; run: bibterm check --repair";
    if (bad_file) message += "; run: bibterm-engine rebuild";
    throw Error(damaged                     ? "damaged"
                : code == SQLITE_CONSTRAINT ? "conflict"
                                            : "failed",
                "database: " + message);
}

Statement::Statement(sqlite3* db, std::string_view sql) : db_(db) {
    check(db_, sqlite3_prepare_v2(db_, sql.data(), static_cast<int>(sql.size()), &statement_, nullptr));
}

Statement::~Statement() { sqlite3_finalize(statement_); }

void Statement::bind_next(std::string_view value) {
    check(db_, sqlite3_bind_text64(statement_, ++bound_, value.data(), value.size(), SQLITE_TRANSIENT,
                                   SQLITE_UTF8));
}
void Statement::bind_next(int64_t value) { check(db_, sqlite3_bind_int64(statement_, ++bound_, value)); }
void Statement::bind_next(std::nullptr_t) { check(db_, sqlite3_bind_null(statement_, ++bound_)); }

bool Statement::step() {
    int result = sqlite3_step(statement_);
    check(db_, result);
    return result == SQLITE_ROW;
}

std::string Statement::str(int column) const {
    auto* data = reinterpret_cast<const char*>(sqlite3_column_text(statement_, column));
    return data ? std::string(data, static_cast<size_t>(sqlite3_column_bytes(statement_, column))) : "";
}
std::string_view Statement::bytes(int column) const {
    auto* data = static_cast<const char*>(sqlite3_column_blob(statement_, column));
    return {data ? data : "", static_cast<size_t>(sqlite3_column_bytes(statement_, column))};
}
int64_t Statement::num(int column) const { return sqlite3_column_int64(statement_, column); }
bool Statement::null(int column) const { return sqlite3_column_type(statement_, column) == SQLITE_NULL; }

Sqlite::Sqlite(const fs::path& path, bool durable) {
    int result = sqlite3_open_v2(path.c_str(), &db_, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
    try {
        check(db_, result);
        sqlite3_busy_timeout(db_, 60000);  // other clients hold the write lock only briefly
        sqlite3_db_config(db_, SQLITE_DBCONFIG_DEFENSIVE, 1, nullptr);
        exec("PRAGMA journal_mode = WAL");
        exec(durable ? "PRAGMA synchronous = FULL" : "PRAGMA synchronous = NORMAL");
    } catch (...) {
        sqlite3_close(db_);
        throw;
    }
}

Sqlite::~Sqlite() { sqlite3_close(db_); }

void Sqlite::exec(const std::string& sql) {
    check(db_, sqlite3_exec(db_, sql.c_str(), nullptr, nullptr, nullptr));
}

Transaction::Transaction(Sqlite& db) : db_(db) {
    db_.exec(db_.depth_ == 0 ? "BEGIN IMMEDIATE" : "SAVEPOINT nested");
    ++db_.depth_;
}

Transaction::~Transaction() {
    if (!open_) return;
    const char* undo = --db_.depth_ == 0 ? "ROLLBACK" : "ROLLBACK TO nested; RELEASE nested";
    sqlite3_exec(db_.db_, undo, nullptr, nullptr, nullptr);
}

void Transaction::commit() {
    db_.exec(db_.depth_ == 1 ? "COMMIT" : "RELEASE nested");  // if this throws, the destructor undoes it
    --db_.depth_;
    open_ = false;
}

}  // namespace bt
