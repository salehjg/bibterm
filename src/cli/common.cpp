#include "cli/common.hpp"

#include <unistd.h>

#include "core/versions.hpp"

namespace bt {

static std::unique_ptr<Client> client;

Client& engine() {
    if (!client) {
        json connection = saved_connection();
        if (!data_option.empty()) connection["data"] = data_option;
        client = std::make_unique<Client>(connection);
    }
    return *client;
}

void disconnect() { client.reset(); }

// ---------- Output ----------

std::string plain(const json& value) {
    if (value.is_string()) return value;
    if (!value.is_array()) return value.is_null() ? "" : text(value);
    std::string out;
    for (auto& part : value) out += (out.empty() ? "" : "; ") + plain(part);
    return out;
}

std::string bold(const std::string& s) { return isatty(1) ? "\033[1m" + s + "\033[0m" : s; }

static std::string field(const json& item, const char* name) {
    return plain(item["fields"].value(name, json()));
}

std::string size_text(const json& version) {
    return std::to_string((version["size"].get<uint64_t>() + 1023) / 1024) + " KB";
}

void print_item_line(const json& item) {
    std::string who;
    const json authors = item["fields"].value("author", json::array());
    if (authors.is_array() && !authors.empty()) {
        who = plain(authors[0]).substr(0, plain(authors[0]).find(','));
        if (authors.size() > 1) who += " et al.";
    }
    const std::string year = field(item, "date").substr(0, 4);
    std::cout << bold(item["citekey"]) << "  " << (who.empty() ? "" : who + " ")
              << (year.empty() ? "" : "(" + year + ") ") << field(item, "title")
              << (item["files"].empty() ? "" : "  [" + std::to_string(item["files"].size()) + " files]")
              << "\n";
}

static std::string collection_path(const json& collections, const std::string& id) {
    for (auto& c : collections)
        if (c["id"] == id)
            return (c.contains("parent") ? collection_path(collections, c["parent"]) + "/" : "") +
                   plain(c["name"]);
    return id;
}

void print_item(const json& item) {
    std::cout << bold(item["citekey"]) << "  " << plain(item["type"]) << "  " << plain(item["id"])
              << (item.value("trashed", false) ? "  (in the trash)" : "") << "\n";
    auto line = [](const std::string& name, const std::string& value) {
        if (!value.empty())
            std::cout << "  " << name << std::string(name.size() < 14 ? 14 - name.size() : 1, ' ') << value
                      << "\n";
    };
    for (auto name : {"title", "author", "date"}) line(name, field(item, name));
    for (auto& [name, value] : item["fields"].items())
        if (name != "title" && name != "author" && name != "date") line(name, plain(value));
    line("tags", plain(item["tags"]));
    if (!item["collections"].empty()) {
        const json all = engine().call("record.list", {{"kind", "collection"}});
        for (auto& id : item["collections"]) line("collection", collection_path(all, id));
    }
    for (auto& file : item["files"]) {
        const auto current = current_versions(file);
        line(file["role"] == "main" ? "file" : plain(file["role"]),
             plain(file["name"]) + "  (" + size_text(current.back()) + ")" +
                 (current.size() > 1 ? "  CONFLICT, see: bibterm versions " + plain(item["citekey"]) : ""));
    }
}

bool readable(const json& value) {
    if (as_json) std::cout << value.dump(2, ' ', false, json::error_handler_t::replace) << "\n";
    return !as_json;
}

// ---------- Input ----------

static bool is_list(const std::string& name) {
    return name == "author" || name == "editor" || name == "fields" || name == "aliases";
}

static Strings split(const std::string& s, const std::string& separator) {
    Strings out;
    for (size_t start = 0; start <= s.size();) {
        const size_t end = std::min(s.find(separator, start), s.size());
        if (end > start) out.push_back(s.substr(start, end - start));
        start = end + separator.size();
    }
    return out;
}

// "name=value". People are separated by " and ", other lists by commas. An empty value removes the field.
std::pair<std::string, json> assignment(const std::string& s) {
    const size_t at = s.find('=');
    if (at == s.npos || at == 0) throw Error("invalid", "expected NAME=VALUE: " + s);
    const std::string name = s.substr(0, at), value = s.substr(at + 1);
    if (value.empty()) return {name, nullptr};
    if (is_list(name)) return {name, split(value, name == "author" || name == "editor" ? " and " : ",")};
    return {name, value};
}

std::string joined(const Strings& words) {
    std::string out;
    for (auto& word : words) out += word + " ";
    return out;
}

json item_record(const std::string& ref) {
    return engine().call("record.get", {{"kind", "item"}, {"id", ref}});
}

std::string library_id(const std::string& ref) {
    for (auto& library : engine().call("record.list", {{"kind", "library"}}))
        if (library["id"] == ref || library["name"] == ref) return library["id"];
    throw Error("not_found", "there is no library " + ref);
}

std::string collection_id(const std::string& library, const std::string& path, bool create) {
    return engine().call("collection.find", {{"library", library}, {"path", path}, {"create", create}})["id"];
}

bool confirmed(const std::string& question) {
    if (!isatty(0)) return false;
    std::cerr << question << " [y/N] ";
    std::string answer;
    std::getline(std::cin, answer);
    return answer == "y" || answer == "yes";
}

json uploaded(const std::string& file, const char* role) {
    return {{"hash", engine().upload(file)}, {"name", fs::path(file).filename().string()}, {"role", role}};
}

bool is_item_property(const std::string& name) {
    return name == "type" || name == "citekey" || name == "library";
}

void edit(const std::string& kind, const std::string& ref, const Strings& assignments) {
    const json record = engine().call("record.get", {{"kind", kind}, {"id", ref}});
    json changes = json::array();
    for (auto& a : assignments) {
        auto [name, value] = assignment(a);
        const auto path =
            json::json_pointer() / (kind == "item" && !is_item_property(name) ? "fields" : name);
        const auto full = kind == "item" && !is_item_property(name) ? path / name : path;
        changes.push_back({{"path", full.to_string()},
                           {"old", record.contains(full) ? record[full] : json()},
                           {"new", value}});
    }
    const json saved =
        engine().call("record.edit", {{"kind", kind}, {"id", record["id"]}, {"changes", changes}});
    if (readable(saved) && kind == "item") print_item(saved);
}

void edit_list(const std::string& ref, const std::string& path, const json& add, const json& remove) {
    json changes = json::array();
    for (auto& value : add) changes.push_back({{"path", path}, {"add", value}});
    for (auto& value : remove) changes.push_back({{"path", path}, {"remove", value}});
    const json saved = engine().call("record.edit", {{"kind", "item"}, {"id", ref}, {"changes", changes}});
    if (readable(saved)) print_item(saved);
}

}  // namespace bt
