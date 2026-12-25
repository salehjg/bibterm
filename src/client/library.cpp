#include "client/library.hpp"

#include <fstream>
#include <sstream>

#include "client/display.hpp"

namespace bt {

json use_folder(Client& engine, json connection, const std::string& path) {
    const json result = engine.call("data.use", {{"path", path}});
    if (result["used"])
        connection.erase("data");
    else
        connection["data"] = result["path"];
    return connection;
}

std::string amount(uint64_t bytes) {
    const char* const units[] = {"bytes", "KB", "MB", "GB", "TB"};
    double value = static_cast<double>(bytes);
    size_t unit = 0;
    for (; value >= 1000 && unit < 4; ++unit) value /= 1000;
    char out[32];
    std::snprintf(out, sizeof out, value < 10 && unit > 0 ? "%.1f %s" : "%.0f %s", value, units[unit]);
    return out;
}

std::string where(const json& connection) {
    return plain(connection.value("ssh", connection.value("socket", "this machine")));
}

std::string last_backup(const json& status) {
    if (!status.contains("time")) return "none yet";
    const int64_t days = status["days"], changes = status["changes"];
    std::string out = days == 0 ? "today" : days == 1 ? "yesterday" : std::to_string(days) + " days ago";
    if (changes > 0)
        out += ", and " + std::to_string(changes) + (changes == 1 ? " change since" : " changes since");
    return out;
}

std::vector<std::string> ssh_hosts() {
    const char* home = std::getenv("HOME");
    std::ifstream file(fs::path(home ? home : "") / ".ssh" / "config");
    std::vector<std::string> out;
    for (std::string line, word; std::getline(file, line);) {
        std::istringstream words(line);
        if (!(words >> word) || lower(word) != "host") continue;
        while (words >> word)
            if (word.find_first_of("*?!") == word.npos) out.push_back(word);
    }
    return out;
}

}  // namespace bt
