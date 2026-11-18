// src/ai/core/decider.h —— AI 决策器接口（方案书 9.3，S6a 交付）
//
// ★模块定位（方案书 9.1）：**纯逻辑模块**——只依赖 sgs_core，不含任何
//   galaxy/框架头文件，可被离线压测工具 sgs_sim 直接链接。AI 座位胶水层
//   （src/ai/seat/）才接触 SDK。这样离线压测与线上 S6 决策引擎共用同一份代码。
//
// ★技术选型（9.1）：规则 + 效用评分（Utility-based Rule AI），不做机器学习。
//   四层结构：①局势评估 ②策略权重 ③动作枚举与评分 ④执行（贪心 + 1 层前瞻）。
//
// ★C ABI 红线（2.5 第 9 条）：decide() 允许抛 `DecisionTimeout`（预算耗尽），
//   但**调用方必须 catch**（9.3 tick_ai 骨架已给出正确写法：降级调用必须重新
//   给 deadline 并再包一层 try/catch，否则异常逃出 room strand → 进程终止）。
//
// ★确定性：本模块**不读时钟**（时钟由调用方以 Deadline 注入），保证 sgs_sim
//   同 seed + 同操作序列 → 同决策链 → 同 state hash。

#ifndef SGS_PLUGIN_AI_CORE_DECIDER_H
#define SGS_PLUGIN_AI_CORE_DECIDER_H

#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "sgs/ask.h"
#include "sgs/event.h"
#include "sgs/game_state.h"

// ★前向声明：决策器需要把 Engine 指针透传给 sgs::Query（见 decide() 的 eng 形参）。
//   只取指针、不解引用，故无需包含 sgs/engine.h（保持"纯逻辑、只依赖 sgs_core 接口"）。
namespace sgs { class Engine; }

namespace sgs_ai {

// 权重数量（与 ai_weights.json 的 weights 键一一对应；CI 静态断言数量一致）
constexpr int kWeightCount = 12;

// 权重语义（顺序即 w[] 下标，禁止调整顺序——下标是配置契约的一部分）
enum class WeightKey : int {
    kHpDiff = 0,          // 血量差收益
    kHandDiff,            // 手牌差收益
    kEquipSuppress,       // 装备压制收益
    kRoleConfidence,      // 目标身份置信度修正
    kAttack,              // 进攻权重
    kDefense,             // 防御权重
    kAssist,              // 辅助权重
    kEconomy,             // 经济（资源积累）权重
    kCardRetention,       // 资源保留惩罚系数
    kThreat,              // 目标威胁度系数
    kAllyValue,           // 友方价值系数
    kTempo                // 节奏（回合数压力）系数
};

// 权重键名（与 ai_weights.json 的 weights 对象键一一对应）
extern const char* const kWeightKeys[kWeightCount];
// 权重缺省值（数据文件缺失/缺键时取此值）
extern const double kWeightDefaults[kWeightCount];
// 牌价值缺省表（card_value；键为卡牌 code，如 "TAO" / "SHA" / "NANMAN"）
extern const std::map<std::string, double> kDefaultCardValue;

// —— 档位（三档，与 9.6 一一对应）——
// ★档位在 decide() 时传入（不是构造时固定）：同一个 AiDecider 实例要能服务
//   pve/trustee/test 三档，避免为每档各构造一份权重表与配合库。
struct Profile {
    enum class Level : uint8_t { Pve = 0, Trustee = 1, Test = 2 };
    Level  level             = Level::Pve;
    bool   use_active_skills = true;   // trustee=false（托管不发主动技）
    int    lookahead_depth   = 1;      // trustee=0（不做前瞻模拟）
    bool   log_decisions     = false;  // test 档=true（输出决策日志供离线复现）
    double weights[kWeightCount] = {}; // 档位默认权重；非全零时覆盖 AiWeights 同名项
    // ★B-8 配套：与 AiWeights::present 同义——`weights[i]` 是否**有意设置**
    //   （三档常量恒全零 = 不覆盖，行为与修复前一致）。
    bool   weights_present[kWeightCount] = {};
};
// 档位常量（tick_ai 与 sgs_sim 共用；禁止在调用点各写字面量）
extern const Profile kProfilePve;      // {Pve,     use_active_skills=true,  lookahead=1}
extern const Profile kProfileTrustee;  // {Trustee, use_active_skills=false, lookahead=0}
extern const Profile kProfileTest;     // {Test,    同 pve + log_decisions=true}

struct AiWeights {                     // ai_weights.json 的反序列化目标
    double w[kWeightCount] = {};
    // ★S6 四轮精审修复（B-8）：**键是否显式配置**的标记（由 load_weights 填写）。
    //   修复前用 `w[i] == 0.0` 判定"未配置"并回填缺省值 —— 于是配置里**显式写 0**
    //   （想禁用某项收益）会被当成"没配"并取回缺省值，0 这个值**永远无法表达**
    //   （与"give_priority:red_or_tao 原为 0 生效"属同一类根因）。
    //   改为按 present 判定：配了就用配置值（哪怕是 0），没配才取缺省值。
    bool   present[kWeightCount] = {};
    std::map<std::string, double> card_value;   // 牌价值表（桃>无懈>闪/杀>拆顺>装备，按局势浮动）
};
struct CoopRule {                      // ai_cooperation.json 单条规则（结构见 9.4）
    std::string when;                  // 触发条件（如 "ally_has:sunshangxiang"）
    std::string prefer;                // 偏好（如 "give_priority:equip"）
};
struct CooperationTable {
    std::map<std::string, std::vector<CoopRule>> by_hero;   // hero_id -> 规则列表
};

// 决策硬预算时间点（由调用方按 25ms 计算后传入；sgs_core 本身不得读时钟）
using Deadline = std::chrono::steady_clock::time_point;
struct DecisionTimeout {};             // 超预算时 decide() 抛出，调用方降级到 trustee 档

// ---------------- 四层结构的中间产物 ----------------

// ① 局势评估层：单座位估计
struct SeatEstimate {
    double threat    = 0.0;   // 威胁度（越大越该被优先处理）
    double value     = 0.0;   // 对我方的价值（友方=存活价值；敌方=击杀收益）
    double role_conf = 0.0;   // 身份置信度：>0 友、<0 敌，绝对值=置信强度
    bool   ally      = false;
    bool   enemy     = false;
};
struct Situation {
    int     self_seat    = -1;
    int     self_role    = 255;    // RoleId；未亮明(仅自己可见)时仍是真实值
    int     lord_seat    = -1;
    int     round_no     = 0;
    int     alive_count  = 0;
    double  side_advantage = 0.0;  // >0 = 己方优势
    bool    dying_pressure = false;// 己方有濒死/残血压力
    int     focus_target = -1;     // 集火共识目标（身份置信最高敌方中血量最低者）
    std::vector<SeatEstimate> seats;
};

// ② 策略权重层输出
struct Weights {
    double v[kWeightCount] = {};
    const std::map<std::string, double>* card_value = nullptr;
};

// ③ 动作枚举与评分层输出
struct ScoredAction {
    sgs::AnswerPayload ans;
    double      score = 0.0;
    std::string tag;      // 决策标签（日志/审查用，如 "use:SHA->3"）
    bool        valid = false;
};

class AiDecider {
public:
    AiDecider(const AiWeights& w, const CooperationTable& coop);

    // 主决策：view 必须是**该座位视角**的状态（engine.state().view_for(seat)）；
    //        到达 deadline 立即抛 DecisionTimeout，由调用方降级。
    // eng：**必须**传引擎指针（可为 nullptr，仅纯校验场景）。
    //   ★S6 千局压测修复：修复前内部构造 `sgs::Query q(view)`（eng_=nullptr），
    //     而 `Query` 的注释写明"无引擎时 LegalityHook 内需要引擎的判定会**放行**"。
    //     【同疾】（袁术）钩子首行即 `if (ctx.eng == nullptr) return false;`（放行），
    //     于是 AI 认为"可以指定袁术以外的人"，而引擎侧同一钩子正常生效 →
    //     判定不一致 → **整条 Answer 被引擎拒绝**（千局 rejected 3.4%~7.4%）。
    sgs::AnswerPayload decide(const sgs::GameState& view,
                              const sgs::AskContext& ask,
                              Deadline deadline,
                              const Profile& prof,
                              const sgs::Engine* eng = nullptr);

    // ★"最小合法 Answer"（超时/降级兜底用，方案书 9.7 第 4 条）。
    //   修复前兜底一律返回**空 Answer**，而 min_choose>0 的 Ask（如【耀武】
    //   二选一 min_choose=1）会把空 Answer 也拒掉 → 降级路径反而制造 rejected。
    static sgs::AnswerPayload minimal_valid_answer(const sgs::AskContext& ask);

    // 选将：★返回 hero_id 字符串（不是候选下标）——与 8.11 dispatch_hero_pick(seat, hero_id) 一致
    std::string pick_hero(const sgs::GameState& view,
                          const std::vector<std::string>& candidates);

    // ★身份置信度的"行为累积"入口（9.3 ①）：由 AI 座位层 / sgs_sim 在收到事件时
    //   转发。只做整数计数累加，不读时钟、不做 I/O，不影响确定性。
    //   Damage 事件里"谁打了谁"是身份最强的行为证据（打主公的多为反贼）。
    void observe_event(const sgs::GameEvent& e);

    // 统计（sgs_sim 耗时与降级统计，黑盒脚本据此断言）
    std::uint64_t decisions()  const { return stat_decisions_; }
    std::uint64_t timeouts()   const { return stat_timeouts_; }
    std::uint64_t lookaheads() const { return stat_lookaheads_; }
    void reset_stats();
    // test 档决策日志（log_decisions=true 时写入）
    const std::vector<std::string>& decision_log() const { return decision_log_; }

private:
    // 方案书 9.3 给定的三个分层入口（签名保持一致）
    Situation    eval_situation_(const sgs::GameState&);
    Weights      tune_weights_(const Situation&, const Profile&);
    ScoredAction enumerate_and_score_(const Weights&);

    // ---- 内部实现（不进方案书接口）----
    // 各 AskType 的评分实现（由 enumerate_and_score_ 分派）
    ScoredAction score_use_card_(const Weights& w);
    ScoredAction score_respond_(const Weights& w);
    ScoredAction score_yes_no_(const Weights& w);
    ScoredAction score_choose_(const Weights& w);
    ScoredAction score_discard_(const Weights& w);
    // 工具
    double card_value_(const Weights& w, const sgs::CardSpec& sp) const;
    double card_value_of_code_(const Weights& w, const std::string& code) const;
    bool   budget_exceeded_() const;                 // 检查 deadline_（到期抛 DecisionTimeout）
    ScoredAction apply_lookahead_(ScoredAction best, const Weights& w);  // ④ 执行层：1 层前瞻
    // 配合库：按自身 hero + 当前交互 prompt 取生效的 prefer 列表
    std::vector<std::string> coop_prefers_(const std::string& prompt) const;
    // 配合库 prefer 对单张牌的加成（9.4 三个 give_priority 取值，**唯一实现**）
    double coop_prefer_bonus_(const std::string& prefer, const sgs::CardSpec& sp) const;
    // ★配合库 prefer 对**目标座位**的加成（9.4 的 `yiji_target:*` /
    //   `qingnang_target:*`）。返回 nullopt = 未识别（调用方回退硬编码口径）。
    //   ★S6 四轮精审（A-5）：此前这两条 prefer **只匹配、不解释**，
    //     改配置不改行为，架空了 9.4"数据驱动"的立意（详见 .cpp 注释）。
    std::optional<double> coop_target_bonus_(const std::string& prefer, int t) const;
    // ★配合库的**定向目标**：命中规则里 `when=ally_has:<hero_id>` 的武将 id
    //   （9.4「刘备+孙尚香」这类规则既定了"给什么牌"也定了"给谁"）。
    std::string coop_ally_hero_(const std::string& prompt) const;
    // ★非 static：谓词 `ally_has:<hero_id>` / `enemy_has:<hero_id>` /
    //   `ally_hp_below:<n>` / `self_hand_above:<n>` 都**必须读真实 GameState**
    //   （英雄 id / 体力 / 手牌数），只读 Situation 估计值无法判定。
    bool when_holds_(const std::string& when, const Situation& sit, int self_seat) const;

    // ---- 状态 ----
    AiWeights        weights_;
    CooperationTable coop_;

    // 本次 decide() 的上下文（方案书三个分层入口不传 ask/view，故以成员传递）
    const sgs::GameState*   view_     = nullptr;
    const sgs::Engine*      eng_      = nullptr;   // 透传给 sgs::Query（LegalityHook 需要）
    const sgs::AskContext*  ask_      = nullptr;
    const Profile*          prof_     = nullptr;
    Deadline                deadline_{};
    Situation               sit_;
    // 行为累积（身份置信度）：key = "attacker>target" 的伤害计数
    std::map<std::pair<int, int>, int> damage_counts_;

    std::uint64_t stat_decisions_  = 0;
    std::uint64_t stat_timeouts_   = 0;
    std::uint64_t stat_lookaheads_ = 0;
    std::vector<std::string> decision_log_;
};

// —— 保守档（trustee 语义，方案书 9.6）——
// ★S6a 把 S5 的 src/game/trustee.cpp 实现收敛到此处（src/ai/core 可被 sgs_sim
//   链接，src/game/ 不行），trustee.cpp 保留原签名并转发到本函数，
//   保证"S5 简版 trustee"与"S6 trustee profile"是**同一份代码**（等价性天然成立）。
sgs::AnswerPayload conservative_answer(const sgs::AskContext& ctx, const sgs::GameState& st,
                                       const sgs::Engine* eng = nullptr);
// 弃牌策略（8.10：非基本牌优先 + 点数从小到大）
sgs::AnswerPayload conservative_discard(const sgs::AskContext& ctx, const sgs::GameState& st);
// 真人超时默认结果（一律"不出/不发动"，DISCARD 由 conservative_discard 代弃）
sgs::AnswerPayload timeout_default_answer(const sgs::AskContext& ctx, const sgs::GameState& st);

}  // namespace sgs_ai

#endif  // SGS_PLUGIN_AI_CORE_DECIDER_H
