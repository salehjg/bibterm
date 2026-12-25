// Works that cite an item: finding them, leaving out what is here already, and adding some.
#include <chrono>

#include "fake_server.hpp"
#include "helpers.hpp"

namespace {

json setting(Engine& e, const char* name, const std::string& value) {
    const json old = e.get("setting", "main").value(name, json());
    return e.edit("setting", "main",
                  json::array({{{"path", std::string("/") + name}, {"old", old}, {"new", value}}}));
}

// A work as OpenAlex describes it.
json work(const std::string& title, const std::string& doi, const std::string& place) {
    return {{"id", "https://openalex.org/W5"},
            {"title", title},
            {"doi", doi.empty() ? json() : json("https://doi.org/" + doi)},
            {"type", "article"},
            {"publication_date", "2021-03-04"},
            {"cited_by_count", 7},
            {"authorships",
             {{{"author", {{"display_name", "Somebody Else First"}}}},
              {{"author", {{"display_name", "Ann Tester"}}}}}},
            {"abstract_inverted_index", {{"again", {1, 3}}, {"Again", {0}}, {"and", {2}}}},
            {"biblio", {{"volume", "3"}, {"issue", nullptr}, {"first_page", "1"}, {"last_page", "9"}}},
            {"primary_location", {{"source", {{"type", "journal"}, {"display_name", "Journal"}}}}},
            {"locations", {{{"landing_page_url", place}}, {{"landing_page_url", nullptr}}}}};
}

}  // namespace

TEST_CASE("works that cite an item are found, and what is here is left out") {
    Folder folder;
    FakeServer server;
    server.key = "secret";
    Engine e(folder);
    setting(e, "openalex_url", server.openalex());
    const json item = make(e, "Cited", {{"fields", {{"doi", "10.1000/cited"}}}});
    const json gpu = e.collection("main", "HPC/GPU", true), hpc = e.collection("main", "HPC", true);
    auto ask = [&](json wanted) {
        wanted["key"] = "secret";
        if (!wanted.contains("openalex")) wanted["id"] = item["id"];
        return e.citations(wanted);
    };

    json page = ask({{"limit", 100}});
    CHECK(page["total"] == 250);
    CHECK(page["works"].size() == 100);
    const json first = page["works"][0];
    CHECK(first["record"]["type"] == "journal-article");
    CHECK(first["record"]["fields"] == json{{"title", "Work 0 about solvers"},
                                            {"author", {"van Test, Ann"}},
                                            {"date", "2026-01-02"},
                                            {"journal", "Journal of Tests"},
                                            {"abstract", "All about solvers solvers"},
                                            {"url", "https://example.org/0"}});
    size_t seen = 100;
    while (page.contains("cursor")) {
        page = ask({{"limit", 100}, {"cursor", page["cursor"]}});
        seen += page["works"].size();
    }
    CHECK(seen == 250);
    CHECK(ask({{"sort", "-cited"}, {"limit", 1}})["works"][0]["cited"] == 249);
    CHECK(ask({{"query", "weather, or so"}})["total"] == 83);
    for (auto [sort, author] :
         {std::pair{"author", "Li, Wei"}, {"-author", "van Test, Ann"}, {"journal", "Liang, Bo"}}) {
        page = ask({{"sort", sort}, {"limit", 5}});
        CHECK(page["works"].size() == 250);  // all at once
        CHECK_FALSE(page.contains("cursor"));
        CHECK(page["partial"] == false);
        CHECK(page["works"][0]["record"]["fields"]["author"][0] == author);
    }
    CHECK(ask({{"direction", "cited"}})["total"] == 0);

    // Added to a collection. It has no DOI, so what OpenAlex says has to do.
    json added = e.import_item(first, {{"collections", {gpu["id"]}}, {"tags", {"new"}}}, false);
    CHECK(added["status"] == "found");
    CHECK(added["item"]["fields"] == first["record"]["fields"]);
    CHECK(added["item"]["collections"] == json::array({gpu["id"]}));
    CHECK(ask({{"limit", 10}})["left_out"] == 1);
    CHECK(ask({{"limit", 10}, {"collection", hpc["id"]}})["left_out"] == 1);  // it is below
    const json other = e.collection("main", "Other", true);
    page = ask({{"limit", 10}, {"collection", other["id"]}});
    CHECK(page["left_out"] == 0);
    CHECK(page["works"][0]["item"]["id"] == added["item"]["id"]);
    CHECK_FALSE(page["works"][1].contains("item"));

    // It is not added twice, but goes into the other collection, too.
    added = e.import_item(page["works"][0], {{"collections", {other["id"]}}}, false);
    CHECK(added["status"] == "exists");
    CHECK(added["item"]["collections"].size() == 2);
    CHECK(e.search("", "title", 0, 0)["total"] == 2);
    // Another library is another matter.
    e.create("library", {{"id", "second"}, {"name", "Second"}});
    added = e.import_item(first, {{"library", "second"}}, false);
    CHECK(added["status"] == "found");
    CHECK(added["item"]["library"] == "second");

    CHECK(code_of([&] { e.citations({{"id", item["id"]}, {"key", "wrong"}}); }) == "invalid");
    // From a work in the list to those that cite it. It need not be in the library.
    page = ask({{"openalex", first["openalex"]}});
    CHECK(page["total"] == 7);
    CHECK(page["works"][0]["record"]["fields"]["title"] == "Citing W1000, number 0");
    CHECK(ask({{"openalex", "W1000"}, {"direction", "cited"}})["total"] == 2);
    CHECK(ask({{"openalex", "W1"}, {"collection", hpc["id"]}, {"limit", 10}})["left_out"] == 1);
    for (auto wrong : {"1000", "W", "W1,is_oa:true", "https://openalex.org/W1"})
        CHECK(code_of([&] { ask({{"openalex", wrong}}); }) == "invalid");
    CHECK(code_of([&] { ask({{"sort", "color"}}); }) == "invalid");
    CHECK(code_of([&] { ask({{"direction", "up"}}); }) == "invalid");
    CHECK(code_of([&] { ask({{"collection", "nope"}}); }) == "not_found");
    CHECK(code_of([&] { e.citations({{"id", make(e, "Short")["id"]}, {"key", "secret"}}); }) == "not_found");
    setting(e, "openalex_url", "");
    int asked = 0;
    for (const int status : {0, 429, 500})
        CHECK(code_of([&] {
                  e.fetch = [&](const std::string&, const Headers&) {
                      return ++asked, Response{status, "{}"};
                  };
                  e.citations({{"id", item["id"]}});
              }) == "failed");
    CHECK(asked == 3);
}

TEST_CASE("a work is recognized in all its forms") {
    Folder folder;
    Engine e(folder);
    json found =
        work("A paper that is on arXiv, too", "10.1000/published", "http://arxiv.org/abs/2101.00001v2");
    const json by_title = found;
    std::string asked, authorization;
    bool down = false;
    e.fetch = [&](const std::string& url, const Headers& headers) -> Response {
        asked = url;
        if (url.starts_with("https://doi.org/") || url.starts_with("https://api.datacite.org/"))
            return down ? Response{}
                        : Response{200, json{{"type", "journal-article"},
                                             {"title", "A paper that is on arXiv, too"},
                                             {"publisher", "Press"}}
                                            .dump()};
        if (const auto key = headers.find("Authorization"); key != headers.end()) authorization = key->second;
        const json& answer = url.find("title.search") == url.npos ? found : by_title;
        return {200, json{{"meta", {{"count", 1}}}, {"results", json::array({answer})}}.dump()};
    };
    // This one has no ID, so it is found by its title.
    const json item = make(e, "A paper that is on ArXiv too",
                           {{"fields", {{"date", "2020"}, {"author", json::array({"Tester, A."})}}}});
    json page = e.citations({{"id", item["id"]}, {"key", "k"}});
    CHECK(authorization == "Bearer k");
    CHECK(asked.find("cites:W5") != asked.npos);
    const json fields = page["works"][0]["record"]["fields"];
    CHECK(fields["eprint"] == "2101.00001");
    CHECK(fields["pages"] == "1--9");
    CHECK(fields["abstract"] == "Again again and again");
    CHECK_FALSE(page["works"][0].contains("cursor"));
    // Another year or another author: another work.
    for (json other : {json{{"date", "2009"}}, json{{"author", json::array({"Else, B."})}}}) {
        other["title"] = "A paper that is on arXiv, too!";
        CHECK(code_of([&] { e.citations({{"id", make(e, "", {{"fields", other}})["id"]}}); }) == "not_found");
    }

    // The library has the preprint of the published paper.
    const json preprint =
        make(e, "Its first title", {{"type", "preprint"}, {"fields", {{"eprint", "2101.00001"}}}});
    page = e.citations({{"id", item["id"]}});
    CHECK(page["left_out"] == 1);
    CHECK(e.import_item({{"id", "10.1000/published"}, {"record", {{"type", "other"}, {"fields", fields}}}},
                        json::object(), false)["item"]["id"] == preprint["id"]);
    e.remove("item", preprint["id"]);

    // The full record comes from doi.org, and only the abstract from OpenAlex. Without doi.org, all of it.
    const json source = work("Another one", "10.1000/another", "");
    found = source;
    page = e.citations({{"id", item["id"]}});
    for (const bool without : {false, true}) {
        down = without;
        const json added = e.import_item(page["works"][0], json::object(), true)["item"]["fields"];
        CHECK(added["doi"] == "10.1000/another");
        CHECK(added["abstract"] == "Again again and again");
        CHECK(added.contains("publisher") != without);
        CHECK(added.contains("volume") == without);
    }
}

TEST_CASE("of very many works, the newest ones are sorted by author") {
    Folder folder;
    Engine e(folder);
    const json item = make(e, "Famous", {{"fields", {{"doi", "10.1000/famous"}}}});
    int pages = 0;
    e.fetch = [&](const std::string& url, const Headers&) -> Response {
        if (url.find("/works/") != url.npos) return {200, R"({"id": "https://openalex.org/W5"})"};
        ++pages;
        json works = json::array();
        for (int i = 0; i < 100; ++i) {
            json one = work("Work " + std::to_string(pages * 100 + i), "", "");
            one["authorships"][0]["author"]["display_name"] =
                i ? "Zoe Last" : "Ann First" + std::to_string(9 - pages % 10);
            if (i == 99) one["authorships"] = json::array();
            works.push_back(one);
        }
        return {200, json{{"meta", {{"count", 5000}, {"next_cursor", "next"}}}, {"results", works}}.dump()};
    };
    const json found = e.citations({{"id", item["id"]}, {"sort", "author"}});
    CHECK(pages == 10);
    CHECK(found["total"] == 5000);
    CHECK(found["works"].size() == 1000);
    CHECK(found["partial"] == true);
    CHECK(found["works"][0]["record"]["fields"]["author"][0] == "First0, Ann");
    CHECK_FALSE(found["works"][999]["record"]["fields"].contains("author"));  // at the end
}

TEST_CASE("items are sorted as people expect") {
    Folder folder;
    Engine e(folder);
    for (std::string author : {"Zorn, M.", "Öz, A.", "Liang, A.", "Li, Wei", "{van Dam}", ""})
        make(e, author.empty() ? "nobody" : "\"" + author,
             {{"fields", {{"author", author.empty() ? json() : json::array({author})}}}});
    auto order = [&](const std::string& sort) {
        std::string out;
        const json found = e.search("", sort, -1, 0);
        for (auto& item : found["items"])
            out += item["fields"].contains("author")
                       ? item["fields"]["author"][0].get<std::string>().substr(0, 3) + "|"
                       : "-";
        return out;
    };
    CHECK(order("author") == "Li,|Lia|Öz|{va|Zor|-");
    CHECK(order("-author") == "Zor|{va|Öz|Lia|Li,|-");  // without an author: last either way
    CHECK(order("title") == "Li,|Lia|-Öz|{va|Zor|");
    for (auto sort : {"date", "journal", "type", "citekey", "added", "modified"})
        CHECK(order(sort).size() > 10);
    CHECK(code_of([&] { order("color"); }) == "invalid");
}

TEST_CASE("the tree of collections counts items once") {
    Folder folder;
    Engine e(folder);
    const json gpu = e.collection("main", "b/Gpu", true), b = e.collection("main", "b", true);
    e.collection("main", "A", true);
    make(e, "One", {{"collections", {gpu["id"], b["id"]}}});
    make(e, "Two", {{"collections", {b["id"]}}});
    make(e, "Gone", {{"collections", {b["id"]}}, {"trashed", true}});
    std::string seen;
    for (auto& c : e.tree(""))
        seen += text(c["depth"]) + " " + c["path"].get<std::string>() + " " + text(c["count"]) + "\n";
    CHECK(seen == "0 A 0\n0 b 2\n1 b/Gpu 1\n");
    CHECK(e.tree("nope").empty());
}
