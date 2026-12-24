// Commands for the files of items: attaching, reading, editing on this machine, versions and conflicts.

#include <sys/wait.h>
#include <unistd.h>

#include <csignal>

#include "cli/common.hpp"
#include "client/workspace.hpp"
#include "core/versions.hpp"

namespace bt {
namespace {

std::string item, file_name, target, version_id, program, pick, merged;  // options
bool only_path = false, keep_both = false, clean = false;
Strings values;

json need_file(const json& record, const std::string& name) {
    const json file = find_file(record, name);
    if (file.is_null())
        throw Error("not_found",
                    plain(record["citekey"]) + (name.empty() ? " has no files" : " has no file " + name));
    return file;
}

// The version whose ID starts with `start`.
json need_version(const json& file, const std::string& start) {
    json found;
    for (auto& version : file["versions"])
        if (plain(version["id"]).starts_with(start)) {
            if (!found.is_null()) throw Error("invalid", "more than one version starts with " + start);
            found = version;
        }
    if (found.is_null()) throw Error("not_found", plain(file["name"]) + " has no version " + start);
    return found;
}

// Runs a command line, which may contain options, with the file as its last argument.
void run(const std::string& command, const fs::path& file) {
    std::cout.flush();
    const pid_t child = fork();
    if (child == 0) {
        std::signal(SIGPIPE, SIG_DFL);
        execl("/bin/sh", "sh", "-c", (command + " \"$1\"").c_str(), "bibterm", file.c_str(), nullptr);
        _exit(127);
    }
    int status = 0;
    waitpid(child, &status, 0);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
        throw Error("failed", "this did not work: " + command);
}

std::string editor() {
    for (auto name : {"VISUAL", "EDITOR"})
        if (const char* value = std::getenv(name); value && *value) return value;
    return "vi";
}

std::string label(const json& copy) { return plain(copy["citekey"]) + ": " + plain(copy["name"]); }

bool has_conflict_marks(const std::string& text) {
    return text.starts_with("<<<<<<< ") || text.find("\n<<<<<<< ") != text.npos;
}

void upload(Workspace& workspace, json copy) {
    if (copy["base"].size() > 1 && has_conflict_marks(read_file(workspace.path(copy))))
        throw Error("invalid",
                    label(copy) + " still has <<<<<<< marks; run: bibterm resolve " + plain(copy["citekey"]));
    const bool conflict = workspace.upload(engine(), copy);
    std::cout << "Uploaded " << label(copy) << "\n";
    if (conflict)
        std::cout
            << "  It was also changed somewhere else, and both versions are kept. See: bibterm versions "
            << plain(copy["citekey"]) << "\n";
}

// After editing. Without a connection the copy just stays here.
void upload_or_keep(Workspace& workspace, const json& copy) {
    try {
        upload(workspace, copy);
    } catch (const Error& e) {
        if (e.code != "unreachable") throw;
        std::cerr << e.what()
                  << "\nYour changes are kept on this machine. Upload them later with: bibterm sync\n";
    }
}

// ---------- Commands ----------

void get_file() {
    const json file = need_file(item_record(item), file_name);
    const json version = version_id.empty() ? current_versions(file).back() : need_version(file, version_id);
    const std::string name = fs::path(plain(file["name"])).filename();
    if (target.empty()) target = name;
    if (fs::is_directory(target)) target = fs::path(target) / name;
    if (fs::exists(target)) throw Error("conflict", target + " already exists");
    engine().download(version["hash"], target);
    std::cout << target << "\n";
}

void open_file() {
    Workspace workspace;
    json copy;
    try {
        const json record = item_record(item), file = need_file(record, file_name);
        copy = workspace.open(engine(), record, file);
        if (current_versions(file).size() > 1)
            std::cerr << "This file has a conflict; this is the newest version. See: bibterm versions "
                      << item << "\n";
    } catch (const Error& e) {
        copy = workspace.find(item, file_name);
        if (e.code != "unreachable" || copy.is_null()) throw;
        std::cerr << e.what() << "; this is the copy on this machine: " << label(copy) << "\n";
    }
    disconnect();  // reading may take hours
    if (only_path) {
        std::cout << workspace.path(copy).string() << "\n";
        return;
    }
    run(program.empty() ? "xdg-open" : program, workspace.path(copy));
    std::cerr << "If you change it, upload the changes with: bibterm sync\n";
}

void edit_note() {
    Workspace workspace;
    auto is_note = [](const json& file) {
        return !file.is_null() && (file["role"] == "note" || !file_name.empty());
    };
    auto create = [&](const std::string& data, const json& record) {
        return workspace.create(data, record, file_name.empty() ? "notes.md" : file_name, "note",
                                file_name.empty());
    };
    json copy = workspace.find(item, file_name, "note");
    if (!is_note(copy) || !copy["base"].empty()) {  // else it is a new note that could not be uploaded yet
        try {
            const json record = item_record(item), file = find_file(record, file_name, "note");
            copy = is_note(file) ? workspace.open(engine(), record, file)
                                 : create(engine().about()["data"], record);
        } catch (const Error& e) {
            if (e.code != "unreachable") throw;
            // Without a name it must be certain which note is meant. A new one only needs a known item.
            const bool found = is_note(copy);
            if (copy.is_null() && !file_name.empty()) copy = workspace.find(item, "", "");
            if (copy.is_null()) throw;
            if (!found) copy = create(copy["data"], {{"id", copy["item"]}, {"citekey", copy["citekey"]}});
            std::cerr << e.what() << "; working on the copy on this machine: " << label(copy) << "\n";
        }
    }
    disconnect();
    run(editor(), workspace.path(copy));
    if (workspace.changed(copy)) return upload_or_keep(workspace, copy);
    std::cout << "Nothing was changed\n";
    if (copy["base"].empty()) workspace.remove(copy);
}

int sync() {
    Workspace workspace;
    int failed = 0;
    for (auto& copy : workspace.copies()) {
        const bool ours = copy["data"] == engine().about()["data"];
        if (workspace.changed(copy)) {
            if (!ours) {
                std::cout << "Waiting for its own library: " << label(copy) << "\n";
                continue;
            }
            try {
                upload(workspace, copy);
            } catch (const Error& e) {
                if (e.code == "unreachable") throw;
                std::cerr << e.what() << "\n  Your copy stays at " << workspace.path(copy).string() << "\n";
                failed = 1;
            }
        } else if (clean) {
            workspace.remove(copy);
        }
    }
    return failed;
}

void status() {
    Workspace workspace;
    try {
        engine();
        const json connection = saved_connection();
        std::cout << "Connected to "
                  << plain(connection.value("ssh", connection.value("socket", "this machine"))) << "\n";
        const json work = engine().call("work.status");
        if (work["text"] != 0)
            std::cout << "Documents still to be read, for searching their text: " << work["text"] << "\n";
        if (work["passages"] != 0)
            std::cout << "Documents still to be prepared for questions: " << work["passages"] << "\n";
        if (work["lookup"] != 0) std::cout << "Items to look up again: " << work["lookup"] << "\n";
        const json unsure = engine().call("item.search", {{"query", "is:unsure"}, {"limit", 0}});
        if (unsure["total"] != 0)
            std::cout << "Items to identify, see bibterm ls is:unsure: " << unsure["total"] << "\n";
        const json backup = engine().call("backup.status");
        const int64_t changes = backup["changes"], days = backup.value("days", int64_t{0});
        if (backup.contains("time") && (changes == 0 || days < 7))
            std::cout << "Last backup: " << plain(backup["time"]).substr(0, 10) << "\n";
        else if (backup.contains("time"))
            std::cout << bold("The last backup is " + std::to_string(days) + " days old")
                      << ", and there were " << changes << " changes since\n";
        else if (engine().call("item.search", {{"limit", 0}})["total"] != 0)
            std::cout << bold("There is no backup yet") << "; see: bibterm backup --help\n";
        const json conflicts = engine().call("item.search", {{"query", "is:conflict"}, {"limit", -1}});
        for (auto& i : conflicts["items"])
            for (auto& file : i["files"])
                if (current_versions(file).size() > 1)
                    std::cout << "Conflict: " << plain(i["citekey"]) << ": " << plain(file["name"]) << "\n";
    } catch (const Error& e) {
        if (e.code != "unreachable") throw;
        std::cout << "Not connected: " << e.what() << "\n";
    }
    for (auto& copy : workspace.copies())
        if (workspace.changed(copy))
            std::cout << "Waiting for bibterm sync: " << label(copy) << "\n  "
                      << workspace.path(copy).string() << "\n";
}

void list_versions() {
    const json record = item_record(item);
    json files = json::array();
    if (file_name.empty())
        files = record["files"];
    else
        files.push_back(need_file(record, file_name));
    if (!readable(files)) return;
    for (auto& file : files) {
        const auto current = current_versions(file);
        std::cout << bold(plain(file["name"])) << "\n";
        for (auto& v : file["versions"]) {
            const bool newest = std::find(current.begin(), current.end(), v) != current.end();
            std::cout << "  " << plain(v["id"]).substr(0, 8) << "  " << plain(v["time"]) << "  "
                      << plain(v["device"]) << "  " << size_text(v)
                      << (!newest              ? ""
                          : current.size() > 1 ? "  CONFLICT"
                                               : "  current")
                      << "\n";
        }
        if (current.size() > 1)
            std::cout << "  To settle it: bibterm resolve " << plain(record["citekey"]) << " \""
                      << plain(file["name"])
                      << "\", with --pick ID, --keep-both or --merge FILE. Without these it merges text.\n";
    }
}

void merge_text(const json& record, const json& file) {
    Workspace workspace;
    const json place{{"item", record["id"]}, {"file", file["id"]}};
    json copy = workspace.open(engine(), record, file);
    if (!workspace.changed(copy) || copy["base"].size() < 2) {  // else continue an earlier attempt
        const json merge = engine().call("file.merge", place);
        workspace.replace(copy, merge["parents"], merge["text"]);
        if (merge["conflicts"] == 0) {
            std::cout << "Both changes fit together.\n";
            return upload(workspace, copy);
        }
        std::cout << "Both changed the same lines in " << merge["conflicts"]
                  << " places, marked with <<<<<<<.\n";
    }
    disconnect();
    run(editor(), workspace.path(copy));
    if (has_conflict_marks(read_file(workspace.path(copy))))
        throw Error("invalid", "there still are <<<<<<< marks; run this again to continue");
    upload_or_keep(workspace, copy);
}

void resolve() {
    const json record = item_record(item);
    json file;
    for (auto& f : record["files"])
        if (file.is_null() && current_versions(f).size() > 1 &&
            (file_name.empty() || f["name"] == file_name || f["id"] == file_name))
            file = f;
    if (file.is_null()) throw Error("not_found", "there is no conflict here");
    json request{{"item", record["id"]}, {"file", file["id"]}}, saved;
    if (!pick.empty()) {
        request["version"] = need_version(file, pick)["id"];
        saved = engine().call("file.pick", request);
    } else if (keep_both) {
        saved = engine().call("file.keep-both", request);
    } else if (!merged.empty()) {
        request["hash"] = engine().upload(merged);
        request["parents"] = json::array();
        for (auto& v : current_versions(file)) request["parents"].push_back(v["id"]);
        saved = engine().call("file.commit", request)["item"];
    } else {
        return merge_text(record, file);
    }
    if (readable(saved)) print_item(saved);
}

}  // namespace

void remind_of_changes() {
    if (!isatty(2)) return;
    const Workspace workspace;
    int waiting = 0;
    for (auto& copy : workspace.copies()) waiting += workspace.changed(copy);
    if (waiting) std::cerr << waiting << " edited files wait for: bibterm sync\n";
}

void add_file_commands(CLI::App& app) {
    auto command = [&](const char* name, const char* what, const char* file_help) {
        auto* c = app.add_subcommand(name, what);
        c->add_option("item", item, "Citation key, or the start of an ID")->required();
        if (file_help) c->add_option("file", file_name, file_help);
        return c;
    };
    auto* c = command("attach", "Attach files to an item", nullptr);
    c->add_option("files", values)->required()->check(CLI::ExistingFile);
    c->callback([] {
        json saved;
        for (auto& file : values)
            saved = engine().call("file.add", {{"item", item}, {"file", uploaded(file, "attachment")}});
        if (readable(saved)) print_item(saved);
    });
    c = command("detach", "Remove a file from an item; undo brings it back", nullptr);
    c->add_option("file", file_name)->required();
    c->callback([] {
        const json file = need_file(item_record(item), file_name);
        engine().call("file.edit", {{"item", item}, {"file", file["id"]}, {"remove", true}});
    });
    c = command("rename", "Rename a file of an item", nullptr);
    c->add_option("file", file_name)->required();
    c->add_option("name", target)->required();
    c->callback([] {
        const json file = need_file(item_record(item), file_name);
        const json saved =
            engine().call("file.edit", {{"item", item}, {"file", file["id"]}, {"name", target}});
        if (readable(saved)) print_item(saved);
    });
    const char* which = "File name; the main file if left out";
    c = command("text", "Print the text of a file", which);
    c->callback([] {
        const json file = need_file(item_record(item), file_name), version = current_versions(file).back();
        const json text = engine().call("file.text", {{"hash", version["hash"]}, {"name", file["name"]}});
        if (!readable(text)) return;
        if (text.contains("problem"))
            std::cerr << "This file has little usable text: " << plain(text["problem"]) << "\n";
        int number = 0;
        for (auto& page : text["pages"])
            std::cout << bold("Page " + std::to_string(++number)) << "\n" << plain(page) << "\n";
    });
    c = command("annotations", "Print the highlights and comments in a PDF", which);
    c->callback([] {
        const json file = need_file(item_record(item), file_name), version = current_versions(file).back();
        const json found =
            engine().call("file.annotations", {{"hash", version["hash"]}, {"name", file["name"]}});
        if (!readable(found)) return;
        for (auto& a : found) {
            const std::string marked = plain(a.value("marked", json())), comment = plain(a["text"]);
            if (marked.empty() && comment.empty()) continue;
            std::cout << "p. " << a["page"] << "  "
                      << (marked.empty() ? plain(a["type"]) : "\"" + marked + "\"")
                      << (comment.empty() ? "" : "  " + comment) << "\n";
        }
    });
    c = command("get", "Copy a file of an item to this machine", which);
    c->add_option("-o,--output", target, "Where to put it");
    c->add_option("--version-id", version_id, "An older version; see: bibterm versions");
    c->callback(get_file);
    c = command("open", "Open a file for reading or annotating", which);
    c->add_option("--with", program, "Program to use instead of the usual one");
    c->add_flag("--path", only_path, "Only print where the copy is");
    c->callback(open_file);
    command("note", "Write a note in your editor ($VISUAL or $EDITOR)",
            "Name of the note, if there are several")
        ->callback(edit_note);
    c = app.add_subcommand("sync", "Upload the files you changed");
    c->add_flag("--clean", clean, "Also remove unchanged copies from this machine");
    c->callback([] {
        if (sync() != 0) throw Error("failed", "not everything could be uploaded");
    });
    app.add_subcommand("status", "Show the connection, conflicts and changed files")->callback(status);
    command("versions", "List all versions of the files of an item", "File name; all files if left out")
        ->callback(list_versions);
    c = command("resolve", "Settle a conflict; without options, merge the texts",
                "File name, if several have a conflict");
    c->add_option("--pick", pick, "Use this version; the others stay in the history");
    c->add_flag("--keep-both", keep_both, "Make the second version a separate file");
    c->add_option("--merge", merged, "Use this file, which you merged yourself")->check(CLI::ExistingFile);
    c->callback(resolve);
}

}  // namespace bt
