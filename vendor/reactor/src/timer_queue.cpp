#include "net/timer_queue.hpp"
#include "net/event_loop.hpp"

#include <cerrno>
#include <limits>
#include <stdexcept>
#include <sys/epoll.h>
#include <sys/timerfd.h>
#include <system_error>
#include <time.h>
#include <utility>

namespace net {

TimerQueue::TimerQueue(EventLoop& loop)
    : loop_(loop),
      timer_fd_(checkedFd(::timerfd_create(CLOCK_MONOTONIC,//单调计时
                                         TFD_NONBLOCK | TFD_CLOEXEC)))//
{
    loop_.add(timer_fd_.get(), EPOLLIN, [this](std::uint32_t) { onReadable(); });
}

TimerQueue::~TimerQueue() noexcept
{
    loop_.remove(timer_fd_.get()); // 先注销回调，成员随后关闭 fd。
}

int TimerQueue::checkedFd(int fd)
{
    if (fd == -1) throw std::system_error(errno, std::generic_category(), "timerfd_create");
    return fd;
}

std::int64_t TimerQueue::nowNs()
{ 
    timespec now{};
    if (::clock_gettime(CLOCK_MONOTONIC, &now) == -1) {
        throw std::system_error(errno, std::generic_category(), "clock_gettime");
    }
    constexpr std::int64_t NS_PER_SECOND = 1000000000;
    const auto limit = std::numeric_limits<std::int64_t>::max();
    if (now.tv_sec < 0 || now.tv_sec > (limit - now.tv_nsec) / NS_PER_SECOND) {
        throw std::overflow_error("monotonic timestamp out of range");
    }
    return  static_cast<std::int64_t>(now.tv_sec) * NS_PER_SECOND + now.tv_nsec;
}

TimerQueue::TimerId TimerQueue::runAfter(std::chrono::milliseconds delay,
                                       std::function<void()> task)
{
    if (!task) throw std::invalid_argument("empty timer callback");
    const auto now = nowNs();
    constexpr std::int64_t NS_PER_MS = 1000000;
    if (delay.count() < 0 ||
        delay.count() > (std::numeric_limits<std::int64_t>::max() - now) / NS_PER_MS) {
        throw std::invalid_argument("timer delay out of range");
    }
    if (next_id_ == 0) throw std::overflow_error("timer id exhausted");
    const TimerId id = next_id_++;
    const auto deadline = now + delay.count() * NS_PER_MS;
    active_.emplace(id, std::move(task));
    try {
        heap_.push(Node{deadline, id});
    } catch (...) {
        active_.erase(id);
        throw;
    }
    armNext();
    return id;
}

bool TimerQueue::cancel(TimerId id)
{
    // 回调立即释放；堆节点在到达堆顶或触发批量压缩时删除。
    if (active_.erase(id) == 0) return false;
    armNext();
    return true;
}

void TimerQueue::discardCancelledHeads()
{
    while (!heap_.empty() && active_.find(heap_.top().id) == active_.end()) heap_.pop();
}

void TimerQueue::compactCancelledNodes()
{
    // 早截止的长寿命 timer 不能让后面的取消节点无限积压。
    // 只在 heap > 2 * active + 64 时压缩，以摊薄重建开销；减法避免溢出。
    const auto stale = heap_.size() - active_.size();
    if (stale > 64 && stale - 64 > active_.size()) {
        heap_.removeIf([this](const Node& node) noexcept {
            return active_.find(node.id) == active_.end();
        });
    }
}

void TimerQueue::armNext()
{
    discardCancelledHeads();
    compactCancelledNodes();
    itimerspec spec{};
    if (!heap_.empty()) {
        // 全零表示解除定时；启动时刻的零延迟也必须设置成非零截止时间。
        const auto deadline = heap_.top().deadline == 0 ? 1 : heap_.top().deadline;
        spec.it_value.tv_sec = deadline / 1000000000;
        spec.it_value.tv_nsec = deadline % 1000000000;
    }
    // CLOCK_MONOTONIC 的绝对截止时刻；空堆时全零，解除定时。
    if (::timerfd_settime(timer_fd_.get(), TFD_TIMER_ABSTIME, &spec, nullptr) == -1) {
        throw std::system_error(errno, std::generic_category(), "timerfd_settime");
    }
}

void TimerQueue::onReadable()
{
    std::uint64_t expirations = 0;
    for (;;) {
        const auto count = ::read(timer_fd_.get(), &expirations, sizeof(expirations));
        if (count == static_cast<ssize_t>(sizeof(expirations))) break;
        if (count == -1 && errno == EINTR) continue;
        if (count == -1 && errno == EAGAIN) return;
        if (count == -1) throw std::system_error(errno, std::generic_category(), "read timerfd");
        throw std::runtime_error("short timerfd read");
    }

    // 通知计数不等于任务数。逐个移出回调，允许它取消同批其他任务。
    const auto now = nowNs();
    discardCancelledHeads();
    while (!heap_.empty() && heap_.top().deadline <= now) {
        const Node node = heap_.top();
        heap_.pop();
        auto it = active_.find(node.id);
        if (it != active_.end()) {
            auto task = std::move(it->second);
            active_.erase(it);
            task();
        }
        discardCancelledHeads();
    }
    armNext();
}

} // namespace net
