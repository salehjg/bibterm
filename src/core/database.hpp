#pragma once
// The source of truth: every record as JSON, plus the history of every change.

#include <functional>
#include <optional>
#include <vector>

#include "core/sqlite.hpp"

namespace bt {

struct Change {
    int64_t seq = 0;
    std::string time, device, kind, id;
    std::string record;  // JSON text, or "null" when the record was removed
    std::string sum;

    std::string digest() const;  // what `sum` must be
};

class Database {
  public:
    explicit Database(const fs::path& path);

    // Reading a record checks it against its checksum and throws Error("damaged") on a mismatch.
    std::optional<json> get(const std::string& kind, const std::string& id);
    // `condition` is SQL about the columns `id`, `citekey` and `json`, with ? for each value.
    std::vector<json> find(const std::string& kind, const std::string& condition = "1",
                           const std::vector<std::string>& values = {});

    // A setting of the user as text, or "" if it is not set.
    std::string setting(const std::string& name);

    // Both add to the history. Use them inside a Transaction.
    json put(const std::string& kind, json record, const std::string& device);
    void remove(const std::string& kind, const std::string& id, const std::string& device);

    int64_t last_change();
    std::vector<Change> changes(int64_t after, int limit);
    std::vector<int64_t> latest_changes();  // the newest one of every record
    std::vector<Change> history(const std::string& kind, const std::string& id);  // oldest first

    // For repair and rebuild: writes rows exactly as given, without adding history. Only if another item has
    // taken a restored item's citation key in the meantime, it gets a new one.
    void restore_change(const Change& change);
    void restore_record(const Change& change);

    Sqlite sql;

  private:
    void write(const std::string& kind, const json& record, const std::string& data);
    void log(const std::string& kind, const std::string& id, const std::string& record,
             const std::string& device);
};

// Something derived from the history that follows it by sequence number.
class Follower {
  public:
    virtual ~Follower() = default;
    virtual void catch_up() = 0;
    virtual void rebuild() = 0;  // start over from the database
};

}  // namespace bt
