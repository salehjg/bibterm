#include "client/library.hpp"

#include <fstream>
#include <sstream>

#include "client/display.hpp"
#include "client/workspace.hpp"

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

static std::string count_of(size_t n, const std::string& thing) {
    return std::to_string(n) + " " + thing + (n == 1 ? "" : "s");
}

Wipe before_wiping(Client& engine) {
    const json there = engine.call("data.wipe"), info = engine.call("data.info"),
               backup = engine.call("backup.status");
    const size_t trashed = there["trashed"];
    Wipe out{.lines = {}, .words = plain(there["confirm"]), .backup = backup_folder(engine)};
    out.lines = {
        {"Library", "on " + plain(info["machine"]) + ", " + plain(info["path"])},
        {"Items", text(there["items"]) + (trashed ? ", " + text(trashed) + " of them in the trash" : "")},
        {"Files", text(there["files"]) + ", with notes and old versions"},
        {"And", count_of(there["collections"], "collection") + ", tags, searches, settings, history"}};
    const Workspace workspace;
    size_t edited = 0;
    for (auto& copy : workspace.copies())
        edited += copy["data"] == engine.about()["data"] && workspace.changed(copy);
    if (edited)
        out.lines.push_back({"Here", count_of(edited, "edited file") + " that " +
                                         (edited == 1 ? "is" : "are") + " not uploaded yet"});
    out.lines.push_back({"Backup", !backup.contains("time")
                                       ? "there is none, so nothing can bring this back"
                                       : "from " + last_backup(backup) + ". Backups stay"});
    return out;
}

void wipe(Client& engine, const std::string& typed) {
    const std::string data = plain(engine.about()["data"]);
    const size_t start = typed.find_first_not_of(' ');
    if (start == typed.npos) throw Error("invalid", "nothing was deleted");
    engine.call("data.wipe", {{"confirm", typed.substr(start, typed.find_last_not_of(' ') + 1 - start)}});
    Workspace().remove_all(data);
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
