#pragma once
// Finds out what a document is, and gets its details from public services.

#include <optional>
#include <vector>

#include "engine/http.hpp"

namespace bt {

// What the first pages say about a document.
struct Clues {
    struct Line {
        double size;
        std::string folded;
    };
    std::vector<std::string> dois, isbns, titles;  // likeliest first
    std::vector<Line> lines;                       // of the pages where a title can be
    double usual_size = 0;                         // of the text
    int pages = 0;                                 // of the whole document
    std::string first_page, front;                 // folded; `front` is all pages that were read
    std::string opening;                           // the first words, if there is no better title
};
// `document` as returned by Documents::read, with the first pages only.
Clues collect_clues(const json& document);

struct Found {
    json record;          // {"type", "fields"}
    std::string id;       // a DOI or ISBN
    double title = 0;     // how much of its title is on the first pages: 1 is all of it
    double size = 0;      // the size it is printed in, compared to the text
    double authors = -1;  // share of its authors who are named; -1 if it has none
};
struct Identified {
    std::optional<Found> match;      // certain enough to use without asking
    std::vector<Found> suggestions;  // otherwise, best first
    bool complete = true;            // false if a service did not answer, so that trying later may help
};

// 1 if equal, 0 if nothing is shared: twice the common letters in order, divided by all letters.
double similarity(const std::string& a, const std::string& b);

class Lookup {
  public:
    explicit Lookup(Fetch fetch) : fetch_(std::move(fetch)) {}

    // A DOI, arXiv ID or ISBN in any usual form, or a web address with one. Returns the ID in the form used
    // below, or nothing if it is none of these.
    static std::optional<std::string> recognize(const std::string& text);
    Found by_id(const std::string& id);  // throws not_found, or failed if the service does not answer
    Identified identify(const Clues& clues);

  private:
    std::optional<json> get(const std::string& url, const Headers& headers = {});
    std::optional<json> doi(const std::string& doi);
    std::optional<json> isbn(const std::string& isbn);
    std::vector<json> search(const std::string& title);

    Fetch fetch_;
    bool complete_ = true, answered_ = true;  // all services so far, and the last one
};

}  // namespace bt
