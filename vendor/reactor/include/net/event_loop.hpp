#pragma once

#include "net/unique_fd.hpp"
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <unordered_map>
#include <vector>
    
namespace net {

class EventLoop {
public:
    using Callback = std::function<void(std::uint32_t)>;

    EventLoop();
    EventLoop(const EventLoop&) = delete;
    EventLoop& operator=(const EventLoop&) = delete;

    // 注册、更新、移除与分发只由 loop 线程调用。
    void add(int fd, std::uint32_t events, Callback callback);
    void update(int fd, std::uint32_t events);
    void remove(int fd) noexcept;
    void dispatch(int fd, std::uint32_t events);

    // 可以跨线程投递；调用者保证 EventLoop 仍然存活。
    void queueInLoop(std::function<void()> task);
    void defer(std::function<void()> task);

    // 一次性运行。stop 可跨线程调用，完成当前就绪批和待办快照后退出。
    // stop 后新投递的任务不保证执行；停机协调者应先结束生产者。
    void loop();
    void stop();

private:
    static int checkedFd(int fd, const char* operation);
    void control(int operation, int fd, std::uint32_t events);
    void wakeup();
    void handleWakeup();
    void doPendingTasks();

    UniqueFd epfd_;
    UniqueFd wakeup_fd_;
    std::unordered_map<int, Callback> callbacks_;
    std::mutex pending_mutex_;
    std::vector<std::function<void()>> pending_;
    std::atomic<bool> stop_requested_{false};
};

} // namespace net
