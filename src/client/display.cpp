#include "client/display.hpp"

namespace bt {

std::string plain(const json& value) {
    if (value.is_string()) return value;
    if (!value.is_array()) return value.is_null() ? "" : text(value);
    std::string out;
    for (auto& part : value) out += (out.empty() ? "" : "; ") + plain(part);
    return out;
}

std::string headline(const json& record) {
    const json& fields = record["fields"];
    auto field = [&](const char* name) { return plain(fields.value(name, json())); };
    const json authors = fields.value("author", json::array());
    std::string who, year = field("date").substr(0, 4);
    if (authors.is_array() && !authors.empty()) {
        who = plain(authors[0]).substr(0, plain(authors[0]).find(','));
        if (authors.size() > 1) who += " et al.";
    }
    return (who.empty() ? "" : who + " ") + (year.empty() ? "" : "(" + year + ") ") + field("title");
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
