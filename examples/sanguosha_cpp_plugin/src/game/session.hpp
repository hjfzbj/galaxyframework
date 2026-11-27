// src/game/session.hpp —— 对局会话层（方案书 8.11，S5.2 交付）
//
// 【定位】连接 sgs_core（Engine，唯一权威状态）与框架（房间/推送/定时器）。
//   GameSession **不持有第二份 GameState**（B-STATE 权威红线），只读经 engine_.state()。
//
// 【载体】kRoom 运行于该房间 strand；kPve 运行于 global strand（无框架房间）。
//   ★pve_mode() 唯一真值来源 = key_.kind == kPve（禁止引入第二来源，如再判模式串）。
//
// 【CI 红线（8.6.2）】src/game/session.cpp 不得出现任何模式标识字面量，
//   模式差异全部经 sgs::IModeRules 接口；本头文件同理（会被 session.cpp 包含）。
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <stack>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "sgs/ask.h"
#include "sgs/engine.h"
#include "sgs/event.h"
#include "sgs/game_state.h"
#include "sgs/imode_rules.h"
#include "sgs/rng.h"

#include "ai/seat/ai_runtime.h"     // ★S6b：AI 运行时（进程级单例，派生每场实例）
#include "ai/seat/ai_session.h"     // ★S6b：单场对局的 AI 实例（独立身份推测表）
#include "codec/game.hpp"
#include "game/seat.h"
#include "game/session_factory.hpp"

namespace sgs_plugin {

// 单次 step_loop 的引擎推进预算（8.11 B10）：防止死循环阻塞 room strand
constexpr int kStepBudget = 2000;
// 每拍最多处理的 AI 决策次数（AI yield 配额）
constexpr int kAiDecisionsPerTick = 2;
// ★2026-11-25 AI 思考节拍（拟人化）：有真人在场时，AI 每次出牌/响应间隔
//   **1–3 秒随机**（用户实测要求：AI 操作节奏要和真人一样，不能瞬间连打）。
//   选将期 2–3 秒随机，保证客户端匹配动画结束后仍能看到「主公正在选将…」阶段。
//   全员 AI/托管（收尾局）时才允许按 tick 快速推进 kAiIdleThinkMs。
constexpr int64_t kAiThinkMinMs = 1000;
constexpr int64_t kAiThinkMaxMs = 3000;
constexpr int64_t kAiHeroThinkMinMs = 2000;
constexpr int64_t kAiHeroThinkMaxMs = 3000;
constexpr int64_t kAiIdleThinkMs = 80;
// 超时判定宽限：deadline + 200ms 才判超时（ticker 为 200ms 一拍）
constexpr int64_t kTickGraceMs = 200;

class GameSession : public std::enable_shared_from_this<GameSession> {
public:
    // cfg.mode_key 与 rules 由 create_game_session 注入（★session.cpp 内不出现模式串）
    GameSession(SessionKey key, sgs::GameConfig cfg, std::unique_ptr<sgs::IModeRules> rules,
                std::vector<Seat> seats, uint64_t seed);
    ~GameSession();

    bool pve_mode() const { return key_.kind == SessionKey::kPve; }
    bool alive() const { return alive_; }

    // ★模式标识由 create_game_session 注入（session.cpp 内不得出现配置字段名，
    //   否则 8.6.2 的 CI grep 命中数不为 0）
    void set_mode_key(const std::string& k) { mode_key_ = k; }

    void start();                                        // 装载座位 → engine_.start()（进入选将期）
    void on_tick(int64_t now_ms);                        // 由 RoomCtx/PVE ticker 驱动（★用传入的 now_ms）

    // 真人应答入口（global→room 经 signal 或直接调用）
    //   返回：0=ok；10021=非法；10023=对局已结束/不在对局中；10024=非本人
    //   ★乱序容错：引擎可能在**同一次 step** 内先后压入"真人外层 Ask + 内层 Ask"，
    //     此时网络应答会先于内层被代答。内层是 AI/托管 → 本函数先同步代答内层；
    //     内层是其他真人 → 本应答入队，待内层答完后由 flush_queued_answers() 应用。
    int32_t on_answer(int32_t player_id, const codec::AnswerReq& req);
    int32_t set_trustee(int32_t player_id, bool enter);

    void on_reconnect(int32_t player_id);                // 发 SnapshotPush
    void on_disconnect(int32_t player_id);               // 置 trustee + per-seat 逃跑宽限

    // ---- 主动离开（8.10）----
    //   返回值供 onBeforePlayerLeaveRoom 决策：
    //     true  = 已阵亡，放行（框架移除座位），并标记 left_after_death
    //     false = 仍存活，拦截（框架不执行离开），并按"立即逃跑"记账
    bool on_leave_request(int32_t player_id);
    // ★S5.5：PVE 离开路径判定用（避免插件层另存一份"是否阵亡"状态）
    //   seat 不存在（不在本会话）返回 true —— 调用方按"阵亡/无关"放行，符合 8.10
    //   「不在本会话 → 放行（不拦无关玩家）」。
    bool is_player_dead(int32_t player_id) const;
    // ★S5.5：8.10 逃跑两路径的显式入口（内部按存活与否分派，语义见 cpp）
    void mark_fled(int32_t player_id);             // 存活离开 → 判逃跑
    void mark_left_after_death(int32_t player_id); // 阵亡离开 → 放行

    // 调试消息（仅 debug_tools=true 注册）
    int32_t debug_set_hero(int32_t player_id, const std::string& hero_id);
    // ★S5.5 P2-1：debug_set_seed() 已删除（恒返回 10025、零调用点的死接口；
    //   普通场种子走 0x120C → RoomCtx::pending_debug_seed_，不经会话）。

    uint64_t next_seq() const { return seq_ + 1; }
    int32_t  room_id() const { return room_id_; }
    uint64_t session_id() const { return session_id_; }

    // ★契约扩项④（2026-11-16）：对局中掉线宽限倒计时。
    //   背景：RoomTimerPush(kind="offline") 此前只在 PREPARING 段推送
    //   （room_on_tick 的 in_game_ 分支直接 return），对局里有人掉线时客户端
    //   只知道「离线」，看不到还剩几秒可以重连（UI 方案书 6.3.2 / 8.12）。
    //   本函数把会话侧权威的 flee_deadline_ms 摊平成 player_id → 到期时刻
    //   （单调钟 ms），供房间 tick 复用同一套 RoomTimerPush 节流推送。
    //   ★只输出 flee_deadline_ms != 0 的座位：已判逃跑（fled）的座位不再倒计时。
    void fill_flee_deadlines(std::unordered_map<int32_t, int64_t>* out) const;
    int64_t flee_grace_ms() const { return flee_grace_ms_; }

    // 视角过滤后的快照（供 0x1206 与重连复用）
    codec::SnapshotPush build_snapshot(int seat) const;

private:
    void step_loop();
    void issue_ask(const sgs::PendingAsk& pa);           // 登记 + 发 AskPush（AI/托管不发网络 Ask）
    void on_engine_ask_created(const sgs::PendingAsk& pa);
    void on_engine_ask_popped(const sgs::PendingAsk& pa);
    void tick_hero_pick(int64_t now, int& ai_budget_remaining);
    // ★S6b（方案书 9.3）：AI / 托管座位的决策入口。
    //   纯决策函数——只返回 AnswerPayload；禁止调 inject_answer / step / dispatch_answer
    //   与任何 SDK API；由 on_tick() 在 AI 配额内调用并负责推进。
    //   ★内含 25ms 预算三级降级且**绝不抛异常**（C ABI 红线，9.7 第 7 条）。
    //   ★走**本场对局**的 ai_ 实例（身份推测表不跨房共享）。
    sgs::AnswerPayload tick_ai(int seat, const sgs::AskContext& ctx);
    // ★P2-8：返回 false = 选将被拒绝（不 erase、不推进），调用方须回错误码
    bool dispatch_hero_pick(int seat, const std::string& hero_id);
    // ★返回 false 表示应答被引擎拒绝（调用方必须兜底，否则 AI 会静默冻结）
    bool dispatch_answer(int seat, const sgs::AnswerPayload& ans);
    bool run_timeout_default(int seat, uint64_t ask_seq, const sgs::AskContext& ctx);
    // ★乱序应答支持：AI/托管座位不需要网络往返，可随时由 on_tick 代答；
    //   真人应答若遇到它们压在栈顶，必须先同步清掉，否则会被误判为乱序。
    bool is_internal_seat(int seat) const;
    bool resolve_internal_top();                         // 代答一个 AI/托管栈顶 Ask
    void flush_queued_answers();                         // 应用"轮到它了"的排队真人应答
    void prune_queued_answers();                         // 丢弃已不在栈中的排队应答
    void on_all_hero_picked();
    void send_game_start_push();
    // ★P1-6（S5 精审）：补三条此前"只有 codec 定义、无发送点"的推送
    void send_seat_state_push();
    void send_game_log_push(const std::string& text);
    void send_game_version_bind();
    void push_event(const sgs::GameEvent& e);
    void flush_event_buffer();
    void end_game();

    // 投递（8.9.1 分流：公开事件广播，含私有信息的逐座位单播）
    void deliver_public(const std::vector<uint8_t>& frame);
    void deliver_to_seat(int seat, const std::vector<uint8_t>& frame);
    void deliver_to_player(int32_t player_id, const std::vector<uint8_t>& frame);

    sgs::GameEvent filter_event_for(int viewer_seat, const sgs::GameEvent& e) const;
    codec::PlayerPublicInfo build_public_info(int seat, int viewer_seat) const;
    codec::PlayerSelfInfo   build_self_info(int seat) const;
    int  seat_of_player(int32_t player_id) const;

    SessionKey       key_;
    int32_t          room_id_ = -1;
    uint64_t         session_id_ = 0;
    std::string      mode_key_;              // ★避免 session.cpp 出现配置字段名
    sgs::GameConfig  cfg_;
    std::unique_ptr<sgs::IModeRules> rules_;   // ★声明顺序须与构造函数初始化列表一致（-Wreorder）
    std::vector<Seat> seats_;
    std::unique_ptr<sgs::SgsRng> rng_;
    std::unique_ptr<sgs::Engine> engine_;    // 延迟构造（rules_ 移交给 Engine）
    // ★S6b：本场对局的 AI 实例（由 AiRuntime 派生）。
    //   ★为什么不是进程级单例：身份推测表（9.3 ①）是**行为累积**状态，
    //     跨房间叠加会让 A 房的伤害事件污染 B 房的 AI 判断（不崩溃、不报错、
    //     黑盒端到端测不出来的静默缺陷）。故每场对局一份。
    //   ★为 nullptr 时（数据加载失败）退化为 S5 简版 trustee_answer。
    std::shared_ptr<sgs_ai::AiSession> ai_;

    struct ActiveAsk {
        int      seat = -1;
        uint64_t seq = 0;
        sgs::AskContext ctx;
        int64_t  deadline_ms = 0;
        uint32_t depth = 0;
    };
    std::vector<ActiveAsk> pending_stack_;
    // ★乱序容错：真人对"外层 Ask"的应答先到达、而内层是另一位真人的 Ask 时，
    //   按 ask_seq 暂存，等该 Ask 成为栈顶后再注入（LIFO 顺序由栈自然保证）。
    struct QueuedAnswer { int seat = -1; sgs::AnswerPayload payload; };
    std::map<uint64_t, QueuedAnswer> queued_answers_;
    struct HeroPickPending { uint64_t ask_seq = 0; int64_t deadline_ms = 0; };
    std::map<int, HeroPickPending> hero_pick_pending_;
    std::map<int, std::vector<std::string>> hero_candidates_;
    bool all_hero_picked_ = false;
    // ★2026-11-25 思考节拍：下一次允许 AI 决策的时间点 + 每座位选将思考到期时刻
    //   （选将按座位独立计时，避免多个 AI 串行累加）
    int64_t ai_think_until_ms_ = 0;
    std::map<int, int64_t> hero_pick_think_at_;
    // ★思考时长随机源：**独立**于 engine 的 rng_（思考时长不参与规则结算，
    //   若混用同一随机数发生器，同一 seed 的洗牌序列会随实时 tick 漂移，
    //   确定性回放（S5.5）随之失效）。
    uint64_t think_rand_ = 0;
    int64_t next_think_delay_ms(int64_t min_ms, int64_t max_ms);

    uint64_t seq_ = 0;                       // 全局 seq（event_seq / ask_seq 共用）
    bool     alive_ = true;
    bool     start_push_sent_ = false;
    // ★P1-2（S5 精审）：缓冲期事件必须**连同已分配的 seq** 一起保存。
    //   修复前只存事件、flush 时重新 `++seq_` —— 每条缓冲事件**消耗两个 seq**，
    //   且实际下发用的是第二次的号 → EventPush seq **跳号**，客户端"丢包/乱序"
    //   检测被误触发，重连 Snapshot 的 next_seq 也随之偏移。
    std::vector<std::pair<uint64_t, sgs::GameEvent>> event_buffer_;
    std::vector<codec::EventPush> recent_events_;   // 快照回放用（最近 N 条）
    int64_t  flee_grace_ms_ = 180000;
    // ★S5.5：逃跑/断线/托管座位的 Ask 加速超时（取自 cfg_.ask_time_flee_accel_ms）
    int64_t  flee_accel_ms_ = 3000;
    // ★S5.5：终局加速——无真人参与时每拍 AI 决策配额
    int      ai_idle_quota_ = 16;
};

// 统一开局入口（三子类共用；定义于 session_factory.cpp —— 该文件允许出现模式串）
std::shared_ptr<GameSession> create_game_session(SessionKey key,
                                                 const sgs::GameConfig& cfg,
                                                 std::vector<Seat> seats,
                                                 uint64_t seed);

}  // namespace sgs_plugin
