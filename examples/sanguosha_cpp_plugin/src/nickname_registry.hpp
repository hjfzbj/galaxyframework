// src/nickname_registry.hpp
//
// 昵称唯一性注册表（方案书 5.2）。
//
// 【职责】
//   - 内存表是**查重的权威**：框架不提供昵称查重，插件自建 name→playerId
//     映射；所有创建/改名判定都走这里（global strand，无锁）。
//   - 持久化到 `data/sgs_nickname_registry.tsv`（"昵称\tplayerId\n"）。
//     ★框架存储引擎（collection）只作**审计镜像**——框架存储 API 是 owner
//     作用域，无法表达"全局 name→player 反查"，故权威持久化必须是插件
//     自己的数据文件（方案书 5.2 明确结论）。
//
// 【原子重写】写临时文件 → fsync → rename（方案书 5.2）。
//   POSIX 下 rename 覆盖同名文件是原子的；Windows 下 std::filesystem::rename
//   在目标已存在时会失败（非原子），故实现为"先 remove 再 rename"，
//   代价是重启窗口内存在极短的裸目录间隙——本文件可重建（档案 blob 也有
//   昵称），可接受。已记录为已知差异。
//
// 【线程】全部在 global strand（handler / onPlayerLoaded / 定时器）调用，无锁。

#ifndef SGS_PLUGIN_NICKNAME_REGISTRY_HPP
#define SGS_PLUGIN_NICKNAME_REGISTRY_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>

namespace sgs_plugin {

class NicknameRegistry {
public:
    // 从 tsv 加载。文件不存在 → 空表 + 返回 true（首次启动正常）。
    // 格式错误的行跳过并继续（不因单行损坏导致整体不可用）。
    bool load(const std::string& path, std::string* err);

    // 原子重写整个 tsv。失败时保留旧文件。
    bool flush(std::string* err) const;

    const std::string& path() const { return path_; }

    // name → pid。未占用返回 false。
    bool lookup(const std::string& name, int64_t* pid) const;
    // pid → name。无昵称返回 false。
    bool reverse(int64_t pid, std::string* name) const;

    // 抢占昵称：未被占用，或已被**自己**占用 → 成功（true）；
    // 已被他人占用 → false（调用方据此返回 10004）。
    bool try_claim(const std::string& name, int64_t pid);

    // 覆盖式设置（会先释放该 pid 占用的旧昵称）。用于改名。
    void set(int64_t pid, const std::string& name);

    // 释放该 pid 占用的昵称（改名时释放旧 key）。
    void release(int64_t pid);

    // 清空内存表（galaxy_plugin_shutdown 释放全局状态用；不触碰 tsv，
    // 落盘由 flush 单独负责）。
    void clear() { name_to_pid_.clear(); pid_to_name_.clear(); }

    std::size_t size() const { return name_to_pid_.size(); }
    bool has(int64_t pid) const { return pid_to_name_.find(pid) != pid_to_name_.end(); }

private:
    std::string path_;
    std::unordered_map<std::string, int64_t> name_to_pid_;
    std::unordered_map<int64_t, std::string> pid_to_name_;
};

}  // namespace sgs_plugin

#endif  // SGS_PLUGIN_NICKNAME_REGISTRY_HPP
