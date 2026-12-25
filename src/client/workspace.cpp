#include "client/workspace.hpp"

#include <algorithm>

#include "core/versions.hpp"

namespace bt {

json find_file(const json& item, const std::string& name, const std::string& role) {
    const json& files = item.at("files");
    for (auto& file : files)
        if (name.empty() ? file["role"] == role : file["name"] == name || file["id"] == name) return file;
    return name.empty() && !files.empty() ? files[0] : json();
}

Workspace::Workspace() : folder_(user_folder("XDG_STATE_HOME", ".local/state") / "copies") {
    fs::create_directories(folder_);
}

// <data>/<file>/<name>, with the description beside it in <data>/<file>.json
fs::path Workspace::info_path(const json& copy) const {
    return folder_ / copy.at("data").get<std::string>() / (copy.at("file").get<std::string>() + ".json");
}

fs::path Workspace::path(const json& copy) const {
    return info_path(copy).replace_extension() / copy.at("name").get<std::string>();
}

void Workspace::save(const json& copy) const { write_file(info_path(copy), copy.dump(2) + "\n"); }

std::optional<json> Workspace::existing(const json& copy) const {
    if (!fs::exists(info_path(copy))) return std::nullopt;
    json found = json::parse(read_file(info_path(copy)));
    if (!fs::exists(path(found))) return std::nullopt;
    return found;
}

std::vector<json> Workspace::copies() const {
    std::vector<json> out;
    for (auto& entry : fs::recursive_directory_iterator(folder_))
        if (entry.path().extension() == ".json" && entry.path().parent_path().parent_path() == folder_)
            if (json copy = json::parse(read_file(entry.path())); fs::exists(path(copy))) out.push_back(copy);
    return out;
}

json Workspace::find(const std::string& item, const std::string& name, const std::string& role) const {
    for (auto& copy : copies()) {
        const std::string id = copy["item"];
        if (copy["citekey"] != item && (item.size() < 4 || !id.starts_with(item))) continue;
        const json& usual = copy["usual"];
        if (name.empty() ? role.empty() || std::find(usual.begin(), usual.end(), role) != usual.end()
                         : copy["name"] == name || copy["file"] == name)
            return copy;
    }
    return {};
}

bool Workspace::changed(const json& copy) const {
    if (copy.at("base").empty()) return fs::file_size(path(copy)) > 0;  // a new file
    return copy.at("hash") != sha256_of_file(path(copy));
}

json Workspace::open(Client& client, const json& item, const json& file) {
    const FileLock lock(folder_ / "lock");
    const json newest = current_versions(file).back();
    std::string name = fs::path(file["name"].get<std::string>()).filename();  // never a path
    if (name.empty() || name[0] == '.') name.insert(0, "_");
    json usual = json::array();
    for (auto role : {"main", "note"})
        if (find_file(item, "", role)["id"] == file["id"]) usual.push_back(role);
    json copy{{"data", client.about()["data"]},
              {"item", item["id"]},
              {"citekey", item["citekey"]},
              {"file", file["id"]},
              {"name", name},
              {"role", file["role"]},
              {"usual", usual},
              {"base", {newest["id"]}},
              {"hash", newest["hash"]}};
    auto old = existing(copy);
    auto keep_old = [&] {
        for (auto key : {"citekey", "usual"}) (*old)[key] = copy[key];
        save(*old);
        return *old;
    };
    if (old && (changed(*old) || (*old)["base"] == copy["base"])) return keep_old();

    fs::create_directories(path(copy).parent_path());
    const fs::path fresh = info_path(copy).replace_extension(".new"),
                   aside = info_path(copy).replace_extension(".old");
    client.download(newest["hash"], fresh);
    if (old) {
        // Move it away before looking a last time, in case a program is saving it right now.
        fs::rename(path(*old), aside);
        if ((*old)["hash"] != sha256_of_file(aside)) {
            fs::rename(aside, path(*old));
            fs::remove(fresh);
            return keep_old();
        }
    }
    fs::rename(fresh, path(copy));
    save(copy);
    fs::remove(aside);
    return copy;
}

json Workspace::create(const std::string& data, const json& item, const std::string& name,
                       const std::string& role, bool usual) {
    const FileLock lock(folder_ / "lock");
    json copy{{"data", data},
              {"item", item["id"]},
              {"citekey", item["citekey"]},
              {"file", new_id()},
              {"name", name},
              {"role", role},
              {"usual", usual ? json::array({role}) : json::array()},
              {"base", json::array()},
              {"hash", ""}};
    fs::create_directories(path(copy).parent_path());
    write_file(path(copy), "");
    save(copy);
    return copy;
}

void Workspace::replace(json& copy, const json& base, const std::string& content) {
    const FileLock lock(folder_ / "lock");
    if (changed(copy)) throw Error("conflict", path(copy).string() + " has changes; run: bibterm sync");
    copy["base"] = base;
    copy["hash"] = "";  // differs from any content, so it counts as changed until it is uploaded
    save(copy);
    write_file(path(copy), content);
}

bool Workspace::upload(Client& client, json& copy) {
    const FileLock lock(folder_ / "lock");
    const std::string hash = client.upload(path(copy)), id = copy["file"];
    json item, version;
    if (copy["base"].empty()) {
        item = client.call(
            "file.add",
            {{"item", copy["item"]},
             {"file", {{"id", id}, {"hash", hash}, {"name", copy["name"]}, {"role", copy["role"]}}}});
    } else {
        const json result = client.call(
            "file.commit", {{"item", copy["item"]}, {"file", id}, {"hash", hash}, {"parents", copy["base"]}});
        item = result["item"];
        version = result["version"];
    }
    for (auto& file : item["files"]) {
        if (file["id"] != id) continue;
        // If the content was changed again in the meantime, it still counts as changed: the hash is the
        // uploaded one.
        copy["base"] = {version.is_null() ? file["versions"][0]["id"] : version};
        copy["hash"] = version.is_null() ? file["versions"][0]["hash"] : json(hash);
        save(copy);
        return current_versions(file).size() > 1;
    }
    throw Error("not_found", "the file is no longer in the item");
}

void Workspace::remove(const json& copy) {
    const FileLock lock(folder_ / "lock");
    if (changed(copy)) return;
    fs::remove(path(copy));
    fs::remove(path(copy).parent_path());
    fs::remove(info_path(copy));
}

void Workspace::remove_all(const std::string& data) {
    const FileLock lock(folder_ / "lock");
    if (is_slug(data)) fs::remove_all(folder_ / data);
}

}  // namespace bt
