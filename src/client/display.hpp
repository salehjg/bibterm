#pragma once
// How records are put into words, so that every frontend made of text does it the same way.

#include "core/util.hpp"

namespace bt {

std::string plain(const json& value);      // a list becomes "a; b"
std::string headline(const json& record);  // "Smith et al. (2020) A title"; for an item or a found work
// Its DOI, arXiv page or own address, for a browser. Empty if it has none.
std::string web_address(const json& record);
std::string size_text(const json& version);
// Where a found work appeared, how often it is cited, its ID, and whether it is in the library.
std::string work_details(const json& work);

}  // namespace bt
