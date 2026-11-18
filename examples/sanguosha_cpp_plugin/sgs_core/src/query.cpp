// sgs_core/src/query.cpp —— 合法性查询（方案书 8.7；Query 与 Engine 共用同一实现）
//
// ★距离是**有向**的：−1 马 = 你算与其他角色的距离 −1；+1 马 = 其他角色
//   计算与你的距离 +1。禁止用一个无向值表达（8.7 明确要求两个修改器）。
#include "sgs/query.h"

#include "sgs/card_db.h"
#include "sgs/engine.h"      // ★S5.6 P1-1：经 Engine::rules() 调用 IModeRules
#include "sgs/skill_db.h"

namespace sgs {
namespace {

int ring_steps(int seat_count, int from, int to) {
    if (seat_count <= 0) return 0;
    const int d = ((to - from) % seat_count + seat_count) % seat_count;
    const int back = seat_count - d;
    return d < back ? d : back;
}
// ★LegalityHook 归属判定（8.6 C）：钩子只对"拥有该技能的角色"生效。
//   漏掉这步会让【空城】对**所有**空手角色生效（S5.3 审查 A1 的连带缺陷）。
bool legality_applies(const LegalityHook& lh, const GameStateData& d, int tgt) {
    if (lh.owner_hero == "*") return true;
    if (tgt < 0 || tgt >= static_cast<int>(d.players.size())) return false;
    return d.players[static_cast<std::size_t>(tgt)].hero_id() == lh.owner_hero;
}

}  // namespace

int Query::distance(int from, int to) const {
    const int n = st_.data_.seat_count;
    if (from == to) return 0;
    const PlayerState* a = st_.player(from);
    const PlayerState* b = st_.player(to);
    if (a == nullptr || b == nullptr) return 0;
    if (!a->alive || !b->alive) return 0;
    int d = ring_steps(n, from, to);
    // 有向修正：a 有 −1 马 → a 算别人 −1；b 有 +1 马 → 别人算 b +1
    // ★按**张数**累加（可叠加多匹马），与 RuleMod 的 hero 技能修正同向相加
    for (const CardId& c : a->equip_slots[static_cast<int>(EquipSlot::HORSE_MINUS)]) {
        const CardSpec* sp = card_spec(c);
        if (sp != nullptr && sp->type == CardType::EQUIP_HORSE_MINUS) --d;
    }
    for (const CardId& c : b->equip_slots[static_cast<int>(EquipSlot::HORSE_PLUS)]) {
        const CardSpec* sp = card_spec(c);
        if (sp != nullptr && sp->type == CardType::EQUIP_HORSE_PLUS) ++d;
    }
    // ★英雄技能修正（【马术】−1 / 【飞影】+1）：走统一 RuleMod 口径，
    //   禁止此处另写一份判定（避免双源真相）
    d += rule_mod_sum(st_.data_, from, RuleModKind::MY_DISTANCE_TO_OTHERS);
    d += rule_mod_sum(st_.data_, to,   RuleModKind::DISTANCE_TO_ME);
    return d < 0 ? 0 : d;
}

int Query::attack_range(int seat) const {
    const PlayerState* p = st_.player(seat);
    if (p == nullptr) return 1;
    const auto& w = p->equip_slots[static_cast<int>(EquipSlot::WEAPON)];
    if (w.empty()) return 1;                      // 空手基础攻击范围 = 1
    const CardSpec* sp = card_spec(w.front());
    int base = (sp != nullptr && sp->range > 0) ? sp->range : 1;
    // ★技能修正以**加减**叠加（不是取 max，8.7 明确要求）
    base += rule_mod_sum(st_.data_, seat, RuleModKind::ATTACK_RANGE);
    return base < 0 ? 0 : base;
}

bool Query::is_legal_target(int src, const UseSpec& use, int tgt) const {
    const PlayerState* s = st_.player(src);
    const PlayerState* t = st_.player(tgt);
    if (s == nullptr || t == nullptr) return false;
    if (!t->alive) return false;

    const bool is_basic = (use.type == CardType::BASIC);
    // —— 基础目标规则（牌面）——
    // ★【闪】无主动合法目标：它只在响应窗口打出，不能主动使用（8.6 响应需求）。
    //   原实现把它当成"除自己外皆可"，导致出牌阶段能主动打出【闪】。
    if (is_basic && use.name == static_cast<uint8_t>(BasicName::SHAN)) return false;
    // ★【桃】权威（身份局）：出牌阶段"**包括你在内**的一名已受伤的角色"。
    //   ★S5.6 复查新发现：S5.6 已把 effect 改为 api_recover(ctx.target_seat)，
    //     但合法性仍限制"目标只能是使用者自己" —— 效果侧与合法性侧不一致，
    //     导致"对他人使用桃"永远不可能（effect 改了却选不到目标，等于没改）。
    //     按权威文档修正：只要是已受伤的角色即可（含自己）。
    if (is_basic && use.name == static_cast<uint8_t>(BasicName::TAO)) {
        return t->hp < t->max_hp;
    }

    bool base_ok;
    if (is_basic && use.name == static_cast<uint8_t>(BasicName::SHA)) {
        base_ok = (tgt != src) && distance(src, tgt) <= attack_range(src);
    } else {
        // ★锦囊距离限制（【奇才】= 使用锦囊无距离限制）。
        //   ★S5.6 逐卡核对修正：官方权威文档（身份局）
        //     -【顺手牵羊】"使用目标：距离为 1 的一名区域里有牌的其他角色" → **有**距离限制
        //     -【过河拆桥】"使用目标：一名区域里有牌的其他角色"             → **无**距离限制
        //     修复前对【过河拆桥】也施加了 distance<=1，与权威文档相悖：
        //     官方正是用"无距离要求"来区分【过河拆桥】与【顺手牵羊】的强度。
        const bool trick = (use.type == CardType::TRICK_INSTANT ||
                            use.type == CardType::TRICK_DELAYED);
        if (trick && rule_mod_sum(st_.data_, src, RuleModKind::TRICK_DISTANCE_FREE) > 0) {
            base_ok = (tgt != src);
        } else if (use.type == CardType::TRICK_INSTANT &&
                   use.name == static_cast<uint8_t>(TrickName::SHUNSHOU)) {
            base_ok = (tgt != src) && distance(src, tgt) <= 1;
        } else {
            base_ok = (tgt != src);
        }
    }
    if (!base_ok) return false;

    // ★延时锦囊同名限制（8.6 合法性检测）：判定区已有同名延时锦囊的角色
    //   不是同名延时锦囊的合法目标（否则可叠加两个乐不思蜀/闪电）。
    if (use.type == CardType::TRICK_DELAYED) {
        for (const CardId& c : t->judge_area) {
            const CardSpec* sp = card_spec(c);
            if (sp != nullptr && sp->type == CardType::TRICK_DELAYED &&
                sp->name == use.name) return false;
        }
    }

    // ★P1-3（S5.6 审查）：【借刀杀人】目标必须**装备区里有武器牌**。
    //   权威："目标=一名装备区里有武器牌、且攻击范围内有其使用【杀】的合法目标的其他角色"。
    //   修复前 query/engine 对 jiedao 零引用、无任何武器校验 → 可对空手角色使用，
    //   效果分支走到"否则将其武器交给你"时 weapon 槽为空直接 return false，
    //   **牌白打出、无任何效果**（静默，无报错）。
    if (use.type == CardType::TRICK_INSTANT &&
        use.name == static_cast<uint8_t>(TrickName::JIEDAO)) {
        if (t->equip_slots[static_cast<std::size_t>(EquipSlot::WEAPON)].empty()) return false;
    }

    // ★S5.6 逐卡核对：【顺手牵羊】/【过河拆桥】目标必须是"**区域里有牌**"的角色。
    //   权威（身份局）：
    //     -【过河拆桥】"使用目标：一名区域里有牌的其他角色"
    //     -【顺手牵羊】"使用目标：距离为 1 的一名区域里有牌的其他角色"
    //   "区域"= 手牌 / 装备区 / 判定区。缺此判定时可对空手且无装备无判定的角色使用，
    //   牌打出后效果侧 return false → **牌白打出、无任何效果**（静默、无报错）。
    if (use.type == CardType::TRICK_INSTANT &&
        (use.name == static_cast<uint8_t>(TrickName::SHUNSHOU) ||
         use.name == static_cast<uint8_t>(TrickName::GUOHE))) {
        bool has_card = has_hand_cards(*t) || !t->judge_area.empty();
        if (!has_card) {
            for (const auto& slot : t->equip_slots) {
                if (!slot.empty()) { has_card = true; break; }
            }
        }
        if (!has_card) return false;
    }

    // ★LegalityHook（8.6 C / 8.7 合法性检测链）：基础规则通过后**再**逐个挂钩，
    //   否定优先——任一钩子否决即非法。
    //   ctx 必须携带**真实的使用牌**：空城/谦逊/同疾的判定全部依赖 ctx.card，
    //   传空牌会让三个钩子恒为放行（S5.3 审查 A1）。
    EffectCtx ctx;
    ctx.eng = const_cast<Engine*>(eng_);
    ctx.src_seat = src;
    ctx.target_seat = tgt;
    ctx.card = use.card;
    // ★S9 精审：合法性钩子必须按**逻辑牌面**判定（A-1 契约）。
    //   此前只填 ctx.card（实体牌），于是【武圣】红牌当【杀】时 ctx_is_sha 读到的是
    //   原牌（如【无中生有】）→【空城】可被转化杀绕过；同理【国色】黑桃当乐不思蜀
    //   绕过【谦逊】。全部调用方都填写了 use.type/use.name，故无条件置位。
    ctx.use_set = true;
    ctx.use_type = use.type;
    ctx.use_name = use.name;
    ctx.timing = Timing::CardTargeting;
    for (const auto& lh : legality_hooks()) {
        if (!legality_applies(lh, st_.data_, tgt)) continue;
        if (lh.block(ctx)) return false;
    }
    return true;
}

std::vector<int> Query::legal_targets(int src, const UseSpec& use) const {
    std::vector<int> out;
    // ★8.16.5 ⑨ 接线（S5.6 审查 P1-1）：候选范围由**模式规则**给出。
    //   默认实现 = "所有其他存活角色"，与修复前"遍历全座位 + is_legal_target"
    //   完全等价 → **身份局零行为变更**。
    //   ★不接线的后果：扩展 1V1/3V3 时引擎目标选择仍走硬编码"所有其他角色"，
    //     要改就得动引擎 —— 正是方案书 8.16.5 要避免的"大换血"。
    std::vector<int> scope;
    const IModeRules* mr = (eng_ != nullptr) ? eng_->rules() : nullptr;
    if (mr != nullptr) {
        std::string code;
        if (const CardSpec* csp = card_spec(use.card)) code = csp->code;
        scope = mr->legal_targets(st_.data_, src, code);
    } else {
        // eng_ 为空（客户端镜像 / 纯校验场景）：退化为"全体存活者"。
        // ★必须与 IModeRules::legal_targets() 的默认实现**同口径含自己**
        //   （imode_rules.h ⑨ H-05/A-4）：修复前本分支 `if (i != src)` 排除了自己，
        //   而 can_use() 以 `!legal_targets().empty()` 判定"这张牌能不能用"，
        //   于是"只剩自己受伤"时【桃】在本地恒不合法 → 客户端算出的合法集合是
        //   服务端的**真子集** → AskPush.options ⊆ 本地集合的一致性断言（12.6 B2）
        //   稳定假警（实测 huanggai hp=1/4 时服务端给 TAO♥3/TAO♥7，本地一个都没有）。
        //   "自己能不能被指定"统一交给 is_legal_target()：【杀】/锦囊分支已有
        //   `tgt != src` 判据，【桃】分支只判 `hp < max_hp`（含自己）。
        for (int i = 0; i < st_.data_.seat_count; ++i) {
            const PlayerState* pi = st_.player(i);
            if (pi == nullptr || !pi->alive) continue;
            scope.push_back(i);
        }
    }
    for (int i : scope)
        if (is_legal_target(src, use, i)) out.push_back(i);
    return out;
}

bool Query::can_use(int seat, const UseSpec& use) const {
    const PlayerState* p = st_.player(seat);
    if (p == nullptr || !p->alive) return false;
    // 阶段合法性：非出牌阶段不可主动使用牌（【闪】等在响应窗口打出，不走 can_use）
    if (st_.data_.current_phase != Phase::PLAY) return false;
    if (use.type == CardType::BASIC && use.name == static_cast<uint8_t>(BasicName::SHA)) {
        // ★第二轮精审 C-01（P1）：【杀】的合法性必须**一次性算全**——
        //   次数上限之外，还必须存在至少一个合法目标（距离 + 攻击范围 + 合法性钩子）。
        //   修复前本分支只看次数，`sha_used < base_limit` 就直接 return true，
        //   而非【杀】分支走 `!legal_targets().empty()` —— 两条路径口径不一致。
        //   后果：`engine.cpp` 用 can_use 直接构造出牌选项（无二次过滤），
        //   "手里有杀但全场无人在攻击范围内"时该杀仍被列入选项，
        //   玩家点得出去却打不出去（UI 层面表现为"点了没反应"）。
        //   行业实践（三国杀 Online / 同类卡牌对战）：无合法目标的牌一律灰掉不给出。
        if (legal_targets(seat, use).empty()) return false;  // 无合法目标（够不着）

        // 【杀】次数（8.6 权威模型）：额定上限 1 + 额外 0，
        //   再叠加 RuleMod（诸葛连弩/咆哮 bypass；将驰②/天义 extra+1；司敌② base−1）。
        const int base_limit  = 1 + rule_mod_sum(st_.data_, seat, RuleModKind::SHA_BASE_LIMIT);
        const int extra_limit = rule_mod_sum(st_.data_, seat, RuleModKind::SHA_EXTRA_LIMIT);
        const bool bypass     = rule_mod_flag(st_.data_, seat, RuleModKind::SHA_BYPASS_EXTRA);
        if (p->sha_used < base_limit) return true;          // 仍在额定次数内
        if (bypass) return true;                            // 无次数限制：额定照常累计但可继续
        return p->sha_used < base_limit + extra_limit;
    }
    return !legal_targets(seat, use).empty();
}

std::vector<CardId> Query::legal_cards(int seat) const {
    std::vector<CardId> out;
    const PlayerState* p = st_.player(seat);
    if (p == nullptr || !p->alive) return out;
    out.reserve(p->hand.size());
    for (const CardId& c : p->hand) {
        const CardSpec* sp = card_spec(c);
        if (sp == nullptr) continue;
        UseSpec u;
        u.card = c;
        u.name = sp->name;
        u.type = sp->type;
        if (can_use(seat, u)) out.push_back(c);
    }
    return out;
}

std::vector<CardId> Query::legal_discards(int seat) const {
    const PlayerState* p = st_.player(seat);
    if (p == nullptr) return {};
    return p->hand;      // 弃牌阶段手牌全部可弃；装备弃置由 Equip 事件承载
}

// ---------------------------------------------------------------------------
// ★方案书 12.6：AskPush.options 与本地 Query 一致性断言的**本地侧**实现。
//
// 设计要点（行业通行做法 + 方案书 B2 限定）：
//   · 只返回**能由本地公开信息推导**的集合；推不出的一律 applicable=false。
//     客户端据此分流：applicable → 子集硬断言；否则只打软 WARN。
//   · 集合一律复用 can_use / legal_cards / legal_discards，**不写第二套规则**，
//     否则客户端自带一套合法性判定必然与服务端分叉（正是 fp 对拍要抓的东西）。
//   · 响应类 Ask 的合法牌按"牌名"匹配：服务端下发的 options 是 CardId，
//     本地按手牌中同名牌筛出 —— 与 legal_cards 同源，不另立判定。
// ---------------------------------------------------------------------------
Query::LegalOptions Query::legal_options(int seat, AskType at) const {
    LegalOptions r;
    const PlayerState* p = st_.player(seat);
    if (p == nullptr || !p->alive) return r;   // 死亡/不存在座位：不适用

    switch (at) {
    case AskType::USE_CARD: {
        // 主动出牌：本地可推导（阶段/次数/距离/目标都已含）。
        // ★口径限定：服务端 option_cards 之后还并联了 collect_viewas_options() 的
        //   转化技选项（武圣/龙胆/奇袭/倾国…），其额外条件由 Engine 侧
        //   viewas_extra_ok() 判定（【杀】次数、目标存在性等），客户端没有 Engine
        //   推不出来。故调用方必须**先剔除带 option_viewas_skill 的选项**，
        //   再拿剩下的原牌选项对本集合做子集断言。
        r.applicable = true;
        for (const CardId& c : legal_cards(seat)) r.ids.push_back(int(c.raw));
        return r;
    }
    case AskType::DISCARD: {
        r.applicable = true;
        for (const CardId& c : legal_discards(seat)) r.ids.push_back(int(c.raw));
        return r;
    }
    case AskType::YES_NO:
    case AskType::TRUSTEE_CONFIRM: {
        // 二选一：任意座位都能答 0/1（是否"应该"答是，属于策略而非合法性）
        r.applicable = true;
        r.ids = {0, 1};
        return r;
    }
    default:
        // HERO_PICK 候选、CHOOSE_OPTIONS 的 option_id、JUDGE_REPLACE（涉他人手牌）、
        // CHOOSE_TARGET/RESPOND_GIVE（依赖目标侧状态）等：本地推不出，明确告知不适用。
        //
        // ★CHOOSE_CARD 也在其列（曾误列为 applicable，制造大量假警）：
        //   它的候选池由触发它的那张牌/技能现场决定，与 legal_cards(seat) 毫无关系——
        //     · 五谷丰登：牌堆顶亮出的固定牌池（不属于任何人）
        //     · 过河拆桥/顺手牵羊：**目标**的手牌+装备+判定区
        //     · 反馈（司马懿）：**伤害来源**的手牌+装备
        //     · 鬼才/制衡：自己**全部**手牌（不按 can_use 过滤）
        //     · 青龙偃月刀：自己手里的【杀】
        //   再叠加"服务端隐藏摸牌 id、客户端手牌镜像只由 Ask 选项逐步补全"这一事实，
        //   本地既算不出池子也算不出全集 → 只能软 WARN。
        return r;   // applicable 保持 false
    }
}

}  // namespace sgs
