#include "core/process.hpp"

#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <csignal>

namespace bt {

Finished run_program(const std::vector<std::string>& command, int seconds) {
    std::vector<char*> arguments;
    for (auto& a : command) arguments.push_back(const_cast<char*>(a.c_str()));
    arguments.push_back(nullptr);
    int ends[2];
    if (pipe2(ends, O_CLOEXEC) != 0) fail_errno("cannot start " + command[0]);
    const pid_t child = fork();
    if (child < 0) fail_errno("cannot start " + command[0]);
    if (child == 0) {
        const int nothing = open("/dev/null", O_RDWR);
        dup2(nothing, 0);
        dup2(ends[1], 1);
        dup2(nothing, 2);
        std::signal(SIGPIPE, SIG_DFL);
        execv(arguments[0], arguments.data());
        _exit(127);
    }
    close(ends[1]);
    using Clock = std::chrono::steady_clock;
    const auto end = Clock::now() + std::chrono::seconds(seconds);
    Finished result;
    char buffer[1 << 16];
    for (;;) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(end - Clock::now()).count();
        pollfd ready{ends[0], POLLIN, 0};
        const int state = left > 0 ? poll(&ready, 1, static_cast<int>(left)) : 0;
        if (state < 0 && errno == EINTR) continue;
        const ssize_t n = state > 0 ? read(ends[0], buffer, sizeof buffer) : -1;
        if (n == 0) break;
        if (n < 0) {
            result.timed_out = true;
            kill(child, SIGKILL);
            break;
        }
        result.output.append(buffer, static_cast<size_t>(n));
    }
    close(ends[0]);
    int status = 0;
    while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
    }
    if (WIFEXITED(status)) result.status = WEXITSTATUS(status);
    return result;
}

fs::path own_folder() { return fs::read_symlink("/proc/self/exe").parent_path(); }

}  // namespace bt
