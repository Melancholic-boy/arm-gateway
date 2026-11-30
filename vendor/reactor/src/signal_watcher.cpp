#include "net/signal_watcher.hpp"
#include "net/event_loop.hpp"

#include <cerrno>
#include <cstdint>
#include <pthread.h>
#include <stdexcept>
#include <sys/epoll.h>
#include <sys/signalfd.h>
#include <system_error>
#include <utility>

namespace net {

SignalWatcher::SignalWatcher(EventLoop& loop, std::function<void(int)> callback)
    : loop_(loop), callback_(std::move(callback))
{
    if (!callback_) throw std::invalid_argument("empty signal callback");
    sigset_t mask{};
    ::sigemptyset(&mask);
    ::sigaddset(&mask, SIGINT);
    ::sigaddset(&mask, SIGTERM);
    const int error = ::pthread_sigmask(SIG_BLOCK, &mask, &previous_mask_);
    if (error != 0) {
        // pthread API 直接返回错误码，不通过 errno 报告。
        throw std::system_error(error, std::generic_category(), "pthread_sigmask");
    }
    mask_changed_ = true;
    try {
        signal_fd_.reset(::signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC));
        if (signal_fd_.get() == -1) {
            throw std::system_error(errno, std::generic_category(), "signalfd");
        }
        loop_.add(signal_fd_.get(), EPOLLIN,
                  [this](std::uint32_t) { handleReadable(); });
    } catch (...) {
        signal_fd_.reset();
        restoreMask();
        throw;
    }
}

SignalWatcher::~SignalWatcher() noexcept
{
    loop_.remove(signal_fd_.get());
    signal_fd_.reset();
    restoreMask();
}

void SignalWatcher::restoreMask() noexcept
{
    if (mask_changed_) {
        ::pthread_sigmask(SIG_SETMASK, &previous_mask_, nullptr);
        mask_changed_ = false;
    }
}

void SignalWatcher::handleReadable()
{
    for (;;) {
        signalfd_siginfo info{};
        const auto count = ::read(signal_fd_.get(), &info, sizeof(info));
        if (count == static_cast<ssize_t>(sizeof(info))) {
            callback_(static_cast<int>(info.ssi_signo)); // 仍在 loop 线程执行。
            continue;
        }
        if (count == -1 && errno == EINTR) continue;
        if (count == -1 && errno == EAGAIN) return;
        if (count == -1) throw std::system_error(errno, std::generic_category(), "read signalfd");
        throw std::runtime_error("short signalfd read");
    }
}

} // namespace net
