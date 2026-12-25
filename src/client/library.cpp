#include "client/library.hpp"

#include <fstream>
#include <sstream>

#include "client/display.hpp"

namespace bt {

// Either the engine remembers the folder, or it is a part of the connection.
static json leading_to(json connection, const json& result) {
    if (result["used"])
        connection.erase("data");
    else
        connection["data"] = result["path"];
    return connection;
}

json use_folder(Client& engine, json connection, const std::string& path) {
    return leading_to(std::move(connection), engine.call("data.use", {{"path", path}}));
}

json move_folder(Client& engine, json connection, const std::string& path, json& result,
                 const std::function<void(const std::string&)>& on_progress) {
    result = engine.call("data.move", {{"path", path}, {"stream", true}}, on_progress);
    return leading_to(std::move(connection), result);
}

std::string backup_folder(Client& engine) {
    return remembered("backups", json::object()).value(plain(engine.about()["data"]), "");
}

void remember_backup_folder(Client& engine, const std::string& folder) {
    json all = remembered("backups", json::object());
    all[plain(engine.about()["data"])] = fs::absolute(folder).lexically_normal().string();
    remember("backups", all);
}

json restore_into(Client& engine, const json& connection, const std::string& backup,
                  const std::string& snapshot, const std::string& path, const Backup::Progress& progress) {
    const Backup source(backup);
    if (source.snapshots().empty()) throw Error("not_found", "there is no complete snapshot in " + backup);
    json there = connection;
    there["data"] = engine.call("data.create", {{"path", path}, {"resume", true}})["path"];
    Client fresh(there);
    json result = source.restore(fresh, snapshot, progress);
    result["path"] = there["data"];
    result["problems"] = fresh.call("check")["problems"];
    return result;
}

json check_data(Client& engine, bool repair, const std::string& backup) {
    json result = engine.call("check", {{"repair", repair || !backup.empty()}});
    if (backup.empty()) return result;
    const Backup source(backup);
    for (auto& lost : result.value("lost", json::array()))
        if (source.repair(engine, lost["hash"]))
            for (auto& problem : result["problems"])
                if (problem["problem"] == lost["problem"]) problem["repaired"] = true;
    return result;
}

size_t left_over(const json& checked) {
    size_t count = 0;
    for (auto& problem : checked["problems"]) count += !problem["repaired"].get<bool>();
    return count;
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
