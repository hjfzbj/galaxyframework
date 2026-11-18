// modules/game/src/auto_play_driver.cpp —— 本地自动走子（方案书 12.3）
//
// ★AskType 编号以 sgs_core/include/sgs/ask.h 为唯一权威（与 proto enum AskType 逐项一致）。
//   git 历史上本文件的 switch 值全部错位，且 HERO_PICK(17) 落 default 答 no
//   → **不选将 → 对局根本开不了**。以下按权威枚举重写。
//
// ★选项来源优先级（行业实践：服务端权威）：
//   ① AskPush.options —— 服务端下发的合法集合，从中选取必然不会被判 10021
//   ② sgs_core::Query —— 仅作**一致性交叉校验**（B-16）与**目标**枚举，
//      不用于替代 ①（牌能不能用由服务端选项决定）
// ★严禁链接服务端 src/ai（AI 是服务端专属能力）。
//
// ★S9 实测修复（B20）：原实现把所有 USE_CARD / YES_NO / CHOOSE_* 一律答"过"，
//   对局永远不开打 → 每局必然撞 max-rounds，27 武将批量测试 skills_now=0。
//   现按"合法且能推进对局"的最简策略出牌：
//     · USE_CARD：按 装备 >【杀】> 锦囊 >【桃】 的确定性优先级选一张，
//       【杀】/指定目标的锦囊用本地 Query 枚举合法目标后一并回传；
//     · YES_NO：prompt 非空即技能/主公技询问 → 答"是"（否则触发技永不发动）；
//     · CHOOSE_*：按服务端下发的**语义字段**回传（牌/目标/option_id），
//       不用"第 N 个"的位置语义（与 AnswerReq 契约一致）。
#include "auto_play_driver.h"
#include "game_client.h"
#include "sgs/ask.h"
#include "sgs/card.h"
#include "sgs/card_db.h"
#include "sgs/game_state.h"
#include "sgs/query.h"
#include "sgs/skill_db.h"

#include <algorithm>
#include <random>
#include <vector>

namespace {
using sgs::AskType;

// EventPush 事件码：MessageEvt{msg_id=1,args=2,seat=3}（与 game_client.cpp
// decode_event 的 case 20 同源）。轮次事件走这个兜底载体：msg_id="round_start"、
// args=服务端权威 round_no。
constexpr int kEvtMessage = 20;

bool is_equip_card(sgs::CardType t) {
    return t >= sgs::CardType::EQUIP_WEAPON && t <= sgs::CardType::EQUIP_TREASURE;
}

const char* ask_type_name(int t) {
    switch (AskType(t)) {
    case AskType::YES_NO: return "YES_NO";
    case AskType::CHOOSE_CARD: return "CHOOSE_CARD";
    case AskType::CHOOSE_TARGET: return "CHOOSE_TARGET";
    case AskType::CHOOSE_CARD_AND_TARGET: return "CHOOSE_CARD_AND_TARGET";
    case AskType::CHOOSE_OPTIONS: return "CHOOSE_OPTIONS";
    case AskType::DISCARD: return "DISCARD";
    case AskType::RESPOND_SHAN: return "RESPOND_SHAN";
    case AskType::RESPOND_SHAN_DUAL: return "RESPOND_SHAN_DUAL";
    case AskType::RESPOND_SHA_FOR_DUEL: return "RESPOND_SHA_FOR_DUEL";
    case AskType::RESPOND_TAO_SELF: return "RESPOND_TAO_SELF";
    case AskType::RESPOND_TAO_OTHER: return "RESPOND_TAO_OTHER";
    case AskType::RESPOND_WUXIE: return "RESPOND_WUXIE";
    case AskType::RESPOND_GIVE: return "RESPOND_GIVE";
    case AskType::USE_CARD: return "USE_CARD";
    case AskType::USE_SKILL: return "USE_SKILL";
    case AskType::PLAY_CARD_PINDIAN: return "PLAY_CARD_PINDIAN";
    case AskType::JUDGE_REPLACE: return "JUDGE_REPLACE";
    case AskType::HERO_PICK: return "HERO_PICK";
    case AskType::TRUSTEE_CONFIRM: return "TRUSTEE_CONFIRM";
    default: return "UNKNOWN";
    }
}
}  // namespace

AutoPlayDriver::AutoPlayDriver(GameClient* c, QObject* parent)
    : QObject(parent), client_(c) {}

void AutoPlayDriver::start(quint64 seed) {
    seed_ = seed;
    rng_.seed(seed != 0 ? uint32_t(seed) : 12345u);
    // ★客户端不构造 Engine，注册表默认为空；ViewAs 归属（武圣/龙胆/…）、
    //   CardEffect 的目标数、RuleMod（马术/奇才…）都依赖它，必须先填充。
    //   与 Engine 构造时的调用同源，幂等。
    if (sgs::skills().empty()) sgs::register_builtin_skills();
    connect(client_, &GameClient::askReceived, this, &AutoPlayDriver::onAsk);
    connect(client_, &GameClient::gameOver, this, &AutoPlayDriver::onGameOver);
    connect(client_, &GameClient::eventPushed, this, &AutoPlayDriver::onEventPushed);
}

void AutoPlayDriver::onGameOver(const QVariant&) {
    roundCount_ = 0;
}

// ★B20 计数口径修正（S9 50 局验收实测，两轮修正后的最终口径）。
//   必须同时满足下面三条，否则长跑验收必然假失败：
//   ① 单位是**轮**（服务端 `GameStateData::round_no`：行动顺序回到锚点座位一次 = 一轮），
//      不是 Ask 条数、也不是单个角色的回合数。
//      旧实现①在 onAsk 里 `++roundCount_`：一条【南蛮入侵】就给 8 个座位各发一条
//      无懈询问，Ask≈轮×数十倍 → 真实轮数还是个位数就先炸 exit(2)。
//   ② 计数源取**服务端下发的 round_no 本身**（MessageEvt{msg_id="round_start"}），
//      不在客户端"数回合"。旧实现②数 EventPush 的 TurnChange 并复刻锚点重锚逻辑，
//      但引擎每个回合会发 **4 条** TurnChange（turn_before / turn_start /
//      turn_end / turn_after，见 engine.cpp begin_turn/end_turn）→ 轮数被放大 4 倍
//      （实测客户端数到 200 触发上限时，服务端 round_no 只有 51）。
//      凡是"客户端自己复刻服务端的计数规则"都会随引擎演进而再度分叉，
//      直接取权威值才能一劳永逸。
//   ③ 客户端上限(200) 必须**大于**服务端回合上限(config room.max_rounds，默认 100，
//      超限即 declare_draw_empty("round_limit") 判平局)，这样健康对局永远由服务端
//      正常收尾；本上限只在服务端 liveness 守卫失效时才触发（12.6 第 3 条=异常失败）。
void AutoPlayDriver::onEventPushed(const QVariant& evt) {
    const QVariantMap m = evt.toMap();
    if (m.value(QStringLiteral("evt")).toInt() != kEvtMessage) return;
    if (m.value(QStringLiteral("reason")).toString() != QLatin1String("round_start")) return;
    const int r = m.value(QStringLiteral("value")).toInt();
    if (r > roundCount_) roundCount_ = r;   // 单调：乱序/重放不得把轮数拉回去
    if (exceededMaxRounds()) emit maxRoundsExceeded(roundCount_);
}

void AutoPlayDriver::onAsk(const QVariant& ask) {
    if (!client_ || !client_->state()) return;
    // ★4.5.5 红线 2：answerAsk() 应答后会 emit askReceived(空 QVariant) 供 QML
    //   绑定刷新/浮层自动消失。空 ask（无效/空 map）不是真提问，绝不能应答——
    //   否则向服务端发 AnswerReq 会被拒（10021 answer rejected ask_type=-1）。
    if (!ask.isValid() || ask.isNull()) return;
    const QVariantMap m = ask.toMap();
    if (m.isEmpty()) return;
    const int atype = m.value(QStringLiteral("type")).toInt();
    if (atype < 0) return;
    if (exceededMaxRounds()) { emit maxRoundsExceeded(roundCount_); return; }

    const QVariantList options = m.value(QStringLiteral("options")).toList();
    const int minChoose = m.value(QStringLiteral("min_choose")).toInt();
    const int maxChoose = m.value(QStringLiteral("max_choose")).toInt();
    const int targetMin = m.value(QStringLiteral("target_min")).toInt();
    const int seat      = m.value(QStringLiteral("seat")).toInt();

    // —— B-16：AskPush.options 与本地 Query 的一致性交叉校验 ——
    //   公开信息可推导的类型（弃牌/出牌）做硬比对；其余仅 WARN，不阻断。
    {
        sgs::Query q(*client_->state(), nullptr);
        if (atype == int(AskType::DISCARD) && seat >= 0) {
            const std::size_t local = q.legal_discards(seat).size();
            if (options.isEmpty() && local != 0)
                emit askConsistency(QStringLiteral("DISCARD: server options empty but local has %1")
                                        .arg(qlonglong(local)));
        } else if (atype == int(AskType::USE_CARD) && seat >= 0) {
            const std::size_t local = q.legal_cards(seat).size();
            if (local != 0 && options.isEmpty())
                emit askConsistency(QStringLiteral("USE_CARD: server options empty but local has %1")
                                        .arg(qlonglong(local)));
        }
    }

    QVariantMap ans;
    auto pickIndex = [&](int i) {
        QVariantList idx; idx.push_back(i);
        ans[QStringLiteral("indices")] = idx;
        if (i >= 0 && i < options.size()) {
            const QVariantMap o = options.at(i).toMap();
            const QString sk = o.value(QStringLiteral("viewas_skill")).toString();
            if (!sk.isEmpty()) ans[QStringLiteral("skill")] = sk;   // ★转化技必须原样回传
        }
    };
    auto pickNo = [&]() { ans[QStringLiteral("indices")] = QVariantList(); };
    // 取第 i 个选项的**卡牌**本体（CardInfo）回传，并带出转化技 id
    auto pickCard = [&](int i) {
        if (i < 0 || i >= options.size()) { pickNo(); return; }
        const QVariantMap o  = options.at(i).toMap();
        const QVariantMap c  = o.value(QStringLiteral("card")).toMap();
        if (c.isEmpty()) { pickNo(); return; }
        QVariantList cards; cards.push_back(c);
        ans[QStringLiteral("cards")] = cards;
        const QString sk = o.value(QStringLiteral("viewas_skill")).toString();
        if (!sk.isEmpty()) ans[QStringLiteral("skill")] = sk;
    };
    auto optionCard = [&](int i) {
        return options.at(i).toMap().value(QStringLiteral("card")).toMap();
    };
    // ★响应窗口优先选**转化牌**（倾国/龙胆/急救）：
    //   实体牌总在 options 前段时，恒取第 0 个会让转化技永远得不到触达。
    auto pickRespondIndex = [&]() -> int {
        for (int i = 0; i < options.size(); ++i) {
            const QVariantMap o = options.at(i).toMap();
            if (!o.value(QStringLiteral("viewas_skill")).toString().isEmpty() &&
                !o.value(QStringLiteral("card")).toMap().isEmpty()) return i;
        }
        return options.isEmpty() ? -1 : 0;
    };

    // ★S10 第 9 章 M9-3：多牌转化**整组**提交（【丈八蛇矛】两张手牌当【杀】）。
    //   ★默认策略仍然「不拆组」（S9 压测基线），只在 SGS_AUTOPLAY_GROUPS=1 时优先选组，
    //     否则这条 9.3 第 4 条的红线在真实链路上永远没有证据（GUI 需要人手点两张牌）。
    //   组的判据：同一 group_id（服务端 engine.cpp 多牌转化枚举组合时按 need_cards 打组）。
    if (atype == int(AskType::USE_CARD) && qEnvironmentVariableIsSet("SGS_AUTOPLAY_GROUPS")) {
        int gid = -1;
        for (int i = 0; i < options.size(); ++i) {
            const int g = options.at(i).toMap().value(QStringLiteral("group_id")).toInt();
            if (g > 0) { gid = g; break; }
        }
        if (gid > 0) {
            QVariantList cards;
            QString sk;
            for (int i = 0; i < options.size(); ++i) {
                const QVariantMap o = options.at(i).toMap();
                if (o.value(QStringLiteral("group_id")).toInt() != gid) continue;
                const QVariantMap c = o.value(QStringLiteral("card")).toMap();
                if (!c.isEmpty()) cards.push_back(c);
                if (sk.isEmpty()) sk = o.value(QStringLiteral("viewas_skill")).toString();
            }
            if (cards.size() >= 2) {
                QVariantMap ga;
                ga[QStringLiteral("cards")] = cards;
                if (!sk.isEmpty()) ga[QStringLiteral("skill")] = sk;
                // 目标按**转化后**牌面取（服务端已把 type/name 改写成【杀】等）
                const QVariantMap c0 = cards.front().toMap();
                sgs::UseSpec u;
                u.card = sgs::CardId{c0.value(QStringLiteral("id")).toUInt()};
                u.type = sgs::CardType(c0.value(QStringLiteral("type")).toInt());
                u.name = static_cast<uint8_t>(c0.value(QStringLiteral("name")).toInt());
                sgs::Query gq(*client_->state(), nullptr);
                const std::vector<int> legal = gq.legal_targets(seat, u);
                if (!legal.empty()) {
                    QVariantList tl; tl.push_back(legal.front());
                    ga[QStringLiteral("targets")] = tl;
                }
                client_->answerAsk(ga);
                return;
            }
        }
    }

    switch (AskType(atype)) {
    // ★HERO_PICK 必须选将，否则对局开不了（历史缺陷：落 default 答 no）。
    // ★★H-05（S9 实测定位）：选将候选**不在 options(field6)** 里 ——
    //   AskPush 的 options 只由 option_cards / option_targets 生成，
    //   而 HERO_PICK 两者皆空；候选由 **field13 hero_candidates** 下发
    //   （见 codec/game.cpp encode_ask_push 末行 + session.cpp issue_ask）。
    //   修复前判 `options.isEmpty()` → 恒真 → 答空 indices
    //   → session.cpp:889 `if (req.chosen_indices.empty()) return 10021`
    //   → 每次开局必吃一个 10021；武将最终由**超时兜底**取 candidates.front()，
    //     对局仍能跑完，故黑盒只表现为"有一个 10021"，极易被误判为偶发抖动。
    case AskType::HERO_PICK: {
        const QVariantList heroes = m.value(QStringLiteral("hero_candidates")).toList();
        if (!heroes.isEmpty()) pickIndex(0);
        else if (!options.isEmpty()) pickIndex(0);   // 兼容：个别下发方式走 options
        else pickNo();
        break;
    }
    case AskType::DISCARD: {
        // ★必须回 **chosen_cards**（CardInfo），不能只回 indices：
        //   engine.cpp:2120 `if (ans.chosen_cards.size() < need) return false;`
        //   → 插件回 10021（非法应答）。只回下标会让每次弃牌都被拒。
        const int n = qMax(1, minChoose);
        QVariantList cards;
        for (int i = 0; i < n && i < options.size(); ++i) {
            const QVariantMap c = options.at(i).toMap().value(QStringLiteral("card")).toMap();
            if (!c.isEmpty()) cards.push_back(c);
        }
        if (!cards.isEmpty()) ans[QStringLiteral("cards")] = cards;
        else                  pickNo();
        break;
    }
    case AskType::USE_CARD: {
        // ★服务端 options 已经过滤过"当前可用"，但目标必须由应答方给出。
        //   逐个候选按其**生效牌面**（转化技取 as_type/as_name）确定目标数：
        //   ·【杀】/【决斗】/【过河】/【顺手】/【借刀】/延时锦囊 → 必须指定目标
        //   ·【桃】/【无中生有】/群体锦囊 → 引擎按 must_include_self /
        //     target_all_* 覆盖目标，应答侧不回传
        //   · 装备 → 直接置入装备区，无目标
        sgs::Query q(*client_->state(), nullptr);
        int best = -1, bestScore = -1, bestRank = 999;
        std::vector<int> bestTargets;
        for (int i = 0; i < options.size(); ++i) {
            const QVariantMap o = options.at(i).toMap();
            const QVariantMap c = o.value(QStringLiteral("card")).toMap();
            if (c.isEmpty()) continue;
            if (o.value(QStringLiteral("group_id")).toInt() > 0) continue;  // 多牌转化：本策略不拆组

            sgs::CardType effType = sgs::CardType(c.value(QStringLiteral("type")).toInt());
            uint8_t       effName = static_cast<uint8_t>(c.value(QStringLiteral("name")).toInt());
            const QString sk = o.value(QStringLiteral("viewas_skill")).toString();
            if (!sk.isEmpty()) {
                const sgs::ViewAsDef* vd = sgs::viewas_by_id(sk.toStdString());
                if (vd == nullptr || vd->need_cards > 1) continue;
                effType = vd->as_type;
                effName = vd->as_name;
            }
            // 【闪】不能主动使用；【无懈】只能响应（主动打出是纯空转）。
            if (effType == sgs::CardType::BASIC &&
                effName == static_cast<uint8_t>(sgs::BasicName::SHAN)) continue;
            if (effType == sgs::CardType::TRICK_INSTANT &&
                effName == static_cast<uint8_t>(sgs::TrickName::WUXIE)) continue;

            sgs::UseSpec u;
            u.card = sgs::CardId{c.value(QStringLiteral("id")).toUInt()};
            u.type = effType;
            u.name = effName;

            std::vector<int> targets;
            const bool basic = (effType == sgs::CardType::BASIC);
            if (basic && effName == static_cast<uint8_t>(sgs::BasicName::SHA)) {
                const std::vector<int> legal = q.legal_targets(seat, u);
                if (legal.empty()) continue;
                targets.push_back(legal.front());
            } else if (basic && effName == static_cast<uint8_t>(sgs::BasicName::TAO)) {
                // ★【桃】目标=已受伤角色（含自己）；must_include_self 会被引擎覆盖，
                //   只在自己受伤时回传自己，避免满血白打。
                if (!q.is_legal_target(seat, u, seat)) continue;
                targets.push_back(seat);
            } else if (!is_equip_card(effType)) {
                const sgs::CardEffect* ce = sgs::card_effect(effType, effName);
                if (ce != nullptr && !ce->target.must_include_self &&
                    !ce->target_all_incl_self && !ce->target_all_others &&
                    ce->target.max_targets > 0) {
                    const std::vector<int> legal = q.legal_targets(seat, u);
                    if (legal.empty()) continue;
                    int want = ce->target.min_targets > 0 ? ce->target.min_targets : 1;
                    if (want > ce->target.max_targets) want = ce->target.max_targets;
                    for (int k = 0; k < want && k < static_cast<int>(legal.size()); ++k)
                        targets.push_back(legal[static_cast<std::size_t>(k)]);
                }
            }

            // 确定性优先级：装备 >【杀】> 延时锦囊 > 普通锦囊 >【桃】；
            // 转化牌 +5，回合内尽快把转化技打出去（L3 触达）。
            int score = 10;
            if (is_equip_card(effType))                              score = 90;
            else if (basic && effName == static_cast<uint8_t>(sgs::BasicName::SHA)) score = 80;
            else if (effType == sgs::CardType::TRICK_DELAYED)        score = 60;
            else if (effType == sgs::CardType::TRICK_INSTANT)        score = 50;
            else if (basic && effName == static_cast<uint8_t>(sgs::BasicName::TAO)) score = 40;
            if (!sk.isEmpty()) score += 5;

            const int rank = c.value(QStringLiteral("rank")).toInt();
            if (score > bestScore || (score == bestScore && rank < bestRank)) {
                best = i; bestScore = score; bestRank = rank; bestTargets = targets;
            }
        }
        if (best < 0) { pickNo(); break; }
        pickCard(best);
        if (!bestTargets.empty()) {
            QVariantList tl;
            for (int t : bestTargets) tl.push_back(t);
            ans[QStringLiteral("targets")] = tl;
        }
        break;
    }
    case AskType::USE_SKILL:
    case AskType::TRUSTEE_CONFIRM:
        pickNo();
        break;
    case AskType::JUDGE_REPLACE:
        // 改判：有可替换的牌就换第一张（覆盖判定牌，推进流程）
        if (!options.isEmpty()) pickCard(0); else pickNo();
        break;
    case AskType::RESPOND_SHAN:
    case AskType::RESPOND_SHAN_DUAL:
    case AskType::RESPOND_SHA_FOR_DUEL:
    case AskType::RESPOND_TAO_SELF:
    case AskType::RESPOND_GIVE:
        // ★响应类要回 **chosen_cards**（engine 侧按 ans.chosen_cards 判定是否打出），
        //   并原样回传转化技 id（如【倾国】【龙胆】用装备/手牌当【闪】）。
        //   只回 indices 会让引擎认为"没打出"→ 直接受伤 / 判定失败。
        {
            const int pick = pickRespondIndex();
            if (pick >= 0) pickCard(pick);
            else           pickCard(0);   // 空集合 → pickCard 内部转 pickNo
        }
        break;
    case AskType::RESPOND_TAO_OTHER:
        // ★S9：濒死求桃必须能应答——options 已被引擎过滤为"当前可当桃打出"
        //   （实体桃 +【急救】红牌），任选其一均合法；优先转化项以覆盖技能。
        //   修复前恒 pickNo → 除濒死者本人外无人施救，【急救】在线恒不触达。
        {
            const int pick = pickRespondIndex();
            if (pick >= 0) pickCard(pick);
            else           pickNo();
        }
        break;
    case AskType::RESPOND_WUXIE:
        // 无懈：保守不响应（避免压测中资源浪费）
        pickNo();
        break;
    case AskType::CHOOSE_CARD: {
        // 二次询问：回**牌本体**（五谷选牌/过河拆牌/顺手牵牌/青龙追杀…）
        const int need = qMax(1, minChoose);
        QVariantList cards;
        for (int i = 0; i < options.size() && cards.size() < need; ++i) {
            const QVariantMap c = optionCard(i);
            if (!c.isEmpty()) cards.push_back(c);
        }
        if (!cards.isEmpty()) ans[QStringLiteral("cards")] = cards;
        else                  pickNo();
        break;
    }
    case AskType::CHOOSE_TARGET: {
        // 二次询问：回**座位**（离间选 2 人/流离转移/借刀选 B/突袭选人…）
        int need = targetMin > 0 ? targetMin : qMax(1, minChoose);
        QVariantList tg;
        for (int i = 0; i < options.size() && tg.size() < need; ++i) {
            const QVariantMap o = options.at(i).toMap();
            if (o.contains(QStringLiteral("target_seat")))
                tg.push_back(o.value(QStringLiteral("target_seat")));
        }
        if (!tg.isEmpty()) ans[QStringLiteral("targets")] = tg;
        else               pickNo();
        break;
    }
    case AskType::CHOOSE_CARD_AND_TARGET: {
        // 仁德/遗计类：同时给牌与目标
        const int nc = qMax(1, minChoose);
        QVariantList cards;
        for (int i = 0; i < options.size() && cards.size() < nc; ++i) {
            const QVariantMap c = optionCard(i);
            if (!c.isEmpty()) cards.push_back(c);
        }
        int nt = targetMin > 0 ? targetMin : 1;
        QVariantList tg;
        for (int i = 0; i < options.size() && tg.size() < nt; ++i) {
            const QVariantMap o = options.at(i).toMap();
            if (o.contains(QStringLiteral("target_seat")))
                tg.push_back(o.value(QStringLiteral("target_seat")));
        }
        if (!cards.isEmpty()) ans[QStringLiteral("cards")] = cards;
        if (!tg.isEmpty())    ans[QStringLiteral("targets")] = tg;
        if (cards.isEmpty() && tg.isEmpty()) pickNo();
        break;
    }
    case AskType::CHOOSE_OPTIONS: {
        // ★回传 **option_id**（不是位置下标）：耀武 recover/draw、雌雄 discard/draw…
        int need = qMax(1, minChoose);
        QVariantList ids;
        for (int i = 0; i < options.size() && ids.size() < need; ++i) {
            const QVariantMap o = options.at(i).toMap();
            if (o.contains(QStringLiteral("option_id")))
                ids.push_back(o.value(QStringLiteral("option_id")));
            else
                ids.push_back(i);            // 兼容：未携带 option_id 时退化为下标
        }
        if (!ids.isEmpty()) ans[QStringLiteral("indices")] = ids;
        else                pickNo();
        break;
    }
    case AskType::PLAY_CARD_PINDIAN:
        if (!options.isEmpty()) pickCard(0); else pickNo();
        break;
    case AskType::YES_NO: {
        // YES_NO：indices=[0]=yes / []=no。
        // ★触发技/主动技的是否发动 prompt=技能 id（主公技代打同）；答"是"
        //   才会执行技能，L3 技能触达完全依赖这一步。无 prompt 的系统询问答"否"。
        const QString prompt = m.value(QStringLiteral("prompt")).toString();
        if (!prompt.isEmpty() && prompt != QStringLiteral("card_second")) {
            QVariantList yes; yes.push_back(0);
            ans[QStringLiteral("indices")] = yes;
        } else {
            pickNo();
        }
        break;
    }
    default:
        pickNo();
        break;
    }

    if (maxChoose > 0) {
        const QVariantList idx = ans.value(QStringLiteral("indices")).toList();
        if (idx.size() > maxChoose) {
            QVariantList cut;
            for (int i = 0; i < maxChoose; ++i) cut.push_back(idx.at(i));
            ans[QStringLiteral("indices")] = cut;
        }
    }
    lastAskTypeName_ = QString::fromUtf8(ask_type_name(atype));
    client_->answerAsk(ans);
}
