#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <signal.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include <chrono>
#include <fstream>
#include <optional>
#include <set>
#include <sstream>

#include "client/display.hpp"
#include "client/editing.hpp"
#include "client/importing.hpp"
#include "core/bibtex.hpp"
#include "core/versions.hpp"
#include "engine/engine.hpp"
#include "engine/server.hpp"
#include "helpers.hpp"

using namespace bt;

namespace {

pid_t in_child(const std::function<void()>& work) {
    const pid_t child = fork();
    if (child == 0) {
        int status = 0;
        try {
            work();
        } catch (const std::exception& e) {
            std::fprintf(stderr, "child: %s\n", e.what());
            status = 1;
        }
        _exit(status);
    }
    return child;
}

void flip_byte(const fs::path& file, size_t at) {
    std::fstream f(file, std::ios::in | std::ios::out | std::ios::binary);
    f.seekg(static_cast<long>(at));
    const char c = static_cast<char>(f.get() ^ 1);
    f.seekp(static_cast<long>(at));
    f.put(c);
}

}  // namespace

// ---------- Small parts ----------

TEST_CASE("sha256 matches the published examples") {
    CHECK(sha256("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(sha256("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

TEST_CASE("IDs are safe names and differ") {
    Keys ids;
    for (int i = 0; i < 1000; ++i) ids.insert(new_id());
    CHECK(ids.size() == 1000);
    for (auto& id : ids) CHECK(is_slug(id));
    for (auto bad : {"", "../x", "A", "a/b", "a b", "-a", "a.b"}) CHECK_FALSE(is_slug(bad));
}

TEST_CASE("BibTeX is read") {
    const BibFile file = read_bibtex(R"(
@string{joss = "Journal of " # {Software}}
@comment{ignored @article{x, title={no}} }
An address like me@example.org is just text.
@article(paren, title = "A {"}quoted{"} title", year = 2020)
@Article{Key1, Author = {M{\"u}ller, J{\"o}rg AND x and Ludwig van Beethoven and {World Health and Food}},
  title = {Stra{\ss}e, \'Etude, Erd\H{o}s, \v{S}koda, {\'{\i}}, na\"\i ve, 5\% \& {GPU}}, journal = joss,
  year = 2021, month = apr, url = {http://a.b/c_d%20e}, pages = {1--9},}
@book{unclosed, title = {oops
@book{after, title = {Fine}, year = {in press}, month = spring}
)");
    REQUIRE(file.entries.size() == 3);
    CHECK(file.problems.size() == 1);
    CHECK(file.entries[0]["fields"]["title"] == "A {\"}quoted{\"} title");
    const json& fields = file.entries[1]["fields"];
    CHECK(file.entries[1]["type"] == "article");
    CHECK(fields["author"][0] == "Müller, Jörg AND x");
    CHECK(fields["author"][1] == "van Beethoven, Ludwig");
    CHECK(fields["author"][2] == "{World Health and Food}");
    CHECK(fields["title"] == "Straße, Étude, Erdős, Škoda, í, naïve, 5% & {GPU}");
    CHECK(fields["journal"] == "Journal of Software");
    CHECK(fields["date"] == "2021-04");
    CHECK(fields["url"] == "http://a.b/c_d%20e");
    CHECK(file.entries[2]["fields"]["date"] == "in press");
    CHECK(file.entries[2]["fields"]["month"] == "spring");
}

TEST_CASE("BibTeX survives writing and reading") {
    const json entry{{"type", "article"},
                     {"citekey", "k"},
                     {"fields",
                      {{"title", "100% of {GPU} & #1 a_b $x_1$"},
                       {"price", "\\$5"},
                       {"author", {"Müller, Jörg", "{A and B}"}},
                       {"date", "2021-12"},
                       {"url", "http://a.b/c_d%20e#f"},
                       {"my-field", "ünï"},
                       {"doi", "10.1/a_b"}}}};
    const BibFile again = read_bibtex(write_bibtex(entry));
    REQUIRE(again.entries.size() == 1);
    CHECK(again.problems.empty());
    CHECK(again.entries[0] == entry);
    CHECK(write_bibtex(entry).find("100\\% of {GPU} \\& \\#1 a\\_b $x_1$") != std::string::npos);
    // A stray brace must not break the rest of the file.
    json stray = entry;
    stray["fields"] = {{"title", "a } b"}};
    CHECK(read_bibtex(write_bibtex(stray) + write_bibtex(entry)).entries.size() == 2);
}

TEST_CASE("citation keys") {
    CHECK(make_citekey(
              {{"author", {"Waskom, Michael"}}, {"date", "2021-04-06"}, {"title", "The seaborn: plots"}}) ==
          "waskom2021seaborn");
    CHECK(make_citekey({{"author", {"van der Müßig, X"}}, {"title", "On {GPU}s"}}) == "vandermussiggpus");
    CHECK(make_citekey({{"title", "王"}}) == "anon");
    CHECK(make_citekey(json::object()) == "anon");
    CHECK(make_citekey({{"author", {"Jane Doe"}}, {"title", "A GPU"}}) == "doegpu");
    for (auto bad : {"", "a b", "a,b", "a{b", "a\nb"}) CHECK_FALSE(is_citekey(bad));
}

// ---------- Rules ----------

TEST_CASE("edits never overwrite what the client has not seen") {
    Folder folder;
    Engine laptop(folder), desktop(folder);
    const std::string id = make(laptop, "Old")["id"];
    laptop.edit("item", id,
                json::array({{{"path", "/fields/title"}, {"old", "Old"}, {"new", "From laptop"}}}));

    // Another field: both edits survive.
    desktop.edit("item", id, json::array({{{"path", "/fields/note"}, {"new", "x"}}}));
    CHECK(desktop.get("item", id)["fields"] == json{{"title", "From laptop"}, {"note", "x"}});

    // The same field, based on the old value: refused, with both values.
    try {
        desktop.edit("item", id,
                     json::array({{{"path", "/fields/title"}, {"old", "Old"}, {"new", "From desktop"}},
                                  {{"path", "/fields/note"}, {"old", "x"}, {"new", "y"}}}));
        FAIL("expected a conflict");
    } catch (const Error& e) {
        CHECK(e.code == "conflict");
        CHECK(e.data[0]["current"] == "From laptop");
        CHECK(e.data[0]["yours"] == "From desktop");
    }
    CHECK(laptop.get("item", id)["fields"]["note"] == "x");  // nothing of a refused edit is applied

    laptop.edit("item", id, json::array({{{"path", "/tags"}, {"add", "a"}}}));
    desktop.edit("item", id,
                 json::array({{{"path", "/tags"}, {"add", "b"}}, {{"path", "/tags"}, {"add", "a"}}}));
    CHECK(laptop.get("item", id)["tags"] == json{"a", "b"});

    CHECK(code_of([&] {
              laptop.edit("item", id, json::array({{{"path", "/fields/title"}, {"add", "x"}}}));
          }) == "invalid");  // would replace the title by a list
    const json before = laptop.get("item", id);
    CHECK(laptop.edit("item", id, json::array({{{"path", "/fields/none"}, {"remove", "a"}}})) == before);
    CHECK(laptop.edit("item", id, json::array({{{"path", "/tags"}, {"add", "a"}}})) ==
          before);  // no change, no new revision
}

TEST_CASE("records are validated") {
    Folder folder;
    Engine e(folder);
    CHECK(code_of([&] { make(e, "x", {{"type", "nonsense"}}); }) == "not_found");
    CHECK(code_of([&] { make(e, "x", {{"library", "nonsense"}}); }) == "not_found");
    CHECK(code_of([&] { make(e, "x", {{"collections", {"nonsense"}}}); }) == "not_found");
    CHECK(code_of([&] { make(e, "x", {{"fields", {{"Bad Name", 1}}}}); }) == "invalid");
    CHECK(code_of([&] { make(e, "x", {{"fields", {{"a", {{"b", 1}}}}}}); }) == "invalid");
    CHECK(code_of([&] { make(e, "x", {{"unknown", 1}}); }) == "invalid");
    CHECK(code_of([&] { e.create("type", {{"id", "../evil"}, {"name", "x"}}); }) == "invalid");
    CHECK(code_of([&] { e.create("nonsense", json::object()); }) == "invalid");
    CHECK(code_of([&] {
              e.edit("setting", "main", json::array({{{"path", "/ai"}, {"new", {{"key", "/home/me/key"}}}}}));
          }) == "invalid");
    e.edit("setting", "main", json::array({{{"path", "/ai"}, {"new", {{"key", "~/key"}}}}}));
    const std::string id = make(e, "x", {{"citekey", "mine"}})["id"];
    CHECK(code_of([&] { make(e, "y", {{"citekey", "mine"}}); }) == "conflict");
    CHECK(code_of([&] { e.edit("item", id, json::array({{{"path", "/id"}, {"old", id}, {"new", "z"}}})); }) ==
          "invalid");
    CHECK(code_of([&] { e.edit("item", id, json::array({{{"path", "/files"}, {"new", 1}}})); }) == "invalid");
    CHECK(e.get("item", "mine")["id"] == id);
    CHECK(e.get("item", id.substr(0, 8))["id"] == id);
    CHECK(make(e, "Same title")["citekey"] == "anonsame");
    CHECK(make(e, "Same title")["citekey"] == "anonsamea");
}

TEST_CASE("collections, libraries and types") {
    Folder folder;
    Engine e(folder);
    const std::string gpu = e.collection("main", "HPC/GPU", true)["id"];
    CHECK(e.collection("main", "HPC/GPU", true)["id"] == gpu);
    const std::string hpc = e.collection("main", "HPC", false)["id"];
    CHECK(code_of([&] { e.collection("main", "Nope", false); }) == "not_found");
    CHECK(code_of([&] { e.edit("collection", hpc, json::array({{{"path", "/parent"}, {"new", gpu}}})); }) ==
          "invalid");
    make(e, "Item", {{"citekey", "k"}, {"collections", {gpu}}});
    CHECK(keys(e, "in:HPC") == Keys{"k"});
    CHECK(code_of([&] { e.remove("collection", hpc); }) == "conflict");
    e.remove("collection", gpu);
    CHECK(e.get("item", "k")["collections"].empty());
    CHECK(code_of([&] { e.remove("library", "main"); }) == "conflict");

    e.create("type",
             {{"id", "poster"}, {"name", "Poster"}, {"extends", "workshop-paper"}, {"fields", {"board"}}});
    const json type = e.type("poster");
    CHECK(type["bibtex"] == "inproceedings");
    const std::string fields = type["fields"].dump();
    for (auto name : {"title", "booktitle", "workshop", "board"}) CHECK(fields.find(name) != fields.npos);
    CHECK(code_of([&] { e.remove("type", "workshop-paper"); }) == "conflict");
    CHECK(code_of([&] {
              e.edit("type", "other", json::array({{{"path", "/extends"}, {"new", "poster"}}}));
          }) == "invalid");
}

TEST_CASE("undo and history") {
    Folder folder;
    Engine e(folder);
    const std::string id = make(e, "One")["id"];
    e.edit("item", id, json::array({{{"path", "/fields/title"}, {"old", "One"}, {"new", "Two"}}}));
    CHECK(e.undo("item", id)["fields"]["title"] == "One");
    CHECK(e.undo("item", id)["fields"]["title"] == "Two");
    e.remove("item", id);
    CHECK(code_of([&] { e.get("item", id); }) == "not_found");
    CHECK(e.undo("item", id)["fields"]["title"] == "Two");
    CHECK(e.history("item", id).size() == 6);
}

TEST_CASE("search") {
    Folder folder;
    Engine e(folder);
    const std::string note = store(e, "remember the zebra");
    make(e, "Sparse matrix multiplication",
         {{"citekey", "sparse"},
          {"tags", {"HPC", "read"}},
          {"fields",
           {{"author", {"Davis, Timothy"}},
            {"date", "2019-05"},
            {"doi", "10.1145/3079856"},
            {"gpu-model", "H100_x"}}}});
    make(e, "Dense matrices",
         {{"citekey", "dense"},
          {"type", "book"},
          {"fields", {{"author", {"Müller, Jörg"}}, {"date", "2022"}}}});
    make(e, "Thesis on graphs", {{"citekey", "graphs"}, {"type", "thesis"}});
    e.add_file("graphs", {{"hash", note}, {"name", "note.md"}, {"role", "note"}});
    make(e, "Gone", {{"citekey", "gone"}, {"trashed", true}});
    e.create("search", {{"id", "mine"}, {"query", "matrix OR graphs"}});

    const std::pair<std::string, Keys> cases[] = {
        {"", {"sparse", "dense", "graphs"}},
        {"matri", {"sparse", "dense"}},
        {"sparse matrix", {"sparse"}},
        {"\"matrix multiplication\"", {"sparse"}},
        {"\"multiplication matrix\"", {}},
        {"muller", {"dense"}},
        {"author:Müller", {"dense"}},
        {"title:davis", {}},
        {"zebra", {"graphs"}},
        {"note:zebra has:note", {"graphs"}},
        {"tag:hpc", {"sparse"}},
        {"-tag:hpc", {"dense", "graphs"}},
        {"year:2019", {"sparse"}},
        {"year:2020..", {"dense"}},
        {"year:..2019", {"sparse"}},
        {"year:2019..2022", {"sparse", "dense"}},
        {"-year:2019", {"dense", "graphs"}},
        {"type:thesis OR type:book", {"dense", "graphs"}},
        {"(type:thesis OR type:book) -graphs", {"dense"}},
        {"gpu-model:h100", {"sparse"}},
        {"gpu-model:h100x", {}},  // _ is not a wildcard
        {"-gpu-model:h100", {"dense", "graphs"}},
        {"has:gpu-model", {"sparse"}},
        {"10.1145/3079856", {"sparse"}},
        {"doi:10.1145", {"sparse"}},
        {"is:trashed", {"gone"}},
        {"@mine", {"sparse", "graphs"}},
        {"@mine -tag:read", {"graphs"}},
        {"key:dense", {"dense"}},
        {"lib:Main", {"sparse", "dense", "graphs"}},
        {"has:file", {"graphs"}},
        {"sparse & matrix", {"sparse"}},
        {"zz' OR 1=1", {}},
        {"tag:\"' OR 1=1 --\"", {}},
        {"NEAR(", {"error"}},
        {"a OR", {"error"}},
        {"\"open", {"error"}},
        {"a )", {"error"}},
        {"is:nonsense", {"error"}},
        {"in:Nowhere", {"error"}},
    };
    for (auto& [query, expected] : cases) {
        CAPTURE(query);
        if (expected == Keys{"error"})
            CHECK_THROWS_AS(e.search(query, "title", 10, 0), Error);
        else
            CHECK(keys(e, query) == expected);
    }
    CHECK(e.search("", "-date", 1, 0)["items"][0]["citekey"] == "dense");
    CHECK(e.search("", "title", 1, 1)["items"][0]["citekey"] == "sparse");
    CHECK(e.count("", "type").size() == 3);
    CHECK(e.count("tag:hpc", "tag") ==
          json{{{"value", "HPC"}, {"count", 1}}, {{"value", "read"}, {"count", 1}}});
    CHECK(code_of([&] { e.search("", "json; DROP TABLE item", 1, 0); }) == "invalid");
    e.create("search", {{"id", "loop"}, {"query", "matrix"}});
    CHECK(code_of([&] {
              e.edit("search", "loop",
                     json::array({{{"path", "/query"}, {"old", "matrix"}, {"new", "@loop"}}}));
              e.search("@loop", "title", 1, 0);
          }) == "invalid");
}

TEST_CASE("BibTeX import and export through the engine") {
    Folder folder;
    Engine e(folder);
    const std::string input =
        "@article{a, title={One}, journal={J}}\n@mastersthesis{a, title={Two}}\n@odd{b, title={Three}}\n"
        "@misc{c, title={Four}, eprint={1706.03762}}\n@article{bad name, title={Five}}";
    const json result = e.import_bibtex(input, {{"tags", {"t"}}});
    CHECK(result["added"] == json{"a", "aa", "b", "c"});
    CHECK(result["problems"].size() == 2);  // the second "a" was renamed, the last entry is not valid
    CHECK(e.get("item", "aa")["type"] == "thesis");
    CHECK(e.get("item", "c")["type"] == "preprint");
    CHECK(e.export_bibtex("key:b").starts_with("@odd{b,"));
    CHECK(e.export_bibtex("key:aa").starts_with("@mastersthesis{aa,"));
    CHECK(e.export_bibtex("key:a").find("entrytype") == std::string::npos);
    e.import_bibtex("@inproceedings{w, title={Six}}", {{"type", "workshop-paper"}});
    CHECK(e.get("item", "w")["type"] == "workshop-paper");
    CHECK(read_bibtex(e.export_bibtex("")).entries.size() == 5);
}

// ---------- Versions ----------

TEST_CASE("texts are merged line by line") {
    const std::string base = "one\ntwo\nthree\nfour\nfive\n";
    auto clean = [&](const std::string& ours, const std::string& theirs, const std::string& expected) {
        const Merged m = merge(base, ours, theirs, "A", "B");
        CHECK(m.conflicts == 0);
        CHECK(m.text == expected);
        CHECK(merge(base, theirs, ours, "B", "A").text == expected);
    };
    clean(base, base, base);
    clean("one\nTWO\nthree\nfour\nfive\n", base, "one\nTWO\nthree\nfour\nfive\n");
    clean("one\nTWO\nthree\nfour\nfive\n", "one\ntwo\nthree\nfour\nFIVE", "one\nTWO\nthree\nfour\nFIVE");
    clean("zero\n" + base, base + "six\n", "zero\n" + base + "six\n");
    clean("one\nthree\nfour\nfive\n", "one\ntwo\nthree\nfour\n", "one\nthree\nfour\n");
    clean("same\n", "same\n", "same\n");
    clean("", base, "");

    const Merged m = merge(base, "one\nA\nthree\nfour\nfive\n", "one\nB\nthree\nfour\nfive!\n", "x", "y");
    CHECK(m.conflicts == 1);
    CHECK(m.text == "one\n<<<<<<< x\nA\n=======\nB\n>>>>>>> y\nthree\nfour\nfive!\n");
    CHECK(merge("", "a", "b", "x", "y").text == "<<<<<<< x\na\n=======\nb\n>>>>>>> y\n");
    CHECK(merge("", "a", "", "x", "y").text == "a");

    std::string large;  // too large to compare line by line: still nothing is lost
    for (int i = 0; i < 9000; ++i) large += std::to_string(i * 7919 % 9001) + "\n";
    const Merged big =
        merge(large, "x\n" + large.substr(20000) + "y\n", "z\n" + large.substr(0, 20000), "x", "y");
    for (auto part : {"x\n", "y\n", "z\n"}) CHECK(big.text.find(part) != std::string::npos);
}

TEST_CASE("versions of a file") {
    Folder folder;
    Engine laptop(folder), desktop(folder);
    laptop.device = "laptop";
    desktop.device = "desktop";
    make(laptop, "Item", {{"citekey", "k"}});
    const json file{
        {"id", "file1"}, {"hash", store(laptop, "A\nb\nC\n")}, {"name", "n.md"}, {"role", "note"}};
    const json first = laptop.add_file("k", file);
    CHECK(laptop.add_file("k", file) == first);  // repeated after a lost connection
    const std::string a = first["files"][0]["versions"][0]["id"];
    CHECK(laptop.add_file("k", {{"hash", file["hash"]}, {"name", "n.md"}})["files"][1]["name"] == "n (2).md");
    CHECK(laptop.edit_file("k", laptop.get("item", "k")["files"][1]["id"], {{"remove", true}})["files"] ==
          first["files"]);
    auto current = [&] { return current_versions(laptop.get("item", "k")["files"][0]); };
    auto commit = [&](Engine& e, const std::string& text, const json& parents) -> std::string {
        return e.commit_file("k", "file1", store(e, text), parents)["version"];
    };

    const std::string b = commit(laptop, "A1\nb\nC\n", {a});
    CHECK(commit(laptop, "A1\nb\nC\n", {a}) == b);
    CHECK(commit(desktop, "A1\nb\nC\n", {a}) == b);  // the same edit on another device
    CHECK(commit(desktop, "A1\nb\nC\n", {b}) == b);  // no change
    CHECK(current().size() == 1);
    CHECK(laptop.search("is:conflict", "title", 1, 0)["total"] == 0);

    const std::string c = commit(desktop, "A\nb\nC2\n", {a});
    CHECK(current().size() == 2);
    CHECK(laptop.search("is:conflict", "title", 1, 0)["total"] == 1);
    CHECK(laptop.search("note:A1", "title", 1, 0)["total"] == 1);  // both versions can be found
    CHECK(laptop.search("note:C2", "title", 1, 0)["total"] == 1);
    const json item = laptop.get("item", "k");

    SUBCASE("merge") {
        const json merged = laptop.merge_file("k", "file1");
        CHECK(merged["text"] == "A1\nb\nC2\n");
        CHECK(merged["conflicts"] == 0);
        commit(laptop, merged["text"], merged["parents"]);
        CHECK(current().size() == 1);
        CHECK(laptop.get("item", "k")["files"][0]["versions"].size() == 4);
    }
    SUBCASE("a merge with the same content as one side still settles it") {
        const std::string d = commit(laptop, "A1\nb\nC\n", {b, c});
        CHECK(d != b);
        CHECK(current().size() == 1);
    }
    SUBCASE("pick one") {
        laptop.pick_version("k", "file1", c);
        CHECK(current().size() == 1);
        CHECK(read_file(laptop.files().path(current()[0]["hash"])) == "A\nb\nC2\n");
        const json before = laptop.get("item", "k");
        CHECK(laptop.pick_version("k", "file1", current()[0]["id"]) == before);
        laptop.pick_version("k", "file1", a);  // back to an old version, without a conflict
        CHECK(read_file(laptop.files().path(current()[0]["hash"])) == "A\nb\nC\n");
        CHECK(laptop.undo("item", "k")["files"] == before["files"]);
    }
    SUBCASE("keep both, with their histories") {
        const std::string c2 = commit(desktop, "A\nb\nC3\n", {c});
        const json files = laptop.keep_both("k", "file1")["files"];
        REQUIRE(files.size() == 2);
        CHECK(files[0]["versions"].size() == 2);
        CHECK(files[1]["versions"].size() == 3);
        CHECK(files[1]["name"] == "n (desktop).md");
        CHECK(current_versions(files[0])[0]["id"] == b);
        CHECK(current_versions(files[1])[0]["id"] == c2);
        // Somebody still has a copy made from what is now in the other file.
        commit(desktop, "late", {c2});
        CHECK(current().size() == 2);
    }
    SUBCASE("made from a version that is unknown here, as after restoring an old backup") {
        laptop.pick_version("k", "file1", b);
        commit(laptop, "from the future", {"never-seen"});
        CHECK(current().size() == 2);
    }
    SUBCASE("three at once") {
        commit(laptop, "A\nB3\nC\n", {a});
        CHECK(current().size() == 3);
        for (int left = 2; left > 0; --left) {
            const json merged = laptop.merge_file("k", "file1");
            commit(laptop, merged["text"], merged["parents"]);
            CHECK(current().size() == static_cast<size_t>(left));
        }
        CHECK(laptop.search("note:A1", "title", 1, 0)["total"] == 1);
        laptop.undo("item", "k");
        laptop.undo("item", "k");
        CHECK(laptop.keep_both("k", "file1")["files"].size() >= 1);
    }
    SUBCASE("only text is merged") {
        commit(laptop, std::string("PDF\0x", 5), {b});
        CHECK(code_of([&] { laptop.merge_file("k", "file1"); }) == "invalid");
    }
    CHECK(code_of([&] {
              commit(laptop, "x", {a});
              laptop.commit_file("k", "nope", store(laptop, "x"), json::array({a}));
          }) == "not_found");
    CHECK(code_of([&] { laptop.commit_file("k", "file1", sha256("not uploaded"), json::array({a})); }) ==
          "not_found");
    CHECK(code_of([&] { laptop.edit_file("k", "file1", {{"name", "../x"}}); }) == "invalid");
    CHECK(laptop.edit_file("k", "file1", {{"name", "new.md"}})["files"][0]["name"] == "new.md");
    CHECK(laptop.edit_file("k", "file1", {{"remove", true}})["files"].size() <
          laptop.undo("item", "k")["files"].size());
    CHECK(laptop.check(false)["problems"].empty());
}

TEST_CASE("the data keeps its identity") {
    Folder folder;
    std::string id;
    {
        Engine e(folder);
        id = e.identity();
        CHECK(is_slug(id));
        CHECK(code_of([&] {
                  e.edit("setting", "identity",
                         json::array({{{"path", "/data"}, {"old", id}, {"new", "x"}}}));
              }) == "invalid");
        CHECK(code_of([&] { e.remove("setting", "identity"); }) == "invalid");
    }
    fs::remove(folder.path / "bibterm.db");
    Engine::rebuild(folder);
    CHECK(Engine(folder).identity() == id);
}

// ---------- Files and portability ----------

TEST_CASE("files are stored once and an unfinished upload leaves nothing") {
    Folder folder;
    Engine e(folder);
    const std::string hash = store(e, "content");
    CHECK(hash == sha256("content"));
    CHECK(store(e, "content") == hash);
    CHECK(e.files().intact(hash));
    {
        FileStore::Writer(e.files()).write("half");
    }
    CHECK(fs::is_empty(folder.path / "files" / "tmp"));
    CHECK(code_of([&] { e.files().path("../../etc/passwd"); }) == "invalid");
    CHECK(code_of([&] {
              make(e, "x");
              e.add_file("anonx", {{"hash", sha256("other")}, {"name", "n"}});
          }) == "not_found");
}

TEST_CASE("the data folder works after moving and does not know where it was") {
    Folder first, second;
    std::string hash;
    {
        Engine e(first);
        hash = store(e, "pdf");
        make(e, "Moved", {{"citekey", "m"}});
        e.add_file("m", {{"hash", hash}, {"name", "b: c?.pdf"}});
        CHECK(code_of([&] { e.add_file("m", {{"hash", hash}, {"name", "a/b.pdf"}}); }) == "invalid");
    }
    fs::rename(first.path, second.path);
    Engine e(second);
    CHECK(keys(e, "moved") == Keys{"m"});
    CHECK(read_file(e.files().path(e.get("item", "m")["files"][0]["versions"][0]["hash"])) == "pdf");
    CHECK(e.check(false)["problems"].empty());
    for (auto& entry : fs::recursive_directory_iterator(second.path))
        if (entry.is_regular_file())
            CHECK(read_file(entry.path()).find(first.path.filename().string()) == std::string::npos);
}

// ---------- Many clients, crashes and damage ----------

TEST_CASE("many clients write at the same time") {
    Folder folder;
    std::string shared;
    {
        Engine e(folder);
        shared = make(e, "Shared")["id"];
    }
    std::vector<pid_t> children;
    for (int c = 0; c < 8; ++c)
        children.push_back(in_child([&] {
            Engine e(folder);
            for (int i = 0; i < 25; ++i) {
                const std::string name = std::to_string(c) + "-" + std::to_string(i);
                make(e, "Same title for all");  // all of them want the same citation key
                e.edit("item", shared, json::array({{{"path", "/tags"}, {"add", name}}}));
            }
        }));
    for (pid_t child : children) {
        int status = 0;
        waitpid(child, &status, 0);
        CHECK(status == 0);
    }
    Engine e(folder);
    CHECK(e.search("", "title", 0, 0)["total"] == 201);
    CHECK(e.get("item", shared)["tags"].size() == 200);
    CHECK(e.check(false)["problems"].empty());
}

TEST_CASE("many clients may be the first") {
    for (int round = 0; round < 10; ++round) {
        Folder folder;
        std::vector<pid_t> children;
        for (int c = 0; c < 8; ++c)
            children.push_back(in_child([&] {
                Engine e(folder);
                make(e, "First");
            }));
        for (pid_t child : children) {
            int status = 0;
            waitpid(child, &status, 0);
            CHECK(status == 0);
        }
        Engine e(folder);
        CHECK(e.list("item").size() == 8);
        CHECK(e.list("library").size() == 1);
        CHECK(e.check(false)["problems"].empty());
    }
}

TEST_CASE("a full disk refuses the write and damages nothing") {
    Folder folder;
    {
        Engine e(folder);
    }
    int pipes[2];
    REQUIRE(pipe(pipes) == 0);
    const pid_t child = in_child([&] {
        Engine e(folder);
        signal(SIGXFSZ, SIG_IGN);
        const rlimit limit{1 << 20, 1 << 20};  // no file can grow beyond this, much like on a full disk
        setrlimit(RLIMIT_FSIZE, &limit);
        CHECK_THROWS_AS(store(e, std::string(2 << 20, 'x')), Error);
        freopen("/dev/null", "w", stderr);  // warnings about the journal and the index are expected
        for (;;) {
            try {
                make(e, "Item " + std::string(5000, 'y'));
            } catch (const Error&) {
                return;
            }
            write_all(pipes[1], "+");
        }
    });
    close(pipes[1]);
    size_t confirmed = 0;
    for (char c; read(pipes[0], &c, 1) == 1;) ++confirmed;
    close(pipes[0]);
    int status = 1;
    waitpid(child, &status, 0);
    CHECK(status == 0);
    Engine e(folder);  // there is room again
    MESSAGE("items saved before the disk was full: ", confirmed);
    CHECK(confirmed > 10);
    CHECK(e.list("item").size() == confirmed);
    CHECK(e.search("", "title", 0, 0)["total"] == confirmed);
    CHECK(fs::is_empty(folder.path / "files" / "tmp"));
    CHECK(e.check(false)["problems"].empty());
}

TEST_CASE("killed writers lose nothing that was confirmed") {
    Folder folder;
    {
        Engine e(folder);
    }
    size_t confirmed = 0;
    // On a slow disk, few writes are confirmed in each round.
    for (int round = 0; round < 12 || (confirmed <= 50 && round < 60); ++round) {
        std::vector<pid_t> children;
        int pipes[2];
        REQUIRE(pipe(pipes) == 0);
        for (int c = 0; c < 5; ++c)
            children.push_back(in_child([&] {
                Engine e(folder);
                for (;;) {
                    const std::string key = new_id();
                    make(e, "Item", {{"citekey", key}});
                    e.add_file(key, {{"hash", store(e, key)}, {"name", "f"}});
                    if (write(pipes[1], key.data(), 16) != 16) _exit(1);
                }
            }));
        usleep(static_cast<useconds_t>(60000 + round % 12 * 17000));
        for (pid_t child : children) kill(child, SIGKILL);
        for (pid_t child : children) waitpid(child, nullptr, 0);
        close(pipes[1]);
        Engine e(folder);  // opens without help after every crash
        for (char key[17] = ""; read(pipes[0], key, 16) == 16; ++confirmed)
            CHECK(e.get("item", key)["files"].size() == 1);
        close(pipes[0]);
        const json result = e.check(false);
        CHECK_MESSAGE(result["problems"].empty(), result.dump());
        CHECK(e.search("", "title", 0, 0)["total"] == e.list("item").size());
    }
    MESSAGE("confirmed writes checked: ", confirmed);
    CHECK(confirmed > 50);
}

TEST_CASE("damage is found and repaired") {
    Folder folder;
    const std::string marker = "Unmistakable";
    std::string hash;
    {
        Engine e(folder);
        for (int i = 0; i < 20; ++i) make(e, marker + " title " + std::to_string(i));
        hash = store(e, "file content");
        e.add_file("anonunmistakable", {{"hash", hash}, {"name", "paper.pdf"}});
    }
    {
        Database(folder.path / "bibterm.db").sql.exec("PRAGMA wal_checkpoint(TRUNCATE)");
    }
    const fs::path db = folder.path / "bibterm.db", journal = folder.path / "journal" / "000000000001.jsonl";
    const std::string good_db = read_file(db), good_journal = read_file(journal);
    auto places = [&](const std::string& data) {
        std::vector<size_t> out;
        for (size_t at = data.find(marker); at != data.npos; at = data.find(marker, at + 1))
            out.push_back(at);
        return out;
    };
    auto repair = [&](Engine& e) {
        const json result = e.check(true);
        CHECK_FALSE(result["problems"].empty());
        for (auto& problem : result["problems"]) CHECK(problem["repaired"] == true);
    };
    auto titles_ok = [&](Engine& e) {
        for (auto& item : e.list("item"))
            CHECK(item["fields"]["title"].get<std::string>().starts_with(marker));
        CHECK(e.list("item").size() == 20);
    };

    SUBCASE("one flipped bit anywhere in the database is found, or it changes nothing") {
        auto content = [&] {
            Database d(db);
            std::string out;
            auto row = d.sql.query(
                "SELECT json || sum FROM record UNION ALL SELECT seq || time || device || kind || id || json "
                "|| sum FROM change");
            while (row.step()) out += row.str(0) + "\n";
            return out;
        };
        const std::string original = content();
        std::vector<size_t> all = places(good_db);
        for (size_t i = 0; i < 60; ++i) all.push_back(good_db.size() / 60 * i + i * 37 % 1000);  // anywhere
        size_t found = 0, structural = 0;
        for (size_t at : all) {
            std::ofstream(db, std::ios::binary) << good_db;
            flip_byte(db, at);
            CAPTURE(at);
            try {
                Engine e(folder);
                const json problems = e.check(false)["problems"];
                if (problems.empty()) {
                    CHECK(content() == original);  // unused space, such as an old copy
                    continue;
                }
                ++found;
                if (problems[0]["problem"].get<std::string>().starts_with("database structure"))
                    throw Error("damaged", "");
                repair(e);
                CHECK(e.check(false)["problems"].empty());
                titles_ok(e);
            } catch (const Error& error) {
                CHECK_MESSAGE(error.code == "damaged", error.what());  // too damaged to repair in place
                ++structural;
                Engine::rebuild(folder);
                Engine e(folder);
                CHECK(e.check(false)["problems"].empty());
                titles_ok(e);
            }
        }
        MESSAGE(all.size(), " flips, found: ", found, ", needed a rebuild: ", structural);
        CHECK(structural < 20);
        CHECK(found >= 40);  // at least every title in the records and in the history
    }
    SUBCASE("a damaged record is never handed out") {
        for (size_t at : places(good_db)) flip_byte(db, at + 3);
        Engine e(folder);
        CHECK(code_of([&] { e.get("item", "anonunmistakablea"); }) != "no error");
        repair(e);
        titles_ok(e);
    }
    SUBCASE("a damaged journal line") {
        flip_byte(journal, places(good_journal)[4]);
        Engine e(folder);
        CHECK(e.check(true)["problems"].size() == 1);
        CHECK(e.check(false)["problems"].empty());
    }
    SUBCASE("damage at the end of the journal does not lock anybody out") {
        flip_byte(journal, good_journal.size() - 100);
        Engine e(folder);
        const std::string id = make(e, "After")["id"];
        e.remove("item", id);
        CHECK(e.check(true)["problems"].size() == 1);
        CHECK(e.check(false)["problems"].empty());
        titles_ok(e);
    }
    SUBCASE("a change that is damaged in both copies") {
        const auto lines = places(good_journal);
        flip_byte(journal, lines[4] + 3);
        const std::string fifth = json::parse(good_journal.substr(
            good_journal.rfind('\n', lines[4]) + 1,
            good_journal.find('\n', lines[4]) - good_journal.rfind('\n', lines[4]) - 1))["seq"]
                                      .dump();
        {
            Database(db).sql.exec("UPDATE change SET device = 'x' WHERE seq = " + fifth);
        }
        Engine e(folder);
        make(e, "Still works");
        e.remove("item", "anonstill");
        const json result = e.check(true);
        size_t lost = 0;
        for (auto& problem : result["problems"]) lost += problem["repaired"] == false;
        CHECK_MESSAGE(lost == 1, result.dump());
        CHECK(e.check(false)["problems"].empty());
        titles_ok(e);  // the record itself was intact and stays
        CHECK(fs::exists(journal));
    }
    SUBCASE("a record that is damaged everywhere does not block the rest") {
        std::string id;
        {
            Engine e(folder);
            id = make(e, "Doomed")["id"];
        }
        {
            Database(db).sql.exec("UPDATE record SET sum = 'x' WHERE id = '" + id +
                                  "'; UPDATE change SET sum = 'x' WHERE id = '" + id + "'");
        }
        fs::remove_all(folder.path / "journal");
        Engine e(folder);
        CHECK(code_of([&] { e.list("item"); }) == "damaged");
        CHECK(e.search("", "title", 0, 0)["total"] == 21);  // the index still has it
        e.check(true);
        CHECK(e.check(false)["problems"].empty());
        titles_ok(e);
        CHECK(e.search("", "title", 0, 0)["total"] == 20);
    }
    SUBCASE("a rebuild with a damaged line never drops an item because of its citation key") {
        std::string first;
        {
            Engine e(folder);
            first = make(e, marker + " one", {{"citekey", "taken"}})["id"];
            e.edit("item", first, json::array({{{"path", "/citekey"}, {"old", "taken"}, {"new", "moved"}}}));
            make(e, marker + " two", {{"citekey", "taken"}});
        }
        fs::remove(db);
        flip_byte(journal, read_file(journal).rfind("moved"));
        CHECK(Engine::rebuild(folder)["damaged_lines"].size() == 1);
        Engine e(folder);
        CHECK(e.list("item").size() == 22);
        CHECK(e.get("item", first)["fields"]["title"] == marker + " one");
        CHECK(e.search("title:two", "title", 1, 0)["items"][0]["citekey"].get<std::string>().starts_with(
            "taken-"));
        e.check(true);
        CHECK(e.check(false)["problems"].empty());
    }
    SUBCASE("a rebuild keeps what only the database has") {
        const std::string before = read_file(journal);
        {
            Engine e(folder);
            make(e, marker + " late");
        }
        std::ofstream(journal, std::ios::binary) << before;
        Engine::rebuild(folder);
        Engine e(folder);
        CHECK(e.list("item").size() == 21);
    }
    SUBCASE("a journal cut off in the middle of a line") {
        fs::resize_file(journal, good_journal.size() - 40);
        Engine e(folder);
        CHECK(read_file(journal) == good_journal);
    }
    SUBCASE("a lost journal") {
        fs::remove_all(folder.path / "journal");
        Engine e(folder);
        CHECK(read_file(journal) == good_journal);
    }
    SUBCASE("a lost database is not replaced by an empty one") {
        fs::remove(db);
        CHECK(code_of([&] { Engine e(folder); }) == "damaged");
        CHECK(Engine::rebuild(folder)["damaged_lines"].empty());
        Engine e(folder);
        titles_ok(e);
        CHECK(e.check(false)["problems"].empty());
        CHECK(code_of([&] { Engine::rebuild(folder); }) == "conflict");  // refused while someone uses it
    }
    SUBCASE("a destroyed database") {
        std::string garbage = good_db;
        for (size_t i = 0; i < garbage.size(); i += 7) garbage[i] = 'x';
        std::ofstream(db, std::ios::binary) << garbage;
        CHECK(code_of([&] { Engine e(folder); }) == "damaged");
        Engine::rebuild(folder);
        Engine e(folder);
        titles_ok(e);
        CHECK(e.check(false)["problems"].empty());
    }
    SUBCASE("an old copy of the database is noticed") {
        {
            Engine e(folder);
            make(e, marker + " late");
        }
        {
            Database(db).sql.exec("PRAGMA wal_checkpoint(TRUNCATE)");
        }
        std::ofstream(db, std::ios::binary) << good_db;
        CHECK(code_of([&] { Engine e(folder); }) == "damaged");
        Engine::rebuild(folder);
        Engine e(folder);
        CHECK(e.list("item").size() == 21);
    }
    SUBCASE("a damaged or missing file is reported") {
        const fs::path file = folder.path / "files" / hash.substr(0, 2) / hash;
        flip_byte(file, 2);
        Engine e(folder);
        CHECK(e.check(true)["problems"][0]["problem"] == "file damaged: anonunmistakable: paper.pdf");
        fs::remove(file);
        CHECK(e.check(true)["problems"][0]["repaired"] == false);
    }
    SUBCASE("a damaged or missing search index is rebuilt by itself") {
        std::ofstream(folder.path / "cache" / "search.db", std::ios::binary) << std::string(9000, 'x');
        {
            Engine e(folder);
            CHECK(e.search(marker, "title", 0, 0)["total"] == 20);
        }
        fs::remove_all(folder.path / "cache");
        Engine e(folder);
        CHECK(e.search(marker, "title", 0, 0)["total"] == 20);
        // Damaged while it is in use.
        const fs::path index = folder.path / "cache" / "search.db";
        {
            Sqlite(index).exec("PRAGMA wal_checkpoint(TRUNCATE)");
        }
        for (size_t at = 4096; at < fs::file_size(index); at += 50) flip_byte(index, at);
        Engine other(folder);
        CHECK(other.search(marker, "title", 0, 0)["total"] == 20);
        CHECK(e.search(marker, "title", 0, 0)["total"] == 20);
    }
}

// ---------- Protocol ----------

TEST_CASE("the protocol copes with noise, unknown methods and unread files") {
    Folder folder;
    int to[2], from[2];
    REQUIRE(pipe(to) == 0);
    REQUIRE(pipe(from) == 0);
    const pid_t child = in_child([&] {
        close(to[1]);
        close(from[0]);
        write_all(from[1], "Welcome to the server!\n");  // what a remote shell might print
        Channel channel(to[0], from[1]);
        int attempts = 0;
        std::optional<Engine> e;
        serve(channel, [&]() -> Engine& {
            if (++attempts == 1) throw Error("not_found", "not mounted yet");
            return e ? *e : e.emplace(folder);
        });
    });
    close(to[0]);
    close(from[1]);
    Channel channel(from[0], to[1]);
    channel.await_greeting();
    auto ask = [&](const std::string& method, const json& params) {
        channel.send({{"id", 1}, {"method", method}, {"params", params}});
        return *channel.receive();
    };
    CHECK(ask("hello", json::object())["error"]["message"] == "not mounted yet");  // the client is told why
    CHECK(ask("hello", {{"device", "test"}})["result"]["protocol"] == 1);
    CHECK(ask("nonsense", json::object())["error"]["data"]["code"] == "invalid");
    CHECK(ask("record.get", json::object())["error"]["data"]["code"] == "invalid");
    CHECK(ask("record.get", {{"kind", 5}, {"id", "x"}})["error"]["data"]["code"] == "invalid");

    // Waiting for changes: by another client, until the time is over, and until the next request.
    Engine other(folder);
    const auto seconds = [start = std::chrono::steady_clock::now()] {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    };
    const json last = ask("changes.wait", {{"timeout", 0}})["result"]["last"];
    channel.send({{"id", 7}, {"method", "changes.wait"}, {"params", {{"after", last}, {"timeout", 30}}}});
    usleep(300000);
    make(other, "News", {{"citekey", "news"}});
    const json news = (*channel.receive())["result"];
    CHECK(news["changes"].size() == 1);
    CHECK(news["changes"][0]["name"] == "news");
    CHECK(news["last"] == last.get<int64_t>() + 1);
    CHECK(ask("changes.wait", {{"after", news["last"]}, {"timeout", 0}})["result"]["changes"].empty());
    channel.send({{"id", 8}, {"method", "changes.wait"}, {"params", {{"timeout", 30}}}});
    channel.send({{"id", 9}, {"method", "record.list"}, {"params", {{"kind", "library"}}}});
    CHECK((*channel.receive())["id"] == 8);
    CHECK((*channel.receive())["result"].size() == 1);
    CHECK(seconds() < 10);

    const std::string big(3000000, 'b');  // several frames
    std::istringstream unread(big), body(big);
    channel.send({{"id", 2}, {"method", "nonsense"}}, unread, big.size());
    CHECK(channel.receive()->contains("error"));
    channel.send({{"id", 3}, {"method", "blob.put"}}, body, big.size());
    const std::string hash = (*channel.receive())["result"]["hash"];
    CHECK(hash == sha256(big));
    CHECK(ask("blob.get", {{"hash", hash}}).contains("result"));
    std::string back;
    channel.read_body([&](std::string_view piece) { back += piece; });
    CHECK(back == big);
    CHECK(ask("blob.get", {{"hash", hash}, {"offset", big.size() - 5}, {"length", 100}})["result"]["size"] ==
          big.size());
    CHECK(channel.body_size() == 5);                              // a part, at most until the end
    CHECK(ask("blob.get", {{"hash", hash}}).contains("result"));  // not reading the body is fine too
    const json made =
        ask("record.create", {{"kind", "item"}, {"record", {{"fields", {{"title", "bad \xff byte"}}}}}});
    CHECK(made.contains("result"));
    close(to[1]);
    int status = 1;
    waitpid(child, &status, 0);
    CHECK(status == 0);
    close(from[0]);
}

// ---------- Backup ----------

TEST_CASE("a snapshot is restored completely or not at all") {
    Folder from, to;
    const fs::path copy = from.path / "copy.db";
    Engine source(from);
    const json item = make(source, "Kept");
    source.edit("item", item["id"], json::array({{{"path", "/fields/note"}, {"new", "changed"}}}));
    CHECK(source.backup_status()["changes"] > 0);
    const json manifest = source.snapshot(copy);
    CHECK(manifest["problems"].empty());
    CHECK(manifest["counts"]["item"] == 1);
    CHECK_FALSE(fs::exists(copy.string() + "-wal"));
    source.backup_done(manifest["last"]);
    CHECK(source.backup_status()["changes"] == 0);

    {
        Engine target(to);
        target.require_new();
        SUBCASE("stopped after the journal was removed") {
            Journal(to.path / "journal", *std::make_unique<Database>(to.path / "bibterm.db")).clear();
        }
        SUBCASE("without interruption") {}
    }
    {
        Engine target(to);
        CHECK(target.check(false)["problems"].empty());
        CHECK(target.restore(copy)["items"] == 1);
        CHECK(target.identity() == source.identity());
        CHECK(target.history("item", item["id"]) == source.history("item", item["id"]));
        CHECK(code_of([&] { target.restore(copy); }) == "conflict");
        CHECK(target.check(false)["problems"].empty());
    }
    Engine::rebuild(to);  // the journal is the restored one, too
    CHECK(Engine(to).get("item", item["id"])["fields"]["note"] == "changed");
}

TEST_CASE("a backup tells what is damaged") {
    Folder folder;
    Engine e(folder);
    const json item = make(e, "Damaged later");
    Sqlite(folder.path / "bibterm.db")
        .exec("UPDATE record SET json = replace(json, 'later', 'lated') WHERE kind = 'item'");
    const json manifest = e.snapshot(folder.path / "copy.db");
    REQUIRE(manifest["problems"].size() == 1);
    CHECK(manifest["problems"][0] == "item " + item["id"].get<std::string>() + " is damaged");
}

TEST_CASE("pruning removes old versions, but not what a conflict needs") {
    Folder folder;
    Engine e(folder);
    auto hash = [&](const char* content) { return store(e, content); };
    const std::string id = e.create(
        "item", {{"fields", {{"title", "T"}}}},
        json::array({{{"hash", hash("a1")}, {"name", "a"}}, {{"hash", hash("b1")}, {"name", "b"}}}))["id"];
    auto file = [&](int i) { return e.get("item", id)["files"][i]; };
    const json a1 = file(0)["versions"][0]["id"], b1 = file(1)["versions"][0]["id"];
    e.commit_file(id, file(0)["id"], hash("a2"), json::array({a1}));
    e.commit_file(id, file(1)["id"], hash("b2"), json::array({b1}));
    e.commit_file(id, file(1)["id"], hash("b3"), json::array({b1}));  // a conflict
    const std::string unused = hash("nobody refers to this");

    CHECK(e.prune(false)["versions"].size() == 1);
    CHECK(file(0)["versions"].size() == 2);
    CHECK(e.prune(true)["contents"] == 0);  // all of them are from today
    CHECK(file(0)["versions"].size() == 1);
    CHECK(file(1)["versions"].size() == 3);
    for (auto& entry : fs::recursive_directory_iterator(folder.path / "files"))
        if (entry.is_regular_file())
            fs::last_write_time(entry.path(), fs::file_time_type::clock::now() - std::chrono::hours(48));
    CHECK(e.prune(true)["contents"] == 2);
    CHECK_FALSE(e.files().has(unused));
    CHECK_FALSE(e.files().has(sha256("a1")));
    CHECK(e.files().has(sha256("b1")));
    CHECK(e.check(false)["problems"].empty());
    // A device that still has the removed version uploads its changes: they become a version of their own.
    e.commit_file(id, file(0)["id"], hash("a3"), json::array({a1}));
    CHECK(current_versions(file(0)).size() == 2);
}

TEST_CASE("names of files are safe on any system") {
    CHECK(safe_name("smith:2020/a.pdf") == "smith_2020_a.pdf");
    CHECK(safe_name("../../.bashrc") == "_.._.._.bashrc");
    CHECK(safe_name("") == "_");
    CHECK(safe_name("ünï.pdf") == "ünï.pdf");
    std::string longest;
    while (longest.size() < 300) longest += "ü";
    const std::string cut = safe_name(longest + ".pdf");
    CHECK(cut.size() == 200);
    CHECK(cut.ends_with("ü.pdf"));
}

TEST_CASE("an item can be edited as text") {
    const json item{{"type", "book"},
                    {"citekey", "k"},
                    {"tags", {"a", "b c"}},
                    {"fields",
                     {{"title", "One: two"},
                      {"author", {"Doe, Jane", "{Some Group}"}},
                      {"abstract", "First.\n\nThird."},
                      {"rating", 5},
                      {"links", {"https://a.b", "https://c.d"}}}}};
    const std::string text = item_text(item);
    CHECK(text.find("author: Doe, Jane and {Some Group}\n") != text.npos);
    CHECK(changes_in_text(item, text).empty());
    auto changed = [&](const std::string& from, const std::string& to) {
        std::string edited = text;
        edited.replace(edited.find(from), from.size(), to);
        const json changes = changes_in_text(item, edited);
        REQUIRE(changes.size() == 1);
        return changes[0];
    };
    CHECK(changed("One: two", "Three") ==
          json{{"path", "/fields/title"}, {"old", "One: two"}, {"new", "Three"}});
    CHECK(changed("a, b c", "b c, d")["new"] == json{"b c", "d"});
    CHECK(changed("Doe, Jane and ", "Roe, Jo and Doe, Jane and ")["new"].size() == 3);
    CHECK(changed("Third.", "Third.\n  Fourth.")["new"] == "First.\n\nThird.\nFourth.");
    CHECK(changed("rating: 5\n", "")["new"].is_null());
    CHECK(changed(", https://c.d", "")["new"] == json::array({"https://a.b"}));
    CHECK(changed("date: \n", "date: 2020\n")["new"] == "2020");
    CHECK(changed("citekey: k", "citekey: other")["path"] == "/citekey");
    CHECK(code_of([&] { changes_in_text(item, "no colon"); }) == "invalid");
}

TEST_CASE("times are shown as they are here") {
    const std::string old = std::getenv("TZ") ? std::getenv("TZ") : "";
    setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);
    tzset();
    CHECK(local_time("2026-12-24T23:30:00Z") == "2026-12-25 00:30");
    CHECK(local_time("2026-07-01T160000Z") == "2026-07-01 18:00");  // the name of a snapshot, in summer
    CHECK(local_time("soon") == "soon");
    old.empty() ? unsetenv("TZ") : setenv("TZ", old.c_str(), 1);
    tzset();
}

TEST_CASE("a folder is searched for PDFs") {
    Folder folder;
    const fs::path shelf = folder.path / "shelf";
    fs::create_directories(shelf / "b" / "c");
    fs::create_directories(shelf / ".git");
    for (auto name : {"z.pdf", "b/a.PDF", "b/c/d.pdf", ".git/no.pdf", ".hidden.pdf", "x.txt"})
        std::ofstream(shelf / name) << name;
    fs::create_symlink(shelf, shelf / "b" / "circle");
    const FoundFiles found = pdfs_in(shelf);
    CHECK(found.pdfs == std::vector<fs::path>{shelf / "b/a.PDF", shelf / "b/c/d.pdf", shelf / "z.pdf"});
    CHECK(found.others == 1);
    CHECK(code_of([&] { pdfs_in(shelf / "nothing"); }) == "not_found");
}
