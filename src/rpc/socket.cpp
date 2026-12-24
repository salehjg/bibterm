#include "rpc/socket.hpp"

#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace bt {

static sockaddr_un address(const fs::path& path) {
    sockaddr_un result{};
    result.sun_family = AF_UNIX;
    const std::string name = path.string();
    if (name.size() >= sizeof result.sun_path)
        throw Error("invalid", "this path is too long for a socket: " + name);
    name.copy(result.sun_path, name.size());
    return result;
}

static int open_socket() {
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) fail_errno("cannot create a socket");
    return fd;
}

int connect_socket(const fs::path& path) {
    const sockaddr_un to = address(path);
    const int fd = open_socket();
    if (connect(fd, reinterpret_cast<const sockaddr*>(&to), sizeof to) == 0) return fd;
    close(fd);
    throw Error("unreachable", "no engine is listening on " + path.string());
}

int listen_socket(const fs::path& path) {
    const sockaddr_un at = address(path);
    if (fs::is_socket(path)) fs::remove(path);
    const int fd = open_socket();
    const mode_t before = umask(0177);
    const bool ok = bind(fd, reinterpret_cast<const sockaddr*>(&at), sizeof at) == 0 && listen(fd, 64) == 0;
    umask(before);
    if (ok) return fd;
    close(fd);
    fail_errno("cannot listen on " + path.string());
}

}  // namespace bt
