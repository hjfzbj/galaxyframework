// sgs_core/src/engine.cpp —— 结算引擎主循环（方案书 8.5 / 8.6 / 8.6.2）
//
// ★S5.2：IModeRules 分派层接入——身份分配 / 选将流程 / 开局修正 / 胜负判定
//   **全部经 rules_ 调用**，本文件无任何模式标识分支。
// ★红线（8.6.2 CI）：grep -nE "(模式标识串)" 本文件命中数必须为 0，
//   故连注释都不得写出那些字面量（自指陷阱，见 S5.1 审查 B1）。
// ★本类不读时钟（无 <chrono>）：deadline/timeout 由调用方注入。
// ★逆时针顺序：与回合推进方向一致（当前座位 → seat+1 → seat+2 …）。
#include "sgs/engine.h"

#include <algorithm>

#include "sgs/card_db.h"
#include "sgs/hero_db.h"
#include "sgs/query.h"
#include "sgs/skill_db.h"

namespace sgs {
namespace {

int next_alive_seat(const GameStateData& d, int from) {
    const int n = d.seat_count;
    for (int i = 1; i <= n; ++i) {
        const int s = (from + i) % n;
        if (s >= 0 && s < static_cast<int>(d.players.size()) &&
            d.players[static_cast<std::size_t>(s)].alive)
            return s;
    }
    return from;
}
// 从 from 起的逆时针序列（含 from）
std::vector<int> ccw_order(const GameStateData& d, int from) {
    std::vector<int> out;
    const int n = d.seat_count;
    for (int i = 0; i < n; ++i) {
        const int s = (from + i) % n;
        if (s >= 0 && s < static_cast<int>(d.players.size())) out.push_back(s);
    }
    return out;
}
CardId find_in_hand(const PlayerState& p, CardType t, uint8_t name) {
    for (const auto& c : p.hand) {
        const CardSpec* sp = card_spec(c);
        if (sp != nullptr && sp->type == t && sp->name == name) return c;
    }
    return CardId{};
}

// ★S6 四轮精审修复（A-2）：响应窗口此前**只认实体基本牌**——
//   find_in_hand() 找不到实体【闪】就直接 apply_miss_impl 判未响应、
//   **根本不发起 Ask**；而 collect_viewas_options() 只在**出牌阶段**被调用一次
//   （engine.cpp:1152），响应类 Ask 从不调用。
//   后果：甄姬【倾国】（黑色手牌当闪）、赵云【龙胆】（【杀】当【闪】）在响应
//   【杀】时**完全失效**——影响的不是 AI，而是**所有玩家**；AI 侧 decider.cpp
//   的转化闪分支随之变成死代码（见 B-6）。
//   本函数收集"能当指定基本牌使用"的全部手牌：实体牌 + 单牌转化技。
//   ★只取 need_cards <= 1 的转化：响应窗口 max_choose=1，多牌转化
//     （【丈八蛇矛】两张手牌当【杀】）不适用于此处。
//   ★判定与 dying_peach_options() / collect_viewas_options() 同口径
//     （归属含装备型 from_equip、过 card_test），避免三处各写一份导致分叉。
// ★S9 精审：转化技的 extra_condition 此前**零读取点**——【急救】"在你的回合外"
//   形同虚设：华佗在自己回合的出牌阶段也能把红牌当【桃】使用，服务端照单全收。
//   候选枚举（下发选项）与应答校验（接受答案）必须共用本函数，否则又会出现
//   "选项给了、应答不认"或反之的分叉。
bool viewas_extra_ok(const ViewAsDef& vd, const Engine* eng, int seat,
                     const CardId& c) {
    if (!vd.extra_condition) return true;
    EffectCtx ctx;
    ctx.eng = const_cast<Engine*>(eng);
    ctx.src_seat = seat;
    ctx.target_seat = seat;
    ctx.card = c;
    ctx.use_set = true;
    ctx.use_type = vd.as_type;
    ctx.use_name = vd.as_name;
    ctx.view_as_skill = vd.id;
    ctx.timing = Timing::TurnPlay;
    return vd.extra_condition(ctx);
}

void collect_respond_basic_options(const GameStateData& d, int seat, CardType t,
                                   uint8_t name, const Engine* eng,
                                   std::vector<CardId>& cards,
                                   std::vector<std::string>& skills) {
    cards.clear();
    skills.clear();
    if (seat < 0 || seat >= static_cast<int>(d.players.size())) return;
    const PlayerState& pp = d.players[static_cast<std::size_t>(seat)];
    for (const auto& c : pp.hand) {
        const CardSpec* sp = card_spec(c);
        if (sp == nullptr) continue;
        if (sp->type == t && sp->name == name) {
            cards.push_back(c);
            skills.emplace_back();            // 实体牌：无需转化技
            continue;
        }
        for (const auto& vd : view_as_defs()) {
            if (vd.as_type != t || vd.as_name != name) continue;
            if (vd.need_cards > 1) continue;
            const bool owned = vd.from_equip
                ? has_equip_code(d, seat, vd.owner_hero)
                : (pp.hero_id() == vd.owner_hero || vd.owner_hero == "*");
            if (!owned) continue;
            if (vd.card_test && !vd.card_test(*sp)) continue;
            if (!viewas_extra_ok(vd, eng, seat, c)) continue;
            cards.push_back(c);
            skills.push_back(vd.id);
            break;
        }
    }
}

// ★A-2 配套：应答侧判定"这张牌能否当 want 使用"——**先按 chosen_skill 解析，
//   再回退实体牌名**。与濒死求桃窗口（S5.5 P1-2）的解析口径完全一致，
//   避免"选项给了、应答不认"（该问题在求桃窗口已修过一次，此处同型）。
bool respond_card_matches(const GameStateData& d, int seat, const CardId& c,
                          const std::string& chosen_skill, CardType t, uint8_t name,
                          const Engine* eng, std::string* via_skill) {
    if (via_skill != nullptr) via_skill->clear();
    const CardSpec* sp = card_spec(c);
    if (sp == nullptr) return false;
    if (sp->type == t && sp->name == name) return true;
    if (chosen_skill.empty()) return false;
    const ViewAsDef* vd = viewas_by_id(chosen_skill);
    if (vd == nullptr) return false;
    if (vd->as_type != t || vd->as_name != name || vd->need_cards > 1) return false;
    if (seat < 0 || seat >= static_cast<int>(d.players.size())) return false;
    const PlayerState& pp = d.players[static_cast<std::size_t>(seat)];
    const bool owned = vd->from_equip ? has_equip_code(d, seat, vd->owner_hero)
                                      : (pp.hero_id() == vd->owner_hero || vd->owner_hero == "*");
    if (!owned) return false;
    if (vd->card_test && !vd->card_test(*sp)) return false;
    if (!viewas_extra_ok(*vd, eng, seat, c)) return false;
    if (via_skill != nullptr) *via_skill = vd->id;
    return true;
}

}  // namespace

namespace {
// 未响应（未打出所需基本牌）时的效果：由 CardEffect.miss_effect_index 指向
void apply_miss_impl(const CardEffect* eff, EffectCtx& ctx) {
    if (eff == nullptr || eff->miss_effect_index < 0) return;
    const int i = eff->miss_effect_index;
    if (i >= static_cast<int>(eff->effects.size())) return;
    if (i < static_cast<int>(eff->effect_exec_checks.size()) &&
        !eff->effect_exec_checks[static_cast<std::size_t>(i)](ctx)) return;
    eff->effects[static_cast<std::size_t>(i)](ctx);
}
}  // namespace

// ★T-2：技能 id 盖章的 RAII 守卫（**文件域**，供技能执行、转化结算与响应窗口共用）。
//   为什么必须共用：盖章若只覆盖 execute_skill_now，则【武圣】【龙胆】【倾国】
//   【国色】【奇袭】【丈八】这些**转化技**走的是 run_card_settlement_as，
//   不产生 SkillDef 执行，其使用/移动/伤害事件将**永远没有 skill_id** ——
//   日志归因在转化牌这一大类上整体失效（实测本局 0 条命中即由此而来）。
//   ★S9：响应窗口的转化牌（【倾国】黑牌当闪、【龙胆】杀当闪、【急救】红牌当桃）
//     同样走"手工校验 + 直接移动"，必须在此处显式盖章；否则技能效果生效了，
//     事件却没有 skill_id，L3 触达清单会把它们误报成"死钩子"。
struct Engine::SkillStamp {
    Engine*     e;
    std::string prev;
    explicit SkillStamp(Engine* eng, const std::string& id)
        : e(eng), prev(eng != nullptr ? eng->skill_ctx_id_ : std::string()) {
        if (e != nullptr) e->skill_ctx_id_ = id;
    }
    ~SkillStamp() { if (e != nullptr) e->skill_ctx_id_ = prev; }
};

Engine::Engine(GameConfig cfg, SgsRng& rng, std::unique_ptr<IModeRules> rules)
    : cfg_(std::move(cfg)), rng_(rng), rules_(std::move(rules)) {
    // ★S5.3：技能/卡牌效果注册表在此一次性装载（幂等）。
    //   引擎与会话层此后**只消费注册表**，不含任何具体技能硬编码（8.15 SOP）。
    register_builtin_skills();
}

void Engine::start(const std::vector<SeatInput>& seats) {
    state_ = GameState{};
    // 同一 Engine 重复开局时，上一局残留的"待跳阶段"必须清空，
    // 否则新一局的前几个阶段会被凭空跳过（乐不思蜀/克己均写入此状态）。
    skipped_phases_.clear();
    skip_current_phase_ = false;
    auto& d = state_.data_;
    seat_inputs_ = seats;
    d.seat_count = static_cast<int>(seats.size());
    d.starting_hand_count = cfg_.starting_hand_count;
    d.players.assign(static_cast<std::size_t>(d.seat_count), PlayerState{});
    for (std::size_t i = 0; i < seats.size(); ++i) {
        PlayerState& p = d.players[i];
        p.seat = static_cast<int>(i);
        p.player_id = seats[i].player_id;
        p.is_ai = seats[i].is_ai;
        p.nickname = seats[i].nickname;
        p.role = seats[i].role;
        p.alive = true;
        p.sha_used = 0;
    }
    if (d.seat_count <= 0) {
        start_failed_ = true;
        last_error_ = "start: seat_count <= 0";
        return;
    }

    // 牌堆：按包构建 → 洗混（8.3）
    d.deck_pile = build_deck(cfg_.card_packs);
    if (d.deck_pile.empty()) {
        // ★B8：数据未加载时不能"静默开局即平局"——必须留可读原因，
        //   由插件层取 last_error() 记 ERROR。同 seed 下仍完全确定。
        start_failed_ = true;
        over_ = true;
        winner_seat_ = -1;
        last_error_ = "start: card deck is empty (cards_standard.json not loaded?)";
        return;
    }
    rng_.shuffle(d.deck_pile);
    d.discard_pile.clear();
    d.processing_area.clear();

    // ① 身份分配（8.6.2：经 rules_，引擎无分支）
    if (rules_ != nullptr) rules_->assign_roles(d, rng_);
    else d.lord_seat = rng_.rand_int(0, d.seat_count - 1);
    if (d.lord_seat >= 0 && d.lord_seat < d.seat_count) {
        PlayerState* lp = state_.player(d.lord_seat);
        if (lp != nullptr) lp->role_revealed = true;   // 主公开局即亮明（8.8）
    }

    // ② 选将候选池（8.4：主公 = 主公技武将 + 随机 2 名；其余 3 选 1；已按字典序排序）
    if (rules_ != nullptr) rules_->setup_hero_selection(d, rng_, hero_candidates_);

    // ★S-16（UI 7.1.2 落地）：PVE 用户设置的「禁将 / 点将」。
    //   放在规则生成候选池**之后**、强制选将**之前**——理由与 forced_heroes 同：
    //   身份局与 PVE 两套 IModeRules 不必各写一遍；普通场这两个字段恒空，零影响。
    //   ★禁空保底：过滤后只要有座位候选为空，就**整体放弃禁将过滤**（回滚原池）。
    //     禁用越界本就该在协议层被拒（handler 校验"候选池剩余 ≥ 人数"），
    //     这里只是最后一道防线：宁可忽略用户禁将，也不能让对局开不起来。
    if (!cfg_.banned_heroes.empty()) {
        const auto original = hero_candidates_;
        bool emptied = false;
        for (auto& kv : hero_candidates_) {
            auto& cand = kv.second;
            cand.erase(std::remove_if(cand.begin(), cand.end(),
                                      [this](const std::string& h) {
                                          return std::find(cfg_.banned_heroes.begin(),
                                                           cfg_.banned_heroes.end(), h)
                                                 != cfg_.banned_heroes.end();
                                      }),
                       cand.end());
            if (cand.empty()) emptied = true;
        }
        if (emptied) hero_candidates_ = original;   // 已禁空 → 回滚，保证可开局
    }
    // 点将在禁将之后应用：同时命中时**以禁将为准**（协议层已拒绝该组合）
    if (!cfg_.preferred_hero.empty() && hero_def(cfg_.preferred_hero) != nullptr
        && cfg_.banned_heroes.end() == std::find(cfg_.banned_heroes.begin(),
                                                 cfg_.banned_heroes.end(),
                                                 cfg_.preferred_hero)) {
        const int mine = (d.lord_seat >= 0 && d.lord_seat < d.seat_count) ? d.lord_seat : 0;
        auto& cand = hero_candidates_[mine];
        if (std::find(cand.begin(), cand.end(), cfg_.preferred_hero) == cand.end()) {
            cand.push_back(cfg_.preferred_hero);
            std::sort(cand.begin(), cand.end());    // 与规则层同口径：字典序可重现
        }
    }
    // ★T-1（S5 精审 §13）：**强制选将**覆盖（dbg_hero / dbg_seat）。
    //   放在规则生成候选池**之后**：既能覆盖身份局与 PVE 两套规则，
    //   又不需要每个 IModeRules 实现各自处理 debug 参数。
    //   ★候选池被替换为**单元素**，选将询问变成"1 选 1"，玩家/AI 只能选它，
    //   从而实现"指定武将开局"。武将 id 非法时**忽略该条**并记 WARN
    //   （不拒绝开局——debug 参数非法不应改变对局是否可创建）。
    for (const auto& kv : cfg_.forced_heroes) {
        const int seat = kv.first;
        const std::string& hid = kv.second;
        if (seat < 0 || seat >= d.seat_count || hid.empty()) continue;
        if (hero_def(hid) == nullptr) continue;
        // ★sgs_core 有"零 I/O"红线（不 include 框架日志头），故此处**不打日志**，
        //   只静默忽略该条强制选将（debug 参数非法不应改变对局可否创建）。
        //   （修复前误用 log_warn —— 该函数在 sgs_core 内根本不存在，编译不过。）
        hero_candidates_[seat] = std::vector<std::string>{hid};
    }

    // ③ 进入选将期（2026-11-24 按官方流程改为「主公先选」）：
    //   ① 仅向主公下发 HERO_PICK；
    //   ② 主公完成选择（或超时由系统代答）后，再向其余全部座位同时下发；
    //   ③ 全员选完后 on_all_hero_picked() 统一亮将、发牌、开战。
    //   多座位同时待答（8.9.2 唯一例外）仅适用于第 ② 阶段。
    hero_pick_pending_.clear();
    all_hero_picked_ = false;
    hero_pick_all_open_ = false;
    for (int s = 0; s < d.seat_count; ++s) hero_pick_pending_.push_back(s);
    hero_pick_lord_first_ =
        (d.seat_count > 1 && d.lord_seat >= 0 && d.lord_seat < d.seat_count);
    if (hero_pick_lord_first_) {
        issue_hero_pick_ask(d.lord_seat);
    } else {
        hero_pick_all_open_ = true;
        for (int s : hero_pick_pending_) issue_hero_pick_ask(s);
    }
    // ★选将期不发牌、不进入回合；on_all_hero_picked() 才是发牌与首回合的唯一入口
    started_ = false;
}

void Engine::issue_hero_pick_ask(int seat) {
    AskContext ctx;
    ctx.ask_type = AskType::HERO_PICK;
    ctx.decider_seat = seat;
    ctx.actor_seat = -1;
    ctx.prompt = "pick_hero";
    const auto it = hero_candidates_.find(seat);
    if (it != hero_candidates_.end()) ctx.candidates = it->second;
    ctx.min_choose = 1;
    ctx.max_choose = 1;
    ctx.timeout_ms = cfg_.ask_time_hero_pick_ms;
    push_ask(ctx);
}

uint64_t Engine::push_ask(const AskContext& ctx) {
    // ★B6（S5.4a 审查）：四个并行数组必须等长。此前仅靠"约定"维护，
    //   若有人在别处只 push option_cards 而漏维护其余数组，下发时会**越界**。
    //   此处统一补齐（防御式），从根本上杜绝长度不一致。
    AskContext fix = ctx;
    const std::size_t n = fix.option_cards.size();
    if (fix.option_viewas_skill.size() != n) fix.option_viewas_skill.resize(n);
    if (fix.option_group_id.size() != n) fix.option_group_id.resize(n, 0);
    if (fix.option_as_type.size() != n) fix.option_as_type.resize(n, 0);
    if (fix.option_as_name.size() != n) fix.option_as_name.resize(n, 0);
    PendingAsk pa;
    pa.ask_seq = (seq_alloc_ != nullptr) ? seq_alloc_() : 0;
    pa.decider_seat = fix.decider_seat;
    pa.ctx = fix;
    // ★★HERO_PICK **不进** pending_stack_（S5.2 黑盒实测发现的 P0）：
    //   选将是"多座位同时待答"的唯一例外，由 hero_pick_pending_ 单独记账，
    //   inject_hero_pick() 只按 seat 从 hero_pick_pending_ 擦除、不弹栈
    //   （上层 on_engine_ask_popped 对 HERO_PICK 也直接 return）。
    //   若把它压进 pending_stack_，则这些条目**永远不会被弹出**，
    //   step() 首行 `if (!pending_stack_.empty()) return NEED_ANSWER;` 会恒成立
    //   → 选将完成后整局再也不推进（实测：只有 GameStartPush + 12 条事件，
    //     之后 0 条 Ask、0 条事件，连接最终被服务端中止）。
    //   ★修复方式：HERO_PICK 只通知监听者、不入栈，与上层"无弹栈语义"一致。
    if (ctx.ask_type == AskType::HERO_PICK) {
        pa.depth = 0;   // 选将恒为顶层
        if (ask_listener_ != nullptr) ask_listener_(pa);
        return pa.ask_seq;
    }
    pa.depth = static_cast<uint32_t>(pending_stack_.size());
    pending_stack_.push_back(pa);
    if (ask_listener_ != nullptr) ask_listener_(pending_stack_.back());
    return pa.ask_seq;
}

void Engine::pop_ask() {
    if (pending_stack_.empty()) return;
    PendingAsk pa = pending_stack_.back();
    pending_stack_.pop_back();
    if (ask_popped_listener_ != nullptr) ask_popped_listener_(pa);
}

bool Engine::inject_hero_pick(int seat, const std::string& hero_id) {
    auto it = std::find(hero_pick_pending_.begin(), hero_pick_pending_.end(), seat);
    if (it == hero_pick_pending_.end()) return false;             // 已选过 / 非选将期
    const auto cit = hero_candidates_.find(seat);
    if (cit == hero_candidates_.end()) return false;
    if (std::find(cit->second.begin(), cit->second.end(), hero_id) == cit->second.end())
        return false;                                             // 不在候选池 → 10021
    PlayerState* p = state_.player(seat);
    if (p == nullptr) return false;
    // ★8.16.5 ⑩ 接线（S5.6 P1-1）：每座位武将数由**模式规则**给出。
    //   身份局/PVE 恒为 1 → 只写 hero_ids[0]，与修复前完全一致（零行为变更）。
    //   国战返回 2：第二将 hero_ids[1] 由模式层选将流程另行填入（本阶段不实现双将）。
    const int nh = (rules_ != nullptr) ? rules_->heroes_per_seat() : 1;
    (void)nh;
    p->hero_id() = hero_id;
    if (const HeroDef* h = hero_def(hero_id)) {
        p->max_hp = h->max_hp;
        p->hp = h->max_hp;
        p->kingdom = h->kingdom;
        p->male = h->male;      // ★A3：性别（【结姻】判定用）
    }
    hero_pick_pending_.erase(it);
    // HERO_PICK 无弹栈语义（上层按 key erase）；通知上层该 Ask 已结束
    {
        PendingAsk pa;
        pa.decider_seat = seat;
        pa.ctx.ask_type = AskType::HERO_PICK;
        if (ask_popped_listener_ != nullptr) ask_popped_listener_(pa);
    }
    // ★主公完成选择后，才向其余座位同时下发 HERO_PICK（官方流程）
    if (hero_pick_lord_first_ && !hero_pick_all_open_
        && seat == state_.data_.lord_seat) {
        hero_pick_all_open_ = true;
        for (int s : hero_pick_pending_) issue_hero_pick_ask(s);
    }
    if (hero_pick_pending_.empty()) on_all_hero_picked();
    return true;
}

void Engine::on_all_hero_picked() {
    if (all_hero_picked_) return;      // ★幂等守护（P0-2）：任何路径只执行一次
    all_hero_picked_ = true;
    auto& d = state_.data_;

    // 8.5 游戏开始三时机（严格按顺序，不得调换）
    // ① 亮出武将牌后
    fire_game_start(Timing::GameStartAfterHeroes, "after_heroes");
    // ② 模式专属开局修正（主公体力上限 +1 等）——经 rules_，引擎无分支
    if (rules_ != nullptr) rules_->apply_start_modifiers(d);
    // ③ 分发起始手牌前
    fire_game_start(Timing::GameStartBeforeDeal, "before_deal");
    for (int i = 0; i < d.seat_count; ++i) draw_cards(i, d.starting_hand_count);
    fire_game_start(Timing::GameStart, "game_start");

    // 回合队列与阶段列表
    d.round_queue.clear();
    for (int i = 0; i < d.seat_count; ++i) d.round_queue.push_back(i);
    base_phase_list_ = {Phase::PREPARE, Phase::JUDGE, Phase::DRAW,
                        Phase::PLAY, Phase::DISCARD, Phase::FINISH};
    d.phase_list = base_phase_list_;
    d.round_no = 1;
    {
        GameEvent re;
        re.type = EventType::RoundChange; re.value = d.round_no; re.reason = "round_start";
        push_event(re);
    }
    started_ = true;
    d.current_seat = d.round_queue.empty() ? 0 : d.round_queue.front();
    round_start_seat_ = d.current_seat;
    turns_started_ = 0;
    hero_candidates_.clear();          // 选将完成即释放候选池内存（8.11）
    begin_turn();
}

Engine::DrawResult Engine::draw_cards(int seat, int n) {
    auto& d = state_.data_;
    PlayerState* p = state_.player(seat);
    if (p == nullptr || n <= 0) return DrawResult::OK;
    const std::size_t need = static_cast<std::size_t>(n);
    if (!deck_has_enough(n)) {
        // 8.8 ④：牌堆+弃牌堆均耗尽 → 平局（无人加分）。
        //   修复前只置 over_、未置 winner_side_（仍为 NONE=255），
        //   靠 GameSession::end_game 把 255 兜底映射成 3；语义是对的但源头不明，
        //   且若将来 endGame 侧的兜底被改动就会退化成"无人获胜却报成某一方胜"。
        //   ★H-20：逻辑抽到 declare_draw_empty()，供【观星】等场景复用。
        declare_draw_empty("draw_empty");
        return DrawResult::DRAW_EMPTY;
    }
    if (d.deck_pile.size() < need) {
        std::vector<CardId> recycled = d.discard_pile;
        d.discard_pile.clear();
        // ★牌数守恒：回洗前剔除"已在别处"的残留副本（详见 card_elsewhere）。
        //   否则同一张牌会同时存在于牌堆与手牌 → 牌总数 +1，且不报错。
        {
            std::vector<CardId> keep;
            for (const CardId& c : recycled)
                if (!card_elsewhere(c)) keep.push_back(c);
            recycled.swap(keep);
        }
        rng_.shuffle(recycled);
        GameEvent me;
        me.type = EventType::MoveCards;
        me.from_area = CardArea::DISCARD; me.to_area = CardArea::DECK;
        me.count = static_cast<int>(recycled.size()); me.reason = "reshuffle";
        push_event_mirror(me);
        if (d.deck_pile.empty()) {
            d.deck_pile = std::move(recycled);
        } else {
            std::vector<CardId> merged = std::move(recycled);
            merged.insert(merged.end(), d.deck_pile.begin(), d.deck_pile.end());
            d.deck_pile = std::move(merged);
        }
    }
    std::size_t drawn = 0;
    std::vector<CardId> drawn_cards;
    drawn_cards.reserve(need);
    for (; drawn < need && !d.deck_pile.empty();) {
        // ★空牌哨兵不得进入手牌（S5.4b：曾导致牌数膨胀至 7.7 万）。
        //   ★注意：跳过哨兵时**不能**递增 drawn（本轮修复：此前误删计数递增，
        //     变成"摸到不为 0 也永不加一"，s0 一次性摸走全部 108 张、牌堆清空、
        //     开局即平局）。
        if (d.deck_pile.back().raw == 0) { d.deck_pile.pop_back(); continue; }
        p->hand.push_back(d.deck_pile.back());
        drawn_cards.push_back(d.deck_pile.back());
        d.deck_pile.pop_back();
        ++drawn;
    }
    GameEvent e;
    e.type = EventType::MoveCards; e.seat = seat;
    // ★S9（8.9.4）：to_area=HAND 的 owner 是 target_seat，必须显式填写。
    //   修复前恒为 -1：客户端 apply_event 用 target_seat 找"谁摸牌"
    //   → hand_count 永不增加；owner 也拿不到牌面（cards 见下）。
    e.target_seat = seat;
    e.from_area = CardArea::DECK; e.to_area = CardArea::HAND;
    e.count = static_cast<int>(drawn_cards.size());
    e.cards = std::move(drawn_cards);
    e.reason = "draw";
    push_event_mirror(e);
    fire_cards_move(seat, CardArea::DECK, CardArea::HAND, e.count, "draw");
    return DrawResult::OK;
}

void Engine::move_to_discard(CardId c, const char* reason, CardArea from,
                            int seat) {
    auto& d = state_.data_;
    if (c.raw == 0) return;   // ★空牌哨兵不得进入弃牌堆（S5.4b：曾膨胀 68→7.7万）
    // ★牌数守恒防线：若该牌当前仍在处理区，**先从中移除**再入弃牌堆。
    //   场景：结算过程中可能已对同一张牌单独调用过 move_to_discard
    //   （如锦囊效果内直接弃牌），随后 flush_processing 又把它再弃一次 →
    //   弃牌堆出现两份相同 raw；下一次回洗（弃牌堆→牌堆）就会把它们一起带回，
    //   表现为"牌堆内凭空多出一张"（实测 dup 出现在 deck 内部）。
    //   ★这是**防御性**去重（不改变调用方语义），保证"一张牌只在一个区域"。
    detach_card(c);   // ★不变量：入弃牌堆前先从其它区域摘除
    d.discard_pile.push_back(c);
    // ★B1：牌移动三时机（CardsMoveBegin/Move/MoveAfter）——连营/枭姬/伤逝等
    //   "失去牌后"技能挂 CardsMoveAfter，此前从未触发。
    // ★A2：seat 由调用方给出；-1 表示主体未知（如 flush_processing 汇总处理区），
    //   此时不 fire，避免重复触发或误触发。
    fire_cards_move(seat, from, CardArea::DISCARD, 1, reason);
    GameEvent e;
    e.type = EventType::MoveCards; e.card = c;
    // ★S9：补上 from_seat。修复前恒为 -1，弃牌/出桃等最高频移动事件在
    //   日志与 UI 里都无主体（【急救】救人的事件无法归因到华佗）。
    e.seat = seat;
    e.from_area = from; e.to_area = CardArea::DISCARD;
    e.count = 1; e.reason = reason;
    push_event_mirror(e);
}

void Engine::move_hand_to_processing(int seat, CardId c, const char* reason) {
    fire_cards_move(seat, CardArea::HAND, CardArea::PROCESSING, 1, reason);
    PlayerState* p = state_.player(seat);
    if (p == nullptr) return;
    auto it = std::find_if(p->hand.begin(), p->hand.end(),
                           [&](const CardId& x) { return x.raw == c.raw; });
    if (it == p->hand.end()) return;
    p->hand.erase(it);
    if (c.raw == 0) return;   // ★同上：空牌不得进入处理区
    detach_card(c);
    state_.data_.processing_area.push_back(c);
    GameEvent e;
    e.type = EventType::MoveCards; e.seat = seat; e.card = c;
    e.from_area = CardArea::HAND; e.to_area = CardArea::PROCESSING;
    e.count = 1; e.reason = reason;
    push_event_mirror(e);
}

bool Engine::enter_judge_area(int seat, CardId c) {
    if (c.raw == 0) return false;              // ★空牌哨兵不得进入判定区
    PlayerState* p = state_.player(seat);
    if (p == nullptr) return false;
    detach_card(c);
    p->judge_area.push_back(c);
    GameEvent e;
    e.type = EventType::MoveCards; e.seat = seat;
    // ★S9：target_seat 是"牌进入哪个区域的主人"（协议 to_seat），客户端据此
    //   把延时锦囊放进**目标**的判定区。修复前恒为 -1 → 客户端判定区恒空，
    //   本地 Query 认为对手区域无牌 → 顺手牵羊/过河拆桥选项假警。
    e.target_seat = seat; e.card = c;
    e.from_area = CardArea::PROCESSING; e.to_area = CardArea::JUDGE;
    e.count = 1; e.reason = "delayed_enter";
    push_event_mirror(e);
    return true;
}

void Engine::flush_processing(const char* reason) {
    auto& d = state_.data_;
    if (d.processing_area.empty()) return;
    fire_cards_move(-1, CardArea::PROCESSING, CardArea::DISCARD,
                    static_cast<int>(d.processing_area.size()), reason);
    const std::vector<CardId> all = d.processing_area;
    d.processing_area.clear();
    for (const auto& c : all) move_to_discard(c, reason);
}

void Engine::discard_from_hand(int seat, std::vector<CardId> cards) {
    fire_cards_move(seat, CardArea::HAND, CardArea::DISCARD,
                    static_cast<int>(cards.size()), "discard");
    PlayerState* p = state_.player(seat);
    if (p == nullptr) return;
    for (const auto& c : cards) {
        auto it = std::find_if(p->hand.begin(), p->hand.end(),
                               [&](const CardId& x) { return x.raw == c.raw; });
        if (it != p->hand.end()) {
            p->hand.erase(it);
            // ★S9 修复：必须带 seat —— 缺省 -1 会让事件失去归属，客户端
            //   无法从自己的手牌镜像里删除该牌（每个弃牌阶段都漏一张，
            //   实测自手牌 2 张而镜像 48 张）。from_area 也必须是 HAND。
            move_to_discard(c, "discard", CardArea::HAND, seat);
        }
    }
}

// ★T-2（S5 精审 §13）：给事件盖"触发技能"章。
//   集中在一处盖章，43 个技能文件与全部卡牌文件**零改动**即可全量归因。
void Engine::stamp_skill_id(GameEvent& e) {
    if (e.skill_id.empty() && !skill_ctx_id_.empty()) e.skill_id = skill_ctx_id_;
}

void Engine::fire_game_start(Timing t, const char* reason) {
    GameEvent e;
    e.type = EventType::GameStart;
    e.value = static_cast<int>(t);
    e.reason = reason;
    push_event(e);
    // ★B1：游戏开始三时机此前只 push 事件、**从不 fire**，订阅者永不触发。
    EffectCtx ctx;
    ctx.eng = this;
    ctx.src_seat = state_.data_.lord_seat;
    ctx.target_seat = state_.data_.lord_seat;
    ctx.timing = t;
    fire_timing(t, ctx);
}

// ---- 衍生事件栈（8.6 插入结算 / LIFO）----
void Engine::push_derived_event(const GameEvent& e) { event_stack_.push_back(e); }

bool Engine::drain_derived() {
    bool any = false;
    // guard：防御性上限，避免技能/装备互相触发导致的无限插入
    for (int guard = 0; guard < 128 && !event_stack_.empty(); ++guard) {
        GameEvent ev = std::move(event_stack_.back());
        event_stack_.pop_back();
        // ★S5.4：每个衍生事件（伤害/濒死/死亡/判定）各自拥有独立的
        //   "触发技询问窗口"——不清空会导致同一局里第二次伤害的【奸雄】
        //   【反馈】【遗计】永远问不出来（S5.3 的"注册≠生效"同类陷阱）。
        resolved_triggers_.clear();
        push_event(ev);                 // 进入事件流（客户端可见）+ 应用状态
        any = true;
        switch (ev.type) {
            case EventType::Damage: {
                DamageCtx dc;
                dc.from = ev.seat; dc.to = ev.target_seat; dc.amount = ev.value;
                dc.src_card = ev.card; dc.property = ev.property;
                run_damage_pipeline(dc);
                break;
            }
            case EventType::Dying:   enter_dying(ev.seat); break;
            case EventType::Death:   on_death(ev.seat);    break;
            case EventType::ReduceHp: reduce_hp(ev.seat, ev.value); break;
            case EventType::Judge:   run_judge(ev.seat, ev.reason.c_str()); break;
            default: break;
        }
        if (over_) break;
    }
    return any;
}

void Engine::fire_cards_move(int seat, CardArea from, CardArea to, int count,
                             const char* reason) {
    (void)from; (void)to; (void)reason;
    // ★S5.4a 审查 A2：未知主体（seat<0）的牌移动**不产生** CardsMove* 时机。
    //   否则"失去手牌后"类技能会被任意人的移动误触发（连营在别人弃牌时摸牌）。
    if (seat < 0) return;
    EffectCtx ctx;
    ctx.eng = this; ctx.src_seat = seat; ctx.target_seat = seat;
    ctx.event_src_seat = seat;
    ctx.int_arg = count;
    // ★S5.4b：携带来源/去向区域，供【枭姬】"失去**装备区**的牌后"判定
    ctx.from_area = from; ctx.to_area = to;
    ctx.timing = Timing::CardsMoveBegin; fire_timing(Timing::CardsMoveBegin, ctx);
    ctx.timing = Timing::CardsMove;      fire_timing(Timing::CardsMove, ctx);
    ctx.timing = Timing::CardsMoveAfter; fire_timing(Timing::CardsMoveAfter, ctx);
}

void Engine::push_event(sgs::GameEvent e) {
    stamp_skill_id(e);
    push_event_impl(e);
}

void Engine::push_event_impl(const GameEvent& e) {
    pending_events_.push_back(e);
    state_.apply_event(e);
    if (event_listener_ != nullptr) event_listener_(e);
}

void Engine::push_event_mirror(sgs::GameEvent e) {
    // ★与 push_event 的唯一区别：**不** apply_event（牌移动已在引擎内手工完成）。
    // ★T-2：参数由 const& 改为**按值**，并补上 stamp_skill_id ——
    //   修复前本函数**不盖章**，而全项目 **23 处** push_event_mirror 调用点
    //   承载的正是 MoveCards / Equip（摸牌、弃牌、使用牌、装备变更），
    //   即**最高频**的事件类型。结果：转化技（武圣/龙胆/倾国…）与技能触发的
    //   牌移动在日志里**全部无法归因**，T-2 黑盒断言永远解不到 skill_id。
    //   按值传参是必要的：stamp 需要改写副本，不能污染调用方的事件对象。
    stamp_skill_id(e);
    pending_events_.push_back(e);
    if (event_listener_ != nullptr) event_listener_(e);
}

bool Engine::card_elsewhere(const CardId& c) const {
    if (c.raw == 0) return false;
    const auto& d = state_.data_;
    auto in = [&](const std::vector<CardId>& v) {
        return std::find_if(v.begin(), v.end(),
                            [&](const CardId& x) { return x.raw == c.raw; }) != v.end();
    };
    if (in(d.processing_area)) return true;
    for (const auto& p : d.players) {
        if (in(p.hand))          return true;
        if (in(p.judge_area))    return true;
        if (in(p.personal_pile)) return true;
        for (const auto& slot : p.equip_slots) if (in(slot)) return true;
    }
    return false;
}

void Engine::detach_card(const CardId& c) {
    if (c.raw == 0) return;
    auto& d = state_.data_;
    auto erase_from = [&](std::vector<CardId>& v) {
        auto it = std::find_if(v.begin(), v.end(),
                               [&](const CardId& x) { return x.raw == c.raw; });
        if (it != v.end()) { v.erase(it); return true; }
        return false;
    };
    if (erase_from(d.deck_pile))      return;
    if (erase_from(d.discard_pile))   return;
    if (erase_from(d.processing_area)) return;
    for (auto& p : d.players) {
        if (erase_from(p.hand))           return;
        if (erase_from(p.judge_area))     return;
        if (erase_from(p.personal_pile))  return;
        for (auto& slot : p.equip_slots)
            if (erase_from(slot))         return;
    }
}

std::vector<GameEvent> Engine::take_events() {
    std::vector<GameEvent> out;
    out.swap(pending_events_);
    return out;
}

void Engine::reduce_hp(int seat, int amount) {
    PlayerState* p = state_.player(seat);
    if (p == nullptr) return;
    // 扣减体力三时机（8.6：扣减体力前 → 扣减体力时 → 扣减 → 扣减体力后）
    {
        EffectCtx ctx;
        ctx.eng = this; ctx.src_seat = seat; ctx.target_seat = seat;
        ctx.int_arg = amount;
        ctx.timing = Timing::ReduceHpBegin; fire_timing(Timing::ReduceHpBegin, ctx);
    }
    // ★扣减体力的唯一写入点：ReduceHp 事件（apply_event 内执行 hp -= value）。
    //   修复前此处**直接扣一次** + apply_event 再扣一次 → 每次伤害扣两遍。
    GameEvent e;
    e.type = EventType::ReduceHp; e.seat = seat; e.value = amount;
    push_event(e);
    p = state_.player(seat);
    if (p == nullptr) return;
    {
        EffectCtx ctx;
        ctx.eng = this; ctx.src_seat = seat; ctx.target_seat = seat;
        ctx.int_arg = amount;
        ctx.timing = Timing::ReduceHpEnd; fire_timing(Timing::ReduceHpEnd, ctx);
    }
    p = state_.player(seat);
    if (p == nullptr) return;
    // ★濒死/死亡改为**衍生事件**（LIFO 插入结算）：由 drain_derived() 排空，
    //   使"伤害 → 濒死 → 死亡 → 奖惩"在正确的层级结算，且死亡不再早于
    //   DamageCaused/DamageSuffered（权威规则：死亡结算插入在伤害结算之后）。
    if (p->hp <= 0) {
        GameEvent dy;
        dy.type = EventType::Dying; dy.seat = seat; dy.value = p->hp;
        push_derived_event(dy);
    }
}

void Engine::enter_dying(int seat) {
    auto& d = state_.data_;
    PlayerState* p = state_.player(seat);
    if (p == nullptr) return;
    {
        EffectCtx ctx;
        ctx.eng = this; ctx.src_seat = seat; ctx.target_seat = seat;
        ctx.timing = Timing::DyingBegin; fire_timing(Timing::DyingBegin, ctx);
    }
    // ★Dying 事件由 drain_derived() 弹出时统一发出，此处不再重复 push
    //   （否则每条濒死产生两条 Dying 事件）。
    {
        EffectCtx ctx;
        ctx.eng = this; ctx.src_seat = seat; ctx.target_seat = seat;
        ctx.timing = Timing::DyingPeachWindow;
        fire_timing(Timing::DyingPeachWindow, ctx);
    }
    p = state_.player(seat);
    if (p == nullptr) return;
    // 若 PeachWindow 内的技能（如【补益】类）已把人救回，直接结束濒死
    if (p->hp >= 1) {
        EffectCtx ctx;
        ctx.eng = this; ctx.src_seat = seat; ctx.target_seat = seat;
        ctx.timing = Timing::DyingEnd; fire_timing(Timing::DyingEnd, ctx);
        return;
    }
    // ★S5.4（补齐）：多窗口循环求桃。
    //   修复前是**同步自动扫描**——不询问玩家、不循环，且 hp 被多点到负值时
    //   只补 1 点（1 血受 2 伤本需 2 张桃），玩家全程没有选择权。
    dying_.active = true;
    dying_.seat   = seat;
    dying_.idx    = 0;
    dying_.any_peach_this_round = false;
    // ★P1-4（S5 精审）：官方（规则.md L43/L46）"濒死结算时，从**当前回合角色**
    //   开始按逆时针方向依次进行响应决定是否对其使用【桃】"。
    //   修复前从**濒死者本人**开始 —— 8 人局 seat3 出牌把 seat6 打濒死时，
    //   官方顺序 3→4→5→6…，代码顺序 6→7→0…，谁先获得出桃机会（以及
    //   【补益】类技能的触发顺序）全部错位，且是纯逻辑错误、不报错。
    //   ★非任何角色回合的特例（死亡结算期间 current_seat < 0）：按权威 L63，
    //     退化为从濒死者本人起（其必在序列中，仍可自救）。
    const int anchor = d.current_seat >= 0 ? d.current_seat : seat;
    dying_.order  = ccw_order(d, anchor);
    if (!advance_dying()) {
        dying_.active = false;
        GameEvent de; de.type = EventType::Death; de.seat = seat;
        // ★P0-3：阵亡亮身份——Death 事件必须携带身份，供下发与客户端镜像。
        if (const PlayerState* dp = state_.player(seat)) de.role = dp->role;
        push_derived_event(de);
    }
}

std::vector<CardId> Engine::dying_peach_options(
    int seat, std::vector<std::string>* viewas_out,
    std::vector<uint8_t>* as_type_out, std::vector<uint8_t>* as_name_out) const {
    std::vector<CardId> out;
    const PlayerState* p = state_.player(seat);
    if (p == nullptr) return out;
    auto push_plain = [&](const CardId& c) {
        out.push_back(c);
        if (viewas_out) viewas_out->push_back(std::string());
        if (as_type_out) as_type_out->push_back(0);
        if (as_name_out) as_name_out->push_back(0);
    };
    for (const CardId& c : p->hand) {
        const CardSpec* sp = card_spec(c);
        if (sp == nullptr) continue;
        if (sp->type == CardType::BASIC &&
            sp->name == static_cast<uint8_t>(BasicName::TAO)) {
            push_plain(c);
            continue;
        }
        // ★技能代答：转化技把该牌当【桃】打出（【急救】红牌当桃）。
        //   官方"濒死求桃"允许任何能当桃使用的牌，转化技必须参与，
        //   否则华佗在濒死窗口无法救人。
        for (const auto& vd : view_as_defs()) {
            if (vd.as_type != CardType::BASIC ||
                vd.as_name != static_cast<uint8_t>(BasicName::TAO)) continue;
            if (vd.owner_hero != p->hero_id() && vd.owner_hero != "*") continue;
            if (vd.card_test && !vd.card_test(*sp)) continue;
            // ★S9 精审：【急救】"回合外"——自己回合濒死时不得用红牌当桃。
            if (!viewas_extra_ok(vd, this, seat, c)) continue;
            out.push_back(c);
            if (viewas_out) viewas_out->push_back(vd.id);
            if (as_type_out) as_type_out->push_back(static_cast<uint8_t>(vd.as_type));
            if (as_name_out) as_name_out->push_back(vd.as_name);
            break;
        }
    }
    return out;
}

void Engine::on_response_played(int responder) {
    // ★S5.4：【决斗】双方**交替**出杀——打出后换另一方出，
    //   直到某一方打不出，由**打不出的那一方**受到 1 点伤害。
    //   修复前是单轮：B 打出杀即结算完毕，A 根本不需要出，
    //   决斗退化成"有杀就免伤"，完全不符合权威规则。
    // ★抽成独立函数：主公技代打（激将/护驾）打出后走**完全相同**的后续，
    //   避免两处各写一份导致行为分叉。
    if (settle_.duel_responder >= 0) {
        const int other = settle_.duel_other;
        settle_.duel_responder = other;
        settle_.duel_other     = responder;
        if (push_duel_ask(other)) return;
    }
    ++settle_.idx; settle_.stage = 0; settle_.played = 0; settle_.wuxie_idx = 0; settle_.wuxie_net = 0; settle_.wuxie_depth = 0; settle_.wuxie_last_seat = -1; settle_.lord_call_done = false; settle_.equip_respond_done = false;
}

// ★P1-8：无懈链最大深度（防两个持无懈的玩家无限套娃把对局卡死）。
//   取 4 = 最多"锦囊 → 无懈 → 无懈 → 无懈 → 无懈"四层，实战绰绰有余。
constexpr int kWuxieMaxDepth = 4;

// ★H-20（S5 精审）：牌堆 + 弃牌堆是否还够 N 张；不够则按 8.8④ 判**平局**。
//   抽取为独立函数的原因：原判局逻辑只写在 draw_cards() 内部，而【观星】
//   "观看牌堆顶 X 张"同样会触及牌堆耗尽——修复前 api_peek_deck 用
//   min(n, size) **静默返回较少张数**，对局继续跑但观星看到的牌数不对，
//   方案书 8.13-L3「观星 5 张但牌堆+弃牌不足则平局」从未落地。
bool Engine::deck_has_enough(int n) const {
    const auto& d = state_.data_;
    return static_cast<int>(d.deck_pile.size() + d.discard_pile.size()) >= n;
}
void Engine::declare_draw_empty(const char* reason) {
    over_ = true; winner_seat_ = -1; winner_side_ = WinSide::DRAW;
    GameEvent ge; ge.type = EventType::RoundChange; ge.value = -1;
    ge.reason = (reason != nullptr) ? reason : "draw_empty";
    push_event(ge);
}

// ★H-01（S5 精审）：**装备自动响应**入口（【八卦阵】）。
//   NeedUseHook::respond 此前**全工程零调用点**——引擎只在 try_lord_call 里读
//   candidates，而八卦阵只注册了 respond → 装备八卦阵后**永不判定、防具完全失效**，
//   且装与不装行为完全一致、无任何报错（黑盒端到端测不出）。
//   与 try_lord_call 的区别：代答者是**装备者本人**（不是同势力他人），
//   故按"该座位是否装备了这件装备"匹配（owner_hero 存的是装备 code，不是武将 id）。
//   返回 true = 装备已代答（视为打出了一张所需牌）。
//   ★官方【八卦阵】是"**可以**判定"（玩家可选），当前按审查报告 S-06 登记为
//     "自动判定"简化项（判定红色即视为打出闪，非红则正常询问本人）。
bool Engine::try_equip_respond(int seat, uint8_t need_name) {
    for (const auto& h : need_use_hooks()) {
        if (h.need_name != need_name) continue;
        if (!h.from_equip) continue;              // 只处理装备产生的钩子
        if (!h.respond) continue;                 // 无代答实现 → 跳过
        if (!has_equip_code(state_.data_, seat, h.owner_hero)) continue;
        EffectCtx ctx;
        ctx.eng = this; ctx.src_seat = seat; ctx.target_seat = seat;
        ctx.timing = Timing::TurnPlay;
        // ★S9 验收：八卦阵判定若因【鬼才】挂起，由结算状态机续跑（见
        //   continue_settlement 的 equip_judge_pending 分支）。
        const JudgeConsumer saved = judge_consumer_;
        judge_consumer_ = JudgeConsumer::BAGUA;
        const bool ok = h.respond(ctx);
        judge_consumer_ = saved;
        if (ok) return true;
    }
    return false;
}

bool Engine::try_lord_call(int seat, uint8_t need_name) {
    const PlayerState* p = state_.player(seat);
    if (p == nullptr) return false;
    std::vector<int> cands;
    for (const auto& h : need_use_hooks()) {
        if (h.need_name != need_name) continue;
        if (h.owner_hero != p->hero_id()) continue;
        if (!h.candidates) continue;              // 无候选声明 → 维持原自动代答
        EffectCtx ctx;
        ctx.eng = this; ctx.src_seat = seat; ctx.target_seat = seat;
        ctx.timing = Timing::TurnPlay;
        std::vector<int> tmp;
        h.candidates(ctx, tmp);
        for (int s : tmp) {
            const PlayerState* q = state_.player(s);
            if (q == nullptr || !q->alive || s == seat) continue;
            if (find_in_hand(*q, CardType::BASIC, need_name).raw == 0) continue;  // 手上无该牌
            if (std::find(cands.begin(), cands.end(), s) != cands.end()) continue;
            cands.push_back(s);
        }
        if (!cands.empty()) {
            settle_.lord_call_done = true;
            lord_call_.active    = true;
            lord_call_.lord      = seat;
            lord_call_.hook_id   = h.id;
            lord_call_.need_name = need_name;
            lord_call_.order     = cands;
            lord_call_.idx       = 0;
            lord_call_.ctx       = ctx;
            AskContext ac;
            ac.ask_type     = AskType::YES_NO;
            ac.decider_seat = cands.front();
            ac.actor_seat   = seat;
            ac.prompt       = h.id;
            ac.min_choose   = 0; ac.max_choose = 1;
            ac.timeout_ms   = cfg_.ask_time_yes_no_ms;
            push_ask(ac);
            return true;
        }
        // ★有 candidates 声明但当前无人可代打：同样必须标记，
        //   否则 continue_settlement 每次进来都会重扫一遍。
        if (h.candidates) settle_.lord_call_done = true;
        break;
    }
    return false;
}

bool Engine::advance_dying() {
    // 一圈问完：本轮有人救 → 再开一轮（hp 可能仍 <1，需多张桃）；
    //           本轮无人救 → 死亡。
    if (dying_.idx >= dying_.order.size()) {
        if (dying_.any_peach_this_round) {
            dying_.idx = 0;
            dying_.any_peach_this_round = false;
        } else {
            GameEvent de; de.type = EventType::Death; de.seat = dying_.seat;
            if (const PlayerState* dp = state_.player(dying_.seat)) de.role = dp->role;
            push_derived_event(de);
            dying_.active = false;
            return false;
        }
    }
    while (dying_.idx < dying_.order.size()) {
        const int s = dying_.order[dying_.idx];
        ++dying_.idx;
        const PlayerState* q = state_.player(s);
        if (q == nullptr || !q->alive) continue;
        // ★S9：并行下发"哪张牌经哪个转化技当桃"，缺它则【急救】不可应答。
        std::vector<std::string> skills;
        std::vector<uint8_t> atypes, anames;
        std::vector<CardId> opts = dying_peach_options(s, &skills, &atypes, &anames);
        if (opts.empty()) continue;                 // 无桃可出 → 跳过（不算放弃）
        AskContext ac;
        ac.ask_type     = (s == dying_.seat) ? AskType::RESPOND_TAO_SELF
                                             : AskType::RESPOND_TAO_OTHER;
        ac.decider_seat = s;
        ac.actor_seat   = dying_.seat;
        ac.prompt       = "dying_peach";
        ac.option_cards = std::move(opts);
        ac.option_viewas_skill = std::move(skills);
        ac.option_as_type      = std::move(atypes);
        ac.option_as_name      = std::move(anames);
        ac.min_choose   = 0;
        ac.max_choose   = 1;
        ac.timeout_ms   = cfg_.ask_time_respond_ms;
        push_ask(ac);
        return true;                                 // 已压 Ask → 挂起
    }
    // 无人有桃可出 → 死亡
    GameEvent de; de.type = EventType::Death; de.seat = dying_.seat;
    if (const PlayerState* dp = state_.player(dying_.seat)) de.role = dp->role;
    push_derived_event(de);
    dying_.active = false;
    return false;
}

void Engine::on_death(int seat) {
    PlayerState* p = state_.player(seat);
    if (p == nullptr) return;
    {
        EffectCtx ctx;
        ctx.eng = this; ctx.src_seat = seat; ctx.target_seat = seat;
        ctx.timing = Timing::DeathBeforeReveal; fire_timing(Timing::DeathBeforeReveal, ctx);
    }
    p->role_revealed = true;    // ★阵亡亮身份（8.6 / 8.9.3）
    // ★Death 事件由 drain_derived() 弹出时统一发出，此处不再重复 push。
    {
        EffectCtx ctx;
        ctx.eng = this; ctx.src_seat = seat; ctx.target_seat = seat;
        ctx.timing = Timing::DeathAfterReveal; fire_timing(Timing::DeathAfterReveal, ctx);
        ctx.timing = Timing::DeathAt;          fire_timing(Timing::DeathAt, ctx);
    }
    // ★P0-3（S5.4 审查）：死亡弃牌必须**按牌的实际来源**标注 from_area。
    //   修复前手牌/装备/判定区一律标成 HAND，后果有两方面：
    //     ①【枭姬】"失去**装备区**的牌后摸两张"永不触发（condition 判 from_area==EQUIP）；
    //     ②【连营】"失去手牌后摸一张"会被**装备/判定牌**的离开误触发。
    //   二者互为镜像，标注错一个就同时坏两个技能。
    std::vector<CardId> all_hand = p->hand;
    std::vector<CardId> all_equip;
    for (const auto& slot : p->equip_slots) all_equip.insert(all_equip.end(), slot.begin(), slot.end());
    std::vector<CardId> all_judge = p->judge_area;
    p->hand.clear();
    for (auto& slot : p->equip_slots) slot.clear();
    p->judge_area.clear();
    for (const auto& c : all_hand)  move_to_discard(c, "death", CardArea::HAND, seat);
    for (const auto& c : all_equip) move_to_discard(c, "death", CardArea::EQUIP, seat);
    for (const auto& c : all_judge) move_to_discard(c, "death", CardArea::JUDGE, seat);
    // ★S5.4：死亡奖惩链（权威规则：反贼阵亡→击杀者摸 3 张；主公杀死忠臣→
    //   主公弃置所有牌）。判定依据是**状态里的 RoleId**，不是模式标识串，
    //   故不违反 8.6.2 的 CI 红线（engine.cpp 内无任何模式标识）。
    {
        auto& d = state_.data_;
        const int killer = d.last_damage_source_seat;
        if (p->role == RoleId::REBEL && killer >= 0 && killer != seat) {
            const PlayerState* kp = state_.player(killer);
            if (kp != nullptr && kp->alive) draw_cards(killer, 3);
        } else if (p->role == RoleId::LOYAL && killer >= 0 && killer == d.lord_seat) {
            PlayerState* lp = state_.player(d.lord_seat);
            if (lp != nullptr && lp->alive) {
                // ★P0-3：同死亡弃牌，手牌与装备分别标注（否则【枭姬】/【连营】互串）
                std::vector<CardId> drop_hand = lp->hand;
                std::vector<CardId> drop_equip;
                for (const auto& slot : lp->equip_slots)
                    drop_equip.insert(drop_equip.end(), slot.begin(), slot.end());
                lp->hand.clear();
                for (auto& slot : lp->equip_slots) slot.clear();
                for (const auto& c : drop_hand)  move_to_discard(c, "punish", CardArea::HAND, d.lord_seat);
                for (const auto& c : drop_equip) move_to_discard(c, "punish", CardArea::EQUIP, d.lord_seat);
            }
        }
    }
    {
        EffectCtx ctx;
        ctx.eng = this; ctx.src_seat = seat; ctx.target_seat = seat;
        ctx.timing = Timing::DeathAfter; fire_timing(Timing::DeathAfter, ctx);
    }
    check_game_over();
}

// B-STATE 红线回写入口（8.11）：会话层改 Seat 后必须同步 PlayerState。
void Engine::set_player_flag(int seat, bool trustee, bool fled) {
    // ★P0-2：fled 置位后立即重评胜负（纵深防御）。
    //   仅靠会话层调用 reevaluate_game_over() 会漏掉"引擎内部置位"的路径；
    //   放在这里则任何一处写 fled 都会触发 8.8⑤ 的全逃跑判定。
    struct Scope {
        Engine* e;
        bool    fled;
        ~Scope() { if (e != nullptr && fled) e->reevaluate_game_over(); }
    } scope{this, fled};

    PlayerState* p = state_.player(seat);
    if (p == nullptr) return;
    p->trustee = trustee;
    p->fled    = fled;
}

void Engine::set_left_after_death(int seat, bool v) {
    PlayerState* p = state_.player(seat);
    if (p == nullptr) return;
    p->left_after_death = v;
}

// ★P1-5（S5 精审）：方案书 8.11 B13 明确要求两支共用 `engine_.cancel_all_asks()`
//   （在 pve_mode() 判断**之前**调用，普通场/PVE 都执行）。
//   修复前 Engine **不存在**该方法（grep 命中 0），end_game() 也未做任何清理 →
//   终局时引擎 pending_stack_ 与会话 pending_stack_ 残留。当前靠 alive_=false
//   屏蔽（on_tick 首行 return）属侥幸；S6 一旦引入终局结算延迟队列或观战，
//   残留 Ask 就会变成悬挂状态。
//   ★不触发 popped 监听：终局清理不是"玩家作答"，不得让会话误认为 Ask 被应答。
void Engine::cancel_all_asks() {
    // ★不触发 ask_popped_listener_：终局清理不是"玩家作答"，
    //   若触发会让会话误以为 Ask 被应答而弹错栈（P1-7 同源问题）。
    pending_stack_.clear();
    pending_trigger_.active          = false;
    pending_trigger_.awaiting_second = false;
    pending_trigger_.second_stage    = 0;
    hero_pick_pending_.clear();
    trigger_suspended_               = false;
    hero_pick_lord_first_            = false;
    hero_pick_all_open_              = false;
    pending_judge_                   = PendingJudge{};
    judge_result_override_valid_     = false;
    judge_consumer_                  = JudgeConsumer::NONE;
    cur_effect_ctx_                  = nullptr;
    delayed_judge_pending_           = false;
    lord_call_.active                = false;
    dying_.active                    = false;
    skip_current_phase_              = false;
}

// ★P0-2（S5 精审）：**对外的"重新评估胜负"入口**。
//   为什么需要：check_game_over() 是私有的，只在 on_death / 伤害管线 /
//   continue_settlement 三处被调用。而 8.8 第 5 点【全逃跑】判定
//   "判定口径达成 → **立即结束对局**"依赖 fled 置位——
//   set_player_flag() 只写 trustee/fled、**从不调用 check_game_over()**。
//   后果：8 人局 7 人相继逃跑后，若剩余 1 人不再产生伤害/死亡事件，
//   对局**永不结束**（座席与定时器长期占用），正是 8.8⑤ 要避免的场景。
//   GameSession 在"宽限到期 / 主动离开 / 断线置位"后调用本函数。
void Engine::reevaluate_game_over() {
    if (over_) return;
    check_game_over();
}

void Engine::check_game_over() {
    // 8.6.2：胜负判定**全部经 rules_->judge**，引擎内无模式分支
    if (rules_ != nullptr) {
        const WinSide w = rules_->judge(state_.data_);
        if (w != WinSide::NONE) {
            over_ = true;
            winner_side_ = w;
            winner_seat_ = -1;
            for (const auto& q : state_.data_.players)
                if (q.alive && q.role == RoleId::LORD) winner_seat_ = q.seat;
            return;
        }
    }
    if (state_.alive_count() <= 1) {      // 兜底（无 rules_ 时）
        over_ = true;
        winner_seat_ = -1;
        for (const auto& q : state_.data_.players) if (q.alive) winner_seat_ = q.seat;
    }
}

void Engine::deal_damage(int from, int to, int amount, const CardId& src_card) {
    api_damage(from, to, amount, src_card, 0, "damage");
}

bool Engine::apply_card_effect(int seat, const CardId& c, const std::vector<int>& targets) {
    const CardSpec* sp = card_spec(c);
    if (sp == nullptr) return false;
    if (sp->type == CardType::BASIC) {
        if (sp->name == static_cast<uint8_t>(BasicName::SHA)) {
            PlayerState* me = state_.player(seat);
            if (me != nullptr) ++me->sha_used;
            if (targets.empty()) return false;
            const int tgt = targets.front();
            PlayerState* t = state_.player(tgt);
            if (t == nullptr || !t->alive) return false;
            // ★S5.2：【闪】由 RESPOND_SHAN Ask 决定，此处不再自动扫描
            //   （若调用到此说明目标无闪或已放弃响应）
            deal_damage(seat, tgt, 1, c);
            return true;
        }
        if (sp->name == static_cast<uint8_t>(BasicName::TAO)) {
            // ★S5 精审第 6 节②：【桃】已注册 CardEffect 并走
            //   `run_card_settlement_as()`（S5.4 补齐），本分支**是死代码**
            //   ——它仍是旧的"只给自己回血"语义，且**直接改 hp 而不走
            //   api_recover**（绕过 TAO_RECOVER_BONUS，【救援】加成会丢失）。
            //   保留它会形成"双写路径"：同一张桃有两条互不相同的结果实现，
            //   后人改一处漏一处必然产生分叉。故改为转发到正式路径。
            PlayerState* me = state_.player(seat);
            if (me == nullptr || me->hp >= me->max_hp) return false;
            api_recover(seat, 1, "tao");
            return true;
        }
        return false;
    }
    // 装备牌：处理区 → 装备槽；原同槽装备留在处理区等待冲刷
    int slot = -1;
    switch (sp->type) {
        case CardType::EQUIP_WEAPON:      slot = static_cast<int>(EquipSlot::WEAPON); break;
        case CardType::EQUIP_ARMOR:       slot = static_cast<int>(EquipSlot::ARMOR); break;
        case CardType::EQUIP_HORSE_MINUS: slot = static_cast<int>(EquipSlot::HORSE_MINUS); break;
        case CardType::EQUIP_HORSE_PLUS:  slot = static_cast<int>(EquipSlot::HORSE_PLUS); break;
        case CardType::EQUIP_TREASURE:    slot = static_cast<int>(EquipSlot::TREASURE); break;
        default: return false;
    }
    PlayerState* me = state_.player(seat);
    if (me == nullptr) return false;
    auto pit = std::find_if(state_.data_.processing_area.begin(),
                            state_.data_.processing_area.end(),
                            [&](const CardId& x) { return x.raw == c.raw; });
    if (pit == state_.data_.processing_area.end()) return false;
    state_.data_.processing_area.erase(pit);
    const std::vector<CardId> old = me->equip_slots[slot];
    me->equip_slots[slot].clear();
    detach_card(c);   // ★不变量：入区前先从其它区域摘除
    me->equip_slots[slot].push_back(c);
    // ★P0-3（S5.4 审查）：被替换下来的装备**必须产生 CardsMove* 时机**（from=EQUIP）。
    //   修复前直接塞进处理区、不 fire，导致【枭姬】"失去装备区里的一张牌后
    //   摸两张"**永不触发**（其 condition 判 ctx.from_area == CardArea::EQUIP）。
    for (const auto& o : old) {
        if (o.raw == 0) continue;
        fire_cards_move(seat, CardArea::EQUIP, CardArea::PROCESSING, 1, "equip_replace");
        detach_card(o);   // ★不变量：入区前先从其它区域摘除
        state_.data_.processing_area.push_back(o);
        GameEvent mv; mv.type = EventType::MoveCards; mv.seat = seat; mv.card = o;
        mv.from_area = CardArea::EQUIP; mv.to_area = CardArea::PROCESSING;
        mv.count = 1; mv.reason = "equip_replace";
        push_event_mirror(mv);
    }
    GameEvent eq; eq.type = EventType::Equip; eq.seat = seat; eq.card = c; eq.value = slot;
    // ★必须用 mirror：装备入槽已由本函数手工完成，若再走 push_event 会触发
    //   apply_event 的 Equip 分支**再 push 一次** → 同一张装备在槽内出现两份
    //   （实测 seat2 武器槽 = {119104, 119104}，牌总数 108→109）。
    //   与 MoveCards 同属"手工移动 + 事件二次应用"的双重应用问题。
    push_event_mirror(eq);
    return true;
}

void Engine::run_phase_draw() {
    auto& d = state_.data_;
    const int seat = d.current_seat;
    // ★S5.4：摸牌阶段必须触发 DrawBefore / DrawAfter——【英姿】【突袭】【裸衣】
    //   全部订阅 DrawBefore。修复前该时机从未触发（S5.3 审查 B1 的同类问题）。
    {
        EffectCtx dc;
        dc.eng = this; dc.src_seat = seat; dc.target_seat = seat;
        dc.timing = Timing::PhaseBetween_Judge_Draw;
        fire_timing(Timing::PhaseBetween_Judge_Draw, dc);
        if (trigger_suspended_) return;
    }
    if (skip_draw_once_) { skip_draw_once_ = false; }
    else {
        int n = 2 + rule_mod_sum(d, seat, RuleModKind::DRAW_COUNT) + draw_mod_;
        if (n < 0) n = 0;
        draw_cards(seat, n);
    }
    draw_mod_ = 0;
    {
        EffectCtx dc;
        dc.eng = this; dc.src_seat = seat; dc.target_seat = seat;
        dc.timing = Timing::PhaseBetween_Draw_Play;
        fire_timing(Timing::PhaseBetween_Draw_Play, dc);
    }
}

// ★S5.4：消耗的实际支付。此前只有 CostExecutable **判定**能否支付，
//   没有任何地方真正扣除——有消耗的技能（苦肉/结姻/克己）会"白嫖"消耗。
void Engine::apply_cost(const Cost& c, EffectCtx& ctx) {
    if (c.discard_n > 0) {
        PlayerState* p = state_.player(ctx.src_seat);
        if (p == nullptr) return;
        // ★A-6（S5 精审）：原实现**只遍历 p->hand**，完全忽略 discard_filter 的
        //   from_equip / from_judge。而 CostExecutable()（skill_db.cpp）是按
        //   **三个区域**统计可用张数的 —— 判定与执行口径不一致：
        //   一旦出现"弃装备/弃判定牌"类消耗，会出现"判定可发动、执行却弃不掉"
        //   （消耗已扣、效果照发 → 牌数不守恒）。标准包所有 Cost 只用 from_hand
        //   故尚未触发，但扩展包必踩。
        //   现按与 CostExecutable **完全相同的顺序与过滤条件**收集并弃置。
        //   ★执行顺序：手牌 → 装备 → 判定区（与判定侧 avail 统计顺序一致）。
        std::vector<CardId> drop;
        auto try_push = [&](const CardId& cd) {
            if (static_cast<int>(drop.size()) >= c.discard_n) return;
            if (cd.raw == 0) return;
            const CardSpec* sp = card_spec(cd);
            if (sp == nullptr) return;
            if (c.discard_filter.type_only && sp->type != c.discard_filter.type) return;
            if (c.discard_filter.name_filter_on && sp->name != c.discard_filter.name_only)
                return;
            drop.push_back(cd);
        };
        if (c.discard_filter.from_hand) {
            for (const auto& cd : p->hand) try_push(cd);
        }
        if (c.discard_filter.from_equip) {
            for (const auto& slot : p->equip_slots)
                for (const auto& cd : slot) try_push(cd);
        }
        if (c.discard_filter.from_judge) {
            for (const auto& cd : p->judge_area) try_push(cd);
        }
        // ★弃置执行同样必须跨区域：discard_from_hand() 只从 p->hand 摘除，
        //   对装备/判定区的牌会**静默跳过**（牌留在原区域却被计入消耗，
        //   等于凭空造牌）。故统一走 detach_card（跨区域摘除）+ move_to_discard。
        if (!drop.empty()) {
            fire_cards_move(ctx.src_seat, CardArea::HAND, CardArea::DISCARD,
                            static_cast<int>(drop.size()), "discard");
            for (const CardId& cd : drop) {
                // ★S9 修复：from_area 必须按牌的实际位置填写，seat 必须是付费者。
                //   固定写 (HAND, -1) 会让"弃装备/弃判定牌"被客户端误当成手牌移除，
                //   且失去归属 → 客户端手牌镜像与 hand_count 双双漂移。
                CardArea from = CardArea::HAND;
                const auto has = [&](const std::vector<CardId>& v) {
                    return std::any_of(v.begin(), v.end(),
                                       [&](const CardId& x) { return x.raw == cd.raw; });
                };
                if (!has(p->hand)) {
                    if (has(p->judge_area)) from = CardArea::JUDGE;
                    else {
                        for (const auto& slot : p->equip_slots) {
                            if (has(slot)) { from = CardArea::EQUIP; break; }
                        }
                    }
                }
                detach_card(cd);
                move_to_discard(cd, "discard", from, ctx.src_seat);
            }
        }
    }
    if (c.lose_hp > 0) {
        const PlayerState* p = state_.player(ctx.src_seat);
        if (p != nullptr && p->hp > c.lose_hp) api_lose_hp(ctx.src_seat, c.lose_hp, "cost");
    }
    if (c.skip_phase) {
        // ★S9 验收修复：Cost.skip_phase 的语义是"跳过**当前**阶段"（cost.h ⑥）。
        //   修复前把当前阶段号塞进 skipped_phases_，而该表只在 advance_phase()
        //   **进入下一阶段**时被查——于是【克己】跳掉的是**下一回合**的弃牌阶段，
        //   本回合弃牌照常进行（技能完全失效），且不产生任何事件、
        //   L3 触达清单把它误判为死钩子。
        //   现在：①先广播一条带技能章（execute_skill_now 已置位）的 PhaseChange，
        //            把"阶段被跳过"这一事实写进事件流（协议侧 field 2 = skill）；
        //         ②置 skip_current_phase_，由 step() 在应答/结算清空后推进阶段。
        GameEvent e;
        e.type = EventType::PhaseChange;
        e.value = static_cast<int>(state_.data_.current_phase);
        e.reason = "skip_phase";
        push_event(e);
        skip_current_phase_ = true;
    }
    if (c.skip_draw_phase) skip_draw_once_ = true;
    if (c.draw_minus > 0) draw_mod_ -= c.draw_minus;
}

void Engine::run_phase_play() {
    auto& d = state_.data_;
    // 出牌阶段空闲点：下发 USE_CARD Ask（可选项 = 手牌中当前可用的牌）；空手也发，
    // 由玩家选择"结束出牌阶段"（pass）。
    // ★B1：TurnPlay = 出牌阶段空闲点（8.6）——主动技与"使用牌"均订阅此时机
    {
        EffectCtx tc;
        tc.eng = this; tc.src_seat = d.current_seat; tc.target_seat = d.current_seat;
        tc.timing = Timing::TurnPlay;
        fire_timing(Timing::TurnPlay, tc);
        if (over_) return;
        if (trigger_suspended_) return;   // ★S5.4：等"是否发动技能"的应答
    }
    AskContext ctx;
    ctx.ask_type = AskType::USE_CARD;
    ctx.decider_seat = d.current_seat;
    ctx.actor_seat = d.current_seat;
    ctx.prompt = "play_phase";
    ctx.min_choose = 0;
    ctx.max_choose = 1;
    ctx.target_min = 0;
    // ★P1-2（S5.6 审查）：target_max 必须来自**牌自身声明**的 max_targets。
    //   修复前恒为 seat_count-1（8 人局 = 7），导致 CardEffect::target.max_targets
    //   成为全工程零读取的死字段：一次【杀】可被指定 7 个目标，服务端也不拒绝。
    //   精确值在下方收集完 option_cards 后回填（需逐个查 CardEffect）。
    ctx.target_max = 1;
    {
        const PlayerState* p = state_.player(d.current_seat);
        if (p != nullptr) {
            // ★必须带引擎指针：LegalityHook（如同疾）需要反查距离/攻击范围
            Query q(state_, this);
            for (const auto& c : p->hand) {
                const CardSpec* sp = card_spec(c);
                if (sp == nullptr) continue;
                UseSpec u; u.card = c; u.type = sp->type; u.name = sp->name;
                if (q.can_use(d.current_seat, u)) ctx.option_cards.push_back(c);
            }
            // ★S5.4：原牌之外，还能用**转化技**打出的牌（武圣/龙胆/倾国/奇袭）。
            //   并行数组与 option_cards 等长：前段（原牌）skill 为空串 = 按原牌使用。
            const std::size_t base = ctx.option_cards.size();
            ctx.option_group_id.resize(base, 0);
            ctx.option_viewas_skill.resize(base);
            ctx.option_as_type.resize(base, 0);
            ctx.option_as_name.resize(base, 0);
            collect_viewas_options(d.current_seat, ctx);
        }
    }
    // ★P1-2：按当前可用牌逐个取 CardEffect::target.max_targets，
    //   叠加 EXTRA_TARGET_COUNT（【方天画戟】+2）后取最大值。
    //   修复前【方天画戟】的 +2 加在恒为 seat_count-1 的 target_max 上，
    //   毫无效果（装与不装没区别）；改从"基础值 1"起算后才能真正生效。
    {
        int tmax = 1;
        for (const auto& c : ctx.option_cards) {
            const CardSpec* csp = card_spec(c);
            if (csp == nullptr) continue;
            const CardEffect* ce = card_effect(csp->type, csp->name);
            if (ce == nullptr) continue;
            int m = ce->target.max_targets;
            if (m <= 0) m = 1;
            EffectCtx fc;
            fc.eng = this; fc.src_seat = d.current_seat;
            fc.timing = Timing::TurnPlay; fc.card = c;
            m += rule_mod_sum(d, d.current_seat, RuleModKind::EXTRA_TARGET_COUNT, &fc);
            if (m > tmax) tmax = m;
        }
        ctx.target_max = tmax;
    }
    push_ask(ctx);
}

void Engine::run_phase_discard() {
    auto& d = state_.data_;
    PlayerState* p = state_.player(d.current_seat);
    if (p == nullptr) { advance_phase(); return; }
    // ★H-19（S5 精审）：手牌上限必须走 api_hand_limit()，它会叠加 HAND_LIMIT 类
    //   RuleMod（【妄尊】"令主公本回合手牌上限 -1"）。修复前此处硬编码 `p->hp`，
    //   使 api_hand_limit() **全工程零调用点**、妄尊的上限修正完全无效
    //   （"注册≠生效"复发：S5.4 修了"未注册"，唯一消费点却没接）。
    const int limit = api_hand_limit(d.current_seat);
    const int over = static_cast<int>(p->hand.size()) - limit;
    if (over <= 0) { advance_phase(); return; }
    AskContext ctx;
    ctx.ask_type = AskType::DISCARD;
    ctx.decider_seat = d.current_seat;
    ctx.actor_seat = d.current_seat;
    ctx.prompt = "discard_phase";
    ctx.option_cards = p->hand;
    ctx.min_choose = over;
    ctx.max_choose = over;
    ctx.timeout_ms = cfg_.ask_time_discard_ms;
    push_ask(ctx);
}

void Engine::advance_phase() {
    auto& d = state_.data_;
    int idx = -1;
    for (std::size_t i = 0; i < d.phase_list.size(); ++i)
        if (d.phase_list[i] == d.current_phase) { idx = static_cast<int>(i); break; }
    if (idx < 0 || static_cast<std::size_t>(idx) + 1 >= d.phase_list.size()) {
        end_turn();
        return;
    }
    {
        EffectCtx pc;
        pc.eng = this; pc.src_seat = d.current_seat; pc.target_seat = d.current_seat;
        pc.timing = Timing::PhaseEnd;
        fire_timing(Timing::PhaseEnd, pc);
    }
    d.current_phase = d.phase_list[static_cast<std::size_t>(idx) + 1];
    {
        EffectCtx pc;
        pc.eng = this; pc.src_seat = d.current_seat; pc.target_seat = d.current_seat;
        pc.timing = Timing::PhaseBefore;
        fire_timing(Timing::PhaseBefore, pc);
    }
    // ★S5.3：延时锦囊跳过的阶段（乐不思蜀 → 出牌阶段）在此置 SKIPPED
    const int pv = static_cast<int>(d.current_phase);
    auto sit = std::find(skipped_phases_.begin(), skipped_phases_.end(), pv);
    if (sit != skipped_phases_.end()) {
        skipped_phases_.erase(sit);
        d.current_phase = Phase::SKIPPED;
    }
    GameEvent e; e.type = EventType::PhaseChange; e.value = pv;
    push_event(e);
    {
        EffectCtx pc;
        pc.eng = this; pc.src_seat = d.current_seat; pc.target_seat = d.current_seat;
        pc.timing = Timing::PhaseStart;
        fire_timing(Timing::PhaseStart, pc);
    }
}

void Engine::begin_turn() {
    auto& d = state_.data_;
    // ★H-03（S5 精审）：回合开始清空本回合的**阶段作用域计数器**（双保险，
    //   与 end_turn 一起保证【仁德】"本阶段"计数不跨回合累计）。
    if (d.current_seat >= 0) api_clear_phase_counters(d.current_seat);
    // ★liveness 修复（S9 50 局验收实测）：**轮次锚点座位阵亡后必须重新锚定**。
    //   round_start_seat_ 原本只在 start() 里赋值一次，一旦那名角色阵亡，
    //   行动顺序再也轮不到他 → `d.current_seat == round_start_seat_` 永不成立
    //   → round_no 冻结 → 下面的回合上限（8.8 liveness 保证）**完全失效**：
    //   残局僵持（如【青囊】回血 + 【遗计】补牌，双方都打不死对方）的对局
    //   永不终止，客户端只能撞 --max-rounds 异常退出，"连续 50 局全 0 退出码"
    //   必然失败。重新锚定到"锚点之后第一个存活座位"，每轮仍恰好递增一次。
    if (round_start_seat_ >= 0 && round_start_seat_ < d.seat_count) {
        const PlayerState* anchor = state_.player(round_start_seat_);
        if (anchor == nullptr || !anchor->alive) {
            for (int k = 1; k <= d.seat_count; ++k) {
                const int s = (round_start_seat_ + k) % d.seat_count;
                const PlayerState* p = state_.player(s);
                if (p != nullptr && p->alive) { round_start_seat_ = s; break; }
            }
        }
    }
    if (turns_started_ > 0 && d.current_seat == round_start_seat_) {
        ++d.round_no;
        GameEvent re;
        re.type = EventType::RoundChange; re.value = d.round_no; re.reason = "round_start";
        push_event(re);
        // ★S6 千局压测（第五轮）：**回合上限 → 平局**（8.8 新增条款）。
        //   放在 round_no 递增之后、本回合任何阶段推进之前，保证"第 N 回合打完
        //   才结束"，不会打断正在进行的回合。
        //   ★为什么是平局而不是"按剩余体力判胜负"：官方线上版即判和局，
        //     且引入"体力裁决"等于新增一套方案书未定义的胜负口径，
        //     会让 8.8 的四种结局（主忠/反贼/内奸/平局）之外多出一种。
        if (cfg_.max_rounds > 0 && d.round_no > cfg_.max_rounds) {
            declare_draw_empty("round_limit");
            return;
        }
    }
    ++turns_started_;

    d.phase_list = base_phase_list_;
    turn_skipped_ = false;
    // ★P0-5：回合级标记随回合开始清空（【裸衣】的"本回合伤害+1"不得跨回合）
    turn_flags_.clear();
    extra_sha_ = ExtraSha{};      // ★S5.6：防跨回合污染（青龙偃月刀追加杀）

    // ★B1：TurnBefore 时机（8.6）——翻面判定与"回合开始前"类技能挂此时机
    {
        EffectCtx tc;
        tc.eng = this; tc.src_seat = d.current_seat; tc.target_seat = d.current_seat;
        tc.timing = Timing::TurnBefore;
        fire_timing(Timing::TurnBefore, tc);
    }
    {
        GameEvent e; e.type = EventType::TurnChange; e.seat = d.current_seat;
        e.reason = "turn_before"; push_event(e);
    }

    PlayerState* p = state_.player(d.current_seat);
    if (p != nullptr) {
        if (p->flipped) {                       // 翻面骨架（8.5）
            // ★B16 强制约定：先改状态并写入 Flip 事件，再触发 FlipAfter 时机，
            //   保证回调内读到的 flipped 已是新值（否则读到旧值，【解围】类技能全错）。
            p->flipped = false;
            {
                GameEvent fe; fe.type = EventType::Flip; fe.seat = d.current_seat; fe.value = 0;
                push_event(fe);
            }
            {
                EffectCtx fc; fc.eng = this; fc.src_seat = d.current_seat;
                fc.target_seat = d.current_seat; fc.timing = Timing::FlipAfter;
                fire_timing(Timing::FlipAfter, fc);
            }
            for (auto& ph : d.phase_list) ph = Phase::SKIPPED;
            d.current_phase = Phase::SKIPPED;
            turn_skipped_ = true;
            {
                EffectCtx tc;
                tc.eng = this; tc.src_seat = d.current_seat;
                tc.target_seat = d.current_seat;
                tc.timing = Timing::TurnStart;
                fire_timing(Timing::TurnStart, tc);
            }
            {
                GameEvent e; e.type = EventType::TurnChange; e.seat = d.current_seat;
                e.reason = "turn_start"; push_event(e);
            }
            return;
        }
        p->sha_used = 0;
    }

    d.current_phase = Phase::PREPARE;
    {
        EffectCtx tc;
        tc.eng = this; tc.src_seat = d.current_seat; tc.target_seat = d.current_seat;
        tc.timing = Timing::TurnStart;
        fire_timing(Timing::TurnStart, tc);
    }
    // ★P0（L5 覆盖率暴露）：**准备阶段（PREPARE）的 PhaseStart 必须在这里 fire**。
    //   PhaseStart 的唯一调用点在 advance_phase() 内，而 advance_phase() 是从
    //   PREPARE → JUDGE 时才第一次执行——也就是说 PREPARE 作为回合的第一个阶段，
    //   **从未**收到过 PhaseStart。
    //   后果：三个挂 `PhaseStart + 条件 phase==PREPARE` 的技能**完全失效**
    //   （不报错、不崩溃、黑盒极难发现）：
    //     【观星】诸葛亮、【洛神】甄姬、【妄尊】袁术。
    //   这正是 L5 覆盖率清单把它们列为"未触达"的根因——不是"需特定局面"，
    //   是**触发时机根本不存在**。
    //   ★翻面跳过回合的分支（上面 `if (p->flipped)`）已 return，不会走到这里，
    //     故 SKIPPED 回合不会误触发。
    {
        EffectCtx pc;
        pc.eng = this; pc.src_seat = d.current_seat; pc.target_seat = d.current_seat;
        pc.timing = Timing::PhaseStart;
        fire_timing(Timing::PhaseStart, pc);
    }
    {
        GameEvent e; e.type = EventType::PhaseChange; e.value = static_cast<int>(Phase::PREPARE);
        push_event(e);
    }
    {
        GameEvent e; e.type = EventType::TurnChange; e.seat = d.current_seat;
        e.reason = "turn_start"; push_event(e);
    }
}

void Engine::end_turn() {
    auto& d = state_.data_;
    // ★H-03（S5 精审）：回合结束清空本回合的**阶段作用域计数器**。
    //   【仁德】"**本阶段**以此法给出第二张或更多时回复 1 点"——计数必须随阶段/回合
    //   归零；不清零会让后续回合继续累计回血（无限回血）。
    if (d.current_seat >= 0) api_clear_phase_counters(d.current_seat);
    {
        EffectCtx tc;
        tc.eng = this; tc.src_seat = d.current_seat; tc.target_seat = d.current_seat;
        tc.timing = Timing::TurnEnd;
        fire_timing(Timing::TurnEnd, tc);
    }
    {
        GameEvent e; e.type = EventType::TurnChange; e.seat = d.current_seat;
        e.reason = "turn_end"; push_event(e);
    }
    {
        GameEvent e; e.type = EventType::TurnChange; e.seat = d.current_seat;
        e.reason = "turn_after"; push_event(e);
    }
    {
        EffectCtx tc;
        tc.eng = this; tc.src_seat = d.current_seat; tc.target_seat = d.current_seat;
        tc.timing = Timing::TurnAfter;
        fire_timing(Timing::TurnAfter, tc);
    }
    if (!d.round_queue.empty()) {
        const int cur = d.round_queue.front();
        d.round_queue.pop_front();
        d.round_queue.push_back(cur);
    }
    const int next = d.round_queue.empty() ? d.current_seat : d.round_queue.front();
    d.current_seat = next_alive_seat(d, next);
    begin_turn();
}

StepResult Engine::step() {
    if (!started_) {
        if (hero_pick_phase()) return StepResult::HERO_PICK;
        return StepResult::CONTINUE;
    }
    if (over_) return StepResult::GAME_OVER;
    if (!pending_stack_.empty()) return StepResult::NEED_ANSWER;
    // ★S9 验收：判定恢复。改判窗口/判定后时机的 Ask 已全部答完 → 完成判定
    //   （判牌进弃牌堆）并续跑被打断的消费者（技能效果 / 延时锦囊 / 八卦阵）。
    if (pending_judge_.active && !trigger_suspended_) {
        const StepResult jr = resume_pending_judge();
        if (over_) return StepResult::GAME_OVER;
        if (jr != StepResult::CONTINUE) return jr;
    }
    // ★插入结算优先：衍生事件栈非空时先排空（LIFO），再推进阶段
    if (!event_stack_.empty()) {
        drain_derived();
        if (over_) return StepResult::GAME_OVER;
        if (!pending_stack_.empty()) return StepResult::NEED_ANSWER;
    }
    auto& d = state_.data_;
    // ★S5.3：牌使用结算（多目标响应链）优先于阶段推进——结算未完成不得推进阶段
    if (settle_.active) return continue_settlement();

    // ★S9：Cost.skip_phase 的"跳过当前阶段"在此消费（见 apply_cost 注释）。
    //   ★必须等 pending/结算都清空后再推进：技能应答本身挂在这个阶段上，
    //     提前 advance 会让应答晚到的事件落在错误的阶段上下文里。
    if (skip_current_phase_) {
        skip_current_phase_ = false;
        advance_phase();
        if (over_) return StepResult::GAME_OVER;
        return pending_stack_.empty() ? StepResult::CONTINUE : StepResult::NEED_ANSWER;
    }

    switch (d.current_phase) {
        // ★同上（PREPARE 的 PhaseStart 已在回合开始时 fire）：若阶段内有触发技
        //   挂起（如【观星】的二次询问），必须立即停在当前阶段等待应答，
        //   与 JUDGE/DRAW 分支同口径（8.6"遇 Ask 立即停"）。
        case Phase::PREPARE:
            if (trigger_suspended_) return StepResult::NEED_ANSWER;
            advance_phase();
            break;
        // ★P2-5（S5 精审）：方案书 8.6"遇 Ask 立即停"。
        //   修复前 JUDGE / DRAW 阶段跑完就无条件 advance_phase()，不检查
        //   trigger_suspended_ —— 若阶段内有时机触发技挂起（标准包暂无，
        //   扩展包如【落英】【涉猎】会挂在判定/摸牌时机），会**跳过该阶段
        //   剩余的交互**直接推进。PLAY 分支本就是 `return NEED_ANSWER`，
        //   其余阶段同样必须遵守。
        case Phase::JUDGE:
            run_phase_judge();
            // ★S9 验收：判定挂起期间绝不推进阶段——恢复后还要回到本阶段
            //   用正确座位补做延时锦囊的"命中/流转"。
            if (trigger_suspended_ || pending_judge_.active)
                return StepResult::NEED_ANSWER;
            advance_phase();
            break;
        case Phase::DRAW:
            run_phase_draw();
            if (trigger_suspended_) return StepResult::NEED_ANSWER;
            advance_phase();
            break;
        case Phase::PLAY:    run_phase_play();  return StepResult::NEED_ANSWER;
        case Phase::DISCARD: run_phase_discard(); break;
        case Phase::FINISH:  end_turn(); break;
        case Phase::SKIPPED: end_turn(); break;
        default:             advance_phase(); break;
    }
    if (over_) return StepResult::GAME_OVER;
    return pending_stack_.empty() ? StepResult::CONTINUE : StepResult::NEED_ANSWER;
}

bool Engine::validate_answer(int seat, const AnswerPayload& ans) const {
    if (pending_stack_.empty()) return false;
    const PendingAsk& top = pending_stack_.back();
    if (top.decider_seat != seat) return false;
    const PlayerState* p = state_.player(seat);
    if (p == nullptr) return false;
    for (const auto& c : ans.chosen_cards) {
        if (std::find_if(p->hand.begin(), p->hand.end(),
                         [&](const CardId& x) { return x.raw == c.raw; }) != p->hand.end())
            continue;                                  // 在自己手牌里：合法
        // ★S5.4（补齐）：二次询问可能要求从**他人**手牌中选牌
        //   （【反馈】"获得来源的一张手牌"、技能交给别人牌等）。
        //   此时该牌不在应答者手里，但仍合法——条件是它确实在本次 Ask 的选项列表中
        //   （选项由 second_ask 的 build 生成，不在列表内即视为伪造）。
        if (std::find_if(top.ctx.option_cards.begin(), top.ctx.option_cards.end(),
                         [&](const CardId& x) { return x.raw == c.raw; }) !=
            top.ctx.option_cards.end())
            continue;
        return false;
    }
    return true;
}

bool Engine::inject_answer(int seat, const AnswerPayload& ans) {
    if (pending_stack_.empty()) return false;
    const PendingAsk top = pending_stack_.back();       // 值拷贝防御
    if (top.decider_seat != seat) return false;
    if (!validate_answer(seat, ans)) return false;

    // ★S5.6（补齐）：**卡牌**二次询问的应答（五谷选牌 / 过河·顺手选牌 / 借刀选目标）。
    //   必须排在技能二次询问之前：此时 pending_trigger_ 可能仍 active（结算内触发技），
    //   但栈顶属于卡牌二次询问，判别依据是 PendingAsk.card_second_ask 标志位。
    if (top.card_second_ask) {
        pop_ask();
        settle_.second_cards   = ans.chosen_cards;
        settle_.second_targets.assign(ans.chosen_targets.begin(), ans.chosen_targets.end());
        settle_.second_option  = ans.chosen_indices.empty()
                                     ? -1 : static_cast<int32_t>(ans.chosen_indices.front());
        return true;
    }

    // ★S6 千局压测（第三轮）：**孤儿二次询问**的兜底。
    //   判据：栈顶是 CHOOSE_* 类（二次询问专属），但 pending_trigger_ 已不在
    //   等待态（active=false 或 awaiting_second=false）——即其等待窗口已被别的
    //   分支消费，这个 Ask 成了孤儿。
    //   ★修复前它落到函数末尾 `pop_ask(); return false;` → 调用方（AI/托管）
    //     用同一答案反复重试 → **永远失败** → 对局冻结（deadloop=200000 steps），
    //     且日志无 ERROR，黑盒只表现为"整局打不完"。
    //   ★处置：弹出该 Ask，若仍有技能上下文则按"未选择"（second_option=-1）
    //     执行效果（走效果的默认分支），保证对局可推进。绝不静默丢弃。
    if (top.ctx.ask_type == AskType::CHOOSE_CARD ||
        top.ctx.ask_type == AskType::CHOOSE_TARGET ||
        top.ctx.ask_type == AskType::CHOOSE_CARD_AND_TARGET ||
        top.ctx.ask_type == AskType::CHOOSE_OPTIONS ||
        top.ctx.ask_type == AskType::JUDGE_REPLACE) {
        if (!pending_trigger_.active || !pending_trigger_.awaiting_second) {
            pop_ask();
            if (pending_trigger_.active) {
                EffectCtx c2 = pending_trigger_.ctx;
                const std::string sid = pending_trigger_.skill_id;
                pending_trigger_.active          = false;
                pending_trigger_.awaiting_second = false;
                pending_trigger_.second_stage    = 0;
                trigger_suspended_               = false;
                if (const SkillDef* sd = skill_by_id(sid))
                    execute_skill_now(*sd, c2, false);
            }
            drain_derived();
            return true;
        }
    }

    // ★S5.4（补齐）：**二次询问**的应答（选目标 / 选牌 / 二选一 / 选花色）。
    //   必须排在最前：此时 pending_trigger_ 仍 active，但栈顶是 CHOOSE_*。
    if (pending_trigger_.active && pending_trigger_.awaiting_second) {
        pop_ask();
        // ★H-07：登记侧必须与 fire_timing 的 key **完全同口径**（含 target_seat），
        //   否则"按目标独立计数"会失效——fire 用含目标的 key 查、登记用不含的 key 写，
        //   计数永远为 0 → 同一目标被无限重复询问（对局卡死）。
        const std::string key = trigger_key_for(pending_trigger_.skill_id,
                                                pending_trigger_.seat,
                                                pending_trigger_.ctx.timing,
                                                pending_trigger_.ctx.target_seat);
        EffectCtx c2 = pending_trigger_.ctx;
        const std::string sid = pending_trigger_.skill_id;
        pending_trigger_.active = false;
        pending_trigger_.awaiting_second = false;
        trigger_suspended_ = false;
        // 回填应答结果，供 effect 一次性执行时读取
        c2.second_cards   = ans.chosen_cards;
        c2.second_targets.assign(ans.chosen_targets.begin(), ans.chosen_targets.end());
        c2.second_option  = ans.chosen_indices.empty()
                                ? -1 : static_cast<int32_t>(ans.chosen_indices.front());
        // ★P1-1（S5.4 审查）：**两级二次询问**（【反间】①周瑜选目标 → ②目标猜花色）。
        //   仅在**第一次**应答后触发（second_stage==0），第二次应答直接执行 effect，
        //   否则会无限循环询问。
        if (const SkillDef* sd0 = skill_by_id(sid)) {
            if (pending_trigger_.second_stage == 0 && sd0->second_ask2) {
                AskContext ac2;
                ac2.decider_seat = c2.src_seat;      // 可被 build 改写（反间改成目标）
                ac2.actor_seat   = c2.src_seat;
                ac2.prompt       = sd0->id;
                ac2.timeout_ms   = cfg_.ask_time_yes_no_ms;
                if (sd0->second_ask2(c2, ac2)) {
                    pending_trigger_.active         = true;
                    pending_trigger_.awaiting_second = true;
                    pending_trigger_.seat            = c2.src_seat;
                    pending_trigger_.skill_id        = sid;
                    pending_trigger_.ctx             = c2;
                    pending_trigger_.second_stage    = 1;
                    push_ask(ac2);
                    trigger_suspended_ = true;
                    return true;
                }
            }
        }
        pending_trigger_.second_stage = 0;
        // ★allow_second_ask=false：此处已是"二次询问应答后"的收尾执行，
        //   绝不能再触发同一个 second_ask（否则无限循环）。
        if (const SkillDef* sd = skill_by_id(sid)) execute_skill_now(*sd, c2, false);
        if (std::find(resolved_triggers_.begin(), resolved_triggers_.end(), key) ==
            resolved_triggers_.end())
            resolved_triggers_.push_back(key);
        drain_derived();
        return true;
    }

    // ★S5.4（补齐）：主公技代打（激将/护驾）——同势力角色答复"是否代为打出"
    if (lord_call_.active && top.ctx.ask_type == AskType::YES_NO) {
        pop_ask();
        const int responder  = lord_call_.order[lord_call_.idx];
        const bool yes = !ans.chosen_indices.empty() && ans.chosen_indices.front() == 0;
        EffectCtx lc = lord_call_.ctx;
        const std::string hid = lord_call_.hook_id;
        if (yes) {
            const PlayerState* rp = state_.player(responder);
            const CardId c = (rp == nullptr) ? CardId{}
                : find_in_hand(*rp, CardType::BASIC, lord_call_.need_name);
            // ★H-24（S5 精审）：官方【激将】【护驾】是"**视为由主公**使用或打出"。
            //   修复前 on_response_played(responder) 传的是**代打者**座位 —— 在【决斗】
            //   交替出杀场景里，这会把"下一手该谁出杀"的对手记成代打者而非主公，
            //   换手关系错位（后续伤害归属也会跟着错）。改为传主公座位。
            const int lord = lord_call_.lord;
            lord_call_.active = false;
            if (c.raw != 0) {
                // ★S9：代打牌同样必须盖主公技章（护驾/激将）——否则"谁替主公
                //   打出了这张闪/杀"在事件流中不可见，L3 把二者误判为死钩子。
                SkillStamp stamp(this, hid);
                move_hand_to_processing(responder, c, "lord_call");
                on_response_played(lord);        // ★视为由主公打出
                drain_derived();
                return true;
            }
        }
        // 拒绝（或手上已无该牌）→ 询问下一位同势力角色
        ++lord_call_.idx;
        if (lord_call_.idx < lord_call_.order.size()) {
            const int next = lord_call_.order[lord_call_.idx];
            const PlayerState* np = state_.player(next);
            if (np != nullptr && np->alive &&
                find_in_hand(*np, CardType::BASIC, lord_call_.need_name).raw != 0) {
                AskContext ac;
                ac.ask_type     = AskType::YES_NO;
                ac.decider_seat = next;
                ac.actor_seat   = lord_call_.lord;
                ac.prompt       = hid;
                ac.min_choose   = 0; ac.max_choose = 1;
                ac.timeout_ms   = cfg_.ask_time_yes_no_ms;
                push_ask(ac);
                return true;
            }
        }
        // 全部拒绝 → 交回原响应窗口（继续向本人询问）
        lord_call_.active = false;
        (void)lc;
        drain_derived();
        return true;
    }

    // ★孤儿求桃 Ask 清理（S5.6 审查 P0-3，ASan 复现 seed=777/6、seed=12345/8）：
    //   dying_ 是**单一全局濒死会话**。若在某角色求桃 Ask 挂起期间另一角色进入
    //   濒死（嵌套），dying_ 被覆盖，先前的求桃 Ask 即成为孤儿：
    //     - dying_.active==false，或 actor_seat(=当时濒死者) != 当前 dying_.seat
    //   孤儿 Ask 不匹配任何处理分支 → 落到函数末尾 pop_ask + return false
    //   → AI/托管用同一答案每拍重试 → **对局永久冻结**，且只打 WARN，
    //   黑盒表现为"整局打不完"、日志"全程无 ERROR"（与 S5.4b AI 冻结同类）。
    //   ★判据复用 actor_seat（压栈时即写入当时的 dying_.seat），无需新增字段。
    //   语义：会话已结束 → 该 Ask 无意义，丢弃并继续推进当前濒死流程。
    if ((top.ctx.ask_type == AskType::RESPOND_TAO_SELF ||
         top.ctx.ask_type == AskType::RESPOND_TAO_OTHER) &&
        (!dying_.active || top.ctx.actor_seat != dying_.seat)) {
        pop_ask();
        if (dying_.active) {
            if (advance_dying()) { drain_derived(); return true; }
            dying_.active = false;      // 无人再救 → advance_dying 已压 Death
        }
        drain_derived();
        return true;                    // ★返回 true：已消费该 Ask，不重试
    }

    // ★S5.4（补齐）：濒死求桃窗口（多窗口循环，逐个询问直到救活或全员放弃）
    if (dying_.active && (top.ctx.ask_type == AskType::RESPOND_TAO_SELF ||
                          top.ctx.ask_type == AskType::RESPOND_TAO_OTHER)) {
        pop_ask();
        bool played = false;
        // ★S5.5 P1-2：濒死窗口必须支持**转化桃**（【急救】红牌当桃）。
        //   dying_peach_options() 显式纳入了转化牌（其注释强调"否则华佗无法救人"），
        //   但修复前应答校验只认实体 `BASIC+TAO`、**完全不看 ans.chosen_skill**，
        //   于是"选项给了、应答不认"：红色【闪】当桃打出 → 类型是 BASIC、
        //   名字是 SHAN → continue → played=false → 判"本轮无人救" → 华佗仍救不了。
        //   解析口径与 USE_CARD 的转化路径保持一致（先按 chosen_skill 解析，再回退实体牌）。
        const ViewAsDef* vd_tao = nullptr;
        if (!ans.chosen_skill.empty()) {
            vd_tao = viewas_by_id(ans.chosen_skill);
            if (vd_tao != nullptr) {
                const PlayerState* me = state_.player(top.ctx.decider_seat);
                const int need = vd_tao->need_cards > 0 ? vd_tao->need_cards : 1;
                const bool owned = (me != nullptr) &&
                    (vd_tao->from_equip
                         ? has_equip_code(state_.data_, top.ctx.decider_seat, vd_tao->owner_hero)
                         : (me->hero_id() == vd_tao->owner_hero || vd_tao->owner_hero == "*"));
                if (!owned || vd_tao->as_type != CardType::BASIC ||
                    vd_tao->as_name != static_cast<uint8_t>(BasicName::TAO) ||
                    static_cast<int>(ans.chosen_cards.size()) != need)
                    vd_tao = nullptr;                    // 不合规转化 → 回落实体桃判定
            }
        }
        for (const auto& c : ans.chosen_cards) {
            const CardSpec* csp = card_spec(c);
            bool is_tao = (csp != nullptr && csp->type == CardType::BASIC &&
                           csp->name == static_cast<uint8_t>(BasicName::TAO));
            bool via_viewas = false;
            if (!is_tao && csp != nullptr && vd_tao != nullptr &&
                (!vd_tao->card_test || vd_tao->card_test(*csp))) {
                is_tao = true;
                via_viewas = true;     // 仅转化来的"桃"才归属【急救】；实体桃不盖章
            }
            if (csp != nullptr && is_tao) {
                const int s = top.ctx.decider_seat;
                auto& hand = state_.data_.players[static_cast<std::size_t>(s)].hand;
                auto it = std::find_if(hand.begin(), hand.end(),
                                       [&](const CardId& x) { return x.raw == c.raw; });
                if (it == hand.end()) continue;
                hand.erase(it);
                // ★S9：转化桃（【急救】）的弃牌与回复事件必须带 skill_id，否则
                //   "华佗救人了"与"普通角色出桃"在日志里完全同形，L3 无法归因。
                SkillStamp stamp(this, via_viewas ? vd_tao->id : std::string());
                move_to_discard(c, "dying_peach", CardArea::HAND, s);
                PlayerState* dp = state_.player(dying_.seat);
                if (dp != nullptr) {
                    // ★P0-6（S5.4 审查）：【救援】"其他吴势力角色对你使用【桃】的
                    //   回复值 +1"。此前复用 DAMAGE_BONUS（走伤害管线、主体是使用方），
                    //   语义完全错配，即使接通读取点也永远读不到。
                    // ★S5 精审第 6 节①修正：旧注释称"出牌阶段【桃】**只能**对自己
                    //   使用（tgt!=src 即非法）"——**该说法已与实现相反**。
                    //   query.cpp 的【桃】分支是 `t->hp < t->max_hp`（**含自己**），
                    //   basic.cpp 的桃 effect 也已改为 api_recover(ctx.target_seat)，
                    //   故"出牌阶段喂桃给队友"是合法且应有的路径，救援**同样**
                    //   必须在这条路径生效（此处 s 是出桃者、可为主公之外的吴将）。
                    //   ★不修正这条注释的后果：S6 按注释写 AI 选牌会**永远不给
                    //     队友喂桃**，且救援在非濒死路径上被漏判。
                    EffectCtx rc_ctx;
                    rc_ctx.eng = this;
                    rc_ctx.src_seat        = s;              // 出桃者
                    rc_ctx.target_seat     = dying_.seat;    // 被救者（主公）
                    rc_ctx.event_src_seat  = s;
                    rc_ctx.timing = Timing::RecoverBegin;
                    const int bonus = rule_mod_sum(state_.data_, dying_.seat,
                                                   RuleModKind::TAO_RECOVER_BONUS, &rc_ctx);
                    int heal = 1 + (bonus > 0 ? bonus : 0);
                    if (dp->hp + heal > dp->max_hp) heal = dp->max_hp - dp->hp;
                    if (heal < 0) heal = 0;
                    // ★S9 修复：不得先 dp->hp += heal 再 push_event ——
                    //   push_event 会 apply_event(RecoverHp) 再加一次，服务端
                    //   濒死被救后 hp 比客户端高 heal 点（实测 fp/镜像漂移）。
                    GameEvent rc; rc.type = EventType::RecoverHp; rc.seat = dying_.seat;
                    rc.value = heal; rc.card = c; rc.target_seat = s;
                    if (heal > 0) push_event(rc);
                }
                played = true;
                break;
            }
        }
        if (played) {
            dying_.any_peach_this_round = true;
            PlayerState* dp = state_.player(dying_.seat);
            if (dp != nullptr && dp->hp >= 1) {
                // 救活：结束濒死
                // ★不得再声明名为 seat 的局部变量：本函数形参就是 seat，
                //   同名会触发 -Wshadow（本项目 -Werror）。改名 dseat。
                const int dseat = dying_.seat;
                dying_.active = false;
                EffectCtx ctx;
                ctx.eng = this; ctx.src_seat = dseat; ctx.target_seat = dseat;
                ctx.timing = Timing::DyingEnd; fire_timing(Timing::DyingEnd, ctx);
                drain_derived();
                return true;
            }
        }
        if (advance_dying()) { drain_derived(); return true; }
        // 无人再救 → 死亡（advance_dying 内部已压 Death 衍生事件）
        dying_.active = false;
        drain_derived();
        return true;
    }

    // ★S5.4：触发技"是否发动"的应答（必须**先于** settle_ 分支处理：
    //   该 Ask 是在 fire_timing 里挂起时压入的，可能处于结算状态机内部）。
    if (top.ctx.ask_type == AskType::YES_NO && !pending_trigger_.active) {
        // ★孤立 YES_NO 兜底：栈上是"是否发动技能"，但触发上下文已被内层触发
        //   （drain_derived 触发的嵌套 fire_timing）重置。修复前此分支**无人处理**
        //   → inject_answer 一路落到函数末尾返回 false → 调用方（AI/托管）用同一个
        //   答案每拍重试 → 对局永久冻结，且只打 WARN（黑盒"全程无 ERROR"查不到）。
        //   语义取"不发动"（技能未被触发），弹栈后继续推进，避免死等。
        pop_ask();
        drain_derived();
        return true;
    }
    if (top.ctx.ask_type == AskType::YES_NO && pending_trigger_.active) {
        pop_ask();
        // ★H-07：登记侧必须与 fire_timing 的 key **完全同口径**（含 target_seat），
        //   否则"按目标独立计数"会失效——fire 用含目标的 key 查、登记用不含的 key 写，
        //   计数永远为 0 → 同一目标被无限重复询问（对局卡死）。
        const std::string key = trigger_key_for(pending_trigger_.skill_id,
                                                pending_trigger_.seat,
                                                pending_trigger_.ctx.timing,
                                                pending_trigger_.ctx.target_seat);
        EffectCtx c2 = pending_trigger_.ctx;
        const std::string sid = pending_trigger_.skill_id;
        pending_trigger_.active = false;
        trigger_suspended_ = false;
        const bool yes = !ans.chosen_indices.empty() && ans.chosen_indices.front() == 0;
        if (yes) {
            if (const SkillDef* sd = skill_by_id(sid)) {
                // ★P1-3（S5.4 审查）：**预执行钩子**（【刚烈】的判定）。
                //   必须在 second_ask **之前**：官方顺序是"先判定、若不为红桃
                //   才令来源二选一"。若仍放在 effect 内，来源会被白问一次
                //   （判定红桃时），且"是否给弃两张选项"依据的是判定前的手牌数。
                //   返回 false = 本次不发动（判定红桃）→ 跳过询问与执行。
                // ★S9 验收：预效果内的判定可能因【鬼才】挂起。保存 c2（含技能 id）
                //   供 step() 恢复后重跑预效果/二次询问/效果。
                bool pre_ok = true;
                if (sd->pre_effect) {
                    SkillStamp pstamp(this, sd->id);
                    EffectCtx* saved_ctx = cur_effect_ctx_;
                    cur_effect_ctx_ = &c2;
                    pre_ok = sd->pre_effect(c2);
                    cur_effect_ctx_ = saved_ctx;
                }
                if (!pre_ok) {
                    // 判定未通过（如【刚烈】判定红桃）：登记已处理，
                    // 避免同一窗口内对同一技能反复询问。
                    if (sd->once_per_phase || !sd->repeat_while_yes) {
                        if (std::find(resolved_triggers_.begin(), resolved_triggers_.end(), key)
                            == resolved_triggers_.end())
                            resolved_triggers_.push_back(key);
                    }
                    return true;
                }
                // ★S5.4（补齐）：需要二次询问的技能——先问清参数再执行。
                //   若 build 返回 false（无合法目标/无牌可选），则直接执行，
                //   绝不留下"必须应答但没有选项"的死 Ask。
                if (sd->second_ask) {
                    AskContext ac;
                    ac.decider_seat = c2.src_seat;      // 默认技能拥有者（可被 build 改写）
                    ac.actor_seat   = c2.src_seat;
                    ac.prompt       = sd->id;
                    ac.timeout_ms   = cfg_.ask_time_yes_no_ms;
                    if (sd->second_ask(c2, ac)) {
                        pending_trigger_.active = true;
                        pending_trigger_.awaiting_second = true;
                        pending_trigger_.second_stage = 0;   // ★P1-1：从第一级开始
                        pending_trigger_.seat = c2.src_seat;
                        pending_trigger_.skill_id = sd->id;
                        pending_trigger_.ctx = c2;
                        push_ask(ac);
                        trigger_suspended_ = true;
                        return true;
                    }
                }
                execute_skill_now(*sd, c2);
            }
        }
        // ★登记"已处理"：
        //   · 常规技能（once_per_phase）→ 登记 key，本窗口不再问；
        //   · repeat_while_yes（【苦肉】）→ 仅答"否"时登记 key#no；
        //     答"是"不登记，以便玩家在 hp>1 时连续发动（官方无次数限制）。
        //     ★若答"否"也不登记，出牌阶段空闲点会**无限重复追问**（对局卡死）。
        std::string mark = key;
        if (const SkillDef* sd = skill_by_id(sid)) {
            if (sd->repeat_while_yes) mark = yes ? std::string() : key + "#no";
        }
        if (!mark.empty() &&
            std::find(resolved_triggers_.begin(), resolved_triggers_.end(), mark) ==
                resolved_triggers_.end())
            resolved_triggers_.push_back(mark);
        drain_derived();
        return true;
    }

    // ★S5.3：结算状态机中的响应（无懈可击窗口 / 南蛮·万箭·决斗的响应窗口）
    if (settle_.active) {
        if (top.ctx.ask_type == AskType::RESPOND_WUXIE) {
            pop_ask();
            bool played = false;
            for (const auto& c : ans.chosen_cards) {
                const CardSpec* csp = card_spec(c);
                if (csp != nullptr && csp->type == CardType::TRICK_INSTANT &&
                    csp->name == static_cast<uint8_t>(TrickName::WUXIE)) {
                    move_hand_to_processing(seat, c, "play_wuxie");
                    played = true;
                    break;
                }
            }
            if (played) {
                // ★P1-8（S5 精审）：官方支持"**无懈的无懈**"——A 对 B 的锦囊打出
                //   【无懈可击】后，任何人（含 B 本人）可对该无懈再打出【无懈可击】。
                //   修复前打出即 `++settle_.idx` 跳过目标，链条**永远只有一层**，
                //   与官方规则及方案书 8.11（把无懈嵌套列为嵌套 Ask 的典型场景）不符。
                //   ★判定：链条内无懈张数为**奇数** → 锦囊被抵消；**偶数** →
                //     无懈被无懈抵消，锦囊正常生效。
                //   ★必须限深：否则两个都有无懈的玩家可无限套娃（对局卡死）。
                if (settle_.wuxie_depth < kWuxieMaxDepth) {
                    ++settle_.wuxie_depth;
                    ++settle_.wuxie_net;
                    settle_.wuxie_last_seat = seat;
                    settle_.wuxie_idx = 0;        // 重新扫描（新一轮逆时针）
                    return true;                  // stage 保持 0 → 再开一层询问窗口
                }
                ++settle_.wuxie_net;              // 已达深度上限：本次无懈直接生效
                // 抵消成功：当前目标**跳过**生效前/时/后（8.6）
                ++settle_.idx; settle_.stage = 0; settle_.played = 0; settle_.wuxie_idx = 0; settle_.wuxie_net = 0; settle_.wuxie_depth = 0; settle_.wuxie_last_seat = -1; settle_.lord_call_done = false; settle_.equip_respond_done = false;
            }
            // 未打出 → 继续扫描下一位可能持有【无懈可击】者（stage 保持 0）
            return true;
        }
        if (top.ctx.ask_type == AskType::RESPOND_SHA_FOR_DUEL ||
            top.ctx.ask_type == AskType::RESPOND_SHAN) {
            pop_ask();
            const uint8_t want = static_cast<uint8_t>(settle_.eff != nullptr
                                                          ? settle_.eff->response_basic : -1);
            bool played = false;
            for (const auto& c : ans.chosen_cards) {
                // ★S6 四轮精审修复（A-2 配套）：应答侧必须支持**转化响应牌**。
                //   修复前只认实体牌名，于是"选项给了转化牌、应答不认" ——
                //   【倾国】的黑牌当闪、【龙胆】的杀当闪被打回为"未响应"，
                //   玩家/AI 明明选了牌却不生效（与 S5.5 P1-2 求桃窗口同型问题）。
                //   口径与求桃窗口一致：先按 chosen_skill 解析，再回退实体牌名。
                std::string via_skill;   // 转化响应牌 → 本次移动必须盖该技能章
                if (respond_card_matches(state_.data_, seat, c, ans.chosen_skill,
                                         CardType::BASIC, want, this, &via_skill)) {
                    SkillStamp stamp(this, via_skill);
                    move_hand_to_processing(seat, c, "play_respond");
                    // ★P1-7（S5.4 审查）：官方【克己】"若你于出牌阶段未**使用或打出**
                    //   过【杀】"——响应窗口**打出**的杀同样计入。此前只在"使用"处递增，
                    //   导致克己在官方应失效的场景（自己放南蛮/决斗后响应出杀）仍生效。
                    // ★A-2：按**转化后的牌名**（want）判定，而不是实体牌名——
                    //   【龙胆】用【闪】当【杀】打出，对【克己】而言就是"打出过杀"。
                    if (want == static_cast<uint8_t>(BasicName::SHA)) {
                        PlayerState* me = state_.player(seat);
                        if (me != nullptr) ++me->sha_used;
                    }
                    played = true;
                    break;
                }
            }
            if (played) {
                ++settle_.played;
                if (settle_.played < settle_.need) return true;   // 还需再打出一张（无双②）
                settle_.played = 0;
                // ★S5.6：响应已成功打出（如【杀】被【闪】抵消）→ CardResponded 时机。
                //   【贯石斧】（弃两张牌令此杀依然生效）与【青龙偃月刀】
                //   （对其再使用一张杀）挂在此处；缺此 fire 则二者永不触发。
                {
                    EffectCtx rctx;
                    rctx.eng = this; rctx.src_seat = settle_.src; rctx.target_seat = seat;
                    rctx.card = settle_.card; rctx.timing = Timing::CardResponded;
                    rctx.event_src_seat = settle_.src;
                    fire_timing(Timing::CardResponded, rctx);
                    if (trigger_suspended_) return true;   // 挂起：等"是否发动"的应答
                }
                // ★【贯石斧】：强制进入生效阶段（跳过"已抵消"的推进）
                if (settle_.force_effect) {
                    settle_.force_effect = false;
                    settle_.stage = 2;
                    return true;
                }
                on_response_played(seat);
                return true;
            }
            // 放弃响应 → 未响应效果（如南蛮/万箭/决斗的 1 点伤害）
            EffectCtx ctx;
            ctx.eng = this; ctx.src_seat = settle_.src; ctx.target_seat = seat;
            // ★S5.4：决斗未响应者是"当前应出杀的人"，伤害来源是其对手
            if (settle_.duel_responder >= 0) {
                ctx.target_seat = settle_.duel_responder;
                ctx.src_seat    = settle_.duel_other;
            }
            ctx.card = settle_.card; ctx.timing = Timing::CardEffectBefore;
            apply_miss_impl(settle_.eff, ctx);
            ++settle_.idx; settle_.stage = 0; settle_.played = 0; settle_.wuxie_idx = 0; settle_.wuxie_net = 0; settle_.wuxie_depth = 0; settle_.wuxie_last_seat = -1; settle_.lord_call_done = false; settle_.equip_respond_done = false;
            if (!settle_.eff || !settle_.eff->wuxie_able) { /* 无懈不可抵消的牌无需再问 */ }
            return true;
        }
    }

    if (top.ctx.ask_type == AskType::USE_CARD) {
        // 放弃出牌 → 进入弃牌阶段
        // ★S9 验收修复：【克己】等挂在 `PhaseStart + phase==DISCARD` 的技能
        //   依赖 advance_phase() 里的 PhaseEnd(PLAY)/PhaseBefore/PhaseStart(DISCARD)
        //   时机。修复前此处**手工**改 current_phase 并只发 PhaseChange，
        //   把这三个时机整体吞掉——**每一次**"结束出牌"都绕过克己询问
        //   （实测 300 局 0 触达），且 PLAY 的 PhaseEnd 类技能同样永不触发。
        if (ans.chosen_cards.empty()) {
            pop_ask();
            advance_phase();
            return true;
        }
        const CardId card = ans.chosen_cards.front();
        const CardSpec* sp = card_spec(card);
        if (sp == nullptr) return false;
        // ★S5.4：ViewAs 归属解析。客户端回传 skill_id 是**唯一**可靠的判定方式——
        //   同一张牌可能被多个转化技命中（黑色【杀】既可【龙胆】也可【倾国】当【闪】），
        //   仅凭牌 id 无法区分玩家想用哪个技能。
        // ★P0-2（S5.4 审查）：①装备型转化技（owner_hero 为装备 code）必须改用
        //   has_equip_code 判定——原只比 hero_id，【丈八蛇矛】"ZHANGBA" 永不匹配；
        //   ②必须校验 need_cards 张数——否则任意 1 张手牌就能当【杀】，
        //   比【武圣】（仅红牌）还强，属严重超标。
        std::string view_as;
        CardType    vt = sp->type;
        uint8_t     vn = sp->name;
        if (!ans.chosen_skill.empty()) {
            if (const ViewAsDef* vd = viewas_by_id(ans.chosen_skill)) {
                const PlayerState* me = state_.player(seat);
                if (me == nullptr) return false;
                const bool owned = vd->from_equip
                    ? has_equip_code(state_.data_, seat, vd->owner_hero)
                    : (me->hero_id() == vd->owner_hero || vd->owner_hero == "*");
                if (!owned) return false;
                const int need = vd->need_cards > 0 ? vd->need_cards : 1;
                if (static_cast<int>(ans.chosen_cards.size()) != need) return false;
                for (const CardId& cc : ans.chosen_cards) {
                    const CardSpec* csp = card_spec(cc);
                    if (csp == nullptr) return false;
                    if (vd->card_test && !vd->card_test(*csp)) return false;
                }
                if (!viewas_extra_ok(*vd, this, seat, card)) return false;
                view_as = vd->id; vt = vd->as_type; vn = vd->as_name;
            } else {
                return false;                       // 未知转化技 → 拒绝
            }
        } else {
            if (ans.chosen_cards.size() > 1) return false;   // 非转化：一次一张
        }
        UseSpec u; u.card = card; u.type = vt; u.name = vn;
        Query q(state_, this);
        if (!q.can_use(seat, u)) return false;                        // 次数/阶段限制
        // ★S6 千局压测（第七轮）：**过滤非法目标**，而不是整条拒绝。
        //   ★根因是**结构性**的，不是某一处判定写错：
        //     AI/托管只能看到 `view_for(seat)`（他人手牌被替换为 CardId{0}），
        //     而引擎用完整 `state_` 校验。两侧跑的是**同一套** Query 代码，
        //     但**输入状态不同** —— `legal_targets()` 甚至把 `st_.data_` 直接传给
        //     `IModeRules::legal_targets()` 取候选范围。低频场景下必然出现
        //     "AI 认为合法、引擎判非法"，这是隐藏信息的固有代价，无法靠改写
        //     AI 侧的判定消除（改了就等于让 AI 看他人手牌，违反隐藏信息红线）。
        //   ★修复前 `return false` → 上层用同一答案反复重试 → 对局卡住（rejected）。
        //   ★处置：过滤掉非法目标；若一个不剩，则**视为放弃出牌**
        //     （与"空 Answer"完全同口径，对局继续推进）。
        //   ★注意这不是放宽校验：牌不在手牌、未知转化技、超次数/超上限
        //     等**真正的非法**仍然 return false，防作弊能力不变。
        std::vector<int> tgts;
        for (int t : ans.chosen_targets)
            if (q.is_legal_target(seat, u, t)) tgts.push_back(t);
        if (tgts.empty() && !ans.chosen_targets.empty()) {
            // 视为放弃出牌：与空 Answer 完全同口径（必须走 advance_phase，
            // 否则同样吞掉 PLAY→DISCARD 的三个时机，见上一条注释）。
            pop_ask();
            advance_phase();
            return true;
        }
        // ★P1-2（S5.6 审查）：目标**数量**上限校验。修复前
        //   CardEffect::target.max_targets 全工程零读取：【杀】声明 max=1 却不生效，
        //   服务端对"一次杀打 7 个人"不拒绝（当前 AI/托管只选 1 个故未暴露）。
        //   ★只校验上限、不校验下限：南蛮/万箭/五谷等"自动全员"的牌
        //     chosen_targets 本就为空，校验 min_targets 会误伤（它们 min=1 却无需选目标）。
        //   ★上限必须叠加 EXTRA_TARGET_COUNT：否则【方天画戟】"额外指定两名"失效。
        if (const CardEffect* ce = card_effect(vt, vn)) {
            int hi = ce->target.max_targets;
            if (hi <= 0) hi = 1;
            {
                EffectCtx fc;
                fc.eng = this; fc.src_seat = seat;
                fc.timing = Timing::TurnPlay; fc.card = card;
                hi += rule_mod_sum(state_.data_, seat, RuleModKind::EXTRA_TARGET_COUNT, &fc);
            }
            if (static_cast<int>(tgts.size()) > hi) return false;
        }

        pop_ask();
        // ★P0-2：多牌转化（【丈八蛇矛】两张手牌当【杀】）——**全部**实体牌都要
        //   进入处理区。只移第一张会让第二张留在手里却已打出杀 → 牌数凭空多一张
        //   （与本阶段已修的"幻影牌"同为牌数不守恒类故障）。
        for (const CardId& cc : ans.chosen_cards) move_hand_to_processing(seat, cc, "use_card");
        // 【杀】次数累计（8.6：只有出牌阶段空闲点使用的杀计入次数）
        // ★S9 精审：按**转化后的牌面**（vt/vn）判定。修复前读实体牌 sp，
        //   【武圣】红牌当【杀】永远不计数 → 可以无限出杀（同时与 can_use
        //   的校验口径不一致：选项过滤按 vt/vn 判次数，计数却按实体牌）。
        if (vt == CardType::BASIC && vn == static_cast<uint8_t>(BasicName::SHA)) {
            PlayerState* me = state_.player(seat);
            if (me != nullptr) ++me->sha_used;
        }
        // ★S5.3 修订（审查 A2/B3/C6）：**所有注册了 CardEffect 的牌**（含基本牌
        //   杀/桃）一律走 run_card_settlement——修复前【杀】走单独的 pending_shan_
        //   老路径，导致①仁王盾等 InvalidityHook 对杀从不生效；②【无双】①的
        //   NEED_DOUBLE_SHAN 无读取点；③杀不触发 CardUsing/CardEffectBefore 等时机。
        if (card_effect(vt, vn) != nullptr) {
            run_card_settlement_as(seat, card, tgts, view_as, vt, vn);
            return true;
        }
        apply_card_effect(seat, card, tgts);   // 装备牌等无 CardEffect 者
        flush_processing("use_end");
        return true;
    }

    if (top.ctx.ask_type == AskType::RESPOND_SHAN) {
        pop_ask();
        bool used = false;
        for (const auto& c : ans.chosen_cards) {
            // ★S6 四轮精审修复（A-2 配套）：与 settle 路径同口径，支持转化【闪】。
            //   本分支是 pending_shan_ 老路径（【杀】已改走 run_card_settlement，
            //   此处为其余响应【闪】场景保留），同样必须认转化牌。
            std::string via_skill;
            if (respond_card_matches(state_.data_, seat, c, ans.chosen_skill,
                                     CardType::BASIC,
                                     static_cast<uint8_t>(BasicName::SHAN), this,
                                     &via_skill)) {
                SkillStamp stamp(this, via_skill);
                move_hand_to_processing(seat, c, "play_shan");
                used = true;
                break;
            }
        }
        if (!used && pending_shan_.active && pending_shan_.dst >= 0) {
            deal_damage(pending_shan_.src, pending_shan_.dst, 1, pending_shan_.card);
        }
        pending_shan_.active = false;
        flush_processing("use_end");
        return true;
    }

    if (top.ctx.ask_type == AskType::DISCARD) {
        const int need = top.ctx.min_choose;
        if (static_cast<int>(ans.chosen_cards.size()) < need) return false;
        pop_ask();
        std::vector<CardId> drop;
        for (int i = 0; i < need && i < static_cast<int>(ans.chosen_cards.size()); ++i)
            drop.push_back(ans.chosen_cards[static_cast<std::size_t>(i)]);
        discard_from_hand(seat, drop);
        advance_phase();
        return true;
    }

    pop_ask();
    return false;
}

bool Engine::run_card_settlement_as(int src, const CardId& c, const std::vector<int>& targets,
                                    const std::string& skill_id, CardType as_type,
                                    uint8_t as_name) {
    // ★T-2：转化技**同样**盖章——本次结算产生的全部事件带上 skill_id。
    //   空 skill_id（非转化，直接用实体牌）时不置位，保持事件 skill_id 为空。
    SkillStamp stamp(this, skill_id);
    return run_card_settlement(src, c, targets, skill_id,
                               static_cast<int>(as_type), static_cast<int>(as_name));
}

// ============================================================
//  S5.4：【决斗】交替出杀 / 转化技候选枚举
// ============================================================
bool Engine::push_duel_ask(int seat) {
    const PlayerState* tp = state_.player(seat);
    if (tp == nullptr || !tp->alive) return false;
    const int other = (seat == settle_.duel_responder) ? settle_.duel_other
                                                       : settle_.duel_responder;
    // ★S9 精审：决斗应答必须与【杀】响应窗口同口径，支持**转化杀**。
    //   修复前用 find_in_hand 只找实体【杀】，找不到就直接判"打不出"——
    //   【龙胆】赵云手持【闪】却无法在决斗中当【杀】打出（技能退化）。
    std::vector<CardId> duel_cards;
    std::vector<std::string> duel_skills;
    collect_respond_basic_options(state_.data_, seat, CardType::BASIC,
                                  static_cast<uint8_t>(BasicName::SHA), this,
                                  duel_cards, duel_skills);
    if (duel_cards.empty()) {
        // 打不出【杀】 → 该方受到 1 点伤害（来源 = 对手）
        EffectCtx ctx;
        ctx.eng = this; ctx.src_seat = other; ctx.target_seat = seat;
        ctx.card = settle_.card; ctx.timing = Timing::CardEffectBefore;
        apply_miss_impl(settle_.eff, ctx);
        return false;
    }
    // 【无双】②：与吕布决斗者每次需打出两张【杀】
    settle_.need = (seat != settle_.src &&
                    rule_mod_flag(state_.data_, settle_.src,
                                  RuleModKind::NEED_DOUBLE_SHA_DUEL)) ? 2 : 1;
    settle_.played = 0;
    AskContext ac;
    ac.ask_type     = AskType::RESPOND_SHA_FOR_DUEL;
    ac.decider_seat = seat;
    ac.actor_seat   = other;
    ac.prompt       = "duel";
    ac.option_cards = std::move(duel_cards);
    ac.option_viewas_skill = std::move(duel_skills);
    ac.min_choose   = 0;
    ac.max_choose   = 1;
    ac.timeout_ms   = cfg_.ask_time_respond_ms;
    push_ask(ac);
    return true;
}

void Engine::collect_viewas_options(int seat, AskContext& ctx) const {
    const PlayerState* p = state_.player(seat);
    if (p == nullptr) return;
    uint32_t next_group = 1;
    for (const auto& vd : view_as_defs()) {
        // ★P0-2（S5.4 审查）：装备型转化技（owner_hero 为装备 code）必须改用
        //   has_equip_code 判定。修复前只比 hero_id，【丈八蛇矛】"ZHANGBA"
        //   永不匹配 → 装备了也完全不可用（S5.4b 交付项之一）。
        const bool owned = vd.from_equip
            ? has_equip_code(state_.data_, seat, vd.owner_hero)
            : (vd.owner_hero == p->hero_id() || vd.owner_hero == "*");
        if (!owned) continue;
        std::vector<CardId> usable;
        for (const auto& c : p->hand) {
            const CardSpec* sp = card_spec(c);
            if (sp == nullptr) continue;
            if (vd.card_test && !vd.card_test(*sp)) continue;
            if (!viewas_extra_ok(vd, this, seat, c)) continue;
            usable.push_back(c);
        }
        // ★S9 精审（10021 根因）：转化候选必须与实体牌候选**同口径**过 can_use。
        //   修复前只查归属/牌型就无条件追加，于是"本回合【杀】次数已用尽仍下发
        //   【武圣】杀""出牌阶段下发【倾国】闪"这类服务端**必然拒绝**的选项被
        //   下发；而 sha_used 不在快照里，客户端本地 Query 推不出来，AI/玩家
        //   选中后只能吃 10021。选项集合的契约是"下发的每个选项服务端都接受"。
        const auto can_use_as = [&](const CardId& c) {
            UseSpec vu; vu.card = c; vu.type = vd.as_type; vu.name = vd.as_name;
            Query q(state_, this);
            return q.can_use(seat, vu);
        };
        // ★P0-2：need_cards 此前**零读取点**。若不读它，丈八会退化成
        //   "任意 1 张手牌当【杀】"，比【武圣】（仅红牌）还强，属严重超标。
        const int need = vd.need_cards > 0 ? vd.need_cards : 1;
        if (need == 1) {
            for (const auto& c : usable) {
                // ★S9 验收修复：**不能**因为"原牌本身也可用"就丢弃转化选项。
                //   官方【奇袭】可将任意黑牌当过河拆桥，而这些黑牌（杀/装备/锦囊）
                //   绝大多数本身也可用；原去重让【奇袭】只剩黑色【无懈可击】
                //   一条路可走，40 局在线压测 + 200 局离线模拟均 0 触达。
                //   两个选项的 option_viewas_skill 不同，客户端/应答侧可区分
                //   （等价于 UI 上同一张牌的"牌面按钮 / 技能按钮"）。
                if (!can_use_as(c)) continue;
                ctx.option_cards.push_back(c);
                ctx.option_viewas_skill.push_back(vd.id);
                ctx.option_as_type.push_back(static_cast<uint8_t>(vd.as_type));
                ctx.option_as_name.push_back(vd.as_name);
                ctx.option_group_id.push_back(0);          // 单牌
            }
            continue;
        }
        if (static_cast<int>(usable.size()) < need) continue;
        // 多牌转化：可转化后的牌名/目标/次数与具体组合无关，整组一次过滤即可。
        if (!can_use_as(usable.front())) continue;
        // ★多牌转化（【丈八蛇矛】两张手牌当【杀】）：枚举组合，同组共享 group_id。
        //   ★组合数上限保护：手牌多时 C(n,2) 会爆炸（20 张 = 190），
        //     取前 kMaxCombos 个即可满足可玩性，同时避免 AskPush 过大。
        const int kMaxCombos = 20;
        std::vector<int> idx(static_cast<std::size_t>(need));
        for (int i = 0; i < need; ++i) idx[static_cast<std::size_t>(i)] = i;
        for (int combos = 0; combos < kMaxCombos; ++combos) {
            const uint32_t gid = next_group++;
            for (int i = 0; i < need; ++i) {
                ctx.option_cards.push_back(usable[static_cast<std::size_t>(idx[static_cast<std::size_t>(i)])]);
                ctx.option_viewas_skill.push_back(vd.id);
                ctx.option_as_type.push_back(static_cast<uint8_t>(vd.as_type));
                ctx.option_as_name.push_back(vd.as_name);
                ctx.option_group_id.push_back(gid);
            }
            // 字典序下一个组合
            int i = need - 1;
            while (i >= 0 && idx[static_cast<std::size_t>(i)] ==
                                 static_cast<int>(usable.size()) - need + i) --i;
            if (i < 0) break;
            ++idx[static_cast<std::size_t>(i)];
            for (int j = i + 1; j < need; ++j)
                idx[static_cast<std::size_t>(j)] = idx[static_cast<std::size_t>(j - 1)] + 1;
        }
    }
}

std::vector<const SkillDef*> Engine::active_skills_of_seat(int seat) const {
    std::vector<const SkillDef*> out;
    for (const SkillDef* sd : skills_of_seat(state_.data_, seat)) {
        if (sd->kind == SkillKind::ACTIVE) out.push_back(sd);
    }
    return out;
}

// ============================================================
//  S5.3：效果 API 表面（技能/卡牌效果改状态的**唯一**入口）
// ============================================================

void Engine::api_draw(int seat, int n, const char* reason) {
    (void)reason;
    draw_cards(seat, n);
}

void Engine::api_recover(int seat, int n, const char* reason) {
    PlayerState* p = state_.player(seat);
    if (p == nullptr || !p->alive || n <= 0) return;
    EffectCtx ctx;
    ctx.eng = this; ctx.src_seat = seat; ctx.target_seat = seat; ctx.int_arg = n;
    ctx.timing = Timing::RecoverBegin; fire_timing(Timing::RecoverBegin, ctx);
    // ★S9 修复：push_event 内部会 state_.apply_event() —— 事件是**唯一**写入点。
    //   修复前此处先 p->hp += n 再 push_event(RecoverHp)，服务端每次回复都加两遍
    //   （客户端只应用一次事件），实测服务端 hp 恒高于客户端 1~4 点。
    p = state_.player(seat);
    if (p == nullptr) return;
    const int heal = std::min(n, p->max_hp - p->hp);
    GameEvent e;
    e.type = EventType::RecoverHp; e.seat = seat;
    e.value = heal > 0 ? heal : 0; e.reason = reason;
    if (e.value > 0) push_event(e);
    ctx.timing = Timing::RecoverEnd; fire_timing(Timing::RecoverEnd, ctx);
}

void Engine::api_lose_hp(int seat, int n, const char* reason) {
    PlayerState* p = state_.player(seat);
    if (p == nullptr || !p->alive || n <= 0) return;
    // 失去体力：无来源，走 LoseHpBegin → 扣减 → LoseHpEnd（8.6）
    EffectCtx ctx;
    ctx.eng = this; ctx.src_seat = seat; ctx.target_seat = seat; ctx.int_arg = n;
    ctx.timing = Timing::LoseHpBegin; fire_timing(Timing::LoseHpBegin, ctx);
    GameEvent b; b.type = EventType::LoseHp; b.seat = seat; b.value = n; b.reason = reason;
    push_event(b);
    reduce_hp(seat, n);
    ctx.timing = Timing::LoseHpEnd; fire_timing(Timing::LoseHpEnd, ctx);
    drain_derived();          // 失去体力导致的濒死/死亡同样走插入结算
}

void Engine::api_damage(int from, int to, int amount, const CardId& src_card,
                        uint32_t property, const char* reason) {
    // ★伤害作为**衍生事件**压栈后同步排空：既保持与调用方一致的时序，
    //   又让"伤害中插入濒死/死亡"走真正的 LIFO 插入结算（8.6 / A4）。
    GameEvent ev;
    ev.type = EventType::Damage;
    ev.seat = from; ev.target_seat = to; ev.value = amount;
    ev.card = src_card; ev.property = property;
    ev.reason = (reason != nullptr) ? reason : "damage";
    push_derived_event(ev);
    drain_derived();
}

void Engine::api_discard_hand(int seat, std::vector<CardId> cards, const char* reason) {
    (void)reason;
    discard_from_hand(seat, std::move(cards));
}

void Engine::api_move_to_discard(CardId c, const char* reason) {
    // ★S9 修复：**不再**把 seat/from 固定成 (-1, PROCESSING)。
    //   本 API 被武器/技能用来弃置"目标"的牌（麒麟弓/寒冰剑/雌雄/贯石斧），
    //   这些牌其实在**手牌/装备区/判定区**。事件失去归属后：
    //     · 客户端手牌镜像删不掉（owner 自己看不到失去的牌）；
    //     · apply_event 的手牌张数也不减 → 全场 hand_count 虚高；
    //     · CardsMove 的 from_area 错成 PROCESSING，相关技能判定失真。
    //   这里按牌的实际位置推断归属；找不到（如在处理区）则维持"主体未知"，
    //   与 A2 审查口径一致（未知主体不产生 CardsMove* 时机）。
    int owner = -1;
    CardArea from = CardArea::PROCESSING;
    auto& d = state_.data_;
    for (std::size_t i = 0; i < d.players.size() && owner < 0; ++i) {
        const PlayerState& p = d.players[i];
        const auto has = [&](const std::vector<CardId>& v) {
            return std::any_of(v.begin(), v.end(),
                               [&](const CardId& x) { return x.raw == c.raw; });
        };
        if (has(p.hand))       { owner = static_cast<int>(i); from = CardArea::HAND;  break; }
        if (has(p.judge_area)) { owner = static_cast<int>(i); from = CardArea::JUDGE; break; }
        for (const auto& slot : p.equip_slots) {
            if (has(slot))     { owner = static_cast<int>(i); from = CardArea::EQUIP; break; }
        }
    }
    move_to_discard(c, reason, from, owner);
}

void Engine::api_steal_hand(int dst, int src, std::vector<CardId> cards, const char* reason) {
    PlayerState* a = state_.player(src);
    PlayerState* b = state_.player(dst);
    if (a == nullptr || b == nullptr || !b->alive) return;
    for (const auto& c : cards) {
        auto it = std::find_if(a->hand.begin(), a->hand.end(),
                               [&](const CardId& x) { return x.raw == c.raw; });
        if (it == a->hand.end()) continue;
        a->hand.erase(it);
        detach_card(c);   // ★不变量：入区前先从其它区域摘除
        b->hand.push_back(c);
        GameEvent e;
        e.type = EventType::MoveCards; e.seat = src; e.target_seat = dst;
        e.card = c; e.from_area = CardArea::HAND; e.to_area = CardArea::HAND;
        e.count = 1; e.reason = reason;
        push_event_mirror(e);
    }
}

void Engine::api_steal_equip(int dst, int src, CardId c, const char* reason) {
    PlayerState* a = state_.player(src);
    PlayerState* b = state_.player(dst);
    if (a == nullptr || b == nullptr || !b->alive) return;
    for (auto& slot : a->equip_slots) {
        auto it = std::find_if(slot.begin(), slot.end(),
                               [&](const CardId& x) { return x.raw == c.raw; });
        if (it == slot.end()) continue;
        slot.erase(it);
        detach_card(c);   // ★不变量：入区前先从其它区域摘除
        b->hand.push_back(c);
        GameEvent e;
        e.type = EventType::MoveCards; e.seat = src; e.target_seat = dst;
        e.card = c; e.from_area = CardArea::EQUIP; e.to_area = CardArea::HAND;
        e.count = 1; e.reason = reason;
        push_event_mirror(e);
        return;
    }
}

void Engine::api_skip_phase(int seat, int phase_value, const char* reason) {
    (void)seat; (void)reason;
    // 记录需跳过的阶段；由 advance_phase() 在推进时置 SKIPPED
    if (std::find(skipped_phases_.begin(), skipped_phases_.end(), phase_value) ==
        skipped_phases_.end())
        skipped_phases_.push_back(phase_value);
}

int Engine::api_skill_counter(const std::string& key) const {
    auto it = skill_counters_.find(key);
    return it == skill_counters_.end() ? 0 : it->second;
}
int Engine::api_phase_counter(int seat, const std::string& key) const {
    auto it = phase_counters_.find(std::to_string(seat) + "#" + key);
    return it == phase_counters_.end() ? 0 : it->second;
}
void Engine::api_set_phase_counter(int seat, const std::string& key, int v) {
    phase_counters_[std::to_string(seat) + "#" + key] = v;
}
void Engine::api_clear_phase_counters(int seat) {
    const std::string pfx = std::to_string(seat) + "#";
    for (auto it = phase_counters_.begin(); it != phase_counters_.end();) {
        if (it->first.compare(0, pfx.size(), pfx) == 0) it = phase_counters_.erase(it);
        else ++it;
    }
}
void Engine::api_bump_skill_counter(const std::string& key, int n) {
    skill_counters_[key] += n;
}

CardId Engine::api_judge_replace(int seat, CardId c, const char* reason) {
    // ★S5.4（补齐）：【鬼才】"用一张手牌**替换**判定牌"。
    //   修复前是"弃一张手牌后重新判定一次"（重翻一张新牌），与官方"替换"不同：
    //   官方是玩家**挑选**手牌充当判定牌，结果完全可控。
    // ★S9 验收：改判必须**绑定当前判定**。没有进行中的判定（或已过改判窗口）
    //   时拒绝，绝不能把牌存进全局槽——修复前正是它把改判补到了下一次判定，
    //   再把那张牌从无关玩家手里抽走。
    if (c.raw == 0) return CardId{};
    if (!pending_judge_.active || pending_judge_.stage != 0) return CardId{};
    PlayerState* p = state_.player(seat);
    if (p == nullptr) return CardId{};
    auto it = std::find_if(p->hand.begin(), p->hand.end(),
                           [&](const CardId& x) { return x.raw == c.raw; });
    if (it == p->hand.end()) return CardId{};
    p->hand.erase(it);
    detach_card(c);   // ★不变量：入区前先从其它区域摘除
    state_.data_.processing_area.push_back(c);
    pending_judge_.final_card = c;
    GameEvent e;
    e.type = EventType::MoveCards; e.seat = seat; e.card = c;
    e.from_area = CardArea::HAND; e.to_area = CardArea::PROCESSING;
    e.count = 1; e.reason = reason != nullptr ? reason : "judge_replace";
    push_event_mirror(e);
    return c;
}

CardId Engine::api_judge_card(int seat, const char* reason) {
    // ★S9 验收：判定恢复时，效果重跑的第一个 api_judge_card 直接取已解算结果，
    //   不得重新翻牌（否则【鬼才】改判后又会多翻一张）。
    if (judge_result_override_valid_) {
        judge_result_override_valid_ = false;
        return judge_result_override_;
    }
    const JudgeConsumer saved = judge_consumer_;
    if (judge_consumer_ == JudgeConsumer::NONE && cur_effect_ctx_ != nullptr)
        judge_consumer_ = JudgeConsumer::SKILL;
    const CardId r = run_judge(seat, reason);
    judge_consumer_ = saved;
    return r;
}

bool Engine::api_take_from_discard(int seat, CardId c) {
    auto& d = state_.data_;
    auto it = std::find_if(d.discard_pile.begin(), d.discard_pile.end(),
                           [&](const CardId& x) { return x.raw == c.raw; });
    // ★A5（S5.4a 审查）：【奸雄】在 DamageEnd 触发时，造成伤害的那张牌可能仍在
    //   **处理区**（尚未 flush_processing 进弃牌堆），此时弃牌堆里找不到 →
    //   技能静默失效。故回退到处理区查找。
    if (it == d.discard_pile.end()) {
        auto pit = std::find_if(d.processing_area.begin(), d.processing_area.end(),
                                [&](const CardId& x) { return x.raw == c.raw; });
        if (pit == d.processing_area.end()) return false;
        d.processing_area.erase(pit);
        PlayerState* pp = state_.player(seat);
        if (pp == nullptr) return false;
        detach_card(c);   // ★不变量：入区前先从其它区域摘除
        pp->hand.push_back(c);
        GameEvent ge;
        ge.type = EventType::MoveCards; ge.seat = seat; ge.card = c;
        // ★S9（8.9.4）：to_area=HAND 必须带 target_seat（owner）。
        //   缺失时 filter_event_for 无法识别 owner → 连【奸雄】拿到的牌
        //   都不下发给本人，客户端手牌镜像缺牌、hand_count 也不增长。
        ge.target_seat = seat;
        ge.from_area = CardArea::PROCESSING; ge.to_area = CardArea::HAND;
        ge.count = 1; ge.reason = "gain";
        push_event_mirror(ge);
        return true;
    }
    d.discard_pile.erase(it);
    PlayerState* p = state_.player(seat);
    if (p == nullptr) return false;
    detach_card(c);   // ★不变量：入区前先从其它区域摘除
    p->hand.push_back(c);
    GameEvent e;
    e.type = EventType::MoveCards; e.seat = seat; e.card = c;
    e.target_seat = seat;   // ★S9：to_area=HAND 的 owner（同上方 processing 分支）
    e.from_area = CardArea::DISCARD; e.to_area = CardArea::HAND;
    e.count = 1; e.reason = "gain";
    push_event_mirror(e);
    return true;
}

int Engine::api_steal_random_hand(int dst, int src, int n) {
    PlayerState* a = state_.player(src);
    PlayerState* b = state_.player(dst);
    if (a == nullptr || b == nullptr || !b->alive || a->hand.empty()) return 0;
    int got = 0;
    for (int i = 0; i < n && !a->hand.empty(); ++i) {
        const std::size_t idx = static_cast<std::size_t>(
            rng_.rand_int(0, static_cast<int>(a->hand.size()) - 1));
        const CardId c = a->hand[idx];
        a->hand.erase(a->hand.begin() + static_cast<long>(idx));
        detach_card(c);   // ★不变量：入区前先从其它区域摘除
        b->hand.push_back(c);
        GameEvent e;
        e.type = EventType::MoveCards; e.seat = src; e.target_seat = dst; e.card = c;
        e.from_area = CardArea::HAND; e.to_area = CardArea::HAND;
        e.count = 1; e.reason = "steal";
        push_event_mirror(e);
        ++got;
    }
    return got;
}

int Engine::api_steal_hand_specified(int dst, int src, CardId c) {
    // ★S5.4（补齐）：【反馈】由玩家**指定**抽取来源的哪一张手牌。
    //   api_steal_random_hand 是随机的，官方牌面"获得其一张牌"应由获得方选择。
    PlayerState* a = state_.player(src);
    PlayerState* b = state_.player(dst);
    if (a == nullptr || b == nullptr || !b->alive) return 0;
    auto it = std::find_if(a->hand.begin(), a->hand.end(),
                           [&](const CardId& x) { return x.raw == c.raw; });
    if (it == a->hand.end()) return 0;         // 牌已不在来源手里（期间被移动）
    a->hand.erase(it);
    detach_card(c);   // ★不变量：入区前先从其它区域摘除
    b->hand.push_back(c);
    GameEvent e;
    e.type = EventType::MoveCards; e.seat = src; e.target_seat = dst; e.card = c;
    e.from_area = CardArea::HAND; e.to_area = CardArea::HAND;
    e.count = 1; e.reason = "steal";
    push_event_mirror(e);
    return 1;
}

// ★H-21（S5 精审）：官方【反馈】"获得伤害来源的**一张牌**"——"一张牌"在三国杀
//   术语里包含**手牌与装备区**的牌。修复前 second_ask 的 option_cards 只列
//   `v->hand`，玩家无从选择装备，与官方描述不符（登记为简化项 S-09，现修复）。
//   本 API 在来源的**手牌 + 装备区**中查找指定牌并转移给 dst。
int Engine::api_steal_any_specified(int dst, int src, CardId c) {
    PlayerState* a = state_.player(src);
    PlayerState* b = state_.player(dst);
    if (a == nullptr || b == nullptr || !b->alive || c.raw == 0) return 0;
    bool in_hand = false;
    for (const CardId& x : a->hand)
        if (x.raw == c.raw) { in_hand = true; break; }
    bool in_equip = false;
    if (!in_hand) {
        for (const auto& slot : a->equip_slots)
            for (const CardId& x : slot)
                if (x.raw == c.raw) { in_equip = true; break; }
    }
    if (!in_hand && !in_equip) return 0;      // 牌已不在来源处（期间被移动）
    const CardArea from_area = in_hand ? CardArea::HAND : CardArea::EQUIP;
    detach_card(c);   // ★不变量：入区前先从其它区域摘除（含装备槽）
    b->hand.push_back(c);
    GameEvent e;
    e.type = EventType::MoveCards; e.seat = src; e.target_seat = dst; e.card = c;
    e.from_area = from_area; e.to_area = CardArea::HAND;
    e.count = 1; e.reason = "steal";
    push_event_mirror(e);
    return 1;
}

void Engine::api_gain_card(int seat, CardId c) {
    if (c.raw == 0) return;   // ★同上
    PlayerState* p = state_.player(seat);
    if (p == nullptr) return;
    // ★P0-4（S5.4 审查）：获得一张"已在其他区域中"的牌时，必须**先从原区域移除**。
    //   修复前只做 hand.push_back，导致同一张牌同时存在于弃牌堆与手牌
    //   → 牌总数凭空 +1（【洛神】最多循环 20 次、【天妒】每次判定，均可叠加）。
    //   牌数不守恒会破坏 8.2 确定性对拍与 8.9.4 fingerprint 重连校验，且
    //   **不报错、无 ERROR 日志**——与本阶段已修的"幻影牌"同为最难查的一类。
    //   （【奸雄】走的是 api_take_from_discard，本就正确；本函数此前是唯一漏网的。）
    detach_card(c);
    p->hand.push_back(c);
    GameEvent e;
    e.type = EventType::MoveCards; e.seat = seat; e.card = c;
    e.target_seat = seat;   // ★S9：to_area=HAND 的 owner（【洛神】/【天妒】等获得牌）
    e.from_area = CardArea::DECK; e.to_area = CardArea::HAND;
    e.count = 1; e.reason = "gain";
    push_event_mirror(e);
}

void Engine::api_set_turn_flag(const std::string& key) { turn_flags_.insert(key); }
bool Engine::api_has_turn_flag(const std::string& key) const {
    return turn_flags_.find(key) != turn_flags_.end();
}

void Engine::api_set_no_respond_target(int seat) {
    // ★A4：按目标记录（布尔版本会让多目标【杀】的全部目标都不能出【闪】）
    settle_.no_respond_target = seat;
}

// ============================================================
//  S5.4b：复杂交互 API
// ============================================================
std::vector<CardId> Engine::api_peek_deck(int n) const {
    const auto& deck = state_.data_.deck_pile;
    std::vector<CardId> out;
    if (n <= 0) return out;
    const int take = std::min<int>(n, static_cast<int>(deck.size()));
    // deck_pile.back() 是牌堆顶（draw 时 pop_back）
    for (int i = 0; i < take; ++i)
        out.push_back(deck[deck.size() - 1 - static_cast<std::size_t>(i)]);
    return out;
}

void Engine::api_reorder_deck(const std::vector<CardId>& cards, bool to_bottom) {
    auto& deck = state_.data_.deck_pile;
    // ★安全性：只允许重排"当前牌堆顶的这 N 张"（观星语义），
    //   传入不属于牌堆顶的牌一律忽略——防止技能凭空造牌或把弃牌塞回牌堆。
    std::vector<CardId> valid;
    for (const CardId& c : cards) {
        bool found = false;
        const std::size_t win = (cards.size() < deck.size()) ? cards.size() : deck.size();
        for (std::size_t j = 0; j < win && !found; ++j) {
            const std::size_t idx = deck.size() - 1 - j;
            if (deck[idx].raw == c.raw) found = true;
        }
        if (found) valid.push_back(c);
    }
    if (valid.empty()) return;
    // 从牌堆顶移除这 N 张（按任意顺序在原区间内删除）
    for (const CardId& c : valid) {
        auto it = std::find_if(deck.begin(), deck.end(),
                               [&](const CardId& x) { return x.raw == c.raw; });
        if (it != deck.end()) deck.erase(it);
    }
    if (to_bottom) {
        // 置于牌堆底：insert 到 begin()（因为 back() 是顶）
        deck.insert(deck.begin(), valid.begin(), valid.end());
    } else {
        // 置于牌堆顶：按给定顺序 push_back，使 valid[0] 成为最顶（下一个被摸）
        for (auto it = valid.rbegin(); it != valid.rend(); ++it) deck.push_back(*it);
    }
    GameEvent e;
    e.type = EventType::MoveCards; e.reason = to_bottom ? "reorder_bottom" : "reorder_top";
    e.count = static_cast<int>(valid.size());
    push_event_mirror(e);
}

void Engine::api_redirect_target(int new_target) {
    const PlayerState* p = state_.player(new_target);
    if (p == nullptr || !p->alive) return;
    if (!settle_.active) return;
    // ★只允许转移到"非原目标"的其他角色（【流离】转移给攻击范围内的一名其他角色）
    settle_.redirect_target = new_target;
}

void Engine::api_give_hand(int src, int dst, std::vector<CardId> cards,
                           const char* reason) {
    PlayerState* sp = state_.player(src);
    PlayerState* dp = state_.player(dst);
    if (sp == nullptr || dp == nullptr || !dp->alive) return;
    for (const CardId& c : cards) {
        auto it = std::find_if(sp->hand.begin(), sp->hand.end(),
                               [&](const CardId& x) { return x.raw == c.raw; });
        if (it == sp->hand.end()) continue;
        sp->hand.erase(it);
        detach_card(c);   // ★不变量：入区前先从其它区域摘除
        dp->hand.push_back(c);
        GameEvent e;
        e.type = EventType::MoveCards; e.seat = src; e.target_seat = dst; e.card = c;
        e.from_area = CardArea::HAND; e.to_area = CardArea::HAND;
        e.count = 1; e.reason = reason ? reason : "give";
        push_event_mirror(e);
        // ★触发"失去手牌后"时机（主体 = 给出者 src），供【连营】等判定
        fire_cards_move(src, CardArea::HAND, CardArea::HAND, 1, reason ? reason : "give");
    }
}

void Engine::api_virtual_duel(int a, int b, const char* reason) {
    // ★【离间】：a 视为对 b 使用【决斗】。无实体牌 → settle_.card 为空，
    //   且 eff->wuxie_able 需置 false（不能被【无懈可击】抵消）。
    const PlayerState* pa = state_.player(a);
    const PlayerState* pb = state_.player(b);
    if (pa == nullptr || pb == nullptr || !pa->alive || !pb->alive || a == b) return;
    const CardEffect* eff = card_effect(CardType::TRICK_INSTANT,
                                        static_cast<uint8_t>(TrickName::JUEDOU));
    if (eff == nullptr) return;
    resolved_triggers_.clear();
    settle_ = Settlement{};
    settle_.active = true;
    settle_.src = a;
    settle_.card_type = CardType::TRICK_INSTANT;
    settle_.card_name = static_cast<uint8_t>(TrickName::JUEDOU);
    settle_.eff = eff;
    settle_.targets.assign(1, b);
    settle_.idx = 0;
    settle_.stage = 0;
    settle_.wuxie_idx = 0; settle_.wuxie_net = 0; settle_.wuxie_depth = 0; settle_.wuxie_last_seat = -1;
    settle_.no_wuxie = true;      // ★虚拟决斗不可被无懈
    settle_.duel_responder = b;
    settle_.duel_other = a;
    (void)reason;
}

int Engine::api_hand_limit(int seat) const {
    const PlayerState* p = state_.player(seat);
    if (p == nullptr) return 0;
    // 基准 = 当前体力（官方规则），再叠加 HAND_LIMIT 类 RuleMod
    int limit = p->hp > 0 ? p->hp : 0;
    // ★P1-2（S5.4 审查）：必须构造 ctx 传给 rule_mod_sum。
    //   传 nullptr 时 rule_mod_sum 会**跳过所有 condition**（无条件生效），
    //   【妄尊】"令主公本回合手牌上限-1" 就会变成对所有人生效且永久生效。
    EffectCtx hc;
    hc.eng = const_cast<Engine*>(this);
    hc.src_seat = seat; hc.target_seat = seat;
    limit += rule_mod_sum(state_.data_, seat, RuleModKind::HAND_LIMIT, &hc);
    return limit < 0 ? 0 : limit;
}

// ---- S5.6：标准包装备 API ----
void Engine::api_set_ignore_armor(int target) {
    settle_.ignore_armor_target = target;
}

void Engine::api_prevent_damage() {
    damage_prevented_ = true;
}

void Engine::api_force_effect() {
    settle_.force_effect = true;
}

void Engine::api_queue_extra_sha(int src, int target, const CardId& c) {
    extra_sha_.src = src; extra_sha_.target = target; extra_sha_.card = c;
}

// ★S5.6【五谷丰登】：亮出牌堆顶 n 张（移入处理区）。同一次结算内幂等。
//   放在处理区的原因：处理区是引擎既有概念，生命周期与本次结算一致，
//   结算结束时 flush_processing 会把未被取走的剩余牌自动置入弃牌堆
//   —— 正是官方"使用结算结束后，将这些牌中剩余的牌置入弃牌堆"。
std::vector<CardId> Engine::api_reveal_deck(int n) {
    if (!settle_.revealed.empty() || n <= 0) return settle_.revealed;
    auto& d = state_.data_;
    for (int i = 0; i < n; ++i) {
        if (d.deck_pile.empty()) break;
        CardId c = d.deck_pile.back();
        d.deck_pile.pop_back();
        if (c.raw == 0) { --i; continue; }     // ★空牌哨兵不进处理区（幻影牌防线）
        d.processing_area.push_back(c);
        settle_.revealed.push_back(c);
    }
    // ★不 fire CardsMove*：亮牌的主体未知（牌来自牌堆），
    //   触发"失去牌后"类技能（连营/枭姬）会造成误触发（审查 A2 同一判据）。
    return settle_.revealed;
}

bool Engine::api_take_revealed(int seat, CardId c) {
    if (c.raw == 0) return false;
    auto it = std::find_if(settle_.revealed.begin(), settle_.revealed.end(),
                           [&](const CardId& x) { return x.raw == c.raw; });
    if (it == settle_.revealed.end()) return false;      // 不在亮出的牌中 → 视为伪造
    settle_.revealed.erase(it);
    PlayerState* p = state_.player(seat);
    if (p == nullptr) return false;
    detach_card(c);                                      // 先从处理区摘除
    p->hand.push_back(c);
    GameEvent e;
    e.type = EventType::MoveCards; e.seat = seat; e.card = c;
    e.target_seat = seat;   // ★S9：to_area=HAND 的 owner（五谷丰登取牌）
    e.from_area = CardArea::PROCESSING; e.to_area = CardArea::HAND;
    e.count = 1; e.reason = "wugu";
    push_event_mirror(e);
    return true;
}

bool Engine::api_discard_card_of(int seat, CardId c, const char* reason) {
    if (c.raw == 0) return false;
    PlayerState* p = state_.player(seat);
    if (p == nullptr) return false;
    CardArea from = CardArea::HAND;
    bool found = false;
    auto hit = [&](std::vector<CardId>& v) {
        auto it = std::find_if(v.begin(), v.end(),
                               [&](const CardId& x) { return x.raw == c.raw; });
        if (it == v.end()) return false;
        v.erase(it); return true;
    };
    if (hit(p->hand))                       { from = CardArea::HAND;    found = true; }
    else if (hit(p->judge_area))            { from = CardArea::JUDGE;   found = true; }
    else for (std::size_t i = 0; i < 5 && !found; ++i)
        if (hit(p->equip_slots[i]))         { from = CardArea::EQUIP;   found = true; }
    if (!found) return false;
    // ★move_to_discard 内部已 fire_cards_move(seat,...) + push_event_mirror，
    //   此处**不得**再补一次（否则事件与时机各触发两遍，连营/枭姬会重复触发）。
    move_to_discard(c, reason, from, seat);
    return true;
}

bool Engine::api_gain_card_of(int dst, int src, CardId c, const char* reason) {
    if (c.raw == 0) return false;
    PlayerState* a = state_.player(src);
    PlayerState* b = state_.player(dst);
    if (a == nullptr || b == nullptr || !b->alive) return false;
    CardArea from = CardArea::HAND;
    bool found = false;
    auto hit = [&](std::vector<CardId>& v) {
        auto it = std::find_if(v.begin(), v.end(),
                               [&](const CardId& x) { return x.raw == c.raw; });
        if (it == v.end()) return false;
        v.erase(it); return true;
    };
    if (hit(a->hand))                       { from = CardArea::HAND;  found = true; }
    else if (hit(a->judge_area))            { from = CardArea::JUDGE; found = true; }
    else for (std::size_t i = 0; i < 5 && !found; ++i)
        if (hit(a->equip_slots[i]))         { from = CardArea::EQUIP; found = true; }
    if (!found) return false;
    GameEvent ge;
    ge.type = EventType::MoveCards; ge.seat = src; ge.target_seat = dst; ge.card = c;
    ge.from_area = from; ge.to_area = CardArea::HAND; ge.count = 1; ge.reason = reason;
    push_event_mirror(ge);
    detach_card(c);
    b->hand.push_back(c);
    fire_cards_move(src, from, CardArea::HAND, 1, reason);
    return true;
}

int Engine::api_current_target_count() const {
    return static_cast<int>(settle_.targets.size());
}

const std::vector<CardId>& Engine::api_equip_slot(int seat, int slot) const {
    static const std::vector<CardId> kEmpty;
    const PlayerState* p = state_.player(seat);
    if (p == nullptr || slot < 0 || slot >= 5) return kEmpty;
    return p->equip_slots[slot];
}

int Engine::api_distance(int from, int to) const {
    Query q(state_);
    return q.distance(from, to);
}

int Engine::api_attack_range(int seat) const {
    Query q(state_);
    return q.attack_range(seat);
}

bool Engine::api_is_legal_target(int src, int tgt, CardType type, uint8_t name) const {
    return target_legal(src, tgt, type, name);
}

// ============================================================
//  S5.3：时机派发（逆时针 + 单角色优先级：武将技 → 装备技 → 出牌）
// ============================================================

std::vector<int> Engine::counter_clockwise_from(int from) const {
    return ccw_order(state_.data_, from < 0 ? state_.data_.current_seat : from);
}

std::string Engine::trigger_key(const std::string& skill_id, int seat, Timing t) const {
    return skill_id + "#" + std::to_string(seat) + "#" + std::to_string(static_cast<int>(t));
}

// ★H-07（S5 精审）："指定目标"类时机的触发计数必须**按目标独立**。
//   官方【铁骑】是"使用【杀】**指定目标后**"判定——【方天画戟】一次【杀】指定
//   三名角色时，三个目标是三次独立事件，每个都可发动一次铁骑。
//   修复前 trigger_key 只含 (skill_id#seat#timing)，同一结算窗口内第二次
//   fire（第二个目标）会被 use_limit=1 挡掉 → **只有第一个目标能发动铁骑**。
//   ★为什么按时机而非按技能判定：这几个时机的语义本来就是"每指定一个目标触发
//     一次"，按目标计数才是官方语义，不会误伤其他技能。
std::string Engine::trigger_key_for(const std::string& skill_id, int seat, Timing t,
                                    int target_seat) const {
    std::string k = trigger_key(skill_id, seat, t);
    switch (t) {
        case Timing::CardTargeting:
        case Timing::CardBecomingTarget:
        case Timing::CardAfterTargeting:
        case Timing::CardAfterBecomingTarget:
            k += "#t" + std::to_string(target_seat);
            break;
        default:
            break;
    }
    return k;
}

// ★H-10（S5 精审）：返回 true = **已挂起**（压入了二次询问，等待应答）；
//   false = 已当场执行完毕。锁定技此前不支持二次询问（【耀武】"其选择回复1点
//   体力或摸一张牌"只能固定回血），因为 LOCKED 分支是同步自动执行、没有挂起点。
//   现补上：与触发技同一套 pending_trigger_ + awaiting_second 机制，只是跳过
//   YES_NO 那一问（锁定技"必须发动"，没有"是否"这一层）。
bool Engine::execute_skill_now(const SkillDef& sd, EffectCtx& ctx, bool allow_second_ask) {
    // ★T-2：RAII 置位"当前技能 id"，使本次执行期间产生的**所有**事件
    //   都盖上技能章（摸牌/伤害/回复/弃牌…），实现日志全量归因。
    //   ★S9：盖章必须在 apply_cost **之前**——消耗产生的事件（弃牌 MoveCards、
    //     跳过阶段 PhaseChange）同样是技能行为，晚置位会让它们丢失归因，
    //     【克己】的"跳过弃牌阶段"就只剩一个空效果、事件流里完全不可见。
    SkillStamp stamp(this, sd.id);
    // ★S5.4：有消耗的技能必须先**真正支付**消耗，再执行效果。
    //   （CostExecutable 只回答"能否支付"，不产生任何副作用。）
    if (!sd.cost.empty()) apply_cost(sd.cost, ctx);
    // ★S9：技能发动事件（协议 EVT_SKILL_FIRE=12）。只在**初次发动**时发，
    //   allow_second_ask=false 的续跑路径（二次询问应答后执行效果）不重复发。
    //   位置在 apply_cost 之后：消耗事件先落地，发动事件随后，效果事件最后。
    if (allow_second_ask) {
        GameEvent se;
        se.type = EventType::SkillFire;
        se.seat = ctx.src_seat;
        se.target_seat = ctx.target_seat;
        se.skill_id = sd.id;
        se.reason = sd.name_cn;
        push_event(se);
    }
    // ★H-10：锁定技的二次询问——先问清参数，再执行效果。
    //   build 返回 false（无可选项，如【耀武】无合法来源）→ 跳过询问直接执行，
    //   绝不留下"必须应答但没得选"的死 Ask。
    // ★allow_second_ask=false：由"二次询问应答"路径调用时**不得再问**——
    //   否则同一技能在应答回填后又压入同一个二次询问，会**无限循环询问**
    //   （对局卡死，且无任何报错）。
    if (allow_second_ask && sd.second_ask) {
        AskContext ac;
        ac.decider_seat = ctx.src_seat;      // 可被 build 改写（耀武改成伤害来源）
        ac.actor_seat   = ctx.src_seat;
        ac.prompt       = sd.id;
        ac.timeout_ms   = cfg_.ask_time_yes_no_ms;
        if (sd.second_ask(ctx, ac)) {
            // ★S6 千局压测（第三轮）修复：挂起时**同步登记** resolved。
            //   修复前只有"二次询问应答后"才登记（见 inject_answer），而 LOCKED
            //   分支在 execute_skill_now 返回 true 时是 `return false`、
            //   **不登记** resolved。于是同一时机（DamageEnd）后续每次 fire_timing
            //   都会重入本技能：条件仍成立 → 再压一个同名二次询问 Ask。
            //   多个同名 Ask 叠在栈上，前一个被应答后 pending_trigger_ 被清空，
            //   后一个即成为**孤儿 Ask**（无任何分支匹配 → return false）。
            //   ★登记后每个 (技能,座位,时机,目标) 只压一次，孤儿 Ask 不再产生。
            const std::string rk = trigger_key_for(sd.id, ctx.src_seat, ctx.timing,
                                                   ctx.target_seat);
            if (std::find(resolved_triggers_.begin(), resolved_triggers_.end(), rk) ==
                resolved_triggers_.end())
                resolved_triggers_.push_back(rk);
            pending_trigger_.active          = true;
            pending_trigger_.awaiting_second = true;
            pending_trigger_.seat            = ctx.src_seat;
            pending_trigger_.skill_id        = sd.id;
            pending_trigger_.ctx             = ctx;
            pending_trigger_.second_stage    = 0;
            push_ask(ac);
            return true;                      // 挂起
        }
    }
    bool any = false;
    // ★S9 验收：效果内发起的判定若挂起（【鬼才】），恢复时需要同一份 ctx
    //   （【洛神】用它记录循环进度）与技能 id。
    EffectCtx* saved_effect_ctx = cur_effect_ctx_;
    cur_effect_ctx_ = &ctx;
    for (std::size_t i = 0; i < sd.effects.size(); ++i) {
        if (i < sd.effect_exec_checks.size() && !sd.effect_exec_checks[i](ctx)) continue;
        if (sd.effects[i](ctx)) any = true;
    }
    cur_effect_ctx_ = saved_effect_ctx;
    if (any && sd.is_persistent()) {
        // 持续效果登记：由引擎统一清理（8.6 ⑥，禁止技能自写清理逻辑）
        PersistEntry pe;
        pe.skill_id = sd.id;
        pe.source_seat = ctx.src_seat;
        pe.end_timing = sd.end_timing;
        pe.persist_after_skill_lost = sd.persist_after_skill_lost;
        persist_effects_.push_back(pe);
    }
    return false;                             // 未挂起
}

bool Engine::fire_timing(Timing t, EffectCtx& ctx) {
    auto& d = state_.data_;
    // ★A-1（S5 精审 H-04）：进入时机分派前，先把**逻辑牌面**填好。
    //   优先级：①调用方已显式填入（ctx.use_set）→ 原样保留；
    //           ②本次正处在牌结算中（settle_.active）→ 取 settle_.card_type/card_name
    //             （转化技下这是"被当作的牌"，非转化下等于实体牌）；
    //           ③回退实体牌 card_spec(ctx.card)。
    //   不填则一切 is_sha(ctx.card) 式的判定在转化牌上恒 false
    //   （空城/同疾/铁骑/谦逊/集智/青釭剑/仁王盾…全部静默失效）。
    if (!ctx.use_set) {
        if (settle_.active) {
            ctx.use_set  = true;
            ctx.use_type = settle_.card_type;
            ctx.use_name = settle_.card_name;
        } else if (ctx.card.raw != 0) {
            if (const CardSpec* sp0 = card_spec(ctx.card)) {
                ctx.use_set  = true;
                ctx.use_type = sp0->type;
                ctx.use_name = sp0->name;
            }
        }
    }
    // 非任何角色回合（回合已结束/死亡插入）：从当前座位起；规则 8.6 ①的特例
    const int anchor = d.current_seat >= 0 ? d.current_seat : 0;
    for (int seat : ccw_order(d, anchor)) {
        const PlayerState* p = state_.player(seat);
        if (p == nullptr || !p->alive) continue;
        // 单角色同时机：武将技能 → 装备技能（8.6 结算顺序 ②）
        //   ★改走 skills_of_seat：原实现只取武将技，**装备技（from_equip）从不参与**，
        //     与注释声明的优先级不符（S5.3 审查 B2）。
        for (const SkillDef* sd : skills_of_seat(d, seat)) {
            if (sd->timing != t) continue;
            // ★S5.4a 审查 A1：condition / cost / 首效果必须站在**技能拥有者**视角判定。
            //   直接用外层 ctx 会把"事件主体"当成技能拥有者，带来两类静默错误：
            //     ①对"受到伤害后"触发的技能，拥有者 == 受伤者，伤害来源信息丢失
            //       →【反馈】偷自己、【刚烈】伤自己；
            //     ②my_turn()/current_seat==src_seat 之类判定恒真
            //       →【闭月】【苦肉】【结姻】在**所有人**的回合触发、【克己】人人可跳过弃牌。
            //   故先构造 c2（拥有者视角），再判定；事件主体另存 event_src_seat 供归属校验。
            EffectCtx c2 = ctx;
            c2.src_seat = seat;                      // 技能拥有者
            c2.target_seat = ctx.target_seat;
            c2.event_src_seat = ctx.src_seat;        // ★事件主体（不被覆盖）
            c2.skill_id = sd->id;
            c2.timing = t;

            // ★S6 千局压测修复（孤儿 Ask）：若已有一个"是否发动/二次询问"的 Ask
            //   挂起（pending_trigger_.active），**绝不能**再覆盖 pending_trigger_。
            //   覆盖后先前那个 Ask 变成孤儿：应答时 `pending_trigger_.skill_id`
            //   已指向别的技能，且 awaiting_second 语义错配 → 找不到匹配分支 →
            //   落到函数末尾 `pop_ask(); return false` → **整条 Answer 被拒**。
            //   【耀武】的 CHOOSE_OPTIONS 被拒即由此而来（与 S5.6 已修的
            //   "孤儿求桃 Ask"同一类故障）。此处停发即可：Ask 应答后本时机
            //   会被重新分派，技能不会丢失（resolved_triggers_ 尚未登记）。
            if (pending_trigger_.active) break;

            if (sd->condition && !sd->condition(c2)) continue;
            if (!CostExecutable(sd->cost, c2)) continue;
            // 无消耗技能硬约束：至少**首效果**可执行才允许发动（8.6）
            if (sd->cost.empty() && !sd->effect_exec_checks.empty() &&
                !sd->effect_exec_checks[0](c2)) continue;
            const std::string key = trigger_key_for(sd->id, seat, t, c2.target_seat);
            // ★B1：按 use_limit 计数（修复前只查"是否已存在"，use_limit 是死字段）
            // ★repeat_while_yes（【苦肉】）：不按次数封顶，但**答"否"后不再问**
            //   （见 inject_answer：仅在答"否"时登记 resolved，答"是"允许继续发动）。
            if (sd->once_per_phase && !sd->repeat_while_yes) {
                const int used = static_cast<int>(
                    std::count(resolved_triggers_.begin(), resolved_triggers_.end(), key));
                const int limit = sd->use_limit > 0 ? sd->use_limit : 1;
                if (used >= limit) continue;             // 已达本窗口触发上限
            } else if (sd->repeat_while_yes) {
                // 只在"已明确拒绝"时跳过；答"是"的登记不写，故此处恒不命中
                if (std::find(resolved_triggers_.begin(), resolved_triggers_.end(),
                              key + "#no") != resolved_triggers_.end()) continue;
            }

            // ★S5.4：触发技 = "时机到了**可以**发动"，必须给玩家选择权。
            //   锁定技（LOCKED）满足条件即自动生效，不询问。
            // ★S5.4b：ACTIVE（主动技）与 TRIGGERED 一样走"询问是否发动"。
            //   ★修复前只有 TRIGGERED 进询问分支，ACTIVE 会**落到 LOCKED 的
            //     自动执行分支**——主动技被无条件自动发动（不询问、不计消耗语义），
            //     【青囊】因此每回合自动回血 → 对局永远打不完（沙箱复现：1108 回合）。
            if (sd->kind == SkillKind::TRIGGERED || sd->kind == SkillKind::ACTIVE) {
                pending_trigger_.active   = true;
                pending_trigger_.seat     = seat;
                pending_trigger_.skill_id = sd->id;
                pending_trigger_.ctx      = c2;
                AskContext ac;
                ac.ask_type     = AskType::YES_NO;
                ac.decider_seat = seat;
                ac.actor_seat   = ctx.src_seat;
                ac.prompt       = sd->id;
                ac.min_choose   = 0;
                ac.max_choose   = 1;
                ac.timeout_ms   = cfg_.ask_time_yes_no_ms;
                push_ask(ac);
                trigger_suspended_ = true;
                return false;      // ★立即停止：调用方检查 trigger_suspended_ 后必须 return
            }
            // LOCKED：自动生效（不询问）
            // ★H-10：若技能带二次询问（【耀武】），execute_skill_now 会挂起等待应答，
            //   此时**必须**中止时机分派并让调用方返回（同 TRIGGERED 分支的处理）。
            if (execute_skill_now(*sd, c2)) {
                trigger_suspended_ = true;
                return false;
            }
            resolved_triggers_.push_back(key);
        }
        if (over_) return false;
    }
    cleanup_persist_effects(t, d.current_seat);
    return false;
}

void Engine::cleanup_persist_effects(Timing t, int seat) {
    (void)seat;
    // 到期的持续效果在此统一清理；未到期者保留
    auto it = std::remove_if(persist_effects_.begin(), persist_effects_.end(),
        [&](const PersistEntry& pe) {
            if (pe.end_timing == PersistEndTiming::UNTIL_CURRENT_TURN_END)
                return t == Timing::TurnEnd;
            if (pe.end_timing == PersistEndTiming::PHASE_END)
                return t == Timing::PhaseEnd;
            if (pe.end_timing == PersistEndTiming::WHILE_SOURCE_ALIVE) {
                const PlayerState* p = state_.player(pe.source_seat);
                return p == nullptr || !p->alive;
            }
            // ★C1：原实现只覆盖 3 种 end_timing，其余**永不清理**（持续效果泄漏）。
            if (pe.end_timing == PersistEndTiming::TURN_END_OF_SOURCE)
                return t == Timing::TurnEnd && pe.source_seat == seat;
            if (pe.end_timing == PersistEndTiming::NEXT_TURN_START_OF_SOURCE)
                return t == Timing::TurnStart && pe.source_seat == seat;
            if (pe.end_timing == PersistEndTiming::DYING)   return t == Timing::DyingEnd;
            if (pe.end_timing == PersistEndTiming::DEATH)   return t == Timing::DeathAfter;
            if (pe.end_timing == PersistEndTiming::PHASE_BEFORE) return t == Timing::PhaseBefore;
            if (pe.end_timing == PersistEndTiming::PHASE_START)  return t == Timing::PhaseStart;
            if (pe.end_timing == PersistEndTiming::TURN_BEFORE)  return t == Timing::TurnBefore;
            if (pe.end_timing == PersistEndTiming::TURN_START)   return t == Timing::TurnStart;
            if (pe.end_timing == PersistEndTiming::TURN_END)     return t == Timing::TurnEnd;
            if (pe.end_timing == PersistEndTiming::JUDGE_AFTER)  return t == Timing::JudgeEnd;
            if (pe.end_timing == PersistEndTiming::EQUIP_AFTER)  return t == Timing::CardsEquip;
            if (pe.end_timing == PersistEndTiming::FLIP_AFTER)   return t == Timing::FlipAfter;
            if (pe.end_timing == PersistEndTiming::CHAIN_AFTER)  return t == Timing::ChainAfter;
            // PERMANENT_UNTIL_REMOVED / CUSTOM：显式管理，引擎不清理
            return false;
        });
    persist_effects_.erase(it, persist_effects_.end());
}

// ============================================================
//  S5.3：伤害六要素管线 + 连环传导
// ============================================================

void Engine::run_damage_pipeline(DamageCtx& dc) {
    auto& d = state_.data_;
    PlayerState* tgt = state_.player(dc.to);
    if (tgt == nullptr || !tgt->alive || dc.amount <= 0) return;

    EffectCtx ctx;
    ctx.eng = this;
    ctx.src_seat = dc.from;
    ctx.target_seat = dc.to;
    ctx.card = dc.src_card;
    ctx.timing = Timing::DamageBegin;

    // ① 伤害开始时
    ctx.timing = Timing::DamageBegin; fire_timing(Timing::DamageBegin, ctx);
    if (trigger_suspended_) return;             // ★S5.4：挂起 → 等应答后重入
    if (!tgt->alive || over_) return;
    // ② 造成伤害时（来源侧修正/防止）
    ctx.timing = Timing::DamageCausing; fire_timing(Timing::DamageCausing, ctx);
    if (trigger_suspended_) return;
    if (!tgt->alive || over_) return;
    // ③ 受到伤害时（受伤害侧修正/防止/转移）
    ctx.timing = Timing::DamageSuffering; fire_timing(Timing::DamageSuffering, ctx);
    if (trigger_suspended_) return;
    if (!tgt->alive || over_) return;
    // ★S5.6【寒冰剑】：技能在 DamageCausing/DamageSuffering 内调用 api_prevent_damage()
    //   可防止本次伤害（官方"防止此伤害，改为依次弃置其两张牌"）。
    //   位置必须在③之后、④扣血之前：此时"修正/转移"已结算完，防止作用于最终值。
    if (damage_prevented_) {
        damage_prevented_ = false;
        dc.prevented = true;
    }
    if (dc.prevented) { ctx.timing = Timing::DamageEnd; fire_timing(Timing::DamageEnd, ctx); return; }

    // ★Damage 事件由 drain_derived() 在弹出衍生事件时统一发出（只发一次），
    //   此处不再重复 push（否则每条伤害产生两条 Damage 事件）。
    d.last_damage_source_card = dc.src_card;
    d.last_damage_source_seat = dc.from;
    d.last_damage_source_seat = dc.from;

    // ★P0-5（S5.4 审查）：【裸衣】伤害 +1（RuleModKind::DAMAGE_BONUS）。
    //   修复前该 kind **零读取点**——注册进表了但引擎从不读取，技能完全无效。
    //   位置必须在③受到伤害时之后、④扣血之前：此时"防止/转移/修正"已结算完，
    //   +1 只作用于最终伤害值，不会被后续修正重复计入。
    {
        EffectCtx bc = ctx;
        bc.timing = Timing::DamageSuffering;      // 供 condition 判定牌种（杀/决斗）
        const int bonus = rule_mod_sum(d, dc.from, RuleModKind::DAMAGE_BONUS, &bc);
        if (bonus != 0) {
            dc.amount += bonus;
            if (dc.amount < 0) dc.amount = 0;
        }
    }

    // ★H-06（S5 精审）：把**最终伤害点数**写入 ctx.int_arg，供技能读取。
    //   官方计数类技能（【遗计】"受到 **1 点**伤害后"）必须知道本次伤害是几点，
    //   受 N 点伤害应触发 N 次；修复前 DamageEnd 的 ctx 不带伤害值，技能无从判断。
    //   放在这里（②的修正/加成已结算完、④扣血之前）= 最终值。
    ctx.int_arg = dc.amount;

    // ④ 扣减体力（插入独立 ReduceHp → 濒死求桃）
    const int before = tgt->hp;
    reduce_hp(dc.to, dc.amount);
    // ★第二轮精审 C-02：`actual` = 本次**实际扣减**的体力数（防止/修正后的最终值），
    //   它是连环传导的传导值（见下方 chain_spread 调用）。
    //   修复此处曾有 `(void)actual;`——那是抑制"未使用变量"警告的历史残留，
    //   会让读代码的人误以为该值被丢弃，进而误判连环传导传的是初始伤害值
    //   （第一轮精审就因此误报过一条 P0）。已删除。
    const int actual = before - (tgt->hp > 0 ? tgt->hp : 0);

    // ⑤ 造成伤害后 → ⑥ 受到伤害后 → ⑦ 伤害结算结束
    ctx.timing = Timing::DamageCaused;   fire_timing(Timing::DamageCaused, ctx);
    ctx.timing = Timing::DamageSuffered; fire_timing(Timing::DamageSuffered, ctx);
    ctx.timing = Timing::DamageEnd;      fire_timing(Timing::DamageEnd, ctx);

    // ⑧ 伤害结算结束后：①【酒诗②】翻面相关 → ②连环传导（属性伤害 + 横置才触发）
    ctx.timing = Timing::DamageAfter_Jiushi;
    fire_timing(Timing::DamageAfter_Jiushi, ctx);
    // ★A3：传导值必须是**实际扣减体力数**（经防止/修正后），不是初始伤害值——
    //   这是"链式逐个传导"与"一次性批量传导"的本质区别（8.6）。
    //   修复前传的是 dc.amount，与 chain_spread 自身注释矛盾。
    chain_spread(dc, actual);
    check_game_over();
}

void Engine::chain_spread(DamageCtx& dc, int actual_hp_loss) {
    // 8.6：链式逐个传导（非一次性批量）——A 受伤→A 重置→传给下一个仍横置者 B→
    // B 完整走完一整套伤害管线→B 重置→再传给下一个……直到无更多横置角色。
    if (dc.property == 0) return;                 // 非属性伤害不传导
    if (actual_hp_loss <= 0) return;
    PlayerState* first = state_.player(dc.to);
    if (first == nullptr || !first->chained) return;

    // ★B16：先改状态并写入 Chains 事件，再触发 ChainAfter 时机（回调内读到新值）
    first->chained = false;                       // 传导前先重置自己
    GameEvent ce; ce.type = EventType::Chains; ce.seat = dc.to; ce.value = 0;
    push_event(ce);
    {
        EffectCtx cc;
        cc.eng = this; cc.src_seat = dc.from; cc.target_seat = dc.to;
        cc.timing = Timing::ChainAfter;
        fire_timing(Timing::ChainAfter, cc);
    }

    int cur = dc.to;
    for (int guard = 0; guard < state_.data_.seat_count + 2; ++guard) {
        int next = -1;
        for (int s : ccw_order(state_.data_, cur)) {
            if (s == cur) continue;
            const PlayerState* p = state_.player(s);
            if (p != nullptr && p->alive && p->chained) { next = s; break; }
        }
        if (next < 0) break;                      // 无更多横置角色
        DamageCtx nd;
        nd.from = dc.from; nd.to = next;
        nd.amount = actual_hp_loss;               // ★传导值 = 前一角色**实际扣减数**
        nd.src_card = dc.src_card; nd.property = dc.property;
        run_damage_pipeline(nd);
        cur = next;
        if (over_) break;
    }
}

// ============================================================
//  S5.3：判定（三时机）与延时锦囊
// ============================================================

CardId Engine::run_judge(int seat, const char* reason) {
    auto& d = state_.data_;
    // ★S9 验收：判定不可嵌套。上一判定尚未从改判窗口恢复时，调用方必须已中止；
    //   返回空哨兵，绝不并发开启第二个判定。
    if (pending_judge_.active) return CardId{};
    if (d.deck_pile.empty()) {
        // 牌堆空 → 回洗弃牌堆；仍空则无判定牌
        if (d.discard_pile.empty()) return CardId{};
        std::vector<CardId> reshuffle = d.discard_pile;
        d.discard_pile.clear();
        {
            std::vector<CardId> keep;
            for (const CardId& c : reshuffle)
                if (!card_elsewhere(c)) keep.push_back(c);
            reshuffle.swap(keep);
        }
        d.deck_pile = reshuffle;
        // ★洗牌必须走 SgsRng（确定性红线），禁止 std::shuffle + 外部引擎
        rng_.shuffle(d.deck_pile);
        GameEvent rs; rs.type = EventType::MoveCards; rs.reason = "reshuffle";
        rs.from_area = CardArea::DISCARD; rs.to_area = CardArea::DECK;
        rs.count = static_cast<int>(d.deck_pile.size());
        push_event_mirror(rs);
    }
    const CardId jc = d.deck_pile.back();
    d.deck_pile.pop_back();
    // ★S9 验收：判定牌先进入处理区。它是判定期间**唯一存在**的那张牌，
    //   后续"判定牌入弃牌堆"只可能摘到它本人。修复前它不入任何区域，
    //   弃牌时 detach_card 按 raw 全库搜索 → 会把同 raw 的手牌/装备抽走
    //   （1000 局对拍 seed=13604 的手牌蒸发即由此而来）。
    d.processing_area.push_back(jc);

    EffectCtx ctx; ctx.eng = this; ctx.src_seat = seat; ctx.target_seat = seat;
    ctx.card = jc; ctx.timing = Timing::JudgeBegin;
    pending_judge_ = PendingJudge{};
    pending_judge_.active = true;
    pending_judge_.seat = seat;
    pending_judge_.reason = reason != nullptr ? reason : "";
    pending_judge_.original = jc;
    pending_judge_.final_card = jc;
    pending_judge_.consumer = judge_consumer_;
    judge_consumer_ = JudgeConsumer::NONE;    // 消费一次即失效
    // 判定三时机：JudgeBegin → JudgeResultRevealed（改判）→ JudgeEnd
    fire_timing(Timing::JudgeBegin, ctx);
    GameEvent jb; jb.type = EventType::Judge; jb.seat = seat; jb.card = jc; jb.reason = reason;
    push_event(jb);
    fire_timing(Timing::JudgeResultRevealed, ctx);
    if (trigger_suspended_) {
        // ★改判窗口挂起（【鬼才】）：判定停在这里。run_judge 返回空哨兵，
        //   消费者据此中止并记录续跑点；应答到齐后由 step() 完成判定并续跑。
        capture_judge_consumer();
        return CardId{};
    }
    const CardId res = finish_pending_judge();
    if (trigger_suspended_) {
        // JudgeEnd 时机再次挂起（【天妒】）：同样按哨兵中止，恢复后由 step() 续跑。
        capture_judge_consumer();
        return CardId{};
    }
    // ★S9 验收：同步完成的判定必须就地清理挂起态。
    //   修复前只把 stage 置 2、active 仍为 true，run_judge 在下方把**成功**的判定
    //   也当成挂起返回空哨兵 → 延时锦囊的"命中/流转"整轮不结算，下一回合
    //   以**错误的座位**补做（seed=13604 的闪电改从 s0 起算）。
    pending_judge_ = PendingJudge{};
    return res;
}

bool Engine::processing_contains(CardId c) {
    if (c.raw == 0) return false;
    const auto& v = state_.data_.processing_area;
    return std::any_of(v.begin(), v.end(),
                       [&](const CardId& x) { return x.raw == c.raw; });
}

void Engine::capture_judge_consumer() {
    auto& pj = pending_judge_;
    if (!pj.active || pj.consumer != JudgeConsumer::SKILL) return;
    // 判定是在技能效果/预效果内发起的：保存技能与**当时的** EffectCtx。
    //   【洛神】会在 ctx.int_arg 里记录循环进度，恢复时从该进度继续。
    if (cur_effect_ctx_ == nullptr || skill_ctx_id_.empty()) {
        pj.consumer = JudgeConsumer::NONE;
        return;
    }
    pj.skill_ctx = *cur_effect_ctx_;
    pj.skill_id  = skill_ctx_id_;
}

CardId Engine::finish_pending_judge() {
    auto& pj = pending_judge_;
    if (!pj.active) return CardId{};
    // ① 改判：原判定牌进弃牌堆，并补发一条 Judge(reason=judge_replace)。
    if (!pj.replacement_event_sent) {
        pj.replacement_event_sent = true;
        if (pj.final_card.raw != pj.original.raw) {
            if (processing_contains(pj.original))
                move_to_discard(pj.original, "judge_replaced", CardArea::PROCESSING, pj.seat);
            GameEvent jr; jr.type = EventType::Judge; jr.seat = pj.seat; jr.card = pj.final_card;
            jr.reason = "judge_replace";
            push_event(jr);
        }
    }
    // ② 判定牌生效后（天妒/洛神等）。可能再次挂起（询问是否发动）。
    if (pj.stage < 1) {
        pj.stage = 1;
        EffectCtx ctx; ctx.eng = this; ctx.src_seat = pj.seat; ctx.target_seat = pj.seat;
        ctx.card = pj.final_card; ctx.timing = Timing::JudgeEnd;
        fire_timing(Timing::JudgeEnd, ctx);
        if (trigger_suspended_) return CardId{};
    }
    // ③ 判定结算结束：判定牌入弃牌堆。
    //   ★只有仍留在处理区才弃——【天妒】可能已把它收入手牌，
    //     此时再"弃置"会把牌从郭嘉手里抽走（与本次修复同源的错误）。
    if (processing_contains(pj.final_card))
        move_to_discard(pj.final_card, "judge_end", CardArea::PROCESSING, pj.seat);
    pj.stage = 2;
    return pj.final_card;
}

StepResult Engine::resume_skill_after_judge(const std::string& skill_id, EffectCtx ctx,
                                            CardId result) {
    const SkillDef* sd = skill_by_id(skill_id);
    if (sd == nullptr) return StepResult::CONTINUE;
    judge_result_override_ = result;
    judge_result_override_valid_ = true;
    // 预效果（【刚烈】判定即在此）→ 二次询问 → 效果。
    if (sd->pre_effect) {
        SkillStamp stamp(this, sd->id);
        EffectCtx* saved = cur_effect_ctx_;
        cur_effect_ctx_ = &ctx;
        const bool ok = sd->pre_effect(ctx);
        cur_effect_ctx_ = saved;
        if (!ok) {
            judge_result_override_valid_ = false;
            return StepResult::CONTINUE;
        }
    }
    if (sd->second_ask) {
        AskContext ac;
        ac.decider_seat = ctx.src_seat;
        ac.actor_seat   = ctx.src_seat;
        ac.prompt       = sd->id;
        ac.timeout_ms   = cfg_.ask_time_yes_no_ms;
        if (sd->second_ask(ctx, ac)) {
            pending_trigger_.active          = true;
            pending_trigger_.awaiting_second = true;
            pending_trigger_.second_stage    = 0;
            pending_trigger_.seat            = ctx.src_seat;
            pending_trigger_.skill_id        = sd->id;
            pending_trigger_.ctx             = ctx;
            push_ask(ac);
            trigger_suspended_ = true;
            judge_result_override_valid_ = false;
            return StepResult::NEED_ANSWER;
        }
    }
    const bool suspended = execute_skill_now(*sd, ctx, false);
    judge_result_override_valid_ = false;
    if (suspended || trigger_suspended_) return StepResult::NEED_ANSWER;
    return StepResult::CONTINUE;
}

StepResult Engine::resume_pending_judge() {
    auto& pj = pending_judge_;
    if (!pj.active) return StepResult::CONTINUE;
    if (pj.stage < 2) {
        finish_pending_judge();
        // JudgeEnd 再次挂起（【天妒】询问）→ 继续等应答。
        if (pj.active && pj.stage < 2) return StepResult::NEED_ANSWER;
    }
    const JudgeConsumer kind = pj.consumer;
    const CardId result = pj.final_card;
    if (kind == JudgeConsumer::SKILL) {
        const std::string sid = pj.skill_id;
        EffectCtx sctx = pj.skill_ctx;
        pending_judge_ = PendingJudge{};
        return resume_skill_after_judge(sid, sctx, result);
    }
    completed_judge_result_ = result;
    pending_judge_ = PendingJudge{};
    // DELAYED 由 run_phase_judge 读取 delayed_judge_pending_ 续跑；
    // BAGUA 由 continue_settlement 读取 settle_.equip_judge_pending 续跑。
    return StepResult::CONTINUE;
}

bool Engine::run_phase_judge() {
    // 延时锦囊判定（乐不思蜀 / 闪电）
    auto& d = state_.data_;
    const int seat = d.current_seat;
    PlayerState* p = state_.player(seat);
    if (p == nullptr) return false;
    // ★S9 验收：上一张延时锦囊的判定因【鬼才】改判挂起，现已由 step() 完成。
    //   先用已完成的结果补做"命中/流转/生效"，再继续判定区里的其余牌。
    // 无人可流转的延时牌会被放回判定区，本轮不得再判一次（否则原地死循环/反复询问）。
    CardId skip_card;
    if (delayed_judge_pending_) {
        delayed_judge_pending_ = false;
        const CardId c = delayed_pending_card_;
        delayed_pending_card_ = CardId{};
        settle_delayed_judge(seat, c, completed_judge_result_);
        completed_judge_result_ = CardId{};
        p = state_.player(seat);
        if (p == nullptr) return true;
        if (std::any_of(p->judge_area.begin(), p->judge_area.end(),
                        [&](const CardId& x) { return x.raw == c.raw; }))
            skip_card = c;
    }
    if (p->judge_area.empty()) return false;
    // ★8.5：判定区延时锦囊按"**最后置入者优先**"（栈式 LIFO）逐张结算。
    //   修复前按 judge_area 的正序遍历（FIFO），与方案书相反。
    std::vector<CardId> area = p->judge_area;
    for (auto rit = area.rbegin(); rit != area.rend(); ++rit) {
        const CardId c = *rit;
        if (skip_card.raw != 0 && c.raw == skip_card.raw) continue;
        auto it = std::find_if(p->judge_area.begin(), p->judge_area.end(),
                               [&](const CardId& x) { return x.raw == c.raw; });
        if (it == p->judge_area.end()) continue;      // 已被移除
        // ★S9 验收：判定期间延时牌**留在判定区**，由 settle_delayed_judge 统一
        //   带事件移出（弃置/流转下家）。修复前在这里静默 erase：
        //   改判挂起的 Ask 边界上，引擎判定区已无此牌、客户端镜像仍有
        //   （1000 局对拍 seed=13604 step=90 的判定区分歧）。
        const CardSpec* sp = card_spec(c);
        if (sp == nullptr) { move_to_discard(c, "judge_invalid", CardArea::PROCESSING, seat); continue; }
        judge_consumer_ = JudgeConsumer::DELAYED;
        const CardId jc = run_judge(seat, sp->code.c_str());
        judge_consumer_ = JudgeConsumer::NONE;
        if (jc.raw == 0 && pending_judge_.active) {
            // 改判窗口挂起：延时牌已离开判定区，记录续跑点。
            delayed_judge_pending_   = true;
            delayed_pending_card_    = c;
            pending_judge_.delayed_card = c;
            return false;
        }
        settle_delayed_judge(seat, c, jc);
        p = state_.player(seat);
        if (p == nullptr) return true;
    }
    return true;
}

void Engine::settle_delayed_judge(int seat, CardId c, CardId jc) {
    const CardSpec* sp = card_spec(c);
    PlayerState* p = state_.player(seat);
    if (p == nullptr) {
        move_to_discard(c, sp != nullptr ? "delayed_resolved" : "judge_invalid",
                        CardArea::JUDGE, seat);
        return;
    }
    // ★S9 验收：判定期间延时牌留在判定区（见 run_phase_judge 注释）。若它已不在
    //   原判定区，说明判定过程中被其它结算移走（典型：判定中角色死亡，死亡清理
    //   已把判定区全部牌置入弃牌堆）——此时不得再"命中/流转"，否则会把已进
    //   弃牌堆的牌重新放回判定区，造成同一张牌同时存在于两个区域
    //   （1000 局对拍 seed=14435 的 s6 判定区残留即由此而来）。
    const bool in_area = std::any_of(p->judge_area.begin(), p->judge_area.end(),
                                     [&](const CardId& x) { return x.raw == c.raw; });
    if (!in_area) return;
    if (sp == nullptr) {
        move_to_discard(c, "judge_invalid", CardArea::JUDGE, seat);
        return;
    }
    const CardEffect* eff = card_effect(sp->type, sp->name);
    const CardSpec* jsp = card_spec(jc);
    // ★先算命中再决定去向——修复前无条件 move_to_discard 在先，
    //   导致【闪电】未命中也进弃牌堆，官方要求的"流转下家判定区"无法表达。
    const bool hit = (eff != nullptr && jsp != nullptr && eff->hit_test != nullptr
                      && eff->hit_test(*jsp));
    if (!hit && eff != nullptr && eff->delayed_flow) {
        const int n = static_cast<int>(state_.data_.players.size());
        int dst = -1;
        for (int k = 1; k <= n; ++k) {
            const int cand = (seat + k) % n;
            const PlayerState& cp = state_.data_.players[static_cast<std::size_t>(cand)];
            if (!cp.alive) continue;
            if (std::find(cp.judge_area.begin(), cp.judge_area.end(), c)
                != cp.judge_area.end()) continue;
            dst = cand;
            break;
        }
        if (dst >= 0) {
            // 从原主人判定区移出（判定期间一直留在原处，见 run_phase_judge 注释）
            auto& src_area = p->judge_area;
            src_area.erase(std::remove_if(src_area.begin(), src_area.end(),
                                          [&](const CardId& x) { return x.raw == c.raw; }),
                           src_area.end());
            state_.data_.players[static_cast<std::size_t>(dst)].judge_area.push_back(c);
            // CardsJudging 是 Timing 而非 EventType；牌进入判定区属牌移动，
            // 故用 MoveCards + from/to_area=JUDGE 表达（与 CardsJudging 时机配套）。
            // ★S9：seat 必须是**原判定区主人**（协议 from_seat=2），target_seat
            //   是流转目的地（to_seat=4）。修复前两者都写 dst：客户端只会把牌
            //   加进 dst 的判定区、**永远不会从原主人判定区移除** → 同一张
            //   闪电在客户端同时挂在两个人身上（实测 s4 残留、服务端已流转），
            //   本地 Query 的【闪电】/【过河拆桥】目标判定随之假警。
            GameEvent ev; ev.type = EventType::MoveCards; ev.seat = seat;
            ev.target_seat = dst; ev.card = c; ev.from_area = CardArea::JUDGE;
            ev.to_area = CardArea::JUDGE; ev.count = 1; ev.reason = "delayed_flow";
            push_event_mirror(ev);
            return;
        }
        p->judge_area.push_back(c);   // 无人可流转 → 留在原判定区（官方口径）
        return;
    }
    // ★from_area 必须是 JUDGE（延时锦囊此刻在判定区，不在处理区）；
    //   标错会让"失去手牌"类技能被误触发。
    move_to_discard(c, "delayed_resolved", CardArea::JUDGE, seat);
    if (!hit) return;                                 // 未命中 → 无效果
    EffectCtx ctx;
    ctx.eng = this; ctx.src_seat = seat; ctx.target_seat = seat;
    ctx.card = c; ctx.timing = Timing::JudgeEnd;
    for (std::size_t i = 0; i < eff->effects.size(); ++i) {
        if (i < eff->effect_exec_checks.size() && !eff->effect_exec_checks[i](ctx)) continue;
        eff->effects[i](ctx);
    }
}

// ============================================================
//  S5.3：牌使用结算（逐时机 + 响应窗口）
// ============================================================

bool Engine::card_invalid_for(const EffectCtx& ctx) const {
    for (const auto& ih : invalidity_hooks()) {
        // ★S5.6【青釭剑】："使用【杀】时无视目标角色的防具"——
        //   跳过所有**由防具产生**的无效性钩子（仁王盾/八卦阵/藤甲…），
        //   武将技类钩子（如【空城】）不受影响。
        if (ih.from_armor && settle_.ignore_armor_target == ctx.target_seat) continue;
        if (ih.from_equip && !has_equip_code(state_.data_, ctx.target_seat, ih.owner_hero))
            continue;
        if (!ih.from_equip) {
            const PlayerState* p = state_.player(ctx.target_seat);
            if (p == nullptr || (p->hero_id() != ih.owner_hero && ih.owner_hero != "*")) continue;
        }
        if (ih.invalid(ctx)) return true;
    }
    return false;
}

bool Engine::target_legal(int src, int tgt, CardType type, uint8_t name) const {
    // ★8.7「Query 与 Engine 共用同一实现」：合法性判定只在 Query 内写一份，
    //   本函数只是转发（S5.3 审查 A1：两处各写一份 → 引擎走的那份没有钩子）。
    UseSpec u; u.type = type; u.name = name;
    Query q(state_, this);
    return q.is_legal_target(src, u, tgt);
}

bool Engine::run_card_settlement(int src, const CardId& c, const std::vector<int>& targets,
                                 const std::string& view_as, int as_type, int as_name) {
    const CardSpec* sp = card_spec(c);
    if (sp == nullptr) return false;
    // ★S5.4：ViewAs——实体牌 sp 被转化为 (vt, vn) 的"虚拟牌"。
    //   后续所有"这张牌是什么"的判定（取 CardEffect / 目标合法性 / 无双响应张数 /
    //   能否被无懈）一律用**转化后**的 (vt, vn)，实体牌只用于"打出哪张牌"。
    //   若继续用 sp->type/sp->name，转化技会退化成"打出原牌"（武圣永远打不出杀）。
    const CardType vt = (as_type >= 0) ? static_cast<CardType>(as_type) : sp->type;
    const uint8_t  vn = (as_name >= 0) ? static_cast<uint8_t>(as_name)  : sp->name;
    const CardEffect* eff = card_effect(vt, vn);
    if (eff == nullptr) return false;

    auto& d = state_.data_;
    resolved_triggers_.clear();     // ★S5.4：每次使用牌结算 = 新的询问窗口
    settle_ = Settlement{};
    settle_.active = true;
    settle_.src = src;
    settle_.card = c;
    settle_.card_type = vt;
    settle_.card_name = vn;
    settle_.view_as = view_as;
    settle_.eff = eff;
    // 指定目标时（8.6 使用结算前 6 时机之三）
    {
        EffectCtx ctx;
        ctx.eng = this; ctx.src_seat = src; ctx.target_seat = -1;
        ctx.card = c; ctx.timing = Timing::CardChoosingTargets;
        fire_timing(Timing::CardChoosingTargets, ctx);
        if (trigger_suspended_) { settle_.targets = {}; return false; }   // ★B3
        ctx.timing = Timing::CardTargeting;
        fire_timing(Timing::CardTargeting, ctx);
        // ★B3（S5.4a 审查）：显式检查挂起。此前依赖 continue_settlement 的
        //   pending_stack_ 兜底（隐式安全），一旦有人在 fire 后插入逻辑就会出错。
        if (trigger_suspended_) { settle_.targets = {}; return false; }
    }

    // 目标序列：全体类按 8.6「群体锦囊结算规则」——使用者是目标之一时
    // **从使用者开始逆时针**；否则按选定目标逆时针。
    std::vector<int> tg = targets;
    if (eff->target.must_include_self) {
        tg.assign(1, src);          // 【桃】/【无中生有】等"目标=自己"
    } else if (eff->target_all_incl_self) {
        tg = ccw_order(d, src);
    } else if (eff->target_all_others) {
        tg.clear();
        for (int s : ccw_order(d, src)) if (s != src) tg.push_back(s);
    }
    std::vector<int> valid;
    for (int s : tg) {
        const PlayerState* p = state_.player(s);
        if (p == nullptr || !p->alive) continue;
        // ★多目标合法性（8.7）：逐个校验；结算过程中状态可能已变化
        //   （如前面目标死亡/获得+1马），此处用 target_legal 复核。
        if (s != src && !api_is_legal_target(src, s, vt, vn)) continue;
        valid.push_back(s);
    }
    {
        EffectCtx ctx;
        ctx.eng = this; ctx.src_seat = src; ctx.target_seat = -1;
        // ★A4：按**逐个目标**触发（指定一名角色为目标后）。
        //   修复前 target_seat=-1，【铁骑】拿不到目标座位，只能置全局布尔。
        ctx.card = c; ctx.timing = Timing::CardAfterTargeting;
        for (int s : valid) {
            ctx.target_seat = s;
            fire_timing(Timing::CardAfterTargeting, ctx);
            if (trigger_suspended_) { settle_.targets = {}; return false; }   // ★B3
        }
    }
    settle_.targets = valid;
    settle_.idx = 0;
    settle_.stage = 0;
    // ★使用牌时（Timing::CardUsing）：【集智】等"当你使用锦囊牌时"技能挂此时机。
    //   漏掉这一步会让整批 CardUsing 订阅者永不触发（S5.3 审查发现）。
    {
        EffectCtx uc;
        uc.eng = this; uc.src_seat = src;
        uc.target_seat = valid.empty() ? src : valid.front();
        uc.card = c; uc.timing = Timing::CardUsing;
        fire_timing(Timing::CardUsing, uc);
    }
    // 需打出的响应张数：【无双】①（使用的【杀】需 2 张【闪】）/ ②（决斗需 2 张【杀】）
    //   ★修复前只处理了②，①（NEED_DOUBLE_SHAN）注册了却**零读取点**。
    settle_.need = 1;
    if (vt == CardType::BASIC && vn == static_cast<uint8_t>(BasicName::SHA) &&
        rule_mod_flag(d, src, RuleModKind::NEED_DOUBLE_SHAN))
        settle_.need = 2;
    else if (vt == CardType::TRICK_INSTANT &&
             vn == static_cast<uint8_t>(TrickName::JUEDOU) &&
             rule_mod_flag(d, src, RuleModKind::NEED_DOUBLE_SHA_DUEL))
        settle_.need = 2;
    settle_.played = 0;
    return continue_settlement() == StepResult::NEED_ANSWER;
}

StepResult Engine::continue_settlement() {
    if (!settle_.active) return StepResult::CONTINUE;
    // ★S9 验收修复：结算会因**二次询问**（过河拆桥选牌等）或响应窗口挂起，
    //   跨多次 step() 才继续。`run_card_settlement_as` 入口的 SkillStamp 在
    //   挂起返回时已析构，恢复后的事件（弃牌/移动/伤害）会**丢失转化技归属**——
    //   实测【奇袭】被 AI 选中并成功结算，但事件无 skill_id → L3 触达统计为 0。
    //   `settle_.view_as` 已随结算持久化，故每次恢复执行时重新置位。
    SkillStamp stamp(this, settle_.view_as);
    if (!pending_stack_.empty()) return StepResult::NEED_ANSWER;
    auto& d = state_.data_;
    const CardEffect* eff = settle_.eff;
    if (eff == nullptr) { settle_.active = false; return StepResult::CONTINUE; }

    while (settle_.idx < settle_.targets.size()) {
        const int tgt = settle_.targets[settle_.idx];
        PlayerState* tp = state_.player(tgt);
        if (tp == nullptr || !tp->alive) { ++settle_.idx; settle_.stage = 0; settle_.played = 0; continue; }

        EffectCtx ctx;
        ctx.eng = this; ctx.src_seat = settle_.src; ctx.target_seat = tgt;
        ctx.card = settle_.card;
        ctx.second_cards   = settle_.second_cards;
        ctx.second_targets = settle_.second_targets;
        ctx.second_option  = settle_.second_option;

        // —— 阶段 0：无懈可击窗口（其他角色可抵消） ——
        if (settle_.stage == 0 && eff->wuxie_able && !settle_.no_wuxie) {
            bool asked = false;
            while (settle_.wuxie_idx < ccw_order(d, settle_.src).size()) {
                const int ws = ccw_order(d, settle_.src)[settle_.wuxie_idx];
                ++settle_.wuxie_idx;
                // ★P1-8：第一层（有人在抵消这张锦囊）排除使用者与目标本人；
                //   更深层（有人在抵消上一张**无懈**）只排除上一张无懈的打出者
                //   —— 官方允许锦囊使用者对自己的锦囊被无懈时再出无懈反击。
                if (settle_.wuxie_depth == 0) {
                    if (ws == settle_.src || ws == tgt) continue;
                } else {
                    if (ws == settle_.wuxie_last_seat) continue;
                }
                const PlayerState* wp = state_.player(ws);
                if (wp == nullptr || !wp->alive) continue;
                const CardId wuxie = find_in_hand(*wp, CardType::TRICK_INSTANT,
                                                  static_cast<uint8_t>(TrickName::WUXIE));
                if (wuxie.raw == 0) continue;
                AskContext ac;
                ac.ask_type = AskType::RESPOND_WUXIE;
                ac.decider_seat = ws;
                ac.actor_seat = settle_.src;
                ac.prompt = "wuxie";
                ac.option_cards.push_back(wuxie);
                ac.min_choose = 0; ac.max_choose = 1;
                ac.timeout_ms = cfg_.ask_time_respond_ms;
                push_ask(ac);
                asked = true;
                break;
            }
            if (asked) return StepResult::NEED_ANSWER;
            // ★P1-8：链条结束（无人再出无懈）→ 按无懈张数奇偶裁决。
            if (settle_.wuxie_net > 0) {
                if (settle_.wuxie_net % 2 == 1) {
                    // 奇数：锦囊被抵消 → 本目标跳过生效前/时/后（8.6）
                    ++settle_.idx; settle_.stage = 0; settle_.played = 0;
                    settle_.wuxie_idx = 0; settle_.wuxie_net = 0; settle_.wuxie_depth = 0;
                    settle_.wuxie_last_seat = -1; settle_.lord_call_done = false;
                    settle_.equip_respond_done = false;
                    continue;
                }
                // 偶数：无懈被无懈抵消 → 锦囊照常生效
                settle_.wuxie_net = 0; settle_.wuxie_depth = 0; settle_.wuxie_last_seat = -1;
            }
            settle_.stage = 1;
        } else if (settle_.stage == 0) {
            settle_.stage = 1;
        }

        // —— 阶段 1：无效性判定 → 响应窗口 ——
        if (settle_.stage == 1) {
            ctx.timing = Timing::CardBecomingTarget;
            fire_timing(Timing::CardBecomingTarget, ctx);
            if (trigger_suspended_) return StepResult::NEED_ANSWER;
            // ★S5.4b【流离】：技能可在 CardBecomingTarget 内把目标改指他人。
            //   实现为"把新目标插到当前目标之后、跳过当前目标继续结算"，
            //   这样原目标不再生效、新目标完整走一遍结算（含无懈/响应/生效）。
            if (settle_.redirect_target >= 0 && settle_.redirect_target != tgt) {
                const int nt = settle_.redirect_target;
                settle_.redirect_target = -1;
                const PlayerState* np = state_.player(nt);
                if (np != nullptr && np->alive) {
                    settle_.targets.insert(
                        settle_.targets.begin() + static_cast<long>(settle_.idx) + 1, nt);
                    GameEvent ge; ge.type = EventType::UseCard; ge.seat = settle_.src;
                    ge.target_seat = nt; ge.card = settle_.card; ge.reason = "liuli";
                    push_event(ge);
                    ++settle_.idx; settle_.stage = 0; settle_.played = 0; settle_.lord_call_done = false; settle_.equip_respond_done = false;
                    settle_.wuxie_idx = 0; settle_.wuxie_net = 0; settle_.wuxie_depth = 0; settle_.wuxie_last_seat = -1;
                    continue;
                }
            }
            // 令牌对该目标无效（InvalidityHook）→ 跳过生效前/时/后
            if (card_invalid_for(ctx)) {
                ++settle_.idx; settle_.stage = 0; settle_.played = 0; settle_.wuxie_idx = 0; settle_.wuxie_net = 0; settle_.wuxie_depth = 0; settle_.wuxie_last_seat = -1; settle_.lord_call_done = false; settle_.equip_respond_done = false;
                continue;
            }
            ctx.timing = Timing::CardEffectBefore;
            fire_timing(Timing::CardEffectBefore, ctx);
            if (trigger_suspended_) return StepResult::NEED_ANSWER;

            // ★S5.4：【铁骑】判定红色 → 该目标不能使用【闪】响应此【杀】
            if (settle_.no_respond_target == tgt &&
                eff->response_basic == static_cast<int>(BasicName::SHAN)) {
                settle_.stage = 2;
                continue;
            }
            if (eff->response_basic >= 0 && settle_.played < settle_.need) {
                // ★S5.4：【决斗】走交替管线（push_duel_ask 负责换手询问）
                const bool is_duel =
                    (settle_.card_type == CardType::TRICK_INSTANT &&
                     settle_.card_name == static_cast<uint8_t>(TrickName::JUEDOU));
                if (is_duel) {
                    if (settle_.duel_responder < 0) {
                        settle_.duel_responder = tgt;
                        settle_.duel_other     = settle_.src;
                    }
                    // ★P1-5（S5.4 审查）：【激将】官方是"使用**或打出**【杀】"。
                    //   决斗属于"打出"场景，此前直接进 push_duel_ask、从不调用
                    //   try_lord_call → 激将在决斗中完全不可用（只覆盖了响应窗口）。
                    if (!settle_.lord_call_done &&
                        try_lord_call(settle_.duel_responder, static_cast<uint8_t>(BasicName::SHA)))
                        return StepResult::NEED_ANSWER;
                    if (push_duel_ask(settle_.duel_responder)) return StepResult::NEED_ANSWER;
                    ++settle_.idx; settle_.stage = 0; settle_.played = 0; settle_.wuxie_idx = 0; settle_.wuxie_net = 0; settle_.wuxie_depth = 0; settle_.wuxie_last_seat = -1; settle_.lord_call_done = false; settle_.equip_respond_done = false;
                    continue;
                }
                const uint8_t want = static_cast<uint8_t>(eff->response_basic);
                // ★S5.4（补齐）：主公技代打（护驾：魏势力角色可代为出【闪】）。
                //   必须在向本人询问**之前**询问同势力角色，否则代打者没有出场机会。
                if (!settle_.lord_call_done && try_lord_call(tgt, want))
                    return StepResult::NEED_ANSWER;
                // ★H-01（S5 精审）：【八卦阵】接线——必须在向本人询问**之前**让
                //   装备代答（官方顺序是"需要使用/打出闪时"先判装备再问本人）。
                //   判定红色 → 视为已打出【闪】（走与本人打出完全相同的后续：
                //   CardResponded 时机 + 【贯石斧】可强制生效 + 无双需两张则继续）。
                //   判定非红 → 置 equip_respond_done 后正常询问本人出【闪】。
                bool equip_respond_ok = false;
                if (settle_.equip_judge_pending) {
                    // ★S9 验收：八卦阵判定因【鬼才】改判挂起，现已由 step() 解算。
                    //   直接采用结果，**绝不重新翻牌**（否则多翻一张且改判无效）。
                    settle_.equip_judge_pending = false;
                    const CardSpec* jsp = card_spec(completed_judge_result_);
                    equip_respond_ok = (jsp != nullptr &&
                                        (jsp->suit == Suit::HEART || jsp->suit == Suit::DIAMOND));
                    completed_judge_result_ = CardId{};
                } else if (!settle_.equip_respond_done) {
                    settle_.equip_respond_done = true;
                    equip_respond_ok = try_equip_respond(tgt, want);
                    if (!equip_respond_ok && pending_judge_.active) {
                        // 判定挂起：记录续跑点，step() 完成判定后从本目标重入。
                        settle_.equip_judge_pending = true;
                        return StepResult::NEED_ANSWER;
                    }
                }
                if (equip_respond_ok) {
                    ++settle_.played;
                    if (settle_.played >= settle_.need) {
                        settle_.played = 0;
                        {
                            EffectCtx rctx;
                            rctx.eng = this; rctx.src_seat = settle_.src;
                            rctx.target_seat = tgt;
                            rctx.card = settle_.card; rctx.timing = Timing::CardResponded;
                            rctx.event_src_seat = settle_.src;
                            fire_timing(Timing::CardResponded, rctx);
                            if (trigger_suspended_) return StepResult::NEED_ANSWER;
                        }
                        // ★【贯石斧】：强制进入生效阶段（跳过"已抵消"的推进）
                        if (settle_.force_effect) {
                            settle_.force_effect = false;
                            settle_.stage = 2;
                            continue;
                        }
                        // 抵消成功 → 本目标跳过生效前/时/后（8.6）
                        ++settle_.idx; settle_.stage = 0; settle_.played = 0;
                        settle_.wuxie_idx = 0; settle_.wuxie_net = 0; settle_.wuxie_depth = 0; settle_.wuxie_last_seat = -1; settle_.lord_call_done = false;
                        settle_.equip_respond_done = false;
                        continue;
                    }
                    continue;   // 还需再打出一张（【无双】①需两张【闪】）
                }
                // ★S6 四轮精审修复（A-2）：改为收集"实体牌 + 单牌转化技"全部选项。
                //   修复前 `find_in_hand()` 只找**实体**【闪】/【杀】，找不到就直接
                //   判未响应、**连 Ask 都不发起** → 【倾国】【龙胆】等"转化响应"
                //   技能永久失效（且无任何日志，黑盒只表现为"甄姬 AI 特别脆"）。
                std::vector<CardId> resp_cards;
                std::vector<std::string> resp_skills;
                collect_respond_basic_options(state_.data_, tgt, CardType::BASIC, want,
                                              this, resp_cards, resp_skills);
                if (resp_cards.empty()) {
                    // 无牌可响应（含转化）→ 直接判未响应（不询问，避免空转）
                    apply_miss_impl(eff, ctx);
                    ++settle_.idx; settle_.stage = 0; settle_.played = 0; settle_.wuxie_idx = 0; settle_.wuxie_net = 0; settle_.wuxie_depth = 0; settle_.wuxie_last_seat = -1; settle_.lord_call_done = false; settle_.equip_respond_done = false;
                    continue;
                }
                AskContext ac;
                ac.ask_type = (eff->response_basic == static_cast<int>(BasicName::SHAN))
                                  ? AskType::RESPOND_SHAN
                                  : AskType::RESPOND_SHA_FOR_DUEL;
                ac.decider_seat = tgt;
                ac.actor_seat = settle_.src;
                ac.prompt = "respond";
                // ★A-2：选项含转化牌时一并把 skill_id 下发（空串 = 实体牌）。
                //   push_ask 会补齐四个并行数组的长度，此处只填 cards 与 skill。
                ac.option_cards = std::move(resp_cards);
                ac.option_viewas_skill = std::move(resp_skills);
                ac.min_choose = 0; ac.max_choose = 1;
                ac.timeout_ms = cfg_.ask_time_respond_ms;
                push_ask(ac);
                return StepResult::NEED_ANSWER;
            }
            settle_.stage = 2;
        }

        // —— 阶段 2：生效 ——
        if (settle_.stage == 2) {
            ctx.timing = Timing::CardAfterBecomingTarget;
            fire_timing(Timing::CardAfterBecomingTarget, ctx);
            if (trigger_suspended_) return StepResult::NEED_ANSWER;
            ctx.timing = Timing::CardEffecting;
            fire_timing(Timing::CardEffecting, ctx);
            if (trigger_suspended_) return StepResult::NEED_ANSWER;
            // ★P0-1（S5.4 审查）：延时锦囊**不在此时生效**——置入目标判定区，
            //   留待该角色**判定阶段**按 8.5 流程判定（翻判定牌→可改判→生效→入弃牌堆）。
            //   修复前 eff->delayed 零读取、judge_area 零写入，导致：
            //     ·【乐不思蜀】立即跳过出牌阶段（官方为非红桃才生效）；
            //     ·【闪电】100% 命中 3 点雷伤（官方为黑桃 2~9，约 8%）——平衡崩溃；
            //     ·【国色】转化的乐不思蜀同样无判定，强度远超官方；
            //     · 8.6「判定区已有同名延时锦囊则不是合法目标」的判据恒空 → 可无限叠加。
            // ★S5.6（补齐）：卡牌**二次询问**——生效前由指定决策者再选一次。
            //   用"座位"判据而非布尔：前进到下一目标时天然失效，无需手工重置
            //   （少一处漏重置就会静默跳过后续目标的询问）。
            if (eff->second_ask && settle_.second_asked_tgt != tgt) {
                settle_.second_asked_tgt = tgt;
                AskContext ac;
                ac.decider_seat = tgt;                 // 默认=目标；build 可改写
                ac.actor_seat   = settle_.src;
                ac.prompt       = "card_second";
                ac.timeout_ms   = cfg_.ask_time_respond_ms;
                if (eff->second_ask(ctx, ac)) {
                    push_ask(ac);
                    pending_stack_.back().card_second_ask = true;
                    return StepResult::NEED_ANSWER;
                }
                // 无可选项 → 跳过询问，直接执行 effect（绝不留下死 Ask）
            }
            if (eff->delayed) {
                enter_judge_area(tgt, settle_.card);
                ctx.timing = Timing::CardEffected;
                fire_timing(Timing::CardEffected, ctx);
                ++settle_.idx; settle_.stage = 0; settle_.played = 0; settle_.wuxie_idx = 0; settle_.wuxie_net = 0; settle_.wuxie_depth = 0; settle_.wuxie_last_seat = -1; settle_.lord_call_done = false; settle_.equip_respond_done = false;
                continue;
            }
            bool any = false;
            for (std::size_t i = 0; i < eff->effects.size(); ++i) {
                if (i < eff->effect_exec_checks.size() && !eff->effect_exec_checks[i](ctx))
                    continue;
                if (eff->effects[i](ctx)) any = true;
            }
            (void)any;
            ctx.timing = Timing::CardEffected;
            fire_timing(Timing::CardEffected, ctx);
            ++settle_.idx; settle_.stage = 0; settle_.played = 0; settle_.wuxie_idx = 0; settle_.wuxie_net = 0; settle_.wuxie_depth = 0; settle_.wuxie_last_seat = -1; settle_.lord_call_done = false; settle_.equip_respond_done = false;
            if (over_) break;
        }
    }

    // 使用结算结束时 → 使用结算结束后（8.6）
    {
        EffectCtx ctx;
        ctx.eng = this; ctx.src_seat = settle_.src; ctx.target_seat = -1;
        ctx.card = settle_.card; ctx.timing = Timing::CardUseEnd;
        fire_timing(Timing::CardUseEnd, ctx);
    }
    // 结算结束：处理区 → 弃牌堆
    drain_derived();                 // 伤害/濒死/死亡的插入结算先排空
    flush_processing("use_end");
    settle_.active = false;
    {
        EffectCtx ctx;
        ctx.eng = this; ctx.src_seat = settle_.src; ctx.target_seat = -1;
        ctx.card = settle_.card; ctx.timing = Timing::CardUseAfter;
        fire_timing(Timing::CardUseAfter, ctx);
    }
    // ★S5.6【青龙偃月刀】：本次结算已完全结束后，追加对同一目标再使用一张【杀】。
    //   放在此处（settle_ 已失效、栈已排空）而非 effect 内递归调用，是为了
    //   不重入覆盖 settle_ 状态机；递归深度受手牌【杀】数量限制，不会失控。
    if (extra_sha_.card.raw != 0) {
        const ExtraSha es = extra_sha_;
        extra_sha_ = ExtraSha{};
        const PlayerState* sp = state_.player(es.src);
        if (sp != nullptr && sp->alive) {
            // ★必须先把这张【杀】从手牌移入处理区：run_card_settlement 不负责移牌
            //   （正常出牌路径由 USE_CARD 应答处 move_hand_to_processing 完成）。
            //   漏掉则【杀】既打出又留在手里——不消耗手牌（青龙偃月刀/借刀杀人共用此通道）。
            move_hand_to_processing(es.src, es.card, "extra_sha");
            run_card_settlement(es.src, es.card, std::vector<int>{es.target});
            if (!pending_stack_.empty()) return StepResult::NEED_ANSWER;
        }
    }
    check_game_over();
    return over_ ? StepResult::GAME_OVER : StepResult::CONTINUE;
}

}  // namespace sgs
