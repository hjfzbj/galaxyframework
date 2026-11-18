// sgs_core/include/sgs/imode_rules.h —— 模式规则分派层（方案书 8.6.2，S5.2 交付）
//
// ★为什么必须有这一层：身份局 / PVE / 竞技场 / 1v1 / 2v2 的差异（身份分配规则、
//   选将流程、开局修正、胜负判定）**必须全部通过本接口调用**，
//   `engine.cpp` 与 `session.cpp` 内**不得出现任何模式标识分支**。
//
// ★CI 红线（8.6.2）：对引擎与会话两个 .cpp 执行"模式标识串"grep，命中数必须为 0。
//   sgs_core/src/modes/*.cpp 是规则实现文件，允许出现模式字符串，不在 grep 路径内。
//
// ★本头文件不得出现模式标识字面量（它会被引擎与会话的 .cpp 包含，
//   否则 grep 会在包含链上游命中）。故下文的 grep 命令只写"模式标识串"占位描述。
#pragma once
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "sgs/game_state.h"
#include "sgs/rng.h"

namespace sgs {

// 胜负判定结果（judge 返回值）
enum class WinSide : uint8_t {
    NONE = 255,        // 未结束
    LORD_LOYAL = 0,    // 主公 + 忠臣
    REBEL = 1,
    SPY = 2,           // 内奸
    DRAW = 3
};

class IModeRules {
public:
    virtual ~IModeRules() = default;

    // ① 身份/阵营分配（在选将之前）。PVE 与竞技场在此置各自阵营。
    virtual void assign_roles(GameStateData& d, SgsRng& rng) = 0;

    // ② 选将候选池构造（每人 3 选 1；主公候选 = 主公技武将 + 随机 2 名）。
    //    结果写入 out_candidates[seat]（**已按 hero_id 字典序排序**——
    //    超时默认取首位才能可重现，见 8.9.2 / B6）。
    //    已选中的武将从内部剩余池中移除，保证一局内武将不重复。
    virtual void setup_hero_selection(GameStateData& d, SgsRng& rng,
                                      std::map<int, std::vector<std::string>>& out_candidates) = 0;

    // ③ 开局修正（8.5 三时机的②）：主公体力上限 +1 等。在选将完成后、发牌前调用。
    virtual void apply_start_modifiers(GameStateData& d) = 0;

    // ④ 胜负判定：返回 NONE 表示对局未结束。每次阵亡后由引擎调用。
    virtual WinSide judge(const GameStateData& d) = 0;

    // ⑤ 模式标识（仅用于日志/战报；★禁止被 engine/session 用于分支判断）
    virtual const char* mode_id() const = 0;

    // ⑥ PVE 类模式标记：true 表示该模式的 AI 座位由简版 trustee 代答
    virtual bool ai_seats_enabled() const { return false; }

    // ⑦ 选将完成后是否立即分发起始手牌（方案书 8.6.2 ⑤）。
    //    默认 true（身份局/PVE/竞技场）；1v1 等多轮禁-选模式可返回 false，
    //    由模式实现自行控制 hero_pick_pending_ 清空时机。
    virtual bool deal_hands_after_hero_pick() const { return true; }

    // ===== 8.16.5 补齐接口（本阶段只加不改，默认实现 = 当前身份局行为）=====
    // 为什么现在补：现在补 = 加虚函数；不补 = 扩展 1V1/3V3/国战时只能在卡牌效果里
    // 写模式分支（违反 CI 红线）或改引擎目标选择逻辑（大换血）。

    // ⑧ 队友关系（缺口 #1）：a 与 b 是否同阵营。
    //    默认按 RoleId 判定（身份局口径）；2v2/3V3/国战各自覆写。
    //    默认实现内联于此，避免为「只加不改」引入新的 .cpp（无需改构建清单）。
    virtual bool is_ally(const GameStateData& d, int a, int b) const {
        if (a == b) return true;
        if (a < 0 || b < 0) return false;
        const auto& ps = d.players;
        if (static_cast<std::size_t>(a) >= ps.size() ||
            static_cast<std::size_t>(b) >= ps.size()) return false;
        const RoleId ra = ps[static_cast<std::size_t>(a)].role;
        const RoleId rb = ps[static_cast<std::size_t>(b)].role;
        // 身份局口径：主公与忠臣同阵营；反贼之间同阵营；内奸与任何人都非同阵营。
        if (ra == RoleId::LORD && rb == RoleId::LOYAL) return true;
        if (ra == RoleId::LOYAL && rb == RoleId::LORD) return true;
        if (ra == RoleId::LOYAL && rb == RoleId::LOYAL) return true;
        if (ra == RoleId::REBEL && rb == RoleId::REBEL) return true;
        return false;
    }

    // ⑨ 目标范围（缺口 #2）：返回 seat 使用某牌时的合法目标集合（已排序）。
    //    1V1 覆写为"对手"；3V3 覆写为"队列 + 方向"。
    //    ★H-05 / A-4（S5 精审）：默认实现**必须包含 seat 自己**。
    //      修复前排除自己，而 Query::can_use() 以 `!legal_targets(...).empty()`
    //      判定"这张牌能不能用"，导致【桃】在"其他存活角色均已满血（或只剩自己）"
    //      时候选域为空 → can_use=false → 出牌阶段的 option_cards 里**根本不出现
    //      【桃】** → **自己受伤时无法对自己使用桃**（桃最核心的用法）。
    //      "自己能不能被指定"应由 Query::is_legal_target() 统一过滤：
    //      【杀】/锦囊分支已有 `tgt != src` 判据，【桃】分支只判 `hp < max_hp`（含自己）。
    //      ★这一处改动同时修掉 P0，并让所有模式实现者不再踩"默认排除自己"的坑。
    virtual std::vector<int> legal_targets(const GameStateData& d, int seat,
                                           const std::string& card_code) const {
        (void)card_code;
        (void)seat;      // ★默认实现不区分座位：候选域是"全体存活者（含自己）"
        std::vector<int> out;
        for (std::size_t i = 0; i < d.players.size(); ++i) {
            if (!d.players[i].alive) continue;
            out.push_back(static_cast<int>(i));      // ★含 seat 自己
        }
        return out;
    }

    // ⑩ 每座位武将数（缺口 #3）：默认 1；国战返回 2（双将）。
    virtual int heroes_per_seat() const { return 1; }

    // ⑪ 模式参数（缺口 #4）：按 key 取整型参数，未定义时返回 def。
    //    3V3【无中生有】X 值等走此通道，避免把数值硬编码进卡牌效果。
    virtual int param(const char* key, int def) const { (void)key; return def; }

    // ⑫ 结算方向（缺口 #5）：true 表示南蛮/万箭/桃园需先选结算方向（3V3）。
    virtual bool directional_settlement() const { return false; }
};

// 工厂：由模式标识字符串选实现（构造期的**唯一**分支点，允许出现模式字符串）。
//   lord_choice = cfg.hero_pick_lord_choice（主公最终下发的候选数，默认 3）。
//   ★不直接传 GameConfig：engine.h 包含本头文件，此处再包含 engine.h 会成环，
//     故只传模式实现真正需要的标量子段（8.6.2「构造期取快照」的等价落地）。
// 定义于 sgs_core/src/modes/identity_rules.cpp（不在 CI grep 路径内）。
// ★P2-1：tbl = 配置注入的身份配比表（seat_count → {主/忠/反/内}）；
//   为空时规则侧回退内置缺省表，行为与修复前一致。
std::unique_ptr<IModeRules> make_mode_rules(const std::string& mode_key, int lord_choice = 3,
                                            const std::map<int, IdentityRow>& tbl = {});

}  // namespace sgs
