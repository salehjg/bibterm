#pragma once
// Which works cite another one, and which it cites, from openalex.org.

#include "engine/http.hpp"

namespace bt {

class OpenAlex {
  public:
    // The free key gives more requests a day. It is only used here and never stored.
    OpenAlex(Fetch fetch, const std::string& key, const std::string& url = "");

    // The ID there of an item, such as W2741809807. Throws not_found if it is not known.
    std::string find(const json& item);

    // `wanted` can have "direction" (citing or cited), "query", "sort" (date, cited, title, author or
    // journal, with - for descending), "limit" and "cursor". Returns {"total", "works", "cursor"}; there is
    // no cursor after the last page. By author or journal, all come at once, but only the 1,000 newest;
    // then "partial" is true. A work is {"id": its DOI, if it has one, "openalex": its ID there, "record":
    // {"type", "fields"}, "cited": by how many}.
    json citations(const std::string& id, const json& wanted);

  private:
    json get(const std::string& path);  // null if there is no such thing
    json sorted_here(const std::string& id, json wanted, const std::string& column);

    Fetch fetch_;
    Headers headers_;
    std::string url_;
};

}  // namespace bt
