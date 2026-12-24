#include "core/document_text.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <vector>

#include "core/fold.hpp"

namespace bt {
namespace {

struct Line {
    size_t page;
    std::string text;
    bool new_block;
    double y;           // from the top
    bool edge = false;  // near the top or the bottom
};

// Letters only: "Smith et al. 12" and "Smith et al. 14" are the same header.
std::string without_digits(const std::string& line) {
    std::string out;
    for (char c : fold(line))
        if (c < '0' || c > '9') out += c;
    return out;
}

// The highest and lowest lines of a page are headers and footers if they come back on many pages.
std::vector<Line> content_lines(const json& pages) {
    constexpr size_t kEdge = 3;
    std::vector<std::vector<Line>> all;
    std::map<std::string, size_t> seen;
    for (auto& page : pages) {
        auto& lines = all.emplace_back();
        std::vector<double> heights;
        for (auto& block : page.at("blocks"))
            for (bool first = true; auto& line : block)
                if (!line.contains("turned")) {
                    heights.push_back(line.at("box")[1]);
                    lines.push_back({all.size() - 1, line.at("text"), first, heights.back()});
                    first = false;
                }
        std::ranges::sort(heights);
        std::set<std::string> edges;
        for (auto& line : lines) {
            line.edge = heights.size() < 2 * kEdge || line.y <= heights[kEdge - 1] ||
                        line.y >= heights[heights.size() - kEdge];
            if (line.edge) edges.insert(without_digits(line.text));
        }
        for (auto& edge : edges) ++seen[edge];
    }
    std::vector<Line> out;
    for (auto& page : all)
        for (auto& line : page) {
            const std::string key = line.edge ? without_digits(line.text) : "-";
            const bool repeated =
                pages.size() >= 3 && line.edge && seen[key] >= std::max<size_t>(3, pages.size() / 3);
            if (!key.empty() && !repeated) out.push_back(line);  // no letters at all: a page number
        }
    return out;
}

bool is_heading(const Line& line, const std::set<std::string>& names) {
    return names.contains(without_digits(line.text));
}

// Where the reference list starts and ends.
std::pair<size_t, size_t> references(const std::vector<Line>& lines) {
    static const std::set<std::string> start{"references",
                                             "reference",
                                             "bibliography",
                                             "literaturecited",
                                             "workscited",
                                             "referencesandnotes",
                                             "literatur",
                                             "literaturverzeichnis",
                                             "referencias",
                                             "bibliografia",
                                             "referenciasbibliograficas",
                                             "referencesbibliographiques",
                                             "riferimentibibliografici",
                                             "daftarpustaka",
                                             "referensi",
                                             "литература",
                                             "списоклитературы",
                                             "参考文献",
                                             "文献",
                                             "참고문헌",
                                             "المراجع"};
    static const std::set<std::string> stop{"appendix",
                                            "appendices",
                                            "appendixa",
                                            "supplementarymaterial",
                                            "supplementaryinformation",
                                            "supportinginformation",
                                            "anhang"};
    size_t from = lines.size(), to = lines.size();
    for (size_t i = lines.size() * 2 / 5; i < lines.size(); ++i)
        if (is_heading(lines[i], start)) from = i;
    for (size_t i = lines.size(); i-- > from;)
        if (is_heading(lines[i], stop)) to = i;
    return {from, to};
}

// The length of a hyphen at the end, or 0.
size_t hyphen(const std::string& s) {
    for (std::string_view h : {"-", "\u2010", "\u00AD"})
        if (s.size() > h.size() && s.ends_with(h)) return h.size();
    return 0;
}

}  // namespace

json document_text(const json& pages) {
    std::vector<Line> lines = content_lines(pages);
    const auto [from, to] = references(lines);
    std::vector<std::string> text(pages.size()), cited(pages.size());
    size_t letters = 0, strange = 0;
    for (size_t i = 0; i < lines.size(); ++i) {
        std::string& out = (i >= from && i < to ? cited : text)[lines[i].page];
        std::string line = lines[i].text;
        while (line.ends_with(' ')) line.pop_back();
        letters += weight(fold(line));
        for (size_t at = 0; (at = line.find("\uFFFD", at)) != line.npos; at += 3) ++strange;
        const size_t cut = hyphen(line);
        const bool joined = cut && i + 1 < lines.size() && lines[i + 1].page == lines[i].page &&
                            !lines[i + 1].text.empty() &&
                            std::islower(static_cast<unsigned char>(lines[i + 1].text[0]));
        if (lines[i].new_block && !out.empty()) out.back() = '\n';
        out += joined ? line.substr(0, line.size() - cut) : line + " ";
    }
    json result{{"pages", text}, {"references", cited}};
    if (letters < 40 * std::max<size_t>(pages.size(), 1))
        result["problem"] = "scanned";
    else if (strange * 5 > letters)
        result["problem"] = "garbled";
    return result;
}

}  // namespace bt
