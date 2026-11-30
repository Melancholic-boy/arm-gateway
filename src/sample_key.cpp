#include "gateway/sample_key.hpp"

#include <array>
#include <cerrno>
#include <filesystem>
#include <fcntl.h>
#include <linux/input.h>
#include <sys/epoll.h>
#include <sys/ioctl.h>

namespace gateway {

bool SampleKey::start(const std::string& input_name, std::function<void()> pressed,
                      std::function<void()> removed)
{
    std::error_code error;
    for (const auto& node : std::filesystem::directory_iterator("/dev/input", error)) {
        if (node.path().filename().string().rfind("event", 0) != 0) continue;
        net::UniqueFd candidate(::open(node.path().c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC));
        char name[128]{};
        if (candidate.get() < 0 || ::ioctl(candidate.get(), EVIOCGNAME(sizeof(name)), name) < 0 ||
            input_name != name) continue;

        loop_.add(candidate.get(), EPOLLIN, [this, pressed = std::move(pressed), removed = std::move(removed)](auto events) {
            std::array<input_event, 8> batch;
            if (!(events & (EPOLLERR | EPOLLHUP))) {
                const auto bytes = ::read(fd_.get(), batch.data(), sizeof(batch));
                //read() 返回的是字节数量，而不是事件数量。
                if (bytes > 0) {
                    for (std::size_t i = 0; i < static_cast<std::size_t>(bytes) / sizeof(input_event); ++i) {
                        const auto& event = batch[i];
                        if (event.type == EV_KEY && event.code == KEY_VOLUMEDOWN && event.value == 1) pressed();
                    }
                    return;
                }
                if (bytes < 0 && (errno == EINTR || errno == EAGAIN)) return;
            }
            stop();
            removed();
        });
        fd_ = std::move(candidate);
        return true;
    }
    return false;
}

void SampleKey::stop() noexcept
{
    if (fd_.get() < 0) return;
    loop_.remove(fd_.get());
    fd_.reset();
}

} // namespace gateway
