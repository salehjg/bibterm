// Identifies many real PDFs and compares the result with what they are. Not part of ctest: it needs the
// internet and a folder with truth.json, a list of {"file", "doi", "title"}, and the files in pdf/. Answers
// of the services are kept in cache/, so a second run is quick and shows only what the code changes.
// Arguments: FOLDER [PART PARTS], to run several at the same time.

#include <cstdio>
#include <iostream>

#include "core/documents.hpp"
#include "core/fold.hpp"
#include "engine/lookup.hpp"

using namespace bt;

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    const fs::path folder = argv[1];
    fs::create_directories(folder / "cache");
    FileStore files(folder / "store");
    Documents documents(files, folder / "store-cache");
    Lookup lookup([&](const std::string& url, const Headers& headers) {
        const fs::path saved = folder / "cache" / sha256(url).substr(0, 32);
        if (fs::exists(saved)) {
            const json r = json::parse(read_file(saved));
            return Response{r["status"], r["body"]};
        }
        const Response r = http_get(url, headers);
        if (r.status == 200 || r.status == 404)
            write_file(saved, text(json{{"status", r.status}, {"body", r.body}}));
        return r;
    });
    std::map<std::string, std::vector<std::string>> results;
    const json truth = json::parse(read_file(folder / "truth.json"));
    const size_t part = argc > 3 ? std::stoul(argv[2]) : 0, parts = argc > 3 ? std::stoul(argv[3]) : 1;
    for (size_t i = part; i < truth.size(); i += parts) {
        const json& work = truth[i];
        const std::string name = work["file"], doi = work["doi"];
        FileStore::Writer writer(files);
        writer.write(read_file(folder / "pdf" / name));
        const std::string hash = writer.finish();
        std::string outcome, details;
        try {
            json document = documents.read(hash, name, 1, 3);
            if (document[0]["pages"] >= 50)
                for (auto& page : documents.read(hash, name, 4, 12))
                    if (page.contains("page")) document.push_back(page);
            const Clues clues = collect_clues(document);
            const Identified found = lookup.identify(clues);
            auto show = [&](const Found& f) {
                char numbers[80];
                std::snprintf(numbers, sizeof numbers, " title %.2f size %.2f authors %.2f ", f.title, f.size,
                              f.authors);
                return "\n      " + f.id + numbers + f.record["fields"].value("title", "").substr(0, 70);
            };
            if (found.match) {
                const bool same = found.match->id == doi ||
                                  found.match->record["fields"].value("isbn", "-") == work.value("isbn", "");
                const std::string ours = fold(found.match->record["fields"]["title"]),
                                  theirs = fold(work["title"]);
                outcome = same ? "right"
                          : ours.starts_with(theirs) || similarity(ours, theirs) > 0.9
                              ? "right paper, another DOI"
                              : "WRONG";
                if (outcome == "WRONG") details = show(*found.match);
            } else {
                outcome = found.complete ? "asks" : "a service did not answer";
                for (auto& s : found.suggestions) details += (s.id == doi ? " *" : "") + show(s);
                details +=
                    "\n      looked for: " + (clues.titles.empty() ? "" : clues.titles[0].substr(0, 100));
            }
        } catch (const Error& e) {
            outcome = "unreadable";
            details = e.what();
        }
        results[outcome].push_back(name + "  " + work["title"].get<std::string>().substr(0, 80) + details);
    }
    for (auto& [outcome, list] : results) {
        std::cout << outcome << ": " << list.size() << "\n";
        if (!outcome.starts_with("right"))
            for (auto& entry : list) std::cout << "  " << entry << "\n";
    }
}
