#include "core/file_store.hpp"

#include <fcntl.h>
#include <unistd.h>

#include <fstream>

namespace bt {

FileStore::FileStore(fs::path folder) : folder_(std::move(folder)) {
    fs::create_directories(folder_ / "tmp");
}

fs::path FileStore::path(const std::string& hash) const {
    if (hash.size() != 64 || hash.find_first_not_of("0123456789abcdef") != hash.npos)
        throw Error("invalid", "not a file hash: " + hash);
    return folder_ / hash.substr(0, 2) / hash;
}

bool FileStore::has(const std::string& hash) const { return fs::exists(path(hash)); }

bool FileStore::intact(const std::string& hash) const {
    std::ifstream in(path(hash), std::ios::binary);
    if (!in) return false;
    Sha256 sum;
    std::string buffer(1 << 18, '\0');
    while (in.read(buffer.data(), static_cast<std::streamsize>(buffer.size())) || in.gcount())
        sum.update({buffer.data(), static_cast<size_t>(in.gcount())});
    return sum.hex() == hash;
}

FileStore::Writer::Writer(const FileStore& store)
    : store_(store),
      temporary_(store.folder_ / "tmp" / new_id()),
      fd_(open(temporary_.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600)) {
    if (fd_ < 0) fail_errno("cannot create " + temporary_.string());
}

FileStore::Writer::~Writer() {
    close(fd_);
    std::error_code ignored;
    fs::remove(temporary_, ignored);  // already gone after finish()
}

void FileStore::Writer::write(std::string_view piece) {
    write_all(fd_, piece);
    sum_.update(piece);
}

std::string FileStore::Writer::finish() {
    if (fsync(fd_) != 0) fail_errno("cannot flush file");
    std::string hash = sum_.hex();
    fs::path target = store_.path(hash);
    if (fs::create_directories(target.parent_path())) sync_folder(store_.folder_);
    fs::rename(temporary_, target);  // the same content may already be there, which is fine
    sync_folder(target.parent_path());
    return hash;
}

}  // namespace bt
