// The command line frontend. It only shows things and passes on what the user wants; all rules are in the
// engine.

#include <unistd.h>

#include <CLI11.hpp>
#include <cstdio>
#include <iostream>

#include "client/client.hpp"

using namespace bt;
using Strings = std::vector<std::string>;

namespace {

std::string data_option;
bool as_json = false;

Client& engine() {  // started on first use, so that --help needs none
    static std::unique_ptr<Client> client = [] {
        json connection = saved_connection();
        if (!data_option.empty()) connection["data"] = data_option;
        return std::make_unique<Client>(connection);
    }();
    return *client;
}

// ---------- Output ----------

std::string plain(const json& value) {
    if (value.is_string()) return value;
    if (!value.is_array()) return value.is_null() ? "" : text(value);
    std::string out;
    for (auto& part : value) out += (out.empty() ? "" : "; ") + plain(part);
    return out;
}

std::string bold(const std::string& s) { return isatty(1) ? "\033[1m" + s + "\033[0m" : s; }

std::string field(const json& item, const char* name) { return plain(item["fields"].value(name, json())); }

void print_item_line(const json& item) {
    std::string who;
    const json authors = item["fields"].value("author", json::array());
    if (authors.is_array() && !authors.empty()) {
        who = plain(authors[0]).substr(0, plain(authors[0]).find(','));
        if (authors.size() > 1) who += " et al.";
    }
    const std::string year = field(item, "date").substr(0, 4);
    std::cout << bold(item["citekey"]) << "  " << (who.empty() ? "" : who + " ")
              << (year.empty() ? "" : "(" + year + ") ") << field(item, "title")
              << (item["files"].empty() ? "" : "  [" + std::to_string(item["files"].size()) + " files]")
              << "\n";
}

std::string collection_path(const json& collections, const std::string& id) {
    for (auto& c : collections)
        if (c["id"] == id)
            return (c.contains("parent") ? collection_path(collections, c["parent"]) + "/" : "") +
                   plain(c["name"]);
    return id;
}

void print_item(const json& item) {
    std::cout << bold(item["citekey"]) << "  " << plain(item["type"]) << "  " << plain(item["id"])
              << (item.value("trashed", false) ? "  (in the trash)" : "") << "\n";
    auto line = [](const std::string& name, const std::string& value) {
        if (!value.empty())
            std::cout << "  " << name << std::string(name.size() < 14 ? 14 - name.size() : 1, ' ') << value
                      << "\n";
    };
    for (auto name : {"title", "author", "date"}) line(name, field(item, name));
    for (auto& [name, value] : item["fields"].items())
        if (name != "title" && name != "author" && name != "date") line(name, plain(value));
    line("tags", plain(item["tags"]));
    if (!item["collections"].empty()) {
        const json all = engine().call("record.list", {{"kind", "collection"}});
        for (auto& id : item["collections"]) line("collection", collection_path(all, id));
    }
    for (auto& file : item["files"]) {
        const json& latest = file["versions"].back();
        line(file["role"] == "main" ? "file" : plain(file["role"]),
             plain(file["name"]) + "  (" + std::to_string((latest["size"].get<uint64_t>() + 1023) / 1024) +
                 " KB)");
    }
}

// Prints JSON if asked for it. Otherwise returns true and the caller prints something readable.
bool readable(const json& value) {
    if (as_json) std::cout << value.dump(2, ' ', false, json::error_handler_t::replace) << "\n";
    return !as_json;
}

// ---------- Input ----------

bool is_list(const std::string& name) {
    return name == "author" || name == "editor" || name == "fields" || name == "aliases";
}

Strings split(const std::string& s, const std::string& separator) {
    Strings out;
    for (size_t start = 0; start <= s.size();) {
        const size_t end = std::min(s.find(separator, start), s.size());
        if (end > start) out.push_back(s.substr(start, end - start));
        start = end + separator.size();
    }
    return out;
}

// "name=value". People are separated by " and ", other lists by commas. An empty value removes the field.
std::pair<std::string, json> assignment(const std::string& s) {
    const size_t at = s.find('=');
    if (at == s.npos || at == 0) throw Error("invalid", "expected NAME=VALUE: " + s);
    const std::string name = s.substr(0, at), value = s.substr(at + 1);
    if (value.empty()) return {name, nullptr};
    if (is_list(name)) return {name, split(value, name == "author" || name == "editor" ? " and " : ",")};
    return {name, value};
}

std::string joined(const Strings& words) {
    std::string out;
    for (auto& word : words) out += word + " ";
    return out;
}

bool is_item_property(const std::string& name) {
    return name == "type" || name == "citekey" || name == "library";
}

void edit(const std::string& kind, const std::string& ref, const Strings& assignments) {
    const json record = engine().call("record.get", {{"kind", kind}, {"id", ref}});
    json changes = json::array();
    for (auto& a : assignments) {
        auto [name, value] = assignment(a);
        const auto path =
            json::json_pointer() / (kind == "item" && !is_item_property(name) ? "fields" : name);
        const auto full = kind == "item" && !is_item_property(name) ? path / name : path;
        changes.push_back({{"path", full.to_string()},
                           {"old", record.contains(full) ? record[full] : json()},
                           {"new", value}});
    }
    const json saved =
        engine().call("record.edit", {{"kind", kind}, {"id", record["id"]}, {"changes", changes}});
    if (readable(saved) && kind == "item") print_item(saved);
}

void edit_list(const std::string& ref, const std::string& path, const json& add, const json& remove) {
    json changes = json::array();
    for (auto& value : add) changes.push_back({{"path", path}, {"add", value}});
    for (auto& value : remove) changes.push_back({{"path", path}, {"remove", value}});
    const json saved = engine().call("record.edit", {{"kind", "item"}, {"id", ref}, {"changes", changes}});
    if (readable(saved)) print_item(saved);
}

std::string library_id(const std::string& ref) {
    for (auto& library : engine().call("record.list", {{"kind", "library"}}))
        if (library["id"] == ref || library["name"] == ref) return library["id"];
    throw Error("not_found", "there is no library " + ref);
}

std::string collection_id(const std::string& library, const std::string& path, bool create = false) {
    return engine().call("collection.find", {{"library", library}, {"path", path}, {"create", create}})["id"];
}

json uploaded(const std::string& file, const char* role) {
    return {{"hash", engine().upload(file)}, {"name", fs::path(file).filename().string()}, {"role", role}};
}

// ---------- Commands ----------

struct AddOptions {
    Strings sources, collections, tags;
    std::string type, library = "main";
};

void add(const AddOptions& o) {
    json base{{"library", library_id(o.library)},
              {"tags", o.tags},
              {"collections", json::array()},
              {"fields", json::object()}};
    if (!o.type.empty()) base["type"] = o.type;
    Strings files, bibliographies;
    for (auto& source : o.sources) {
        if (fs::exists(source)) {
            (fs::path(source).extension() == ".bib" ? bibliographies : files).push_back(source);
        } else {
            if (source.find('=') == source.npos) throw Error("not_found", "there is no file " + source);
            auto [name, value] = assignment(source);
            (is_item_property(name) ? base[name] : base["fields"][name]) = value;
        }
    }
    if (files.size() > 1 && !base["fields"].empty())
        throw Error("invalid", "fields can be given for one file at a time");
    if (!bibliographies.empty() && !base["fields"].empty())
        throw Error("invalid", "fields cannot be given for a .bib file");
    for (auto& path : o.collections)
        base["collections"].push_back(collection_id(base["library"], path, true));

    json results = json::array();
    for (auto& file : bibliographies) {
        json defaults = base;
        defaults.erase("fields");
        results.push_back(
            engine().call("bibtex.import", {{"text", read_file(file)}, {"defaults", defaults}}));
        if (!as_json) {
            std::cout << file << ": added " << results.back()["added"].size() << " items\n";
            for (auto& problem : results.back()["problems"]) std::cout << "  " << plain(problem) << "\n";
        }
    }
    auto create = [&](const json& record, const json& attached) {
        results.push_back(
            engine().call("record.create", {{"kind", "item"}, {"record", record}, {"files", attached}}));
        if (!as_json) print_item_line(results.back());
    };
    for (auto& file : files) {
        json record = base;
        if (!record["fields"].contains("title")) record["fields"]["title"] = fs::path(file).stem().string();
        create(record, json::array({uploaded(file, "main")}));
    }
    if (files.empty() && bibliographies.empty()) {
        if (base["fields"].empty())
            throw Error("invalid", "nothing to add; give a file or fields such as title=\"...\"");
        create(base, json::array());
    }
    if (as_json) readable(results);
}

void get(const std::string& ref, const std::string& name, std::string target) {
    const json item = engine().call("record.get", {{"kind", "item"}, {"id", ref}});
    json found;
    for (auto& file : item["files"])
        if (found.is_null() && (name.empty() || file["name"] == name || file["id"] == name)) found = file;
    if (found.is_null())
        throw Error("not_found", name.empty() ? "this item has no files" : "this item has no file " + name);
    if (target.empty()) target = fs::path(plain(found["name"])).filename().string();
    if (fs::is_directory(target))
        target = (fs::path(target) / fs::path(plain(found["name"])).filename()).string();
    if (fs::exists(target)) throw Error("conflict", target + " already exists");
    engine().download(found["versions"].back()["hash"], target);
    std::cout << target << "\n";
}

void print_collections(const json& all, const std::string& library, const std::string& parent, int depth) {
    for (auto& c : all)
        if (c["library"] == library && c.value("parent", "") == parent) {
            std::cout << std::string(static_cast<size_t>(depth) * 2, ' ') << plain(c["name"]) << "\n";
            print_collections(all, library, c["id"], depth + 1);
        }
}

// Commands that every simple kind of record has: ls, set, rm and, if the ID is a name, add.
CLI::App* record_commands(CLI::App& app, const std::string& command, const std::string& kind,
                          const std::string& what, const std::function<void(const json&)>& print) {
    auto* group = app.add_subcommand(command, what);
    group->require_subcommand(1);
    group->add_subcommand("ls", "List them")->callback([=] {
        const json all = engine().call("record.list", {{"kind", kind}});
        if (readable(all))
            for (auto& record : all) print(record);
    });
    auto id = std::make_shared<std::string>();
    auto values = std::make_shared<Strings>();
    auto* set = group->add_subcommand("set", "Change NAME=VALUE...");
    set->add_option("id", *id)->required();
    set->add_option("values", *values)->required();
    set->callback([=] { edit(kind, *id, *values); });
    auto* remove = group->add_subcommand("rm", "Remove one");
    remove->add_option("id", *id)->required();
    remove->callback([=] { engine().call("record.remove", {{"kind", kind}, {"id", *id}}); });
    return group;
}

struct ConnectOptions {
    std::string host, socket;
    bool local = false;
};

void connect(const ConnectOptions& o) {
    const int choices = !o.host.empty() + !o.socket.empty() + o.local;
    if (choices > 1) throw Error("invalid", "choose one of HOST, --socket and --local");
    json connection = choices ? json::object() : saved_connection();
    if (!o.host.empty()) connection["ssh"] = o.host;
    if (!o.socket.empty()) connection["socket"] = fs::absolute(o.socket).string();
    if (!data_option.empty()) connection["data"] = data_option;
    const Client client(connection);  // only a connection that works is saved
    if (choices) save_connection(connection);
    std::cout << "Connected to " << plain(connection.value("ssh", connection.value("socket", "this machine")))
              << ", bibterm-engine " << plain(client.about()["version"]) << "\n";
}

[[noreturn]] void watch() {
    json seen = engine().call("changes.wait", {{"timeout", 0}});
    for (;;) {
        for (auto& c : seen["changes"]) {
            const std::string name = plain(c.value("name", c["id"]));
            if (as_json)
                std::cout << text(c) << std::endl;
            else
                std::cout << plain(c["time"]) << "  " << plain(c["device"]) << "  " << plain(c["kind"]) << " "
                          << name << (c.contains("name") ? "" : " removed") << std::endl;
        }
        seen = engine().call("changes.wait", {{"after", seen["last"]}, {"timeout", 3600}});
    }
}

void create_named(const std::string& kind, const std::string& id, json record) {
    if (!id.empty()) record["id"] = id;
    const json saved = engine().call("record.create", {{"kind", kind}, {"record", record}});
    if (readable(saved)) std::cout << plain(saved["id"]) << "\n";
}

void print_error(const Error& e) {
    std::cerr << "bibterm: " << e.what() << "\n";
    if (e.code == "conflict" && e.data.is_array())
        for (auto& c : e.data)
            std::cerr << "  " << plain(c["path"]) << "\n    now:   " << plain(c["current"])
                      << "\n    yours: " << plain(c["yours"]) << "\n";
}

}  // namespace

int main(int argc, char** argv) {
    CLI::App app{"bibterm: a bibliography and file manager", "bibterm"};
    app.fallthrough();  // --json and --data may also come after the command
    app.set_version_flag("--version", BIBTERM_VERSION);
    app.require_subcommand(1);
    app.add_option("--data", data_option, "Data folder on the engine's machine");
    app.add_flag("--json", as_json, "Print JSON, for scripts");

    std::string item, name, other, target;
    Strings values, removed;

    ConnectOptions connecting;
    auto* c =
        app.add_subcommand("connect", "Choose the engine to use; without arguments, test the connection");
    c->add_option("host", connecting.host, "Another machine, as in: ssh HOST");
    c->add_option("--socket", connecting.socket, "A Unix socket, such as one forwarded with ssh -L");
    c->add_flag("--local", connecting.local, "This machine");
    c->callback([&] { connect(connecting); });

    AddOptions adding;
    c = app.add_subcommand("add", "Add files, .bib files or an item given as NAME=VALUE...");
    c->add_option("sources", adding.sources, "Files, or fields such as title=\"...\"")->required();
    c->add_option("--type", adding.type, "Item type; see: bibterm type ls");
    c->add_option("--lib", adding.library, "Library");
    c->add_option("--to", adding.collections, "Collection path such as HPC/GPU; created if missing")
        ->expected(1)
        ->take_all();
    c->add_option("--tag", adding.tags, "Tag")->expected(1)->take_all();
    c->callback([&] { add(adding); });

    std::string sort = "-added";
    int limit = 50;
    c = app.add_subcommand("search",
                           "Search, e.g.: sparse author:davis year:2015.. -tag:read 'in:\"My papers/GPU\"'")
            ->alias("ls");
    c->add_option("query", values);
    c->add_option("--sort", sort,
                  "title, author, date, added, modified, citekey or type; - in front reverses");
    c->add_option("--limit", limit, "Show at most this many; -1 for all");
    c->callback([&] {
        const json found =
            engine().call("item.search", {{"query", joined(values)}, {"sort", sort}, {"limit", limit}});
        if (!readable(found)) return;
        for (auto& i : found["items"]) print_item_line(i);
        if (found["total"] > found["items"].size())
            std::cout << "... " << found["total"] << " in total; see --limit\n";
    });

    c = app.add_subcommand("count", "Count items per tag, type, year, library, collection or field");
    c->add_option("by", name)->required();
    c->add_option("query", values);
    c->callback([&] {
        const json counts = engine().call("item.count", {{"by", name}, {"query", joined(values)}});
        if (readable(counts))
            for (auto& entry : counts) std::cout << entry["count"] << "\t" << plain(entry["value"]) << "\n";
    });

    auto item_command = [&](const char* command, const char* what) {
        auto* sub = app.add_subcommand(command, what);
        sub->add_option("item", item, "Citation key, or the start of an ID")->required();
        return sub;
    };
    item_command("show", "Show an item")->callback([&] {
        const json record = engine().call("record.get", {{"kind", "item"}, {"id", item}});
        if (readable(record)) print_item(record);
    });
    c = item_command("set", "Change fields: NAME=VALUE...; an empty value removes the field");
    c->add_option("values", values)->required();
    c->callback([&] { edit("item", item, values); });
    c = item_command("tag", "Add tags, or remove them with --rm");
    c->add_option("tags", values);
    c->add_option("--rm", removed)->expected(1)->take_all();
    c->callback([&] { edit_list(item, "/tags", values, removed); });
    c = item_command("attach", "Attach files to an item");
    c->add_option("files", values)->required()->check(CLI::ExistingFile);
    c->callback([&] {
        json saved;
        for (auto& file : values)
            saved = engine().call("file.add", {{"item", item}, {"file", uploaded(file, "attachment")}});
        if (readable(saved)) print_item(saved);
    });
    c = item_command("get", "Copy a file of an item to this machine");
    c->add_option("file", name, "File name; the first file if left out");
    c->add_option("-o,--output", target, "Where to put it");
    c->callback([&] { get(item, name, target); });
    c = item_command("rm", "Move an item to the trash");
    bool forever = false;
    c->add_flag("--forever", forever, "Remove it entirely; undo still works until prune");
    c->callback([&] {
        if (forever)
            engine().call("record.remove", {{"kind", "item"}, {"id", item}});
        else
            engine().call(
                "record.edit",
                {{"kind", "item"}, {"id", item}, {"changes", {{{"path", "/trashed"}, {"new", true}}}}});
    });
    item_command("undo", "Undo the last change to an item; a second time brings it back")->callback([&] {
        const json record = engine().call("record.undo", {{"kind", "item"}, {"id", item}});
        if (readable(record)) print_item(record);
    });
    item_command("history", "Show all changes to an item")->callback([&] {
        const json changes = engine().call("record.history", {{"kind", "item"}, {"id", item}});
        if (!readable(changes)) return;
        json before = json::object();
        for (auto& change : changes) {
            std::cout << plain(change["time"]) << "  " << plain(change["device"]) << "\n";
            const json after = change["record"].is_null() ? json::object() : change["record"];
            for (auto& step : json::diff(before, after))
                if (step["path"] != "/rev" && step["path"] != "/modified" && step["path"] != "")
                    std::cout << "  " << plain(step["op"]) << " " << plain(step["path"]) << "  "
                              << plain(step.value("value", json())).substr(0, 200) << "\n";
            if (change["record"].is_null()) std::cout << "  removed\n";
            before = after;
        }
    });

    auto print_named = [](const json& r) {
        std::cout << bold(r["id"]) << "  " << plain(r.value("name", r.value("query", json()))) << "\n";
    };
    auto* group = record_commands(app, "lib", "library", "Libraries", print_named);
    c = group->add_subcommand("add", "Add a library");
    c->add_option("name", name)->required();
    c->callback([&] { create_named("library", "", {{"name", name}}); });

    group = record_commands(app, "type", "type", "Item types", print_named);
    c = group->add_subcommand(
        "add", "Add a type, e.g.: poster name=Poster extends=presentation fields=session,board");
    c->add_option("id", item)->required();
    c->add_option("values", values)->required();
    c->callback([&] {
        json record = json::object();
        for (auto& v : values) record.emplace(assignment(v).first, assignment(v).second);
        create_named("type", item, record);
    });
    c = group->add_subcommand("show", "Show a type with everything it inherits");
    c->add_option("id", item)->required();
    c->callback([&] {
        const json type = engine().call("type.get", {{"id", item}});
        if (readable(type))
            for (auto& [key, value] : type.items()) std::cout << key << ": " << plain(value) << "\n";
    });

    group =
        record_commands(app, "saved", "search", "Saved searches; use one as @NAME in a query", print_named);
    c = group->add_subcommand("add", "Save a search");
    c->add_option("name", name)->required();
    c->add_option("query", other)->required();
    c->callback([&] { create_named("search", name, {{"query", other}}); });

    std::string library = "main";
    group = app.add_subcommand("coll", "Collections, nested with /")->require_subcommand(1);
    group->add_option("--lib", library, "Library");
    group->fallthrough();
    group->add_subcommand("ls", "Show the tree")->callback([&] {
        const json all = engine().call("record.list", {{"kind", "collection"}});
        if (readable(all)) print_collections(all, library_id(library), "", 0);
    });
    auto collection_command = [&](const char* command, const char* what) {
        auto* sub = group->add_subcommand(command, what);
        sub->add_option("path", name, "e.g. HPC/GPU")->required();
        return sub;
    };
    collection_command("add", "Create a collection and those above it")->callback([&] {
        collection_id(library_id(library), name, true);
    });
    collection_command("rm", "Remove a collection; its items stay in the library")->callback([&] {
        engine().call("record.remove",
                      {{"kind", "collection"}, {"id", collection_id(library_id(library), name)}});
    });
    c = collection_command("mv", "Rename or move a collection to a new path");
    c->add_option("target", other)->required();
    c->callback([&] {
        const std::string lib = library_id(library), id = collection_id(lib, name);
        const json record = engine().call("record.get", {{"kind", "collection"}, {"id", id}});
        const size_t slash = other.rfind('/');
        const json parent =
            slash == other.npos ? json() : json(collection_id(lib, other.substr(0, slash), true));
        engine().call("record.edit",
                      {{"kind", "collection"},
                       {"id", id},
                       {"changes",
                        {{{"path", "/name"},
                          {"old", record["name"]},
                          {"new", slash == other.npos ? other : other.substr(slash + 1)}},
                         {{"path", "/parent"}, {"old", record.value("parent", json())}, {"new", parent}}}}});
    });
    for (bool put : {true, false}) {
        c = collection_command(put ? "put" : "drop",
                               put ? "Put items into a collection" : "Take items out of a collection");
        c->add_option("items", values)->required();
        c->callback([&, put] {
            const json ids = json::array({collection_id(library_id(library), name, put)});
            for (auto& ref : values)
                edit_list(ref, "/collections", put ? ids : json::array(), put ? json::array() : ids);
        });
    }

    group = app.add_subcommand("config", "Settings, stored with your data")->require_subcommand(1);
    group->add_subcommand("ls", "Show them")->callback([&] {
        std::cout << engine().call("record.get", {{"kind", "setting"}, {"id", "main"}}).dump(2) << "\n";
    });
    c = group->add_subcommand("set", "Change NAME=VALUE...");
    c->add_option("values", values)->required();
    c->callback([&] { edit("setting", "main", values); });

    c = app.add_subcommand("bib", "Export BibTeX for everything a search finds");
    c->add_option("query", values);
    c->add_option("-o,--output", target, "File to write");
    c->callback([&] {
        const std::string bibtex = engine().call("bibtex.export", {{"query", joined(values)}});
        if (target.empty())
            std::cout << bibtex;
        else
            write_file(fs::absolute(target), bibtex);
    });

    bool repair = false;
    int exit_code = 0;
    c = app.add_subcommand("check", "Look for damaged or missing data");
    c->add_flag("--repair", repair, "Repair what can be repaired from the second copy");
    c->callback([&] {
        const json result = engine().call("check", {{"repair", repair}});
        for (auto& p : result["problems"]) exit_code |= !p["repaired"].get<bool>();
        if (!readable(result)) return;
        for (auto& p : result["problems"])
            std::cout << (p["repaired"] ? "repaired: " : "problem: ") << plain(p["problem"]) << "\n";
        if (!result.contains("items")) return;
        std::cout << "Checked " << result["items"] << " items and " << result["files"] << " files: "
                  << (result["problems"].empty() ? "all good"
                                                 : std::to_string(result["problems"].size()) + " problems")
                  << "\n";
    });
    app.add_subcommand("watch", "Show what any client changes, as it happens")->callback(watch);
    app.add_subcommand("reindex", "Rebuild the search index")->callback([&] { engine().call("reindex"); });

    // A word such as -tag:read belongs to the query. The space keeps it from being taken for an option.
    Strings arguments;
    for (int i = argc - 1; i > 0; --i) {
        const std::string argument = argv[i];
        const bool negated = argument.size() > 2 && argument[0] == '-' && argument[1] != '-';
        arguments.push_back((negated ? " " : "") + argument);
    }
    try {
        app.parse(arguments);
        return exit_code;
    } catch (const CLI::ParseError& e) {
        return app.exit(e);
    } catch (const Error& e) {
        print_error(e);
    } catch (const std::exception& e) {
        std::cerr << "bibterm: " << e.what() << "\n";
    }
    return 1;
}
