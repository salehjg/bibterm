#pragma once
// A file of an item has versions. Each one names the versions it was made from in `parents`.

#include <set>
#include <vector>

#include "core/util.hpp"

namespace bt {

// Versions that no other version was made from. More than one means a conflict.
std::vector<json> current_versions(const json& file);

// A version and everything it was made from, as IDs.
std::set<std::string> lineage(const json& file, const std::string& version);

struct Merged {
    std::string text;
    int conflicts = 0;  // places marked with <<<<<<< in the text
};
// Combines two edited texts line by line. Where both changed the same lines, both are kept and marked.
Merged merge(const std::string& base, const std::string& ours, const std::string& theirs,
             const std::string& our_name, const std::string& their_name);

}  // namespace bt
