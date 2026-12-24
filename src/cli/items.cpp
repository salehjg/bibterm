// Commands for items: adding, searching, showing and editing.

#include "cli/common.hpp"

namespace bt {

namespace {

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

}  // namespace

void add_item_commands(CLI::App& app) {
    static std::string item, name, target;
    static Strings values, removed;

    static AddOptions adding;
    auto* c = app.add_subcommand("add", "Add files, .bib files or an item given as NAME=VALUE...");
    c->add_option("sources", adding.sources, "Files, or fields such as title=\"...\"")->required();
    c->add_option("--type", adding.type, "Item type; see: bibterm type ls");
    c->add_option("--lib", adding.library, "Library");
    c->add_option("--to", adding.collections, "Collection path such as HPC/GPU; created if missing")
        ->expected(1)
        ->take_all();
    c->add_option("--tag", adding.tags, "Tag")->expected(1)->take_all();
    c->callback([] { add(adding); });

    static std::string sort = "-added";
    static int limit = 50;
    c = app.add_subcommand("search",
                           "Search, e.g.: sparse author:davis year:2015.. -tag:read 'in:\"My papers/GPU\"'")
            ->alias("ls");
    c->add_option("query", values);
    c->add_option("--sort", sort,
                  "title, author, date, added, modified, citekey or type; - in front reverses");
    c->add_option("--limit", limit, "Show at most this many; -1 for all");
    c->callback([] {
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
    c->callback([] {
        const json counts = engine().call("item.count", {{"by", name}, {"query", joined(values)}});
        if (readable(counts))
            for (auto& entry : counts) std::cout << entry["count"] << "\t" << plain(entry["value"]) << "\n";
    });

    auto item_command = [&](const char* command, const char* what) {
        auto* sub = app.add_subcommand(command, what);
        sub->add_option("item", item, "Citation key, or the start of an ID")->required();
        return sub;
    };
    item_command("show", "Show an item")->callback([] {
        const json record = engine().call("record.get", {{"kind", "item"}, {"id", item}});
        if (readable(record)) print_item(record);
    });
    c = item_command("set", "Change fields: NAME=VALUE...; an empty value removes the field");
    c->add_option("values", values)->required();
    c->callback([] { edit("item", item, values); });
    c = item_command("tag", "Add tags, or remove them with --rm");
    c->add_option("tags", values);
    c->add_option("--rm", removed)->expected(1)->take_all();
    c->callback([] { edit_list(item, "/tags", values, removed); });
    c = item_command("rm", "Move an item to the trash");
    static bool forever = false;
    c->add_flag("--forever", forever, "Remove it entirely; undo still works until prune");
    c->callback([] {
        if (forever)
            engine().call("record.remove", {{"kind", "item"}, {"id", item}});
        else
            engine().call(
                "record.edit",
                {{"kind", "item"}, {"id", item}, {"changes", {{{"path", "/trashed"}, {"new", true}}}}});
    });
    item_command("undo", "Undo the last change to an item; a second time brings it back")->callback([] {
        const json record = engine().call("record.undo", {{"kind", "item"}, {"id", item}});
        if (readable(record)) print_item(record);
    });
    item_command("history", "Show all changes to an item")->callback([] {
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

    c = app.add_subcommand("bib", "Export BibTeX for everything a search finds");
    c->add_option("query", values);
    c->add_option("-o,--output", target, "File to write");
    c->callback([] {
        const std::string bibtex = engine().call("bibtex.export", {{"query", joined(values)}});
        if (target.empty())
            std::cout << bibtex;
        else
            write_file(fs::absolute(target), bibtex);
    });
}

}  // namespace bt
