#pragma once
// Reading, annotating and editing on this machine: the steps are the same for every frontend.

#include "client/workspace.hpp"

namespace bt {

// Connects if necessary, or throws "unreachable". Then the copies on this machine have to do.
using Connect = std::function<Client&()>;

struct Opened {
    json copy;           // see Workspace
    std::string remark;  // something the user should know, or empty
};
Opened open_copy(const Connect& engine, Workspace& workspace, const std::string& item,
                 const std::string& file);
// The note with this name, or the usual one of the item. It is a new one if there is none.
Opened open_note(const Connect& engine, Workspace& workspace, const std::string& item,
                 const std::string& name);

// These say in words what happened.
std::string upload_copy(Client& engine, Workspace& workspace, json copy);
struct Closed {
    std::string message;
    bool waiting = false;  // changed, but there is no connection
};
Closed close_copy(const Connect& engine, Workspace& workspace, const json& copy);  // after editing
struct Synced {
    std::vector<std::string> messages;
    bool complete = true;
};
Synced upload_all(Client& engine, Workspace& workspace, bool clean);

// What file.add and item.import want to know about a file on this machine.
json upload_file(Client& engine, const fs::path& file, const std::string& role);

json need_file(const json& item, const std::string& name);  // like find_file, or throws not_found
std::string label(const json& copy);                        // "smith2020: notes.md"
bool has_conflict_marks(const std::string& text);

// Edits of a record, as `changes` for record.edit. Of "name=value", people are separated by " and ", and
// other lists by commas. No value removes the field.
std::pair<std::string, json> assignment(const std::string& s);
json changes_to(const std::string& kind, const json& record, const std::vector<std::string>& assignments);
bool is_item_property(const std::string& name);  // rather than a field
// The same for a whole item in an editor: "name: value" in each line.
std::string item_text(const json& item);
json changes_in_text(const json& item, const std::string& text);

// Runs a command line, which may contain options, with an argument after it, and waits for it.
void run(const std::string& command, const std::string& argument);
void start(const std::string& command, const std::string& argument);  // does not wait, and hides its output

// A new file in /tmp with this text. A random number makes its name unique.
fs::path new_text_file(const std::string& text);

// The editor of the user: $VISUAL, $EDITOR, or what was chosen on this machine. Empty if none of these is
// set.
std::string chosen_editor();
void choose_editor(const std::string& command);
std::vector<std::string> installed_editors();  // the commands of those that are known here
std::string editor();                          // the chosen one, or else the first that is installed
}  // namespace bt
