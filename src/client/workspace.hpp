#pragma once
// Copies of files that are being edited on this machine. They wait here until the engine can be reached, and
// a changed copy is never replaced or removed, unless its whole library is.

#include "client/client.hpp"

namespace bt {

// The file meant by a name or ID. Without a name: the first one with this role, or else the first one.
json find_file(const json& item, const std::string& name, const std::string& role = "main");

class Workspace {
  public:
    Workspace();

    // A copy is {"data", "item", "citekey", "file", "name", "role", "base", "hash"}: which file it is, the
    // versions it was made from, and its content at that time. "usual" lists the roles for which find_file
    // returns this file if no name is given.
    std::vector<json> copies() const;
    fs::path path(const json& copy) const;
    bool changed(const json& copy) const;
    // The copy of the file that find_file would return, for use without a connection. Null if there is none,
    // or if it is not known which file is meant. With an empty role: any copy of this item.
    json find(const std::string& item, const std::string& name, const std::string& role = "main") const;

    // Whether open() finds the newest version here and need not fetch it.
    bool has(const Client& client, const json& item, const json& file) const;
    // A copy of the newest version. If there already is a changed copy, it is that one.
    json open(Client& client, const json& item, const json& file);
    // An empty file that will be added to the item once it has content.
    json create(const std::string& data, const json& item, const std::string& name, const std::string& role,
                bool usual);
    // Replaces an unchanged copy, for example by a merged text made from `base`.
    void replace(json& copy, const json& base, const std::string& content);

    // Uploads the copy as a new version. True if the file has a conflict now.
    bool upload(Client& client, json& copy);
    void remove(const json& copy);             // only if it is not changed
    void remove_all(const std::string& data);  // also changed ones

  private:
    json describe(const Client& client, const json& item, const json& file) const;
    fs::path info_path(const json& copy) const;
    void save(const json& copy) const;
    std::optional<json> existing(const json& copy) const;

    fs::path folder_;
};

}  // namespace bt
