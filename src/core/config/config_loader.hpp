// config/config_loader.hpp
//
// Framework configuration parsing (section 8 of server_design.md).
//
// Defines the configuration structs mirroring the JSON schema, the ConfigError
// exception, the default_config() factory, and load_config() which reads a JSON
// file, applies defaults-then-override for every recognised field, and finally
// runs GalaxyConfig::validate().
//
// Only the fields defined in section 8 are recognised; unknown fields are
// ignored silently for forward compatibility. Missing fields fall back to the
// documented defaults. Any out-of-range or invalid value causes load_config()
// to throw ConfigError; the caller (step 7) controls process termination
// (section 8 red line: out-of-bounds terminates startup, silent degradation
// is forbidden). ConfigError is never raised from std::exit/abort here.
#pragma once

#include <stdexcept>
#include <string>
#include <vector>

#include "galaxy_config.h"
#include "galaxy_export.h"

namespace galaxy::core::config {

// Configuration error: raised on file-not-found, JSON parse/type errors, or
// any out-of-range / invalid-enum value (section 8 red line).
class GALAXY_API ConfigError : public std::runtime_error {
public:
    explicit ConfigError(const std::string& message)
        : std::runtime_error(message) {}
};

// server.* configuration (section 8).
struct GALAXY_API ServerConfig {
    int worker_threads = 1;                  // >= 1
    int compute_threads = 1;                 // >= 1
    // HTTP client enable toggle (section 3.1 / 8). The HTTP client is an
    // OPTIONAL capability exposed to game logic / plugins via
    // IGalaxyService::httpRequest for outbound HTTP/HTTPS calls to third-party
    // services (OAuth login, payment verification, push notifications, external
    // APIs). Defaults to false: the HTTP thread pool is NOT started unless the
    // game explicitly opts in -- a plain card-game server should not pay for
    // threads it never uses. Games that need such integration set this to true
    // (sized by http_threads). When false, httpRequest calls return
    // synchronously with error="http_disabled" on the caller's strand.
    bool http_enabled = false;
    int http_threads = 2;                    // >= 1 (ignored when http_enabled=false)
    int http_max_concurrent = 100;           // >= 1 (ignored when http_enabled=false)
    int http_max_response_size = 16777216;   // >= 1, bytes (default 16 MB)
    // HTTPS peer verification toggle (deferred item 35). True (default) enables
    // certificate verification with the system CA store. False disables it;
    // intended only for development against self-signed certificates.
    bool http_https_verify_peer = true;
    int max_message_size = 1048576;          // >= 1, bytes
    int handshake_timeout_sec = 10;          // >= 1
    int max_timers = 10000;                  // >= 1
    int shutdown_timeout_sec = 30;           // >= 1
    int global_strand_warn_threshold = 500;  // >= 1

    struct GALAXY_API Tcp {
        bool enabled = true;
        int port = 7777;                     // 1..65535
        std::string tls_cert = "certs/server.crt";
        std::string tls_key = "certs/server.key";
    } tcp;

    struct GALAXY_API Ws {
        bool enabled = true;
        int port = 7778;                     // 1..65535
        std::string tls_cert = "certs/server.crt";
        std::string tls_key = "certs/server.key";
        int max_frame_size = 1048576;        // >= 1, bytes
        std::vector<std::string> allowed_origins;  // default empty
    } ws;

    int heartbeat_interval_sec = 5;          // >= 1
    int heartbeat_timeout_sec = 120;         // >= heartbeat_interval_sec
};

// security.* configuration (section 8).
struct GALAXY_API SecurityConfig {
    int access_token_expire_sec = 3600;      // >= 1
    int refresh_token_expire_sec = 2592000;  // >= 1
    int bcrypt_cost = 12;                    // 4..31
    int compute_max_queue_size = 256;        // >= 1
    int email_lock_threshold = 5;            // >= 1
    int email_lock_window_min = 15;          // >= 1
    int email_lock_duration_min = 15;        // >= 1
    int ip_lock_threshold = 30;              // >= 1
    int ip_lock_window_min = 15;             // >= 1
    int ip_lock_duration_min = 15;           // >= 1
};

// logic.* configuration (section 8).
struct GALAXY_API LogicConfig {
    // Type selects the game-logic host. "cpp" is the only host implemented
    // today (lua/ts are deferred), so the default points at a working
    // configuration: the sample C++ plugin, which the build installs to
    // bin/<Config>/plugins/. Consumers switch to "lua"/"ts" once those hosts
    // land. Validation: type must be one of {lua, ts, cpp} (config_loader.cpp).
    std::string type = "cpp";                // one of: lua, ts, cpp
    // Path to the logic artefact for the selected host. For "cpp" this is the
    // plugin shared library; for "lua" a script directory/entry; for "ts" the
    // compiled JS bundle. A relative path is resolved against the server
    // executable's directory at startup (section 6.4), so the default
    // "plugins/sample_cpp_plugin<suffix>" locates the plugin next to the
    // binary regardless of the current working directory.
    //
    // The suffix comes from GALAXY_PLUGIN_SUFFIX (generated into
    // galaxy_config.h from CMAKE_SHARED_MODULE_SUFFIX): ".so" on Linux/macOS,
    // ".dll" on Windows. It must not be hard-coded — a literal ".so" made the
    // built-in default point at a file that cannot exist on Windows, and
    // startup aborted with LOG_FATAL before any listener came up.
    std::string path = "plugins/sample_cpp_plugin" GALAXY_PLUGIN_SUFFIX;
};

// matchmaker.* configuration (section 8).
struct GALAXY_API MatchmakerConfig {
    int interval_sec = 1;                    // >= 1
    int timeout_sec = 120;                   // >= 1
    int default_required_players = 2;        // >= 2
    int criteria_expand_interval_sec = 10;   // >= 1
    int criteria_expand_max_rounds = 5;      // >= 0
};

// room.* configuration (section 8).
struct GALAXY_API RoomConfig {
    int max_players_limit = 8;               // >= 2
    int prepare_timeout_minutes = 5;         // >= 0
    int all_disconnect_timeout_sec = 120;    // >= 1
    // PREPARING-phase per-player grace timeout on network disconnect (section
    // 2.2): seat is preserved; if the player does not reconnect within this
    // window the seat is removed and onPlayerLeaveRoom fires. Aligns with
    // mobile card-game industry practice (60s reconnect window) so brief
    // background switches (chat app / phone call) do not forfeit the seat.
    int prepare_disconnect_grace_sec = 60;   // >= 1
    int signal_max_length = 1024;            // >= 1
};

// chat.* configuration (section 8).
struct GALAXY_API ChatConfig {
    int global_cooldown_sec = 5;             // >= 0
    int max_message_length = 4096;           // >= 1
    int message_retention_days = 7;          // >= 0
    int max_dm_channels_per_player = 100;    // >= 1
    int cleanup_interval_sec = 3600;         // >= 1 (retention cleanup cadence)
};

// leaderboard.* configuration (section 8).
struct GALAXY_API LeaderboardConfig {
    int snapshot_interval_sec = 300;         // >= 1
    bool snapshot_strict_version = true;
    int reset_check_interval_sec = 60;       // >= 1
    std::string snapshot_path = "data/leaderboard_snapshot.dat";
};

// notification.* configuration (section 8).
struct GALAXY_API NotificationConfig {
    int max_retention_days = 30;             // >= 0
    int cleanup_interval_sec = 86400;        // >= 1
};

// database.* configuration (section 8).
struct GALAXY_API DatabaseConfig {
    std::string path = "data/galaxy.db";
    bool wal_mode = true;
    int wal_autocheckpoint = 2000;           // >= 0
    int sync_interval_sec = 300;             // >= 1
    int critical_debounce_ms = 100;          // >= 0
    int max_queue_size = 1000;               // >= 1
    int save_block_timeout_ms = 500;         // >= 1
};

// logging.* configuration (section 8).
struct GALAXY_API LoggingConfig {
    bool enabled = true;
    std::string global_level = "INFO";       // one of: DEBUG, INFO, WARN, ERROR, FATAL

    struct GALAXY_API Console {
        bool enabled = true;
        bool color = true;
    } console;

    struct GALAXY_API File {
        bool enabled = true;
        std::string path = "logs/server.log";
        int max_file_size_mb = 10;           // >= 1
        int max_roll_files = 5;              // >= 0
        int flush_interval_sec = 3;          // >= 1
    } file;
};

// Top-level configuration aggregating all sections (section 8).
struct GALAXY_API GalaxyConfig {
    ServerConfig server;
    SecurityConfig security;
    LogicConfig logic;
    MatchmakerConfig matchmaker;
    RoomConfig room;
    ChatConfig chat;
    LeaderboardConfig leaderboard;
    NotificationConfig notification;
    DatabaseConfig database;
    LoggingConfig logging;

    // Validates every numeric field against the bounds defined in section 8
    // and the cross-field / enum constraints. Throws ConfigError on the first
    // violation with a message naming the field, its value, and the allowed
    // range or set.
    void validate() const;
};

// Returns a GalaxyConfig with all fields set to the section 8 defaults.
GALAXY_API GalaxyConfig default_config();

// Loads and validates the JSON configuration file at `json_path`. Missing
// fields fall back to defaults; unknown fields are ignored. Throws ConfigError
// on file-not-found, JSON parse/type errors, or any validation failure.
GALAXY_API GalaxyConfig load_config(const std::string& json_path);

}  // namespace galaxy::core::config
