// src/leaderboard/leaderboard_service.cpp
//
// 实现见 leaderboard_service.hpp 的设计说明。

#include "leaderboard_service.hpp"

#include <cstring>
#include <string>

#include "../codec/frame.hpp"
#include "../player_profile.hpp"
#include "../plugin_config.hpp"
#include "../plugin_internal.hpp"
#include "score_engine.hpp"
#include "galaxy_plugin.h"

namespace sgs_plugin {

// plugin_main.cpp 持有的全局档案表（global strand 访问，见该文件说明）。
// 对账需要读档案里的积分快照作为可比基准。
// ★声明必须在 **sgs_plugin** 命名空间：g_profiles 定义于 plugin_main.cpp 的
//   sgs_plugin 下。若写在 sgs_plugin::lb 内会变成另一个符号，链接期报
//   undefined reference（语法检查发现不了，只有链接才暴露）。
extern ProfileStore g_profiles;

namespace lb {

namespace {

// 榜单版本号（etag）。只由 bump_version 修改（global strand，无需原子）。
uint64_t g_version = 1;

// 分片对账游标与定时器。
int32_t  g_recon_cursor = 0;
uint64_t g_recon_timer  = 0;

// ★A-3：抽样对账模式。recon_enabled=false 时按方案书 10.2 的降级建议，
//   做"随机 200 条"抽样对账（而非完全不对账）。g_recon_limit<=0 表示不限。
int32_t  g_recon_limit  = 0;
uint32_t g_recon_seed   = 0x9E3779B9u;
int32_t  g_recon_start_ = 0;   // 抽样模式的起始偏移（用于算已完成条数）

int32_t g_recon_start() { return g_recon_start_; }

// 取配置里的榜单名（C 串）。
// ★B-4：不再用 static 缓存。static 指针在插件重载后不会重建，
//   改了榜单名配置也不生效；且裸 new 是不必要的全局状态。
//   config() 是稳定全局单例，直接返回其成员即可。
const std::string& board_name() {
    return config().leaderboard.board_name;
}

// 补昵称：SDK 边界的定长记录**不含昵称**，必须补调 getPlayerProfile。
// ★该 API 为 global-only；本模块全部函数都在 global strand，可直接调。
std::string fetch_nickname(int32_t pid) {
    if (g_api_ == nullptr || g_api_->getPlayerProfile == nullptr) return std::string();
    const GalaxyPlayerProfile p = g_api_->getPlayerProfile(pid);
    if (p.displayName == nullptr) return std::string();
    // ★返回的是借用指针（"valid only until the next call"），必须拷贝。
    return std::string(p.displayName);
}

// 取 Top N（含昵称与名次填充）。
std::vector<codec::LeaderboardEntry> fetch_top(int32_t n) {
    std::vector<codec::LeaderboardEntry> out;
    if (g_api_ == nullptr || g_api_->getTopPlayers == nullptr || n <= 0) return out;
    const GalaxyBuffer b = g_api_->getTopPlayers(board_name().c_str(), n);
    // ★空结果：data=nullptr / length=0，必须先判空再解包。
    const auto pairs = unpack_pairs(b.data, b.length);
    int32_t rank = 1;   // ★源码 getRank 为 1-based，此处按序填充保持一致
    for (const auto& pr : pairs) {
        codec::LeaderboardEntry e;
        e.player_id = pr.first;
        e.score     = pr.second;
        e.rank      = rank++;
        e.nickname  = fetch_nickname(pr.first);
        out.push_back(std::move(e));
    }
    if (b.data != nullptr && g_api_->galaxy_free != nullptr) {
        g_api_->galaxy_free(const_cast<uint8_t*>(b.data));
    }
    return out;
}

}  // namespace

std::vector<std::pair<int32_t, int64_t>> unpack_pairs(const uint8_t* data, int32_t len) {
    std::vector<std::pair<int32_t, int64_t>> out;
    if (data == nullptr || len < 12) return out;
    const int32_t count = len / 12;   // ★非 12 整数倍时只解完整的前 N 条
    out.reserve(static_cast<std::size_t>(count));
    for (int32_t i = 0; i < count; ++i) {
        const uint8_t* p = data + static_cast<std::size_t>(i) * 12;
        int32_t pid = 0;
        int64_t sc  = 0;
        // ★原生字节序 memcpy（非网络序），禁止再做字节序转换。
        std::memcpy(&pid, p, 4);
        std::memcpy(&sc, p + 4, 8);
        out.emplace_back(pid, sc);
    }
    return out;
}

void init_board() {
    if (g_api_ == nullptr || g_api_->createLeaderboard == nullptr) {
        log_warn("leaderboard: createLeaderboard unavailable, board not created");
        return;
    }
    const LeaderboardConfig& c = config().leaderboard;
    // resetSchedule 传空串 = 累计分**不自动重置**（方案书 10.2）。
    g_api_->createLeaderboard(c.board_name.c_str(), c.max_size, "desc", "");
    log_info("leaderboard: board '%s' ready (max_size=%d, desc, no reset)",
             c.board_name.c_str(), c.max_size);
}

uint64_t version() { return g_version; }
void bump_version() {
    ++g_version;
    if (g_version == 0) g_version = 1;   // 0 被客户端用作"强制全量"，跳过
}

void handle_query(int32_t player_id, const codec::LeaderboardQueryReq& req,
                  codec::LeaderboardQueryRsp* rsp) {
    if (rsp == nullptr) return;
    rsp->req_id = req.req_id;
    rsp->etag   = g_version;
    rsp->code   = 0;

    // ★Req 首字段 req_id 恒非零（方案书 2.5：0 字节 payload 会被 onBeforeMessage
    //   拦截）。req_id=0 视为非法请求。
    if (req.req_id == 0) {
        rsp->code = 10021;
        return;
    }

    // ★self 恒填：不在榜也返回 score=0 / rank=0，便于客户端统一展示。
    rsp->self.player_id = player_id;
    rsp->self.score = get_score_or_zero(board_name().c_str(), player_id);
    if (g_api_ != nullptr && g_api_->getRank != nullptr) {
        const int32_t r = g_api_->getRank(board_name().c_str(), player_id);
        // ★源码语义：0 = 不在榜（SDK 头注释的 -1 与源码不符，以源码为准）。
        rsp->self.rank = (r > 0) ? r : 0;
    }
    if (rsp->self.score > 0 || rsp->self.rank > 0) {
        rsp->self.nickname = fetch_nickname(player_id);
    }

    // ★etag 未变化 → 不下发 Top/Surrounding（省掉 ~111 次 getProfileProfile）。
    if (req.etag != 0 && req.etag == g_version) {
        rsp->unchanged = true;
        return;
    }
    rsp->unchanged = false;

    const LeaderboardConfig& c = config().leaderboard;
    rsp->top = fetch_top(c.top_n);

    // surrounding：±N 名（SDK 的 count 语义为"邻居数"，按方案书取 ±5 共 11 条）。
    if (g_api_ != nullptr && g_api_->getSurroundingPlayers != nullptr && c.surrounding > 0) {
        const int32_t want = c.surrounding * 2 + 1;
        const GalaxyBuffer b = g_api_->getSurroundingPlayers(
            board_name().c_str(), player_id, want);
        const auto pairs = unpack_pairs(b.data, b.length);
        for (const auto& pr : pairs) {
            codec::LeaderboardEntry e;
            e.player_id = pr.first;
            e.score     = pr.second;
            if (g_api_->getRank != nullptr) {
                const int32_t r = g_api_->getRank(board_name().c_str(), pr.first);
                e.rank = (r > 0) ? r : 0;
            }
            e.nickname = fetch_nickname(pr.first);
            rsp->surrounding.push_back(std::move(e));
        }
        if (b.data != nullptr && g_api_->galaxy_free != nullptr) {
            g_api_->galaxy_free(const_cast<uint8_t*>(b.data));
        }
    }
    log_debug("leaderboard: query from player %d (req_id=%u etag=%llu -> %llu, "
              "top=%zu, self_score=%d rank=%d)",
              player_id, req.req_id,
              static_cast<unsigned long long>(req.etag),
              static_cast<unsigned long long>(g_version),
              rsp->top.size(), rsp->self.score, rsp->self.rank);
}

// ---------------------------------------------------------------------------
// 每日快照 + 分片对账
// ---------------------------------------------------------------------------
// ★cron 回调运行在 **global strand**（方案书 10.2），且 ctx.playerId=0。
//   因此**可以**直接调 global-only API，但**不能**做长耗时遍历——
//   global strand 被占用期间，登录 / 0x1060 / 匹配等全部 global 消息停摆。
//   → 对账必须分片推进：每片 N 条 + 定时器续跑，片间让出 strand。

void on_snapshot_cron() {
    if (g_api_ == nullptr) return;
    if (g_api_->saveLeaderboardSnapshot != nullptr) {
        g_api_->saveLeaderboardSnapshot();   // 单次调用，框架内部完成落盘
        log_info("leaderboard: daily snapshot saved");
    } else {
        log_warn("leaderboard: saveLeaderboardSnapshot unavailable");
    }
    // 分片对账（可选，默认关闭以降低在线链路干扰）。
    // ★关闭全量时按方案书 10.2 降级为"随机 200 条抽样对账"，而不是完全不对账。
    const bool full = config().leaderboard.recon_enabled;
    g_recon_cursor = 0;
    g_recon_timer  = 0;
    if (!full) {
        if (g_api_->getLeaderboardSize == nullptr) {
            broadcast_refreshed();
            return;
        }
        const int32_t total = g_api_->getLeaderboardSize(board_name().c_str());
        if (total <= 0) {
            broadcast_refreshed();   // 空榜：无样本可抽
            return;
        }
        const int32_t want = 200;
        const int32_t n = (total < want) ? total : want;
        // 简单 LCG：不引入随机库依赖，仅用于抽起始偏移（无需密码学强度）。
        g_recon_seed = g_recon_seed * 1664525u + 1013904223u;
        const int32_t span = total - n + 1;
        const int32_t start = (span > 0)
            ? static_cast<int32_t>((g_recon_seed >> 8) % static_cast<uint32_t>(span)) : 0;
        g_recon_cursor = start;
        g_recon_start_ = start;
        g_recon_limit  = n;
    } else {
        g_recon_limit = 0;   // 全量
    }
    on_recon_timer();
}

void on_recon_timer() {
    g_recon_timer = 0;
    if (g_api_ == nullptr || g_api_->getLeaderboardPage == nullptr) return;

    const LeaderboardConfig& c = config().leaderboard;
    int32_t want = c.recon_batch;
    if (g_recon_limit > 0) {
        const int32_t done = g_recon_cursor - g_recon_start();
        const int32_t left = g_recon_limit - done;
        if (left <= 0) { broadcast_refreshed(); return; }
        if (left < want) want = left;
    }
    const GalaxyBuffer b = g_api_->getLeaderboardPage(
        board_name().c_str(), g_recon_cursor, want);
    const auto pairs = unpack_pairs(b.data, b.length);
    if (b.data != nullptr && g_api_->galaxy_free != nullptr) {
        g_api_->galaxy_free(const_cast<uint8_t*>(b.data));
    }

    // 本片对账：★可比口径 = **档案里的积分快照** vs **榜单当前分**。
    //   （旧实现读的是同一次 getLeaderboardPage 的值再和 getScore 比，
    //    两者本就是同一榜单同一玩家 → 恒等，对账永远空转。已修正。）
    //   快照无效（首次）时只建基准，不判不一致——否则会把全榜刷成 dirty。
    for (const auto& pr : pairs) {
        const int64_t lb_score = pr.second;
        const PlayerProfile* prof = g_profiles.find(static_cast<int64_t>(pr.first));
        if (prof == nullptr) continue;                  // 无档案 → 无从比对
        if (!prof->score_snapshot_valid) {
            // 首次：建立基准（写回档案 + markDirty 落盘）
            PlayerProfile* w = g_profiles.find_rw(static_cast<int64_t>(pr.first));
            if (w != nullptr) {
                w->score_snapshot = lb_score;
                w->score_snapshot_valid = true;
                if (g_api_->markDirty != nullptr) g_api_->markDirty(pr.first);
            }
            continue;
        }
        if (prof->score_snapshot != lb_score && g_api_->markDirty != nullptr) {
            log_warn("leaderboard: recon mismatch player=%d snapshot=%lld board=%lld",
                     pr.first, static_cast<long long>(prof->score_snapshot),
                     static_cast<long long>(lb_score));
            g_api_->markDirty(pr.first);
        }
    }

    g_recon_cursor += static_cast<int32_t>(pairs.size());
    const int32_t total = (g_api_->getLeaderboardSize != nullptr)
                              ? g_api_->getLeaderboardSize(board_name().c_str()) : -1;

    const bool exhausted = (g_recon_limit > 0)
        ? (g_recon_cursor - g_recon_start()) >= g_recon_limit
        : (total > 0 && g_recon_cursor >= total);
    if (!pairs.empty() && static_cast<int32_t>(pairs.size()) == want && !exhausted) {
        // 续跑：起一个 **global 定时器**（-1），片间隔让出 strand。
        if (g_api_->startTimer != nullptr) {
            const uint64_t tid = g_api_->startTimer(-1, c.recon_timer_ms, 0);
            if (tid == 0) {
                // timer 表触顶：放弃剩余对账（不阻断，快照已完成）。
                log_error("leaderboard: recon timer exhausted at cursor=%d, "
                          "abort remaining reconcile", g_recon_cursor);
                broadcast_refreshed();
                return;
            }
            g_recon_timer = tid;
            return;
        }
    }
    log_info("leaderboard: reconcile done (cursor=%d, total=%d)",
             g_recon_cursor, total);
    broadcast_refreshed();   // ★全部完成后才广播一次
}

uint64_t recon_timer_id() { return g_recon_timer; }

void broadcast_refreshed() {
    if (g_api_ == nullptr || g_api_->broadcastGlobal == nullptr) return;
    codec::LeaderboardRefreshedPush p;
    p.etag = version();          // ★字段 1：与 0x1060 同源，客户端据此判定是否重拉
    p.board_name = board_name();
    if (g_api_->getLeaderboardSize != nullptr) {
        const int32_t n = g_api_->getLeaderboardSize(board_name().c_str());
        p.entry_count = (n > 0) ? n : 0;
    }
    if (g_api_->getServerTime != nullptr) {
        p.refreshed_at = g_api_->getServerTime();
    }
    std::vector<uint8_t> body;
    if (!codec::encode_leaderboard_refreshed_push(p, &body)) {
        log_error("leaderboard: encode refreshed push failed");
        return;
    }
    // ★broadcastGlobal **不构建 wire 帧**（只裸写字节），必须自拼
    //   [4B len][2B msgId][1B flags][1B ser_type][payload]；
    //   否则客户端按长度校验失败直接断连，且服务端无任何报错（静默故障）。
    // ★flags 恒 0：插件侧未嵌入 deflate 侧，无压缩能力（方案书 10.2）。
    const std::vector<uint8_t> frame =
        codec::make_push_frame(config().leaderboard.refresh_push_msg, body);
    g_api_->broadcastGlobal(frame.data(), static_cast<int32_t>(frame.size()));
    log_info("leaderboard: broadcast refreshed (board=%s entries=%d bytes=%zu)",
             p.board_name.c_str(), p.entry_count, frame.size());
}

void shutdown() {
    // ★必须撤销：全局定时器不随插件卸载自动取消，热重载后回调会打到
    //   已失效地址 → 必崩（方案书 8.15 S7 强制前置）。
    if (g_recon_timer != 0 && g_api_ != nullptr && g_api_->cancelTimer != nullptr) {
        g_api_->cancelTimer(g_recon_timer);
        log_info("leaderboard: recon timer cancelled (id=%llu)",
                 static_cast<unsigned long long>(g_recon_timer));
    }
    g_recon_timer  = 0;
    g_recon_cursor = 0;
}

}  // namespace lb
}  // namespace sgs_plugin
