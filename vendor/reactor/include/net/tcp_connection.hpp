#pragma once

#include "net/frame_codec.hpp"
#include "net/server_config.hpp"
#include "net/unique_fd.hpp"
#include <chrono>
#include <deque>
#include <optional>
#include <string>
#include <unordered_set>

namespace net {

// 连接的协议、任务计数和发送状态都只在 EventLoop 线程访问。
class TcpConnection {
public:
    using Clock = std::chrono::steady_clock;
    TcpConnection(UniqueFd socket, std::uint64_t id, const ServerConfig& config);

    int fd() const noexcept { return socket_.get(); }
    std::uint64_t id() const noexcept { return id_; }
    bool closing() const noexcept { return closing_; }
    void markClosing() noexcept { closing_ = true; }
    Clock::time_point lastActivity() const noexcept { return last_activity_; }
    const std::string& closeReason() const noexcept { return close_reason_; }

    bool handleEvent(std::uint32_t events);
    std::optional<Frame> takeRequest();
    bool finishRequest(Frame response);
    bool readyToClose() const noexcept;
    std::uint32_t wantedEvents() const noexcept;
    // 停机后不再解析新请求。已提交任务和已生成响应仍正常排空。
    void beginDrain();

private:
    struct PendingWrite {
        std::uint32_t request_id;
        std::string wire;
        std::size_t sent = 0;
    };
    bool fail(std::string reason);

    UniqueFd socket_;
    std::uint64_t id_;
    std::size_t max_outstanding_;
    std::size_t max_output_bytes_;
    std::size_t io_budget_;
    FrameCodec codec_;
    std::deque<Frame> requests_;
    std::deque<PendingWrite> output_;
    std::unordered_set<std::uint32_t> outstanding_;
    std::size_t processing_ = 0;
    std::size_t queued_bytes_ = 0;
    Clock::time_point last_activity_ = Clock::now();
    bool input_closed_ = false;
    bool closing_ = false;
    bool failed_ = false;
    std::string close_reason_ = "requests drained";
};  

} // namespace net
