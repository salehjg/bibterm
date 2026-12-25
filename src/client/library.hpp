#pragma once
// The library as a whole: which data folder is used, and how it is described.

#include "client/backup.hpp"
namespace bt {

// The engine uses another data folder from now on. If its place is part of the connection, only that changes.
// Returns the connection that leads there.
json use_folder(Client& engine, json connection, const std::string& path);
// Copies and checks everything, and then uses the new folder. The old one stays. `result` is that of
// data.move.
json move_folder(Client& engine, json connection, const std::string& path, json& result,
                 const std::function<void(const std::string&)>& on_progress);

// Where this library is backed up, on this machine. Empty if that was never said.
std::string backup_folder(Client& engine);
void remember_backup_folder(Client& engine, const std::string& folder);

// Puts a snapshot (the newest if empty) into a new folder on the machine of the engine, and checks it. The
// library in use is not touched. Returns {"path", "name", "items", "missing", "problems"}.
json restore_into(Client& engine, const json& connection, const std::string& backup,
                  const std::string& snapshot, const std::string& path, const Backup::Progress& progress);

// Deleting everything, which cannot be undone. This is what somebody has to see before: lines of a name and a
// text, and the words that have to be typed. `backup` is the folder with the backups, if it is known.
struct Wipe {
    std::vector<std::pair<std::string, std::string>> lines;
    std::string words, backup;
};
Wipe before_wiping(Client& engine);
// The engine refuses if `typed` is not right. Also removes the copies on this machine. The connection cannot
// be used any more after this.
void wipe(Client& engine, const std::string& typed);

// Checks everything, and repairs it if asked to; with a backup, damaged and missing files come from there.
json check_data(Client& engine, bool repair, const std::string& backup = "");
size_t left_over(const json& checked);        // problems that are not repaired
std::string amount(uint64_t bytes);           // "1.4 GB"
std::string where(const json& connection);    // "darling.example.org", or "this machine"
std::string last_backup(const json& status);  // "today", "12 days ago, and 5 changes since", "none yet"
std::vector<std::string> ssh_hosts();         // the names in ~/.ssh/config

}  // namespace bt
