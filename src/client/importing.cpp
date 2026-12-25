#include "client/importing.hpp"

#include <algorithm>

#include "client/editing.hpp"

namespace bt {

FoundFiles pdfs_in(const fs::path& folder) {
    FoundFiles out;
    std::error_code error;
    fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, error), end;
    if (error) throw Error("not_found", "cannot read the folder " + folder.string());
    for (; it != end; it.increment(error)) {
        if (error) throw Error("failed", "cannot read all of " + folder.string() + ": " + error.message());
        std::error_code gone;
        const bool hidden = it->path().filename().string().starts_with('.');
        if (it->is_directory(gone)) {
            if (hidden) it.disable_recursion_pending();
        } else if (!hidden && it->is_regular_file(gone)) {
            if (lower(it->path().extension().string()) == ".pdf")
                out.pdfs.push_back(it->path());
            else
                ++out.others;
        }
    }
    std::ranges::sort(out.pdfs);
    return out;
}

json Imports::add(Client& engine, const fs::path& file) {
    // If the services do not answer several times in a row, waiting for them each time would take hours. The
    // engine then identifies the rest in the background.
    const json result = engine.call("item.import", {{"source", {{"file", upload_file(engine, file, "main")}}},
                                                    {"defaults", defaults_},
                                                    {"again", again_},
                                                    {"later", unanswered_ >= 3}});
    const std::string status = result["status"];
    ++counts_[status];
    if (status == "retry") ++unanswered_;
    if (status == "found" || status == "unsure") unanswered_ = 0;
    if (status == "attached") attached.emplace_back(file, result["item"]);
    return result;
}

size_t Imports::count(const std::string& status) const {
    const auto found = counts_.find(status);
    return found == counts_.end() ? 0 : found->second;
}

std::string Imports::summary() const {
    size_t all = failed.size();
    for (auto& [status, count] : counts_) all += count;
    std::string out = std::to_string(all) + (all == 1 ? " file" : " files"), separator = ": ";
    for (auto& [count, meaning] : {std::pair{created(), "new"},
                                   {attached.size(), "added to items you had"},
                                   {count("exists"), "already there"},
                                   {unclear(), "to identify"},
                                   {count("retry"), "identified later, in the background"},
                                   {failed.size(), "failed"}}) {
        if (count == 0) continue;
        out += separator + std::to_string(count) + " " + meaning;
        separator = ", ";
    }
    return out;
}

}  // namespace bt
