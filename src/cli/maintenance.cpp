// Commands that look after the data: check, backup, restore, prune, export.

#include <unistd.h>

#include "cli/common.hpp"
#include "client/library.hpp"
#include "client/migrate.hpp"
#include "core/versions.hpp"

namespace bt {
namespace {

void show_progress(size_t done, size_t all, const char* what) {
    if (isatty(2))
        std::cerr << "\r" << done << " of " << all << what << (done == all ? "\n" : "") << std::flush;
}
void progress(size_t done, size_t all) { show_progress(done, all, " files"); }

void check(bool repair, const std::string& backup) {
    const json result = check_data(engine(), repair, backup);
    const size_t open = left_over(result);
    if (readable(result)) {
        for (auto& p : result["problems"])
            std::cout << (p["repaired"] ? "repaired: " : "problem: ") << plain(p["problem"]) << "\n";
        if (result.contains("items"))
            std::cout << "Checked " << result["items"] << " items and " << result["files"] << " files: "
                      << (result["problems"].empty() ? "all good"
                                                     : std::to_string(result["problems"].size()) +
                                                           " problems, " + std::to_string(open) + " left")
                      << "\n";
    }
    if (open)
        throw Error("damaged",
                    backup.empty() && result.contains("lost") && !result["lost"].empty()
                        ? "some files can only be repaired from a backup: bibterm check --repair-from DIR"
                        : "some data is damaged");
}

void create_backup(const std::string& folder, size_t keep, bool verify) {
    const json manifest = Backup(folder).create(engine(), keep, verify, progress);
    remember_backup_folder(engine(), folder);
    if (readable(manifest)) {
        uint64_t bytes = manifest["size"];
        for (auto& file : manifest["files"]) bytes += file["size"].get<uint64_t>();
        std::cout << "Snapshot " << plain(manifest["name"]) << ": " << manifest["counts"].value("item", 0)
                  << " items, " << manifest["files"].size() << " files, " << size_text({{"size", bytes}})
                  << "\n";
        for (auto& problem : manifest["problems"]) std::cout << "problem: " << plain(problem) << "\n";
    }
    if (!manifest["problems"].empty())
        throw Error("damaged",
                    "this backup is not complete, so older snapshots were kept; see: bibterm check");
}

void list_backup(const std::string& folder) {
    const json all = Backup(folder).snapshots();
    if (!readable(all)) return;
    for (auto& s : all)
        std::cout << plain(s["name"]) << "  " << s["counts"].value("item", 0) << " items, "
                  << s["files"].size() << " files" << (s["problems"].empty() ? "" : ", not complete") << "\n";
}

void restore(const std::string& folder, const std::string& snapshot) {
    const json result = Backup(folder).restore(engine(), snapshot, progress);
    if (readable(result))
        std::cout << "Restored " << result["items"] << " items from snapshot " << plain(result["name"])
                  << "\n";
    if (!result["missing"].empty())
        throw Error("damaged", std::to_string(result["missing"].size()) +
                                   " files are not in this backup; bibterm check lists them");
}

void prune(bool yes) {
    json found = engine().call("prune", {{"really", false}});
    const bool nothing = found["versions"].empty() && found["contents"] == 0;
    if (!as_json) {
        for (auto& v : found["versions"])
            std::cout << plain(v["citekey"]) << ": " << plain(v["name"]) << ", version of "
                      << local_time(plain(v["time"])) << ", " << size_text(v) << "\n";
        std::cout << (nothing ? "Nothing to remove"
                              : std::to_string(found["versions"].size()) + " old versions, and " +
                                    std::to_string(found["contents"].get<size_t>()) +
                                    " contents that nothing uses, " + size_text({{"size", found["bytes"]}}))
                  << "\n";
    }
    if (!nothing && (yes || (!as_json && confirmed("Remove them for good?")))) {
        found = engine().call("prune", {{"really", true}});
        found["removed"] = true;
        if (!as_json) std::cout << "Removed\n";
    } else if (!nothing && !as_json && !yes) {
        std::cout << "Nothing was removed. To remove them: bibterm prune --yes\n";
    }
    if (as_json) readable(found);
}

// One folder for each item, with cleaned names, and everything about the items in two files.
void export_tree(const std::string& folder, const Strings& query) {
    if (fs::exists(folder) && !fs::is_empty(folder)) throw Error("invalid", folder + " is not empty");
    const json words{{"query", joined(query)}};
    json all = words;
    all["limit"] = -1;
    const json items = engine().call("item.search", all)["items"];
    fs::create_directories(folder);
    write_file(fs::path(folder) / "library.bib", engine().call("bibtex.export", words).get<std::string>());
    write_file(fs::path(folder) / "library.json", items.dump(2) + "\n");
    size_t done = 0;
    for (auto& item : items) {
        const fs::path place = fs::path(folder) / safe_name(item["citekey"]);
        for (auto& file : item["files"]) {
            fs::create_directories(place);
            const auto versions = current_versions(file);
            for (size_t i = 0; i < versions.size(); ++i) {
                const std::string name = file["name"];
                fs::path target =
                    place / safe_name((i ? "version " + std::to_string(i + 1) + " of " : "") + name);
                if (fs::exists(target)) target += "." + versions[i]["id"].get<std::string>();
                engine().download(versions[i]["hash"], target);
            }
        }
        progress(++done, items.size());
    }
    std::cout << "Exported " << items.size() << " items to " << folder << "\n";
}

void migrate(const Migration& from, bool really) {
    json result{{"items", from.items.size()},
                {"collections", from.collections.size()},
                {"files", 0},
                {"notes", 0},
                {"known", 0},
                {"remarks", from.remarks}};
    if (really) {
        result =
            take_over(engine(), from, [](size_t done, size_t all) { show_progress(done, all, " items"); });
    } else {
        for (auto& item : from.items)
            for (auto& file : item.files) {
                json& count = result[file.role == "note" ? "notes" : "files"];
                count = count.get<size_t>() + 1;
            }
    }
    if (!readable(result)) return;
    std::cout << (really ? "Taken over from " : "Would be taken over from ") << from.program << ": "
              << result["items"] << " items, " << result["files"] << " files, " << result["notes"]
              << " notes, " << result["collections"] << " collections\n";
    if (result["known"] != 0) std::cout << "Already here, and not touched: " << result["known"] << " items\n";
    if (!result["remarks"].empty()) std::cout << "Please note:\n";
    for (auto& remark : result["remarks"]) std::cout << "  " << plain(remark) << "\n";
}

}  // namespace

static void show_data() {
    json info = engine().call("data.info");
    info["backup"] = engine().call("backup.status");
    if (!readable(info)) return;
    std::cout << "Machine      " << plain(info["machine"]) << "\nData folder  " << bold(plain(info["path"]))
              << "\nItems        " << info["items"] << "\nSize         " << amount(info["bytes"]) << ", with "
              << amount(info["free"]) << " free on that disk\nLast backup  " << last_backup(info["backup"])
              << "\n";
}

// A relative path means this machine, so it can only be meant if the engine is here, too.
static std::string engine_path(const std::string& path) {
    const json connection = saved_connection();
    const bool here = !connection.contains("ssh") && !connection.contains("socket");
    return here && !path.starts_with("~/") ? fs::absolute(path).string() : path;
}

// After the engine has changed to another folder.
static void follow(const json& before, const json& next) {
    if (!data_option.empty())
        std::cout << "This works with: bibterm --data '" << plain(next["data"]) << "'\n";
    else if (next != before)
        save_connection(next);
    disconnect();
    if (data_option.empty()) show_data();
}

static json present_connection() {
    json connection = saved_connection();
    if (!data_option.empty()) connection["data"] = data_option;
    return connection;
}

static void use_data(const std::string& path) {
    follow(saved_connection(), use_folder(engine(), present_connection(), engine_path(path)));
}

static void move_data(const std::string& path) {
    const std::string old = plain(engine().call("data.info")["path"]);
    json result;
    const json next =
        move_folder(engine(), present_connection(), engine_path(path), result, [](const std::string& text) {
            if (isatty(2)) std::cerr << "\r\033[K" << text << std::flush;
        });
    if (isatty(2)) std::cerr << "\r\033[K";
    std::cout << "Moved " << result["items"] << " items and " << result["files"]
              << " files, and checked them.\n"
              << "The old folder is not used any more. You can remove it: " << old << "\n\n";
    follow(saved_connection(), next);
}

// What is typed is read from the input, so a script has to say it, too.
static void wipe_data() {
    const Wipe there = before_wiping(engine());
    std::ostream& out = as_json ? std::cerr : std::cout;
    out << bold("This deletes everything in the library, and cannot be undone.") << "\n";
    for (auto& [name, value] : there.lines)
        out << "  " << name << std::string(9 - name.size(), ' ') << value << "\n";
    std::cerr << "To delete all this, type: " << there.words << "\n> ";
    std::string typed;
    std::getline(std::cin, typed);
    wipe(engine(), typed);
    disconnect();
    if (!readable({{"deleted", true}})) return;
    std::cout << "Everything was deleted. The library is empty now.\n";
    if (!there.backup.empty())
        std::cout << "To get it back from the backup: bibterm restore '" << there.backup << "'\n";
}

void add_maintenance_commands(CLI::App& app) {
    static std::string path;
    auto* data = app.add_subcommand("data", "Where the data is, how large it is, and when it was backed up")
                     ->require_subcommand(0, 1);
    data->callback([data] {
        if (data->get_subcommands().empty()) show_data();
    });
    auto* use =
        data->add_subcommand("use", "Use another data folder from now on; the present one stays as it is");
    use->add_option("folder", path, "On the machine of the engine")->required();
    use->callback([] { use_data(path); });
    auto* move =
        data->add_subcommand("move", "Copy everything to a new folder, check it, and use it from now on");
    move->add_option("folder", path, "On the machine of the engine")->required();
    move->callback([] { move_data(path); });
    auto* fresh =
        data->add_subcommand("new", "Start an empty library in a new folder, and use it from now on");
    fresh->add_option("folder", path, "On the machine of the engine")->required();
    fresh->callback([] {
        engine().call("data.create", {{"path", engine_path(path)}});
        use_data(path);
    });

    data->add_subcommand("wipe",
                         "Delete everything: all items, files, collections, the trash and settings. "
                         "First shows what there is, and asks you to type a few words")
        ->callback(wipe_data);

    static std::string folder, snapshot;
    static bool flag, verify, list;
    static size_t keep = 0;
    static Strings query;

    auto* c = app.add_subcommand("check", "Look for damaged or missing data");
    c->add_flag("--repair", flag, "Repair what can be repaired from the second copy");
    c->add_option("--repair-from", folder, "Also get damaged files back from this backup")
        ->check(CLI::ExistingDirectory);
    c->callback([] { check(flag, folder); });

    c = app.add_subcommand(
        "backup", "Copy everything into a folder on this machine; later backups only add what is new");
    c->add_option("folder", folder, "Default: the same as last time");
    c->add_option("--keep", keep, "Keep only the newest N snapshots")->check(CLI::PositiveNumber);
    c->add_flag("--verify", verify,
                "Also read the files that are already in the backup, and replace damaged ones");
    c->add_flag("--list", list, "Only list the snapshots in it");
    c->callback([] {
        if (folder.empty()) folder = backup_folder(engine());
        if (folder.empty()) throw Error("invalid", "say where the backup should go: bibterm backup FOLDER");
        list ? list_backup(folder) : create_backup(folder, keep, verify);
    });

    c = app.add_subcommand("restore", "Put a backup into a new, empty data folder");
    c->add_option("folder", folder)->required()->check(CLI::ExistingDirectory);
    c->add_option("--snapshot", snapshot, "Which one; the newest if left out");
    static std::string into;
    c->add_option("--into", into,
                  "A new data folder on the machine of the engine; the library in use is not touched");
    c->callback([] {
        if (into.empty()) return restore(folder, snapshot);
        const json result =
            restore_into(engine(), present_connection(), folder, snapshot, engine_path(into), progress);
        if (readable(result))
            std::cout << "Restored " << result["items"] << " items from snapshot " << plain(result["name"])
                      << " into " << plain(result["path"])
                      << (result["problems"].empty() ? ", and checked it: all good" : "")
                      << "\nTo use it from now on: bibterm data use '" << plain(result["path"]) << "'\n";
        if (!result["problems"].empty())
            throw Error("damaged", std::to_string(result["problems"].size()) +
                                       " problems, the first: " + plain(result["problems"][0]["problem"]));
    });

    c = app.add_subcommand("prune", "Remove old versions of files, and contents that nothing uses any more");
    c->add_flag("--yes", flag, "Do not ask");
    c->callback([] { prune(flag); });

    c = app.add_subcommand("export",
                           "Write a readable tree: a folder for each item, a .bib file and a .json file");
    c->add_option("folder", folder)->required();
    c->add_option("query", query, "Only what this search finds");
    c->callback([] { export_tree(folder, query); });

    static std::string library = "main", linked;
    static bool dry_run = false;
    auto* group =
        app.add_subcommand("migrate", "Take over the library of another program, which is not changed")
            ->require_subcommand(1);
    auto options = [](CLI::App* command) {
        command->add_option("--library", library, "The library here that gets the items (default: main)");
        command->add_flag("--dry-run", dry_run, "Only say what would be taken over");
    };
    c = group->add_subcommand("zotero",
                              "From Zotero's data folder, with files, notes, annotations and groups");
    c->add_option("folder", folder, "Default: ~/Zotero");
    c->add_option("--linked", linked, "Where Zotero's base folder for linked files is now");
    options(c);
    c->callback([] {
        const char* home = std::getenv("HOME");
        const fs::path from = folder.empty() ? fs::path(home ? home : "") / "Zotero" : fs::path(folder);
        migrate(read_zotero(from, library_id(library), linked), !dry_run);
    });
    c = group->add_subcommand("papis", "From a Papis library: the folder with a folder for each document");
    c->add_option("folder", folder)->required();
    options(c);
    c->callback([] {
        const json types = engine().call("record.list", {{"kind", "type"}});
        migrate(read_papis(folder, library_id(library), types.get<std::vector<json>>()), !dry_run);
    });
}

}  // namespace bt
