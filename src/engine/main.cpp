#include <fcntl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include <CLI11.hpp>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>

#include "engine/location.hpp"
#include "engine/server.hpp"
#include "rpc/socket.hpp"

using namespace bt;

static void init(const std::string& option) {
    const fs::path data = data_folder(option);
    if (!has_data(data)) create_data(data);
    use_data(data);
    std::printf("Data folder: %s\n", data.c_str());
}

// Reading documents takes longer than a client may stay. So a process of its own does it and then ends.
static void start_work(Engine& engine, const fs::path& data) {
    using Clock = std::chrono::steady_clock;
    static std::optional<Clock::time_point> last;
    if ((last && Clock::now() - *last < std::chrono::seconds(5)) || !engine.work_waiting()) return;
    last = Clock::now();
    const pid_t child = fork();
    if (child == 0) {
        setsid();  // it outlives the connection
        if (fork() != 0) _exit(0);
        const int nothing = open("/dev/null", O_RDWR);
        for (int fd : {0, 1, 2}) dup2(nothing, fd);
        if (nice(10) == -1) errno = 0;
        execl("/proc/self/exe", "bibterm-engine", "work", "--data", data.c_str(), nullptr);
        _exit(127);
    }
    if (child > 0) waitpid(child, nullptr, 0);
}

static void serve_client(const std::string& option) {
    Channel channel(0, 1);
    std::optional<Engine> engine;
    fs::path folder;
    auto opened = [&]() -> Engine& {
        if (engine) return *engine;
        folder = data_folder(option);
        // A typing mistake or a disk that is not mounted must not look like an empty library.
        if (!has_data(folder) && folder != user_folder("XDG_DATA_HOME", ".local/share"))
            throw Error("not_found", "there is no bibterm data in " + folder.string() +
                                         "; to start there, run: bibterm-engine init --data DIR");
        engine.emplace(folder).folder_is_given = is_given(option);
        return *engine;
    };
    try {
        serve(channel, opened, [&](Engine& e) { start_work(e, folder); });
    } catch (const Error& e) {
        if (e.code != "unreachable") throw;  // else the client is gone, which is how every connection ends
    }
}

// Every client gets an engine process of its own, just as over ssh.
[[noreturn]] static void listen(const fs::path& path, const std::string& option) {
    const FileLock lock(path.string() + ".lock", FileLock::exclusive_soon);  // so an old socket is a leftover
    const int listener = listen_socket(path);
    std::signal(SIGCHLD, SIG_IGN);  // the system cleans up after them
    for (;;) {
        const int client = accept4(listener, nullptr, nullptr, SOCK_CLOEXEC);
        if (client < 0) {
            if (errno != EINTR && errno != ECONNABORTED) sleep(1);  // e.g. too many open files: may pass
            continue;
        }
        if (fork() == 0) {
            dup2(client, 0);
            dup2(client, 1);
            std::signal(SIGCHLD, SIG_DFL);
            const char* data = option.empty() ? nullptr : "--data";
            execl("/proc/self/exe", "bibterm-engine", "--stdio", data, option.c_str(), nullptr);
            _exit(127);
        }
        close(client);
    }
}

int main(int argc, char** argv) {
    CLI::App app{"bibterm-engine: manages a bibterm data folder. Clients start it by themselves."};
    app.set_version_flag("--version", BIBTERM_VERSION);
    app.require_subcommand(0, 1);
    app.fallthrough();
    std::string data, socket;
    bool stdio = false;
    app.add_option("--data", data, "Data folder (default: BIBTERM_DATA, then the folder chosen with init)");
    app.add_flag("--stdio", stdio, "Serve one client over standard input and output");
    app.add_option("--listen", socket, "Serve many clients on this Unix socket, which ssh -L can forward");
    auto* init_command = app.add_subcommand("init", "Create a data folder and use it from now on");
    auto* rebuild_command =
        app.add_subcommand("rebuild", "Rebuild a damaged or lost database from its journal");
    auto* work_command = app.add_subcommand(
        "work", "Read new documents and try lookups again; clients start this by themselves");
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
        } else if (*work_command) {
            if (!Engine(data_folder(data)).work()) std::puts("Another process is already working");
        } else if (stdio) {
            serve_client(data);
        } else if (!socket.empty()) {
            listen(fs::absolute(socket), data);
        } else {
            std::fputs(app.help().c_str(), stdout);
        }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "bibterm-engine: %s\n", e.what());
        return 1;
    }
}
