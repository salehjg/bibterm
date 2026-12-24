// Reads a Papis library: a folder for each document, with info.yaml and the files it names.

#include <algorithm>
#include <map>
#include <node.hpp>  // fkYAML
#include <set>

#include "client/migrate.hpp"
#include "core/bibtex.hpp"

namespace bt {
namespace {

std::string plain(const json& value) {
    return value.is_string() ? value.get<std::string>() : value.is_null() ? "" : text(value);
}

json converted(const fkyaml::node& node) {
    if (node.is_mapping()) {
        json out = json::object();
        for (auto& [key, value] : node.map_items()) out[plain(converted(key))] = converted(value);
        return out;
    }
    if (node.is_sequence()) {
        json out = json::array();
        for (auto& value : node) out.push_back(converted(value));
        return out;
    }
    if (node.is_string()) return node.get_value<std::string>();
    if (node.is_integer()) return node.get_value<int64_t>();
    if (node.is_float_number()) return node.get_value<double>();
    if (node.is_boolean()) return node.get_value<bool>();
    return nullptr;
}

json split(const std::string& s, const std::string& separator) {
    json out = json::array();
    for (size_t start = 0; start <= s.size();) {
        const size_t end = std::min(s.find(separator, start), s.size());
        std::string part = s.substr(start, end - start);
        part.erase(0, part.find_first_not_of(' '));
        part.erase(part.find_last_not_of(' ') + 1);
        if (!part.empty()) out.push_back(part);
        start = end + separator.size();
    }
    return out;
}

json people(const json& info, const std::string& role) {
    json out = json::array();
    // Papis itself uses the list if there is one, and the text otherwise.
    const json list = info.value(role + "_list", json::array());
    if (list.is_array())
        for (auto& person : list) {
            if (!person.is_object()) continue;
            const std::string family = plain(person.value("family", json())),
                              given = plain(person.value("given", json()));
            if (!family.empty() || !given.empty())
                out.push_back(family.empty() ? given : given.empty() ? family : family + ", " + given);
        }
    if (out.empty())
        for (auto& name : split(plain(info.value(role, json())), " and ")) out.push_back(family_first(name));
    return out;
}

std::string date(const json& info) {
    const std::string whole = plain(info.value("date", json())), year = plain(info.value("year", json()));
    if (!whole.empty() || year.empty()) return whole;
    static const char* const names[]{"jan", "feb", "mar", "apr", "may", "jun",
                                     "jul", "aug", "sep", "oct", "nov", "dec"};
    const std::string month = lower(plain(info.value("month", json())));
    for (int i = 0; i < 12; ++i)
        if (month.starts_with(names[i]) ||
            (!month.empty() && month.size() < 3 && std::atoi(month.c_str()) == i + 1))
            return year + (i < 9 ? "-0" : "-") + std::to_string(i + 1);
    return year;
}

}  // namespace

Migration read_papis(const fs::path& folder, const std::string& library, const std::vector<json>& types) {
    Migration out;
    out.program = "Papis";
    std::map<std::string, std::string> type_of;  // by BibTeX name
    for (auto& type : types) {
        for (auto& alias : type.value("aliases", json::array())) type_of.emplace(alias, type["id"]);
        if (type.contains("bibtex") && type["bibtex"] != "misc")
            type_of.insert_or_assign(type["bibtex"], type["id"]);
    }
    static const std::map<std::string, std::string> renamed{{"journaltitle", "journal"},
                                                            {"issue", "number"},
                                                            {"eprinttype", "archiveprefix"},
                                                            {"location", "address"}};
    static const std::set<std::string> used{"type", "ref",    "papis_id",    "files",     "notes",
                                            "tags", "author", "author_list", "editor",    "editor_list",
                                            "year", "month",  "date",        "time-added"};

    std::vector<fs::path> documents;
    std::error_code error;
    for (auto entry = fs::recursive_directory_iterator(folder, error);
         entry != fs::recursive_directory_iterator(); ++entry) {
        if (entry->path().filename().string().starts_with('.'))
            entry.disable_recursion_pending();
        else if (entry->path().filename() == "info.yaml")
            documents.push_back(entry->path().parent_path());
    }
    if (error) throw Error("not_found", "cannot read " + folder.string());
    if (documents.empty()) throw Error("not_found", "there is no info.yaml below " + folder.string());
    std::ranges::sort(documents);

    std::map<std::string, std::string> collections;  // by their place in the library
    std::function<std::string(const fs::path&)> collection = [&](const fs::path& place) -> std::string {
        if (place.empty() || place == ".") return "";
        if (auto known = collections.find(place); known != collections.end()) return known->second;
        json record{{"id", lasting_id("papis folder " + library + " " + place.string())},
                    {"name", place.filename()},
                    {"library", library}};
        if (const std::string parent = collection(place.parent_path()); !parent.empty())
            record["parent"] = parent;
        out.collections.push_back(record);
        return collections[place] = record["id"];
    };

    for (auto& document : documents) {
        const fs::path place = document.lexically_relative(folder);
        json info;
        try {
            info = converted(fkyaml::node::deserialize(read_file(document / "info.yaml")));
        } catch (const std::exception&) {
        }
        if (!info.is_object()) {
            out.remarks.push_back("cannot read " + (place / "info.yaml").string());
            continue;
        }
        Migration::Item item;
        json fields = json::object();
        for (auto& [name, value] : info.items()) {
            if (used.contains(name) || value.is_null()) continue;
            const auto known = renamed.find(name);
            std::string ours = known == renamed.end() ? lower(name) : known->second;
            for (char& c : ours)
                if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_' && c != '-') c = '-';
            const bool list =
                value.is_array() && std::ranges::all_of(value, [](auto& v) { return v.is_string(); });
            fields[ours.substr(0, 64)] =
                list ? value : json(plain(value));  // even what is nested stays searchable
        }
        for (auto role : {"author", "editor"})
            if (const json names = people(info, role); !names.empty()) fields[role] = names;
        if (const std::string when = date(info); !when.empty()) fields["date"] = when;
        const std::string type = plain(info.value("type", json())),
                          id = plain(info.value("papis_id", json()));
        const auto known = type_of.find(type);
        item.record = {{"id", lasting_id("papis " + (id.empty() ? place.string() : id))},
                       {"library", library},
                       {"type", known != type_of.end()      ? known->second
                                : fields.contains("eprint") ? "preprint"
                                                            : "other"},
                       {"fields", fields},
                       {"tags", json::array()},
                       {"collections", json::array()}};
        if (known == type_of.end() && !type.empty() && type != "misc")
            item.record["fields"]["entrytype"] = type;
        if (const std::string key = plain(info.value("ref", json())); !key.empty())
            item.record["citekey"] = key;
        const json tags = info.value("tags", json());
        const std::string words = plain(tags);
        for (auto& tag : tags.is_array() ? tags : split(words, words.find(',') == words.npos ? " " : ","))
            item.record["tags"].push_back(plain(tag));
        if (const std::string parent = collection(place.parent_path()); !parent.empty())
            item.record["collections"].push_back(parent);
        if (const std::string added = plain(info.value("time-added", json())); added.size() == 19)
            item.record["created"] = added.substr(0, 10) + "T" + added.substr(11) + "Z";

        auto add = [&](const json& name, const char* role) {
            const fs::path path = document / plain(name);
            if (fs::is_regular_file(path))
                item.files.push_back({path, "", safe_name(path.filename()), role});
            else
                out.remarks.push_back("file is missing: " + (place / plain(name)).string());
        };
        const json files = info.value("files", json::array());
        for (auto& file : files.is_array() ? files : json::array({files}))
            add(file, item.files.empty() ? "main" : "attachment");
        if (const json note = info.value("notes", json()); note.is_string() && note != "") add(note, "note");
        out.items.push_back(std::move(item));
    }
    return out;
}

}  // namespace bt
