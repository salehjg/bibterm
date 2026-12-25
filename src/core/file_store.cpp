#include "core/file_store.hpp"

#include <fcntl.h>
#include <unistd.h>

#include <fstream>
#include <vector>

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
    return has(hash) && sha256_of_file(path(hash)) == hash;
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
    const FileLock lock(store_.folder_ / "lock", FileLock::shared);
    fs::rename(temporary_, target);  // the same content may already be there; now it is new again
    sync_folder(target.parent_path());
    return hash;
}

FileStore::Unused FileStore::unused(const std::set<std::string>& used, bool remove,
                                    std::chrono::hours new_for) {
    const FileLock lock(folder_ / "lock");  // so that no content comes back between looking and removing
    const auto old = fs::file_time_type::clock::now() - new_for;
    Unused out;
    std::vector<fs::path> found;
    for (auto& entry : fs::recursive_directory_iterator(folder_)) {
        const fs::path& file = entry.path();
        std::error_code gone;  // a temporary file can vanish at any time
        if (!entry.is_regular_file(gone) || file.parent_path() == folder_ || used.contains(file.filename()))
            continue;
        const auto time = entry.last_write_time(gone);
        const uintmax_t size = entry.file_size(gone);
        if (gone || (new_for.count() > 0 && time > old)) continue;
        ++out.count;
        out.bytes += size;
        found.push_back(file);
    }
    if (remove)
        for (auto& file : found) fs::remove(file);
    return out;
}

}  // namespace bt
