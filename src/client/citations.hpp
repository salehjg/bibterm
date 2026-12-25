#pragma once
// The works that cite an item, or that it cites, in pages.

#include "client/client.hpp"

namespace bt {

class Citations {
  public:
    // `wanted` goes to item.citations: "id", "direction", "collection", "query", "sort". The key for OpenAlex
    // comes from the environment of the frontend, which is on the user's own machine.
    explicit Citations(json wanted);

    bool more() const { return more_; }
    json next(Client& client);       // the next works; some pages have none that are new
    bool partial = false;            // there are so many that only the newest 1,000 could be sorted
    size_t total = 0, left_out = 0;  // left out so far, because they are here already

  private:
    json wanted_;
    bool more_ = true;
};

// Adds a work to the library, or puts the item it already is there into the collections.
json add_work(Client& client, const json& work, const std::string& library, const json& collections);

}  // namespace bt
