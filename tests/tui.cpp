// The full-screen frontend without a terminal: keys go in, and the screen comes out as text. The engine is
// real.
#include <signal.h>

#include <array>
#include <deque>
#include <fstream>
#include <ftxui/screen/screen.hpp>
#include <regex>

#include "client/workspace.hpp"
#include "fake_server.hpp"
#include "helpers.hpp"
#include "tui/app.hpp"

using ftxui::Event;

namespace {

struct Terminal {
    Folder folder;
    FakeServer server;
    std::string old_home = std::getenv("HOME") ? std::getenv("HOME") : "";
    json connection;
    std::unique_ptr<Client> client;
    std::deque<std::pair<std::string, Job>> jobs;
    std::deque<Job> slow_jobs;
    bool hold = false;  // the slow ones wait
    std::vector<std::string> shown, copied, progress;
    std::set<std::string> texts;  // files in /tmp with what was copied
    bool ended = false;
    json restarted;
    std::unique_ptr<App> app;

    Terminal() {
        // Copies of files are kept in the home folder, so this needs its own.
        fs::create_directories(folder.path / "home");
        {
            Engine create(folder.path / "data");
        }
        setenv("HOME", (folder.path / "home").c_str(), 1);
        setenv("OPENALEX_API_KEY", "secret", 1);
        setenv("EDITOR", ("sh " + (folder.path / "editor").string()).c_str(), 1);
        std::ofstream(folder.path / "editor")
            << "case $1 in *item.txt) sed -i 's/^date: .*/date: 1999/' \"$1\";; "
               "*) echo written >> \"$1\";; esac\n";
        if (!std::freopen("/dev/null", "r", stdin)) FAIL("no /dev/null");  // nobody presses Enter here
        server.key = "secret";
        connection = {{"data", (folder.path / "data").string()}};
        client = std::make_unique<Client>(connection);
        change("setting", "main",
               json::array({{{"path", "/lookup"}, {"new", "off"}},
                            {{"path", "/openalex_url"}, {"new", server.openalex()}}}));
    }
    ~Terminal() {
        for (auto& file : texts) fs::remove(file);
        app.reset();
        client.reset();
        setenv("HOME", old_home.c_str(), 1);
        unsetenv("EDITOR");
        unsetenv("OPENALEX_API_KEY");
    }

    void change(const std::string& kind, const std::string& id, const json& changes) {
        client->call("record.edit", {{"kind", kind}, {"id", id}, {"changes", changes}});
    }
    json add(const std::string& title, const std::string& collection, json fields = json::object()) {
        const json place = client->call("collection.find", {{"path", collection}, {"create", true}});
        fields["title"] = title;
        return client->call(
            "record.create",
            {{"kind", "item"}, {"record", {{"fields", fields}, {"collections", {place["id"]}}}}});
    }
    void start() {
        Outside outside;
        outside.work = [this](const std::string& tag, Job job) {
            if (!tag.empty()) std::erase_if(jobs, [&](auto& waiting) { return waiting.first == tag; });
            jobs.emplace_back(tag, std::move(job));
        };
        outside.work_slowly = [this](Job job) { slow_jobs.push_back(std::move(job)); };
        outside.post = [this](Done done) {
            done();
            progress.push_back(screen());
        };
        outside.on_terminal = [](Done action) { action(); };
        outside.copy = [this](const std::string& text) { copied.push_back(text); };
        outside.show = [this](const std::string& what) { shown.push_back(what); };
        outside.quit = [this] { ended = true; };
        outside.restart = [this](const json& next) { restarted = next; };
        // Instead of bibterm: writes down what it was asked to do.
        std::ofstream(folder.path / "bibterm")
            << "printf '%s|' \"$@\" >> " + (folder.path / "ran").string() + "\n";
        app =
            std::make_unique<App>(std::move(outside), connection, "sh " + (folder.path / "bibterm").string());
        finish_jobs();
    }
    void finish_jobs() {
        while (!jobs.empty()) {
            const Job job = std::move(jobs.front().second);
            jobs.pop_front();
            app->perform(client, connection, job)();
        }
        if (slow_jobs.empty() || hold) return;
        const Done done = app->perform(client, connection, slow_jobs.front());
        slow_jobs.pop_front();
        app->finished();
        done();
        finish_jobs();
    }
    // Returns the screen after these keys.
    std::string press(const std::string& keys, const std::vector<Event>& then = {}) {
        std::vector<Event> events;
        for (const char c : keys) events.push_back(Event::Character(c));
        events.insert(events.end(), then.begin(), then.end());
        for (auto& event : events) {
            app->event(event);
            finish_jobs();
        }
        const std::string now = screen();
        if (const std::string file = text_file(now); !file.empty()) texts.insert(file);
        return now;
    }
    // The file that the line at the bottom names.
    static std::string text_file(const std::string& screen) {
        static const std::regex name("/tmp/bibterm-[0-9]+\\.txt");
        std::smatch found;
        return std::regex_search(screen, found, name) ? found.str() : "";
    }
    std::string choose(const std::string& name) {  // in the palette
        press("", {Event::CtrlP});
        return press(name, {Event::Return});
    }
    std::string screen(int width = 120, int height = 36) {
        auto screen = ftxui::Screen::Create(ftxui::Dimension::Fixed(width), ftxui::Dimension::Fixed(height));
        ftxui::Render(screen, app->draw(width, height));
        std::string out;
        for (int y = 0; y < screen.dimy(); ++y) {
            for (int x = 0; x < screen.dimx(); ++x) {
                const std::string& c = screen.PixelAt(x, y).character;
                out += c.empty() ? " " : c;
            }
            out += "\n";
        }
        return out;
    }
};

bool has(const std::string& screen, const std::string& text) { return screen.find(text) != screen.npos; }
// Not copies, because constants of another file may not be there yet when this file starts.
const Event &kEnter = Event::Return, &kEscape = Event::Escape;

}  // namespace

TEST_CASE("every key means one thing") {
    std::set<std::string> events;
    for (auto& b : bindings())
        for (auto& event : b.events) CHECK_MESSAGE(events.insert(event.input()).second, b.keys);
    CHECK(bindings().size() == static_cast<size_t>(Action::exit));
    CHECK(action_for(Event::j) == action_for(Event::ArrowDown));
    CHECK(action_for(Event::Character('~')) == Action::none);
}

TEST_CASE("the keys stay what they are") {
    // People have these in their fingers. Whoever changes one has to change it here, too.
    const std::map<std::string, Action> keys{
        {"j", Action::down},       {"k", Action::up},   {"g", Action::top},    {"G", Action::bottom},
        {"l", Action::into},       {"h", Action::back}, {"/", Action::search}, {" ", Action::mark},
        {"v", Action::mark_all},   {"s", Action::sort}, {"r", Action::reload}, {"J", Action::details_down},
        {"K", Action::details_up}, {"o", Action::open}, {"f", Action::files},  {"n", Action::note},
        {"e", Action::edit},       {"t", Action::tag},  {"a", Action::add},    {"p", Action::put},
        {"d", Action::remove},     {"u", Action::undo}, {"c", Action::citing}, {"C", Action::references},
        {"i", Action::identify},   {"y", Action::copy}, {"w", Action::upload}, {":", Action::palette},
        {"?", Action::help},       {"q", Action::quit}};
    for (auto& [key, action] : keys) CHECK_MESSAGE(action_for(Event::Character(key)) == action, key);
    for (auto& [event, action] : {std::pair{Event::Tab, Action::pane},
                                  {Event::Escape, Action::clear},
                                  {Event::Return, Action::into},
                                  {Event::ArrowRight, Action::into},
                                  {Event::ArrowLeft, Action::back},
                                  {Event::CtrlD, Action::page_down},
                                  {Event::CtrlU, Action::page_up},
                                  {Event::CtrlP, Action::palette}})
        CHECK(action_for(event) == action);
}

TEST_CASE("what is typed finds what is meant") {
    const Choice cited{.name = "Cited by", .help = "Works that cite this one", .also = "citations"},
        backup{.name = "Back up now", .also = "backup save copy"}, collection{.name = "Go to HPC/Größe"};
    for (auto typed : {"cib", "cited", "by cit", "CITED BY", "citat", "works"})
        CHECK(fitness(cited, typed) > 0);
    for (auto typed : {"bib", "ited", "cx", "cited x", "ctd"}) CHECK(fitness(cited, typed) == 0);
    CHECK(fitness(backup, "backup") > 0);
    CHECK(fitness(collection, "grosse") == 0);
    CHECK(fitness(collection, "hpc grö") > 0);
    CHECK(fitness(collection, "groß") > 0);  // without the dots
    const auto found = best({cited, backup, {.name = "By now", .why_not = "no"}, {.name = "By then"}}, "by");
    REQUIRE(found.size() == 3);
    CHECK(found[0].name == "By then");
    CHECK(found[2].name == "By now");  // impossible things come last
    CHECK(best({cited, backup}, " ").size() == 2);
}

TEST_CASE("everything can be found by its name") {
    Terminal t;
    t.add("First", "HPC/GPU");
    t.start();
    t.press("l");
    std::set<std::string> names;
    size_t impossible = 0;
    for (auto& choice : t.app->everything("")) {
        CHECK_MESSAGE(names.insert(choice.name).second, choice.name);  // no name twice
        CHECK_MESSAGE(t.app->everything(choice.name)[0].name == choice.name, choice.name);
        impossible += !choice.why_not.empty();
    }
    CHECK(names.size() > 50);
    CHECK(impossible < 5);
    for (auto& b : bindings()) CHECK_MESSAGE((names.contains(b.name) || b.action == Action::palette), b.name);
    for (auto [typed, name] : {std::pair{"backwards", "Run: bibterm backwards"},
                               {"cib", "Cited by"},
                               {"delete", "Remove"},
                               {"pdf", "Open"},
                               {"filter", "Search this list"},
                               {"bib import", "Import BibTeX file"},
                               {"zot", "Import from Zotero"},
                               {"gpu", "Go to HPC/GPU"},
                               {"exit", "Quit bibterm"},
                               {"question", "Ask a question"},
                               {"select all", "Mark all lines"},
                               {"copy ti", "Copy titles"},
                               {"copy doi", "Copy DOIs"},
                               {"copy pdf", "Copy paths of PDFs"},
                               {"copy paths", "Copy paths of PDFs"},
                               {"attach", "Files and notes"}})
        CHECK_MESSAGE(t.app->everything(typed)[0].name == name, typed);
}

TEST_CASE("no list does what it says it cannot do") {
    Terminal t;
    t.add("First", "A", {{"doi", "10.1000/cited"}});
    const std::vector<Action> all{Action::into,     Action::open, Action::files,  Action::note,
                                  Action::edit,     Action::tag,  Action::add,    Action::put,
                                  Action::remove,   Action::undo, Action::citing, Action::references,
                                  Action::identify, Action::copy};
    for (std::string way : {"", "j", "l", "l/nothing\n", "lf", "lc", "lC", "lp", "li", "ls", "?"}) {
        INFO(way);
        t.start();
        for (const char c : way) t.press("", {c == '\n' ? kEnter : Event::Character(c)});
        List& list = t.app->list();
        for (auto& action : all)
            if (!list.why_not(action).empty()) CHECK_FALSE_MESSAGE(list.act(action), binding(action).name);
    }
}

TEST_CASE("the command palette") {
    Terminal t;
    t.add("First", "HPC/GPU", {{"doi", "10.1000/cited"}});
    t.add("Second", "HPC");
    t.start();
    auto palette = [&](const std::string& typed, const std::vector<Event>& then = {}) {
        t.press("", {Event::CtrlP});
        return t.press(typed, then);
    };
    std::string screen = palette("cib");
    CHECK(has(screen, "What do you want to do?"));
    CHECK(has(screen, "only for items, on the right"));  // the collections are active
    screen = t.press("", {kEnter});
    CHECK(has(screen, "Cited by: only for items, on the right"));
    CHECK(has(screen, "What do you want to do?"));  // it stays open
    t.press("", {kEscape});
    CHECK_FALSE(has(t.screen(), "What do you want to do?"));

    CHECK(has(palette("go gpu", {kEnter}), "1/1  HPC/GPU"));
    CHECK(has(palette("cib", {kEnter}), "1/250  Works that cite First"));
    CHECK(has(palette("sort", {kEnter}), "Sort by"));  // the list that is open now
    CHECK(has(palette("go to all items", {kEnter}), "All items, by date added"));

    // What was used last is first, also the next time.
    CHECK(t.app->everything("")[0].name == "Go to All items");
    CHECK(t.app->everything("")[1].name == "Sort this list");
    t.start();
    CHECK(t.app->everything("")[0].name == "Go to All items");

    // The arrow keys go around, and ^P goes on, too.
    palette("", {Event::ArrowUp, kEnter});
    CHECK(has(t.screen(), "What do you want to do?"));  // the last one is impossible, and says why
    t.press("", {Event::ArrowDown, Event::CtrlP, Event::ArrowUp, kEnter});
    CHECK(has(t.screen(), "All items, by date added"));
    CHECK_FALSE(has(t.screen(), "What do you want to do?"));
    t.press("h");
    // Everything else is a command.
    t.press("l/first", {kEnter});
    t.press(":show % it's | cat", {kEnter});
    CHECK_FALSE(fs::exists(t.folder.path / "ran"));  // the shell refuses the lone quote
    t.press(":count type", {kEnter});
    t.press(":history", {kEnter});
    palette("export bib");
    t.press("", {kEnter});
    CHECK(has(t.press("", {Event::CtrlU}), "Write the .bib file"));
    t.press("", {kEscape});
    CHECK(read_file(t.folder.path / "ran") == "count|type|history|anonfirst|");
    t.press("", {Event::CtrlP});
    t.press("save this", {kEnter});
    t.press("Mine", {kEnter});
    CHECK(has(t.press("", {Event::Tab}), "@mine"));
    CHECK_FALSE(t.ended);
    palette("exit", {kEnter});
    CHECK(t.ended);
}

TEST_CASE("settings are a list, too") {
    Terminal t;
    t.start();
    auto value = [&](const char* name) {
        return t.client->call("record.get", {{"kind", "setting"}, {"id", "main"}}).value(name, json());
    };
    std::string screen = t.press("", {Event::CtrlP});
    screen = t.press("preferences", {kEnter});
    CHECK(has(screen, "Editor on this computer"));
    screen = t.press("j");
    CHECK(has(screen, "Look up new items"));
    CHECK(has(screen, "Send title, authors or IDs of new PDFs"));  // the details
    CHECK(value("lookup") == "off");
    CHECK(has(t.press("", {kEnter}), "Look up new items: changed"));
    CHECK(value("lookup") == "on");
    CHECK(has(t.press("d"), "back to the default"));
    CHECK(value("lookup").is_null());
    t.press("/passages for", {kEnter, kEnter});
    CHECK(has(t.press("30", {kEnter}), "Passages for an answer                  30"));
    CHECK(value("ai_passages") == "30");
    t.press("/key file", {kEnter});
    CHECK(t.app->list().rows().size() == 2);
    t.press("", {kEnter});
    fs::create_directories(t.folder.path / "home" / "keys");
    std::ofstream(t.folder.path / "home" / "keys" / "ai") << "secret";
    t.press("~/ke", {Event::Tab});
    t.press("", {Event::ArrowDown, kEnter});
    CHECK(value("ai_key_file") == "~/keys/ai");
    t.press("/for summaries", {kEnter, kEnter});  // in the editor, which adds a line
    CHECK(value("prompt_summary").get<std::string>().ends_with("Do not add a heading.\nwritten"));
    CHECK(has(t.press("a"), "Add: not for settings"));
    CHECK(has(t.press("q"), "All items"));
    // The same from the left side.
    CHECK(has(t.press("/setti", {kEnter, kEnter}), "/20  Settings"));
}

TEST_CASE("the data folder, and another one") {
    Terminal t;
    t.add("First", "A");
    t.start();
    std::string screen = t.press("", {Event::CtrlP});
    screen = t.press("location", {kEnter});
    CHECK(has(screen, "Data and backups"));
    CHECK(has(screen, (t.folder.path / "data").filename().string()));
    CHECK(has(screen, "Items                           1"));
    CHECK(has(screen, "Last backup                     none yet"));
    CHECK(has(t.press("g", {kEnter}), "this line only shows something"));
    t.press("/new data", {kEnter, kEnter, Event::CtrlU});
    for (int i = 0; i < 2; ++i) t.press("", {Event::Backspace});
    t.press((t.folder.path / "second").string(), {kEnter});
    CHECK(t.restarted["data"] == (t.folder.path / "second").string());
    CHECK(fs::exists(t.folder.path / "second" / "bibterm.db"));
    // Somewhere without a library, nothing happens.
    t.restarted = nullptr;
    t.press("/open another", {kEnter, kEnter});
    CHECK(has(t.press("nowhere", {kEnter}), "there is no bibterm data in"));
    CHECK(t.restarted.is_null());
    // The names of machines come from the configuration of ssh.
    fs::create_directories(t.folder.path / "home" / ".ssh");
    std::ofstream(t.folder.path / "home" / ".ssh" / "config")
        << "Host laptop server\n  User me\nhost *.example.org other\n";
    t.press("/connect", {kEnter, kEnter});
    screen = t.press("");
    for (auto name : {"laptop", "server", "other"}) CHECK(has(screen, name));
    CHECK_FALSE(has(screen, "example.org"));
}

TEST_CASE("backup, restore and repair") {
    Terminal t;
    const json item = t.add("First", "A");
    std::ofstream(t.folder.path / "paper.txt") << "content";
    t.client->call(
        "file.add",
        {{"item", item["id"]},
         {"file", {{"hash", t.client->upload(t.folder.path / "paper.txt")}, {"name", "paper.txt"}}}});
    t.start();
    auto palette = [&](const std::string& typed) {
        t.press("", {Event::CtrlP});
        return t.press(typed, {kEnter});
    };
    const std::string backup = (t.folder.path / "usb").string();
    auto type_path = [&](const std::string& path) {
        for (int i = 0; i < 300; ++i) t.press("", {Event::Backspace});
        return t.press(path, {kEnter});
    };
    CHECK(has(palette("backups"), "there is no backup of this library yet"));
    CHECK(has(palette("back up now"), "Back up into the folder"));  // the first time it asks
    CHECK(has(type_path(backup), "Backed up 1 item and 1 file to " + backup));
    CHECK(has(t.progress.back(), "Backing up … 1 of 1 files"));
    CHECK(has(palette("back up now"), "Backed up 1 item and 1 file to " + backup));  // and then never again
    CHECK(has(palette("location"), "Last backup                     today"));
    // A damaged file comes back from there.
    const std::string hash = sha256("content");
    const fs::path stored = t.folder.path / "data" / "files" / hash.substr(0, 2) / hash;
    CHECK(has(palette("check the data"), "all good"));
    fs::permissions(stored, fs::perms::owner_all);
    std::ofstream(stored) << "damaged";
    CHECK(has(palette("check the data"), "1 problem, 1 left"));
    CHECK(has(t.screen(), "file damaged: anonfirst: paper.txt"));
    CHECK(has(t.press("/from the backup", {kEnter, kEnter}), "1 problem, 0 left"));
    CHECK(read_file(stored) == "content");
    t.press("qqqqq");
    CHECK_FALSE(t.ended);

    // Restored beside the present library, which goes on being used until the user says so.
    t.add("After the backup", "A");
    palette("backups");
    const std::string fresh = (t.folder.path / "restored").string();
    CHECK(has(t.press("/restore 2", {kEnter, kEnter}), "Restore into a new folder"));
    CHECK(has(t.screen(), "data-restored"));  // a name is suggested
    std::string screen = type_path(fresh);
    CHECK(has(screen, "Restored, and not used yet"));
    CHECK(has(screen, "1 items of the backup"));
    CHECK(has(screen, "all good"));
    CHECK(t.client->call("item.search", {{"query", ""}})["total"] == 2);
    CHECK(t.restarted.is_null());
    CHECK(has(t.press("l"), "Opening") == false);
    CHECK(t.restarted["data"] == fresh);
    CHECK(Client(t.restarted).call("item.search", {{"query", ""}})["total"] == 1);
}

TEST_CASE("cleaning up asks first, and moving leaves the old folder") {
    Terminal t;
    const json item = t.add("First", "A");
    const std::string id = item["id"];
    t.start();
    auto palette = [&](const std::string& typed) {
        t.press("", {Event::CtrlP});
        return t.press(typed, {kEnter});
    };
    CHECK(has(palette("clean up"), "There is nothing to clean up"));
    palette("go to a");
    t.press("nn");  // a note with two versions
    std::string screen = palette("prune");
    CHECK(has(screen, "1 old version of files"));
    CHECK(has(screen, "notes.md, version of 20"));
    CHECK(has(t.press("l"), "Remove 1 old version of files, and 0 files that nothing uses for good? y/n"));
    t.press("n");
    auto versions = [&] {
        return t.client->call("record.get", {{"kind", "item"}, {"id", id}})["files"][0]["versions"].size();
    };
    CHECK(versions() == 2);
    CHECK(has(t.press("ly"), "are free again"));
    CHECK(versions() == 1);

    const std::string to = (t.folder.path / "moved").string();
    CHECK(has(palette("move the data"), "Move to the new folder"));
    t.press("", {Event::Backspace, Event::Backspace});
    CHECK(has(t.press(to, {kEnter}), "The present folder stays. y/n"));
    CHECK_FALSE(fs::exists(to));
    t.press("y");
    CHECK(t.restarted["data"] == to);
    CHECK(fs::exists(t.folder.path / "data" / "bibterm.db"));
    CHECK(fs::exists(t.folder.path / "data" / "moved.json"));
    // After the restart it says what has happened, once.
    t.connection = t.restarted;
    t.client.reset();
    t.start();
    CHECK(has(t.screen(), "Moved to " + to));
    CHECK(has(t.screen(), "All items"));
    t.start();
    CHECK_FALSE(has(t.screen(), "Moved to"));
    // A terminal may answer something on its own. That is no key.
    t.press("", {kEscape});
    t.app->ask("Really?", [&] { t.ended = true; });
    t.app->event(Event::Special("\x1b[?1;2c"));
    CHECK(has(t.screen(), "Really? y/n"));
    t.app->ask("A question that is much longer than such a narrow window. Really?", [&] { t.ended = true; });
    CHECK(has(t.screen(40, 20), "Really? y/n"));
    t.press("y");
    CHECK(t.ended);
}

TEST_CASE("deleting everything asks for a few words") {
    Terminal t;
    const std::string id = t.add("First", "A")["id"];
    t.add("Second", "A");
    t.start();
    t.press("l", {});
    t.press("n");  // a copy of a note on this machine
    const fs::path copies = t.folder.path / "home" / ".local/state/bibterm/copies";
    const std::string data = t.client->about()["data"];
    CHECK(fs::exists(copies / data));
    auto open = [&] {
        t.press("", {Event::CtrlP});
        return t.press("wipe", {kEnter});
    };
    const std::string page = open();
    CHECK(has(page, "Wipe the library"));
    CHECK(has(page, "there is none, so nothing can bring this back"));
    CHECK(has(page, "1, with notes and old versions"));
    CHECK(has(page, "Back up first"));
    auto items = [&] { return t.client->call("data.info")["items"]; };
    auto type = [&](const std::string& words) {
        CHECK(has(t.press("Gl"), "This cannot be undone. To delete everything, type: delete 2 items"));
        return t.press(words, {kEnter});
    };
    // Enter alone, a y or the wrong number are not enough, and Escape leaves.
    CHECK(has(type(""), "nothing was deleted"));
    CHECK(has(type("y"), "nothing was deleted. The words"));
    CHECK(has(type("delete 3 items"), "nothing was deleted. The words"));
    t.press("Gl", {});
    t.press("delete 2 items", {kEscape});
    CHECK(items() == 2);
    CHECK(t.restarted.is_null());
    // Not while something else is going on, such as the backup before it.
    t.press("Gk", {kEnter});
    t.hold = true;
    t.press("safe", {kEnter});
    CHECK(has(t.press("Gl"), "First let this finish: Backing up"));
    t.hold = false;
    t.finish_jobs();
    CHECK(has(t.screen(), "from today. Backups stay"));

    type("delete 2 items");
    CHECK(t.restarted == t.connection);
    CHECK(items() == 0);
    CHECK_FALSE(fs::exists(copies / data));
    t.client.reset();
    t.start();
    CHECK(has(t.screen(), "Everything was deleted. This library is empty now"));
    CHECK_FALSE(has(t.screen(), "First"));
    // If it was another program, this one starts again, too.
    t.restarted = nullptr;
    t.app->replaced();
    CHECK(t.restarted == t.connection);
    t.start();
    CHECK(has(t.screen(), "Another program has deleted or replaced this library"));
}

TEST_CASE("a folder of PDFs") {
    Terminal t;
    t.add("Another item", "A");
    const fs::path shelf = t.folder.path / "home" / "shelf";
    fs::create_directories(shelf / "deep");
    for (auto name : {"a.pdf", "b.pdf", "c.pdf", "deep/d.PDF", "readme.txt"})
        std::ofstream(shelf / name) << "content of " << name;
    std::ofstream(shelf / "deep" / "same as a.pdf") << "content of a.pdf";
    t.start();
    std::string screen = t.press("jla~/shelf/", {kEnter});
    CHECK(has(screen, "Add 5 PDFs from"));
    CHECK(has(screen, "y/n"));
    t.press("n");
    CHECK(t.client->call("item.search", {{"query", ""}})["total"] == 1);

    t.press("a~/shelf", {kEnter});
    fs::remove(shelf / "b.pdf");  // it disappears before it is its turn
    t.hold = true;
    CHECK(has(t.press("y"), "Adding PDF 1 of 5 …"));
    // Other things go on in the meantime.
    CHECK(has(t.press("/another", {kEnter}), "1/1"));
    CHECK(has(t.press("a~/shelf", {kEnter}), "Another folder is still being added"));
    CHECK(has(t.press("hq"), "Not finished yet: Adding PDF 1 of 5. Quit anyway? y/n"));
    t.press("n");
    t.hold = false;
    t.finish_jobs();
    screen = t.screen();
    CHECK(has(screen, "Added from"));
    CHECK(has(screen, "New items                       3"));
    CHECK(has(screen, "Already there                   1"));
    CHECK(has(screen, "Failed                          1"));
    CHECK(has(screen, "Failed                          b.pdf: cannot read"));
    CHECK(has(screen, "Other files                     1, left out"));
    CHECK(t.client->call("item.search", {{"query", "in:A"}})["total"] == 4);

    // Stopped after the first one.
    std::ofstream(shelf / "e.pdf") << "e";
    t.press("h");
    t.press("l");
    t.hold = true;
    t.press("a~/shelf", {kEnter});
    t.hold = false;
    t.finish_jobs();
    t.hold = true;
    t.press("y", {Event::CtrlP});
    t.press("stop adding", {kEnter});
    t.hold = false;
    t.finish_jobs();
    CHECK(has(t.screen(), "Not added yet                   4; add the folder again to go on"));
    fs::create_directories(shelf / "none");
    t.press("h");
    CHECK(has(t.press("a~/shelf/none", {kEnter}), "There is no PDF in"));
}

TEST_CASE("an item is merged into another one") {
    Terminal t;
    t.add("First", "A");
    t.start();
    t.press("l", {Event::CtrlP});
    CHECK(has(t.press("merge", {kEnter}), "Citation key of the item that stays"));
    t.press("other", {kEnter});
    CHECK(read_file(t.folder.path / "ran") == "merge|anonfirst|other|");
}

TEST_CASE("a note can be written without having set an editor") {
    Terminal t;
    const std::string id = t.add("First", "A")["id"], path = std::getenv("PATH");
    auto notes = [&] {
        std::string out;
        const json item = t.client->call("record.get", {{"kind", "item"}, {"id", id}});
        for (auto& file : item["files"]) out += plain(file["name"]) + text(file["versions"].size()) + " ";
        return out;
    };
    t.start();
    t.press("l");
    // One that is not there: the reason stays on the screen, and no empty note is left.
    setenv("EDITOR", "no-such-editor --wait", 1);
    CHECK(has(t.press("n"), "there is no program no-such-editor"));
    CHECK(has(t.press("e"), "there is no program no-such-editor"));
    CHECK(notes().empty());

    // None is set, and these two are installed.
    unsetenv("EDITOR");
    fs::create_directories(t.folder.path / "bin");
    for (auto name : {"vim", "nano"}) {
        std::ofstream(t.folder.path / "bin" / name) << "#!/bin/sh\necho " << name << " >> \"$1\"\n";
        fs::permissions(t.folder.path / "bin" / name, fs::perms::owner_all);
    }
    setenv("PATH", (t.folder.path / "bin").c_str(), 1);
    std::string screen = t.press("n");
    CHECK(has(screen, "Which editor do you want to use?"));
    CHECK(has(screen, "nano"));
    t.press("", {kEscape});
    CHECK(notes().empty());
    CHECK(has(t.press("n", {kEnter}), "Uploaded"));
    CHECK(notes() == "notes.md1 ");
    CHECK(has(t.press("n"), "Uploaded"));  // it is not asked again
    CHECK(notes() == "notes.md2 ");
    // It can be changed in the settings.
    t.press("", {Event::CtrlP});
    CHECK(has(t.press("settings", {kEnter}), "Editor on this computer                 vim"));
    t.press("g", {kEnter});
    CHECK(has(t.press("na", {kEnter}), "Editor on this computer                 nano"));
    CHECK(has(t.press("gd"), "is asked for"));
    setenv("PATH", path.c_str(), 1);
}

TEST_CASE("paths are completed") {
    Terminal t;
    t.start();
    const fs::path place = t.folder.path / "home" / "papers";
    fs::create_directories(place / "Reports" / "deep");
    for (auto name : {"refs.bib", "references.txt", ".hidden", "ünique.pdf"})
        std::ofstream(place / name) << "@book{x, title={From a file}}";
    std::string screen = t.press("la~/pap");
    CHECK(has(screen, "papers/"));
    screen = t.press("", {Event::Tab});
    CHECK(has(screen, "> ~/papers/ "));
    CHECK(has(screen, "Reports/"));
    CHECK_FALSE(has(screen, ".hidden"));
    screen = t.press("re", {Event::Tab});  // Reports/, references.txt and refs.bib have only this in common
    screen = t.press("f", {Event::Tab});
    CHECK(has(screen, "> ~/papers/ref"));
    CHECK(has(screen, "refs.bib"));
    CHECK_FALSE(has(screen, "Reports/"));
    t.press("s", {Event::Tab});
    CHECK(has(t.screen(), "> ~/papers/refs.bib"));
    CHECK(has(t.press("", {kEnter}), "From a file"));
    // A folder under the cursor is entered, and what is typed always counts, too.
    t.press("a~/papers/", {Event::ArrowDown});
    CHECK(has(t.press("", {kEnter}), "deep/"));
    t.press("", {kEscape});
    CHECK(paths("/does/not/exist").empty());
    CHECK(paths("10.1000/x").empty());
    CHECK(paths("").empty());
}

TEST_CASE("the same keys work in every list") {
    Terminal t;
    for (auto name : {"alpha", "beta", "gamma"})
        t.add(std::string("Item ") + name, std::string("Coll/") + name);
    const json item = t.add("Item delta", "Coll", {{"doi", "10.1000/cited"}});
    for (auto name : {"one epsilon.md", "two.md", "three.md"}) {
        std::ofstream(t.folder.path / "upload") << name;
        t.client->call(
            "file.add",
            {{"item", item["id"]},
             {"file",
              {{"hash", t.client->upload(t.folder.path / "upload")}, {"name", name}, {"role", "note"}}}});
    }
    t.client->call("item.lookup", {{"id", t.add("", "Coll")["id"]}});
    t.start();
    // How to get to each list, what to search there, and how many lines that leaves.
    struct Case {
        std::string keys, word;
        size_t found;
    };
    for (auto& [keys, word, found] : std::vector<Case>{{"", "alpha", 1},               // collections
                                                       {"l", "alpha", 1},              // items
                                                       {"l/delta\nl", "epsilon", 1},   // files
                                                       {"l/delta\nc", "solvers", 84},  // works that cite it
                                                       {"lp", "alpha", 1},     // choosing a collection
                                                       {"ls", "year", 1},      // the ways to sort
                                                       {"?", "scroll", 2}}) {  // the help
        INFO(keys);
        t.start();
        for (const char c : keys) t.press("", {c == '\n' ? kEnter : Event::Character(c)});
        List& list = t.app->list();
        const size_t all = list.rows().size();
        REQUIRE(all > 1);
        const std::string first = list.current()->id;
        t.press("j");
        CHECK(list.current()->id != first);
        t.press("", {Event::ArrowUp});
        CHECK(list.current()->id == first);
        t.press("G");
        CHECK(list.current()->id == list.rows()[all - 1].id);  // there may be more after it now
        t.press("g ");
        CHECK(list.marked() == 1);
        CHECK(list.current()->id == list.rows()[1].id);  // it goes on to the next line
        if (!keys.empty()) {                             // from the collections, this marks the items
            t.press("v");
            CHECK(list.marked() == list.rows().size());
            t.press("v");
            CHECK(list.marked() == 0);
            t.press("v");
        } else {
            t.press("kv");
            CHECK(&t.app->list() != &list);
            CHECK(t.app->list().marked() == 5);
            t.press("vh");
            CHECK(&t.app->list() == &list);
        }
        t.press("/" + word, {kEnter});
        CHECK(list.query() == word);
        CHECK(list.rows().size() == found);
        const size_t marked = list.marked();
        CHECK(marked >= (keys.empty() ? 1 : found));  // those that are not found stay marked
        t.press("", {kEscape});
        CHECK(list.marked() == 0);
        CHECK(list.query() == word);
        t.press("", {kEscape});
        CHECK(list.query().empty());
        CHECK(list.rows().size() >= all);
        t.press("/" + word);
        CHECK(list.query() == (list.search_while_typing() ? word : ""));
        t.press("", {kEscape});  // instead of Enter
        CHECK(list.query().empty());
        const auto actions = list.actions();
        const std::string screen = t.screen();
        for (const Action action : actions) CHECK(has(screen, binding(action).label));
    }
}

TEST_CASE("works that cite an item are searched, marked and added") {
    Terminal t;
    const json item = t.add("The cited one", "HPC/GPU", {{"doi", "10.1000/cited"}});
    t.start();
    CHECK(has(t.press("jjl"), "1/1  HPC/GPU, by date added, newest first"));
    std::string screen = t.press("c");
    CHECK(has(screen, "1/250  Works that cite The cited one, by date, newest first"));
    CHECK(has(screen, "Work 0 about solvers"));
    CHECK(has(screen, "All about solvers solvers"));  // the details
    t.press("G");
    CHECK(t.app->list().rows().size() == 200);  // the next page came by itself
    t.press("sj", {kEnter});
    CHECK(has(t.screen(), "by citations, most cited first"));
    CHECK(t.app->list().current()->data["cited"] == 249);
    t.press("oy");
    CHECK(t.shown == std::vector<std::string>{"https://example.org/249"});
    // Marks from two searches are added together, and then this is back at the items.
    t.press("sg", {kEnter});
    t.press("/solvers", {kEnter, Event::Character(' ')});
    CHECK(has(t.press("/graphs", {kEnter, Event::Character(' ')}), "● 2"));
    CHECK(has(t.press("a"), "Added 2 works to HPC/GPU"));
    CHECK(has(t.screen(), "/3  HPC/GPU, by date added, newest first"));
    CHECK(json(t.app->list().current()->id) == item["id"]);
    // They are left out the next time, but not in another collection, where they are not added twice.
    CHECK(has(t.press("c"), "2 here already"));
    t.add("Another", "Other");
    t.change("item", item["id"],
             json::array({{{"path", "/collections"},
                           {"add", t.client->call("collection.find", {{"path", "Other"}})["id"]}}}));
    t.start();
    screen = t.press("jjjl/title:cited", {kEnter, Event::c});
    CHECK(has(screen, "✓ cited by 0"));
    t.press("a");
    CHECK(t.client->call("item.search", {{"query", ""}})["total"] == 4);
    CHECK(t.client->call("item.search", {{"query", "in:Other"}})["total"] == 3);
    t.press("/title:cited", {kEnter});
    CHECK(has(t.press("C"), "nothing here"));  // it cites nothing

    t.server.key = "changed";
    CHECK(has(t.press("hc"), "OpenAlex does not accept the key"));
}

TEST_CASE("from works that cite an item to those that cite them, and so on") {
    Terminal t;
    t.add("The cited one", "HPC", {{"doi", "10.1000/cited"}});
    t.start();
    t.press("jlcjj");
    const std::string second = t.app->list().current()->id;
    t.press(" ");  // marked in the first list
    t.press("k");
    CHECK(t.app->list().current()->id == second);
    CHECK(has(t.press("c"), "1/7  Level 2: works that cite Work 2 about weather"));
    CHECK(has(t.screen(), "Citing W1002, number 0"));
    CHECK(has(t.press("jc"), "1/7  Level 3: works that cite Citing W1002, number 1"));
    CHECK(has(t.press("C"), "1/2  Level 4: works cited by Citing W10021, number 0"));
    CHECK(has(t.screen(), "Cited by W100210, number 1"));
    // Back with the same key as everywhere, to the same line, with the marks.
    CHECK(has(t.press("h"), "Level 3"));
    CHECK(has(t.press("", {Event::ArrowLeft}), "2/7  Level 2"));
    CHECK(has(t.press("h"), "3/250  ● 1  Works that cite The cited one"));
    // Only what is marked in the present list is added, and all lists are closed.
    t.press("cjc  ");
    CHECK(t.app->list().marked() == 2);
    const std::string screen = t.press("a");
    CHECK(has(screen, "Added 2 works to HPC"));
    CHECK(has(screen, "/3  HPC, by date added"));
    const json now = t.client->call("item.search", {{"query", "in:HPC"}, {"sort", "title"}});
    CHECK(now["items"][0]["fields"]["title"] == "Citing W10021, number 0");
    CHECK(now["items"][1]["fields"]["title"] == "Citing W10021, number 1");
    CHECK(now["items"][0]["collections"].size() == 1);
    // While it is added, it says what is left behind.
    t.press("/title:cited", {kEnter, Event::c});
    t.press(" ");
    t.press("c");
    t.hold = true;
    CHECK(has(t.press("a"), "Adding 1 work … What was marked in the lists before (1) is not added"));
}

TEST_CASE("title, year, authors and type have their own places and styles") {
    Terminal t;
    t.add("A title", "A",
          {{"date", "2020-05"}, {"author", {"Müller, Félix", "{The Group}", "de Vries, An", "Doe, J."}}});
    t.add("中文标题很长很长很长很长很长很长很长很长很长很长很长很长很长很长很长很长很长很长很长很长很长很长",
          "A");
    t.start();
    t.press("ls/title", {kEnter, kEnter, Event::j});  // the cursor is on the other one
    for (const int width : {80, 120, 200}) {
        INFO(width);
        t.screen(width);
        auto screen = ftxui::Screen::Create(ftxui::Dimension::Fixed(width), ftxui::Dimension::Fixed(30));
        ftxui::Render(screen, t.app->draw(width, 30));
        std::string row;  // without the cursor
        for (int x = 0; x < width; ++x) row += (screen.PixelAt(x, 2).character + " ")[0];
        const int side = std::min(width / 3, 32) + 3, year = static_cast<int>(row.find("2020")),
                  authors = year + 6;
        const int type = static_cast<int>(row.rfind("other"));
        REQUIRE(year > side);
        CHECK(type > authors);
        const ftxui::Pixel &a = screen.PixelAt(side, 2), &b = screen.PixelAt(year, 2),
                           &c = screen.PixelAt(authors, 2), &d = screen.PixelAt(type, 2);
        CHECK(a.character == "A");
        CHECK(c.character == "M");
        CHECK((a.bold && !b.bold && !c.bold && !d.bold));
        CHECK((c.italic && !a.italic && !b.italic && !d.italic));
        CHECK(a.foreground_color == ftxui::Color(ftxui::Color::Default));  // and not that of the frame
        CHECK(b.foreground_color == ftxui::Color(ftxui::Color::Cyan));
        CHECK(c.foreground_color == ftxui::Color(ftxui::Color::Green));
        CHECK(d.foreground_color == ftxui::Color(ftxui::Color::Magenta));
        CHECK(screen.PixelAt(width - 1, 3).character == "│");  // nothing is pushed over the edge
        CHECK(screen.PixelAt(width - 1, 2).character == "│");
    }
    const json item = t.app->list().rows()[0].data;
    CHECK(one_line(item) == "A title · 2020 · Müller, The Group, de Vries et al. · other");
    CHECK(one_line({{"fields", json::object()}}) == "(no title)");
}

TEST_CASE("items are changed with the keyboard") {
    Terminal t;
    const std::string id = t.add("First", "A", {{"date", "2000"}})["id"];
    t.add("Second", "B");
    t.start();
    auto item = [&] { return t.client->call("record.get", {{"kind", "item"}, {"id", id}}); };
    CHECK(has(t.press("jl"), "First"));
    t.press("tnew, two words", {kEnter});
    CHECK(item()["tags"] == json{"new", "two words"});
    t.press("t-new", {kEnter});
    CHECK(item()["tags"] == json::array({"two words"}));
    CHECK(has(t.press("u"), "Undid the last change"));
    CHECK(item()["tags"].size() == 2);
    CHECK(has(t.press("e"), "Changed " + item()["citekey"].get<std::string>()));
    CHECK(item()["fields"]["date"] == "1999");
    CHECK(has(t.press("n"), "Uploaded"));
    CHECK(item()["files"][0]["role"] == "note");
    CHECK(has(t.press("l"), "notes.md"));
    t.press("n");  // the same one again
    CHECK(item()["files"].size() == 1);
    CHECK(item()["files"][0]["versions"].size() == 2);
    CHECK(has(t.press("d"), "Remove notes.md from the item? y/n"));
    t.press("n");
    CHECK(item()["files"].size() == 1);
    t.press("dy");
    CHECK(item()["files"].empty());
    std::ofstream(t.folder.path / "more.txt") << "more";
    t.press("a" + (t.folder.path / "more.txt").string(), {kEnter});
    CHECK(item()["files"][0]["name"] == "more.txt");
    t.press("o");
    REQUIRE(t.shown.size() == 1);
    CHECK(read_file(t.shown[0]) == "more");
    t.press("hy");
    CHECK(t.copied == std::vector<std::string>{item()["citekey"]});

    // Into another collection, out of this one, and into the trash.
    t.press("p/b", {kEnter, kEnter});
    CHECK(item()["collections"].size() == 2);
    CHECK(has(t.press("dy"), "nothing here"));
    CHECK(item()["collections"].size() == 1);
    t.press("hg");
    CHECK(has(t.press("l/first", {kEnter}), "/first"));
    CHECK(has(t.press("d"), "Move 1 item to the trash? y/n"));
    t.press("y");
    CHECK(item()["trashed"] == true);

    // Collections, and a file with references.
    t.press("hjaA/Below", {kEnter});
    CHECK(has(t.screen(), "Below"));
    std::ofstream(t.folder.path / "refs.bib") << "@book{x, title={From a file}}";
    CHECK(has(t.press("la" + (t.folder.path / "refs.bib").string(), {kEnter}), "Added 1 item"));
    CHECK(has(t.screen(), "From a file"));
    CHECK(has(t.press("i"), "does nothing here") == false);
    CHECK_FALSE(t.ended);
    t.press("qq");
    CHECK(t.ended);
}

TEST_CASE("every list can be sorted in all its ways") {
    Terminal t;
    const json item = t.add(
        "Zebra", "A", {{"doi", "10.1000/cited"}, {"author", {"Li, B."}}, {"date", "2001"}, {"journal", "A"}});
    t.add("Ant", "A", {{"author", {"Müller, A."}}, {"date", "1999"}, {"journal", "B"}});
    for (auto name : {"b.txt", "a.txt"}) {
        std::ofstream(t.folder.path / "upload") << std::string(name[0] == 'b' ? 3000 : 10, 'x');
        t.client->call("file.add", {{"item", item["id"]},
                                    {"file",
                                     {{"hash", t.client->upload(t.folder.path / "upload")},
                                      {"name", name},
                                      {"role", "attachment"}}}});
    }
    t.start();
    auto first = [&](const std::string& way) {
        t.press("s/" + way, {kEnter, kEnter});
        const Row& row = t.app->list().rows()[0];
        return row.head ? row.head->title : row.text;
    };
    t.press("l");
    CHECK(first("title") == "Ant");
    CHECK(first("title") == "Zebra");  // the same again reverses
    CHECK(has(t.screen(), "by title, Z to A"));
    CHECK(first("author") == "Zebra");
    CHECK(first("year") == "Zebra");
    CHECK(first("year") == "Ant");
    CHECK(first("journal") == "Zebra");
    CHECK(has(t.press("s"), "now: by journal, A to Z"));
    t.press("h/zebra", {kEnter});
    t.press("f");
    CHECK(t.app->list().rows()[0].text == "b.txt");  // as they were added
    CHECK(first("name") == "a.txt");
    CHECK(first("size") == "b.txt");
    CHECK(first("size") == "a.txt");
    t.press("hc");
    CHECK(first("author") == "Work 201 about solvers");
    CHECK(first("title") == "Work 0 about solvers");
    CHECK(has(t.press("hhs"), "Sort this list: this list has a fixed order"));
}

TEST_CASE("an item without files opens its web page") {
    Terminal t;
    t.add("With a DOI", "A", {{"doi", "10.1000/cited"}});
    t.add("Preprint", "B", {{"eprint", "2101.00001"}});
    t.add("Nothing", "C", {{"url", "file:///etc/passwd"}});
    t.start();
    t.press("l/with", {kEnter, kEnter});
    CHECK(has(t.screen(), "so this opened https://doi.org/10.1000/cited"));
    t.press("/preprint", {kEnter, Event::ArrowRight});
    t.press("o");
    CHECK(t.shown == std::vector<std::string>{"https://doi.org/10.1000/cited",
                                              "https://arxiv.org/abs/2101.00001",
                                              "https://arxiv.org/abs/2101.00001"});
    t.press("/nothing", {kEnter, kEnter});  // only web pages are opened
    CHECK(t.shown.size() == 3);
    CHECK(has(t.screen(), "Files of anonnothing"));
    // A file can still be attached, and then Enter shows the files.
    std::ofstream(t.folder.path / "paper.txt") << "text";
    t.press("h/with", {kEnter});
    t.press("fa" + (t.folder.path / "paper.txt").string(), {kEnter});
    t.press("h", {kEnter});
    CHECK(has(t.screen(), "paper.txt"));
    CHECK(t.shown.size() == 3);
}

TEST_CASE("slow work does not hold up the rest") {
    Terminal t;
    t.add("First", "A", {{"doi", "10.1000/cited"}});
    t.add("Second", "A");
    t.start();
    std::ofstream(t.folder.path / "refs.bib") << "@book{x, title={From a file}}";
    t.hold = true;
    std::string screen = t.press("la" + (t.folder.path / "refs.bib").string(), {kEnter});
    CHECK(has(screen, "Adding refs.bib …"));
    CHECK(has(t.press("/first", {kEnter}), "1/1"));
    CHECK(has(t.press("c"), "Adding refs.bib … and 1 more"));
    CHECK(has(t.press("a"), "Add: still loading"));
    t.press("h");
    screen = t.press("q");
    INFO(screen);
    CHECK(has(screen, "Not finished yet: Adding refs.bib. Quit anyway? y/n"));
    t.press("n");
    CHECK_FALSE(t.ended);
    t.hold = false;
    t.finish_jobs();
    CHECK_FALSE(has(t.screen(), "Adding refs.bib …"));
    CHECK(has(t.press("", {kEscape}), "From a file"));
    t.press("q");
    CHECK(t.ended);
}

TEST_CASE("the list is there in every size") {
    Terminal t;
    for (int i = 0; i < 30; ++i) t.add("Item " + std::to_string(i), "Coll");
    t.start();
    for (auto [width, height, lines] :
         {std::array{200, 60, 30}, {80, 24, 10}, {60, 20, 8}, {40, 10, 4}, {20, 5, 0}}) {
        INFO(width << " x " << height);
        t.press("h");
        CHECK(has(t.screen(width, height), "All items") == (lines > 0));
        t.press("l");
        t.screen(width, height);  // after this one the list knows its height
        const std::string screen = t.screen(width, height);
        int found = 0;
        for (size_t at = 0; (at = screen.find("Item ", at)) != screen.npos; ++at) ++found;
        CHECK(found >= lines);
        CHECK(has(screen, "^P commands"));
    }
}

TEST_CASE("long lists come in parts") {
    Terminal t;
    std::string bibliography;
    for (int i = 0; i < 450; ++i)
        bibliography += "@book{k" + std::to_string(i) + ", title={Number " + std::to_string(i) + "}}\n";
    t.client->call("bibtex.import", {{"text", bibliography}});
    t.start();
    t.press("l");
    CHECK(t.app->list().rows().size() == 200);
    CHECK(has(t.press("G"), "450/450"));
    CHECK(t.app->list().rows().size() == 450);
    CHECK(has(t.press("g"), "1/450"));
}

TEST_CASE("all items of a collection are marked and copied") {
    Terminal t;
    std::string bibliography;
    for (int i = 100; i < 550; ++i)
        bibliography += "@book{k" + std::to_string(i) + ", title={Number " + std::to_string(i) + "}" +
                        (i < 547 ? ", doi={10.1000/" + std::to_string(i) + "}" : "") + "}\n";
    const json big = t.client->call("collection.find", {{"path", "Big"}, {"create", true}});
    t.client->call("bibtex.import", {{"text", bibliography}, {"defaults", {{"collections", {big["id"]}}}}});
    t.add("Alone", "Small", {{"doi", "10.1000/cited"}});
    t.start();

    // From the left, and also what is not loaded yet.
    CHECK(has(t.press("jv"), "● 450  Big"));
    CHECK(t.app->list().rows().size() == 450);
    CHECK(t.app->list().marked() == 450);
    t.press("v");
    CHECK(t.app->list().marked() == 0);
    t.press("s/title", {kEnter, kEnter});
    CHECK(t.app->list().rows().size() == 200);
    t.press("v");
    CHECK(t.app->list().marked() == 450);

    // In the order of the list, and the same into the file.
    std::string screen = t.choose("copy titles");
    CHECK(has(screen, "Copied 450 titles, also to /tmp/bibterm-"));
    std::string expected;
    for (int i = 100; i < 550; ++i) expected += (i > 100 ? "\nNumber " : "Number ") + std::to_string(i);
    REQUIRE(t.copied.size() == 1);
    CHECK(t.copied[0] == expected);
    const std::string file = Terminal::text_file(screen);
    CHECK(read_file(file) == expected + "\n");
    CHECK((fs::status(file).permissions() & fs::perms::mask) == fs::perms(0600));
    screen = t.choose("copy dois");
    CHECK(has(screen, "Copied 447 DOIs (3 have none), also to /tmp/bibterm-"));
    CHECK(Terminal::text_file(screen) != file);
    CHECK(t.copied[1].starts_with("10.1000/100\n10.1000/101\n"));
    CHECK(has(t.press("y"), "Copied 450 citation keys, also to /tmp/bibterm-"));
    CHECK(t.copied[2].starts_with("k100,k101,"));
    CHECK(has(t.choose("copy pdf"), "There is no PDF here"));

    // Only what a search finds.
    t.press("", {kEscape});
    t.press("/title:number 54*", {kEnter});
    const size_t found = t.app->list().rows().size();
    CHECK(found < 450);
    t.press("v");
    CHECK(t.app->list().marked() == found);
    // Nothing stays marked in another collection. There, it is about the current line.
    CHECK(has(t.press("hjl"), "1/1  Small"));
    CHECK(t.app->list().marked() == 0);
    CHECK(has(t.choose("copy dois"), "Copied 10.1000/cited, also to /tmp/bibterm-"));
    CHECK(t.copied.size() == 4);
    CHECK(t.texts.size() == 4);

    // Works that are not in the library. Each hundred of them is a request, so these are not all loaded.
    t.press("c");
    const size_t loaded = t.app->list().rows().size();
    CHECK(has(t.press("v"), "Only the " + std::to_string(loaded) + " that are loaded, of 250; G loads more"));
    CHECK(has(t.choose("copy titles"), "Copied " + std::to_string(loaded) + " titles"));
    CHECK(has(t.choose("copy pdf"), "only for items in your library"));
    t.press("", {kEscape});
    CHECK(t.copied.size() == 5);
}

TEST_CASE("paths of PDFs are copied, and the files are there") {
    Terminal t;
    auto attach = [&](const json& item, const std::string& name, const std::string& content,
                      uintmax_t size = 0) {
        const fs::path file = t.folder.path / "upload";
        std::ofstream(file) << content;
        if (size) fs::resize_file(file, size);
        const std::string hash = t.client->upload(file);
        t.client->call("file.add", {{"item", item["id"]},
                                    {"file", {{"hash", hash}, {"name", name}, {"role", "attachment"}}}});
        return hash;
    };
    auto lines = [](const std::string& s) {
        std::vector<std::string> out;
        std::istringstream in(s);
        for (std::string line; std::getline(in, line);) out.push_back(line);
        return out;
    };
    const json one = t.add("One", "A"), two = t.add("Two", "A");
    t.add("Three", "A");
    attach(one, "first.pdf", "1");
    attach(one, "notes.txt", "no");
    attach(one, "SECOND.PDF", "2");
    const std::string lost = attach(two, "third.pdf", "3");
    t.start();
    t.press("jls/title", {kEnter, kEnter});
    CHECK(has(t.press("v"), "● 3"));
    CHECK(has(t.choose("copy pdf"), "Copied 3 PDF paths (1 has none), also to /tmp/bibterm-"));
    CHECK(t.progress.size() == 3);
    REQUIRE(t.copied.size() == 1);
    const auto paths = lines(t.copied[0]);
    REQUIRE(paths.size() == 3);
    for (size_t i = 0; i < 3; ++i) {
        CHECK(fs::path(paths[i]).is_absolute());
        CHECK(read_file(paths[i]) == std::to_string(i + 1));
    }
    CHECK(paths[1].ends_with("/SECOND.PDF"));

    // They are not fetched again, and one that was changed here stays as it is.
    std::ofstream(paths[0]) << "changed";
    CHECK(has(t.choose("copy pdf"), "Copied 3 PDF paths"));
    CHECK(t.progress.size() == 3);
    CHECK(t.copied[1] == t.copied[0]);
    CHECK(read_file(paths[0]) == "changed");

    // One that cannot be read does not keep the others back.
    fs::remove_all(fs::path(paths[2]).parent_path());
    fs::remove(t.folder.path / "data" / "files" / lost.substr(0, 2) / lost);
    CHECK(has(t.choose("copy pdf"), "Copied 2 PDF paths (1 has none); not third.pdf: "));
    CHECK(lines(t.copied[2]).size() == 2);

    // Much data is fetched only if the user agrees.
    attach(t.add("Four", "B"), "large.pdf", "4", 100'000'001);
    t.app->changed();
    t.finish_jobs();
    t.press("hjl");
    CHECK(has(t.choose("copy pdf"), "Fetch 1 PDF (100 MB) to this computer first? y/n"));
    t.press("n");
    CHECK(t.copied.size() == 3);
    t.choose("copy pdf");
    CHECK(has(t.press("y"), "/tmp/bibterm-"));
    REQUIRE(t.copied.size() == 4);
    CHECK(fs::file_size(t.copied[3]) == 100'000'001);
    // The engine still reads the large one, and would leave something in this folder.
    while (!Engine(t.folder.path / "data").work()) continue;
}

TEST_CASE("changes of a copy are noticed without reading all files") {
    Terminal t;
    const json item = t.add("One", "A");
    std::ofstream(t.folder.path / "upload") << "before";
    t.client->call(
        "file.add",
        {{"item", item["id"]},
         {"file",
          {{"hash", t.client->upload(t.folder.path / "upload")}, {"name", "a.pdf"}, {"role", "main"}}}});
    const json now = t.client->call("record.get", {{"kind", "item"}, {"id", item["id"]}});
    Workspace workspace;
    CHECK_FALSE(workspace.has(*t.client, now, now["files"][0]));
    json copy = workspace.open(*t.client, now, now["files"][0]);
    const fs::path path = workspace.path(copy);
    CHECK(workspace.has(*t.client, now, now["files"][0]));
    CHECK_FALSE(workspace.changed(copy));
    // The same size and the same time as before.
    const auto time = fs::last_write_time(path);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    std::ofstream(path) << "behind";
    fs::last_write_time(path, time);
    CHECK(workspace.changed(copy));
    CHECK_FALSE(workspace.upload(*t.client, copy));
    CHECK_FALSE(workspace.changed(copy));
    // The same content, but written again.
    std::ofstream(path) << "behind";
    CHECK_FALSE(workspace.changed(copy));
    copy.erase("stamp");  // as in older versions
    CHECK_FALSE(workspace.changed(copy));
    std::ofstream(path) << "after";
    CHECK(workspace.changed(copy));
}

TEST_CASE("the screen survives mistakes, changes by others and a lost connection") {
    Terminal t;
    t.add("First", "A");
    t.start();
    CHECK(has(t.press("l/(", {kEnter}), "search: "));  // not a valid search
    t.press("", {kEscape});
    t.press("", {kEscape});
    CHECK(has(t.screen(), "First"));
    CHECK(has(t.press("i"), "What is"));
    t.press("q");
    // Another client adds something. The cursor stays where it was.
    const std::string id = t.app->list().current()->id;
    t.add("Second", "A");
    t.app->changed();
    t.finish_jobs();
    CHECK(has(t.screen(), "Second"));
    CHECK(t.app->list().current()->id == id);
    // The engine is gone. The next key starts another one.
    t.client = std::make_unique<Client>(json{{"data", (t.folder.path / "data").string()}});
    std::system(
        ("pkill -9 -f -- 'bibterm-engine --stdio --data " + (t.folder.path / "data").string() + "'").c_str());
    const std::string lost = t.press("r");
    CHECK((has(lost, "connection lost") || has(lost, "the engine closed the connection")));
    t.press("/second", {kEnter});
    CHECK(t.app->list().rows().size() == 1);
}
