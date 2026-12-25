// What the command palette offers besides the actions that have a key.

#include "client/display.hpp"
#include "client/editing.hpp"
#include "client/library.hpp"
#include "tui/pages.hpp"
#include "tui/places.hpp"

namespace bt {

// As one argument for the shell.
static std::string quoted(const std::string& s) {
    std::string out = "'";
    for (const char c : s) out += c == '\'' ? "'\\''" : std::string(1, c);
    return out + "'";
}

std::vector<Choice> App::commands() {
    const std::string no_item = items_->current() ? "" : "there is no item here";
    std::vector<Choice> out;
    auto add = [&](const std::string& name, const std::string& help, const std::string& also, Done run,
                   const std::string& why_not = "") {
        out.push_back({name, help, "", also, why_not, std::move(run)});
    };
    // These print something, and Enter comes back from that.
    auto command = [this](const std::string& line) { return [this, line] { run_command(line); }; };
    auto asked = [this](const std::string& label, const std::string& text, const std::string& before,
                        const std::string& after = "") {
        return [this, label, text, before, after] {
            prompt(
                label, text,
                [this, before, after](const std::string& typed) {
                    if (!typed.empty()) run_command(before + quoted(expanded(typed)) + after);
                },
                paths);
        };
    };

    add("Ask a question", "Answered from your library by a language model, with the pages",
        "ai llm chat answer", [this] {
            prompt("Question", "", [this](const std::string& q) {
                if (!q.empty()) run_command("ai ask " + quoted(q));
            });
        });
    add("Find passages", "By meaning, in all your documents", "ai semantic text search", [this] {
        prompt("What about", "", [this](const std::string& q) {
            if (!q.empty()) run_command("ai search " + quoted(q));
        });
    });
    add("Summarize item", "With a language model; it asks whether to keep it", "ai summary abstract",
        command("ai summary %"), no_item);
    add("Suggest tags", "With a language model; it asks whether to add them", "ai keywords",
        command("ai tags %"), no_item);
    add("Find duplicates", "Items that seem to be the same work", "double twice same", command("duplicates"));
    add("History of item", "Every change to it, when and from which device", "log changes",
        command("history %"), no_item);
    add("Versions and conflicts", "Of the files of this item", "resolve merge", command("versions %"),
        no_item);
    add("Show BibTeX", "Of this item", "latex cite entry", command("bib 'key:%'"), no_item);

    const std::string query = quoted(items_->full_query());
    add("Export BibTeX", "All items of the present list, into a .bib file", "latex save bibliography",
        asked("Write the .bib file", "~/references.bib", "bib " + query + " -o "));
    add("Export files", "All items of the present list, as folders with readable names",
        "copy save tree folders", asked("Export into the folder", "~/", "export ", " " + query));
    add("Import BibTeX file", "All entries of a .bib file, into the present collection",
        "latex jabref bib load", [this] {
            prompt("The .bib file", "~/", [this](const std::string& path) { items_->add(path); }, paths);
        });
    for (const std::string program : {"Zotero", "Papis"}) {
        const std::string line = "migrate " + lower(program) + " ";
        add("Import from " + program, "A whole library. First it shows what would be taken over",
            "migrate take over move", [this, program, line] {
                prompt(
                    "Folder of " + program, program == "Zotero" ? "~/Zotero/" : "~/",
                    [this, line](const std::string& folder) {
                        if (folder.empty()) return;
                        run_command(line + quoted(expanded(folder)) + " --dry-run");
                        ask("Take all this over?",
                            [this, line, folder] { run_command(line + quoted(expanded(folder))); });
                    },
                    paths);
            });
    }

    add(
        "Save this search", "It then has a place on the left", "keep filter bookmark",
        [this] {
            prompt("Name of the search", "", [this, query = items_->query()](const std::string& name) {
                if (!name.empty()) create("search", {{"id", lower(name)}, {"query", query}});
            });
        },
        items_->query().empty() ? "nothing is searched for in the list of items" : "");
    add("New library", "With collections and items of its own", "add create", [this] {
        prompt("Name of the library", "", [this](const std::string& name) {
            if (!name.empty()) create("library", {{"name", name}});
        });
    });
    add("Settings", "Everything that can be set, with explanations",
        "preferences options configuration ocr language model",
        [this] { open(std::make_shared<Settings>(*this)); });
    add("Data and backups", "Where the data is, how large it is, and what can be done with it",
        "location folder directory path size library", [this] { open(data_page(*this)); });
    for (auto& choice : library_commands()) out.push_back(std::move(choice));
    add("Test the language model", "And the one for searching by meaning", "ai llm embedding server check",
        [this] {
            work_slowly("Testing the language model", [this](Client& client) -> Done {
                const json status = client.call("ai.status");
                std::string message;
                bool good = true;
                for (auto [kind, name] :
                     {std::pair{"ai", "Language model"}, {"embedding", "Search by meaning"}}) {
                    const json& server = status[kind];
                    const bool works = server.is_object() && server["works"];
                    good = good && (server.is_null() || works);
                    message += std::string(message.empty() ? "" : ". ") + name + ": " +
                               (server.is_null() ? "not set up"
                                : works          ? "works"
                                                 : plain(server["problem"]));
                }
                return [this, message, good] { say(message, !good); };
            });
        });
    add("Status", "Connection, conflicts, and what still has to be done", "state overview",
        command("status"));
    return out;
}

// Everybody who uses this engine then uses the other folder, too.
void App::switch_to(const std::string& folder) {
    work_slowly("Opening " + folder, [this, folder, connection = connection_](Client& client) -> Done {
        const json next = use_folder(client, connection, folder);
        return [this, next] { outside_.restart(next); };
    });
}

std::vector<Choice> App::library_commands() {
    const std::string at = is_local() ? "" : " on " + where(connection_);
    const auto complete = is_local() ? paths : std::function<std::vector<Choice>(const std::string&)>();
    std::vector<Choice> out;
    auto add = [&](const std::string& name, const std::string& help, const std::string& also, Done run) {
        out.push_back({name, help, "", also, "", std::move(run)});
    };
    add("Open another data folder", "Another library; this one stays as it is",
        "switch library location directory", [=, this] {
            prompt(
                "Its folder" + at, "~/",
                [this](const std::string& path) {
                    if (!path.empty()) switch_to(path);
                },
                complete);
        });
    add("New data folder", "An empty library in a new folder, and use it from now on",
        "create library location directory", [=, this] {
            prompt(
                "The new folder" + at, "~/",
                [this](const std::string& path) {
                    if (path.empty()) return;
                    work("", [this, path](Client& client) -> Done {
                        client.call("data.create", {{"path", path}});
                        return [this, path] { switch_to(path); };
                    });
                },
                complete);
        });
    add("Connect to a server", "Use the library of another machine, through ssh", "ssh remote host engine",
        [this] {
            prompt(
                "The machine, as in: ssh HOST", "",
                [this](const std::string& host) {
                    if (!host.empty()) connect({{"ssh", host}});
                },
                [](const std::string& typed) {
                    std::vector<Choice> hosts;
                    for (auto& host : ssh_hosts())
                        if (host.starts_with(typed)) hosts.push_back({.name = host, .text = host});
                    return hosts;
                });
        });
    if (!is_local())
        add("Use this machine", "Its own library, without a connection", "local disconnect",
            [this] { connect(json::object()); });
    return out;
}

// On the terminal, because ssh may ask for a password. Only a connection that works is kept.
void App::connect(const json& connection) {
    on_terminal([this, connection] {
        std::printf("Connecting to %s …\n", where(connection).c_str());
        std::fflush(stdout);
        {
            const Client works(connection);
        }
        outside_.restart(connection);
    });
}

void App::create(const std::string& kind, const json& record) {
    work("", [this, kind, record](Client& client) -> Done {
        client.call("record.create", {{"kind", kind}, {"record", record}});
        return [this] { changed(); };
    });
}

std::vector<Choice> App::everything(const std::string& typed) {
    std::vector<Choice> all;
    for (auto& b : bindings())
        if (b.action != Action::palette)
            all.push_back({b.name, b.help, b.keys, b.also, why_not(b.action),
                           [this, action = b.action] { act(action); }});
    for (auto& choice : commands()) all.push_back(std::move(choice));
    for (auto& row : collections_->all()) {
        if (row.data.contains("page")) continue;  // these have a name of their own above
        const bool path = row.data.contains("path");
        all.push_back({"Go to " + (path ? plain(row.data["path"]) : row.text), path ? "Collection" : "", "",
                       "collection show", "", [this, id = row.id] {
                           collections_->select(id);
                           opened_.clear();
                           focus_items();
                       }});
    }
    if (typed.find_first_not_of(' ') == typed.npos) {
        // Nothing typed yet: what was used last, then what can be done here.
        auto rank = [&](const Choice& c) {
            const auto used = std::ranges::find(recent_, c.name);
            if (used != recent_.end()) return static_cast<int>(used - recent_.begin()) - 1000;
            const auto b = std::ranges::find(bindings(), c.name, &Binding::name);
            return b != bindings().end() && b->action <= Action::clear ? 1000
                                                                       : 0;  // everybody finds the arrow keys
        };
        std::ranges::stable_sort(all, {}, rank);
        return best(all, "");
    }
    std::vector<Choice> found = best(all, typed);
    found.push_back({"Run: bibterm " + typed, "In the terminal; % is the current item", "", "", "",
                     [this, typed] { run_command(typed); }});
    return found;
}

void App::open_palette() {
    box_ = std::make_unique<Box>(Box::Options{.label = "What do you want to do?",
                                              .choices =
                                                  [this](const std::string& typed) {
                                                      auto found = everything(typed);
                                                      for (auto& choice : found)
                                                          if (!choice.name.starts_with("Run: "))
                                                              choice.run = [this, name = choice.name,
                                                                            run = choice.run] {
                                                                  used(name);
                                                                  run();
                                                              };
                                                      return found;
                                                  },
                                              .take_first = true});
}

void App::used(const std::string& name) {
    std::erase(recent_, name);
    recent_.insert(recent_.begin(), name);
    if (recent_.size() > 8) recent_.pop_back();
    remember("palette", recent_);
}

}  // namespace bt
