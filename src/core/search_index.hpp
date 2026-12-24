#pragma once
// A disposable copy of all items, arranged for searching. It lives in the cache folder.

#include "core/database.hpp"
#include "core/documents.hpp"
#include "core/file_store.hpp"
#include "core/query.hpp"

namespace bt {

class SearchIndex : public Follower {
  public:
    SearchIndex(const fs::path& path, Database& db, const FileStore& files, const Documents& documents);
    void catch_up() override;
    void rebuild() override;  // as a new file

    // {"total": n, "items": [...]}. `sort` is a column name, with a leading - for descending.
    json search(const Query& query, const std::string& sort, int limit, int offset);
    // [{"value": ..., "count": n}] for tag, type, year, library, collection or field.
    json count(const Query& query, const std::string& by);

    // What is still to do for the items, found out while indexing them. {"kind", "key", "name", "item"}:
    //   text    read the document with the hash `key`
    //   lookup  ask the services again
    std::optional<json> next_task();
    void postpone(const json& task, int seconds);
    void refresh(const std::string& id);  // after a task
    json tasks();                         // {"text": n, "lookup": n}

  private:
    template <class F>
    auto healing(F&& action);
    void update();
    void index(const std::string& id);
    std::string file_text(const json& item, bool notes);

    fs::path path_;
    std::unique_ptr<Sqlite> sql_;
    Database& db_;
    const FileStore& files_;
    const Documents& documents_;
};

}  // namespace bt
