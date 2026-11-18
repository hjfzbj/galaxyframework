// src/leaderboard/score_engine.cpp
//
// 实现见 score_engine.hpp 的设计说明。

#include "score_engine.hpp"

#include <algorithm>

#include "../plugin_internal.hpp"
#include "../player_profile.hpp"
#include "../room/mode_registry.hpp"
#include "galaxy_plugin.h"

namespace sgs_plugin {

// plugin_main.cpp 持有的全局档案表（global strand 访问，见该文件说明）。
extern ProfileStore g_profiles;

namespace {

// 该座位是否属于"获胜方"。
//   ★内奸（SPY）**自成一方**：只有 winner_side == SPY 才算内奸获胜。
bool is_winner(uint8_t role, uint8_t winner_side) {
    const auto ws = static_cast<sgs::WinSide>(winner_side);
    if (ws == sgs::WinSide::DRAW || ws == sgs::WinSide::NONE) return false;
    switch (static_cast<sgs::RoleId>(role)) {
        case sgs::RoleId::LORD:
        case sgs::RoleId::LOYAL:
            return ws == sgs::WinSide::LORD_LOYAL;
        case sgs::RoleId::REBEL:
            return ws == sgs::WinSide::REBEL;
        case sgs::RoleId::SPY:
            return ws == sgs::WinSide::SPY;
        default:
            return false;
    }
}

}  // namespace

// 按模式取积分规则。
//   ★方案书 10.1：新玩法模式 = score_rules 增键 + GameMode 引用，**零代码**。
//   故此处**不做模式串硬编码匹配**，而是：
//       ① 用 mode_key 查 ModeRegistry → 取 GameMode::score_rule（规则键）
//       ② 用该规则键在 score_rules 动态表里查表
//   查不到才回落 normal 并 WARN。
//   PVE 不再靠 pve_mode() 硬判：由规则自身的 enabled=false 决定（配置驱动，
//   也允许"非 PVE 载体复用 PVE 规则"）。pve 参数仅保留作兜底。
const ScoreRuleSet& rules_for_mode(const std::string& mode_key, bool pve) {
    const ScoreRulesConfig& r = config().score_rules;

    std::string rule_key;
    const GameMode* m = ModeRegistry::instance().lookup(mode_key);
    if (m != nullptr && !m->score_rule.empty()) {
        rule_key = m->score_rule;
    }
    if (rule_key.empty() && pve) rule_key = "identity_pve";
    if (rule_key.empty()) rule_key = "identity_normal";

    const ScoreRuleSet* hit = r.find(rule_key);
    if (hit != nullptr) return *hit;

    log_warn("score: mode '%s' -> score_rule '%s' not found in score_rules, "
             "fallback to identity_normal", mode_key.c_str(), rule_key.c_str());
    return r.normal;
}

std::vector<ScoreSeatResult> compute_deltas(const ScoreRuleSet& rules,
                                            uint8_t winner_side,
                                            const std::vector<ScoreSeatInput>& seats) {
    std::vector<ScoreSeatResult> out;
    out.reserve(seats.size());

    // ① 该模式不积分（PVE 固定 false）→ 全 0，且不进榜单、不计战绩。
    if (!rules.enabled) {
        for (const auto& s : seats) {
            ScoreSeatResult r;
            r.seat = s.seat;
            r.player_id = s.player_id;
            out.push_back(r);
        }
        return out;
    }

    for (const auto& s : seats) {
        ScoreSeatResult r;
        r.seat = s.seat;
        r.player_id = s.player_id;

        // ② AI 座位：不调任何榜单 API、不计战绩（方案书 10.1）。
        //    ★AI 没有 player_id 概念，写入榜单会污染真实玩家排名。
        if (s.is_ai || s.player_id <= 0) {
            out.push_back(r);
            continue;
        }

        // ★B-6：身份未知（UNKNOWN/255）时不扣分、不计战绩。
        //   正常对局不会出现；一旦出现说明身份未分配或数据异常，
        //   按 lose 扣分会造成"莫名其妙被扣分"，故取 0 且不计战绩。
        if (static_cast<sgs::RoleId>(s.role) == sgs::RoleId::UNKNOWN) {
            out.push_back(r);
            continue;
        }

        r.counted = true;   // 真人真局 → 计入战绩

        // ③ 逃跑：与阵营胜负无关，单独按"输局同额"扣分（方案书 10.1）。
        if (s.fled) {
            r.delta = rules.flee_delta();
            r.win   = false;
            out.push_back(r);
            continue;
        }

        // ④ 平局/未结束：无人加减分（但战绩仍计入总局数）。
        const auto ws = static_cast<sgs::WinSide>(winner_side);
        if (ws == sgs::WinSide::DRAW || ws == sgs::WinSide::NONE) {
            r.delta = 0;
            r.win   = false;
            out.push_back(r);
            continue;
        }

        // ⑤ 按身份 × 胜负取值。
        //    ★内奸用 spy_win / spy_lose，其余用 win / lose。
        const bool win = is_winner(s.role, winner_side);
        r.win = win;
        if (static_cast<sgs::RoleId>(s.role) == sgs::RoleId::SPY) {
            r.delta = win ? rules.spy_win : rules.spy_lose;
        } else {
            r.delta = win ? rules.win : rules.lose;
        }
        out.push_back(r);
    }
    return out;
}

int64_t apply_score(const char* board, int32_t player_id, int64_t delta, int32_t floor) {
    if (g_api_ == nullptr || board == nullptr || player_id <= 0) return -1;
    if (g_api_->getScore == nullptr || g_api_->updateScore == nullptr) return -1;

    // ① 读旧分（global-only）。getScore 返回 0 = 不在榜，此时 out **不写入**，
    //    故必须先初始化为 0（方案书 10.2 明确禁止读取未写入的 out）。
    int64_t old_score = 0;
    const int32_t in_board = g_api_->getScore(board, player_id, &old_score);
    if (in_board == 0) old_score = 0;

    // ② 算新分：floor 兜底，不出负数分。
    int64_t new_score = old_score + delta;
    if (new_score < floor) new_score = floor;

    // ③ 写入：★一律 remove + updateScore，绕开 best policy。
    //    已在榜且分数变差时，直接 updateScore 会被 best policy 静默丢弃
    //    （表现为"分数只涨不跌"）；先 remove 让它走 "New player" 分支直接 putScore。
    if (g_api_->removePlayerFromLeaderboard != nullptr) {
        g_api_->removePlayerFromLeaderboard(board, player_id);
    }
    g_api_->updateScore(board, player_id, new_score, nullptr, 0);

    // ④ 复核：榜满（max_size 容量策略）时 updateScore 可能被拒，玩家会掉出榜单。
    //    命中则重试一次；仍失败记 ERROR（不阻断，下次对局自然回补）。
    int64_t check = 0;
    const int32_t ok = g_api_->getScore(board, player_id, &check);
    if (ok == 0 && new_score > 0) {
        g_api_->updateScore(board, player_id, new_score, nullptr, 0);
        int64_t again = 0;
        if (g_api_->getScore(board, player_id, &again) == 0) {
            log_error("apply_score: player %d lost from board '%s' after write "
                      "(new_score=%lld, old=%lld, delta=%lld)",
                      player_id, board, static_cast<long long>(new_score),
                      static_cast<long long>(old_score),
                      static_cast<long long>(delta));
            return -1;
        }
        check = again;
    }
    log_info("score: player %d %lld -> %lld (delta=%lld, board=%s)",
             player_id, static_cast<long long>(old_score),
             static_cast<long long>(check), static_cast<long long>(delta), board);
    return check;
}

void record_stats(int32_t player_id, uint8_t role, bool win, bool fled) {
    if (player_id <= 0) return;
    PlayerProfile* p = g_profiles.find_rw(player_id);
    if (p == nullptr) {
        // ★用 find_rw 而非 get()：无档案（未创建昵称）时不凭空造一条，
        //   避免 onPlayerSave 持久化出垃圾条目（0x1004 的同一教训）。
        return;
    }
    codec::PlayerStats& st = p->stats;
    ++st.total_games;
    if (fled) ++st.flee_count;
    if (win) ++st.wins;
    switch (static_cast<sgs::RoleId>(role)) {
        case sgs::RoleId::LORD:
            ++st.lord_games;  if (win) ++st.lord_wins;  break;
        case sgs::RoleId::LOYAL:
            ++st.loyalist_games; if (win) ++st.loyalist_wins; break;
        case sgs::RoleId::REBEL:
            ++st.rebel_games; if (win) ++st.rebel_wins; break;
        case sgs::RoleId::SPY:
            ++st.spy_games;   if (win) ++st.spy_wins;   break;
        default: break;
    }
    // ★S7 对账基准：把"本次结算后榜单里的分数"写进档案快照。
    //   PlayerStats 只有局数/胜场，与榜单积分不同量纲，无法用于对账；
    //   积分快照才是可比口径（方案书 10.2 对账）。
    p->score_snapshot = get_score_or_zero(config().leaderboard.board_name.c_str(),
                                          player_id);
    p->score_snapshot_valid = true;

    if (g_api_ != nullptr && g_api_->markDirty != nullptr) {
        g_api_->markDirty(player_id);
    }
}

int64_t get_score_or_zero(const char* board, int32_t player_id) {
    if (g_api_ == nullptr || g_api_->getScore == nullptr) return 0;
    if (board == nullptr || player_id <= 0) return 0;
    int64_t out = 0;
    if (g_api_->getScore(board, player_id, &out) == 0) return 0;
    return out;
}

}  // namespace sgs_plugin
