// src/ai/core/decider.cpp —— AI 决策器四层实现（方案书 9.3，S6a 交付）
//
// 四层结构（9.3）：
//   ① 局势评估层 eval_situation_       : 身份推测（亮明 + 行为累积）、威胁度、友敌集合、集火共识
//   ② 策略权重层 tune_weights_         : 按身份（主/忠/反/内）与局势动态调整 12 个权重
//   ③ 动作枚举与评分层 enumerate_and_score_ : 当前时机全部合法动作，逐项评分
//   ④ 执行层 apply_lookahead_          : 关键分歧点做 1 层前瞻（深拷贝 → 推演 → 重评估 → 丢弃）
//
// ★纯逻辑红线（9.1）：本文件只依赖 sgs_core，不含任何 galaxy/框架头文件，
//   可被 sgs_sim 直接链接。
// ★确定性红线：本模块**不读时钟**——唯一的时钟来源是调用方注入的 Deadline，
//   且只在预算检查点读取（超时抛 DecisionTimeout），不参与评分计算，
//   故同 seed + 同操作序列 → 同决策链。

#include "ai/core/decider.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "sgs/card_db.h"
#include "sgs/hero_db.h"
#include "sgs/query.h"
#include "sgs/skill_db.h"

namespace sgs_ai {
namespace {

using sgs::AnswerPayload;
using sgs::AskType;
using sgs::CardId;
using sgs::CardSpec;
using sgs::CardType;
using sgs::RoleId;

constexpr int kRdLord  = static_cast<int>(RoleId::LORD);
constexpr int kRdLoyal = static_cast<int>(RoleId::LOYAL);
constexpr int kRdRebel = static_cast<int>(RoleId::REBEL);
constexpr int kRdSpy   = static_cast<int>(RoleId::SPY);

// 身份局默认友敌关系（与 IModeRules::is_ally 默认实现同口径，8.16.5 ⑧）
bool ally_roles(int a, int b) {
    if (a == b) return true;
    if (a == kRdLord && b == kRdLoyal) return true;
    if (a == kRdLoyal && (b == kRdLord || b == kRdLoyal)) return true;
    if (a == kRdRebel && b == kRdRebel) return true;
    return false;                      // 内奸与任何人非同阵营；UNKNOWN 不判定
}

// 主动技/触发技的"发动倾向"（9.3 ③ 的先验）：prompt 或 skill_id → 基础分。
//   >0 = 倾向发动；未登记的技能取 kDefaultSkillBias（0.5）——pve 档默认发动，
//   这是"use_active_skills=true"与 trustee 档最直观的行为差异（9.7 第 6 条）。
constexpr double kDefaultSkillBias = 0.5;
double skill_bias(const std::string& key) {
    static const std::map<std::string, double> kTable = {
        {"rende", 0.8},    {"zhiheng", 1.0},  {"tuxi", 0.7},    {"qingnang", 1.2},
        {"yiji", 0.9},     {"fanjian", 0.6},  {"lijian", 0.7},  {"guicai", 0.5},
        {"ganglie", 0.6},  {"fankui", 0.8},   {"liuli", 0.7},   {"guanxing", 0.9},
        {"qinglong", 0.4}, {"cixiong", 0.3},  {"yaowu", 0.2},   {"jieyin", 0.6},
        {"kurou", 0.3},    {"jizhi", 0.9},    {"qixi", 0.7},    {"qingguo", 0.6},
        {"longdan", 0.6},  {"wusheng", 0.7},  {"tieqi", 0.5},   {"luoyi", 0.5},
        {"biyue", 0.8},    {"fanshang", 0.4}, {"jianxiong", 0.9}
    };
    const auto it = kTable.find(key);
    return (it == kTable.end()) ? kDefaultSkillBias : it->second;
}

// ★"给牌类"二次询问（9.4 配合库的作用域）：【仁德】/【遗计】。
//   这类交互的共同点是"把牌交给别人"，评分方向与其它 CHOOSE_* **相反**——
//   默认应给出**价值最低**的牌、且**只能给友方**（给敌方等于资敌）。
bool is_give_prompt(const std::string& prompt) {
    return prompt == "rende" || prompt == "yiji";
}

// ★"弃牌类"二次询问（CHOOSE_CARD 语义为"挑出要**弃掉**的牌"）。
//   ★S6 三轮精审发现：【制衡】是"弃置任意数量的手牌，然后摸等量的牌"，
//     其 option_cards 是**自己的手牌**、语义是"弃"，评分方向必须与
//     "拿牌"（五谷）**相反**——应弃**价值最低**的废牌去换新牌。
//     修复前走 else 分支 `sc = card_value(...)` 并取最高分，
//     等于**把手里最值钱的牌弃掉**，与官方收益模型 180° 相反
//     （与【过河拆桥】"解队友乐"、【遗计】"最缺牌者"同属方向性问题）。
bool is_discard_prompt(const std::string& prompt) {
    return prompt == "zhiheng";
}

int equip_count(const sgs::PlayerState& p) {
    int n = 0;
    for (const auto& slot : p.equip_slots) n += static_cast<int>(slot.size());
    return n;
}

// ★S6 四轮精审补齐（A-3）：9.5「杀目标：集火共识目标 > 距离近 > **技能联动**」。
//   前两项已实现，第三项此前**完全缺失**——AI 会无差别地【杀】夏侯惇【刚烈】、
//   司马懿【反馈】这类"挨打就反伤"的目标，等于自己送牌/送血。
//   行业实践（QSanguosha / FreeKill）的杀目标评分均含"目标技能反制"项，
//   缺失会让 AI 实战胜率明显偏低，属公认必备项。
//   ★不硬编码武将名：按**技能 id** 判定（技能表本身就是数据，
//     改 heroes_standard.json 即改行为，符合 2.5 第 4 条"配置驱动"精神）。
//   ★返回**修正值**（负 = 不值得打，正 = 值得优先打），叠加到杀目标评分上。
const std::set<std::string>& retaliate_skills() {
    // 受击触发的反伤/反制类技能：打他要吃亏
    static const std::set<std::string> kSet = {
        "ganglie",     // 【刚烈】夏侯惇：受伤害后可令来源弃牌或受伤
        "fankui"       // 【反馈】司马懿：受伤害后可获得来源一张牌
    };
    return kSet;
}
const std::set<std::string>& high_value_target_skills() {
    // 高价值敌方目标：每回合稳定产生收益，越早集火越好（威胁随时间放大）
    static const std::set<std::string> kSet = {
        "biyue",       // 【闭月】貂蝉：回合结束稳定摸牌
        "jizhi",       // 【集智】黄月英：用锦囊即摸牌
        "luoshen",     // 【洛神】甄姬：准备阶段判定摸黑牌
        "qixi",        // 【奇袭】甘宁：黑牌当过河拆桥
        "tieqi",       // 【铁骑】马超：杀命中后目标非锁定技失效
        "jianxiong"    // 【奸雄】曹操：收伤害牌，越打越肥
    };
    return kSet;
}
double target_skill_synergy(const sgs::GameState& view, int seat) {
    const sgs::PlayerState* tp = view.player(seat);
    if (tp == nullptr) return 0.0;
    const sgs::HeroDef* hd = sgs::hero_def(tp->hero_id());
    if (hd == nullptr) return 0.0;
    double adj = 0.0;
    for (const auto& sk : hd->skills) {
        if (retaliate_skills().count(sk.id) != 0) adj -= 0.6;
        if (high_value_target_skills().count(sk.id) != 0) adj += 0.25;
    }
    return adj;
}

}  // namespace

// ---------------- 常量表 ----------------

const char* const kWeightKeys[kWeightCount] = {
    "hp_diff", "hand_diff", "equip_suppress", "role_confidence",
    "attack", "defense", "assist", "economy",
    "card_retention", "threat", "ally_value", "tempo"
};

const double kWeightDefaults[kWeightCount] = {
    1.0, 0.6, 0.8, 0.7,
    1.0, 1.0, 0.8, 0.5,
    0.6, 0.9, 0.8, 0.4
};

const std::map<std::string, double> kDefaultCardValue = {
    {"TAO", 3.0},    {"WUXIE", 2.6},  {"SHAN", 2.0},     {"SHA", 1.8},
    {"GUOHE", 1.5},  {"SHUNSHOU", 1.6}, {"JIEDAO", 1.2}, {"NANMAN", 2.2},
    {"WANJIAN", 2.2},{"TAOYUAN", 1.8}, {"WUGU", 1.4},    {"WUZHONG", 1.9},
    {"LEBUSISHU", 1.7}, {"SHANDIAN", 0.4},
    {"CIXIONG", 1.0}, {"QINGGANG", 1.6}, {"QINGLONG", 1.4}, {"ZHANGBA", 1.1},
    {"GUANSHI", 1.5}, {"FANGTIAN", 1.2}, {"QILIN", 1.2},   {"ZHUGELIAN", 1.3},
    {"HANBING", 1.3}, {"BAGUA", 1.7},   {"RENWANG", 1.6},  {"DELU", 0.8},
    {"JUEYING", 0.8}, {"ZHUAHUANG", 0.9}, {"CHITU", 0.9},  {"DAWAN", 0.9},
    {"ZIXING", 0.7}
};

// ★编译期护栏（方案书 9.3「CI 静态断言数量一致」）：
//   权重键名表、缺省值表、Profile::weights、Weights::v 四者必须与 kWeightCount 等长。
//   权重键顺序即配置契约，任何人增删权重都必须同步这四处，否则编译不过
//   （修复前缺此断言：只改 kWeightCount 而漏改键名表会静默错位）。
static_assert(sizeof(kWeightKeys) / sizeof(kWeightKeys[0]) ==
                  static_cast<std::size_t>(kWeightCount),
              "kWeightKeys 与 kWeightCount 数量不一致（权重键是配置契约）");
static_assert(sizeof(kWeightDefaults) / sizeof(kWeightDefaults[0]) ==
                  static_cast<std::size_t>(kWeightCount),
              "kWeightDefaults 与 kWeightCount 数量不一致");
static_assert(sizeof(Profile{}.weights) / sizeof(Profile{}.weights[0]) ==
                  static_cast<std::size_t>(kWeightCount),
              "Profile::weights 与 kWeightCount 数量不一致");
static_assert(sizeof(AiWeights{}.present) / sizeof(AiWeights{}.present[0]) ==
                  static_cast<std::size_t>(kWeightCount),
              "AiWeights::present 与 kWeightCount 数量不一致");
static_assert(sizeof(Profile{}.weights_present) / sizeof(Profile{}.weights_present[0]) ==
                  static_cast<std::size_t>(kWeightCount),
              "Profile::weights_present 与 kWeightCount 数量不一致");

// ★B-8：末尾两个 `{}` 依次为 weights / weights_present（三档均不覆盖数据文件权重）
const Profile kProfilePve     = {Profile::Level::Pve,     true,  1, false, {}, {}};
const Profile kProfileTrustee = {Profile::Level::Trustee, false, 0, false, {}, {}};
const Profile kProfileTest    = {Profile::Level::Test,    true,  1, true,  {}, {}};

// ---------------- 构造与统计 ----------------

AiDecider::AiDecider(const AiWeights& w, const CooperationTable& coop)
    : weights_(w), coop_(coop) {
    // 权重未配置（或缺键）→ 取缺省值，保证任何情况下评分函数都不退化成全 0
    //   ★B-8：判定改为 `!present[i]`（键是否显式配置），**不再用 `== 0.0`**——
    //     否则配置里显式写 0（想禁用某项收益）会被判为"没配"并取回缺省值。
    for (int i = 0; i < kWeightCount; ++i) {
        if (!weights_.present[i]) weights_.w[i] = kWeightDefaults[i];
    }
    if (weights_.card_value.empty()) weights_.card_value = kDefaultCardValue;
}

void AiDecider::reset_stats() {
    stat_decisions_ = 0;
    stat_timeouts_ = 0;
    stat_lookaheads_ = 0;
    decision_log_.clear();
}

void AiDecider::observe_event(const sgs::GameEvent& e) {
    // ★行为累积（9.3 ①）：只统计"谁对谁造成伤害"这一最强身份证据。
    //   整数计数、不读时钟、不做 I/O，确定性不受影响。
    if (e.type != sgs::EventType::Damage) return;
    if (e.seat < 0 || e.target_seat < 0 || e.seat == e.target_seat) return;
    damage_counts_[std::make_pair(e.seat, e.target_seat)] += 1;
}

int damage_count_of(const std::map<std::pair<int, int>, int>& m, int a, int b) {
    const auto it = m.find(std::make_pair(a, b));
    return (it == m.end()) ? 0 : it->second;
}

// ---------------- ① 局势评估层 ----------------

Situation AiDecider::eval_situation_(const sgs::GameState& view) {
    Situation s;
    const auto& d = view.data_;
    const int n = static_cast<int>(d.players.size());
    if (n <= 0) return s;

    s.self_seat = d.self_seat_;
    if (s.self_seat < 0 || s.self_seat >= n) s.self_seat = (ask_ != nullptr) ? ask_->decider_seat : -1;
    s.lord_seat = d.lord_seat;
    s.round_no  = d.round_no;
    s.seats.assign(static_cast<std::size_t>(n), SeatEstimate{});

    const int my_role = (s.self_seat >= 0 && s.self_seat < n)
                            ? static_cast<int>(d.players[static_cast<std::size_t>(s.self_seat)].role)
                            : 255;
    s.self_role = my_role;

    int alive = 0;
    for (int i = 0; i < n; ++i) {
        const sgs::PlayerState& p = d.players[static_cast<std::size_t>(i)];
        if (p.alive) ++alive;
        SeatEstimate& e = s.seats[static_cast<std::size_t>(i)];
        const int role_i = static_cast<int>(p.role);
        const bool known = (i == s.self_seat) || p.role_revealed;

        if (known && my_role != 255) {
            e.ally  = ally_roles(my_role, role_i);
            e.enemy = !e.ally && (role_i != 255);
            e.role_conf = e.ally ? 1.0 : -1.0;
        } else if (known) {
            // 自己身份也未定（选将期/未分配）：仅自己视为友
            e.ally = (i == s.self_seat);
            e.role_conf = e.ally ? 0.5 : 0.0;
        } else {
            // ★未亮明：先验中性偏敌（-0.1），再用行为累积修正。
            double conf = -0.1;
            if (s.lord_seat >= 0 && my_role != 255) {
                // 打过主公 → 反贼倾向
                if (damage_count_of(damage_counts_, i, s.lord_seat) > 0) conf -= 0.8;
                // 打过我的同伴（已知身份者）→ 与我敌对
                for (int j = 0; j < n; ++j) {
                    if (j == i) continue;
                    const sgs::PlayerState& q = d.players[static_cast<std::size_t>(j)];
                    if (!q.role_revealed) continue;
                    const bool j_is_mine = ally_roles(my_role, static_cast<int>(q.role));
                    if (!j_is_mine) continue;
                    if (damage_count_of(damage_counts_, i, j) > 0) conf -= 0.6;
                }
                if (damage_count_of(damage_counts_, i, s.self_seat) > 0) conf -= 0.7;
                if (my_role == kRdRebel && conf < 0.0) conf = -conf * 0.8;   // 打我方的人对反贼是友
            }
            e.role_conf = conf;
            e.enemy = conf < -0.2;
            e.ally  = conf > 0.4;
        }

        const int hand = static_cast<int>(p.hand.size());
        const int eq   = equip_count(p);
        const int skills = static_cast<int>(p.granted_skills.size());
        e.threat = p.alive ? (static_cast<double>(p.hp) * 0.7 +
                              static_cast<double>(hand) * 0.8 +
                              static_cast<double>(eq) * 0.6 +
                              static_cast<double>(skills) * 0.3)
                           : 0.0;
        if (!p.alive) {
            e.value = 0.0;
        } else if (e.enemy) {
            // 击杀收益：残血目标收益更高（越接近击杀越优先）
            e.value = static_cast<double>(p.max_hp - p.hp + 1) * 0.8;
        } else if (e.ally) {
            e.value = static_cast<double>(p.hp) / static_cast<double>(p.max_hp > 0 ? p.max_hp : 1)
                      + static_cast<double>(hand) * 0.25;
        } else {
            e.value = 0.3;
        }
        // 濒死压力：友方残血
        if (e.ally && p.alive && p.hp <= 1) s.dying_pressure = true;
    }
    s.alive_count = alive;

    double adv = 0.0;
    for (int i = 0; i < n; ++i) {
        const SeatEstimate& e = s.seats[static_cast<std::size_t>(i)];
        if (e.ally) adv += e.value;
        else if (e.enemy) adv -= e.value;
    }
    s.side_advantage = adv;

    // 集火共识（9.5「杀目标」）：身份置信最高（最确定是敌）且血量最低者
    int focus = -1;
    double focus_score = -1e9;
    for (int i = 0; i < n; ++i) {
        const sgs::PlayerState& p = d.players[static_cast<std::size_t>(i)];
        if (!p.alive) continue;
        const SeatEstimate& e = s.seats[static_cast<std::size_t>(i)];
        if (!e.enemy) continue;
        const double sc = (-e.role_conf) * 2.0 - static_cast<double>(p.hp) * 0.5
                          + static_cast<double>(p.max_hp - p.hp) * 0.3;
        if (sc > focus_score) { focus_score = sc; focus = i; }
    }
    s.focus_target = focus;
    return s;
}

// ---------------- ② 策略权重层 ----------------

Weights AiDecider::tune_weights_(const Situation& s, const Profile& prof) {
    Weights w;
    for (int i = 0; i < kWeightCount; ++i) w.v[i] = weights_.w[i];
    // ★档位权重覆盖（有意设置时覆盖同名项，9.3 Profile 注释）
    //   ★B-8：同样改用 `weights_present[i]` 判定，与 AiWeights::present 同口径，
    //     使"档位显式把某项压成 0"成为可能（此前 `!= 0.0` 判定会把 0 当未设置）。
    for (int i = 0; i < kWeightCount; ++i) {
        if (prof.weights_present[i]) w.v[i] = prof.weights[i];
    }
    w.card_value = &weights_.card_value;

    const int iAtk = static_cast<int>(WeightKey::kAttack);
    const int iDef = static_cast<int>(WeightKey::kDefense);
    const int iAst = static_cast<int>(WeightKey::kAssist);
    const int iTmp = static_cast<int>(WeightKey::kTempo);

    // 身份策略（9.3 ②）：内奸控场（攻↓守↑援↓）、反贼斩首（攻↑）、主忠保核（守↑援↑）
    if (s.self_role == kRdSpy) {
        w.v[iAtk] *= 0.7;  w.v[iDef] *= 1.35; w.v[iAst] *= 0.5;
    } else if (s.self_role == kRdRebel) {
        w.v[iAtk] *= 1.25; w.v[iDef] *= 0.85;
    } else if (s.self_role == kRdLord) {
        w.v[iDef] *= 1.2;  w.v[iAst] *= 1.15;
    } else if (s.self_role == kRdLoyal) {
        w.v[iAst] *= 1.2;
    }
    // 局势：优势扩大进攻，劣势转守；濒死压力抬防御；残局抬节奏
    if (s.side_advantage > 1.5)       w.v[iAtk] *= 1.15;
    else if (s.side_advantage < -1.5) { w.v[iAtk] *= 0.85; w.v[iDef] *= 1.25; }
    if (s.dying_pressure)             w.v[iDef] *= 1.3;
    if (s.round_no > 8)               w.v[iTmp] *= 1.4;
    return w;
}

// ---------------- 工具 ----------------

double AiDecider::card_value_of_code_(const Weights& w, const std::string& code) const {
    if (w.card_value != nullptr) {
        const auto it = w.card_value->find(code);
        if (it != w.card_value->end()) return it->second;
    }
    const auto it2 = kDefaultCardValue.find(code);
    return (it2 == kDefaultCardValue.end()) ? 1.0 : it2->second;
}

double AiDecider::card_value_(const Weights& w, const CardSpec& sp) const {
    return card_value_of_code_(w, sp.code);
}

bool AiDecider::budget_exceeded_() const {
    if (std::chrono::steady_clock::now() < deadline_) return false;
    // ★超时：统计 +1 后立即抛（调用方必须 catch 并降级，见 tick_ai 骨架）
    const_cast<AiDecider*>(this)->stat_timeouts_ += 1;
    throw DecisionTimeout{};
}

// ---------------- ③ 动作枚举与评分层 ----------------

ScoredAction AiDecider::enumerate_and_score_(const Weights& w) {
    if (ask_ == nullptr || view_ == nullptr) return ScoredAction{};
    switch (ask_->ask_type) {
        case AskType::USE_CARD:
            return score_use_card_(w);
        case AskType::RESPOND_SHAN:
        case AskType::RESPOND_SHAN_DUAL:
        case AskType::RESPOND_SHA_FOR_DUEL:
        case AskType::RESPOND_TAO_SELF:
        case AskType::RESPOND_TAO_OTHER:
        case AskType::RESPOND_WUXIE:
        case AskType::RESPOND_GIVE:
            return score_respond_(w);
        case AskType::YES_NO:
        case AskType::USE_SKILL:
            return score_yes_no_(w);
        case AskType::DISCARD:
            return score_discard_(w);
        case AskType::CHOOSE_CARD:
        case AskType::CHOOSE_CARD_AND_TARGET:
        case AskType::CHOOSE_TARGET:
        case AskType::CHOOSE_OPTIONS:
        case AskType::PLAY_CARD_PINDIAN:
        case AskType::JUDGE_REPLACE:
            return score_choose_(w);
        default:
            return ScoredAction{};   // HERO_PICK 等：交给 pick_hero / 调用方
    }
}

// ---- USE_CARD：出牌阶段（含转化技分组）----
ScoredAction AiDecider::score_use_card_(const Weights& w) {
    const sgs::GameState& view = *view_;
    const sgs::AskContext& ask = *ask_;
    const int self = ask.decider_seat;
    sgs::Query q(*view_, eng_);

    ScoredAction best;
    // 候选 0：**不出牌**（结束出牌阶段）——保留手牌，作为基准分 0
    best.valid = true;
    best.score = 0.0;
    best.tag   = "pass";

    const int iAtk = static_cast<int>(WeightKey::kAttack);
    const int iDef = static_cast<int>(WeightKey::kDefense);
    const int iAst = static_cast<int>(WeightKey::kAssist);
    const int iEco = static_cast<int>(WeightKey::kEconomy);
    const int iRet = static_cast<int>(WeightKey::kCardRetention);
    const int iThr = static_cast<int>(WeightKey::kThreat);
    const int iSup = static_cast<int>(WeightKey::kEquipSuppress);
    const int iCnf = static_cast<int>(WeightKey::kRoleConfidence);
    const int iHp  = static_cast<int>(WeightKey::kHpDiff);
    const int iHand = static_cast<int>(WeightKey::kHandDiff);
    const int iTmp = static_cast<int>(WeightKey::kTempo);

    const std::size_t n = ask.option_cards.size();
    for (std::size_t i = 0; i < n; ++i) {
        if ((i & 3u) == 0u) budget_exceeded_();          // 每 4 个候选检查一次预算
        const CardId c = ask.option_cards[i];
        if (c.raw == 0) continue;
        const CardSpec* sp = sgs::card_spec(c);
        if (sp == nullptr) continue;
        const uint32_t gid = (i < ask.option_group_id.size())
                                 ? ask.option_group_id[i] : 0u;
        if (gid != 0 && i > 0 && ask.option_group_id[i - 1] == gid) continue;   // 组内非首项

        std::vector<CardId> group;
        group.push_back(c);
        if (gid != 0) {
            for (std::size_t j = i + 1; j < n; ++j) {
                const uint32_t gj = (j < ask.option_group_id.size())
                                        ? ask.option_group_id[j] : 0u;
                if (gj != gid) break;
                group.push_back(ask.option_cards[j]);
            }
        }
        const std::string skill = (i < ask.option_viewas_skill.size())
                                      ? ask.option_viewas_skill[i] : std::string();
        sgs::UseSpec u;
        u.card = group.front();
        u.type = (!skill.empty() && i < ask.option_as_type.size())
                     ? static_cast<CardType>(ask.option_as_type[i]) : sp->type;
        u.name = (!skill.empty() && i < ask.option_as_name.size())
                     ? ask.option_as_name[i] : sp->name;
        // ★必须先 can_use（判次数/阶段），再取 legal_targets（判距离/合法性）
        if (!q.can_use(self, u)) continue;
        std::vector<int> targets = q.legal_targets(self, u);
        // ★S6 二轮精审修复：【桃】的官方目标是"**包括你在内**的一名已受伤的角色"，
        //   但 Query::legal_targets 的候选范围由 IModeRules 给出（默认 = "所有其他
        //   存活角色"，**排除自己**），故自己**永远不在**候选里。
        //   修复前：AI 残血时想自救只能落到下面的 `targets.push_back(self)` 兜底，
        //   而兜底分支又不回传目标 → 引擎结算 targets 为空 → **桃被消耗、无人回血**
        //   （不报错、不崩溃、黑盒端到端完全看不出来，只表现为"AI 更容易死"）。
        if (u.type == CardType::BASIC &&
            u.name == static_cast<uint8_t>(sgs::BasicName::TAO)) {
            if (q.is_legal_target(self, u, self)) targets.push_back(self);
        }
        // ★S6 测试反馈修复（千局压测 rejected 3.4%~7.4%）：
        //   修复前无条件 `targets.push_back(self)` 并**回传**该目标，而引擎
        //   `Query::is_legal_target` 对锦囊走 `base_ok = (tgt != src)` ——
        //   【无中生有】这类"目标=自己"的自身类锦囊因此被判**目标非法**，
        //   整条 Answer 被 `submit_answer` 拒绝（rejected）。
        //   （引擎侧其实有 `must_include_self` 会把目标覆盖为使用者，
        //     所以正确做法是**不回传目标**，让引擎自己覆盖。）
        //   ★该缺陷为既有问题：原判断 `t != self || TRICK_INSTANT` 对
        //     TRICK_INSTANT 同样会回传 self，只是此前没有千局压测暴露它。
        bool no_target = false;
        if (targets.empty()) {
            // 【桃】没有任何受伤角色（含自己）→ 打出即浪费，直接不选这张牌
            if (u.type == CardType::BASIC &&
                u.name == static_cast<uint8_t>(sgs::BasicName::TAO)) continue;
            targets.push_back(self);      // 自身类锦囊：仅用于评分，不回传
            no_target = true;
        }

        for (int t : targets) {
            double sc = 0.0;
            std::string tag = "use:";
            tag += sp->code;
            const bool tgt_is_self = (t == self);
            const SeatEstimate* te = (t >= 0 && t < static_cast<int>(sit_.seats.size()))
                                         ? &sit_.seats[static_cast<std::size_t>(t)] : nullptr;
            const double conf = (te != nullptr) ? te->role_conf : 0.0;

            if (u.type == CardType::BASIC && u.name == static_cast<uint8_t>(sgs::BasicName::SHA)) {
                if (te != nullptr && te->enemy) {
                    sc = (1.0 + static_cast<double>(te->threat) * 0.15 * w.v[iThr]) * w.v[iAtk]
                         + (0.8 * -conf) * w.v[iCnf];
                    if (t == sit_.focus_target) sc += 0.8;                 // 集火共识（9.5）
                    // ★残局策略「反贼斩首：直扑主公」（9.5）：
                    //   ★S6 二轮精审补齐——修复前反贼只有 attack×1.25 的通用加成，
                    //     对主公与对其他敌人一视同仁，方案书明列的"斩首"未落地。
                    if (sit_.self_role == kRdRebel && t == sit_.lord_seat) sc += 0.6;
                    if (q.distance(self, t) <= 1) sc += 0.2;               // 距离近
                    // ★S6 四轮精审补齐（A-3）：9.5 第三项「技能联动」。
                    //   反伤类目标（刚烈/反馈）下调、高价值敌方目标（闭月/集智/
                    //   奸雄等可滚雪球的技能）上调，按技能 id 判定（见 helper 注释）。
                    sc += target_skill_synergy(view, t);
                    // ★S6 四轮精审补齐（A-4）：9.3 ② / 9.5「内奸：控场、平衡、
                    //   **残局转攻主公**」。此前内奸只有 tune_weights_ 里的通用权重
                    //   （atk×0.7 / def×1.35 / ast×0.5），**无任何残局行为项**——
                    //   内奸会"控场控到输"。内奸的唯一胜利条件是"最后与主公单挑"，
                    //   残局转攻是三国杀 AI 的标准策略，缺失即策略不完整。
                    //   判据：己方（内奸）与敌方总数 ≤ 2 时视为主公—内奸残局。
                    if (sit_.self_role == kRdSpy && t == sit_.lord_seat &&
                        sit_.alive_count <= 2) sc += 2.0;
                    // ★S6 四轮精审补齐（A-6）：9.5「主忠保核」——
                    //   己方核心（主公/残血友方）受到威胁时，优先清除**威胁源**。
                    //   此前只在 tune_weights_ 有通用 def/ast 加成，无具体行为项
                    //   （对比反贼斩首有具体 +0.6，形成不对称）。
                    if ((sit_.self_role == kRdLord || sit_.self_role == kRdLoyal) &&
                        sit_.dying_pressure && te->threat > 0.0) sc += 0.5;
                } else if (te != nullptr && te->ally && !tgt_is_self) {
                    sc = -3.0;                                             // 不打友方
                } else {
                    sc = 0.2;
                }
            } else if (u.type == CardType::BASIC &&
                       u.name == static_cast<uint8_t>(sgs::BasicName::TAO)) {
                const sgs::PlayerState* tp = view.player(t);
                const bool need = (tp != nullptr && tp->hp < tp->max_hp);
                if (need && te != nullptr && te->ally) {
                    sc = (1.0 + te->value * w.v[static_cast<int>(WeightKey::kAllyValue)]) * w.v[iAst];
                    if (tp->hp <= 1) sc += 1.5 * w.v[iDef];                // 濒死抢救
                } else if (need && te != nullptr && te->enemy) {
                    sc = -2.0;
                } else {
                    sc = 0.1;
                }
            } else if (u.type == CardType::TRICK_INSTANT) {
                switch (static_cast<sgs::TrickName>(u.name)) {
                    case sgs::TrickName::NANMAN:
                    case sgs::TrickName::WANJIAN: {
                        // ★AOE（9.5）：Σ(敌方受效×敌威胁) − Σ(友方受效×友价值×残血致死系数)
                        double gain = 0.0;
                        for (int k = 0; k < static_cast<int>(sit_.seats.size()); ++k) {
                            const sgs::PlayerState& p =
                                view.data_.players[static_cast<std::size_t>(k)];
                            if (!p.alive || k == self) continue;
                            const SeatEstimate& ek = sit_.seats[static_cast<std::size_t>(k)];
                            const double eff = 0.7;      // 目标有响应牌的概率折扣
                            if (ek.enemy) gain += eff * (1.0 + ek.threat * 0.12 * w.v[iThr]) * w.v[iAtk];
                            else if (ek.ally) {
                                double lethal = (p.hp <= 1) ? 3.0 : (p.hp == 2 ? 1.5 : 1.0);
                                gain -= eff * ek.value * lethal * w.v[static_cast<int>(WeightKey::kAllyValue)];
                            }
                        }
                        // 【奸雄】收牌下调（曹操在场时 AOE 收益降低）
                        for (int k = 0; k < static_cast<int>(sit_.seats.size()); ++k) {
                            const sgs::PlayerState& p =
                                view.data_.players[static_cast<std::size_t>(k)];
                            if (p.alive && p.hero_id().rfind("caocao", 0) == 0) gain -= 0.5;
                        }
                        sc = gain;
                        break;
                    }
                    case sgs::TrickName::TAOYUAN: {
                        // ★桃园（9.5）：Σ(友方回血×友价值) − Σ(敌方回血×敌威胁)
                        double gain = 0.0;
                        for (int k = 0; k < static_cast<int>(sit_.seats.size()); ++k) {
                            const sgs::PlayerState& p =
                                view.data_.players[static_cast<std::size_t>(k)];
                            if (!p.alive) continue;
                            const SeatEstimate& ek = sit_.seats[static_cast<std::size_t>(k)];
                            const double heal = (p.hp < p.max_hp) ? 1.0 : 0.0;
                            if (ek.ally) gain += heal * ek.value * w.v[iAst];
                            else if (ek.enemy) gain -= heal * (1.0 + ek.threat * 0.1) * w.v[iAtk];
                        }
                        sc = gain;
                        break;
                    }
                    case sgs::TrickName::GUOHE: {
                        // ★过河拆桥（9.5）：判定区（解队友乐）> 威胁武器 > 关键防具 > 手牌大户
                        const sgs::PlayerState* tp = view.player(t);
                        if (tp == nullptr) { sc = 0.0; break; }
                        if (te != nullptr && te->ally) {
                            sc = tp->judge_area.empty() ? -0.5 : 1.2 * w.v[iAst];   // 解队友判定区
                        } else if (te != nullptr && te->enemy) {
                            sc = (0.5 + static_cast<double>(equip_count(*tp)) * 0.4) * w.v[iSup]
                                 + static_cast<double>(tp->hand.size()) * 0.05;
                        } else {
                            sc = 0.2;
                        }
                        break;
                    }
                    case sgs::TrickName::SHUNSHOU: {
                        // ★顺手牵羊（9.5）：装备区（确定收益）> 手牌期望
                        const sgs::PlayerState* tp = view.player(t);
                        if (tp == nullptr) { sc = 0.0; break; }
                        if (te != nullptr && te->enemy) {
                            sc = equip_count(*tp) > 0 ? 1.3 * w.v[iSup] : 0.6 * w.v[iEco];
                        } else if (te != nullptr && te->ally) {
                            sc = -0.8;                                       // 不牵友方
                        } else {
                            sc = 0.2;
                        }
                        break;
                    }
                    case sgs::TrickName::WUZHONG:
                        sc = 1.6 * w.v[iEco];
                        break;
                    case sgs::TrickName::WUGU:
                        sc = (0.6 + static_cast<double>(sit_.alive_count) * 0.05) * w.v[iEco];
                        break;
                    case sgs::TrickName::JIEDAO: {
                        const sgs::PlayerState* tp = view.player(t);
                        if (tp != nullptr && !tp->equip_slots[0].empty()) {
                            sc = 0.9 * w.v[iSup];      // 敌武器 → 借刀/收武器
                        } else {
                            sc = 0.2;
                        }
                        break;
                    }
                    case sgs::TrickName::LEBUSISHU:
                        sc = (te != nullptr && te->enemy) ? 1.2 * w.v[iAtk]
                                                          : ((te != nullptr && te->ally) ? -2.0 : 0.1);
                        break;
                    case sgs::TrickName::SHANDIAN:
                        sc = -0.3;                     // 闪电随机反噬，不优先
                        break;
                    default:
                        sc = 0.3;
                        break;
                }
            } else if (u.type == CardType::TRICK_DELAYED) {
                sc = (te != nullptr && te->enemy) ? 1.0 * w.v[iAtk] : -1.5;
            } else {
                // 装备牌：提升自身能力（经济/进攻/防御）
                const double ev = card_value_of_code_(w, sp->code);
                sc = ev * 0.5 * w.v[iEco];
                if (sp->type == CardType::EQUIP_WEAPON) sc += 0.4 * w.v[iAtk];
                if (sp->type == CardType::EQUIP_ARMOR)  sc += 0.3 * w.v[iDef];
            }

            // ★手牌差收益（9.3 评分函数核心要素之一）：
            //   ★S6 二轮精审修复：修复前 `hand_diff` 权重在 ai_weights.json 里配了 0.6，
            //     但**全代码零读取** —— 方案书 9.3 明列"血量差、手牌差、装备压制、
            //     目标身份置信度、牌价值表"五项核心要素，实际只实现了四项。
            //     此处按"该动作带来的**双方手牌净增量**"计入（顺手/无中/五谷 = 我方增，
            //     过河拆桥 = 对方减，按半额计）。
            if (u.type == CardType::TRICK_INSTANT) {
                switch (static_cast<sgs::TrickName>(u.name)) {
                    case sgs::TrickName::WUZHONG:  sc += 2.0 * w.v[iHand]; break;   // 摸 2
                    case sgs::TrickName::WUGU:     sc += 1.0 * w.v[iHand]; break;   // 拿 1
                    case sgs::TrickName::SHUNSHOU: sc += 1.0 * w.v[iHand]; break;   // 我得 1
                    case sgs::TrickName::GUOHE:    sc += 0.5 * w.v[iHand]; break;   // 对手失 1
                    default: break;
                }
            }
            // 资源保留惩罚（打出高价值牌的代价）
            //   ★节奏（9.3 ②"残局抬节奏"）：残局降低保留惩罚，更愿意把手牌打出去。
            //     修复前 `tempo` 权重同样只被 tune_weights_ 乘算、**从未参与评分**，
            //     等于配了不生效（与 hand_diff 同类问题）。
            const double tempo_keep = (sit_.round_no > 8) ? (1.0 - w.v[iTmp] * 0.3) : 1.0;
            sc -= card_value_(w, *sp) * w.v[iRet] * 0.35 * tempo_keep;
            // 血量差项（9.3 评分要素）
            if (te != nullptr && te->enemy) sc += 0.2 * w.v[iHp];

            // ★是否回传目标：**一律以引擎 `Query::is_legal_target` 的裁决为准**。
            //   不再按牌种枚举（此前先按 `t != self || TRICK_INSTANT`、后按
            //   `!is_equip` 枚举装备类型，两种写法都漏了自身类锦囊）。
            //   交给引擎裁决后三种情形一次性正确：
            //     ①【桃】自救 → 合法（hp < max_hp）→ 回传自己 ✓
            //     ②【无中生有】兜底 self → 非法（锦囊 tgt != src）→ 不回传，
            //        由引擎 `must_include_self` 覆盖为目标=使用者 ✓
            //     ③ 装备 → 非法（tgt != src）→ 不回传 ✓
            //   ★不回传非法目标是关键：引擎会对 chosen_targets 逐个做
            //     is_legal_target 校验，任一非法即**整条 Answer 被拒**（rejected）。
            if (sc > best.score) {
                AnswerPayload a;
                a.chosen_cards = group;
                // ★语义 id（8.10 硬约束②）：目标一律用 target_seat
                if (!no_target && q.is_legal_target(self, u, t))
                    a.chosen_targets.push_back(t);
                if (!skill.empty()) a.chosen_skill = skill;
                best.ans = a;
                best.score = sc;
                best.tag = tag + "->" + std::to_string(t);
                best.valid = true;
            }
        }
    }
    return best;
}

// ---- 响应类 ----
ScoredAction AiDecider::score_respond_(const Weights& w) {
    const sgs::GameState& view = *view_;
    const sgs::AskContext& ask = *ask_;
    const int self = ask.decider_seat;
    const sgs::PlayerState* me = view.player(self);
    if (me == nullptr) return ScoredAction{};

    const int iDef = static_cast<int>(WeightKey::kDefense);
    const int iAtk = static_cast<int>(WeightKey::kAttack);
    const int iRet = static_cast<int>(WeightKey::kCardRetention);
    const int iAst = static_cast<int>(WeightKey::kAssist);
    const int iAlv = static_cast<int>(WeightKey::kAllyValue);

    ScoredAction best;
    best.valid = true;             // 默认"不响应"（空 Answer，分数 0）

    // 发起者身份（actor_seat）：决定这次响应是"抵御敌人"还是"配合友方"
    const SeatEstimate* ae = (ask.actor_seat >= 0 &&
                              ask.actor_seat < static_cast<int>(sit_.seats.size()))
                                 ? &sit_.seats[static_cast<std::size_t>(ask.actor_seat)] : nullptr;

    switch (ask.ask_type) {
        case AskType::RESPOND_SHAN:
        case AskType::RESPOND_SHAN_DUAL: {
            // 出【闪】：收益 = 避免 1 点伤害（残血时更高）；代价 = 消耗手牌
            const int need = (ask.min_choose > 1) ? ask.min_choose : 1;
            std::vector<CardId> got;
            for (const auto& c : ask.option_cards) {
                const CardSpec* sp = sgs::card_spec(c);
                if (sp == nullptr) continue;
                if (sp->type == CardType::BASIC &&
                    sp->name == static_cast<uint8_t>(sgs::BasicName::SHAN)) {
                    got.push_back(c);
                    if (static_cast<int>(got.size()) >= need) break;
                }
            }
            // ★S6 四轮精审修复（A-2 / B-6）：实体【闪】不足时，选**转化【闪】**
            //   （【倾国】黑色手牌当闪 / 【龙胆】【杀】当闪）。
            //   修复前无条件 `got.push_back(ask.option_cards[0])` —— **既不核对牌种、
            //   也不核对是否真是转化闪**，会回传一张"响应窗口根本不收"的牌
            //   → 引擎走"响应失败/非法"分支 → rejected（与 trustee.cpp 已修的
            //   同类问题同型，那里注释写明"回错牌种会让引擎走响应失败分支"）。
            //   ★核对口径与 trustee.cpp::pick_respond_basic 一致：按
            //     option_viewas_skill[i] 查 ViewAsDef，确认 as_type=BASIC 且
            //     as_name=SHAN 且为单牌转化，才回传牌 + chosen_skill。
            if (static_cast<int>(got.size()) < need) {
                std::string shan_skill;
                CardId shan_card{};
                for (std::size_t i = 0; i < ask.option_cards.size(); ++i) {
                    if (i >= ask.option_viewas_skill.size()) break;
                    const std::string& sk = ask.option_viewas_skill[i];
                    if (sk.empty()) continue;
                    const sgs::ViewAsDef* vd = sgs::viewas_by_id(sk);
                    if (vd == nullptr) continue;
                    if (vd->as_type != CardType::BASIC ||
                        vd->as_name != static_cast<uint8_t>(sgs::BasicName::SHAN)) continue;
                    if (vd->need_cards > 1) continue;          // 多牌转化不适用
                    shan_card = ask.option_cards[i];
                    shan_skill = sk;
                    break;
                }
                if (shan_card.raw == 0) return best;           // 无转化闪 → 放弃（合法）
                got.push_back(shan_card);
                const double hp_factor = (me->hp <= 1) ? 3.0 : (me->hp == 2 ? 1.4 : 1.0);
                const double gain = hp_factor * w.v[iDef] + 0.5;
                const double cost = card_value_of_code_(w, "SHAN") * w.v[iRet] * 0.2;
                if (gain > cost) {
                    best.ans.chosen_cards = got;
                    best.ans.chosen_skill = shan_skill;
                    best.score = gain - cost;
                    best.tag = "respond:shan(viewas)";
                }
                return best;
            }
            if (static_cast<int>(got.size()) < need) return best;     // 没闪可出
            const double hp_factor = (me->hp <= 1) ? 3.0 : (me->hp == 2 ? 1.4 : 1.0);
            const double gain = hp_factor * w.v[iDef] + 0.5;
            const double cost = card_value_of_code_(w, "SHAN") * w.v[iRet] * 0.2;
            best.ans.chosen_cards = got;
            best.score = gain - cost;
            best.tag = "respond:shan";
            return best;
        }
        case AskType::RESPOND_SHA_FOR_DUEL: {
            // 【决斗】出【杀】：手牌充裕或对方残血才继续拼
            std::vector<CardId> got;
            std::string sha_skill;
            for (const auto& c : ask.option_cards) {
                const CardSpec* sp = sgs::card_spec(c);
                if (sp == nullptr) continue;
                if (sp->type == CardType::BASIC &&
                    sp->name == static_cast<uint8_t>(sgs::BasicName::SHA)) { got.push_back(c); break; }
            }
            if (got.empty()) {
                // ★S6 四轮精审修复（A-2 配套）：与 RESPOND_SHAN 同口径，
                //   实体【杀】不足时选**转化【杀】**（【武圣】红牌当杀 /
                //   【龙胆】【闪】当杀），核对后才回传 chosen_skill。
                for (std::size_t i = 0; i < ask.option_cards.size(); ++i) {
                    if (i >= ask.option_viewas_skill.size()) break;
                    const std::string& sk = ask.option_viewas_skill[i];
                    if (sk.empty()) continue;
                    const sgs::ViewAsDef* vd = sgs::viewas_by_id(sk);
                    if (vd == nullptr) continue;
                    if (vd->as_type != CardType::BASIC ||
                        vd->as_name != static_cast<uint8_t>(sgs::BasicName::SHA)) continue;
                    if (vd->need_cards > 1) continue;
                    got.push_back(ask.option_cards[i]);
                    sha_skill = sk;
                    break;
                }
            }
            if (got.empty()) return best;
            const int sha_left = [&] {
                int n = 0;
                for (const auto& c : me->hand) {
                    const CardSpec* sp = sgs::card_spec(c);
                    if (sp != nullptr && sp->type == CardType::BASIC &&
                        sp->name == static_cast<uint8_t>(sgs::BasicName::SHA)) ++n;
                }
                return n;
            }();
            const double gain = (ae != nullptr && ae->enemy ? 1.1 : 0.4) * w.v[iAtk]
                                + (me->hp > 2 ? 0.3 : -0.2);
            const double cost = card_value_of_code_(w, "SHA") * w.v[iRet]
                                * (sha_left <= 1 ? 0.8 : 0.25);
            if (gain > cost) {
                best.ans.chosen_cards = got;
                if (!sha_skill.empty()) best.ans.chosen_skill = sha_skill;
                best.score = gain - cost;
                best.tag = "respond:duel_sha";
            }
            return best;
        }
        case AskType::RESPOND_TAO_SELF:
        case AskType::RESPOND_TAO_OTHER: {
            // 求桃：自己必救；他人按友敌价值判定（友救、敌不救）
            //
            // ★S6 四轮精审修复（A-1）：pve 档此前**用不出转化桃**（【急救】红牌当桃）。
            //   原判据只认 `ask.option_viewas_skill[i]` 非空，而引擎构造求桃 Ask 时
            //   （engine.cpp：dying_peach_options() → push_ask）**只填 option_cards、
            //   从不填 option_viewas_skill**，view_for() 又把它 resize 成等长空串
            //   → 该条件恒 false。后果：pve 档手里无实体【桃】时**放弃救人**，
            //   而 trustee 档（trustee.cpp::viewas_skill_for_tao 按 skill_db 自查）
            //   **却能救** —— 出现"档位越高越弱"的倒挂。
            //   修复：引擎未显式下发转化技时，**回退到按 sgs::view_as_defs() 自查**，
            //   与 trustee 档完全同口径（同一份判据、同一份结果）。
            // ★自查判据与 trustee.cpp::viewas_skill_for_tao 逐条对齐：
            //   实体桃不算转化 / 归属判定含装备型（from_equip）/ 只看单牌转化
            //   （need_cards > 1 的【丈八】类不参与求桃）/ 过 card_test。
            auto tao_skill_of = [&](const CardSpec& sp) -> std::string {
                const sgs::PlayerState* pp = view.player(ask.decider_seat);
                if (pp == nullptr) return std::string();
                if (sp.type == CardType::BASIC &&
                    sp.name == static_cast<uint8_t>(sgs::BasicName::TAO)) return std::string();
                for (const auto& vd : sgs::view_as_defs()) {
                    if (vd.as_type != CardType::BASIC ||
                        vd.as_name != static_cast<uint8_t>(sgs::BasicName::TAO)) continue;
                    const bool owned = vd.from_equip
                        ? sgs::has_equip_code(view.data_, ask.decider_seat, vd.owner_hero)
                        : (pp->hero_id() == vd.owner_hero || vd.owner_hero == "*");
                    if (!owned) continue;
                    if (vd.need_cards > 1) continue;
                    if (vd.card_test && !vd.card_test(sp)) continue;
                    return vd.id;
                }
                return std::string();
            };
            std::vector<CardId> got;
            std::string tao_skill;
            for (std::size_t i = 0; i < ask.option_cards.size(); ++i) {
                const CardSpec* sp = sgs::card_spec(ask.option_cards[i]);
                if (sp == nullptr) continue;
                if (sp->type == CardType::BASIC &&
                    sp->name == static_cast<uint8_t>(sgs::BasicName::TAO)) {
                    got.push_back(ask.option_cards[i]);
                    break;
                }
                // ① 引擎显式下发了转化技 → 直接用（未来引擎补齐 option_viewas_skill 后走此路）
                if (i < ask.option_viewas_skill.size() &&
                    !ask.option_viewas_skill[i].empty()) {
                    // 【急救】等转化桃：必须回传 chosen_skill（S5.5 P1-2）
                    const sgs::ViewAsDef* vd = sgs::viewas_by_id(ask.option_viewas_skill[i]);
                    if (vd != nullptr && vd->as_type == CardType::BASIC &&
                        vd->as_name == static_cast<uint8_t>(sgs::BasicName::TAO)) {
                        got.push_back(ask.option_cards[i]);
                        tao_skill = ask.option_viewas_skill[i];
                        break;
                    }
                }
                // ② 引擎未下发（求桃窗口现状）→ 按 skill_db 自查（★A-1 修复点）
                const std::string sk = tao_skill_of(*sp);
                if (!sk.empty()) {
                    got.push_back(ask.option_cards[i]);
                    tao_skill = sk;
                    break;
                }
            }
            if (got.empty()) return best;
            if (ask.ask_type == AskType::RESPOND_TAO_SELF) {
                best.ans.chosen_cards = got;
                if (!tao_skill.empty()) best.ans.chosen_skill = tao_skill;
                best.score = 5.0 * w.v[iDef];
                best.tag = "respond:tao_self";
                return best;
            }
            const SeatEstimate* te = (ask.actor_seat >= 0 &&
                                      ask.actor_seat < static_cast<int>(sit_.seats.size()))
                                         ? &sit_.seats[static_cast<std::size_t>(ask.actor_seat)] : nullptr;
            if (te != nullptr && te->ally) {
                best.ans.chosen_cards = got;
                if (!tao_skill.empty()) best.ans.chosen_skill = tao_skill;
                best.score = (2.0 + te->value * w.v[iAlv]) * w.v[iAst];
                best.tag = "respond:tao_ally";
            }
            return best;
        }
        case AskType::RESPOND_WUXIE: {
            // ★【无懈可击】响应：
            //   pve 档（本分支）—— 按敌友判定：发起者为敌 → 抵消其锦囊；
            //     发起者为友 → 不打（避免浪费关键牌）。
            //   trustee 档 —— **不走本分支**，走保守档 trustee_answer()，其
            //     RESPOND_WUXIE 是"手上有无懈就打"（S5 简版语义，不判敌友）。
            //   ★S6 精审修正：此处原注释写成"trustee 档永不出无懈"，与实现**相反**
            //     （S6 的 trustee profile 桥接回 src/game/trustee.cpp，那里会打）。
            //     9.7 第 6 条"两档行为差异"的真正可测点是**是否发动主动技**
            //     （YES_NO / USE_SKILL 一律答否），无懈的敌友判断属 pve 档增强。
            CardId wuxie{};
            for (const auto& c : ask.option_cards) {
                const CardSpec* sp = sgs::card_spec(c);
                if (sp == nullptr) continue;
                if (sp->type == CardType::TRICK_INSTANT &&
                    sp->name == static_cast<uint8_t>(sgs::TrickName::WUXIE)) { wuxie = c; break; }
            }
            if (wuxie.raw == 0) return best;
            const bool from_enemy = (ae == nullptr) ? false : ae->enemy;
            const bool from_ally  = (ae == nullptr) ? false : ae->ally;
            const double gain = from_enemy ? 1.4 * w.v[iDef] : (from_ally ? -1.2 : 0.2);
            const double cost = card_value_of_code_(w, "WUXIE") * w.v[iRet] * 0.3;
            if (gain > cost) {
                best.ans.chosen_cards.push_back(wuxie);
                best.score = gain - cost;
                best.tag = "respond:wuxie";
            }
            return best;
        }
        case AskType::RESPOND_GIVE: {
            // 【仁德】给牌：按配合库 prefer 选牌，否则给价值最低的牌（保留关键牌）
            if (ask.option_cards.empty()) return best;
            const std::vector<std::string> prefers = coop_prefers_(ask.prompt);
            std::size_t pick = 0;
            double pick_score = -1e9;
            for (std::size_t i = 0; i < ask.option_cards.size(); ++i) {
                const CardSpec* sp = sgs::card_spec(ask.option_cards[i]);
                if (sp == nullptr) continue;
                double sc = -card_value_(w, *sp);                 // 价值越低越适合给出
                for (const auto& pf : prefers) sc += coop_prefer_bonus_(pf, *sp);
                if (sc > pick_score) { pick_score = sc; pick = i; }
            }
            best.ans.chosen_cards.push_back(ask.option_cards[pick]);
            best.score = 1.0;
            best.tag = "respond:give";
            return best;
        }
        default:
            return best;
    }
}

// ---- YES_NO / USE_SKILL：是否发动技能 ----
ScoredAction AiDecider::score_yes_no_(const Weights& w) {
    const sgs::AskContext& ask = *ask_;
    ScoredAction best;
    best.valid = true;                                  // 默认"不发动"（分数 0）
    const int iAst = static_cast<int>(WeightKey::kAssist);
    const int iDef = static_cast<int>(WeightKey::kDefense);

    if (ask.ask_type == AskType::USE_SKILL) {
        if (ask.option_skill_ids.empty()) return best;
        // 选倾向最高的主动技
        std::size_t pick = 0;
        double bs = -1e9;
        for (std::size_t i = 0; i < ask.option_skill_ids.size(); ++i) {
            const double sc = skill_bias(ask.option_skill_ids[i]);
            if (sc > bs) { bs = sc; pick = i; }
        }
        if (bs <= 0.0) return best;
        best.ans.chosen_indices.push_back(static_cast<uint32_t>(pick));
        best.score = bs * w.v[iAst];
        best.tag = "skill:" + ask.option_skill_ids[pick];
        return best;
    }

    // YES_NO（触发技"是否发动" / 主公技代打）：按 prompt 取先验倾向
    const std::string key = ask.prompt.empty() ? std::string("") : ask.prompt;
    double bias = skill_bias(key);
    // 濒死压力大 → 治疗/辅助类技能倾向提升
    if (sit_.dying_pressure && (key == "qingnang" || key == "jieyin" || key == "rende")) bias += 0.5;
    // 主公技代打：友军有冗余牌时才代打（简化：身份已知为友则倾向 +0.3）
    if (ask.actor_seat >= 0 && ask.actor_seat < static_cast<int>(sit_.seats.size()) &&
        sit_.seats[static_cast<std::size_t>(ask.actor_seat)].ally) bias += 0.3;
    if (bias <= 0.0) return best;
    best.ans.chosen_indices.push_back(0);               // YES_NO 的 [0]=是（唯一允许的下标语义）
    best.score = bias * (sit_.dying_pressure ? w.v[iDef] : w.v[iAst]);
    best.tag = "yesno:" + key;
    return best;
}

// ---- CHOOSE_*：二次询问（五谷/过河/顺手/借刀/技能选目标等）----
ScoredAction AiDecider::score_choose_(const Weights& w) {
    const sgs::GameState& view = *view_;
    const sgs::AskContext& ask = *ask_;
    ScoredAction best;
    best.valid = true;

    const int iEco = static_cast<int>(WeightKey::kEconomy);
    const int iSup = static_cast<int>(WeightKey::kEquipSuppress);
    const int iAst = static_cast<int>(WeightKey::kAssist);
    const int iThr = static_cast<int>(WeightKey::kThreat);

    switch (ask.ask_type) {
        case AskType::CHOOSE_CARD:
        case AskType::CHOOSE_CARD_AND_TARGET: {
            const int need = (ask.min_choose > 0) ? ask.min_choose : 1;
            const std::vector<std::string> prefers = coop_prefers_(ask.prompt);
            struct Item { CardId id; double sc; };
            std::vector<Item> items;
            for (const auto& c : ask.option_cards) {
                const CardSpec* sp = sgs::card_spec(c);
                if (sp == nullptr || c.raw == 0) continue;
                double sc = 0.0;
                if (ask.prompt == "wugu") {
                    sc = card_value_(w, *sp) * w.v[iEco];             // 五谷：拿价值最高的
                } else if (ask.prompt == "guohe") {
                    // ★9.5「过河拆桥优先级：判定区（解队友乐）> 威胁武器 > 关键防具 > 手牌大户」
                    //   ★S6 精审修复：修复前**不区分牌的归属者**，统一给
                    //     TRICK_DELAYED（判定区）0.4 分（最低）、WEAPON 2.2 分（最高）。
                    //     于是"拆有【乐不思蜀】的队友"时会去拆他的**武器**而不是乐
                    //     ——与方案书第一条完全相反，且违反玩家直觉。
                    //     根因：二次询问的 AskContext 未携带归属者（actor_seat 恒 -1），
                    //     已在 trick.cpp 补齐 `ac.actor_seat = ctx.target_seat`。
                    const bool owner_is_ally =
                        (ask.actor_seat >= 0 && ask.actor_seat < static_cast<int>(sit_.seats.size()))
                            ? sit_.seats[static_cast<std::size_t>(ask.actor_seat)].ally : false;
                    if (owner_is_ally) {
                        // 拆队友只能是为了"解队友的判定区"（乐/闪电）——其余一律不拆
                        sc = (sp->type == CardType::TRICK_DELAYED) ? 3.0 * w.v[iAst] : -2.0;
                    } else {
                        // 拆敌人：威胁武器 > 关键防具 > 马 > 手牌
                        if (sp->type == CardType::EQUIP_WEAPON) sc = 2.2 * w.v[iSup];
                        else if (sp->type == CardType::EQUIP_ARMOR) sc = 1.8 * w.v[iSup];
                        else if (sp->type == CardType::EQUIP_HORSE_MINUS ||
                                 sp->type == CardType::EQUIP_HORSE_PLUS) sc = 1.2;
                        else if (sp->type == CardType::TRICK_DELAYED) sc = -1.0;  // 帮敌人解乐，不做
                        else sc = 0.6;                                            // 手牌
                    }
                } else if (ask.prompt == "shunshou") {
                    // 9.5：装备区（确定收益）> 手牌期望
                    sc = (sp->type == CardType::EQUIP_WEAPON || sp->type == CardType::EQUIP_ARMOR)
                             ? 2.0 * w.v[iSup] : 0.7;
                } else if (ask.prompt == "guicai" || ask.ask_type == AskType::JUDGE_REPLACE) {
                    // 【鬼才】改判：用点数最小的手牌（保留大牌拼点/输出）
                    sc = -static_cast<double>(sp->rank);
                } else if (ask.ask_type == AskType::PLAY_CARD_PINDIAN) {
                    // 拼点：出点数最大的牌
                    sc = static_cast<double>(sp->rank);
                } else if (is_give_prompt(ask.prompt)) {
                    // ★给牌类：**价值越低越适合给出**（与"拿牌"方向相反）。
                    //   修复前默认取 card_value 最高者 —— 等于把【桃】【无懈】送人。
                    sc = -card_value_(w, *sp);
                } else if (is_discard_prompt(ask.prompt)) {
                    // ★弃牌类：**价值越低越适合弃掉**（换牌收益最大化）。
                    sc = -card_value_(w, *sp);
                } else {
                    sc = card_value_(w, *sp);
                }
                // ★配合库 prefer 加成（与 RESPOND_GIVE 共用同一实现，避免两处漂移）
                for (const auto& pf : prefers) sc += coop_prefer_bonus_(pf, *sp);
                items.push_back(Item{c, sc});
            }
            std::stable_sort(items.begin(), items.end(),
                             [](const Item& a, const Item& b) { return a.sc > b.sc; });
            const int take = std::min<int>(need, static_cast<int>(items.size()));
            for (int i = 0; i < take; ++i) best.ans.chosen_cards.push_back(items[static_cast<std::size_t>(i)].id);
            if (!items.empty()) best.score = items.front().sc;
            // 目标：友方选价值最高、敌方选威胁最高
            if (ask.ask_type == AskType::CHOOSE_CARD_AND_TARGET && !ask.option_targets.empty()) {
                int pick = ask.option_targets.front();
                double ps = -1e9;
                const bool give = is_give_prompt(ask.prompt);
                // ★配合库定向（9.4「刘备+孙尚香」等）：when=ally_has:<hero_id> 命中时，
                //   该武将作为给牌目标额外加分（9.4 表格的"给**孙尚香**"那半句）。
                const std::string want_hero = give ? coop_ally_hero_(ask.prompt) : std::string();
                // ★A-5：配合库的目标型 prefer（只对**当前 prompt** 生效的规则）
                const std::vector<std::string> tprefers = coop_prefers_(ask.prompt);
                for (int t : ask.option_targets) {
                    if (t < 0 || t >= static_cast<int>(sit_.seats.size())) continue;
                    const SeatEstimate& e = sit_.seats[static_cast<std::size_t>(t)];
                    double sc = 0.0;
                    if (give) {
                        // ★给牌类：敌方一律重罚（修复前 e.threat>0 会把牌送给敌人）
                        if (!e.ally) {
                            sc = -5.0;
                        } else {
                            // ★A-5：先按配合库 prefer 解释（9.4 数据驱动），
                            //   未命中再回退原硬编码口径（含二轮精审的【遗计】修复）。
                            bool driven = false;
                            for (const auto& pf : tprefers) {
                                const auto b = coop_target_bonus_(pf, t);
                                if (b.has_value()) { sc = *b; driven = true; break; }
                            }
                            if (!driven) {
                                if (ask.prompt == "yiji") {
                                    // ★S6 二轮精审修复：9.4「郭嘉【遗计】分配牌给
                                    //   **友方最缺牌者**」。修复前取 `e.value * assist`，
                                    //   而 SeatEstimate::value 对友方的定义是
                                    //   `hp/max_hp + 手牌数×0.25` —— **手牌越多分越高**，
                                    //   等于稳定把牌交给**手牌最多的队友**，与方案书 180° 相反。
                                    const sgs::PlayerState* tp2 = view.player(t);
                                    const int hand = (tp2 != nullptr)
                                                         ? static_cast<int>(tp2->hand.size()) : 0;
                                    sc = 3.0 - static_cast<double>(hand) * 0.6;
                                } else {
                                    sc = e.value * w.v[iAst];
                                }
                            }
                        }
                    } else {
                        sc = e.ally ? e.value * w.v[iAst] : e.threat * w.v[iThr];
                    }
                    if (!want_hero.empty()) {
                        const sgs::PlayerState* tp = view.player(t);
                        if (tp != nullptr && tp->hero_id().rfind(want_hero, 0) == 0) sc += 3.0;
                    }
                    if (sc > ps) { ps = sc; pick = t; }
                }
                best.ans.chosen_targets.push_back(pick);
            }
            best.tag = "choose:card:" + ask.prompt;
            return best;
        }
        case AskType::CHOOSE_TARGET: {
            // ★target_min 可能 > 1（如【乱击】类多目标），只选 1 个会被引擎判非法；
            //   修复前只取最高分 1 个目标。
            struct TItem { int seat; double sc; };
            const bool give = is_give_prompt(ask.prompt);
            std::vector<TItem> cands;
            for (int t : ask.option_targets) {
                if (t < 0 || t >= static_cast<int>(sit_.seats.size())) continue;
                const sgs::PlayerState* tp = view.player(t);
                if (tp == nullptr) continue;
                const SeatEstimate& e = sit_.seats[static_cast<std::size_t>(t)];
                double sc = 0.0;
                if (ask.prompt == "jiedao") {
                    // 【借刀杀人】选 B：选 A 攻击范围内**我最想让他挨刀**的人（敌方优先）
                    sc = e.enemy ? (2.0 + e.threat * 0.1 * w.v[iThr]) : -1.0;
                } else if (ask.prompt == "qingnang" || ask.prompt == "jieyin" || ask.prompt == "yiji") {
                    // ★配合库（9.4）：青囊=己方掉血最多且身份置信最高；遗计=友方最缺牌者
                    //   ★A-5：先按配合库 prefer 解释（数据驱动），未命中再回退硬编码。
                    //     （【结姻】jieyin 无配合库条目 → 恒走回退分支，行为不变。）
                    bool driven = false;
                    const std::vector<std::string> tprefs = coop_prefers_(ask.prompt);
                    for (const auto& pf : tprefs) {
                        const auto b = coop_target_bonus_(pf, t);
                        if (b.has_value()) { sc = e.ally ? *b : -2.0; driven = true; break; }
                    }
                    if (!driven) {
                        sc = e.ally ? (static_cast<double>(tp->max_hp - tp->hp) * 1.2
                                       + e.role_conf * w.v[iAst]
                                       - static_cast<double>(tp->hand.size()) * 0.2) : -2.0;
                    }
                } else if (ask.prompt == "liuli" || ask.prompt == "fanjian_target" ||
                           ask.prompt == "fankui" || ask.prompt == "ganglie") {
                    sc = e.enemy ? (1.5 + e.threat * 0.1 * w.v[iThr]) : -1.5;
                } else if (give) {
                    sc = e.ally ? e.value * w.v[iAst] : -5.0;
                } else {
                    sc = e.ally ? e.value * w.v[iAst] : e.threat * w.v[iThr];
                }
                cands.push_back(TItem{t, sc});
            }
            std::stable_sort(cands.begin(), cands.end(),
                             [](const TItem& a, const TItem& b) { return a.sc > b.sc; });
            int need = (ask.target_min > 0) ? ask.target_min : 1;
            if (need > static_cast<int>(cands.size())) need = static_cast<int>(cands.size());
            double sum = 0.0;
            for (int i = 0; i < need; ++i) {
                best.ans.chosen_targets.push_back(cands[static_cast<std::size_t>(i)].seat);
                sum += cands[static_cast<std::size_t>(i)].sc;
            }
            if (need > 0) {
                best.score = sum / static_cast<double>(need);
                best.tag = "choose:target:" + ask.prompt;
            }
            return best;
        }
        case AskType::CHOOSE_OPTIONS: {
            // ★下标语义仅限此处（服务端显式枚举），回传的是 option_id
            const int need = (ask.min_choose > 0) ? ask.min_choose : 1;
            for (int i = 0; i < need && i < static_cast<int>(ask.option_ids.size()); ++i) {
                best.ans.chosen_indices.push_back(
                    static_cast<uint32_t>(ask.option_ids[static_cast<std::size_t>(i)]));
            }
            best.score = 0.5;
            best.tag = "choose:options";
            return best;
        }
        case AskType::JUDGE_REPLACE:
        case AskType::PLAY_CARD_PINDIAN: {
            const int need = (ask.min_choose > 0) ? ask.min_choose : 1;
            struct Item2 { CardId id; int rank; };
            std::vector<Item2> items;
            for (const auto& c : ask.option_cards) {
                const CardSpec* sp = sgs::card_spec(c);
                if (sp == nullptr) continue;
                items.push_back(Item2{c, static_cast<int>(sp->rank)});
            }
            // 改判：保留大牌（取点数最小）；拼点：取点数最大
            std::stable_sort(items.begin(), items.end(), [&](const Item2& a, const Item2& b) {
                return (ask.ask_type == AskType::PLAY_CARD_PINDIAN) ? (a.rank > b.rank)
                                                                    : (a.rank < b.rank);
            });
            const int take = std::min<int>(need, static_cast<int>(items.size()));
            for (int i = 0; i < take; ++i) best.ans.chosen_cards.push_back(items[static_cast<std::size_t>(i)].id);
            best.score = 0.4;
            best.tag = (ask.ask_type == AskType::PLAY_CARD_PINDIAN) ? "pindian" : "judge_replace";
            return best;
        }
        default:
            return best;
    }
}

// ---- DISCARD：弃牌（pve 档按保留价值排序，非基本牌优先）----
ScoredAction AiDecider::score_discard_(const Weights& w) {
    const sgs::GameState& view = *view_;
    const sgs::AskContext& ask = *ask_;
    const sgs::PlayerState* me = view.player(ask.decider_seat);
    ScoredAction best;
    if (me == nullptr) return best;

    const int iRet = static_cast<int>(WeightKey::kCardRetention);
    struct Item { CardId id; double keep; };
    std::vector<Item> items;
    items.reserve(me->hand.size());
    for (const auto& c : me->hand) {
        const CardSpec* sp = sgs::card_spec(c);
        if (sp == nullptr) continue;
        double keep = card_value_(w, *sp) * (1.0 + w.v[iRet] * 0.5);
        if (sp->type == CardType::BASIC) keep += 2.0;                 // 基本牌优先保留（8.10）
        items.push_back(Item{c, keep});
    }
    std::stable_sort(items.begin(), items.end(),
                     [](const Item& a, const Item& b) { return a.keep < b.keep; });
    int need = ask.min_choose;
    if (need < 0) need = 0;
    if (need > static_cast<int>(items.size())) need = static_cast<int>(items.size());
    double sum = 0.0;
    for (int i = 0; i < need; ++i) {
        best.ans.chosen_cards.push_back(items[static_cast<std::size_t>(i)].id);
        sum += items[static_cast<std::size_t>(i)].keep;
    }
    best.valid = true;
    best.score = -sum;                 // 弃掉的总保留价值越小越好
    best.tag = "discard";
    return best;
}

// ---------------- ④ 执行层：1 层前瞻 ----------------

// ★与方案书 9.3 ④ 的**偏差登记**（已在测试文档与方案书 9.3 补注同步）：
//   方案书写的是"GameState 值语义深拷贝 → 在副本上驱动 Engine 完整结算"。
//   sgs_core 的 Engine **没有从既有 GameState 构造的接口**，且完整结算需要
//   rng + IModeRules 实例并会消耗随机流（破坏 sgs_sim 同 seed 可重现性），
//   25ms 决策预算内亦不可行。故改为**确定性静态推演**：深拷贝 → 按牌效果
//   推演一层（血量/手牌/装备变化）→ 重算 side_advantage → 修正评分 → 丢弃副本。
//   这保留了"前瞻后重评估再执行"的语义，且完全确定性。
ScoredAction AiDecider::apply_lookahead_(ScoredAction best, const Weights& w) {
    if (!best.valid || prof_ == nullptr || prof_->lookahead_depth <= 0) return best;
    if (view_ == nullptr) return best;
    budget_exceeded_();
    ++stat_lookaheads_;

    const sgs::GameState before = *view_;                 // 值语义深拷贝
    sgs::GameState sim = before;
    const int self = (ask_ != nullptr) ? ask_->decider_seat : before.data_.self_seat_;

    // 推演：对选定目标施加一层效果（伤害 -1 / 回复 +1 / 装备 +1）
    if (!best.ans.chosen_targets.empty()) {
        const int t = best.ans.chosen_targets.front();
        sgs::PlayerState* tp = sim.player(t);
        if (tp != nullptr && tp->alive) {
            const bool harmful = (best.tag.rfind("use:SHA", 0) == 0) ||
                                 (best.tag.find("NANMAN") != std::string::npos) ||
                                 (best.tag.find("WANJIAN") != std::string::npos) ||
                                 (best.tag.find("GUOHE") != std::string::npos) ||
                                 (best.tag.find("SHUNSHOU") != std::string::npos);
            if (harmful) tp->hp = (tp->hp > 1) ? (tp->hp - 1) : 0;
            else tp->hp = std::min(tp->hp + 1, tp->max_hp);
        }
    }
    // 出牌本身消耗一张手牌
    if (sgs::PlayerState* mp = sim.player(self)) {
        if (!mp->hand.empty()) mp->hand.pop_back();
    }

    // 重评估：用同一套评估函数算推演后的优势差
    const double after = [&] {
        double adv = 0.0;
        for (std::size_t i = 0; i < sim.data_.players.size(); ++i) {
            const sgs::PlayerState& p = sim.data_.players[i];
            if (!p.alive) continue;
            const SeatEstimate& e = sit_.seats[i];
            const double v = e.enemy ? static_cast<double>(p.max_hp - p.hp + 1) * 0.8
                                     : (static_cast<double>(p.hp) /
                                        static_cast<double>(p.max_hp > 0 ? p.max_hp : 1) +
                                        static_cast<double>(p.hand.size()) * 0.25);
            if (e.ally) adv += v;
            else if (e.enemy) adv -= v;
        }
        return adv;
    }();
    const int iAtk = static_cast<int>(WeightKey::kAttack);
    best.score += (after - sit_.side_advantage) * w.v[iAtk] * 0.5;
    return best;
}

// ---------------- 配合库（9.4）----------------

// ★配合库 prefer 对**单张牌**的加成（9.4：give_priority:equip / trick / red_or_tao）。
//   ★S6 三轮精审：抽成共享函数前，`red_or_tao`（刘备+华佗→优先红牌/桃）**只在
//     RESPOND_GIVE 分支里被解释**，而该 AskType 引擎侧**从未 push**（死代码）；
//     真正的给牌交互（仁德/遗计）走 CHOOSE_CARD_AND_TARGET，那里的 prefers 循环
//     只写了 equip 与 trick 两条 —— 9.4 表格第三条"刘备+华佗"因此**完全未生效**。
//     抽成一处实现后两个分支自动一致，杜绝同类漂移。
double AiDecider::coop_prefer_bonus_(const std::string& prefer, const CardSpec& sp) const {
    if (prefer == "give_priority:equip" &&
        (sp.type == CardType::EQUIP_WEAPON || sp.type == CardType::EQUIP_ARMOR ||
         sp.type == CardType::EQUIP_HORSE_MINUS || sp.type == CardType::EQUIP_HORSE_PLUS ||
         sp.type == CardType::EQUIP_TREASURE)) return 3.0;
    if (prefer == "give_priority:trick" && sp.type == CardType::TRICK_INSTANT) return 3.0;
    if (prefer == "give_priority:red_or_tao" &&
        (sp.suit == sgs::Suit::HEART || sp.suit == sgs::Suit::DIAMOND ||
         (sp.type == CardType::BASIC &&
          sp.name == static_cast<uint8_t>(sgs::BasicName::TAO)))) return 3.0;
    return 0.0;
}

// ★S6 四轮精审修复（A-5）：`yiji_target:` / `qingnang_target:` 两条 prefer
//   **真正生效**（此前只匹配、不解释）。
//   问题：`coop_prefer_bonus_()` 只对**牌**加成，对这两条恒返回 0，
//   实际行为由 CHOOSE_TARGET / CHOOSE_CARD_AND_TARGET 里的**硬编码分支**给出
//   （结果本身正确、符合 9.4 表格），但**改配置不改行为** —— 把
//   `least_cards_ally` 改成别的值仍是原逻辑，既架空了 9.4"数据驱动"的立意，
//   也违反 2.5 第 4 条"数值/策略一律配置驱动"。
//   修复：按 prefer 值解释目标加成；**未识别值返回 nullopt**，调用方回退
//   原硬编码口径 —— 保证配置写错时行为不退化（9.4"不允许因配置写错导致决策异常"）。
std::optional<double> AiDecider::coop_target_bonus_(const std::string& prefer, int t) const {
    if (view_ == nullptr) return std::nullopt;
    const sgs::PlayerState* tp = view_->player(t);
    if (tp == nullptr) return std::nullopt;
    // 【遗计】郭嘉：分牌给"友方最缺牌者" → 手牌越少分越高
    if (prefer == "yiji_target:least_cards_ally") {
        return 3.0 - static_cast<double>(tp->hand.size()) * 0.6;
    }
    // 【青囊】华佗：己方掉血最多且身份置信最高者
    if (prefer == "qingnang_target:most_hp_lost_ally") {
        const SeatEstimate* e = (t >= 0 && t < static_cast<int>(sit_.seats.size()))
                                    ? &sit_.seats[static_cast<std::size_t>(t)] : nullptr;
        return static_cast<double>(tp->max_hp - tp->hp) * 1.2 +
               ((e != nullptr) ? e->role_conf * 0.5 : 0.0);
    }
    return std::nullopt;          // 未登记 → 调用方回退硬编码
}

std::vector<std::string> AiDecider::coop_prefers_(const std::string& prompt) const {
    std::vector<std::string> out;
    if (view_ == nullptr || prompt.empty()) return out;
    const int self = view_->data_.self_seat_;
    const sgs::PlayerState* me = view_->player(self);
    if (me == nullptr) return out;
    const auto it = coop_.by_hero.find(me->hero_id());
    if (it == coop_.by_hero.end()) return out;
    for (const CoopRule& r : it->second) {
        // 规则与当前交互的绑定：when 条件成立 且 prefer 前缀与当前 prompt 语义相容
        //   rende → give_priority:* ；yiji → yiji_target:* ；qingnang → qingnang_target:*
        const bool match =
            (prompt == "rende" && r.prefer.rfind("give_priority:", 0) == 0) ||
            (prompt == "yiji" && r.prefer.rfind("yiji_target:", 0) == 0) ||
            (prompt == "qingnang" && r.prefer.rfind("qingnang_target:", 0) == 0);
        if (!match) continue;
        if (!when_holds_(r.when, sit_, self)) continue;
        out.push_back(r.prefer);
    }
    return out;
}

std::string AiDecider::coop_ally_hero_(const std::string& prompt) const {
    if (view_ == nullptr || prompt.empty()) return std::string();
    const int self = view_->data_.self_seat_;
    const sgs::PlayerState* me = view_->player(self);
    if (me == nullptr) return std::string();
    const auto it = coop_.by_hero.find(me->hero_id());
    if (it == coop_.by_hero.end()) return std::string();
    for (const CoopRule& r : it->second) {
        // 与 coop_prefers_ 同一套绑定判定（给牌类 prefer 前缀）
        const bool match =
            (prompt == "rende" && r.prefer.rfind("give_priority:", 0) == 0) ||
            (prompt == "yiji" && r.prefer.rfind("yiji_target:", 0) == 0);
        if (!match) continue;
        if (!when_holds_(r.when, sit_, self)) continue;
        if (r.when.rfind("ally_has:", 0) == 0) return r.when.substr(9);
    }
    return std::string();
}

bool AiDecider::when_holds_(const std::string& when, const Situation& sit, int self_seat) const {
    if (when.empty() || when == "always") return true;
    if (view_ == nullptr) return false;          // 无状态可判 → 谓词不成立（保守）

    if (when.rfind("ally_has:", 0) == 0) {
        // 友方阵营存在该武将（hero_id 可带 @pack 后缀，按前缀比较）
        const std::string id = when.substr(9);
        if (id.empty()) return false;
        for (std::size_t i = 0; i < sit.seats.size(); ++i) {
            if (static_cast<int>(i) == self_seat) continue;
            if (!sit.seats[i].ally) continue;
            const sgs::PlayerState* p = view_->player(static_cast<int>(i));
            if (p == nullptr) continue;
            if (p->hero_id().rfind(id, 0) == 0) return true;
        }
        return false;
    }
    if (when.rfind("enemy_has:", 0) == 0) {
        const std::string id = when.substr(10);
        if (id.empty()) return false;
        for (std::size_t i = 0; i < sit.seats.size(); ++i) {
            if (static_cast<int>(i) == self_seat) continue;
            if (!sit.seats[i].enemy) continue;
            const sgs::PlayerState* p = view_->player(static_cast<int>(i));
            if (p == nullptr) continue;
            if (p->hero_id().rfind(id, 0) == 0) return true;
        }
        return false;
    }
    if (when.rfind("ally_hp_below:", 0) == 0) {
        int n = 0;
        try { n = std::stoi(when.substr(14)); } catch (const std::exception&) { return false; }
        for (std::size_t i = 0; i < sit.seats.size(); ++i) {
            if (static_cast<int>(i) == self_seat) continue;
            if (!sit.seats[i].ally) continue;
            const sgs::PlayerState* p = view_->player(static_cast<int>(i));
            if (p != nullptr && p->alive && p->hp < n) return true;
        }
        return false;
    }
    if (when.rfind("self_hand_above:", 0) == 0) {
        int n = 0;
        try { n = std::stoi(when.substr(16)); } catch (const std::exception&) { return false; }
        const sgs::PlayerState* me = view_->player(self_seat);
        return (me != nullptr) && (static_cast<int>(me->hand.size()) > n);
    }
    return false;       // 未登记的谓词一律忽略（9.4：不因配置写错导致决策异常）
}

// ---------------- 主决策入口 ----------------

// ★"最小合法 Answer"（超时/降级的兜底返回值，9.7 第 4 条）。
//   ★为什么不能返回空 Answer：`min_choose > 0` 的 Ask（【耀武】【观星】二选一、
//     【仁德】给牌、【制衡】弃牌、DISCARD 等）会把空 Answer 判为非法并拒绝，
//     于是"降级"这条兜底路径反而**制造了 rejected**——千局压测实测如此。
//   ★取巧原则：一律取**选项列表的前 N 项**（不挑牌、不挑人），既满足数量约束，
//     又保证引用的都是引擎下发过的合法对象（语义 id 红线，8.10 硬约束②）。
sgs::AnswerPayload AiDecider::minimal_valid_answer(const sgs::AskContext& ask) {
    sgs::AnswerPayload a;
    // ★按 AskType 分别填充（★关键：CHOOSE_CARD_AND_TARGET 必须**同时**给牌与目标）。
    //   修复前的第一版是"填了牌就不再填目标"，于是【仁德】【遗计】的最小合法
    //   答案只有牌、没有目标 → 引擎按 target_min 校验失败 → 照样被拒
    //   （C4 降级用例 rejected=3 即由此而来）。
    const bool is_cat = (ask.ask_type == sgs::AskType::CHOOSE_CARD_AND_TARGET);
    const int ncard = (ask.min_choose > 0) ? ask.min_choose : (is_cat ? 1 : 0);
    const int ntgt  = (ask.target_min  > 0) ? ask.target_min : (is_cat ? 1 : 0);
    if (ask.ask_type == sgs::AskType::CHOOSE_OPTIONS) {
        // ★下标语义仅限此处（服务端显式枚举），回传的是 option_id
        for (int i = 0; i < ncard && i < static_cast<int>(ask.option_ids.size()); ++i)
            a.chosen_indices.push_back(
                static_cast<std::uint32_t>(ask.option_ids[static_cast<std::size_t>(i)]));
        return a;
    }
    for (int i = 0; i < ncard && i < static_cast<int>(ask.option_cards.size()); ++i)
        a.chosen_cards.push_back(ask.option_cards[static_cast<std::size_t>(i)]);
    if (is_cat || ask.ask_type == sgs::AskType::CHOOSE_TARGET) {
        for (int i = 0; i < ntgt && i < static_cast<int>(ask.option_targets.size()); ++i)
            a.chosen_targets.push_back(ask.option_targets[static_cast<std::size_t>(i)]);
    }
    return a;
}

// ★保守档答案的**最小合法性补齐**。
//   为什么需要：`trustee_answer`（保守档）是按 AskType 逐项手写的，某些形态下
//   会返回**不满足 min_choose / target_min 的答案**（如 CHOOSE_CARD 的
//   option_cards 为空、CHOOSE_CARD_AND_TARGET 未回传目标）。这类答案被引擎
//   整条拒绝 → 对局卡住。
//   ★上一轮只在 decide_with_budget 的 `catch (DecisionTimeout&)` 里加了
//     minimal_valid_answer，但**保守档正常返回时并不抛异常**，那条兜底
//     **根本不会被执行**——C4（budget=0 强制降级）的 rejected=3 即由此残留。
//   ★语义：仅在保守档答案**确实不足**时才整体替换为最小合法答案，
//     选项全空（确实无法满足）时维持原答案，不掩盖问题。
sgs::AnswerPayload ensure_minimal_(const sgs::AskContext& ask,
                                   const sgs::AnswerPayload& got) {
    const int nc = ask.min_choose > 0 ? ask.min_choose : 0;
    const int nt = ask.target_min  > 0 ? ask.target_min  : 0;
    const bool card_ok = (static_cast<int>(got.chosen_cards.size()) >= nc) ||
                         (static_cast<int>(got.chosen_indices.size()) >= nc);
    const bool tgt_ok  = (static_cast<int>(got.chosen_targets.size()) >= nt);
    if (card_ok && tgt_ok) return got;
    const sgs::AnswerPayload m = AiDecider::minimal_valid_answer(ask);
    if (m.chosen_cards.empty() && m.chosen_indices.empty() && m.chosen_targets.empty())
        return got;                     // 选项全空：无解，维持原答案
    return m;
}

sgs::AnswerPayload AiDecider::decide(const sgs::GameState& view,
                                     const sgs::AskContext& ask,
                                     Deadline deadline,
                                     const Profile& prof,
                                     const sgs::Engine* eng) {
    ++stat_decisions_;
    eng_ = eng;
    view_ = &view;
    ask_ = &ask;
    prof_ = &prof;
    deadline_ = deadline;
    budget_exceeded_();                       // 入口预算检查（已过期立即抛）

    // trustee 档 / 不发动主动技 → 保守档（**等价** S5 的 trustee_answer）
    if (prof.level == Profile::Level::Trustee || !prof.use_active_skills) {
        return ensure_minimal_(ask, conservative_answer(ask, view, eng_));
    }
    // HERO_PICK 不走 decide（选将走 pick_hero），防御性兜底：取候选首位
    if (ask.ask_type == AskType::HERO_PICK) {
        sgs::AnswerPayload a;
        if (!ask.candidates.empty()) a.chosen_indices.push_back(0);
        return a;
    }

    sit_ = eval_situation_(view);
    const Weights w = tune_weights_(sit_, prof);
    ScoredAction best = enumerate_and_score_(w);
    if (prof.lookahead_depth > 0) best = apply_lookahead_(best, w);

    if (prof.log_decisions) {
        char buf[192];
        std::snprintf(buf, sizeof(buf),
                      "seat=%d ask=%d tag=%s score=%.3f adv=%.2f focus=%d",
                      ask.decider_seat, static_cast<int>(ask.ask_type),
                      best.tag.c_str(), best.score, sit_.side_advantage, sit_.focus_target);
        decision_log_.emplace_back(buf);
        if (decision_log_.size() > 512) decision_log_.erase(decision_log_.begin());
    }

    // 无有效评分（如未覆盖的 AskType）→ 保守档兜底，绝不返回非法答案
    if (!best.valid) return ensure_minimal_(ask, conservative_answer(ask, view, eng_));
    return best.ans;
}

// ---------------- 选将（9.3：★返回 hero_id 字符串）----------------

std::string AiDecider::pick_hero(const sgs::GameState& view,
                                 const std::vector<std::string>& candidates) {
    if (candidates.empty()) return std::string();
    const int self = view.data_.self_seat_;
    const bool is_lord = (self >= 0 && self == view.data_.lord_seat);
    const sgs::PlayerState* me = (self >= 0) ? view.player(self) : nullptr;
    const int role = (me != nullptr) ? static_cast<int>(me->role) : 255;

    std::string best_id = candidates.front();
    double best_score = -1e9;
    for (const auto& id : candidates) {
        const sgs::HeroDef* hd = sgs::hero_def(id);
        double sc = 0.0;
        if (hd == nullptr) {
            sc = 0.0;                       // 数据缺失：不给负分，按输入序兜底
        } else {
            sc = static_cast<double>(hd->max_hp) * 0.5 + static_cast<double>(hd->skills.size()) * 0.7;
            if (hd->max_hp >= 4) sc += 0.5;                  // 4 血更稳
            for (const auto& sk : hd->skills) if (sk.locked) sc += 0.3;   // 锁定技稳定收益
            if (is_lord && hd->lord) sc += 2.0;              // 主公优先主公技武将（9.4 主公技响应）
            if (role == kRdSpy) sc += static_cast<double>(hd->max_hp) * 0.4;   // 内奸重生存
            if (role == kRdRebel) sc += static_cast<double>(hd->skills.size()) * 0.2;  // 反贼重输出
        }
        if (sc > best_score) { best_score = sc; best_id = id; }
    }
    return best_id;
}

}  // namespace sgs_ai
