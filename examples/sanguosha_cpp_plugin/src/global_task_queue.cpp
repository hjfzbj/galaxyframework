// src/global_task_queue.cpp
//
// 实现见 global_task_queue.hpp 的设计说明。

#include "global_task_queue.hpp"

#include "plugin_internal.hpp"

namespace sgs_plugin {

namespace {

GlobalTaskQueue g_queue;
uint64_t g_ticker_id = 0;

}  // namespace

void GlobalTaskQueue::post(std::function<void()> fn) {
    if (!fn) return;
    {
        std::lock_guard<std::mutex> lk(mu_);
        q_.push_back(std::move(fn));
    }
}

void GlobalTaskQueue::drain() {
    // ★先整体换出再执行：任务内可能再次 post（链式任务），
    //   若直接边取边执行会与本队列的锁反复竞争，极端情况下形成"自我续杯"长循环。
    std::deque<std::function<void()>> batch;
    {
        std::lock_guard<std::mutex> lk(mu_);
        batch.swap(q_);
    }
    for (auto& fn : batch) {
        try {
            fn();
        } catch (const std::exception& e) {
            // ★C ABI 红线：异常绝不能越界（否则 std::terminate 崩进程）。
            log_error("global task threw std::exception: %s", e.what());
        } catch (...) {
            log_error("global task threw unknown exception");
        }
    }
}

void GlobalTaskQueue::clear() {
    std::lock_guard<std::mutex> lk(mu_);
    q_.clear();
}

std::size_t GlobalTaskQueue::pending() const {
    std::lock_guard<std::mutex> lk(mu_);
    return q_.size();
}

GlobalTaskQueue& global_task_queue() {
    return g_queue;
}

bool start_global_task_ticker(int32_t interval_ms) {
    if (g_api_ == nullptr || g_api_->startTimer == nullptr) {
        log_warn("global task ticker disabled: no startTimer API");
        return false;
    }
    if (g_ticker_id != 0) return true;   // 已启动，幂等
    if (interval_ms < 1) interval_ms = 1;
    const uint64_t tid = g_api_->startTimer(-1, interval_ms, 1);
    if (tid == 0) {
        // startTimer 返回 0 = timer 表触顶（方案书已知降级路径）。
        log_error("startTimer(-1) failed (table full): global task queue "
                  "will NOT be drained automatically");
        return false;
    }
    g_ticker_id = tid;
    log_info("global task ticker started (id=%llu, interval=%dms)",
             static_cast<unsigned long long>(tid), interval_ms);
    return true;
}

void stop_global_task_ticker() {
    if (g_ticker_id != 0 && g_api_ != nullptr && g_api_->cancelTimer != nullptr) {
        g_api_->cancelTimer(g_ticker_id);
        log_info("global task ticker stopped (id=%llu)",
                 static_cast<unsigned long long>(g_ticker_id));
    }
    g_ticker_id = 0;
    // ★丢弃未执行任务：shutdown 后其捕获的状态（榜单名指针等）可能已失效。
    g_queue.clear();
}

uint64_t global_task_ticker_id() {
    return g_ticker_id;
}

}  // namespace sgs_plugin
