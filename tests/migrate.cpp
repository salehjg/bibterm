// Taking over libraries from other programs. The Zotero database here has the tables of the real one, but
// only the columns that matter.
#include <fstream>

#include "client/migrate.hpp"
#include "core/sqlite.hpp"
#include "helpers.hpp"

namespace {

const char* const kTables = R"(
    CREATE TABLE settings (setting TEXT, key TEXT, value);
    CREATE TABLE libraries (libraryID INTEGER PRIMARY KEY, type TEXT);
    CREATE TABLE groups (groupID INTEGER PRIMARY KEY, libraryID INT, name TEXT);
    CREATE TABLE collections (collectionID INTEGER PRIMARY KEY, collectionName TEXT, parentCollectionID INT,
                              libraryID INT, key TEXT);
    CREATE TABLE deletedCollections (collectionID INTEGER PRIMARY KEY);
    CREATE TABLE collectionItems (collectionID INT, itemID INT);
    CREATE TABLE itemTypesCombined (itemTypeID INT, typeName TEXT);
    CREATE TABLE items (itemID INTEGER PRIMARY KEY, itemTypeID INT, dateAdded TEXT, libraryID INT, key TEXT);
    CREATE TABLE fieldsCombined (fieldID INT, fieldName TEXT);
    CREATE TABLE itemData (itemID INT, fieldID INT, valueID INT);
    CREATE TABLE itemDataValues (valueID INTEGER PRIMARY KEY, value);
    CREATE TABLE creators (creatorID INTEGER PRIMARY KEY, firstName TEXT, lastName TEXT, fieldMode INT);
    CREATE TABLE creatorTypes (creatorTypeID INTEGER PRIMARY KEY, creatorType TEXT);
    CREATE TABLE itemTypeCreatorTypes (itemTypeID INT, creatorTypeID INT, primaryField INT);
    CREATE TABLE itemCreators (itemID INT, creatorID INT, creatorTypeID INT, orderIndex INT);
    CREATE TABLE tags (tagID INTEGER PRIMARY KEY, name TEXT);
    CREATE TABLE itemTags (itemID INT, tagID INT);
    CREATE TABLE deletedItems (itemID INTEGER PRIMARY KEY);
    CREATE TABLE itemNotes (itemID INTEGER PRIMARY KEY, parentItemID INT, note TEXT, title TEXT);
    CREATE TABLE itemAttachments (itemID INTEGER PRIMARY KEY, parentItemID INT, linkMode INT, path TEXT);
    CREATE TABLE itemAnnotations (itemID INTEGER PRIMARY KEY, parentItemID INT, type INT, text TEXT, comment TEXT,
                                  pageLabel TEXT, sortIndex TEXT, isExternal INT);
    CREATE TABLE relationPredicates (predicateID INTEGER PRIMARY KEY, predicate TEXT);
    CREATE TABLE itemRelations (itemID INT, predicateID INT, object TEXT);
    CREATE TABLE savedSearches (savedSearchID INTEGER PRIMARY KEY);
    INSERT INTO settings VALUES ('account', 'localUserKey', 'abc');
    INSERT INTO libraries VALUES (1, 'user'), (2, 'group'), (3, 'feed');
    INSERT INTO groups VALUES (77, 2, 'Our group');
    INSERT INTO itemTypesCombined VALUES (1, 'annotation'), (2, 'attachment'), (3, 'note'), (4, 'journalArticle'),
        (5, 'blogPost'), (6, 'statute');
    INSERT INTO creatorTypes VALUES (1, 'author'), (2, 'editor'), (3, 'seriesEditor');
    INSERT INTO itemTypeCreatorTypes VALUES (4, 1, 1), (4, 2, 0), (5, 3, 1);
    INSERT INTO relationPredicates VALUES (1, 'dc:relation'), (2, 'owl:sameAs');
)";

struct ZoteroFolder : Folder {
    Sqlite sql;
    int fields = 0, values = 0;

    ZoteroFolder() : sql((fs::create_directories(path), path / "zotero.sqlite")) { sql.exec(kTables); }
    void item(int id, int type, const std::vector<std::pair<std::string, std::string>>& with = {},
              int library = 1) {
        sql.run(
            "INSERT INTO items VALUES (?, ?, '2020-01-0" + std::to_string(id % 9 + 1) + " 10:00:00', ?, ?)",
            id, type, library, "KEY" + std::to_string(id));
        for (auto& [name, value] : with) {
            sql.run("INSERT INTO fieldsCombined VALUES (?, ?)", ++fields, name);
            sql.run("INSERT INTO itemDataValues VALUES (?, ?)", ++values, value);
            sql.run("INSERT INTO itemData VALUES (?, ?, ?)", id, fields, values);
        }
    }
    void file(const std::string& where, const std::string& content) {
        fs::create_directories((path / where).parent_path());
        std::ofstream(path / where) << content;
    }
};

const json* find(const Migration& m, const std::string& title) {
    for (auto& item : m.items)
        if (item.record["fields"].value("title", "") == title) return &item.record;
    return nullptr;
}
std::set<std::string> files_of(const Migration& m, const std::string& title) {
    std::set<std::string> out;
    for (auto& item : m.items)
        if (item.record["fields"].value("title", "") == title)
            for (auto& f : item.files) out.insert(f.role + " " + f.name);
    return out;
}
bool remarked(const Migration& m, const std::string& part) {
    return std::ranges::any_of(m.remarks, [&](auto& r) { return r.find(part) != r.npos; });
}

}  // namespace

TEST_CASE("Zotero's notes become Markdown") {
    CHECK(to_markdown("<div class=\"zotero-note znv1\"><h1>One</h1><p>a <strong>b</strong> <em>c</em> &amp; "
                      "d</p></div>") == "# One\n\na **b** *c* & d\n");
    CHECK(to_markdown("<p>x</p>\n<ul>\n<li>one</li>\n<li><p>two</p><ol><li>in</li><li>side</li></ol></li>\n</"
                      "ul>\n<p>y</p>") == "x\n\n- one\n- two\n  1. in\n  2. side\n\ny\n");
    CHECK(
        to_markdown(
            "<p>see <a "
            "href=\"https://a.b/?x=1&amp;y=2\">this</a>.<br>next</p><blockquote><p>said</p></blockquote>") ==
        "see [this](https://a.b/?x=1&y=2).\nnext\n\n> said\n");
    CHECK(to_markdown("<pre>a  b\n  c</pre>") == "```\na  b\n  c\n```\n");
    CHECK(to_markdown("no tags, 1 < 2") == "no tags, 1 < 2\n");
    CHECK(to_markdown("") == "\n");
}

TEST_CASE("a Zotero library is taken over completely") {
    ZoteroFolder zotero;
    auto run = [&](const std::string& sql) { zotero.sql.exec(sql); };
    // "Child" and "A/B" come before their parent in the alphabet; "Twice" is there twice.
    run("INSERT INTO collections VALUES (1, 'Child', 2, 1, 'C1'), (2, 'Parent', NULL, 1, 'C2'), (3, 'A/B', "
        "1, 1, 'C3'), "
        "(4, 'Twice', NULL, 1, 'C4'), (5, 'Twice', NULL, 1, 'C5'), (6, 'Gone', NULL, 1, 'C6'), (7, 'Parent', "
        "NULL, 2, 'C7')");
    run("INSERT INTO deletedCollections VALUES (6)");
    zotero.item(1, 4,
                {{"title", "The <i>first</i>"},
                 {"date", "2012-03-00 March 2012"},
                 {"publicationTitle", "Journal"},
                 {"issue", "3"},
                 {"DOI", "10.1/x"},
                 {"accessDate", "2024-01-05 10:00:00"},
                 {"extra", "Citation Key: smith2020\nPMID: 12\nsome words\ntex.howpublished: online"}});
    zotero.item(2, 5,
                {{"title", "A post"},
                 {"blogTitle", "Blog"},
                 {"date", "0000-00-00 soon"},
                 {"extra", "Citation Key: a b"}});
    zotero.item(3, 6, {{"title", "A law"}, {"codeNumber", "5"}});
    zotero.item(4, 4, {{"title", "In the trash"}});
    zotero.item(5, 4, {{"title", "From a feed"}}, 3);
    zotero.item(6, 4, {{"title", "Shared"}}, 2);
    run("INSERT INTO deletedItems VALUES (4), (13), (25)");
    run("INSERT INTO collectionItems VALUES (3, 1), (5, 1), (6, 1), (7, 6)");
    run("INSERT INTO creators VALUES (1, 'Ann', 'de Vries', 0), (2, '', 'World Health Organization', 1), (3, "
        "'Ed', 'Itor', 0)");
    run("INSERT INTO itemCreators VALUES (1, 2, 1, 1), (1, 1, 1, 0), (1, 3, 2, 2), (2, 3, 3, 0)");
    run("INSERT INTO tags VALUES (1, 'b'), (2, 'a'); INSERT INTO itemTags VALUES (1, 1), (1, 2)");
    for (int note : {11, 12, 13}) zotero.item(note, 3);
    run("INSERT INTO itemNotes VALUES (11, 1, '<p>Hello</p>', 'Hello'), (12, NULL, '<p>Alone &amp; "
        "free</p>', 'Alone &amp; free'), "
        "(13, 1, '<p>deleted</p>', 'deleted')");
    zotero.item(21, 2, {{"title", "PDF"}});
    zotero.item(22, 2, {{"title", "More"}});
    zotero.item(23, 2, {{"title", "Lost"}});
    zotero.item(24, 2, {{"title", "Alone"}});
    zotero.item(25, 2);
    zotero.item(26, 2, {{"url", "https://a.b"}});
    zotero.item(27, 2);
    zotero.item(28, 2);
    run("INSERT INTO itemAttachments VALUES (21, 1, 0, 'storage:paper.pdf'), (22, 1, 1, "
        "'storage:paper.pdf'), "
        "(23, 1, 0, 'storage:lost.pdf'), (24, NULL, 0, 'storage:alone.pdf'), (25, 1, 0, 'storage:x.pdf'), "
        "(26, 1, 3, NULL), "
        "(27, 1, 2, 'attachments:sub/linked.pdf'), (28, 11, 4, 'storage:picture.png')");
    zotero.file("storage/KEY21/paper.pdf", "one");
    zotero.file("storage/KEY22/paper.pdf", "two");
    zotero.file("storage/KEY24/alone.pdf", "three");
    zotero.file("elsewhere/sub/linked.pdf", "four");
    for (int id : {31, 32, 33}) zotero.item(id, 1);
    run("INSERT INTO itemAnnotations VALUES (31, 21, 1, 'quoted', 'why?', '7', '2', 0), (32, 21, 4, NULL, "
        "NULL, '3', '1', 0), "
        "(33, 21, 1, 'in the PDF itself', NULL, '1', '0', 1)");
    run("INSERT INTO itemRelations VALUES (1, 1, 'http://zotero.org/users/local/abc/items/KEY2'), "
        "(1, 2, 'http://zotero.org/groups/77/items/KEY6'), (2, 1, "
        "'http://zotero.org/users/local/abc/items/NONE')");
    run("INSERT INTO savedSearches VALUES (1)");

    const Migration m = read_zotero(zotero, "main", zotero.path / "elsewhere");
    CHECK(m.items.size() == 7);  // 1 to 4, 6, and the note and the file that stand alone
    REQUIRE(find(m, "The first"));
    const json first = *find(m, "The first"), fields = first["fields"];
    CHECK(first["type"] == "journal-article");
    CHECK(first["citekey"] == "smith2020");
    CHECK(first["created"] == "2020-01-02T10:00:00Z");
    CHECK(first["tags"] == json{"a", "b"});
    CHECK(fields["date"] == "2012-03");
    CHECK(fields["journal"] == "Journal");
    CHECK(fields["number"] == "3");
    CHECK(fields["doi"] == "10.1/x");
    CHECK(fields["accessed"] == "2024-01-05");
    CHECK(fields["pmid"] == "12");
    CHECK(fields["howpublished"] == "online");
    CHECK(fields["extra"] == "some words");
    CHECK(fields["author"] == json{"de Vries, Ann", "{World Health Organization}"});
    CHECK(fields["editor"] == json::array({"Itor, Ed"}));
    CHECK(fields["links"] == json::array({"https://a.b"}));
    CHECK(fields["related"] == json::array({(*find(m, "A post"))["id"]}));
    CHECK(files_of(m, "The first") == Keys{"main paper.pdf", "attachment paper-2.pdf",
                                           "attachment linked.pdf", "note Hello.md",
                                           "note paper annotations.md"});
    for (auto& item : m.items)
        for (auto& f : item.files)
            if (f.name == "paper annotations.md")
                CHECK(f.text == "# Annotations in paper.pdf\n\n- p. 3: (drawing)\n- p. 7: “quoted” — why?\n");
    CHECK((*find(m, "A post"))["fields"]["author"] == json::array({"Itor, Ed"}));  // its main creator
    CHECK((*find(m, "A post"))["fields"]["date"] == "soon");
    CHECK((*find(m, "In the trash"))["trashed"] == true);
    CHECK(find(m, "Alone & free"));
    CHECK(files_of(m, "Alone") == Keys{"main alone.pdf"});
    CHECK(m.types.size() == 2);
    CHECK(m.types[0] == json{{"id", "blog-post"}, {"name", "Blog post"}, {"extends", "web-page"}});
    std::vector<std::string> names;
    for (auto& c : m.collections) names.push_back(c["name"]);
    CHECK(names == std::vector<std::string>{"Parent", "Child", "A-B", "Parent", "Twice", "Twice 2"});
    for (auto part : {"lost.pdf", "A/B", "1 saved searches", "1 pictures", "2 files and notes"})
        CHECK(remarked(m, part));

    // Now through an engine. The first attempt breaks off, as if the connection was lost.
    Folder target;
    Engine(target).create("item", {{"citekey", "smith2020"}, {"fields", {{"title", "Mine"}}}});
    auto migrate = [&](size_t until) {
        Client client(json{{"data", target.path.string()}});
        return take_over(client, m, [&](size_t done, size_t) {
            if (done == until) throw Error("unreachable", "lost");
        });
    };
    CHECK(code_of([&] { migrate(3); }) == "unreachable");
    json result = migrate(1000);
    CHECK(result["known"] == 3);
    CHECK(result["items"] == 4);
    result = migrate(1000);
    CHECK(result["known"] == 7);
    CHECK(result["items"] == 0);
    Engine engine(target);
    CHECK(engine.search("", "title", -1, 0)["total"] == 7);  // with the one from before, without the trash
    CHECK(engine.search("in:Parent", "title", -1, 0)["total"] == 2);  // one in each library
    CHECK(engine.check(false)["problems"].empty());
    CHECK(engine.get("item", "smith2020")["fields"]["title"] == "Mine");
    CHECK(engine.get("item", first["id"])["fields"]["title"] == "The first");  // with another key

    Folder other;
    Engine(other).create("item", {{"citekey", "smith2020"}, {"fields", {{"title", "Mine"}}}});
    Client client(json{{"data", other.path.string()}});
    result = take_over(client, m, [](size_t, size_t) {});
    CHECK(result["remarks"].dump().find("smith2020: the citation key is now") != std::string::npos);
    CHECK(result["files"] == 4);
    CHECK(result["notes"] == 3);
    CHECK(result["collections"] == 6);
}

TEST_CASE("Zotero may be running, and other folders are refused") {
    ZoteroFolder zotero;
    zotero.item(1, 4, {{"title", "Not yet in the main file"}});
    CHECK(fs::file_size(zotero.path / "zotero.sqlite-wal") > 0);  // Zotero has it open, like this test
    CHECK(read_zotero(zotero, "main", "").items.size() == 1);
    Folder empty;
    CHECK(code_of([&] { read_zotero(empty, "main", ""); }) == "not_found");
    CHECK(code_of([&] { read_papis(empty, "main", {}); }) == "not_found");
}

TEST_CASE("a Papis library is taken over completely") {
    Folder papis;
    auto document = [&](const std::string& place, const std::string& info) {
        fs::create_directories(papis.path / place);
        std::ofstream(papis.path / place / "info.yaml") << info;
    };
    document(
        "a",
        "title: 'A: title'\nauthor: Doe, Jane and Kim Lee\nyear: 2019\nmonth: '5'\ntype: article\nref: "
        "doe2019\n"
        "tags: x y\nfiles:\n- paper.pdf\n- more.txt\n- lost.pdf\nnotes: notes.md\npapis_id: abc\n"
        "time-added: 2024-01-05-10:00:00\njournaltitle: J\nmy_Field: 7\ncitations:\n- {doi: 10.1/cited}\n");
    for (auto name : {"paper.pdf", "more.txt", "notes.md"}) std::ofstream(papis.path / "a" / name) << name;
    document("topic/sub/b",
             "title: |\n  Two\n  lines\nauthor: wrong\nauthor_list:\n- family: Müller\n  given: Félix\n- "
             "family: ACME\n"
             "month: sep\nyear: '2020'\ntags: [one, two words]\ntype: standard\n");
    document("topic/c", "title: Third\ntags: one, two words\neprint: '2101.00001'\n");
    document("broken", "title: [never closed\n  x: {");
    document(".git/d", "title: hidden\n");

    const std::vector<json> types{{{"id", "journal-article"}, {"bibtex", "article"}},
                                  {{"id", "other"}, {"bibtex", "misc"}}};
    const Migration m = read_papis(papis, "main", types);
    REQUIRE(m.items.size() == 3);
    const json a = *find(m, "A: title");
    CHECK(a["type"] == "journal-article");
    CHECK(a["citekey"] == "doe2019");
    CHECK(a["created"] == "2024-01-05T10:00:00Z");
    CHECK(a["tags"] == json{"x", "y"});
    CHECK(a["fields"]["author"] == json{"Doe, Jane", "Lee, Kim"});
    CHECK(a["fields"]["date"] == "2019-05");
    CHECK(a["fields"]["journal"] == "J");
    CHECK(a["fields"]["my_field"] == "7");
    CHECK(a["fields"]["citations"] == R"([{"doi":"10.1/cited"}])");
    CHECK(files_of(m, "A: title") == Keys{"main paper.pdf", "attachment more.txt", "note notes.md"});
    const json b = *find(m, "Two\nlines\n");
    CHECK(b["fields"]["author"] == json{"Müller, Félix", "ACME"});
    CHECK(b["fields"]["date"] == "2020-09");
    CHECK(b["fields"]["entrytype"] == "standard");
    CHECK(b["tags"] == json{"one", "two words"});
    CHECK((*find(m, "Third"))["tags"] == json{"one", "two words"});
    CHECK((*find(m, "Third"))["type"] == "preprint");
    REQUIRE(m.collections.size() == 2);
    CHECK(m.collections[0]["name"] == "topic");
    CHECK(m.collections[1]["parent"] == m.collections[0]["id"]);
    CHECK(b["collections"] == json::array({m.collections[1]["id"]}));
    for (auto part : {"a/lost.pdf", "broken/info.yaml"}) CHECK(remarked(m, part));
}
