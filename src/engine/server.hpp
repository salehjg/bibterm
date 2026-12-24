#pragma once
#include "engine/engine.hpp"
#include "rpc/channel.hpp"

namespace bt {

// Answers the requests of one client until it disconnects. `engine` opens the data folder on first use, so
// that the client is told if this fails. `after_request` runs when an answer has been sent.
void serve(
    Channel& channel, const std::function<Engine&()>& engine,
    const std::function<void(Engine&)>& after_request = [](Engine&) {});

}  // namespace bt
