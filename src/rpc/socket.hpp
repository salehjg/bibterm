#pragma once
// Unix sockets, which ssh can forward. Both functions return a file descriptor.

#include "core/util.hpp"

namespace bt {

int connect_socket(const fs::path& path);
int listen_socket(const fs::path& path);  // only this user can connect; replaces a leftover socket

}  // namespace bt
