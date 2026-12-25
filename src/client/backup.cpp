#include "client/backup.hpp"

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <set>

namespace bt {

Backup::Backup(const fs::path& folder) : folder_(fs::absolute(folder)) {}

std::vector<json> Backup::snapshots() const {
    std::vector<json> out;
    if (!fs::exists(folder_ / "snapshots"))
        throw Error("not_found", "there is no backup in " + folder_.string());
    for (auto& entry : fs::directory_iterator(folder_ / "snapshots")) {
        const std::string name = entry.path().filename();
        if (name[0] == '.' || !fs::exists(entry.path() / "manifest.json")) continue;  // not complete
        json manifest = json::parse(read_file(entry.path() / "manifest.json"), nullptr, false);
        if (!manifest.is_object()) throw Error("damaged", "the manifest of snapshot " + name + " is damaged");
        if (manifest["format"] != 1) throw Error("invalid", "a newer bibterm made the snapshot " + name);
        manifest["name"] = name;
        out.push_back(manifest);
    }
    std::ranges::sort(out, {}, [](const json& m) { return m["name"].get<std::string>(); });
    return out;
}

// Everything reaches the disk before the snapshot counts as complete.
static void sync_disk(const fs::path& folder) {
    const int fd = open(folder.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    const int result = fd < 0 ? -1 : syncfs(fd);
    if (fd >= 0) close(fd);
    if (result != 0) fail_errno("cannot write " + folder.string());
}

// A file that shows whether the engine sees the same folder. One stays behind if a backup is killed at once.
static const std::string kProbe = ".bibterm-probe-";
static bool is_probe(const fs::path& path) { return path.filename().string().starts_with(kProbe); }

json Backup::create(Client& client, size_t keep, bool verify, const Progress& progress) {
    if (fs::exists(folder_) && !fs::exists(folder_ / "snapshots") &&
        !std::ranges::all_of(fs::directory_iterator(folder_), is_probe))
        throw Error("invalid", folder_.string() + " has other files in it; choose an empty folder");
    const bool fresh = !fs::exists(folder_);
    fs::create_directories(folder_);
    std::error_code ignored;  // some file systems of USB drives have no permissions
    if (fresh) fs::permissions(folder_, fs::perms::owner_all, ignored);
    const std::string id = new_id();
    const fs::path probe = folder_ / (kProbe + id);
    write_file(probe, "");
    try {
        client.call("backup.check", {{"folder", folder_}, {"probe", probe.filename()}});
    } catch (...) {
        fs::remove(probe);
        if (fresh) fs::remove(folder_);
        throw;
    }
    fs::create_directories(folder_ / "snapshots");
    fs::remove(probe);
    fs::create_directories(folder_ / "files");
    const FileLock lock(folder_ / "lock", FileLock::exclusive_soon);
    clean_interrupted();

    const fs::path partial = folder_ / "snapshots" / ("." + id);
    fs::create_directory(partial);
    json manifest = client.receive("snapshot.get", json::object(), partial / "bibterm.db");
    size_t done = 0;
    for (auto& file : manifest["files"]) {
        const std::string hash = file["hash"];
        const fs::path copy = content(hash);
        if (!fs::exists(copy) || fs::file_size(copy) != file["size"] ||
            (verify && sha256_of_file(copy) != hash)) {
            fs::create_directories(copy.parent_path());
            try {
                client.download(hash, copy);
            } catch (const Error& e) {
                if (e.code != "damaged" && e.code != "not_found") throw;
                manifest["problems"].push_back("the file with the content " + hash +
                                               " is damaged or missing");
            }
        }
        progress(++done, manifest["files"].size());
    }
    write_file(partial / "manifest.json", manifest.dump(1) + "\n");
    sync_disk(folder_);
    std::string name = manifest["time"];
    std::erase(name, ':');
    while (fs::exists(folder_ / "snapshots" / name)) name += "+";
    fs::rename(partial, folder_ / "snapshots" / name);
    sync_folder(folder_ / "snapshots");
    manifest["name"] = name;
    if (manifest["problems"].empty()) {
        if (keep > 0) keep_newest(keep, manifest["data"]);
        client.call("backup.done", {{"last", manifest["last"]}});
    }
    return manifest;
}

// What an interrupted backup left, except complete contents: this one can use them.
void Backup::clean_interrupted() {
    std::vector<fs::path> leftover;
    for (auto& entry : fs::directory_iterator(folder_))
        if (is_probe(entry)) leftover.push_back(entry.path());
    for (auto& entry : fs::directory_iterator(folder_ / "snapshots"))
        if (entry.path().filename().string()[0] == '.' ||
            (fs::exists(entry.path() / "bibterm.db") && !fs::exists(entry.path() / "manifest.json")))
            leftover.push_back(entry.path());
    for (auto& entry : fs::recursive_directory_iterator(folder_ / "files"))
        if (entry.is_regular_file() && entry.path().filename().string().find(".part-") == 64)
            leftover.push_back(entry.path());
    for (auto& path : leftover) fs::remove_all(path);
}

// Removes all but the newest snapshots of this library, and the contents that none of them needs. Those of
// another one stay: perhaps it was deleted, and this is all that is left of it.
void Backup::keep_newest(size_t count, const std::string& data) {
    auto own = snapshots();
    std::erase_if(own, [&](auto& manifest) { return manifest.value("data", "") != data; });
    for (; own.size() > count; own.erase(own.begin())) {
        const fs::path old = folder_ / "snapshots" / own[0]["name"].get<std::string>();
        fs::remove(old / "manifest.json");  // from now on it does not count as complete
        fs::remove_all(old);
    }
    std::set<std::string> needed;
    for (auto& manifest : snapshots())
        for (auto& file : manifest["files"]) needed.insert(file["hash"]);
    std::vector<fs::path> unused;
    for (auto& entry : fs::recursive_directory_iterator(folder_ / "files"))
        if (const std::string name = entry.path().filename();
            entry.is_regular_file() && name.size() == 64 && !needed.contains(name))
            unused.push_back(entry.path());
    for (auto& path : unused) fs::remove(path);
}

json Backup::restore(Client& client, const std::string& name, const Progress& progress) const {
    const auto all = snapshots();
    auto chosen = std::ranges::find_if(all, [&](auto& m) { return m["name"] == name; });
    if (name.empty() && !all.empty()) chosen = std::prev(all.end());
    if (chosen == all.end()) throw Error("not_found", "there is no snapshot " + name);
    const json& manifest = *chosen;
    const fs::path database = folder_ / "snapshots" / manifest["name"].get<std::string>() / "bibterm.db";
    if (manifest["hash"] != sha256_of_file(database))
        throw Error("damaged", "this snapshot is damaged; choose another one with --snapshot");
    client.call("snapshot.restore", {{"check", true}});

    json hashes = json::array();
    for (auto& file : manifest["files"]) hashes.push_back(file["hash"]);
    const json missing = client.call("blob.missing", {{"hashes", hashes}});
    size_t done = 0;
    for (const std::string hash : missing) {
        repair(client, hash);  // if that fails, the engine lists it in the end
        progress(++done, missing.size());
    }
    json result = client.send("snapshot.restore", {{"hash", manifest["hash"]}}, database);
    result["name"] = manifest["name"];
    return result;
}

bool Backup::repair(Client& client, const std::string& hash) const {
    return fs::exists(content(hash)) && sha256_of_file(content(hash)) == hash &&
           client.upload(content(hash)) == hash;
}

}  // namespace bt
