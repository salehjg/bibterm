#pragma once
// Where the data folder is. Only the machine of the engine knows this; nothing inside the folder does, so
// that it can be moved and copied.

#include "core/util.hpp"

namespace bt {

// A folder on this machine as somebody typed it, with ~/ for the home folder. Refuses what is not a full
// path.
fs::path full_path(const std::string& typed);

bool has_data(const fs::path& folder);
// After a move, this file in the old folder says where the data is now.
inline constexpr const char* kMoved = "moved.json";

// The first that is given: `option`, the variable BIBTERM_DATA, what use_data has chosen, the default. If the
// data has moved from there, this is its new place.
fs::path data_folder(const std::string& option);
bool is_given(const std::string& option);   // so that use_data would have no effect
void require_data(const fs::path& folder);  // that can be opened
void use_data(const fs::path& folder);      // from now on
// An empty library in a new or empty folder. With `resume`, one that was never used may be there already.
void create_data(const fs::path& folder, bool resume = false);
json describe_data(const fs::path& folder);  // {"path", "machine", "bytes", "free"}

}  // namespace bt
