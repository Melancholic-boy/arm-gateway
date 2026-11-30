#pragma once

#include "net/event_loop.hpp"

#include <functional>
#include <string>

namespace gateway {

// EventLoop 线程上的 evdev 监听。释放和自动重复交给内核处理。
class SampleKey {
public:
    explicit SampleKey(net::EventLoop& loop) : loop_(loop) {}
    ~SampleKey() { stop(); }

    bool start(const std::string& input_name, std::function<void()> pressed,
               std::function<void()> removed);
    void stop() noexcept;

private:
    net::EventLoop& loop_;
    net::UniqueFd fd_;
};

} // namespace gateway
