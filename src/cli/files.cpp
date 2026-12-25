// Commands for the files of items: attaching, reading, editing on this machine, versions and conflicts.

#include <unistd.h>

#include "cli/common.hpp"
#include "client/editing.hpp"
#include "core/versions.hpp"

namespace bt {
namespace {

std::string item, file_name, target, version_id, program, pick, merged;  // options
bool only_path = false, keep_both = false, clean = false;
Strings values;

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

const Connect kConnect = []() -> Client& { return engine(); };

void remark(const Opened& opened) {
    if (!opened.remark.empty()) std::cerr << opened.remark << "\n";
}

void close(Workspace& workspace, const json& copy) {
    const Closed closed = close_copy(kConnect, workspace, copy);
    (closed.waiting ? std::cerr : std::cout) << closed.message << "\n";
}

void open_file() {
    if (file_name.empty() && !only_path) try {
            const json record = item_record(item);
            const std::string page = web_address(record);
            if (record["files"].empty() && !page.empty()) {
                std::cerr << "It has no files; opening " << page << "\n";
                return run(program.empty() ? "xdg-open" : program, page);
            }
        } catch (const Error& e) {
            if (e.code != "unreachable") throw;  // else there may be a copy on this machine
        }
    Workspace workspace;
    const Opened opened = open_copy(kConnect, workspace, item, file_name);
    remark(opened);
    disconnect();  // reading may take hours
    if (only_path) {
        std::cout << workspace.path(opened.copy).string() << "\n";
        return;
    }
    run(program.empty() ? "xdg-open" : program, workspace.path(opened.copy));
    std::cerr << "If you change it, upload the changes with: bibterm sync\n";
}

void edit_note() {
    Workspace workspace;
    const Opened opened = open_note(kConnect, workspace, item, file_name);
    remark(opened);
    disconnect();
    run(editor(), workspace.path(opened.copy));
    close(workspace, opened.copy);
}

void edit_fields() {
    const json record = item_record(item);
    const fs::path folder = fs::temp_directory_path() / ("bibterm-" + new_id()), file = folder / "item.txt";
    fs::create_directories(folder);
    write_file(file, item_text(record));
    disconnect();
    run(editor(), file);
    const json changes = changes_in_text(record, read_file(file));  // if this fails, the text stays there
    if (!changes.empty())
        print_item(
            engine().call("record.edit", {{"kind", "item"}, {"id", record["id"]}, {"changes", changes}}));
    fs::remove_all(folder);
}

void sync() {
    Workspace workspace;
    const Synced result = upload_all(engine(), workspace, clean);
    for (auto& message : result.messages) std::cout << message << "\n";
    if (!result.complete) throw Error("failed", "not everything could be uploaded");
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
            std::cout << "Last backup: " << local_time(plain(backup["time"])) << "\n";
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
            std::cout << "  " << plain(v["id"]).substr(0, 8) << "  " << local_time(plain(v["time"])) << "  "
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
            std::cout << upload_copy(engine(), workspace, copy) << "\n";
            return;
        }
        std::cout << "Both changed the same lines in " << merge["conflicts"]
                  << " places, marked with <<<<<<<.\n";
    }
    disconnect();
    run(editor(), workspace.path(copy));
    if (has_conflict_marks(read_file(workspace.path(copy))))
        throw Error("invalid", "there still are <<<<<<< marks; run this again to continue");
    close(workspace, copy);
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
            saved = engine().call("file.add",
                                  {{"item", item}, {"file", upload_file(engine(), file, "attachment")}});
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
    c = command("open", "Open a file for reading or annotating; without files, the web page of the item",
                which);
    c->add_option("--with", program, "Program to use instead of the usual one");
    c->add_flag("--path", only_path, "Only print where the copy is");
    c->callback(open_file);
    command("note", "Write a note in your editor ($VISUAL or $EDITOR)",
            "Name of the note, if there are several")
        ->callback(edit_note);
    c = app.add_subcommand("sync", "Upload the files you changed");
    c->add_flag("--clean", clean, "Also remove unchanged copies from this machine");
    c->callback(sync);
    command("edit", "Change the fields of an item in your editor", nullptr)->callback(edit_fields);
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
