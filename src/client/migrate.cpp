#include "client/migrate.hpp"

#include <algorithm>
#include <fstream>
#include <set>

namespace bt {

std::string lasting_id(const std::string& origin) { return sha256(origin).substr(0, 16); }

static json send_file(Client& client, const Migration::File& file) {
    // A note has no file yet, but uploads are read from files.
    struct Temporary {
        fs::path path = fs::temp_directory_path() / ("bibterm-" + new_id());
        ~Temporary() {
            std::error_code ignored;
            fs::remove(path, ignored);
        }
    } note;
    if (file.path.empty()) std::ofstream(note.path, std::ios::binary) << file.text;
    const fs::path& path = file.path.empty() ? note.path : file.path;
    std::string hash = sha256_of_file(path);
    if (!client.call("blob.missing", {{"hashes", {hash}}}).empty()) hash = client.upload(path);
    return {{"hash", hash}, {"name", file.name}, {"role", file.role}};
}

json take_over(Client& client, const Migration& migration,
               const std::function<void(size_t done, size_t all)>& progress) {
    std::set<std::string> known;
    auto create = [&](const char* kind, const std::vector<json>& records) {
        std::set<std::string> there;
        const json present = client.call("record.list", {{"kind", kind}});
        for (auto& record : present) there.insert(record["id"]);
        int64_t created = 0;
        for (auto& record : records) {
            if (there.contains(record["id"])) continue;
            client.call("record.create", {{"kind", kind}, {"record", record}});
            ++created;
        }
        return created;
    };
    create("library", migration.libraries);
    create("type", migration.types);
    json out{{"items", 0}, {"files", 0}, {"notes", 0}, {"known", 0}, {"remarks", migration.remarks}};
    out["collections"] = create("collection", migration.collections);
    const json present = client.call("record.list", {{"kind", "item"}});
    for (auto& item : present) known.insert(item["id"]);

    auto count = [&](const char* name) { out[name] = out[name].get<int64_t>() + 1; };
    size_t done = 0;
    for (auto& item : migration.items) {
        progress(done++, migration.items.size());
        if (known.contains(item.record["id"])) {
            count("known");
            continue;
        }
        json files = json::array();
        for (auto& file : item.files) {
            files.push_back(send_file(client, file));
            count(file.role == "note" ? "notes" : "files");
        }
        json request{{"kind", "item"}, {"record", item.record}, {"files", files}};
        try {
            client.call("record.create", request);
        } catch (const Error& e) {
            // Two libraries may use a citation key for different works, and other programs allow more
            // letters.
            if (!item.record.contains("citekey") || (e.code != "conflict" && e.code != "invalid")) throw;
            request["record"].erase("citekey");
            const json saved = client.call("record.create", request);
            out["remarks"].push_back(item.record["citekey"].get<std::string>() +
                                     ": the citation key is now " + saved["citekey"].get<std::string>());
        }
        count("items");
    }
    progress(done, done);
    return out;
}

}  // namespace bt
