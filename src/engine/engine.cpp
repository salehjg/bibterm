#include "engine/engine.hpp"

#include <algorithm>
#include <cstdio>
#include <set>

#include "core/bibtex.hpp"
#include "core/csl.hpp"
#include "engine/defaults.hpp"
#include "engine/location.hpp"

namespace bt {

static const std::set<std::string> kKinds{"item", "library", "collection", "type", "search", "setting"};

static void check_kind(const std::string& kind) {
    if (!kKinds.contains(kind)) throw Error("invalid", "unknown kind of record: " + kind);
}

// The setting with the ID of this data. It stays the same when the data moves, and nobody can change it.
static const std::string kIdentity = "identity";

static void check_changeable(const std::string& kind, const std::string& id) {
    if (kind == "setting" && id == kIdentity) throw Error("invalid", "this setting cannot be changed");
}

static std::string string_at(const json& record, const char* name) {
    auto it = record.find(name);
    return it != record.end() && it->is_string() ? it->get<std::string>() : "";
}

// ---------- Opening ----------

static fs::path prepare_folder(const fs::path& data) {
    if (fs::create_directories(data)) fs::permissions(data, fs::perms::owner_all);
    fs::create_directories(data / "cache");
    return data;
}

static fs::path database_path(const fs::path& data) {
    fs::path path = data / "bibterm.db";
    // Never start an empty database next to a journal that still has everything.
    if (!fs::exists(path) && Journal::exists(data / "journal"))
        throw Error("damaged",
                    "the database is missing but its journal is there; run: bibterm-engine rebuild");
    return path;
}

Engine::Engine(const fs::path& data)
    : data_(prepare_folder(data)),
      in_use_(data_ / "lock", FileLock::shared),
      opening_(std::in_place, data_ / kOpening),
      db_(database_path(data_)),
      files_(data_ / "files"),
      documents_(files_, data_ / "cache"),
      journal_(data_ / "journal", db_),
      passages_(data_ / "cache" / "passages.db", db_),
      index_(data_ / "cache" / "search.db", db_, files_, documents_, passages_) {
    if (db_.last_change() == 0) {
        Transaction transaction(db_.sql);
        add_defaults();
        transaction.commit();
    }
    know_identity();
    finish_wipe();
    if (journal_.last_change() > db_.last_change())  // e.g. an old copy of the database was put here
        throw Error("damaged",
                    "the journal has changes that the database lacks; run: bibterm-engine rebuild");
    catch_up();
    opening_.reset();
}

void Engine::add_defaults() {
    for (auto& [kind, records] : default_records().items())
        for (json record : records) {
            record["created"] = now();
            db_.put(kind, record, "bibterm");
        }
}

void Engine::set_identity(const std::string& identity) {
    db_.put("setting", {{"id", kIdentity}, {"data", identity}, {"created", now()}}, "bibterm");
}

void Engine::know_identity() {
    if (!db_.get("setting", kIdentity)) {
        Transaction transaction(db_.sql);
        set_identity(new_id());
        transaction.commit();
    }
    opened_as_ = identity();
}

json Engine::rebuild(const fs::path& data) {
    if (!Journal::exists(data / "journal"))
        throw Error("not_found", "there is no journal in " + data.string());
    FileLock lock(data / "lock", FileLock::exclusive_soon);
    if (fs::exists(data / "bibterm.db")) try {
            Database old(data / "bibterm.db");
            Journal(data / "journal", old).catch_up();  // it may still have something the journal lacks
        } catch (const Error&) {
        }
    const fs::path fresh = data / ("rebuild-" + new_id() + ".db");
    int64_t restored = 0;
    json damaged = json::array();
    {
        Database db(fresh);
        Transaction transaction(db.sql);
        Journal::read(data / "journal", [&](const Change* change, const std::string& place) {
            if (!change) {
                damaged.push_back(place);
                return;
            }
            db.restore_change(*change);
            ++restored;
        });
        for (int64_t seq : db.latest_changes()) db.restore_record(db.changes(seq - 1, 1).at(0));
        transaction.commit();
        db.sql.exec("PRAGMA wal_checkpoint(TRUNCATE)");
    }
    const std::string old = "bibterm.db.damaged-" + new_id();
    for (std::string suffix : {"", "-wal", "-shm"}) {
        if (fs::exists(data / ("bibterm.db" + suffix)))
            fs::rename(data / ("bibterm.db" + suffix), data / (old + suffix));
    }
    fs::rename(fresh, data / "bibterm.db");
    sync_folder(data);
    return {{"changes", restored}, {"damaged_lines", damaged}, {"old_database", old}};
}

// ---------- Writing ----------

// The change is already saved here, so a problem must not make it look as if it had failed.
void Engine::catch_up() {
    if (db_.sql.in_transaction()) return;  // not certain yet
    for (Follower* follower : {static_cast<Follower*>(&journal_), static_cast<Follower*>(&index_)}) try {
            follower->catch_up();
        } catch (const std::exception& e) {
            std::fprintf(stderr, "bibterm-engine: warning: %s\n", e.what());
        }
}

json Engine::save(const std::string& kind, json record) {
    validate(kind, record);
    return db_.put(kind, std::move(record), device);
}

json Engine::create(const std::string& kind, json record, const json& files) {
    check_kind(kind);
    if (!record.is_object()) throw Error("invalid", "a record must be a JSON object");
    return write([&] {
        // Types, searches and settings have a name the user picks. For the rest, a client may pick a random
        // ID so that it can safely repeat the request after a lost connection.
        if (!record.contains("id")) record["id"] = new_id();
        const std::string id = string_at(record, "id");
        if (!is_slug(id))
            throw Error("invalid", "use lowercase letters, digits and dashes for the ID: " + id);
        if (db_.get(kind, id)) throw Error("conflict", kind + " " + id + " already exists");
        // An item from another program may bring the time it was added there.
        const std::string created = string_at(record, "created");
        if (created.size() != 20 || created.find_first_not_of("0123456789-:TZ") != created.npos)
            record["created"] = now();
        record.erase("rev");
        if (kind == "item") {
            record["files"] = json::array();
            for (auto& file : files) record["files"].push_back(file_entry(file));
        }
        return save(kind, record);
    });
}

json Engine::edit(const std::string& kind, const std::string& ref, const json& changes) {
    static const std::set<std::string> fixed{"id", "rev", "created", "modified"};
    bool ai_changed = false, recognition_changed = false;
    const json saved = write([&] {
        const json before = get(kind, ref);
        check_changeable(kind, before["id"]);
        json record = before, conflicts = json::array();
        for (auto& change : changes) {
            const std::string path = string_at(change, "path");
            const std::string property = path.substr(std::min<size_t>(1, path.size()), path.find('/', 1) - 1);
            if (path.size() < 2 || path[0] != '/' || fixed.contains(property) ||
                (kind == "item" && (property == "files" || property == "lookup" || property == "merged")))
                throw Error("invalid", "cannot edit " + path);
            const json::json_pointer pointer(path);
            const json current = record.contains(pointer) ? record.at(pointer) : json();
            if (change.contains("add") || change.contains("remove")) {
                const bool add = change.contains("add");
                const json& value = change.at(add ? "add" : "remove");
                if (!current.is_array() && !current.is_null())
                    throw Error("invalid", path + " is not a list");
                json list = current.is_null() ? json::array() : current;
                auto found = std::find(list.begin(), list.end(), value);
                if (add && found == list.end()) list.push_back(value);
                if (!add && found != list.end()) list.erase(found);
                if (!list.empty() || !current.is_null()) record[pointer] = list;
                continue;
            }
            const json wanted = change.value("new", json());
            if (current == wanted) continue;
            if (current != change.value("old", json())) {
                conflicts.push_back({{"path", path}, {"current", current}, {"yours", wanted}});
            } else if (wanted.is_null()) {
                record.at(pointer.parent_pointer()).erase(pointer.back());
            } else {
                record[pointer] = wanted;
            }
        }
        if (!conflicts.empty()) throw Error("conflict", "this was changed by another client", conflicts);
        recognition_changed = kind == "setting" && record.value("ocr", json()) != before.value("ocr", json());
        for (auto name : {"ai_url", "embedding_url", "embedding_model"})
            ai_changed =
                ai_changed || (kind == "setting" && record.value(name, json()) != before.value(name, json()));
        return record == before ? before : save(kind, record);
    });
    if (recognition_changed) documents_.forget_scanned();
    if (recognition_changed || ai_changed) reindex();  // which finds out what there is to do
    return saved;
}

void Engine::remove(const std::string& kind, const std::string& ref) {
    write([&] {
        const std::string id = find_id(kind, ref);
        check_changeable(kind, id);
        auto used = [&](const std::string& other, const char* name) {
            if (!db_.find(other, "json_extract(json, '$." + std::string(name) + "') = ?", {id}).empty())
                throw Error("conflict",
                            kind + " " + id + " is still used by a" + (other == "item" ? "n " : " ") + other);
        };
        if (kind == "library") {
            used("item", "library");
            used("collection", "library");
        } else if (kind == "type") {
            used("item", "type");
            used("type", "extends");
        } else if (kind == "collection") {
            used("collection", "parent");
            for (json item : db_.find(
                     "item", "EXISTS (SELECT 1 FROM json_each(record.json, '$.collections') WHERE value = ?)",
                     {id})) {
                auto& list = item["collections"];
                list.erase(std::find(list.begin(), list.end(), id));
                db_.put("item", item, device);
            }
        }
        db_.remove(kind, id, device);
        return true;
    });
}

// ---------- Rules ----------

void Engine::validate(const std::string& kind, json& record) {
    if (kind == "item") return validate_item(record);
    if (kind == "setting") {
        // An absolute path would break the data folder's promise to work anywhere.
        const json flat = record.flatten();
        for (auto& [path, value] : flat.items())
            if (value.is_string() && value.get<std::string>().starts_with('/'))
                throw Error("invalid", "settings cannot hold absolute paths: " + path);
        return;
    }
    if (kind != "search" && string_at(record, "name").empty())
        throw Error("invalid", "a " + kind + " needs a name");
    const std::string id = record.at("id");
    // Follows `link` upwards and refuses circles and missing records.
    auto check_chain = [&](const char* link) {
        std::set<std::string> seen{id};
        for (std::string next = string_at(record, link); !next.empty();) {
            if (!seen.insert(next).second) throw Error("invalid", kind + " " + id + " cannot contain itself");
            auto parent = db_.get(kind, next);
            if (!parent) throw Error("not_found", "there is no " + kind + " " + next);
            next = string_at(*parent, link);
        }
    };
    if (kind == "type") check_chain("extends");
    if (kind == "search") parse(string_at(record, "query"));
    if (kind == "collection") {
        check_chain("parent");
        const std::string name = record.at("name"), library = string_at(record, "library"),
                          parent = string_at(record, "parent");
        if (name.find('/') != name.npos) throw Error("invalid", "a collection's name cannot contain /");
        if (!db_.get("library", library)) throw Error("not_found", "there is no library " + library);
        if (!parent.empty() && string_at(*db_.get("collection", parent), "library") != library)
            throw Error("invalid", "a collection and its parent must be in the same library");
        for (auto& other : db_.find("collection", "json_extract(json, '$.name') = ?", {name}))
            if (other["id"] != id && string_at(other, "library") == library &&
                string_at(other, "parent") == parent)
                throw Error("conflict", "there is already a collection " + name + " here");
    }
}

void Engine::validate_item(json& item) {
    static const std::set<std::string> known{"id",    "rev",     "created", "modified", "library",
                                             "type",  "citekey", "fields",  "tags",     "collections",
                                             "files", "trashed", "lookup",  "merged"};
    static const json defaults{{"type", "other"},
                               {"library", "main"},
                               {"fields", json::object()},
                               {"tags", json::array()},
                               {"collections", json::array()},
                               {"files", json::array()}};
    for (auto& [name, value] : item.items())
        if (!known.contains(name)) throw Error("invalid", "an item has no property " + name + "; use fields");
    for (auto& [name, fallback] : defaults.items())
        if (!item.contains(name)) item[name] = fallback;
    for (auto name : {"type", "library"})
        if (!db_.get(name, string_at(item, name)))
            throw Error("not_found", std::string("there is no ") + name + " " + text(item[name]));
    for (auto name : {"tags", "collections"}) {
        if (!item[name].is_array()) throw Error("invalid", std::string(name) + " must be a list");
        for (auto& entry : item[name])
            if (!entry.is_string() || entry == "")
                throw Error("invalid", std::string(name) + " must contain names only");
    }
    for (const std::string id : item["collections"]) {
        auto collection = db_.get("collection", id);
        if (!collection) throw Error("not_found", "there is no collection " + id);
        if (collection->at("library") != item["library"])
            throw Error("invalid", "that collection is in another library");
    }
    if (!item.value("trashed", false)) item.erase("merged");  // it stands for itself again
    if (!item["fields"].is_object()) throw Error("invalid", "fields must be an object");
    json fields = json::object();
    for (auto& [name, value] : item["fields"].items()) {
        if (name.empty() || name.size() > 64 ||
            name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-_") != name.npos)
            throw Error("invalid", "use lowercase letters, digits, - and _ in field names: " + name);
        const bool list =
            value.is_array() && std::ranges::all_of(value, [](auto& v) { return v.is_string(); });
        if (value.is_null() || value == "" || value == json::array()) continue;  // an empty field is no field
        if (!list && !value.is_primitive())
            throw Error("invalid", "field " + name + " must be text, a number or a list of texts");
        fields[name] = value;
    }
    item["fields"] = fields;
    std::string citekey = string_at(item, "citekey");
    if (citekey.empty()) {
        citekey = free_citekey(make_citekey(fields), item["id"]);
    } else if (!is_citekey(citekey)) {
        throw Error("invalid", "not usable as a citation key: " + citekey);
    } else if (free_citekey(citekey, item["id"]) != citekey) {
        throw Error("conflict", "the citation key " + citekey + " is already used");
    }
    item["citekey"] = citekey;
}

// `wanted`, or the first of wanted + a, b, c ... that no other item uses.
std::string Engine::free_citekey(const std::string& wanted, const std::string& id) {
    for (int i = 0;; ++i) {
        std::string suffix;
        for (int n = i; n > 0; n = (n - 1) / 26) suffix.insert(0, 1, static_cast<char>('a' + (n - 1) % 26));
        auto taken = db_.find("item", "citekey = ?", {wanted + suffix});
        if (taken.empty() || taken[0]["id"] == id) return wanted + suffix;
    }
}

// ---------- Reading ----------

std::string Engine::find_id(const std::string& kind, const std::string& ref) {
    check_kind(kind);
    if (db_.get(kind, ref)) return ref;
    if (kind == "item" && !ref.empty()) {
        auto found = db_.find("item", "citekey = ?", {ref});
        if (found.empty() && ref.size() >= 4 && is_slug(ref))
            found = db_.find("item", "id >= ? AND id < ? || '~'", {ref, ref});
        if (found.size() > 1) throw Error("invalid", "more than one item starts with " + ref);
        if (!found.empty()) return found[0]["id"];
    }
    throw Error("not_found", "there is no " + kind + " " + ref);
}

json Engine::get(const std::string& kind, const std::string& ref) {
    return *db_.get(kind, find_id(kind, ref));
}

json Engine::list(const std::string& kind) {
    check_kind(kind);
    return db_.find(kind);
}

json Engine::history(const std::string& kind, const std::string& ref) {
    check_kind(kind);
    // A removed record has no current state, but its history is still there.
    auto changes = db_.history(kind, ref);
    if (changes.empty()) changes = db_.history(kind, find_id(kind, ref));
    json out = json::array();
    for (auto& c : changes)
        out.push_back(
            {{"seq", c.seq}, {"time", c.time}, {"device", c.device}, {"record", json::parse(c.record)}});
    return out;
}

std::string Engine::identity() { return get("setting", kIdentity)["data"]; }

// "unreachable" makes clients connect again, and then they get an engine for what is there now.
void Engine::require_place() {
    if (fs::exists(data_ / kMoved))
        throw Error("unreachable", "the data folder has just been moved; try again");
    if (identity() != opened_as_)
        throw Error("unreachable", "everything in this library has just been deleted or replaced; try again");
}

json Engine::changes(int64_t after) {
    require_place();  // nothing will ever change here
    json out = json::array();
    for (auto& c : db_.changes(after, 1000)) {
        const json record = json::parse(c.record);
        out.push_back(
            {{"seq", c.seq}, {"time", c.time}, {"device", c.device}, {"kind", c.kind}, {"id", c.id}});
        if (record.is_object()) out.back()["name"] = record.value("citekey", record.value("name", c.id));
    }
    return out;
}

json Engine::undo(const std::string& kind, const std::string& ref) {
    return write([&] {
        check_changeable(kind, ref);
        const json past = history(kind, ref);
        if (past.size() < 2 || past[past.size() - 2]["record"].is_null())
            throw Error("not_found", "there is nothing to undo");
        json record = past[past.size() - 2]["record"];
        const json& latest = past.back()["record"];
        const std::string there = latest.is_object() ? text(latest) : "";
        for (auto& file : record.value("files", json::array()))
            for (auto& version : file["versions"])
                if (!files_.has(version["hash"]) && there.find(version["hash"]) == there.npos)
                    throw Error("not_found", "the content of " + file["name"].get<std::string>() +
                                                 " was removed by prune, so this cannot be undone");
        if (latest.is_object()) record["rev"] = latest["rev"];
        // Whoever takes back a merge does not want it to happen again when the item is identified.
        if (latest.is_object() && latest.contains("merged") && record.contains("lookup"))
            record["lookup"]["separate"] = true;
        return save(kind, record);
    });
}

json Engine::type(const std::string& id) {
    json type = get("type", id);
    json result = type;
    while (!string_at(type, "extends").empty()) {
        type = get("type", string_at(type, "extends"));
        json fields = type.value("fields", json::array());
        for (auto& field : result.value("fields", json::array()))
            if (std::find(fields.begin(), fields.end(), field) == fields.end()) fields.push_back(field);
        result["fields"] = fields;
        if (!result.contains("bibtex") && type.contains("bibtex")) result["bibtex"] = type["bibtex"];
    }
    return result;
}

std::vector<std::string> Engine::with_children(const std::string& collection) {
    std::vector<std::string> ids{collection};
    for (size_t i = 0; i < ids.size(); ++i)
        for (auto& child : db_.find("collection", "json_extract(json, '$.parent') = ?", {ids[i]}))
            ids.push_back(child["id"]);
    return ids;
}

json Engine::collection(const std::string& library, const std::string& path, bool create) {
    std::string parent;
    json found;
    for (size_t start = 0; start <= path.size();) {
        const size_t end = std::min(path.find('/', start), path.size());
        const std::string name = path.substr(start, end - start);
        start = end + 1;
        found = nullptr;
        for (auto& c : db_.find("collection", "json_extract(json, '$.name') = ?", {name}))
            if (string_at(c, "library") == library && string_at(c, "parent") == parent) found = c;
        if (found.is_null()) {
            if (!create) throw Error("not_found", "there is no collection " + path);
            json record{{"name", name}, {"library", library}};
            if (!parent.empty()) record["parent"] = parent;
            found = this->create("collection", record);
        }
        parent = found["id"];
    }
    return found;
}

json Engine::tree(const std::string& library) {
    index_.catch_up();
    std::map<std::string, std::set<std::string>> items;  // by collection
    for (auto& [item, collection] : index_.memberships()) items[collection].insert(item);
    std::vector<json> all = db_.find("collection");
    std::ranges::sort(all, {}, [](const json& c) { return lower(string_at(c, "name")); });
    json out = json::array();
    // Adds the collections below `parent`, and returns the items in them.
    std::function<std::set<std::string>(const std::string&, const std::string&, const std::string&, int)>
        add = [&](const std::string& in, const std::string& parent, const std::string& path, int depth) {
            std::set<std::string> below;
            for (auto& c : all) {
                if (c["library"] != in || string_at(c, "parent") != parent) continue;
                const size_t place = out.size();
                out.push_back(c);
                out[place]["depth"] = depth;
                out[place]["path"] = path + string_at(c, "name");
                std::set<std::string> inside = add(in, c["id"], path + string_at(c, "name") + "/", depth + 1);
                inside.merge(items[c["id"]]);
                out[place]["count"] = inside.size();
                below.merge(inside);
            }
            return below;
        };
    for (auto& record : db_.find("library"))
        if (library.empty() || record["id"] == library) add(record["id"], "", "", 0);
    return out;
}

std::vector<std::string> Engine::names(const std::string& kind, const std::string& name) {
    if (kind == "search") return {string_at(get("search", name), "query")};
    std::vector<std::string> ids;
    for (auto& library : db_.find("library")) {
        if (kind == "library") {
            if (library["id"] == name || library["name"] == name) ids.push_back(library["id"]);
        } else {
            try {
                for (auto& id : with_children(collection(library["id"], name, false)["id"]))
                    ids.push_back(id);
            } catch (const Error& e) {
                if (e.code != "not_found") throw;
            }
        }
    }
    if (ids.empty() && kind == "collection" && db_.get("collection", name)) ids = with_children(name);
    if (ids.empty()) throw Error("not_found", "there is no " + kind + " " + name);
    return ids;
}

Query Engine::parse(const std::string& input) {
    Query query = parse_query(input, [this](auto& kind, auto& name) { return names(kind, name); });
    // Only names of columns can appear here; what the user typed is in query.values.
    if (query.condition.find("trashed") == std::string::npos)
        query.condition = "(" + query.condition + ") AND NOT trashed";
    return query;
}

json Engine::search(const std::string& query, const std::string& sort, int limit, int offset) {
    index_.catch_up();  // another client may have changed something
    return index_.search(parse(query), sort, limit, offset);
}

json Engine::count(const std::string& query, const std::string& by) {
    index_.catch_up();
    return index_.count(parse(query), by);
}

// ---------- BibTeX ----------

json Engine::import_bibtex(const std::string& input, const json& defaults) {
    std::map<std::string, std::string> types;  // BibTeX entry type -> our type
    for (auto& type : db_.find("type")) {
        for (auto& alias : type.value("aliases", json::array())) types.emplace(alias, type["id"]);
        if (type.contains("bibtex") && type["bibtex"] != "misc")
            types.insert_or_assign(type["bibtex"], type["id"]);
    }
    BibFile file = read_bibtex(input);
    json added = json::array();
    write([&] {
        for (json entry : file.entries) {
            const std::string bibtex = entry["type"], key = entry["citekey"];
            json item = defaults;
            item["fields"] = entry["fields"];
            if (!item.contains("type")) {
                auto known = types.find(bibtex);
                const char* fallback = item["fields"].contains("eprint") ? "preprint" : "other";
                item["type"] = known != types.end() ? known->second : fallback;
            }
            if (is_citekey(key)) item["citekey"] = free_citekey(key, "");
            try {
                if (type(item["type"]).value("bibtex", "misc") != bibtex)
                    item["fields"]["entrytype"] = bibtex;  // kept, so that export gives it back
                json saved = create("item", item);
                if (saved["citekey"] != key)
                    file.problems.push_back(key + ": added as " + saved["citekey"].get<std::string>());
                added.push_back(saved["citekey"]);
            } catch (const Error& e) {
                file.problems.push_back(key + ": " + e.what());
            }
        }
        return true;
    });
    return {{"added", added}, {"problems", file.problems}};
}

std::string Engine::export_bibtex(const std::string& query) {
    std::string out;
    const json found = search(query, "citekey", -1, 0);
    for (json item : found["items"]) {
        json entry{{"citekey", item["citekey"]}, {"fields", item["fields"]}};
        entry["type"] = entry["fields"].value("entrytype", json(type(item["type"]).value("bibtex", "misc")));
        entry["fields"].erase("entrytype");
        if (!item["tags"].empty() && !entry["fields"].contains("keywords"))
            entry["fields"]["keywords"] = item["tags"];
        out += (out.empty() ? "" : "\n") + write_bibtex(entry);
    }
    return out;
}

json Engine::export_csl(const std::string& query) {
    json out = json::array();
    const json found = search(query, "citekey", -1, 0);
    for (auto& item : found["items"]) out.push_back(to_csl(item));
    return out;
}

}  // namespace bt
