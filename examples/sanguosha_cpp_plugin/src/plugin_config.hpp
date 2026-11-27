// src/plugin_config.hpp
// 插件配置（方案书 3.2 第 3 条）。
//
// 加载规则：
//   - 配置文件路径 = CWD 相对路径 `config/sanguosha.json`
//     （与框架读取 config/server.json 的规则一致；2.6.1 的运行命令已保证
//      CWD = install-debug/{triplet}/）。
//   - 插件**无"可执行文件目录"解析 API**，不要自行实现 /proc/self/exe 语义。
//   - 文件缺失 → WARN + 缺省值兜底，正常启动（不阻断）。
//   - JSON 解析失败 → WARN + 缺省值兜底，正常启动（同"缺失"处理）。
//   - 字段缺失 → 该字段取缺省值。
//   - 字段**类型错误**（如 debug_tools 写成字符串）→ WARN + 取缺省值。
//   - 字段**非法值**（语义层面，如 S1 起的 min_client_version 非法串）
//     → FATAL 日志 → 框架 flush 后 std::abort()，进程退出码 134（fail-fast）。
//
// 【S0 阶段字段】
//   本阶段只有 debug_tools（决定 0x14FF dev_ping 是否注册）。
//   后续阶段在此结构体内追加字段（version.* 于 S1、score_rules 于 S7 等）。
//
// 【注册时机约束（方案书 3.2 第 2 条）】
//   register_handler 只能在 galaxy_plugin_init 内调用，故"是否注册"类开关
//   （debug_tools）**只能在启动时读取一次**，不能靠热加载切换。

#ifndef SGS_PLUGIN_CONFIG_HPP
#define SGS_PLUGIN_CONFIG_HPP

#include <cstdint>
#include <map>
#include <string>

#include "sgs/semver.h"  // 版本门禁（方案书 4.2）：配置串在加载时预解析缓存

namespace sgs_plugin {

// 版本门禁配置（方案书 4.2）。
// ★配置串在插件加载时**预解析缓存**成 SemVer，钩子内只做整数/标识符比较，
//   不得每次重新解析（onVersionCheck 在 global strand，禁止阻塞）。
struct VersionConfig {
    // 最低客户端版本（正式版门禁）。原始串保留用于 0x1008 回显与日志。
    std::string min_client_version_str;
    sgs::SemVer min_client_version;

    // true=生产模式：预发布版本一律拒绝；false=beta 模式：按 beta 门槛比较。
    bool reject_prerelease = true;

    // beta 模式下的最低版本（可为预发布串，如 "1.0.0-beta.1"）。
    std::string min_client_version_beta_str;
    sgs::SemVer min_client_version_beta;
};

// 昵称相关配置（S2，方案书 5.2 / 5.3）。
// 这些字段**全部走缺省兜底**（不像版本门槛走 fail-fast）——昵称冷却天数
// 配错只影响体验，不影响服务可用性，不值得为此中止启动。
struct NicknameConfig {
    // 改名冷却天数（方案书 5.3 第 5 条，默认 7 天）。
    int32_t change_cooldown_days = 7;

    // 敏感词表路径（CWD 相对）。60s mtime 检测热加载。
    std::string filter_words_file = "config/filter_words.txt";

    // 昵称注册表持久化文件（CWD 相对，方案书 5.2）。
    std::string registry_file = "data/sgs_nickname_registry.tsv";

    // 注册表每日兜底 fsync 的 cron 表达式（方案书 5.2 落盘时机②）。
    // ★按**本地时间**解释（方案书 2.5 第 6 条"对外本地"口径）。
    // 置为空串可关闭该兜底（仅调试用，正式部署请保留）。
    std::string registry_cron = "0 4 * * *";

    // 敏感词表热加载检测周期（毫秒）。方案书 6.1 为 60s，与公告共用定时器。
    int32_t hot_reload_ms = 60000;
};

// 服务端定时横幅（0x1023，UI 方案书 6.1 / 6.2）。
// ★与公告列表是**两套机制**：公告列表由客户端主动拉取（0x1020，类新闻）；
//   横幅只在 cron 命中的时刻由服务端 broadcastGlobal 主动下发一次，不重放、
//   不随客户端启动出现。缺省关闭：不配置就不下发。
struct BannerConfig {
    bool enabled = false;
    // 本地时间 cron（5 段）。空 = 不推送。
    std::string cron;
    // 横幅正文（UTF-8，≤ 512 码点，服务端超长截断并告警）。
    std::string text;
    // 客户端展示总时长上限（秒）：到点必消失，与滚动轮数取先到者。
    int32_t duration_sec = 60;
    // 滚动轮数（1-10）。
    int32_t repeat = 3;
    // 滚动速度（像素/秒，20-400）。
    int32_t speed_px_s = 90;
};

// 公告相关配置（S3，方案书 6.1）。
// 与昵称配置同原则：**全部走缺省兜底**（公告配错只影响内容展示，
// 不值得为此中止启动）。
struct AnnouncementConfig {
    // 公告文件路径（CWD 相对）。60s mtime 检测热加载（与敏感词共用定时器）。
    std::string file = "config/announcements.json";

    // 生效条目上限（方案书 6.2 第 8 条：50）。超出按 publish_at 倒序截断并告警。
    int32_t max_items = 50;

    // 单条 content 字符上限（方案书 6.2 第 8 条：4096）。按**码点**截断。
    int32_t max_content_chars = 4096;
};

// 房间配置（S4，方案书 7.2 两层配置体系）
struct RoomConfig {
    // 系统层：config/sanguosha_rooms.json（锁定项 + 参数边界）
    std::string rooms_file = "config/sanguosha_rooms.json";
    // 用户层：config/sanguosha_room_defaults.json（可改项建房默认值）
    std::string defaults_file = "config/sanguosha_room_defaults.json";
    // ★S6（8.8 新增条款）：回合上限——达到即判平局（保证对局必然终止）。
    int          max_rounds = 100;
};

// AI 配置（S6，方案书 9.3 权重表 / 9.4 配合关系库）
// ★加载口径同 9.4：文件缺失或 JSON 非法 → 空表 + ERROR 日志，**不阻断启动**
//   （AI 退化为纯效用评分，仍可正常对局）。
struct AiConfig {
    // 权重表路径（CWD 相对）。键与 sgs_ai::kWeightKeys 一一对应。
    std::string weights_file = "config/ai_weights.json";
    // 配合关系库路径（CWD 相对）。
    std::string cooperation_file = "config/ai_cooperation.json";
    // 单次决策硬预算（ms）。方案书 9.3 定 25ms；超过即降级到 trustee 档。
    int32_t decision_budget_ms = 25;
};

// 单套积分规则（S7，方案书 10.1）。
// ★取值约定：所有字段均为**有符号整数**，正=加分、负=扣分。
//   代码直接取配置值作为 delta 累加，**不再二次加减符号**——
//   历史上出现过 `lose=-3` 再"减绝对值"变成 +3 的双重负号错误。
struct ScoreRuleSet {
    bool    enabled = true;   // false = 该模式不产生任何积分变动（PVE 固定 false）
    int32_t win      = 3;
    int32_t lose     = -3;
    int32_t spy_win  = 6;
    int32_t spy_lose = -1;
    int32_t base     = 0;     // 预留：基础分
    int32_t floor    = 0;     // 扣分下限（不出负数分）

    // 逃跑处置："lose" = 按输局同额扣分。当前仅支持 "lose"。
    std::string flee = "lose";

    int32_t flee_delta() const { return lose; }
};

// 积分规则总表（S7，方案书 10.1）。
// ★动态键：方案书 10.1 要求"新增玩法模式 = score_rules 增键 + GameMode 引用，
//   零代码"。故此处**不固定三组**，而是按配置里出现的所有键建表；
//   新增模式只改配置即可，不需要改 C++、不需要重新发版。
//   内建三组仅作为键缺失时的缺省种子。
struct ScoreRulesConfig {
    ScoreRuleSet normal;   // identity_normal（缺省种子 + 最终回落）
    ScoreRuleSet arena;    // identity_arena
    ScoreRuleSet pve;      // identity_pve（enabled=false 为固定语义，非开关）

    // 按规则键查表。找不到返回 nullptr（调用方回落 normal 并 WARN）。
    std::map<std::string, ScoreRuleSet> by_key;

    const ScoreRuleSet* find(const std::string& key) const {
        auto it = by_key.find(key);
        return it == by_key.end() ? nullptr : &it->second;
    }
};

// 排行榜配置（S7，方案书 10.2）。
struct LeaderboardConfig {
    // 主榜名。累计分不自动重置（resetSchedule 传空串）。
    std::string board_name = "sanguosha_points";

    // 容量。100000 属"事实上不限"（源码 max_size_==0 才是不限，取大值规避榜满淘汰）。
    int32_t max_size = 100000;

    // 0x1060 返回的 Top N（方案书 10.2：Top100）。
    int32_t top_n = 100;

    // 自己 ±N 名（方案书 10.2：±5）。
    int32_t surrounding = 5;

    // etag 节流窗口（毫秒）。同一玩家在此窗口内重复查询且榜单未变 → 回同一 etag、
    // top/surrounding 留空。方案书 10.2 定 10 分钟定时刷新，故默认 600000。
    int32_t etag_throttle_ms = 600000;

    // 每日快照 cron（本地时间，方案书 2.5 第 6 条对外口径）："0 4 * * *" = 每日 04:00。
    std::string snapshot_cron = "0 4 * * *";

    // 快照后的分片对账：每片条数与片间隔（毫秒）。
    // ★禁止在单次 onCronJob 内遍历全榜——会长时间占用 global strand，
    //   使登录/0x1060/匹配等全部 global 消息停摆。
    int32_t recon_batch     = 200;
    int32_t recon_timer_ms  = 50;

    // 关闭分片对账（只落盘快照）。对账非强需求时推荐降级，进一步降低在线链路干扰。
    bool    recon_enabled   = false;

    // "排行榜已刷新"广播 msgId（插件自建帧，方案书 10.2）。
    uint16_t refresh_push_msg = 0x1062;
};

struct PluginConfig {
    // 调试开关。true 时注册 0x14FF dev_ping 等调试通道。
    // 缺省 false（正式环境不注册调试消息）。
    bool debug_tools = false;

    // 版本门禁（S1）。缺字段走缺省；**非法值 FATAL 终止进程**（fail-fast）。
    VersionConfig version;

    // 昵称与敏感词（S2）。缺字段走缺省。
    NicknameConfig nickname;

    // 公告（S3）。缺字段走缺省。
    AnnouncementConfig announcements;

    // ★服务端定时横幅（0x1023）。缺字段走缺省（关闭）。
    BannerConfig banner;

    // 房间（S4）。缺字段走缺省。
    RoomConfig room;

    // AI（S6）。缺字段走缺省。
    AiConfig ai;

    // 积分规则（S7）。缺字段走缺省。
    ScoreRulesConfig score_rules;

    // 排行榜（S7）。缺字段走缺省。
    LeaderboardConfig leaderboard;
};

// 从 CWD 相对路径 config/sanguosha.json 加载配置。
// 返回值永远可用：任何失败都走缺省兜底（除"非法值"走 FATAL 终止进程）。
// err 非空时返回人类可读的失败原因，供调用方记日志。
const PluginConfig& load_config(std::string* err);

// 取已加载的配置（未调用 load_config 时返回全缺省值）。
const PluginConfig& config();

// 配置文件相对路径（测试文档与日志均引用此常量）。
extern const char* const kConfigPath;

}  // namespace sgs_plugin

#endif  // SGS_PLUGIN_CONFIG_HPP
