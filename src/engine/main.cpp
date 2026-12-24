#include <CLI11.hpp>
#include <csignal>
#include <cstdio>
#include <cstdlib>

#include "engine/server.hpp"

using namespace bt;

static fs::path home() {
    const char* value = std::getenv("HOME");
    if (!value || !*value) throw Error("failed", "HOME is not set");
    return value;
}

static fs::path xdg(const char* variable, const char* fallback) {
    const char* value = std::getenv(variable);
    return (value && *value == '/' ? fs::path(value) : home() / fallback) / "bibterm";
}

// The data folder's location is known only outside of it: option, environment, config file, default.
static fs::path data_folder(const std::string& option) {
    const fs::path config = xdg("XDG_CONFIG_HOME", ".config") / "engine.json";
    const char* variable = std::getenv("BIBTERM_DATA");
    if (!option.empty()) return fs::absolute(option);
    if (variable && *variable) return fs::absolute(variable);
    if (fs::exists(config)) return json::parse(read_file(config)).at("data").get<std::string>();
    return xdg("XDG_DATA_HOME", ".local/share");
}

static bool has_data(const fs::path& folder) {
    return fs::exists(folder / "bibterm.db") || Journal::exists(folder / "journal");
}

static void init(const std::string& option) {
    const fs::path data = data_folder(option), folder = xdg("XDG_CONFIG_HOME", ".config");
    if (fs::exists(data) && !fs::is_empty(data) && !has_data(data))
        throw Error("invalid", data.string() + " already contains something else");
    Engine engine(data);
    fs::create_directories(folder);
    write_file(folder / "engine.json", json{{"data", data.string()}}.dump(2) + "\n");
    std::printf("Data folder: %s\n", data.c_str());
}

int main(int argc, char** argv) {
    CLI::App app{"bibterm-engine: manages a bibterm data folder. Clients start it by themselves."};
    app.set_version_flag("--version", BIBTERM_VERSION);
    app.require_subcommand(0, 1);
    app.fallthrough();
    std::string data;
    bool stdio = false;
    app.add_option("--data", data, "Data folder (default: BIBTERM_DATA, then the folder chosen with init)");
    app.add_flag("--stdio", stdio, "Serve one client over standard input and output");
    auto* init_command = app.add_subcommand("init", "Create a data folder and use it from now on");
    auto* rebuild_command =
        app.add_subcommand("rebuild", "Rebuild a damaged or lost database from its journal");
    CLI11_PARSE(app, argc, argv);

    std::signal(SIGPIPE, SIG_IGN);  // a client that disappears is noticed as a failed write
    try {
        if (*init_command) {
            init(data);
        } else if (*rebuild_command) {
            const json result = Engine::rebuild(data_folder(data));
            std::printf("Restored %s changes. The old database, if any, was kept as %s\n",
                        text(result["changes"]).c_str(), result["old_database"].get<std::string>().c_str());
            for (auto& place : result["damaged_lines"])
                std::printf("Skipped a damaged line: %s\n", text(place).c_str());
        } else if (stdio) {
            const fs::path folder = data_folder(data);
            // A typing mistake or a disk that is not mounted must not look like an empty library.
            if (!has_data(folder) && folder != xdg("XDG_DATA_HOME", ".local/share"))
                throw Error("not_found", "there is no bibterm data in " + folder.string() +
                                             "; to start there, run: bibterm-engine init --data DIR");
            Engine engine(folder);
            Channel channel(0, 1);
            serve(engine, channel);
        } else {
            std::fputs(app.help().c_str(), stdout);
        }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "bibterm-engine: %s\n", e.what());
        return 1;
    }
}
