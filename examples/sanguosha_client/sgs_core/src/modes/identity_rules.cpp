// sgs_core/src/modes/identity_rules.cpp —— 身份局规则实现（方案书 8.6.2 / 8.4 / 8.5）
//
// ★本文件是**规则实现文件**，允许出现模式字符串（不在 8.6.2 的 CI grep 路径内）。
//   engine.cpp / session.cpp 只能通过 IModeRules 接口调用本文件的逻辑。
#include <algorithm>

#include "sgs/hero_db.h"
#include "sgs/imode_rules.h"

namespace sgs {
namespace {

// 身份分配表（标准身份局；按座位数）。官方标准版配置：
//   4 人：1 主 1 忠 1 反 1 内      5 人：1 主 1 忠 2 反 1 内
//   6 人：1 主 1 忠 3 反 1 内      7 人：1 主 2 忠 3 反 1 内
//   8 人：1 主 2 忠 4 反 1 内
void role_counts(int seat_count, int& loyal, int& rebel, int& spy) {
    loyal = 1; spy = 1;
    switch (seat_count) {
        case 3:  rebel = 1; spy = 1; loyal = 0; break;
        case 4:  rebel = 1; break;
        case 5:  rebel = 2; break;
        case 6:  rebel = 3; break;
        case 7:  loyal = 2; rebel = 3; break;
        case 8:  loyal = 2; rebel = 4; break;
        default: loyal = 2; rebel = seat_count - 4; break;   // 兜底：≥4 时
    }
    if (loyal < 0) loyal = 0;
    if (rebel < 1) rebel = 1;
    if (spy < 0) spy = 0;
}

// ★P2-1（S5 精审）：**优先**读配置注入的身份配比表，命中即返回；
//   未命中（配置缺失/未注入）才回退内置 switch —— 保证"配置驱动"落地的同时
//   不引入"配置缺失就开不了局"的新风险。
//   ★校验：四项之和必须等于 seat_count，否则视为脏配置、继续回退（宁可用缺省表，
//     也不能让身份发不完整导致对局无法判定胜负）。
bool role_counts_from_table(const std::map<int, IdentityRow>& tbl, int seat_count,
                            int& loyal, int& rebel, int& spy) {
    auto it = tbl.find(seat_count);
    if (it == tbl.end()) return false;
    const IdentityRow& r = it->second;
    if (r.lord + r.loyal + r.rebel + r.spy != seat_count) return false;
    if (r.lord != 1 || r.loyal < 0 || r.rebel < 1 || r.spy < 0) return false;
    loyal = r.loyal; rebel = r.rebel; spy = r.spy;
    return true;
}

// 身份局规则：identity_normal（普通场）与 identity_arena（竞技场）共用同一套身份逻辑，
// 二者差异仅在积分/匹配（插件层），对局内规则完全一致。
// ★8.8 第 5 条「全逃跑」判定（此前 8.10 只定义 per-seat fled 标记、
//   未定义整局判定触发条件，8.8 已补全）：
//   alive==true 的座位中 fled==true 的数量 >= 存活人数 − 1 → 立即结束对局，
//   winner_side = DRAW(3)，无人获胜（唯一未逃跑者不判胜也不判负）。
//   ★必须要求 fled_alive >= 1：否则"只剩 1 名存活者"时 0 >= 0 成立，
//     会在主公单挑残局/终局前一刻误判平局。
//   ★fled 由 GameSession 经 Engine::set_player_flag 同步进 PlayerState
//     （B-STATE 红线：Seat 只做镜像，禁止只改 Seat 不改 Engine）。
WinSide judge_all_fled(const GameStateData& d) {
    int alive_n = 0, fled_alive = 0;
    for (const auto& p : d.players) {
        if (!p.alive) continue;
        ++alive_n;
        if (p.fled) ++fled_alive;
    }
    if (fled_alive >= 1 && fled_alive >= alive_n - 1) return WinSide::DRAW;
    return WinSide::NONE;
}

class IdentityRules : public IModeRules {
public:
    IdentityRules(const char* mid, int lord_choice,
                  const std::map<int, IdentityRow>& tbl = {})
        : mid_(mid), lord_choice_(lord_choice), identity_table_(tbl) {}

    void assign_roles(GameStateData& d, SgsRng& rng) override {
        if (d.seat_count <= 0) return;
        d.lord_seat = rng.rand_int(0, d.seat_count - 1);
        int loyal = 1, rebel = 2, spy = 1;
        // ★P2-1：优先用配置表，未命中才走内置缺省
        if (!role_counts_from_table(identity_table_, d.seat_count, loyal, rebel, spy))
            role_counts(d.seat_count, loyal, rebel, spy);
        std::vector<RoleId> pool;
        pool.push_back(RoleId::LOYAL);
        for (int i = 0; i < loyal; ++i) pool.push_back(RoleId::LOYAL);
        for (int i = 0; i < rebel; ++i) pool.push_back(RoleId::REBEL);
        for (int i = 0; i < spy; ++i)   pool.push_back(RoleId::SPY);
        // pool 已含 1 个 LOYAL，上面又 push 了 loyal 个 → 去掉多余
        pool.erase(pool.begin());
        rng.shuffle(pool);
        int k = 0;
        for (int s = 0; s < d.seat_count; ++s) {
            PlayerState& p = d.players[static_cast<std::size_t>(s)];
            if (s == d.lord_seat) {
                p.role = RoleId::LORD;
                p.role_revealed = true;                 // 主公开局即亮明（8.8）
            } else {
                p.role = (k < static_cast<int>(pool.size())) ? pool[static_cast<std::size_t>(k)] : RoleId::REBEL;
                ++k;
            }
        }
    }

    void setup_hero_selection(GameStateData& d, SgsRng& rng,
                              std::map<int, std::vector<std::string>>& out_candidates) override {
        out_candidates.clear();
        std::vector<std::string> remaining = all_hero_ids();          // 已排序（map）
        std::vector<std::string> lord_pool = lord_hero_ids();         // 主公技武将（标准包 3 将）
        std::vector<std::string> non_lord;
        for (const auto& h : remaining) {
            if (std::find(lord_pool.begin(), lord_pool.end(), h) == lord_pool.end())
                non_lord.push_back(h);
        }
        // 主公候选池 = 主公技武将 + 随机 2 名 = 5（8.4）
        //   ★8.4：池 5 张 → **随机抽 3 张下发**，主公 3 选 1
        //     （hero_pick_lord_pool_size=5 / hero_pick_lord_choice=3）。
        //     修复前直接把 5 张池整体下发给主公，AskPush.hero_candidates 长度为 5，
        //     与方案书"列表长度=3、min/max_choose=1/1"的契约不一致，
        //     客户端若按 3 张布局渲染会错位，且主公选将优势偏大。
        const auto extra = rng.sample(non_lord, 2);
        lord_pool.insert(lord_pool.end(), extra.begin(), extra.end());
        std::sort(lord_pool.begin(), lord_pool.end());
        const std::size_t lord_choice = (lord_choice_ > 0)
                                            ? static_cast<std::size_t>(lord_choice_) : 3u;
        if (lord_pool.size() > lord_choice) lord_pool = rng.sample(lord_pool, lord_choice);

        // ★候选池**按座位无放回分配**，保证一局内不会出现重复武将
        //   （官方标准版 27 将即为"不重复分配"设计；同将局无法演示多技能交互）。
        for (int s = 0; s < d.seat_count; ++s) {
            std::vector<std::string> cand;
            if (s == d.lord_seat) {
                cand = lord_pool;
                for (const auto& h : cand)
                    remaining.erase(std::remove(remaining.begin(), remaining.end(), h), remaining.end());
            } else {
                cand = rng.sample(remaining, 3);
                for (const auto& h : cand)
                    remaining.erase(std::remove(remaining.begin(), remaining.end(), h), remaining.end());
            }
            std::sort(cand.begin(), cand.end());   // ★字典序排序：超时默认取首位才可重现（B6）
            out_candidates[s] = cand;
        }
    }

    void apply_start_modifiers(GameStateData& d) override {
        if (d.lord_seat < 0 || d.lord_seat >= d.seat_count) return;
        PlayerState& lp = d.players[static_cast<std::size_t>(d.lord_seat)];
        lp.max_hp += 1;                 // 主公体力上限 +1（8.5 三时机②）
        lp.hp = lp.max_hp;
    }

    WinSide judge(const GameStateData& d) override {
        if (const WinSide af = judge_all_fled(d); af != WinSide::NONE) return af;
        bool lord_alive = false;
        int  rebel_alive = 0, other_alive = 0;   // ★spy_alive 已由 spy_isolated（走 is_ally）取代
        for (const auto& p : d.players) {
            if (!p.alive) continue;
            ++other_alive;
            if (p.role == RoleId::LORD)  lord_alive = true;
            if (p.role == RoleId::REBEL) ++rebel_alive;
        }
        // ★8.16.5 ⑧ 接线（S5.6 P1-1）："孤立存活者"经 **is_ally** 表达。
        //   身份局口径下内奸与任何人都非队友 → spy_isolated 恒等于原 spy_alive，
        //   与直接用 spy_alive **完全等价**（零行为变更）。
        //   ★意义：2v2/3V3/国战只需覆写 is_ally，本判定自动切换为各自阵营口径，
        //     不必改动胜负逻辑（方案书 8.16.5 要避免的"大换血"）。
        int spy_isolated = 0;
        for (std::size_t i = 0; i < d.players.size(); ++i) {
            const PlayerState& pi = d.players[i];
            if (!pi.alive || pi.role != RoleId::SPY) continue;
            bool has_ally = false;
            for (std::size_t j = 0; j < d.players.size(); ++j) {
                if (i == j || !d.players[j].alive) continue;
                if (is_ally(d, static_cast<int>(i), static_cast<int>(j))) { has_ally = true; break; }
            }
            if (!has_ally) ++spy_isolated;
        }
        if (!lord_alive) {
            // ★P2-2（S5 精审）：方案书 8.8①"存活者是**内奸集的非空子集**
            //   （无论 1 个或多个）→ 内奸胜"。修复前条件是
            //   `other_alive == 1 && spy_isolated == 1`，多内奸（如 8 人局
            //   只剩 2 个内奸）时 other_alive==2 不成立 → **误判反贼胜**，
            //   与权威规则相反（内奸本就要活到最后）。
            //   正确判据：主公已阵亡 且 所有其他存活者**全为内奸**。
            if (other_alive >= 1) {
                bool all_spy = true;
                for (const auto& p : d.players) {
                    if (!p.alive || p.role == RoleId::LORD) continue;
                    if (p.role != RoleId::SPY) { all_spy = false; break; }
                }
                if (all_spy) return WinSide::SPY;
            }
            return WinSide::REBEL;
        }
        if (rebel_alive == 0 && spy_isolated == 0) return WinSide::LORD_LOYAL;
        return WinSide::NONE;
    }

    const char* mode_id() const override { return mid_; }
    bool        ai_seats_enabled() const override { return false; }

private:
    const char* mid_;
    int         lord_choice_ = 3;      // 构造期快照（cfg.hero_pick_lord_choice）
    std::map<int, IdentityRow> identity_table_;   // ★P2-1：配置注入的身份配比表
};

// PVE 人机对战（identity_pve）：1 真人（主公，固定 seat 0）+ N−1 AI（反贼）。
// 与身份局的差异全在本文件内，engine/session 无分支。
class PveRules : public IModeRules {
public:
    explicit PveRules(int lord_choice) : lord_choice_(lord_choice) {}

    void assign_roles(GameStateData& d, SgsRng&) override {
        d.lord_seat = 0;                       // PVE：真人恒为 seat 0（7.3.2）
        for (int s = 0; s < d.seat_count; ++s) {
            PlayerState& p = d.players[static_cast<std::size_t>(s)];
            if (s == 0) { p.role = RoleId::LORD; p.role_revealed = true; }
            else        { p.role = RoleId::REBEL; }
        }
    }

    void setup_hero_selection(GameStateData& d, SgsRng& rng,
                              std::map<int, std::vector<std::string>>& out_candidates) override {
        out_candidates.clear();
        std::vector<std::string> remaining = all_hero_ids();
        // ★P2-3（S5 精审·裁定为**改代码对齐 8.4**）：修复前 PVE 真人（seat 0）
        //   的候选池**只有 3 个主公技武将**（刘备/曹操/孙权），被锁死在三选一；
        //   而方案书 8.4 的身份局口径是"主公池 = 主公技武将 + 随机 2 名 = 5 →
        //   抽 3 下发"。PVE 与身份局本就共用同一套选将逻辑，此处不一致会
        //   让"PVE 练手 → 打身份局"的玩家体验割裂（PVE 只能玩主公将）。
        //   现与 IdentityRules 完全同口径：主公技武将 + 随机 2 名 = 5 → 抽 3。
        std::vector<std::string> lord_pool = lord_hero_ids();
        {
            std::vector<std::string> non_lord;
            for (const auto& h : remaining) {
                if (std::find(lord_pool.begin(), lord_pool.end(), h) == lord_pool.end())
                    non_lord.push_back(h);
            }
            const auto extra = rng.sample(non_lord, 2);
            lord_pool.insert(lord_pool.end(), extra.begin(), extra.end());
            std::sort(lord_pool.begin(), lord_pool.end());
            const std::size_t lc = (lord_choice_ > 0) ? static_cast<std::size_t>(lord_choice_) : 3u;
            if (lord_pool.size() > lc) lord_pool = rng.sample(lord_pool, lc);
        }
        for (int s = 0; s < d.seat_count; ++s) {
            std::vector<std::string> cand;
            if (s == 0) {
                cand = lord_pool;                       // ★P2-3：与身份局同口径（5→3）
                std::sort(cand.begin(), cand.end());
                for (const auto& h : cand)
                    remaining.erase(std::remove(remaining.begin(), remaining.end(), h), remaining.end());
            } else {
                cand = rng.sample(remaining, 3);
                for (const auto& h : cand)
                    remaining.erase(std::remove(remaining.begin(), remaining.end(), h), remaining.end());
                std::sort(cand.begin(), cand.end());
            }
            out_candidates[s] = cand;
        }
    }

    void apply_start_modifiers(GameStateData& d) override {
        if (d.seat_count <= 0) return;
        PlayerState& lp = d.players[0];
        lp.max_hp += 1;
        lp.hp = lp.max_hp;
    }

    WinSide judge(const GameStateData& d) override {
        if (const WinSide af = judge_all_fled(d); af != WinSide::NONE) return af;
        bool lord_alive = false;
        int  rebel_alive = 0;
        for (const auto& p : d.players) {
            if (!p.alive) continue;
            if (p.role == RoleId::LORD)  lord_alive = true;
            if (p.role == RoleId::REBEL) ++rebel_alive;
        }
        if (!lord_alive) return WinSide::REBEL;
        if (rebel_alive == 0) return WinSide::LORD_LOYAL;
        return WinSide::NONE;
    }

    const char* mode_id() const override { return "identity_pve"; }
    bool        ai_seats_enabled() const override { return true; }

private:
    int         lord_choice_ = 3;
};

}  // namespace

// 工厂：★构造期的唯一模式分支点（仅本文件允许出现模式字符串）
std::unique_ptr<IModeRules> make_mode_rules(const std::string& mode_key, int lord_choice,
                                           const std::map<int, IdentityRow>& tbl) {
    if (mode_key == "identity_pve")   return std::unique_ptr<IModeRules>(new PveRules(lord_choice));
    if (mode_key == "identity_arena") return std::unique_ptr<IModeRules>(new IdentityRules("identity_arena", lord_choice, tbl));
    return std::unique_ptr<IModeRules>(new IdentityRules("identity_normal", lord_choice, tbl));   // 默认普通场
}

}  // namespace sgs
