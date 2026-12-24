#pragma once
// Takes over the library of another program: first it is read into this form, then sent to the engine. The
// other program's data is never changed.

#include "client/client.hpp"

namespace bt {

struct Migration {
    struct File {
        fs::path path;     // where it is now, or
        std::string text;  // its content, for notes
        std::string name, role;
    };
    struct Item {
        json record;
        std::vector<File> files;
    };
    std::string program;
    std::vector<json> libraries, types, collections;  // what a record refers to comes before it
    std::vector<Item> items;
    std::vector<std::string> remarks;  // what is missing, or could not be taken over as it was
};

// `library` is the ID of the library here that gets the items. Groups in Zotero become libraries of their
// own. `linked` is where Zotero's "linked attachment base directory" is now.
Migration read_zotero(const fs::path& folder, const std::string& library, const fs::path& linked);
// `types` are the engine's, to recognize Papis's types by their BibTeX names.
Migration read_papis(const fs::path& folder, const std::string& library, const std::vector<json>& types);

// Sends everything. The same item gets the same ID each time, so this can be repeated after an interruption,
// or later for what is new. Returns {"items", "files", "notes", "collections", "known", "remarks"}; `known`
// items were there already and are not touched.
json take_over(Client& client, const Migration& migration,
               const std::function<void(size_t done, size_t all)>& progress);

// An ID that depends only on this text.
std::string lasting_id(const std::string& origin);

// What Zotero's notes, which are HTML, look like as Markdown.
std::string to_markdown(const std::string& html);

}  // namespace bt
