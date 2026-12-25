// The full-screen frontend without a terminal: keys go in, and the screen comes out as text. The engine is
// real.
#include <signal.h>

#include <array>
#include <deque>
#include <fstream>
#include <ftxui/screen/screen.hpp>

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
    std::vector<std::string> shown, copied;
    bool ended = false;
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
        server.key = "secret";
        connection = {{"data", (folder.path / "data").string()}};
        client = std::make_unique<Client>(connection);
        change("setting", "main",
               json::array({{{"path", "/lookup"}, {"new", "off"}},
                            {{"path", "/openalex_url"}, {"new", server.openalex()}}}));
    }
    ~Terminal() {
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
        outside.on_terminal = [](Done action) { action(); };
        outside.copy = [this](const std::string& text) { copied.push_back(text); };
        outside.show = [this](const std::string& what) { shown.push_back(what); };
        outside.quit = [this] { ended = true; };
        app = std::make_unique<App>(std::move(outside), "test", "bibterm");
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
        return screen();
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
    CHECK(bindings().size() == static_cast<size_t>(Action::quit));
    CHECK(action_for(Event::j) == action_for(Event::ArrowDown));
    CHECK(action_for(Event::Character('~')) == Action::none);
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
        t.press("v");
        CHECK(list.marked() == list.rows().size());
        t.press("v");
        CHECK(list.marked() == 0);
        t.press("v/" + word, {kEnter});
        CHECK(list.query() == word);
        CHECK(list.rows().size() == found);
        const size_t marked = list.marked();
        CHECK(marked >= found);  // those that are not found stay marked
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
    CHECK(has(t.press("hhs"), "does nothing here"));  // the collections are a tree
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
    CHECK(has(t.press("a"), "Still loading"));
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
        CHECK(has(screen, "? help"));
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
