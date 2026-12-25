// Commands for the other records: libraries, types, collections, saved searches and settings.

#include <cstdlib>
#include <cstring>

#include "cli/common.hpp"

namespace bt {
namespace {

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

void create_named(const std::string& kind, const std::string& id, json record) {
    if (!id.empty()) record["id"] = id;
    const json saved = engine().call("record.create", {{"kind", kind}, {"record", record}});
    if (readable(saved)) std::cout << plain(saved["id"]) << "\n";
}

}  // namespace

void add_record_commands(CLI::App& app) {
    static std::string item, name, other;
    static Strings values;

    auto print_named = [](const json& r) {
        std::cout << bold(r["id"]) << "  " << plain(r.value("name", r.value("query", json()))) << "\n";
    };
    auto* group = record_commands(app, "lib", "library", "Libraries", print_named);
    auto* c = group->add_subcommand("add", "Add a library");
    c->add_option("name", name)->required();
    c->callback([] { create_named("library", "", {{"name", name}}); });

    group = record_commands(app, "type", "type", "Item types", print_named);
    c = group->add_subcommand(
        "add", "Add a type, e.g.: poster name=Poster extends=presentation fields=session,board");
    c->add_option("id", item)->required();
    c->add_option("values", values)->required();
    c->callback([] {
        json record = json::object();
        for (auto& v : values) record.emplace(assignment(v).first, assignment(v).second);
        create_named("type", item, record);
    });
    c = group->add_subcommand("show", "Show a type with everything it inherits");
    c->add_option("id", item)->required();
    c->callback([] {
        const json type = engine().call("type.get", {{"id", item}});
        if (readable(type))
            for (auto& [key, value] : type.items()) std::cout << key << ": " << plain(value) << "\n";
    });

    group =
        record_commands(app, "saved", "search", "Saved searches; use one as @NAME in a query", print_named);
    c = group->add_subcommand("add", "Save a search");
    c->add_option("name", name)->required();
    c->add_option("query", other)->required();
    c->callback([] { create_named("search", name, {{"query", other}}); });

    static std::string library = "main";
    group = app.add_subcommand("coll", "Collections, nested with /")->require_subcommand(1);
    group->add_option("--lib", library, "Library");
    group->fallthrough();
    group->add_subcommand("ls", "Show the tree")->callback([] {
        const json tree = engine().call("collection.tree", {{"library", library_id(library)}});
        if (!readable(tree)) return;
        for (auto& c : tree)
            std::cout << std::string(c["depth"].get<size_t>() * 2, ' ') << plain(c["name"]) << "  "
                      << c["count"] << "\n";
    });
    auto collection_command = [&](const char* command, const char* what) {
        auto* sub = group->add_subcommand(command, what);
        sub->add_option("path", name, "e.g. HPC/GPU")->required();
        return sub;
    };
    collection_command("add", "Create a collection and those above it")->callback([] {
        collection_id(library_id(library), name, true);
    });
    collection_command("rm", "Remove a collection; its items stay in the library")->callback([] {
        engine().call("record.remove",
                      {{"kind", "collection"}, {"id", collection_id(library_id(library), name)}});
    });
    c = collection_command("mv", "Rename or move a collection to a new path");
    c->add_option("target", other)->required();
    c->callback([] {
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
        c->callback([put] {
            const json ids = json::array({collection_id(library_id(library), name, put)});
            for (auto& ref : values)
                edit_list(ref, "/collections", put ? ids : json::array(), put ? json::array() : ids);
        });
    }

    group = app.add_subcommand("config", "Settings, stored with your data")->require_subcommand(1);
    group->add_subcommand("ls", "Show them")->callback([] {
        const json all = engine().call("setting.list");
        if (!readable(all)) return;
        for (auto& s : all) {
            const bool own = !s["value"].is_null();
            std::string value = plain(own ? s["value"] : s.value("default", json("")));
            std::ranges::replace(value, '\n', ' ');
            if (value.size() > 60) value = value.substr(0, value.find(' ', 50)) + " …";
            std::cout << bold(plain(s["name"])) << " = " << value
                      << (own || value.empty() ? "" : "  (default)") << "\n    " << plain(s["help"]) << "\n";
        }
    });
    c = group->add_subcommand("set", "Change NAME=VALUE...");
    c->add_option("values", values)->required();
    c->callback([] {
        // The shell may have replaced ~ by the home folder, which can be another one where the engine is.
        const char* home = std::getenv("HOME");
        for (auto& value : values)
            if (const size_t at = value.find('=') + 1;
                home && *home && value.compare(at, strlen(home) + 1, home + std::string("/")) == 0)
                value.replace(at, strlen(home), "~");
        edit("setting", "main", values);
    });
}

}  // namespace bt
