#include "net/tcp_connection.hpp"
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <sys/epoll.h>
#include <sys/socket.h>

namespace net {

TcpConnection::TcpConnection(UniqueFd socket, std::uint64_t id, const ServerConfig& config)
    : socket_(std::move(socket)), id_(id), max_outstanding_(config.max_outstanding),
      max_output_bytes_(config.max_output_bytes), io_budget_(config.io_budget) {}

bool TcpConnection::fail(std::string reason)
{
    failed_ = true;
    close_reason_ = std::move(reason);
    return false;
}

bool TcpConnection::handleEvent(std::uint32_t events)
{
    if (failed_) return false;
    if (events & (EPOLLERR | EPOLLHUP)) return fail("socket error or hangup");

    if (!input_closed_ && (events & (EPOLLIN | EPOLLRDHUP))) {
        char buffer[4096];
        std::size_t received = 0;
        while (received < io_budget_) {
            const auto room = std::min(sizeof(buffer), io_budget_ - received);
            auto n = ::recv(fd(), buffer, room, 0);
            if (n == -1) {
                if (errno == EINTR) continue;
                if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                return fail(std::string("recv: ") + std::strerror(errno));
            }
            if (n == 0) {
                input_closed_ = true;
                codec_.checkEof();
                break;
            }
            const auto count = static_cast<std::size_t>(n);
            received += count;
            last_activity_ = Clock::now();
            codec_.append(std::string_view(buffer, count));
            while (auto frame = codec_.tryPop()) {
                if (outstanding_.size() >= max_outstanding_)
                    throw ProtocolError("too many outstanding requests");
                if (!outstanding_.insert(frame->request_id).second)
                    throw ProtocolError("duplicate outstanding request_id");
                requests_.push_back(std::move(*frame));
            }
        }
    }

    if (events & EPOLLOUT) {
        std::size_t written = 0;
        while (!output_.empty() && written < io_budget_) {
            auto& front = output_.front();
            const auto count = std::min(front.wire.size() - front.sent, io_budget_ - written);
            auto n = ::send(fd(), front.wire.data() + front.sent, count, MSG_NOSIGNAL);
            if (n == -1) {
                if (errno == EINTR) continue;
                if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                return fail(std::string("send: ") + std::strerror(errno));
            }
            if (n == 0) return fail("send made no progress");
            const auto sent = static_cast<std::size_t>(n);
            front.sent += sent;
            written += sent;
            queued_bytes_ -= sent;
            last_activity_ = Clock::now();
            if (front.sent == front.wire.size()) {
                outstanding_.erase(front.request_id);
                output_.pop_front();
            }
        }
    }
    return !readyToClose();
}

std::optional<Frame> TcpConnection::takeRequest()
{
    if (requests_.empty()) return std::nullopt;
    auto frame = std::move(requests_.front());
    requests_.pop_front();
    ++processing_;
    return frame;
}

bool TcpConnection::finishRequest(Frame response)
{
    if (processing_ == 0 || outstanding_.count(response.request_id) == 0)
        throw std::logic_error("response has no outstanding request");
    --processing_;
    auto wire = FrameCodec::encode(response);
    if (wire.size() > max_output_bytes_ - queued_bytes_)
        return fail("output byte limit exceeded");
    queued_bytes_ += wire.size();
    output_.push_back(PendingWrite{response.request_id, std::move(wire), 0});
    return true;
}

void TcpConnection::beginDrain()
{
    input_closed_ = true;
    codec_.clear(); // 停机边界上的半帧尚未成为已接受请求。
}

bool TcpConnection::readyToClose() const noexcept
{
    return input_closed_ && requests_.empty() && processing_ == 0 && output_.empty();
}

std::uint32_t TcpConnection::wantedEvents() const noexcept
{
    if (closing_) return 0;
    std::uint32_t events = 0;
    if (!input_closed_) events |= EPOLLIN | EPOLLRDHUP;
    if (!output_.empty()) events |= EPOLLOUT;
    return events;
}

} // namespace net
