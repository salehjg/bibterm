#include "core/csl.hpp"

#include <algorithm>
#include <map>
#include <utility>
#include <vector>

#include "core/bibtex.hpp"

namespace bt {

using Pair = std::pair<std::string, std::string>;

// Names of doi.org services on the left; the first one for a type is used for export.
static const std::vector<Pair> kTypes{{"article-journal", "journal-article"},
                                      {"journal-article", "journal-article"},
                                      {"article-magazine", "journal-article"},
                                      {"article-newspaper", "journal-article"},
                                      {"review", "journal-article"},
                                      {"paper-conference", "conference-paper"},
                                      {"proceedings-article", "conference-paper"},
                                      {"paper-conference", "workshop-paper"},
                                      {"book", "book"},
                                      {"monograph", "book"},
                                      {"edited-book", "book"},
                                      {"reference-book", "book"},
                                      {"chapter", "book-chapter"},
                                      {"book-chapter", "book-chapter"},
                                      {"book-section", "book-chapter"},
                                      {"reference-entry", "book-chapter"},
                                      {"entry-encyclopedia", "book-chapter"},
                                      {"thesis", "thesis"},
                                      {"dissertation", "thesis"},
                                      {"report", "report"},
                                      {"article", "preprint"},
                                      {"posted-content", "preprint"},
                                      {"preprint", "preprint"},
                                      {"dataset", "dataset"},
                                      {"software", "source-code"},
                                      {"webpage", "web-page"},
                                      {"post-weblog", "web-page"},
                                      {"speech", "presentation"},
                                      {"document", "other"}};

static const std::vector<Pair> kFields{{"volume", "volume"},
                                       {"issue", "number"},
                                       {"page", "pages"},
                                       {"publisher", "publisher"},
                                       {"publisher-place", "address"},
                                       {"edition", "edition"},
                                       {"collection-title", "series"},
                                       {"ISSN", "issn"},
                                       {"ISBN", "isbn"},
                                       {"DOI", "doi"},
                                       {"URL", "url"},
                                       {"abstract", "abstract"},
                                       {"language", "language"},
                                       {"number", "number"},
                                       {"version", "version"},
                                       {"chapter-number", "chapter"},
                                       {"note", "note"},
                                       {"keyword", "keywords"}};

std::string without_markup(const std::string& html) {
    static const std::map<std::string, std::string> named{{"amp", "&"},   {"lt", "<"},    {"gt", ">"},
                                                          {"quot", "\""}, {"apos", "'"},  {"nbsp", " "},
                                                          {"ndash", "–"}, {"mdash", "—"}, {"shy", ""}};
    std::string out;
    auto add = [&](const std::string& s) {
        for (char c : s) {
            const bool space = c == ' ' || c == '\n' || c == '\t' || c == '\r';
            if (!space)
                out += c;
            else if (!out.empty() && out.back() != ' ')
                out += ' ';
        }
    };
    for (size_t i = 0; i < html.size(); ++i) {
        const char next = i + 1 < html.size() ? html[i + 1] : ' ';
        if (html[i] == '<' && (std::isalpha(static_cast<unsigned char>(next)) || next == '/')) {
            const size_t end = html.find('>', i);
            if (end != html.npos) {
                const std::string tag = html.substr(i, end - i);
                if (tag.ends_with(":p") || tag == "<p" || tag.starts_with("<br") || tag.ends_with(":title"))
                    add(" ");
                i = end;
                continue;
            }
        }
        if (html[i] == '&') {
            const size_t end = html.find(';', i);
            const std::string name = end == html.npos || end - i > 10 ? "" : html.substr(i + 1, end - i - 1);
            if (auto known = named.find(name); known != named.end()) {
                add(known->second);
                i = end;
                continue;
            }
            if (name.size() > 1 && name[0] == '#') {
                const bool hex = name[1] == 'x' || name[1] == 'X';
                const unsigned long code = std::strtoul(name.c_str() + (hex ? 2 : 1), nullptr, hex ? 16 : 10);
                if (code >= 32 && code < 0x10000 && (code < 0xD800 || code > 0xDFFF)) {
                    char digits[8];
                    std::snprintf(digits, sizeof digits, "\\u%04lx", code);
                    add(json::parse("\"" +
                                    (code == '"' || code == '\\'
                                         ? "\\" + std::string(1, static_cast<char>(code))
                                         : digits) +
                                    "\""));
                    i = end;
                    continue;
                }
            }
        }
        add(std::string(1, html[i]));
    }
    while (out.ends_with(' ')) out.pop_back();
    return out;
}

// Many values may also be a list with one entry, depending on the service. Some markup is escaped twice.
static std::string single(const json& csl, const std::string& name) {
    const json value = csl.value(name, json());
    const json& first = value.is_array() && !value.empty() ? value[0] : value;
    return first.is_string() ? without_markup(without_markup(first)) : first.is_number() ? first.dump() : "";
}

static json people(const json& csl, const char* role) {
    json out = json::array();
    const json list = csl.value(role, json::array());
    if (!list.is_array()) return out;
    for (auto& person : list) {
        if (!person.is_object()) continue;
        std::string family = single(person, "family"), given = single(person, "given");
        const std::string particle = single(person, "non-dropping-particle"),
                          suffix = single(person, "suffix");
        if (!particle.empty()) family = particle + " " + family;
        if (family.empty()) {
            const std::string name =
                person.contains("literal") ? single(person, "literal") : single(person, "name");
            if (!name.empty())
                out.push_back(name.find(' ') == name.npos || name.find(',') != name.npos ? name
                                                                                         : "{" + name + "}");
        } else {
            out.push_back(family + (suffix.empty() ? "" : ", " + suffix) +
                          (given.empty() ? "" : ", " + given));
        }
    }
    return out;
}

static std::string date(const json& csl) {
    for (auto name : {"issued", "published", "published-print", "published-online"}) {
        const json value = csl.value(name, json::object());
        if (!value.is_object() || !value.contains("date-parts") || !value["date-parts"].is_array() ||
            value["date-parts"].empty())
            continue;
        std::string out;
        for (auto& part : value["date-parts"][0]) {
            const std::string number = part.is_string()   ? part.get<std::string>()
                                       : part.is_number() ? part.dump()
                                                          : "";
            if (number.empty()) break;
            out += (out.empty() ? "" : number.size() < 2 ? "-0" : "-") + number;
        }
        if (!out.empty()) return out;
    }
    return "";
}

json from_csl(const json& csl) {
    std::string type = "other";
    for (auto& [theirs, ours] : kTypes)
        if (csl.value("type", json("")) == theirs) {
            type = ours;
            break;
        }
    json fields = json::object();
    for (auto& [theirs, ours] : kFields)
        if (const std::string value = single(csl, theirs); !value.empty() && !fields.contains(ours))
            fields[ours] = value;

    std::string title = single(csl, "title");
    const std::string subtitle = single(csl, "subtitle");
    if (!subtitle.empty() && title.find(subtitle) == title.npos) title += ": " + subtitle;
    fields["title"] = title;
    fields["author"] = people(csl, "author");
    fields["editor"] = people(csl, "editor");
    fields["date"] = date(csl);
    if (fields.contains("doi")) {
        fields["doi"] = lower(fields["doi"]);
        fields.erase("url");  // it only repeats the DOI
    }
    if (const std::string pages = fields.value("pages", "");
        std::count(pages.begin(), pages.end(), '-') == 1 && pages.find("--") == pages.npos)
        fields["pages"] = std::string(pages).replace(pages.find('-'), 1, "--");
    if (std::string abstract = fields.value("abstract", ""); lower(abstract.substr(0, 9)) == "abstract ")
        fields["abstract"] = abstract.substr(9);

    const std::string container = single(csl, "container-title");
    if (!container.empty() && type != "preprint")
        fields[type == "journal-article" ? "journal" : "booktitle"] = container;
    if (type == "book" || type == "report") fields.erase("booktitle");
    auto rename = [&](const char* from, const char* to) {
        if (!fields.contains(from)) return;
        fields[to] = fields[from];
        fields.erase(from);
    };
    if (type == "thesis") rename("publisher", "school");
    if (type == "report") rename("publisher", "institution");
    const std::string doi = fields.value("doi", ""), arxiv = "10.48550/arxiv.";
    if (doi.starts_with(arxiv)) {
        type = "preprint";
        fields["eprint"] = doi.substr(arxiv.size());
        fields["archiveprefix"] = "arXiv";
        fields.erase("publisher");
    }
    for (auto it = fields.begin(); it != fields.end();)
        it = it->empty() || *it == "" ? fields.erase(it) : std::next(it);
    return {{"type", type}, {"fields", fields}};
}

json to_csl(const json& item) {
    const json& fields = item.at("fields");
    json csl{{"id", item.at("citekey")}, {"type", "document"}};
    for (auto& [theirs, ours] : kTypes)
        if (item.at("type") == ours) {
            csl["type"] = theirs;
            break;
        }
    auto text_of = [&](const std::string& name) {
        const json value = fields.value(name, json(""));
        return value.is_string() ? value.get<std::string>() : value.dump();
    };
    for (auto& [theirs, ours] : kFields)
        if (fields.contains(ours) && !(theirs == "number" && item["type"] != "report") &&
            !(theirs == "issue" && item["type"] == "report"))
            csl[theirs] = text_of(ours);
    for (auto& [ours, theirs] : std::vector<Pair>{{"title", "title"},
                                                  {"journal", "container-title"},
                                                  {"booktitle", "container-title"},
                                                  {"school", "publisher"},
                                                  {"institution", "publisher"},
                                                  {"event", "event-title"}})
        if (fields.contains(ours)) csl[theirs] = text_of(ours);
    for (auto role : {"author", "editor"}) {
        const json value = fields.value(role, json::array());
        for (const std::string name : value.is_array() ? value : json::array({value})) {
            const std::string person = family_first(name);
            const size_t comma = person.find(',');
            if (person.starts_with('{') || comma == person.npos) {
                csl[role].push_back(
                    {{"literal", person.starts_with('{') ? person.substr(1, person.size() - 2) : person}});
            } else {
                csl[role].push_back({{"family", person.substr(0, comma)},
                                     {"given", person.substr(std::min(comma + 2, person.size()))}});
            }
        }
    }
    json parts = json::array();
    const std::string when = text_of("date");
    for (size_t at = 0; at < when.size() && parts.size() < 3; at += parts.size() == 1 ? 5 : 3) {
        const int number = std::atoi(when.c_str() + at);
        if (number <= 0) break;
        parts.push_back(number);
    }
    if (!parts.empty()) csl["issued"] = {{"date-parts", json::array({parts})}};
    return csl;
}

}  // namespace bt
