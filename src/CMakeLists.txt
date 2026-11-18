# src/CMakeLists.txt
#
# Aggregates the framework's module subdirectories. Each module owns its own
# CMakeLists.txt and is built as a STATIC library with the `galaxy_` prefix
# (section 9.2). Modules are added here as they come online.

add_subdirectory(core)
add_subdirectory(db)
add_subdirectory(storage)
add_subdirectory(net)
add_subdirectory(account)
add_subdirectory(room)
add_subdirectory(leaderboard)
add_subdirectory(http)
# Step 5 batch 3 engines (server_design.md sections 2.4 / 2.5 / 2.7 / 2.8).
# Added after their PRIVATE dependencies (db, net, room, leaderboard) are
# already available.
add_subdirectory(chat)
add_subdirectory(match)
add_subdirectory(notification)
add_subdirectory(tournament)
# Step 6 batch 2: framework service aggregation layer (server_design.md
# section 6.1). Depends on every business engine + core utilities, so it is
# added last.
add_subdirectory(service)
# Step 6 batch 4: three language host implementations (server_design.md
# section 6.4). Depends on galaxy_service (GalaxyServiceImpl for
# register_handler/register_rpc thunks) and galaxy_core (platform layer for
# dynamic library loading). Added after galaxy_service.
add_subdirectory(host)
