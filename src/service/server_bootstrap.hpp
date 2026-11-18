// service/server_bootstrap.hpp
//
// Server bootstrap entry point (section 2.6 / 3.1 of server_design.md).
//
// run_server() assembles the full thread model (main_io / db_io / log_io /
// compute pool / HTTP pool), loads and validates the configuration, constructs
// every engine, wires the SessionManager handlers, loads the game-logic host,
// starts the listeners, and drives the ordered shutdown sequence.
//
// The galaxy_server executable (section 9.2) carries no business source files
// of its own; run_server() lives in server_bootstrap.cpp which is compiled
// into the galaxy_bootstrap static library and linked into the executable.
#pragma once

namespace galaxy {

// Parse command-line arguments, load configuration, start the server, block
// until shutdown, and perform the ordered cleanup sequence (section 2.6).
// Returns the process exit code (0 on clean shutdown, 1 on fatal startup
// error or shutdown timeout).
int run_server(int argc, char** argv);

}  // namespace galaxy
