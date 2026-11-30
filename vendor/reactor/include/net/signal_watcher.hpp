#pragma once

#include "net/unique_fd.hpp"
#include <functional>
#include <signal.h>

namespace net {

class EventLoop;

class SignalWatcher {
public:
    // 在线程池之前构造，让所有工作线程继承 SIGINT/SIGTERM 屏蔽状态。
    // 析构必须在构造线程，并且先结束所有继承该屏蔽状态的工作线程。
    SignalWatcher(EventLoop& loop, std::function<void(int)> callback);
    ~SignalWatcher() noexcept;
    SignalWatcher(const SignalWatcher&) = delete;
    SignalWatcher& operator=(const SignalWatcher&) = delete;

private:
    void handleReadable();
    void restoreMask() noexcept;

    EventLoop& loop_;
    std::function<void(int)> callback_;
    UniqueFd signal_fd_;
    sigset_t previous_mask_{};
    bool mask_changed_ = false;
};

} // namespace net
