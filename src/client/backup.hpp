#pragma once
// A backup is a folder on this machine, wherever the engine is:
//   snapshots/2026-12-24T160000Z/   bibterm.db and manifest.json: all records and their history at one moment
//   files/ab/<sha256>               contents, shared by all snapshots

#include "client/client.hpp"

namespace bt {

class Backup {
  public:
    using Progress = std::function<void(size_t done, size_t all)>;  // counts files

    explicit Backup(const fs::path& folder);

    // Complete snapshots, oldest first: their manifests, each with its "name".
    std::vector<json> snapshots() const;

    // Adds a snapshot and returns its manifest. What is damaged is listed in "problems" and never replaces a
    // good copy. If `keep` is not 0 and nothing is damaged, only the newest `keep` snapshots stay. `verify`
    // also reads the files that are already here and replaces damaged ones.
    json create(Client& client, size_t keep, bool verify, const Progress& progress);

    // Puts a snapshot (the newest if `name` is empty) into the new data folder of the engine. Returns the
    // number of "items" and which contents are "missing".
    json restore(Client& client, const std::string& name, const Progress& progress) const;

    // Gives the engine a content that it lost. False if this backup has no good copy either.
    bool repair(Client& client, const std::string& hash) const;

  private:
    fs::path content(const std::string& hash) const { return folder_ / "files" / hash.substr(0, 2) / hash; }
    void clean_interrupted();
    void keep_newest(size_t count, const std::string& data);

    fs::path folder_;
};

}  // namespace bt
