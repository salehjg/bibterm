#pragma once
// File contents, named by their SHA-256 and never modified: files/ab/<sha256>.

#include <chrono>
#include <set>

#include "core/util.hpp"

namespace bt {

class FileStore {
  public:
    explicit FileStore(fs::path folder);

    // Receives one file in pieces. Nothing is visible in the store until finish().
    class Writer {
      public:
        explicit Writer(const FileStore& store);
        ~Writer();
        Writer(const Writer&) = delete;
        Writer& operator=(const Writer&) = delete;
        void write(std::string_view piece);
        std::string finish();  // returns the hash

      private:
        const FileStore& store_;
        fs::path temporary_;
        int fd_;
        Sha256 sum_;
    };

    bool has(const std::string& hash) const;
    bool intact(const std::string& hash) const;  // reads the whole file and compares
    fs::path path(const std::string& hash) const;

    // Contents that are not in `used`, except new ones: an upload may not be recorded yet.
    struct Unused {
        size_t count = 0;
        uintmax_t bytes = 0;
    };
    Unused unused(const std::set<std::string>& used, bool remove,
                  std::chrono::hours new_for = std::chrono::hours(24));

  private:
    fs::path folder_;
};

}  // namespace bt
