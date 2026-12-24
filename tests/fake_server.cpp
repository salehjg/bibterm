// The fake server as a program, for tests of the command line. Prints its address; ends when it is killed.
#include "fake_server.hpp"

#include <unistd.h>

#include <iostream>

int main(int argc, char** argv) {
    FakeServer server;
    if (argc > 1) server.key = argv[1];
    std::cout << server.url() << std::endl << server.openalex() << std::endl;
    for (;;) pause();
}
