#include "rpc/channel.hpp"

#include <poll.h>
#include <unistd.h>

#include <cerrno>

namespace bt {

static constexpr size_t kPiece = 256 << 10;
static constexpr size_t kMaxFrame = 256 << 20;  // protects against garbage in place of a length

void Channel::greet() { write_all(out_, kGreeting); }

void Channel::await_greeting() {
    std::string seen;
    for (char c; seen.size() < (64 << 10) && read_exactly(&c, 1);) {
        seen += c;
        if (seen.ends_with(kGreeting)) return;
    }
    if (seen.empty()) throw Error("unreachable", "the engine did not start");
    throw Error("unreachable", "this is not a bibterm engine; it said: " + seen.substr(0, 500));
}

void Channel::send_frame(char kind, std::string_view data) {
    const auto size = static_cast<uint32_t>(data.size());
    std::string frame{kind, static_cast<char>(size >> 24), static_cast<char>(size >> 16),
                      static_cast<char>(size >> 8), static_cast<char>(size)};
    try {
        write_all(out_, frame.append(data));
    } catch (const Error&) {  // the other side is gone, and only then
        throw Error("unreachable", "connection lost");
    }
}

void Channel::send(const json& message) { send_frame('J', text(message)); }

void Channel::send(json message, std::istream& body, uint64_t size) {
    message["bytes"] = size;
    send(message);
    std::string piece(kPiece, '\0');
    while (size > 0) {
        body.read(piece.data(), static_cast<std::streamsize>(std::min<uint64_t>(kPiece, size)));
        const auto n = static_cast<size_t>(body.gcount());
        if (n == 0) throw Error("failed", "the file became shorter while it was sent");
        send_frame('B', {piece.data(), n});
        size -= n;
    }
}

bool Channel::read_exactly(char* data, size_t size) {
    for (size_t done = 0; done < size;) {
        const ssize_t n = read(in_, data + done, size - done);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) throw Error("unreachable", "connection lost");
        if (n == 0 && done == 0) return false;
        if (n == 0) throw Error("unreachable", "connection lost");
        done += static_cast<size_t>(n);
    }
    return true;
}

bool Channel::readable(int milliseconds) const {
    pollfd input{in_, POLLIN, 0};
    return poll(&input, 1, milliseconds) > 0;
}

std::string Channel::read_frame(char kind, bool* closed) {
    unsigned char head[5];
    if (!read_exactly(reinterpret_cast<char*>(head), sizeof head)) {
        if (!closed) throw Error("unreachable", "connection lost");
        *closed = true;
        return "";
    }
    const size_t size = size_t{head[1]} << 24 | size_t{head[2]} << 16 | size_t{head[3]} << 8 | head[4];
    if (head[0] != static_cast<unsigned char>(kind) || size > kMaxFrame)
        throw Error("failed", "the connection sent something unexpected");
    std::string data(size, '\0');
    if (size > 0 && !read_exactly(data.data(), size)) throw Error("unreachable", "connection lost");
    return data;
}

std::optional<json> Channel::receive() {
    read_body([](std::string_view) {});
    bool closed = false;
    const std::string data = read_frame('J', &closed);
    if (closed) return std::nullopt;
    json message = json::parse(data, nullptr, false);
    if (!message.is_object()) throw Error("failed", "the connection sent something unexpected");
    body_ = message.value("bytes", uint64_t{0});
    return message;
}

void Channel::read_body(const std::function<void(std::string_view)>& piece) {
    while (body_ > 0) {
        const std::string data = read_frame('B');
        if (data.empty() || data.size() > body_)
            throw Error("failed", "the connection sent something unexpected");
        body_ -= data.size();
        piece(data);
    }
}

}  // namespace bt
