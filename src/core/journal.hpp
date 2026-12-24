#pragma once
// A second copy of the history as plain text, one JSON object per line. The database can be rebuilt from it.

#include "core/database.hpp"

namespace bt {

class Journal : public Follower {
  public:
    Journal(fs::path folder, Database& db);
    void catch_up() override;
    void rebuild() override;  // the old journal is kept under another name
    void clear();

    // Calls `visit` for each line in order: the change, or nullptr and the place of a damaged line.
    static void read(const fs::path& folder,
                     const std::function<void(const Change*, const std::string&)>& visit);
    static bool exists(const fs::path& folder);

    int64_t last_change();

  private:
    int64_t read_end();
    fs::path folder_;
    Database& db_;
};

}  // namespace bt
