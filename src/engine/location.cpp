#include "engine/location.hpp"

#include <unistd.h>

#include <algorithm>

#include "engine/engine.hpp"

namespace bt {

static fs::path config_file() { return user_folder("XDG_CONFIG_HOME", ".config") / "engine.json"; }
static std::string variable() {
    const char* value = std::getenv("BIBTERM_DATA");
    return value ? value : "";
}

fs::path full_path(const std::string& typed) {
    const char* home = std::getenv("HOME");
    fs::path path = typed.starts_with("~/") && home ? home + typed.substr(1) : typed;
    if (!path.is_absolute())
        throw Error("invalid", "give the full path of the folder, starting with / or ~/");
    path = path.lexically_normal();
    return path.has_filename() ? path : path.parent_path();  // without a / at the end
}

bool has_data(const fs::path& folder) {
    return fs::exists(folder / "bibterm.db") || Journal::exists(folder / "journal");
}

static fs::path chosen_folder(const std::string& option) {
    if (!option.empty()) return fs::absolute(option);
    if (!variable().empty()) return fs::absolute(variable());
    if (fs::exists(config_file())) return json::parse(read_file(config_file())).at("data").get<std::string>();
    return user_folder("XDG_DATA_HOME", ".local/share");
}

fs::path data_folder(const std::string& option) {
    fs::path folder = chosen_folder(option);
    for (int i = 0; i < 100 && fs::exists(folder / kMoved); ++i) {
        const fs::path to = json::parse(read_file(folder / kMoved)).at("to").get<std::string>();
        if (!has_data(to))
            throw Error("not_found",
                        "the data in " + folder.string() + " was moved to " + to.string() +
                            ", but it is not there now. If you want to use the old folder again, remove " +
                            (folder / kMoved).string());
        folder = to;
    }
    return folder;
}

bool is_given(const std::string& option) { return !option.empty() || !variable().empty(); }

void require_data(const fs::path& folder) {
    if (!has_data(folder)) throw Error("not_found", "there is no bibterm data in " + folder.string());
    if (fs::exists(folder / kMoved))
        throw Error("invalid", "the data was moved from there. To use this old folder again, first remove " +
                                   (folder / kMoved).string());
    const Engine works(folder);
}

void use_data(const fs::path& folder) {
    require_data(folder);  // before anybody relies on it
    fs::create_directories(config_file().parent_path());
    write_file(config_file(), json{{"data", folder.string()}}.dump(2) + "\n");
}

void create_data(const fs::path& folder, bool resume) {
    if (resume && has_data(folder)) return Engine(folder).require_new();
    std::error_code error;
    if (fs::exists(folder) && !(fs::is_directory(folder, error) && fs::is_empty(folder, error)))
        throw Error("invalid", folder.string() + " already contains something; choose a new folder");
    const Engine fresh(folder);
}

json describe_data(const fs::path& folder) {
    uint64_t bytes = 0;
    std::error_code error;  // files may come and go meanwhile
    for (fs::recursive_directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
        std::error_code gone;
        const uint64_t size = it->is_regular_file(gone) ? it->file_size(gone) : 0;
        if (!gone) bytes += size;
    }
    char name[256] = "";
    gethostname(name, sizeof name - 1);
    return {{"path", folder.string()},
            {"machine", name},
            {"bytes", bytes},
            {"free", fs::space(folder).available}};
}

}  // namespace bt
