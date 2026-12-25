#include "engine/openalex.hpp"

#include <algorithm>
#include <map>

#include "core/bibtex.hpp"
#include "core/csl.hpp"
#include "core/fold.hpp"
#include "engine/lookup.hpp"

namespace bt {
namespace {

const std::string kDoi = "https://doi.org/";

// Any value may be null.
std::string text_at(const json& object, const char* name) {
    const json value = object.is_object() ? object.value(name, json()) : json();
    return value.is_string() ? value.get<std::string>() : "";
}
json part(const json& object, const char* name) {
    const json value = object.is_object() ? object.value(name, json()) : json();
    return value.is_null() ? json::object() : value;
}

// Abstracts come as {"word": [positions]}.
std::string abstract_of(const json& work) {
    const json index = part(work, "abstract_inverted_index");
    std::map<int, std::string> words;
    for (auto& [word, positions] : index.items())
        for (const int position : positions) words[position] = word;
    std::string out;
    for (auto& [position, word] : words) out += (out.empty() ? "" : " ") + word;
    return out;
}

// Brings a work into the form of the other services, which from_csl understands.
json record_of(const json& work) {
    static const std::map<std::string, std::string> types{
        {"article", "article-journal"},           {"letter", "article-journal"},
        {"editorial", "article-journal"},         {"software-paper", "article-journal"},
        {"conference-paper", "paper-conference"}, {"conference-abstract", "paper-conference"}};
    const json journal = part(part(work, "primary_location"), "source"), biblio = part(work, "biblio");
    std::string type = text_at(work, "type");
    if (const auto known = types.find(type); known != types.end()) type = known->second;
    if (type == "article-journal" && text_at(journal, "type") == "conference") type = "paper-conference";
    json csl{{"type", type},
             {"title", text_at(work, "title")},
             {"abstract", abstract_of(work)},
             {"volume", text_at(biblio, "volume")},
             {"issue", text_at(biblio, "issue")},
             {"author", json::array()}};
    if (text_at(journal, "type") != "repository") csl["container-title"] = text_at(journal, "display_name");
    const std::string first = text_at(biblio, "first_page"), last = text_at(biblio, "last_page");
    csl["page"] = first + (last.empty() || last == first ? "" : "-" + last);
    if (const std::string doi = text_at(work, "doi"); doi.starts_with(kDoi))
        csl["DOI"] = doi.substr(kDoi.size());
    else
        csl["URL"] = text_at(part(work, "primary_location"), "landing_page_url");
    for (auto& authorship : part(work, "authorships")) {
        const std::string name = family_first(text_at(part(authorship, "author"), "display_name"));
        const size_t comma = name.find(", ");
        csl["author"].push_back(
            comma == name.npos ? json{{"literal", name}}
                               : json{{"family", name.substr(0, comma)}, {"given", name.substr(comma + 2)}});
    }
    json record = from_csl(csl);
    json& fields = record["fields"];
    if (const std::string date = text_at(work, "publication_date"); !date.empty()) fields["date"] = date;
    // A published paper may also be on arXiv. This tells that it is the same as a preprint in the library.
    for (auto& location : part(work, "locations"))
        if (const std::string place = text_at(location, "landing_page_url");
            !fields.contains("eprint") && place.find("arxiv.org/abs/") != place.npos)
            if (const auto id = Lookup::recognize(place)) {
                fields["eprint"] = id->substr(id->rfind("arxiv.") + 6);
                fields["archiveprefix"] = "arXiv";
            }
    return record;
}

// "https://openalex.org/W5" -> "W5"
std::string id_of(const json& work) {
    const std::string id = text_at(work, "id");
    return id.substr(id.rfind('/') + 1);
}

// Commas and other signs have a meaning in their filters.
std::string words_only(const std::string& text) {
    std::string out;
    for (char c : text) {
        const auto u = static_cast<unsigned char>(c);
        out += u >= 0x80 || std::isalnum(u) || c == '-' ? c : ' ';
    }
    return out;
}

std::vector<std::string> families(const json& record) {
    std::vector<std::string> out;
    const json authors = record["fields"].value("author", json::array());
    for (const std::string name : authors.is_array() ? authors : json::array())
        out.push_back(fold(name.substr(0, name.find(','))));
    return out;
}

// Is the first author of the item among those of the work? Theirs can be in another order.
bool same_author(const json& item, const json& record) {
    const auto ours = families(item), theirs = families(record);
    return ours.empty() || std::ranges::find(theirs, ours[0]) != theirs.end();
}

}  // namespace

OpenAlex::OpenAlex(Fetch fetch, const std::string& key, const std::string& url)
    : fetch_(std::move(fetch)), url_((url.empty() ? "https://api.openalex.org" : url) + "/works") {
    if (!key.empty()) headers_.emplace("Authorization", "Bearer " + key);
}

json OpenAlex::get(const std::string& path) {
    const Response response = fetch_(url_ + path, headers_);
    if (response.status == 404) return nullptr;
    if (response.status == 401 || response.status == 403)
        throw Error("invalid", "OpenAlex does not accept the key in OPENALEX_API_KEY");
    if (response.status == 429)
        throw Error("failed", headers_.empty()
                                  ? "OpenAlex allows no more requests without a key today; a free one from "
                                    "openalex.org/settings/api-key goes into OPENALEX_API_KEY"
                                  : "OpenAlex allows no more requests with this key today");
    const json answer = json::parse(response.body, nullptr, false);
    if (response.status == 0 || response.status >= 500 || !answer.is_object())
        throw Error("failed", "OpenAlex does not answer; try again later");
    if (response.status != 200) throw Error("failed", "OpenAlex says: " + text_at(answer, "message"));
    return answer;
}

std::string OpenAlex::find(const json& item) {
    const json& fields = item["fields"];
    std::vector<std::string> ids;
    if (const std::string doi = text_at(fields, "doi"); !doi.empty()) ids.push_back("doi:" + doi);
    if (const std::string eprint = text_at(fields, "eprint"); !eprint.empty())
        if (const auto arxiv = Lookup::recognize(eprint)) ids.push_back("doi:" + *arxiv);
    if (const std::string pmid = text_at(fields, "pmid"); !pmid.empty()) ids.push_back("pmid:" + pmid);
    for (auto& id : ids)
        if (const json work = get("/" + url_encoded(id) + "?select=id"); !work.is_null()) return id_of(work);

    // By title, if it is nearly the same, and the year and the author fit. Of several, the most cited one is
    // the published version.
    const std::string title = text_at(fields, "title"), year = text_at(fields, "date").substr(0, 4);
    std::string best;
    int most = -1;
    if (weight(fold(title)) >= 12) {
        const json found =
            get("?per_page=25&select=id,title,publication_date,authorships,cited_by_count"
                "&filter=title.search:" +
                url_encoded(words_only(title.substr(0, 300))));
        for (auto& work : part(found, "results")) {
            const json record = record_of(work);
            const std::string theirs = text_at(record["fields"], "date").substr(0, 4);
            const bool same_year = year.empty() || theirs.empty() ||
                                   std::abs(std::atoi(year.c_str()) - std::atoi(theirs.c_str())) < 2;
            if (same_year && same_author(item, record) && work.value("cited_by_count", 0) > most &&
                similarity(fold(title), fold(text_at(record["fields"], "title"))) > 0.9) {
                best = id_of(work);
                most = work.value("cited_by_count", 0);
            }
        }
    }
    if (!best.empty()) return best;
    throw Error("not_found", "OpenAlex does not know this work");
}

// OpenAlex cannot do this, so it is done with the newest ones.
json OpenAlex::sorted_here(const std::string& id, json wanted, const std::string& column) {
    const bool descending = wanted["sort"].get<std::string>().starts_with('-');
    wanted["sort"] = "-date";
    wanted["limit"] = 100;
    wanted.erase("cursor");
    json out;
    std::vector<std::pair<std::string, json>> works;
    for (int page = 0; page < 10 && (page == 0 || out.contains("cursor")); ++page) {
        if (page > 0) wanted["cursor"] = out["cursor"];
        out = citations(id, wanted);
        for (auto& work : out["works"]) {
            const json& fields = work["record"]["fields"];
            std::string words;
            if (column == "author")
                for (const std::string name : fields.value("author", json::array())) words += name + " ";
            else
                words = fields.value("journal", fields.value("booktitle", ""));
            works.emplace_back(sort_key(words), work);
        }
    }
    std::ranges::stable_sort(works, [&](auto& a, auto& b) {
        if (a.first.empty() || b.first.empty())
            return !a.first.empty() && b.first.empty();  // these come last
        return descending ? a.first > b.first : a.first < b.first;
    });
    out["partial"] = out.contains("cursor");
    out.erase("cursor");
    out["works"] = json::array();
    for (auto& [key, work] : works) out["works"].push_back(work);
    return out;
}

json OpenAlex::citations(const std::string& id, const json& wanted) {
    const std::string direction = wanted.value("direction", "citing"), query = wanted.value("query", ""),
                      sort = wanted.value("sort", "-date"), cursor = wanted.value("cursor", "*"),
                      column = sort.substr(sort.starts_with('-'));
    if (direction != "citing" && direction != "cited")
        throw Error("invalid", "unknown direction: " + direction);
    static const std::map<std::string, std::string> columns{
        {"date", "publication_date"}, {"cited", "cited_by_count"}, {"title", "display_name"}};
    if (column == "author" || column == "journal") return sorted_here(id, wanted, column);
    if (!columns.contains(column)) throw Error("invalid", "cannot sort by " + column);
    const int limit = std::clamp(wanted.value("limit", 100), 1, 100);
    const json answer =
        get("?filter=" + std::string(direction == "citing" ? "cites:" : "cited_by:") + id +
            (query.empty() ? "" : ",title_and_abstract.search:" + url_encoded(words_only(query))) +
            "&sort=" + columns.at(column) + (sort.starts_with('-') ? ":desc" : ":asc") +
            "&per_page=" + std::to_string(limit) + "&cursor=" + url_encoded(cursor) +
            "&select=id,doi,title,publication_date,type,authorships,primary_location,locations,biblio,"
            "cited_by_count,abstract_inverted_index");
    json out{{"total", part(answer, "meta").value("count", 0)}, {"works", json::array()}};
    for (auto& work : part(answer, "results")) {
        const json record = record_of(work);
        out["works"].push_back({{"id", record["fields"].value("doi", "")},
                                {"openalex", id_of(work)},
                                {"record", record},
                                {"cited", work.value("cited_by_count", 0)}});
    }
    if (const std::string next = text_at(part(answer, "meta"), "next_cursor");
        !next.empty() && out["works"].size() == static_cast<size_t>(limit))
        out["cursor"] = next;
    return out;
}

}  // namespace bt
