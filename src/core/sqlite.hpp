#pragma once
// A thin RAII layer over SQLite's C interface.

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

#include "core/util.hpp"

struct sqlite3;
struct sqlite3_stmt;

namespace bt {

class Statement {
  public:
    Statement(sqlite3* db, std::string_view sql);
    ~Statement();
    Statement(Statement&& other) noexcept
        : db_(other.db_), statement_(std::exchange(other.statement_, nullptr)), bound_(other.bound_) {}

    template <class... Args>
    Statement& bind(const Args&... args) {
        (bind_next(args), ...);
        return *this;
    }
    bool step();  // true while there is a row
    std::string str(int column) const;
    std::string_view bytes(int column) const;  // valid until the next step()
    int64_t num(int column) const;
    bool null(int column) const;

  private:
    void bind_next(std::string_view value);
    void bind_next(int64_t value);
    void bind_next(int value) { bind_next(static_cast<int64_t>(value)); }
    void bind_next(std::nullptr_t);

    sqlite3* db_;
    sqlite3_stmt* statement_ = nullptr;
    int bound_ = 0;
};

class Sqlite {
  public:
    // `durable`: a confirmed write survives a power loss. Not needed for data that can be rebuilt.
    explicit Sqlite(const fs::path& path, bool durable = true);
    ~Sqlite();
    Sqlite(const Sqlite&) = delete;
    Sqlite& operator=(const Sqlite&) = delete;

    void exec(const std::string& sql);
    template <class... Args>
    Statement query(std::string_view sql, const Args&... args) {
        Statement statement(db_, sql);
        statement.bind(args...);
        return statement;
    }
    template <class... Args>
    void run(std::string_view sql, const Args&... args) {
        Statement statement(db_, sql);
        statement.bind(args...).step();
    }

    bool in_transaction() const { return depth_ > 0; }

  private:
    friend class Transaction;
    sqlite3* db_ = nullptr;
    int depth_ = 0;
};

// A write transaction. It is undone unless commit() is reached. Inside another one it can fail on its own.
class Transaction {
  public:
    explicit Transaction(Sqlite& db);
    ~Transaction();
    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;
    void commit();

  private:
    Sqlite& db_;
    bool open_ = true;
};

}  // namespace bt
