// src/game/session.cpp —— 对局会话层实现（方案书 8.11 / 8.9）
//
// ★CI 红线（8.6.2）：本文件**不得出现任何模式标识字面量**（含注释）。
//   模式差异全部经 sgs::IModeRules 接口；构造期选工厂在 session_factory.cpp。
// ★B-STATE 权威红线：GameSession 不持有第二份 GameState，只读经 engine_->state()。
// ★推送建帧红线（2.5 / 8.9.1）：broadcastRoom / sendMessage **不建帧**，
//   必须统一走 make_push_frame(msgId, body)，flags 恒 0（插件无压缩能力）。

#include "game/session.hpp"
#include "game/trustee.h"

#include <algorithm>
#include <vector>

#include "codec/frame.hpp"
#include "game/mono_clock.h"
#include "plugin_internal.hpp"
#include "global_task_queue.hpp"          // ★S7：room→global 延迟队列
#include "leaderboard/score_engine.hpp"   // ★S7：积分 delta 计算（纯计算，room strand 可跑）
#include "leaderboard/leaderboard_service.hpp"  // ★S7：榜单版本号

#include "sgs/card_db.h"
#include "sgs/query.h"
#include "sgs/hero_db.h"
#include "sgs/version.h"

#include <protozero/pbf_writer.hpp>

namespace sgs_plugin {
namespace {

constexpr uint16_t kMsgGameStartPush = 0x1104;
constexpr uint16_t kMsgGameOverPush = 0x1106;
constexpr uint16_t kMsgSnapshotPush = 0x110A;
constexpr uint16_t kMsgAskPush = 0x110C;
constexpr uint16_t kMsgEventPush = 0x110E;
constexpr uint16_t kMsgAskTimeoutPush = 0x1110;
constexpr uint16_t kMsgGameLogPush = 0x1112;
constexpr uint16_t kMsgAskStatePush = 0x1114;
// ★P1-6（S5 精审）：0x1100 / 0x1108 此前**只有 codec 定义、无任何发送点**。
//   8.2 明确"fled 变更必须经 SeatStatePush 广播"，8.9.1 称 SeatStatePush 是
//   "批量合并与断线心跳校正"的承载；缺发送点则客户端看不到托管/逃跑/断线。
constexpr uint16_t kMsgSeatStatePush       = 0x1108;
constexpr uint16_t kMsgGameVersionBindPush = 0x1100;

codec::CardInfo to_card_info(const sgs::CardId& c) {
    codec::CardInfo ci;
    ci.id = c.raw;
    if (const sgs::CardSpec* sp = sgs::card_spec(c)) {
        ci.suit = static_cast<uint32_t>(sp->suit);
        ci.rank = static_cast<uint32_t>(sp->rank);
        ci.type = static_cast<uint32_t>(sp->type);
        ci.name = static_cast<uint32_t>(sp->name);
    }
    return ci;
}

// sgs::GameEvent → 事件码（8.9.3 GameEventCode）
uint32_t evt_code_of(const sgs::GameEvent& e) {
    using sgs::EventType;
    switch (e.type) {
        case EventType::TurnChange:       return codec::EVT_TURN_CHANGE;
        case EventType::PhaseChange:      return codec::EVT_PHASE_CHANGE;
        case EventType::MoveCards:        return codec::EVT_CARD_MOVE;
        case EventType::Damage:           return codec::EVT_DAMAGE;
        case EventType::ReduceHp:         return codec::EVT_HP_CHANGE;
        case EventType::RecoverHp:        return codec::EVT_RECOVER;
        case EventType::Dying:            return codec::EVT_DYING;
        case EventType::Death:            return codec::EVT_DEATH;
        case EventType::Equip:            return codec::EVT_EQUIP_CHANGE;
        case EventType::GameStart:        return codec::EVT_GAME_START;
        // ★P0-1（S5 精审）：补齐 5 个**有专属协议载体**却落到 EVT_MESSAGE 的事件。
        //   修复前 Judge / Pindian / Chains / Flip / KingdomChange 全部走 default，
        //   子消息只剩 `msg_id=reason` + `args=to_string(value)` —— card 与 value
        //   的真实语义在协议层被丢弃：客户端**永远镜像不了**翻面/横置/判定/拼点/
        //   势力变更，而 fp 又纳入了 flipped/chained（game_state.cpp:155-156），
        //   于是**一旦发生翻面，重连 fp 校验必然失败且无 ERROR 日志**。
        case EventType::Judge:            return codec::EVT_JUDGE;
        case EventType::Pindian:          return codec::EVT_PINDIAN;
        case EventType::Chains:           return codec::EVT_CHAINS;
        case EventType::Flip:             return codec::EVT_FLIP;
        case EventType::KingdomChange:    return codec::EVT_KINGDOM_CHANGE;
        // ★S9：技能发动（协议 EVT_SKILL_FIRE=12，SkillFireEvt 早已定义，
        //   此前引擎从未发出 → 落到 EVT_MESSAGE，客户端解不出 skill_id）。
        case EventType::SkillFire:        return codec::EVT_SKILL_FIRE;
        default:                          return codec::EVT_MESSAGE;
    }
}

// 事件子消息编码（8.9.3：payload 是子消息的**独立编码**，非嵌套）
bool encode_event_payload(const sgs::GameEvent& e, std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    try {
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            using sgs::EventType;
            switch (e.type) {
                case EventType::TurnChange:
                    w.add_int32(1, e.target_seat);
                    w.add_int32(2, e.seat);
                    break;
                case EventType::PhaseChange:
                    w.add_uint32(1, static_cast<uint32_t>(e.value));
                    // ★S9：技能导致的阶段跳过（【克己】）必须可归因。
                    if (!e.skill_id.empty()) w.add_string(2, e.skill_id);
                    break;
                case EventType::MoveCards: {
                    w.add_uint32(1, static_cast<uint32_t>(e.from_area));
                    w.add_int32(2, e.seat);
                    w.add_uint32(3, static_cast<uint32_t>(e.to_area));
                    // ★S9 修复：旧实现写的是 `e.seat`（源），对 DECK→HAND 摸牌
                    //   恰好蒙对，对 HAND→HAND（获得/给出）则把接收方错写成来源
                    //   → 客户端手牌镜像在"给出"时把牌加回自己、在"获得"时加不上。
                    w.add_int32(4, e.target_seat);
                    w.add_uint32(5, static_cast<uint32_t>(e.count));
                    // ★S9（8.9.4）：CardMoveEvt.cards 是 repeated —— 摸牌可能一次
                    //   多张。filter_event_for 已按视角清空非 owner 的载荷。
                    auto write_card_info = [&](const sgs::CardId& c) {
                        if (c.raw == 0) return;
                        protozero::pbf_writer cw(w, 6);
                        const auto ci = to_card_info(c);
                        cw.add_fixed32(1, ci.id);
                        if (ci.suit) cw.add_uint32(2, ci.suit);
                        if (ci.rank) cw.add_uint32(3, ci.rank);
                        if (ci.type) cw.add_uint32(4, ci.type);
                        if (ci.name) cw.add_uint32(5, ci.name);
                    };
                    if (!e.cards.empty()) {
                        for (const auto& c : e.cards) write_card_info(c);
                    } else {
                        write_card_info(e.card);
                    }
                    if (!e.reason.empty()) w.add_string(7, e.reason);
                    if (!e.skill_id.empty()) w.add_string(8, e.skill_id);   // ★T-2
                    break;
                }
                case EventType::Damage:
                    w.add_int32(1, e.seat);
                    w.add_int32(2, e.target_seat);
                    w.add_int32(3, e.value);
                    if (!e.reason.empty()) w.add_string(5, e.reason);
                    // ★T-2：field 6 = 触发技能 id（加法扩展，协议 1.0 允许新增字段号）
                    if (!e.skill_id.empty()) w.add_string(6, e.skill_id);
                    break;
                case EventType::ReduceHp:
                    w.add_int32(1, e.seat);
                    w.add_int32(2, -e.value);
                    if (!e.reason.empty()) w.add_string(4, e.reason);
                    break;
                case EventType::RecoverHp:
                    w.add_int32(1, e.seat);
                    w.add_int32(2, e.seat);
                    w.add_int32(3, e.value);
                    if (!e.skill_id.empty()) w.add_string(4, e.skill_id);   // ★T-2
                    break;
                case EventType::Dying:
                    w.add_int32(1, e.seat);
                    w.add_int32(2, e.value);
                    if (!e.reason.empty()) w.add_string(3, e.reason);
                    break;
                case EventType::Death:
                    w.add_int32(1, e.seat);
                    // ★P0-3（S5 精审）：补齐 field 2 role（阵亡亮身份）。
                    //   proto 为 `DeathEvt { seat=1, role=2, reason=3 }`，
                    //   修复前**只写 seat 与 reason**，field 2 缺失 → 客户端拿不到
                    //   阵亡者身份（身份局核心体验），且 fp 因此漂移。
                    w.add_uint32(2, static_cast<uint32_t>(e.role));
                    if (!e.reason.empty()) w.add_string(3, e.reason);
                    if (!e.skill_id.empty()) w.add_string(4, e.skill_id);   // ★T-2
                    break;
                case EventType::Equip:
                    w.add_int32(1, e.seat);
                    w.add_uint32(2, static_cast<uint32_t>(e.value));
                    if (e.card.raw != 0) {
                        protozero::pbf_writer cw(w, 3);
                        cw.add_fixed32(1, to_card_info(e.card).id);
                    }
                    break;
                case EventType::GameStart:
                    w.add_uint32(1, static_cast<uint32_t>(e.value));
                    if (!e.reason.empty()) w.add_string(2, e.reason);
                    break;
                // ★P0-1：以下 5 段按 sgs_game.proto 的子消息字段号逐项编码。
                //   JudgeEvt{seat,reason,card,success,retrial_by_seat}
                //   ★card 在 push 时判定牌**已翻出**（run_judge 先取 jc 再 push），
                //     故按 8.9.4「判定牌（判定后）✓ 全见」属**视角无关**事件，可广播。
                case EventType::Judge:
                    w.add_int32(1, e.seat);
                    if (!e.reason.empty()) w.add_string(2, e.reason);
                    if (e.card.raw != 0) {
                        protozero::pbf_writer cw(w, 3);
                        const auto ci = to_card_info(e.card);
                        cw.add_fixed32(1, ci.id);
                        if (ci.suit) cw.add_uint32(2, ci.suit);
                        if (ci.rank) cw.add_uint32(3, ci.rank);
                        if (ci.type) cw.add_uint32(4, ci.type);
                        if (ci.name) cw.add_uint32(5, ci.name);
                    }
                    w.add_bool(4, e.value != 0);          // success
                    if (!e.skill_id.empty()) w.add_string(6, e.skill_id);   // ★T-2
                    break;
                // PindianEvt{seat_a,seat_b,card_a,card_b,winner_seat,reason}
                case EventType::Pindian:
                    w.add_int32(1, e.seat);
                    w.add_int32(2, e.target_seat);
                    if (e.card.raw != 0) {
                        protozero::pbf_writer cw(w, 3);
                        cw.add_fixed32(1, to_card_info(e.card).id);
                    }
                    w.add_int32(5, e.value);              // winner_seat
                    if (!e.reason.empty()) w.add_string(6, e.reason);
                    break;
                // ChainsEvt{repeated seats, chained} —— C++ 侧是**单 seat + value**，
                //   按单元素数组适配（协议是数组以支撑未来的群体横置）。
                case EventType::Chains:
                    w.add_int32(1, e.seat);
                    w.add_bool(2, e.value != 0);
                    break;
                // FlipEvt{repeated seats, flipped} —— 同上，按单元素数组适配。
                case EventType::Flip:
                    w.add_int32(1, e.seat);
                    w.add_bool(2, e.value != 0);
                    break;
                // KingdomChangeEvt{seat, old_kingdom, new_kingdom}
                //   ★字段借用约定（需在方案书登记）：GameEvent 无 old/new 两个槽位，
                //     约定 value = 新势力、property = 旧势力。
                case EventType::KingdomChange:
                    w.add_int32(1, e.seat);
                    w.add_uint32(2, e.property);         // old_kingdom
                    w.add_uint32(3, static_cast<uint32_t>(e.value));   // new_kingdom
                    break;
                // SkillFireEvt{src_seat=1, skill_id=2, targets=3, costs=4, prompt=5}
                //   ★S9：只填发动者/技能/单个目标/中文名（costs 非必填）。
                case EventType::SkillFire:
                    w.add_int32(1, e.seat);
                    if (!e.skill_id.empty()) w.add_string(2, e.skill_id);
                    if (e.target_seat >= 0) w.add_int32(3, e.target_seat);
                    if (!e.reason.empty()) w.add_string(5, e.reason);
                    break;
                default:
                    // 回合轮次等无专属子消息的事件走 MessageEvt 承载（不丢事件）
                    w.add_string(1, e.reason.empty() ? "evt" : e.reason);
                    w.add_string(2, std::to_string(e.value));
                    w.add_int32(3, e.seat);
                    break;
            }
        }
        out->assign(buf.begin(), buf.end());
    } catch (...) { return false; }
    return true;
}

}  // namespace

GameSession::GameSession(SessionKey key, sgs::GameConfig cfg,
                         std::unique_ptr<sgs::IModeRules> rules,
                         std::vector<Seat> seats, uint64_t seed)
    : key_(key), cfg_(std::move(cfg)), rules_(std::move(rules)), seats_(std::move(seats)) {
    room_id_ = (key_.kind == SessionKey::kRoom) ? static_cast<int32_t>(key_.id) : -1;
    session_id_ = (key_.kind == SessionKey::kPve) ? static_cast<uint64_t>(key_.id) : 0;
    // ★mode_key_ 由 create_game_session 经 set_mode_key() 注入：
    //   本文件不得出现配置中的模式字段名（8.6.2 CI grep 命中数必须为 0）。
    rng_ = std::unique_ptr<sgs::SgsRng>(new sgs::XorShift128Plus(seed));
    // ★2026-11-25：思考节拍随机源派生自同一 seed 的另一个序列（与 rng_ 无关）
    think_rand_ = seed ^ 0x9E3779B97F4A7C15ull;
    // ★S5.5：加速参数取自构造期配置（缺省已在 GameConfig 给定）
    flee_accel_ms_ = cfg_.ask_time_flee_accel_ms > 0 ? cfg_.ask_time_flee_accel_ms : 3000;
    ai_idle_quota_ = cfg_.ai_decisions_per_tick_idle > 0 ? cfg_.ai_decisions_per_tick_idle : 16;
    // ★S6b：派生本场对局的 AI 实例（身份推测表不跨房共享）。
    //   失败（数据未加载）→ ai_ == nullptr，tick_ai 自动退化为 S5 简版 trustee_answer。
    ai_ = sgs_ai::AiRuntime::instance().create_session();
}

GameSession::~GameSession() = default;

// ★2026-11-25：AI 思考时长随机（[min,max] 闭区间）。单步 LCG 足够均匀，
//   不引入 <random> 的构造开销，也不触碰 engine 的 rng_。
int64_t GameSession::next_think_delay_ms(int64_t min_ms, int64_t max_ms) {
    think_rand_ = think_rand_ * 6364136223846793005ull + 1442695040888963407ull;
    const uint64_t span = static_cast<uint64_t>(max_ms > min_ms ? (max_ms - min_ms + 1) : 1);
    return min_ms + static_cast<int64_t>((think_rand_ >> 33) % span);
}

int GameSession::seat_of_player(int32_t player_id) const {
    for (std::size_t i = 0; i < seats_.size(); ++i) {
        if (!seats_[i].is_ai && seats_[i].player_id == player_id) return static_cast<int>(i);
    }
    return -1;
}

void GameSession::start() {
    // ★rules_ 移交给 Engine（此后会话不再保留副本，避免双份规则状态）
    engine_ = std::unique_ptr<sgs::Engine>(new sgs::Engine(cfg_, *rng_, std::move(rules_)));
    engine_->set_seq_allocator([this] { return ++seq_; });
    engine_->set_event_listener([this](const sgs::GameEvent& e) { push_event(e); });
    engine_->set_ask_listener([this](const sgs::PendingAsk& pa) { on_engine_ask_created(pa); });
    engine_->set_ask_popped_listener([this](const sgs::PendingAsk& pa) { on_engine_ask_popped(pa); });

    std::vector<sgs::SeatInput> inputs;
    inputs.reserve(seats_.size());
    for (const auto& s : seats_) {
        sgs::SeatInput si;
        si.player_id = s.player_id;
        si.is_ai = s.is_ai;
        si.nickname = s.is_ai ? s.ai_name : s.nickname;
        inputs.push_back(si);
    }
    // ★P1-6：0x1100 版本绑定在 GameStartPush 之前推送（8.2 登录后/入房前）
    send_game_version_bind();
    engine_->start(inputs);
    if (engine_->start_failed()) {
        log_error("session: engine start failed: %s", engine_->last_error().c_str());
        alive_ = false;
        return;
    }
    // ★2026-11-24 官方流程：开局信息（座位表 + 主公身份亮出 + 本人身份）
    //   在**选将开始前**推送。正常链路已由 `on_engine_ask_created()` 在第一条
    //   HERO_PICK 前触发（保证 GameStartPush 先于 AskPush）；此处是兜底
    //   （引擎未产生任何选将 Ask 的异常场景）。
    send_game_start_push();
    // 选将期：engine 已通过 ask_listener 下发 HERO_PICK；AI/托管由 on_tick 代选
    step_loop();
}

// ---------------- 事件推送（视角过滤 + 自动分流）----------------

sgs::GameEvent GameSession::filter_event_for(int viewer_seat, const sgs::GameEvent& e) const {
    sgs::GameEvent o = e;
    // 8.9.4 CardMove 视角总规则：实体牌只向"该手牌的所有者"可见。
    // ★S9 修复：旧实现按 `e.seat != viewer` 裁剪，只覆盖了 from_area=HAND。
    //   ① 摸牌（DECK→HAND）的 owner 是 **target_seat**：旧逻辑把 owner 自己也
    //      裁掉了 → 客户端永远拼不出自己摸到的牌（8.9.4"自己的手牌 ✓ 全见"）；
    //   ② HAND→HAND（获得/给出）的接收方同样应看到牌，旧逻辑也裁掉了。
    //   现按"源手牌 owner = seat / 目标手牌 owner = target_seat"分别判定：
    //   任一是 viewer 即保留（自己失去什么、得到什么都可见），其余一律清空。
    //   DECK 相关（回洗、摸牌给非 owner）没有 owner 视角 → 必然清空，
    //   与协议 CardMoveEvt.cards 注释"仅 owner 或公开区填充"一致。
    if (e.type == sgs::EventType::MoveCards) {
        using sgs::CardArea;
        bool visible = true;
        if (e.from_area == CardArea::DECK) {
            // 牌堆是唯一"无人可见"的来源：只有摸到牌的本人能看到牌面。
            visible = (e.to_area == CardArea::HAND && e.target_seat == viewer_seat);
        } else if (e.from_area == CardArea::HAND && e.to_area == CardArea::HAND) {
            // 手牌之间转移（获得/给出/顺手牵羊）：仅双方 owner 可见。
            visible = (e.seat == viewer_seat || e.target_seat == viewer_seat);
        } else if (e.from_area == CardArea::HAND && e.to_area == CardArea::DECK) {
            // 放回牌堆顶/底（观星等）：只有原持有者知道是哪张。
            visible = (e.seat == viewer_seat);
        }
        // 其余组合（离开手牌进入弃牌堆/处理区/装备区/判定区，或从这些
        // **公开区**进入手牌）牌面本就公开 —— 不裁剪。
        // ★S9 修复：旧实现"只要涉及 HAND 就仅 owner 可见"过宽：EQUIP→HAND
        //   （顺手牵羊/反馈）时**被拿走装备的一方**收到的 card=0，
        //   客户端装备槽永远删不掉 → 镜像只增不减（实测 s0 服务端 eq=0、
        //   客户端 eq=2），距离计算被幽灵坐骑污染。
        if (!visible) {
            o.card = sgs::CardId{};
            o.cards.clear();
        }
    }
    return o;
}

void GameSession::deliver_public(const std::vector<uint8_t>& frame) {
    if (g_api_ == nullptr || frame.empty()) return;
    if (key_.kind == SessionKey::kRoom) {
        if (g_api_->broadcastRoom != nullptr)
            g_api_->broadcastRoom(room_id_, frame.data(), static_cast<int32_t>(frame.size()));
    } else {
        // PVE 无框架房间：仅 1 名真人，定向投递
        for (const auto& s : seats_) {
            if (!s.is_ai) { deliver_to_player(static_cast<int32_t>(s.player_id), frame); break; }
        }
    }
}

void GameSession::deliver_to_player(int32_t player_id, const std::vector<uint8_t>& frame) {
    if (g_api_ == nullptr || g_api_->sendMessage == nullptr || frame.empty()) return;
    g_api_->sendMessage(player_id, frame.data(), static_cast<int32_t>(frame.size()));
}

void GameSession::deliver_to_seat(int seat, const std::vector<uint8_t>& frame) {
    if (seat < 0 || seat >= static_cast<int>(seats_.size())) return;
    if (seats_[static_cast<std::size_t>(seat)].is_ai) return;      // AI 无连接
    deliver_to_player(static_cast<int32_t>(seats_[static_cast<std::size_t>(seat)].player_id), frame);
}

void GameSession::push_event(const sgs::GameEvent& e) {
    if (engine_ == nullptr) return;
    // ★S6b（9.3 ① 行为累积）：把"谁打了谁"喂给 AI 做身份置信度推测。
    //   只做整数计数，不读时钟、不做 I/O，不影响确定性。
    //   ★只喂给**本场对局**的 AI 实例（跨房共享会污染身份推测）。
    if (ai_) ai_->observe_event(e);
    const uint64_t eseq = ++seq_;
    // ★自动分流（8.9.1）：先构造各座位视角 payload，全同则广播，否则逐座位单播。
    //   "按 evt_code 拍脑袋分类"极易漏判，故用"比对法"自动判定。
    std::vector<std::vector<uint8_t>> per_seat;
    per_seat.reserve(seats_.size());
    bool all_same = true;
    codec::EventPush base;
    for (int s = 0; s < static_cast<int>(seats_.size()); ++s) {
        const sgs::GameEvent fe = filter_event_for(s, e);
        std::vector<uint8_t> payload;
        encode_event_payload(fe, &payload);
        codec::EventPush ep;
        ep.event_seq = eseq;
        ep.evt_code = evt_code_of(e);
        ep.payload = payload;
        std::vector<uint8_t> body;
        codec::encode_event_push(ep, &body);
        if (s == 0) { base = ep; }
        // ★P1-1（S5 精审）：修复前比较的是 `payload != per_seat[0]`，而 per_seat[0]
        //   是**整帧 body**（含 event_seq / evt_code / payload），与裸 payload 几乎
        //   不可能相等 → all_same 恒 false → **每条事件都 N 倍编码 + N 次单播**，
        //   8 人局开销 8×，与 8.9.1"公开事件占比 >90%"的优化目标完全相反。
        //   （本文件下一行的注释早就写明了这个 bug，只是代码一直没按注释修正。）
        else if (payload != base.payload) all_same = false;
        per_seat.push_back(body);
    }
    // 注意：per_seat[0] 是"帧体"，比较视角差异要用 payload；上面已用 base.payload 比对
    std::vector<uint8_t> frame0 = codec::make_push_frame(kMsgEventPush, per_seat.empty() ? std::vector<uint8_t>{} : per_seat[0]);

    if (!start_push_sent_) {
        // GameStartPush 之前的事件（选将完成后的三时机/发牌）先缓冲，
        // 保证客户端**先收到 GameStartPush 再收到事件流**（seq 顺序正确）。
        event_buffer_.emplace_back(eseq, e);   // ★P1-2：连同 seq 一起缓冲
        if (e.type == sgs::EventType::GameStart && e.reason == "game_start") {
            send_game_start_push();
            flush_event_buffer();
            // ★S9 精审：开局必须广播一次座位全量态（8.9.1）。
            //   修复前 SeatStatePush 只在托管/逃跑/断线时发送，正常对局**一次都没有**，
            //   于是客户端镜像始终不知道各座武将（GameStartPush.public_info 客户端未解析），
            //   文档要求的 seat_hero 记录也从未落盘 → L3 技能无法按武将归因。
            //   ★必须放在 flush 之后：缓冲事件的 seq 在缓冲期已分配，先发会乱序。
            send_seat_state_push();
        }
        return;
    }

    if (per_seat.empty()) return;
    if (all_same) {
        deliver_public(frame0);
        codec::EventPush rec; rec.event_seq = eseq; rec.evt_code = base.evt_code; rec.payload = base.payload;
        recent_events_.push_back(rec);
    } else {
        for (int s = 0; s < static_cast<int>(per_seat.size()); ++s)
            deliver_to_seat(s, codec::make_push_frame(kMsgEventPush, per_seat[static_cast<std::size_t>(s)]));
        // 快照回放只保留公开视角（第 0 座位的视角作为代表）
        codec::EventPush rec; rec.event_seq = eseq; rec.evt_code = base.evt_code;
        rec.payload = base.payload;
        recent_events_.push_back(rec);
    }
    if (recent_events_.size() > codec::kMaxSnapshotEvents)
        recent_events_.erase(recent_events_.begin());
    // ★2026-11-24：GameStartPush 已在 start() 提前推送，故本处不再走缓冲分支；
    //   GameStart 事件之后仍需广播一次座位全量态，把全员已选武将与血量亮出。
    if (e.type == sgs::EventType::GameStart && e.reason == "game_start")
        send_seat_state_push();
}

void GameSession::flush_event_buffer() {
    // 缓冲期事件的 seq 已在 push_event 内分配，此处只重新投递（保持顺序）
    for (const auto& item : event_buffer_) {
        // ★P1-2：复用缓冲时分配的 seq，**不再二次分配**（否则每条事件跳一个号）
        const uint64_t eseq = item.first;
        const sgs::GameEvent& e = item.second;
        // ★S9：开局发牌（GameStartPush 之前累积）的摸牌事件**不再投递**。
        //   GameStartPush.self.hand 已携带完整起始手牌、public_info.hand_count
        //   也已是发牌后的值；再投递这些 DECK→HAND 事件会让 owner 手牌重复、
        //   所有座位 hand_count 翻倍（cards 字段补全后立即暴露）。
        if (e.type == sgs::EventType::MoveCards &&
            e.from_area == sgs::CardArea::DECK &&
            e.to_area == sgs::CardArea::HAND &&
            e.reason == "draw") {
            continue;
        }
        std::vector<std::vector<uint8_t>> per_seat;
        bool all_same = true;
        codec::EventPush base;
        for (int s = 0; s < static_cast<int>(seats_.size()); ++s) {
            const sgs::GameEvent fe = filter_event_for(s, e);
            std::vector<uint8_t> payload;
            encode_event_payload(fe, &payload);
            codec::EventPush ep; ep.event_seq = eseq; ep.evt_code = evt_code_of(e); ep.payload = payload;
            std::vector<uint8_t> body;
            codec::encode_event_push(ep, &body);
            if (s == 0) { base = ep; }
            // ★P1-1：同 push_event —— 比较对象必须是 base.payload（裸 payload），
            //   不能是 per_seat[0]（整帧 body）。
            else if (payload != base.payload) all_same = false;
            per_seat.push_back(body);
        }
        if (per_seat.empty()) continue;
        if (all_same) {
            deliver_public(codec::make_push_frame(kMsgEventPush, per_seat[0]));
        } else {
            for (int s = 0; s < static_cast<int>(per_seat.size()); ++s)
                deliver_to_seat(s, codec::make_push_frame(kMsgEventPush, per_seat[static_cast<std::size_t>(s)]));
        }
        recent_events_.push_back(base);
    }
    if (recent_events_.size() > codec::kMaxSnapshotEvents)
        recent_events_.erase(recent_events_.begin(),
                             recent_events_.begin() + static_cast<long>(recent_events_.size() - codec::kMaxSnapshotEvents));
    event_buffer_.clear();
}

codec::PlayerPublicInfo GameSession::build_public_info(int seat, int viewer_seat) const {
    codec::PlayerPublicInfo p;
    if (engine_ == nullptr) return p;
    const sgs::PlayerState* ps = engine_->state().player(seat);
    if (ps == nullptr) return p;
    p.seat = seat;
    p.player_id = ps->player_id;
    p.nickname = ps->nickname;
    p.is_ai = ps->is_ai;
    p.hero_id = ps->hero_id();
    p.kingdom = static_cast<uint32_t>(ps->kingdom);
    p.hp = ps->hp;
    p.max_hp = ps->max_hp;
    p.armor = ps->armor;
    // ★信息可见性（8.9.4）：身份仅"本人或已亮明"可见，否则 255 UNKNOWN
    const bool visible = ps->role_revealed || seat == viewer_seat;
    p.role = visible ? static_cast<uint32_t>(ps->role) : 255u;
    p.role_revealed = ps->role_revealed;
    p.alive = ps->alive;
    p.fled = ps->fled;
    p.trustee = ps->trustee;
    p.online = (seat >= 0 && seat < static_cast<int>(seats_.size()))
                   ? !seats_[static_cast<std::size_t>(seat)].fled : true;
    p.left_after_death = ps->left_after_death;
    p.chained = ps->chained;
    p.flipped = ps->flipped;
    for (const auto& slot : ps->equip_slots)
        for (const auto& c : slot) p.equips.push_back(to_card_info(c));
    for (const auto& c : ps->judge_area) p.judge_area.push_back(to_card_info(c));
    p.hand_count = static_cast<int32_t>(ps->hand.size());
    return p;
}

codec::PlayerSelfInfo GameSession::build_self_info(int seat) const {
    codec::PlayerSelfInfo s;
    if (engine_ == nullptr) return s;
    const sgs::PlayerState* ps = engine_->state().player(seat);
    if (ps == nullptr) return s;
    s.seat = seat;
    for (const auto& c : ps->hand) s.hand.push_back(to_card_info(c));
    s.self_role = static_cast<uint32_t>(ps->role);
    for (const auto& kv : ps->marks) s.marks.push_back(kv.first);
    s.granted_skills = ps->granted_skills;
    return s;
}

// ★P1-6（S5 精审）：0x1108 SeatStatePush —— 座位状态批量广播。
//   承载 fled / trustee / online 变更与"断线心跳校正"（8.9.1）。
//   seq 采用对局 seq 空间（8.9.3 允许 0x1104/0x110A 恒 0，其余正常递增）。
void GameSession::send_seat_state_push() {
    if (engine_ == nullptr || !start_push_sent_) return;
    codec::SeatStatePush p;
    p.seq = ++seq_;
    const int n = static_cast<int>(seats_.size());
    for (int i = 0; i < n; ++i) p.seats.push_back(build_public_info(i, -1));
    std::vector<uint8_t> body;
    if (!codec::encode_seat_state_push(p, &body) || body.empty()) return;
    deliver_public(codec::make_push_frame(kMsgSeatStatePush, body));
}

// ★P1-6：0x1112 GameLogPush —— 对局日志文本（此前常量已定义、无发送点）。
void GameSession::send_game_log_push(const std::string& text) {
    if (text.empty() || !start_push_sent_) return;
    codec::GameLogPush g;
    g.seq = ++seq_;
    g.text = text;
    if (g.text.size() > codec::kMaxLogText) g.text.resize(codec::kMaxLogText);
    std::vector<uint8_t> body;
    if (!codec::encode_game_log_push(g, &body) || body.empty()) return;
    deliver_public(codec::make_push_frame(kMsgGameLogPush, body));
}

// ★P1-6：0x1100 GameVersionBindPush —— 版本绑定（登录后/入房前推送，8.2 / 8.9.1）。
//   seq 恒 0（同 0x1104 / 0x110A，靠必填字段保证 payload 非空）。
void GameSession::send_game_version_bind() {
    codec::GameVersionBindPush v;
    v.seq = 0;
    v.sgs_core_version     = sgs::core_version();
    v.sgs_protocol_version = sgs::protocol_version();
    // ★S9 精审修复：此处必须取**服务端当前生效的门禁**（config），而不是编译期
    //   共享常量 sgs::client_version_min()。
    //   ① 语义：方案书 4.1 明确该字段是"服务端当前生效的最低客户端版本门槛，
    //      只读回显"——是**服务端的门槛**，不是客户端的自身版本；
    //   ② 一致性：0x1008 ServerVersionsRsp field6 取的就是
    //      config().version.min_client_version_str，两条通道此前**取值来源不同**
    //      （一个编译期常量、一个配置），门槛一改就分叉；
    //   ③ 目的：方案书要求"门槛配置变更无需客户端发版"，用编译期常量恰恰相反。
    v.client_version_min   = config().version.min_client_version_str;
    std::vector<uint8_t> body;
    if (!codec::encode_game_version_bind(v, &body) || body.empty()) return;
    deliver_public(codec::make_push_frame(kMsgGameVersionBindPush, body));
}

void GameSession::send_game_start_push() {
    if (start_push_sent_ || engine_ == nullptr) return;
    start_push_sent_ = true;
    const int n = static_cast<int>(seats_.size());
    for (int seat = 0; seat < n; ++seat) {
        if (seats_[static_cast<std::size_t>(seat)].is_ai) continue;    // AI 无连接
        codec::GameStartPush g;
        g.seq = 0;                                     // ★对局 seq 空间起点，恒 0
        g.room_id = room_id_;
        g.mode_key = mode_key_;
        g.rng_seed = 0;                                // 不权威，不下发真实种子
        g.lord_seat = static_cast<uint32_t>(engine_->state().data_.lord_seat);
        g.seat_count = n;
        g.ask_time_ms_preset = static_cast<uint32_t>(cfg_.ask_time_ms_default);
        g.ask_time_ms_default = static_cast<uint32_t>(cfg_.ask_time_ms_default);
        g.next_seq = seq_ + 1;
        g.sgs_core_version = SGS_CORE_VERSION;
        g.sgs_protocol_version = SGS_PROTOCOL_VERSION;
        g.session_id = session_id_;
        for (int s2 = 0; s2 < n; ++s2) g.public_info.push_back(build_public_info(s2, seat));
        g.self = build_self_info(seat);
        std::vector<uint8_t> body;
        if (!codec::encode_game_start_push(g, &body)) continue;
        deliver_to_seat(seat, codec::make_push_frame(kMsgGameStartPush, body));
    }
    log_info("session: GameStartPush sent (room=%d seats=%d)", room_id_, n);
}

// ---------------- Ask 管线 ----------------

void GameSession::on_engine_ask_created(const sgs::PendingAsk& pa) {
    // ★HERO_PICK 首行分流（8.11）：唯一不走 pending_stack_ 的 Ask 类型
    if (pa.ctx.ask_type == sgs::AskType::HERO_PICK) {
        // ★2026-11-24 时序红线：HERO_PICK 由 `engine_->start()` 内部同步产生，
        //   若等 start() 返回再推 GameStartPush，真人会先收到 AskPush——
        //   实测日志 `ask type=17` 出现在 `game_state in_game=1` 之前。
        //   因此在本场**第一条选将 Ask 产生前**先推开局信息（身份/座位此时已就绪），
        //   缓冲期事件（若有）同刻补投，保证客户端先建对局宿主再收 Ask。
        if (!start_push_sent_) {
            send_game_start_push();
            flush_event_buffer();
        }
        hero_pick_pending_[pa.decider_seat] = HeroPickPending{pa.ask_seq, now_mono_ms() + pa.ctx.timeout_ms};
        hero_candidates_[pa.decider_seat] = pa.ctx.candidates;
        if (pa.decider_seat >= 0 && pa.decider_seat < static_cast<int>(seats_.size()) &&
            !seats_[static_cast<std::size_t>(pa.decider_seat)].is_ai &&
            !seats_[static_cast<std::size_t>(pa.decider_seat)].trustee) {
            issue_ask(pa);
        }
        return;
    }
    ActiveAsk aa;
    aa.seat = pa.decider_seat;
    aa.seq = pa.ask_seq;
    aa.ctx = pa.ctx;
    aa.depth = pa.depth;
    aa.deadline_ms = now_mono_ms() + pa.ctx.timeout_ms;
    pending_stack_.push_back(aa);
    // AI/托管不发网络 Ask（8.9.2）：由 on_tick 的 AI yield 段驱动
    if (aa.seat >= 0 && aa.seat < static_cast<int>(seats_.size()) &&
        !seats_[static_cast<std::size_t>(aa.seat)].is_ai &&
        !seats_[static_cast<std::size_t>(aa.seat)].trustee) {
        issue_ask(pa);
    }
}

void GameSession::on_engine_ask_popped(const sgs::PendingAsk& pa) {
    if (pa.ctx.ask_type == sgs::AskType::HERO_PICK) return;   // 无弹栈语义（P1-3A）
    // ★P1-7（S5 精审）：方案书 8.11"总是以**当前栈顶是否变化**为依据"。
    //   修复前无条件 pop_back() —— 不校验 seq、不校验是否与 pa 对应。
    //   嵌套 Ask（无懈/求桃中触发技）场景下若回调序列异常会**弹错对象**，
    //   随后 inject_answer 的栈顶校验全部失配 → 玩家应答被拒（10021）→ 对局卡住。
    if (!pending_stack_.empty() && pending_stack_.back().seq == pa.ask_seq)
        pending_stack_.pop_back();
}

void GameSession::issue_ask(const sgs::PendingAsk& pa) {
    codec::AskPush a;
    a.ask_seq = pa.ask_seq;
    a.ask_type = static_cast<uint32_t>(pa.ctx.ask_type);
    a.decider_seat = pa.ctx.decider_seat;
    a.actor_seat = pa.ctx.actor_seat;
    a.prompt = pa.ctx.prompt;
    a.min_choose = pa.ctx.min_choose;
    a.max_choose = pa.ctx.max_choose;
    // ★S5.5 Ask 加速：已逃跑 / 托管 / 断线宽限中的座位，下发的超时按 flee_accel 收缩
    //   （这类座位通常不发网络 Ask，但一旦因时序发出，客户端也应按加速超时倒计时）。
    a.timeout_ms = pa.ctx.timeout_ms;
    if (pa.ctx.decider_seat >= 0 && pa.ctx.decider_seat < static_cast<int>(seats_.size())) {
        const Seat& ds = seats_[static_cast<std::size_t>(pa.ctx.decider_seat)];
        if ((ds.trustee || ds.fled || ds.flee_deadline_ms != 0) &&
            a.timeout_ms > static_cast<uint32_t>(flee_accel_ms_))
            a.timeout_ms = static_cast<uint32_t>(flee_accel_ms_);
    }
    a.target_min = pa.ctx.target_min;
    a.target_max = pa.ctx.target_max;
    a.depth = pa.depth;
    // ★S5.4：转化牌（ViewAs）下发给客户端时，CardInfo 的 type/name 必须填
    //   **转化后**的牌（客户端要按"杀/闪/过河拆桥"显示与提示），
    //   id 仍是实体牌 id（打出的仍是原牌）。两者不一致是**故意**的。
    for (std::size_t i = 0; i < pa.ctx.option_cards.size(); ++i) {
        codec::AskOption o; o.has_card = true;
        o.card = to_card_info(pa.ctx.option_cards[i]);
        if (i < pa.ctx.option_viewas_skill.size() && !pa.ctx.option_viewas_skill[i].empty()) {
            o.card.type = pa.ctx.option_as_type[i];
            o.card.name = pa.ctx.option_as_name[i];
            // ★S5.4（补齐）：下发 skill_id —— 客户端必须原样回传 chosen_skill，
            //   否则服务端无法判定玩家用的是哪个转化技。
            o.viewas_skill = pa.ctx.option_viewas_skill[i];
        }
        // ★S5.4（补齐）：多牌转化分组号（【丈八蛇矛】两张手牌当【杀】）
        if (i < pa.ctx.option_group_id.size()) o.group_id = pa.ctx.option_group_id[i];
        a.options.push_back(o);
    }
    for (const auto& t : pa.ctx.option_targets) {
        codec::AskOption o; o.has_target = true; o.target_seat = t;
        a.options.push_back(o);
    }
    // ★S10（G-09）：CHOOSE_OPTIONS 的选项列表（已落地）。
    //   AskContext 里 option_ids / option_labels 是平行数组；早期 issue_ask
    //   只遍历 option_cards 与 option_targets，这两个数组不下发，
    //   5 处 CHOOSE_OPTIONS（【耀武】【刚烈】【反间】【观星】+ 寒冰剑类武器）
    //   在 GUI 下 options 恒为空、玩家无法应答（无头端靠自动取首项 + 服务端
    //   兜底代答才没暴露）。★现按平行数组逐项下发 option_id / option_label，
    //   配合下方 G-10 段的 skill_id，出站 AskPush 选项已完整。
    {
        const std::size_t n = pa.ctx.option_ids.size();
        for (std::size_t i = 0; i < n; ++i) {
            codec::AskOption o;
            o.has_option_id = true;
            o.option_id = static_cast<uint32_t>(pa.ctx.option_ids[i]);
            if (i < pa.ctx.option_labels.size()) o.option_label = pa.ctx.option_labels[i];
            a.options.push_back(o);
        }
    }
    // ★S10（G-10）：USE_SKILL 的可用主动技列表（已落地）。
    //   option_skill_ids 逐项写入 AskOption.skill_id 下发，主动技面板据此渲染。
    for (const std::string& sk : pa.ctx.option_skill_ids) {
        codec::AskOption o;
        o.skill_id = sk;
        a.options.push_back(o);
    }
    a.hero_candidates = pa.ctx.candidates;
    // ★2026-11-24 官方选将流程：HERO_PICK 携带身份 / 主公座位 / 主公已选武将 / 阶段，
    //   使客户端在选将阶段即可显示「您的身份」「主公已选择」等信息（无需等 GameStartPush）。
    if (pa.ctx.ask_type == sgs::AskType::HERO_PICK) {
        const auto& gd = engine_->state().data_;
        if (pa.decider_seat >= 0 &&
            pa.decider_seat < static_cast<int>(gd.players.size())) {
            a.self_role = static_cast<uint32_t>(
                gd.players[static_cast<std::size_t>(pa.decider_seat)].role);
        }
        a.lord_seat = gd.lord_seat;
        if (gd.lord_seat >= 0 && gd.lord_seat < static_cast<int>(gd.players.size())) {
            const std::string& lord_hero =
                gd.players[static_cast<std::size_t>(gd.lord_seat)].hero_id();
            if (!lord_hero.empty()) a.lord_hero_id = lord_hero;
        }
        a.hero_pick_phase = (pa.decider_seat == gd.lord_seat) ? 1u : 2u;
    }
    std::vector<uint8_t> body;
    if (!codec::encode_ask_push(a, &body)) return;
    log_info("session: AskPush seq=%llu type=%d seat=%d depth=%u",
             static_cast<unsigned long long>(a.ask_seq), static_cast<int>(a.ask_type),
             a.decider_seat, a.depth);
    deliver_to_seat(pa.ctx.decider_seat, codec::make_push_frame(kMsgAskPush, body));

    // ★C-06 / D-01：脱敏 Ask 展示态广播（0x1114）。上一条私有 AskPush 仍只发
    //   decider_seat；本条 deliver_public 给房间全体（PVE 定向给唯一真人）。
    //   仅 1..7 白名单字段，不含 options / 任何 card id / prompt / 候选武将等
    //   私有信息；timeout_ms 取 a.timeout_ms（含 S5.5 收缩，与私有 AskPush 同源）。
    codec::AskStatePush st;
    st.ask_seq = a.ask_seq;
    st.decider_seat = a.decider_seat;
    st.actor_seat = a.actor_seat;
    st.ask_type = a.ask_type;
    st.timeout_ms = a.timeout_ms;
    st.turn_seat = static_cast<int32_t>(engine_->state().data_.current_seat);
    st.phase_id = static_cast<int32_t>(engine_->state().data_.current_phase);
    std::vector<uint8_t> state_body;
    if (codec::encode_ask_state_push(st, &state_body))
        deliver_public(codec::make_push_frame(kMsgAskStatePush, state_body));
}

void GameSession::step_loop() {
    if (engine_ == nullptr || !alive_) return;
    int budget = kStepBudget;
    while (budget-- > 0) {
        const sgs::StepResult r = engine_->step();
        if (r == sgs::StepResult::NEED_ANSWER || r == sgs::StepResult::HERO_PICK) return;
        if (r == sgs::StepResult::GAME_OVER) { end_game(); return; }
        if (r == sgs::StepResult::CONTINUE) continue;
    }
    log_error("session: step_loop budget exhausted (possible deadloop)");
    alive_ = false;
    end_game();
}

// ★P2-8（S5 精审）：返回 false = 选将被**拒绝**（不 erase、不推进）。
//   方案书 8.11"非法返回 false，插件不 erase 并回 10021"。
//   修复前：①无返回值，调用方无从得知；②无日志；③调用方（0x1102 应答）仍回 0
//   ——客户端以为选将成功、实际没生效，是典型静默失败。
bool GameSession::dispatch_hero_pick(int seat, const std::string& hero_id) {
    if (engine_ == nullptr) return false;
    if (!engine_->inject_hero_pick(seat, hero_id)) {
        log_warn("session: hero pick rejected (seat=%d hero=%s)", seat, hero_id.c_str());
        return false;
    }
    hero_pick_pending_.erase(seat);
    if (hero_pick_pending_.empty()) on_all_hero_picked();
    return true;
}

void GameSession::on_all_hero_picked() {
    if (all_hero_picked_) return;      // ★幂等守护（P0-2）
    all_hero_picked_ = true;
    // engine 内部已完成：开局修正 → 三时机 → 发牌 → 首回合（事件经 listener 缓冲）
    hero_candidates_.clear();
    hero_pick_think_at_.clear();
    step_loop();
}

bool GameSession::dispatch_answer(int seat, const sgs::AnswerPayload& ans) {
    if (engine_ == nullptr) return false;
    if (!engine_->inject_answer(seat, ans)) {
        log_warn("session: answer rejected (seat=%d)", seat);
        return false;
    }
    step_loop();
    return true;
}

bool GameSession::is_internal_seat(int seat) const {
    if (seat < 0 || seat >= static_cast<int>(seats_.size())) return false;
    const Seat& s = seats_[static_cast<std::size_t>(seat)];
    return s.is_ai || s.trustee;   // 不需要网络应答，可随时由本层代答
}

// ★乱序容错：AI/托管座位的 Ask 不发网络包（8.9.2），由 tick 驱动；
//   若真人应答先到、而这类 Ask 恰好压在栈顶，必须先同步代答它们。
//   否则真人的合法应答会被 `top.seat != seat` 误判为 10024（S9 实测偶发）。
bool GameSession::resolve_internal_top() {
    if (engine_ == nullptr || pending_stack_.empty()) return false;
    const ActiveAsk top = pending_stack_.back();
    if (!is_internal_seat(top.seat)) return false;
    const sgs::AnswerPayload ans = tick_ai(top.seat, top.ctx);
    if (!dispatch_answer(top.seat, ans)) {
        const sgs::AnswerPayload fb = timeout_default_answer(top.ctx, engine_->state());
        if (!dispatch_answer(top.seat, fb)) {
            log_error("session: internal answer fallback rejected "
                      "(seat=%d ask_type=%d) — engine may be stuck",
                      top.seat, static_cast<int>(top.ctx.ask_type));
            return false;
        }
    }
    return true;
}

void GameSession::prune_queued_answers() {
    for (auto it = queued_answers_.begin(); it != queued_answers_.end();) {
        bool found = false;
        for (const ActiveAsk& a : pending_stack_) {
            if (a.seq == it->first) { found = true; break; }
        }
        if (found) ++it;
        else       it = queued_answers_.erase(it);
    }
}

// ★排队应答只在"轮到它成为栈顶"时注入，天然保持引擎的 LIFO 语义。
void GameSession::flush_queued_answers() {
    for (int guard = 0; guard < 16; ++guard) {
        if (queued_answers_.empty()) return;
        if (!alive_ || engine_ == nullptr || pending_stack_.empty()) {
            queued_answers_.clear();
            return;
        }
        prune_queued_answers();
        if (queued_answers_.empty()) return;
        const ActiveAsk top = pending_stack_.back();
        auto it = queued_answers_.find(top.seq);
        if (it == queued_answers_.end()) return;   // 栈顶不是排队中的 Ask
        const QueuedAnswer qa = it->second;
        queued_answers_.erase(it);
        if (qa.seat != top.seat) {
            log_warn("session: queued answer seat mismatch (ask_seq=%llu queued=%d top=%d)",
                     static_cast<unsigned long long>(top.seq), qa.seat, top.seat);
            continue;
        }
        if (!dispatch_answer(qa.seat, qa.payload)) {
            log_warn("session: queued answer rejected (seat=%d ask_seq=%llu), "
                     "fallback to timeout default",
                     qa.seat, static_cast<unsigned long long>(top.seq));
            const sgs::AnswerPayload fb = timeout_default_answer(top.ctx, engine_->state());
            if (!dispatch_answer(qa.seat, fb)) {
                log_error("session: queued fallback rejected (seat=%d ask_type=%d) "
                          "— engine may be stuck",
                          qa.seat, static_cast<int>(top.ctx.ask_type));
                return;
            }
            continue;
        }
        // 真人真实应答已到 → 清除超时托管（与 on_answer 同口径）
        if (qa.seat >= 0 && qa.seat < static_cast<int>(seats_.size()) &&
            seats_[static_cast<std::size_t>(qa.seat)].trustee) {
            seats_[static_cast<std::size_t>(qa.seat)].trustee = false;
            engine_->set_player_flag(qa.seat, false,
                                     seats_[static_cast<std::size_t>(qa.seat)].fled);
        }
    }
}
sgs::AnswerPayload GameSession::tick_ai(int seat, const sgs::AskContext& ctx) {
    // ★契约：纯决策，只返回 AnswerPayload；注入与推进由 on_tick() 负责（9.3）。
    if (engine_ == nullptr) return {};
    if (seat < 0 || seat >= static_cast<int>(seats_.size())) return {};
    const Seat& s = seats_[static_cast<std::size_t>(seat)];
    if (!s.is_ai && !s.trustee) return {};          // 防御：非 AI/托管不决策
    // ★视角状态（9.3）：AI 只拿到**自己座位可见**的信息，
    //   不直接把服务端全知状态喂给决策器——否则 AI 会"偷看"他人手牌，
    //   且决策轨迹无法与客户端对拍（view_for 把他人手牌替换为 raw=0 的占位牌）。
    const sgs::GameState view = engine_->state().view_for(seat);
    // ★AI 实例未就绪（权重/配合库加载失败等）→ 退化为 S5 简版 trustee_answer：
    //   行为与 S5 完全一致，对局照常推进，绝不因 AI 数据问题卡住对局（9.4 同口径）。
    //   ★S6 四轮精审修复：**必须传 engine_.get()**——缺了它，保守档内部的
    //     `sgs::Query` 拿不到引擎，需要引擎的 LegalityHook（【同疾】）被放行，
    //     返回的 Answer 会被引擎判非法 → rejected。同函数下面 ai_->tick(...) 传了
    //     引擎，只有这条"兜底的兜底"漏了。
    if (!ai_) {
        return sgs_plugin::trustee_answer(ctx, view, engine_.get());
    }
    // ★25ms 预算 / 三级降级 / C ABI 异常兜底全部封装在 AiSession 内，
    //   本函数因此**无需**再包 try/catch（AiSession::tick 保证不抛异常）。
    return ai_->tick(seat, s.trustee, view, ctx, engine_.get());
}

void GameSession::tick_hero_pick(int64_t now, int& ai_budget_remaining) {
    if (engine_ == nullptr) return;
    for (auto it = hero_pick_pending_.begin(); it != hero_pick_pending_.end();) {
        const int seat = it->first;
        const bool is_ai_or_trustee =
            (seat < static_cast<int>(seats_.size())) &&
            (seats_[static_cast<std::size_t>(seat)].is_ai || seats_[static_cast<std::size_t>(seat)].trustee);
        const bool timed_out = now >= (it->second.deadline_ms + kTickGraceMs);
        if (!is_ai_or_trustee && !timed_out) { ++it; continue; }
        const auto cit = hero_candidates_.find(seat);
        std::string pick;
        if (cit != hero_candidates_.end() && !cit->second.empty()) {
            if (is_ai_or_trustee) {
                const bool is_ai_seat = seats_[static_cast<std::size_t>(seat)].is_ai;
                if (is_ai_seat) {
                    // ★S6b（9.8）：**AI 座位**选将由 AiDecider::pick_hero() 决策
                    //   （返回 hero_id 字符串，与 dispatch_hero_pick(seat, hero_id) 同口径）。
                    //   ★失败/未初始化时 AiSession 内部回退候选首位（字典序稳定，B6）。
                    const sgs::GameState view = engine_->state().view_for(seat);
                    pick = ai_ ? ai_->pick_hero(seat, view, cit->second) : cit->second.front();
                } else {
                    // ★S6 三轮精审修复：**真人托管（trustee）座位**选将一律取候选首位，
                    //   与离线 sgs_sim 的 trustee 档**同口径**（sim_game.cpp 的
                    //   `use_trustee` 分支即取 `it->second.front()`）。
                    //   修复前在线层对 trustee 也调 pick_hero，导致
                    //   ①在线/离线行为不一致（离线压测结论对线上失效）；
                    //   ②与 9.6"trustee 档=保守档"及 9.8"S6a 线上行为与 S5 一致"相悖
                    //     （S5 时托管选将取首位）。
                    //   托管是"玩家不在场时的最小代打"，取首位（字典序稳定、可重现）
                    //   比替玩家挑一个"强将"更符合保守语义。
                    pick = cit->second.front();
                }
            } else {
                // 真人超时默认取候选首位（engine 下发前已按 hero_id 字典序排序 → 可重现，B6）
                pick = cit->second.front();
            }
        }
        // ★P2-9（S5 精审）：方案书 8.11"每拍最多 kAiDecisionsPerTick=2"。
        //   修复前仅在配额 >0 时递减，**配额耗尽仍继续处理全部 AI** ——
        //   8 人局单拍可能做 7 次选将决策，突破 50ms/拍的约束。
        if (is_ai_or_trustee) {
            if (ai_budget_remaining <= 0) { ++it; continue; }
            // ★2026-11-25：每个 AI/托管座位各自「想一想」2–3s（拟人化）。
            //   首次看到该座位时抽签并记录到期时刻，到期才真正做选将决策；
            //   按座位独立计时，3 个 AI 可在同一窗口内并行选完，而不是串行 9s。
            auto it_think = hero_pick_think_at_.find(seat);
            if (it_think == hero_pick_think_at_.end()) {
                it_think = hero_pick_think_at_.emplace(
                    seat, now + next_think_delay_ms(kAiHeroThinkMinMs, kAiHeroThinkMaxMs)).first;
            }
            if (now < it_think->second) { ++it; continue; }
            hero_pick_think_at_.erase(it_think);
            --ai_budget_remaining;
        }
        it = hero_pick_pending_.erase(it);
        if (!pick.empty()) {
            // ★P2-8：AI/托管走的是 inject_hero_pick 直调（不经 dispatch），
            //   失败时不 erase，由下一 tick 重试（不会卡死：候选池非空必成功）。
            if (!engine_->inject_hero_pick(seat, pick)) {
                log_warn("session: ai hero pick rejected (seat=%d hero=%s)",
                         seat, pick.c_str());
            }
            if (hero_pick_pending_.empty()) { on_all_hero_picked(); return; }
        }
    }
}

void GameSession::on_tick(int64_t now_ms) {
    if (!alive_ || engine_ == nullptr) return;
    const int64_t now = now_ms;                 // ★使用传入的 now_ms，不重复取钟

    // 1) 逃跑宽限巡检（per-seat，互不覆盖）
    bool fled_now = false;
    for (auto& s : seats_) {
        if (s.flee_deadline_ms != 0 && now >= s.flee_deadline_ms) {
            s.flee_deadline_ms = 0;
            s.fled = true;
            s.trustee = true;
            // ★B-STATE 同步：fled 必须进 PlayerState，否则 8.8 ⑤「全逃跑」判定
            //   读到的 fled 恒为 false，整局判定永远不会触发。
            if (engine_ != nullptr) engine_->set_player_flag(s.seat, true, true);
            log_warn("session: seat %d fled (grace expired)", s.seat);
            send_seat_state_push();     // ★P1-6：fled/trustee 变更必须广播
            fled_now = true;
        }
    }
    // ★P0-2（S5 精审）：8.8 第 5 点要求【全逃跑】判定口径达成后**立即结束对局**。
    //   修复前置位后既不 step_loop() 也无任何 judge 入口 —— 8 人局 7 人相继逃跑到
    //   第 7 人时，若剩余 1 名存活者不再产生伤害/死亡事件，对局**永不结束**。
    //   当前依赖"下一位玩家打人"才顺带触发判定，属**偶然正确**。
    if (fled_now && engine_ != nullptr) {
        engine_->reevaluate_game_over();
        if (engine_->game_over()) { end_game(); return; }
    }

    // ★S5.5 终局加速：没有任何真人仍在参与（全员 fled / 托管 / AI 座位）时，
    //   每拍 AI 决策配额提升——剩余对局无需等待真人，快速收敛到 GameOver。
    //   默认仍是 kAiDecisionsPerTick=2，避免正常对局里 AI 抢跑。
    bool any_human_active = false;
    for (const auto& s2h : seats_) {
        if (s2h.is_ai) continue;
        if (!s2h.trustee && !s2h.fled && s2h.flee_deadline_ms == 0) { any_human_active = true; break; }
    }
    int ai_budget_remaining = any_human_active ? kAiDecisionsPerTick : ai_idle_quota_;

    // 1.5) 选将期巡检（与结算主循环互斥）
    if (!hero_pick_pending_.empty()) {
        tick_hero_pick(now, ai_budget_remaining);
        return;
    }
    if (!start_push_sent_) return;

    // 2) 真人 Ask 超时巡检（deadline 为真判据 + 1 tick 宽限）
    while (!pending_stack_.empty()) {
        const ActiveAsk top = pending_stack_.back();
        if (top.seat < 0 || top.seat >= static_cast<int>(seats_.size())) break;
        if (seats_[static_cast<std::size_t>(top.seat)].is_ai ||
            seats_[static_cast<std::size_t>(top.seat)].trustee) break;   // AI 交步骤 3
        if (now < top.deadline_ms + kTickGraceMs) break;
        if (!run_timeout_default(top.seat, top.seq, top.ctx)) break;
        if (!alive_) return;
    }

    // 3) AI yield：栈顶是 AI/托管时按配额驱动（★不在 step_loop 内联答）
    //   ★2026-11-25 思考节拍：有真人在场时，每个 AI 决策之间 **1–3s 随机**（逐次抽签），
    //     与真人操作节奏一致；一次 tick 只放行**一个**决策，让
    //     「摸牌 → 出牌 → 响应」在客户端可见。全员 AI/托管时降到 80ms，避免收尾局拖慢。
    const int64_t ai_think_ms = any_human_active
        ? next_think_delay_ms(kAiThinkMinMs, kAiThinkMaxMs) : kAiIdleThinkMs;
    if (now < ai_think_until_ms_) return;
    while (!pending_stack_.empty() && ai_budget_remaining > 0) {
        const ActiveAsk top = pending_stack_.back();
        if (top.seat < 0 || top.seat >= static_cast<int>(seats_.size())) break;
        if (!seats_[static_cast<std::size_t>(top.seat)].is_ai &&
            !seats_[static_cast<std::size_t>(top.seat)].trustee) break;
        // ★S6b：AI 座位走 pve 档（四层决策），托管座位走 trustee 档（保守档）
        const sgs::AnswerPayload ans = tick_ai(top.seat, top.ctx);
        // ★兜底：AI/托管答案被拒**不得**导致对局永久冻结。
        //   dispatch_answer 失败时改用"不发动/不出牌"的超时默认语义重试一次；
        //   仍失败则记 ERROR（原先只有 WARN，黑盒"全程无 ERROR"反而查不到）。
        if (!dispatch_answer(top.seat, ans)) {
            const sgs::AnswerPayload fb = timeout_default_answer(top.ctx, engine_->state());
            if (!dispatch_answer(top.seat, fb))
                log_error("session: ai/trustee answer fallback rejected "
                          "(seat=%d ask_type=%d) — engine may be stuck",
                          top.seat, static_cast<int>(top.ctx.ask_type));
        }
        --ai_budget_remaining;
        if (!alive_) return;
        // ★一个思考节拍只做一个决策；下一拍若间隔已到再继续。
        ai_think_until_ms_ = now + ai_think_ms;
        flush_queued_answers();   // 已排队的真人应答仍要立刻生效
        return;
    }

    // 4) 乱序排队应答：若栈顶已轮到它，注入并继续推进
    //    （真人应答先于内层 AI/他人 Ask 到达时被暂存，见 on_answer）
    flush_queued_answers();
}

bool GameSession::run_timeout_default(int seat, uint64_t ask_seq, const sgs::AskContext& ctx) {
    if (pending_stack_.empty() || pending_stack_.back().seq != ask_seq) return false;  // seq 校验
    // 超时通知（8.9.1 AskTimeoutPush）
    {
        codec::AskTimeoutPush t;
        t.seq = ++seq_;
        t.ask_seq = ask_seq;
        std::vector<uint8_t> body;
        if (codec::encode_ask_timeout_push(t, &body))
            deliver_public(codec::make_push_frame(kMsgAskTimeoutPush, body));
    }
    const sgs::AnswerPayload ans = timeout_default_answer(ctx, engine_->state());
    dispatch_answer(seat, ans);
    // ★S5.5 P1-3：「出牌超时自动托管」——方案书 8.12 验收清单明文要求，
    //   修复前本函数只按 timeout_default 应答**一次**就返回，**从不置 trustee**。
    //   后果：挂机玩家并不是"托管"，只是"每次都超时"——每个 Ask 照等满 15~30s，
    //   8 人局一个挂机者就把对局拖到数分钟；这恰好是本阶段 Ask 加速要解决的
    //   反面（断线者 3s 接管，在线挂机者反而 30s/次）。
    //   行业标准（三国杀 Online / 炉石）一致做法即"超时即转托管"。
    //   置位后该座位交给步骤 3 的 AI yield 驱动；真实应答（on_answer）或重连清除。
    if (seat >= 0 && seat < static_cast<int>(seats_.size())) {
        seats_[static_cast<std::size_t>(seat)].trustee = true;
        if (engine_ != nullptr)
            engine_->set_player_flag(seat, true, seats_[static_cast<std::size_t>(seat)].fled);
        // ★P0-2：同"宽限到期"路径，置位后重评胜负（全员托管/逃跑时应立即结束）
        if (engine_ != nullptr) {
            engine_->reevaluate_game_over();
            if (engine_->game_over()) end_game();
        }
        send_seat_state_push();         // ★P1-6
        log_info("session: seat %d timeout -> auto trustee", seat);
    }
    return true;
}

// ---------------- 入站应答 ----------------

int32_t GameSession::on_answer(int32_t player_id, const codec::AnswerReq& req) {
    if (engine_ == nullptr || !alive_) return 10023;
    const int seat = seat_of_player(player_id);
    if (seat < 0) return 10024;
    // ★诊断：应答-栈顶对拍（定位 10021/10024 偶发拒绝：区分重复应答 / 顺序错位）
    {
        const bool empty = pending_stack_.empty();
        const ActiveAsk top = empty ? ActiveAsk{} : pending_stack_.back();
        log_info("session: on_answer pid=%d seat=%d ask_seq=%llu stack=%zu top(seat=%d seq=%llu type=%d) hero_pending=%zu trustee=%d",
                 player_id, seat, static_cast<unsigned long long>(req.ask_seq),
                 pending_stack_.size(), empty ? -1 : top.seat,
                 empty ? 0ULL : static_cast<unsigned long long>(top.seq),
                 empty ? -1 : static_cast<int>(top.ctx.ask_type),
                 hero_pick_pending_.size(),
                 seat < static_cast<int>(seats_.size())
                     ? static_cast<int>(seats_[static_cast<std::size_t>(seat)].trustee) : -1);
    }

    // 选将期：Answer 字段为 chosen_indices（下标对应 hero_candidates，已排序）
    if (!hero_pick_pending_.empty()) {
        const auto pit = hero_pick_pending_.find(seat);
        if (pit == hero_pick_pending_.end()) return 10021;
        const auto cit = hero_candidates_.find(seat);
        if (cit == hero_candidates_.end() || cit->second.empty()) return 10021;
        if (req.chosen_indices.empty()) return 10021;
        const uint32_t idx = req.chosen_indices.front();
        if (idx >= cit->second.size()) return 10021;
        // ★P2-8：失败必须回 10021（此前恒回 0，客户端以为成功）
        if (!dispatch_hero_pick(seat, cit->second[static_cast<std::size_t>(idx)]))
            return 10021;
        return 0;
    }

    if (pending_stack_.empty()) return 10021;

    sgs::AnswerPayload ans;
    ans.chosen_indices = req.chosen_indices;
    for (const auto& c : req.chosen_cards) ans.chosen_cards.push_back(sgs::CardId{c.id});
    ans.chosen_targets = req.chosen_targets;
    ans.chosen_skill = req.chosen_skill;   // ★S5.4 转化技归属

    // ★乱序容错（S9 实测偶发 10024 的根因）：
    //   引擎可能在**同一次 step()** 内先压入真人外层 Ask、再压入内层 Ask
    //   （典型：弃牌后触发技能询问 + 濒死求桃）。网络应答只需几毫秒，
    //   而 AI/托管的内层 Ask 默认要等下一拍 ticker（200ms）才被代答——
    //   这个窗口里真人应答到达时 `pending_stack_.back()` 是内层 Ask，
    //   旧实现直接按 `top.seat != seat` 回 10024，合法应答被丢弃。
    //   处理：① 内层是 AI/托管 → 立即同步代答（它们无需网络往返）；
    //         ② 内层是另一位真人 → 本应答按 ask_seq 入队，
    //            等内层答完、本 Ask 成为栈顶时由 flush_queued_answers() 注入。
    bool drained = false;
    for (int guard = 0; guard < 16; ++guard) {
        if (!alive_) return 10023;
        if (pending_stack_.empty()) return drained ? 0 : 10021;
        const ActiveAsk& top = pending_stack_.back();
        if (top.seq == req.ask_seq) {
            if (top.seat != seat) return 10024;      // 非本人座位
            break;
        }
        bool found = false;
        for (const ActiveAsk& a : pending_stack_) {
            if (a.seq == req.ask_seq) { found = true; break; }
        }
        if (!found) {
            // 内层代答过程中本 Ask 已被引擎结算/取消 → 应答无需再注入
            prune_queued_answers();
            return drained ? 0 : 10021;
        }
        if (!is_internal_seat(top.seat)) {
            queued_answers_[req.ask_seq] = QueuedAnswer{seat, ans};
            log_info("session: answer queued (seat=%d ask_seq=%llu) "
                     "behind human top (seat=%d seq=%llu)",
                     seat, static_cast<unsigned long long>(req.ask_seq),
                     top.seat, static_cast<unsigned long long>(top.seq));
            return 0;
        }
        if (!resolve_internal_top()) return 10021;
        drained = true;
    }
    if (pending_stack_.empty()) return drained ? 0 : 10021;
    if (pending_stack_.back().seq != req.ask_seq) return 10021;   // guard 用尽
    if (pending_stack_.back().seat != seat) return 10024;

    if (!engine_->inject_answer(seat, ans)) return 10021;
    // ★S5.5 P1-3 配套：收到玩家**真实应答** → 清除"超时自动托管"。
    //   不清除的话，玩家明明已回来操作，座位仍被判定为托管由 AI 驱动，
    //   后续 Ask 不再等他而由 trustee_answer 直接代答。
    //   （玩家若主动 0x1204 置托管则不会走到这里：托管座位由 AI 驱动，不发应答。）
    if (seats_[static_cast<std::size_t>(seat)].trustee) {
        seats_[static_cast<std::size_t>(seat)].trustee = false;
        engine_->set_player_flag(seat, false, seats_[static_cast<std::size_t>(seat)].fled);
    }
    step_loop();
    // 本应答可能让此前排队的其他真人应答轮到栈顶
    flush_queued_answers();
    return 0;
}

int32_t GameSession::set_trustee(int32_t player_id, bool enter) {
    if (engine_ == nullptr || !alive_) return 10023;
    const int seat = seat_of_player(player_id);
    if (seat < 0) return 10024;
    seats_[static_cast<std::size_t>(seat)].trustee = enter;
    if (engine_ != nullptr)
        engine_->set_player_flag(seat, enter, seats_[static_cast<std::size_t>(seat)].fled);
    // ★P0-2：置位后重评胜负
    if (engine_ != nullptr) {
        engine_->reevaluate_game_over();
        if (engine_->game_over()) end_game();
    }
    send_seat_state_push();             // ★P1-6
    log_info("session: seat %d trustee=%d", seat, enter ? 1 : 0);
    return 0;
}

int32_t GameSession::debug_set_hero(int32_t player_id, const std::string& hero_id) {
    if (engine_ == nullptr || !alive_) return 10023;
    const int seat = seat_of_player(player_id);
    if (seat < 0) return 10024;
    if (hero_id.empty()) return 10026;
    if (sgs::hero_def(hero_id) == nullptr) return 10026;
    const auto pit = hero_pick_pending_.find(seat);
    if (pit == hero_pick_pending_.end()) return 10025;      // 已过选将期
    const auto cit = hero_candidates_.find(seat);
    if (cit == hero_candidates_.end() ||
        std::find(cit->second.begin(), cit->second.end(), hero_id) == cit->second.end())
        return 10026;                                        // 不在该座位候选池
    // ★P2-8：失败回 10026（与上方"不在候选池"同码，便于调用方统一处理）
    if (!dispatch_hero_pick(seat, hero_id)) return 10026;
    return 0;
}

// ★S5.5 P2-1：`GameSession::debug_set_seed()` 恒返回 10025 且**全工程零调用点**
//   （0x120C 写的是 RoomCtx::pending_debug_seed_，不走会话），是误导性死接口——
//   保留会让人以为存在"经会话改种子"的第二条路径。已删除（声明同步移除）。

void GameSession::on_disconnect(int32_t player_id) {
    const int seat = seat_of_player(player_id);
    if (seat < 0) return;
    seats_[static_cast<std::size_t>(seat)].trustee = true;                 // B11：立即托管
    seats_[static_cast<std::size_t>(seat)].flee_deadline_ms = now_mono_ms() + flee_grace_ms_;
    // ★S5.5（8.12 第 5 条「逃跑者 Ask 加速超时生效」）：断线瞬间把该座位**已挂着**
    //   的 Ask 的 deadline 提前到 flee_accel（而非原 15~30s），让超时代答尽快发生。
    //   修复前：玩家一断线，他身上那个 Ask 要等满原超时才由 trustee 接管，
    //   8 人局里相继断线会把对局拖到数分钟。
    {
        const int64_t accel_at = now_mono_ms() + flee_accel_ms_;
        for (auto& aa : pending_stack_) {
            if (aa.seat == seat && aa.deadline_ms > accel_at) aa.deadline_ms = accel_at;
        }
    }
    // ★B-STATE：Seat 只是镜像，必须同步回写 PlayerState，否则快照里 trustee 恒 false
    if (engine_ != nullptr) engine_->set_player_flag(seat, true, seats_[static_cast<std::size_t>(seat)].fled);
    send_seat_state_push();             // ★P1-6：断线状态必须下发
    log_warn("session: seat %d disconnected -> trustee (flee grace %lld ms)",
             seat, static_cast<long long>(flee_grace_ms_));
}

bool GameSession::is_player_dead(int32_t player_id) const {
    const int seat = seat_of_player(player_id);
    if (seat < 0 || engine_ == nullptr) return true;      // 不在本会话 → 按"放行"处理
    const sgs::PlayerState* ps = engine_->state().player(seat);
    return (ps == nullptr) || !ps->alive;
}

// ★S5.5 P2-4：这两个入口函数体**完全相同**（都转调 on_leave_request），
//   由后者按 `is_player_dead()` 在内部实际分派（存活→逃跑判负 / 阵亡→放行）。
//   它们只是**语义入口**，便于调用方表达意图；调用方已先查存活再分派，行为正确。
//   特此注明，避免后人误以为 mark_fled 无条件判负（给已阵亡者调它走的是放行分支）。
void GameSession::mark_fled(int32_t player_id) { on_leave_request(player_id); }
void GameSession::fill_flee_deadlines(std::unordered_map<int32_t, int64_t>* out) const {
    if (out == nullptr) return;
    out->clear();
    for (const Seat& s : seats_) {
        // AI 座位没有真实玩家、也不会掉线；已判逃跑的座位不再倒计时（8.10）。
        if (s.is_ai || s.player_id <= 0) continue;
        if (s.flee_deadline_ms == 0) continue;
        (*out)[static_cast<int32_t>(s.player_id)] = s.flee_deadline_ms;
    }
}

void GameSession::mark_left_after_death(int32_t player_id) { on_leave_request(player_id); }

bool GameSession::on_leave_request(int32_t player_id) {
    const int seat = seat_of_player(player_id);
    if (seat < 0 || engine_ == nullptr) return true;      // 不在本会话 → 放行（不拦无关玩家）
    const sgs::PlayerState* ps = engine_->state().player(seat);
    const bool dead = (ps == nullptr) || !ps->alive;
    if (dead) {
        // 阵亡玩家放行：框架移除座位，标记 left_after_death（8.10）
        seats_[static_cast<std::size_t>(seat)].fled = false;
        engine_->set_left_after_death(seat, true);
        log_info("session: seat %d left after death (allowed)", seat);
        return true;
    }
    // 存活玩家离开 → 按逃跑处理，**不等宽限**（8.10：立即判逃跑）
    seats_[static_cast<std::size_t>(seat)].flee_deadline_ms = 0;
    seats_[static_cast<std::size_t>(seat)].fled = true;
    seats_[static_cast<std::size_t>(seat)].trustee = true;
    engine_->set_player_flag(seat, true, true);
    // ★P0-2：存活离开即判逃跑，须立即重评（8.8⑤「立即结束对局」）
    engine_->reevaluate_game_over();
    send_seat_state_push();             // ★P1-6
    if (engine_->game_over()) end_game();
    log_warn("session: seat %d fled (leave while alive, in game)", seat);
    return false;                                          // 拦截：不走框架移除
}

void GameSession::on_reconnect(int32_t player_id) {
    const int seat = seat_of_player(player_id);
    if (seat < 0 || engine_ == nullptr) return;
    if (seat < static_cast<int>(seats_.size())) {
        seats_[static_cast<std::size_t>(seat)].flee_deadline_ms = 0;
        seats_[static_cast<std::size_t>(seat)].trustee = false;
        // ★S5.5 P1-4：修复前第三个实参写死 `false`，把权威态里的 PlayerState.fled
        //   也清掉了 —— 而 Seat.fled 仍为 true（逃跑判负已成立），形成双源不一致。
        //   快照读 PlayerState、fp **纳入 fled**、8.8⑤ 全逃跑判定 judge_all_fled()
        //   读的也是 PlayerState.fled，于是"逃跑者重连后逃跑记账消失"。
        //   对照 on_disconnect / set_trustee / 宽限到期三处均正确传 seats_[seat].fled
        //   保持原值，此处与之统一：重连只清托管与宽限，**不清逃跑记账**。
        if (engine_ != nullptr)
            engine_->set_player_flag(seat, false, seats_[static_cast<std::size_t>(seat)].fled);
    }
    codec::SnapshotPush snap = build_snapshot(seat);
    std::vector<uint8_t> body;
    if (!codec::encode_snapshot_push(snap, &body)) return;
    deliver_to_seat(seat, codec::make_push_frame(kMsgSnapshotPush, body));
}

codec::SnapshotPush GameSession::build_snapshot(int seat) const {
    codec::SnapshotPush s;
    if (engine_ == nullptr) return s;
    s.seq = seq_;                     // = next_seq - 1
    s.next_seq = seq_ + 1;
    s.start.seq = 0;
    s.start.room_id = room_id_;
    s.start.mode_key = mode_key_;
    s.start.lord_seat = static_cast<uint32_t>(engine_->state().data_.lord_seat);
    s.start.seat_count = static_cast<int>(seats_.size());
    s.start.next_seq = seq_ + 1;
    s.start.sgs_core_version = SGS_CORE_VERSION;
    s.start.sgs_protocol_version = SGS_PROTOCOL_VERSION;
    s.start.session_id = session_id_;
    const int n = static_cast<int>(seats_.size());
    for (int i = 0; i < n; ++i) s.public_info.push_back(build_public_info(i, seat));
    s.self = build_self_info(seat);
    s.recent_events = recent_events_;
    if (!pending_stack_.empty() && pending_stack_.back().seat == seat) {
        s.has_pending_ask = true;
        s.pending_ask.ask_seq = pending_stack_.back().seq;
        s.pending_ask.ask_type = static_cast<uint32_t>(pending_stack_.back().ctx.ask_type);
        s.pending_ask.decider_seat = seat;
        s.pending_ask.timeout_ms = pending_stack_.back().ctx.timeout_ms;
    }
    // per-viewer fingerprint（8.2 A-2）
    const auto fp = engine_->state().fingerprint_for(seat);
    s.state_fp.assign(fp.begin(), fp.end());
    return s;
}

void GameSession::end_game() {
    if (!alive_) return;
    alive_ = false;
    if (engine_ == nullptr) return;
    // ★P1-5（S5 精审 / 方案书 8.11 B13）：两支共用 cancel_all_asks，且必须在
    //   pve_mode() 判断**之前**调用（普通场/PVE 都执行），清理引擎与会话两端的
    //   残留 Ask。修复前完全没有清理，终局后 pending_stack_ 成为悬挂状态。
    engine_->cancel_all_asks();
    pending_stack_.clear();
    queued_answers_.clear();
    const uint32_t side = static_cast<uint32_t>(engine_->winner_side());
    codec::GameOverPush g;
    g.seq = ++seq_;
    g.winner_side = (side == 255) ? 3u : side;
    const int n = static_cast<int>(seats_.size());

    // ---- S7：积分 delta（★纯计算，可在 room strand 跑）----
    //   ★模式串不在本文件出现（8.6.2 CI 红线）：由 rules_for_mode() 内部匹配。
    const ScoreRuleSet& rules = rules_for_mode(mode_key_, pve_mode());
    std::vector<ScoreSeatInput> sinputs;
    sinputs.reserve(seats_.size());
    for (int i = 0; i < n; ++i) {
        ScoreSeatInput si;
        si.seat      = i;
        si.player_id = static_cast<int32_t>(seats_[static_cast<std::size_t>(i)].player_id);
        si.is_ai     = seats_[static_cast<std::size_t>(i)].is_ai;
        const sgs::PlayerState* ps0 = engine_->state().player(i);
        si.role = (ps0 != nullptr) ? static_cast<uint8_t>(ps0->role) : static_cast<uint8_t>(255);
        si.fled = (ps0 != nullptr) ? ps0->fled : false;
        sinputs.push_back(si);
    }
    const std::vector<ScoreSeatResult> sres =
        compute_deltas(rules, static_cast<uint8_t>(engine_->winner_side()), sinputs);

    for (int i = 0; i < n; ++i) {
        codec::SeatResult r;
        r.seat = i;
        const sgs::PlayerState* ps = engine_->state().player(i);
        r.role = (ps != nullptr) ? static_cast<uint32_t>(ps->role) : 255u;
        r.fled = (ps != nullptr) ? ps->fled : false;
        if (static_cast<std::size_t>(i) < sres.size()) {
            r.score_delta = sres[static_cast<std::size_t>(i)].delta;
        }
        g.results.push_back(r);
    }
    std::vector<uint8_t> body;
    if (codec::encode_game_over_push(g, &body))
        deliver_public(codec::make_push_frame(kMsgGameOverPush, body));
    // ---- S7：把"读写榜单"投递到 global strand 延迟队列 ----
    //   ★getScore / updateScore 全是 global strand only，room strand 禁止直调。
    //   ★"读旧分→算新分→写入"三步必须整体在 global 侧完成，故此处只带 delta，
    //     不在 room 侧算 new_score（方案书 10.1 顺序约束）。
    //   AI 座位与 PVE 的 delta 恒为 0，下面的循环会自然跳过（不调任何榜单 API）。
    const std::string board = config().leaderboard.board_name;
    for (const auto& sr : sres) {
        if (!sr.counted) continue;   // AI / PVE / 身份未知 → 不打扰榜单、不计战绩
        // ★B-2：delta==0（平局/未结束）**只计战绩，不动榜单**。
        //   若仍执行 remove+updateScore(0)，会把打过平局的新玩家以 0 分写进榜单
        //   （平局本意是"无人加减分"，不该产生入榜副作用），
        //   还会 bump_version 让全体客户端缓存无谓失效。
        const bool writes = (sr.delta != 0);
        if (!writes && !sr.counted) continue;
        // ★lambda 一律**按值捕获**：任务执行时本会话可能已销毁。
        const int32_t pid    = sr.player_id;
        const int32_t delta  = sr.delta;
        const bool    ctd    = sr.counted;
        const uint8_t role   = (static_cast<std::size_t>(sr.seat) < sinputs.size())
                                   ? sinputs[static_cast<std::size_t>(sr.seat)].role : 255;
        const bool    win    = sr.win;
        const bool    fled   = (static_cast<std::size_t>(sr.seat) < sinputs.size())
                                   ? sinputs[static_cast<std::size_t>(sr.seat)].fled : false;
        const std::string bname = board;
        const int32_t fl = rules.floor;
        global_task_queue().post([bname, pid, delta, fl, ctd, role, win, fled, writes]() {
            if (pid <= 0) return;                       // AI 虚拟座位无 playerId
            if (writes) {
                apply_score(bname.c_str(), pid, delta, fl);
            }
            if (ctd) record_stats(pid, role, win, fled); // 战绩仅真实玩家对局
            if (writes) lb::bump_version();              // 榜单真的变了才让 etag 前进
        });
    }

    log_info("session: game over (room=%d side=%u, scored=%zu)",
             room_id_, g.winner_side, sres.size());
    // ★kRoom：调 SDK endGame 回到 PREPARING（触发框架 onGameEnd），
    //   防止 GameOverPush 之后房间卡在 PLAYING。
    //   PVE 无框架房间：由 PVE ticker 检测到 !alive() 后排定延迟回收。
    if (key_.kind == SessionKey::kRoom && g_api_ != nullptr && g_api_->endGame != nullptr) {
        g_api_->endGame(room_id_, nullptr, 0);
    }
}

}  // namespace sgs_plugin
