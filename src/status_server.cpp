#include "gateway/status_server.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <stdexcept>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <system_error>
#include <utility>

namespace gateway {
namespace {
void check(int result, const char* operation)
{
    if (result == -1) throw std::system_error(errno, std::generic_category(), operation);
}
} // namespace

StatusServer::StatusServer(net::EventLoop& loop, net::TimerQueue& timers, std::uint16_t port,
                           std::function<std::string()> snapshot)
    : loop_(loop), timers_(timers), snapshot_(std::move(snapshot))
{
    if (!snapshot_) throw std::invalid_argument("status server needs a snapshot callback");
    config_.max_connections = 8;
    config_.max_outstanding = 4;
    config_.max_output_bytes = 4 * (net::HEADER_SIZE + net::MAX_BODY);
    config_.idle_timeout = std::chrono::seconds{5};
    listener_.reset(::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0));
    check(listener_.get(), "status socket");
    int reuse = 1;
    check(::setsockopt(listener_.get(), SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)), "status reuseaddr");
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(port);
    check(::bind(listener_.get(), reinterpret_cast<const sockaddr*>(&address), sizeof(address)), "status bind");
    check(::listen(listener_.get(), 8), "status listen");
    socklen_t length = sizeof(address);
    check(::getsockname(listener_.get(), reinterpret_cast<sockaddr*>(&address), &length), "status getsockname");
    port_ = ntohs(address.sin_port); // port=0 时向测试返回系统分配的端口。
}

StatusServer::~StatusServer() { stop(); }

void StatusServer::start()
{
    if (started_ || listener_.get() < 0) throw std::logic_error("status server can only start once");
    std::weak_ptr<StatusServer> weak = shared_from_this();
    loop_.add(listener_.get(), EPOLLIN, [weak](std::uint32_t) {
        if (auto self = weak.lock(); self && self->running_) self->acceptClients();
    });
    started_ = running_ = true;
    armIdleSweep();
}

void StatusServer::acceptClients()
{
    // 一次只接受有限数量，让采集结果、MQTT 和信号也能获得主循环执行机会。
    for (int count = 0; count < 8; ++count) {
        net::UniqueFd socket(::accept4(listener_.get(), nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC));
        if (socket.get() < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) return;
            check(-1, "status accept");
        }
        if (connections_.size() >= config_.max_connections) continue;
        auto connection = std::make_shared<net::TcpConnection>(std::move(socket), next_id_++, config_);
        const int fd = connection->fd();
        connections_.emplace(fd, connection);
        std::weak_ptr<StatusServer> weak = shared_from_this();
        loop_.add(fd, connection->wantedEvents(), [weak, fd](std::uint32_t events) {
            if (auto self = weak.lock()) self->onClient(fd, events);
        });
    }
}

net::Frame StatusServer::reply(const net::Frame& request)
{
    if (request.type != kStatusRequest || !request.body.empty())
        return {kStatusError, request.request_id, R"({"error":"expected type 10 with an empty body"})"};
    auto body = snapshot_();
    if (body.size() > net::MAX_BODY)
        return {kStatusError, request.request_id, R"({"error":"status response too large"})"};
    return {kStatusReply, request.request_id, std::move(body)};
}

void StatusServer::onClient(int fd, std::uint32_t events)
{
    const auto found = connections_.find(fd);
    if (found == connections_.end()) return;
    auto connection = found->second;
    try {
        if (!connection->handleEvent(events)) { closeClient(connection); return; }
        while (auto request = connection->takeRequest()) {
            // 主线程内的短查询，直接读取快照，无须再进一个工作线程池。
            if (!connection->finishRequest(reply(*request))) { closeClient(connection); return; }
        }
        loop_.update(fd, connection->wantedEvents());
    } catch (const net::ProtocolError&) {
        closeClient(connection);
    }
}

void StatusServer::closeClient(const std::shared_ptr<net::TcpConnection>& connection)
{
    connection->markClosing();
    loop_.remove(connection->fd());
    connections_.erase(connection->fd());
    // 保留 fd 到当前就绪批处理完，避免旧事件遇到已复用的 fd。
    loop_.defer([connection] {});
}

void StatusServer::armIdleSweep()
{
    std::weak_ptr<StatusServer> weak = shared_from_this();
    idle_timer_ = timers_.runAfter(std::chrono::seconds{1}, [weak] {
        if (auto self = weak.lock(); self && self->running_) {
            self->idle_timer_ = 0;
            const auto now = net::TcpConnection::Clock::now();
            for (auto it = self->connections_.begin(); it != self->connections_.end();) {
                auto connection = (it++)->second;
                if (now - connection->lastActivity() >= self->config_.idle_timeout)
                    self->closeClient(connection);
            }
            self->armIdleSweep();
        }
    });
}

void StatusServer::stop()
{
    running_ = false;
    if (idle_timer_ != 0) timers_.cancel(idle_timer_);
    idle_timer_ = 0;
    if (listener_.get() >= 0) {
        loop_.remove(listener_.get());
        auto listener = std::make_shared<net::UniqueFd>(std::move(listener_));
        loop_.defer([listener] {});
    }
    while (!connections_.empty()) {
        auto connection = connections_.begin()->second;
        closeClient(connection);
    }
}

} // namespace gateway
