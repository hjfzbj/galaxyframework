// sgs_core/include/sgs/engine.h —— 结算引擎（方案书 8.5 / 8.6 / 8.6.2）
//
// ★S5.2 范围：IModeRules 分派层接入（身份分配/选将/开局修正/胜负判定全部经
//   rules_ 调用）+ Ask/Answer 管线（AskType 全集子集：HERO_PICK / USE_CARD /
//   RESPOND_SHAN / DISCARD）+ 待答栈 pending_stack_。
// ★红线：本类不读时钟（不 include <chrono>）；所有时间/deadline 由调用方注入。
// ★红线（8.6.2 CI）：本文件**不得出现任何模式标识字面量**（含注释），
//   模式差异一律经 IModeRules 接口。
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "sgs/ask.h"
#include "sgs/card.h"
#include "sgs/event.h"
#include "sgs/game_state.h"
#include "sgs/imode_rules.h"
#include "sgs/rng.h"
#include "sgs/skill.h"

namespace sgs {

struct SeatInput {
    int64_t     player_id = 0;      // 真实玩家 = 框架 playerId；AI = 0
    bool        is_ai = false;
    std::string nickname;
    RoleId      role = RoleId::UNKNOWN;   // 一般由 rules_->assign_roles 覆盖
};

// ★IdentityRow（身份配比表的一行）已移至 sgs/game_state.h —— 因 imode_rules.h
//   的 make_mode_rules() 签名要用到它，而 engine.h 包含 imode_rules.h（成环），
//   放在 engine.h 会让 imode_rules.h 编译不过。详见 game_state.h。
struct GameConfig {
    std::string mode_id = "identity_normal";   // ★仅用于构造期选 IModeRules 工厂，
                                               //   进入对局后引擎内无任何分支使用
    int         seat_count = 5;
    int         starting_hand_count = 4;
    bool        use_framework_room = true;
    std::vector<std::string> hero_packs{"standard"};
    std::vector<std::string> card_packs{"standard", "standard_ex"};
    int         ask_time_ms_default = 15000;
    uint32_t    ask_time_hero_pick_ms = 20000;
    uint32_t    ask_time_play_phase_ms = 20000;
    uint32_t    ask_time_respond_ms = 15000;
    uint32_t    ask_time_discard_ms = 15000;
    uint32_t    ask_time_yes_no_ms  = 10000;   // ★S5.4：触发技"是否发动"询问窗口
    // ★S5.5（8.10 / 8.12 第 5 条）：逃跑/断线/托管座位的 **Ask 加速超时**。
    //   玩家断线或判逃跑后，其座位上仍挂着的 Ask 不再等满原超时（15~30s），
    //   而按本值（默认 3s）加速触发超时代答，避免对局被一个已离开的人卡住。
    uint32_t    ask_time_flee_accel_ms = 3000;
    // ★S5.5：终局加速——当**没有任何真人仍在参与**（全员 fled/托管/AI）时，
    //   每拍 AI 决策配额提升，让剩余对局快速收敛（否则 2 次/拍会拖很久）。
    int         ai_decisions_per_tick_idle = 16;
    // ★选将候选数（8.4）：主公候选池总数 = 主公技武将 + 随机 (pool−|lord|) 名，
    //   最终**下发**给主公的候选数 = choice（默认 3 选 1）；其余座位固定 3 选 1。
    //   修复前这两个键只写在方案书里、代码未接入，主公拿到的是完整 5 张池。
    int         hero_pick_lord_pool_size = 5;
    int         hero_pick_lord_choice = 3;
    // ★P2-1：身份配比表（seat_count → 配比）。为空时 IdentityRules 回退到
    //   内置 switch 缺省表（保证未注入配置时行为与修复前一致，不会开不了局）。
    std::map<int, IdentityRow> identity_table;
    // ★T-1（S5 精审 §13）：**强制选将**（seat → 武将 id）。
    //   方案书 1415 行的 debug 参数 `dbg_hero`+`dbg_seat` 只打日志、**从未生效**
    //   （plugin_main 仅 log_info，无任何写入选将池的代码），
    //   导致"指定武将开局测技能"这个核心测试能力**根本不存在**。
    //   ★为什么做成 map 而非单个 string：单个只能指定一个座位，而
    //   "关公 vs 装仁王盾的马超"这类用例需要**多座位同时指定**。
    //   ★仅 debug=true 时由插件注入；正式对局恒空（零影响）。
    std::map<int, std::string> forced_heroes;
    // ★S-16（UI 7.1.2 落地）：PVE 用户设置的**禁将 / 点将**。
    //   · banned_heroes：对局级全局约束，从每个座位的候选池剔除；
    //   · preferred_hero：本人（PVE 恒 seat 0）候选池必含该将，空串 = 不指定。
    //   ★普通场 / 竞技场恒为空（插件从不赋值），对既有对局零影响。
    //   ★由 engine_start 在候选池生成后统一应用，不改 IModeRules 接口。
    std::vector<std::string> banned_heroes;
    std::string preferred_hero;
    // ★T-1：调试开关快照（构造期取，避免运行期读全局配置）
    bool        debug_tools = false;
    // ★S6 千局压测（第五轮）：**回合上限**（liveness 保证，配置驱动）。
    //   为什么必须有：8.8 只规定了"牌堆+弃牌堆耗尽 → 平局"，但**总牌数守恒**，
    //   牌堆+弃牌堆永远够摸（弃牌会回到弃牌堆、洗牌又回到牌堆），
    //   该平局条件**在残局僵持时永远触发不了**。实测千局出现
    //   `round=6757 alive=2/3` 的僵局：主公+内奸（或主公+反贼）互相打不死，
    //   回合无限推进 → step 空转到 max_steps → deadloop，且**无任何 ERROR**。
    //   ★行业实践：三国杀线上版均有回合上限，超过判平局。正常对局远达不到此值。
    int         max_rounds = 100;
};

enum class StepResult : uint8_t {
    CONTINUE = 0,      // 已推进，可继续 step()
    NEED_ANSWER = 1,   // 等待 inject_answer()
    HERO_PICK = 3,     // ★选将期：等待 inject_hero_pick（与 pending_stack_ 互斥）
    GAME_OVER = 2
};

class Engine {
public:
    Engine(GameConfig cfg, SgsRng& rng, std::unique_ptr<IModeRules> rules);

    // 开局：装载座位 → rules_ 分配身份与选将候选 → 进入选将期（发 HERO_PICK Ask）
    void start(const std::vector<SeatInput>& seats);

    // 推进一拍。事件输出到 pending_events_（上层取走后转协议）
    StepResult step();

    // ---- Ask/Answer 管线（8.9.2）----
    bool inject_answer(int seat, const AnswerPayload& ans);
    bool inject_hero_pick(int seat, const std::string& hero_id);
    void on_all_hero_picked();      // 选将全部完成：开局修正 → 三时机 → 发牌 → 首回合

    const std::map<int, std::vector<std::string>>& hero_candidates() const { return hero_candidates_; }
    const std::vector<int>&                        hero_pick_pending() const { return hero_pick_pending_; }
    bool                                           hero_pick_phase() const { return !hero_pick_pending_.empty(); }

    // 待答栈顶（nullptr = 无）
    const PendingAsk* top_ask() const {
        return pending_stack_.empty() ? nullptr : &pending_stack_.back();
    }

    // ---- 回调桥接（8.11：均在 room strand 内同步调用）----
    void set_event_listener(std::function<void(const GameEvent&)> f) { event_listener_ = std::move(f); }
    void set_ask_listener(std::function<void(const PendingAsk&)> f) { ask_listener_ = std::move(f); }
    void set_ask_popped_listener(std::function<void(const PendingAsk&)> f) { ask_popped_listener_ = std::move(f); }
    // ★seq 由上层统一分配（EventPush 的 event_seq 与 AskPush 的 ask_seq 共用同一空间）
    void set_seq_allocator(std::function<uint64_t()> f) { seq_alloc_ = std::move(f); }

    const GameState&       state() const { return state_; }
    std::vector<GameEvent> take_events();

    // ★S5.6 审查 P1-1：模式规则只读访问器。
    //   Query 等只读侧需经它调用 IModeRules（队友关系/目标范围/模式参数等），
    //   避免"接口只定义、引擎零调用点"——那会让将来扩展 1V1/3V3 时
    //   不得不改引擎目标选择逻辑（方案书 8.16.5 明确要避免的"大换血"）。
    //   可能为 nullptr（纯校验场景），调用方必须判空。
    const IModeRules* rules() const { return rules_.get(); }

    // 胜负（经 rules_->judge）
    bool game_over() const { return over_; }
    // ★H-20：牌堆+弃牌堆是否够 N 张；不足则 declare_draw_empty() 判平局（8.8④）。
    bool deck_has_enough(int n) const;
    void declare_draw_empty(const char* reason);
    int  winner_seat() const { return winner_seat_; }
    WinSide winner_side() const { return winner_side_; }

    // 开局失败原因（数据未加载等）。★sgs_core 不能打日志（无 I/O），
    //   故把可读原因留在这里，由**插件层**取走后记日志，保证故障可观测（B8）。
    bool               start_failed() const { return start_failed_; }
    const std::string& last_error() const { return last_error_; }

    // 结算中临时挂起的【杀】响应（供上层构造 AskPush 提示文案）
    int pending_shan_src() const { return pending_shan_.src; }
    int pending_shan_dst() const { return pending_shan_.dst; }

    // ============================================================
    //  S5.3：效果 API 表面（供 SkillDef / CardEffect 的 EffectFn 调用）
    //  ★技能与卡牌效果**只能**通过这些方法改状态，禁止直接改 state_，
    //    否则事件/指纹/视角过滤会被绕过（客户端收不到对应 EventPush）。
    // ============================================================
    void api_draw(int seat, int n, const char* reason);
    void api_recover(int seat, int n, const char* reason);
    void api_lose_hp(int seat, int n, const char* reason);
    void api_damage(int from, int to, int amount, const CardId& src_card,
                    uint32_t property, const char* reason);
    // ★按值传牌：调用方常传 `p->hand.front()` / `v.front()` 这类**区域内的引用**，
    //   而被调方会先从该区域摘除同一张牌 —— 引用随即失效（悬垂），后续
    //   discard/事件读取到的是"移位后的另一张牌"（实测【雌雄双股剑】把目标
    //   手牌 A 抹掉、弃牌堆/事件却记成 B）。按值拷贝从根上消除别名。
    void api_discard_hand(int seat, std::vector<CardId> cards, const char* reason);
    void api_move_to_discard(CardId c, const char* reason);
    // 获得牌（手牌/装备）：触发目标的"失去牌后"时机（连营/枭姬等）
    void api_steal_hand(int dst, int src, std::vector<CardId> cards, const char* reason);
    void api_steal_equip(int dst, int src, CardId c, const char* reason);
    // 跳过指定阶段（延时锦囊：乐不思蜀跳过出牌阶段）
    void api_skip_phase(int seat, int phase_value, const char* reason);
    CardId api_judge_card(int seat, const char* reason);   // 返回判定牌
    int    api_distance(int from, int to) const;
    int    api_attack_range(int seat) const;
    bool   api_is_legal_target(int src, int tgt, CardType type, uint8_t name) const;

    // ---- S5.4：技能实现需要的补充 API（仍走"唯一入口"，禁止技能直接改状态）----
    // 从弃牌堆获得指定牌（【奸雄】获得造成伤害的牌）
    bool api_take_from_discard(int seat, CardId c);
    // 随机获得来源手牌 n 张（【反馈】）
    int  api_steal_random_hand(int dst, int src, int n);
    // 【反馈】抽取来源手牌中**指定的一张**（由二次询问选定；牌已不在则失败返回 0）
    int  api_steal_hand_specified(int dst, int src, CardId c);
    // ★H-21：【反馈】官方"获得其**一张牌**"含装备区——跨手牌/装备区转移指定牌。
    int  api_steal_any_specified(int dst, int src, CardId c);
    // 【鬼才】用**指定手牌**代替判定牌（S5.4 补齐：官方"用一张手牌替换判定牌"）
    CardId api_judge_replace(int seat, CardId c, const char* reason);
    // ★S5.4（补齐）：技能**本局累计计数**（如【仁德】本阶段已给出牌数）。
    //   生命周期 = 一局（随 Engine 销毁），天然清零，故不会跨局污染；
    //   禁止技能用文件级 static 变量记账（多局并存时必然串号）。
    int  api_skill_counter(const std::string& key) const;
    void api_bump_skill_counter(const std::string& key, int n);
    // ★H-03（S5 精审）：**出牌阶段作用域**的计数器（仁德"本阶段给出张数"专用）。
    //   为什么不能复用 skill_counters_：后者**全工程无任何清空点**，跨回合跨阶段
    //   永久累积 —— 用它记录"本阶段已给出张数"会让仁德在后续回合继续回血，
    //   且达到 2 之后**每次给牌都回 1 点**（给 1 张也回），形成**无限回血**。
    //   本组 API 在**每个回合开始（begin_turn）与回合结束（end_turn）**清空，
    //   严格对应官方"**本阶段**"语义。
    int  api_phase_counter(int seat, const std::string& key) const;
    void api_set_phase_counter(int seat, const std::string& key, int v);
    void api_clear_phase_counters(int seat);
    // ★P0-5（S5.4 审查）：**回合级**标记（随 begin_turn 自动清空）。
    //   供"本回合已发动"类技能（【裸衣】本回合【杀】/【决斗】伤害 +1）判定。
    //   ★禁止用整局计数器或文件级 static 记账：会跨回合/跨局污染，
    //     且【裸衣】若不判"本回合"，接通读取点后会变成**永久**伤害 +1
    //     （比不生效更糟，属修一个 bug 引入另一个）。
    void api_set_turn_flag(const std::string& key);
    bool api_has_turn_flag(const std::string& key) const;
    // 直接获得一张"游离"牌（【天妒】获得判定牌）
    void api_gain_card(int seat, CardId c);
    // 本次结算禁止响应（【铁骑】判定红色 → 目标不能使用【闪】）
    // ★A4：记录不能用【闪】响应的**目标座位**（-1 = 无）
    void api_set_no_respond_target(int seat);

    // ---- S5.4b：复杂交互需要的补充 API ----
    // 【观星】观看牌堆顶 n 张（**不移除**，只读）
    std::vector<CardId> api_peek_deck(int n) const;
    // 【观星】把这批牌按给定顺序放回牌堆顶（to_bottom=false）或牌堆底（true）。
    //   传入的牌必须全部来自牌堆顶（由 peek 所得），否则视为非法并忽略。
    void api_reorder_deck(const std::vector<CardId>& cards, bool to_bottom);
    // 【流离】本次结算把当前目标改指到 new_target（技能在 CardBecomingTarget 内调用）。
    //   ★只在结算状态机"逐目标"推进时有效；越界/已死亡则忽略。
    void api_redirect_target(int new_target);
    // 【仁德】把手牌交给其他角色（触发双方的牌移动时机）
    void api_give_hand(int src, int dst, std::vector<CardId> cards, const char* reason);
    // 【离间】虚拟【决斗】：a 视为对 b 使用【决斗】，不消耗实体牌、不可被无懈。
    void api_virtual_duel(int a, int b, const char* reason);
    // 手牌上限（用于【妄尊】等 HAND_LIMIT 修正后的实际值）
    int  api_hand_limit(int seat) const;

    // ---- S5.6：标准包装备（7 件）需要的补充 API ----
    // ★【青釭剑】本次结算无视目标角色的防具（InvalidityHook.from_armor 跳过）。
    void api_set_ignore_armor(int target);
    // ★【寒冰剑】防止本次伤害（伤害管线在"受到伤害时"之后据此判定 prevented）。
    void api_prevent_damage();
    // ★【贯石斧】响应虽已打出，仍强制本次结算进入"生效"阶段。
    void api_force_effect();
    // ★【青龙偃月刀】本次结算结束后，追加对 target 再使用一张【杀】（card）。
    //   为什么不在 effect 内直接递归调 run_card_settlement：会重入覆盖 settle_，
    //   破坏"逐目标 + 响应窗口"状态机。改为登记后由 continue_settlement 末尾统一发起。
    void api_queue_extra_sha(int src, int target, const CardId& c);
    // 判定区/装备区取牌（【枭姬】等判定用）：取某座位装备区第 slot 张牌
    const std::vector<CardId>& api_equip_slot(int seat, int slot) const;

    // ---- S5.6：4 个选择交互需要的补充 API ----
    // 【五谷丰登】亮出牌堆顶 n 张并从牌堆移入**处理区**（同一次结算内幂等：
    //   重复调用返回同一批，不会重复亮出）。结算结束时未被取走的部分
    //   由 flush_processing 自动置入弃牌堆——正是官方"剩余牌置入弃牌堆"。
    //   ★放在处理区而非临时容器：处理区是引擎既有概念，生命周期与本次结算一致。
    std::vector<CardId> api_reveal_deck(int n);
    // 【五谷丰登】目标角色取走亮出牌中的一张（从处理区摘除后进手牌）。
    //   返回 false = 该牌不在亮出的牌之中（视为伪造/已被取走）。
    bool api_take_revealed(int seat, CardId c);
    // 本次结算的目标数（【五谷丰登】亮出张数 X = 目标数）。
    int  api_current_target_count() const;
    // 【过河拆桥】弃置某角色**区域**里的指定一张牌（手牌/装备/判定区均可，官方为"区域"）。
    //   返回 false = 该牌不在其区域内。★必须按座位产生 CardsMove 时机，
    //   否则【连营】/【枭姬】不会触发（未知主体的移动不得触发——审查 A2）。
    bool api_discard_card_of(int seat, CardId c, const char* reason);
    // 【顺手牵羊】获得某角色**区域**里的指定一张牌（同上，官方为"区域"）。
    bool api_gain_card_of(int dst, int src, CardId c, const char* reason);

    // ---- S5.3：时机回调派发（逆时针 + 单角色优先级：武将技→装备技→出牌）----
    //  返回 true = 已挂起 Ask（需要玩家应答），调用方应停止继续结算
    bool fire_timing(Timing t, EffectCtx& ctx);
    // 从 from 起的逆时针座位序列（存活优先）
    std::vector<int> counter_clockwise_from(int from) const;

    // ---- 会话侧状态回写（B-STATE 红线，8.11）----
    //   trustee / fled / left_after_death 既影响表现又影响结算，权威在 Engine 内
    //   的 PlayerState；GameSession 的 Seat 只是镜像，**写入时必须同步调本函数**，
    //   禁止只改 Seat 不改 Engine——否则快照里的 trustee/fled 恒为 false，
    //   客户端永远看不到托管/逃跑状态，且 8.8 的全逃跑判定读不到 fled 而形同虚设。
    void set_player_flag(int seat, bool trustee, bool fled);
    void set_left_after_death(int seat, bool v);

    // ★P0-2（S5 精审）：对外重新评估胜负 —— fled 置位后由**会话层**调用，
    //   达成方案书 8.8⑤「所有真人逃跑 → 立即结束对局」。
    //   ★为什么放在 public：GameSession 不是 Engine 的友元，而全逃跑判定发生在
    //     会话层的 set_player_flag() 之后（会话才知道谁跑了）。修复前此处为
    //     private，session.cpp 调用报 "is private within this context"。
    void reevaluate_game_over();
    // ★P1-5（方案书 8.11 B13）：终局清理全部挂起 Ask，不触发 popped 监听。
    //   同理由 GameSession::end_game() 调用，必须 public。
    void cancel_all_asks();

private:
    // ---- 牌堆三区（8.3）----
    enum class DrawResult { OK, DRAW_EMPTY };
    DrawResult draw_cards(int seat, int n);
    void       discard_from_hand(int seat, std::vector<CardId> cards);
    // ★S5.4a 审查 A2：seat = 牌移动主体（-1 = 未知，此时**不产生** CardsMove* 时机）。
    //   未知主体的牌移动若照常 fire，"失去手牌后"类技能（连营/枭姬/伤逝）会被
    //   **任意人**的移动误触发。
    void       move_to_discard(CardId c, const char* reason,
                               CardArea from = CardArea::PROCESSING,
                               int seat = -1);
    void       move_hand_to_processing(int seat, CardId c, const char* reason);
    void       flush_processing(const char* reason);
    // ★P0-1（S5.4 审查）：延时锦囊**置入判定区**（不在此结算生效）。
    //   修复前 CardEffect::delayed 零读取、judge_area 零写入点，导致
    //   【乐不思蜀】立即跳过出牌阶段、【闪电】100% 命中 3 点雷伤（官方为黑桃 2~9）。
    //   牌必须先从处理区移出，否则结算结束的 flush_processing 会把它冲进弃牌堆。
    bool       enter_judge_area(int seat, CardId c);
    void       fire_game_start(Timing t, const char* reason);

    // ---- 回合/阶段（8.5）----
    void begin_turn();
    void end_turn();
    void advance_phase();
    void run_phase_draw();
    void run_phase_play();
    void run_phase_discard();

    // ---- 效果（8.3 CardEffect）----
    bool apply_card_effect(int seat, const CardId& c, const std::vector<int>& targets);
    void deal_damage(int from, int to, int amount, const CardId& src_card);
    void reduce_hp(int seat, int amount);
    void enter_dying(int seat);
    void on_death(int seat);
    void check_game_over();

    // ---- S5.3：伤害六要素管线 + 连环传导 + 判定 ----
    struct DamageCtx {
        int      from     = -1;
        int      to       = -1;
        int      amount   = 0;
        CardId   src_card;
        uint32_t property = 0;     // 0=普通 1=火 2=雷（标准包：闪电=雷）
        bool     prevented = false;
    };
    void run_damage_pipeline(DamageCtx& dc);
    void chain_spread(DamageCtx& dc, int actual_hp_loss);
    // 判定：翻一张判定牌，走 JudgeBegin / JudgeResultRevealed / JudgeEnd 三时机
    CardId run_judge(int seat, const char* reason);
    // ★S9 验收：**可恢复判定**。
    //   官方判定流程包含"改判窗口"（【鬼才】），它必须**同步阻塞本次判定**：
    //   若改判者是人，应答要跨越多个 step() 才回来。修复前 run_judge 不检查
    //   trigger_suspended_，判定照常结束，改判牌被存进全局槽，由**下一次**判定
    //   取用；随后 move_to_discard/detach_card 还会把那张牌从无关玩家手里抽走
    //   （1000 局对拍 seed=13604 step=537 实证：司马懿把 s7 的手牌当成了 s5 的
    //   判定替代牌）。现改为：
    //     · 改判窗口挂起时保存 PendingJudge，run_judge 返回空牌哨兵；
    //     · 各消费者（技能效果 / 延时锦囊 / 八卦阵）在看到哨兵后中止并记录续跑点；
    //     · 窗口关闭后由 step() 完成判定（判牌进处理区→JudgeEnd→弃牌堆），
    //       再恢复被中止的消费者。
    //   ★判定牌**先进入处理区**再判定：这样"弃置判定牌"只可能摘到真正的那张，
    //     不可能从手牌里误抓同 raw 的牌。
    CardId finish_pending_judge();
    void   capture_judge_consumer();
    StepResult resume_pending_judge();
    StepResult resume_skill_after_judge(const std::string& skill_id, EffectCtx ctx, CardId result);
    bool   processing_contains(CardId c);
    // 延时锦囊判定阶段（乐不思蜀 / 闪电）
    bool   run_phase_judge();
    //  处理一张延时锦囊的判定结果（命中/流转/生效）——判定可能被【鬼才】挂起，
    //  恢复后走同一实现，避免"判定完成但效果丢失"。
    void   settle_delayed_judge(int seat, CardId c, CardId jc);

    // ---- S5.3：牌使用结算（逐时机推进 + 响应窗口）----
    //  返回 true = 已挂起 Ask（等待应答）
    bool   run_card_settlement(int src, const CardId& c, const std::vector<int>& targets,
                               const std::string& view_as = std::string(),
                               int as_type = -1, int as_name = -1);
    // ★S5.4：转化牌（ViewAs）结算——实体牌 c 经 skill_id 转化为 (as_type, as_name)
    //   的虚拟牌后走**同一套**结算状态机。禁止为转化牌另起一条路径，
    //   否则无效性钩子/响应窗口/无懈窗口会绕过（S5.3 A2 教训）。
    bool   run_card_settlement_as(int src, const CardId& c, const std::vector<int>& targets,
                                  const std::string& skill_id, CardType as_type, uint8_t as_name);
    //  令牌对目标是否无效（InvalidityHook）
    bool   card_invalid_for(const EffectCtx& ctx) const;
    //  目标合法性（距离 + LegalityHook）
    bool   target_legal(int src, int tgt, CardType type, uint8_t name) const;

    // ---- Ask 构造与弹栈 ----
    uint64_t push_ask(const AskContext& ctx);
    void     pop_ask();
    bool     validate_answer(int seat, const AnswerPayload& ans) const;

    void push_event(sgs::GameEvent e);
    // ★T-2：盖章后实际入队（原 push_event 体）
    void push_event_impl(const GameEvent& e);
    void stamp_skill_id(GameEvent& e);
    // ★T-2：技能 id 盖章的 RAII 守卫。定义在 engine.cpp（**文件域**，非局部），
    //   供 execute_skill_now（技能执行）与 run_card_settlement_as（转化技结算）
    //   **共用**——只覆盖前者会让所有转化牌事件丢失 skill_id。
    //   ★声明为嵌套 struct 是为了拿到 Engine 的私有成员 skill_ctx_id_，
    //     同时不把它暴露到公共头文件之外污染命名空间。
    struct SkillStamp;
    // ★牌移动类事件的**镜像广播**入口（仅入队 + 通知监听者，**不** apply_event）。
    //   为什么必须分开：push_event 内部会调 state_.apply_event(e) 把事件
    //   **再执行一次**，而所有牌移动在引擎内都已手工完成（deck/hand/discard 直接改）。
    //   于是形成"双重应用"——摸牌时牌堆被多扣 n 张、弃牌时弃牌堆被 resize 凭空 +1，
    //   牌数持续丢失/膨胀却不报错（本轮实测：开局发牌后 108 张只剩 88 张）。
    //   ReduceHp / Death 等**依赖 apply 生效**的事件仍走 push_event。
    // ★T-2：改为**按值**并盖章（详见 engine.cpp 实现处注释）。
    void push_event_mirror(sgs::GameEvent e);
    // ★牌数不变量的强制保障：一张实体牌（CardId::raw 全局唯一）同一时刻
    //   **只能存在于一个区域**。所有"入区"（手牌/处理区/弃牌堆/判定区/装备）
    //   操作前必须先调用本函数把该牌从其它区域摘除。
    //   为什么需要：牌数不守恒是本阶段最难查的一类故障——不报错、无 ERROR 日志，
    //   只表现为"对局打不完"或"重连 fingerprint 对不上"。与其逐个调用点排查
    //   （本轮已试：回洗/重复弃牌/转化均非真凶，定位成本极高），不如在入口
    //   强制不变量——这是卡牌游戏服务端应有的兜底（权威态唯一）。
    void detach_card(const CardId& c);
    // 该牌是否已存在于"非牌堆/弃牌堆"区域（手牌/装备/判定/处理/私有区）。
    //   回洗（弃牌堆→牌堆）前用它过滤残留副本：若某张牌既在弃牌堆又在手牌，
    //   直接回洗会让牌堆里出现两张相同 raw → 牌数 +1。
    bool card_elsewhere(const CardId& c) const;

    GameConfig            cfg_;
    SgsRng&               rng_;
    std::unique_ptr<IModeRules> rules_;
    GameState             state_;
    std::vector<GameEvent> pending_events_;

    std::vector<PendingAsk> pending_stack_;
    std::map<int, std::vector<std::string>> hero_candidates_;
    std::vector<int>      hero_pick_pending_;
    bool                  all_hero_picked_ = false;
    // ★2026-11-24 官方选将流程：主公先选，选完再同时下发其余座位。
    //   hero_pick_lord_first_：本局是否采用「主公先行」；
    //   hero_pick_all_open_：其余座位的 HERO_PICK 是否已下发（防止重复下发）。
    bool                  hero_pick_lord_first_ = false;
    bool                  hero_pick_all_open_ = false;
    // 下发单个座位的 HERO_PICK 询问（start 与主公选完后共用）。
    void issue_hero_pick_ask(int seat);

    // 【杀】→ 目标响应【闪】的挂起上下文（S5.2；S5.3 起并入完整响应链）
    struct PendingShan { int src = -1; int dst = -1; CardId card; bool active = false; };
    PendingShan pending_shan_;

    std::function<void(const GameEvent&)> event_listener_;
    std::function<void(const PendingAsk&)> ask_listener_;
    std::function<void(const PendingAsk&)> ask_popped_listener_;
    std::function<uint64_t()>              seq_alloc_;

    bool over_ = false;
    int  winner_seat_ = -1;
    WinSide winner_side_ = WinSide::NONE;
    bool started_ = false;
    bool start_failed_ = false;
    std::string last_error_;
    std::vector<Phase> base_phase_list_;
    // S5.3：牌使用结算状态机（逐目标推进：无懈窗口 → 无效性 → 响应窗口 → 生效）
    struct Settlement {
        bool              active     = false;
        int               src        = -1;
        CardId            card;
        CardType          card_type  = CardType::BASIC;   // 当前结算牌的类型
        uint8_t           card_name  = 0;                 // 当前结算牌的牌名
        // ★S5.4：非空 = 本张牌经此转化技打出（实体卡仍是 card，虚拟牌是 card_type/name）
        std::string       view_as;
        // ★S5.4：【决斗】交替出杀：当前应出【杀】的座位（−1 = 非决斗/未开始）
        int               duel_responder = -1;
        int               duel_other     = -1;
        // ★S5.4：【铁骑】判定为红色 → 该目标不能使用【闪】响应此【杀】
        // ★A4（S5.4a 审查）：按**目标座位**记录，不是布尔。
        //   布尔会作用于整次结算的所有目标——【方天画戟】多目标【杀】时
        //   会让**全部**目标都不能出【闪】（官方只作用于被指定的那一个）。
        int               no_respond_target = -1;
        // ★S5.4b：【流离】本次结算的目标**改指**（−1 = 未转移）。
        //   在 CardBecomingTarget 时机内由技能调用 api_redirect_target 置位。
        int               redirect_target   = -1;
        // ★虚拟牌结算（【离间】）：不可被【无懈可击】抵消
        bool              no_wuxie          = false;
        // ★S5.4（补齐）：本目标是否已完成"主公技代打"询问。
        //   ★没有这个标记会**死循环**：代打询问结束后 settle_ 状态并未推进
        //     （stage 仍为 1），continue_settlement 下次进入会**再次** try_lord_call，
        //     于是同势力角色被反复询问同一件事（沙箱复现：同一座位被问 20 万次）。
        bool              lord_call_done    = false;
        // ★H-01（S5 精审）：本目标是否已做过**装备自动响应**（【八卦阵】判定）。
        //   与 lord_call_done 同理：没有这个标记会**死循环**——装备代答失败
        //   （判定非红）后 settle_ 状态未推进，下次进入 continue_settlement
        //   会再次判定，反复翻牌直到牌堆耗尽。
        bool              equip_respond_done = false;
        // ★S9 验收：装备代答（八卦阵）的判定因【鬼才】改判而挂起。
        //   恢复后不得**重新判定**（那会多翻一张牌），必须用已完成的判定结果续跑。
        bool              equip_judge_pending = false;
        // ★S5.6【青釭剑】：本次结算中**无视防具**的目标座位（−1 = 无）。
        //   按目标记录而非布尔：多目标【杀】时只作用于被指定的那一个。
        int               ignore_armor_target = -1;
        // ★S5.6【贯石斧】：true = 响应虽已打出，但强制进入"生效"阶段
        //   （弃两张牌令此【杀】依然生效）。由 CardResponded 时机内的技能置位。
        bool              force_effect     = false;
        // ★S5.6：卡牌**二次询问**（4 个选择交互）。
        //   second_asked_tgt 记录"已为哪个目标座位问过"；用**座位**而非布尔做判据，
        //   前进到下一个目标时天然失效，无需在所有 `++idx` 处手工重置
        //   （少一处漏重置就会静默跳过后续目标的询问）。
        int               second_asked_tgt = -1;
        // ★P1-8（S5 精审）：无懈链（"无懈的无懈"）。
        //   net  = 本次链条中已打出的【无懈可击】张数（奇数 = 锦囊被抵消，
        //          偶数 = 无懈被无懈抵消、锦囊正常生效）；
        //   depth= 链条深度（防无限套娃，上限 kWuxieMaxDepth）；
        //   last_seat = 上一张无懈的打出者（不能再对自己的无懈出无懈）。
        int               wuxie_net       = 0;
        int               wuxie_depth     = 0;
        int               wuxie_last_seat = -1;
        std::vector<CardId>   second_cards;
        std::vector<int32_t>  second_targets;
        int32_t              second_option  = -1;
        // ★S5.6【五谷丰登】：亮出的牌（已从牌堆移入处理区；结算结束时
        //   未被取走的剩余部分由 flush_processing 自动置入弃牌堆，符合官方）。
        std::vector<CardId>   revealed;
        std::vector<int>  targets;       // 逆时针序列（多目标按此逐个结算完）
        std::size_t       idx        = 0;
        int               stage      = 0;  // 0=无懈窗口 1=无效性/响应 2=生效
        int               need       = 1;  // 需打出的张数（无双②=2）
        int               played     = 0;
        std::size_t       wuxie_idx  = 0;  // 无懈窗口扫描下标
        bool              cancelled  = false;
        const CardEffect* eff        = nullptr;
    };
    Settlement settle_;
    // ---- 衍生事件栈（8.6：插入的事件先结算 / LIFO）----
    //   ★S5.3 落地：伤害/濒死/死亡/判定等**插入结算**统一压本栈，由
    //     drain_derived() 后发先结地排空；保证"伤害 → 濒死 → 死亡 → 奖惩"
    //     这类插入链在正确的层级被结算（S5.4 的天香转移/死亡奖惩链依赖此机制）。
    void push_derived_event(const GameEvent& e);
    bool drain_derived();          // 返回 true = 确实结算了至少一条衍生事件
    // 牌移动三时机（CardsMoveBegin / CardsMove / CardsMoveAfter）
    void fire_cards_move(int seat, CardArea from, CardArea to, int count, const char* reason);
    // S5.3：本回合被跳过的阶段（【乐不思蜀】跳过出牌阶段）
    std::vector<int> skipped_phases_;
    // ★S9：Cost.skip_phase 语义是"跳过**当前**阶段"（cost.h ⑥，【克己】）。
    //   skipped_phases_ 只覆盖"未来阶段"（乐不思蜀），不能表达当前阶段已开始的跳过；
    //   由 apply_cost 置位、step() 在应答/结算清空后消费（见两处实现注释）。
    bool skip_current_phase_ = false;
    StepResult continue_settlement();
    // S5.3：待结算事件栈（插入的事件先结算 / LIFO，权威规则 8.6）
    std::vector<GameEvent> event_stack_;
    // ---- S5.4：可询问触发技的"挂起 / 恢复"机制 ----
    //   ★为什么需要：fire_timing 是**同步**调用的（在伤害管线、结算状态机内部），
    //     而触发技按规则"时机到了可询问是否发动"。若不挂起就只能自动发动，
    //     玩家永远没有选择权；若直接 push_ask 而不挂起，调用方会继续往下跑，
    //     产生"一边等应答一边已结算完"的错乱。
    //   做法：fire_timing 挂起时置 trigger_suspended_ 并立即返回；
    //     各调用点（伤害管线 / continue_settlement / 相位函数）检查该标志后
    //     立刻 return；step() 因 pending_stack_ 非空自然返回 NEED_ANSWER；
    //     应答到来时 inject_answer 执行 pending_trigger_ 并清标志，继续推进。
    struct PendingTrigger {
        bool        active     = false;
        int         seat       = -1;
        std::string skill_id;
        EffectCtx   ctx;
        // ★S5.4（补齐）：true = 已答"是否发动"，正在等**二次询问**的应答
        //   （选目标 / 选牌 / 二选一 / 选花色）。此时 pending_trigger_ 仍 active，
        //   但栈顶 Ask 是 CHOOSE_* 而非 YES_NO，二者不会互相误吞。
        bool        awaiting_second = false;
        // ★P1-1（S5.4 审查）：二次询问的**阶段**（0=第一次，1=第二次已完成第一次）。
        //   【反间】需要两级：①周瑜选目标 → ②被选中的目标猜花色。
        //   两次的 decider 不同，一次询问无法表达，必须分阶段。
        int         second_stage = 0;
    };
    PendingTrigger pending_trigger_;
    bool trigger_suspended_ = false;
    // ★S9 验收：可恢复判定的状态（见 run_judge 声明处注释）。
    enum class JudgeConsumer { NONE, SKILL, DELAYED, BAGUA };
    struct PendingJudge {
        bool         active = false;
        int          seat   = -1;
        std::string  reason;
        CardId       original;          // 翻出的判定牌（已在处理区）
        CardId       final_card;        // 改判后的判定牌（未改判 == original）
        int          stage  = 0;        // 0=等改判窗口关闭 1=JudgeEnd 已触发 2=判定完成
        bool         replacement_event_sent = false;
        JudgeConsumer consumer = JudgeConsumer::NONE;
        // SKILL：被打断的技能效果（恢复时重跑该技能，判定结果由 override 提供）
        std::string  skill_id;
        EffectCtx    skill_ctx;
        // DELAYED：被打断的延时锦囊（已从判定区移除，等待判定结果）
        CardId       delayed_card;
    };
    PendingJudge pending_judge_;
    // 判定恢复后由 api_judge_card 一次性返回的已解算结果（不重新翻牌）。
    CardId judge_result_override_;
    bool   judge_result_override_valid_ = false;
    // 当前 api_judge_card 的调用方（引擎级消费者显式置位；技能效果由
    // cur_effect_ctx_ 自动识别）。必须在 run_judge 入口处恢复为 NONE。
    JudgeConsumer judge_consumer_ = JudgeConsumer::NONE;
    // 正在执行效果/预效果的 EffectCtx（按引用，效果可写 int_arg 记录续跑进度）。
    EffectCtx*    cur_effect_ctx_ = nullptr;
    // 已完成的判定结果（DELAYED/BAGUA 消费者在恢复后读取）。
    CardId completed_judge_result_;
    // 延时锦囊判定被挂起：牌已离开判定区，判定结果就绪后由 run_phase_judge 续跑。
    bool   delayed_judge_pending_ = false;
    CardId delayed_pending_card_;
    // ★S5.4（补齐）：技能本局累计计数表（key 由技能自行命名，如 "rende#2"）
    std::map<std::string, int> skill_counters_;
    // ★H-03：出牌阶段作用域计数器（key = "<seat>#<技能key>"），随回合清空。
    std::map<std::string, int> phase_counters_;
    // ★T-2：当前正在执行的技能 id（RAII 置位），供 push_event 给事件盖章。
    std::string skill_ctx_id_;
    // ★P0-5：回合级标记集合（begin_turn 清空），供"本回合已发动"判定
    std::set<std::string>     turn_flags_;
    // ★S5.4（补齐）：濒死**多窗口循环求桃**状态机。
    //   修复前 enter_dying() 是**同步自动扫描**出桃（不询问、不循环），
    //   玩家全程无选择权，且 hp 被多点到负数时只补 1 点。
    //   现改为：从濒死者起逆时针逐个压 RESPOND_TAO_SELF/OTHER 询问，
    //   出桃 → hp+1；hp 仍 <1 → 继续下一轮，直到救活或全员放弃 → 死亡。
    struct DyingCtx {
        bool             active   = false;
        int              seat     = -1;      // 濒死者
        std::size_t      idx      = 0;       // 当前询问到 order 的第几个
        std::vector<int> order;              // 逆时针序列（从濒死者开始，含本人）
        // 本轮是否有人出过桃：用于判断"再开一轮"还是"判死"。
        //   hp 被多点到负数（如 1 血受 2 伤 → hp=−1）时需要**多张**桃，
        //   一圈问完仍 <1 但本轮有人救 → 再开一轮；本轮无人救 → 死亡。
        bool             any_peach_this_round = false;
    };
    DyingCtx dying_;
    // 濒死时可当【桃】打出的牌（实体桃 + 转化技，如【急救】红牌当桃）
    // ★S9：可选输出与 option_cards 平行的转化信息。修复前只回牌、不回技能，
    //   求桃 Ask 的 option_viewas_skill 恒为空 → 客户端/应答侧无从得知
    //   "这张红牌可经【急救】当桃"，技能在引擎侧通了路、在应答侧仍用不出来。
    std::vector<CardId> dying_peach_options(
        int seat,
        std::vector<std::string>* viewas_out = nullptr,
        std::vector<uint8_t>* as_type_out = nullptr,
        std::vector<uint8_t>* as_name_out = nullptr) const;
    // 推进濒死求桃：压下一个 Ask；无人可救 → 触发死亡。返回 true = 已压 Ask（挂起）
    bool advance_dying();
    // ★S5.4（补齐）：主公技代打（激将/护驾）——询问同势力角色"是否代为打出"。
    //   修复前是 hook 内**自动代答**，其他玩家没有拒绝的机会。
    struct PendingLordCall {
        bool             active    = false;
        int              lord      = -1;      // 需要被代打的主公
        std::string      hook_id;
        uint8_t          need_name = 0;
        std::vector<int> order;               // 同势力候选（含其手上是否有该牌的过滤）
        std::size_t      idx       = 0;
        EffectCtx        ctx;
    };
    PendingLordCall lord_call_;
    // 响应窗口前尝试主公技代打；返回 true = 已压代打询问（挂起）
    bool try_lord_call(int seat, uint8_t need_name);
    // ★H-01（S5 精审）：【八卦阵】等"装备自动响应"入口（按装备 code 匹配，
    //   代答者是装备者本人）。详见 engine.cpp 实现处注释。
    bool try_equip_respond(int seat, uint8_t need_name);
    // 响应窗口：某座位（或代打者）确实打出了需要的牌（决斗换手 / 完成响应）
    void on_response_played(int responder);
    // 同一 (skill, seat, timing) 在一次结算/回合内只询问一次，防止恢复后重复询问
    std::vector<std::string> resolved_triggers_;
    std::string trigger_key(const std::string& skill_id, int seat, Timing t) const;
    // ★H-07：按目标独立计数的触发 key（"指定目标"类时机附加 target_seat）
    std::string trigger_key_for(const std::string& skill_id, int seat, Timing t,
                                int target_seat) const;
    // ★H-10：返回 true = 已挂起（压入二次询问等待应答）；false = 当场执行完毕。
    bool execute_skill_now(const SkillDef& sd, EffectCtx& ctx, bool allow_second_ask = true);

    // S5.4：ViewAs 候选枚举（USE_CARD 的 option_cards 里包含可转化的牌）
    void collect_viewas_options(int seat, AskContext& ctx) const;
    // S5.4：【决斗】交替出杀：向 seat 询问是否出【杀】；
    //   返回 true = 已下发 Ask（挂起）；false = 该方无【杀】，伤害已结算
    bool push_duel_ask(int seat);
    // S5.4：可用主动技（USE_SKILL）
    std::vector<const SkillDef*> active_skills_of_seat(int seat) const;

    // S5.3：持续效果登记表（end_timing + 到期座位，引擎统一清理，
    //       禁止技能自写定时器）
    struct PersistEntry {
        std::string      skill_id;
        int              source_seat = -1;
        PersistEndTiming end_timing = PersistEndTiming::UNTIL_CURRENT_TURN_END;
        bool             persist_after_skill_lost = false;
    };
    std::vector<PersistEntry> persist_effects_;
    void cleanup_persist_effects(Timing t, int seat);
    // S5.4：消耗支付产生的临时修正（【裸衣】少摸 /【突袭】跳过摸牌）
    int  draw_mod_ = 0;
    bool skip_draw_once_ = false;
    // ★S5.6【寒冰剑】：伤害是否被技能防止（伤害管线在"受到伤害时"后读取并清零）。
    bool damage_prevented_ = false;
    // ★S5.6【青龙偃月刀】：结算结束后追加的【杀】
    struct ExtraSha { int src = -1; int target = -1; CardId card; };
    ExtraSha extra_sha_;
    // ★S5.4：消耗的实际支付（与 CostExecutable 的"能否支付"配套，缺一不可）
    void apply_cost(const Cost& c, EffectCtx& ctx);
    int  round_start_seat_ = -1;
    int  turns_started_ = 0;
    bool turn_skipped_ = false;
    std::vector<SeatInput> seat_inputs_;
};

}  // namespace sgs
