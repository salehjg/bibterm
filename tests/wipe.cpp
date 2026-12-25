// Deleting everything: completely, also if it is interrupted, and while others use the library.
#include <signal.h>
#include <sys/wait.h>

#include <chrono>
#include <fstream>

#include "helpers.hpp"

namespace {

// The files below `folder` whose name or content has this word.
std::vector<std::string> mentions(const fs::path& folder, const std::string& word) {
    std::vector<std::string> out;
    for (auto& entry : fs::recursive_directory_iterator(folder))
        if (entry.path().filename().string().find(word) != std::string::npos ||
            (entry.is_regular_file() && read_file(entry.path()).find(word) != std::string::npos))
            out.push_back(entry.path().lexically_relative(folder));
    return out;
}

// What a frontend sees of a library, without times.
std::string looks(Engine& e) {
    json out;
    for (auto kind : {"item", "collection", "library", "type", "search", "setting"})
        for (json record : e.list(kind)) {
            for (auto name : {"created", "modified", "data"}) record.erase(name);
            out[kind].push_back(record);
        }
    return text(out);
}

json with_file(Engine& e, const std::string& title, const std::string& content) {
    return e.create("item", {{"fields", {{"title", title}}}},
                    json::array({{{"hash", store(e, content)}, {"name", title + ".txt"}}}));
}

}  // namespace

TEST_CASE("everything is deleted, and nothing of it is left on the disk") {
    Folder folder;
    std::string empty;
    {
        Folder other;
        Engine fresh(other);
        empty = looks(fresh);
    }
    Engine e(folder);
    CHECK(looks(e) == empty);
    const std::string first_identity = e.identity();
    // Everything that can hold something of the user. The word is in all of it.
    e.edit("setting", "main", json::array({{{"path", "/ai_url"}, {"new", "http://127.0.0.1:1/zebra"}}}));
    e.collection("main", "zebra/zebra two", true);
    e.create("search", {{"id", "zebra"}, {"query", "zebra"}});
    e.create("type", {{"id", "zebra"}, {"name", "zebra"}, {"extends", "other"}});
    const json first = with_file(e, "First zebra", "zebra text"),
               second = with_file(e, "Second zebra", "one more zebra");
    e.commit_file(first["id"], first["files"][0]["id"], store(e, "a newer zebra"),
                  json::array({first["files"][0]["versions"][0]["id"]}));
    e.edit("item", second["id"], json::array({{{"path", "/trashed"}, {"new", true}}}));
    e.remove("item", make(e, "Removed zebra")["id"]);
    store(e, "a zebra that belongs to nothing");
    e.work();
    e.reindex();
    e.backup_done(e.last_change());
    for (auto name :
         {"damaged-x.txt", "bibterm.db.damaged-x", "rebuild-x.db", "cache/snapshot-x", "files/tmp/x"})
        std::ofstream(folder.path / name) << "zebra";
    fs::create_directories(folder.path / "journal" / "damaged-x");
    std::ofstream(folder.path / "journal" / "damaged-x" / "000000000001.jsonl") << "zebra";
    std::ofstream(folder.path / "mine.txt") << "not from bibterm";
    CHECK(mentions(folder, "zebra").size() > 12);
    CHECK(e.search("text:newer", "title", 0, 0)["total"] == 1);

    // Asking changes nothing, and neither do wrong words.
    const std::string before = looks(e);
    const int64_t last = e.last_change();
    const json there = e.wipe("");
    CHECK(there["items"] == 2);
    CHECK(there["trashed"] == 1);
    CHECK(there["files"] == 2);
    CHECK(there["collections"] == 2);
    CHECK(there["confirm"] == "delete 2 items");
    for (auto words : {"yes", "delete 1 item", "delete 2 item", "Delete 2 items", "delete 2 items "})
        CHECK(code_of([&] { e.wipe(words); }) == "invalid");
    CHECK(looks(e) == before);
    CHECK(e.last_change() == last);
    // Somebody adds something at the last moment.
    make(e, "Third zebra");
    CHECK(code_of([&] { e.wipe("delete 2 items"); }) == "invalid");

    CHECK(e.wipe("delete 3 items")["items"] == 3);
    CHECK(mentions(folder, "zebra") == std::vector<std::string>{});
    CHECK(mentions(folder, "damaged-") == std::vector<std::string>{});
    CHECK(fs::exists(folder.path / "mine.txt"));
    auto as_new = [&](Engine& now) {
        CHECK(looks(now) == empty);
        CHECK(now.identity() != first_identity);  // so no backup or copy of the old one is taken for this
        CHECK(now.search("", "title", 0, 0)["total"] == 0);
        CHECK(now.search("text:zebra", "title", 0, 0)["total"] == 0);
        CHECK(now.wipe("")["confirm"] == "delete 0 items");
        CHECK_FALSE(now.backup_status().contains("time"));
        CHECK(now.check(false)["problems"].empty());
        now.require_new();  // a backup can be restored into it
    };
    as_new(e);
    CHECK(e.last_change() > last);
    {
        Engine again(folder);
        as_new(again);
    }
    // It works as before.
    with_file(e, "A horse", "text about horses");
    e.work();
    CHECK(e.search("text:horses", "title", 0, 0)["total"] == 1);
    CHECK(e.check(false)["problems"].empty());
    CHECK(e.wipe("delete 1 item")["files"] == 1);
    CHECK(mentions(folder, "horse") == std::vector<std::string>{});
}

TEST_CASE("a damaged library can be deleted, too") {
    Folder folder;
    {
        Engine e(folder);
        make(e, "Zebra one");
        make(e, "Zebra two");
        Sqlite(folder.path / "bibterm.db")
            .exec(
                "UPDATE record SET json = 'zebra{' WHERE id = (SELECT min(id) FROM record WHERE kind = "
                "'item')");
        CHECK(code_of([&] { e.list("item"); }) == "damaged");
    }
    Engine e(folder);
    CHECK(e.wipe("")["items"] == 2);
    e.wipe("delete 2 items");
    CHECK(mentions(folder, "ebra") == std::vector<std::string>{});
    CHECK(e.check(false)["problems"].empty());
}

TEST_CASE("cleaning up later keeps what is new") {
    Folder folder;
    json item;
    {
        Engine e(folder);
        with_file(e, "Zebra", "an old zebra");
        const std::string old = e.files().path(sha256("an old zebra"));
        // The disk makes trouble: this cannot be removed.
        fs::create_directories(folder.path / "cache" / "snapshot-x" / "y");
        fs::permissions(folder.path / "cache" / "snapshot-x", fs::perms::owner_read | fs::perms::owner_exec);
        if (geteuid() != 0)
            CHECK(code_of([&] { e.wipe("delete 1 item"); }) == "failed");
        else
            e.wipe("delete 1 item");
        CHECK(e.wipe("")["items"] == 0);
        CHECK_FALSE(fs::exists(old));
        // Somebody goes on at once, also with a second version.
        item = with_file(e, "Horse", "a horse");
        e.commit_file(item["id"], item["files"][0]["id"], store(e, "a newer horse"),
                      json::array({item["files"][0]["versions"][0]["id"]}));
        write_file(folder.path / "wiping.json", json{{"identity", e.identity()}}.dump());
    }
    if (fs::exists(folder.path / "cache" / "snapshot-x"))  // root could remove it at once
        fs::permissions(folder.path / "cache" / "snapshot-x", fs::perms::owner_all);
    Engine e(folder);
    CHECK_FALSE(fs::exists(folder.path / "wiping.json"));
    CHECK_FALSE(fs::exists(folder.path / "cache" / "snapshot-x"));
    CHECK(mentions(folder, "ebra") == std::vector<std::string>{});
    CHECK(e.check(false)["problems"].empty());
    for (auto text : {"a horse", "a newer horse"}) CHECK(e.files().intact(sha256(text)));
    CHECK(e.history("item", item["id"]).size() == 2);
}

TEST_CASE("who has the library open is told that everything was deleted") {
    Folder folder;
    Engine mine(folder), other(folder);
    const json item = with_file(other, "First", "one");
    CHECK(other.search("", "title", 0, 0)["total"] == 1);
    mine.wipe("delete 1 item");
    CHECK(code_of([&] { make(other, "Too late"); }) == "unreachable");
    CHECK(code_of([&] { other.changes(0); }) == "unreachable");
    CHECK(code_of([&] { other.require_place(); }) == "unreachable");
    CHECK(code_of([&] { other.wipe("delete 0 items"); }) == "unreachable");
    CHECK(other.work());  // ends at once
    make(mine, "Not too late");
    Engine again(folder);
    CHECK(again.search("", "title", 0, 0)["total"] == 1);
}

TEST_CASE("deleting everything that is killed has either happened or not") {
    Folder folder;
    int before = 0, after = 0;
    std::chrono::microseconds whole{0};  // what it takes if nobody stops it
    for (int round = 0; round <= 24; ++round) {
        const fs::path data = folder.path / std::to_string(round);
        std::string full;
        {
            Engine e(data);
            for (int i = 0; i < 25; ++i)
                with_file(e, "zebra " + std::to_string(i),
                          std::string(100'000, 'a') + "zebra " + std::to_string(i));
            full = looks(e);
        }
        const auto start = std::chrono::steady_clock::now();
        const pid_t child = fork();
        if (child == 0) {
            try {
                Engine(data).wipe("delete 25 items");
            } catch (const std::exception&) {
            }
            _exit(0);
        }
        if (round == 0) {
            waitpid(child, nullptr, 0);
            whole = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() -
                                                                          start);
            continue;
        }
        std::this_thread::sleep_for(whole * (round % 8 + 1) / 9);
        kill(child, SIGKILL);
        int status = 0;
        waitpid(child, &status, 0);
        if (!WIFSIGNALED(status)) whole = whole * 3 / 4;  // it is faster now
        Engine e(data);
        CHECK_FALSE(fs::exists(data / "wiping.json"));
        CHECK(e.check(false)["problems"].empty());
        if (e.wipe("")["items"] == 25) {
            before += WIFSIGNALED(status);
            CHECK(looks(e) == full);
        } else {
            after += WIFSIGNALED(status);
            CHECK(e.wipe("")["items"] == 0);
            CHECK(mentions(data, "zebra") == std::vector<std::string>{});
            make(e, "New");
        }
    }
    MESSAGE("killed before it was decided: " << before << ", and after: " << after);
    CHECK(before + after > 5);
}

TEST_CASE("nothing new is lost if others write while everything is deleted") {
    Folder folder;
    const fs::path data = folder.path / "data", enough = folder.path / "enough";
    {
        Engine create(data);
    }
    const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(40);
    auto go_on = [&] { return !fs::exists(enough) && std::chrono::steady_clock::now() < limit; };
    std::vector<pid_t> writers;
    for (int w = 0; w < 3; ++w) {
        const pid_t child = fork();
        if (child == 0) {
            std::ofstream confirmed(folder.path / ("confirmed" + std::to_string(w)));
            for (int written = 0; go_on();) try {
                    Engine e(data);
                    const std::string identity = e.identity();
                    for (; go_on(); ++written) {
                        const std::string name = "w" + std::to_string(w) + "-" + std::to_string(written);
                        with_file(e, name, name);
                        confirmed << identity << " " << name << std::endl;
                        // Not faster, or the words are always too old.
                        std::this_thread::sleep_for(std::chrono::milliseconds(8));
                    }
                } catch (const std::exception&) {  // it is told to connect again
                }
            _exit(0);
        }
        writers.push_back(child);
    }
    int wiped = 0;
    Engine e(data);
    for (int tries = 0; tries < 400 && wiped < 3; ++tries) {
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        // The number changes all the time, so that the words often are too old.
        wiped += code_of([&] { e.wipe(e.wipe("")["confirm"]); }) == "no error";
    }
    for (int i = 0; i < 200 && e.wipe("")["items"] < 20; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    std::ofstream(enough) << "\n";
    for (const pid_t writer : writers) waitpid(writer, nullptr, 0);
    CHECK(wiped == 3);
    size_t kept = 0, gone = 0;
    std::set<std::string> titles;
    for (auto& item : e.list("item")) titles.insert(item["fields"]["title"]);
    for (int w = 0; w < 3; ++w) {
        std::ifstream confirmed(folder.path / ("confirmed" + std::to_string(w)));
        for (std::string identity, name; confirmed >> identity >> name;)
            if (identity == e.identity()) {
                ++kept;
                CHECK_MESSAGE(titles.contains(name), name);
            } else {
                ++gone;
            }
    }
    MESSAGE("written before: " << gone << ", and after: " << kept);
    CHECK(kept >= 17);
    CHECK(titles.size() >= kept);
    CHECK(titles.size() <= kept + 3);           // one of each writer may not have been confirmed
    CHECK(e.check(false)["problems"].empty());  // no file is missing
}
