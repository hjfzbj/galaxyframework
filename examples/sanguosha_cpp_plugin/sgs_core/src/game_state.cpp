// sgs_core/src/game_state.cpp —— 状态应用与指纹（方案书 8.2 A-2 / A4）
//
// ★fp 白名单式逐字段列举（禁止整块序列化结构体）：新增 PlayerState 字段时
//   必须在此显式声明"纳入 / 不纳入"，否则双端旧版本 fp 静默漂移。
// ★不纳入 fp：online / trustee / left_after_death（连接态/会话态，变更时机由
//   网络层决定，无法保证每次变更都有对应推送 → 纳入必致无限重连）。
//   fled **纳入**（参与胜负判定与结算，是真正的游戏状态）。
#include "sgs/game_state.h"

#include <algorithm>

// ★不要直接 include "sha256/sha256.h"：上游头无 extern "C" 保护，
//   从 C++ 包含会导致名字修饰不匹配（链接期 undefined reference）。
//   统一走适配头（说明见 sgs/sha256.h）。
#include "sgs/sha256.h"

namespace sgs {
namespace {

void put_i32(std::vector<uint8_t>& b, int32_t v) {
    const uint32_t u = static_cast<uint32_t>(v);
    b.push_back(static_cast<uint8_t>(u & 0xFF));
    b.push_back(static_cast<uint8_t>((u >> 8) & 0xFF));
    b.push_back(static_cast<uint8_t>((u >> 16) & 0xFF));
    b.push_back(static_cast<uint8_t>((u >> 24) & 0xFF));
}
void put_u64(std::vector<uint8_t>& b, uint64_t v) {
    for (int i = 0; i < 8; ++i) b.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFF));
}
void put_i8(std::vector<uint8_t>& b, int v) { b.push_back(static_cast<uint8_t>(v & 0xFF)); }
void put_cards(std::vector<uint8_t>& b, const std::vector<CardId>& v) {
    put_i32(b, static_cast<int32_t>(v.size()));
    for (const auto& c : v) put_i32(b, static_cast<int32_t>(c.raw));
}

// ★P0-4：字符串入 fp 必须先写长度再写字节——否则 "ab"+"c" 与 "a"+"bc"
//   会算出同一个指纹（长度不参与哈希会引入碰撞）。
void put_str(std::vector<uint8_t>& b, const std::string& s) {
    put_i32(b, static_cast<int32_t>(s.size()));
    for (unsigned char ch : s) b.push_back(static_cast<uint8_t>(ch));
}

std::array<uint8_t, 32> sha256_of(const std::vector<uint8_t>& b) {
    std::array<uint8_t, 32> out{};
    BYTE hash[SHA256_BLOCK_SIZE];
    SHA256_CTX ctx;
    sha256_init(&ctx);
    if (!b.empty()) sha256_update(&ctx, b.data(), b.size());
    sha256_final(&ctx, hash);
    for (int i = 0; i < 32; ++i) out[static_cast<std::size_t>(i)] = hash[i];
    return out;
}

}  // namespace

PlayerState* GameState::player(int seat) {
    if (seat < 0 || seat >= static_cast<int>(data_.players.size())) return nullptr;
    return &data_.players[static_cast<std::size_t>(seat)];
}
const PlayerState* GameState::player(int seat) const {
    if (seat < 0 || seat >= static_cast<int>(data_.players.size())) return nullptr;
    return &data_.players[static_cast<std::size_t>(seat)];
}
int GameState::alive_count() const {
    int n = 0;
    for (const auto& p : data_.players) if (p.alive) ++n;
    return n;
}

// ★P1-6（S5 精审）：客户端镜像四件套之 ①——对局开始。
//   与 apply_event 一样是**纯函数**（无 RNG / 无 I/O），服务端与客户端共用，
//   保证 fp 校验有意义。此前这三个方法连同入参 POD 全部缺失。
void GameState::apply_start(const GameStartInfo& info) {
    if (info.seat_count > 0) data_.seat_count = info.seat_count;
    data_.lord_seat = info.lord_seat;
    if (static_cast<int>(data_.players.size()) != info.seat_count && info.seat_count > 0)
        data_.players.resize(static_cast<std::size_t>(info.seat_count));
    for (const auto& sp : info.seats) apply_seat_state(sp);
}

// ★P1-6 之 ②：断线重连全量快照。整块覆盖（不是增量），因为是**重新对齐**。
void GameState::apply_snapshot(const SnapshotInfo& snap) {
    if (snap.seat_count > 0) data_.seat_count = snap.seat_count;
    data_.lord_seat     = snap.lord_seat;
    data_.round_no      = snap.round_no;
    data_.current_seat  = snap.current_seat;
    data_.current_phase = static_cast<Phase>(snap.current_phase);
    if (snap.seat_count > 0) data_.players.resize(static_cast<std::size_t>(snap.seat_count));
    for (const auto& sp : snap.seats) apply_seat_state(sp);
    // 本人手牌：仅 self_seat 有效；其余座位的手牌**不**由快照下发（8.9.4 视角规则）
    if (snap.self_seat >= 0) {
        if (PlayerState* me = player(snap.self_seat)) me->hand = snap.self_hand;
    }
}

// ★P1-6 之 ③：单座位状态校正（SeatStatePush）。fled / trustee 等"非事件"的
//   状态变更必须走这一通道，否则客户端看不到托管/逃跑/断线（此前 0x1108 无任何发送点）。
void GameState::apply_seat_state(const PlayerPublicInfo& p) {
    PlayerState* ps = player(p.seat);
    if (ps == nullptr) return;                       // 座位不存在 → 忽略（不崩溃）
    ps->seat           = p.seat;                     // apply_start 扩容后默认全 0 → 必须回填
    ps->player_id      = p.player_id;
    ps->nickname       = p.nickname;
    ps->is_ai          = p.is_ai;
    ps->online         = p.online;
    ps->left_after_death = p.left_after_death;
    ps->hand_count     = p.hand_count;
    ps->hero_ids[0]    = p.hero_id;
    ps->hero_ids[1]    = p.hero_id_2;
    ps->kingdom        = static_cast<Kingdom>(p.kingdom);
    ps->hp             = p.hp;
    ps->max_hp         = p.max_hp;
    ps->armor          = p.armor;
    ps->role_revealed  = p.role_revealed;
    if (p.role != 255 || p.role_revealed) ps->role = static_cast<RoleId>(p.role);
    ps->alive          = p.alive;
    ps->flipped        = p.flipped;
    ps->chained        = p.chained;
    ps->fled           = p.fled;
    ps->judge_area     = p.judge_area;
    // ★equips 是扁平化下发：按 slot 顺序回填装备槽（空则清空）
    for (auto& slot : ps->equip_slots) slot.clear();
    if (!p.equips.empty()) {
        // ★equip_slots 是 `std::vector<CardId>[5]`（**C 数组**），没有 .size()；
        //   修复前误写 ps->equip_slots.size() → 编译不过。用常量 5（槽位数）。
        for (std::size_t i = 0; i < p.equips.size() && i < 5; ++i)
            ps->equip_slots[i].push_back(p.equips[i]);
    }
}

void GameState::apply_event(const GameEvent& evt) {
    // 纯函数式应用（无 RNG、无 I/O）：同一输入序列必然得到同一视角状态。
    switch (evt.type) {
        case EventType::MoveCards: {
            // 三区张数同步（客户端看不到牌 id，只跟张数）
            auto pop = [&](CardArea a, int n) {
                std::vector<CardId>* v = nullptr;
                if (a == CardArea::DECK) v = &data_.deck_pile;
                else if (a == CardArea::DISCARD) v = &data_.discard_pile;
                else if (a == CardArea::PROCESSING) v = &data_.processing_area;
                if (v == nullptr) return;
                for (int i = 0; i < n && !v->empty(); ++i) v->pop_back();
            };
            auto push_count = [&](CardArea a, int n) {
                if (a == CardArea::DECK) data_.deck_pile.resize(data_.deck_pile.size() + static_cast<std::size_t>(n));
                else if (a == CardArea::DISCARD) data_.discard_pile.resize(data_.discard_pile.size() + static_cast<std::size_t>(n));
                else if (a == CardArea::PROCESSING) data_.processing_area.resize(data_.processing_area.size() + static_cast<std::size_t>(n));
            };
            pop(evt.from_area, evt.count);
            push_count(evt.to_area, evt.count);
            // ★S9 修复（装备区镜像）：服务端所有"离开装备区"的路径都只发
            //   MoveCards(from=EQUIP) —— 换装（engine.cpp:1143）、【顺手牵羊】/
            //   【反馈】（api_steal_equip / api_steal_any_specified）、阵亡弃装
            //   （on_death）。本分支此前只跟 DECK/DISCARD/PROCESSING 三个计数器，
            //   装备区既不删也不加 → 客户端装备槽只增不减（实测 5 槽里 eq=10），
            //   而 equip_slots 纳入 fingerprint_for → 重连 fp 校验必失败；
            //   Query::distance 还会把重复的 +1 马叠加，导致距离/【杀】目标判定
            //   整体偏移（AskPush.options 一致性假警）。按牌 id 精确摘除。
            if (evt.from_area == CardArea::EQUIP && evt.card.raw != 0) {
                if (PlayerState* p = player(evt.seat)) {
                    for (auto& slot : p->equip_slots) {
                        auto it = std::find_if(
                            slot.begin(), slot.end(),
                            [&](const CardId& x) { return x.raw == evt.card.raw; });
                        if (it != slot.end()) { slot.erase(it); break; }
                    }
                }
            }
            // 手牌张数提示（不进 fp）：仅用于 UI 显示他人手牌数。
            // ★S9（8.9.4）：owner 可见的实体牌同步进手牌镜像。
            //   服务端 filter_event_for 已按视角裁剪：到达此处的 card/cards
            //   都是"本视角可见"的（自己摸到的、自己失去的、得到/给出的）。
            //   修复前只维护 hand_count，GameState 的 hand 恒为初始手牌 →
            //   重连快照比对（fp 含 self.hand）与回放校验都缺牌。
            if (evt.from_area == CardArea::HAND) {
                if (PlayerState* p = player(evt.seat)) {
                    auto drop = [&](uint32_t raw) {
                        if (raw == 0) return;
                        auto it = std::find_if(p->hand.begin(), p->hand.end(),
                                               [&](const CardId& x) { return x.raw == raw; });
                        if (it != p->hand.end()) p->hand.erase(it);
                    };
                    drop(evt.card.raw);
                    for (const CardId& c : evt.cards) drop(c.raw);
                    p->hand_count = std::max(0, p->hand_count - evt.count);
                }
            }
            if (evt.to_area == CardArea::HAND) {
                if (PlayerState* p = player(evt.target_seat)) {
                    auto add = [&](const CardId& c) {
                        if (c.raw == 0) return;
                        const bool has = std::any_of(
                            p->hand.begin(), p->hand.end(),
                            [&](const CardId& x) { return x.raw == c.raw; });
                        if (!has) p->hand.push_back(c);
                    };
                    add(evt.card);
                    for (const CardId& c : evt.cards) add(c);
                    p->hand_count += evt.count;
                }
            }
            // ★S9 修复（判定区镜像）：延时锦囊置入/离开判定区，服务端只发
            //   MoveCards(from/to=JUDGE) —— 本分支此前完全忽略，客户端
            //   judge_area 恒空（与服务端 jd=1 实测不符），Snapshots 的
            //   judge_area 由 apply_seat_state 回填后又被后续事件清不掉 →
            //   重连 fp 漂移。判定区是公开区，牌 id 始终可见。
            if (evt.to_area == CardArea::JUDGE && evt.card.raw != 0) {
                // to_seat 缺省(-1)时回退到移动主体：旧事件的兼容兜底。
                const int dst = evt.target_seat >= 0 ? evt.target_seat : evt.seat;
                if (PlayerState* p = player(dst)) {
                    const bool has = std::any_of(
                        p->judge_area.begin(), p->judge_area.end(),
                        [&](const CardId& x) { return x.raw == evt.card.raw; });
                    if (!has) p->judge_area.push_back(evt.card);
                }
            }
            if (evt.from_area == CardArea::JUDGE && evt.card.raw != 0) {
                if (PlayerState* p = player(evt.seat)) {
                    auto it = std::find_if(
                        p->judge_area.begin(), p->judge_area.end(),
                        [&](const CardId& x) { return x.raw == evt.card.raw; });
                    if (it != p->judge_area.end()) p->judge_area.erase(it);
                }
            }
            break;
        }
        case EventType::Damage: {
            // ★Damage 是**通知事件**，不扣血：扣减体力的唯一写入点是 ReduceHp
            //   （见下方）。修复前此处也 `hp -= value`，而服务端 reduce_hp() 又
            //   直接扣一次 → 每次伤害被扣**两遍**（S5.3 复核发现，实测 hp 可到 −6，
            //   对局 33 拍就结束）。客户端镜像靠 ReduceHp 同步 hp。
            (void)evt;
            break;
        }
        case EventType::ReduceHp: {
            // ★体力扣减的唯一权威写入点（服务端 reduce_hp() 已改为只发事件）
            PlayerState* p = player(evt.seat);
            if (p != nullptr) p->hp -= evt.value;
            break;
        }
        case EventType::RecoverHp: {
            PlayerState* p = player(evt.seat);
            if (p != nullptr && p->hp + evt.value <= p->max_hp) p->hp += evt.value;
            break;
        }
        case EventType::Death: {
            PlayerState* p = player(evt.seat);
            // ★P0-3（S5 精审）：阵亡**亮身份**必须在客户端镜像侧同步。
            //   修复前只置 alive/hp，role_revealed 恒 false —— 而 fp 纳入
            //   `role_revealed ? role : 255`，服务端阵亡后是真实 role、客户端恒 255
            //   → fp 漂移，重连校验必然失败且无 ERROR 日志。
            if (p != nullptr) {
                p->alive = false; p->hp = 0;
                p->role_revealed = true;
                if (evt.role != RoleId::UNKNOWN) p->role = evt.role;
            }
            break;
        }
        case EventType::PhaseChange:
            data_.current_phase = static_cast<Phase>(evt.value);
            break;
        case EventType::TurnChange:
            data_.current_seat = evt.seat;
            break;
        case EventType::RoundChange:
            data_.round_no = evt.value;
            break;
        case EventType::Equip: {
            // ★S9 修复：换装是"**替换**"语义，不是"追加"。服务端 equip_card()
            //   先 clear 同槽再放入（engine.cpp:1131-1134）；此处的旧实现只
            //   push_back，于是客户端同一槽会累积 2 张以上装备，装备区纳入
            //   fingerprint_for → 重连 fp 必漂移，且 Query 距离被重复坐骑污染。
            //   以 Equip 事件为槽内容的**权威快照**（先清后放）可同时覆盖
            //   "收到过旧装备 MoveCards"与"错过"两种情况。
            PlayerState* p = player(evt.seat);
            if (p != nullptr) {
                const int slot = evt.value;
                if (slot >= 0 && slot < 5) {
                    p->equip_slots[slot].clear();
                    if (evt.card.raw != 0) p->equip_slots[slot].push_back(evt.card);
                }
            }
            break;
        }
        // ★S5.3：翻面/横置必须可被增量应用——客户端靠 EventPush 镜像状态，
        //   若 apply_event 不处理这两个事件，客户端的 flipped/chained 会与服务端
        //   不一致（且 fingerprint 已纳入这两项 → 重连校验必然失败）。
        //   ★与 B16 配合：先写入状态再触发 FlipAfter / ChainAfter 时机回调，
        //     回调内读到的才是新值。
        case EventType::Flip: {
            PlayerState* p = player(evt.seat);
            if (p != nullptr) p->flipped = (evt.value != 0);
            break;
        }
        case EventType::Chains: {
            PlayerState* p = player(evt.seat);
            if (p != nullptr) p->chained = (evt.value != 0);
            break;
        }
        default:
            break;
    }
    ++data_.next_seq;
}

std::array<uint8_t, 32> GameState::fingerprint_for(int viewer_seat) const {
    std::vector<uint8_t> b;
    b.reserve(512);
    // 1) 逐座位公开信息（按 seat 序）
    for (const auto& p : data_.players) {
        put_i32(b, p.seat);
        put_i32(b, p.hp);
        put_i32(b, p.max_hp);
        put_i32(b, p.armor);
        put_i8(b, p.alive ? 1 : 0);
        put_i8(b, p.flipped ? 1 : 0);
        put_i8(b, p.chained ? 1 : 0);
        put_i8(b, p.role_revealed ? static_cast<int>(p.role) : 255);   // UNKNOWN=255
        put_i8(b, p.fled ? 1 : 0);                                     // ★纳入 fp
        // ★P0-4（S5 精审）：fp 白名单漏了**武将**，与方案书 8.16.6 第 3 条
        //   "只纳入 hero_ids[0]，[1] 非空时才追加"直接冲突。武将是公开核心状态，
        //   不同步时 fp 检测不到；且 8.16.6 的双将结构预留在 fp 侧形同虚设，
        //   国战接入时会被迫再改 fp 口径（正是该条款要避免的）。
        put_str(b, p.hero_ids[0]);
        if (!p.hero_ids[1].empty()) put_str(b, p.hero_ids[1]);
        // online / trustee / left_after_death：★不纳入 fp
        put_cards(b, p.judge_area);
        for (const auto& slot : p.equip_slots) put_cards(b, slot);
    }
    // 2) 本人私有信息（仅 self_seat_ >= 0 时纳入；服务端权威态 = −1 跳过）
    if (viewer_seat >= 0) {
        const PlayerState* me = player(viewer_seat);
        if (me != nullptr) {
            put_cards(b, me->hand);
            put_i8(b, static_cast<int>(me->role));
            for (const auto& kv : me->marks) {
                b.insert(b.end(), kv.first.begin(), kv.first.end());
                put_i32(b, kv.second);
            }
        }
    }
    // 3) 三区**张数**（不纳入牌 id 与顺序——牌堆顺序任何视角都不可见）
    put_i32(b, static_cast<int32_t>(data_.deck_pile.size()));
    put_i32(b, static_cast<int32_t>(data_.discard_pile.size()));
    put_i32(b, static_cast<int32_t>(data_.processing_area.size()));
    // 4) 调度/阶段（round_no 不纳入：协议不下发，客户端无法重建）
    put_i32(b, data_.current_seat);
    put_i8(b, static_cast<int>(data_.current_phase));
    put_u64(b, data_.next_seq);
    return sha256_of(b);
}

std::array<uint8_t, 32> GameState::fingerprint() const { return fingerprint_for(data_.self_seat_); }

uint64_t GameState::fingerprint64() const {
    const auto a = fingerprint();
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v |= (static_cast<uint64_t>(a[static_cast<std::size_t>(i)]) << (8 * i));
    return v;
}
uint64_t GameState::fingerprint64_for(int viewer_seat) const {
    const auto a = fingerprint_for(viewer_seat);
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v |= (static_cast<uint64_t>(a[static_cast<std::size_t>(i)]) << (8 * i));
    return v;
}

GameState GameState::view_for(int seat) const {
    GameState v = *this;
    v.data_.self_seat_ = seat;
    for (auto& p : v.data_.players) {
        if (p.seat == seat) { p.role_revealed = true; continue; }
        // 他人手牌只保留张数，不保留牌 id 与顺序
        if (!p.hand.empty()) p.hand.assign(p.hand.size(), CardId{0});
    }
    if (seat < 0) {
        v.data_.deck_pile.assign(v.data_.deck_pile.size(), CardId{0});
        v.data_.discard_pile.assign(v.data_.discard_pile.size(), CardId{0});
        v.data_.processing_area.assign(v.data_.processing_area.size(), CardId{0});
    }
    return v;
}

}  // namespace sgs
