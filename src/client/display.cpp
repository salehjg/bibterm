#include "client/display.hpp"

#include <algorithm>
#include <ctime>

namespace bt {

std::string plain(const json& value) {
    if (value.is_string()) return value;
    if (!value.is_array()) return value.is_null() ? "" : text(value);
    std::string out;
    for (auto& part : value) out += (out.empty() ? "" : "; ") + plain(part);
    return out;
}

std::string count_of(size_t n, const std::string& thing) {
    return std::to_string(n) + " " + thing + (n == 1 ? "" : "s");
}

Headline headline(const json& record) {
    const json& fields = record["fields"];
    auto field = [&](const char* name) { return plain(fields.value(name, json())); };
    Headline out{field("title"), field("date").substr(0, 4), "", plain(record.value("type", json()))};
    if (out.title.empty()) out.title = "(no title)";
    std::ranges::replace(out.title, '\n', ' ');
    std::ranges::replace(out.type, '-', ' ');
    const json authors = fields.value("author", json::array());
    for (size_t i = 0; authors.is_array() && i < authors.size(); ++i) {
        if (i == 3) {
            out.authors += " et al.";
            break;
        }
        std::string family = plain(authors[i]);
        family = family.substr(0, family.find(','));
        std::erase_if(family, [](char c) { return c == '{' || c == '}'; });
        out.authors += (i ? ", " : "") + family;
    }
    return out;
}

std::string one_line(const json& record) {
    const Headline head = headline(record);
    std::string out = head.title;
    for (auto& part : {head.year, head.authors, head.type}) out += part.empty() ? "" : " · " + part;
    return out;
}

std::string web_address(const json& record) {
    auto field = [&](const char* name) { return plain(record["fields"].value(name, json())); };
    auto address = [](const std::string& s) { return s.starts_with("http://") || s.starts_with("https://"); };
    if (const std::string doi = field("doi"); !doi.empty())
        return address(doi) ? doi : "https://doi.org/" + doi;
    if (const std::string arxiv = field("eprint"); !arxiv.empty() && lower(field("archiveprefix")) != "hal")
        return "https://arxiv.org/abs/" + arxiv;
    const std::string url = field("url");
    return address(url) ? url : "";
}

std::string size_text(const json& version) {
    return std::to_string((version["size"].get<uint64_t>() + 1023) / 1024) + " KB";
}

std::string local_time(const std::string& utc) {
    std::tm parts{};
    std::string digits = utc;
    std::erase(digits, ':');  // the names of snapshots have none
    if (std::sscanf(digits.c_str(), "%4d-%2d-%2dT%2d%2d%2d", &parts.tm_year, &parts.tm_mon, &parts.tm_mday,
                    &parts.tm_hour, &parts.tm_min, &parts.tm_sec) != 6)
        return utc;
    parts.tm_year -= 1900;
    parts.tm_mon -= 1;
    const std::time_t moment = timegm(&parts);
    char out[32];
    std::strftime(out, sizeof out, "%Y-%m-%d %H:%M", localtime_r(&moment, &parts));
    return out;
}

std::string work_details(const json& work) {
    const json& fields = work["record"]["fields"];
    std::string out;
    auto add = [&](const std::string& s) { out += s.empty() ? "" : (out.empty() ? "" : "  ") + s; };
    add(plain(fields.value("journal", fields.value("booktitle", json()))));
    add("cited by " + text(work["cited"]));
    add(plain(work["id"].get<std::string>().empty() ? fields.value("url", json()) : work["id"]));
    if (work.contains("item")) add("in the library as " + plain(work["item"]["citekey"]));
    return out;
}

}  // namespace bt
