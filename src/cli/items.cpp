// Commands for items: adding, searching, showing and editing.

#include <unistd.h>

#include <algorithm>
#include <iomanip>
#include <map>
#include <sstream>

#include "cli/common.hpp"
#include "client/citations.hpp"
#include "client/importing.hpp"

namespace bt {

namespace {

struct AddOptions {
    Strings sources, collections, tags;
    std::string type, library = "main";
    bool again = false;
};

void print_suggestions(const json& item) {
    if (!item.contains("lookup")) return;
    const std::string status = plain(item["lookup"]["status"]), key = plain(item["citekey"]);
    int number = 0;
    for (auto& s : item["lookup"]["suggestions"]) {
        std::cout << "  " << ++number << ". " << colored(headline({{"fields", s}, {"type", s["type"]}}))
                  << "\n     " << plain(s["id"]) << "\n";
    }
    std::cout << (status == "retry" ? "  A service did not answer. This is tried again in the background.\n"
                  : number ? "  If one of these is right: bibterm accept " + key +
                                 " NUMBER. If none is: bibterm accept " + key + " none\n"
                           : "  Nothing similar was found. If you know its DOI or ISBN: bibterm accept " +
                                 key + " DOI\n");
}

const char* const kMerged = "You had this already. The file is there now:\n";

void print_import(const std::string& name, const json& result) {
    static const std::map<std::string, std::string> meaning{
        {"found", ""},
        {"added", ""},
        {"attached", "This item was already there and now has the file: "},
        {"exists", "Already there (see --again): "},
        {"unsure", "Added, but is it one of these? "},
        {"unknown", "Added without details: "},
        {"retry", "Added without details for now: "}};
    if (result["status"] != "found" && result["status"] != "added") std::cout << name << ": ";
    std::cout << meaning.at(result["status"]);
    print_item_line(result["item"]);
    print_suggestions(result["item"]);
}

void add(const AddOptions& o) {
    json base{{"library", library_id(o.library)},
              {"tags", o.tags},
              {"collections", json::array()},
              {"fields", json::object()}};
    if (!o.type.empty()) base["type"] = o.type;
    Strings files, bibliographies, ids;
    for (auto& source : o.sources) {
        std::error_code no_file;  // such as a long abstract, which cannot be a file name
        if (fs::is_directory(source, no_file)) {
            const FoundFiles found = pdfs_in(source);
            if (found.pdfs.empty()) throw Error("not_found", "there is no PDF in " + source);
            if (!as_json)
                std::cerr << "Found " << found.pdfs.size() << " PDFs in " << source
                          << (found.others ? "; other files, left out: " + std::to_string(found.others) : "")
                          << "\n";
            for (auto& file : found.pdfs) files.push_back(file.string());
        } else if (fs::exists(source, no_file)) {
            (fs::path(source).extension() == ".bib" ? bibliographies : files).push_back(source);
        } else {
            if (source.find('=') == source.npos || source.starts_with("http")) {
                ids.push_back(source);  // or a mistyped file name; the engine can tell
                continue;
            }
            auto [name, value] = assignment(source);
            (is_item_property(name) ? base[name] : base["fields"][name]) = value;
        }
    }
    if (files.size() + ids.size() > 1 && !base["fields"].empty())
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
    Imports imports(base, o.again);
    const bool several = files.size() + ids.size() > 1;
    auto import = [&](const std::string& name, const std::function<json()>& call) {
        const bool tell = isatty(2) && !as_json;
        const std::string place =
            several ? std::to_string(results.size() + imports.failed.size() + 1) + " of " +
                          std::to_string(files.size() + ids.size() + bibliographies.size()) + ": "
                    : "";
        if (tell) std::cerr << "Looking up " << place << name << " …" << std::flush;
        const auto clear = [&] { std::cerr << (tell ? "\r\033[K" : "") << std::flush; };
        try {
            results.push_back(call());
            clear();
            if (!as_json) print_import(name, results.back());
        } catch (const Error& e) {
            clear();
            if (!several || e.code == "unreachable") throw;
            std::cerr << name << ": " << e.what() << "\n";  // the others may still work
            imports.add_failed(name, e.what());
        }
    };
    for (auto& id : ids)
        import(id, [&] {
            return engine().call("item.import",
                                 {{"source", {{"id", id}}}, {"defaults", base}, {"again", o.again}});
        });
    for (auto& file : files) import(file, [&] { return imports.add(engine(), file); });
    if (!as_json && files.size() > 1) {
        std::cout << "\n" << imports.summary() << "\n";
        if (imports.unclear() > 0) std::cout << "To see what is not identified: bibterm ls is:unsure\n";
    }
    if (files.empty() && bibliographies.empty() && ids.empty()) {
        if (base["fields"].empty())
            throw Error("invalid", "nothing to add; give a file, a DOI, or fields such as title=\"...\"");
        results.push_back(engine().call("record.create", {{"kind", "item"}, {"record", base}}));
        if (!as_json) print_item_line(results.back());
    }
    if (as_json) readable(results);
    if (!imports.failed.empty()) throw Error("failed", "not everything was added");
}

// "1 3-5" or "all", as positions in a list of this size.
std::vector<size_t> chosen(const std::string& answer, size_t size) {
    std::vector<size_t> out;
    std::istringstream words(answer);
    for (std::string word; words >> word;) {
        const size_t dash = word.find('-');
        size_t first = 1, last = size;
        if (word != "all") {
            if (word.find_first_not_of("0123456789-") != word.npos || dash == 0 || word.size() > 9)
                throw Error("invalid", "expected numbers such as 1 3-5, or all: " + word);
            first = std::stoul(word);
            last = dash == word.npos ? first : std::strtoul(word.c_str() + dash + 1, nullptr, 10);
        }
        if (first < 1 || last < first || last > size) throw Error("invalid", "there is no " + word);
        for (size_t i = first; i <= last; ++i)
            if (std::find(out.begin(), out.end(), i - 1) == out.end()) out.push_back(i - 1);
    }
    return out;
}

struct CitationOptions {
    std::string direction, item, collection, library = "main", sort = "-date";
    Strings words;
    size_t limit = 50;
    bool all = false;
};

void show_citations(const CitationOptions& o) {
    json wanted{{"id", o.item}, {"direction", o.direction}, {"query", joined(o.words)}, {"sort", o.sort}};
    json collections = json::array();
    if (!o.collection.empty()) {
        wanted["collection"] = collection_id(library_id(o.library), o.collection, true);
        collections.push_back(wanted["collection"]);
    }
    Citations citations(wanted);
    json works = json::array();
    while (works.size() < o.limit && citations.more())
        for (auto& work : citations.next(engine()))
            if (works.size() < o.limit) works.push_back(work);
    if (readable(works)) {
        size_t number = 0;
        for (auto& work : works)
            std::cout << std::setw(4) << ++number << ". " << colored(headline(work["record"])) << "\n      "
                      << work_details(work) << "\n";
        std::cout << works.size() << " shown of " << citations.total;
        if (citations.partial) std::cout << ", sorted from the newest 1,000";
        if (citations.left_out) std::cout << "; left out " << citations.left_out << " that are here already";
        std::cout << "\n";
    }
    std::string answer = o.all ? "all" : "";
    if (answer.empty() && !works.empty() && !as_json && isatty(0) && isatty(1)) {
        std::cerr << "Add which ones" << (o.collection.empty() ? "" : " to " + o.collection)
                  << "? Such as 1 3-5, or all; Enter for none: ";
        std::getline(std::cin, answer);
    }
    for (const size_t i : chosen(answer, works.size())) {
        const json result = add_work(engine(), works[i], library_id(o.library), collections);
        if (!as_json) print_import(plain(works[i]["id"]), result);
    }
}

}  // namespace

void add_item_commands(CLI::App& app) {
    static std::string item, name, target;
    static Strings values, removed;

    static AddOptions adding;
    auto* c = app.add_subcommand("add",
                                 "Add PDFs and other files, folders of PDFs, a DOI, arXiv ID or ISBN, .bib "
                                 "files, or an item given as NAME=VALUE...");
    c->add_option("sources", adding.sources,
                  "What to add; fields such as title=\"...\" win over what is found")
        ->required();
    c->add_option("--type", adding.type, "Item type; see: bibterm type ls");
    c->add_option("--lib", adding.library, "Library");
    c->add_option("--to", adding.collections, "Collection path such as HPC/GPU; created if missing")
        ->expected(1)
        ->take_all();
    c->add_option("--tag", adding.tags, "Tag")->expected(1)->take_all();
    c->add_flag("--again", adding.again, "Add it even if it is already there");
    c->callback([] { add(adding); });

    static std::string sort = "-added";
    static int limit = 50;
    c = app.add_subcommand("search",
                           "Search, e.g.: sparse author:davis year:2015.. -tag:read 'in:\"My papers/GPU\"'")
            ->alias("ls");
    c->add_option("query", values);
    c->add_option("--sort", sort,
                  "title, author, date, journal, type, citekey, added or modified; - in front reverses");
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
        if (!readable(record)) return;
        print_item(record);
        print_suggestions(record);
    });
    item_command("lookup", "Look an item up again, by its DOI, its PDF or its title")->callback([] {
        const json result = engine().call("item.lookup", {{"id", item}});
        if (!readable(result)) return;
        if (result["status"] == "attached") std::cout << kMerged;
        print_item(result["item"]);
        print_suggestions(result["item"]);
    });
    c = item_command("accept",
                     "Say what an item is: the number of a suggestion, a DOI, arXiv ID, ISBN, or none");
    c->add_option("choice", name)->required();
    c->callback([] {
        const json record = item_record(item);
        const json suggestions = record.value("lookup", json::object()).value("suggestions", json::array());
        if (name == "none")
            name.clear();
        else if (name.size() < 3 && name.find_first_not_of("0123456789") == name.npos) {
            const size_t number = std::stoul(name);
            if (number < 1 || number > suggestions.size())
                throw Error("invalid", "there is no suggestion " + name);
            name = suggestions[number - 1]["id"];
        }
        const json saved = engine().call("item.accept", {{"id", record["id"]}, {"suggestion", name}});
        if (!readable(saved)) return;
        if (saved["id"] != record["id"]) std::cout << kMerged;
        print_item(saved);
    });
    app.add_subcommand("duplicates", "List items that seem to be the same work")->callback([] {
        const json groups = engine().call("item.duplicates");
        if (!readable(groups)) return;
        for (auto& group : groups) {
            std::cout << "Same " << plain(group["reason"]) << ":\n";
            for (auto& i : group["items"]) {
                std::cout << "  ";
                print_item_line(i);
            }
        }
        if (!groups.empty()) std::cout << "To make one item of two: bibterm merge ITEM INTO\n";
    });
    c = item_command("merge", "Make one item of two: its files, tags and what the other one lacks go there");
    c->add_option("into", name, "The item that stays. The first one goes into the trash")->required();
    c->callback([] {
        const json saved = engine().call("item.merge", {{"id", item}, {"into", name}});
        if (readable(saved)) print_item(saved);
    });
    static CitationOptions citing;
    for (const char* direction : {"citing", "cited"}) {
        const bool forward = direction == std::string("citing");
        c = app.add_subcommand(forward ? "citing" : "references",
                               forward ? "List works that cite an item, newest first, and add some of them"
                                       : "List the works an item cites, and add some of them");
        c->add_option("item", citing.item, "Citation key, or the start of an ID")->required();
        c->add_option("words", citing.words, "Only works with these words in their title or abstract");
        c->add_option("--to", citing.collection,
                      "Leave out what this collection has, and add to it; without it, the library counts");
        c->add_option("--lib", citing.library, "Library");
        c->add_option("--sort", citing.sort, "date, cited, title, author or journal; - in front reverses");
        c->add_option("--limit", citing.limit, "Show at most this many");
        c->add_flag("--all", citing.all, "Add all that are shown, without asking");
        c->footer(
            "From openalex.org. A free key from openalex.org/settings/api-key in the variable\n"
            "OPENALEX_API_KEY allows more requests a day.");
        c->callback([direction] {
            citing.direction = direction;
            show_citations(citing);
        });
    }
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
            std::cout << local_time(plain(change["time"])) << "  " << plain(change["device"]) << "\n";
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
    static bool as_csl;
    c->add_flag("--csl", as_csl, "CSL-JSON instead, for word processors and citation tools");
    c->add_option("-o,--output", target, "File to write");
    c->callback([] {
        const json query{{"query", joined(values)}};
        const std::string out = as_csl ? engine().call("csl.export", query).dump(2) + "\n"
                                       : engine().call("bibtex.export", query).get<std::string>();
        if (target.empty())
            std::cout << out;
        else
            write_file(fs::absolute(target), out);
    });
}

}  // namespace bt
