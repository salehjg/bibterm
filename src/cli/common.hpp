#pragma once
// What the commands share: the connection, reading arguments and printing.

#include <CLI11.hpp>
#include <iostream>

#include "client/client.hpp"

namespace bt {

using Strings = std::vector<std::string>;

inline std::string data_option;  // --data
inline bool as_json = false;     // --json

Client& engine();   // connects on first use, so that --help needs no engine
void disconnect();  // the next use connects again

// Printing
std::string plain(const json& value);
std::string bold(const std::string& s);
bool readable(const json& value);  // prints JSON if --json was given, else true: the caller prints
void print_item(const json& item);
void print_item_line(const json& item);
std::string size_text(const json& version);
bool confirmed(const std::string& question);  // false if nobody is there to answer

// Arguments
std::pair<std::string, json> assignment(const std::string& s);  // "name=value"
std::string joined(const Strings& words);
json item_record(const std::string& ref);
json uploaded(const std::string& file, const char* role);
std::string library_id(const std::string& ref);
std::string collection_id(const std::string& library, const std::string& path, bool create = false);

bool is_item_property(const std::string& name);  // rather than a field

// Edits
void edit(const std::string& kind, const std::string& ref, const Strings& assignments);
void edit_list(const std::string& ref, const std::string& path, const json& add, const json& remove);

// Each file of this folder adds its commands.
void add_item_commands(CLI::App& app);
void add_record_commands(CLI::App& app);  // libraries, types, collections, saved searches, settings
void add_file_commands(CLI::App& app);
void add_maintenance_commands(CLI::App& app);
void add_ai_commands(CLI::App& app);
void remind_of_changes();  // on standard error, if edited files wait for bibterm sync

}  // namespace bt
