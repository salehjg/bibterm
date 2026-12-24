#include "client/client.hpp"

#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <csignal>
#include <fstream>

extern char** environ;

namespace bt {

Client::Client(const std::vector<std::string>& command) {
    std::signal(SIGPIPE, SIG_IGN);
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
        close(in_);
        close(out_);
        errno = result;
        fail_errno("cannot start " + command[0]);
    }
    channel_.emplace(in_, out_);
    try {
        channel_->await_greeting();
        const json hello = call("hello", {{"device", device_name()}});
        if (hello.at("protocol") != 1)
            throw Error("failed", "the engine speaks another protocol version; update both programs");
    } catch (...) {
        close(in_);
        close(out_);
        waitpid(process_, nullptr, 0);
        throw;
    }
}

Client::~Client() {
    close(out_);  // the engine finishes when its input ends
    close(in_);
    waitpid(process_, nullptr, 0);
}

json Client::answer() {
    auto message = channel_->receive();
    if (!message) throw Error("failed", "the engine closed the connection");
    if (message->contains("error")) {
        const json& error = message->at("error");
        const json data = error.value("data", json::object());
        throw Error(data.value("code", "failed"), error.value("message", "unknown error"),
                    data.value("detail", json()));
    }
    return message->at("result");
}

json Client::call(const std::string& method, const json& params) {
    channel_->send({{"jsonrpc", "2.0"}, {"id", ++next_id_}, {"method", method}, {"params", params}});
    return answer();
}

std::string Client::upload(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in || fs::is_directory(file)) throw Error("not_found", "cannot read " + file.string());
    channel_->send({{"jsonrpc", "2.0"}, {"id", ++next_id_}, {"method", "blob.put"}}, in, fs::file_size(file));
    return answer().at("hash");
}

void Client::download(const std::string& hash, const fs::path& target) {
    call("blob.get", {{"hash", hash}});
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
    if (sum.hex() != hash) {
        fs::remove(temporary);
        throw Error("damaged", "this file is damaged on the server; run: bibterm check");
    }
    fs::rename(temporary, target);
}

std::string local_engine() {
    std::error_code error;
    const fs::path here = fs::read_symlink("/proc/self/exe", error).parent_path() / "bibterm-engine";
    return !error && fs::exists(here) ? here.string() : "bibterm-engine";
}

std::string device_name() {
    char name[256] = "";
    gethostname(name, sizeof name - 1);
    return name;
}

}  // namespace bt
