// Copying from the marked items: their titles, DOIs, or the paths of their PDFs.

#include <algorithm>

#include "client/display.hpp"
#include "client/editing.hpp"
#include "core/versions.hpp"
#include "tui/places.hpp"

namespace bt {

constexpr uint64_t kMuch = 100'000'000;  // bytes that are not fetched without asking

void App::copy(const std::vector<std::string>& all, const std::string& thing, const std::string& between,
               const std::string& remark, bool problem) {
    std::string everything;
    for (auto& one : all) everything += (&one == &all[0] ? "" : between) + one;
    outside_.copy(everything);
    std::string message =
        "Copied " + (all.size() == 1 && all[0].size() <= 60 ? all[0] : count_of(all.size(), thing)) + remark;
    try {
        message += ", also to " + new_text_file(everything + "\n").string();
    } catch (const Error& e) {
        message += ", but only to the clipboard: " + std::string(e.what());
        problem = true;
    }
    say(message, problem);
}

// "" or " (3 have none)"
static std::string lacking(size_t n) {
    return n ? " (" + std::to_string(n) + (n == 1 ? " has none)" : " have none)") : "";
}

std::vector<Choice> App::copies() {
    const std::shared_ptr<List> from = list().shared_from_this();
    const std::string why_not = from->why_not(Action::copy),
                      help = "Of the marked lines; to the clipboard and into a file in /tmp";
    auto field = [this, from](const std::string& name, const std::string& thing) {
        return [this, from, name, thing] {
            std::vector<std::string> all;
            size_t without = 0;
            for (auto& row : from->chosen()) {
                const json& record = row.data.contains("record") ? row.data["record"] : row.data;
                std::string value = plain(record["fields"].value(name, json()));
                std::ranges::replace(value, '\n', ' ');
                value.empty() ? void(++without) : all.push_back(value);
            }
            if (all.empty()) return say("There is no " + thing + " to copy", true);
            copy(all, thing, "\n", lacking(without));
        };
    };
    const bool here = from == items_;
    return {{"Copy titles", help, "", "clipboard names list", why_not, field("title", "title")},
            {"Copy DOIs", help, "", "doi clipboard identifiers list", why_not, field("doi", "DOI")},
            {"Copy paths of PDFs", "Of the marked items, on this computer; also into a file in /tmp", "",
             "clipboard files list", !why_not.empty() || here ? why_not : "only for items in your library",
             [this] { copy_paths(items_->chosen()); }}};
}

void App::copy_paths(const std::vector<Row>& items) {
    struct Pdf {
        json item, file;
    };
    const auto pdfs = std::make_shared<std::vector<Pdf>>();
    size_t without = 0;
    for (auto& row : items) {
        const size_t before = pdfs->size();
        for (auto& file : row.data["files"])
            if (lower(plain(file["name"])).ends_with(".pdf")) pdfs->push_back({row.data, file});
        without += pdfs->size() == before;
    }
    if (pdfs->empty()) return say("There is no PDF here to copy the path of", true);

    const auto fetch = [this, pdfs, without] {
        work_slowly("Fetching PDFs", [this, pdfs, without](Client& client) -> Done {
            Workspace workspace;
            std::vector<std::string> paths;
            std::string problem;
            for (size_t i = 0; i < pdfs->size(); ++i) try {
                    const auto& [item, file] = (*pdfs)[i];
                    if (!workspace.has(client, item, file))
                        tell_progress(std::to_string(i + 1) + " of " + std::to_string(pdfs->size()));
                    paths.push_back(workspace.path(workspace.open(client, item, file)));
                } catch (const Error& e) {
                    if (e.code == "unreachable") throw;
                    problem = "; not " + plain((*pdfs)[i].file["name"]) + ": " + e.what();
                }
            return [this, paths, problem, without] {
                if (paths.empty()) return say("Nothing was copied" + problem, true);
                copy(paths, "PDF path", "\n", lacking(without) + problem, !problem.empty());
            };
        });
    };
    work("", [this, pdfs, fetch](Client& client) -> Done {
        const Workspace workspace;
        size_t missing = 0;
        uint64_t bytes = 0;
        for (auto& [item, file] : *pdfs) {
            if (workspace.has(client, item, file)) continue;
            ++missing;
            bytes += current_versions(file).back()["size"].get<uint64_t>();
        }
        return [this, fetch, missing, bytes] {
            if (bytes <= kMuch) return fetch();
            ask("Fetch " + count_of(missing, "PDF") + " (" + std::to_string(bytes / 1'000'000) +
                    " MB) to this computer first?",
                fetch);
        };
    });
}

}  // namespace bt
