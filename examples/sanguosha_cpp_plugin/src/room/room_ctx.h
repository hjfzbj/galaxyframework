// src/room/room_ctx.h —— 房间上下文（方案书 7.3 ①）
//
// 【线程红线】所有成员只允许在 room strand 读写；global strand 需操作房间
//   状态时经 sendRoomSignal 投递，禁止直接读写 room_table()。

#ifndef SGS_PLUGIN_ROOM_ROOM_CTX_H
#define SGS_PLUGIN_ROOM_ROOM_CTX_H

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include "game/seat.h"
#include "room/mode.h"

namespace sgs_plugin { class GameSession; }  // 前向声明：对局期存在，PREPARING 期为 nullptr

namespace sgs_plugin {

struct RoomCtx {
    int    room_id_ = -1;
    std::string mode_id_;           // "identity_normal" / "identity_arena"
    bool   in_game_ = false;        // onGameStart 置 true，onGameEnd 置 false
    uint64_t room_ticker_id_ = 0;   // 房间级 200ms ticker（0=未创建/降级）
    bool     ticker_degraded_ = false;

    // 段① PREPARING 期 deadline（ms 时间戳；room strand 读写，ticker 巡检）
    std::unordered_map<int /*player_id*/, int64_t> unready_deadline_ms_;
    std::unordered_map<int, int64_t> offline_deadline_ms_;
    std::unordered_map<int, int64_t> owner_start_deadline_ms_;

    int64_t preparing_offline_kick_ms_ = 120000;  // = preparing_offline_kick_sec ×1000

    // ★S4b 三段式降级追踪（方案书 7.3.1 第 6/7/10 条；S-19 / D-03 修订）
    //   ① 推 AskLeave 请玩家主动 LeaveRoom → ② 未响应则推 KickSuggest 通知房主
    //   发 0x104E → ③ ★S-19 起不再主动 dismissRoom：stage 停在 2，重推一次
    //   AskLeave(8, auto_action=true) 让客户端自动离场/自动踢，房间恒保持 PREPARING。
    //   ★严禁在 ticker/房间钩子内直接调 kickPlayerFromRoom：
    //     该 API 内部取 currentCallerPlayerId() 作踢人者（不是入参），
    //     定时器上下文里它不是房主 → 必返 2007 并**静默失败**（只打 WARN）。
    //     故第②段只能"通知房主"，由房主以客户端消息（0x104E）触发。
    //   stage: 0=未开始 1=已请离场 2=最终态（已重推 AskLeave(auto)，不解散）
    std::unordered_map<int /*player_id*/, int> degrade_stage_;
    std::unordered_map<int, int64_t> degrade_deadline_ms_;
    // ★S-19：stage2 重推 AskLeave(auto=true) 的节流集合（只重推一次）。
    //   避免 200ms ticker 每 tick 重推；离座/就绪/重连/开局清表时同步清理。
    std::unordered_set<int /*player_id*/> degrade_final_pushed_;
    // ★由 onRoomCreated 从 ModeConfigEntry::degrade_grace_ms 赋值
    //   （S4b 审查 B1：修复前只有这个缺省值、无任何赋值点，配置项是死的）
    int64_t degrade_grace_ms_ = 15000;   // 每段的宽限（= degrade_grace_sec ×1000）

    // ★S-14 / D-02：evt=11 倒计时条推送节流。
    //   键 = kind+":"+seat；值 = 上次推送时的 remaining_ms/1000（跨 1 秒边界），
    //   -1 表示"已清零"。仅在首次出现 / 跨秒 / 条清零时推，不每 200ms 推。
    //   键格式与 clear_timer_bars_for_seat() 共用（"unready|grace|owner|offline:seat"）。
    std::map<std::string, int32_t> last_timer_sec_;

    std::unordered_map<int /*player_id*/, int /*seat*/> seats_;
    std::unordered_map<int /*player_id*/, std::string /*ip*/> player_ip_;  // 同 IP 标记

    // 段② 对局中 tick 回调（GameSession 启动时注册）
    // ★S5.5：0x120C DebugSetSeedReq 设定的**待用种子**（PREPARING 期房主设定，
    //   开局时消费一次并清零）。用于普通场/竞技场的确定性回放（8.12 第 3 条）。
    //   0 = 未设定（开局按时钟派生种子）。
    uint64_t pending_debug_seed_ = 0;

    // ★T-1（S5 精审 §13）：普通场 0x120A 的**多座位强制选将**待用表
    //   （seat → hero_id，PREPARING 期由房主逐条设定，开局时注入
    //   sgs::GameConfig::forced_heroes 后清空）。
    //   ★为什么需要：报告 §13.2 指出 0x120A 此前**只接 PVE 路径**，普通场
    //   （8 人身份局才是测武将交互的主战场）返回 10023"not in game"，
    //   "指定武将对局"在普通场完全没有通道。
    std::unordered_map<int, std::string> pending_debug_heroes_;

    std::shared_ptr<GameSession> session_;
    std::function<void(int64_t /*now_ms*/)> tick_cb_;

    // S4a：就绪态镜像（0x1042 查询与 0x1048 推送需要）
    std::unordered_set<int> ready_players_;
    int owner_player_id_ = 0;

    // ★房间当前配置（0x1046 改配置的基线）。
    //   建房时由两层配置合并初始化；每次 0x1046 成功后**就地修改**，
    //   否则"先改 play_time_sec 再改 allow_chat"会把前一次改动冲掉。
    GameConfig cfg_;

    void set_session(std::shared_ptr<GameSession> s);   // 定义放 room_ctx.cpp
    void clear_session() { tick_cb_ = nullptr; session_.reset(); }  // 先停回调入口，再释放对象
    void set_in_game(bool v) { in_game_ = v; if (!v) tick_cb_ = nullptr; }

    GameSession* game_session() const { return session_.get(); }
    bool ticker_degraded() const { return ticker_degraded_; }

    void clear_all() {   // onRoomDestroyed 中调用
        unready_deadline_ms_.clear(); offline_deadline_ms_.clear(); owner_start_deadline_ms_.clear();
        degrade_stage_.clear(); degrade_deadline_ms_.clear();
        degrade_final_pushed_.clear();   // S-19
        last_timer_sec_.clear();         // S-14 节流状态
        seats_.clear(); player_ip_.clear(); ready_players_.clear();
        cfg_ = GameConfig();
        tick_cb_ = nullptr; session_.reset(); in_game_ = false;
    }
};

// 全局房间表：声明在头文件、定义必须放 room_ctx.cpp（函数内 static 保证单实例）。
// 禁止在 .h 里直接写 static std::unordered_map<...> —— static 变量是内部链接，
// 被多个 .cpp include 时每个编译单元各持一份副本，表现为"房间明明存在却查不到"。
std::unordered_map<int /*roomId*/, std::unique_ptr<RoomCtx>>& room_table();

}  // namespace sgs_plugin

#endif  // SGS_PLUGIN_ROOM_ROOM_CTX_H
