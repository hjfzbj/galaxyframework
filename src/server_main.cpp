// GalaxyFramework server entry point.
//
// Thin shim that delegates to galaxy::run_server() (implemented in the
// galaxy_bootstrap module library). Per section 9.2 of server_design.md,
// galaxy_server carries NO business source files; this file is only the
// main() trampoline.

#include <cstdio>
#include "server_bootstrap.hpp"

int main(int argc, char** argv) {
    // Line-buffered stdout so console command output (std::printf in
    // handle_console_command) is flushed immediately when the server runs
    // with piped stdout (section 2.6: console commands print to stdout).
    setvbuf(stdout, nullptr, _IOLBF, 0);
    return galaxy::run_server(argc, argv);
}
