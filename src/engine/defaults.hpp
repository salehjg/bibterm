#pragma once
#include <map>

#include "core/util.hpp"
namespace bt {

// Records written into a new data folder: {"kind": [records]}. Users can change all of them later.
const json& default_records();

const std::map<std::string, std::string>& default_prompts();  // by task: ask, summary, tags, title
}  // namespace bt
