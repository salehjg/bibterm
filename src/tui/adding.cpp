// Adding all PDFs of a folder. Each file is a job of its own, so that other slow work can happen in between.

#include "client/importing.hpp"
#include "client/library.hpp"
#include "tui/pages.hpp"
#include "tui/places.hpp"

namespace bt {

struct App::Adding {
    Imports imports;
    fs::path folder;
    FoundFiles found;
    size_t next = 0;
    bool stopped = false;
};

static std::string count_of(size_t n, const std::string& thing) {
    return std::to_string(n) + " " + thing + (n == 1 ? "" : "s");
}

void App::add_folder(const fs::path& folder, const json& defaults, const std::string& place) {
    if (!adding_.expired()) return say("Another folder is still being added", true);
    work_slowly("Looking into " + folder.string(), [this, folder, defaults, place](Client&) -> Done {
        const FoundFiles found = pdfs_in(folder);
        return [this, folder, defaults, place, found] {
            if (found.pdfs.empty()) return say("There is no PDF in " + folder.string(), true);
            ask("Add " + count_of(found.pdfs.size(), "PDF") + " from " + folder.string() + " to " + place +
                    "? Those that belong to items you have are added there.",
                [this, folder, defaults, found] {
                    const auto adding = std::make_shared<Adding>(Imports(defaults), folder, found);
                    adding_ = adding;
                    add_next(adding);
                });
        };
    });
}

void App::add_next(std::shared_ptr<Adding> adding) {
    const auto& files = adding->found.pdfs;
    if (adding->stopped || adding->next == files.size()) {
        open(added_page(*adding));
        return changed();
    }
    const fs::path file = files[adding->next++];
    const std::string number = std::to_string(adding->next) + " of " + std::to_string(files.size());
    work_slowly("Adding PDF " + number, [this, adding, file, number](Client& client) -> Done {
        try {
            adding->imports.add(client, file);
        } catch (const Error& e) {
            if (e.code == "unreachable")
                throw Error(e.code, std::string(e.what()) + ". Adding stopped at PDF " + number +
                                        ". Add the folder again to go on; what is there is skipped");
            adding->imports.add_failed(file, e.what());
        } catch (const std::exception& e) {
            adding->imports.add_failed(file, e.what());
        }
        return [this, adding] { add_next(adding); };
    });
}

void App::stop_adding() {
    if (const auto adding = adding_.lock()) adding->stopped = true;
}

std::shared_ptr<List> App::added_page(const Adding& adding) {
    const Imports& imports = adding.imports;
    const size_t left = adding.found.pdfs.size() - adding.next;
    Page::Lines lines;
    auto add = [&](size_t count, const std::string& name, const std::string& help, Done run = nullptr) {
        if (count > 0)
            lines.push_back({.name = name, .help = std::to_string(count) + help, .run = std::move(run)});
    };
    auto name = [&](const fs::path& file) { return file.lexically_relative(adding.folder).string(); };
    add(imports.unclear(), "To identify", "; Enter shows them, and i says what one is", [this] {
        collections_->select("place unsure");
        opened_.clear();
        focus_items();
    });
    add(imports.created(), "New items", "");
    add(imports.attached.size(), "Added to items you had", "; they are listed below");
    add(imports.count("exists"), "Already there", "");
    add(imports.count("retry"), "Identified later", ", in the background, because a service did not answer");
    add(imports.failed.size(), "Failed", "; they are listed below");
    add(left, "Not added yet", "; add the folder again to go on");
    add(adding.found.others, "Other files", ", left out");
    for (auto& [file, reason] : imports.failed)
        lines.push_back({.name = "Failed", .help = name(file) + ": " + reason});
    for (auto& [file, item] : imports.attached)
        lines.push_back({.name = "Added to an item", .help = name(file) + " → " + one_line(item)});
    return std::make_shared<Page>(*this, "Added from " + adding.folder.string(),
                                  [lines](Client&) { return lines; });
}

}  // namespace bt
