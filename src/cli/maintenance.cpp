// Commands that look after the data: check, backup, restore, prune, export.

#include <unistd.h>

#include "cli/common.hpp"
#include "client/backup.hpp"
#include "core/versions.hpp"

namespace bt {
namespace {

void progress(size_t done, size_t all) {
    if (isatty(2))
        std::cerr << "\r" << done << " of " << all << " files" << (done == all ? "\n" : "") << std::flush;
}

bool confirmed(const std::string& question) {
    if (!isatty(0)) return false;
    std::cerr << question << " [y/N] ";
    std::string answer;
    std::getline(std::cin, answer);
    return answer == "y" || answer == "yes";
}

void check(bool repair, const std::string& backup) {
    json result = engine().call("check", {{"repair", repair || !backup.empty()}});
    if (!backup.empty()) {
        const Backup source(backup);
        for (auto& lost : result.value("lost", json::array()))
            if (source.repair(engine(), lost["hash"]))
                for (auto& p : result["problems"])
                    if (p["problem"] == lost["problem"]) p["repaired"] = true;
    }
    size_t open = 0;
    for (auto& p : result["problems"]) open += !p["repaired"].get<bool>();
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
                      << plain(v["time"]) << ", " << size_text(v) << "\n";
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

}  // namespace

void add_maintenance_commands(CLI::App& app) {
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
    c->add_option("folder", folder)->required();
    c->add_option("--keep", keep, "Keep only the newest N snapshots")->check(CLI::PositiveNumber);
    c->add_flag("--verify", verify,
                "Also read the files that are already in the backup, and replace damaged ones");
    c->add_flag("--list", list, "Only list the snapshots in it");
    c->callback([] { list ? list_backup(folder) : create_backup(folder, keep, verify); });

    c = app.add_subcommand("restore", "Put a backup into a new, empty data folder");
    c->add_option("folder", folder)->required()->check(CLI::ExistingDirectory);
    c->add_option("--snapshot", snapshot, "Which one; the newest if left out");
    c->callback([] { restore(folder, snapshot); });

    c = app.add_subcommand("prune", "Remove old versions of files, and contents that nothing uses any more");
    c->add_flag("--yes", flag, "Do not ask");
    c->callback([] { prune(flag); });

    c = app.add_subcommand("export",
                           "Write a readable tree: a folder for each item, a .bib file and a .json file");
    c->add_option("folder", folder)->required();
    c->add_option("query", query, "Only what this search finds");
    c->callback([] { export_tree(folder, query); });
}

}  // namespace bt
