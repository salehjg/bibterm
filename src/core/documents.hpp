#pragma once
// Reads PDFs and other documents with the helper program bibterm-pdf, and remembers their text.

#include "core/file_store.hpp"

namespace bt {

class Documents {
  public:
    Documents(const FileStore& files, const fs::path& cache);

    static bool readable(const std::string& name);  // judging by its ending

    // The document as printed by bibterm-pdf: first a description, then the pages. If reading fails halfway,
    // what came before is returned. With `languages` it recognizes scanned text.
    json read(const std::string& hash, const std::string& name, int first, int last,
              const std::string& languages = "");
    std::string image(const std::string& hash, const std::string& name, int page, double dpi);  // a PNG

    // The text of all pages, see document_text(). It is kept in the cache folder.
    bool has_text(const std::string& hash) const { return fs::exists(text_path(hash)); }
    json text(const std::string& hash) const;
    void forget_scanned();  // so that they are read again, after text recognition was switched on
    void forget_removed();  // the text of files that are gone
    void extract(const std::string& hash, const std::string& name, const std::string& languages);

  private:
    template <class F>
    void forget_if(F&& condition);
    json all_pages(const std::string& hash, const std::string& name, const std::string& languages);
    fs::path text_path(const std::string& hash) const;
    std::vector<std::string> command(const std::string& hash, const std::string& name) const;

    const FileStore& files_;
    fs::path cache_;
};

}  // namespace bt
