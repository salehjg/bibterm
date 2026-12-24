#pragma once
#include "engine/engine.hpp"
#include "rpc/channel.hpp"

namespace bt {

// Answers the requests of one client until it disconnects. `engine` opens the data folder on first use, so
// that the client is told if this fails.
void serve(Channel& channel, const std::function<Engine&()>& engine);

}  // namespace bt
