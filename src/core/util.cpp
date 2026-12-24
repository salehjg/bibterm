#include "core/util.hpp"

#include <fcntl.h>
#include <mbedtls/sha256.h>
#include <sys/file.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <ctime>
#include <fstream>
#include <random>

namespace bt {

void fail_errno(const std::string& what) { throw Error("failed", what + ": " + std::strerror(errno)); }

struct Sha256::Context {
    mbedtls_sha256_context sha;
};

Sha256::Sha256() : context_(std::make_unique<Context>()) {
    mbedtls_sha256_init(&context_->sha);
    mbedtls_sha256_starts(&context_->sha, 0);
}

Sha256::~Sha256() { mbedtls_sha256_free(&context_->sha); }

void Sha256::update(std::string_view data) {
    mbedtls_sha256_update(&context_->sha, reinterpret_cast<const unsigned char*>(data.data()), data.size());
}

std::string Sha256::hex() {
    unsigned char sum[32];
    mbedtls_sha256_finish(&context_->sha, sum);
    std::string out;
    for (unsigned char byte : sum) {
        out += "0123456789abcdef"[byte >> 4];
        out += "0123456789abcdef"[byte & 15];
    }
    return out;
}

std::string sha256(std::string_view data) {
    Sha256 sum;
    sum.update(data);
    return sum.hex();
}

std::string sha256_of_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) fail_errno("cannot read " + path.string());
    Sha256 sum;
    std::string buffer(1 << 18, '\0');
    while (in.read(buffer.data(), static_cast<std::streamsize>(buffer.size())) || in.gcount())
        sum.update({buffer.data(), static_cast<size_t>(in.gcount())});
    return sum.hex();
}

std::string new_id() {
    std::random_device random;  // the system's random source, so IDs from two machines do not collide
    std::string id;
    while (id.size() < 16) id += "0123456789abcdefghjkmnpqrstvwxyz"[random() % 32];
    return id;
}

bool is_slug(std::string_view s) {
    return !s.empty() && s.size() <= 64 && s.front() != '-' &&
           s.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-") == s.npos;
}

std::string now() {
    std::time_t t = std::time(nullptr);
    std::tm utc{};
    gmtime_r(&t, &utc);
    char buffer[32];
    std::strftime(buffer, sizeof buffer, "%Y-%m-%dT%H:%M:%SZ", &utc);
    return buffer;
}

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return s;
}

std::string text(const json& value) { return value.dump(-1, ' ', false, json::error_handler_t::replace); }

FileLock::FileLock(const fs::path& path, Mode mode)
    : fd_(open(path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600)) {
    if (fd_ < 0) fail_errno("cannot open " + path.string());
    const int operation = mode == shared ? LOCK_SH : mode == exclusive ? LOCK_EX : LOCK_EX | LOCK_NB;
    for (int tries = 0; flock(fd_, operation) != 0;) {
        if (errno == EINTR) continue;
        const bool busy = errno == EWOULDBLOCK;
        if (busy && ++tries < 20) {  // a client that has just finished may still be closing it
            usleep(50000);
            continue;
        }
        close(fd_);
        if (busy)
            throw Error("conflict", path.string() + " is in use; stop the other bibterm programs first");
        fail_errno("cannot lock " + path.string());
    }
}

FileLock::~FileLock() { close(fd_); }

fs::path user_folder(const char* variable, const char* fallback) {
    const char *value = std::getenv(variable), *home = std::getenv("HOME");
    if (value && *value == '/') return fs::path(value) / "bibterm";
    if (!home || !*home) throw Error("failed", "HOME is not set");
    return fs::path(home) / fallback / "bibterm";
}

std::string safe_name(const std::string& name) {
    std::string out;
    for (char c : name)
        out += static_cast<unsigned char>(c) < ' ' ||
                       std::string_view("/\\:*?\"<>|\x7f").find(c) != std::string_view::npos
                   ? '_'
                   : c;
    if (out.empty() || out[0] == '.') out.insert(0, "_");
    // Systems allow 255 bytes. Cut before the ending, and not inside a character.
    if (out.size() > 200) {
        const size_t dot = out.rfind('.');
        const std::string ending = dot != out.npos && out.size() - dot <= 12 ? out.substr(dot) : "";
        size_t end = 200 - ending.size();
        while (end > 0 && (static_cast<unsigned char>(out[end]) & 0xC0) == 0x80) --end;
        out = out.substr(0, end) + ending;
    }
    return out;
}

std::string read_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) fail_errno("cannot read " + path.string());
    return {std::istreambuf_iterator<char>(in), {}};
}

void write_all(int fd, std::string_view data) {
    while (!data.empty()) {
        ssize_t n = write(fd, data.data(), data.size());
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) fail_errno("write failed");
        data.remove_prefix(static_cast<size_t>(n));
    }
}

void sync_folder(const fs::path& folder) {
    int fd = open(folder.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) fail_errno("cannot open " + folder.string());
    fsync(fd);
    close(fd);
}

void write_file(const fs::path& path, std::string_view data) {
    fs::path temporary = path;
    temporary += "." + new_id();
    int fd = open(temporary.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600);
    if (fd < 0) fail_errno("cannot create " + temporary.string());
    try {
        write_all(fd, data);
        if (fsync(fd) != 0) fail_errno("cannot flush " + temporary.string());
        close(fd);
        fs::rename(temporary, path);
    } catch (...) {
        close(fd);
        fs::remove(temporary);
        throw;
    }
    sync_folder(path.parent_path());
}

}  // namespace bt
