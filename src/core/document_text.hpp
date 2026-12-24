#pragma once
// Turns the lines printed on pages into running text.

#include "core/util.hpp"

namespace bt {

// `pages` as printed by bibterm-pdf. Rejoins hyphenated words, leaves out repeated headers and footers, page
// numbers and turned text, and separates the reference list, so that cited titles do not count as content.
// Returns {"pages": [text], "references": [text]}, both with one entry per page, and "problem" if there is
// little or no usable text.
json document_text(const json& pages);

}  // namespace bt
