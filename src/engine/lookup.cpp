#include "engine/lookup.hpp"

#include <algorithm>
#include <map>
#include <set>

#include "core/bibtex.hpp"
#include "core/csl.hpp"
#include "core/fold.hpp"

namespace bt {
namespace {

bool digit(char c) { return c >= '0' && c <= '9'; }

void add_new(std::vector<std::string>& list, const std::string& value) {
    if (!value.empty() && std::find(list.begin(), list.end(), value) == list.end()) list.push_back(value);
}

// ---------- IDs in text ----------

// Text around a DOI often sticks to its end: "(10.1000/182)."
std::string trimmed_doi(std::string doi) {
    doi = lower(doi);
    auto cut = [&] {
        while (!doi.empty() && std::string_view(".,;:'*").find(doi.back()) != std::string_view::npos)
            doi.pop_back();
    };
    cut();
    for (auto pair : {"()", "[]", "{}"})
        while (doi.ends_with(pair[1]) &&
               std::count(doi.begin(), doi.end(), pair[0]) < std::count(doi.begin(), doi.end(), pair[1])) {
            doi.pop_back();
            cut();
        }
    return doi;
}

std::vector<std::string> dois_in(const std::string& text) {
    std::vector<std::string> out;
    for (size_t at = 0; (at = text.find("10.", at)) != text.npos; at += 3) {
        size_t slash = at + 3;
        while (slash < text.size() && digit(text[slash])) ++slash;
        if (slash - at < 7 || slash - at > 12 || slash >= text.size() || text[slash] != '/') continue;
        size_t end = slash + 1;
        while (end < text.size() && static_cast<unsigned char>(text[end]) > ' ' &&
               std::string_view("\"<>").find(text[end]) == std::string_view::npos)
            ++end;
        if (end > slash + 1) add_new(out, trimmed_doi(text.substr(at, end - at)));
    }
    return out;
}

// "2101.00001" or "hep-th/9901001" at the start of the text, without a version such as v2.
std::string arxiv_at(const std::string& text) {
    size_t i = 0;
    while (i < text.size() && digit(text[i])) ++i;
    if (i == 4 && text[i] == '.') {
        size_t end = i + 1;
        while (end < text.size() && digit(text[end])) ++end;
        return end - i == 5 || end - i == 6 ? text.substr(0, end) : "";
    }
    const size_t slash = text.find('/');
    if (i > 0 || slash == text.npos || slash < 3 || slash > 20 ||
        text.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ-.") != slash)
        return "";
    size_t end = slash + 1;
    while (end < text.size() && digit(text[end])) ++end;
    return end - slash == 8 ? text.substr(0, end) : "";
}

const std::string kArxiv = "10.48550/arxiv.";

std::string arxiv_in(const std::string& text) {
    for (size_t at = 0; (at = text.find("arXiv:", at)) != text.npos;) {
        at += 6;
        while (at < text.size() && text[at] == ' ') ++at;
        if (const std::string id = arxiv_at(text.substr(at, 40)); !id.empty()) return kArxiv + lower(id);
    }
    return "";
}

// Digits only and with 13 of them, or empty if the check digit is wrong.
std::string checked_isbn(const std::string& text) {
    std::string digits;
    for (char c : text)
        if (digit(c) || ((c == 'X' || c == 'x') && digits.size() == 9))
            digits += c == 'x' ? 'X' : c;
        else if (c != '-' && c != ' ')
            return "";
    int sum = 0;
    if (digits.size() == 10) {
        for (int i = 0; i < 10; ++i)
            sum += (10 - i) *
                   (digits[static_cast<size_t>(i)] == 'X' ? 10 : digits[static_cast<size_t>(i)] - '0');
        if (sum % 11 != 0) return "";
        digits = "978" + digits.substr(0, 9);
        sum = 0;
        for (size_t i = 0; i < 12; ++i) sum += (digits[i] - '0') * (i % 2 ? 3 : 1);
        return digits + static_cast<char>('0' + (10 - sum % 10) % 10);
    }
    if (digits.size() != 13 || !(digits.starts_with("978") || digits.starts_with("979"))) return "";
    for (size_t i = 0; i < 13; ++i) sum += (digits[i] - '0') * (i % 2 ? 3 : 1);
    return sum % 10 == 0 ? digits : "";
}

// Only numbers that are labelled "ISBN" count.
std::vector<std::string> isbns_in(const std::string& text) {
    std::vector<std::string> out;
    for (size_t at = 0; (at = text.find("ISBN", at)) != text.npos;) {
        at += 4;
        // "ISBN-13: 978-...", "ISBN 978-... (hardback)", "ISBN (eBook) 978-..."
        for (size_t start = at; start < std::min(at + 30, text.size()); ++start) {
            if (!digit(text[start])) continue;
            size_t end = start;
            while (end < text.size() && end < start + 20 &&
                   (digit(text[end]) || std::string_view("- xX").find(text[end]) != std::string_view::npos))
                ++end;
            std::string isbn;
            for (size_t length = end - start; length >= 10 && isbn.empty(); --length)
                isbn = checked_isbn(text.substr(start, length));
            if (!isbn.empty()) {
                add_new(out, isbn);
                break;
            }
            while (start < text.size() && digit(text[start])) ++start;
        }
    }
    return out;
}

// ---------- Comparing ----------

}  // namespace

double similarity(const std::string& a, const std::string& b) {
    if (a.empty() || b.empty() || a.size() > 1000 || b.size() > 1000) return 0;
    std::vector<int> row(b.size() + 1);
    for (char c : a)
        for (size_t j = 0, diagonal = 0; j < b.size(); ++j) {
            const int above = row[j + 1];
            row[j + 1] = b[j] == c ? static_cast<int>(diagonal) + 1 : std::max(row[j], above);
            diagonal = static_cast<size_t>(above);
        }
    return 2.0 * row.back() / static_cast<double>(a.size() + b.size());
}

namespace {

constexpr int kBook = 50;         // pages
constexpr size_t kTooShort = 12;  // a title of so few letters could be there by chance
constexpr size_t kTooLong = 300;  // a paragraph; searching for it takes the services long and finds nothing

// Fills in how well the record fits the document.
void compare(Found& found, const Clues& clues) {
    const json& fields = found.record["fields"];
    size_t named = 0, all = 0;
    for (const std::string author : fields.value("author", json::array())) {
        const std::string family = fold(author.substr(0, author.find(',')));
        if (weight(family) < 3) continue;
        ++all;
        named += clues.front.find(family) != std::string::npos;
    }
    if (all) found.authors = static_cast<double>(named) / static_cast<double>(all);

    // The full title, or without a subtitle, which is often printed elsewhere.
    const std::string full = fields.value("title", "");
    std::string everything;
    std::vector<double> sizes;
    for (auto& line : clues.lines) {
        everything += line.folded;
        sizes.resize(everything.size(), line.size);
    }
    for (const std::string& wanted : {full, full.substr(0, full.find(": "))}) {
        const std::string title = fold(wanted);
        if (weight(title) < kTooShort) continue;
        const size_t first = everything.find(title);
        for (size_t at = first; at != everything.npos; at = everything.find(title, at + 1)) {
            double sum = 0;
            for (size_t i = at; i < at + title.size(); ++i) sum += sizes[i];
            found.size = std::max(found.size,
                                  sum / static_cast<double>(title.size()) / std::max(clues.usual_size, 1.0));
        }
        if (first != everything.npos) {
            found.title = 1;
            // At the very top a title may be as small as the text, but small print is a citation there, too.
            if (first < 900 && found.size >= 0.9) found.size = std::max(found.size, 1.1);
            return;
        }
        // Small differences: accents, symbols, a missing word.
        for (auto& candidate : clues.titles)
            found.title = std::max(found.title, similarity(title, fold(candidate)));
        found.size = found.title > 0.9 ? 1.2 : 0;
    }
}

bool prominent(const Found& f) { return f.title == 1 && f.size >= 1.05; }
bool named(const Found& f) { return f.authors >= 0.5; }
bool printed(const Found& f, const Clues& clues) {
    return clues.first_page.find(fold(f.id)) != std::string::npos;
}
// The front of an edited book names its chapters, too.
bool only_part(const Found& f, const Clues& clues) {
    return clues.pages >= kBook && f.record["type"] == "book-chapter";
}
// Good enough to ask about.
bool plausible(const Found& f, const Clues& clues) {
    return printed(f, clues) || (f.title >= 0.5 && named(f)) ||
           (f.title >= 0.6 && weight(fold(f.record["fields"].value("title", ""))) >= 20);
}
// Close enough for an ID printed in the document. The exact title in small print is a citation, even if the
// authors match, because many cite their own work. In normal print on page 1 it is a translated title.
bool acceptable(const Found& f, const Clues& clues) {
    if (only_part(f, clues)) return false;
    if (prominent(f)) return true;
    if (!named(f)) return false;
    return f.title < 1 ? f.title > 0.9 : f.size >= 0.95 && printed(f, clues);
}

}  // namespace

Clues collect_clues(const json& document) {
    Clues clues;
    struct Printed {
        size_t page;
        double size;
        std::string text;
    };
    std::vector<Printed> lines;
    std::string text, links, joined;
    // A title can be on the first two pages, and in a book after the cover and the half title.
    clues.pages = document[0].value("pages", 0);
    const size_t title_pages = clues.pages >= kBook ? 6 : 2;
    for (size_t p = 1; p < document.size(); ++p) {
        std::string page;
        for (auto& block : document[p].at("blocks"))
            for (auto& line : block) {
                const std::string s = line.at("text");
                page += s + "\n";
                if (p <= title_pages && !line.contains("turned") && !s.starts_with("arXiv:"))
                    lines.push_back({p, line.at("size"), s});
            }
        for (auto& link : document[p].at("links")) links += link.at("uri").get<std::string>() + " ";
        if (p == 1) clues.first_page = fold(page);
        text += page;
    }
    clues.front = fold(text);
    clues.opening = text.substr(0, 200);
    for (size_t at = 0; (at = links.find("%2F", at)) != links.npos;) links.replace(at, 3, "/");

    const json info = document[0].value("info", json::object());
    std::string info_title = without_markup(info.value("Title", ""));
    if (info_title.starts_with("Microsoft Word - ")) info_title.erase(0, 17);
    std::string metadata;
    for (auto& [name, value] : info.items()) metadata += value.get<std::string>() + " ";
    std::string xmp = document[0].value("xmp", "");
    std::ranges::replace_if(xmp, [](char c) { return c == '<' || c == '>' || c == '"'; }, ' ');

    // A DOI at the end of a line may go on in the next one.
    for (size_t at = 0, end; (end = text.find('\n', at)) != text.npos; at = end + 1) {
        const std::string line = text.substr(at, end - at);
        joined += line;
        const size_t start = line.rfind("10.");
        if (start == line.npos || line.find(' ', start) != line.npos) joined += "\n";
    }
    add_new(clues.dois, arxiv_in(text.substr(0, 20'000)));
    for (auto& source : {metadata + " " + xmp, text, links, joined})
        for (auto& doi : dois_in(source)) add_new(clues.dois, doi);
    clues.isbns = isbns_in(text);

    // The usual size is that of most letters.
    std::map<double, size_t> letters;
    size_t total = 0, below = 0;
    for (auto& line : lines) {
        clues.lines.push_back({line.size, fold(line.text)});
        letters[line.size] += line.text.size();
        total += line.text.size();
    }
    for (auto& [size, count] : letters)
        if ((below += count) * 2 >= total) {
            clues.usual_size = size;
            break;
        }
    // Lines of the same size that follow each other are one title candidate; the largest of page 1 come
    // first.
    std::vector<Printed> groups;
    for (auto& line : lines)
        if (!groups.empty() && groups.back().page == line.page &&
            std::abs(groups.back().size - line.size) < std::max(0.6, 0.05 * line.size))
            groups.back().text += " " + line.text;
        else
            groups.push_back(line);
    std::erase_if(groups, [&](auto& g) {
        const size_t size = weight(fold(g.text));
        return size < kTooShort || size > 400 || g.size < clues.usual_size;
    });
    std::ranges::stable_sort(
        groups, [](auto& a, auto& b) { return a.page != b.page ? a.page < b.page : a.size > b.size; });
    for (size_t i = 0; i < std::min<size_t>(groups.size(), 4); ++i)
        clues.titles.push_back(without_markup(groups[i].text));
    // Often the metadata has the title too, but it can also be a file name.
    if (weight(fold(info_title)) >= 20 && info_title.find(' ') != info_title.npos &&
        fs::path(info_title).extension().string().size() != 4 && !info_title.ends_with(".docx"))
        clues.titles.insert(clues.titles.begin() + (clues.titles.empty() ? 0 : 1), info_title);
    return clues;
}

// ---------- Services ----------

std::optional<json> Lookup::get(const std::string& url, const Headers& headers) {
    const Response response = fetch_(url, headers);
    answered_ = response.status != 0 && response.status != 429 && response.status < 500;
    complete_ = complete_ && answered_;
    json answer = json::parse(response.body, nullptr, false);
    if (response.status != 200 || answer.is_discarded()) return std::nullopt;
    return answer;
}

std::optional<json> Lookup::doi(const std::string& doi) {
    std::string path;  // slashes stay as they are
    for (size_t at = 0; at <= doi.size();) {
        const size_t end = std::min(doi.find('/', at), doi.size());
        path += "/" + url_encoded(doi.substr(at, end - at));
        at = end + 1;
    }
    // doi.org knows all of them, but sends those of arXiv to a service that can take a minute. DataCite,
    // where arXiv registers them, has the same records. If one does not answer, the other may.
    std::string first = "https://doi.org", second = "https://api.datacite.org/dois";
    if (doi.starts_with(kArxiv)) std::swap(first, second);
    const Headers headers{{"Accept", "application/vnd.citationstyles.csl+json"}};
    const bool complete = complete_;
    auto csl = get(first + path, headers);
    if (!csl && !answered_) {
        complete_ = complete;
        csl = get(second + path, headers);
    }
    if (!csl || !csl->is_object() || !csl->contains("title")) return std::nullopt;
    (*csl)["DOI"] = doi;
    return from_csl(*csl);
}

std::optional<json> Lookup::isbn(const std::string& isbn) {
    const auto answer = get("https://openlibrary.org/api/books?format=json&jscmd=data&bibkeys=ISBN:" + isbn);
    if (!answer || !answer->is_object() || !answer->contains("ISBN:" + isbn)) return std::nullopt;
    const json& book = (*answer)["ISBN:" + isbn];
    json fields{{"title", without_markup(book.value("title", ""))}, {"isbn", isbn}};
    if (const std::string subtitle = book.value("subtitle", ""); !subtitle.empty())
        fields["title"] = fields["title"].get<std::string>() + ": " + subtitle;
    for (auto& author : book.value("authors", json::array()))
        fields["author"].push_back(family_first(author.value("name", "")));
    if (const json publishers = book.value("publishers", json::array()); !publishers.empty())
        fields["publisher"] = publishers[0].value("name", "");
    if (const json places = book.value("publish_places", json::array()); !places.empty())
        fields["address"] = places[0].value("name", "");
    // "March 2009", "2009-03" or "Mar 01, 2009": only the year is reliable.
    const std::string when = book.value("publish_date", "");
    for (size_t i = 0; i + 4 <= when.size(); ++i)
        if (std::all_of(when.begin() + static_cast<long>(i), when.begin() + static_cast<long>(i) + 4,
                        digit) &&
            (i + 4 == when.size() || !digit(when[i + 4])))
            fields["date"] = when.substr(i, 4);
    return json{{"type", "book"}, {"fields", fields}};
}

std::vector<json> Lookup::search(const std::string& title) {
    std::vector<json> out;
    const auto crossref =
        get("https://api.crossref.org/"
            "works?rows=5&select=DOI,title,subtitle,author,type,issued,container-title&query.bibliographic=" +
            url_encoded(title.substr(0, 250)));
    if (crossref)
        for (auto& work : crossref->value("message", json::object()).value("items", json::array()))
            out.push_back(from_csl(work));
    std::string words;  // without the characters that mean something in DataCite's search
    for (char c : title.substr(0, 200))
        words +=
            static_cast<unsigned char>(c) < 0x80 && !std::isalnum(static_cast<unsigned char>(c)) ? ' ' : c;
    const auto datacite = get("https://api.datacite.org/dois?page%5Bsize%5D=5&query=" +
                              url_encoded("titles.title:(" + words + ")"));
    if (datacite)
        for (auto& entry : datacite->value("data", json::array())) {
            const json& work = entry.at("attributes");
            json fields{{"doi", lower(work.value("doi", ""))},
                        {"date", work.value("publicationYear", json()).dump()}};
            if (const json titles = work.value("titles", json::array()); !titles.empty())
                fields["title"] = without_markup(without_markup(titles[0].value("title", "")));
            for (auto& creator : work.value("creators", json::array()))
                fields["author"].push_back(family_first(creator.value("name", "")));
            out.push_back({{"type", "other"}, {"fields", fields}});
        }
    std::erase_if(out, [](const json& r) {
        return r["fields"].value("title", "").empty() || r["fields"].value("doi", "").empty();
    });
    return out;
}

// ---------- Deciding ----------

std::optional<std::string> Lookup::recognize(const std::string& text) {
    if (const auto dois = dois_in(text); !dois.empty()) return dois[0];
    std::string rest = text;
    for (auto prefix : {"https://", "http://", "www.", "arxiv.org/abs/", "arxiv.org/pdf/",
                        "arXiv:", "arxiv:", "ISBN", "isbn", ":"}) {
        while (rest.starts_with(' ')) rest.erase(0, 1);
        if (rest.starts_with(prefix)) rest.erase(0, std::string_view(prefix).size());
    }
    if (const std::string isbn = checked_isbn(rest); !isbn.empty()) return isbn;
    const std::string arxiv = arxiv_at(rest);
    // Nothing but a version may follow; "docs/1234567.pdf" is a file.
    if (arxiv.empty() || rest.substr(arxiv.size()).find_first_not_of("v0123456789") != rest.npos)
        return std::nullopt;
    return kArxiv + lower(arxiv);
}

Found Lookup::by_id(const std::string& id) {
    complete_ = true;
    const auto record = id.starts_with("10.") ? doi(id) : isbn(id);
    if (record) return {*record, id};
    if (!complete_) throw Error("failed", "the service for " + id + " does not answer; try again later");
    throw Error("not_found", "nothing is known about " + id);
}

Identified Lookup::identify(const Clues& clues) {
    complete_ = true;
    Identified result;
    std::vector<Found> found;
    auto consider = [&](const std::optional<json>& record, const std::string& id) {
        if (!record) return;
        found.push_back({*record, id});
        compare(found.back(), clues);
    };
    auto best = [](std::vector<Found>& list, auto&& good) -> std::optional<Found> {
        std::optional<Found> out;
        for (auto& f : list)
            if (good(f) && (!out || std::tie(f.title, f.size) > std::tie(out->title, out->size))) out = f;
        return out;
    };

    // An ID in the document is right if its title is printed there prominently, or nearly and with the
    // authors. It could also be the ID of a cited work.
    for (size_t i = 0; i < std::min<size_t>(clues.dois.size(), 4); ++i)
        consider(doi(clues.dois[i]), clues.dois[i]);
    for (size_t i = 0; i < std::min<size_t>(clues.isbns.size(), 3) && !best(found, prominent); ++i)
        consider(isbn(clues.isbns[i]), clues.isbns[i]);
    auto match = best(found, [&](const Found& f) { return acceptable(f, clues); });
    // Two papers of one journal can share a page. Then the title alone does not tell which one is meant.
    const bool shared =
        match && std::ranges::any_of(found, [&](const Found& other) {
            const std::string a = fold(match->id), b = fold(other.id);
            return a.find(b) == a.npos && b.find(a) == b.npos &&
                   clues.first_page.find(b) != std::string::npos &&
                   match->id.substr(0, match->id.find('/')) == other.id.substr(0, other.id.find('/'));
        });

    // Without one, search by title. Then it must be exact, and the authors must be there.
    if (!match) {
        const size_t with_id = found.size();
        const std::vector<std::string> titles =
            clues.titles.empty() ? std::vector{without_markup(clues.opening)} : clues.titles;
        // The largest text can also be the name of the journal, so try the next ones too.
        for (size_t i = 0; i < std::min<size_t>(titles.size(), 3) && !match; ++i) {
            const size_t letters = weight(fold(titles[i]));
            if (letters < kTooShort || letters > kTooLong) continue;
            for (auto& record : search(titles[i])) consider(record, record["fields"]["doi"]);
            std::vector<Found> searched(found.begin() + static_cast<long>(with_id), found.end());
            match = best(searched,
                         [&](const Found& f) { return prominent(f) && named(f) && !only_part(f, clues); });
        }
        // The search only gives a short record.
        if (match)
            if (auto full = doi(match->id)) match->record = *full;
    }
    if (match && !shared) result.match = match;
    result.complete = complete_;
    std::ranges::stable_sort(
        found, [](const Found& a, const Found& b) { return a.title + a.authors > b.title + b.authors; });
    for (auto& f : found)
        if (result.suggestions.size() < 5 && plausible(f, clues) &&
            std::ranges::none_of(result.suggestions, [&](auto& s) { return s.id == f.id; }))
            result.suggestions.push_back(f);
    return result;
}

}  // namespace bt
