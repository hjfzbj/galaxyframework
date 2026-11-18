// config/config_loader.cpp
//
// Implementation of the framework configuration parser (section 8 of
// server_design.md). Reads a JSON config file, fills the GalaxyConfig structs
// starting from default_config() and overriding only the keys present in each
// section, then runs GalaxyConfig::validate(). Unknown fields are ignored for
// forward compatibility. JSON parse/type errors and out-of-range values are
// surfaced as ConfigError exceptions so the caller (step 7) controls process
// termination.
#include "config/config_loader.hpp"

#include <exception>
#include <fstream>
#include <initializer_list>
#include <sstream>
#include <string>

#include <nlohmann/json.hpp>

namespace galaxy::core::config {

namespace {

// Throws ConfigError naming the field if value < lo.
void check_min(const char* field, int value, int lo) {
    if (value < lo) {
        throw ConfigError(std::string("config field '") + field + "' = " +
                          std::to_string(value) + " is below the minimum " +
                          std::to_string(lo));
    }
}

// Throws ConfigError naming the field if value < lo or value > hi.
void check_range(const char* field, int value, int lo, int hi) {
    if (value < lo || value > hi) {
        throw ConfigError(std::string("config field '") + field + "' = " +
                          std::to_string(value) + " is out of range [" +
                          std::to_string(lo) + ", " + std::to_string(hi) + "]");
    }
}

// Throws ConfigError naming the field if value is not one of the allowed
// strings.
void check_one_of(const char* field, const std::string& value,
                  std::initializer_list<const char*> allowed) {
    for (const char* candidate : allowed) {
        if (value == candidate) {
            return;
        }
    }
    std::string list;
    for (const char* candidate : allowed) {
        if (!list.empty()) {
            list += ", ";
        }
        list += candidate;
    }
    throw ConfigError(std::string("config field '") + field + "' = '" + value +
                      "' is not one of [" + list + "]");
}

}  // namespace

GalaxyConfig default_config() {
    return GalaxyConfig{};
}

void GalaxyConfig::validate() const {
    // server.*
    check_min("server.worker_threads", server.worker_threads, 1);
    check_min("server.compute_threads", server.compute_threads, 1);
    // http_threads / http_max_concurrent are only meaningful when the HTTP
    // client is enabled. When disabled, the HttpClient is not constructed and
    // these values are ignored, so skip their validation to allow configs that
    // omit them (or set them to 0) when http_enabled=false.
    if (server.http_enabled) {
        check_min("server.http_threads", server.http_threads, 1);
        check_min("server.http_max_concurrent", server.http_max_concurrent, 1);
        check_min("server.http_max_response_size",
                  server.http_max_response_size, 1);
    }
    check_min("server.max_message_size", server.max_message_size, 1);
    check_min("server.handshake_timeout_sec", server.handshake_timeout_sec, 1);
    check_min("server.max_timers", server.max_timers, 1);
    check_min("server.shutdown_timeout_sec", server.shutdown_timeout_sec, 1);
    check_min("server.global_strand_warn_threshold",
              server.global_strand_warn_threshold, 1);
    check_range("server.tcp.port", server.tcp.port, 1, 65535);
    check_range("server.ws.port", server.ws.port, 1, 65535);
    check_min("server.ws.max_frame_size", server.ws.max_frame_size, 1);
    check_min("server.heartbeat_interval_sec", server.heartbeat_interval_sec, 1);
    if (server.heartbeat_timeout_sec < server.heartbeat_interval_sec) {
        throw ConfigError(
            std::string("config field 'server.heartbeat_timeout_sec' = ") +
            std::to_string(server.heartbeat_timeout_sec) +
            " must be >= server.heartbeat_interval_sec (= " +
            std::to_string(server.heartbeat_interval_sec) + ")");
    }
    // heartbeat_timeout_sec must be >= handshake_timeout_sec so that a
    // Phase-1 client (pre-version-check) is never killed by the heartbeat
    // idle timer before the handshake timer fires (section 4.5).
    if (server.heartbeat_timeout_sec < server.handshake_timeout_sec) {
        throw ConfigError(
            std::string("config field 'server.heartbeat_timeout_sec' = ") +
            std::to_string(server.heartbeat_timeout_sec) +
            " must be >= server.handshake_timeout_sec (= " +
            std::to_string(server.handshake_timeout_sec) + ")");
    }

    // security.*
    check_min("security.access_token_expire_sec",
              security.access_token_expire_sec, 1);
    check_min("security.refresh_token_expire_sec",
              security.refresh_token_expire_sec, 1);
    check_range("security.bcrypt_cost", security.bcrypt_cost, 4, 31);
    check_min("security.compute_max_queue_size",
              security.compute_max_queue_size, 1);
    check_min("security.email_lock_threshold", security.email_lock_threshold, 1);
    check_min("security.email_lock_window_min", security.email_lock_window_min, 1);
    check_min("security.email_lock_duration_min",
              security.email_lock_duration_min, 1);
    check_min("security.ip_lock_threshold", security.ip_lock_threshold, 1);
    check_min("security.ip_lock_window_min", security.ip_lock_window_min, 1);
    check_min("security.ip_lock_duration_min", security.ip_lock_duration_min, 1);

    // logic.*
    check_one_of("logic.type", logic.type, {"lua", "ts", "cpp"});

    // matchmaker.*
    check_min("matchmaker.interval_sec", matchmaker.interval_sec, 1);
    check_min("matchmaker.timeout_sec", matchmaker.timeout_sec, 1);
    check_min("matchmaker.default_required_players",
              matchmaker.default_required_players, 2);
    check_min("matchmaker.criteria_expand_interval_sec",
              matchmaker.criteria_expand_interval_sec, 1);
    check_min("matchmaker.criteria_expand_max_rounds",
              matchmaker.criteria_expand_max_rounds, 0);

    // room.*
    check_min("room.max_players_limit", room.max_players_limit, 2);
    check_min("room.prepare_timeout_minutes", room.prepare_timeout_minutes, 0);
    check_min("room.all_disconnect_timeout_sec",
              room.all_disconnect_timeout_sec, 1);
    check_min("room.prepare_disconnect_grace_sec",
              room.prepare_disconnect_grace_sec, 1);
    check_min("room.signal_max_length", room.signal_max_length, 1);

    // chat.*
    check_min("chat.global_cooldown_sec", chat.global_cooldown_sec, 0);
    check_min("chat.max_message_length", chat.max_message_length, 1);
    check_min("chat.message_retention_days", chat.message_retention_days, 0);
    check_min("chat.max_dm_channels_per_player",
              chat.max_dm_channels_per_player, 1);
    check_min("chat.cleanup_interval_sec", chat.cleanup_interval_sec, 1);

    // leaderboard.*
    check_min("leaderboard.snapshot_interval_sec",
              leaderboard.snapshot_interval_sec, 1);
    check_min("leaderboard.reset_check_interval_sec",
              leaderboard.reset_check_interval_sec, 1);

    // notification.*
    check_min("notification.max_retention_days",
              notification.max_retention_days, 0);
    check_min("notification.cleanup_interval_sec",
              notification.cleanup_interval_sec, 1);

    // database.*
    check_min("database.wal_autocheckpoint", database.wal_autocheckpoint, 0);
    check_min("database.sync_interval_sec", database.sync_interval_sec, 1);
    check_min("database.critical_debounce_ms", database.critical_debounce_ms, 0);
    check_min("database.max_queue_size", database.max_queue_size, 1);
    check_min("database.save_block_timeout_ms", database.save_block_timeout_ms, 1);

    // logging.*
    check_one_of("logging.global_level", logging.global_level,
                 {"DEBUG", "INFO", "WARN", "ERROR", "FATAL"});
    check_min("logging.file.max_file_size_mb",
              logging.file.max_file_size_mb, 1);
    check_min("logging.file.max_roll_files", logging.file.max_roll_files, 0);
    check_min("logging.file.flush_interval_sec",
              logging.file.flush_interval_sec, 1);
}

GalaxyConfig load_config(const std::string& json_path) {
    std::ifstream ifs(json_path);
    if (!ifs.is_open()) {
        throw ConfigError("config file not found: " + json_path);
    }
    std::ostringstream buffer;
    buffer << ifs.rdbuf();
    const std::string content = buffer.str();

    GalaxyConfig cfg = default_config();

    try {
        nlohmann::json root = nlohmann::json::parse(content);
        if (!root.is_object()) {
            throw ConfigError("config root must be a JSON object");
        }

        if (root.contains("server")) {
            const auto& s = root["server"];
            cfg.server.worker_threads =
                s.value("worker_threads", cfg.server.worker_threads);
            cfg.server.compute_threads =
                s.value("compute_threads", cfg.server.compute_threads);
            cfg.server.http_enabled =
                s.value("http_enabled", cfg.server.http_enabled);
            cfg.server.http_threads =
                s.value("http_threads", cfg.server.http_threads);
            cfg.server.http_max_concurrent =
                s.value("http_max_concurrent", cfg.server.http_max_concurrent);
            cfg.server.http_max_response_size =
                s.value("http_max_response_size", cfg.server.http_max_response_size);
            cfg.server.http_https_verify_peer =
                s.value("http_https_verify_peer", cfg.server.http_https_verify_peer);
            cfg.server.max_message_size =
                s.value("max_message_size", cfg.server.max_message_size);
            cfg.server.handshake_timeout_sec =
                s.value("handshake_timeout_sec", cfg.server.handshake_timeout_sec);
            cfg.server.max_timers = s.value("max_timers", cfg.server.max_timers);
            cfg.server.shutdown_timeout_sec =
                s.value("shutdown_timeout_sec", cfg.server.shutdown_timeout_sec);
            cfg.server.global_strand_warn_threshold = s.value(
                "global_strand_warn_threshold", cfg.server.global_strand_warn_threshold);
            if (s.contains("tcp")) {
                const auto& t = s["tcp"];
                cfg.server.tcp.enabled = t.value("enabled", cfg.server.tcp.enabled);
                cfg.server.tcp.port = t.value("port", cfg.server.tcp.port);
                cfg.server.tcp.tls_cert = t.value("tls_cert", cfg.server.tcp.tls_cert);
                cfg.server.tcp.tls_key = t.value("tls_key", cfg.server.tcp.tls_key);
            }
            if (s.contains("ws")) {
                const auto& w = s["ws"];
                cfg.server.ws.enabled = w.value("enabled", cfg.server.ws.enabled);
                cfg.server.ws.port = w.value("port", cfg.server.ws.port);
                cfg.server.ws.tls_cert = w.value("tls_cert", cfg.server.ws.tls_cert);
                cfg.server.ws.tls_key = w.value("tls_key", cfg.server.ws.tls_key);
                cfg.server.ws.max_frame_size =
                    w.value("max_frame_size", cfg.server.ws.max_frame_size);
                if (w.contains("allowed_origins")) {
                    cfg.server.ws.allowed_origins =
                        w["allowed_origins"].get<std::vector<std::string>>();
                }
            }
            cfg.server.heartbeat_interval_sec = s.value(
                "heartbeat_interval_sec", cfg.server.heartbeat_interval_sec);
            cfg.server.heartbeat_timeout_sec = s.value(
                "heartbeat_timeout_sec", cfg.server.heartbeat_timeout_sec);
        }

        if (root.contains("security")) {
            const auto& s = root["security"];
            cfg.security.access_token_expire_sec = s.value(
                "access_token_expire_sec", cfg.security.access_token_expire_sec);
            cfg.security.refresh_token_expire_sec = s.value(
                "refresh_token_expire_sec", cfg.security.refresh_token_expire_sec);
            cfg.security.bcrypt_cost =
                s.value("bcrypt_cost", cfg.security.bcrypt_cost);
            cfg.security.compute_max_queue_size = s.value(
                "compute_max_queue_size", cfg.security.compute_max_queue_size);
            cfg.security.email_lock_threshold =
                s.value("email_lock_threshold", cfg.security.email_lock_threshold);
            cfg.security.email_lock_window_min = s.value(
                "email_lock_window_min", cfg.security.email_lock_window_min);
            cfg.security.email_lock_duration_min = s.value(
                "email_lock_duration_min", cfg.security.email_lock_duration_min);
            cfg.security.ip_lock_threshold =
                s.value("ip_lock_threshold", cfg.security.ip_lock_threshold);
            cfg.security.ip_lock_window_min =
                s.value("ip_lock_window_min", cfg.security.ip_lock_window_min);
            cfg.security.ip_lock_duration_min =
                s.value("ip_lock_duration_min", cfg.security.ip_lock_duration_min);
        }

        if (root.contains("logic")) {
            const auto& l = root["logic"];
            cfg.logic.type = l.value("type", cfg.logic.type);
            cfg.logic.path = l.value("path", cfg.logic.path);
        }

        if (root.contains("matchmaker")) {
            const auto& m = root["matchmaker"];
            cfg.matchmaker.interval_sec =
                m.value("interval_sec", cfg.matchmaker.interval_sec);
            cfg.matchmaker.timeout_sec =
                m.value("timeout_sec", cfg.matchmaker.timeout_sec);
            cfg.matchmaker.default_required_players = m.value(
                "default_required_players", cfg.matchmaker.default_required_players);
            cfg.matchmaker.criteria_expand_interval_sec = m.value(
                "criteria_expand_interval_sec",
                cfg.matchmaker.criteria_expand_interval_sec);
            cfg.matchmaker.criteria_expand_max_rounds = m.value(
                "criteria_expand_max_rounds",
                cfg.matchmaker.criteria_expand_max_rounds);
        }

        if (root.contains("room")) {
            const auto& r = root["room"];
            cfg.room.max_players_limit =
                r.value("max_players_limit", cfg.room.max_players_limit);
            cfg.room.prepare_timeout_minutes =
                r.value("prepare_timeout_minutes", cfg.room.prepare_timeout_minutes);
            cfg.room.all_disconnect_timeout_sec = r.value(
                "all_disconnect_timeout_sec", cfg.room.all_disconnect_timeout_sec);
            cfg.room.prepare_disconnect_grace_sec = r.value(
                "prepare_disconnect_grace_sec",
                cfg.room.prepare_disconnect_grace_sec);
            cfg.room.signal_max_length =
                r.value("signal_max_length", cfg.room.signal_max_length);
        }

        if (root.contains("chat")) {
            const auto& c = root["chat"];
            cfg.chat.global_cooldown_sec =
                c.value("global_cooldown_sec", cfg.chat.global_cooldown_sec);
            cfg.chat.max_message_length =
                c.value("max_message_length", cfg.chat.max_message_length);
            cfg.chat.message_retention_days =
                c.value("message_retention_days", cfg.chat.message_retention_days);
            cfg.chat.max_dm_channels_per_player = c.value(
                "max_dm_channels_per_player", cfg.chat.max_dm_channels_per_player);
            cfg.chat.cleanup_interval_sec =
                c.value("cleanup_interval_sec", cfg.chat.cleanup_interval_sec);
        }

        if (root.contains("leaderboard")) {
            const auto& lb = root["leaderboard"];
            cfg.leaderboard.snapshot_interval_sec = lb.value(
                "snapshot_interval_sec", cfg.leaderboard.snapshot_interval_sec);
            cfg.leaderboard.snapshot_strict_version = lb.value(
                "snapshot_strict_version", cfg.leaderboard.snapshot_strict_version);
            cfg.leaderboard.reset_check_interval_sec = lb.value(
                "reset_check_interval_sec",
                cfg.leaderboard.reset_check_interval_sec);
            cfg.leaderboard.snapshot_path =
                lb.value("snapshot_path", cfg.leaderboard.snapshot_path);
        }

        if (root.contains("notification")) {
            const auto& n = root["notification"];
            cfg.notification.max_retention_days =
                n.value("max_retention_days", cfg.notification.max_retention_days);
            cfg.notification.cleanup_interval_sec = n.value(
                "cleanup_interval_sec", cfg.notification.cleanup_interval_sec);
        }

        if (root.contains("database")) {
            const auto& d = root["database"];
            cfg.database.path = d.value("path", cfg.database.path);
            cfg.database.wal_mode = d.value("wal_mode", cfg.database.wal_mode);
            cfg.database.wal_autocheckpoint =
                d.value("wal_autocheckpoint", cfg.database.wal_autocheckpoint);
            cfg.database.sync_interval_sec =
                d.value("sync_interval_sec", cfg.database.sync_interval_sec);
            cfg.database.critical_debounce_ms =
                d.value("critical_debounce_ms", cfg.database.critical_debounce_ms);
            cfg.database.max_queue_size =
                d.value("max_queue_size", cfg.database.max_queue_size);
            cfg.database.save_block_timeout_ms = d.value(
                "save_block_timeout_ms", cfg.database.save_block_timeout_ms);
        }

        if (root.contains("logging")) {
            const auto& lg = root["logging"];
            cfg.logging.enabled = lg.value("enabled", cfg.logging.enabled);
            cfg.logging.global_level =
                lg.value("global_level", cfg.logging.global_level);
            if (lg.contains("console")) {
                const auto& cs = lg["console"];
                cfg.logging.console.enabled =
                    cs.value("enabled", cfg.logging.console.enabled);
                cfg.logging.console.color =
                    cs.value("color", cfg.logging.console.color);
            }
            if (lg.contains("file")) {
                const auto& f = lg["file"];
                cfg.logging.file.enabled =
                    f.value("enabled", cfg.logging.file.enabled);
                cfg.logging.file.path = f.value("path", cfg.logging.file.path);
                cfg.logging.file.max_file_size_mb =
                    f.value("max_file_size_mb", cfg.logging.file.max_file_size_mb);
                cfg.logging.file.max_roll_files =
                    f.value("max_roll_files", cfg.logging.file.max_roll_files);
                cfg.logging.file.flush_interval_sec = f.value(
                    "flush_interval_sec", cfg.logging.file.flush_interval_sec);
            }
        }
    } catch (const ConfigError&) {
        // Already a ConfigError (e.g. non-object root); propagate unchanged.
        throw;
    } catch (const nlohmann::json::exception& e) {
        throw ConfigError(std::string("config JSON error: ") + e.what());
    } catch (const std::exception& e) {
        throw ConfigError(std::string("config error: ") + e.what());
    }

    cfg.validate();
    return cfg;
}

}  // namespace galaxy::core::config
