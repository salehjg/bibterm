#include "client/client.hpp"

#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <csignal>
#include <fstream>

#include "rpc/socket.hpp"

extern char** environ;

namespace bt {

static fs::path connection_file() { return user_folder("XDG_CONFIG_HOME", ".config") / "client.json"; }

json saved_connection() {
    return fs::exists(connection_file()) ? json::parse(read_file(connection_file())) : json::object();
}

void save_connection(const json& connection) {
    fs::create_directories(connection_file().parent_path());
    write_file(connection_file(), connection.dump(2) + "\n");
}

// The engine installed next to this program, or else the one in PATH.
static std::string local_engine() {
    std::error_code error;
    const fs::path here = fs::read_symlink("/proc/self/exe", error).parent_path() / "bibterm-engine";
    return !error && fs::exists(here) ? here.string() : "bibterm-engine";
}

static std::string device_name() {
    char name[256] = "";
    gethostname(name, sizeof name - 1);
    return name;
}

static std::vector<std::string> engine_command(const json& connection) {
    std::vector<std::string> arguments{"--stdio"};
    if (connection.contains("data")) arguments.insert(arguments.end(), {"--data", connection["data"]});
    if (!connection.contains("ssh")) {
        arguments.insert(arguments.begin(), local_engine());
        return arguments;
    }
    // Any shell may run this on the other side, and its PATH often lacks ~/.local/bin.
    std::string remote =
        "exec sh -c 'PATH=\"$HOME/.local/bin:$PATH\"; exec bibterm-engine \"$@\"' bibterm-engine";
    for (auto& argument : arguments) {
        remote += " '";
        for (char c : argument) remote += c == '\'' ? std::string("'\\''") : std::string(1, c);
        remote += "'";
    }
    // The options undo settings for interactive use that would get in the way.
    return {"ssh", "-T", "-oRemoteCommand=none", "-oClearAllForwardings=yes", "--", connection["ssh"],
            remote};
}

Client::Client(const json& connection) {
    std::signal(SIGPIPE, SIG_IGN);
    if (connection.contains("socket")) {
        if (connection.contains("data"))
            throw Error("invalid", "the engine behind the socket has already chosen its data folder");
        in_ = connect_socket(connection["socket"].get<std::string>());
        out_ = fcntl(in_, F_DUPFD_CLOEXEC, 0);
    } else {
        start(engine_command(connection));
    }
    channel_.emplace(in_, out_);
    try {
        channel_->await_greeting();
        about_ = call("hello", {{"device", device_name()}});
        if (about_.at("protocol") != 1)
            throw Error("failed", "the engine speaks another protocol version; update both programs");
    } catch (const Error& e) {
        const int status = stop();
        if (e.code != "unreachable" || !connection.contains("ssh")) throw;
        const std::string host = connection["ssh"];
        throw Error("unreachable", status == 255   ? "ssh cannot connect to " + host
                                   : status == 127 ? "bibterm-engine is not installed on " + host
                                                   : "no answer from bibterm-engine on " + host);
    } catch (...) {
        stop();
        throw;
    }
}

Client::~Client() { stop(); }

void Client::start(const std::vector<std::string>& command) {
    int to[2], from[2];
    if (pipe2(to, O_CLOEXEC) != 0) fail_errno("pipe");
    if (pipe2(from, O_CLOEXEC) != 0) fail_errno("pipe");
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, to[0], 0);
    posix_spawn_file_actions_adddup2(&actions, from[1], 1);
    std::vector<char*> arguments;
    for (auto& argument : command) arguments.push_back(const_cast<char*>(argument.c_str()));
    arguments.push_back(nullptr);
    const int result = posix_spawnp(&process_, arguments[0], &actions, nullptr, arguments.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    close(to[0]);
    close(from[1]);
    out_ = to[1];
    in_ = from[0];
    if (result != 0) {
        process_ = -1;
        stop();
        errno = result;
        fail_errno("cannot start " + command[0]);
    }
}

int Client::stop() {
    close(out_);  // the engine finishes when its input ends
    close(in_);
    int status = 0;
    if (process_ > 0) waitpid(process_, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

json Client::answer(const std::function<void(const std::string&)>& on_text) {
    auto message = channel_->receive();
    for (; message && message->contains("method"); message = channel_->receive())
        if (on_text) on_text(message->at("params").at("text"));
    if (!message) throw Error("unreachable", "the engine closed the connection");
    if (message->contains("error")) {
        const json& error = message->at("error");
        const json data = error.value("data", json::object());
        throw Error(data.value("code", "failed"), error.value("message", "unknown error"),
                    data.value("detail", json()));
    }
    return message->at("result");
}

json Client::call(const std::string& method, const json& params,
                  const std::function<void(const std::string&)>& on_text) {
    channel_->send({{"jsonrpc", "2.0"}, {"id", ++next_id_}, {"method", method}, {"params", params}});
    return answer(on_text);
}

json Client::send(const std::string& method, const json& params, const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in || fs::is_directory(file)) throw Error("not_found", "cannot read " + file.string());
    channel_->send({{"jsonrpc", "2.0"}, {"id", ++next_id_}, {"method", method}, {"params", params}}, in,
                   fs::file_size(file));
    return answer();
}

json Client::receive(const std::string& method, const json& params, const fs::path& target) {
    json result = call(method, params);
    fs::path temporary = target;
    temporary += ".part-" + new_id();
    Sha256 sum;
    {
        std::ofstream out(temporary, std::ios::binary);
        channel_->read_body([&](std::string_view piece) {
            sum.update(piece);
            out.write(piece.data(), static_cast<std::streamsize>(piece.size()));
        });
        if (!out.flush()) {
            fs::remove(temporary);
            throw Error("failed", "cannot write " + target.string());
        }
    }
    if (result.at("hash") != sum.hex()) {
        fs::remove(temporary);
        throw Error("damaged", "this file is damaged on the server; run: bibterm check");
    }
    fs::rename(temporary, target);
    return result;
}

static fs::path memory_file(const std::string& name) {
    return user_folder("XDG_STATE_HOME", ".local/state") / (name + ".json");
}
json remembered(const std::string& name, const json& otherwise) {
    const json value =
        fs::exists(memory_file(name)) ? json::parse(read_file(memory_file(name)), nullptr, false) : json();
    return value.type() == otherwise.type() || otherwise.is_null() ? value : otherwise;
}
void remember(const std::string& name, const json& value) {
    fs::create_directories(memory_file(name).parent_path());
    write_file(memory_file(name), value.dump() + "\n");
}

}  // namespace bt
