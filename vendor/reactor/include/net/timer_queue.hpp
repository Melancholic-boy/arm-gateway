#pragma once

#include "net/unique_fd.hpp"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <functional>
#include <queue>
#include <unordered_map>
#include <vector>

namespace net {

class EventLoop;

class TimerQueue {
public:
    using TimerId = std::uint64_t;

    explicit TimerQueue(EventLoop& loop);
    ~TimerQueue() noexcept;
    TimerQueue(const TimerQueue&) = delete;
    TimerQueue& operator=(const TimerQueue&) = delete;

    // 只在 loop 线程调用；不允许在回调执行中销毁 TimerQueue。
    TimerId runAfter(std::chrono::milliseconds delay, std::function<void()> task);
    bool cancel(TimerId id);
    // loop 线程上的只读诊断；节点数包括尚未清理的取消节点。
    std::size_t activeCount() const noexcept { return active_.size(); }
    std::size_t storedNodeCount() const noexcept { return heap_.size(); }

private:
    struct Node { std::int64_t deadline; TimerId id; };
    struct Later {
        bool operator()(const Node& a, const Node& b) const noexcept
        {
            if (a.deadline != b.deadline) return a.deadline > b.deadline;
            return a.id > b.id;
        }
    };
    class Heap : public std::priority_queue<Node, std::vector<Node>, Later> {
    public:
        template<class Predicate>
        void removeIf(Predicate predicate)
        {
            // 原地过滤，不申请额外内存；Node 移动和比较均不会抛异常。
            this->c.erase(std::remove_if(this->c.begin(), this->c.end(), predicate),
                          this->c.end());
            std::make_heap(this->c.begin(), this->c.end(), this->comp);
        }
    };

    static int checkedFd(int fd);
    static std::int64_t nowNs();
    void discardCancelledHeads();
    void compactCancelledNodes();
    void armNext();
    void onReadable();

    EventLoop& loop_;
    UniqueFd timer_fd_;
    Heap heap_;
    std::unordered_map<TimerId, std::function<void()>> active_;
    TimerId next_id_ = 1;
};

} // namespace net
