// src/plugin_main.cpp
//
// 三国杀卡牌游戏插件 —— 入口与钩子表（方案书 3. 阶段 S0）。
//
// 【本阶段目标（3.1）】
//   框架以 logic.path = "plugins/sanguosha_cpp_plugin.so|.dll" 加载本插件，
//   启动无错误，日志可见插件初始化记录。
//
// 【关键约束】
//   1. register_handler 只能在 galaxy_plugin_init 内调用；init 之后调用会
//      "成功返回、无任何报错"但 handler 永不生效（请求到达时表现为静默无响应）。
//   2. 注册 msgId 必须落在 0x1000–0xFFFF，越界触发 FATAL + 进程中止。
//   3. 34 个 mandatory 钩子必须全部非 NULL，缺失则插件加载失败
//      （框架 validate_mandatory_hooks 抛异常）。
//   4. ABI 只断言 MAJOR（当前 GALAXY_ABI_VERSION_MAJOR=0 = 0），
//      MINOR 不同不得拒绝启动。
//   5. 所有回调都是 extern "C" 边界，禁止让 C++ 异常越界（2.5 第 8 条）。
//
// 【S0 的"空/默认实现"语义】
//   - 门禁类（返回 int32_t）：返回 1 = 放行。真正的业务门禁在后续阶段实现
//     （版本门禁 S1、房间准入 S4、对局准入 S5…）。
//   - 返回 GalaxyBuffer：返回空 buffer = 不回包 / 不持久化 / 本轮不成局。
//   - onMatchCriteriaExpand 返回 nullptr = 空串 = "match all"（11.1）。
//   - 3 个 optional 钩子（onChatMessage / onBeforeMessage / onAfterMessage）
//     本阶段置 NULL，交由框架默认行为（放行 / no-op）。

#include <chrono>      // S2：敏感词热加载的 mtime 比较
#include <cstddef>     // std::size_t（消息注册表循环与表长计算）
#include <algorithm>   // S-16：包类/禁将白名单校验（std::find）
#include <cstdint>
#include <filesystem>  // S2：mtime 检测
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>
#include <unordered_map>
#include <vector>

#include "galaxy_plugin.h"
#include "sgs/semver.h"    // S1：SemVer 门禁（方案书 4.2）
#include "sgs/version.h"  // SGS_CORE_VERSION（dev_ping 回包）
#include "sgs/card_db.h"
#include "sgs/hero_db.h"
#include "sgs/nickname.h"  // S2：昵称纯中文校验（双端共用）

#include "codec/frame.hpp"
#include "codec/versions.hpp"  // S1：0x1008 编解码
#include "codec/account.hpp"   // S2：0x1000/0x1002/0x1004 编解码
#include "codec/announce.hpp"  // S3：0x1020/0x1022 编解码
#include <nlohmann/json.hpp>

#include "codec/game.hpp"
#include "codec/room.hpp"      // S4：0x1040/0x1042/0x1046/0x1048 编解码
#include "codec/leaderboard.hpp" // S7：0x1060/0x1062 编解码
#include "global_task_queue.hpp"  // S7：room→global 延迟队列
#include "leaderboard/leaderboard_service.hpp" // S7：建榜/查询/快照/对账
#include "game/seat.h"         // S4：Seat（会话管理层座位）
#include "ai/seat/ai_runtime.h"  // ★S6：AI 运行时（座位胶水层，唯一接触 SDK 的 AI 层）
#include "game/pve_session_ctx.h"
#include "game/session.hpp"   // S4：PVE 会话表（S4a 占位，S4b 完整）
#include "game/mono_clock.h"    // ★统一单调钟基准（与会话侧 deadline 同源）
#include "room/mode.h"         // S4：GameMode / GameConfig / ModeInfo
#include "room/mode_registry.hpp"   // S4：模式注册表
#include "room/room_ctx.h"     // S4：RoomCtx + room_table()
#include "room/config_loader.hpp"   // S4：两层配置加载与校验
#include "nickname_registry.hpp"  // S2：昵称唯一性注册表
#include "player_profile.hpp"      // S2：玩家档案 blob
#include "word_filter.hpp"         // S2：敏感词过滤
#include "announcements.hpp"       // S3：公告表
#include "plugin_config.hpp"
#include "plugin_internal.hpp"

namespace sgs_plugin {

// framework API 表（plugin_internal.hpp 中声明）。
const GalaxyAPI* g_api_ = nullptr;

// 钩子表：框架持有其指针直到 galaxy_plugin_shutdown，故必须为静态存储期。
GalaxyHooks g_hooks{};

// ---------------------------------------------------------------------------
// S2 全局状态（方案书 5.2 / 5.3）
// ---------------------------------------------------------------------------
// ★全部只在 global strand 上访问：业务 handler、onPlayerLoaded/Save、
//   定时器回调、onChatMessage 都由框架调度到 global strand，故无需加锁。
//   （若将来引入 room strand 的调用点，必须重新评估并加锁。）
NicknameRegistry g_registry;   // 昵称查重权威（内存）+ tsv 持久化
WordFilter       g_filter;     // 敏感词表（60s mtime 热加载）
ProfileStore     g_profiles;   // 玩家档案（onPlayerLoaded/Save 持久化）
// S3：公告表（60s mtime 热加载，与敏感词共用定时器）。
AnnouncementTable g_announcements;
// 公告文件 mtime 缓存（ms epoch）。用于"仅 mtime 变化但内容不变（如 touch）
// 不递增 revision、不推送"（方案书 6.2 第 7 条）；0 表示尚未读取过。
int64_t g_announcements_mtime_ms = 0;

// 房间系统层配置（sanguosha_rooms.json）是否已成功加载。
// 为 false 时不注册任何玩法模式 → 0x1040 返回空列表，避免下发
// "看起来可用、实际建房必被拒"的模式（详见注册处的说明）。
bool g_rooms_config_ready = false;

// 昵称注册表每日兜底 fsync 的 cron job id（方案书 5.2 落盘时机②：
// 每日本地 04:00）。★必须在 shutdown 中 cancelCronJob。
// cron 表达式取自 config().nickname.registry_cron（缺省 "0 4 * * *"）。
uint64_t g_registry_cron_job = 0;

// 敏感词表热加载定时器 id（方案书 5.3 / 6.1：60s 检测 mtime）。
// ★必须在 galaxy_plugin_shutdown 中 cancelTimer——否则插件卸载后
//   定时器仍会回调进已释放的代码（方案书 6.1 明确警告）。
uint64_t g_hot_reload_timer = 0;
// S7：每日排行榜快照 cron job id（shutdown 无需撤销：框架随插件卸载清理 cron 表，
//   但**全局定时器**必须显式 cancel——见 global_task_queue.hpp 的说明）。
uint64_t g_snapshot_cron_job = 0;
// ★0x1023 定时横幅 cron job id + 自增序号（方案书 6.3）。
//   横幅只在 cron 命中时主动广播一次，不持久化、不重放。
uint64_t g_banner_cron_job = 0;
uint32_t g_banner_seq = 0;

// ---------------------------------------------------------------------------
// 业务错误码（方案书 2.4.2：插件自定义码从 10000 起，避开框架的 6105 上限）
// ---------------------------------------------------------------------------
constexpr int32_t kErrNicknameInvalid   = 10003;  // 格式违规或命中敏感词
constexpr int32_t kErrNicknameTaken     = 10004;  // 昵称已被占用
constexpr int32_t kErrNicknameCooldown  = 10005;  // 改名冷却中
constexpr int32_t kErrNicknameExists    = 10006;  // 已拥有昵称（不可再"创建"）
constexpr int32_t kErrNicknameNone      = 10007;  // 尚无昵称（不可"改名"）
constexpr int32_t kErrProfileNotFound   = 10009;  // 查询目标不存在/请求非法

// 排行榜名（方案书 5.2 / 第 10 章：积分以排行榜 sanguosha_points 为权威存储）
constexpr const char* kPointsBoard = "sanguosha_points";

// ---------------------------------------------------------------------------
// 房间区常量（S4，方案书 7.1 / 7.4）
// ---------------------------------------------------------------------------
// 玩法分类：身份局共用 sanguosha_identity。
// ⚠️ 竞技场例外（源码硬编码）：竞技场房间由 MatchEngine::form_room 创建，
//    category 被**写死为 "matchmade"**，插件无法改成 sanguosha_identity。
constexpr const char* kCategoryIdentity = "sanguosha_identity";

// 房间扩展消息号（0x1040 区）
// ★建房者身份中转：框架 onRoomCreated 钩子**不带 creatorId**
//   （签名只有 roomId/category/maxPlayers/metadata/label），而
//   getRoomOwner 在此时可能返回 -1（房间尚不可查）。故在
//   onBeforeRoomCreate（唯一带 creatorId 的钩子）里暂存，
//   onRoomCreated 紧随其后同步触发，取用即可。
namespace {
int32_t g_pending_creator_id = 0;
std::string g_pending_creator_ip;

// ★加入者的真实 IP：onBeforePlayerEnterRoom（**global strand**）抓取，
//   供紧随其后的 onPlayerEnterRoom（**room strand**）使用。
//   ★为什么必须暂存：房间钩子的 RuntimeContext **不带 clientIp**——
//     框架 RoomEngine::make_room_context（room_engine.cpp）注释明确
//     "room hooks are not connection-scoped, so sessionId=0 and
//      clientIp/clientPort are empty"，且 ctx.clientIp 被赋成 std::string{}。
//     onBeforePlayerEnterRoom / onPlayerEnterRoom / onBeforeRoomCreate /
//     onRoomCreated **全部**走这个构造，故 ctx->clientIp 恒为空串。
//   而 getPlayerIp 是 **global strand only**，不能在 room strand 的
//   onPlayerEnterRoom 里调。故唯一可行路径就是"global 钩子抓 → 暂存 →
//   room 钩子用"（与 g_pending_creator_id/ip 同一既有模式）。
//   单 worker 线程下两 strand 串行于同一 io_context，无并发读写。
std::unordered_map<int32_t, std::string> g_pending_enter_ip;

// ---- S4b：定时器与 PVE 全局状态 ----
// PVE 全局 ticker（init 时 startTimer(-1, 200, true)，shutdown 时 cancelTimer）
uint64_t g_pve_ticker = 0;
// PVE 会话号自增（与 roomId 空间无关，见 SessionKey）
uint64_t g_pve_next_session_id = 1;
// 房间 ticker 反查：tickerId -> roomId。
// ★为什么需要：onTimer 只给 timerId，而 ticker 回调必须"先校验载体存活"
//   （框架 timer_scheduler 明确要求 room-bound timer callbacks MUST verify
//    room liveness），故需由 timerId 反查房间并确认它仍在 room_table() 中。
std::unordered_map<uint64_t, int32_t> g_room_ticker_index;
// 踢人"事后复核"任务：tickerId -> (roomId, targetPlayerId)
//   kickPlayerFromRoom 返回 void 且异步执行（内部 post 到 room strand），
//   失败只打 WARN。方案书 7.3.1 第 5 条要求"事后复核（延迟一拍查
//   getRoomPlayers 确认目标已不在房内）再回错误码"。handler 不能阻塞等待
//   room strand，故用一次性定时器在下一拍复核；仍失败则补发 code=10009。
struct KickRecheckTask {
    int32_t room_id = 0;
    int32_t target = 0;
    int32_t caller = 0;
    uint32_t req_id = 0;
};
std::unordered_map<uint64_t, KickRecheckTask> g_kick_recheck;

// ---- S4b：AI 虚拟座位命名（方案书 7.3.2：希腊字母序，备至 24 席）----
// seat 0 = 本人（真实玩家）；seat 1..N-1 = AI，名称按座位序取词。
//   验收口径：N=3→Alpha/Beta；N=5→Alpha~Delta；N=8→Alpha~Eta。
const char* const kAiNamePool[] = {
    "Alpha", "Beta", "Gamma", "Delta", "Epsilon", "Zeta", "Eta", "Theta",
    "Iota", "Kappa", "Lambda", "Mu", "Nu", "Xi", "Omicron", "Pi",
    "Rho", "Sigma", "Tau", "Upsilon", "Phi", "Chi", "Psi", "Omega"
};
constexpr size_t kAiNamePoolSize = sizeof(kAiNamePool) / sizeof(kAiNamePool[0]);

std::string ai_name_for_seat(int32_t seat) {
    const size_t idx = static_cast<size_t>(seat) - 1;   // seat 1 → index 0
    if (seat < 1 || idx >= kAiNamePoolSize) {
        return "AI" + std::to_string(seat);             // 越界兜底（>24 席）
    }
    return kAiNamePool[idx];
}

// 取玩家真实 IP（**只能在 global strand 调用**）。失败返回空串。
// getPlayerIp 返回 char* 由 galaxy_malloc 分配，**必须 galaxy_free 释放**。
std::string fetch_player_ip_global(int32_t playerId) {
    if (g_api_ == nullptr || g_api_->getPlayerIp == nullptr ||
        g_api_->galaxy_free == nullptr) {
        return std::string();
    }
    char* raw = g_api_->getPlayerIp(playerId);
    if (raw == nullptr) return std::string();
    std::string ip(raw);
    g_api_->galaxy_free(reinterpret_cast<uint8_t*>(raw));
    return ip;
}
}

constexpr uint16_t kMsgGetModeInfo   = 0x1040;
constexpr uint16_t kMsgQueryRoom     = 0x1042;
constexpr uint16_t kMsgStartGame     = 0x1044;  // S4b：房主开局
constexpr uint16_t kMsgUpdateConfig  = 0x1046;
constexpr uint16_t kMsgRoomEventPush = 0x1048;
constexpr uint16_t kMsgDebugEndGame  = 0x104A;  // S4b：调试终局（debug_tools）
constexpr uint16_t kMsgPveEventPush  = 0x104C;  // S4b：PVE 事件推送
constexpr uint16_t kMsgKickPlayer    = 0x104E;  // S4b：房主踢人
constexpr uint16_t kMsgPveCreate     = 0x1050;  // S4b：创建人机对战
// ---- S5.2 对局区 0x1100/0x1200 ----
constexpr uint16_t kMsgAnswer           = 0x1200;  // AnswerReq / AnswerRsp（同一 msgId）
constexpr uint16_t kMsgSetTrustee       = 0x1204;
constexpr uint16_t kMsgRequestSnapshot  = 0x1206;
constexpr uint16_t kMsgDebugSetHero     = 0x120A;
constexpr uint16_t kMsgDebugSetSeed     = 0x120C;
constexpr uint16_t kMsgPveLeave      = 0x1052;  // S4b：离开人机对战
// S7：排行榜查询（框架无排行榜 wire 消息，故落在插件 0x1000+ 区）
constexpr uint16_t kMsgLeaderboardQuery = 0x1060;

// 房间 ticker 周期（方案书 7.3 定时器预算：每房间 1 个 200ms ticker）
constexpr int32_t kRoomTickMs = 200;
// PVE 全局 ticker 周期（所有 PVE 会话共用一个）
constexpr int32_t kPveTickMs = 200;

// 错误码（方案书 2.4.2 / 7.4）
constexpr int32_t kErrConfigLocked   = 10001;  // 系统锁定项不可改
constexpr int32_t kErrConfigOutOfRange = 10002;  // 越界
constexpr int32_t kErrFinalCheck     = 10020;  // 终检失败（身份表缺档等）
constexpr int32_t kErrNotAvailable   = 10022;  // PVE 不可用 / 已在房间或会话
constexpr int32_t kErrPveNotFound    = 10023;  // PVE 会话不存在（0x1052）

// ---------------------------------------------------------------------------
// 调试通道消息号（方案书 3.2 第 2 条）
// ---------------------------------------------------------------------------
// 0x14FF dev_ping：仅在 debug_tools=true 时注册。
// 未注册时客户端发送 0x14FF 会**收不到任何响应**（框架只打 WARN 并丢弃），
// 测试须能区分"超时（无回包）"与"失败（有错误码）"。
constexpr uint16_t kMsgDevPing = 0x14FF;

namespace {

// ---------------------------------------------------------------------------
// dev_ping handler：回 `pong:<SGS_CORE_VERSION>` 裸串。
// ---------------------------------------------------------------------------
// 说明：该消息不属业务消息，无需 codec 封装（直接返回裸串字节）；
// 但它仍是 0x1000+ 消息，走同一套 handler 与框架的自动建帧路径。
// ★任何需要回包的 handler 必须返回非空字节——返回空 = 不回包（客户端静默等待）。
GalaxyBuffer handle_dev_ping(const GalaxyRuntimeContext* ctx, int32_t playerId,
                             const uint8_t* data, int32_t dataLen) {
    SGS_TRY
    (void)playerId;
    (void)data;
    (void)dataLen;
    log_debug("dev_ping from player %d", ctx != nullptr ? ctx->playerId : 0);
    const std::string pong = std::string("pong:") + SGS_CORE_VERSION;
    return make_buffer(pong);
SGS_CATCH_BUFFER("handle_dev_ping")
}

// ---------------------------------------------------------------------------
// 0x1008 ServerVersionsReq/Rsp（方案书 4.1 / 5.4）
// ---------------------------------------------------------------------------
// 客户端登录成功后主动查询一次，拿到服务端各版本常量，与本地编译期常量比对，
// 不一致则提示升级并阻止进入对局。框架 LoginResponse 不可扩展（4.1），
// 故这是唯一的下发通道；GameStartPush / 录像文件头是权威兜底校验点。
//
// ★始终注册（不受 debug_tools 控制）——它是正式功能，不是调试通道。
constexpr uint16_t kMsgServerVersions = 0x1008;

GalaxyBuffer handle_server_versions(const GalaxyRuntimeContext* ctx, int32_t playerId,
                                    const uint8_t* data, int32_t dataLen) {
    // ★C ABI 异常红线（方案书 2.5 第 9 条）：任何异常不得越界到框架。
    try {
        codec::ServerVersionsReq req;
        if (dataLen <= 0 || !codec::decode_server_versions_req(data, static_cast<std::size_t>(dataLen), &req)) {
            // 解码失败：拿不到 req_id，无法构造有效回包 → 记 ERROR 并不回包
            // （handler 返回空 buffer = 不回包，客户端会超时；这是可接受的
            //   失败表现，因为正常路径不会走到这里——空 payload 已被
            //   onBeforeMessage 拦回错误码 3，wire 损坏只可能来自伪造客户端）。
            log_error("0x1008: malformed request from player %d (len=%d) -> no response",
                      playerId, dataLen);
            return make_empty_buffer();
        }

        codec::ServerVersionsRsp rsp;
        rsp.req_id = req.req_id;
        rsp.code = 0;
        rsp.sgs_core_version = SGS_CORE_VERSION;
        rsp.sgs_protocol_version = SGS_PROTOCOL_VERSION;
        // 框架版本读运行时 ctx（★不是调用框架内部 versionString()——
        // 那是框架内部函数，插件不可见；GalaxyRuntimeContext.serverVersion
        // 才是插件侧唯一可用的框架版本来源）。
        rsp.server_version = (ctx != nullptr && ctx->serverVersion != nullptr)
                                 ? ctx->serverVersion
                                 : "";
        rsp.min_client_version = config().version.min_client_version_str;

        std::vector<uint8_t> bytes;
        if (!codec::encode_server_versions_rsp(rsp, &bytes) || bytes.empty()) {
            log_error("0x1008: encode failed for player %d -> no response", playerId);
            return make_empty_buffer();
        }
        log_debug("0x1008: versions query from player %d (req_id=%u)", playerId,
                  req.req_id);
        return make_buffer(bytes.data(), static_cast<int32_t>(bytes.size()));
    } catch (...) {
        log_error("0x1008: exception -> no response");
        return make_empty_buffer();
    }
}

// ---------------------------------------------------------------------------
// S2：账号区消息 0x1000 / 0x1002 / 0x1004（方案书 5.4）
// ---------------------------------------------------------------------------
// ★Rsp 不占独立 msgId：框架对 handler 返回值自动建帧并用**请求的 msgId**
//   回包，故三个 ID 各自承载两种 payload（方案书 5.4）。
// ★四个 handler 均须 try/catch（C ABI 异常红线，方案书 2.5 第 9 条）。
// ★密码不出现在任何游戏消息中（改密走框架 0x0016），严禁写入任何日志。

constexpr uint16_t kMsgCreateNickname = 0x1000;
constexpr uint16_t kMsgQueryProfile   = 0x1002;
constexpr uint16_t kMsgChangeNickname = 0x1004;

namespace {

// 把昵称同步到框架玩家资料的 display_name（方案书 5.2「三处同步」之②）。
//
// ⚠️ 源码事实：AccountEngine::update_profile 对 display_name / avatar_url /
//    language / metadata **四个字段整体赋值**；桥接层把 NULL 转成空串
//   （cpp_host.cpp thunk_updateProfile）。即**传 NULL 会清空后三个字段**。
//   本项目不使用 avatar/language/metadata，故此处传 NULL 是安全的；
//   若将来用到这些字段，必须先 getPlayerProfile 读出原值再一起回填。
void sync_display_name(int32_t playerId, const std::string& name) {
    if (g_api_ == nullptr || g_api_->updateProfile == nullptr) return;
    g_api_->updateProfile(playerId, name.c_str(), nullptr, nullptr, nullptr);
}

// 实时取积分（方案书 5.2：玩家资料不冗余存储分数，展示时 getScore）。
// 排行榜尚未创建或查询失败时返回 0（S7 才建 sanguosha_points 榜，此处
// 必须容忍"榜不存在"，否则早期阶段会误报）。
int64_t query_points(int32_t playerId) {
    if (g_api_ == nullptr || g_api_->getScore == nullptr) return 0;
    int64_t score = 0;
    if (g_api_->getScore(kPointsBoard, playerId, &score) == 0) return 0;
    return score;
}

// 改名冷却结束时间（ms epoch）。now<=0 或天数为 0 时返回 0（= 无冷却）。
int64_t calc_cooldown_end(int64_t now, int32_t days) {
    if (now <= 0 || days <= 0) return 0;
    return now + static_cast<int64_t>(days) * 86400000LL;
}

}  // namespace

// ---- 0x1000 创建昵称 ----
GalaxyBuffer handle_create_nickname(const GalaxyRuntimeContext* ctx, int32_t playerId,
                                    const uint8_t* data, int32_t dataLen) {
    (void)ctx;
    try {
        codec::CreateNicknameReq req;
        if (!codec::decode_create_nickname_req(
                data, static_cast<std::size_t>(dataLen), &req)) {
            log_error("0x1000: malformed request from player %d (len=%d) -> no response",
                      playerId, dataLen);
            return make_empty_buffer();
        }

        codec::CreateNicknameRsp rsp;
        rsp.req_id = req.req_id;

        // ★校验顺序：**先校验输入，再判状态**。
        //   早期实现先判"已有昵称 → 10006"，导致账号一旦有昵称，之后所有
        //   创建请求都直接返回 10006，格式校验与敏感词校验永远走不到
        //   （S2 测试场景 B/D 共 13 条用例因此全被掩盖）。这是真实行为缺陷：
        //   输入是否合法与账号当前状态无关，错误码不应随状态漂移。
        //   顺序：① 字节上限 → ② 格式 → ③ 敏感词 → ④ 已有昵称 → ⑤ 查重 → ⑥ 成功。
        if (req.nickname.size() > codec::kNicknameMaxBytes) {
            // ① 字节上限（方案书 5.4 字段长度表 max_size:16）
            rsp.code = kErrNicknameInvalid;
            rsp.rule = -1;
        } else {
            sgs::NicknameResult nr = sgs::nickname_check(req.nickname);
            if (!nr.ok()) {
                // ② 格式违规（含"NFC 变体"——组合标记不是汉字）
                rsp.code = kErrNicknameInvalid;
                rsp.rule = -1;
                log_debug("0x1000: player %d invalid nickname (%s) -> 10003",
                          playerId, sgs::nickname_err_text(nr.err));
            } else {
                const int rule = g_filter.find_hit(nr.normalized, nullptr, nullptr);
                if (rule >= 0) {
                    // ③ 命中敏感词：回规则编号，**不回显原词**（方案书 5.5）
                    rsp.code = kErrNicknameInvalid;
                    rsp.rule = rule;
                    log_debug("0x1000: player %d nickname hit filter rule %d", playerId, rule);
                } else {
                    // ④ 已有昵称（输入合法，但账号状态不允许再"创建"）
                    const PlayerProfile* cur = g_profiles.find(playerId);
                    if (cur != nullptr && !cur->nickname.empty()) {
                        rsp.code = kErrNicknameExists;
                    } else if (!g_registry.try_claim(nr.normalized, playerId)) {
                        // ⑤ 查重（内存表为权威）
                        rsp.code = kErrNicknameTaken;
                    } else {
                        // ⑥ 成功：三处同步（方案书 5.2）
                        PlayerProfile* p = g_profiles.get(playerId);
                        p->nickname = nr.normalized;                 // ③ blob
                        sync_display_name(playerId, nr.normalized);  // ② display_name
                        std::string e;
                        if (!g_registry.flush(&e)) {                 // ① 注册表落盘
                            log_error("0x1000: registry flush failed: %s", e.c_str());
                        }
                        if (g_api_ != nullptr && g_api_->markDirty != nullptr) {
                            g_api_->markDirty(playerId);
                        }
                        rsp.code = 0;
                        rsp.nickname = nr.normalized;
                        log_info("0x1000: player %d created nickname (req_id=%u)",
                                 playerId, req.req_id);
                    }
                }
            }
        }

        std::vector<uint8_t> bytes;
        if (!codec::encode_create_nickname_rsp(rsp, &bytes) || bytes.empty()) {
            log_error("0x1000: encode failed for player %d -> no response", playerId);
            return make_empty_buffer();
        }
        return make_buffer(bytes.data(), static_cast<int32_t>(bytes.size()));
    } catch (...) {
        log_error("0x1000: exception -> no response");
        return make_empty_buffer();
    }
}

// ---- 0x1002 查询资料 ----
GalaxyBuffer handle_query_profile(const GalaxyRuntimeContext* ctx, int32_t playerId,
                                  const uint8_t* data, int32_t dataLen) {
    (void)ctx;
    try {
        codec::QueryProfileReq req;
        if (!codec::decode_query_profile_req(
                data, static_cast<std::size_t>(dataLen), &req)) {
            log_error("0x1002: malformed request from player %d (len=%d) -> no response",
                      playerId, dataLen);
            return make_empty_buffer();
        }

        codec::QueryProfileRsp rsp;
        rsp.req_id = req.req_id;

        const int64_t target = (req.target_player_id == 0)
                                   ? static_cast<int64_t>(playerId)
                                   : req.target_player_id;
        const bool is_self = (target == static_cast<int64_t>(playerId));

        // 查他人时目标必须"已知"：注册表有记录，或当前在线。
        // （插件无法枚举全部玩家，故以此两者作为存在性判据。）
        if (!is_self) {
            std::string nm;
            bool known = g_registry.reverse(target, &nm);
            if (!known && g_api_ != nullptr && g_api_->isPlayerOnline != nullptr) {
                known = (g_api_->isPlayerOnline(static_cast<int32_t>(target)) != 0);
            }
            if (!known) rsp.code = kErrProfileNotFound;
        }

        if (rsp.code == 0) {
            rsp.player_id = target;

            // 昵称：优先内存档案（含历史/冷却等完整状态），其次注册表。
            const PlayerProfile* p = g_profiles.find(target);
            if (p != nullptr && !p->nickname.empty()) {
                rsp.nickname = p->nickname;
            } else {
                std::string nm;
                if (g_registry.reverse(target, &nm)) rsp.nickname = nm;
            }

            rsp.score = query_points(static_cast<int32_t>(target));
            if (p != nullptr) rsp.stats = p->stats;

            // 冷却信息属隐私，仅查自己时返回（方案书 5.4）
            rsp.nickname_change_cooldown_end =
                (is_self && p != nullptr) ? p->cooldown_end : 0;
        }

        std::vector<uint8_t> bytes;
        if (!codec::encode_query_profile_rsp(rsp, &bytes) || bytes.empty()) {
            log_error("0x1002: encode failed for player %d -> no response", playerId);
            return make_empty_buffer();
        }
        return make_buffer(bytes.data(), static_cast<int32_t>(bytes.size()));
    } catch (...) {
        log_error("0x1002: exception -> no response");
        return make_empty_buffer();
    }
}

// ---- 0x1004 改昵称 ----
GalaxyBuffer handle_change_nickname(const GalaxyRuntimeContext* ctx, int32_t playerId,
                                    const uint8_t* data, int32_t dataLen) {
    (void)ctx;
    try {
        codec::ChangeNicknameReq req;
        if (!codec::decode_change_nickname_req(
                data, static_cast<std::size_t>(dataLen), &req)) {
            log_error("0x1004: malformed request from player %d (len=%d) -> no response",
                      playerId, dataLen);
            return make_empty_buffer();
        }

        codec::ChangeNicknameRsp rsp;
        rsp.req_id = req.req_id;

        // ★只读查找，不创建（方案书 5.2「保存侧无副作用」）：
        //   早期这里用 `get()`（"不存在则创建空档案"），导致**任何** 0x1004 请求
        //   ——包括昵称非法、命中敏感词的探测性请求——都会为该玩家凭空插入一条
        //   空档案，随后 onPlayerSave 把它持久化成 2 字节 blob。后果是：
        //   ① 内存表被无效条目污染；②"档案存在与否"失去"该玩家是否真的用过
        //   昵称"的语义；③ 恶意刷请求即可放大档案表。
        //   对齐 0x1000 的做法：**只在成功分支**才 get()。
        PlayerProfile* p = g_profiles.find_rw(playerId);

        // ★与 0x1000 同一原则：**先校验输入，再判状态**。
        //   顺序：① 字节上限 → ② 格式 → ③ 敏感词 → ④ 与原名相同 →
        //         ⑤ 尚无昵称 → ⑥ 冷却 → ⑦ 查重 → ⑧ 成功。
        if (req.nickname.size() > codec::kNicknameMaxBytes) {
            // ① 字节上限
            rsp.code = kErrNicknameInvalid;
            rsp.rule = -1;
        } else {
            sgs::NicknameResult nr = sgs::nickname_check(req.nickname);
            if (!nr.ok()) {
                // ② 格式违规
                rsp.code = kErrNicknameInvalid;
                rsp.rule = -1;
            } else {
                const int rule = g_filter.find_hit(nr.normalized, nullptr, nullptr);
                if (rule >= 0) {
                    // ③ 命中敏感词
                    rsp.code = kErrNicknameInvalid;
                    rsp.rule = rule;
                } else if (p != nullptr && nr.normalized == p->nickname) {
                    // ④ 与原昵称相同：无变化，直接成功（不消耗冷却、不改历史）
                    rsp.code = 0;
                    rsp.nickname = p->nickname;
                } else if (p == nullptr || p->nickname.empty()) {
                    // ⑤ 尚无昵称：应先走 0x1000 创建
                    rsp.code = kErrNicknameNone;
                } else {
                    const int64_t now = (g_api_ != nullptr && g_api_->getServerTime != nullptr)
                                            ? g_api_->getServerTime()
                                            : 0;
                    if (now > 0 && now < p->cooldown_end) {
                        // ⑥ 冷却中
                        rsp.code = kErrNicknameCooldown;
                        rsp.cooldown_end = p->cooldown_end;
                    } else {
                        int64_t owner = 0;
                        if (g_registry.lookup(nr.normalized, &owner) && owner != playerId) {
                            // ⑦ 已被他人占用
                            rsp.code = kErrNicknameTaken;
                        } else {
                            // ⑧ 成功：释放旧 key、占用新 key
                            const std::string old = p->nickname;
                            g_registry.set(playerId, nr.normalized);
                            p->history.push_back(old);
                            if (p->history.size() > kNicknameHistoryMax) {
                                p->history.erase(p->history.begin());
                            }
                            p->nickname = nr.normalized;
                            p->cooldown_end = calc_cooldown_end(
                                now, config().nickname.change_cooldown_days);

                            sync_display_name(playerId, nr.normalized);
                            std::string e;
                            if (!g_registry.flush(&e)) {
                                log_error("0x1004: registry flush failed: %s", e.c_str());
                            }
                            if (g_api_ != nullptr && g_api_->markDirty != nullptr) {
                                g_api_->markDirty(playerId);
                            }
                            rsp.code = 0;
                            rsp.nickname = nr.normalized;
                            log_info("0x1004: player %d changed nickname (req_id=%u)",
                                     playerId, req.req_id);
                        }
                    }
                }
            }
        }

        std::vector<uint8_t> bytes;
        if (!codec::encode_change_nickname_rsp(rsp, &bytes) || bytes.empty()) {
            log_error("0x1004: encode failed for player %d -> no response", playerId);
            return make_empty_buffer();
        }
        return make_buffer(bytes.data(), static_cast<int32_t>(bytes.size()));
    } catch (...) {
        log_error("0x1004: exception -> no response");
        return make_empty_buffer();
    }
}

// ---------------------------------------------------------------------------
// 0x1020 AnnouncementListReq/Rsp（方案书 6.2）
// ---------------------------------------------------------------------------
// 客户端登录成功后拉取全量生效公告。
//
// ★0x1020 的 Rsp 走 handler 返回值，由**框架自动建帧**并对 ≥256B 的 payload
//   做 gzip——插件**不要**自行建帧（方案书 6.2 实现要点第 2 条）。
//   （对比：0x1022 是单向推送，必须插件自构帧，见 push_announcement_changed。）
//
// ★10030 只用于"能被解码但语义非法"的请求；若整包 0 字节会先被
//   onBeforeMessage 拦回错误码 3，**根本进不到本 handler**。
constexpr uint16_t kMsgAnnouncementList = 0x1020;
// 0x1022 为单向推送，无对应 Req，故**不注册 handler**。
constexpr uint16_t kMsgAnnouncementChanged = 0x1022;
// ★0x1023：服务端定时横幅（单向推送，无 Req，不注册 handler）。
constexpr uint16_t kMsgBannerPush = 0x1023;

constexpr int32_t kErrAnnouncementBadRequest = 10030;

GalaxyBuffer handle_announcement_list(const GalaxyRuntimeContext* ctx, int32_t playerId,
                                      const uint8_t* data, int32_t dataLen) {
    (void)ctx;
    try {
        codec::AnnouncementListReq req;
        if (!codec::decode_announcement_list_req(
                data, static_cast<std::size_t>(dataLen), &req)) {
            log_error("0x1020: malformed request from player %d (len=%d) -> no response",
                      playerId, dataLen);
            return make_empty_buffer();
        }

        codec::AnnouncementListRsp rsp;
        rsp.req_id = req.req_id;

        // 语义非法：req_id 必须 ≥ 1（方案书 6.2 第 9 条）。
        // 注意：req_id=0 但**其余字段为空**时整包 0 字节，会在更早被拦成
        // 错误码 3；能走到这里的 req_id=0 说明包里还有别的字段，属语义非法。
        if (req.req_id == 0) {
            rsp.code = kErrAnnouncementBadRequest;
        } else {
            rsp.code = 0;
            rsp.revision = g_announcements.revision();
            for (const auto& a : g_announcements.enabled_items()) {
                codec::AnnouncementItem it;
                it.id = a.id;
                it.title = a.title;
                it.content = a.content;
                it.publish_at = a.publish_at;
                rsp.items.push_back(std::move(it));
            }
            log_debug("0x1020: player %d pulled %u announcement(s), revision=%u",
                      playerId, static_cast<unsigned>(rsp.items.size()), rsp.revision);
        }

        std::vector<uint8_t> bytes;
        if (!codec::encode_announcement_list_rsp(rsp, &bytes) || bytes.empty()) {
            log_error("0x1020: encode failed for player %d -> no response", playerId);
            return make_empty_buffer();
        }
        return make_buffer(bytes.data(), static_cast<int32_t>(bytes.size()));
    } catch (...) {
        log_error("0x1020: exception -> no response");
        return make_empty_buffer();
    }
}

// 0x1022 单向推送：插件**自构完整 wire 帧**后 broadcastGlobal。
//
// ★为什么必须自构帧：broadcastGlobal 只裸写字节，不建帧、不压缩
//   （方案书 2.5 推送红线）。漏建帧客户端会解出垃圾数据。
// ★为什么必须 flags=0（不压缩）：插件只嵌了 zlib 的** inflate 侧**，
//   没有 deflate.c / trees.c / compress.c，根本不具备压缩能力（方案书 8.9.1
//   与 2.5 的 make_push_frame 一致）。框架入站按 flags 判断，flags=0 直接把
//   payload 交给插件，链路完全可行。
// ★为什么只能在 global strand 调用：broadcastGlobal 是 global strand only
//   API；本函数只被 60s 定时器回调（global strand）调用。
// ★0 人在线时是**静默 no-op**（源码：世界房玩家列表为空直接 return，
//   无日志无返回值），"0 人在线推公告"不得判为失败。
void push_announcement_changed(uint32_t revision, int32_t enabled_count) {
    if (g_api_ == nullptr || g_api_->broadcastGlobal == nullptr) return;
    try {
        codec::AnnouncementChangedPush push;
        push.revision = revision;
        push.enabled_count = enabled_count;
        std::vector<uint8_t> body;
        if (!codec::encode_announcement_changed_push(push, &body) || body.empty()) {
            log_error("0x1022: encode failed -> push skipped");
            return;
        }
        std::vector<uint8_t> frame =
            codec::make_push_frame(kMsgAnnouncementChanged, body);
        if (frame.empty()) {
            log_error("0x1022: frame build failed -> push skipped");
            return;
        }
        g_api_->broadcastGlobal(frame.data(), static_cast<int32_t>(frame.size()));
        log_info("0x1022: announcement changed push sent (revision=%u, enabled=%d)",
                 revision, enabled_count);
    } catch (...) {
        log_error("0x1022: exception -> push skipped");
    }
}

// 0x1023 定时横幅推送：与 0x1022 同一套自构帧规则（broadcastGlobal 只裸写字节）。
// ★只在 cron 命中的那一刻调用：不缓存、不重放、客户端启动时不会补发。
void push_banner() {
    if (g_api_ == nullptr || g_api_->broadcastGlobal == nullptr) return;
    const auto& cfg = config().banner;
    if (!cfg.enabled || cfg.text.empty() || cfg.cron.empty()) return;
    try {
        codec::BannerPush push;
        push.banner_id = ++g_banner_seq;
        push.text = cfg.text;
        push.duration_ms = cfg.duration_sec * 1000;
        push.repeat = cfg.repeat;
        push.speed_px_s = cfg.speed_px_s;
        std::vector<uint8_t> body;
        if (!codec::encode_banner_push(push, &body) || body.empty()) {
            log_error("0x1023: encode failed -> banner push skipped");
            return;
        }
        std::vector<uint8_t> frame = codec::make_push_frame(kMsgBannerPush, body);
        if (frame.empty()) {
            log_error("0x1023: frame build failed -> banner push skipped");
            return;
        }
        g_api_->broadcastGlobal(frame.data(), static_cast<int32_t>(frame.size()));
        log_info("0x1023: banner push sent (id=%u, %d ms, repeat=%d, speed=%d)",
                 push.banner_id, push.duration_ms, push.repeat, push.speed_px_s);
    } catch (...) {
        log_error("0x1023: exception -> banner push skipped");
    }
}

// 公告表热加载检测（与敏感词表共用 60s 定时器，同处 global strand，无竞态）。
// 返回 true 表示内容发生变化且已推送。
bool reload_announcements_if_changed() {
    const std::string& path = config().announcements.file;
    std::error_code ec;
    const auto t = std::filesystem::last_write_time(path, ec);
    if (ec) {
        // 文件被删：按"空表"重新加载（revision 若变化则推送）。
        const uint32_t before = g_announcements.revision();
        std::string e;
        if (!g_announcements.load(path, config().announcements.max_items,
                                  config().announcements.max_content_chars, &e)) {
            log_error("announcements reload failed: %s", e.c_str());
            return false;
        }
        if (!e.empty()) log_warn("announcements: %s", e.c_str());
        if (g_announcements.revision() != before) {
            log_warn("announcements file removed (%s); table cleared", path.c_str());
            push_announcement_changed(g_announcements.revision(),
                                      g_announcements.enabled_count());
            return true;
        }
        return false;
    }

    const int64_t ms = static_cast<int64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            t.time_since_epoch()).count());
    if (ms == g_announcements_mtime_ms) {
        return false;  // mtime 未变：不做任何 I/O，也不推送
    }
    const int64_t prev_mtime = g_announcements_mtime_ms;
    g_announcements_mtime_ms = ms;

    const uint32_t before = g_announcements.revision();
    std::string e;
    if (!g_announcements.load(path, config().announcements.max_items,
                              config().announcements.max_content_chars, &e)) {
        // ★解析失败：保留旧表 + WARN，**不递增 revision、不推送**（方案书 6.2 第 4 条）。
        log_warn("announcements reload failed (%s): %s -> keeping previous table",
                 path.c_str(), e.c_str());
        // mtime 已更新，避免下次再重复解析同一份坏文件
        (void)prev_mtime;
        return false;
    }
    if (!e.empty()) log_warn("announcements: %s", e.c_str());

    if (g_announcements.revision() != before) {
        log_info("announcements reloaded: %d enabled item(s), revision %u -> %u",
                 g_announcements.enabled_count(), before,
                 g_announcements.revision());
        push_announcement_changed(g_announcements.revision(),
                                  g_announcements.enabled_count());
        return true;
    }
    // mtime 变但内容未变（如 touch）：不递增、不推送（方案书 6.2 第 7 条）
    log_debug("announcements: mtime changed but content identical (revision=%u) "
              "-> no push", before);
    return false;
}

// ---------------------------------------------------------------------------
// 34 个 mandatory 钩子 —— S0 全部为空/默认实现
// ---------------------------------------------------------------------------

// ① 生命周期

int32_t on_version_check(const GalaxyRuntimeContext* ctx, const char* clientVersion) noexcept {
    SGS_TRY
    // ---- S1：SemVer 门禁（方案书 4.2）----
    //
    // ★执行环境：本钩子在 **global strand** 上被调用（ctx.executionMode
    //   ="version_check"），因此**禁止阻塞**：不得读文件、不得做同步 I/O。
    //   门槛串已在插件加载时预解析缓存（config().version.*），此处只做比较。
    // ★返回值：宿主按 `!= 0` 转 bool，故统一返回 0（拒绝）/ 1（放行）。
    // ★ctx.playerId == 0（握手期，未绑定玩家），ctx.clientIp 可用。

    const char* shown = (clientVersion != nullptr) ? clientVersion : "";
    const char* ip = (ctx != nullptr && ctx->clientIp != nullptr) ? ctx->clientIp : "";

    // ① 非法版本串 → 拒绝（含**空串**：0x0002 走框架内建路由不经
    //    onBeforeMessage，空 payload 会照常进钩子，不能假设入参非空）。
    sgs::SemVer v = sgs::semver_parse(clientVersion);
    if (!v.has_value) {
        log_warn("invalid version string '%s' from %s -> reject", shown, ip);
        return 0;
    }

    const sgs_plugin::VersionConfig& vc = config().version;

    if (v.is_prerelease()) {
        // ② 预发布版本：生产模式直接拒绝；beta 模式按 beta 门槛比较。
        if (vc.reject_prerelease) {
            log_info("version '%s' from %s -> reject (prerelease rejected in "
                     "production mode)", shown, ip);
            return 0;
        }
        if (!sgs::semver_at_least(v, vc.min_client_version_beta)) {
            log_info("version '%s' from %s -> reject (below beta gate %s)",
                     shown, ip, vc.min_client_version_beta_str.c_str());
            return 0;
        }
        log_debug("version '%s' from %s -> accept (beta gate)", shown, ip);
        return 1;
    }

    // ③ 正式版本：与 min_client_version 比较，>= 即放行。
    //    （build 元数据不参与比较，semver_compare 已按 SemVer §10 处理。）
    if (!sgs::semver_at_least(v, vc.min_client_version)) {
        log_info("version '%s' from %s -> reject (below min_client_version %s)",
                 shown, ip, vc.min_client_version_str.c_str());
        return 0;
    }
    log_debug("version '%s' from %s -> accept", shown, ip);
    return 1;
SGS_CATCH_REJECT("on_version_check")
}

void on_player_registered(const GalaxyRuntimeContext* ctx, int32_t playerId) noexcept {
    SGS_TRY
    (void)ctx;
    log_debug("player registered: %d", playerId);
SGS_CATCH_VOID("on_player_registered")
}

void on_device_auth(const GalaxyRuntimeContext* ctx, const char* deviceId,
                    int32_t playerId) noexcept {
    SGS_TRY
    (void)ctx;
    (void)deviceId;
    log_debug("device auth: player %d", playerId);
SGS_CATCH_VOID("on_device_auth")
}

void on_custom_auth(const GalaxyRuntimeContext* ctx, const char* customId,
                    int32_t playerId) noexcept {
    SGS_TRY
    (void)ctx;
    (void)customId;
    log_debug("custom auth: player %d", playerId);
SGS_CATCH_VOID("on_custom_auth")
}

void on_player_loaded(const GalaxyRuntimeContext* ctx, int32_t playerId,
                      const uint8_t* data, int32_t dataLen) noexcept {
    SGS_TRY
    (void)ctx;
    // ★覆盖式重建（幂等，方案书 5.2 红线）：
    //   本钩子**不是"登录"语义**——框架对不在在线表的玩家做钱包类操作时会
    //   重新 load，重连时若在线表条目已被清理也会重新加载。故：
    //   ① 解析结果整体替换内存档案（禁止累加、禁止发"登录态"推送）；
    //   ② 判定"真实上线"只能用 isPlayerOnline / 会话存在性，绝不能把一次
    //      onPlayerLoaded 当成一次登录事件。
    g_profiles.on_loaded(playerId, data, dataLen);

    // 注册表在重启后由 tsv 重建；若 tsv 丢失而 blob 仍留有昵称，此处以
    // blob 回填，保证"注册表 ↔ 档案"一致（方案书 5.5 三处同步验收）。
    //
    // ★冲突处理（方案书 5.2：**内存注册表是权威查重**）：
    //   若 blob 里的昵称已被**他人**占用，早期实现只记 WARN 就放过，结果档案里
    //   仍留着一个不属于自己的昵称——0x1002 查资料时 nickname 优先取档案，
    //   于是显示层会出现两个同名玩家，好友查找/座位显示/战绩归属全部错乱。
    //   正确做法：以注册表为准，**清空该玩家的档案昵称**并 markDirty，
    //   玩家下次查询会看到"无昵称"，走 0x1000 重新创建即可。
    //   （触发条件：tsv 丢失而 DB 保留、且两个玩家的 blob 恰好声明同一昵称，
    //    正常运营下极罕见——但一旦发生必须有确定行为，不能静默放过。）
    PlayerProfile* p = g_profiles.find_rw(playerId);
    if (p != nullptr && !p->nickname.empty()) {
        if (!g_registry.try_claim(p->nickname, playerId)) {
            int64_t owner = 0;
            g_registry.lookup(p->nickname, &owner);
            log_warn("player %d: nickname '%s' from blob is already taken by "
                     "player %lld (registry is authoritative) -> clearing from "
                     "profile; player must re-create via 0x1000",
                     playerId, p->nickname.c_str(),
                     static_cast<long long>(owner));
            p->nickname.clear();
            if (g_api_ != nullptr && g_api_->markDirty != nullptr) {
                g_api_->markDirty(playerId);
            }
        }
    }
    log_debug("player loaded: %d (nickname='%s')", playerId,
              p != nullptr ? p->nickname.c_str() : "");
SGS_CATCH_VOID("on_player_loaded")
}

GalaxyBuffer on_player_save(const GalaxyRuntimeContext* ctx, int32_t playerId) noexcept {
    (void)ctx;
    // ★只序列化当前状态快照、无副作用（幂等）：
    //   本钩子会被 markDirty / savePlayerData / batchSavePlayers / 改密 /
    //   关停序列**多次**触发，任何累加语义都会让 blob 随保存次数增长。
    try {
        const std::vector<uint8_t> blob = g_profiles.on_save(playerId);
        if (blob.empty()) {
            // 无档案 → 返回空 buffer（= 无数据要保存，框架语义）
            return make_empty_buffer();
        }
        return make_buffer(blob.data(), static_cast<int32_t>(blob.size()));
    } catch (...) {
        log_error("onPlayerSave: exception for player %d -> persist nothing", playerId);
        return make_empty_buffer();
    }
}

// ---------------------------------------------------------------------------
// 聊天二道防线（方案书 5.3）
// ---------------------------------------------------------------------------
// 复用昵称的同一份敏感词表：命中后**逐字符替换为 `*`**（数量与原词码点数
// 一致）后正常广播与持久化，**不丢弃**——框架 onChatMessage 的语义就是
// "返回修改后的文本"，返回空串才是丢弃（方案书 5.3 明确）。
//
// ★返回值必须用 galaxy_malloc 分配（框架用 galaxy_free 释放）；用 new[]
//   会跨模块分配器不匹配，属内存破坏级错误。
char* on_chat_message(const GalaxyRuntimeContext* ctx, int32_t playerId,
                      const char* channelId, const char* message) noexcept {
    (void)ctx;
    (void)channelId;
    try {
        if (message == nullptr) {
            return nullptr;  // 无文本：保持框架默认行为
        }
        const std::string masked = g_filter.mask(message);
        if (masked == message) {
            // 未命中：返回原文本的副本（必须返回新分配内存，框架会释放）
            return dup_cstr(message);
        }
        log_debug("chat filtered for player %d", playerId);
        return dup_cstr(masked);
    } catch (...) {
        log_error("onChatMessage: exception for player %d -> keep original", playerId);
        // 异常时返回原文副本（宁可放行也不能崩）——异常绝不能越界到框架。
        return (message != nullptr) ? dup_cstr(message) : nullptr;
    }
}

// ② 房间事件

// ---- 房间区公共小工具（handlers 与推送共用）----
namespace {

// 取玩家昵称（无昵称时返回空串）
std::string nickname_of(int32_t playerId) {
    const PlayerProfile* p = g_profiles.find(playerId);
    return (p != nullptr) ? p->nickname : std::string();
}

// 0x1048 配置变更推送（定义在下方"0x1048 事件推送"小节，此处提前声明）
void push_config_changed(int32_t roomId, const GameConfig& cfg);

// ★房间配置实时镜像写入 metadata（方案书 7.2）。
//   getRoomList 返回的 GalaxyRoomSummary **不含 metadata**，所以列表页看不到；
//   但 onBeforePlayerEnterRoom 等钩子可用 getRoomMetadata(roomId) 反查 mode_id，
//   故 metadata 必须保持最新，**且必含 mode_id 键**（插件房间表反查模式依赖它）。
//   setRoomMetadata 是 SDK 提供的写接口（galaxy_plugin.h:912）。
// ★in_game 也写进镜像：S4b 的 0x1044/0x104E 在 **global strand** 执行，
//   按 7.3 红线禁止读 room_table()，只能靠 metadata 镜像判断房间是否在对局中。
//   （setRoomMetadata 内部是 post 到 room strand 的**异步**调用，见 9.3，
//     故 onGameStart 刚触发就立即查询可能读到旧值——属可接受的边缘时序，
//     踢人/开局的核心校验由框架自身在 room strand 上兜底。）
void write_room_metadata(int32_t roomId, const std::string& mode_id,
                         const GameConfig& cfg, bool in_game) {
    if (g_api_ == nullptr || g_api_->setRoomMetadata == nullptr) return;
    // 手动拼 JSON（保持键序稳定，且避免为这一处引入序列化依赖）
    std::string j = "{";
    j += "\"mode_id\":\"" + mode_id + "\"";
    j += ",\"seat_count\":" + std::to_string(cfg.seat_count);
    j += ",\"play_time_sec\":" + std::to_string(cfg.play_time_sec);
    j += ",\"allow_chat\":" + std::string(cfg.allow_chat ? "true" : "false");
    j += ",\"allow_spectate\":" + std::string(cfg.allow_spectate ? "true" : "false");
    j += ",\"in_game\":" + std::string(in_game ? "true" : "false");
    j += "}";
    g_api_->setRoomMetadata(roomId,
                            reinterpret_cast<const uint8_t*>(j.data()),
                            static_cast<int32_t>(j.size()));
}

// ★global strand 读房间 metadata 镜像，解析出 mode_id / seat_count / in_game。
//   S4b 的 0x1044/0x104E handler 在 global strand 执行，按 7.3 红线**禁止**
//   读 room_table()，故只能读镜像。
// ★getRoomMetadata 返回 GalaxyBuffer，.data 由 galaxy_malloc 分配，
//   **必须 galaxy_free 释放**（即使 length==0 也要释放，否则每次查询泄漏一块）。
//   本函数用 RAII 保证异常路径也不漏。
struct RoomMetaView {
    bool ok = false;
    std::string mode_id;
    int32_t seat_count = 0;
    bool in_game = false;
};

RoomMetaView read_room_metadata_view(int32_t roomId) {
    RoomMetaView v;
    if (g_api_ == nullptr || g_api_->getRoomMetadata == nullptr ||
        g_api_->galaxy_free == nullptr) {
        return v;
    }
    GalaxyBuffer buf = g_api_->getRoomMetadata(roomId);
    struct Guard {
        const GalaxyAPI* api;
        uint8_t* p;
        ~Guard() { if (api != nullptr && api->galaxy_free != nullptr && p != nullptr) api->galaxy_free(p); }
    } guard{g_api_, buf.data};
    if (buf.data == nullptr || buf.length <= 0) return v;

    try {
        auto j = nlohmann::json::parse(
            reinterpret_cast<const char*>(buf.data),
            reinterpret_cast<const char*>(buf.data) + buf.length,
            nullptr, true);
        if (j.contains("mode_id") && j["mode_id"].is_string()) {
            v.mode_id = j["mode_id"].get<std::string>();
        }
        if (j.contains("seat_count") && j["seat_count"].is_number_integer()) {
            v.seat_count = j["seat_count"].get<int32_t>();
        }
        if (j.contains("in_game") && j["in_game"].is_boolean()) {
            v.in_game = j["in_game"].get<bool>();
        }
        v.ok = true;
    } catch (const std::exception&) {
        return v;   // 解析失败：按"未知"处理，调用方自行决定放行或拒绝
    }
    return v;
}

// UpdateRoomConfigRsp 编码为 GalaxyBuffer（编码失败返回空 buffer = 不回包）
GalaxyBuffer encode_room_rsp_to_buffer(const codec::UpdateRoomConfigRsp& rsp) {
    std::vector<uint8_t> bytes;
    if (!codec::encode_update_config_rsp(rsp, &bytes) || bytes.empty()) {
        log_error("0x1046: encode failed -> no response");
        return make_empty_buffer();
    }
    return make_buffer(bytes.data(), static_cast<int32_t>(bytes.size()));
}

}  // namespace

// ---------------------------------------------------------------------------
// 房间区 handlers（S4a，方案书 7.4）
// ---------------------------------------------------------------------------

// ---- 0x1040 查询模式信息 ----
GalaxyBuffer handle_get_mode_info(const GalaxyRuntimeContext* ctx, int32_t playerId,
                                  const uint8_t* data, int32_t dataLen) noexcept {
    SGS_TRY
    GalaxyBuffer empty{nullptr, 0};
    if (data == nullptr || dataLen <= 0) return empty;
    codec::GetModeInfoReq req;
    if (!codec::decode_get_mode_info_req(data, static_cast<size_t>(dataLen), &req)) {
        return empty;
    }
    (void)ctx; (void)playerId;

    codec::GetModeInfoRsp rsp;
    rsp.req_id = req.req_id;
    rsp.code = 0;
    for (const GameMode* m : ModeRegistry::instance().all_modes()) {
        ModeInfo mi;
        mi.mode_id = m->mode_id;
        mi.display_name = m->display_name;
        mi.min_seats = 3;
        mi.max_seats = 8;
        const ModeConfigEntry* mc = find_mode_config(m->mode_id);
        if (mc != nullptr) {
            mi.min_seats = mc->seat_min;
            mi.max_seats = mc->seat_max;
            build_default_config(m->mode_id, &mi.default_cfg, nullptr);
        }
        rsp.modes.push_back(mi);
    }
    std::vector<uint8_t> bytes;
    if (!codec::encode_get_mode_info_rsp(rsp, &bytes) || bytes.empty()) return empty;
    return make_buffer(bytes.data(), static_cast<int32_t>(bytes.size()));
SGS_CATCH_BUFFER("handle_get_mode_info")
}

// ---- 0x1042 查询房间 ----
// ★房间列表拿不到 metadata（getRoomList 返回 GalaxyRoomSummary，字段不含
//   metadata），故配置/座位/就绪态一律走本消息精确查询。
// 懒惰解析房主：优先实时查询（消息 handler 在 global strand，可用），
// 查不到再回退到 RoomCtx 缓存值。避免"建房瞬间查不到"遗留的错误房主。
static int32_t resolve_owner(int32_t room_id, RoomCtx* rc) {
    if (g_api_ != nullptr && g_api_->getRoomOwner != nullptr) {
        const int32_t o = g_api_->getRoomOwner(room_id);
        if (o > 0) {
            if (rc != nullptr) rc->owner_player_id_ = o;   // 顺带纠正缓存
            return o;
        }
    }
    return rc != nullptr ? rc->owner_player_id_ : 0;
}

GalaxyBuffer handle_query_room(const GalaxyRuntimeContext* ctx, int32_t playerId,
                               const uint8_t* data, int32_t dataLen) noexcept {
    SGS_TRY
    GalaxyBuffer empty{nullptr, 0};
    if (data == nullptr || dataLen <= 0) return empty;
    codec::QueryRoomReq req;
    if (!codec::decode_query_room_req(data, static_cast<size_t>(dataLen), &req)) {
        return empty;
    }
    (void)ctx; (void)playerId;

    codec::QueryRoomRsp rsp;
    rsp.req_id = req.req_id;
    rsp.room_id = req.room_id;

    auto& tbl = room_table();
    auto it = tbl.find(req.room_id);
    if (it == tbl.end()) {
        rsp.code = kErrProfileNotFound;  // 10009 房间不存在
    } else {
        RoomCtx* rc = it->second.get();
        rsp.code = 0;
        rsp.mode_id = rc->mode_id_;
        rsp.in_game = rc->in_game_;
        // 返回**房间当前配置**（含 0x1046 已改动的项），而非模式默认值
        rsp.cfg = rc->cfg_;

        // 成员名单以框架 getRoomPlayers 为真实来源，插件表补 seat/nickname/ready。
        //
        // ★★座位号**必须**取自插件权威座位表 rc->seats_，不能用 members 的下标。
        //   两者语义不同：rc->seats_ 按"最小未占用下标"分配，有人离开后会留空洞
        //   （A:0, B:1, C:2 → B 离开 → {A:0, C:2}）；而 members 下标永远连续
        //   （[A,C] → 0,1）。于是一次离开后 0x1042 就会给 C 返回 seat=1，
        //   而当初 0x1048 PlayerJoin 推的是 2 —— **同一个实体在两个协议通道上
        //   座位号不一致**。客户端以 0x1048 增量维护、以 0x1042 全量校正，
        //   二者冲突即状态漂移：座位 UI 错位、同 IP 标记打错人、房主高亮指错。
        //   方案书 7.3 ④ 明确"座位表按下标排列、seats_[seat] 可直接索引"，
        //   权威侧就是 rc->seats_。
        rsp.owner_seat = 0;
        int idx = 0;
        std::vector<int32_t> members;
        if (g_api_ != nullptr && g_api_->getRoomPlayers != nullptr) {
            GalaxyBuffer buf = g_api_->getRoomPlayers(req.room_id);
            if (buf.data != nullptr && buf.length >= static_cast<int32_t>(sizeof(int32_t))) {
                const int32_t n = buf.length / static_cast<int32_t>(sizeof(int32_t));
                const int32_t* p = reinterpret_cast<const int32_t*>(buf.data);
                for (int32_t i = 0; i < n; ++i) members.push_back(p[i]);
            }
            if (buf.data != nullptr && g_api_->galaxy_free != nullptr) {
                g_api_->galaxy_free(const_cast<uint8_t*>(buf.data));
            }
        }
        for (int32_t pid : members) {
            codec::SeatBrief sb;
            // 权威座位号；查不到说明该成员未经 onPlayerEnterRoom 登记
            // （房间表曾丢失重建等异常），回退下标并记 WARN，避免静默错号。
            auto sit = rc->seats_.find(pid);
            if (sit != rc->seats_.end()) {
                sb.seat = sit->second;
            } else {
                sb.seat = idx;
                log_warn("0x1042: player %d in room %d has no seat in plugin "
                         "table -> fallback to index %d", pid, req.room_id, idx);
            }
            sb.player_id = pid;
            sb.nickname = nickname_of(pid);
            sb.is_ai = false;
            sb.ready = (rc->ready_players_.find(pid) != rc->ready_players_.end());
            if (pid == resolve_owner(req.room_id, rc)) rsp.owner_seat = sb.seat;
            rsp.seats.push_back(sb);
            ++idx;
        }
        // 框架房间状态：0=PREPARING / 1=PLAYING（对局中标志由插件 in_game 表达）
        rsp.state = rc->in_game_ ? 1 : 0;
    }

    std::vector<uint8_t> bytes;
    if (!codec::encode_query_room_rsp(rsp, &bytes) || bytes.empty()) return empty;
    return make_buffer(bytes.data(), static_cast<int32_t>(bytes.size()));
SGS_CATCH_BUFFER("handle_query_room")
}

// ---- ★fled 映射陷阱的唯一正确查房入口（2026-11-16 用户实测缺陷）----
//   框架 RoomEngine::leave_room 后**故意保留** player_to_room_ 映射（源码注释
//   "do NOT erase player_to_room_ here"，供 can_reconnect_to_room 识别 fled
//   并拒绝重连），因此 `getPlayerRoomId` 对**已离房**玩家仍返回旧房号
//   （总体方案书 7.6 附带坑 / server_design.md 394 明文记载）。
//   后果：用户建房 → 离开 → 点「人机对战」，0x1050 的"已在框架房间"检查
//   命中 stale 映射 → 回 10022"对局中不允许该操作"，表现为"离开房间没真正离开"。
//   修复口径与总体方案书一致："不能只信 ctx.roomId > 0，必须复核座位表"。
//   ★用 getRoomPlayers（框架标注 global/room 双 strand 可调用）复核成员表，
//     不读 room_table()（RoomCtx 是 room strand 独占，7.3 strand 红线）。
//   返回**真实在房**的 roomId；不在房（stale 映射 / 房已解散 / 已离座）返回 0。
static int32_t active_room_of(int32_t playerId) {
    int32_t room_id = 0;
    if (g_api_ != nullptr && g_api_->getPlayerRoomId != nullptr) {
        room_id = g_api_->getPlayerRoomId(playerId);
    }
    if (room_id == 0) return 0;
    if (g_api_ == nullptr || g_api_->getRoomPlayers == nullptr) return room_id;
    GalaxyBuffer buf = g_api_->getRoomPlayers(room_id);
    bool seated = false;
    if (buf.data != nullptr && buf.length >= static_cast<int32_t>(sizeof(int32_t))) {
        const int32_t n = buf.length / static_cast<int32_t>(sizeof(int32_t));
        const int32_t* p = reinterpret_cast<const int32_t*>(buf.data);
        for (int32_t i = 0; i < n; ++i) {
            if (p[i] == playerId) { seated = true; break; }
        }
    }
    if (buf.data != nullptr && g_api_->galaxy_free != nullptr) {
        g_api_->galaxy_free(const_cast<uint8_t*>(buf.data));
    }
    return seated ? room_id : 0;
}

// ---- 0x1046 改配置 ----
// ★"不改"有两种约定，切勿混用：
//   数值字段 seat_count / play_time_sec：0 = 不改
//   三态字段 allow_chat / allow_spectate：-1 = 不改，0 = 关闭，1 = 开启
//   ⚠️ 客户端必须显式传 -1；proto3 下不传即 0，会被解释为"关闭"。
GalaxyBuffer handle_update_config(const GalaxyRuntimeContext* ctx, int32_t playerId,
                                  const uint8_t* data, int32_t dataLen) noexcept {
    SGS_TRY
    GalaxyBuffer empty{nullptr, 0};
    if (data == nullptr || dataLen <= 0) return empty;
    codec::UpdateRoomConfigReq req;
    if (!codec::decode_update_config_req(data, static_cast<size_t>(dataLen), &req)) {
        return empty;
    }
    (void)ctx;

    codec::UpdateRoomConfigRsp rsp;
    rsp.req_id = req.req_id;

    // 定位房间（★active_room_of：getPlayerRoomId 对已离房玩家仍返回旧房号，
    //   必须复核座位表后才算"在房"，见文件顶部 helper 注释）
    const int32_t room_id = active_room_of(playerId);
    if (room_id == 0) {
        rsp.code = 2006;  // NotInRoom
        rsp.reason = "not in room";
        return encode_room_rsp_to_buffer(rsp);
    }
    auto& tbl = room_table();
    auto it = tbl.find(room_id);
    if (it == tbl.end()) {
        rsp.code = kErrProfileNotFound;
        return encode_room_rsp_to_buffer(rsp);
    }
    RoomCtx* rc = it->second.get();

    // 非房主 → 2007（房主实时解析，避免建房瞬间缓存错误）
    if (resolve_owner(room_id, rc) != playerId) {
        rsp.code = 2007;  // NotOwner
        rsp.reason = "not owner";
        return encode_room_rsp_to_buffer(rsp);
    }
    // 非 PREPARING（对局中）→ 2008
    if (rc->in_game_) {
        rsp.code = 2008;  // NotInPreparePhase
        rsp.reason = "not in preparing";
        return encode_room_rsp_to_buffer(rsp);
    }

    // ★以**房间当前配置**为基线（不是默认值），套用请求中的"要改"项。
    //   若每次都从默认值重建，"先改 play_time_sec 再改 allow_chat"会把
    //   前一次改动冲掉 —— 这是必须避免的。
    GameConfig cfg = rc->cfg_;
    const ModeConfigEntry* mc = find_mode_config(rc->mode_id_);

    int32_t code = 0;
    std::string err;

    if (req.seat_count != 0) {
        // ★seat_count 在普通场是**系统锁定项**（7.2）：房主不可改 → 10001
        code = kErrConfigLocked;
        err = "seat_count is locked";
    } else if (req.play_time_sec != 0) {
        if (mc != nullptr && !mc->editable.play_time_sec) {
            code = kErrConfigLocked;
            err = "play_time_sec is locked";
        } else {
            cfg.play_time_sec = req.play_time_sec;
        }
    }
    if (code == 0 && req.allow_chat >= 0) {
        if (mc != nullptr && !mc->editable.allow_chat) {
            code = kErrConfigLocked;
            err = "allow_chat is locked";
        } else {
            cfg.allow_chat = (req.allow_chat == 1);
        }
    }
    if (code == 0 && req.allow_spectate >= 0) {
        if (mc != nullptr && !mc->editable.allow_spectate) {
            code = kErrConfigLocked;
            err = "allow_spectate is locked";
        } else {
            cfg.allow_spectate = (req.allow_spectate == 1);
        }
    }
    if (code == 0) {
        // 边界校验（越界 → 10002）
        if (!validate_config(rc->mode_id_, cfg, 1, &code, &err)) {
            if (code == 0) code = kErrConfigOutOfRange;
        }
    }

    if (code != 0) {
        rsp.code = code;
        rsp.reason = err;
        log_info("0x1046: rejected (player=%d room=%d code=%d: %s)", playerId,
                 room_id, code, err.c_str());
    } else {
        // 落盘到房间当前配置 + 镜像 metadata，再广播
        rc->cfg_ = cfg;
        write_room_metadata(room_id, rc->mode_id_, rc->cfg_, rc->in_game_);
        push_config_changed(room_id, cfg);
    }
    return encode_room_rsp_to_buffer(rsp);
SGS_CATCH_BUFFER("handle_update_config")
}

// ---------------------------------------------------------------------------
// 0x1048 事件推送（S4a，方案书 7.4）
// ---------------------------------------------------------------------------
// ★推送必须自构完整 wire 帧：broadcastRoom / sendMessage 都**不建帧、不压缩**，
//   只按 playerId 找会话裸写字节（只有 handler **返回值**才由框架自动建帧）。
//   漏建帧 → 客户端长度校验失败直接断连，服务端一行报错都没有。
namespace {

void push_room_event(int32_t roomId, uint32_t evt_code,
                     const std::vector<uint8_t>& payload) {
    if (g_api_ == nullptr || g_api_->broadcastRoom == nullptr) return;
    std::vector<uint8_t> body;
    if (!codec::encode_room_event(roomId, evt_code, payload, &body)) {
        log_error("0x1048: encode event failed (evt=%u)", evt_code);
        return;
    }
    if (body.size() > codec::kMaxEventPayload) {
        log_error("0x1048: event payload %zu > %zu bytes, dropped (evt=%u)",
                  body.size(), codec::kMaxEventPayload, evt_code);
        return;
    }
    std::vector<uint8_t> frame = codec::make_push_frame(kMsgRoomEventPush, body);
    if (frame.empty()) {
        log_error("0x1048: make_push_frame failed");
        return;
    }
    g_api_->broadcastRoom(roomId, frame.data(), static_cast<int32_t>(frame.size()));
}

void push_player_join(int32_t roomId, int32_t playerId, int32_t seat,
                      const std::vector<int32_t>& same_ip_with) {
    codec::SeatBrief sb;
    sb.seat = seat;
    sb.player_id = playerId;
    sb.nickname = nickname_of(playerId);
    sb.is_ai = false;
    codec::PlayerJoinEvt evt;
    evt.seat = sb;
    evt.same_ip_with = same_ip_with;
    std::vector<uint8_t> payload;
    if (!codec::encode_player_join_evt(evt, &payload)) return;
    push_room_event(roomId, codec::kEvtPlayerJoin, payload);
}

void push_player_leave(int32_t roomId, int32_t seat, int32_t playerId) {
    codec::PlayerLeaveEvt evt;
    evt.seat = seat;
    evt.player_id = playerId;
    std::vector<uint8_t> payload;
    if (!codec::encode_player_leave_evt(evt, &payload)) return;
    push_room_event(roomId, codec::kEvtPlayerLeave, payload);
}

void push_player_kicked(int32_t roomId, int32_t seat, int32_t playerId, int32_t reason) {
    codec::PlayerKickedEvt evt;
    evt.seat = seat;
    evt.player_id = playerId;
    evt.reason = reason;
    std::vector<uint8_t> payload;
    if (!codec::encode_player_kicked_evt(evt, &payload)) return;
    push_room_event(roomId, codec::kEvtPlayerKicked, payload);
}

void push_player_ready(int32_t roomId, int32_t seat, bool ready) {
    codec::PlayerReadyEvt evt;
    evt.seat = seat;
    evt.ready = ready;
    std::vector<uint8_t> payload;
    if (!codec::encode_player_ready_evt(evt, &payload)) return;
    push_room_event(roomId, codec::kEvtPlayerReady, payload);
}

void push_owner_changed(int32_t roomId, int32_t seat, int32_t playerId) {
    codec::OwnerChangedEvt evt;
    evt.seat = seat;
    evt.player_id = playerId;
    std::vector<uint8_t> payload;
    if (!codec::encode_owner_changed_evt(evt, &payload)) return;
    push_room_event(roomId, codec::kEvtOwnerChanged, payload);
}

void push_same_ip(int32_t roomId, int32_t seat, const std::vector<int32_t>& with) {
    codec::SameIpMarkEvt evt;
    evt.seat = seat;
    evt.same_ip_with = with;
    std::vector<uint8_t> payload;
    if (!codec::encode_same_ip_evt(evt, &payload)) return;
    push_room_event(roomId, codec::kEvtSameIpMark, payload);
}

void push_config_changed(int32_t roomId, const GameConfig& cfg) {
    codec::ConfigChangedEvt evt;
    evt.cfg = cfg;
    std::vector<uint8_t> payload;
    if (!codec::encode_config_changed_evt(evt, &payload)) return;
    push_room_event(roomId, codec::kEvtConfigChanged, payload);
}

void push_room_dismiss(int32_t roomId, int32_t reason) {
    codec::RoomDismissEvt evt;
    evt.room_id = roomId;
    evt.reason = reason;
    std::vector<uint8_t> payload;
    if (!codec::encode_room_dismiss_evt(evt, &payload)) return;
    push_room_event(roomId, codec::kEvtRoomDismiss, payload);
}

// ===========================================================================
// S4b：开局 / 踢人 / 防占位巡检 / PVE 会话容器
// ===========================================================================
namespace {

// 进程内相对毫秒（单调钟）。
// ★为什么不用 system_clock：deadline 只用于"是否到期"的比较，若用墙上时间，
//   运维改系统时间或NTP校时会让已设的 deadline 突然全部到期/永不到期。
// ★★必须复用 sgs_plugin::now_mono_ms()，禁止自带第二套锚点：
//   两套基准会让 "deadline 与 now" 永远比不出到期（详见 mono_clock.h 说明）。
int64_t now_ms_steady() { return sgs_plugin::now_mono_ms(); }

// 定向给单个玩家推 0x1048 事件帧（自构 wire 帧，同 push_room_event）。
// ★三段式降级的第①段（请离场）与第②段（请房主踢人）都是**点对点**通知，
//   不能广播给全房间。
void push_event_to_player(int32_t playerId, int32_t roomId, uint32_t evt_code,
                          const std::vector<uint8_t>& payload) {
    if (g_api_ == nullptr || g_api_->sendMessage == nullptr) return;
    std::vector<uint8_t> body;
    if (!codec::encode_room_event(roomId, evt_code, payload, &body)) return;
    if (body.size() > codec::kMaxEventPayload) {
        log_error("0x1048(direct): payload %zu > %zu, dropped",
                  body.size(), codec::kMaxEventPayload);
        return;
    }
    std::vector<uint8_t> frame = codec::make_push_frame(kMsgRoomEventPush, body);
    if (frame.empty()) return;
    g_api_->sendMessage(playerId, frame.data(), static_cast<int32_t>(frame.size()));
}

// 定向给单个玩家推 0x104C PVE 事件（PVE 只有 owner 一个真人，故点对点）。
void push_pve_event(int32_t playerId, uint64_t session_id, uint32_t evt_code,
                    const std::vector<uint8_t>& payload) {
    if (g_api_ == nullptr || g_api_->sendMessage == nullptr) return;
    std::vector<uint8_t> body;
    if (!codec::encode_pve_event(session_id, evt_code, payload, &body)) return;
    if (body.size() > codec::kMaxEventPayload) {
        log_error("0x104C: payload %zu > %zu, dropped",
                  body.size(), codec::kMaxEventPayload);
        return;
    }
    std::vector<uint8_t> frame = codec::make_push_frame(kMsgPveEventPush, body);
    if (frame.empty()) return;
    g_api_->sendMessage(playerId, frame.data(), static_cast<int32_t>(frame.size()));
}

void push_anti_squat(int32_t playerId, int32_t roomId, int32_t seat,
                     int64_t targetPlayerId, int32_t stage,
                     bool auto_action = false) {
    codec::AntiSquatEvt evt;
    evt.seat = seat;
    evt.player_id = targetPlayerId;
    evt.stage = stage;
    // ★S-19：field4 auto_action —— stage2 重推 AskLeave 时置 true，
    //   客户端须自动离场/自动踢，不弹确认。
    evt.auto_action = auto_action;
    std::vector<uint8_t> payload;
    if (!codec::encode_anti_squat_evt(evt, &payload)) return;
    push_event_to_player(playerId, roomId,
                         stage == 1 ? codec::kEvtAskLeave : codec::kEvtKickSuggest,
                         payload);
}

// ===========================================================================
// S-14 / D-02：evt=11 房间倒计时条（复用 0x1048 全体广播）
// ===========================================================================
// ★全部为**相对剩余毫秒**，不带绝对时间戳；字段号契约见 room.hpp / sgs_room.proto。
// ★seq 为进程内单调递增序号（room strand 单线程串行，无需原子），供客户端
//   识别帧序、丢弃乱序帧。清条帧同样递增 seq。
uint32_t g_room_timer_seq = 0;

void push_room_timer(int32_t roomId, const char* kind, int32_t seat,
                     int64_t player_id, int32_t remaining_ms, int32_t total_ms,
                     const char* action) {
    codec::RoomTimerEvt evt;
    evt.kind = kind != nullptr ? kind : "";
    evt.seat = seat;
    evt.player_id = player_id;
    evt.remaining_ms = remaining_ms;
    evt.total_ms = total_ms;
    evt.action = action != nullptr ? action : "";
    evt.seq = ++g_room_timer_seq;
    std::vector<uint8_t> payload;
    if (!codec::encode_room_timer_evt(evt, &payload)) return;
    push_room_event(roomId, codec::kEvtRoomTimer, payload);
}

// 节流键统一为 "kind:seat"，与 clear_timer_bars_for_seat() 共用。
std::string timer_key(const char* kind, int32_t seat) {
    return std::string(kind) + ":" + std::to_string(seat);
}

// 节流：仅在 kind/seat 首次出现、remaining_ms/1000 跨 1 秒边界、或条清零
//   （remaining<=0，用桶 -1 表示）时推；避免 200ms ticker 每 tick 重推。
//   ★清零帧也只推一次（正数跨到 -1 那一刻），之后 remaining 恒 0 不再推。
bool timer_should_push(RoomCtx* rc, const std::string& key, int32_t remaining_ms) {
    const int32_t bucket = (remaining_ms <= 0) ? -1 : (remaining_ms / 1000);
    auto it = rc->last_timer_sec_.find(key);
    if (it == rc->last_timer_sec_.end()) {
        rc->last_timer_sec_[key] = bucket;
        return true;
    }
    if (it->second == bucket) return false;
    it->second = bucket;
    return true;
}

// 遍历一类 deadline，按节流推送倒计时条。
//   · remaining<=0（到期、本 tick 巡检将触发 step_degrade）→ action="auto_kick"。
void emit_timer_kind(RoomCtx* rc, int32_t roomId, int64_t now, const char* kind,
                     const std::unordered_map<int, int64_t>& deadlines,
                     int32_t total_ms) {
    for (const auto& kv : deadlines) {
        const int32_t pid = kv.first;
        auto sit = rc->seats_.find(pid);
        const int32_t seat = (sit != rc->seats_.end()) ? sit->second : -1;
        const int64_t rem64 = kv.second - now;
        const int32_t remaining = rem64 > 0 ? static_cast<int32_t>(rem64) : 0;
        if (!timer_should_push(rc, timer_key(kind, seat), remaining)) continue;
        const char* action = (remaining == 0) ? "auto_kick" : "";
        push_room_timer(roomId, kind, seat, pid, remaining, total_ms, action);
    }
}

// 按四个 deadline 计算剩余毫秒并全体广播（S-14 / D-02）：
//   未准备座位 → "unready"；已进入 degrade 的目标 → "grace"；
//   房主未开局 → "owner"；掉线座位 → "offline"。
//   ★在 room_on_tick 的 PREPARING 巡检**之前**调用：此时 deadline 尚未被巡检
//     重设为 now+grace，故"倒计时归零（触发 step_degrade）那一 tick"能读到
//     remaining<=0，从而带上 action="auto_kick" 推送清零帧。
void emit_room_timers(RoomCtx* rc, int32_t roomId, int64_t now) {
    const ModeConfigEntry* mc = find_mode_config(rc->mode_id_);
    const int32_t unready_total = static_cast<int32_t>(
        mc != nullptr ? mc->auto_kick_unready_ms : 120000);
    const int32_t owner_total = static_cast<int32_t>(
        mc != nullptr ? mc->auto_kick_owner_ms : 180000);
    const int32_t offline_total = static_cast<int32_t>(rc->preparing_offline_kick_ms_);
    const int32_t grace_total = static_cast<int32_t>(rc->degrade_grace_ms_);

    // 未准备座位：只推未就绪者。
    std::unordered_map<int, int64_t> unready_active;
    for (const auto& kv : rc->unready_deadline_ms_) {
        if (rc->ready_players_.find(kv.first) == rc->ready_players_.end()) {
            unready_active[kv.first] = kv.second;
        }
    }
    emit_timer_kind(rc, roomId, now, "unready", unready_active, unready_total);
    emit_timer_kind(rc, roomId, now, "grace", rc->degrade_deadline_ms_, grace_total);
    emit_timer_kind(rc, roomId, now, "owner", rc->owner_start_deadline_ms_, owner_total);
    emit_timer_kind(rc, roomId, now, "offline", rc->offline_deadline_ms_, offline_total);
}

// 清条：setReady(true) / PlayerReady(3) / PlayerLeave(2) / RoomDismiss(10)
//   路径推 remaining_ms=0 的同 kind/seat 帧（全体广播，action="" 不触发自动踢），
//   并清除 last_timer_sec_ 中对应键，避免节流状态残留。
void clear_timer_bars_for_seat(RoomCtx* rc, int32_t roomId, int32_t seat,
                               int64_t player_id) {
    static const char* const kKinds[] = {"unready", "grace", "owner", "offline"};
    for (const char* kind : kKinds) {
        rc->last_timer_sec_.erase(timer_key(kind, seat));
        push_room_timer(roomId, kind, seat, player_id, 0, 0, "");
    }
}

// ---- 防占位直出（方案书 7.3.1 第 6/7/10 条；★2026-11-16 用户红线修订）----
//   倒计时归零 → **一步直接移出 + 提示**，不弹对话框、不给目标操作时间。
//   （原三段式 ①AskLeave(auto=false) 弹「请离场」模态 → ②KickSuggest 请房主
//     手动踢 → ③重推 AskLeave(auto=true)，被用户否决："倒计时满后踢出房间，
//     应该直接踢出，然后给个提示就行……直接踢掉处理就行了啊"。客户端
//     S-19 起已内建 auto 行为：AskLeave(auto=true) 自动 leaveRoom() + toast、
//     KickSuggest(auto=true) 房主客户端幂等自动回 0x104E，服务端只须发对事件。）
//   按目标连通性分路（offline_deadline_ms_ = 掉线镜像：offline 信号写、
//   online 信号删，room strand 内可信）：
//     · 在线 → AskLeave(stage=1, auto=true) → 目标客户端自动离房 + toast；
//     · 掉线 → KickSuggest(stage=2, auto=true) → 房主客户端自动代踢 0x104E
//       （掉线者收不到推送；且 kickPlayerFromRoom 在 ticker 里踢不了——它取
//       currentCallerPlayerId() 作踢人者，定时器上下文必非房主 → 静默失败，
//       见 galaxy_service.cpp kickPlayerFromRoom —— 经房主客户端代踢是唯一
//       可靠的服务端移出路径）。房主本人掉线/无房主则退回 AskLeave 直推，
//       真正移出由框架 prepare_timeout（5 分钟）兜底。
//   房间恒保持 PREPARING，不主动 dismissRoom（S-19/D-03 结论保留）：
//   房内还有人则房间存续；最后一人离房由框架 dissolve，离房者由
//   on_player_leave_room 点对点补发 RoomDismiss 知会「房间已解散」。
//   degrade_final_pushed_ 节流：每次入座只推一次；离座/就绪/重连/掉线即复位。
// ★严禁在此（ticker / room strand）内调 kickPlayerFromRoom：该 API 取
//   currentCallerPlayerId() 作踢人者，定时器上下文里它不是房主 → 必返 2007
//   且**静默失败**（只打 WARN，无任何回包）。
void step_degrade(RoomCtx* rc, int32_t playerId, int64_t now) {
    if (rc == nullptr) return;
    (void)now;
    if (rc->degrade_final_pushed_.find(playerId) != rc->degrade_final_pushed_.end()) {
        return;                                   // 已推过直出指令，节流
    }
    auto seat_it = rc->seats_.find(playerId);
    if (seat_it == rc->seats_.end()) return;      // 已离座，无需（也不得）直出
    const int seat = seat_it->second;
    // 在线判定用插件自己的掉线镜像，不直调 isPlayerConnectedInRoom
    //（避免 strand 契约疑义；镜像随 offline/online 信号维护，同 strand 可信）。
    const bool target_offline =
        rc->offline_deadline_ms_.find(playerId) != rc->offline_deadline_ms_.end();
    const int32_t owner = rc->owner_player_id_;
    if (!target_offline) {
        // 在线：AskLeave(auto=true) → 客户端自动 leaveRoom() + toast 提示
        push_anti_squat(playerId, rc->room_id_, seat, playerId, 1,
                        /*auto_action=*/true);
        log_info("degrade room=%d player=%d: ask-leave(auto) pushed (direct kick)",
                 rc->room_id_, playerId);
    } else if (owner > 0 && owner != playerId) {
        // 掉线：请房主客户端自动代踢（auto=true → 幂等回 0x104E，只踢一次；
        // seat 必须是**目标座位**，不是房主座位——M6-8 缺陷教训保留）。
        push_anti_squat(owner, rc->room_id_, seat, playerId, 2,
                        /*auto_action=*/true);
        log_info("degrade room=%d player=%d: kick-suggest(auto) to owner=%d "
                 "(target offline, direct kick)", rc->room_id_, playerId, owner);
    } else {
        // 掉线且无房主可代踢（房主本人掉线/房主缺位）：直推 AskLeave 占位兜底，
        // 真正移出由框架 prepare_timeout 解散（房主不能自踢，框架 2016）。
        push_anti_squat(playerId, rc->room_id_, seat, playerId, 1,
                        /*auto_action=*/true);
        log_info("degrade room=%d player=%d: ask-leave(auto) fallback "
                 "(target offline, no owner to proxy-kick)",
                 rc->room_id_, playerId);
    }
    rc->degrade_final_pushed_.insert(playerId);
    rc->degrade_stage_[playerId] = 3;             // 终态（清理工位仍按 key 清）
    rc->degrade_deadline_ms_.erase(playerId);     // 单步直出，无段间宽限
}

// 房间 ticker 巡检（room strand，200ms）。
// ★首行必须校验载体存活：框架要求 room-bound timer callbacks MUST verify
//   room liveness before running business logic——房间可能在定时器排队期间
//   已被解散，此时 RoomCtx 已随 onRoomDestroyed 释放，再用即 use-after-free。
void room_on_tick(int32_t roomId) {
    auto& tbl = room_table();
    auto it = tbl.find(roomId);
    if (it == tbl.end()) return;                  // ★载体已不存在，直接返回
    RoomCtx* rc = it->second.get();
    const int64_t now = now_ms_steady();

    if (rc->in_game_) {
        // 段②：对局中 tick 驱动。
        // ★准绳是 tick_cb_，不是 session_ —— session 非空不代表对局仍在进行
        //   （释放被延迟），照 session_ 判会让已结束对局继续被驱动。
        if (rc->tick_cb_) rc->tick_cb_(now);
        // ★契约扩项④（2026-11-16）：对局中掉线宽限倒计时。
        //   修复前本分支直接 return，`kind="offline"` 只有 PREPARING 段会推，
        //   于是对局里有人掉线时客户端只看到「离线」标记，看不到「还能重连几秒」
        //   （UI 方案书 6.3.2 / 8.12 要求「重连中 N s」）。
        //   这里把会话侧权威的 flee_deadline_ms 摊平后复用同一个 emit_timer_kind，
        //   kind 不变、节流不变、清零帧语义不变 → 客户端零新口径即可渲染。
        //   对局中的逃跑判定仍由 GameSession 自己的 tick 完成（不借客户端）。
        if (rc->game_session() != nullptr) {
            std::unordered_map<int, int64_t> flee;
            rc->game_session()->fill_flee_deadlines(&flee);
            if (!flee.empty()) {
                emit_timer_kind(rc, roomId, now, "offline", flee,
                                static_cast<int32_t>(rc->game_session()->flee_grace_ms()));
            }
        }
        return;
    }

    // ---- 段①：PREPARING 巡检 ----
    // ★S-14 / D-02：在巡检（会重设 deadline）**之前**广播 evt=11 倒计时条，
    //   这样"倒计时归零触发 step_degrade 那一 tick"仍能读到 remaining<=0，
    //   从而带上 action="auto_kick" 推送清零帧。四个 deadline 各自算剩余毫秒。
    emit_room_timers(rc, roomId, now);

    // a) 不准备超时（防占位）
    const ModeConfigEntry* mc = find_mode_config(rc->mode_id_);
    const int64_t owner_ms   = (mc != nullptr) ? mc->auto_kick_owner_ms   : 180000;

    std::vector<int32_t> snapshot;
    for (const auto& kv : rc->seats_) snapshot.push_back(kv.first);
    for (int32_t pid : snapshot) {
        if (rc->ready_players_.find(pid) != rc->ready_players_.end()) continue;
        auto dit = rc->unready_deadline_ms_.find(pid);
        if (dit == rc->unready_deadline_ms_.end()) continue;   // 未开始计时
        if (now < dit->second) continue;
        step_degrade(rc, pid, now);
        // ★S4b 审查 B1 修复：段间宽限用 degrade_grace_ms_，**不是**触发超时。
        //   修复前这里是 now + auto_kick_unready_ms（120s），于是第②③段之间
        //   也各隔 120s，总时长 360s > 框架 prepare_timeout_minutes=5min，
        //   第③段永远被框架的 dissolve() 抢先，三段式实际退化成两段。
        //   现在 120s → +15s → +15s，2.5 分钟内收敛，框架 5 分钟回归"兜底"定位。
        dit->second = now + rc->degrade_grace_ms_;
    }

    // b) PREPARING 掉线清座
    std::vector<int32_t> off_snap;
    for (const auto& kv : rc->offline_deadline_ms_) off_snap.push_back(kv.first);
    for (int32_t pid : off_snap) {
        auto dit = rc->offline_deadline_ms_.find(pid);
        if (dit == rc->offline_deadline_ms_.end()) continue;
        if (now < dit->second) continue;
        step_degrade(rc, pid, now);
        dit->second = now + rc->degrade_grace_ms_;   // 同上：段间宽限，非触发超时
    }

    // c) 房主不开始：除房主外**全就绪**且持续 auto_kick_owner_sec 未开局
    if (rc->owner_player_id_ > 0 && rc->seats_.size() >= 2) {
        bool others_all_ready = true;
        bool has_other = false;
        for (const auto& kv : rc->seats_) {
            if (kv.first == rc->owner_player_id_) continue;
            has_other = true;
            if (rc->ready_players_.find(kv.first) == rc->ready_players_.end()) {
                others_all_ready = false;
                break;
            }
        }
        if (has_other && others_all_ready) {
            auto dit = rc->owner_start_deadline_ms_.find(rc->owner_player_id_);
            if (dit == rc->owner_start_deadline_ms_.end()) {
                rc->owner_start_deadline_ms_[rc->owner_player_id_] = now + owner_ms;
            } else if (now >= dit->second) {
                // ★房主本人 → 跳过第②段（不能自踢，框架 2016）
                step_degrade(rc, rc->owner_player_id_, now);
                dit->second = now + rc->degrade_grace_ms_;   // 段间宽限，非触发超时
            }
        } else {
            rc->owner_start_deadline_ms_.erase(rc->owner_player_id_);
        }
    }
}

// ---- PVE 会话容器（方案书 7.3.2）----
// 四步收尾（顺序不可颠倒，方案书 7.3.2 第 4 条）：
//   ① set_in_game(false)（幂等兜底）② 推 SessionEnd + Dismiss
//   ③ clear_session()              ④ 销毁容器（pve_table / pve_player_index）
void pve_finish_session(uint64_t session_id, int32_t result) {
    auto& tbl = pve_table();
    auto it = tbl.find(session_id);
    if (it == tbl.end()) return;
    PveSessionCtx* ps = it->second.get();

    ps->set_in_game(false);                                     // ①

    codec::SessionEndEvt se;
    se.session_id = session_id;
    se.result = result;
    std::vector<uint8_t> p1;
    if (codec::encode_session_end_evt(se, &p1)) {
        push_pve_event(ps->owner_player_id_, session_id, codec::kEvtSessionEnd, p1);
    }
    codec::DismissEvtPve dm;
    dm.session_id = session_id;
    std::vector<uint8_t> p2;
    if (codec::encode_pve_dismiss_evt(dm, &p2)) {
        push_pve_event(ps->owner_player_id_, session_id, codec::kEvtDismiss, p2);
    }                                                           // ②

    ps->clear_session();                                        // ③
    pve_player_index().erase(ps->owner_player_id_);
    tbl.erase(it);                                              // ④
    log_info("pve session %llu finished (result=%d) and recycled",
             static_cast<unsigned long long>(session_id), result);
}

// PVE 全局 ticker 巡检（global strand，200ms，驱动全部 PVE 会话）
void pve_on_tick() {
    const int64_t now = now_ms_steady();
    auto& tbl = pve_table();
    // ★S5.2 段②：驱动进行中会话的对局 tick（准绳是 tick_cb_，不是 session_）
    std::vector<uint64_t> due;
    for (const auto& kv : tbl) {
        if (kv.second == nullptr) continue;
        if (kv.second->in_game_ && kv.second->tick_cb_) kv.second->tick_cb_(now);
        // ★S5.2：会话已判定结束（alive()==false）→ 排定 PVE 延迟回收
        //   （PVE 无框架房间，收尾靠 settle_deadline_ms_ 到期后四步统一执行）
        if (kv.second->in_game_ && kv.second->session_ != nullptr &&
            !kv.second->session_->alive() && kv.second->settle_deadline_ms_ == 0) {
            kv.second->settle_deadline_ms_ = now + kv.second->settle_delay_ms_;
        }
        if (kv.second->settle_deadline_ms_ > 0 && now >= kv.second->settle_deadline_ms_) {
            due.push_back(kv.first);
        }
    }
    for (uint64_t sid : due) pve_finish_session(sid, 0);
}

// 创建 PVE 会话（global strand）。成功返回 session_id，失败填 err。
// ★dbg_seed（S5.5）：debug_tools=true 时用于**确定性回放**——同 seed 两次创建的
//   对局必须产生完全相同的 EventPush 序列。此前该字段只打日志、从未生效
//   （种子恒取时钟），导致"确定性回放"这一 M3 验收项根本无法达成。
bool pve_create_session(int32_t ownerId, int32_t seat_count, int32_t play_time_sec,
                        uint64_t dbg_seed, uint64_t* out_session_id, std::string* err,
                        const std::string& dbg_hero = std::string(), int32_t dbg_seat = -1,
                        const std::vector<std::string>& hero_packs = {},
                        const std::vector<std::string>& card_packs = {},
                        const std::vector<std::string>& banned_heroes = {},
                        const std::string& preferred_hero = std::string()) {
    const ModeConfigEntry* mc = find_mode_config("identity_pve");
    if (mc == nullptr) {
        if (err) *err = "pve mode config missing";
        return false;
    }
    auto up = std::make_unique<PveSessionCtx>();
    up->session_id_ = g_pve_next_session_id++;
    up->owner_player_id_ = ownerId;
    up->mode_id_ = "identity_pve";
    up->settle_delay_ms_ = mc->settle_delay_ms;

    // 座位表：seat 0 = 本人（真实玩家），seat 1..N-1 = AI（player_id=0）
    for (int32_t i = 0; i < seat_count; ++i) {
        Seat s;
        s.seat = i;
        if (i == 0) {
            s.player_id = ownerId;
            s.is_ai = false;
            s.nickname = nickname_of(ownerId);
        } else {
            s.player_id = 0;                 // ★AI 虚拟座位固定 0
            s.is_ai = true;
            s.ai_name = ai_name_for_seat(i);
        }
        up->seats_.push_back(s);
    }
    // ★S5.2：真实 GameSession 接管（PVE 无框架房间 → 会话运行于 global strand）
    //   调用顺序同 7.6：set_session → set_in_game(true) → start()
    {
        sgs::GameConfig gc;
        gc.mode_id = up->mode_id_;                 // ★构造期选规则的唯一用途
        gc.seat_count = seat_count;
        gc.starting_hand_count = 4;
        // ★S6（8.8 回合上限）：配置驱动，保证残局僵持时对局必然终止。
        gc.max_rounds = config().room.max_rounds;
        // ★S-16（UI 7.1.2 落地）：用户选的包类 / 禁将 / 点将注入 GameConfig。
        //   · 包类为空 = 客户端未指定 → 用配置系统边界（与 S-12 下发值同源）；
        //   · 禁将与点将由 engine 在候选池生成后统一应用（不改 IModeRules 接口）。
        //   ★越权校验已在 handle_pve_create 完成，这里只负责"生效"。
        gc.hero_packs = hero_packs.empty() ? mc->hero_packs : hero_packs;
        gc.card_packs = card_packs.empty() ? mc->card_packs : card_packs;
        if (gc.hero_packs.empty()) gc.hero_packs = {"standard"};
        if (gc.card_packs.empty()) gc.card_packs = {"standard", "standard_ex"};
        gc.banned_heroes = banned_heroes;
        gc.preferred_hero = preferred_hero;
        // ★P2-1：身份配比改为配置驱动（读 config/sanguosha_rooms.json 的 identity_table）
        fill_identity_table(up->mode_id_, &gc);
        // ★T-1（S5 精审 §13）：dbg_hero/dbg_seat **真正生效**——注入强制选将表。
        //   修复前 0x1050 只 log_info 一行"注释称 S5.2 起生效"，实际到 S5.6 从未落地。
        //   ★注意：形参 dbg_hero 为空时**不得**注入（否则会写入空 hero_id 条目）。
        if (!dbg_hero.empty() && dbg_seat >= 0 && dbg_seat < seat_count) {
            gc.debug_tools = true;
            gc.forced_heroes[dbg_seat] = dbg_hero;
        }
        // ★S5.5：dbg_seed 真正生效（同 seed → 同对局）。非调试时仍用时钟派生。
        const uint64_t seed = (dbg_seed != 0)
            ? dbg_seed
            : (static_cast<uint64_t>(now_ms_steady()) ^ (static_cast<uint64_t>(ownerId) << 32));
        auto gs = create_game_session(SessionKey{SessionKey::kPve,
                                                 static_cast<int64_t>(up->session_id_)},
                                      gc, up->seats_, seed);
        up->set_session(gs);
    }
    up->set_in_game(true);
    // ★start() 必须显式调用（S5.2 首轮本地黑盒发现的实际缺陷）：
    //   上面注释写的顺序是"set_session → set_in_game(true) → start()"，
    //   但代码里漏了最后一步——结果 PVE 会话创建成功、事件与响应都正常，
    //   engine_ 却始终为 nullptr：on_tick 因 `engine_ == nullptr` 立即返回，
    //   选将期永不开始，0x110C HERO_PICK 与后续全部对局事件都不下发，
    //   对局表现为"建了房间但永远不开始"。
    //   ★与房间侧（handle_start_game 内 rc->game_session()->start()）保持一致。
    if (up->session_) {
        up->session_->start();
        if (!up->session_->alive()) {
            log_error("pve session %llu: game session start failed, session inert",
                      static_cast<unsigned long long>(up->session_id_));
        }
    }

    const uint64_t sid = up->session_id_;
    pve_table()[sid] = std::move(up);
    pve_player_index()[ownerId] = sid;

    // 推 SessionStartEvt（座位表含 is_ai / ai_name）
    PveSessionCtx* ps = pve_table()[sid].get();
    codec::SessionStartEvt ss;
    ss.session_id = sid;
    for (const auto& st : ps->seats_) {
        codec::SeatBrief sb;
        sb.seat = st.seat;
        sb.player_id = st.player_id;
        sb.nickname = st.nickname;
        sb.is_ai = st.is_ai;
        sb.ai_name = st.ai_name;
        ss.seats.push_back(sb);
    }
    std::vector<uint8_t> payload;
    if (codec::encode_session_start_evt(ss, &payload)) {
        push_pve_event(ownerId, sid, codec::kEvtSessionStart, payload);
    }
    if (out_session_id) *out_session_id = sid;
    log_info("pve session %llu created (owner=%d, seats=%d, play_time=%d)",
             static_cast<unsigned long long>(sid), ownerId, seat_count, play_time_sec);
    return true;
}

}  // namespace

// ---------------------------------------------------------------------------
// S4b handlers：0x1044 开局 / 0x104E 踢人 / 0x104A 调试终局 /
//               0x1050 创建 PVE / 0x1052 离开 PVE
// ---------------------------------------------------------------------------

// ★这五个 handler 都在 **global strand** 执行：
//   · 房间状态一律经 getRoomMetadata 镜像读取（禁止读 room_table()，7.3 红线）；
//   · PVE 表（pve_table / pve_player_index）本就是 global strand 独占，可直接读写。

// ---- 0x1044 SGSStartGameReq ----
GalaxyBuffer handle_start_game(const GalaxyRuntimeContext* ctx, int32_t playerId,
                               const uint8_t* data, int32_t dataLen) noexcept {
    SGS_TRY
    GalaxyBuffer empty{nullptr, 0};
    codec::StartGameReq req;
    if (data == nullptr || dataLen <= 0) return empty;
    if (!codec::decode_start_game_req(data, static_cast<size_t>(dataLen), &req)) {
        return empty;
    }
    (void)ctx;
    codec::StartGameRsp rsp;
    rsp.req_id = req.req_id;

    // ① PVE 会话中的玩家不能走框架开局（方案书 7.4：0x1044 仅框架房间）
    if (pve_player_index().find(playerId) != pve_player_index().end()) {
        rsp.code = kErrNotAvailable;   // 10022
        rsp.reason = "pve session has no framework room";
        log_info("0x1044: rejected, player %d is in a PVE session", playerId);
        std::vector<uint8_t> bytes;
        if (!codec::encode_start_game_rsp(rsp, &bytes) || bytes.empty()) return empty;
        return make_buffer(bytes.data(), static_cast<int32_t>(bytes.size()));
    }

    // ② 所在房间。★active_room_of：getPlayerRoomId 对已离房玩家仍返回旧房号
    //   （fled 映射陷阱），必须复核座位表；不在房返回 0（SDK 注释有误，见 7.3.2）
    const int32_t room_id = active_room_of(playerId);
    if (room_id == 0) {
        rsp.code = 2006;   // NotInRoom
        rsp.reason = "not in a room";
        std::vector<uint8_t> bytes;
        if (!codec::encode_start_game_rsp(rsp, &bytes) || bytes.empty()) return empty;
        return make_buffer(bytes.data(), static_cast<int32_t>(bytes.size()));
    }

    // ③ ★★终检必须前移到 startGame() **之前**（时序红线，7.3.1 第 4 条）：
    //    SDK startGame() 返回 0 **只代表 global strand 前置校验通过**——框架随后
    //    把状态切换 post 到 room strand 并同步返回 0，真正的切换与
    //    onBeforeGameStart 发生在**之后**。若在 onBeforeGameStart 里返回 false，
    //    **无法把错误码回传给 0x1044 调用方**：房主已收到 code=0，房间却停在
    //    PREPARING，服务端无任何报错——极难排查的静默故障。
    //    故终检（身份表有该人数档）在此完成，失败直接回 10020。
    RoomMetaView mv = read_room_metadata_view(room_id);
    int32_t seat_count = mv.seat_count;
    if (!mv.ok || seat_count <= 0) {
        // 镜像缺失（理论上不该发生：onRoomCreated 已写）→ 取模式默认
        const ModeConfigEntry* mc = find_mode_config(mv.mode_id);
        seat_count = (mc != nullptr) ? mc->seat_default : 5;
    }
    const std::string mode_id = mv.ok && !mv.mode_id.empty() ? mv.mode_id
                                                             : std::string("identity_normal");
    if (!has_identity_table(mode_id, seat_count)) {
        rsp.code = kErrFinalCheck;   // 10020
        rsp.reason = "identity table missing for seat_count=" + std::to_string(seat_count);
        log_warn("0x1044: final check failed (room=%d mode=%s seats=%d)",
                 room_id, mode_id.c_str(), seat_count);
        std::vector<uint8_t> bytes;
        if (!codec::encode_start_game_rsp(rsp, &bytes) || bytes.empty()) return empty;
        return make_buffer(bytes.data(), static_cast<int32_t>(bytes.size()));
    }

    // ④ 调 SDK。框架校验"在房间 + 是房主 + PREPARING + 满员且全员就绪"，
    //    错误码 0 / 2006 NotInRoom / 2007 NotOwner / 2009 GameInProgress /
    //    2015 NotReadyToStart（未满员或未全就绪，二者同码），经本响应透传。
    int32_t code = 2006;
    if (g_api_ != nullptr && g_api_->startGame != nullptr) {
        code = g_api_->startGame(playerId);
    }
    rsp.code = code;
    if (code != 0) {
        rsp.reason = "startGame rejected";
        log_info("0x1044: startGame rejected (player=%d room=%d code=%d)",
                 playerId, room_id, code);
    } else {
        log_info("0x1044: game start accepted (player=%d room=%d)", playerId, room_id);
    }
    std::vector<uint8_t> bytes;
    if (!codec::encode_start_game_rsp(rsp, &bytes) || bytes.empty()) return empty;
    return make_buffer(bytes.data(), static_cast<int32_t>(bytes.size()));
SGS_CATCH_BUFFER("handle_start_game")
}

// ---- 0x104E SGSKickPlayerReq ----
// ★SDK 的 kickPlayerFromRoom 返回 **void**（galaxy_plugin.h:897），拿不到框架
//   错误码，故 2006/2007/2008/2016 必须由插件**按源码判定顺序自行复现**：
//     1 房主本人不在任何房间 → 2006 NotInRoom
//     2 房主不是该房 owner   → 2007 NotOwner
//     3 target == 房主本人   → 2016 CannotKickSelf
//     4 房间非 PREPARING     → 2008 NotInPreparePhase
//     5 目标在房内无座位     → 2006 NotInRoom
//   ⚠️ 2016 先于 2008 判定：对局中踢**自己**返回的是 2016，不是 2008。
GalaxyBuffer handle_kick_player(const GalaxyRuntimeContext* ctx, int32_t playerId,
                                const uint8_t* data, int32_t dataLen) noexcept {
    SGS_TRY
    GalaxyBuffer empty{nullptr, 0};
    codec::KickPlayerReq req;
    if (data == nullptr || dataLen <= 0) return empty;
    if (!codec::decode_kick_player_req(data, static_cast<size_t>(dataLen), &req)) {
        return empty;
    }
    (void)ctx;
    codec::KickPlayerRsp rsp;
    rsp.req_id = req.req_id;
    const int32_t target = static_cast<int32_t>(req.target_player_id);

    auto send_rsp = [&](int32_t code, const char* reason) -> GalaxyBuffer {
        rsp.code = code;
        rsp.reason = reason;
        std::vector<uint8_t> bytes;
        if (!codec::encode_kick_player_rsp(rsp, &bytes) || bytes.empty()) {
            return GalaxyBuffer{nullptr, 0};
        }
        return make_buffer(bytes.data(), static_cast<int32_t>(bytes.size()));
    };

    if (g_api_ == nullptr) return send_rsp(2006, "api unavailable");

    // 1 房主本人不在任何房间（active_room_of 复核座位表，防 fled 映射误判）
    const int32_t room_id = active_room_of(playerId);
    if (room_id == 0) return send_rsp(2006, "you are not in a room");

    // 2 房主不是该房 owner
    int32_t owner = 0;
    if (g_api_->getRoomOwner != nullptr) owner = g_api_->getRoomOwner(room_id);
    if (owner <= 0 || owner != playerId) return send_rsp(2007, "not the room owner");

    // 3 目标 == 房主本人
    if (target == playerId) return send_rsp(2016, "cannot kick yourself");

    // 4 房间非 PREPARING（读 metadata 镜像的 in_game）
    RoomMetaView mv = read_room_metadata_view(room_id);
    if (mv.ok && mv.in_game) return send_rsp(2008, "room is not in PREPARING");

    // 5 目标在房内无座位
    bool in_room = false;
    if (g_api_->getRoomPlayers != nullptr) {
        GalaxyBuffer buf = g_api_->getRoomPlayers(room_id);
        if (buf.data != nullptr && buf.length >= static_cast<int32_t>(sizeof(int32_t))) {
            const int32_t n = buf.length / static_cast<int32_t>(sizeof(int32_t));
            const int32_t* p = reinterpret_cast<const int32_t*>(buf.data);
            for (int32_t i = 0; i < n; ++i) {
                if (p[i] == target) { in_room = true; break; }
            }
        }
        if (buf.data != nullptr && g_api_->galaxy_free != nullptr) {
            g_api_->galaxy_free(const_cast<uint8_t*>(buf.data));
        }
    }
    if (!in_room) return send_rsp(2006, "target is not in this room");

    // 调 SDK（void + 异步执行，内部 post 到 room strand）
    if (g_api_->kickPlayerFromRoom != nullptr) {
        g_api_->kickPlayerFromRoom(room_id, target, req.reason);
    }
    // ★事后复核：kick 返回 void，失败只打 WARN，插件必须自己确认。
    //   handler 不能阻塞等 room strand 执行完（单 worker 下会自锁），
    //   故用一次性定时器在"下一拍"复核：目标仍在房内 → 记 ERROR 并补发
    //   code=10009 给发起者（与 onBeforeGameStart 补发失败通知同一手法）。
    if (g_api_->startTimer != nullptr) {
        uint64_t tid = g_api_->startTimer(-1, 150, 0);
        if (tid != 0) {
            KickRecheckTask t;
            t.room_id = room_id;
            t.target = target;
            t.caller = playerId;
            t.req_id = req.req_id;
            g_kick_recheck[tid] = t;
        }
    }
    log_info("0x104E: kick issued (room=%d owner=%d target=%d)", room_id, playerId, target);
    return send_rsp(0, "");
SGS_CATCH_BUFFER("handle_kick_player")
}

// ---- 0x104A SGSDebugEndGameReq（仅 debug_tools=true 注册）----
GalaxyBuffer handle_debug_end_game(const GalaxyRuntimeContext* ctx, int32_t playerId,
                                   const uint8_t* data, int32_t dataLen) noexcept {
    SGS_TRY
    GalaxyBuffer empty{nullptr, 0};
    codec::DebugEndGameReq req;
    if (data == nullptr || dataLen <= 0) return empty;
    if (!codec::decode_debug_end_game_req(data, static_cast<size_t>(dataLen), &req)) {
        return empty;
    }
    (void)ctx;
    codec::DebugEndGameRsp rsp;
    rsp.req_id = req.req_id;

    // ① PVE 会话：走 7.3.2 第 4 条收尾（S4 占位期没有真实 GameSession，
    //    故不推 0x1106 战报，只写 settle_deadline 由全局 ticker 延迟回收）
    auto pit = pve_player_index().find(playerId);
    if (pit != pve_player_index().end()) {
        auto sit = pve_table().find(pit->second);
        if (sit != pve_table().end()) {
            // ★S4b 审查 B4 修复：方案书 7.3.2 第 4 条的顺序是
            //   ③ set_in_game(false) 立即停 tick 驱动 → ④ 写 settle_deadline。
            //   修复前只写 deadline，in_game_ 一直为 true 直到 settle 到期，
            //   结算窗口内对局标志仍报"进行中"（S5 起 GameSession 会读它）。
            sit->second->set_in_game(false);
            sit->second->settle_deadline_ms_ =
                now_ms_steady() + sit->second->settle_delay_ms_;
            log_info("0x104A: pve session %llu settle scheduled (+%lld ms)",
                     static_cast<unsigned long long>(sit->second->session_id_),
                     static_cast<long long>(sit->second->settle_delay_ms_));
        }
        rsp.code = 0;
        std::vector<uint8_t> bytes;
        if (!codec::encode_debug_end_game_rsp(rsp, &bytes) || bytes.empty()) return empty;
        return make_buffer(bytes.data(), static_cast<int32_t>(bytes.size()));
    }

    // ② 框架房间：调 SDK endGame。
    //    ★与 startGame 同为"异步 + 立即返回"，且**非 PLAYING 时是静默 no-op**
    //      （Room::end_game 返回 false，SDK 层已返回 0，无任何报错）。
    //      故对 PREPARING 房间调用会返回 code=0 而房间毫无变化——
    //      这是框架既定行为，方案书 7.7 明确要求按"静默 no-op"断言。
    const int32_t room_id = active_room_of(playerId);   // 防 fled 映射误判
    if (room_id != 0 && g_api_ != nullptr && g_api_->endGame != nullptr) {
        std::string rd = "{\"forced_result\":" + std::to_string(req.forced_result) + "}";
        g_api_->endGame(room_id,
                        reinterpret_cast<const uint8_t*>(rd.data()),
                        static_cast<int32_t>(rd.size()));
        log_info("0x104A: endGame issued (room=%d by player=%d, forced=%d)",
                 room_id, playerId, req.forced_result);
    }
    rsp.code = 0;
    std::vector<uint8_t> bytes;
    if (!codec::encode_debug_end_game_rsp(rsp, &bytes) || bytes.empty()) return empty;
    return make_buffer(bytes.data(), static_cast<int32_t>(bytes.size()));
SGS_CATCH_BUFFER("handle_debug_end_game")
}

// ---- 0x1050 PveCreateReq ----
GalaxyBuffer handle_pve_create(const GalaxyRuntimeContext* ctx, int32_t playerId,
                               const uint8_t* data, int32_t dataLen) noexcept {
    SGS_TRY
    GalaxyBuffer empty{nullptr, 0};
    codec::PveCreateReq req;
    if (data == nullptr || dataLen <= 0) return empty;
    if (!codec::decode_pve_create_req(data, static_cast<size_t>(dataLen), &req)) {
        return empty;
    }
    (void)ctx;
    codec::PveCreateRsp rsp;
    rsp.req_id = req.req_id;

    auto send_rsp = [&]() -> GalaxyBuffer {
        std::vector<uint8_t> bytes;
        if (!codec::encode_pve_create_rsp(rsp, &bytes) || bytes.empty()) {
            return GalaxyBuffer{nullptr, 0};
        }
        return make_buffer(bytes.data(), static_cast<int32_t>(bytes.size()));
    };

    if (g_api_ == nullptr) { rsp.code = 2006; rsp.reason = "api unavailable"; return send_rsp(); }

    // ① 已在框架房间 → 10022
    //   ★active_room_of（非裸 getPlayerRoomId）：框架 leave_room 后**故意保留**
    //   player_to_room_ 映射（供 can_reconnect_to_room 识别 fled 拒绝重连），
    //   裸查会对已离房玩家返回旧房号 → 误判"已在房间"→ 离房后开 PVE 报
    //   10022"对局中不能开启"（用户实测 bug 根因）。
    const int32_t room_id = active_room_of(playerId);
    if (room_id != 0) {
        rsp.code = kErrNotAvailable;
        rsp.reason = "already in a framework room";
        return send_rsp();
    }
    // ② 已有 PVE 会话 → 10022
    if (pve_player_index().find(playerId) != pve_player_index().end()) {
        rsp.code = kErrNotAvailable;
        rsp.reason = "already in a pve session";
        return send_rsp();
    }

    const ModeConfigEntry* mc = find_mode_config("identity_pve");
    if (mc == nullptr) { rsp.code = kErrFinalCheck; rsp.reason = "pve mode missing"; return send_rsp(); }

    // ③ seat_count 在 [min,max] 且身份表有该档
    //    ★PVE 不经框架 clamp，2/9 直接回 10002——与框架房间"钳制后静默接受"
    //      行为不同，两条路径不要套用同一套断言（方案书 7.3.1 第 1 条）。
    int32_t seat_count = req.seat_count;
    if (seat_count <= 0) seat_count = mc->seat_default;   // 未传取默认
    if (seat_count < mc->seat_min || seat_count > mc->seat_max) {
        rsp.code = kErrConfigOutOfRange;   // 10002
        rsp.reason = "seat_count out of range";
        return send_rsp();
    }
    if (!has_identity_table("identity_pve", seat_count)) {
        rsp.code = kErrFinalCheck;         // 10020
        rsp.reason = "identity table missing for seat_count";
        return send_rsp();
    }
    // play_time_sec 越界（传 0 视为不指定，取默认）
    int32_t play_time = req.play_time_sec;
    if (play_time <= 0) play_time = mc->play_time_default;
    if (play_time < mc->play_time_min || play_time > mc->play_time_max) {
        rsp.code = kErrConfigOutOfRange;
        rsp.reason = "play_time_sec out of range";
        return send_rsp();
    }

    // ④ ★S-16：包类 / 禁将 / 点将校验（系统边界：禁止越权启用未部署的包）
    //   · 包类为空 = 客户端未指定（旧客户端）→ 回落配置系统边界，**不报错**；
    //   · 任何一项不在系统边界内 → 10002，中文原因由客户端按码转述；
    //   · 禁将上限 8 且必须"候选池剩余 ≥ 人数"，否则拒绝创建（不静默裁剪）。
    auto norm_packs = [](const std::vector<std::string>& req_packs,
                         const std::vector<std::string>& allowed,
                         const std::vector<std::string>& fallback,
                         std::vector<std::string>* out) -> std::string {
        const std::vector<std::string>& base = allowed.empty() ? fallback : allowed;
        out->clear();
        if (req_packs.empty()) { *out = base; return std::string(); }
        for (const auto& p : req_packs) {
            if (std::find(base.begin(), base.end(), p) == base.end()) return p;   // 越权包名
            if (std::find(out->begin(), out->end(), p) == out->end()) out->push_back(p);
        }
        if (out->empty()) *out = base;
        return std::string();
    };
    std::vector<std::string> eff_hero_packs, eff_card_packs;
    {
        const std::vector<std::string> fb_hero{"standard"};
        const std::vector<std::string> fb_card{"standard", "standard_ex"};
        const std::string bad_hero = norm_packs(req.hero_packs, mc->hero_packs, fb_hero, &eff_hero_packs);
        if (!bad_hero.empty()) {
            rsp.code = kErrConfigOutOfRange;
            rsp.reason = "hero_pack not deployed: " + bad_hero;
            return send_rsp();
        }
        const std::string bad_card = norm_packs(req.card_packs, mc->card_packs, fb_card, &eff_card_packs);
        if (!bad_card.empty()) {
            rsp.code = kErrConfigOutOfRange;
            rsp.reason = "card_pack not deployed: " + bad_card;
            return send_rsp();
        }
    }
    std::vector<std::string> eff_banned;
    if (req.banned_heroes.size() > 8) {
        rsp.code = kErrConfigOutOfRange;
        rsp.reason = "banned_heroes exceeds 8";
        return send_rsp();
    }
    for (const auto& h : req.banned_heroes) {
        if (h.empty()) continue;
        if (sgs::hero_def(h) == nullptr) {
            rsp.code = kErrConfigOutOfRange;
            rsp.reason = "unknown banned hero: " + h;
            return send_rsp();
        }
        if (std::find(eff_banned.begin(), eff_banned.end(), h) == eff_banned.end())
            eff_banned.push_back(h);
    }
    if (eff_banned.size() > 8) {
        rsp.code = kErrConfigOutOfRange;
        rsp.reason = "banned_heroes exceeds 8";
        return send_rsp();
    }
    // 「候选池剩余 ≥ 人数」——按已加载武将库计（sgs_core 只有一个包，越权包已在上方拒掉）
    const int pool_left = static_cast<int>(sgs::hero_db_size()) - static_cast<int>(eff_banned.size());
    if (pool_left < seat_count) {
        rsp.code = kErrConfigOutOfRange;
        rsp.reason = "banned_heroes leave too few candidates";
        return send_rsp();
    }
    std::string eff_preferred;
    if (!req.preferred_hero.empty()) {
        if (sgs::hero_def(req.preferred_hero) == nullptr) {
            rsp.code = kErrConfigOutOfRange;
            rsp.reason = "unknown preferred hero: " + req.preferred_hero;
            return send_rsp();
        }
        if (std::find(eff_banned.begin(), eff_banned.end(), req.preferred_hero) != eff_banned.end()) {
            rsp.code = kErrConfigOutOfRange;
            rsp.reason = "preferred hero is banned";
            return send_rsp();
        }
        eff_preferred = req.preferred_hero;
    }

    // ⑤ debug 参数注入（仅 debug_tools=true 生效；值非法**不拒绝创建**——
    //    回 3 会造成困惑——而是忽略该字段 + WARN + 用默认参数开局）
    if (config().debug_tools) {
        if (req.dbg_seed != 0) {
            log_info("0x1050: dbg_seed=%lld (S5.5 起真正生效：同 seed 可确定性回放)",
                     static_cast<long long>(req.dbg_seed));
        }
        // ★P-5：判定必须与 :1711 的 `dbg_seat >= 0` 保持一致。
        //   此前写成 `> 0`，座位 0（主公位）传入时条件不成立 → 走 else 分支
        //   打一条"invalid debug params"误导性 WARN，而实际 :1711 是允许座位 0 的。
        //   功能虽仍生效，但日志与真实行为相反，排查时会把人带偏。
        if (!req.dbg_hero.empty() && req.dbg_seat >= 0 &&
            req.dbg_seat < seat_count) {
            log_info("0x1050: dbg_hero='%s' dbg_seat=%d", req.dbg_hero.c_str(), req.dbg_seat);
        } else if (!req.dbg_hero.empty() || req.dbg_seat != 0) {
            log_warn("0x1050: invalid debug params (hero='%s' seat=%d), ignored",
                     req.dbg_hero.c_str(), req.dbg_seat);
        }
    } else if (!req.dbg_hero.empty() || req.dbg_seat != 0 || req.dbg_seed != 0) {
        log_debug("0x1050: debug params ignored (debug_tools=false)");
    }

    // ⑥ 创建会话（1 真人 + N-1 AI）
    std::string err;
    uint64_t sid = 0;
    // ★S5.5：dbg_seed 仅在 debug_tools=true 时透传（③已校验 debug 参数合法性）
    const uint64_t dbg_seed = config().debug_tools ? req.dbg_seed : 0;
    // ★T-1：dbg_hero/dbg_seat 一并透传（此前只透传了 dbg_seed）。
    //   ★必须同样受 debug_tools 门控：调试关闭时传空串/-1，
    //     否则 debug_tools=false 的对局也会被强制选将（越权）。
    const bool dbg_on = config().debug_tools;
    if (!pve_create_session(playerId, seat_count, play_time, dbg_seed, &sid, &err,
                            dbg_on ? req.dbg_hero : std::string(),
                            dbg_on ? req.dbg_seat : -1,
                            eff_hero_packs, eff_card_packs, eff_banned, eff_preferred)) {
        rsp.code = kErrFinalCheck;
        rsp.reason = err;
        return send_rsp();
    }
    rsp.code = 0;
    rsp.session_id = sid;
    // ★S-16：回显**实际生效**值（UI 据此校正本地态，避免"保存了但没生效"的错觉）
    rsp.hero_packs = eff_hero_packs;
    rsp.card_packs = eff_card_packs;
    rsp.banned_heroes = eff_banned;
    rsp.preferred_hero = eff_preferred;
    auto sit = pve_table().find(sid);
    if (sit != pve_table().end()) {
        for (const auto& st : sit->second->seats_) {
            codec::SeatBrief sb;
            sb.seat = st.seat;
            sb.player_id = st.player_id;
            sb.nickname = st.nickname;
            sb.is_ai = st.is_ai;
            sb.ai_name = st.ai_name;
            rsp.seats.push_back(sb);
        }
    }
    return send_rsp();
SGS_CATCH_BUFFER("handle_pve_create")
}

// ---- 0x1052 PveLeaveReq ----
GalaxyBuffer handle_pve_leave(const GalaxyRuntimeContext* ctx, int32_t playerId,
                              const uint8_t* data, int32_t dataLen) noexcept {
    SGS_TRY
    GalaxyBuffer empty{nullptr, 0};
    codec::PveLeaveReq req;
    if (data == nullptr || dataLen <= 0) return empty;
    if (!codec::decode_pve_leave_req(data, static_cast<size_t>(dataLen), &req)) {
        return empty;
    }
    (void)ctx;
    codec::PveLeaveRsp rsp;
    rsp.req_id = req.req_id;

    auto pit = pve_player_index().find(playerId);
    if (pit == pve_player_index().end()) {
        rsp.code = kErrPveNotFound;    // 10023
        rsp.reason = "no pve session";
        std::vector<uint8_t> bytes;
        if (!codec::encode_pve_leave_rsp(rsp, &bytes) || bytes.empty()) return empty;
        return make_buffer(bytes.data(), static_cast<int32_t>(bytes.size()));
    }
    const uint64_t sid = (req.session_id != 0) ? req.session_id : pit->second;
    if (req.session_id != 0 && req.session_id != pit->second) {
        rsp.code = kErrPveNotFound;
        rsp.reason = "session id mismatch";
        std::vector<uint8_t> bytes;
        if (!codec::encode_pve_leave_rsp(rsp, &bytes) || bytes.empty()) return empty;
        return make_buffer(bytes.data(), static_cast<int32_t>(bytes.size()));
    }
    // ★S5.5（8.10 逃跑两路径判定）：不再是 S4 占位期的"一律立即回收"。
    //   PVE 会话的唯一真人是 seat 0，两种路径语义不同：
    //   ① **存活**玩家离开 → 按逃跑处理：置 fled=true / trustee=true，
    //      判该玩家负；S5 阶段直接结束对局（"真人逃跑，剩余 AI 打完"归 S6b）。
    //   ② **阵亡**玩家离开 → 放行：标记 left_after_death=true，
    //      不结束对局（已阵亡者离场不影响剩余 AI 继续打到 GameOver）。
    //   修复前两条路径都走"立即回收容器"，逃跑者既不判负也不留痕，
    //   8.12 第 5 条"逃跑判负结算正确"无法达成。
    auto sit = pve_table().find(sid);
    if (sit != pve_table().end() && sit->second != nullptr &&
        sit->second->in_game_ && sit->second->session_ != nullptr &&
        sit->second->session_->alive()) {
        auto gs = sit->second->session_;
        if (gs->is_player_dead(playerId)) {
            // 阵亡（或不在本会话）→ 放行：标记 left_after_death，对局继续
            gs->mark_left_after_death(playerId);
            {
                log_info("0x1052: player %d left after death (allowed), session %llu continues",
                         playerId, static_cast<unsigned long long>(sid));
                rsp.code = 0;
                std::vector<uint8_t> bytes;
                if (codec::encode_pve_leave_rsp(rsp, &bytes) && !bytes.empty())
                    return make_buffer(bytes.data(), static_cast<int32_t>(bytes.size()));
                return empty;
            }
        } else {
            // 存活 → 逃跑：判负并结束对局
            gs->mark_fled(playerId);
            log_warn("0x1052: player %d fled (leave while alive), session %llu ends",
                     playerId, static_cast<unsigned long long>(sid));
        }
    }
    pve_finish_session(sid, 0);
    rsp.code = 0;
    log_info("0x1052: player %d left pve session %llu", playerId,
             static_cast<unsigned long long>(sid));
    std::vector<uint8_t> bytes;
    if (!codec::encode_pve_leave_rsp(rsp, &bytes) || bytes.empty()) return empty;
    return make_buffer(bytes.data(), static_cast<int32_t>(bytes.size()));
SGS_CATCH_BUFFER("handle_pve_leave")
}

}  // namespace

// ---------------------------------------------------------------------------
// 房间生命周期（S4a，方案书 7.3）
// ---------------------------------------------------------------------------

// ★钳制顺序（源码 RoomEngine::create_room，方案书 7.3.1 第 1 条）：
//   ① metadata>4096→2012  ② label>256→2013  ③ encrypted&&password>32→2014
//   ④ AlreadyInRoom→2005  ⑤ clamp [2,8]  ⑥ onBeforeRoomCreate → 0 则回 3
// 因此钩子拿到的 maxPlayers 是**钳制后**的值：传 9/100 会被钳成 8（合法，建成
// 8 人房，不该拒绝）；传 2/1/0/-1 会被钳成 2，由本钩子按 seat_count.min=3 拒绝。
int32_t on_before_room_create(const GalaxyRuntimeContext* ctx, int32_t creatorId,
                              const char* category, int32_t maxPlayers,
                              int32_t encrypted, const uint8_t* metadata,
                              int32_t metadataLen, const char* label) noexcept {
    SGS_TRY
    (void)ctx;
    (void)encrypted;

    // 暂存创建者与 IP，供紧随其后的 onRoomCreated 使用。
    // ★IP 必须用 getPlayerIp 抓：本钩子虽在 global strand（允许调用），
    //   但其 ctx 由 make_room_context 构造，**clientIp 恒为空串**。
    //   早期实现直接取 ctx->clientIp，于是房主 IP 永远是空 —— 同 IP 标记
    //   要么比不到房主，要么（在旧的错误比对下）把空串当成"相同"误标全体。
    g_pending_creator_id = creatorId;
    g_pending_creator_ip = fetch_player_ip_global(creatorId);
    if (g_pending_creator_ip.empty() && ctx != nullptr &&
        ctx->clientIp != nullptr) {
        g_pending_creator_ip = ctx->clientIp;   // 兜底（正常情况下也为空）
    }

    // ① 分类必须为本玩法分类（竞技场由匹配系统建房，category 恒为 "matchmade"，
    //    不走本路径创建）
    if (category == nullptr || std::string(category) != kCategoryIdentity) {
        log_warn("0-create: reject category=%s (expect %s)",
                 category != nullptr ? category : "(null)", kCategoryIdentity);
        return 0;
    }

    // ② label 必须含 mode=（房间列表只有 label 可见，见 7.2）
    const std::string mode_from_label = parse_mode_from_label(label);
    if (mode_from_label.empty()) {
        log_warn("0-create: reject, label has no mode= (label=%s)",
                 label != nullptr ? label : "(null)");
        return 0;
    }

    // ③ metadata 必须含 mode_id（供插件房间表反查模式）
    const std::string mode_id = parse_mode_id_from_metadata(metadata, metadataLen);
    if (mode_id.empty()) {
        log_warn("0-create: reject, metadata has no mode_id");
        return 0;
    }
    if (mode_id != mode_from_label) {
        log_warn("0-create: reject, mode mismatch (metadata=%s label=%s)",
                 mode_id.c_str(), mode_from_label.c_str());
        return 0;
    }

    // ④ 模式必须已注册，且必须是 use_framework_room=true 的子类
    //    （PVE 不建框架房间，7.3.2）
    const GameMode* mode = ModeRegistry::instance().lookup(mode_id);
    if (mode == nullptr) {
        log_warn("0-create: reject, unknown mode_id=%s", mode_id.c_str());
        return 0;
    }
    const ModeConfigEntry* mc = find_mode_config(mode_id);
    if (mc == nullptr || !mc->use_framework_room) {
        log_warn("0-create: reject, mode %s does not use framework room",
                 mode_id.c_str());
        return 0;
    }

    // ⑤ 人数：钳制后的 maxPlayers 必须落在 [seat_min, seat_max]
    //    传 9/100 → 钳成 8（合法）；传 2/1/0/-1 → 钳成 2 < min 3 → 拒绝
    if (maxPlayers < mc->seat_min || maxPlayers > mc->seat_max) {
        log_warn("0-create: reject, maxPlayers=%d out of [%d,%d] for %s",
                 maxPlayers, mc->seat_min, mc->seat_max, mode_id.c_str());
        return 0;
    }
    if (!has_identity_table(mode_id, maxPlayers)) {
        log_warn("0-create: reject, identity_table missing for %d seats in %s",
                 maxPlayers, mode_id.c_str());
        return 0;
    }

    // ⑥ PVE 附加约束：玩家已在 PVE 会话中时禁止建房（7.3.1 第 12 条）
    if (pve_player_index().find(creatorId) != pve_player_index().end()) {
        log_warn("0-create: reject, player %d is in a PVE session", creatorId);
        return 0;
    }

    return 1;  // 放行
SGS_CATCH_REJECT("on_before_room_create")
}

void on_room_created(const GalaxyRuntimeContext* ctx, int32_t roomId,
                     const char* category, int32_t maxPlayers,
                     const uint8_t* metadata, int32_t metadataLen,
                     const char* label) noexcept {
    SGS_TRY
    (void)ctx;
    (void)category;
    (void)maxPlayers;

    std::string mode_id = parse_mode_id_from_metadata(metadata, metadataLen);
    if (mode_id.empty()) {
        // 兜底：onBeforeRoomCreate 已拒绝过，理论上到不了这里
        mode_id = parse_mode_from_label(label);
    }

    auto& tbl = room_table();
    auto it = tbl.find(roomId);
    if (it == tbl.end()) {
        auto up = std::make_unique<RoomCtx>();
        it = tbl.emplace(roomId, std::move(up)).first;
    }
    RoomCtx* rc = it->second.get();
    rc->room_id_ = roomId;
    rc->mode_id_ = mode_id;

    // ★强制顺序（7.3 线程模型）：① 创建 ticker → ② 登记房间表 → ③ 其余。
    //   S4b：200ms 房间 ticker，驱动防占位 / 房主不开始 / 掉线清座巡检。
    //   ★定时器预算：每房间 1 个（千房 ≈1000 + 全局常数，远低于
    //     server.max_timers=10000）；PVE 共用 1 个全局 ticker。
    //   ★startTimer 返回 0 = 触顶，必须记 ERROR 并置 ticker_degraded_
    //     （S5 的 GameSession::start() 会读它决定降级路径）。
    //   ★房间 ticker 由框架在房间销毁时自动 cancel（cancelRoomTimers），
    //     插件**不需要也不应**在 onRoomDestroyed 里 cancelTimer。
    if (g_api_ != nullptr && g_api_->startTimer != nullptr) {
        rc->room_ticker_id_ = g_api_->startTimer(roomId, kRoomTickMs, 1);
        if (rc->room_ticker_id_ == 0) {
            rc->ticker_degraded_ = true;
            log_error("room %d: room ticker unavailable (timer budget exhausted); "
                      "anti-squat patrol degraded", roomId);
        } else {
            g_room_ticker_index[rc->room_ticker_id_] = roomId;
        }
    } else {
        rc->ticker_degraded_ = true;
    }

    // ★房主必须在此用 getRoomOwner 取真实房主，不能留 0 等"首个进入者补写"。
    //   源码事实：框架**不会**为建房者触发 onPlayerEnterRoom
    //   （room_engine.cpp 只在 join 路径 dispatch），所以"首个进入者"实际是
    //   第一个加入的**其他人** —— 房主会被误记成他，表现为：
    //     · 房主改配置被拒 2007，非房主反而能改
    //     · 0x1042 的 owner_seat 指向错误座位
    //   getRoomOwner 的 strand 是"global or room strand"，此处可用。
    rc->owner_player_id_ = 0;
    {
        int32_t owner = 0;
        if (g_api_ != nullptr && g_api_->getRoomOwner != nullptr) {
            const int32_t o = g_api_->getRoomOwner(roomId);
            if (o > 0) owner = o;   // ★返回 -1 表示查不到，不能当 0 用
        }
        if (owner <= 0) owner = g_pending_creator_id;   // 建房钩子不带 creatorId，用暂存的
        if (owner > 0) {
            rc->owner_player_id_ = owner;
            // 建房者不经过 onPlayerEnterRoom，故此处补登记 seat 0 与 IP，
            // 否则：①第一个加入者会抢占 seat 0；②同 IP 标记永远比不到房主。
            rc->seats_.emplace(owner, 0);
            rc->player_ip_[owner] = g_pending_creator_ip;
            // ★防占位 deadline 同样必须在此补登记：建房者不经 onPlayerEnterRoom
            //   （框架只在 join 路径 dispatch），漏登记则房主进房**无倒计时**，
            //   须"准备再取消"才走 onPlayerReady→取消路径重新计时（用户实测
            //   bug 根因："创建房间后进入没有触发倒计时"）。与 onPlayerEnterRoom
            //   同口径：入座即计时，准备后清除。
            {
                const ModeConfigEntry* mcx = find_mode_config(mode_id);
                const int64_t ms = (mcx != nullptr) ? mcx->auto_kick_unready_ms : 120000;
                rc->unready_deadline_ms_[owner] = now_ms_steady() + ms;
            }
        } else {
            log_warn("room %d: owner unknown at creation", roomId);
        }
    }
    g_pending_creator_id = 0;
    g_pending_creator_ip.clear();

    const ModeConfigEntry* mc = find_mode_config(mode_id);
    if (mc != nullptr) {
        rc->preparing_offline_kick_ms_ = mc->preparing_offline_kick_ms;
        // ★S4b 审查 B1 修复：degrade_grace_ms_ **必须**从配置赋值。
        //   修复前它只有 struct 内的 15000 缺省，全文件无任何赋值点，
        //   于是 config 的 degrade_grace_sec 是个**死配置项**（改它无效）。
        rc->degrade_grace_ms_ = mc->degrade_grace_ms;
    }

    // 房间当前配置 = 两层配置合并（系统层边界 + 用户层默认值）
    if (!build_default_config(mode_id, &rc->cfg_, nullptr)) {
        log_warn("room %d: build_default_config failed for mode=%s", roomId,
                 mode_id.c_str());
    }
    // ★S-13：在 build_default_config() 之后解析建房 metadata 的可改项
    //   （play_time_sec / allow_chat / allow_spectate，客户端 5 键兼容、缺键回落）。
    //   play_time_sec 越界（尤其 [15,90] 之外）由 validate_config 判出后回落默认
    //   并写 err，这里统一 log_warn。seat_count 仍以下方框架钳制后的 maxPlayers
    //   为准，刻意不解析。hero_packs/card_packs 由 build_default_config 带入，
    //   就地修改不冲掉。
    {
        std::string meta_cfg_err;
        parse_room_config_from_metadata(metadata, metadataLen, mode_id,
                                        &rc->cfg_, &meta_cfg_err);
        if (!meta_cfg_err.empty()) {
            log_warn("room %d: metadata config fallback: %s", roomId,
                     meta_cfg_err.c_str());
        }
    }
    // ★人数取**框架钳制后的 maxPlayers** 作为权威值（原来是模式默认值 5）。
    //   钩子拿到的 maxPlayers 已被 clamp 到 [2, 8]（方案书 7.3.1 第 1 条），
    //   它就是房间的真实席位数。若沿用模式默认，会出现"建了 3 人房但配置
    //   里记 5 人"，进而让 0x1044 的终检去查 identity_table[5] ——
    //   人数与身份表不再对应，终检形同虚设。
    if (maxPlayers >= rc->cfg_.seat_min && maxPlayers <= rc->cfg_.seat_max) {
        rc->cfg_.seat_count = maxPlayers;
    } else {
        log_warn("room %d: maxPlayers=%d outside [%d,%d], keep default %d",
                 roomId, maxPlayers, rc->cfg_.seat_min, rc->cfg_.seat_max,
                 rc->cfg_.seat_count);
    }
    rc->cfg_.mode_id = mode_id;
    // ★此处**不写** metadata 镜像（保持现状），但理由必须准确：
    //   ★更正：早期注释写"onRoomCreated 与 setRoomMetadata 同属 room strand，
    //     重入调用有死锁风险"——**该说法与框架源码不符**。核查
    //     RoomEngine::set_room_metadata（room_engine.cpp）：它内部是
    //     `boost::asio::post(room->strand(), ...)`，属**异步非阻塞**；即便调用方
    //     已在 room strand 上，也只是把任务排入同一 strand 队列稍后执行，
    //     不会死锁。错误的理由会误导后人（不敢在任何 room strand 上下文写
    //     metadata，或反过来误以为 post 会阻塞）。
    //
    //   真正不写的理由是**暂无下游依赖、且少一次 room strand 任务**：
    //     · 建房时的 mode_id 由客户端通过 CreateRoomRequest.metadata 传入，
    //       插件已在 onBeforeRoomCreate 校验，框架存的就是这份客户端 metadata，
    //       故 getRoomMetadata(roomId) 本就能取到 mode_id；
    //     · 插件目前**没有**调用 getRoomMetadata / getRoomLabel，
    //       配置镜像只在 0x1046 改配置成功后写入（global strand，安全）。
    //   ⚠️ **S4b 已重新评估并启用**：0x1044 开局与 0x104E 踢人的 handler 在
    //      **global strand** 执行，按 7.3 红线禁止读 room_table()，只能靠
    //      metadata 镜像取 mode_id / seat_count / in_game。故此处补写镜像。
    //      （setRoomMetadata 是 post 到 room strand 的异步调用，同 strand 调用
    //       只是把任务排入队列稍后执行，不会死锁——见 S4a 审查 9.3。）
    //   ★镜像同时被 onBeforePlayerEnterRoom（global）用于反查 mode_id。
    write_room_metadata(roomId, mode_id, rc->cfg_, rc->in_game_);

    // ★强制顺序（7.3 线程模型）：① 创建 ticker → ② 登记房间表 → ③ 其余。
    //   S4b 会在此创建 200ms 房间 ticker；S4a 阶段先留空（防占位巡检属 S4b）。
    log_info("room created: %d (mode=%s, label=%s, owner=%d)", roomId,
             mode_id.c_str(), label != nullptr ? label : "",
             rc->owner_player_id_);
SGS_CATCH_VOID("on_room_created")
}

void on_room_destroyed(const GalaxyRuntimeContext* ctx, int32_t roomId) noexcept {
    SGS_TRY
    (void)ctx;
    auto& tbl = room_table();
    auto it = tbl.find(roomId);
    if (it == tbl.end()) {
        log_debug("room destroyed: %d (not in plugin table)", roomId);
        return;
    }
    // 先广播解散事件，再清理（RoomDismissEvt）
    push_room_dismiss(roomId, 0);
    // ★S-14 / D-02：RoomDismiss(10) 路径清条——对每个在座座位推
    //   remaining_ms=0 的同 kind/seat 帧。与 push_room_dismiss 一样属
    //   框架销毁后的尽力而为广播（onRoomDestroyed 触发时房间已解散）。
    for (const auto& kv : it->second->seats_) {
        clear_timer_bars_for_seat(it->second.get(), roomId, kv.second, kv.first);
    }
    // ★房间 ticker 由框架自动 cancel（cancelRoomTimers），插件只清反查索引，
    //   否则 g_room_ticker_index 会随房间创建/销毁无限增长。
    g_room_ticker_index.erase(it->second->room_ticker_id_);
    it->second->clear_all();
    tbl.erase(it);
    log_info("room destroyed: %d (plugin table cleaned)", roomId);
SGS_CATCH_VOID("on_room_destroyed")
}

// ★该钩子在 **global strand 同步执行**（join_room 内注释明确"must not access
//   room-internal mutable state"），而 RoomCtx 是 room strand 独占。
//   禁止在此读 room_table()[roomId]->in_game_；改用 getRoomMetadata / getRoomLabel
//   （两者返回值都必须由插件 galaxy_free 释放，漏了每次加入泄漏一块）。
int32_t on_before_player_enter_room(const GalaxyRuntimeContext* ctx, int32_t roomId,
                                    int32_t playerId) noexcept {
    SGS_TRY
    (void)ctx;
    // PVE 附加约束：玩家已在 PVE 会话中时禁止加入（7.3.1 第 12 条）
    if (pve_player_index().find(playerId) != pve_player_index().end()) {
        log_warn("0-enter: reject, player %d is in a PVE session", playerId);
        return 0;
    }
    // ★跨 strand 约束（7.3.1 第 12 条）：本钩子在 **global strand 同步执行**，
    //   而 RoomCtx 是 room strand 独占 —— **禁止**读 room_table()[roomId]->in_game_。
    //   改用 getRoomMetadata(roomId) 读镜像（返回值必须 galaxy_free 释放，
    //   本钩子在每次加入时同步执行，属热路径，read_room_metadata_view 已用 RAII
    //   保证成对释放）。
    {
        RoomMetaView mv = read_room_metadata_view(roomId);
        if (mv.ok) {
            // PVE 不建框架房间（7.3.2），若出现即属异常，拒绝加入
            if (mv.mode_id == "identity_pve") {
                log_warn("0-enter: reject, room %d is a pve-mode framework room", roomId);
                return 0;
            }
            // 对局中拒绝：兜住 lockRoom() **异步生效前**的窗口
            //   （框架 lock_room 内部 post 到 room strand 才真正 r->lock()）。
            if (mv.in_game) {
                log_info("0-enter: reject, room %d is in game", roomId);
                return 0;
            }
        }
    }

    // ★本钩子在 **global strand**，是唯一能合法取真实 IP 的时机。
    //   暂存给紧随其后的 onPlayerEnterRoom（room strand，不能调 getPlayerIp）。
    g_pending_enter_ip[playerId] = fetch_player_ip_global(playerId);
    if (g_pending_enter_ip[playerId].empty() && ctx != nullptr &&
        ctx->clientIp != nullptr) {
        g_pending_enter_ip[playerId] = ctx->clientIp;   // 兜底
    }
    (void)roomId;
    return 1;  // 放行
SGS_CATCH_REJECT("on_before_player_enter_room")
}

void on_player_enter_room(const GalaxyRuntimeContext* ctx, int32_t roomId,
                          int32_t playerId) noexcept {
    SGS_TRY
    (void)ctx;
    auto& tbl = room_table();
    auto it = tbl.find(roomId);
    if (it == tbl.end()) {
        // 房间未在插件表中（理论上不该发生）；补登记以免座位丢失
        auto up = std::make_unique<RoomCtx>();
        up->room_id_ = roomId;
        it = tbl.emplace(roomId, std::move(up)).first;
    }
    RoomCtx* rc = it->second.get();

    // ★不要写"首个进入者为房主"：框架不为建房者触发本钩子，
    //   首个进入者其实是第一个加入的**其他人**，会把房主记错
    //   （表现为房主改配置被拒 2007、非房主反而能改）。
    //   房主已在 onRoomCreated 登记；此处仅在异常缺失时告警。
    if (rc->owner_player_id_ == 0) {
        log_warn("room %d: owner still unknown when player %d entered",
                 roomId, playerId);
    }
    // 座位分配：取**最小未占用下标**。
    // ★不能写成 seats_.size() —— 有人离开后再加入会撞号：
    //   A(0) B(1) → A 离开 → seats_={B:1}, size=1 → C 加入得 seat=1，与 B 重复。
    //   方案书 7.3 ④ 要求 seats_[i].seat == i（0..N-1 连续可索引）。
    int seat = 0;
    while (true) {
        bool used = false;
        for (const auto& kv : rc->seats_) {
            if (kv.second == seat) { used = true; break; }
        }
        if (!used) break;
        ++seat;
    }
    rc->seats_[playerId] = seat;

    // 同 IP 标记（7.3.1 第 8 条）：用 hook 上下文自带的 ctx.clientIp，
    // 不在 room strand 调 getPlayerIp（该 API 注释明确 global strand only）。
    // ★空 IP 表示"未知"，**不是"相同"**——必须与已知 IP 区别对待。
    //   若 ctx->clientIp 缺失（钩子上下文未带 / 某些链路下为空），多个玩家的
    //   IP 都会是空串，字符串相等判定成立 → 全体被误标"同 IP"并推送
    //   SameIpMark。同 IP 标记是防作弊语境下的敏感提示，标记错无法撤回，
    //   故未知 IP 一律不参与比对（既不误标他人，也不被他人误标）。
    std::vector<int32_t> same_ip_with;
    // ★IP 优先取 onBeforePlayerEnterRoom 暂存值（真实 IP）；
    //   ctx->clientIp 对房间钩子恒为空串，只能作兜底。
    std::string ip_str;
    auto pit = g_pending_enter_ip.find(playerId);
    if (pit != g_pending_enter_ip.end()) {
        ip_str = pit->second;
        g_pending_enter_ip.erase(pit);     // 一次性消费，避免无限增长
    }
    if (ip_str.empty() && ctx != nullptr && ctx->clientIp != nullptr) {
        ip_str = ctx->clientIp;
    }
    const std::string ip = ip_str;
    rc->player_ip_[playerId] = ip;
    if (!ip.empty()) {
        for (const auto& kv : rc->player_ip_) {
            if (kv.first == playerId) continue;
            if (kv.second.empty()) continue;      // 对方 IP 未知，跳过
            if (kv.second == rc->player_ip_[playerId]) {
                auto sit = rc->seats_.find(kv.first);
                if (sit != rc->seats_.end()) same_ip_with.push_back(sit->second);
            }
        }
    }

    // ★防占位 deadline：入座即开始计时（7.3.1 第 6 条）。
    //   未在此写入则 unready 巡检永远找不到 deadline，防占位形同虚设。
    {
        const ModeConfigEntry* mcx = find_mode_config(rc->mode_id_);
        const int64_t ms = (mcx != nullptr) ? mcx->auto_kick_unready_ms : 120000;
        rc->unready_deadline_ms_[playerId] = now_ms_steady() + ms;
    }

    // 推 0x1048 PlayerJoin（★增量：只带本座位，全量走 0x1042）
    push_player_join(roomId, playerId, seat, same_ip_with);
    if (!same_ip_with.empty()) {
        push_same_ip(roomId, seat, same_ip_with);
    }
    log_info("player enter room: player %d -> room %d (seat=%d, same_ip=%zu)",
             playerId, roomId, seat, same_ip_with.size());
SGS_CATCH_VOID("on_player_enter_room")
}

int32_t on_before_player_leave_room(const GalaxyRuntimeContext* ctx, int32_t roomId,
                                    int32_t playerId, int32_t kickedFlag) noexcept {
    SGS_TRY
    (void)ctx;
    (void)roomId;
    // ★必须区分 kicked：kicked=true 一律放行，不走逃跑语义（7.3.1 第 9 条）
    if (kickedFlag != 0) return 1;
    // ★PLAYING 期间**存活玩家**的离开要拦截（8.10 按"逃跑"处理）；
    //   阵亡玩家放行并标记"已离开"。S4b 无 GameSession、无阵亡概念，
    //   故此处按"在对局中即拦截"实现；阵亡判定与逃跑记账归 S5 / 8.10。
    auto& tbl = room_table();
    auto it = tbl.find(roomId);
    if (it != tbl.end() && it->second != nullptr && it->second->in_game_) {
        // ★S5.2 落地（8.10）：区分阵亡/存活，不再一律拦截。
        //   - 已阵亡 → 放行（框架移除座位）+ 标记 left_after_death；
        //   - 仍存活 → 拦截，并**立即**按逃跑记账（不等 180s 宽限）。
        //     修复前只打一条 log 就 return 0，fled 永远置不上，
        //     于是 8.8 ⑤「全逃跑」判定与 8.10 的逃跑记账都拿不到真值。
        GameSession* gs = it->second->game_session();
        if (gs != nullptr) {
            const bool allow = gs->on_leave_request(playerId);
            if (!allow) {
                log_info("0-leave: player %d blocked (room %d in game, flee semantics)",
                         playerId, roomId);
                return 0;   // 拒绝移除座位
            }
            return 1;
        }
        log_info("0-leave: player %d blocked (room %d in game, flee semantics)",
                 playerId, roomId);
        return 0;   // 拒绝移除座位
    }
    (void)playerId;
    return 1;  // 放行
SGS_CATCH_ALLOW("on_before_player_leave_room")
}

void on_player_leave_room(const GalaxyRuntimeContext* ctx, int32_t roomId,
                          int32_t playerId, int32_t kickedFlag) noexcept {
    SGS_TRY
    (void)ctx;
    auto& tbl = room_table();
    auto it = tbl.find(roomId);
    if (it == tbl.end()) return;
    RoomCtx* rc = it->second.get();

    auto sit = rc->seats_.find(playerId);
    const int seat = (sit != rc->seats_.end()) ? sit->second : -1;
    rc->seats_.erase(playerId);
    rc->player_ip_.erase(playerId);
    rc->ready_players_.erase(playerId);
    rc->unready_deadline_ms_.erase(playerId);
    rc->offline_deadline_ms_.erase(playerId);
    rc->owner_start_deadline_ms_.erase(playerId);
    // ★S4b 审查 B2 修复：降级阶段是**一次性、与本次入座绑定**的状态，
    //   离座必须清除。修复前只清了上面几项，degrade_stage_ 残留，于是：
    //   玩家收到①AskLeave 后主动离场（正是方案书期望的正常路径）→ 稍后
    //   重新加入同一房间 → stage 仍为 1，直接跳过第①段推 KickSuggest；
    //   残留 2 时更严重——刚进来、一次都没被提示过就被第③段解散房间。
    rc->degrade_stage_.erase(playerId);
    rc->degrade_deadline_ms_.erase(playerId);
    rc->degrade_final_pushed_.erase(playerId);   // S-19：离座重置"只重推一次"标志
    // ★S-14 / D-02：PlayerLeave(2) 路径清条（放在分支之前，主动离场与被踢
    //   两条路径都覆盖；被踢者另有点对点 PlayerKickedEvt 通知其自行清 UI）。
    clear_timer_bars_for_seat(rc, roomId, seat, playerId);

    if (kickedFlag != 0) {
        // ★被踢者**收不到**房间广播（S4b 黑盒回归发现的真 bug）：
        //   框架 RoomEngine::kick 的顺序是 remove_player() →
        //   dispatch_on_player_leave(kicked=true) → dispatch_on_player_kicked，
        //   即本钩子触发时目标**已被移出房间**，broadcastRoom 的接收者列表
        //   里不再有他。故必须额外用 sendMessage **点对点**补发一帧，
        //   否则被踢玩家永远不知道自己被踢（表现为"莫名其妙回到大厅"）。
        //   房间内其余玩家仍走广播（需要更新座位 UI）。
        push_player_kicked(roomId, seat, playerId, 0);
        codec::PlayerKickedEvt kevt;
        kevt.seat = seat;
        kevt.player_id = playerId;
        kevt.reason = 0;
        std::vector<uint8_t> kpayload;
        if (codec::encode_player_kicked_evt(kevt, &kpayload)) {
            push_event_to_player(playerId, roomId, codec::kEvtPlayerKicked, kpayload);
        }
    } else {
        push_player_leave(roomId, seat, playerId);
    }

    // ★最后一人离房的解散知会补发（用户实测"有时提示房间解散有时不提示"根因）：
    //   框架 leave/kick 的顺序是 remove_player → dispatch 本钩子 → 房空则
    //   dissolve()（room_engine.cpp leave_room/kick 尾部），此时广播列表里
    //   已无离房者，onRoomDestroyed 的 push_room_dismiss 恒发空——主动离房
    //   （含 AskLeave 自离）把房间走空时离房者永远收不到 RoomDismiss(10)。
    //   故此处点对点补发，让"1 人房离开"稳定得到「房间已解散」提示；
    //   房内还有人时房间存续不补；被踢者（kicked≠0）已有点对点 PlayerKickedEvt
    //   「您已被请离房间」，不补（避免双 toast）。框架解散路径上有人在座时
    //   仍走 onRoomDestroyed 的广播，互不重叠。
    if (rc->seats_.empty() && kickedFlag == 0) {
        codec::RoomDismissEvt devt;
        devt.room_id = roomId;
        devt.reason = 0;
        std::vector<uint8_t> dpayload;
        if (codec::encode_room_dismiss_evt(devt, &dpayload)) {
            push_event_to_player(playerId, roomId, codec::kEvtRoomDismiss, dpayload);
        }
        log_info("room %d emptied by player %d leave: room-dismiss sent direct",
                 roomId, playerId);
    }

    log_info("player leave room: player %d <- room %d (seat=%d, kicked=%d)",
             playerId, roomId, seat, kickedFlag);
SGS_CATCH_VOID("on_player_leave_room")
}

void on_player_kicked(const GalaxyRuntimeContext* ctx, int32_t roomId,
                      int32_t playerId, int32_t kickerId, int32_t reason) noexcept {
    SGS_TRY
    (void)ctx;
    (void)kickerId;
    // 实际清理发生在 onPlayerLeaveRoom（kickedFlag=1）；此处仅记日志，
    // 避免重复推送 PlayerKickedEvt。
    log_info("player kicked: %d from room %d (reason=%d)", playerId, roomId, reason);
SGS_CATCH_VOID("on_player_kicked")
}

void on_room_owner_changed(const GalaxyRuntimeContext* ctx, int32_t roomId,
                           int32_t newOwnerId) noexcept {
    SGS_TRY
    (void)ctx;
    auto& tbl = room_table();
    auto it = tbl.find(roomId);
    if (it == tbl.end()) return;
    RoomCtx* rc = it->second.get();
    rc->owner_player_id_ = newOwnerId;
    // ★S4b 审查 B3 修复：房主换了，旧的"房主不开始"倒计时全部作废。
    //   ★不是"给新房主写入 deadline"——若按转移时刻起算，则转移时其他人
    //     尚未就绪的情况下，等他们就绪时倒计时可能已过期 → 房主刚接手就被
    //     降级，明显不合理。实际起算点仍应是"除房主外全就绪"成立的那一刻
    //     （room_on_tick 的懒初始化：条件成立才起算、条件破坏即 erase）。
    rc->owner_start_deadline_ms_.clear();
    auto sit = rc->seats_.find(newOwnerId);
    const int seat = (sit != rc->seats_.end()) ? sit->second : -1;
    push_owner_changed(roomId, seat, newOwnerId);
    log_info("room owner changed: room %d -> %d (seat=%d)", roomId, newOwnerId, seat);
SGS_CATCH_VOID("on_room_owner_changed")
}

// ③ 就绪态

void on_player_ready_changed(const GalaxyRuntimeContext* ctx, int32_t roomId,
                             int32_t playerId, int32_t isReadyFlag) noexcept {
    SGS_TRY
    (void)ctx;
    auto& tbl = room_table();
    auto it = tbl.find(roomId);
    if (it == tbl.end()) return;
    RoomCtx* rc = it->second.get();

    if (isReadyFlag != 0) {
        rc->ready_players_.insert(playerId);
        rc->unready_deadline_ms_.erase(playerId);   // 准备后清除防占位 deadline
        rc->degrade_stage_.erase(playerId);
        rc->degrade_deadline_ms_.erase(playerId);
        rc->degrade_final_pushed_.erase(playerId);   // S-19：就绪重置"只重推一次"标志
    } else {
        rc->ready_players_.erase(playerId);
        // ★取消准备 → 重新开始计时（7.3.1 第 6 条："入座**或取消准备**后写"）
        const ModeConfigEntry* mcx = find_mode_config(rc->mode_id_);
        const int64_t ms = (mcx != nullptr) ? mcx->auto_kick_unready_ms : 120000;
        rc->unready_deadline_ms_[playerId] = now_ms_steady() + ms;
    }
    auto sit = rc->seats_.find(playerId);
    const int seat = (sit != rc->seats_.end()) ? sit->second : -1;
    push_player_ready(roomId, seat, isReadyFlag != 0);
    // ★S-14 / D-02：setReady(true) / PlayerReady(3) 路径推 remaining_ms=0
    //   清条（ready 变化即清掉该座位旧条，新条由下一 tick emit_room_timers 重建）。
    clear_timer_bars_for_seat(rc, roomId, seat, playerId);
    log_debug("ready changed: player %d in room %d -> %d (seat=%d)", playerId,
              roomId, isReadyFlag, seat);
SGS_CATCH_VOID("on_player_ready_changed")
}

// ④ 对局事件

int32_t on_before_game_start(const GalaxyRuntimeContext* ctx, int32_t roomId,
                             const int32_t* playerIds, int32_t playerCount) noexcept {
    SGS_TRY
    (void)ctx;
    (void)playerIds;
    log_debug("before game start: room %d (%d players)", roomId, playerCount);

    // ★竞态兜底（方案书 7.3.1 第 4 条）：终检已前移到 0x1044 handler，
    //   但 handler 校验与 room strand 真正执行之间可能有玩家取消准备/离场，
    //   故此处保留兜底。
    //   ★它在 room strand 返回 false **只让房间留在 PREPARING、不产生回包**
    //     ——房主已经收到 code=0 了。故插件必须**主动补发**一次带 code=10020
    //     的失败通知给房主，否则就是"房主看到成功、房间却没开"的静默故障。
    auto& tbl = room_table();
    auto it = tbl.find(roomId);
    if (it != tbl.end()) {
        RoomCtx* rc = it->second.get();
        if (!has_identity_table(rc->mode_id_, rc->cfg_.seat_count)) {
            int32_t owner = rc->owner_player_id_;
            if (owner <= 0 && g_api_ != nullptr && g_api_->getRoomOwner != nullptr) {
                owner = g_api_->getRoomOwner(roomId);
            }
            if (owner > 0 && g_api_ != nullptr && g_api_->sendMessage != nullptr) {
                codec::StartGameRsp rsp;
                rsp.req_id = 0;
                rsp.code = kErrFinalCheck;   // 10020
                rsp.reason = "final check failed on game start";
                std::vector<uint8_t> bytes;
                if (codec::encode_start_game_rsp(rsp, &bytes) && !bytes.empty()) {
                    std::vector<uint8_t> frame =
                        codec::make_push_frame(kMsgStartGame, bytes);
                    if (!frame.empty()) {
                        g_api_->sendMessage(owner, frame.data(),
                                            static_cast<int32_t>(frame.size()));
                    }
                }
            }
            log_warn("before game start: room %d rejected by final-check "
                     "(mode=%s seats=%d)", roomId, rc->mode_id_.c_str(),
                     rc->cfg_.seat_count);
            return 0;   // 拒绝：房间留在 PREPARING
        }
    }
    return 1;  // 放行
SGS_CATCH_REJECT("on_before_game_start")
}

void on_game_start(const GalaxyRuntimeContext* ctx, int32_t roomId,
                   const int32_t* playerIds, int32_t playerCount) noexcept {
    SGS_TRY
    (void)ctx;
    (void)playerIds;
    log_info("game start: room %d (%d players)", roomId, playerCount);

    // ★S5.2：真实 GameSession 接管（方案书 7.6 调用顺序）：
    //   set_session(gs) → set_in_game(true) → game_session()->start()
    //   ——顺序不可颠倒：set_session 内部注册 tick_cb_，set_in_game(true) 让
    //     room_on_tick 段②开始驱动；start() 内部进选将期并下发 HERO_PICK。
    auto& tbl = room_table();
    auto it = tbl.find(roomId);
    if (it != tbl.end()) {
        RoomCtx* rc = it->second.get();
        {
            // 构造成员表（按下标排列，★约定 seats_[i].seat == i）
            std::vector<Seat> seats(static_cast<std::size_t>(rc->seats_.size()));
            for (const auto& kv : rc->seats_) {
                const int seat = kv.second;
                if (seat < 0 || seat >= static_cast<int>(seats.size())) continue;
                seats[static_cast<std::size_t>(seat)].seat = seat;
                seats[static_cast<std::size_t>(seat)].player_id = kv.first;
                seats[static_cast<std::size_t>(seat)].is_ai = false;
                seats[static_cast<std::size_t>(seat)].nickname = nickname_of(kv.first);
            }
            sgs::GameConfig gc;
            gc.mode_id = rc->mode_id_;                       // ★构造期选规则的唯一用途
            gc.seat_count = static_cast<int>(seats.size());
            gc.starting_hand_count = 4;
            gc.max_rounds = config().room.max_rounds;   // ★S6 回合上限
            // ★P2-1：身份配比改为配置驱动（读 config/sanguosha_rooms.json 的 identity_table）
            fill_identity_table(rc->mode_id_, &gc);
            // ★T-1（S5 精审 §13）：普通场多座位强制选将（0x120A 在 PREPARING 期累积）
            gc.debug_tools = config().debug_tools;
            for (const auto& kv : rc->pending_debug_heroes_)
                gc.forced_heroes[kv.first] = kv.second;
            rc->pending_debug_heroes_.clear();     // 一次性：开局后即失效
            // ★S5.5：消费 0x120C 设定的待用种子（同 seed → 同对局，可确定性回放）
            const uint64_t seed = (rc->pending_debug_seed_ != 0)
                ? rc->pending_debug_seed_
                : (static_cast<uint64_t>(now_ms_steady()) ^ (static_cast<uint64_t>(roomId) << 32));
            rc->pending_debug_seed_ = 0;                 // 一次性：开局后即失效
            auto gs = create_game_session(SessionKey{SessionKey::kRoom, roomId},
                                          gc, seats, seed);
            rc->set_session(gs);
        }
        rc->set_in_game(true);
        // 停止防占位巡检：进入对局后不再是"等待"语义
        rc->unready_deadline_ms_.clear();
        rc->offline_deadline_ms_.clear();
        rc->owner_start_deadline_ms_.clear();
        rc->degrade_stage_.clear();
        rc->degrade_deadline_ms_.clear();
        rc->degrade_final_pushed_.clear();   // S-19
        rc->last_timer_sec_.clear();         // S-14：进入对局，倒计时条节流状态作废
        // 镜像 in_game=true（供 global strand 的 0x1044/0x104E 读取）
        write_room_metadata(roomId, rc->mode_id_, rc->cfg_, true);
        // ★顺序第三步：启动会话（进选将期 → 下发 HERO_PICK）
        if (rc->game_session() != nullptr) rc->game_session()->start();
    }
SGS_CATCH_VOID("on_game_start")
}

void on_game_end(const GalaxyRuntimeContext* ctx, int32_t roomId,
                 const uint8_t* resultData, int32_t resultDataLen) noexcept {
    SGS_TRY
    (void)ctx;
    (void)resultData;
    (void)resultDataLen;
    log_info("game end: room %d", roomId);

    // ★只停 tick 驱动 + in_game=false，**不立即释放 session**（S5 起：
    //   结算/积分/录像收尾可能仍通过 weak_ptr 引用）。
    auto& tbl = room_table();
    auto it = tbl.find(roomId);
    if (it != tbl.end()) {
        RoomCtx* rc = it->second.get();
        rc->set_in_game(false);
        // ★★★必须同步清空插件的 ready 镜像（S4b 黑盒回归发现的真 bug）：
        //   框架 Room::end_game 直接把 players_ 的 is_ready 全置 false
        //   （room.cpp），但**不会** dispatch onPlayerReadyChanged —— 插件
        //   没有任何钩子能感知这次重置。若不同步镜像，会产生三个后果：
        //     ① 0x1042 查询返回 ready=1（客户端显示"全员仍就绪"，与事实相反）；
        //     ② 下面这段"重新起算防占位 deadline"的循环被 continue 全部跳过
        //        （镜像里人人 ready），回 PREPARING 后**无人会被巡检**；
        //     ③ 更严重：ticker 的"房主不开始"判定也读本镜像，会被误判成
        //        "其他人都就绪了"，从而给房主起算 auto_kick_owner 倒计时 ——
        //        刚打完一局、其他人还没来得及重新准备，房主就被降级。
        rc->ready_players_.clear();
        // 重启段①巡检：框架已把 ready 重置（镜像已同步），给所有在座玩家
        // 重新起算防占位 deadline（否则回 PREPARING 后没人会被巡检）。
        const ModeConfigEntry* mc = find_mode_config(rc->mode_id_);
        const int64_t unready_ms = (mc != nullptr) ? mc->auto_kick_unready_ms : 120000;
        const int64_t now = now_ms_steady();
        for (const auto& kv : rc->seats_) {
            if (rc->ready_players_.find(kv.first) != rc->ready_players_.end()) continue;
            rc->unready_deadline_ms_[kv.first] = now + unready_ms;
        }
        write_room_metadata(roomId, rc->mode_id_, rc->cfg_, false);
    }
SGS_CATCH_VOID("on_game_end")
}

// ⑤ 连接事件

void on_player_disconnected(const GalaxyRuntimeContext* ctx, int32_t playerId,
                            int32_t roomId, int32_t intentionalFlag) noexcept {
    SGS_TRY
    (void)ctx;
    log_info("player disconnected: %d (room=%d, intentional=%d)", playerId, roomId,
             intentionalFlag);

    // ① PVE：容器在插件侧，本钩子 global strand 可直接处理。
    //    ctx.roomId 对 PVE 为 0（无框架房间），按 pve_player_index() 反查。
    //    S4 占位期：保持会话不销毁（对局继续，AI 打完；逃跑语义归 8.10 / S5）。
    if (pve_player_index().find(playerId) != pve_player_index().end()) {
        // ★S5.5 P0-2：修复前这里**只打一行日志**就 return —— 不置托管、不起算
        //   逃跑宽限、不加速已挂 Ask。后果是 PVE 唯一真人掉线后，他身上每个 Ask
        //   都要等满 15~30s 走 timeout_default（默认=不出牌），且**永不判逃跑**；
        //   方案书 8.12 第 5 条要求"四状态流转普通场与 PVE 分别验证"，PVE 侧未达成。
        //   PVE 会话容器在插件侧、运行于 **global strand**（无框架房间），
        //   因此**可直接调用**，不需发信号（与 0x1204 在 PVE 直接调 set_trustee 一致）。
        //   重连侧 0x1206 早已调 on_reconnect，此处补齐断线侧即可闭合四状态。
        auto pit = pve_player_index().find(playerId);
        auto sit = pve_table().find(pit->second);
        if (sit != pve_table().end() && sit->second != nullptr &&
            sit->second->session_ != nullptr) {
            sit->second->session_->on_disconnect(playerId);
            log_info("player %d disconnected in PVE session -> trustee + flee grace armed",
                     playerId);
        } else {
            log_info("player %d disconnected while in a PVE session (kept)", playerId);
        }
        return;
    }

    // ② 框架房间：PREPARING 掉线清座（方案书 7.3.1 第 10 条）。
    //    本钩子在 **global strand**，而 RoomCtx 是 room strand 独占 ——
    //    禁止直接读写 room_table()，经 sendRoomSignal 投递到 room strand。
    if (roomId != 0 && g_api_ != nullptr && g_api_->sendRoomSignal != nullptr) {
        std::string sig = "offline:" + std::to_string(playerId);
        if (g_api_->sendRoomSignal(roomId, sig.c_str()) == 0) {
            log_warn("sendRoomSignal failed (room=%d player=%d)", roomId, playerId);
        }
    }
SGS_CATCH_VOID("on_player_disconnected")
}

void on_player_reconnected(const GalaxyRuntimeContext* ctx, int32_t playerId,
                           int32_t roomId) noexcept {
    SGS_TRY
    (void)ctx;
    log_info("player reconnected: %d (room=%d)", playerId, roomId);
    // 重连 → 清除掉线清座 deadline（投递到 room strand）
    if (roomId != 0 && g_api_ != nullptr && g_api_->sendRoomSignal != nullptr) {
        std::string sig = "online:" + std::to_string(playerId);
        g_api_->sendRoomSignal(roomId, sig.c_str());
    }
SGS_CATCH_VOID("on_player_reconnected")
}

// ⑥ 定时器

void on_timer(const GalaxyRuntimeContext* ctx, uint64_t timerId) noexcept {
    SGS_TRY
    (void)ctx;
    // S2：敏感词表热加载（方案书 5.3「修改文件后 60s 内生效」）。
    // 以 mtime 变化为触发条件——文件未改动时不重新解析，避免每 60s 一次
    // 无谓的文件 I/O（本回调在 global strand，禁止阻塞性重活）。
    // S4b：PVE 全局 ticker（驱动全部 PVE 会话的延迟回收）
    if (g_pve_ticker != 0 && timerId == g_pve_ticker) {
        pve_on_tick();
        return;
    }
    // S4b：踢人事后复核（一次性定时器）。
    //   kickPlayerFromRoom 返回 void 且异步执行，失败只打 WARN；
    //   这里在"下一拍"确认目标是否真被移除，仍在内则补发 code=10009。
    auto kit = g_kick_recheck.find(timerId);
    if (kit != g_kick_recheck.end()) {
        const KickRecheckTask t = kit->second;
        g_kick_recheck.erase(kit);
        bool still_in = false;
        if (g_api_ != nullptr && g_api_->getRoomPlayers != nullptr) {
            GalaxyBuffer buf = g_api_->getRoomPlayers(t.room_id);
            if (buf.data != nullptr && buf.length >= static_cast<int32_t>(sizeof(int32_t))) {
                const int32_t n = buf.length / static_cast<int32_t>(sizeof(int32_t));
                const int32_t* pp = reinterpret_cast<const int32_t*>(buf.data);
                for (int32_t i = 0; i < n; ++i) {
                    if (pp[i] == t.target) { still_in = true; break; }
                }
            }
            if (buf.data != nullptr && g_api_->galaxy_free != nullptr) {
                g_api_->galaxy_free(const_cast<uint8_t*>(buf.data));
            }
        }
        if (still_in && g_api_ != nullptr && g_api_->sendMessage != nullptr) {
            log_error("0x104E recheck: target %d still in room %d -> kick failed",
                      t.target, t.room_id);
            codec::KickPlayerRsp rsp;
            rsp.req_id = t.req_id;
            rsp.code = kErrProfileNotFound;   // 10009
            rsp.reason = "kick failed (post-check)";
            std::vector<uint8_t> bytes;
            if (codec::encode_kick_player_rsp(rsp, &bytes) && !bytes.empty()) {
                std::vector<uint8_t> frame =
                    codec::make_push_frame(kMsgKickPlayer, bytes);
                if (!frame.empty()) {
                    g_api_->sendMessage(t.caller, frame.data(),
                                        static_cast<int32_t>(frame.size()));
                }
            }
        }
        return;
    }
    // S4b：房间 ticker（防占位 / 房主不开始 / 掉线清座巡检）
    auto rit = g_room_ticker_index.find(timerId);
    if (rit != g_room_ticker_index.end()) {
        room_on_tick(rit->second);
        return;
    }

    if (timerId == g_hot_reload_timer) {
        const std::string& path = config().nickname.filter_words_file;
        std::error_code ec;
        const auto t = std::filesystem::last_write_time(path, ec);
        if (ec) {
            // 文件被删：清空词表（不再是"命中"状态），保持可观测
            if (!g_filter.empty()) {
                log_warn("filter words file removed (%s); filter cleared", path.c_str());
                std::string e;
                g_filter.load(path, &e);
            }
            return;
        }
        const int64_t ms = static_cast<int64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                t.time_since_epoch()).count());
        if (ms != g_filter.mtime_ms()) {
            std::string err;
            if (g_filter.load(path, &err)) {
                log_info("filter words reloaded: %u rules from %s",
                         static_cast<unsigned>(g_filter.rule_count()), path.c_str());
            } else {
                log_error("filter words reload failed: %s", err.c_str());
            }
        }

        // S3：公告表热加载（与敏感词共用 60s 定时器，同处 global strand，
        // 无竞态；内容变化则自构帧推送 0x1022）。
        reload_announcements_if_changed();
        return;
    }
    // S7：global 延迟队列 ticker → 消费（room strand 投递的榜单写入在此执行）。
    if (global_task_ticker_id() != 0 && timerId == global_task_ticker_id()) {
        global_task_queue().drain();
        return;
    }
    // S7：分片对账续跑定时器（global 定时器，片间隔让出 strand）。
    if (lb::recon_timer_id() != 0 && timerId == lb::recon_timer_id()) {
        lb::on_recon_timer();
        return;
    }
    log_debug("timer fired: %llu", static_cast<unsigned long long>(timerId));
SGS_CATCH_VOID("on_timer")
}

void on_cron_job(const GalaxyRuntimeContext* ctx, uint64_t jobId) noexcept {
    SGS_TRY
    (void)ctx;
    // S2 补漏：昵称注册表每日兜底 fsync（方案书 5.2 落盘时机②）。
    //
    // ★为什么需要这条：①"修改成功后立即重写"只在有改名时触发；③"shutdown
    //   flush"只在优雅关停时执行。若服务器连续运行数月无人改名，或中途
    //   **异常崩溃**（不走 shutdown），内存表与 tsv 就会产生差异。
    //   每日 04:00 的 cron 兜底正是防这个。
    // ★cron 表达式按**本地时间**解释（方案书 2.5 第 6 条"对外本地"口径，
    //   框架 cron_parser 已于 S2 时区修复中改为本地时间）。
    if (g_registry_cron_job != 0 && jobId == g_registry_cron_job) {
        std::string e;
        if (!g_registry.flush(&e)) {
            log_error("cron: nickname registry scheduled flush failed: %s", e.c_str());
        } else {
            log_info("cron: nickname registry flushed (%u entries)",
                     static_cast<unsigned>(g_registry.size()));
        }
        return;
    }
    // S7：每日排行榜快照（+ 可选分片对账）。
    //   ★cron 按**本地时间**解释（方案书 2.5 第 6 条），"0 4 * * *" = 每日 04:00。
    if (g_snapshot_cron_job != 0 && jobId == g_snapshot_cron_job) {
        lb::on_snapshot_cron();
        return;
    }
    // ★0x1023：定时横幅（按本地时间 cron；命中即全局广播一次）。
    if (g_banner_cron_job != 0 && jobId == g_banner_cron_job) {
        push_banner();
        return;
    }
    log_debug("cron job fired: %llu", static_cast<unsigned long long>(jobId));
SGS_CATCH_VOID("on_cron_job")
}

// ⑦ 匹配事件

void on_match_enqueued(const GalaxyRuntimeContext* ctx, int32_t playerId,
                       int32_t requiredPlayers, const uint8_t* userMatchData,
                       int32_t userMatchDataLen, const char* matchCriteria) noexcept {
    SGS_TRY
    (void)ctx;
    (void)userMatchData;
    (void)userMatchDataLen;
    (void)matchCriteria;
    log_debug("match enqueued: player %d (need %d)", playerId, requiredPlayers);
SGS_CATCH_VOID("on_match_enqueued")
}

GalaxyBuffer on_match_request(const GalaxyRuntimeContext* ctx,
                              const GalaxyMatchEntry* entries, int32_t entryCount,
                              int32_t requiredPlayers) noexcept {
    SGS_TRY
    (void)ctx;
    (void)entries;
    (void)entryCount;
    (void)requiredPlayers;
    // S0：本轮不成局（空 buffer）。S8 实现 Widening Window 撮合。
    return make_empty_buffer();
SGS_CATCH_BUFFER("on_match_request")
}

char* on_match_criteria_expand(const GalaxyRuntimeContext* ctx,
                               const char* currentCriteria, int32_t round) noexcept {
    SGS_TRY
    (void)ctx;
    (void)currentCriteria;
    (void)round;
    // 返回 nullptr = 空串 = "match all"（方案书 11.1：窗口逻辑全在 onMatchRequest 内做）。
    return nullptr;
SGS_CATCH_CSTR("on_match_criteria_expand")
}

void on_match_canceled(const GalaxyRuntimeContext* ctx, int32_t playerId,
                       int32_t reason) noexcept {
    SGS_TRY
    (void)ctx;
    log_debug("match canceled: player %d (reason=%d)", playerId, reason);
SGS_CATCH_VOID("on_match_canceled")
}

void on_match_success(const GalaxyRuntimeContext* ctx, const int32_t* playerIds,
                      int32_t playerCount) noexcept {
    SGS_TRY
    (void)ctx;
    (void)playerIds;
    log_debug("match success: %d players", playerCount);
SGS_CATCH_VOID("on_match_success")
}

// ⑧ 服务器关闭

void on_server_shutdown(const GalaxyRuntimeContext* ctx) noexcept {
    SGS_TRY
    (void)ctx;
    log_info("server shutting down");
SGS_CATCH_VOID("on_server_shutdown")
}

// ⑨ 锦标赛 / 排行榜 / 购买 / 信号 / RPC

void on_tournament_ended(const GalaxyRuntimeContext* ctx, const char* tournamentId) noexcept {
    SGS_TRY
    (void)ctx;
    log_debug("tournament ended: %s", tournamentId != nullptr ? tournamentId : "");
SGS_CATCH_VOID("on_tournament_ended")
}

void on_leaderboard_reset(const GalaxyRuntimeContext* ctx, const char* name) noexcept {
    SGS_TRY
    (void)ctx;
    log_debug("leaderboard reset: %s", name != nullptr ? name : "");
SGS_CATCH_VOID("on_leaderboard_reset")
}

int32_t on_purchase_item(const GalaxyRuntimeContext* ctx, int32_t playerId,
                         const char* itemId, int64_t price, const char* currency) noexcept {
    SGS_TRY
    (void)ctx;
    (void)playerId;
    (void)itemId;
    (void)price;
    (void)currency;
    return 1;  // S0：放行（本项目不使用内购）
SGS_CATCH_ALLOW("on_purchase_item")
}

namespace {
// ★跨 strand 投递辅助（供 on_room_signal 与 S5.2 handlers 共用）
std::string hex_encode(const uint8_t* d, size_t n) {
    static const char* kHex = "0123456789abcdef";
    std::string out;
    out.reserve(n * 2);
    for (size_t i = 0; i < n; ++i) {
        out.push_back(kHex[(d[i] >> 4) & 0xF]);
        out.push_back(kHex[d[i] & 0xF]);
    }
    return out;
}
std::vector<uint8_t> hex_decode(const std::string& h) {
    std::vector<uint8_t> out;
    if (h.size() % 2 != 0) return out;
    out.reserve(h.size() / 2);
    auto v = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i + 1 < h.size(); i += 2) {
        const int hi = v(h[i]);
        const int lo = v(h[i + 1]);
        if (hi < 0 || lo < 0) return std::vector<uint8_t>();
        out.push_back(static_cast<uint8_t>((hi << 4) | lo));
    }
    return out;
}

// 发送 AnswerRsp（0x1200 与 Req 同一 msgId，两种 payload）
void send_answer_rsp(int32_t playerId, int32_t code, uint64_t ask_seq,
                     const std::string& reason) {
    codec::AnswerRsp rsp;
    rsp.code = code;
    rsp.ask_seq = ask_seq;
    rsp.reason = reason;
    std::vector<uint8_t> body;
    if (!codec::encode_answer_rsp(rsp, &body) || body.empty()) return;
    if (g_api_ == nullptr || g_api_->sendMessage == nullptr) return;
    const std::vector<uint8_t> frame = codec::make_push_frame(kMsgAnswer, body);
    g_api_->sendMessage(playerId, frame.data(), static_cast<int32_t>(frame.size()));
}

}  // namespace

void on_room_signal(const GalaxyRuntimeContext* ctx, int32_t roomId,
                    const char* signalData) noexcept {
    SGS_TRY
    (void)ctx;
    if (signalData == nullptr) return;
    // 格式："offline:<playerId>" / "online:<playerId>"
    //   ★这是 global strand 向 room strand 投递房间状态变更的**唯一通道**
    //     （7.3 红线：禁止 global strand 直接读写 room_table()）。
    const std::string sig(signalData);
    auto& tbl = room_table();
    auto it = tbl.find(roomId);
    if (it == tbl.end()) return;
    RoomCtx* rc = it->second.get();

    if (sig.compare(0, 8, "offline:") == 0) {
        int32_t pid = 0;
        try { pid = std::stoi(sig.substr(8)); } catch (...) { return; }
        // ★已离座者忽略：leave 后再掉线的信号若仍写 deadline，会把
        //   degrade_final_pushed_ 重新置位到一个不在座的人身上，污染其
        //   下次入座的防占位（复位与置位必须都以"仍在座"为前提）。
        if (rc->seats_.find(pid) == rc->seats_.end()) return;
        rc->offline_deadline_ms_[pid] =
            now_ms_steady() + rc->preparing_offline_kick_ms_;
        // ★掉线复位直出标志：若此前在在线路径已推过 AskLeave(auto) 而客户端
        //   未离房就掉线，不复位则掉线路径被节流挡死、永不走房主代踢。
        rc->degrade_stage_.erase(pid);
        rc->degrade_final_pushed_.erase(pid);
        log_info("room %d: player %d offline, seat-clear deadline set (+%lld ms)",
                 roomId, pid, static_cast<long long>(rc->preparing_offline_kick_ms_));
        // ★S5.2：对局中掉线 → 会话置托管 + 起算逃跑宽限（8.10 B11）
        if (rc->in_game_ && rc->game_session() != nullptr)
            rc->game_session()->on_disconnect(pid);
    } else if (sig.compare(0, 7, "online:") == 0) {
        int32_t pid = 0;
        try { pid = std::stoi(sig.substr(7)); } catch (...) { return; }
        rc->offline_deadline_ms_.erase(pid);
        rc->degrade_stage_.erase(pid);
        rc->degrade_deadline_ms_.erase(pid);
        rc->degrade_final_pushed_.erase(pid);   // S-19：重连重置"只重推一次"标志
        log_info("room %d: player %d reconnected, offline deadline cleared",
                 roomId, pid);
        // ★S5.2：对局中重连 → 发全量快照 SnapshotPush（8.9.1 / 8.12）
        if (rc->in_game_ && rc->game_session() != nullptr) {
            rc->game_session()->on_reconnect(pid);
            // ★契约扩项④（2026-11-16）：重连成功必须把客户端那条「重连中 N s」清零。
            //   on_reconnect 会清掉会话侧的 flee_deadline_ms，之后 room_on_tick 再也
            //   不会为这个座位推倒计时帧 → 不清零的话客户端上会永久停在一个旧秒数。
            auto sit = rc->seats_.find(pid);
            if (sit != rc->seats_.end()) {
                rc->last_timer_sec_.erase(timer_key("offline", sit->second));
                push_room_timer(roomId, "offline", sit->second, pid, 0, 0, "");
            }
        }
    } else if (sig.compare(0, 7, "answer:") == 0) {
        // ★S5.2：0x1200 AnswerReq 由 global strand 转发到 room strand 执行
        //   （GameSession 运行于 room strand，禁止跨 strand 直接调用）。
        //   格式："answer:<playerId>:<hex>"
        const size_t sep = sig.find(':', 7);
        if (sep == std::string::npos) return;
        int32_t pid = 0;
        try { pid = std::stoi(sig.substr(7, sep - 7)); } catch (...) { return; }
        const std::vector<uint8_t> bytes = hex_decode(sig.substr(sep + 1));
        codec::AnswerReq req;
        if (bytes.empty() ||
            !codec::decode_answer_req(bytes.data(), bytes.size(), &req)) {
            send_answer_rsp(pid, 10021, 0, "malformed request");
            return;
        }
        GameSession* gs = rc->game_session();
        if (gs == nullptr) { send_answer_rsp(pid, 10023, req.ask_seq, "not in game"); return; }
        const int32_t code = gs->on_answer(pid, req);
        send_answer_rsp(pid, code, req.ask_seq, code == 0 ? "" : "answer rejected");
    } else if (sig.compare(0, 8, "trustee:") == 0) {
        // 格式："trustee:<playerId>:<0|1>:<req_id>"
        const size_t s1 = sig.find(':', 8);
        if (s1 == std::string::npos) return;
        const size_t s2 = sig.find(':', s1 + 1);
        if (s2 == std::string::npos) return;
        int32_t pid = 0;
        uint32_t req_id = 0;
        try {
            pid = std::stoi(sig.substr(8, s1 - 8));
            req_id = static_cast<uint32_t>(std::stoul(sig.substr(s2 + 1)));
        } catch (...) { return; }
        const bool enter = (sig.substr(s1 + 1, s2 - s1 - 1) == "1");
        codec::SetTrusteeRsp rsp;
        rsp.req_id = req_id;
        GameSession* gs = rc->game_session();
        if (gs == nullptr) { rsp.code = 10023; rsp.reason = "not in game"; }
        else { rsp.code = gs->set_trustee(pid, enter); rsp.trustee = enter; }
        std::vector<uint8_t> body;
        if (codec::encode_set_trustee_rsp(rsp, &body) && !body.empty() &&
            g_api_ != nullptr && g_api_->sendMessage != nullptr) {
            const std::vector<uint8_t> frame = codec::make_push_frame(kMsgSetTrustee, body);
            g_api_->sendMessage(pid, frame.data(), static_cast<int32_t>(frame.size()));
        }
    } else if (sig.compare(0, 5, "hero:") == 0) {
        // ★T-1（S5 精审 §13）：0x120A 在 **room strand** 内的实际执行体。
        //   格式："hero:<playerId>:<hero_id>:<force_seat>:<req_id>"
        const size_t s1 = sig.find(':', 5);
        if (s1 == std::string::npos) return;
        const size_t s2 = sig.find(':', s1 + 1);
        if (s2 == std::string::npos) return;
        const size_t s3 = sig.find(':', s2 + 1);
        if (s3 == std::string::npos) return;
        int32_t pid = 0;
        int32_t force_seat = -1;
        uint32_t req_id = 0;
        try {
            pid        = std::stoi(sig.substr(5, s1 - 5));
            force_seat = std::stoi(sig.substr(s2 + 1, s3 - s2 - 1));
            req_id     = static_cast<uint32_t>(std::stoul(sig.substr(s3 + 1)));
        } catch (...) { return; }
        const std::string hero_id = sig.substr(s1 + 1, s2 - s1 - 1);
        codec::DebugSetHeroRsp rsp;
        rsp.req_id = req_id;
        if (rc->in_game_) {
            // 已进入对局：若仍在选将期则直接指定，否则拒绝（改将无意义）
            if (rc->session_ != nullptr)
                rsp.code = rc->session_->debug_set_hero(pid, hero_id);
            else { rsp.code = 10023; rsp.reason = "not in game"; }
        } else if (rc->owner_player_id_ != pid) {
            // ★同 0x120C：强制选将决定全员的武将分配，只允许房主在 PREPARING 期设定
            rsp.code = 10024; rsp.reason = "only room owner can force hero";
        } else if (sgs::hero_def(hero_id) == nullptr) {
            rsp.code = 10026; rsp.reason = "unknown hero_id";
        } else {
            int seat = force_seat;
            if (seat < 0) {
                auto sit = rc->seats_.find(pid);
                if (sit == rc->seats_.end()) { rsp.code = 10024; rsp.reason = "not in room"; }
                else seat = sit->second;
            }
            if (seat >= 0) {
                rc->pending_debug_heroes_[seat] = hero_id;
                rsp.code = 0;
                log_info("0x120A: room %d force hero seat=%d hero=%s (preparing)",
                         roomId, seat, hero_id.c_str());
            }
        }
        std::vector<uint8_t> body;
        if (codec::encode_debug_set_hero_rsp(rsp, &body) && !body.empty() &&
            g_api_ != nullptr && g_api_->sendMessage != nullptr) {
            const std::vector<uint8_t> frame = codec::make_push_frame(kMsgDebugSetHero, body);
            g_api_->sendMessage(pid, frame.data(), static_cast<int32_t>(frame.size()));
        }
    } else if (sig.compare(0, 5, "seed:") == 0) {
        // ★S5.5 P0-1：0x120C DebugSetSeedReq 由 global strand 转发到 room strand 执行
        //   （RoomCtx 是 room strand 独占，禁止跨 strand 直读写）。
        //   格式："seed:<playerId>:<seed>:<req_id>"
        const size_t s1 = sig.find(':', 5);
        if (s1 == std::string::npos) return;
        const size_t s2 = sig.find(':', s1 + 1);
        if (s2 == std::string::npos) return;
        int32_t pid = 0;
        uint64_t seed = 0;
        uint32_t req_id = 0;
        try {
            pid    = std::stoi(sig.substr(5, s1 - 5));
            seed   = std::stoull(sig.substr(s1 + 1, s2 - s1 - 1));
            req_id = static_cast<uint32_t>(std::stoul(sig.substr(s2 + 1)));
        } catch (...) { return; }
        codec::DebugSetSeedRsp rsp;
        rsp.req_id = req_id;
        // 错误码语义与修复前完全一致，只是执行线程从 global 换到 room strand
        if (rc->in_game_) {
            rsp.code = 10025; rsp.reason = "seed must be set before game start";
        } else if (rc->owner_player_id_ != pid) {
            rsp.code = 10024; rsp.reason = "only room owner can set seed";
        } else {
            rc->pending_debug_seed_ = seed;
            rsp.code = 0;
            log_info("0x120C: room %d debug seed set to %llu (preparing, deterministic replay)",
                     roomId, static_cast<unsigned long long>(seed));
        }
        std::vector<uint8_t> body;
        if (codec::encode_debug_set_seed_rsp(rsp, &body) && !body.empty() &&
            g_api_ != nullptr && g_api_->sendMessage != nullptr) {
            const std::vector<uint8_t> frame = codec::make_push_frame(kMsgDebugSetSeed, body);
            g_api_->sendMessage(pid, frame.data(), static_cast<int32_t>(frame.size()));
        }
    }
SGS_CATCH_VOID("on_room_signal")
}

GalaxyBuffer on_rpc_request(const GalaxyRuntimeContext* ctx, int32_t playerId,
                            const char* rpcId, const uint8_t* payload,
                            int32_t payloadLen) noexcept {
    SGS_TRY
    (void)ctx;
    (void)playerId;
    (void)rpcId;
    (void)payload;
    (void)payloadLen;
    // S0：未注册任何 RPC，无响应。
    return make_empty_buffer();
SGS_CATCH_BUFFER("on_rpc_request")
}

}  // namespace

// 填充钩子表：34 个 mandatory 全部赋值，3 个 optional 置 NULL。
void fill_hooks() noexcept {
    g_hooks = GalaxyHooks{};
    g_hooks.onVersionCheck          = &on_version_check;
    g_hooks.onPlayerRegistered      = &on_player_registered;
    g_hooks.onDeviceAuth            = &on_device_auth;
    g_hooks.onCustomAuth            = &on_custom_auth;
    g_hooks.onPlayerLoaded          = &on_player_loaded;
    g_hooks.onPlayerSave            = &on_player_save;
    // 3 个 optional 钩子中的聊天钩子：S2 起实装（敏感词二道防线）。
    // 另两个（onBeforeMessage / onAfterMessage）仍为 NULL，交由框架默认行为。
    g_hooks.onChatMessage           = &on_chat_message;
    g_hooks.onBeforeRoomCreate      = &on_before_room_create;
    g_hooks.onRoomCreated           = &on_room_created;
    g_hooks.onRoomDestroyed         = &on_room_destroyed;
    g_hooks.onBeforePlayerEnterRoom = &on_before_player_enter_room;
    g_hooks.onPlayerEnterRoom       = &on_player_enter_room;
    g_hooks.onBeforePlayerLeaveRoom = &on_before_player_leave_room;
    g_hooks.onPlayerLeaveRoom       = &on_player_leave_room;
    g_hooks.onPlayerKicked          = &on_player_kicked;
    g_hooks.onRoomOwnerChanged      = &on_room_owner_changed;
    g_hooks.onPlayerReadyChanged    = &on_player_ready_changed;
    g_hooks.onBeforeGameStart       = &on_before_game_start;
    g_hooks.onGameStart             = &on_game_start;
    g_hooks.onGameEnd               = &on_game_end;
    g_hooks.onPlayerDisconnected    = &on_player_disconnected;
    g_hooks.onPlayerReconnected     = &on_player_reconnected;
    g_hooks.onTimer                 = &on_timer;
    g_hooks.onCronJob               = &on_cron_job;
    g_hooks.onMatchEnqueued         = &on_match_enqueued;
    g_hooks.onMatchRequest          = &on_match_request;
    g_hooks.onMatchCriteriaExpand   = &on_match_criteria_expand;
    g_hooks.onMatchCanceled         = &on_match_canceled;
    g_hooks.onMatchSuccess          = &on_match_success;
    g_hooks.onServerShutdown        = &on_server_shutdown;
    // ★下面这行曾在 S0 遗留过一版 `onChatMessage = nullptr`，把上面第 872 行的
    //   实装**覆盖成 NULL**，导致聊天敏感词二道防线完全不生效（S2 首轮测试
    //   场景 H 发现：消息原样广播、未打码）。optional 钩子若要生效就不能置 NULL，
    //   此处不再重复赋值——onChatMessage 只应在上面赋值一次。
    g_hooks.onTournamentEnded       = &on_tournament_ended;
    g_hooks.onLeaderboardReset      = &on_leaderboard_reset;
    g_hooks.onPurchaseItem          = &on_purchase_item;
    g_hooks.onRoomSignal            = &on_room_signal;
    g_hooks.onRpcRequest            = &on_rpc_request;
    g_hooks.onBeforeMessage         = nullptr;  // optional：默认放行（S2 起启用）
    g_hooks.onAfterMessage          = nullptr;  // optional：no-op
}

// ---------------------------------------------------------------------------
// 全局状态释放（galaxy_plugin_shutdown 内调用）
// ---------------------------------------------------------------------------
// ★为什么必须清：框架支持插件重载（重新 dlopen 新 .so）。若不清，旧版本的
//   房间表 / 昵称注册表 / 公告表 / 模式表会跨版本残留，表现为"重载后数据莫名
//   其妙还在、revision 沿用旧值"。模式表虽会被重新注册覆盖，但顺序表
//   （order_）会累积重复项，故同样要清。
// ★g_api_ 置空由调用方在 SGS_CATCH_VOID 之后完成——保证清理期间仍能记日志。
void reset_global_state() noexcept {
    room_table().clear();
    pve_table().clear();
    pve_player_index().clear();
    g_registry.clear();
    g_profiles.clear();
    g_filter.clear();
    g_announcements.clear();
    ModeRegistry::instance().clear();
    g_rooms_config_ready = false;
    g_room_ticker_index.clear();
    g_kick_recheck.clear();
    g_announcements_mtime_ms = 0;
    g_pending_creator_id = 0;
    g_pending_creator_ip.clear();
    g_pending_enter_ip.clear();
    // ---- S7 ----
    // ★全局定时器**不随插件卸载自动取消**：若不清，热重载后回调会打到已失效
    //   地址 → 必崩（方案书 8.15 的 S7 强制前置）。
    stop_global_task_ticker();
    lb::shutdown();
    g_snapshot_cron_job = 0;
}

// ---------------------------------------------------------------------------
// ★业务消息注册表（方案书 3.2 第 2 条落地约束①）
// ---------------------------------------------------------------------------
// 所有 0x1000+ 业务消息集中在此，由 galaxy_plugin_init 循环注册。
//   · 新增消息只需在此表加一行（S4b 的 0x1044/0x104E/0x1050/0x1052/0x104A，
//     S5 的 0x1100/0x1200 区同此），不要在 init 里散落 register_handler 调用；
//   · 表项必须按 msg_id 升序排列，重复 msgId 一眼可见（框架只 WARN 后覆盖）；
//   · debug_only=true 的项仅在 debug_tools=true 时注册。
// ★msg_id 必须落在 0x1000–0xFFFF：越界（如误用 0x0020）触发框架 LOG_FATAL
//   + std::terminate() 中止进程（galaxy_service.cpp::register_handler）。
struct HandlerEntry {
    uint16_t msg_id;
    const char* name;
    GalaxyBusinessHandler fn;
    bool debug_only;
};

// ---------------------------------------------------------------------------
// S5.2 handlers：0x1200 应答 / 0x1204 托管 / 0x1206 主动快照 /
//               0x120A 调试指定武将 / 0x120C 调试指定种子
// ---------------------------------------------------------------------------
// ★strand 红线：这五个 handler 在 **global strand**。
//   PVE 会话本身运行于 global strand → 可直接调用；
//   框架房间的 GameSession 运行于 **room strand** → 必须经 sendRoomSignal 投递，
//   严禁在 global strand 直接读写 room_table()（7.3 红线）。

namespace {

// ---------- 0x1200 AnswerReq ----------
GalaxyBuffer handle_answer(const GalaxyRuntimeContext* ctx, int32_t playerId,
                           const uint8_t* data, int32_t dataLen) noexcept {
    SGS_TRY
    (void)ctx;
    if (data == nullptr || dataLen <= 0) return make_empty_buffer();
    codec::AnswerReq req;
    if (!codec::decode_answer_req(data, static_cast<size_t>(dataLen), &req))
        return make_empty_buffer();

    // ① PVE 会话（global strand 独占）→ 直接调用
    auto pit = pve_player_index().find(playerId);
    if (pit != pve_player_index().end()) {
        auto sit = pve_table().find(pit->second);
        if (sit != pve_table().end() && sit->second != nullptr &&
            sit->second->session_ != nullptr) {
            const int32_t code = sit->second->session_->on_answer(playerId, req);
            std::vector<uint8_t> body;
            codec::AnswerRsp rsp; rsp.code = code; rsp.ask_seq = req.ask_seq;
            if (code != 0) rsp.reason = "answer rejected";
            if (codec::encode_answer_rsp(rsp, &body) && !body.empty()) {
                // ★★handler 的返回值必须是**裸 payload**，不是完整帧：
                //   make_push_frame 带 4 字节长度前缀 + msgId + flags + ser_type，
                //   框架会把返回值再包一层响应帧 → 客户端收到"帧中帧"，
                //   parse_fields 解析错位（实测 IndexError）。
                //   主动推送（sendMessage/broadcastRoom）才用 make_push_frame。
                return make_buffer(body.data(), static_cast<int32_t>(body.size()));
            }
        }
        return make_empty_buffer();
    }

    // ② 框架房间 → 投递到 room strand（应答结果由 room strand 回执）
    //   ★active_room_of 防 fled 映射误判（已离房者不应再投信号）
    if (g_api_ != nullptr && g_api_->sendRoomSignal != nullptr) {
        const int32_t roomId = active_room_of(playerId);
        if (roomId != 0) {
            const std::string sig = "answer:" + std::to_string(playerId) + ":" +
                                    hex_encode(data, static_cast<size_t>(dataLen));
            if (g_api_->sendRoomSignal(roomId, sig.c_str()) == 0) {
                log_warn("0x1200: sendRoomSignal failed (room=%d)", roomId);
                return make_empty_buffer();
            }
            return make_empty_buffer();   // 由 room strand 回执，避免双份响应
        }
    }
    return make_empty_buffer();
SGS_CATCH_BUFFER("handle_answer")}

// ---------- 0x1204 SetTrusteeReq ----------
GalaxyBuffer handle_set_trustee(const GalaxyRuntimeContext* ctx, int32_t playerId,
                                const uint8_t* data, int32_t dataLen) noexcept {
    SGS_TRY
    (void)ctx;
    if (data == nullptr || dataLen <= 0) return make_empty_buffer();
    codec::SetTrusteeReq req;
    if (!codec::decode_set_trustee_req(data, static_cast<size_t>(dataLen), &req))
        return make_empty_buffer();
    codec::SetTrusteeRsp rsp;
    rsp.req_id = req.req_id;

    GameSession* gs = nullptr;
    auto pit = pve_player_index().find(playerId);
    if (pit != pve_player_index().end()) {
        auto sit = pve_table().find(pit->second);
        if (sit != pve_table().end() && sit->second != nullptr) gs = sit->second->session_.get();
    }
    // 框架房间的 trustee 变更同样走信号（room strand 独占）
    // ★active_room_of 防 fled 映射误判
    if (gs == nullptr && g_api_ != nullptr && g_api_->sendRoomSignal != nullptr) {
        const int32_t roomId = active_room_of(playerId);
        if (roomId != 0) {
            const std::string sig = std::string("trustee:") + std::to_string(playerId) +
                                    ":" + (req.enter ? "1" : "0") + ":" +
                                    std::to_string(req.req_id);
            g_api_->sendRoomSignal(roomId, sig.c_str());
            return make_empty_buffer();     // 由 room strand 回执
        }
    }
    if (gs == nullptr) { rsp.code = 10023; rsp.reason = "not in game"; }
    else {
        rsp.code = gs->set_trustee(playerId, req.enter);
        rsp.trustee = req.enter;
    }
    std::vector<uint8_t> body;
    if (!codec::encode_set_trustee_rsp(rsp, &body) || body.empty()) return make_empty_buffer();
    // ★同上：handler 返回裸 payload（不得用 make_push_frame，会双层成帧）
    return make_buffer(body.data(), static_cast<int32_t>(body.size()));
SGS_CATCH_BUFFER("handle_set_trustee")}

// ---------- 0x1206 RequestSnapshotReq（debug_tools=true 时开放）----------
GalaxyBuffer handle_request_snapshot(const GalaxyRuntimeContext* ctx, int32_t playerId,
                                     const uint8_t* data, int32_t dataLen) noexcept {
    SGS_TRY
    (void)ctx;
    if (data == nullptr || dataLen <= 0) return make_empty_buffer();
    codec::RequestSnapshotReq req;
    if (!codec::decode_request_snapshot_req(data, static_cast<size_t>(dataLen), &req))
        return make_empty_buffer();
    codec::RequestSnapshotRsp rsp;
    rsp.req_id = req.req_id;
    if (!config().debug_tools) { rsp.code = 10022; rsp.reason = "debug tools disabled"; }
    else {
        auto pit = pve_player_index().find(playerId);
        if (pit != pve_player_index().end()) {
            auto sit = pve_table().find(pit->second);
            if (sit != pve_table().end() && sit->second != nullptr &&
                sit->second->session_ != nullptr) {
                sit->second->session_->on_reconnect(playerId);
                rsp.code = 0;
            } else { rsp.code = 10023; }
        } else { rsp.code = 10023; rsp.reason = "not in game"; }
    }
    std::vector<uint8_t> body;
    if (!codec::encode_request_snapshot_rsp(rsp, &body) || body.empty())
        return make_empty_buffer();
    // ★同上：handler 返回裸 payload（不得用 make_push_frame，会双层成帧）
    return make_buffer(body.data(), static_cast<int32_t>(body.size()));
SGS_CATCH_BUFFER("handle_request_snapshot")}

// ---------- 0x120A DebugSetHeroReq ----------
GalaxyBuffer handle_debug_set_hero(const GalaxyRuntimeContext* ctx, int32_t playerId,
                                   const uint8_t* data, int32_t dataLen) noexcept {
    SGS_TRY
    (void)ctx;
    if (data == nullptr || dataLen <= 0) return make_empty_buffer();
    codec::DebugSetHeroReq req;
    if (!codec::decode_debug_set_hero_req(data, static_cast<size_t>(dataLen), &req))
        return make_empty_buffer();
    codec::DebugSetHeroRsp rsp;
    rsp.req_id = req.req_id;
    if (!config().debug_tools) { rsp.code = 10022; rsp.reason = "debug tools disabled"; }
    else {
        auto pit = pve_player_index().find(playerId);
        GameSession* gs = nullptr;
        if (pit != pve_player_index().end()) {
            auto sit = pve_table().find(pit->second);
            if (sit != pve_table().end() && sit->second != nullptr)
                gs = sit->second->session_.get();
        }
        if (gs != nullptr) {
            rsp.code = gs->debug_set_hero(playerId, req.hero_id);
        } else {
            // ★T-1（S5 精审 §13）：补齐**普通场**通道。
            //   修复前 0x120A 只认 PVE，普通场一律回 10023"not in game"，
            //   而 8 人身份局才是测武将交互的主战场。
            //   ★同 0x120C 的 strand 红线：handler 在 global strand，RoomCtx 是
            //   room strand 独占，故经 sendRoomSignal 投递，由 on_room_signal
            //   在 room strand 内完成房主校验、写入与回执。
            const int32_t roomId = active_room_of(playerId);   // 防 fled 映射误判
            if (roomId <= 0 || g_api_ == nullptr || g_api_->sendRoomSignal == nullptr) {
                rsp.code = 10023; rsp.reason = "not in game";
            } else {
                const std::string sig = std::string("hero:") + std::to_string(playerId) + ":" +
                                        req.hero_id + ":" +
                                        std::to_string(req.force_seat) + ":" +
                                        std::to_string(req.req_id);
                g_api_->sendRoomSignal(roomId, sig.c_str());
                return make_empty_buffer();     // 由 room strand 回执（与 0x120C 同形）
            }
        }
    }
    std::vector<uint8_t> body;
    if (!codec::encode_debug_set_hero_rsp(rsp, &body) || body.empty())
        return make_empty_buffer();
    // ★同上：handler 返回裸 payload（不得用 make_push_frame，会双层成帧）
    return make_buffer(body.data(), static_cast<int32_t>(body.size()));
SGS_CATCH_BUFFER("handle_debug_set_hero")}

// ---------- 0x120C DebugSetSeedReq ----------
GalaxyBuffer handle_debug_set_seed(const GalaxyRuntimeContext* ctx, int32_t playerId,
                                   const uint8_t* data, int32_t dataLen) noexcept {
    SGS_TRY
    (void)ctx;
    (void)playerId;
    if (data == nullptr || dataLen <= 0) return make_empty_buffer();
    codec::DebugSetSeedReq req;
    if (!codec::decode_debug_set_seed_req(data, static_cast<size_t>(dataLen), &req))
        return make_empty_buffer();
    codec::DebugSetSeedRsp rsp;
    rsp.req_id = req.req_id;
    if (!config().debug_tools) {
        rsp.code = 10022; rsp.reason = "debug tools disabled";
    } else if (req.seed == 0) {
        rsp.code = 10026; rsp.reason = "seed must be non-zero";
    } else {
        // ★S5.5：普通场/竞技场的确定性回放入口。
        //   种子必须在 **GameStart 之前的 PREPARING 期** 设定且**只能由房主**设定；
        //   开局后（会话已创建、RNG 已在跑）不可再改——改种子会让已发事件与后续
        //   事件分属两条随机流，回放必然不一致。
        //   房主校验是必需的：种子决定全员的随机流（发牌/判定/AI 决策），
        //   若任何房内玩家都能改，最后一个设定者即可操纵对局走向——
        //   debug 通道虽非正式对局，也必须守住这条底线（方案书 8.12 第 3 条
        //   明确写「PREPARING 期房主发 DebugSetSeedReq」）。
        //   PVE 不经过这里：创建即开局，走 0x1050 的 dbg_seed。
        // ★S5.5 P0-1（红线修正）：本 handler 运行于 **global strand**，而 RoomCtx
        //   是 room strand 独占 —— 原先在这里直接 `room_table().find()->pending_debug_seed_`
        //   属跨 strand 直读写，与同文件 0x1204 的处理口径不一致（后者正确走信号）。
        //   现改为经 sendRoomSignal 投递，由 `on_room_signal` 在 room strand 内
        //   完成房主/PREPARING 校验、写入与回执（错误码语义原样搬移，不变）。
        const int32_t roomId = active_room_of(playerId);   // 防 fled 映射误判
        if (roomId <= 0 || g_api_ == nullptr || g_api_->sendRoomSignal == nullptr) {
            rsp.code = 10025; rsp.reason = "not in a room";
        } else {
            const std::string sig = std::string("seed:") + std::to_string(playerId) + ":" +
                                    std::to_string(req.seed) + ":" +
                                    std::to_string(req.req_id);
            g_api_->sendRoomSignal(roomId, sig.c_str());
            return make_empty_buffer();     // 由 room strand 回执（与 0x1204 同形）
        }
    }
    std::vector<uint8_t> body;
    if (!codec::encode_debug_set_seed_rsp(rsp, &body) || body.empty())
        return make_empty_buffer();
    // ★同上：handler 返回裸 payload（不得用 make_push_frame，会双层成帧）
    return make_buffer(body.data(), static_cast<int32_t>(body.size()));
SGS_CATCH_BUFFER("handle_debug_set_seed")}

}  // namespace

// ---------------------------------------------------------------------------
// S7 handler：0x1060 排行榜查询
// ---------------------------------------------------------------------------
// ★strand：本 handler 在 **global strand**（框架 handler 统一在 global strand），
//   而排行榜 API 全是 global-only → 可直接调，无需跨 strand 投递。
GalaxyBuffer handle_leaderboard_query(const GalaxyRuntimeContext* ctx, int32_t playerId,
                                      const uint8_t* data, int32_t dataLen) noexcept {
    SGS_TRY
    (void)ctx;
    codec::LeaderboardQueryReq req;
    codec::LeaderboardQueryRsp rsp;
    if (data == nullptr || dataLen <= 0 ||
        !codec::decode_leaderboard_query_req(data, static_cast<size_t>(dataLen), &req)) {
        // ★解析失败也要回 code，但 req_id 未知（填 0）——客户端据此判非法响应。
        rsp.code = 10021;
        std::vector<uint8_t> body;
        if (!codec::encode_leaderboard_query_rsp(rsp, &body) || body.empty())
            return make_empty_buffer();
        return make_buffer(body.data(), static_cast<int32_t>(body.size()));
    }
    lb::handle_query(playerId, req, &rsp);
    std::vector<uint8_t> body;
    if (!codec::encode_leaderboard_query_rsp(rsp, &body) || body.empty())
        return make_empty_buffer();
    // ★handler 返回**裸 payload**（不得用 make_push_frame，框架会再包一层响应帧）
    return make_buffer(body.data(), static_cast<int32_t>(body.size()));
SGS_CATCH_BUFFER("handle_leaderboard_query")}

const HandlerEntry kHandlerTable[] = {
    { kMsgCreateNickname,   "create_nickname",   &handle_create_nickname,   false },
    { kMsgQueryProfile,     "query_profile",     &handle_query_profile,     false },
    { kMsgChangeNickname,   "change_nickname",   &handle_change_nickname,   false },
    { kMsgServerVersions,   "server_versions",   &handle_server_versions,   false },
    { kMsgAnnouncementList, "announcement_list", &handle_announcement_list, false },
    { kMsgGetModeInfo,      "get_mode_info",     &handle_get_mode_info,     false },
    { kMsgQueryRoom,        "query_room",        &handle_query_room,        false },
    { kMsgStartGame,        "start_game",        &handle_start_game,        false },
    { kMsgUpdateConfig,     "update_config",     &handle_update_config,     false },
    { kMsgKickPlayer,       "kick_player",       &handle_kick_player,       false },
    { kMsgPveCreate,        "pve_create",        &handle_pve_create,        false },
    { kMsgPveLeave,         "pve_leave",         &handle_pve_leave,         false },
    // 0x104A 调试终局：仅 debug_tools=true 时注册（方案书 7.4）
    { kMsgDebugEndGame,     "debug_end_game",    &handle_debug_end_game,    true  },
    { kMsgDevPing,          "dev_ping",          &handle_dev_ping,          true  },
    // S5.2 对局区（0x1200 应答 / 托管 / 主动快照；调试消息仅 debug_tools=true 注册）
    { kMsgAnswer,           "answer",            &handle_answer,            false },
    { kMsgSetTrustee,       "set_trustee",       &handle_set_trustee,       false },
    { kMsgRequestSnapshot,  "request_snapshot",  &handle_request_snapshot,  true  },
    { kMsgDebugSetHero,     "debug_set_hero",    &handle_debug_set_hero,    true  },
    { kMsgDebugSetSeed,     "debug_set_seed",    &handle_debug_set_seed,    true  },
    // S7：排行榜查询（0x1060）
    { kMsgLeaderboardQuery, "leaderboard_query", &handle_leaderboard_query, false },
};

// 编译期静态断言：handler 表非空（防止误删导致全表为空、业务全体静默无响应）。
static_assert(sizeof(kHandlerTable) / sizeof(kHandlerTable[0]) > 0,
              "kHandlerTable must not be empty");

// ★S7 精审真缺陷修复：GameMode::score_rule 必须是**配置驱动**，不能硬编码。
//
//   原实现把 score_rule 写死为 "identity_normal"/"identity_pve"/"identity_arena"，
//   而 config_loader.cpp 早已从 sanguosha_rooms.json 解析出
//   ModeConfigEntry::score_rule，却**全仓无人读取**（死字段）。
//   后果：改 rooms 配置的 score_rule 完全不生效 —— 方案书 10.1
//   "新增玩法模式 = score_rules 增键 + 模式引用，零代码" 落空。
//   典型表现：把 PVE 指向 identity_normal 想让积分链路跑起来，
//   delta 仍恒为 0（rules_for_mode 拿到的是硬编码的 identity_pve，
//   其 enabled=false），且**无任何报错**。
static std::string score_rule_for_mode(const std::string& mode_id,
                                       const char* fallback) {
    const ModeConfigEntry* e = find_mode_config(mode_id);
    if (e != nullptr && !e->score_rule.empty()) {
        if (e->score_rule != fallback) {
            log_info("mode '%s': score_rule from config = '%s' (default '%s')",
                     mode_id.c_str(), e->score_rule.c_str(), fallback);
        }
        return e->score_rule;
    }
    if (e != nullptr) {
        log_warn("mode '%s': score_rule missing in rooms config, fallback '%s'",
                 mode_id.c_str(), fallback);
    }
    return fallback;
}

}  // namespace sgs_plugin

// ---------------------------------------------------------------------------
// 插件入口（方案书 3.2 第 2 条）
// ---------------------------------------------------------------------------
extern "C" {
GALAXY_PLUGIN_EXPORT GALAXY_CDECL const GalaxyHooks* galaxy_plugin_init(
    const GalaxyAPI* api, int32_t abiVersionMajor, int32_t abiVersionMinor) {
    using namespace sgs_plugin;
    // ★C ABI 异常红线（方案书 2.5 第 9 条）：init 内有文件读（config / 敏感词 /
    //   注册表 / 公告）与 nlohmann 解析，全部可能抛异常。返回 nullptr → 框架
    //   报 "failed to load plugin" 并中止启动（fail-fast，优于带病启动）。
    SGS_TRY

    g_api_ = api;
    if (g_api_ == nullptr) {
        // 无法记日志（API 表本身缺失），直接返回 nullptr 让框架报加载失败。
        return nullptr;
    }

    // ABI 校验：只断言 MAJOR。MINOR 不同（如框架 0.4、插件按 0.3 编译）
    // 不得拒绝启动（方案书 3.2）。
    if (abiVersionMajor != GALAXY_ABI_VERSION_MAJOR) {
        log_error("abi major mismatch: framework=%d, plugin=%d; refusing to load",
                  abiVersionMajor, GALAXY_ABI_VERSION_MAJOR);
        return nullptr;
    }

    log_info("plugin init: abi %d.%d (compiled against %d.%d), sgs_core %s, protocol %s",
             abiVersionMajor, abiVersionMinor, GALAXY_ABI_VERSION_MAJOR,
             GALAXY_ABI_VERSION_MINOR, SGS_CORE_VERSION, SGS_PROTOCOL_VERSION);
    if (abiVersionMinor != GALAXY_ABI_VERSION_MINOR) {
        // 仅记 INFO：MINOR 差异不是拒绝理由。
        log_info("abi minor differs (framework %d vs plugin %d); continuing",
                 abiVersionMinor, GALAXY_ABI_VERSION_MINOR);
    }

    // 配置加载：必须在 register_handler 之前完成
    // （debug_tools 决定 0x14FF 是否注册，而注册只能在 init 内做一次）。
    std::string err;
    load_config(&err);
    if (!err.empty()) {
        log_warn("config: %s", err.c_str());
    }

    // ---- S5.1 初始化：卡牌库 / 武将库 ----
    // ★sgs_core 不做 I/O（8.2 依赖红线），由插件层读文件后把**文本**传入。
    //   数据文件权威副本在 sgs_core/data/；运行时副本在 config/（与
    //   sanguosha.json 同目录）。多路径兜底：任一命中即加载，全未命中只记
    //   WARN —— S5.1 阶段尚无对局会话（GameSession 属 S5.2），缺数据不该
    //   阻止服务器启动，但日志必须能看出"没加载成功"。
    {
        const char* kCardCandidates[] = {
            "config/cards_standard.json",
            "../examples/sanguosha_cpp_plugin/sgs_core/data/cards_standard.json",
            "sgs_core/data/cards_standard.json",
        };
        const char* kHeroCandidates[] = {
            "config/heroes_standard.json",
            "../examples/sanguosha_cpp_plugin/sgs_core/data/heroes_standard.json",
            "sgs_core/data/heroes_standard.json",
        };
        std::string ctext, htext, cpath, hpath;
        for (const char* p : kCardCandidates) {
            std::ifstream f(p, std::ios::binary);
            if (f.good()) {
                std::ostringstream ss; ss << f.rdbuf();
                ctext = ss.str(); cpath = p; break;
            }
        }
        for (const char* p : kHeroCandidates) {
            std::ifstream f(p, std::ios::binary);
            if (f.good()) {
                std::ostringstream ss; ss << f.rdbuf();
                htext = ss.str(); hpath = p; break;
            }
        }
        std::string e1, e2;
        const bool cok = ctext.empty() ? false : sgs::load_card_db(ctext, &e1);
        const bool hok = htext.empty() ? false : sgs::load_hero_db(htext, &e2);
        if (cok && hok) {
            sgs::init_game_data();
            log_info("sgs data loaded: %u card(s) from %s, %u hero(es) from %s",
                     static_cast<unsigned>(sgs::card_db_size()), cpath.c_str(),
                     static_cast<unsigned>(sgs::hero_db_size()), hpath.c_str());
        } else {
            log_warn("sgs data NOT loaded (cards=%s heroes=%s); "
                     "card db=%u, hero db=%u",
                     cok ? "ok" : (ctext.empty() ? "file-missing" : e1.c_str()),
                     hok ? "ok" : (htext.empty() ? "file-missing" : e2.c_str()),
                     static_cast<unsigned>(sgs::card_db_size()),
                     static_cast<unsigned>(sgs::hero_db_size()));
        }
    }

    // ---- S6 初始化：AI 运行时（权重表 + 配合关系库）----
    // ★多路径兜底（与 S5.1 卡牌/武将数据同口径）：权威副本在 sgs_core/data/，
    //   运行时副本在 config/。全部未命中 → AiRuntime 以空表就绪（AI 退化为
    //   纯效用评分），**不阻断启动**（9.4）。
    {
        std::string ai_err;
        std::string wpath = config().ai.weights_file;
        std::string cpath = config().ai.cooperation_file;
        {
            std::ifstream f(wpath, std::ios::binary);
            if (!f.good()) wpath = "sgs_core/data/ai_weights.json";
        }
        {
            std::ifstream f(cpath, std::ios::binary);
            if (!f.good()) cpath = "sgs_core/data/ai_cooperation.json";
        }
        if (!sgs_ai::AiRuntime::instance().init(wpath, cpath,
                                                config().ai.decision_budget_ms, &ai_err)) {
            log_error("ai runtime init failed: %s (AI falls back to conservative policy)",
                      ai_err.c_str());
        }
    }

    // 填充钩子表（34 mandatory + onChatMessage 已实装，另 2 个 optional 为 NULL）。
    fill_hooks();

    // ---- S2 初始化：昵称注册表 + 敏感词表 ----
    // 二者都在 register_handler 之前完成：handler 一旦注册就可能立刻被调用。
    {
        std::string e;
        if (!g_registry.load(config().nickname.registry_file, &e)) {
            log_error("nickname registry load failed: %s (starting with empty registry)",
                      e.c_str());
        }
        if (!g_filter.load(config().nickname.filter_words_file, &e)) {
            log_error("filter words load failed: %s", e.c_str());
        } else {
            log_info("filter words loaded: %u rules from %s",
                     static_cast<unsigned>(g_filter.rule_count()),
                     config().nickname.filter_words_file.c_str());
        }

        // S3：公告表首次加载。失败时保留空表（revision 仍为 0）。
        if (!g_announcements.load(config().announcements.file,
                                  config().announcements.max_items,
                                  config().announcements.max_content_chars, &e)) {
            log_error("announcements load failed: %s (starting with empty table)",
                      e.c_str());
        } else {
            if (!e.empty()) log_warn("announcements: %s", e.c_str());
            log_info("announcements loaded: %d enabled item(s), revision=%u from %s",
                     g_announcements.enabled_count(), g_announcements.revision(),
                     config().announcements.file.c_str());
        }
        // 记录初始 mtime，使"未改动"时不重复解析
        {
            std::error_code ec0;
            const auto t0 = std::filesystem::last_write_time(
                config().announcements.file, ec0);
            g_announcements_mtime_ms =
                ec0 ? 0
                    : static_cast<int64_t>(
                          std::chrono::duration_cast<std::chrono::milliseconds>(
                              t0.time_since_epoch()).count());
        }
    }

    // 热加载定时器（global strand：roomId = -1）。
    // S2 敏感词表 + S3 公告表**共用**这一个 60s 定时器（方案书 6.1）。
    // ★必须在 shutdown 中 cancelTimer。
    if (g_api_->startTimer != nullptr) {
        g_hot_reload_timer = g_api_->startTimer(-1, config().nickname.hot_reload_ms, 1);
        if (g_hot_reload_timer == 0) {
            log_warn("startTimer failed: filter words / announcements "
                     "hot-reload disabled");
        } else {
            log_info("hot-reload timer started (id=%llu, %d ms): "
                     "filter words + announcements",
                     static_cast<unsigned long long>(g_hot_reload_timer),
                     config().nickname.hot_reload_ms);
        }
    }

    // ★S4b：PVE 全局 ticker（200ms，**所有 PVE 会话共用这一个**）。
    //   定时器预算：普通场/竞技场每房间 1 个 + PVE 共用 1 个全局 ticker，
    //   千房规模 ≈1000 + 常数，远低于 server.max_timers（默认 10000）。
    //   ★必须在 shutdown 中 cancelTimer（全局定时器不会随房间销毁自动取消）。
    if (g_api_ != nullptr && g_api_->startTimer != nullptr) {
        g_pve_ticker = g_api_->startTimer(-1, kPveTickMs, 1);
        if (g_pve_ticker == 0) {
            log_warn("startTimer failed: PVE global ticker disabled "
                     "(settle-delay recycle will not run)");
        } else {
            log_info("pve global ticker started (id=%llu, %d ms)",
                     static_cast<unsigned long long>(g_pve_ticker), kPveTickMs);
        }
    }

    // 昵称注册表每日兜底 fsync 的 cron（方案书 5.2 落盘时机②：每日本地 04:00）。
    // 置为空串时不注册（仅调试用）。
    if (g_api_->scheduleCronJob != nullptr &&
        !config().nickname.registry_cron.empty()) {
        g_registry_cron_job =
            g_api_->scheduleCronJob(config().nickname.registry_cron.c_str());
        if (g_registry_cron_job == 0) {
            log_warn("scheduleCronJob failed for '%s': registry daily flush disabled",
                     config().nickname.registry_cron.c_str());
        } else {
            log_info("registry daily flush cron registered (id=%llu, '%s')",
                     static_cast<unsigned long long>(g_registry_cron_job),
                     config().nickname.registry_cron.c_str());
        }
    }

    // ★0x1023 定时横幅：仅在配置 enabled 且 cron/text 非空时注册（缺省关闭）。
    //   cron 按本地时间解释；命中那一刻全局广播一次，不缓存、不重放。
    if (g_api_->scheduleCronJob != nullptr && config().banner.enabled
            && !config().banner.cron.empty() && !config().banner.text.empty()) {
        g_banner_cron_job = g_api_->scheduleCronJob(config().banner.cron.c_str());
        if (g_banner_cron_job == 0) {
            log_warn("scheduleCronJob failed for banner '%s': banner push disabled",
                     config().banner.cron.c_str());
        } else {
            log_info("banner push cron registered (id=%llu, '%s', repeat=%d, speed=%d)",
                     static_cast<unsigned long long>(g_banner_cron_job),
                     config().banner.cron.c_str(),
                     config().banner.repeat, config().banner.speed_px_s);
        }
    }

    // ---- S7：排行榜 ----
    // ① 建榜（global strand）。resetSchedule 传空串 = 累计分不自动重置。
    lb::init_board();

    // ② global 延迟队列 ticker：消费 room strand 投递的榜单写入。
    //    ★必须在此启动、在 shutdown 内 cancelTimer（全局定时器不自动撤销）。
    if (!start_global_task_ticker(50)) {
        log_warn("S7: global task ticker not started; score writes will be "
                 "delayed until another global drain path runs");
    }

    // ③ 每日快照 cron（本地时间 04:00；对账默认关闭，见 leaderboard.recon_enabled）。
    if (g_api_->scheduleCronJob != nullptr &&
        !config().leaderboard.snapshot_cron.empty()) {
        g_snapshot_cron_job =
            g_api_->scheduleCronJob(config().leaderboard.snapshot_cron.c_str());
        if (g_snapshot_cron_job == 0) {
            log_warn("scheduleCronJob failed for '%s': leaderboard daily "
                     "snapshot disabled", config().leaderboard.snapshot_cron.c_str());
        } else {
            log_info("leaderboard snapshot cron registered (id=%llu, '%s')",
                     static_cast<unsigned long long>(g_snapshot_cron_job),
                     config().leaderboard.snapshot_cron.c_str());
        }
    }

    // ---- S3：公告区 ----
    // S4a：房间两层配置必须在**所有依赖就绪前**加载完毕
    //   （0x1040/0x1042/0x1046 都要读模式表）。
    std::string rc_err;
    if (!load_rooms_config(config().room.rooms_file, &rc_err)) {
        // 配置缺失/非法：与版本门槛不同，这里**不 FATAL**——房间功能不可用
        // 但服务器仍应起来（记 ERROR，建房会被 onBeforeRoomCreate 拒绝）。
        log_error("rooms config load failed (%s): %s",
                  config().room.rooms_file.c_str(),
                  rc_err.empty() ? "unknown" : rc_err.c_str());
    } else {
        log_info("rooms config loaded from %s", config().room.rooms_file.c_str());
        // 第二层：用户级默认值（缺失/损坏只 WARN，不影响建房）
        std::string de;
        if (!load_room_defaults(config().room.defaults_file, &de)) {
            log_warn("room defaults load failed (%s): %s, fallback to system defaults",
                     config().room.defaults_file.c_str(),
                     de.empty() ? "unknown" : de.c_str());
        } else {
            log_info("room defaults loaded from %s", config().room.defaults_file.c_str());
        }
        g_rooms_config_ready = true;   // 模式注册的前置条件（见下方注册处）
    }

    // 注册玩法模式（7.1）。竞技场 category 例外为 "matchmade"（源码硬编码），
    // 由匹配系统建房，插件无法改 category，故此处仍登记 sanguosha_identity。
    //
    // ★房间配置加载失败时**不注册**任何模式：
    //   早期实现无条件注册三个模式，于是 0x1040 会向客户端下发"看起来可用"的
    //   模式列表，但每个模式的 default_cfg.mode_id 是**空串**（find_mode_config
    //   返回 nullptr 走硬编码兜底），而此时任何建房都会被 onBeforeRoomCreate
    //   拒绝（find_mode_config / has_identity_table 均失败）。
    //   ——即"UI 显示可玩、实际必然失败"，客户端能力与真实能力不一致。
    //   正确做法：让 0x1040 的列表与真实可用能力一致（返回空列表），
    //   运维由上面的 ERROR 日志立即定位配置问题。

    if (!g_rooms_config_ready) {
        log_error("game modes NOT registered: rooms config unavailable -> "
                  "0x1040 returns empty list, room creation will be rejected");
    } else {
        GameMode m;
        m.mode_id = "identity_normal";
        m.category = kCategoryIdentity;
        m.display_name = "身份局·普通场";
        m.room_config_schema = "sanguosha_identity.identity_normal";
        m.score_rule = score_rule_for_mode("identity_normal", "identity_normal");
        ModeRegistry::instance().register_mode(m);

        GameMode pve;
        pve.mode_id = "identity_pve";
        pve.category = kCategoryIdentity;
        pve.display_name = "身份局·人机对战";
        pve.room_config_schema = "sanguosha_identity.identity_pve";
        pve.score_rule = score_rule_for_mode("identity_pve", "identity_pve");
        ModeRegistry::instance().register_mode(pve);

        GameMode arena;
        arena.mode_id = "identity_arena";
        arena.category = "matchmade";  // ★源码硬编码，非 sanguosha_identity
        arena.display_name = "身份局·竞技场";
        arena.room_config_schema = "sanguosha_identity.identity_arena";
        arena.score_rule = score_rule_for_mode("identity_arena", "identity_arena");
        ModeRegistry::instance().register_mode(arena);
        log_info("game modes registered: %zu",
                 ModeRegistry::instance().all_modes().size());
    }

    // ★集中注册：全部业务消息一次性按 kHandlerTable 循环注册。
    //   register_handler 只能在 galaxy_plugin_init 内调用，init 之后调用会
    //   "成功返回但永不生效"（框架在 init 返回后才把表里的项注册进 service，
    //   随后 clear）。集中成表可让重复 msgId 一眼可见（框架对重复注册只打
    //   WARN 并后注册覆盖前者，属静默故障）。
    // ★"是否注册"类开关（debug_tools）只能启动时读取一次，不能靠热加载切换；
    //   需要运行时开关的调试能力必须"始终注册 + handler 内判断"。
    {
        std::size_t n = 0;
        for (const HandlerEntry& e : kHandlerTable) {
            if (e.debug_only && !config().debug_tools) {
                log_info("debug_tools=false: %s (0x%04X) NOT registered",
                         e.name, e.msg_id);
                continue;
            }
            g_api_->register_handler(e.msg_id, e.fn);
            ++n;
        }
        // 0x1022 为单向推送（无 Req），**不注册 handler**（客户端不回执）。
        log_info("registered %zu business message(s); announcement_changed "
                 "(0x%04X) is push-only (no handler)",
                 n, kMsgAnnouncementChanged);
    }

    log_info("plugin init done: 34 mandatory hooks filled, onChatMessage installed");
    return &g_hooks;
SGS_CATCH_HOOKS("galaxy_plugin_init")
}

GALAXY_PLUGIN_EXPORT GALAXY_CDECL void galaxy_plugin_shutdown(void) {
    using namespace sgs_plugin;
    // ★C ABI 异常红线：shutdown 内有文件写（registry flush）与容器清理。
    //   g_api_ 置空放在 catch 宏之后，保证异常路径也能记日志。
    SGS_TRY
    if (g_api_ != nullptr) {
        log_info("plugin shutdown");

        // ① 注销热加载定时器（★遗漏会在卸载后回调进已释放的代码，
        //    方案书 6.1 明确警告）。必须在 g_api_ 置空前调用。
        if (g_hot_reload_timer != 0 && g_api_->cancelTimer != nullptr) {
            g_api_->cancelTimer(g_hot_reload_timer);
            log_info("hot-reload timer cancelled (id=%llu)",
                     static_cast<unsigned long long>(g_hot_reload_timer));
        }
        g_hot_reload_timer = 0;

        // ①a 注销 PVE 全局 ticker（S4b）。
        //    ★全局定时器（roomId=-1）**不会**随房间销毁自动取消
        //      （框架的 cancelRoomTimers 只管 room-bound 的），
        //      遗漏会在插件卸载后回调进已释放的代码 —— 与热加载定时器同理。
        if (g_pve_ticker != 0 && g_api_->cancelTimer != nullptr) {
            g_api_->cancelTimer(g_pve_ticker);
            log_info("pve global ticker cancelled (id=%llu)",
                     static_cast<unsigned long long>(g_pve_ticker));
        }
        g_pve_ticker = 0;

        // ①b 注销每日兜底 cron（★同上，遗漏会在卸载后回调进已释放的代码）。
        if (g_registry_cron_job != 0 && g_api_->cancelCronJob != nullptr) {
            g_api_->cancelCronJob(g_registry_cron_job);
            log_info("registry daily flush cron cancelled (id=%llu)",
                     static_cast<unsigned long long>(g_registry_cron_job));
        }
        g_registry_cron_job = 0;

        // ①c 注销定时横幅 cron（★同上）。
        if (g_banner_cron_job != 0 && g_api_->cancelCronJob != nullptr) {
            g_api_->cancelCronJob(g_banner_cron_job);
            log_info("banner push cron cancelled (id=%llu)",
                     static_cast<unsigned long long>(g_banner_cron_job));
        }
        g_banner_cron_job = 0;

        // ② 最后一次落盘昵称注册表（方案书 5.2 的"关停时 flush"）。
        std::string e;
        if (!g_registry.flush(&e)) {
            log_error("nickname registry final flush failed: %s", e.c_str());
        } else {
            log_info("nickname registry flushed (%u entries)",
                     static_cast<unsigned>(g_registry.size()));
        }

        // ③ 释放全部进程级全局状态（防插件重载后旧数据跨版本污染）。
        reset_global_state();
        log_info("plugin shutdown: global state released");
    }
SGS_CATCH_VOID("galaxy_plugin_shutdown")
    g_hooks = GalaxyHooks{};
    g_api_ = nullptr;
}

}  // extern "C"
