#pragma once
// A connection to an engine, for any C++ frontend.

#include <sys/types.h>

#include <map>
#include "rpc/channel.hpp"

namespace bt {

class Client {
  public:
    // `connection` says where the engine is: {} for this machine, {"ssh": "HOST"} or {"socket": "PATH"}.
    // "data" can name a data folder on that machine; otherwise the engine there decides.
    explicit Client(const json& connection);
    // Client({{"ssh", "x"}}) is ambiguous for some compilers. This makes it so for all: write json{{"ssh",
    // "x"}}.
    explicit Client(const std::map<std::string, std::string>&) = delete;
    ~Client();
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    // `on_text` gets what the engine sends before the answer is complete, if "stream" is true in `params`.
    json call(const std::string& method, const json& params = json::object(),
              const std::function<void(const std::string&)>& on_text = nullptr);
    // Calls that send a file along, or receive one, whose content is then compared with the "hash" in the
    // answer.
    json send(const std::string& method, const json& params, const fs::path& file);
    json receive(const std::string& method, const json& params, const fs::path& target);
    std::string upload(const fs::path& file) { return send("blob.put", json::object(), file).at("hash"); }
    void download(const std::string& hash, const fs::path& target) {
        receive("blob.get", {{"hash", hash}}, target);
    }
    const json& about() const { return about_; }  // what the engine said about itself

  private:
    void start(const std::vector<std::string>& command);
    int stop();  // returns the exit status of the process, if there was one
    json answer(const std::function<void(const std::string&)>& on_text = nullptr);

    int64_t next_id_ = 0;
    pid_t process_ = -1;
    int in_ = -1, out_ = -1;
    std::optional<Channel> channel_;
    json about_;
};

// The connection this machine uses, chosen with `bibterm connect`.
json saved_connection();
void save_connection(const json& connection);

// Small things a frontend remembers on this machine, such as where backups go. Losing them does no harm.
json remembered(const std::string& name, const json& otherwise = nullptr);
void remember(const std::string& name, const json& value);
}  // namespace bt
