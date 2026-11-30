#pragma once

#include <unistd.h>
#include <utility>

namespace net {

class UniqueFd {
public:
    explicit UniqueFd(int fd = -1) noexcept : fd_(fd) {}
    ~UniqueFd() noexcept { reset(); }

    UniqueFd(const UniqueFd&) = delete;
    UniqueFd& operator=(const UniqueFd&) = delete;

    UniqueFd(UniqueFd&& other) noexcept : fd_(other.release()) {}
    UniqueFd& operator=(UniqueFd&& other) noexcept
    {
        if (this != &other) reset(other.release());
        return *this;
    }

    int get() const noexcept { return fd_; }
    int release() noexcept { return std::exchange(fd_, -1); }

    void reset(int fd = -1) noexcept
    {
        if (fd_ == fd) return;
        const int old = std::exchange(fd_, fd);
        // Linux 上 close 被 EINTR 中断也不能重试，以免关闭已复用的编号。
        if (old != -1) ::close(old);
    }

private:
    int fd_;
};

} // namespace net
