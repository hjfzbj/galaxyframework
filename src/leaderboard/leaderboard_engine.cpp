// leaderboard/leaderboard_engine.cpp
//
// Implementation of the leaderboard engine manager (section 2.3).
#include "leaderboard_engine.hpp"

#include <chrono>
#include <cstring>
#include <stdexcept>

#include <zlib.h>

#include "galaxy/IGameLogicHost.h"
#include "galaxy_version.h"
#include "log/logger.hpp"
#include "utils/cron_parser.hpp"
#include "utils/hook_timer.hpp"
#include "utils/platform/platform.hpp"  // steady_now_ms (problem 4)

namespace galaxy::leaderboard {

// ---------------------------------------------------------------------------
// Helpers: big-endian / little-endian append & read
// ---------------------------------------------------------------------------

namespace {

// Current system clock time in milliseconds (section 6.5: serverTime uses
// the system clock, consistent with getServerTime).
int64_t now_system_ms() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

// Problem 4 (same rule as TournamentEngine): convert a wall-clock cron target
// into a monotonic steady-clock deadline; the timer wait is measured on
// steady_clock rather than from a system_clock difference.
int64_t steady_deadline_from_wall_ms(int64_t target_wall_ms,
                                     int64_t wall_now_ms) noexcept {
    return galaxy::core::platform::steady_now_ms() +
           (target_wall_ms - wall_now_ms);
}

// Big-endian uint16 (for the version header, section 2.3).
void appendBE16(std::vector<uint8_t>& buf, uint16_t val) {
    buf.push_back(static_cast<uint8_t>((val >> 8) & 0xFF));
    buf.push_back(static_cast<uint8_t>(val & 0xFF));
}

// Little-endian uint32 (for counts / lengths / CRC).
void appendU32(std::vector<uint8_t>& buf, uint32_t val) {
    buf.push_back(static_cast<uint8_t>(val & 0xFF));
    buf.push_back(static_cast<uint8_t>((val >> 8) & 0xFF));
    buf.push_back(static_cast<uint8_t>((val >> 16) & 0xFF));
    buf.push_back(static_cast<uint8_t>((val >> 24) & 0xFF));
}

// Append a length-prefixed byte string (4B LE length + bytes).
void appendString(std::vector<uint8_t>& buf, const std::string& s) {
    appendU32(buf, static_cast<uint32_t>(s.size()));
    buf.insert(buf.end(), s.begin(), s.end());
}

bool readU32(const uint8_t* data, size_t len, size_t& offset, uint32_t& out) {
    if (offset + 4 > len) {
        return false;
    }
    out = static_cast<uint32_t>(data[offset])
          | (static_cast<uint32_t>(data[offset + 1]) << 8)
          | (static_cast<uint32_t>(data[offset + 2]) << 16)
          | (static_cast<uint32_t>(data[offset + 3]) << 24);
    offset += 4;
    return true;
}

bool readBE16(const uint8_t* data, size_t len, size_t& offset, uint16_t& out) {
    if (offset + 2 > len) {
        return false;
    }
    out = (static_cast<uint16_t>(data[offset]) << 8)
          | static_cast<uint16_t>(data[offset + 1]);
    offset += 2;
    return true;
}

bool readString(const uint8_t* data, size_t len, size_t& offset,
                std::string& out) {
    uint32_t slen = 0;
    if (!readU32(data, len, offset, slen)) {
        return false;
    }
    if (offset + slen > len) {
        return false;
    }
    out.assign(reinterpret_cast<const char*>(data + offset), slen);
    offset += slen;
    return true;
}

}  // namespace

// ---------------------------------------------------------------------------
// Construction / shutdown
// ---------------------------------------------------------------------------

LeaderboardEngine::LeaderboardEngine(
    galaxy::core::net::GlobalStrand& global_strand,
    boost::asio::io_context& io)
    : global_strand_(global_strand), io_(io) {}

LeaderboardEngine::~LeaderboardEngine() {
    // Defensive: clear timers on destruction even if stop() was not called.
    // Destroying a steady_timer cancels its pending async_wait
    // (operation_aborted), which on_reset_fire handles as a no-op. The global
    // strand is not required here because the timers are heap objects owned
    // solely by this engine.
    reset_timers_.clear();
}

void LeaderboardEngine::stop() {
    // Section 2.6 shutdown: cancel all pending cron resets before the final
    // snapshot. Must be called on the global strand. Erasing each timer
    // destroys it, cancelling the pending async_wait; the bound callback runs
    // on the strand with operation_aborted and returns immediately.
    reset_timers_.clear();
}

// ---------------------------------------------------------------------------
// Cron-driven periodic reset (section 2.3)
// ---------------------------------------------------------------------------

void LeaderboardEngine::arm_reset_timer(const std::string& name) {
    // Section 2.3: resetSchedule is a cron expression; empty = no auto reset.
    // Mirrors TournamentEngine::arm_reset_timer (section 2.8).
    const Leaderboard* board = getBoard(name);
    if (board == nullptr) {
        return;
    }
    if (board->reset_schedule().empty()) {
        return;
    }

    const int64_t now_ms = now_system_ms();
    const int64_t next_ms = galaxy::core::utils::get_next_cron_time(
        board->reset_schedule(), now_ms);
    if (next_ms <= 0) {
        LOG_WARN("leaderboard") << "leaderboard '" << name
                                << "' invalid reset cron: "
                                << board->reset_schedule();
        return;
    }

    // Problem 4: the cron hit is a wall-clock target; arm the steady_timer
    // with a monotonically measured remaining delay (not a raw system-clock
    // difference driving the timer).
    const int64_t deadline_ms =
        steady_deadline_from_wall_ms(next_ms, now_ms);
    int64_t delay_ms =
        deadline_ms - galaxy::core::platform::steady_now_ms();
    if (delay_ms < 0) {
        delay_ms = 0;
    }
    auto& slot = reset_timers_[name];
    if (!slot) {
        slot = std::make_unique<boost::asio::steady_timer>(io_);
    }
    slot->expires_after(std::chrono::milliseconds(delay_ms));
    const std::string id = name;
    // Bind to the global strand: on_reset_fire mutates board state (clears
    // scores, fires onLeaderboardReset) and re-arms, all of which are
    // global-strand operations (section 3.1/3.2).
    slot->async_wait(
        boost::asio::bind_executor(global_strand_,
        [this, id](const boost::system::error_code& ec) {
            if (ec) {
                return;  // cancelled (deleteLeaderboard / stop) or shutting down
            }
            on_reset_fire(id);
        }));

    LOG_INFO("leaderboard") << "leaderboard '" << name
                           << "' reset armed in " << delay_ms
                           << "ms (cron=" << board->reset_schedule() << ")";
}

void LeaderboardEngine::on_reset_fire(const std::string& name) {
    // The board may have been deleted between arming and firing; clearLeaderboard
    // is a no-op in that case (getBoard returns nullptr).
    if (getBoard(name) == nullptr) {
        return;
    }
    // clearLeaderboard clears all scores and fires onLeaderboardReset
    // (section 2.3: reset clears all score records and resets to the initial
    // state, firing onLeaderboardReset for season-reward logic).
    clearLeaderboard(name);
    LOG_INFO("leaderboard") << "leaderboard '" << name << "' cron reset fired";

    // Re-arm for the next cron hit (self-rescheduling chain, like the
    // tournament engine).
    arm_reset_timer(name);
}

// ---------------------------------------------------------------------------
// Board lookup
// ---------------------------------------------------------------------------

Leaderboard* LeaderboardEngine::getBoard(const std::string& name) {
    auto it = boards_.find(name);
    return it != boards_.end() ? it->second.get() : nullptr;
}

const Leaderboard* LeaderboardEngine::getBoard(const std::string& name) const {
    auto it = boards_.find(name);
    return it != boards_.end() ? it->second.get() : nullptr;
}

// ---------------------------------------------------------------------------
// Board lifecycle
// ---------------------------------------------------------------------------

void LeaderboardEngine::createLeaderboard(const std::string& name, int max_size,
                                          const std::string& sort_order,
                                          const std::string& reset_schedule) {
    // Section 2.3: idempotent — same name returns the existing board.
    if (boards_.count(name) > 0) {
        return;
    }
    SortOrder order = SortOrder::Desc;
    if (sort_order == "asc") {
        order = SortOrder::Asc;
    } else if (sort_order != "desc") {
        LOG_WARN("leaderboard")
            << "unknown sort order '" << sort_order
            << "' for leaderboard '" << name << "', defaulting to desc";
    }
    boards_[name] = std::make_unique<Leaderboard>(
        order, max_size, reset_schedule);
    boards_[name]->set_name(name);
    // Section 2.3: arm the cron-driven reset timer when a schedule is given.
    // Idempotent createLeaderboard returns early above for an existing board,
    // so this only arms for a genuinely new board. arm_reset_timer is itself a
    // no-op when reset_schedule is empty.
    arm_reset_timer(name);
}

void LeaderboardEngine::deleteLeaderboard(const std::string& name) {
    // Cancel the cron reset timer (if any) before removing the board. Erasing
    // the timer destroys it, cancelling its pending async_wait; the bound
    // on_reset_fire callback runs on the strand with operation_aborted and
    // returns immediately (and would also be a no-op since the board is gone).
    reset_timers_.erase(name);
    boards_.erase(name);
}

void LeaderboardEngine::removePlayerFromLeaderboard(const std::string& name,
                                                     int32_t player_id) {
    if (auto* board = getBoard(name)) {
        board->removePlayer(player_id);
    }
}

void LeaderboardEngine::clearLeaderboard(const std::string& name) {
    if (auto* board = getBoard(name)) {
        board->clear();
        // Section 6.2: fire onLeaderboardReset after the board is cleared.
        // This covers both manual clears and tournament-driven resets (the
        // tournament engine calls clearLeaderboard on its associated board).
        if (host_ != nullptr) {
            RuntimeContext ctx;
            ctx.playerId = 0;  // server-internal reset
            ctx.sessionId = 0;
            ctx.clientIp = std::string{};
            ctx.clientPort = 0;
            ctx.executionMode = "leaderboard_reset";
            ctx.roomId = 0;
            ctx.serverTime = now_system_ms();
            ctx.serverVersion = galaxy::versionString();
            core::utils::HookTimer timer("leaderboard", "onLeaderboardReset");
            host_->onLeaderboardReset(ctx, name);
        } else {
            LOG_DEBUG("leaderboard") << "onLeaderboardReset (no host): name="
                                     << name;
        }
    }
}

// ---------------------------------------------------------------------------
// Score operations
// ---------------------------------------------------------------------------

void LeaderboardEngine::updateScore(const std::string& name,
                                     int32_t player_id, int64_t score,
                                     const std::vector<uint8_t>& metadata) {
    if (auto* board = getBoard(name)) {
        board->updateScore(player_id, score, metadata);
    }
}

void LeaderboardEngine::incrementScore(const std::string& name,
                                        int32_t player_id, int64_t delta,
                                        const std::vector<uint8_t>& metadata) {
    if (auto* board = getBoard(name)) {
        board->incrementScore(player_id, delta, metadata);
    }
}

// ---------------------------------------------------------------------------
// Queries
// ---------------------------------------------------------------------------

bool LeaderboardEngine::getScore(const std::string& name, int32_t player_id,
                                  int64_t& out_score) const {
    if (const auto* board = getBoard(name)) {
        auto score = board->getScore(player_id);
        if (score) {
            out_score = *score;
            return true;
        }
    }
    return false;
}

int LeaderboardEngine::getRank(const std::string& name,
                                int32_t player_id) const {
    if (const auto* board = getBoard(name)) {
        return board->getRank(player_id);
    }
    return 0;
}

std::vector<std::pair<int32_t, int64_t>>
LeaderboardEngine::getTopPlayers(const std::string& name, int count) const {
    if (const auto* board = getBoard(name)) {
        return board->getTopPlayers(count);
    }
    return {};
}

std::vector<std::pair<int32_t, int64_t>>
LeaderboardEngine::getSurroundingPlayers(const std::string& name,
                                          int32_t player_id, int count) const {
    if (const auto* board = getBoard(name)) {
        return board->getSurroundingPlayers(player_id, count);
    }
    return {};
}

std::vector<std::pair<int32_t, int64_t>>
LeaderboardEngine::getLeaderboardPage(const std::string& name, int offset,
                                       int count) const {
    if (const auto* board = getBoard(name)) {
        return board->getPage(offset, count);
    }
    return {};
}

std::vector<int64_t> LeaderboardEngine::getScoresBatch(
    const std::string& name,
    const std::vector<int32_t>& player_ids) const {
    if (const auto* board = getBoard(name)) {
        return board->getScoresBatch(player_ids);
    }
    return std::vector<int64_t>(player_ids.size(), 0);
}

std::vector<int> LeaderboardEngine::getRanksBatch(
    const std::string& name,
    const std::vector<int32_t>& player_ids) const {
    if (const auto* board = getBoard(name)) {
        return board->getRanksBatch(player_ids);
    }
    return std::vector<int>(player_ids.size(), 0);
}

int LeaderboardEngine::getLeaderboardSize(const std::string& name) const {
    if (const auto* board = getBoard(name)) {
        return board->size();
    }
    return -1;
}

std::vector<std::string> LeaderboardEngine::listLeaderboards() const {
    std::vector<std::string> names;
    names.reserve(boards_.size());
    for (const auto& [name, _] : boards_) {
        names.push_back(name);
    }
    return names;
}

std::vector<std::pair<std::string, int64_t>>
LeaderboardEngine::exportPlayerData(int32_t player_id) const {
    std::vector<std::pair<std::string, int64_t>> records;
    for (const auto& [name, board] : boards_) {
        auto score = board->getScore(player_id);
        if (score.has_value()) {
            records.emplace_back(name, score.value());
        }
    }
    return records;
}

void LeaderboardEngine::removePlayerFromAllLeaderboards(int32_t player_id) {
    for (const auto& [name, board] : boards_) {
        board->removePlayer(player_id);
    }
}

// ---------------------------------------------------------------------------
// Snapshot
// ---------------------------------------------------------------------------

std::vector<uint8_t> LeaderboardEngine::serializeSnapshot() const {
    std::vector<uint8_t> buf;

    // 4-byte framework version header (section 2.3: 2B big-endian major +
    // 2B big-endian minor).
    appendBE16(buf, GALAXY_VERSION_MAJOR);
    appendBE16(buf, GALAXY_VERSION_MINOR);

    // Board count.
    appendU32(buf, static_cast<uint32_t>(boards_.size()));

    // Each board's config + mutable state.
    for (const auto& [name, board] : boards_) {
        appendString(buf, name);
        buf.push_back(static_cast<uint8_t>(board->sort_order()));
        appendU32(buf, static_cast<uint32_t>(board->max_size()));
        appendString(buf, board->reset_schedule());

        std::vector<uint8_t> board_data = board->serialize();
        appendU32(buf, static_cast<uint32_t>(board_data.size()));
        buf.insert(buf.end(), board_data.begin(), board_data.end());
    }

    // 4-byte CRC32 trailer (section 2.3).
    uint32_t crc = static_cast<uint32_t>(
        ::crc32(0L, reinterpret_cast<const Bytef*>(buf.data()),
                static_cast<uInt>(buf.size())));
    appendU32(buf, crc);

    return buf;
}

bool LeaderboardEngine::restoreSnapshot(const uint8_t* data, size_t len) {
    if (data == nullptr || len < 8) {  // minimum: 4B version + 4B CRC
        return false;
    }

    // The CRC covers everything except the trailing 4-byte CRC itself.
    size_t crc_offset = len - 4;
    uint32_t stored_crc = static_cast<uint32_t>(data[crc_offset])
                          | (static_cast<uint32_t>(data[crc_offset + 1]) << 8)
                          | (static_cast<uint32_t>(data[crc_offset + 2]) << 16)
                          | (static_cast<uint32_t>(data[crc_offset + 3]) << 24);
    uint32_t actual_crc = static_cast<uint32_t>(
        ::crc32(0L, reinterpret_cast<const Bytef*>(data),
                static_cast<uInt>(crc_offset)));
    if (stored_crc != actual_crc) {
        LOG_ERROR("leaderboard")
            << "snapshot CRC mismatch: stored=" << stored_crc
            << " actual=" << actual_crc << ", aborting restore";
        return false;
    }

    size_t offset = 0;

    // Version header (section 2.3).
    uint16_t major = 0, minor = 0;
    if (!readBE16(data, crc_offset, offset, major) ||
        !readBE16(data, crc_offset, offset, minor)) {
        return false;
    }
    if (major != GALAXY_VERSION_MAJOR) {
        LOG_ERROR("leaderboard")
            << "snapshot major version mismatch: file=" << major
            << " framework=" << GALAXY_VERSION_MAJOR << ", aborting restore";
        return false;
    }
    if (minor != GALAXY_VERSION_MINOR) {
        if (snapshot_cfg_.strict_version) {
            LOG_WARN("leaderboard")
                << "snapshot minor version mismatch: file=" << minor
                << " framework=" << GALAXY_VERSION_MINOR
                << ", strict mode aborts restore";
            return false;
        }
        LOG_WARN("leaderboard")
            << "snapshot minor version mismatch: file=" << minor
            << " framework=" << GALAXY_VERSION_MINOR
            << ", attempting best-effort restore";
    }

    // Board count.
    uint32_t board_count = 0;
    if (!readU32(data, crc_offset, offset, board_count)) {
        return false;
    }

    // Parse each board into a temporary map first; only swap into boards_ if
    // the entire parse succeeds (all-or-nothing restore).
    std::unordered_map<std::string, std::unique_ptr<Leaderboard>> restored;
    for (uint32_t i = 0; i < board_count; ++i) {
        std::string name;
        if (!readString(data, crc_offset, offset, name)) {
            return false;
        }
        if (offset >= crc_offset) {
            return false;
        }
        uint8_t order_raw = data[offset++];
        // Deferred item 12: strict order_raw validation. Only 0 (Asc) and 1
        // (Desc) are legal encodings (see serialize()). Any other value is a
        // malformed snapshot and must abort the restore rather than silently
        // defaulting to Desc.
        if (order_raw > 1) {
            LOG_ERROR("leaderboard")
                << "snapshot board '" << name
                << "' has illegal order_raw=" << static_cast<int>(order_raw)
                << " (expected 0=Asc or 1=Desc), aborting restore";
            return false;
        }
        SortOrder order = (order_raw == 0) ? SortOrder::Asc : SortOrder::Desc;

        uint32_t max_size_raw = 0;
        if (!readU32(data, crc_offset, offset, max_size_raw)) {
            return false;
        }
        std::string reset_schedule;
        if (!readString(data, crc_offset, offset, reset_schedule)) {
            return false;
        }

        uint32_t data_len = 0;
        if (!readU32(data, crc_offset, offset, data_len)) {
            return false;
        }
        if (offset + data_len > crc_offset) {
            return false;
        }

        auto board = std::make_unique<Leaderboard>(
            order, static_cast<int>(max_size_raw), reset_schedule);
        board->set_name(name);
        size_t consumed = board->deserialize(data + offset, data_len);
        if (consumed == 0 && data_len > 0) {
            LOG_ERROR("leaderboard")
                << "failed to deserialize board '" << name << "', aborting";
            return false;
        }
        // Deferred item 12: strict trailing-byte check. deserialize() must
        // consume exactly data_len bytes; a mismatch means the blob is
        // malformed (trailing garbage or a partial record), so abort rather
        // than silently skipping the extra bytes.
        if (data_len > 0 && consumed != data_len) {
            LOG_ERROR("leaderboard")
                << "snapshot board '" << name
                << "' deserialize consumed " << consumed << " of " << data_len
                << " bytes (trailing-byte mismatch), aborting restore";
            return false;
        }
        offset += data_len;
        restored[name] = std::move(board);
    }

    // All boards parsed successfully — replace the live table. Cancel any
    // previously-armed cron reset timers first (the old boards are gone, so
    // their timers must not fire on stale state); destroying the timer objects
    // cancels their pending async_waits.
    reset_timers_.clear();
    boards_ = std::move(restored);
    // Re-arm the cron reset timer for each restored board that has a
    // non-empty resetSchedule (section 2.3: the schedule is persisted in the
    // snapshot and resumes after restore).
    for (const auto& [name, board] : boards_) {
        if (!board->reset_schedule().empty()) {
            arm_reset_timer(name);
        }
    }
    LOG_INFO("leaderboard")
        << "snapshot restored: " << boards_.size() << " boards";
    return true;
}

}  // namespace galaxy::leaderboard
