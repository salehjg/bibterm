#pragma once
// Messages over a pair of file descriptors: pipes, an ssh connection or a socket.
//
// A frame is one byte for its kind (J: JSON, B: binary), four bytes for its length (big-endian) and the data.
// A JSON message with "bytes": n is followed by binary frames with n bytes in total.

#include <functional>
#include <istream>
#include <optional>

#include "core/util.hpp"

namespace bt {

inline constexpr std::string_view kGreeting = "BIBTERM/1\n";  // the engine sends this first

class Channel {
  public:
    Channel(int in, int out) : in_(in), out_(out) {}

    void greet();           // engine side
    void await_greeting();  // client side: skips anything a remote shell printed before it

    void send(const json& message);
    void send(json message, std::istream& body, uint64_t size);
    std::optional<json> receive();  // nothing when the other side has closed

    // True as soon as something can be received or the other side has closed.
    bool readable(int milliseconds) const;

    // The binary part of the last received message, in pieces. What is not read is skipped by receive().
    uint64_t body_size() const { return body_; }
    void read_body(const std::function<void(std::string_view)>& piece);

  private:
    void send_frame(char kind, std::string_view data);
    bool read_exactly(char* data, size_t size);  // false when closed before the first byte
    std::string read_frame(char kind, bool* closed = nullptr);

    int in_, out_;
    uint64_t body_ = 0;
};

}  // namespace bt
