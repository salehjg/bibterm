#include "core/documents.hpp"

#include <set>
#include <sstream>

#include "core/document_text.hpp"
#include "core/process.hpp"

namespace bt {

static std::string ending(const std::string& name) {
    const std::string extension = lower(fs::path(name).extension());
    return extension.empty() ? "" : extension.substr(1);
}

Documents::Documents(const FileStore& files, const fs::path& cache) : files_(files), cache_(cache) {}

bool Documents::readable(const std::string& name) {
    static const std::set<std::string> known{"pdf",  "epub", "mobi", "fb2",  "xps",   "oxps", "cbz",
                                             "docx", "xlsx", "pptx", "html", "xhtml", "htm",  "txt",
                                             "md",   "png",  "jpg",  "jpeg", "tif",   "tiff"};
    return known.contains(ending(name));
}

std::vector<std::string> Documents::command(const std::string& hash, const std::string& name) const {
    if (!files_.has(hash)) throw Error("not_found", "there is no such file");
    const std::string type = ending(name);
    return {own_folder() / "bibterm-pdf", files_.path(hash), type == "md" ? "txt" : type};
}

json Documents::read(const std::string& hash, const std::string& name, int first, int last,
                     const std::string& languages) {
    auto arguments = command(hash, name);
    for (const std::string& a : {std::string("read"), std::to_string(first), std::to_string(last)})
        arguments.push_back(a);
    if (!languages.empty()) {
        arguments.push_back(languages);
        arguments.push_back(cache_ / "languages");
    }
    const Finished done = run_program(arguments, languages.empty() ? 120 : 1200);
    json out = json::array();
    std::istringstream lines(done.output);
    for (std::string line; std::getline(lines, line);)
        if (json entry = json::parse(line, nullptr, false); !entry.is_discarded()) out.push_back(entry);
    if (done.status == 127) throw Error("failed", "bibterm-pdf is not installed beside bibterm-engine");
    if (out.empty())
        throw Error("invalid", name + " cannot be read" + (done.timed_out ? " in reasonable time" : ""));
    return out;
}

std::string Documents::image(const std::string& hash, const std::string& name, int page, double dpi) {
    auto arguments = command(hash, name);
    for (const std::string& a : {std::string("image"), std::to_string(page), std::to_string(dpi)})
        arguments.push_back(a);
    Finished done = run_program(arguments, 60);
    if (done.status != 0 || done.output.empty()) throw Error("invalid", "this page cannot be drawn");
    return std::move(done.output);
}

fs::path Documents::text_path(const std::string& hash) const {
    return cache_ / "text" / hash.substr(0, 2) / (hash + ".json");
}

json Documents::text(const std::string& hash) const {
    json found = json::parse(read_file(text_path(hash)), nullptr, false);
    return found.is_object() ? found : json{{"pages", json::array()}, {"references", json::array()}};
}

template <class F>
void Documents::forget_if(F&& condition) {
    if (!fs::exists(cache_ / "text")) return;
    std::vector<fs::path> found;
    for (auto& entry : fs::recursive_directory_iterator(cache_ / "text"))
        if (entry.is_regular_file() && condition(entry.path().stem().string())) found.push_back(entry.path());
    for (auto& file : found) fs::remove(file);
}

void Documents::forget_scanned() {
    forget_if([&](const std::string& hash) { return text(hash).value("problem", "") == "scanned"; });
}

void Documents::forget_removed() {
    forget_if([&](const std::string& hash) { return !fs::exists(files_.path(hash)); });
}

// In parts, so that a long scan has the time it needs, and a page that cannot be read does not cost the
// others.
json Documents::all_pages(const std::string& hash, const std::string& name, const std::string& languages) {
    constexpr int kGiveUp = 5;
    const size_t part = languages.empty() ? 500 : 10;
    json pages = json::array();
    int failed = 0;
    for (size_t total = 1; pages.size() < total && failed < kGiveUp;) {
        const int first = static_cast<int>(pages.size()) + 1;
        const json found = read(hash, name, first, first + static_cast<int>(part) - 1, languages);
        total = found[0].value("pages", size_t{0});
        for (size_t i = 1; i < found.size(); ++i) pages.push_back(found[i]);
        failed = found.size() > 1 ? 0 : failed + 1;
        if (failed && pages.size() < total) pages.push_back({{"blocks", json::array()}});
    }
    return pages;
}

void Documents::extract(const std::string& hash, const std::string& name, const std::string& languages) {
    json text;
    try {
        text = document_text(all_pages(hash, name, ""));
        if (!languages.empty() && text.value("problem", "") == "scanned")
            text = document_text(all_pages(hash, name, languages));
    } catch (const Error& e) {
        if (e.code != "invalid") throw;
        text = {{"pages", json::array()}, {"references", json::array()}, {"problem", e.what()}};
    }
    fs::create_directories(text_path(hash).parent_path());
    write_file(text_path(hash), ::bt::text(text));
    if (!files_.has(hash)) fs::remove(text_path(hash));  // everything was deleted in the meantime
}

}  // namespace bt
