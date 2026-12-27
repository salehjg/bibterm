#include "client/editing.hpp"

#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <random>
#include <sstream>

#include "client/display.hpp"
#include "core/versions.hpp"

namespace bt {

// ---------- Files ----------

std::string label(const json& copy) { return plain(copy["citekey"]) + ": " + plain(copy["name"]); }

bool has_conflict_marks(const std::string& text) {
    return text.starts_with("<<<<<<< ") || text.find("\n<<<<<<< ") != text.npos;
}

json need_file(const json& item, const std::string& name) {
    const json file = find_file(item, name);
    if (file.is_null())
        throw Error("not_found",
                    plain(item["citekey"]) + (name.empty() ? " has no files" : " has no file " + name));
    return file;
}

json upload_file(Client& engine, const fs::path& file, const std::string& role) {
    return {{"hash", engine.upload(file)}, {"name", file.filename().string()}, {"role", role}};
}

Opened open_copy(const Connect& engine, Workspace& workspace, const std::string& item,
                 const std::string& file) {
    try {
        Client& client = engine();
        const json record = client.call("record.get", {{"kind", "item"}, {"id", item}}),
                   wanted = need_file(record, file);
        return {workspace.open(client, record, wanted),
                current_versions(wanted).size() > 1
                    ? "This file has a conflict; this is the newest version. See: bibterm versions " + item
                    : ""};
    } catch (const Error& e) {
        const json copy = workspace.find(item, file);
        if (e.code != "unreachable" || copy.is_null()) throw;
        return {copy, e.what() + std::string("; this is the copy on this machine: ") + label(copy)};
    }
}

Opened open_note(const Connect& engine, Workspace& workspace, const std::string& item,
                 const std::string& name) {
    auto is_note = [&](const json& file) {
        return !file.is_null() && (file["role"] == "note" || !name.empty());
    };
    auto create = [&](const std::string& data, const json& record) {
        return workspace.create(data, record, name.empty() ? "notes.md" : name, "note", name.empty());
    };
    json copy = workspace.find(item, name, "note");
    if (is_note(copy) && copy["base"].empty()) return {copy, ""};  // new, and could not be uploaded yet
    try {
        Client& client = engine();
        const json record = client.call("record.get", {{"kind", "item"}, {"id", item}}),
                   file = find_file(record, name, "note");
        return {is_note(file) ? workspace.open(client, record, file) : create(client.about()["data"], record),
                ""};
    } catch (const Error& e) {
        if (e.code != "unreachable") throw;
        // Without a name it must be certain which note is meant. A new one only needs a known item.
        const bool found = is_note(copy);
        if (copy.is_null() && !name.empty()) copy = workspace.find(item, "", "");
        if (copy.is_null()) throw;
        if (!found) copy = create(copy["data"], {{"id", copy["item"]}, {"citekey", copy["citekey"]}});
        return {copy, e.what() + std::string("; working on the copy on this machine: ") + label(copy)};
    }
}

std::string upload_copy(Client& engine, Workspace& workspace, json copy) {
    if (copy["base"].size() > 1 && has_conflict_marks(read_file(workspace.path(copy))))
        throw Error("invalid",
                    label(copy) + " still has <<<<<<< marks; run: bibterm resolve " + plain(copy["citekey"]));
    const bool conflict = workspace.upload(engine, copy);
    return "Uploaded " + label(copy) +
           (conflict ? "\n  It was also changed somewhere else, and both versions are kept. See: bibterm "
                       "versions " +
                           plain(copy["citekey"])
                     : "");
}

Closed close_copy(const Connect& engine, Workspace& workspace, const json& copy) {
    if (!workspace.changed(copy)) {
        if (copy["base"].empty()) workspace.remove(copy);  // a new note that stayed empty
        return {"Nothing was changed"};
    }
    try {
        return {upload_copy(engine(), workspace, copy)};
    } catch (const Error& e) {
        if (e.code != "unreachable") throw;
        return {e.what() + std::string("\nYour changes are kept on this machine. Upload them later with: "
                                       "bibterm sync"),
                true};
    }
}

Synced upload_all(Client& engine, Workspace& workspace, bool clean) {
    Synced result;
    for (auto& copy : workspace.copies()) {
        if (!workspace.changed(copy)) {
            if (clean) workspace.remove(copy);
        } else if (copy["data"] != engine.about()["data"]) {
            result.messages.push_back("Waiting for its own library: " + label(copy));
        } else {
            try {
                result.messages.push_back(upload_copy(engine, workspace, copy));
            } catch (const Error& e) {
                if (e.code == "unreachable") throw;
                result.messages.push_back(e.what() + std::string("\n  Your copy stays at ") +
                                          workspace.path(copy).string());
                result.complete = false;
            }
        }
    }
    return result;
}

// ---------- Fields ----------

static bool is_people(const std::string& name) { return name == "author" || name == "editor"; }

static std::vector<std::string> split(const std::string& s, const std::string& separator) {
    std::vector<std::string> out;
    for (size_t start = 0; start <= s.size();) {
        const size_t end = std::min(s.find(separator, start), s.size());
        if (end > start) out.push_back(s.substr(start, end - start));
        start = end + separator.size();
    }
    return out;
}

std::pair<std::string, json> assignment(const std::string& s) {
    const size_t at = s.find('=');
    if (at == s.npos || at == 0) throw Error("invalid", "expected NAME=VALUE: " + s);
    const std::string name = s.substr(0, at), value = s.substr(at + 1);
    if (value.empty()) return {name, nullptr};
    if (is_people(name)) return {name, split(value, " and ")};
    if (name == "fields" || name == "aliases") return {name, split(value, ",")};
    return {name, value};
}

bool is_item_property(const std::string& name) {
    return name == "type" || name == "citekey" || name == "library";
}

static json change(const json& record, const json::json_pointer& path, const json& value) {
    return {
        {"path", path.to_string()}, {"old", record.contains(path) ? record[path] : json()}, {"new", value}};
}

json changes_to(const std::string& kind, const json& record, const std::vector<std::string>& assignments) {
    json changes = json::array();
    for (auto& a : assignments) {
        const auto [name, value] = assignment(a);
        const json::json_pointer top;
        changes.push_back(change(
            record, kind == "item" && !is_item_property(name) ? top / "fields" / name : top / name, value));
    }
    return changes;
}

// One value as a line. More lines of a text are indented.
static std::string line_of(const std::string& name, const json& value) {
    std::string out;
    if (value.is_array())
        for (auto& part : value) out += (out.empty() ? "" : is_people(name) ? " and " : ", ") + plain(part);
    else
        out = plain(value);
    for (size_t at = 0; (at = out.find('\n', at)) != out.npos; at += 5) out.replace(at, 1, "\n    ");
    return out;
}

static std::vector<std::pair<std::string, json>> values_of(const json& item) {
    std::vector<std::pair<std::string, json>> out;
    for (auto name : {"type", "citekey", "tags"}) out.emplace_back(name, item[name]);
    const json& fields = item["fields"];
    for (auto name : {"title", "author", "date"}) out.emplace_back(name, fields.value(name, json("")));
    for (auto& [name, value] : fields.items())
        if (name != "title" && name != "author" && name != "date") out.emplace_back(name, value);
    return out;
}

std::string item_text(const json& item) {
    std::string out =
        "# Change, add or remove fields, then save and close. An indented line continues the one above.\n";
    for (auto& [name, value] : values_of(item)) out += name + ": " + line_of(name, value) + "\n";
    return out;
}

json changes_in_text(const json& item, const std::string& text) {
    std::vector<std::pair<std::string, std::string>> lines;
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
        if (line.starts_with("#") || line.empty()) continue;
        const size_t colon = line.find(':');
        if (line[0] == ' ' || line[0] == '\t') {
            if (lines.empty()) throw Error("invalid", "the first line cannot be indented");
            lines.back().second += "\n" + line.substr(std::min(line.find_first_not_of(" \t"), line.size()));
        } else if (colon == line.npos) {
            throw Error("invalid", "expected \"name: value\": " + line);
        } else {
            lines.emplace_back(line.substr(0, colon), line.substr(std::min(colon + 2, line.size())));
        }
    }
    json changes = json::array();
    std::vector<std::string> kept;
    const json::json_pointer top;
    for (auto& [name, value] : lines) {
        kept.push_back(name);
        const bool field = name != "tags" && !is_item_property(name);
        const auto path = field ? top / "fields" / name : top / name;
        const json old = item.contains(path) ? item[path] : json();
        std::string before = line_of(name, old);
        for (size_t at = 0; (at = before.find("\n    ", at)) != before.npos; ++at) before.erase(at + 1, 4);
        if (value == before) continue;
        json now = assignment(name + "=" + value).second;
        if (name == "tags" || (old.is_array() && now.is_string())) now = split(value, ", ");
        changes.push_back(change(item, path, now));
    }
    for (auto& [name, value] : item["fields"].items())
        if (std::find(kept.begin(), kept.end(), name) == kept.end())
            changes.push_back(change(item, top / "fields" / name, nullptr));
    return changes;
}

// ---------- Other programs ----------

fs::path new_text_file(const std::string& text) {
    std::mt19937_64 random(
        static_cast<uint64_t>(std::chrono::system_clock::now().time_since_epoch().count()));
    for (;;) {
        const fs::path path = "/tmp/bibterm-" + std::to_string(random() % 10'000'000'000) + ".txt";
        const int fd = open(path.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600);
        if (fd < 0 && errno == EEXIST) continue;
        if (fd < 0) fail_errno("cannot create " + path.string());
        try {
            write_all(fd, text);
        } catch (...) {
            close(fd);
            throw;
        }
        close(fd);
        return path;
    }
}

std::string chosen_editor() {
    for (auto name : {"VISUAL", "EDITOR"})
        if (const char* value = std::getenv(name); value && *value) return value;
    return remembered("editor", "").get<std::string>();
}

void choose_editor(const std::string& command) { remember("editor", command); }

std::vector<std::string> installed_editors() {
    std::vector<std::string> out;
    const char* path = std::getenv("PATH");
    // Some return at once if they are not told to wait until the file is closed.
    for (const std::string command : {"nvim", "vim", "vi", "nano", "micro", "hx", "helix", "emacs -nw",
                                      "code --wait", "codium --wait", "kate --block", "gedit --wait"}) {
        std::istringstream folders(path ? path : "");
        for (std::string folder; std::getline(folders, folder, ':');)
            if (access((folder + "/" + command.substr(0, command.find(' '))).c_str(), X_OK) == 0) {
                out.push_back(command);
                break;
            }
    }
    return out;
}

std::string editor() {
    if (const std::string chosen = chosen_editor(); !chosen.empty()) return chosen;
    const auto installed = installed_editors();
    if (installed.empty())
        throw Error("not_found", "there is no editor that bibterm knows; name yours in the variable EDITOR");
    return installed[0];
}

[[noreturn]] static void become(const std::string& command, const std::string& argument) {
    std::signal(SIGPIPE, SIG_DFL);
    execl("/bin/sh", "sh", "-c", (command + " \"$1\"").c_str(), "bibterm", argument.c_str(), nullptr);
    _exit(127);
}

void run(const std::string& command, const std::string& argument) {
    std::fflush(stdout);
    const pid_t child = fork();
    if (child == 0) become(command, argument);
    int status = 0;
    waitpid(child, &status, 0);
    if (WIFEXITED(status) && WEXITSTATUS(status) == 127)
        throw Error("not_found", "there is no program " + command.substr(0, command.find(' ')));
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
        throw Error("failed", "this did not work: " + command);
}

void start(const std::string& command, const std::string& argument) {
    const pid_t child = fork();
    if (child == 0) {
        if (fork() != 0) _exit(0);  // so that nobody has to wait for the other one
        setsid();
        const int nothing = open("/dev/null", O_RDWR);
        for (int fd : {0, 1, 2}) dup2(nothing, fd);
        become(command, argument);
    }
    waitpid(child, nullptr, 0);
}

}  // namespace bt
