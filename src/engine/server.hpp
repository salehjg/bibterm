#pragma once
#include "engine/engine.hpp"
#include "rpc/channel.hpp"

namespace bt {

// Answers the requests of one client until it disconnects.
void serve(Engine& engine, Channel& channel);

}  // namespace bt
