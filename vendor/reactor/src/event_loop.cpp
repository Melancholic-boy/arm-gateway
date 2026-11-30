#include "net/event_loop.hpp"

#include <cerrno>
#include <stdexcept>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <system_error>
#include <utility>

namespace net {

EventLoop::EventLoop()
    : epfd_(checkedFd(::epoll_create1(EPOLL_CLOEXEC), "epoll_create1")),
      wakeup_fd_(checkedFd(::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC), "eventfd"))
{
    add(wakeup_fd_.get(), EPOLLIN, [this](std::uint32_t) { handleWakeup(); });
}

int EventLoop::checkedFd(int fd, const char* operation) 
{
    if (fd == -1) throw std::system_error(errno, std::generic_category(), operation);
    return fd;
}

void EventLoop::add(int fd, std::uint32_t events, Callback callback)
{
    if (!callback) throw std::invalid_argument("empty event callback");
    auto [it, inserted] = callbacks_.emplace(fd, std::move(callback));
    if (!inserted) throw std::logic_error("fd already registered");
    try {
        control(EPOLL_CTL_ADD, fd, events);
    } catch (...) {
        callbacks_.erase(it);
        throw;
    }
}

void EventLoop::update(int fd, std::uint32_t events)
{
    control(EPOLL_CTL_MOD, fd, events);
}

void EventLoop::remove(int fd) noexcept
{
    if (callbacks_.find(fd) == callbacks_.end()) return;
    const int saved_errno = errno;
    // 析构路径也使用此接口；即使内核登记已不存在，也清除应用层回调。
    while (::epoll_ctl(epfd_.get(), EPOLL_CTL_DEL, fd, nullptr) == -1 && errno == EINTR) {}
    callbacks_.erase(fd);
    errno = saved_errno;
}

void EventLoop::dispatch(int fd, std::uint32_t events)
{
    auto it = callbacks_.find(fd);
    if (it == callbacks_.end()) return;
    auto callback = it->second; // 回调执行期间可能更新登记表。
    callback(events);
}

void EventLoop::queueInLoop(std::function<void()> task)
{
    if (!task) throw std::invalid_argument("empty pending task");
    {
        std::lock_guard<std::mutex> lock(pending_mutex_);
        pending_.push_back(std::move(task));
    }
    // 先保存任务再通知，避免循环被唤醒时任务尚未入队。
    wakeup();
}

void EventLoop::defer(std::function<void()> task)
{
    queueInLoop(std::move(task));
}

void EventLoop::stop()
{
    stop_requested_.store(true, std::memory_order_release);
    wakeup();
}

void EventLoop::wakeup()
{
    while (::eventfd_write(wakeup_fd_.get(), 1) == -1) {
        if (errno == EINTR) continue;
        if (errno == EAGAIN) return; // 已有可读通知，不需要再写。
        throw std::system_error(errno, std::generic_category(), "eventfd_write");
    }
}

void EventLoop::handleWakeup()
{
    eventfd_t count;
    while (::eventfd_read(wakeup_fd_.get(), &count) == -1) {
        if (errno == EINTR) continue;
        if (errno == EAGAIN) return;
        throw std::system_error(errno, std::generic_category(), "eventfd_read");
    }
}

void EventLoop::control(int operation, int fd, std::uint32_t events)
{
    epoll_event ev{};
    ev.data.fd = fd;
    ev.events = events;
    if (::epoll_ctl(epfd_.get(), operation, fd,
                    operation == EPOLL_CTL_DEL ? nullptr : &ev) == -1) {
        throw std::system_error(errno, std::generic_category(), "epoll_ctl");
    }
}

void EventLoop::doPendingTasks()
{
    std::vector<std::function<void()>> tasks;
    {
        std::lock_guard<std::mutex> lock(pending_mutex_);
        tasks.swap(pending_);
    }
    for (auto& task : tasks) task(); // 锁外执行，允许任务再次投递。
}

void EventLoop::loop()
{
    constexpr int MAX_EVENTS = 64;
    epoll_event ready[MAX_EVENTS];
    for (;;) {
        const int timeout = stop_requested_.load(std::memory_order_acquire) ? 0 : -1;
        const int count = ::epoll_wait(epfd_.get(), ready, MAX_EVENTS, timeout);
        if (count == -1) {
            if (errno == EINTR) continue;
            throw std::system_error(errno, std::generic_category(), "epoll_wait");
        }
        // 先处理整批就绪事件，再执行延迟任务，避免回调中销毁连接。
        for (int i = 0; i < count; ++i) dispatch(ready[i].data.fd, ready[i].events);
        doPendingTasks();
        if (stop_requested_.load(std::memory_order_acquire)) return;
    }
}

} // namespace net
