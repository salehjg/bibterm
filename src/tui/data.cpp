// What concerns the library as a whole: its folder, backups, checks and cleaning up. All of it runs beside
// the rest, and nothing here changes or replaces the library in use without asking.

#include <chrono>

#include "client/editing.hpp"
#include "client/library.hpp"
#include "tui/pages.hpp"

namespace bt {

using Lines = Page::Lines;

static std::string count_of(size_t n, const std::string& thing) {
    return std::to_string(n) + " " + thing + (n == 1 ? "" : "s");
}

static std::shared_ptr<List> result_page(App& app, const std::string& title, const Lines& lines) {
    return std::make_shared<Page>(app, title, [lines](Client&) { return lines; });
}

// From a job, a few times a second.
static Backup::Progress progress_of(App& app) {
    return [&app, next = std::chrono::steady_clock::now()](size_t done, size_t all) mutable {
        if (std::chrono::steady_clock::now() < next && done != all) return;
        next = std::chrono::steady_clock::now() + std::chrono::milliseconds(300);
        app.tell_progress(std::to_string(done) + " of " + std::to_string(all) + " files");
    };
}

// ---------- Backup ----------

void App::back_up(const std::string& to) {
    work_slowly("Backing up", [this, to](Client& client) -> Done {
        const std::string folder = to.empty() ? backup_folder(client) : expanded(to);
        if (folder.empty())
            return [this] {
                prompt(
                    "Back up into the folder (on this computer, best on another disk)", "~/",
                    [this](const std::string& path) {
                        if (!path.empty()) back_up(path);
                    },
                    paths);
            };
        const json manifest = Backup(folder).create(client, 0, false, progress_of(*this));
        remember_backup_folder(client, folder);
        const size_t items = manifest["counts"].value("item", size_t{0}),
                     problems = manifest["problems"].size();
        return [this, folder, items, files = manifest["files"].size(), problems] {
            if (problems > 0)
                say("This backup is not complete: " + count_of(problems, "problem") + ". Check the data",
                    true);
            else
                say("Backed up " + count_of(items, "item") + " and " + count_of(files, "file") + " to " +
                    folder);
            changed();
            for (auto& list : opened_)  // they may say when the last backup was
                if (dynamic_cast<Page*>(list.get())) list->load();
        };
    });
}

// ---------- Restore ----------

static void restore(App& app, const std::string& backup, const std::string& snapshot,
                    const std::string& path) {
    app.work_slowly(
        "Restoring", [&app, backup, snapshot, path, connection = app.connection()](Client& client) -> Done {
            const json result = restore_into(client, connection, backup, snapshot, path, progress_of(app));
            return [&app, result] {
                const std::string folder = plain(result["path"]);
                Lines lines{{.name = "Restored",
                             .help = text(result["items"]) + " items of the backup from " +
                                     local_time(plain(result["name"]))},
                            {.name = "Into", .help = folder}};
                if (result["problems"].empty()) lines.push_back({.name = "Checked", .help = "all good"});
                for (auto& p : result["problems"])
                    lines.push_back({.name = "Problem", .help = plain(p["problem"])});
                lines.push_back({.name = "Use this library from now on",
                                 .help = "The present one stays where it is",
                                 .run = [&app, folder] { app.switch_to(folder); }});
                lines.push_back({.name = "Go on with the present one",
                                 .help = "The restored one stays where it is, too",
                                 .run = [&app] { app.close(); }});
                app.open(result_page(app, "Restored, and not used yet", lines));
            };
        });
}

static std::shared_ptr<List> snapshots_page(App& app, const std::string& chosen) {
    return std::make_shared<Page>(app, "Backups", [&app, chosen](Client& client) {
        const std::string folder = chosen.empty() ? backup_folder(client) : expanded(chosen),
                          present = client.call("data.info")["path"];
        auto look = [&app](const std::string& path) {
            if (!path.empty()) app.open(snapshots_page(app, path));
        };
        const Choice other{.name = "Look into another folder",
                           .help = "Any backup can be restored, also of another library",
                           .run = [&app, look] { app.prompt("Folder with backups", "~/", look, paths); }};
        if (folder.empty())
            return Lines{{.name = "Folder", .help = "there is no backup of this library yet"}, other};
        std::vector<json> all;
        if (fs::exists(fs::path(folder) / "snapshots")) all = Backup(folder).snapshots();
        Lines lines{
            {.name = "Folder", .help = folder + (all.empty() ? ", but there is no backup in it" : "")},
            other};
        for (auto snapshot = all.rbegin(); snapshot != all.rend(); ++snapshot) {
            const json& s = *snapshot;
            lines.push_back(
                {.name = "Restore " + local_time(plain(s["name"])),
                 .help = count_of(s["counts"].value("item", size_t{0}), "item") + ", " +
                         count_of(s["files"].size(), "file") +
                         (s["problems"].empty() ? "" : ", not complete"),
                 .run = [&app, folder, present, name = plain(s["name"])] {
                     app.prompt(
                         "Restore into a new folder" +
                             (app.is_local() ? "" : " on " + where(app.connection())),
                         present + "-restored",
                         [&app, folder, name](const std::string& path) {
                             if (!path.empty()) restore(app, folder, name, path);
                         },
                         app.is_local() ? paths : std::function<std::vector<Choice>(const std::string&)>());
                 }});
        }
        return lines;
    });
}

// ---------- Checking and cleaning up ----------

void App::check(bool repair, bool from_backup) {
    work_slowly(
        repair ? "Repairing" : "Checking everything", [this, repair, from_backup](Client& client) -> Done {
            const std::string backup = backup_folder(client);
            if (from_backup && backup.empty())
                throw Error("not_found", "there is no backup of this library yet");
            const json result = check_data(client, repair, from_backup ? backup : "");
            const size_t open_problems = left_over(result);
            return [this, repair, result, open_problems, has_backup = !backup.empty()] {
                Lines lines{{.name = "Checked",
                             .help = result.contains("items") ? count_of(result["items"], "item") + " and " +
                                                                    count_of(result["files"], "file")
                                                              : "the database"},
                            {.name = "Result",
                             .help = result["problems"].empty()
                                         ? "all good"
                                         : count_of(result["problems"].size(), "problem") + ", " +
                                               std::to_string(open_problems) + " left"}};
                if (open_problems > 0 && !repair)
                    lines.push_back({.name = "Repair",
                                     .help = "With the second copy of all records",
                                     .run = [this] { check(true, false); }});
                if (open_problems > 0 && has_backup)
                    lines.push_back({.name = "Repair from the backup",
                                     .help = "Also damaged and missing files",
                                     .run = [this] { check(true, true); }});
                for (auto& p : result["problems"])
                    lines.push_back(
                        {.name = p["repaired"] ? "Repaired" : "Problem", .help = plain(p["problem"])});
                open(result_page(*this, "Check of the data", lines));
                changed();
            };
        });
}

void App::clean_up() {
    work_slowly("Looking for old versions", [this](Client& client) -> Done {
        const json found = client.call("prune", {{"really", false}});
        return [this, found] {
            const size_t versions = found["versions"].size(), contents = found["contents"];
            if (versions == 0 && contents == 0) return say("There is nothing to clean up");
            const std::string what = count_of(versions, "old version") + " of files, and " +
                                     count_of(contents, "file") + " that nothing uses";
            Lines lines{{.name = "Remove all this for good",
                         .help = what + ": " + amount(found["bytes"]),
                         .run = [this, what] {
                             ask("Remove " + what + " for good?", [this] {
                                 work_slowly("Cleaning up", [this](Client& again) -> Done {
                                     const json done = again.call("prune", {{"really", true}});
                                     return [this, done] {
                                         opened_.clear();
                                         say("Removed; " + amount(done["bytes"]) + " are free again");
                                         changed();
                                     };
                                 });
                             });
                         }}};
            for (auto& v : found["versions"])
                lines.push_back({.name = plain(v["citekey"]),
                                 .help = plain(v["name"]) + ", version of " + local_time(plain(v["time"])) +
                                         ", " + size_text(v)});
            open(result_page(*this, "Old versions of files", lines));
        };
    });
}

// ---------- Deleting everything ----------

static const std::string kDeleting = "Deleting everything";

void App::delete_everything() {
    open(std::make_shared<Page>(*this, "Wipe the library", [this](Client& client) {
        const Wipe there = before_wiping(client);
        Lines lines;
        for (auto& [name, value] : there.lines) lines.push_back({.name = name, .help = value});
        lines.push_back({.name = "Back up first",
                         .help = "Then come back here when that is done",
                         .run = [this] { back_up(""); }});
        auto type = [this, words = there.words] {
            // Such as a backup, which might fail.
            if (!running_.empty()) return say("First let this finish: " + running_.front(), true);
            prompt("This cannot be undone. To delete everything, type: " + words, "",
                   [this](const std::string& typed) {
                       work_slowly(kDeleting, [this, typed](Client& again) -> Done {
                           wipe(again, typed);
                           remember("message", "Everything was deleted. This library is empty now");
                           return [this] { outside_.restart(connection_); };
                       });
                   });
        };
        lines.push_back(
            {.name = "Delete all this for good", .help = "Asks you to type a few words first", .run = type});
        return lines;
    }));
}

// Whatever is on the screen is not there any more, so a new start is best.
void App::replaced() {
    if (!running_.empty() && running_.front() == kDeleting) return;  // it was this one
    remember("message", "Another program has deleted or replaced this library. This is what is there now");
    outside_.restart(connection_);
}

// ---------- The folder ----------

void App::move_to(const std::string& path) {
    ask("Copy everything there, check it, and use it from then on? The present folder stays.", [this, path] {
        work_slowly("Moving the data", [this, path, before = connection_](Client& client) -> Done {
            json result;
            const std::string old = plain(client.call("data.info")["path"]);
            const json next = move_folder(client, before, path, result,
                                          [this](const std::string& text) { tell_progress(text); });
            remember("message", "Moved to " + plain(result["path"]) +
                                    ", and checked. You can remove the old folder: " + old);
            return [this, next] { outside_.restart(next); };
        });
    });
}

// Everybody who uses this engine then uses the other folder, too.
void App::switch_to(const std::string& folder) {
    work_slowly("Opening " + folder, [this, folder, before = connection_](Client& client) -> Done {
        const json next = use_folder(client, before, folder);
        return [this, next] { outside_.restart(next); };
    });
}

// On the terminal, because ssh may ask for a password. Only a connection that works is kept.
void App::connect(const json& connection) {
    on_terminal([this, connection] {
        std::printf("Connecting to %s …\n", where(connection).c_str());
        std::fflush(stdout);
        {
            const Client works(connection);
        }
        outside_.restart(connection);
    });
}

std::vector<Choice> App::library_commands() {
    const std::string at = is_local() ? "" : " on " + where(connection_);
    const auto complete = is_local() ? paths : std::function<std::vector<Choice>(const std::string&)>();
    std::vector<Choice> out;
    auto add = [&](const std::string& name, const std::string& help, const std::string& also, Done run) {
        out.push_back({name, help, "", also, "", std::move(run)});
    };
    add("Back up now", "Only what is new is copied", "backup save copy snapshot", [this] { back_up(""); });
    add("Backups and restore", "All backups of this library; any of them can be restored into a new folder",
        "backup snapshot recover", [this] { open(snapshots_page(*this, "")); });
    add("Change the backup folder", "And back up there now", "backup location disk usb", [this] {
        prompt(
            "Back up into the folder (on this computer, best on another disk)", "~/",
            [this](const std::string& path) {
                if (!path.empty()) back_up(path);
            },
            paths);
    });
    add("Check the data", "Reads everything and compares it with its checksums. Changes nothing",
        "verify damage integrity", [this] { check(false, false); });
    add("Repair from the backup", "Gets damaged and missing files back", "damage fix recover",
        [this] { check(true, true); });
    add("Clean up", "First shows the old versions of files, and what nothing uses any more",
        "prune old versions remove space", [this] { clean_up(); });
    add("Move the data folder", "Copies and checks everything, then uses the new folder. The old one stays",
        "location directory path disk", [=, this] {
            prompt(
                "Move to the new folder" + at, "~/",
                [this](const std::string& path) {
                    if (!path.empty()) move_to(path);
                },
                complete);
        });
    add("Open another data folder", "Another library; this one stays as it is",
        "switch library location directory", [=, this] {
            prompt(
                "Its folder" + at, "~/",
                [this](const std::string& path) {
                    if (!path.empty()) switch_to(path);
                },
                complete);
        });
    add("New data folder", "An empty library in a new folder, and use it from now on",
        "create library location directory", [=, this] {
            prompt(
                "The new folder" + at, "~/",
                [this](const std::string& path) {
                    if (path.empty()) return;
                    work("", [this, path](Client& client) -> Done {
                        const std::string folder =
                            plain(client.call("data.create", {{"path", path}})["path"]);
                        return [this, folder] { switch_to(folder); };
                    });
                },
                complete);
        });
    add("Connect to a server", "Use the library of another machine, through ssh", "ssh remote host engine",
        [this] {
            prompt(
                "The machine, as in: ssh HOST", "",
                [this](const std::string& host) {
                    if (!host.empty()) connect({{"ssh", host}});
                },
                [](const std::string& typed) {
                    std::vector<Choice> hosts;
                    for (auto& host : ssh_hosts())
                        if (host.starts_with(typed)) hosts.push_back({.name = host, .text = host});
                    return hosts;
                });
        });
    if (!is_local())
        add("Use this machine", "Its own library, without a connection", "local disconnect",
            [this] { connect(json::object()); });
    add("Wipe the library",
        "Deletes all items, files, collections, the trash and settings. First shows what there is",
        "delete everything erase empty reset database trash", [this] { delete_everything(); });
    return out;
}

std::shared_ptr<List> data_page(App& app) {
    return std::make_shared<Page>(app, "Data and backups", [&app](Client& client) {
        const json info = client.call("data.info"), status = client.call("backup.status");
        const std::string folder = backup_folder(client);
        Lines lines{
            {.name = "Machine",
             .help = plain(info["machine"]) + (app.is_local() ? ", this one" : ", through ssh or a socket")},
            {.name = "Data folder", .help = plain(info["path"])},
            {.name = "Items", .help = text(info["items"])},
            {.name = "Size",
             .help = amount(info["bytes"]) + ", with " + amount(info["free"]) + " free on that disk"},
            {.name = "Last backup",
             .help = info["items"] == 0 ? "nothing to back up yet" : last_backup(status)},
            {.name = "Backups go to",
             .help = folder.empty() ? "no folder is chosen yet" : folder + ", on this computer"}};
        for (auto& choice : app.library_commands()) lines.push_back(choice);
        return lines;
    });
}

}  // namespace bt
