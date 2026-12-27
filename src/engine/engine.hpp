#pragma once
// All operations and rules. Frontends reach it only through the protocol in server.cpp.

#include "core/database.hpp"
#include "core/documents.hpp"
#include "core/file_store.hpp"
#include "core/journal.hpp"
#include "core/search_index.hpp"
#include "engine/ai.hpp"
#include "engine/lookup.hpp"

namespace bt {

class Engine {
  public:
    explicit Engine(const fs::path& data);

    // Rebuilds the database from the journal. The old database is kept under another name.
    static json rebuild(const fs::path& data);

    // Records of every kind: item, library, collection, type, search, setting.
    // `ref` is an ID; for items also a citation key or the start of an ID.
    json get(const std::string& kind, const std::string& ref);
    json list(const std::string& kind);
    json create(const std::string& kind, json record, const json& files = json::array());
    // Each change is {"path", "old", "new"}, or {"path", "add"} / {"path", "remove"} for lists. An edit is
    // refused with a conflict if an old value no longer matches, so nobody overwrites what they have not
    // seen.
    json edit(const std::string& kind, const std::string& ref, const json& changes);
    void remove(const std::string& kind, const std::string& ref);
    json history(const std::string& kind, const std::string& ref);
    json undo(const std::string& kind, const std::string& ref);  // of the last change

    // What any client changed after this sequence number, oldest first and without the contents.
    json changes(int64_t after);
    int64_t last_change() { return db_.last_change(); }

    json search(const std::string& query, const std::string& sort, int limit, int offset);
    json count(const std::string& query, const std::string& by);
    // Finds a collection by its path, such as "HPC/GPU", and creates what is missing if asked to.
    json collection(const std::string& library, const std::string& path, bool create);
    // All collections in the order of a tree: records with "path", "depth" and "count", the number of items
    // in them and below. `library` can be empty.
    json tree(const std::string& library);
    json type(const std::string& id);  // with everything it inherits

    // Files (files.cpp). `file` is {"hash", "name", "role"}, and optionally an "id" chosen by the client.
    json add_file(const std::string& ref, const json& file);
    // Two items for the same work become one. `into` gets the files, tags and collections, and the fields
    // that it lacks. The other one goes into the trash as it was, and record.undo brings it back.
    json merge_items(const std::string& ref, const std::string& into);
    // Adds a version made from `parents`. Returns {"item", "version"}. Safe to repeat.
    json commit_file(const std::string& ref, const std::string& id, const std::string& hash,
                     const json& parents);
    json edit_file(const std::string& ref, const std::string& id,
                   const json& change);  // name, role or remove
    // Ways to settle a conflict: one version wins, the others become files of their own, or the client
    // commits the text it gets here (after settling the marked places) with the returned parents.
    json pick_version(const std::string& ref, const std::string& id, const std::string& version);
    json keep_both(const std::string& ref, const std::string& id);
    json merge_file(const std::string& ref, const std::string& id);

    // Adding and identifying (import.cpp). `source` is {"file": {"hash", "name", "role"}}, {"id": a DOI,
    // arXiv ID or ISBN} or a work from `citations`. Returns {"status", "item"}; the status is one of
    //   found     identified, and added
    //   attached  the item was there already and has the file now; as an attachment if it had a main file
    //   exists    already there; it only gets the collections and tags. `again` adds it anyway.
    //   unsure    added with suggestions, see item.lookup
    //   unknown   added, but nothing similar was found
    //   retry     added, but a service did not answer; it is tried again later
    //   added     without looking anything up
    // `later` asks no service now, so that many files are added quickly while these do not answer: "retry".
    json import_item(const json& source, const json& defaults, bool again, bool later = false);
    // These identify an item that is there. If it came as a file, and its work was here before under another
    // item, it is merged into that one, which is returned. Then the status is "attached".
    json look_up(const std::string& ref);                        // tries again, for any item
    json accept(const std::string& ref, const std::string& id);  // the right DOI or ISBN; empty: none of them
    json duplicates();                                           // [{"reason", "items"}]
    // Works that cite an item ("id") or another work ("openalex"), or that it cites; see OpenAlex::citations.
    // What is in the "collection" already, or without one in the library, is left out. A work that is
    // elsewhere in the library has an "item".
    json citations(const json& wanted);

    // Reading documents and trying lookups again can wait. This does it, unless another process already is.
    bool work(int limit = 1'000'000);
    bool work_waiting() { return index_.next_task().has_value() || has_unfinished(); }
    json work_status();  // how many tasks of each kind are left

    json import_bibtex(const std::string& input, const json& defaults);
    std::string export_bibtex(const std::string& query);
    json export_csl(const std::string& query);  // for word processors and citation tools

    // With the help of a language model (assistant.cpp). Nothing here changes any record. `query` limits it
    // to some items. A passage is {"number", "item", "citekey", "title", "file", "page", "text"}; those from
    // notes and abstracts have no page.
    json passages(const std::string& question, const std::string& query, size_t limit);
    // Returns {"answer", "passages"}; the answer names them as [2]. Those it does name have "cited": true.
    json ask(const std::string& question, const std::string& query, const Receiver& on_text = nullptr);
    std::string summarize(const std::string& ref, const Receiver& on_text = nullptr);
    json suggest_tags(const std::string& ref);
    json ai_status();  // tries both servers

    // Backup, restore and cleaning up (backup.cpp).
    // Writes a copy of the database as it is now. Returns what a backup needs: the hash and size of the copy,
    // the contents it refers to, and what is damaged.
    json snapshot(const fs::path& target);
    json check_backup_place(const fs::path& folder, const std::string& probe);
    void backup_done(int64_t last);  // `last` as returned by snapshot
    json backup_status();            // {"changes" since the last one, and its "time", "device", "days"}
    void require_new();              // refuses if there is anything a restore would overwrite
    json restore(const fs::path& snapshot);
    // Lists old versions of files and contents that nothing refers to, and removes them if `really`.
    json prune(bool really);
    // Moves the data to a new folder (move.cpp). The old one stays, with a sign that leads to the new one,
    // and nothing can be written there any more. `progress` stops it by returning false.
    using Progress = std::function<bool(size_t done, size_t all)>;
    json move(const fs::path& target, const Progress& progress);
    // Deletes all records with their history, all files and what was made from them (wipe.cpp). Returns what
    // is there, and does nothing else unless `confirm` is the text in "confirm" of that. Everybody else who
    // uses the library has to connect again.
    json wipe(const std::string& confirm);
    // Everything that can be set: {"name", "title", "help", "kind", "default", "value"}. See settings.cpp.
    json settings();

    json check(bool repair);
    void reindex() { index_.rebuild(); }

    FileStore& files() { return files_; }
    fs::path cache() const { return data_ / "cache"; }
    const fs::path& folder() const { return data_; }
    bool folder_is_given = false;  // for this process only; see is_given
    Documents& documents() { return documents_; }
    Fetch fetch = http_get;  // tests replace these two
    Post post = http_post;
    std::chrono::milliseconds patience = std::chrono::seconds(30);  // for a lookup that somebody waits for
    std::string identity();                                         // of the data, wherever it is
    void require_place();            // throws if the data has moved, or if there is other data now
    std::string device = "unknown";  // recorded with every change

  private:
    // Runs `change` as one transaction and brings the journal and the search index up to date.
    template <class F>
    auto write(F&& change) {
        Transaction transaction(db_.sql);
        require_place();
        auto result = change();
        transaction.commit();
        catch_up();
        return result;
    }
    json save(const std::string& kind, json record);
    void validate(const std::string& kind, json& record);
    void validate_item(json& item);
    std::string find_id(const std::string& kind, const std::string& ref);
    std::vector<std::string> names(const std::string& kind, const std::string& name);
    std::vector<std::string> with_children(const std::string& collection);
    std::string free_citekey(const std::string& wanted, const std::string& id);
    json file_entry(const json& file);
    json new_version(const std::string& file, const std::string& hash, const json& parents);
    json& file_of(json& item, const std::string& id);
    Query parse(const std::string& query);
    std::string languages();
    // One lookup may ask the services for the same thing several times. This remembers the answers. In a
    // hurry, it asks nothing more after a while; then the lookup is tried again in the background.
    Fetch remembering(bool in_a_hurry = false);
    Identified identify(const std::string& hash, const std::string& name, std::string& title,
                        const Fetch& services, bool with_ai = false);
    std::optional<Ai> ai(const std::string& kind);  // "ai" or "embedding"; nothing if it is not set up
    Ai chat_server();                               // throws if it is not set up
    std::string prompt(const std::string& name);
    json pages_of(const json& item, const TextSource& source);
    std::string excerpt(const json& item);
    void prepare(const json& item, const std::string& key);  // for questions
    std::function<std::optional<json>(const json&)> known_works(const std::string& library,
                                                                const std::string& except = "");
    std::optional<json> home_of(const json& record, const std::string& library, const std::string& except);
    json present(const std::string& ref);
    json placed(const json& item, const json& defaults);
    json apply(const std::string& ref, const json& record, bool replace);
    void catch_up();
    bool has_unfinished() const;  // a move that was killed has left a folder
    void remove_unfinished();
    void adopt_changes(Engine& from, int64_t until);  // those that are newer than what is here
    void follow(Engine& from);                        // while others go on writing there
    void finish_move(const fs::path& partial, const fs::path& target);
    void add_defaults();
    void set_identity(const std::string& identity);
    void know_identity();  // gives it one if there is none
    // The contents that items refer to, now or at any time in their history.
    static std::set<std::string> contents(Database& db, bool history);
    void remove_remains();  // of what was here before everything was deleted
    void finish_wipe();     // that was killed

    static constexpr const char *kMoveLock = "cache/move.lock", *kOpening = "cache/lock";
    fs::path data_;
    FileLock in_use_;                  // shared by all engines; a rebuild needs it alone
    std::optional<FileLock> opening_;  // held only while the constructor runs
    Database db_;
    FileStore files_;
    Documents documents_;
    Journal journal_;
    Passages passages_;
    SearchIndex index_;
    std::string opened_as_;  // the identity
};

}  // namespace bt
