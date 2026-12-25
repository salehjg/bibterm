#pragma once

#include <string>

namespace bt {

// Only the letters and digits, without case and accents, in any script: "Müller, J." -> "mullerj".
std::string fold(const std::string& text);

// The same, but word by word: for the order in a list, "Li, Wei" comes before "Liang, A." and "Öz" before
// "Pi".
std::string sort_key(const std::string& text);

// How distinctive a folded text is. A Chinese or Japanese character says about as much as three letters.
size_t weight(const std::string& folded);

}  // namespace bt
