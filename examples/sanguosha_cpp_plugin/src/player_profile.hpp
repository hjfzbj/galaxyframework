// src/player_profile.hpp
//
// 玩家档案 blob（方案书 5.2，onPlayerSave / onPlayerLoaded 的持久化内容）。
//
// 【⚠️ 两个钩子都会重入，必须幂等（方案书 5.2 红线）】
//   - `onPlayerLoaded` **不是"玩家登录"语义**：框架对不在在线表的玩家执行
//     钱包类操作时会重新 load；重连时若在线表条目已被清理也会重新加载。
//     → 加载侧必须**覆盖式重建**内存档案，禁止"累加"语义、禁止把一次加载
//       当成一次登录事件、禁止在其中发登录态推送。
//   - `onPlayerSave` 会被 markDirty / savePlayerData / batchSavePlayers /
//     改密 / 关停序列**多次**触发。
//     → 保存侧只序列化**当前状态快照**，无副作用（不改状态、不计数）。
//
// 【判定"真实上线"】只能用 isPlayerOnline / 会话存在性，绝不能把一次
//   onPlayerLoaded 当成一次登录事件（方案书 5.5 的验收口径）。
//
// 【大小控制】方案书 5.2 要求 blob ≤ 4KB：昵称历史保留最近 kMaxHistory 条，
//   超出时丢弃最旧的。
//
// 【线程】onPlayerLoaded / onPlayerSave 由框架在 global strand 调用，
//   handler 亦为 global strand，故无需加锁。

#ifndef SGS_PLUGIN_PLAYER_PROFILE_HPP
#define SGS_PLUGIN_PLAYER_PROFILE_HPP

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "codec/account.hpp"

namespace sgs_plugin {

// 昵称历史保留条数上限（超出丢弃最旧的，控制 blob 大小）。
constexpr std::size_t kNicknameHistoryMax = 10;

struct PlayerProfile {
    std::string nickname;                 // 当前昵称（无昵称时为空串）
    std::vector<std::string> history;     // 历史昵称，最近在后
    int64_t cooldown_end = 0;             // 改名冷却结束时间（ms epoch），0=无冷却
    codec::PlayerStats stats;             // 战绩（仅真实玩家对局）

    // ★S7 对账基准：上次结算写入榜单后的积分快照。
    //   PlayerStats 里只有总局数/胜场，与榜单积分**不同量纲**，无从比对；
    //   故单独存一份积分快照，供每日对账比对"档案快照 vs 榜单当前分"。
    //   false = 尚无基准（首次对账只建基准，不判不一致）。
    bool    score_snapshot_valid = false;
    int64_t score_snapshot = 0;
};

class ProfileStore {
public:
    // 取（不存在则创建空档案）。返回指针在容器重排前有效。
    // ⚠️ 有副作用：会把 pid 插入容器。**校验类路径不要用**——一次非法请求
    //   就会凭空造出一条空档案并被 onPlayerSave 持久化（见 0x1004 的教训）。
    PlayerProfile* get(int64_t pid);

    // 只读查找。不存在返回 nullptr。
    const PlayerProfile* find(int64_t pid) const;

    // 可写查找（不存在返回 nullptr，不创建）。用于"读多写少、且只有成功分支
    // 才需要写入"的路径（如 0x1004 改名）：先以只读语义走完校验，成功时再
    // 用 get() 取可写引用，保证失败路径零副作用。
    PlayerProfile* find_rw(int64_t pid);

    // 覆盖式重建（幂等）：用 blob 解析结果**替换**既有条目。
    // blob 为空或解析失败 → 重置为空档案（不保留旧值，保证幂等）。
    void on_loaded(int64_t pid, const uint8_t* data, int32_t len);

    // 快照序列化（无副作用）。无档案时返回空 vector —— 调用方据此返回
    // 空 GalaxyBuffer（= 无数据要保存）。
    std::vector<uint8_t> on_save(int64_t pid) const;

    std::size_t size() const { return map_.size(); }

    // 清空内存档案（galaxy_plugin_shutdown 释放全局状态用；持久化由
    // onPlayerSave 在 shutdown 序列中先完成）。
    void clear() { map_.clear(); }

private:
    std::unordered_map<int64_t, PlayerProfile> map_;
};

}  // namespace sgs_plugin

#endif  // SGS_PLUGIN_PLAYER_PROFILE_HPP
