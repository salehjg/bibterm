// Reading PDFs, identifying them and importing them. The PDFs are made here, and the web services are played.

#include <sys/socket.h>
#include <unistd.h>
#include <map>
#include <thread>

#include "client/importing.hpp"
#include "core/bibtex.hpp"
#include "core/csl.hpp"
#include "core/document_text.hpp"
#include "core/fold.hpp"
#include "core/process.hpp"
#include "engine/server.hpp"
#include "helpers.hpp"
#include "rpc/socket.hpp"

namespace {

struct Text {
    double size;
    std::string line;
};
using Page = std::vector<Text>;

// A simple PDF with one highlight on the first line of the first page. MuPDF can do without the table of
// contents that a PDF normally ends with.
std::string pdf(const std::vector<Page>& pages, const std::string& title = "") {
    std::string out = "%PDF-1.4\n", kids;
    int next = 10;
    auto object = [&](int number, const std::string& content) {
        out += std::to_string(number) + " 0 obj\n" + content + "\nendobj\n";
    };
    for (auto& page : pages) {
        std::string drawing = "BT\n";
        double y = 740;
        for (auto& [size, line] : page) {
            std::string escaped;
            for (char c : line)
                escaped += c == '(' || c == ')' || c == '\\' ? std::string("\\") + c : std::string(1, c);
            drawing += "/F1 " + std::to_string(size) + " Tf 1 0 0 1 50 " + std::to_string(y) + " Tm (" +
                       escaped + ") Tj\n";
            y -= size * 1.3;
        }
        drawing += "ET";
        const std::string id = std::to_string(next), content = std::to_string(next + 1);
        object(next,
               "<</Type/Page/Parent 2 0 R/MediaBox[0 0 612 792]/Resources<</Font<</F1 3 0 R>>>>/Contents " +
                   content + " 0 R" +
                   (next == 10 ? "/Annots[<</Type/Annot/Subtype/Highlight/Rect[40 730 600 "
                                 "770]/Contents(important)/T(Jane)"
                                 "/QuadPoints[40 770 600 770 40 735 600 735]>>]"
                               : "") +
                   ">>");
        object(next + 1,
               "<</Length " + std::to_string(drawing.size()) + ">>stream\n" + drawing + "\nendstream");
        kids += id + " 0 R ";
        next += 2;
    }
    object(1, "<</Type/Catalog/Pages 2 0 R>>");
    object(2, "<</Type/Pages/Count " + std::to_string(pages.size()) + "/Kids[" + kids + "]>>");
    object(3, "<</Type/Font/Subtype/Type1/BaseFont/Helvetica/Encoding/WinAnsiEncoding>>");
    object(4, "<</Title(" + title + ")>>");
    return out + "trailer<</Root 1 0 R/Info 4 0 R>>\n%%EOF\n";
}

const std::string kFiller =
    "Nothing on this line says anything about the paper, but there has to be some text.";

// Knows a few works. Everything it does not know is "not found"; `down` plays a broken connection.
struct Services {
    std::map<std::string, json> works;  // by DOI
    json books = json::object();
    bool down = false;
    int asked = 0;

    void add(const std::string& doi, const std::string& title, const std::vector<std::string>& families) {
        json authors = json::array();
        for (auto& f : families) authors.push_back({{"family", f}, {"given", "Ann"}});
        works[doi] = {{"DOI", doi},
                      {"type", "journal-article"},
                      {"title", json::array({title})},
                      {"author", authors},
                      {"container-title", json::array({"Some Journal"})},
                      {"issued", {{"date-parts", {{2021, 3}}}}}};
    }
    Fetch fetch() {
        return [this](const std::string& url, const Headers&) -> Response {
            ++asked;
            if (down) return {};
            for (const std::string registry : {"https://doi.org/", "https://api.datacite.org/dois/"}) {
                if (!url.starts_with(registry)) continue;
                for (auto& [doi, work] : works)
                    if (url == registry + doi) return {200, work.dump()};
                return {404, ""};
            }
            if (url.starts_with("https://openlibrary.org/")) return {200, books.dump()};
            json items = json::array();
            for (auto& [doi, work] : works) items.push_back(work);
            if (url.starts_with("https://api.crossref.org/"))
                return {200, json{{"message", {{"items", items}}}}.dump()};
            return {200, R"({"data": []})"};
        };
    }
};

const std::string kTitle = "A remarkable method for testing programs";

Page paper(const std::string& title, const std::string& authors, const std::vector<std::string>& lines = {}) {
    Page page{{18, title}, {12, authors}};
    for (auto& line : lines) page.push_back({10, line});
    for (int i = 0; i < 12; ++i) page.push_back({10, kFiller});
    return page;
}

json source(Engine& e, const std::string& content, const std::string& name = "download (3).pdf") {
    return {{"file", {{"hash", store(e, content)}, {"name", name}}}};
}

}  // namespace

// ---------- Small parts ----------

TEST_CASE("text is folded for comparing, in any script") {
    CHECK(fold("Müller, J.-P.: “Ångström” 2") == "mullerjpangstrom2");
    CHECK(fold("ДВОЙНОЙ удар") == "двойнойудар");
    CHECK(fold("深層学習、入門") == "深層学習入門");
    CHECK(weight("abc") == 3);
    CHECK(weight("深層") == 6);
}

TEST_CASE("markup is removed") {
    CHECK(without_markup("<i>E. coli</i> &amp; H<sub>2</sub>O") == "E. coli & H2O");
    CHECK(without_markup("a < b and c > d") == "a < b and c > d");
    CHECK(without_markup("caf&#233; &#x2013; &unknown; &#0;") == "café – &unknown; &#0;");
    CHECK(without_markup("  two\n   words ") == "two words");
    CHECK(without_markup("&#34;\\&#92;") == "\"\\\\");
}

TEST_CASE("IDs are recognized however they are written") {
    auto is = [](const char* text, const char* id) {
        CHECK_MESSAGE(Lookup::recognize(text).value_or("nothing") == id, text);
    };
    is("10.1038/Nature14539", "10.1038/nature14539");
    is("https://doi.org/10.1000/182", "10.1000/182");
    is("doi:10.1002/(SICI)1097-0258(19980815)17:15", "10.1002/(sici)1097-0258(19980815)17:15");
    is("(see 10.1000/182).", "10.1000/182");
    is("arXiv:1706.03762", "10.48550/arxiv.1706.03762");
    is("1706.03762v5", "10.48550/arxiv.1706.03762");
    is("https://arxiv.org/abs/hep-th/9901001", "10.48550/arxiv.hep-th/9901001");
    is("https://www.arxiv.org/pdf/1706.03762", "10.48550/arxiv.1706.03762");
    is("ISBN 978-0-262-03561-3", "9780262035613");
    is("0-306-40615-2", "9780306406157");
    for (auto wrong : {"0-306-40615-3", "9780262035614", "paper.pdf", "docs/1234567.pdf", "title", "", "10.5",
                       "2021", "10.12/x"})
        is(wrong, "nothing");
}

TEST_CASE("records of web services become items") {
    const json item = from_csl(json::parse(R"({
        "type": "journal-article", "title": ["A <i>new</i> way"], "subtitle": ["and why"], "DOI": "10.1/ABC",
        "author": [{"family": "Doe", "given": "Jane"}, {"name": "The Big Group"}, {"family": "Beethoven", "non-dropping-particle": "van", "given": "L."}],
        "container-title": ["Journal of Ways"], "issue": "3", "volume": 12, "page": "5-19", "ISSN": ["1234-5678", "8765-4321"],
        "issued": {"date-parts": [[2020, 5]]}, "URL": "https://doi.org/10.1/abc", "publisher": null,
        "abstract": "<jats:title>Abstract</jats:title><jats:p>We show.</jats:p>"})"));
    CHECK(item["type"] == "journal-article");
    CHECK(item["fields"] ==
          json::parse(R"({"title": "A new way: and why", "doi": "10.1/abc", "journal": "Journal of Ways",
        "author": ["Doe, Jane", "{The Big Group}", "van Beethoven, L."], "number": "3", "volume": "12", "pages": "5--19",
        "issn": "1234-5678", "date": "2020-05", "abstract": "We show."})"));
    const json preprint = from_csl(
        {{"type", "article"}, {"title", "T"}, {"DOI", "10.48550/arXiv.1706.03762"}, {"publisher", "arXiv"}});
    CHECK(preprint["type"] == "preprint");
    CHECK(preprint["fields"]["eprint"] == "1706.03762");
    for (auto odd : {"{}", R"({"title": null, "author": "x", "issued": {"date-parts": [[null]]}})",
                     R"({"title": [], "issued": 5, "page": ["1"]})"})
        CHECK(from_csl(json::parse(odd))["type"] == "other");

    json full = item;
    full["citekey"] = "doe2020new";
    const json csl = to_csl(full);
    CHECK(csl["type"] == "article-journal");
    CHECK(csl["issued"]["date-parts"][0] == json({2020, 5}));
    CHECK(csl["author"][2] == json{{"family", "van Beethoven"}, {"given", "L."}});
    CHECK(from_csl(csl)["fields"] == item["fields"]);  // nothing is lost there and back
}

TEST_CASE("printed lines become running text") {
    auto page = [](const std::vector<std::vector<std::string>>& blocks) {
        json out = json::array();
        double y = 0;
        for (auto& block : blocks) {
            out.push_back(json::array());
            for (auto& line : block)
                out.back().push_back({{"text", line}, {"size", 10}, {"box", {0, y += 10, 100, y + 9}}});
        }
        return json{{"blocks", out}};
    };
    json pages = json::array();
    for (const std::string word : {"apple", "pear", "plum", "cherry", "peach"}) {
        const std::string n = std::to_string(pages.size() + 1);
        pages.push_back(
            page({{"Journal of Ways " + n},
                  {"The " + word + " is inter-", "esting as " + word + "s are well-", "Known to a " + word,
                   "farmer. A " + word, "is a fruit, a " + word + " tree", "is not a " + word},
                  {"another " + word + " starts."},
                  {n}}));
    }
    pages.push_back(page({{"Journal of Ways 6"},
                          {"The last page has words too."},
                          {"References"},
                          {"[1] A cited title."},
                          {"[2] Another one."},
                          {"[3] And one more of these."},
                          {"Appendix"},
                          {"More content of our own."},
                          {"6"}}));
    const json text = document_text(pages);
    CHECK(text["pages"][1] ==
          "The pear is interesting as pears are well- Known to a pear farmer. A pear is a fruit, a pear tree "
          "is not a "
          "pear\n"
          "another pear starts. ");
    CHECK(text["pages"][5] == "The last page has words too.\nAppendix\nMore content of our own. ");
    CHECK(text["references"][5] ==
          "References\n[1] A cited title.\n[2] Another one.\n[3] And one more of these. ");
    CHECK_FALSE(text.contains("problem"));
    CHECK(document_text(json::array({page({{"3"}})}))["problem"] == "scanned");
    CHECK(document_text(json::array())["problem"] == "scanned");
}

TEST_CASE("helper programs cannot hang or crash the engine") {
    CHECK(run_program({"/bin/sh", "-c", "echo hi; exit 3"}, 5).status == 3);
    CHECK(run_program({"/bin/sh", "-c", "echo hi; exit 3"}, 5).output == "hi\n");
    const Finished stopped = run_program({"/bin/sh", "-c", "echo first; exec sleep 100"}, 1);
    CHECK(stopped.timed_out);
    CHECK(stopped.output == "first\n");
    CHECK(run_program({"/bin/sh", "-c", "kill -9 $$"}, 5).status == -1);
    CHECK(run_program({"/does/not/exist"}, 5).status == 127);
    CHECK(run_program({"/bin/sh", "-c", "head -c 3000000 /dev/zero"}, 20).output.size() == 3'000'000);
}

// ---------- Documents ----------

TEST_CASE("documents are read, drawn and searched") {
    Folder folder;
    Engine e(folder);
    Services services;
    e.fetch = services.fetch();
    std::vector<Page> pages(3, paper(kTitle, "Ann Tester", {"The quick brown fox jumps."}));
    pages[2] = {{10, "A page about zebras. " + kFiller}, {10, kFiller}, {10, kFiller}, {10, kFiller}};
    const std::string hash = store(e, pdf(pages, "Info title"));

    const json document = e.documents().read(hash, "x.pdf", 1, 9);
    REQUIRE(document.size() == 4);
    CHECK(document[0]["info"]["Title"] == "Info title");
    const json line = document[1]["blocks"][0][0];
    CHECK(line["text"] == kTitle);
    CHECK(line["size"] == 18);
    const json highlight = document[1]["annotations"][0];
    CHECK(highlight["type"] == "Highlight");
    CHECK(highlight["text"] == "important");
    CHECK(highlight["author"] == "Jane");
    CHECK(highlight["marked"] == kTitle);
    CHECK(e.documents().image(hash, "x.pdf", 1, 50).starts_with("\x89PNG"));
    CHECK(code_of([&] { e.documents().image(hash, "x.pdf", 9, 50); }) == "invalid");
    for (auto broken : {"", "not a pdf", "%PDF-1.4\n%%EOF"}) {
        const std::string bad = store(e, broken);
        CHECK(code_of([&] {
                  if (e.documents().read(bad, "x.pdf", 1, 9).size() < 2) throw Error("invalid", "no pages");
              }) == "invalid");
        CHECK(e.import_item(source(e, broken, "broken.pdf"), json::object(), true)["status"] == "unknown");
    }

    e.create("item", {{"citekey", "zoo"}, {"fields", {{"title", "Animals"}}}},
             json::array({{{"hash", hash}, {"name", "x.pdf"}}}));
    CHECK(keys(e, "zebras").empty());
    CHECK(e.work_status()["text"] >= 1);
    {
        Engine other(folder);  // the process in the background
        CHECK(other.work());
    }
    CHECK(e.work_status()["text"] == 0);
    CHECK(keys(e, "zebras") == Keys{"zoo"});
    CHECK(keys(e, "text:fox") == Keys{"zoo"});
    CHECK(keys(e, "title:fox").empty());
    e.reindex();
    CHECK(keys(e, "zebras") == Keys{"zoo"});  // without reading it again
    CHECK(e.work_status()["text"] == 0);
}

// ---------- Identifying ----------

TEST_CASE("only what is certain is applied") {
    Folder folder;
    Engine e(folder);
    Services services;
    e.fetch = services.fetch();
    services.add("10.1000/right", kTitle, {"Tester", "Writer"});
    services.add("10.1000/cited", "An older paper that many people cite", {"Tester"});
    auto status = [&](const Page& page) {
        return e.import_item(source(e, pdf({page})), json::object(), true)["status"];
    };
    auto doi = [&](const Page& page) {
        return e.import_item(source(e, pdf({page})), json::object(), true)["item"]["fields"].value("doi",
                                                                                                   "none");
    };

    const std::string almost = "A remarkable method for tasting programs";

    SUBCASE("the DOI is printed") {
        CHECK(doi(paper(kTitle, "", {"https://doi.org/10.1000/right"})) == "10.1000/right");
    }
    SUBCASE("the DOI is broken over two lines") {
        CHECK(doi(paper(kTitle, "", {"doi:10.1000/ri", "ght"})) == "10.1000/right");
    }
    SUBCASE("there is no DOI, but title and authors") {
        CHECK(doi(paper(kTitle, "Ann Tester, Bob Writer")) == "10.1000/right");
    }
    SUBCASE("title only") { CHECK(status(paper(kTitle, "Somebody Else")) == "unsure"); }
    SUBCASE("nearly the title, no DOI") { CHECK(status(paper(almost, "Ann Tester")) == "unsure"); }
    SUBCASE("nearly the title, with the DOI") {
        CHECK(doi(paper(almost, "Ann Tester", {"10.1000/right"})) == "10.1000/right");
    }
    SUBCASE("it cites its author's own work in a footnote") {
        Page page = paper("Something completely different and new", "Ann Tester");
        page.push_back({7, "See An older paper that many people cite, 10.1000/cited"});
        CHECK(status(page) == "unsure");
    }
    SUBCASE("two papers of one journal share the page") {
        Page page = paper(kTitle, "Ann Tester", {"10.1000/right"});
        page.push_back({18, "An older paper that many people cite"});
        page.push_back({10, "10.1000/cited"});
        CHECK(status(page) == "unsure");
    }
    SUBCASE("a book") {
        services.books = json::parse(
            R"({"ISBN:9780262035613": {"title": "Learning to test programs", "authors": [{"name": "Ann Q. Tester"}],
            "publishers": [{"name": "Press"}], "publish_date": "March 2016"}})");
        const json item = e.import_item(source(e, pdf({paper("Learning to test programs", "Ann Q. Tester",
                                                             {"ISBN-13: 978-0-262-03561-3 (hardcover)"})})),
                                        json::object(), false)["item"];
        CHECK(item["type"] == "book");
        CHECK(item["fields"]["author"] == json::array({"Tester, Ann Q."}));
        CHECK(item["fields"]["date"] == "2016");
        CHECK(item["citekey"] == "tester2016learning");
    }
    SUBCASE("a book is not its first chapter") {
        services.works["10.1000/right"]["type"] = "book-chapter";
        std::vector<Page> pages(60, paper(kTitle, "Ann Tester", {"10.1000/right"}));
        const std::string content = pdf(pages);
        CHECK(e.import_item(source(e, content), json::object(), true)["status"] == "unsure");
        CHECK(doi(pages[0]) == "10.1000/right");  // the chapter alone
    }
    SUBCASE("what has nothing in common is not suggested") {
        services.add("10.1000/intro", "Introduction", {"Nobody"});
        services.works.erase("10.1000/right");
        CHECK(status(paper("Something completely different and new", "Ann Writer", {"Introduction"})) ==
              "unknown");
    }
    SUBCASE("lookup is switched off") {
        e.edit("setting", "main", json::array({{{"path", "/lookup"}, {"new", "off"}}}));
        const json result = e.import_item(source(e, pdf({paper(kTitle, "Ann Tester", {"10.1000/right"})})),
                                          json::object(), false);
        CHECK(result["status"] == "added");
        CHECK(result["item"]["fields"]["title"] == kTitle);
        CHECK(services.asked == 0);
    }
}

TEST_CASE("slow services do not hold up the user") {
    Folder folder;
    Engine e(folder);
    Services services;
    services.add("10.1000/right", kTitle, {"Tester"});
    services.add("10.48550/arxiv.2210.01465", kTitle, {"Tester"});
    std::vector<std::string> asked;
    std::string silent;
    const Fetch all = services.fetch();
    e.fetch = [&](const std::string& url, const Headers& headers) -> Response {
        asked.push_back(url);
        return !silent.empty() && url.starts_with(silent) ? Response{} : all(url, headers);
    };
    auto import = [&](const std::string& id) {
        return e.import_item({{"id", id}}, json::object(), true)["status"];
    };
    SUBCASE("another source may answer") {
        CHECK(import("arXiv:2210.01465") == "found");
        CHECK(asked == std::vector<std::string>{"https://api.datacite.org/dois/10.48550/arxiv.2210.01465"});
        for (std::string doi : {"10.1000/right", "arXiv:2210.01465"}) {
            asked.clear();
            silent = doi.starts_with("10") ? "https://doi.org" : "https://api.datacite.org";
            CHECK(import(doi) == "found");
            CHECK(asked.size() == 2);
        }
    }
    SUBCASE("after a while the item is added, and the rest happens in the background") {
        e.patience = std::chrono::milliseconds(-1);
        const json added = e.import_item(source(e, pdf({paper(kTitle, "Ann Tester", {"10.1000/right"})})),
                                         json::object(), false);
        CHECK(asked.empty());
        CHECK(added["status"] == "retry");
        CHECK(added["item"]["files"].size() == 1);
        e.work();
        const json item = e.get("item", added["item"]["id"]);
        CHECK(item["fields"]["doi"] == "10.1000/right");
        CHECK_FALSE(item.contains("lookup"));
    }
}

TEST_CASE("a language model may find the title, but the rules decide") {
    Folder folder;
    Engine e(folder);
    Services services;
    services.add("10.1/right", kTitle, {"Miller", "Smith"});
    const Fetch all = services.fetch();
    std::vector<std::string> searched;
    e.fetch = [&](const std::string& url, const Headers& headers) -> Response {
        const size_t query = url.find("query.bibliographic=");
        if (query == url.npos) return all(url, headers);
        searched.push_back(url.substr(query));
        // Unlike the other services here, this one finds only what is searched for.
        return url.find("emarkable") != url.npos ? all(url, headers)
                                                 : Response{200, R"({"message": {"items": []}})"};
    };
    std::string said = "The title is {\"title\": \"A Remarkable Method for Testing Programs\"}.";
    e.post = [&](const std::string&, const Headers&, const std::string&, const Receiver&) -> Response {
        return {200, json{{"choices", {{{"message", {{"content", said}}}}}}}.dump()};
    };
    Page page{{24, "International Journal of Everything"},
              {22, "Special issue on the state of the art"},
              {20, "Selected and extended contributions"},
              {14, kTitle},
              {12, "Ann Miller and Ann Smith"}};
    for (int i = 0; i < 12; ++i) page.push_back({10, kFiller});
    const json item = e.import_item(source(e, pdf({page})), json::object(), false)["item"];
    CHECK(e.look_up(item["id"])["status"] == "unknown");
    std::set<std::string> different(searched.begin(), searched.end());
    searched.clear();

    e.edit("setting", "main", json::array({{{"path", "/ai_url"}, {"new", "http://ai/v1"}}}));
    SUBCASE("the title is on the page, and so are the authors") {
        CHECK(e.look_up(item["id"])["status"] == "found");
        CHECK(e.get("item", item["id"])["fields"]["doi"] == "10.1/right");
        CHECK(searched.size() == different.size() + 1);  // nothing is asked twice
    }
    SUBCASE("a title that is not on the page is ignored") {
        said = R"({"title": "A remarkable method for something else"})";
        CHECK(e.look_up(item["id"])["status"] == "unknown");
        CHECK(searched.size() == different.size());
    }
    SUBCASE("the authors are other ones") {
        services.add("10.1/right", kTitle, {"Garcia", "Kowalski"});
        CHECK(e.look_up(item["id"])["status"] == "unsure");
    }
    SUBCASE("it does not know") {
        said = R"({"title": null})";
        CHECK(e.look_up(item["id"])["status"] == "unknown");
        said = "Sorry.";
        CHECK(e.look_up(item["id"])["status"] == "unknown");
    }
    SUBCASE("it does not work") {
        e.post = [&](const std::string&, const Headers&, const std::string&, const Receiver&) {
            return Response{};
        };
        CHECK(e.look_up(item["id"])["status"] == "unknown");  // what the services said still counts
    }
}

TEST_CASE("a file that is identified later goes to the item that is there") {
    Folder folder;
    Engine e(folder);
    Services services;
    e.fetch = services.fetch();
    services.add("10.1000/right", kTitle, {"Tester", "Writer"});
    const json shelf = e.collection("main", "Shelf", true), inbox = e.collection("main", "Inbox", true);
    const json mine = make(e, "My own words for it",
                           {{"fields", {{"doi", "10.1000/right"}, {"rating", 5}}},
                            {"collections", {shelf["id"]}},
                            {"tags", {"old"}}});
    const json defaults{{"collections", {inbox["id"]}}, {"tags", {"new"}}};
    const json file = source(e, pdf({paper(kTitle, "Nobody known")}));
    const auto import = [&](bool again = false) { return e.import_item(file, defaults, again); };

    SUBCASE("because the user says what it is") {
        const json unsure = import()["item"];
        e.edit("item", unsure["id"], json::array({{{"path", "/fields/remark"}, {"new", "typed meanwhile"}}}));
        const json saved = e.accept(unsure["id"], "10.1000/right");
        CHECK(saved["id"] == mine["id"]);
        CHECK(saved["fields"]["title"] == "My own words for it");
        CHECK(saved["fields"]["rating"] == 5);
        CHECK(saved["fields"]["remark"] == "typed meanwhile");
        CHECK(saved["tags"] == json{"old", "new"});
        CHECK(saved["collections"].size() == 2);
        CHECK(saved["files"][0]["role"] == "main");
        CHECK(e.search("", "title", 0, 0)["total"] == 1);
        CHECK(e.search("is:unsure", "title", 0, 0)["total"] == 0);
        CHECK(e.duplicates().empty());
        CHECK(import()["status"] == "exists");

        // Somebody has the file open under its old item, and uploads it only now.
        const json opened = unsure["files"][0];
        const json later = e.commit_file(unsure["id"], opened["id"], store(e, "annotated"),
                                         json::array({opened["versions"][0]["id"]}));
        CHECK(later["item"]["id"] == mine["id"]);
        CHECK(later["item"]["files"][0]["versions"].size() == 2);
        CHECK(e.add_file(unsure["id"],
                         {{"hash", store(e, "a note")}, {"name", "notes.md"}, {"role", "note"}})["id"] ==
              mine["id"]);

        // Taken back, both are there, and it is not done again behind the user's back.
        const json back = e.undo("item", unsure["id"]);
        CHECK_FALSE(back.contains("merged"));
        CHECK_FALSE(back.value("trashed", false));
        CHECK(back["files"].size() == 1);
        CHECK(e.search("", "title", 0, 0)["total"] == 2);
        CHECK(e.accept(unsure["id"], "10.1000/right")["id"] == unsure["id"]);
        CHECK(e.duplicates().size() == 1);
    }
    SUBCASE("because a service did not answer before") {
        services.down = true;
        const json good = source(e, pdf({paper(kTitle, "Ann Tester", {"10.1000/right"})}));
        const json waiting = e.import_item(good, defaults, false);
        CHECK(waiting["status"] == "retry");
        services.down = false;
        e.reindex();
        e.work();  // in the background
        CHECK(e.get("item", mine["id"])["files"].size() == 1);
        CHECK(e.get("item", waiting["item"]["id"])["trashed"] == true);
        CHECK(e.work_status()["lookup"] == 0);
        CHECK(e.search("", "title", 0, 0)["total"] == 1);
    }
    SUBCASE("because it is looked up again") {
        const json good = source(e, pdf({paper(kTitle, "Ann Tester", {"10.1000/right"})}));
        const json waiting = e.import_item(good, defaults, false, true);
        CHECK(waiting["status"] == "retry");
        CHECK(services.asked == 0);  // nobody was asked, because it should be done later
        const json result = e.look_up(waiting["item"]["id"]);
        CHECK(result["status"] == "attached");
        CHECK(result["item"]["id"] == mine["id"]);
    }
    SUBCASE("but not if the user wants it to be another item") {
        const json own = import(true)["item"];
        CHECK(e.accept(own["id"], "10.1000/right")["id"] == own["id"]);
        // Neither an item that did not come from a file.
        const json typed = make(e, kTitle);
        CHECK(e.look_up(typed["id"])["item"]["id"] == typed["id"]);
    }
    CHECK(e.check(false)["problems"].empty());
}

TEST_CASE("the PDF of a preprint belongs to the published work") {
    Folder folder;
    Engine e(folder);
    Services services;
    e.fetch = services.fetch();
    services.add("10.48550/arxiv.2210.01465", kTitle, {"Tester", "Writer"});
    services.works["10.48550/arxiv.2210.01465"]["type"] = "posted-content";
    const json file = source(e, pdf({paper(kTitle, "Ann Tester", {"arXiv:2210.01465v1"})}));
    json fields{{"title", lower(kTitle)},
                {"doi", "10.1000/journal"},
                {"date", "2023"},
                {"author", {"Tester, A.", "Writer, B."}}};
    SUBCASE("with the same first author") {
        const json published = make(e, "", {{"type", "journal-article"}, {"fields", fields}});
        const json result = e.import_item(file, json::object(), false);
        CHECK(result["status"] == "attached");
        CHECK(result["item"]["id"] == published["id"]);
        CHECK(result["item"]["fields"] == published["fields"]);
    }
    SUBCASE("but not with another one") {
        fields["author"] = {"Writer, B.", "Tester, A."};
        make(e, "", {{"type", "journal-article"}, {"fields", fields}});
        CHECK(e.import_item(file, json::object(), false)["status"] == "found");
    }
    SUBCASE("and its DOI alone still makes an item") {
        make(e, "", {{"type", "journal-article"}, {"fields", fields}});
        CHECK(e.import_item({{"id", "arXiv:2210.01465"}}, json::object(), false)["status"] == "found");
    }
}

TEST_CASE("a folder is added although no service answers") {
    Folder folder;
    Engine e(folder.path / "data");
    int asked = 0;
    e.fetch = [&](const std::string&, const Headers&) { return ++asked, Response{}; };
    const fs::path socket = folder.path / "engine.sock", shelf = folder.path / "shelf";
    fs::create_directories(shelf);
    for (int i = 0; i < 8; ++i)
        write_file(shelf / (std::to_string(i) + ".pdf"),
                   pdf({paper(kTitle + std::to_string(i), "Ann Tester", {"10.1000/" + std::to_string(i)})}));
    const int listener = listen_socket(socket);
    std::thread engine([&] {
        const int client = accept(listener, nullptr, nullptr);
        Channel channel(client, client);
        try {
            serve(channel, [&]() -> Engine& { return e; });
        } catch (const std::exception&) {  // the client is gone
        }
        close(client);
    });
    std::vector<int> each;
    {
        Client client(json{{"socket", socket.string()}});
        Imports imports(json::object());
        for (auto& file : pdfs_in(shelf).pdfs) {
            const int before = asked;
            CHECK(imports.add(client, file)["status"] == "retry");
            each.push_back(asked - before);
        }
        CHECK(imports.summary() == "8 files: 8 identified later, in the background");
    }
    engine.join();
    close(listener);
    for (int i = 0; i < 8; ++i) CHECK((each[static_cast<size_t>(i)] > 0) == (i < 3));
    CHECK(e.work_status()["lookup"] == 8);  // nothing is forgotten
}

TEST_CASE("two items become one") {
    Folder folder;
    Engine e(folder);
    const json place = e.collection("main", "A", true);
    auto with = [&](const std::string& title, const json& files, json more = json::object()) {
        more["fields"]["title"] = title;
        return e.create("item", more, files);
    };
    const std::string same = store(e, "same"), other = store(e, "other");
    const json into = with("Stays", {{{"hash", same}, {"name", "paper.pdf"}}}, {{"citekey", "stays"}});
    const json item = with("Goes",
                           {{{"hash", other}, {"name", "paper.pdf"}},
                            {{"hash", same}, {"name", "copy.pdf"}, {"role", "attachment"}}},
                           {{"citekey", "goes"},
                            {"tags", {"x"}},
                            {"collections", {place["id"]}},
                            {"fields", {{"date", "2020"}}}});
    const json merged = e.merge_items("goes", "stays");
    CHECK(merged["id"] == into["id"]);
    CHECK(merged["fields"] == json{{"title", "Stays"}, {"date", "2020"}});
    CHECK(merged["tags"] == json::array({"x"}));
    CHECK(merged["collections"] == json::array({place["id"]}));
    REQUIRE(merged["files"].size() == 2);  // the same content is not there twice
    CHECK(merged["files"][1]["name"] == "paper (2).pdf");
    CHECK(merged["files"][1]["role"] == "attachment");
    const json gone = e.get("item", item["id"]);
    CHECK(gone["trashed"] == true);
    CHECK(gone["files"] == item["files"]);  // nothing of it is lost

    CHECK(code_of([&] { e.merge_items("stays", "stays"); }) == "invalid");
    CHECK(code_of([&] { e.merge_items(item["id"], "stays"); }) == "invalid");  // it is in the trash
    CHECK(code_of([&] { e.merge_items("stays", "nope"); }) == "not_found");
    CHECK(code_of([&] { e.edit("item", item["id"], json::array({{{"path", "/merged"}, {"new", "x"}}})); }) ==
          "invalid");
    e.create("library", {{"id", "second"}, {"name", "Second"}});
    const json far = make(e, "Far away", {{"library", "second"}});
    CHECK(code_of([&] { e.merge_items("stays", far["id"]); }) == "invalid");
    // Back from the trash, and then the other way round: no circle.
    e.edit("item", item["id"], json::array({{{"path", "/trashed"}, {"old", true}, {"new", nullptr}}}));
    CHECK_FALSE(e.get("item", item["id"]).contains("merged"));
    e.merge_items("stays", item["id"]);
    CHECK(e.add_file(into["id"], {{"hash", store(e, "more")}, {"name", "more.txt"}})["id"] == item["id"]);
}

TEST_CASE("importing") {
    Folder folder;
    Engine e(folder);
    Services services;
    e.fetch = services.fetch();
    services.add("10.1000/right", kTitle, {"Tester", "Writer"});
    services.add("10.1000/other", "Another work", {"Else"});
    const json good = source(e, pdf({paper(kTitle, "Ann Tester", {"10.1000/right"})}));

    SUBCASE("found, and then already there") {
        json result = e.import_item(
            good, {{"tags", {"new"}}, {"fields", {{"title", "My title"}, {"rating", 5}}}}, false);
        CHECK(result["status"] == "found");
        json item = result["item"];
        CHECK(item["fields"]["title"] == "My title");  // what the user typed wins
        CHECK(item["fields"]["rating"] == 5);
        CHECK(item["fields"]["journal"] == "Some Journal");
        CHECK(item["type"] == "journal-article");
        CHECK(item["tags"] == json::array({"new"}));
        CHECK(item["files"][0]["name"] == "download (3).pdf");
        CHECK(e.import_item(good, json::object(), false)["status"] == "exists");
        // Another version of the PDF becomes an attachment, once.
        const json copy = source(e, pdf({paper(kTitle, "Ann Tester", {"10.1000/right", "Another copy."})}));
        result = e.import_item(copy, json::object(), false);
        CHECK(result["status"] == "attached");
        CHECK(result["item"]["id"] == item["id"]);
        CHECK(result["item"]["files"][0]["role"] == "main");
        CHECK(result["item"]["files"][1]["role"] == "attachment");
        CHECK(result["item"]["files"][1]["name"] == "download (3) (2).pdf");
        CHECK(result["item"]["fields"] == item["fields"]);
        CHECK(e.import_item(copy, json::object(), false)["status"] == "exists");
        CHECK(e.import_item({{"id", "https://doi.org/10.1000/RIGHT"}}, json::object(), false)["status"] ==
              "exists");
        CHECK(e.search("", "title", 0, 0)["total"] == 1);
        CHECK(e.duplicates().empty());
        CHECK(e.import_item(good, json::object(), true)["status"] == "found");
        const json groups = e.duplicates();
        REQUIRE(groups.size() == 1);
        CHECK(groups[0]["reason"] == "doi");
        CHECK(groups[0]["items"].size() == 2);
    }
    SUBCASE("the item came from a .bib file and gets its PDF") {
        e.import_bibtex("@article{mykey, title={A Remarkable Method for Testing Programs}, year=2021}",
                        json::object());
        const json result = e.import_item(good, json::object(), false);
        CHECK(result["status"] == "attached");
        CHECK(result["item"]["citekey"] == "mykey");
        CHECK(result["item"]["files"].size() == 1);
        CHECK(e.look_up("mykey")["item"]["fields"]["doi"] == "10.1000/right");
        CHECK(e.get("item", "mykey")["fields"]["title"] ==
              "A Remarkable Method for Testing Programs");  // only gaps are filled
    }
    SUBCASE("unsure, then accepted") {
        const json unsure =
            e.import_item(source(e, pdf({paper(kTitle, "Nobody known")})), json::object(), false);
        CHECK(unsure["status"] == "unsure");
        const std::string id = unsure["item"]["id"];
        CHECK(unsure["item"]["fields"]["title"] == kTitle);
        CHECK(unsure["item"]["lookup"]["suggestions"][0]["id"] == "10.1000/right");
        CHECK(e.search("is:unsure", "title", 1, 0)["total"] == 1);
        CHECK(code_of([&] { e.edit("item", id, json::array({{{"path", "/lookup"}, {"new", 1}}})); }) ==
              "invalid");
        SUBCASE("a suggestion") {
            const json item = e.accept(id, "10.1000/right");
            CHECK(item["citekey"] == "tester2021remarkable");  // was made from the guessed title before
            CHECK_FALSE(item.contains("lookup"));
        }
        SUBCASE("something else, by its DOI") {
            CHECK(e.accept(id, "doi.org/10.1000/other")["fields"]["title"] == "Another work");
        }
        SUBCASE("a key that somebody chose stays") {
            e.edit(
                "item", id,
                json::array({{{"path", "/citekey"}, {"old", unsure["item"]["citekey"]}, {"new", "mine"}}}));
            CHECK(e.accept(id, "10.1000/right")["citekey"] == "mine");
        }
        SUBCASE("none") {
            const json item = e.accept(id, "");
            CHECK_FALSE(item.contains("lookup"));
            CHECK(item["fields"] == unsure["item"]["fields"]);
        }
        CHECK(code_of([&] { e.accept(id, "10.1000/unknown"); }) == "not_found");
        CHECK(e.search("is:unsure", "title", 1, 0)["total"] == 0);
    }
    SUBCASE("no connection, tried again later") {
        services.down = true;
        CHECK(code_of([&] { e.import_item({{"id", "10.1000/right"}}, json::object(), false); }) == "failed");
        const json later = e.import_item(good, json::object(), false);
        CHECK(later["status"] == "retry");
        CHECK(e.work_status()["lookup"] == 1);
        e.work();
        CHECK_FALSE(e.work_waiting());  // not again at once
        CHECK(e.work_status()["lookup"] == 1);
        services.down = false;
        e.reindex();  // forgets how long to wait
        e.work();
        const json item = e.get("item", later["item"]["id"]);
        CHECK(item["fields"]["doi"] == "10.1000/right");
        CHECK(item["citekey"] == "tester2021remarkable");
        CHECK(e.work_status()["lookup"] == 0);
    }
    CHECK(code_of([&] { e.import_item({{"id", "no such file.pdf"}}, json::object(), false); }) == "invalid");
    CHECK(e.check(false)["problems"].empty());
}

TEST_CASE("long documents are read to the end") {
    Folder folder;
    Engine e(folder);
    std::vector<Page> pages(1203, {{10, kFiller}, {10, kFiller}, {10, kFiller}, {10, kFiller}});
    pages.back()[0].line = "The very last page has a unicorn.";
    const std::string hash = store(e, pdf(pages));
    e.documents().extract(hash, "long.pdf", "");
    const json text = e.documents().text(hash);
    CHECK(text["pages"].size() == pages.size());
    CHECK(text["pages"].back().get<std::string>().starts_with("The very last page has a unicorn."));
}

TEST_CASE("text recognition needs its language data") {
    Folder folder;
    Engine e(folder);
    std::string asked;
    e.fetch = [&](const std::string& url, const Headers&) {
        asked = url;
        return Response{404, ""};
    };
    e.edit("setting", "main",
           json::array({{{"path", "/ocr"}, {"new", "xyz"}}, {{"path", "/lookup"}, {"new", "off"}}}));
    CHECK(code_of([&] { e.import_item(source(e, pdf({{}})), json::object(), false); }) == "invalid");
    CHECK(asked.ends_with("/xyz.traineddata"));
}
