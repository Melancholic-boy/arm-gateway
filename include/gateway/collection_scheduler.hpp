#pragma once

#include "gateway/device_config.hpp"
#include "gateway/sample.hpp"
#include "net/event_loop.hpp"
#include "net/thread_pool.hpp"
#include "net/timer_queue.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace gateway {

// 一个组对应一个有界线程池。不同组互不占用对方的工作线程。
struct WorkerGroup {
    std::string name;
    std::size_t threads{1};
    std::size_t queue_capacity{4};//queue_capacity 计算等待中的任务，不包括正在执行的任务。
};

struct CollectionPlan {
    DeviceConfig device;
    std::chrono::milliseconds interval{1000};     // 成功后等多久再采集
    std::chrono::milliseconds retry_delay{2000};  // 失败或队列满后等多久
    std::size_t worker_group{0};   //工作线程数组索引
};

struct DeviceStats {
    std::string device_id;
    std::uint64_t submitted{};//提交次数
    std::uint64_t succeeded{};//成功收集任务书
    std::uint64_t failed{};
    std::uint64_t queue_full{};//因工作队列满没提交的次数
    bool in_flight{}; // 保证同一设备最多只有一个在途任务。,包括已入工作队列、执行中、等待主线程处理结果
    std::chrono::milliseconds last_elapsed{}; // 入队至读取结束，包括排队时间
    std::string last_error; // 保留最近一次错误，后续成功不会清除。
    std::optional<std::int64_t> last_success_at_ms; // 最近成功样本的系统时间。
    Transport transport{Transport::Tcp};
    std::string bus;
    std::uint64_t consecutive_failures{};
    std::uint64_t manual_requested{};
    std::uint64_t manual_dispatched{};
    std::uint64_t manual_merged{};
};

struct ManualRequest {
    std::uint64_t id;
    bool merged;
};

class CollectionScheduler : public std::enable_shared_from_this<CollectionScheduler> {
public:
    using ResultHandler = std::function<void(CollectResult)>;
    using ManualDispatch = std::function<void(const std::string&, std::uint64_t)>;

    // 用 make_shared 创建。loop/timers 必须比本对象活得久。
    // 所有公开方法及析构均在 loop 线程调用；只有 readOnce 在线程池中执行。
    CollectionScheduler(net::EventLoop& loop, net::TimerQueue& timers,
                        std::vector<WorkerGroup> groups,
                        std::vector<CollectionPlan> plans, ResultHandler on_result, ManualDispatch on_manual_dispatch);
    ~CollectionScheduler() = default; // ThreadPool 析构时 close + join。
    CollectionScheduler(const CollectionScheduler&) = delete;
    CollectionScheduler& operator=(const CollectionScheduler&) = delete;

    void start(); // 每个实例只启动一次，首次采集立即触发。
    ManualRequest trigger(const std::string& device_id); // 应用仅传入配置已校验的设备 ID。
    void stop(std::function<void()> on_drained); // 停止派发，处理完已接收任务后回调。
    std::vector<DeviceStats> stats() const;

private:
    struct DeviceState {
        CollectionPlan plan;
        DeviceStats stats;
        net::TimerQueue::TimerId timer{};
        std::uint64_t pending_manual{};
        bool backing_off{};
    };

    void arm(std::size_t index, std::chrono::milliseconds delay);
    void dispatch(std::size_t index);
    void complete(std::size_t index, std::optional<CollectResult> result,
                  std::exception_ptr exception, std::chrono::milliseconds elapsed);
    void finishStopIfIdle();

    net::EventLoop& loop_;
    net::TimerQueue& timers_;
    std::vector<DeviceState> devices_;
    ResultHandler on_result_;
    ManualDispatch on_manual_dispatch_;
    std::function<void()> on_drained_;
    std::size_t in_flight_{};
    std::uint64_t next_manual_id_{};
    bool started_{};
    bool running_{};
    // 析构时先等待这些线程结束；worker 不直接访问其他成员。
    std::vector<std::unique_ptr<net::ThreadPool>> pools_;
};

} // namespace gateway
