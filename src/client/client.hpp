#pragma once
// A connection to an engine, for any C++ frontend.

#include <sys/types.h>

#include "rpc/channel.hpp"

namespace bt {

class Client {
  public:
    // Starts `command` and talks to it over its standard input and output.
    explicit Client(const std::vector<std::string>& command);
    ~Client();
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    json call(const std::string& method, const json& params = json::object());
    std::string upload(const fs::path& file);                        // returns the hash
    void download(const std::string& hash, const fs::path& target);  // checks the content

  private:
    json answer();
    int64_t next_id_ = 0;
    pid_t process_ = -1;
    int in_ = -1, out_ = -1;
    std::optional<Channel> channel_;
};

// The engine installed next to this program, or else the one in PATH.
std::string local_engine();
std::string device_name();

}  // namespace bt
