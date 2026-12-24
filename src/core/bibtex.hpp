#pragma once
// Reading and writing BibTeX, and the text conversions it needs.

#include <vector>

#include "core/util.hpp"

namespace bt {

struct BibFile {
    std::vector<json> entries;          // {"type": "article", "citekey": ..., "fields": {...}}
    std::vector<std::string> problems;  // entries that could not be read, with the reason
};
BibFile read_bibtex(const std::string& input);

// `entry` has the same form as above.
std::string write_bibtex(const json& entry);

// "Müller" -> "Muller"; letters without an ASCII equivalent are dropped.
std::string to_ascii(const std::string& utf8);

// "Ludwig van Beethoven" -> "van Beethoven, Ludwig". Names in braces are left alone.
std::string family_first(const std::string& name);

// Author, year and first title word: "waskom2021seaborn".
std::string make_citekey(const json& fields);
bool is_citekey(const std::string&);

}  // namespace bt
