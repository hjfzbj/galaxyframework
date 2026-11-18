// src/global_task_queue.hpp
//
// room strand → global strand 的**延迟任务队列**（方案书 8.15 登记项，S7 建立）。
//
// 【为什么需要】
//   框架一批 API 是 **global strand only**（排行榜 getScore/updateScore、
//   资料 getPlayerProfile、存储 savePlayerData 等）。而结算发生在 room strand
//   （GameSession::end_game），**不能**在 room strand 直接调这些 API。
//   → 结算侧只做"纯计算"（算 delta），把"读写榜单"的动作投递到本队列，
//     由 global strand 侧依次执行。
//
// 【为什么不用"直接 startTimer + 单次回调"】
//   定时器回调的 strand 由 roomId 决定（-1 = global）。单次回调需要每个任务
//   一个 timerId，任务多时 timer 表膨胀、且难以在 shutdown 时全部撤销。
//   统一用一个**周期 ticker** 驱动 drain，shutdown 时只需 cancelTimer 一个 id。
//
// 【★shutdown 必须 cancelTimer（方案书 8.15 登记）】
//   全局定时器**不随房间销毁自动取消**。若 shutdown 不撤销，热重载（重新
//   dlopen 插件）后回调会打到已卸载的旧代码地址 → 必崩。因此本模块提供
//   stop_global_task_ticker()，galaxy_plugin_shutdown 内必须调用。

#ifndef SGS_PLUGIN_GLOBAL_TASK_QUEUE_HPP
#define SGS_PLUGIN_GLOBAL_TASK_QUEUE_HPP

#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>

namespace sgs_plugin {

// 延迟任务队列。post 可从任意 strand 调用（内部加锁），drain 仅 global strand。
class GlobalTaskQueue {
public:
    // 投递任务。fn 内**只能调 global-only API**（回调运行在 global strand）。
    // ★lambda 一律**按值捕获**：被捕获的对象必须在任务执行时仍然存活。
    void post(std::function<void()> fn);

    // 消费全部待执行任务（仅 global strand）。
    // ★任务内抛出的异常在此捕获并记录，绝不传播到 C ABI 边界
    //   （方案书 2.5 第 9 条：异常越界 = std::terminate 崩进程）。
    void drain();

    // 丢弃未执行任务（shutdown 用，避免回调打到已失效的状态）。
    void clear();

    std::size_t pending() const;

private:
    mutable std::mutex mu_;
    std::deque<std::function<void()>> q_;
};

// 全局唯一队列（plugin_main.cpp 持有其实例，此处声明供各模块访问）。
GlobalTaskQueue& global_task_queue();

// 启动/停止 global 消费 ticker。
//   start：startTimer(-1, interval_ms, repeat=true)；返回 false = 启动失败
//          （框架 timer 表触顶，此时队列仍可 post，但需靠其它 global 路径 drain）。
//   stop ：cancelTimer，**必须在 galaxy_plugin_shutdown 内调用**。
bool  start_global_task_ticker(int32_t interval_ms = 50);
void  stop_global_task_ticker();
uint64_t global_task_ticker_id();

}  // namespace sgs_plugin

#endif  // SGS_PLUGIN_GLOBAL_TASK_QUEUE_HPP
