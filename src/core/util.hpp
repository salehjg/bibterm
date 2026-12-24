#pragma once
// Small shared helpers: errors, IDs, time, hashing and safe file writing.

#include <filesystem>
#include <memory>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <string_view>

namespace bt {

using json = nlohmann::json;
namespace fs = std::filesystem;

// An error a client can act on. `code` is one of: not_found, invalid, conflict, damaged,
// unreachable (no connection to the engine) and failed.
struct Error : std::runtime_error {
    std::string code;
    json data;
    Error(std::string code, const std::string& message, json data = nullptr)
        : std::runtime_error(message), code(std::move(code)), data(std::move(data)) {}
};

[[noreturn]] void fail_errno(const std::string& what);  // Error("failed") with the system's reason

class Sha256 {
  public:
    Sha256();
    ~Sha256();
    void update(std::string_view data);
    std::string hex();  // call once, at the end

  private:
    struct Context;
    std::unique_ptr<Context> context_;
};
std::string sha256(std::string_view data);
std::string sha256_of_file(const fs::path& path);

std::string new_id();            // 16 random characters, safe as a file name anywhere
bool is_slug(std::string_view);  // lowercase letters, digits and dashes
std::string now();               // UTC, e.g. 2026-12-24T16:00:00Z
std::string lower(std::string);  // ASCII only
std::string text(const json&);   // compact JSON; replaces invalid UTF-8 instead of throwing

// Holds a lock on a file until destroyed. Works between processes.
class FileLock {
  public:
    enum Mode { exclusive, shared, exclusive_soon };  // exclusive_soon gives up after a second
    explicit FileLock(const fs::path& path, Mode mode = exclusive);
    ~FileLock();
    FileLock(const FileLock&) = delete;
    FileLock& operator=(const FileLock&) = delete;

  private:
    int fd_;
};

// $variable/bibterm if that is set, else ~/fallback/bibterm.
fs::path user_folder(const char* variable, const char* fallback);

std::string safe_name(const std::string& name);  // as a file name, on any system
std::string read_file(const fs::path& path);
void write_all(int fd, std::string_view data);
void sync_folder(const fs::path& folder);  // makes a rename or a new file survive a power loss
void write_file(const fs::path& path, std::string_view data);  // all or nothing

}  // namespace bt
