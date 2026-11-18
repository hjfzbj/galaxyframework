// src/nickname_registry.cpp
// 实现见 nickname_registry.hpp（内存权威表 + tsv 原子落盘）。

#include "nickname_registry.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

#include "plugin_internal.hpp"  // 日志封装

namespace sgs_plugin {

namespace {

// 把文件数据刷到磁盘（fsync / FlushFileBuffers）。
// C++ 的 ofstream 只保证"写到用户态缓冲"，close 不等于落盘；
// 注册表丢失会导致昵称重复，故必须显式 fsync（方案书 5.2）。
//
// ★Windows 坑：_commit 底层是 FlushFileBuffers，要求句柄具备**写权限**；
//   用 _O_RDONLY 打开会失败（errno=EBADF），从而刷盘无效并产生误报 WARN。
//   （S2 测试在 Windows shutdown 时观察到该 WARN，根因即此。）
bool fsync_file(const std::string& path) {
#ifdef _WIN32
    int fd = ::_open(path.c_str(), _O_RDWR);
    if (fd < 0) {
        fd = ::_open(path.c_str(), _O_RDONLY);  // 只读文件（如属性 RO）时退化
    }
    if (fd < 0) return false;
    int r = ::_commit(fd);
    ::_close(fd);
    return r == 0;
#else
    int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) return false;
    int r = ::fsync(fd);
    ::close(fd);
    return r == 0;
#endif
}

// 把**目录项**刷到磁盘：rename 后必须 fsync 父目录，否则崩溃时可能丢失
// 该文件的新目录项（文件内容在、目录里却没有）。
// Windows 没有可移植的"刷新目录"接口，故为 no-op（返回 true）。
bool fsync_dir(const std::string& file_path) {
#ifdef _WIN32
    (void)file_path;
    return true;
#else
    std::error_code ec;
    std::filesystem::path p(file_path);
    std::filesystem::path parent = p.parent_path();
    if (parent.empty()) parent = std::filesystem::path(".");
    int fd = ::open(parent.c_str(), O_RDONLY);
    if (fd < 0) return false;
    int r = ::fsync(fd);
    ::close(fd);
    return r == 0;
#endif
}

}  // namespace

bool NicknameRegistry::load(const std::string& path, std::string* err) {
    path_ = path;
    name_to_pid_.clear();
    pid_to_name_.clear();

    std::ifstream f(path, std::ios::binary);
    if (!f) {
        // 文件不存在：首次启动，空表。
        return true;
    }

    std::string line;
    int line_no = 0;
    while (std::getline(f, line)) {
        ++line_no;
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) {
            line.pop_back();
        }
        if (line.empty()) continue;

        std::size_t tab = line.find('\t');
        if (tab == std::string::npos || tab == 0 || tab + 1 >= line.size()) {
            log_warn("nickname registry: skip malformed line %d in %s", line_no,
                     path.c_str());
            continue;
        }
        std::string name = line.substr(0, tab);
        std::string sid = line.substr(tab + 1);

        int64_t pid = 0;
        try {
            pid = std::stoll(sid);
        } catch (...) {
            log_warn("nickname registry: skip bad player id at line %d", line_no);
            continue;
        }
        name_to_pid_[name] = pid;
        pid_to_name_[pid] = name;
    }
    if (f.bad()) {
        if (err) *err = "read failed: " + path;
        return false;
    }
    log_info("nickname registry: loaded %u entries from %s",
             static_cast<unsigned>(name_to_pid_.size()), path.c_str());
    return true;
}

bool NicknameRegistry::flush(std::string* err) const {
    if (path_.empty()) {
        if (err) *err = "registry path not set";
        return false;
    }

    const std::string tmp = path_ + ".tmp";

    // ① 写临时文件
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) {
            if (err) *err = "cannot create temp file: " + tmp;
            return false;
        }
        for (const auto& kv : name_to_pid_) {
            f << kv.first << '\t' << kv.second << '\n';
            if (!f) {
                if (err) *err = "write failed: " + tmp;
                return false;
            }
        }
        f.flush();
        if (!f) {
            if (err) *err = "flush failed: " + tmp;
            return false;
        }
    }

    // ② fsync 临时文件
    if (!fsync_file(tmp)) {
        log_warn("nickname registry: fsync temp file failed (%s)", tmp.c_str());
    }

    // ③ rename 覆盖（Windows 需先 remove，见 .hpp 说明）
    std::error_code ec;
    std::filesystem::remove(path_, ec);
    std::filesystem::rename(tmp, path_, ec);
    if (ec) {
        std::filesystem::remove(tmp, ec);
        if (err) *err = "rename failed: " + ec.message();
        log_error("nickname registry: rename failed -> %s", ec.message().c_str());
        return false;
    }

    // ④ fsync 目录项，保证 rename 本身持久化
    //   注意：刷的是**父目录**而非文件本身——文件的元数据已在目录项里，
    //   只 fsync 文件不足以保证 rename 记录落盘。
    fsync_dir(path_);
    fsync_file(path_);
    return true;
}

bool NicknameRegistry::lookup(const std::string& name, int64_t* pid) const {
    auto it = name_to_pid_.find(name);
    if (it == name_to_pid_.end()) return false;
    if (pid) *pid = it->second;
    return true;
}

bool NicknameRegistry::reverse(int64_t pid, std::string* name) const {
    auto it = pid_to_name_.find(pid);
    if (it == pid_to_name_.end()) return false;
    if (name) *name = it->second;
    return true;
}

bool NicknameRegistry::try_claim(const std::string& name, int64_t pid) {
    auto it = name_to_pid_.find(name);
    if (it != name_to_pid_.end() && it->second != pid) {
        return false;  // 已被他人占用
    }
    set(pid, name);
    return true;
}

void NicknameRegistry::set(int64_t pid, const std::string& name) {
    release(pid);
    name_to_pid_[name] = pid;
    pid_to_name_[pid] = name;
}

void NicknameRegistry::release(int64_t pid) {
    auto it = pid_to_name_.find(pid);
    if (it == pid_to_name_.end()) return;
    name_to_pid_.erase(it->second);
    pid_to_name_.erase(it);
}

}  // namespace sgs_plugin
