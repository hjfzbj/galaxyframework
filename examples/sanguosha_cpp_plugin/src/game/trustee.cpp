// src/game/trustee.cpp —— S5 简版托管策略实现（方案书 8.10）
//
// ★模块归属见 trustee.h。核心定位：**保守档**——严格保证"不会非法操作"，
//   但不追求聪明，目的是让 PVE 会话 / 断线托管 / 千局压测能持续推进。
//   S6 由 src/ai/ 的 AiDecider（trustee profile）替换，调用点只需换函数。

#include "game/trustee.h"

#include "sgs/card.h"
#include "sgs/card_db.h"
#include "sgs/query.h"
#include "sgs/skill_db.h"

#include <algorithm>
#include <string>
#include <vector>

namespace sgs_plugin {
namespace {

using sgs::AnswerPayload;
using sgs::AskType;
using sgs::CardId;
using sgs::CardSpec;
using sgs::CardType;

// ★S5.5 P1-2 配套：为"转化桃"兜底找出对应转化技 id。
//   濒死求桃的选项里可能包含【急救】转化的红牌（红色【闪】当桃），
//   而 pick_basic(TAO) 看的是**实体牌名**，对这类牌必然失败，只能走兜底取首项。
//   若不回传 chosen_skill，引擎侧即便已支持转化桃也认不出这是桃
//   → dispatch_answer 失败 → 退化成 ERROR 兜底（托管在含【急救】的濒死窗口会稳定刷 ERROR）。
const std::string* viewas_skill_for_tao(const sgs::GameState& st, int seat, const CardId& c) {
    const sgs::PlayerState* p = st.player(seat);
    if (p == nullptr || seat < 0) return nullptr;
    const CardSpec* sp = sgs::card_spec(c);
    if (sp == nullptr) return nullptr;
    // 已是实体桃 → 无需转化（避免给实体桃硬套技能，引擎会按 need_cards 校验）
    if (sp->type == CardType::BASIC &&
        sp->name == static_cast<uint8_t>(sgs::BasicName::TAO)) return nullptr;
    for (const auto& vd : sgs::view_as_defs()) {
        if (vd.as_type != CardType::BASIC ||
            vd.as_name != static_cast<uint8_t>(sgs::BasicName::TAO)) continue;
        const bool owned = vd.from_equip
            ? sgs::has_equip_code(st.data_, seat, vd.owner_hero)
            : (p->hero_id() == vd.owner_hero || vd.owner_hero == "*");
        if (!owned) continue;
        if (vd.need_cards > 1) continue;
        if (vd.card_test && !vd.card_test(*sp)) continue;
        return &vd.id;
    }
    return nullptr;
}

// 在选项里挑出指定"牌种"的第一张（basic_name 仅在 type==BASIC 时有效）。
// ★语义 id：这里返回的是**真实 CardId**，不是选项下标（8.10 硬约束②）。
bool pick_basic(const sgs::AskContext& ctx, uint8_t basic_name, std::vector<CardId>& out,
                int max_n) {
    for (const auto& c : ctx.option_cards) {
        const CardSpec* sp = sgs::card_spec(c);
        if (sp == nullptr) continue;
        if (sp->type != CardType::BASIC || sp->name != basic_name) continue;
        if (static_cast<int>(out.size()) >= max_n) break;
        out.push_back(c);
        if (max_n == 1) return true;
    }
    return !out.empty();
}

// ★S6 四轮精审修复（A-2 / B-6）：响应窗口选牌必须支持**转化牌**。
//   引擎侧 collect_respond_basic_options() 已把"能当该基本牌使用"的转化牌
//   （【倾国】黑牌当闪、【龙胆】杀当闪）一并放进 option_cards，并在
//   option_viewas_skill 里给出 skill_id。修复前本文件只看**实体牌名**，
//   于是转化项永远选不中 —— 技能在引擎侧通了路、在应答侧仍用不出来。
//   ★核对后再回传：按 skill_id 查 ViewAsDef，确认 as_type/as_name 确实是
//     该基本牌且是单牌转化，才回传牌 + chosen_skill；否则一律按"放弃响应"
//     （响应窗口 min_choose=0，放弃是合法答案），绝不回传牌种不符的牌。
bool pick_respond_basic(const sgs::AskContext& ctx, uint8_t basic_name,
                        std::vector<CardId>& out, int max_n, std::string* skill_out) {
    if (pick_basic(ctx, basic_name, out, max_n)) return true;      // 实体牌优先
    for (std::size_t i = 0; i < ctx.option_cards.size(); ++i) {
        if (i >= ctx.option_viewas_skill.size()) break;
        const std::string& sk = ctx.option_viewas_skill[static_cast<std::size_t>(i)];
        if (sk.empty()) continue;
        const sgs::ViewAsDef* vd = sgs::viewas_by_id(sk);
        if (vd == nullptr) continue;
        if (vd->as_type != CardType::BASIC || vd->as_name != basic_name) continue;
        if (vd->need_cards > 1) continue;                          // 多牌转化不适用
        out.push_back(ctx.option_cards[static_cast<std::size_t>(i)]);
        if (skill_out != nullptr) *skill_out = sk;
        return true;
    }
    return false;
}

bool pick_trick(const sgs::AskContext& ctx, uint8_t trick_name, CardId& out) {
    for (const auto& c : ctx.option_cards) {
        const CardSpec* sp = sgs::card_spec(c);
        if (sp == nullptr) continue;
        if (sp->type != CardType::TRICK_INSTANT || sp->name != trick_name) continue;
        out = c;
        return true;
    }
    return false;
}

}  // namespace

// ---------------- 弃牌策略 ----------------
// 8.10「弃牌：按点数从小到大弃，保留基本牌（杀/闪/桃）优先于锦囊/装备」。
//   修复前是"弃最前面的 N 张"，既不符合方案书也不符合玩家预期。
AnswerPayload trustee_discard(const sgs::AskContext& ctx, const sgs::GameState& st) {
    AnswerPayload a;
    const sgs::PlayerState* p = st.player(ctx.decider_seat);
    if (p == nullptr) return a;
    struct Item { CardId id; int rank; bool basic; };
    std::vector<Item> items;
    items.reserve(p->hand.size());
    for (const auto& c : p->hand) {
        const CardSpec* sp = sgs::card_spec(c);
        Item it{};
        it.id = c;
        it.rank  = (sp != nullptr) ? static_cast<int>(sp->rank) : 0;
        it.basic = (sp != nullptr && sp->type == CardType::BASIC);
        items.push_back(it);
    }
    // ★S5.5 P1-1（实测证明的原地反转）：修复前写的是 `x.basic > y.basic`，
    //   basic=true（杀/闪/桃）被排到**最前**，于是 every 弃牌都先扔基本牌。
    //   抽出该 comparator 实测：手牌 {闪r5}{锦囊r3}{装备r9}{杀r2} 的前两张
    //   输出为 `basic=1 rank=2 | basic=1 rank=5` —— 全是基本牌。
    //   方案书 3536 行要求「保留基本牌优先于锦囊/装备」，实现与之**完全相反**，
    //   连本函数自己的注释（"非基本牌在前"）都与代码矛盾。
    //   影响面 = 所有 AI 代弃 + 所有真人超时代弃。改为非基本牌在前：
    std::stable_sort(items.begin(), items.end(), [](const Item& x, const Item& y) {
        if (x.basic != y.basic) return x.basic < y.basic;
        return x.rank < y.rank;
    });
    int need = ctx.min_choose;
    if (need < 0) need = 0;
    if (need > static_cast<int>(items.size())) need = static_cast<int>(items.size());
    for (int i = 0; i < need; ++i) a.chosen_cards.push_back(items[static_cast<std::size_t>(i)].id);
    return a;
}

// ---------------- 真人超时默认 ----------------
// ★与 trustee_answer 是两套语义，不得混用（详见 trustee.h 头注释）。
AnswerPayload timeout_default_answer(const sgs::AskContext& ctx, const sgs::GameState& st) {
    AnswerPayload a;
    switch (ctx.ask_type) {
        case AskType::RESPOND_SHAN:
        case AskType::RESPOND_SHAN_DUAL:
        case AskType::RESPOND_SHA_FOR_DUEL:
        case AskType::RESPOND_TAO_SELF:
        case AskType::RESPOND_TAO_OTHER:
        case AskType::RESPOND_WUXIE:
        case AskType::RESPOND_GIVE:
        case AskType::USE_CARD:
        case AskType::USE_SKILL:
        case AskType::YES_NO:
            return a;                                    // 空 = 不响应 / 不发动
        case AskType::DISCARD:
            return trustee_discard(ctx, st);
        case AskType::CHOOSE_CARD:
        case AskType::CHOOSE_CARD_AND_TARGET:
        case AskType::PLAY_CARD_PINDIAN:
        case AskType::JUDGE_REPLACE: {
            int need = ctx.min_choose > 0 ? ctx.min_choose : 1;
            for (int i = 0; i < need && i < static_cast<int>(ctx.option_cards.size()); ++i)
                a.chosen_cards.push_back(ctx.option_cards[static_cast<std::size_t>(i)]);
            return a;
        }
        case AskType::CHOOSE_TARGET: {
            int need = ctx.min_choose > 0 ? ctx.min_choose : 1;
            for (int i = 0; i < need && i < static_cast<int>(ctx.option_targets.size()); ++i)
                a.chosen_targets.push_back(ctx.option_targets[static_cast<std::size_t>(i)]);
            return a;
        }
        case AskType::CHOOSE_OPTIONS: {
            int need = ctx.min_choose > 0 ? ctx.min_choose : 1;
            for (int i = 0; i < need; ++i) a.chosen_indices.push_back(static_cast<uint32_t>(i));
            return a;
        }
        default:
            return a;
    }
}

// ---------------- AI / 托管代答（保守档） ----------------
AnswerPayload trustee_answer(const sgs::AskContext& ctx, const sgs::GameState& st,
                             const sgs::Engine* eng) {
    AnswerPayload a;
    switch (ctx.ask_type) {
        // ★8.10 硬约束① use_active_skills=false：
        //   托管/AI **不主动发动主动技**——"是否发动技能"一律答"否"。
        //   （主公技代打的 YES_NO 也走这里：AI 不代为出杀/闪，属保守但合法。）
        case AskType::YES_NO:
        case AskType::USE_SKILL:
            return a;

        case AskType::USE_CARD: {
            sgs::Query q(st, eng);
            const std::size_t n = ctx.option_cards.size();
            for (std::size_t i = 0; i < n; ++i) {
                const CardSpec* sp = sgs::card_spec(ctx.option_cards[i]);
                if (sp == nullptr) continue;
                // ★多牌转化（【丈八蛇矛】need_cards=2）：option_cards 按
                //   option_group_id 成组下发（同组连续、gid≥1），必须**整组**回传
                //   且必须带 chosen_skill。修复前只回传 1 张且不带 skill_id →
                //   引擎按"非转化一次一张"拒绝 → 对局永久冻结（S5.4b 8.15）。
                const uint32_t gid = (i < ctx.option_group_id.size())
                                         ? ctx.option_group_id[static_cast<std::size_t>(i)] : 0u;
                if (gid != 0 && i > 0 &&
                    ctx.option_group_id[static_cast<std::size_t>(i - 1)] == gid)
                    continue;                       // 组内非首项，由首项统一处理
                std::vector<CardId> group;
                group.push_back(ctx.option_cards[i]);
                if (gid != 0) {
                    for (std::size_t j = i + 1; j < n; ++j) {
                        const uint32_t gj =
                            (j < ctx.option_group_id.size())
                                ? ctx.option_group_id[static_cast<std::size_t>(j)] : 0u;
                        if (gj != gid) break;
                        group.push_back(ctx.option_cards[j]);
                    }
                }
                const std::string skill =
                    (i < ctx.option_viewas_skill.size())
                        ? ctx.option_viewas_skill[static_cast<std::size_t>(i)] : std::string();
                sgs::UseSpec u;
                u.card = group.front();
                u.type = (!skill.empty() && i < ctx.option_as_type.size())
                             ? static_cast<CardType>(ctx.option_as_type[i]) : sp->type;
                u.name = (!skill.empty() && i < ctx.option_as_name.size())
                             ? ctx.option_as_name[i] : sp->name;
                // ★必须先 can_use：legal_targets 只判距离/目标合法性、**不判次数**。
                //   修复前 AI 在本回合已出过【杀】后仍会再出一张，引擎按 sha_used
                //   拒绝 → 同一错误答案每拍重试 → 冻结。
                if (!q.can_use(ctx.decider_seat, u)) continue;
                const auto tg = q.legal_targets(ctx.decider_seat, u);
                if (!tg.empty()) {
                    a.chosen_cards = group;
                    a.chosen_targets.push_back(tg.front());
                    if (!skill.empty()) a.chosen_skill = skill;
                    return a;
                }
            }
            return a;                                   // 无可用牌 = 结束出牌阶段
        }

        // 响应类：有对应牌就打出（AI 不出闪/杀会让对局无法推进）
        case AskType::RESPOND_SHAN:
        case AskType::RESPOND_SHAN_DUAL: {
            std::vector<CardId> got;
            std::string rskill;
            // 【无双】要求两张【闪】时才取 2 张
            const int need = (ctx.min_choose > 1) ? ctx.min_choose : 1;
            // ★A-2 / B-6：改用 pick_respond_basic —— 实体【闪】优先，
            //   不足时选转化【闪】（【倾国】黑牌 / 【龙胆】杀）并回传 chosen_skill。
            //   ★仍保持"核对后再回传"：pick_respond_basic 内部按 ViewAsDef 校验
            //     as_type/as_name，牌种不符一律不回传（= 放弃响应，min_choose=0 合法）。
            pick_respond_basic(ctx, static_cast<uint8_t>(sgs::BasicName::SHAN), got, need,
                               &rskill);
            a.chosen_cards = got;
            if (!rskill.empty()) a.chosen_skill = rskill;
            return a;
        }
        case AskType::RESPOND_SHA_FOR_DUEL: {
            std::vector<CardId> got;
            std::string rskill;
            // ★A-2 / B-6：同上——实体【杀】优先，不足时选转化【杀】
            //   （【武圣】红牌当杀 / 【龙胆】闪当杀）并回传 chosen_skill。
            pick_respond_basic(ctx, static_cast<uint8_t>(sgs::BasicName::SHA), got, 1,
                               &rskill);
            a.chosen_cards = got;
            if (!rskill.empty()) a.chosen_skill = rskill;
            return a;
        }
        // ★8.10「桃：优先救自己，其次按座次救当前濒死者」。
        //   引擎已按座位逐个发起求桃窗口（濒死多窗口循环），故每个窗口只需判断
        //   "我手里有没有【桃】"；座次顺序由引擎保证。
        case AskType::RESPOND_TAO_SELF:
        case AskType::RESPOND_TAO_OTHER: {
            std::vector<CardId> got;
            if (pick_basic(ctx, static_cast<uint8_t>(sgs::BasicName::TAO), got, 1)) {
                a.chosen_cards = got;
                return a;
            }
            if (!ctx.option_cards.empty()) {
                // ★同上：首项要么是实体【桃】，要么能经转化技转成【桃】
                //   （【急救】红牌当桃）；两者都不是 → 不回传（= 放弃救人）。
                const sgs::CardSpec* fs = sgs::card_spec(ctx.option_cards.front());
                const bool is_tao = (fs != nullptr && fs->type == sgs::CardType::BASIC &&
                                     fs->name == static_cast<uint8_t>(sgs::BasicName::TAO));
                const std::string* sk = is_tao ? nullptr
                    : viewas_skill_for_tao(st, ctx.decider_seat, ctx.option_cards.front());
                if (is_tao || sk != nullptr) {
                    a.chosen_cards.push_back(ctx.option_cards.front());
                    if (sk != nullptr) a.chosen_skill = *sk;
                }
            }
            return a;
        }
        case AskType::RESPOND_WUXIE: {
            CardId c{};
            if (pick_trick(ctx, static_cast<uint8_t>(sgs::TrickName::WUXIE), c)) {
                a.chosen_cards.push_back(c);
                return a;
            }
            // 保守档：不主动打无懈（避免浪费关键牌），返回空 = 不响应
            return a;
        }
        case AskType::RESPOND_GIVE:
            if (!ctx.option_cards.empty()) a.chosen_cards.push_back(ctx.option_cards.front());
            return a;

        case AskType::DISCARD:
            return trustee_discard(ctx, st);

        // 选牌 / 选目标 / 二选一 / 改判定：取首项合法选项
        case AskType::CHOOSE_CARD:
        case AskType::CHOOSE_CARD_AND_TARGET:
        case AskType::PLAY_CARD_PINDIAN:
        case AskType::JUDGE_REPLACE: {
            int need = ctx.min_choose > 0 ? ctx.min_choose : 1;
            for (int i = 0; i < need && i < static_cast<int>(ctx.option_cards.size()); ++i)
                a.chosen_cards.push_back(ctx.option_cards[static_cast<std::size_t>(i)]);
            if (ctx.ask_type == AskType::CHOOSE_CARD_AND_TARGET &&
                !ctx.option_targets.empty())
                a.chosen_targets.push_back(ctx.option_targets.front());
            return a;
        }
        case AskType::CHOOSE_TARGET: {
            int need = ctx.target_min > 0 ? ctx.target_min : 1;
            for (int i = 0; i < need && i < static_cast<int>(ctx.option_targets.size()); ++i)
                a.chosen_targets.push_back(ctx.option_targets[static_cast<std::size_t>(i)]);
            return a;
        }
        case AskType::CHOOSE_OPTIONS: {
            // ★下标语义**仅此处允许**：CHOOSE_OPTIONS 由服务端显式枚举，
            //   回传的是 option_id（不是"第 N 个"的位置语义）。
            int need = ctx.min_choose > 0 ? ctx.min_choose : 1;
            for (int i = 0; i < need && i < static_cast<int>(ctx.option_ids.size()); ++i)
                a.chosen_indices.push_back(
                    static_cast<uint32_t>(ctx.option_ids[static_cast<std::size_t>(i)]));
            return a;
        }
        default:
            return a;
    }
}

}  // namespace sgs_plugin
