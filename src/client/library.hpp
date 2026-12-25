#pragma once
// The library as a whole: which data folder is used, and how it is described.

#include "client/client.hpp"

namespace bt {

// The engine uses another data folder from now on. If its place is part of the connection, only that changes.
// Returns the connection that leads there.
json use_folder(Client& engine, json connection, const std::string& path);

std::string amount(uint64_t bytes);           // "1.4 GB"
std::string where(const json& connection);    // "darling.example.org", or "this machine"
std::string last_backup(const json& status);  // "today", "12 days ago, and 5 changes since", "none yet"
std::vector<std::string> ssh_hosts();         // the names in ~/.ssh/config

}  // namespace bt
