// Moving the data folder to another place, while others use it, and with interruptions.
#include <signal.h>
#include <sys/wait.h>

#include <chrono>
#include <fstream>
#include <thread>

#include "engine/location.hpp"
#include "helpers.hpp"

namespace {

const Engine::Progress kGoOn = [](size_t, size_t) { return true; };

std::set<std::string> beside(const fs::path& folder) {
    std::set<std::string> out;
    for (auto& entry : fs::directory_iterator(folder)) out.insert(entry.path().filename());
    return out;
}

// Everything that a frontend can see of a library.
std::string all_of(Engine& e) {
    std::string out;
    for (auto kind : {"item", "collection", "library", "type", "search", "setting"})
        out += text(e.list(kind));
    for (auto& item : e.list("item")) out += text(e.history("item", item["id"]));
    return out + e.identity();
}

json with_file(Engine& e, const std::string& title, const std::string& content, const char* ending = ".txt") {
    return e.create("item", {{"fields", {{"title", title}}}},
                    json::array({{{"hash", store(e, content)}, {"name", title + ending}}}));
}

}  // namespace

TEST_CASE("the data folder moves with everything") {
    Folder folder;
    const fs::path from = folder.path / "old place", to = folder.path / "new" / "place";
    std::string before, gone;
    {
        Engine e(from);
        e.collection("main", "HPC/GPU", true);
        const json first = with_file(e, "First", "one"), second = with_file(e, "Second", "two");
        e.edit("item", first["id"], json::array({{{"path", "/tags"}, {"add", "new"}}}));
        e.commit_file(second["id"], second["files"][0]["id"], store(e, "two, changed"),
                      json::array({second["files"][0]["versions"][0]["id"]}));
        gone = make(e, "Removed")["id"];
        e.remove("item", gone);
        e.work();
        e.backup_done(e.last_change());
        before = all_of(e);

        size_t files = 0;
        const json moved = e.move(to, [&](size_t done, size_t all) { return files = all, done <= all; });
        CHECK(files == 3);
        CHECK(moved["items"] == 2);
        CHECK(moved["files"] == 3);
        CHECK(moved["lost"] == 0);
        // Whoever still has the old one open is told, and cannot write there.
        CHECK(code_of([&] { make(e, "Too late"); }) == "unreachable");
        CHECK(code_of([&] { e.changes(0); }) == "unreachable");
        CHECK(all_of(e) == before);  // but it is all still there
    }
    CHECK(beside(folder.path / "new") == std::set<std::string>{"place"});  // nothing else is left
    Engine e(to);
    CHECK(all_of(e) == before);
    CHECK(e.check(false)["problems"].empty());
    CHECK(e.history("item", gone).size() == 2);
    CHECK(e.backup_status()["changes"] == 0);
    CHECK(e.work_status()["text"] == 0);  // the documents need not be read again
    CHECK(e.search("text:two", "title", 0, 0)["total"] == 1);
    make(e, "Third");

    // The old place leads to the new one, also over several moves.
    CHECK(data_folder(from) == to);
    CHECK(code_of([&] { use_data(from); }) == "invalid");
    e.move(folder.path / "third", kGoOn);
    CHECK(data_folder(from) == folder.path / "third");
    fs::rename(folder.path / "third", folder.path / "somewhere");
    CHECK(code_of([&] { data_folder(from); }) == "not_found");
    // Without the sign, the old folder is a library again.
    fs::remove(from / kMoved);
    CHECK(data_folder(from) == from);
    Engine old(from);
    CHECK(all_of(old) == before);
}

TEST_CASE("a move that is not possible changes nothing") {
    Folder folder;
    Engine e(folder.path / "data");
    const json item = with_file(e, "First", "one");
    const std::string before = all_of(e);
    fs::create_directories(folder.path / "full" / "x");
    fs::create_directories(folder.path / "empty");
    for (auto target : {"full", "data", "data/inside", "."})
        CHECK(code_of([&] { e.move((folder.path / target).lexically_normal(), kGoOn); }) == "invalid");
    CHECK(code_of([&] { e.move(folder.path / "stopped", [](size_t, size_t) { return false; }); }) ==
          "failed");
    CHECK(beside(folder.path) == std::set<std::string>{"data", "empty", "full"});
    CHECK(all_of(e) == before);
    make(e, "Still works");

    // A file that is damaged or missing does not hold it up, and is reported.
    const std::string hash = item["files"][0]["versions"][0]["hash"];
    with_file(e, "Second", "two");
    std::ofstream(e.files().path(hash)) << "xxx";
    fs::remove(e.files().path(sha256("two")));
    CHECK(e.move(folder.path / "empty", kGoOn)["lost"] == 2);
    CHECK(read_file(Engine(folder.path / "empty").files().path(hash)) == "xxx");
}

TEST_CASE("nothing is lost if others write during a move") {
    Folder folder;
    const fs::path from = folder.path / "old", to = folder.path / "new";
    {
        Engine create(from);
    }
    // They write until some time after the move, however long it takes. The limit is for a test that fails.
    const fs::path enough = folder.path / "enough";
    const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(40);
    auto go_on = [&] { return !fs::exists(enough) && std::chrono::steady_clock::now() < limit; };
    std::vector<pid_t> writers;
    for (int w = 0; w < 4; ++w) {
        const pid_t child = fork();
        if (child == 0) {
            // As a client does: when the engine says that it is unreachable, it takes a new one.
            std::ofstream confirmed(folder.path / ("confirmed" + std::to_string(w)));
            int written = 0;
            while (go_on()) try {
                    Engine e(data_folder(from));
                    for (; go_on(); ++written) {
                        const std::string name = "w" + std::to_string(w) + "-" + std::to_string(written);
                        e.create("item", {{"citekey", name}, {"fields", {{"title", name}}}},
                                 json::array({{{"hash", store(e, name)}, {"name", "f.txt"}}}));
                        confirmed << name << std::endl;
                    }
                } catch (const std::exception&) {
                }
            _exit(0);
        }
        writers.push_back(child);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(700));
    {
        Engine(from).move(to, kGoOn);
    }
    const int64_t at_the_move = Engine(to).last_change();
    for (int i = 0; i < 100 && Engine(to).last_change() < at_the_move + 50; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    std::ofstream(enough) << "\n";
    for (const pid_t writer : writers) waitpid(writer, nullptr, 0);
    Engine e(to);
    size_t count = 0;
    for (int w = 0; w < 4; ++w) {
        std::ifstream confirmed(folder.path / ("confirmed" + std::to_string(w)));
        for (std::string name; confirmed >> name; ++count)
            CHECK_MESSAGE(code_of([&] { e.get("item", name); }) == "no error", name);
    }
    MESSAGE("confirmed writes checked: " << count);
    CHECK(count > 20);
    CHECK(e.last_change() >= at_the_move + 50);  // they went on in the new place
    CHECK(e.check(false)["problems"].empty());
}

TEST_CASE("a move that is killed leaves one library that works") {
    Folder folder;
    const fs::path from = folder.path / "old", to = folder.path / "new";
    std::string before;
    {
        Engine e(from);
        for (int i = 0; i < 30; ++i)
            with_file(e, "Item " + std::to_string(i), std::string(200'000, 'a') + std::to_string(i), ".data");
        before = all_of(e);
    }
    int interrupted = 0;
    for (int delay = 2; delay < 400 && !fs::exists(to); delay = delay * 5 / 4 + 1) {
        const pid_t child = fork();
        if (child == 0) {
            try {
                Engine(from).move(to, kGoOn);
            } catch (const std::exception&) {
            }
            _exit(0);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(delay));
        kill(child, SIGKILL);
        int status = 0;
        waitpid(child, &status, 0);
        interrupted += WIFSIGNALED(status);
        const fs::path now = data_folder(from);
        if (delay > 100) {  // the background process removes what is left, whatever is moved where later
            Engine(now).work();
            CHECK(beside(folder.path).size() == (fs::exists(to) ? 2 : 1));
        }
        CHECK((now == from || now == to));
        Engine e(now);
        CHECK(all_of(e) == before);
    }
    CHECK(interrupted > 3);
    if (!fs::exists(to)) Engine(from).move(to, kGoOn);
    CHECK(beside(folder.path) == std::set<std::string>{"new", "old"});  // earlier attempts are cleaned up
    if (fs::exists(from / kMoved)) CHECK(data_folder(from) == to);
    CHECK(Engine(to).check(false)["problems"].empty());
}
