#pragma once
// Adding many files at once, such as a whole folder, and what became of them.

#include "client/client.hpp"

namespace bt {

struct FoundFiles {
    std::vector<fs::path> pdfs;  // sorted
    size_t others = 0;           // files of other kinds
};
FoundFiles pdfs_in(const fs::path& folder);  // and in the folders below, except in hidden ones

class Imports {
  public:
    // `defaults` and `again` as for item.import.
    explicit Imports(json defaults, bool again = false) : defaults_(std::move(defaults)), again_(again) {}

    json add(Client& engine, const fs::path& file);  // returns the answer of item.import, or throws
    void add_failed(const fs::path& file, const std::string& reason) { failed.emplace_back(file, reason); }

    size_t created() const { return count("found") + count("added"); }
    size_t unclear() const {
        return count("unsure") + count("unknown");
    }  // the user has to say what these are
    size_t count(const std::string& status) const;
    std::string summary() const;  // "12 PDFs: 8 new, 3 added to items you had, 1 already there"

    std::vector<std::pair<fs::path, json>> attached;  // to these items, which were there before
    std::vector<std::pair<fs::path, std::string>> failed;

  private:
    json defaults_;
    bool again_;
    std::map<std::string, size_t> counts_;
    size_t unanswered_ = 0;  // in a row
};

}  // namespace bt
