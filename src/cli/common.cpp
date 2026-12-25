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

static std::string styled(const std::string& s, const char* codes) {
    return isatty(1) && !s.empty() ? std::string("\033[") + codes + "m" + s + "\033[0m" : s;
}

std::string bold(const std::string& s) { return styled(s, "1"); }

std::string colored(const Headline& head) {
    std::string out = bold(head.title);
    for (auto& [part, codes] : {std::pair{head.year, "36"}, {head.authors, "3;32"}, {head.type, "35"}})
        if (!part.empty()) out += " · " + styled(part, codes);
    return out;
}

static std::string field(const json& item, const char* name) {
    return plain(item["fields"].value(name, json()));
}

void print_item_line(const json& item) {
    std::cout << colored(headline(item)) << "  " << styled(item["citekey"], "2")
              << (item["files"].empty() ? "" : "  [" + std::to_string(item["files"].size()) + " files]")
              << "\n";
}

void print_item(const json& item) {
    std::cout << colored(headline(item)) << "\n";
    auto line = [](const std::string& name, const std::string& value) {
        if (!value.empty())
            std::cout << "  " << name << std::string(name.size() < 14 ? 14 - name.size() : 1, ' ') << value
                      << "\n";
    };
    for (auto name : {"title", "date", "author"}) line(name, field(item, name));
    line("type", plain(item["type"]));
    line("key", plain(item["citekey"]) + (item.value("trashed", false) ? "  (in the trash)" : ""));
    line("id", plain(item["id"]));
    for (auto& [name, value] : item["fields"].items())
        if (name != "title" && name != "author" && name != "date") line(name, plain(value));
    line("tags", plain(item["tags"]));
    if (!item["collections"].empty()) {
        const json tree = engine().call("collection.tree", {{"library", item["library"]}});
        for (auto& c : tree)
            for (auto& id : item["collections"])
                if (c["id"] == id) line("collection", plain(c["path"]));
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

void edit(const std::string& kind, const std::string& ref, const Strings& assignments) {
    const json record = engine().call("record.get", {{"kind", kind}, {"id", ref}});
    const json saved = engine().call(
        "record.edit",
        {{"kind", kind}, {"id", record["id"]}, {"changes", changes_to(kind, record, assignments)}});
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
