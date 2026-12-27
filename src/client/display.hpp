#pragma once
// How records are put into words, so that every frontend made of text does it the same way.

#include "core/util.hpp"

namespace bt {

std::string plain(const json& value);                      // a list becomes "a; b"
std::string count_of(size_t n, const std::string& thing);  // "2 items"

// What every list shows of an item or a found work, in this order. Each part has its own colour.
struct Headline {
    std::string title, year, authors, type;
};
Headline headline(const json& record);
std::string one_line(const json& record);  // "A title · 2020 · Smith, Doe · journal article"

// Its DOI, arXiv page or own address, for a browser. Empty if it has none.
std::string web_address(const json& record);
std::string size_text(const json& version);
std::string local_time(
    const std::string& utc);  // "2026-12-24T16:00:00Z" as "2026-12-24 17:00", where it is so
// Where a found work appeared, how often it is cited, its ID, and whether it is in the library.
std::string work_details(const json& work);

}  // namespace bt
