// src/word_filter.hpp
//
// 敏感词过滤（方案书 5.3「非法内容过滤」）。
//
// 【词表】config/filter_words.txt，每行一词，UTF-8，支持 `*` 通配（匹配任意
//   长度任意字符序列）。空行与 `#` 开头的行忽略（可作注释）。
//   ★词表**只做加载与匹配**，不做任何归一化——匹配按字节进行，UTF-8 的
//   前缀性质保证"多字节序列不会被单字节 `*` 误切"，因此字节匹配对 UTF-8
//   文本是安全的。
//
// 【两条使用路径】
//   ① 昵称（创建/改名）：命中即**拒绝**，返回命中的规则编号（rule ≥ 0）。
//      规则编号 = 词表中的行序号（从 0 计），仅用于定位，**不回显原词**
//      （方案书 5.5：命中不回显原词，避免把敏感词再传播一遍）。
//   ② 聊天（onChatMessage 二道防线）：命中段按**码点数**逐字符替换为 `*`，
//      消息**不丢弃**（方案书 5.3：返回修改后的文本；返回空串才是丢弃）。
//
// 【热加载】由插件的 60s 定时器检测 mtime 变化后重新 load（方案书 5.3）。
//   本类自身不持有定时器——定时器由 plugin_main 统一管理。
//
// 【线程】所有调用都在 global strand（handler / 定时器回调 / 聊天钩子），
//   故无需加锁。

#ifndef SGS_PLUGIN_WORD_FILTER_HPP
#define SGS_PLUGIN_WORD_FILTER_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace sgs_plugin {

class WordFilter {
public:
    // 加载词表。文件不存在 → 视为空词表并返回 true（首次运行属正常情况）。
    // 读取失败或编码异常 → false 并填 err。
    bool load(const std::string& path, std::string* err);

    // 词表文件的最后修改时间（ms epoch）。0 = 尚未加载/文件不存在。
    // 定时热加载据此判断是否需要重新 load。
    int64_t mtime_ms() const { return mtime_ms_; }

    const std::string& path() const { return path_; }
    std::size_t rule_count() const { return rules_.size(); }

    // 清空词表（galaxy_plugin_shutdown 释放全局状态用）。
    void clear() { rules_.clear(); mtime_ms_ = 0; }
    bool empty() const { return rules_.empty(); }

    // 在 text 中查找第一个命中的规则。
    // 命中返回规则编号（≥0）并填 begin/end（字节区间，左闭右开）；
    // 未命中返回 -1（begin/end 不填）。begin/end 允许为 nullptr。
    int find_hit(const std::string& text, std::size_t* begin,
                 std::size_t* end) const;

    // 聊天二道防线：把 text 中所有命中段替换为 `*`（数量 = 该段的码点数）。
    // 未命中时原样返回。
    std::string mask(const std::string& text) const;

private:
    std::string path_;
    std::vector<std::string> rules_;
    int64_t mtime_ms_ = 0;
};

}  // namespace sgs_plugin

#endif  // SGS_PLUGIN_WORD_FILTER_HPP
