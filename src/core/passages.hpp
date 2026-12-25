#pragma once
// The texts of the library in pieces of a few sentences, to find the places that belong to a question. Lives
// in the cache folder. Vectors from an embedding model are optional; without them only the words count.

#include <functional>
#include <map>
#include <vector>

#include "core/database.hpp"

namespace bt {

// Where the text of an item is. The key is the hash of a file, or, for the abstract of an item without a
// document, "abstract-" and the hash of that.
struct TextSource {
    std::string key, name;
    bool note = false;
    json file;  // {"id", "name"}, or null for the abstract
};
std::vector<TextSource> text_sources(const json& item);

class Passages {
  public:
    Passages(const fs::path& path, Database& db);
    void replace_by(Passages& other);  // everything, also the vectors
    void clear();                      // after damage

    // True if there is an AI server that could use this text, and it is not prepared yet.
    bool missing(const std::string& key);
    void add(const std::string& key, const json& pages);  // a list of texts, one for each page

    // For the embedding model in the settings: first the texts, then as many vectors of length 1.
    std::vector<std::string> texts(const std::string& key);
    void embed(const std::string& key, const std::vector<std::vector<float>>& vectors);

    // The best passages from these sources. `vector` is that of the question, or empty.
    struct Hit {
        std::string key, text;
        int page = 0;
        double score = 0;
    };
    std::vector<Hit> find(const std::string& question, const std::vector<float>& vector,
                          const std::vector<std::string>& keys, size_t limit);

    void forget_if(const std::function<bool(const std::string& key)>& condition);

  private:
    void open();
    std::string model();  // of the vectors; empty if there is none

    fs::path path_;
    Database& db_;
    std::unique_ptr<Sqlite> sql_;
};

}  // namespace bt
