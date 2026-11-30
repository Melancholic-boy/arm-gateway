#pragma once

#include "net/event_loop.hpp"
#include "net/tcp_connection.hpp"
#include "net/timer_queue.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>

namespace gateway {

inline constexpr std::uint16_t kStatusRequest = 10;
inline constexpr std::uint16_t kStatusReply = 11;
inline constexpr std::uint16_t kStatusError = 255;

// make_shared 创建；所有方法与 snapshot 回调在主线程执行。
// snapshot 只读取内存状态，不做数据库或设备 I/O；loop/timers 比本对象活得久。
class StatusServer : public std::enable_shared_from_this<StatusServer> {
public:
    StatusServer(net::EventLoop& loop, net::TimerQueue& timers, std::uint16_t port,
                 std::function<std::string()> snapshot);
    ~StatusServer();
    StatusServer(const StatusServer&) = delete;
    StatusServer& operator=(const StatusServer&) = delete;

    void start();
    void stop(); // 关闭查询入口及连接，不停止共用的 EventLoop。
    std::uint16_t port() const { return port_; }

private:
    void acceptClients();
    void onClient(int fd, std::uint32_t events);
    void closeClient(const std::shared_ptr<net::TcpConnection>& connection);
    void armIdleSweep();
    net::Frame reply(const net::Frame& request);

    net::EventLoop& loop_;
    net::TimerQueue& timers_;
    net::ServerConfig config_;
    net::UniqueFd listener_;
    std::uint16_t port_{};
    std::function<std::string()> snapshot_;
    std::unordered_map<int, std::shared_ptr<net::TcpConnection>> connections_;
    net::TimerQueue::TimerId idle_timer_{};
    std::uint64_t next_id_{1};
    bool started_{};
    bool running_{};
};

} // namespace gateway
