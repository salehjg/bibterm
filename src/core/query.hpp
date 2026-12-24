#pragma once
// Turns a search such as  tag:hpc -is:trashed (title:sparse OR author:davis)  into SQL.

#include <functional>
#include <vector>

#include "core/util.hpp"

namespace bt {

struct Query {
    std::string condition;            // SQL about the table `item`, with ? for each value
    std::vector<std::string> values;  // user input only ever travels here
};

// Looks up what a name in a query refers to: "collection" and "library" give record IDs,
// "search" gives the text of a saved search.
using NameLookup = std::function<std::vector<std::string>(const std::string& kind, const std::string& name)>;

Query parse_query(const std::string& input, const NameLookup& lookup);

}  // namespace bt
