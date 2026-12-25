// Files of items: adding, new versions, and conflicts between versions. Contents are never overwritten.

#include <algorithm>

#include "core/versions.hpp"
#include "engine/engine.hpp"

namespace bt {

json& Engine::file_of(json& item, const std::string& id) {
    for (auto& file : item["files"])
        if (file["id"] == id) return file;
    throw Error("not_found", item["citekey"].get<std::string>() + " no longer has this file");
}

// `name`, or "name (2).pdf" if the item already has a file called so.
static std::string free_name(const json& item, const std::string& name) {
    const fs::path path = name;
    for (int n = 1;; ++n) {
        const std::string candidate =
            n == 1 ? name : path.stem().string() + " (" + std::to_string(n) + ")" + path.extension().string();
        if (std::ranges::none_of(item["files"], [&](auto& file) { return file["name"] == candidate; }))
            return candidate;
    }
}

json Engine::new_version(const std::string& file, const std::string& hash, const json& parents) {
    if (!files_.has(hash)) throw Error("not_found", "upload the content first");
    if (!parents.is_array() || !std::ranges::all_of(parents, [](auto& id) { return id.is_string(); }))
        throw Error("invalid", "the parents must be a list of version IDs");
    // The ID follows from the content and its origin, so repeating a request changes nothing.
    return {{"id", sha256(file + parents.dump() + hash).substr(0, 16)},
            {"hash", hash},
            {"size", fs::file_size(files_.path(hash))},
            {"parents", parents},
            {"device", device},
            {"time", now()}};
}

json Engine::file_entry(const json& file) {
    const std::string id = file.value("id", new_id()), name = file.value("name", "");
    if (!is_slug(id)) throw Error("invalid", "not usable as an ID: " + id);
    if (name.empty() || name.find('/') != name.npos) throw Error("invalid", "not a file name: " + name);
    return {{"id", id},
            {"name", name},
            {"role", file.value("role", "main")},
            {"versions", {new_version(id, file.value("hash", ""), json::array())}}};
}

static bool has_main(const json& item) {
    return std::ranges::any_of(item["files"], [](auto& f) { return f["role"] == "main"; });
}

// The item itself, or the one it was merged into: somebody may still have its files open.
json Engine::present(const std::string& ref) {
    json item = get("item", ref);
    while (item.value("trashed", false) && item.contains("merged")) item = get("item", item["merged"]);
    return item;
}

json Engine::merge_items(const std::string& ref, const std::string& other) {
    return write([&] {
        json item = get("item", ref), into = get("item", other);
        if (item["id"] == into["id"]) throw Error("invalid", "this is one and the same item");
        for (const json* one : {&item, &into})
            if (one->value("trashed", false))
                throw Error("invalid", (*one)["citekey"].get<std::string>() + " is in the trash");
        if (item["library"] != into["library"])
            throw Error("invalid", "these items are in different libraries");
        for (auto list : {"tags", "collections"})
            for (auto& entry : item[list])
                if (std::ranges::find(into[list], entry) == into[list].end()) into[list].push_back(entry);
        for (auto& [name, value] : item["fields"].items())
            if (!into["fields"].contains(name)) into["fields"][name] = value;
        for (json file : item["files"]) {
            // The same content need not be there twice, unless it has a history of its own.
            const std::string known = text(into["files"]);
            if (file["versions"].size() == 1 &&
                known.find(file["versions"][0]["hash"].get<std::string>()) != known.npos)
                continue;
            if (file["role"] == "main" && has_main(into)) file["role"] = "attachment";
            file["name"] = free_name(into, file["name"]);
            into["files"].push_back(file);
        }
        into = save("item", into);
        item["trashed"] = true;
        item["merged"] = into["id"];
        item.erase("lookup");
        save("item", item);
        return into;
    });
}

json Engine::add_file(const std::string& ref, const json& file) {
    return write([&] {
        json item = present(ref);
        json entry = file_entry(file);
        for (auto& existing : item["files"])
            if (existing["id"] == entry["id"]) return item;  // repeated after a lost connection
        entry["name"] = free_name(item, entry["name"]);
        item["files"].push_back(entry);
        return save("item", item);
    });
}

json Engine::commit_file(const std::string& ref, const std::string& id, const std::string& hash,
                         const json& parents) {
    return write([&]() -> json {
        json item = present(ref);
        json& file = file_of(item, id);
        const json version = new_version(id, hash, parents);
        auto listed = [](const json& list, const json& value) {
            return std::find(list.begin(), list.end(), value) != list.end();
        };
        for (auto& old : file["versions"])
            if (old["id"] == version["id"]) return {{"item", item}, {"version", old["id"]}};
        const auto current = current_versions(file);
        for (auto& same : current) {
            // The same edit was made elsewhere. Unless this one also settles a conflict, there is nothing to
            // add.
            const bool settles = std::ranges::any_of(
                current, [&](auto& c) { return c["id"] != same["id"] && listed(parents, c["id"]); });
            if (same["hash"] == hash && !settles) return {{"item", item}, {"version", same["id"]}};
        }
        file["versions"].push_back(version);
        return {{"item", save("item", item)}, {"version", version["id"]}};
    });
}

json Engine::edit_file(const std::string& ref, const std::string& id, const json& change) {
    return write([&] {
        json item = get("item", ref);
        json& file = file_of(item, id);
        if (change.value("remove", false)) {
            auto& files = item["files"];
            files.erase(std::find(files.begin(), files.end(), json(file)));
            return save("item", item);
        }
        for (auto name : {"name", "role"})
            if (change.contains(name)) {
                const std::string value = change[name];
                if (value.empty() || value.find('/') != value.npos)
                    throw Error("invalid", std::string("not usable as ") + name + ": " + value);
                if (file[name] != value)
                    file[name] = name == std::string("name") ? free_name(item, value) : value;
            }
        return save("item", item);
    });
}

json Engine::pick_version(const std::string& ref, const std::string& id, const std::string& version) {
    const json item = get("item", ref);
    json copy = item;
    const json& file = file_of(copy, id);
    json parents = json::array();
    std::string hash;
    for (auto& current : current_versions(file)) parents.push_back(current["id"]);
    for (auto& v : file["versions"])
        if (v["id"] == version) hash = v["hash"];
    if (hash.empty()) throw Error("not_found", "there is no version " + version);
    if (parents == json::array({version})) return item;
    return commit_file(ref, id, hash, parents)["item"];  // a new version, so that nothing disappears
}

json Engine::keep_both(const std::string& ref, const std::string& id) {
    return write([&] {
        json item = get("item", ref);
        json& file = file_of(item, id);
        const auto current = current_versions(file);
        if (current.size() < 2) return item;
        const auto kept = lineage(file, current[0]["id"]);
        json added = json::array(), rest = json::array();
        for (size_t i = 1; i < current.size(); ++i) {
            const fs::path name = file["name"].get<std::string>();
            const std::string from =
                current[i]["device"].get<std::string>() + (i > 1 ? " " + std::to_string(i) : "");
            json other = file;
            other["id"] = new_id();
            other["name"] = name.stem().string() + " (" + from + ")" + name.extension().string();
            const auto own = lineage(file, current[i]["id"]);
            other["versions"] = json::array();
            for (auto& v : file["versions"])
                if (own.contains(v["id"])) other["versions"].push_back(v);  // with its history
            added.push_back(other);
        }
        for (auto& v : file["versions"])
            if (kept.contains(v["id"])) rest.push_back(v);
        file["versions"] = rest;
        for (auto& other : added) {
            other["name"] = free_name(item, other["name"]);
            item["files"].push_back(other);
        }
        return save("item", item);
    });
}

json Engine::merge_file(const std::string& ref, const std::string& id) {
    json item = get("item", ref);
    const json& file = file_of(item, id);
    const auto current = current_versions(file);
    if (current.size() < 2) throw Error("invalid", "there is nothing to merge");
    auto content = [&](const json& version) {
        const std::string text = read_file(files_.path(version["hash"]));
        if (text.size() > (8 << 20) || text.find('\0') != text.npos)
            throw Error("invalid", "only text can be merged; choose one version or keep both");
        return text;
    };
    // The newest version that both were made from.
    const auto ours = lineage(file, current[0]["id"]), theirs = lineage(file, current[1]["id"]);
    std::string base;
    for (auto& v : file["versions"])
        if (ours.contains(v["id"]) && theirs.contains(v["id"])) base = content(v);
    auto name = [](const json& v) {
        return v["device"].get<std::string>() + " " + v["time"].get<std::string>();
    };
    const Merged merged =
        merge(base, content(current[0]), content(current[1]), name(current[0]), name(current[1]));
    return {{"text", merged.text},
            {"conflicts", merged.conflicts},
            {"parents", {current[0]["id"], current[1]["id"]}}};
}

}  // namespace bt
