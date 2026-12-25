// Everything a graphical interface needs, using only the protocol: this plays one. At the end, every method
// the engine has must have been used, and docs/protocol.md must describe each of them.
#include <fstream>
#include <thread>

#include "client/client.hpp"
#include "fake_server.hpp"
#include "helpers.hpp"

namespace {

std::set<std::string> used{"hello"};
std::vector<std::pair<std::string, json>> calls;

struct Frontend : Client {
    using Client::Client;
    json call(const std::string& method, const json& params = json::object(),
              const std::function<void(const std::string&)>& on_text = nullptr) {
        used.insert(method);
        calls.emplace_back(method, params);
        const json result = Client::call(method, params, on_text);
        if (std::getenv("BIBTERM_SHOW"))
            std::printf("%s %s\n  -> %s\n", method.c_str(), params.dump().substr(0, 300).c_str(),
                        result.dump().substr(0, 900).c_str());
        return result;
    }
    std::string put(const fs::path& folder, const std::string& content) {
        used.insert("blob.put");
        const fs::path file = folder / "upload";
        std::ofstream(file, std::ios::binary) << content;
        return upload(file);
    }
};

const char* const kPdf = R"(%PDF-1.4
1 0 obj <</Type/Catalog/Pages 2 0 R/Outlines 6 0 R>> endobj
2 0 obj <</Type/Pages/Count 1/Kids[4 0 R]>> endobj
3 0 obj <</Type/Font/Subtype/Type1/BaseFont/Helvetica>> endobj
4 0 obj <</Type/Page/Parent 2 0 R/MediaBox[0 0 612 792]/Resources<</Font<</F1 3 0 R>>>>/Contents 5 0 R
  /Annots[<</Type/Annot/Subtype/Text/Rect[9 9 20 20]/Contents(a comment)>>]>> endobj
5 0 obj <</Length 62>> stream
BT /F1 20 Tf 50 700 Td (Interfaces for everybody here) Tj ET  
endstream endobj
6 0 obj <</Type/Outlines/First 7 0 R/Last 7 0 R/Count 1>> endobj
7 0 obj <</Title(Chapter one)/Parent 6 0 R/Dest[4 0 R/Fit]>> endobj
trailer <</Root 1 0 R>>
)";

}  // namespace

TEST_CASE("a frontend can do everything through the protocol") {
    Folder folder;
    fs::create_directories(folder.path / "client");
    const fs::path mine = folder.path / "client";
    const json connection{{"data", (folder.path / "data").string()}};
    {
        Engine create(folder.path / "data");
    }
    Frontend gui(connection), other(connection);
    const json methods = gui.about()["methods"];

    // The sidebar and the forms.
    gui.call("record.edit", {{"kind", "setting"},
                             {"id", "main"},
                             {"changes", json::array({{{"path", "/lookup"}, {"new", "off"}}})}});
    CHECK(gui.call("record.list", {{"kind", "library"}}).size() == 1);
    const json gpu = gui.call("collection.find", {{"path", "HPC/GPU"}, {"create", true}});
    CHECK(gui.call("record.list", {{"kind", "collection"}}).size() == 2);
    CHECK(gui.call("type.get", {{"id", "book-chapter"}})["fields"].size() > 8);  // with the inherited ones

    // Dropping a file on the window.
    const std::string hash = gui.put(mine, kPdf);
    const json added = gui.call("item.import", {{"source", {{"file", {{"hash", hash}, {"name", "a.pdf"}}}}},
                                                {"defaults", {{"collections", {gpu["id"]}}}}});
    CHECK(added["status"] == "added");
    const json id = added["item"]["id"];
    CHECK(gui.call("item.import", {{"source", {{"file", {{"hash", hash}, {"name", "a.pdf"}}}}}})["status"] ==
          "exists");

    // The reader. Its text and pictures come from the engine.
    const json file{{"hash", hash}, {"name", "a.pdf"}};
    CHECK(gui.call("file.outline", file)["pages"] == 1);
    CHECK(gui.call("page.text", {{"hash", hash}, {"name", "a.pdf"}, {"page", 1}}).contains("page"));
    CHECK(gui.call("file.annotations", file)[0]["page"] == 1);
    CHECK(gui.call("file.text", file)["pages"][0] == "Interfaces for everybody here ");
    CHECK(gui.call("page.image", {{"hash", hash}, {"name", "a.pdf"}, {"page", 1}, {"dpi", 50}})["size"] >
          100);
    CHECK(gui.call("blob.get", {{"hash", hash}, {"offset", 0}, {"length", 8}})["size"] ==
          std::string(kPdf).size());
    CHECK(gui.call("blob.missing", {{"hashes", {hash, std::string(64, '0')}}}).size() == 1);

    // The list, with search as you type.
    const json second = gui.call(
        "record.create",
        {{"kind", "item"},
         {"record",
          {{"type", "book"},
           {"fields", {{"title", "Interfaces for everybody here"}, {"abstract", "Buttons and windows."}}}}}});
    const json found =
        gui.call("item.search", {{"query", "interfaces"}, {"sort", "title"}, {"limit", 1}, {"offset", 1}});
    CHECK(found["total"] == 2);
    CHECK(found["items"].size() == 1);
    CHECK(gui.call("item.count", {{"by", "type"}}).size() == 2);
    CHECK(gui.call("item.duplicates").size() == 1);
    CHECK(gui.call("work.status").contains("text"));

    // Somebody else edits the same item. This window learns of it and does not overwrite it.
    const json last = gui.call("changes.wait", {{"timeout", 0}})["last"];
    auto rename = [&](Frontend& who, const char* from, const char* to) {
        return who.call(
            "record.edit",
            {{"kind", "item"},
             {"id", id},
             {"changes", json::array({{{"path", "/fields/title"}, {"old", from}, {"new", to}}})}});
    };
    rename(other, "Interfaces for everybody here", "Theirs");
    const json seen = gui.call("changes.wait", {{"after", last}, {"timeout", 10}});
    CHECK(seen["changes"][0]["id"] == id);
    CHECK(code_of([&] { rename(gui, "Interfaces for everybody here", "Mine"); }) == "conflict");
    CHECK(gui.call("record.get", {{"kind", "item"}, {"id", id}})["fields"]["title"] == "Theirs");
    CHECK(gui.call("record.history", {{"kind", "item"}, {"id", id}}).size() == 2);
    CHECK(gui.call("record.undo", {{"kind", "item"}, {"id", id}})["fields"]["title"] ==
          "Interfaces for everybody here");

    // Notes, their versions, and all three ways out of a conflict.
    json item =
        gui.call("file.add",
                 {{"item", id},
                  {"file", {{"hash", gui.put(mine, "one\n\n\ntwo\n")}, {"name", "n.md"}, {"role", "note"}}}});
    const json note = item["files"][1]["id"], first = item["files"][1]["versions"][0]["id"];
    auto commit = [&](const char* content, const json& parents) {
        return gui.call(
            "file.commit",
            {{"item", id}, {"file", note}, {"hash", gui.put(mine, content)}, {"parents", parents}});
    };
    const json left = commit("ONE\n\n\ntwo\n", json::array({first}))["version"];
    commit("one\n\n\nTWO\n", json::array({first}));
    const json merged = gui.call("file.merge", {{"item", id}, {"file", note}});
    CHECK(merged["text"] == "ONE\n\n\nTWO\n");
    commit("three\n", json::array({first}));
    gui.call("file.pick", {{"item", id}, {"file", note}, {"version", left}});
    commit("four\n", json::array({first}));
    CHECK(gui.call("file.keep-both", {{"item", id}, {"file", note}})["files"].size() == 3);
    gui.call("file.edit", {{"item", id}, {"file", note}, {"name", "renamed.md"}});

    CHECK(gui.call("collection.tree", {{"library", "main"}})[1]["count"] == 1);

    // Identifying and exchanging references.
    const json vague = gui.call("record.create", {{"kind", "item"}, {"record", {{"type", "book"}}}});
    CHECK(gui.call("item.lookup", {{"id", vague["id"]}})["status"] ==
          "unknown");  // so nothing goes to the internet
    // Nor here. What this finds is tested in citations.cpp.
    CHECK(code_of([&] { gui.call("item.citations", {{"id", vague["id"]}, {"direction", "cited"}}); }) ==
          "not_found");
    CHECK_FALSE(gui.call("item.accept", {{"id", vague["id"]}, {"suggestion", ""}}).contains("lookup"));
    gui.call("bibtex.import", {{"text", "@book{key1, title={Read from BibTeX}}"}});
    CHECK(gui.call("bibtex.export", {{"query", "key:key1"}}).get<std::string>().starts_with("@book{key1,"));
    CHECK(gui.call("csl.export", {{"query", "key:key1"}}).size() == 1);

    // Questions. The answer appears while it is written.
    FakeServer server;
    CHECK(gui.call("ai.status")["ai"].is_null());
    gui.call("record.edit",
             {{"kind", "setting"},
              {"id", "main"},
              {"changes", json::array({{{"path", "/ai_url"}, {"new", server.url()}},
                                       {{"path", "/embedding_url"}, {"new", server.url()}}})}});
    {
        Engine(folder.path / "data").work();
    }
    CHECK(gui.call("ai.search", {{"question", "windows"}, {"limit", 1}})["passages"][0]["citekey"] ==
          second["citekey"]);
    std::string live;
    const json answer = gui.call("ai.ask", {{"question", "What are interfaces?"}, {"stream", true}},
                                 [&](const std::string& text) { live += text; });
    CHECK(live == server.answer);
    CHECK(answer["passages"][0]["cited"] == true);
    CHECK(gui.call("ai.summary", {{"id", id}}).is_string());
    server.answer = "[\"ui\"]";
    CHECK(gui.call("ai.tags", {{"id", id}}) == json::array({"ui"}));

    // One of two that are the same.
    const json twin =
        gui.call("record.create",
                 {{"kind", "item"}, {"record", {{"fields", {{"title", "A twin"}}}, {"tags", {"twin"}}}}});
    CHECK(gui.call("item.merge", {{"id", twin["id"]}, {"into", vague["id"]}})["id"] == vague["id"]);

    // Settings in words, and the data folder. This engine was told its folder, so the client has to remember
    // another.
    const json settings = gui.call("setting.list");
    CHECK(settings[0]["name"] == "lookup");
    CHECK(settings[0]["value"] == "off");
    CHECK(gui.call("data.info")["path"] == (folder.path / "data").string());
    CHECK(gui.call("data.create", {{"path", (folder.path / "second").string()}})["path"] ==
          (folder.path / "second").string());
    CHECK(gui.call("data.use", {{"path", (folder.path / "second").string()}})["used"] == false);

    // Moving that other one. This tells how far it is.
    {
        Frontend mover(json{{"data", (folder.path / "second").string()}});
        const std::string text = mover.put(mine, "a file");
        mover.call(
            "record.create",
            {{"kind", "item"}, {"record", json::object()}, {"files", {{{"hash", text}, {"name", "a.txt"}}}}});
        std::string progress;
        const json moved =
            mover.call("data.move", {{"path", (folder.path / "third").string()}, {"stream", true}},
                       [&](const std::string& piece) { progress += piece; });
        CHECK(moved["used"] == false);
        CHECK(moved["files"] == 1);
        CHECK(progress == "1 of 1 files");
        CHECK(code_of([&] { mover.call("changes.wait", {{"timeout", 0}}); }) == "unreachable");
    }

    // Looking after the data.
    CHECK(gui.call("check", {{"repair", false}})["problems"].empty());
    CHECK(gui.call("prune")["contents"].is_number());
    gui.call("reindex");
    std::ofstream(mine / "probe");
    CHECK(gui.call("backup.check", {{"folder", mine.string()}, {"probe", "probe"}}).is_object());
    const json snapshot = gui.receive("snapshot.get", json::object(), mine / "copy.db");
    used.insert({"snapshot.get", "snapshot.restore"});
    gui.call("backup.done", {{"last", snapshot["last"]}});
    CHECK(gui.call("backup.status")["changes"] == 0);
    {
        Engine create(folder.path / "new");
    }
    Frontend target(json{{"data", (folder.path / "new").string()}});
    CHECK(target.send("snapshot.restore", {{"hash", snapshot["hash"]}}, mine / "copy.db")["items"] == 4);

    // Deleting everything takes two steps, and then all others have to connect again.
    {
        Frontend other(json{{"data", (folder.path / "new").string()}});
        other.call("record.create", {{"kind", "item"}, {"record", {{"fields", {{"title", "Fifth"}}}}}});
        const std::string words = target.call("data.wipe")["confirm"];
        CHECK(words == "delete 6 items");  // one of them is in the trash
        CHECK(target.call("data.info")["items"] == 5);
        CHECK(code_of([&] { target.call("data.wipe", {{"confirm", "delete 5 items"}}); }) == "invalid");
        CHECK(target.call("data.wipe", {{"confirm", words}})["items"] == 6);
        CHECK(target.call("data.info")["items"] == 0);
        CHECK(code_of([&] { other.call("item.search"); }) == "unreachable");
    }

    // A frontend with a mistake gets an error. It can neither stop the engine nor damage the data.
    const json removal{{"kind", "item"}, {"id", id}};
    auto wrong = std::exchange(calls, {});
    wrong.emplace_back("record.remove", removal);
    for (auto& [method, params] : wrong) {
        std::set<std::string> places;
        const json flat = params.flatten();
        for (auto& [place, value] : flat.items()) places.insert(place);
        for (auto& [name, value] : params.items()) places.insert("/" + name);
        for (auto& place : places)
            for (const json& value :
                 {json(), json(-1), json(""), json("x"), json::array({1}), json{{"a", 1}}}) {
                json changed = params;
                changed[json::json_pointer(place)] = value;
                INFO(method << " " << changed.dump());
                const std::string code = code_of([&] { gui.call(method, changed); });
                CHECK(Keys{"no error", "invalid", "not_found", "conflict", "failed", "unreachable"}.contains(
                    code));
                REQUIRE(code_of([&] { gui.call("ai.search", {{"question", "windows"}}); }) == "no error");
            }
    }
    CHECK(gui.call("check")["problems"].empty());
    const json all = gui.call("item.search", {{"limit", -1}});
    CHECK(all["total"] >= 4);
    for (auto& found : all["items"])
        for (auto& f : found["files"])
            for (auto& v : f["versions"]) CHECK(v["parents"].is_array());
    CHECK(!gui.call("bibtex.export").get<std::string>().empty());

    gui.call("record.remove", removal);

    CHECK(used == methods.get<std::set<std::string>>());
    const std::string reference = read_file(fs::path(BIBTERM_SOURCE) / "docs" / "protocol.md");
    for (const std::string method : methods)
        CHECK_MESSAGE(reference.find("`" + method + "`") != std::string::npos, method << " is not described");
}
