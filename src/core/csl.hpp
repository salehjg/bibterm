#pragma once
// CSL-JSON is what doi.org, Zotero, Pandoc and others use to exchange references.

#include "core/util.hpp"

namespace bt {

json from_csl(const json& csl);  // {"type", "fields"}
json to_csl(const json& item);

// Without markup such as <i> and &amp;, and with single spaces.
std::string without_markup(const std::string& html);

}  // namespace bt
