#include "gateway/collection_scheduler.hpp"
#include "gateway/modbus_collector.hpp"

#include <algorithm>
#include <utility>

namespace gateway {

CollectionScheduler::CollectionScheduler(net::EventLoop& loop, net::TimerQueue& timers,
                                         std::vector<WorkerGroup> groups,
                                         std::vector<CollectionPlan> plans,
                                         ResultHandler on_result, ManualDispatch on_manual_dispatch)
    : loop_(loop), timers_(timers), on_result_(std::move(on_result)),
      on_manual_dispatch_(std::move(on_manual_dispatch))
{
    for (auto& plan : plans) {
        DeviceStats stats;
        stats.device_id = plan.device.device_id;
        stats.transport = plan.device.transport;
        stats.bus = plan.device.serial_bus.id;
        devices_.push_back({std::move(plan), std::move(stats)});
    }
    for (const auto& group : groups) {
        pools_.push_back(std::make_unique<net::ThreadPool>(group.threads, group.queue_capacity));
    }
}

void CollectionScheduler::start()
{
    if (started_) throw std::logic_error("scheduler can only start once");
    started_ = true;
    running_ = true;
    for (std::size_t i = 0; i < devices_.size(); ++i) arm(i, std::chrono::milliseconds{0});
}

ManualRequest CollectionScheduler::trigger(const std::string& device_id)
{
    auto device = std::find_if(devices_.begin(), devices_.end(), [&](const auto& item) {
        return item.stats.device_id == device_id;
    });
    ++device->stats.manual_requested;
    if (device->pending_manual) {
        ++device->stats.manual_merged;
        return {device->pending_manual, true};
    }
    device->pending_manual = ++next_manual_id_;
    if (!device->stats.in_flight && !device->backing_off) {
        timers_.cancel(device->timer);
        arm(static_cast<std::size_t>(device - devices_.begin()), std::chrono::milliseconds{0});
    }
    return {device->pending_manual, false};
}

void CollectionScheduler::arm(std::size_t index, std::chrono::milliseconds delay)
{
    std::weak_ptr<CollectionScheduler> weak = shared_from_this();
    devices_[index].timer = timers_.runAfter(delay, [weak, index] {
        if (auto self = weak.lock()) {
            self->devices_[index].timer = 0; // 定时器已经触发，不再持有有效 ID。
            self->dispatch(index);
        }
    });
}

void CollectionScheduler::dispatch(std::size_t index)
{
    auto& device = devices_[index];
    if (!running_ || device.stats.in_flight) return;

    // 1. 主线程预留本设备的一次在途状态，worker 不修改这些字段。
    device.stats.in_flight = true;
    ++in_flight_;//整个调度器当前在途任务数
    const auto queued_at = std::chrono::steady_clock::now();
    const auto manual_id = device.pending_manual;
    std::weak_ptr<CollectionScheduler> weak = shared_from_this();
    auto* loop = &loop_;

    try {
        // 2. 按值捕获配置，工作线程只做一次阻塞采集。
        (void)pools_[device.plan.worker_group]->enqueue(
            [weak, loop, index, config = device.plan.device, queued_at, manual_id] {
                std::optional<CollectResult> result;
                std::exception_ptr exception;
                try {
                    result = ModbusCollector{config}.readOnce();
                    std::visit([manual_id](auto& item) { item.manual_request_id = manual_id; }, *result);
                } catch (...) {
                    // packaged_task 会保存异常。若丢弃 future 又不处理异常，
                    // 主线程就永远收不到完成通知；所以统一回传给主线程。
                    exception = std::current_exception();
                }
                const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - queued_at);

                // 3. eventfd 唤醒事件循环，结果处理回到主线程。
                loop->queueInLoop([weak, index, result = std::move(result), exception, elapsed]() mutable {
                    if (auto self = weak.lock()) {
                        self->complete(index, std::move(result), exception, elapsed);
                    }
                });
            });
        ++device.stats.submitted;
        device.backing_off = false;
        if (manual_id) {
            device.pending_manual = 0;
            ++device.stats.manual_dispatched;
        }
    } catch (const net::PoolFull&) {
        // 队列满表示这次没有提交成功，稍后再试，不累积历史周期。
        device.stats.in_flight = false;
        --in_flight_;
        ++device.stats.queue_full;
        device.backing_off = true;
        arm(index, device.plan.retry_delay);
        return;
    }
    if (manual_id) on_manual_dispatch_(device.stats.device_id, manual_id);
}

void CollectionScheduler::complete(std::size_t index, std::optional<CollectResult> result,
                                   std::exception_ptr exception,
                                   std::chrono::milliseconds elapsed)
{
    auto& device = devices_[index];
    device.stats.in_flight = false;
    device.stats.last_elapsed = elapsed;
    --in_flight_;
    // 普通设备故障是 CollectError；意外 C++ 异常让应用层统一结束运行。
    if (exception) std::rethrow_exception(exception);

    const bool success = std::holds_alternative<Sample>(*result);
    if (success) {
        ++device.stats.succeeded;
        device.stats.consecutive_failures = 0;
        device.stats.last_success_at_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::get<Sample>(*result).collected_at.time_since_epoch()).count();
    } else {
        ++device.stats.failed;
        ++device.stats.consecutive_failures;
        device.stats.last_error = std::get<CollectError>(*result).message;
    }
    on_result_(std::move(*result));

    // 4. 只有本次完成后，才为本设备安排下一次；天然避免任务重叠。
    device.backing_off = !success;
    if (running_) {
        const auto delay = device.pending_manual ? std::chrono::milliseconds{0} : device.plan.interval;
        arm(index, success ? delay : device.plan.retry_delay);
    }
    finishStopIfIdle();
}

void CollectionScheduler::stop(std::function<void()> on_drained)
{
    if (!running_) return; // 重复 Ctrl+C 不会覆盖第一次停机的回调。
    running_ = false;
    on_drained_ = std::move(on_drained);
    for (auto& device : devices_) {
        if (device.timer != 0) timers_.cancel(device.timer);
        device.timer = 0;
    }
    for (auto& pool : pools_) pool->close(); // 已接收的任务继续执行。
    finishStopIfIdle();
}

void CollectionScheduler::finishStopIfIdle()
{
    if (!running_ && in_flight_ == 0 && on_drained_) {
        auto callback = std::move(on_drained_);
        callback(); // 调用者决定何时停止 loop，未来可在这里继续排空存储层。
    }
}

std::vector<DeviceStats> CollectionScheduler::stats() const
{
    std::vector<DeviceStats> result;
    for (const auto& device : devices_) result.push_back(device.stats);
    return result;
}

} // namespace gateway
