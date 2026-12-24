// Reads Zotero's data folder: zotero.sqlite and storage/KEY/FILE. Written for the tables of Zotero 5 to 11.

#include <algorithm>
#include <map>
#include <set>
#include <thread>

#include "client/migrate.hpp"
#include "core/csl.hpp"
#include "core/documents.hpp"
#include "core/sqlite.hpp"

namespace bt {
namespace {

using Fields = std::map<std::string, std::string>;

// ---------- Names of types and fields ----------

const std::map<std::string, std::string> kTypes{{"journalArticle", "journal-article"},
                                                {"conferencePaper", "conference-paper"},
                                                {"preprint", "preprint"},
                                                {"book", "book"},
                                                {"bookSection", "book-chapter"},
                                                {"thesis", "thesis"},
                                                {"report", "report"},
                                                {"presentation", "presentation"},
                                                {"computerProgram", "source-code"},
                                                {"dataset", "dataset"},
                                                {"webpage", "web-page"},
                                                {"document", "other"},
                                                {"attachment", "other"},
                                                {"note", "other"}};

// Every other type is created here. These have more in common with one of ours than its name.
const std::map<std::string, std::string> kSimilar{{"magazineArticle", "journal-article"},
                                                  {"newspaperArticle", "journal-article"},
                                                  {"encyclopediaArticle", "book-chapter"},
                                                  {"dictionaryEntry", "book-chapter"},
                                                  {"blogPost", "web-page"},
                                                  {"forumPost", "web-page"}};

const Fields kFields{{"abstractNote", "abstract"},
                     {"publicationTitle", "journal"},
                     {"bookTitle", "booktitle"},
                     {"proceedingsTitle", "booktitle"},
                     {"encyclopediaTitle", "booktitle"},
                     {"dictionaryTitle", "booktitle"},
                     {"university", "school"},
                     {"place", "address"},
                     {"issue", "number"},
                     {"reportNumber", "number"},
                     {"patentNumber", "number"},
                     {"issueDate", "date"},
                     {"accessDate", "accessed"},
                     {"versionNumber", "version"},
                     {"conferenceName", "event"},
                     {"meetingName", "event"},
                     {"company", "publisher"},
                     {"shortTitle", "shorttitle"}};

std::string separated(const std::string& camel, char separator) {  // "callNumber" -> "call-number"
    std::string out;
    for (size_t i = 0; i < camel.size(); ++i) {
        const bool upper = std::isupper(static_cast<unsigned char>(camel[i]));
        if (upper && i > 0 && std::islower(static_cast<unsigned char>(camel[i - 1]))) out += separator;
        out += static_cast<char>(std::tolower(static_cast<unsigned char>(camel[i])));
    }
    return out;
}

// Zotero stores "2012-03-00 March 2012": first for sorting, then as it was typed.
std::string date(const std::string& value) {
    const bool sortable = value.size() >= 10 && value[4] == '-' && value[7] == '-' &&
                          value.substr(0, 10).find_first_not_of("0123456789-") == value.npos;
    if (!sortable) return value;
    if (value.starts_with("0000")) return value.size() > 11 ? value.substr(11) : "";
    return value.substr(0, value.substr(5, 2) == "00" ? 4 : value.substr(8, 2) == "00" ? 7 : 10);
}

std::string person(const std::string& first, const std::string& last) {
    if (!first.empty()) return last + ", " + first;
    return last.find(' ') == last.npos ? last : "{" + last + "}";  // an organization
}

// Zotero's field "extra" has lines such as "Citation Key: smith2020", for what has no field of its own.
void use_extra(const std::string& extra, json& record) {
    std::string rest;
    for (size_t start = 0; start < extra.size();) {
        const size_t end = std::min(extra.find('\n', start), extra.size());
        const std::string line = extra.substr(start, end - start);
        start = end + 1;
        const size_t colon = line.find(": ");
        std::string name = colon == line.npos ? "" : lower(line.substr(0, colon));
        const std::string value = colon == line.npos ? "" : line.substr(colon + 2);
        json& fields = record["fields"];
        if (name.starts_with("tex."))
            name.erase(0, 4);
        else if (name != "citation key" && name != "doi" && name != "pmid" && name != "pmcid" &&
                 name != "arxiv")
            name.clear();
        if (name == "citation key" || name == "citationkey") {
            record["citekey"] = value;
        } else if (is_slug(name) && !value.empty() && !fields.contains(name)) {
            fields[name] = value;
        } else {
            rest += line + "\n";
        }
    }
    if (!rest.empty()) rest.pop_back();
    if (!rest.empty()) record["fields"]["extra"] = rest;
}

// ---------- Reading ----------

// Zotero may be running, and some versions let nobody else open the file. So this works with a copy.
struct Copy {
    fs::path folder = fs::temp_directory_path() / ("bibterm-" + new_id());

    explicit Copy(const fs::path& database) {
        fs::create_directories(folder);
        auto state = [&] {
            std::vector<std::pair<uintmax_t, fs::file_time_type>> out;
            for (auto suffix : {"", "-wal", "-journal"})
                if (const fs::path p = database.string() + suffix; fs::exists(p))
                    out.emplace_back(fs::file_size(p), fs::last_write_time(p));
            return out;
        };
        for (int attempt = 0; attempt < 10; ++attempt) {
            const auto before = state();
            for (auto suffix : {"", "-wal", "-journal"}) {
                fs::remove(path().string() + suffix);
                if (const fs::path p = database.string() + suffix; fs::exists(p))
                    fs::copy_file(p, path().string() + suffix);
            }
            if (state() == before) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
        }
        remove();
        throw Error("failed", "Zotero is changing its data; close it and try again");
    }
    ~Copy() { remove(); }
    fs::path path() const { return folder / "zotero.sqlite"; }
    void remove() const {
        std::error_code ignored;
        fs::remove_all(folder, ignored);
    }
};

class Zotero {
  public:
    Zotero(const fs::path& folder, std::string library, fs::path linked)
        : folder_(folder),
          library_(std::move(library)),
          linked_(std::move(linked)),
          copy_(folder / "zotero.sqlite"),
          db_(copy_.path(), false) {}

    Migration read() {
        out_.program = "Zotero";
        read_libraries();
        read_collections();
        read_values();
        read_items();
        read_notes();
        read_attachments();
        read_relations();
        for (int64_t id : order_) finish(id);
        report("savedSearches", " saved searches, which work differently here");
        if (pictures_) out_.remarks.push_back(std::to_string(pictures_) + " pictures inside notes");
        if (deleted_)
            out_.remarks.push_back(std::to_string(deleted_) + " files and notes that were in the trash");
        return std::move(out_);
    }

  private:
    struct Source {
        Migration::Item item;
        Fields fields;
    };

    bool has_table(const std::string& name) {
        return db_.query("SELECT 1 FROM sqlite_master WHERE type = 'table' AND name = ?", name).step();
    }

    void report(const std::string& table, const std::string& what) {
        if (!has_table(table)) return;
        auto row = db_.query("SELECT count(*) FROM " + table);
        if (row.step() && row.num(0)) out_.remarks.push_back(std::to_string(row.num(0)) + what);
    }

    void read_libraries() {
        std::string user;
        auto row = db_.query(
            "SELECT value FROM settings WHERE setting = 'account' AND key IN ('userID', "
            "'localUserKey') ORDER BY key = 'localUserKey' LIMIT 1");
        if (row.step()) user = row.str(0);
        auto libraries = db_.query("SELECT libraryID FROM libraries WHERE type = 'user'");
        while (libraries.step()) libraries_[libraries.num(0)] = {library_, "zotero user " + user};
        auto groups = db_.query("SELECT libraryID, groupID, name FROM groups ORDER BY name");
        while (groups.step()) {
            const std::string origin = "zotero group " + groups.str(1), id = lasting_id(origin);
            libraries_[groups.num(0)] = {id, origin};
            out_.libraries.push_back({{"id", id}, {"name", groups.str(2)}});
        }
    }
    std::string id_of(int64_t library, const std::string& key) {
        return lasting_id(libraries_.at(library).second + " " + key);
    }

    void read_collections() {
        const std::string deleted = has_table("deletedCollections")
                                        ? "collectionID IN (SELECT collectionID FROM deletedCollections)"
                                        : "0";
        std::map<int64_t, std::pair<int64_t, json>> waiting;  // with the parent
        auto row = db_.query(
            "SELECT collectionID, libraryID, key, collectionName, parentCollectionID FROM "
            "collections WHERE NOT " +
            deleted + " ORDER BY collectionName, collectionID");
        std::vector<int64_t> order;
        while (row.step()) {
            if (!libraries_.contains(row.num(1))) continue;
            std::string name = row.str(3);
            if (name.find('/') != name.npos) {
                std::replace(name.begin(), name.end(), '/', '-');
                out_.remarks.push_back("collection " + row.str(3) + ": now called " + name);
            }
            waiting[row.num(0)] = {row.num(4),
                                   {{"id", id_of(row.num(1), row.str(2))},
                                    {"name", name},
                                    {"library", libraries_.at(row.num(1)).first}}};
            order.push_back(row.num(0));
        }
        // Parents first.
        std::set<std::string> names;
        std::function<void(int64_t)> add = [&](int64_t id) {
            auto [parent, record] = waiting.at(id);
            if (collections_.contains(id)) return;
            if (waiting.contains(parent)) {
                add(parent);
                record["parent"] = collections_.at(parent);
            }
            // Zotero allows two collections with one name in the same place.
            const std::string name = record["name"], place = record["library"].get<std::string>() + "/" +
                                                             record.value("parent", "") + "/";
            for (int i = 2; !names.insert(place + record["name"].get<std::string>()).second; ++i)
                record["name"] = name + " " + std::to_string(i);
            collections_[id] = record["id"];
            out_.collections.push_back(record);
        };
        for (int64_t id : order) add(id);
    }

    void read_values() {
        auto row = db_.query(
            "SELECT itemID, fieldName, value FROM itemData JOIN fieldsCombined USING (fieldID) "
            "JOIN itemDataValues USING (valueID)");
        while (row.step()) values_[row.num(0)][row.str(1)] = row.str(2);
        auto trash = db_.query("SELECT itemID FROM deletedItems");
        while (trash.step()) trash_.insert(trash.num(0));
    }

    // The items themselves. Attachments and notes that belong to no item become items, too.
    void read_items() {
        auto row = db_.query(
            "SELECT itemID, libraryID, items.key, typeName, dateAdded FROM items JOIN itemTypesCombined "
            "USING "
            "(itemTypeID) WHERE typeName != 'annotation' AND itemID NOT IN (SELECT itemID FROM itemNotes "
            "WHERE "
            "parentItemID NOT NULL UNION SELECT itemID FROM itemAttachments WHERE parentItemID NOT NULL) "
            "ORDER BY dateAdded, itemID");
        while (row.step()) {
            const int64_t id = row.num(0);
            if (!libraries_.contains(row.num(1))) continue;  // a feed
            Source source;
            source.fields = values_[id];
            std::string added = row.str(4);  // 2024-01-31 12:00:00
            if (added.size() == 19) added = added.substr(0, 10) + "T" + added.substr(11) + "Z";
            source.item.record = {{"id", id_of(row.num(1), row.str(2))},
                                  {"library", libraries_.at(row.num(1)).first},
                                  {"created", added},
                                  {"type", type(row.str(3))},
                                  {"fields", json::object()},
                                  {"tags", json::array()},
                                  {"collections", json::array()}};
            if (trash_.contains(id)) source.item.record["trashed"] = true;
            by_key_[{row.num(1), row.str(2)}] = source.item.record["id"];
            sources_.emplace(id, std::move(source));
            order_.push_back(id);
        }
        auto creators = db_.query(
            "SELECT itemID, creatorType, firstName, lastName, fieldMode, coalesce(primaryField, 0) FROM "
            "itemCreators JOIN creators USING (creatorID) JOIN creatorTypes USING (creatorTypeID) JOIN items "
            "USING (itemID) LEFT JOIN itemTypeCreatorTypes AS allowed ON allowed.itemTypeID = "
            "items.itemTypeID "
            "AND allowed.creatorTypeID = itemCreators.creatorTypeID ORDER BY itemID, orderIndex");
        while (creators.step()) {
            if (!sources_.contains(creators.num(0))) continue;
            // Inventors, podcasters, directors: whoever made it is its author.
            const std::string role = creators.num(5) ? "author" : separated(creators.str(1), '-');
            sources_.at(creators.num(0))
                .item.record["fields"][role]
                .push_back(person(creators.num(4) ? "" : creators.str(2), creators.str(3)));
        }
        auto tags =
            db_.query("SELECT itemID, name FROM itemTags JOIN tags USING (tagID) ORDER BY itemID, name");
        while (tags.step())
            if (auto source = sources_.find(tags.num(0)); source != sources_.end() && !tags.str(1).empty())
                source->second.item.record["tags"].push_back(tags.str(1));
        auto members =
            db_.query("SELECT itemID, collectionID FROM collectionItems ORDER BY itemID, collectionID");
        while (members.step())
            if (sources_.contains(members.num(0)) && collections_.contains(members.num(1)))
                sources_.at(members.num(0))
                    .item.record["collections"]
                    .push_back(collections_.at(members.num(1)));
    }

    std::string type(const std::string& zotero) {
        if (auto known = kTypes.find(zotero); known != kTypes.end()) return known->second;
        const std::string id = separated(zotero, '-');
        if (new_types_.insert(id).second) {
            std::string name = separated(zotero, ' ');
            name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
            const auto similar = kSimilar.find(zotero);
            out_.types.push_back({{"id", id},
                                  {"name", name},
                                  {"extends", similar == kSimilar.end() ? "other" : similar->second}});
        }
        return id;
    }

    // The item that a note or file belongs to; nothing if it was deleted or belongs to a feed.
    Source* owner(int64_t id, int64_t parent) {
        const auto found = sources_.find(parent ? parent : id);
        if (parent && trash_.contains(id)) {
            ++deleted_;
            return nullptr;
        }
        return found == sources_.end() ? nullptr : &found->second;
    }
    static void add(Source& source, Migration::File file) {
        auto& files = source.item.files;
        const fs::path name = file.name = safe_name(file.name);
        for (int i = 2; std::ranges::any_of(files, [&](auto& f) { return f.name == file.name; }); ++i)
            file.name = name.stem().string() + "-" + std::to_string(i) + name.extension().string();
        files.push_back(std::move(file));
    }

    void read_notes() {
        auto row = db_.query("SELECT itemID, parentItemID, note, title FROM itemNotes ORDER BY itemID");
        while (row.step()) {
            Source* source = owner(row.num(0), row.num(1));
            if (!source) continue;
            const std::string title = row.str(3).empty() ? "Note" : without_markup(row.str(3));
            if (row.num(1) == 0) source->fields["title"] = title;
            add(*source, {"", to_markdown(row.str(2)), title.substr(0, 60) + ".md", "note"});
        }
    }

    void read_attachments() {
        enum { imported, imported_page, linked_file, linked_url, picture };
        auto row = db_.query(
            "SELECT itemID, parentItemID, linkMode, path, items.key, title.value FROM itemAttachments JOIN "
            "items "
            "USING (itemID) LEFT JOIN (SELECT itemID, value FROM itemData JOIN fieldsCombined USING "
            "(fieldID) JOIN "
            "itemDataValues USING (valueID) WHERE fieldName = 'title') AS title USING (itemID) ORDER BY "
            "itemID");
        while (row.step()) {
            const int64_t mode = row.num(2);
            pictures_ += mode == picture;
            Source* source = mode == picture ? nullptr : owner(row.num(0), row.num(1));
            if (!source) continue;
            std::string path = row.str(3);
            if (mode == linked_url) {
                source->item.record["fields"]["links"].push_back(values_[row.num(0)]["url"]);
                continue;
            }
            fs::path file = path;
            if (path.starts_with("storage:")) file = folder_ / "storage" / row.str(4) / path.substr(8);
            if (path.starts_with("attachments:")) file = linked_ / path.substr(12);
            const std::string name = file.filename();
            if (row.num(1) == 0 && source->fields["title"].empty()) source->fields["title"] = name;
            const std::string about = values_[row.num(1) ? row.num(1) : row.num(0)]["title"];
            if (!fs::is_regular_file(file)) {
                out_.remarks.push_back("file is missing: " + (name.empty() ? row.str(5) : name) +
                                       ", of: " + about);
            } else {
                const bool first =
                    std::ranges::none_of(source->item.files, [](auto& f) { return f.role == "main"; });
                const bool page = mode == imported_page && file.extension() == ".html";
                add(*source,
                    {file, "", name, first && !page && Documents::readable(name) ? "main" : "attachment"});
            }
            read_annotations(row.num(0), name, *source);
        }
    }

    // Zotero keeps annotations beside the PDF, not in it. They become a note.
    void read_annotations(int64_t attachment, const std::string& name, Source& source) {
        if (!has_table("itemAnnotations")) return;
        auto row = db_.query(
            "SELECT type, text, comment, pageLabel, itemID FROM itemAnnotations WHERE parentItemID = ? "
            "AND NOT isExternal ORDER BY sortIndex",
            attachment);
        static const char* const kinds[]{"", "highlight", "note", "picture", "drawing", "underlined", "text"};
        std::string note;
        while (row.step()) {
            if (trash_.contains(row.num(4))) continue;
            const std::string quote = row.str(1), comment = row.str(2);
            const int64_t kind = row.num(0);
            note += "- p. " + row.str(3) + ": ";
            if (!quote.empty()) note += "“" + quote + "”" + (comment.empty() ? "" : " — ");
            if (quote.empty() && comment.empty())
                note += std::string("(") + kinds[kind > 0 && kind < 7 ? kind : 0] + ")";
            note += comment + "\n";
        }
        if (!note.empty())
            add(source, {"", "# Annotations in " + name + "\n\n" + note,
                         fs::path(name).stem().string() + " annotations.md", "note"});
    }

    void read_relations() {
        auto row = db_.query(
            "SELECT itemID, libraryID, object FROM itemRelations JOIN items USING (itemID) JOIN "
            "relationPredicates USING (predicateID) WHERE predicate = 'dc:relation' ORDER BY itemID");
        while (row.step()) {
            const std::string object = row.str(2);  // http://zotero.org/users/local/abc/items/KEY
            const auto target = by_key_.find({row.num(1), object.substr(object.rfind('/') + 1)});
            if (sources_.contains(row.num(0)) && target != by_key_.end())
                sources_.at(row.num(0)).item.record["fields"]["related"].push_back(target->second);
        }
    }

    void finish(int64_t id) {
        Source& source = sources_.at(id);
        json& record = source.item.record;
        json& fields = record["fields"];
        std::string extra;
        for (auto& [name, value] : source.fields) {
            const auto known = kFields.find(name);
            const std::string ours = known == kFields.end() ? separated(name, '-') : known->second;
            if (name == "extra")
                extra = value;
            else if (name == "citationKey")
                record["citekey"] = value;
            else if (ours == "date")
                fields[ours] = date(value);
            else if (ours == "accessed")
                fields[ours] = value.substr(0, 10);
            else if (ours == "title" || ours == "booktitle")
                fields[ours] = without_markup(value);
            else if (name == "archiveID" && lower(value).starts_with("arxiv:")) {
                fields["eprint"] = value.substr(6);
                fields["archiveprefix"] = "arXiv";
            } else
                fields[ours] = value;
        }
        use_extra(extra, record);
        if (record.value("citekey", "x").empty()) record.erase("citekey");
        out_.items.push_back(std::move(source.item));
    }

    fs::path folder_;
    std::string library_;
    fs::path linked_;
    Copy copy_;
    Sqlite db_;
    Migration out_;
    std::map<int64_t, std::pair<std::string, std::string>> libraries_;  // ID here, and origin
    std::map<int64_t, std::string> collections_;
    std::map<int64_t, Fields> values_;
    std::map<int64_t, Source> sources_;
    std::vector<int64_t> order_;
    std::map<std::pair<int64_t, std::string>, std::string> by_key_;
    std::set<int64_t> trash_;
    std::set<std::string> new_types_;
    int64_t deleted_ = 0, pictures_ = 0;
};

}  // namespace

Migration read_zotero(const fs::path& folder, const std::string& library, const fs::path& linked) {
    if (!fs::is_regular_file(folder / "zotero.sqlite"))
        throw Error("not_found", "there is no zotero.sqlite in " + folder.string() +
                                     "; Zotero shows its folder under Settings, Advanced, Files and Folders");
    return Zotero(folder, library, linked).read();
}

std::string to_markdown(const std::string& html) {
    std::string out, link;
    std::vector<int> lists;  // the number of the last entry, or -1 without numbers
    bool code = false;
    auto line = [&](int empty) {  // starts a new line, after this many empty ones
        while (out.ends_with(' ')) out.pop_back();
        if (out.empty()) return;
        size_t ends = 0;
        while (ends < out.size() && out[out.size() - 1 - ends] == '\n') ++ends;
        out.append(ends > static_cast<size_t>(empty) ? 0 : static_cast<size_t>(empty) + 1 - ends, '\n');
    };
    for (size_t i = 0; i < html.size();) {
        size_t end = html.find('<', i);  // of a tag, not in "1 < 2"
        while (end < html.size() - 1 && !std::isalpha(static_cast<unsigned char>(html[end + 1])) &&
               html[end + 1] != '/' && html[end + 1] != '!')
            end = html.find('<', end + 1);
        end = std::min(end, html.size());
        std::string words = html.substr(i, end - i);
        if (!code) std::ranges::replace(words, '\n', ' ');
        if (!words.empty()) {
            const bool only_space = words.find_first_not_of(" \t") == words.npos;
            if ((words[0] == ' ' || only_space) && !out.empty() && !out.ends_with('\n') &&
                !out.ends_with(' '))
                out += ' ';
            if (!only_space) out += code ? words : without_markup(words) + (words.ends_with(' ') ? " " : "");
        }
        if (end == html.size()) break;
        const size_t close = std::min(html.find('>', end), html.size());
        const std::string tag = html.substr(end + 1, close - end - 1);
        const std::string name = lower(tag.substr(0, tag.find_first_of(" /", 1)));
        i = close + 1;
        if (name.size() == 2 && name[0] == 'h' && name[1] >= '1' && name[1] <= '6') {
            line(1);
            out += std::string(static_cast<size_t>(name[1] - '0'), '#') + " ";
        } else if (name == "p" || name == "div" || (name.size() == 3 && name.starts_with("/h"))) {
            if (!out.ends_with("- ") && !out.ends_with(". ") && !out.ends_with("> "))
                line(lists.empty() ? 1 : 0);
        } else if (name == "br") {
            line(0);
        } else if (name == "strong" || name == "b" || name == "/strong" || name == "/b") {
            out += "**";
        } else if (name == "em" || name == "i" || name == "/em" || name == "/i") {
            out += "*";
        } else if (name == "code" || name == "/code") {
            if (!code) out += "`";
        } else if (name == "pre" || name == "/pre") {
            code = name == "pre";
            line(code ? 1 : 0);
            out += "```\n";
        } else if (name == "blockquote") {
            line(1);
            out += "> ";
        } else if (name == "ul" || name == "ol") {
            if (lists.empty()) line(1);
            lists.push_back(name == "ul" ? -1 : 0);
        } else if ((name == "/ul" || name == "/ol") && !lists.empty()) {
            lists.pop_back();
            if (lists.empty()) line(1);
        } else if (name == "li" && !lists.empty()) {
            line(0);
            out += std::string(2 * (lists.size() - 1), ' ') +
                   (lists.back() < 0 ? "- " : std::to_string(++lists.back()) + ". ");
        } else if (name == "a") {
            const size_t start = tag.find("href=\"");
            link = start == tag.npos
                       ? ""
                       : without_markup(tag.substr(start + 6, tag.find('"', start + 6) - start - 6));
            if (!link.empty()) out += "[";
        } else if (name == "/a" && !link.empty()) {
            out += "](" + link + ")";
            link.clear();
        }
    }
    while (out.ends_with('\n') || out.ends_with(' ')) out.pop_back();
    return out + "\n";
}

}  // namespace bt
