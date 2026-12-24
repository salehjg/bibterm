#pragma once
// Runs helper programs.

#include <vector>

#include "core/util.hpp"

namespace bt {

struct Finished {
    int status = -1;  // the exit status, or -1 if it crashed or had to be stopped
    std::string output;
    bool timed_out = false;
};
// `command[0]` is the full path. What it prints before a problem is returned too.
Finished run_program(const std::vector<std::string>& command, int seconds);

fs::path own_folder();  // where this program is installed

}  // namespace bt
