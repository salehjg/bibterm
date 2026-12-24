#include "core/journal.hpp"

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <fstream>

namespace bt {

static constexpr uintmax_t kMaxFileSize = 16 << 20;  // then a new file is started

static std::vector<fs::path> journal_files(const fs::path& folder) {
    std::vector<fs::path> files;
    if (fs::exists(folder))
        for (auto& entry : fs::directory_iterator(folder))
            if (const std::string name = entry.path().filename();
                name.size() == 18 && name.ends_with(".jsonl") && name.find_first_not_of("0123456789") == 12)
                files.push_back(entry.path());
    std::sort(files.begin(), files.end());  // names are zero-padded sequence numbers
    return files;
}

static std::string to_line(const Change& c) {
    return text({{"seq", c.seq},
                 {"time", c.time},
                 {"device", c.device},
                 {"kind", c.kind},
                 {"id", c.id},
                 {"record", json::parse(c.record)},
                 {"sum", c.sum}}) +
           "\n";
}

static std::optional<Change> from_line(const std::string& line) {
    json j = json::parse(line, nullptr, false);
    if (!j.is_object()) return std::nullopt;
    try {
        Change c{j.at("seq"), j.at("time"),         j.at("device"), j.at("kind"),
                 j.at("id"),  text(j.at("record")), j.at("sum")};
        if (c.sum == c.digest()) return c;
    } catch (const json::exception&) {
    }
    return std::nullopt;
}

Journal::Journal(fs::path folder, Database& db) : folder_(std::move(folder)), db_(db) {
    fs::create_directories(folder_);
}

bool Journal::exists(const fs::path& folder) { return !journal_files(folder).empty(); }

int64_t Journal::last_change() {
    FileLock lock(folder_ / "lock");
    return read_end();
}

// The number of the last intact change. A half-written last line (from a crash) is cut off first. A damaged
// one stays for check to report, and its change is written again behind it.
int64_t Journal::read_end() {
    auto files = journal_files(folder_);
    if (files.empty()) return 0;
    const fs::path& file = files.back();
    const uintmax_t size = fs::file_size(file);
    for (uintmax_t window = 1 << 16;; window *= 4) {  // read only as much of the end as needed
        const uintmax_t offset = window < size ? size - window : 0;
        std::ifstream in(file, std::ios::binary);
        in.seekg(static_cast<std::streamoff>(offset));
        const std::string data{std::istreambuf_iterator<char>(in), {}};
        size_t end = data.rfind('\n');
        if (end == data.npos && offset > 0) continue;
        const uintmax_t complete = end == data.npos ? 0 : offset + end + 1;
        if (complete < size) fs::resize_file(file, complete);
        while (end != data.npos) {
            const size_t before = end == 0 ? data.npos : data.rfind('\n', end - 1);
            if (before == data.npos && offset > 0) break;  // this line starts before the window
            const size_t start = before == data.npos ? 0 : before + 1;
            if (auto change = from_line(data.substr(start, end - start))) return change->seq;
            end = before;
        }
        if (offset == 0) return std::stoll(file.stem()) - 1;
    }
}

void Journal::catch_up() {
    FileLock lock(folder_ / "lock");
    int64_t last = read_end();
    if (last > db_.last_change())
        throw Error("damaged",
                    "the journal has changes that the database lacks; run: bibterm-engine rebuild");
    for (;;) {
        auto changes = db_.changes(last, 1000);
        if (changes.empty()) return;
        auto files = journal_files(folder_);
        fs::path file;
        if (files.empty() || fs::file_size(files.back()) > kMaxFileSize) {
            std::string name = std::to_string(changes.front().seq);
            file = folder_ / (std::string(12 - name.size(), '0') + name + ".jsonl");
        } else {
            file = files.back();
        }
        std::string lines;
        for (auto& change : changes) {
            if (change.sum != change.digest())
                throw Error("damaged",
                            "change " + std::to_string(change.seq) + " is damaged in the database");
            lines += to_line(change);
        }
        int fd = open(file.c_str(), O_CREAT | O_APPEND | O_WRONLY | O_CLOEXEC, 0600);
        if (fd < 0) fail_errno("cannot open " + file.string());
        try {
            write_all(fd, lines);
        } catch (...) {
            close(fd);
            throw;
        }
        fsync(fd);
        close(fd);
        sync_folder(folder_);
        last = changes.back().seq;
    }
}

void Journal::rebuild() {
    {
        FileLock lock(folder_ / "lock");
        fs::path old = folder_ / ("damaged-" + new_id());
        fs::create_directory(old);
        for (auto& file : journal_files(folder_)) fs::rename(file, old / file.filename());
    }
    catch_up();
}

void Journal::clear() {
    FileLock lock(folder_ / "lock");
    for (auto& file : journal_files(folder_)) fs::remove(file);
}

void Journal::read(const fs::path& folder,
                   const std::function<void(const Change*, const std::string&)>& visit) {
    for (auto& file : journal_files(folder)) {
        std::ifstream in(file, std::ios::binary);
        std::string line;
        for (int number = 1; std::getline(in, line); ++number) {
            if (in.eof()) break;  // no newline at the end: a write that never finished
            auto change = from_line(line);
            visit(change ? &*change : nullptr, file.filename().string() + ":" + std::to_string(number));
        }
    }
}

}  // namespace bt
