// src/announcements.hpp
// 公告表：加载、热加载、revision 语义、生效列表（方案书 6.1 / 6.2）。
//
// 【数据来源】运行目录 config/announcements.json，改公告 = 改文件，无需停服。
//
// 【revision 语义（方案书 6.2 第 7 条，客户端据此判断缓存是否过期）】
//   - 从未成功加载过：revision = 0，此时 0x1020 回空列表；
//   - **首次成功加载后 = 1**；
//   - 此后仅当**内容实际变化**才 +1；仅 mtime 变化（如 touch）不递增、不推送。
//
// 【"内容实际变化"的判定】
//   变化指纹覆盖**生效（enabled=true）条目**的 id/title/publish_at/content/enabled。
//   理由：客户端只看得到生效条目——改一条已禁用公告的内容，客户端拉取结果
//   完全相同，此时递增 revision 会让客户端做一次无意义的重新拉取。
//
// ★publish_at **在指纹内**（方案书 6.2 第 7 条原列举未含，已补）：
//   publish_at 决定**排序**，改它客户端可见列表顺序就变了。若排除在指纹外，
//   只改发布时间不递增 revision，依赖缓存的客户端会一直显示旧顺序。
//   缓存版本号必须覆盖**所有影响输出**的字段，不能只看"文本是否相同"。
//
// ★"文件被删"也属内容实际变化：N 条 → 0 条，必须递增并推送，否则客户端
//   判定缓存未过期、永不重拉，**已下架的公告会一直显示**（=下架失效）。
//   例外：**首次**启动即无文件时 revision 保持 0、不置 loaded_once_
//   （见 announcements.cpp 的 load()）。
//
// 【解析失败的处置（方案书 6.2 第 4 条）】
//   保留旧表 + 打 WARN，**不递增 revision、不推送 0x1022**。
//
// 【生效判定只认 enabled（方案书 6.2 第 6 条）】
//   publish_at **仅用于排序与展示**，不参与是否下发的过滤。enabled=true 但
//   publish_at 晚于当前时间也照常下发——若按时间过滤，同一 revision 下不同
//   时刻的拉取结果会不一致，客户端缓存无法比对。

#ifndef SGS_PLUGIN_ANNOUNCEMENTS_HPP
#define SGS_PLUGIN_ANNOUNCEMENTS_HPP

#include <cstdint>
#include <string>
#include <vector>

namespace sgs_plugin {

struct Announcement {
    int32_t id = 0;
    std::string title;
    std::string content;
    int64_t publish_at = 0;  // ms epoch；缺失或解析失败置 0
    bool enabled = false;
};

// 方案书 6.2 第 8 条的默认体积约束。
constexpr int32_t kDefaultMaxItems = 50;
constexpr int32_t kDefaultMaxContentChars = 4096;

class AnnouncementTable {
public:
    AnnouncementTable() = default;

    // 加载公告文件。返回 false 表示**解析失败**（此时保留旧表，revision 不变）；
    // 文件不存在返回 true（视为空表，revision 保持不变）。
    // err 非空时给出人类可读原因，供调用方记 WARN。
    bool load(const std::string& path, int32_t max_items,
              int32_t max_content_chars, std::string* err);

    uint32_t revision() const { return revision_; }

    // 生效条目：仅 enabled=true，按 publish_at **倒序**，并已按上限截断。
    const std::vector<Announcement>& enabled_items() const { return enabled_; }

    int32_t enabled_count() const {
        return static_cast<int32_t>(enabled_.size());
    }

    // 变化指纹（供热加载比较：内容不变则不变，用于决定是否递增与推送）。
    const std::string& fingerprint() const { return fingerprint_; }

    // 是否曾经成功加载过（revision 初值语义依赖此标志）。
    bool loaded_once() const { return loaded_once_; }

    // 清空公告表并重置 revision（galaxy_plugin_shutdown 释放全局状态用）。
    // 插件卸载后重载必须从头加载，revision 不得沿用旧值。
    void clear() {
        enabled_.clear();
        fingerprint_.clear();
        revision_ = 0;
        loaded_once_ = false;
    }

private:
    std::vector<Announcement> enabled_;
    std::string fingerprint_;
    uint32_t revision_ = 0;
    bool loaded_once_ = false;
};

// ISO8601 → ms epoch（方案书 6.2 第 5 条）。
//   支持：`YYYY-MM-DDTHH:MM:SS`、可选小数秒、可选时区 `Z` / `±HH:MM` /
//   `±HHMM` / `±HH`；分隔符允许用空格代替 `T`。
//   ★**不带时区**时按**本地时间**解释（符合本项目"对外本地、对内 epoch"的
//     时区口径，见方案书 2.5 第 6 条）。
//   解析失败返回 false（调用方置 0 并打 WARN，不得让整表加载失败）。
bool parse_iso8601_ms(const std::string& text, int64_t* out_ms);

}  // namespace sgs_plugin

#endif  // SGS_PLUGIN_ANNOUNCEMENTS_HPP
