#pragma once

#include "net/frame_codec.hpp"
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>

namespace net {

struct ServerConfig {
    std::string bind_address = "127.0.0.1";
    std::uint16_t port = 9006;
    std::size_t worker_threads = 2;
    std::size_t max_pending_tasks = 8;
    std::size_t max_connections = 128;
    std::size_t max_outstanding = 16;
    std::size_t max_output_bytes = 16 * (HEADER_SIZE + MAX_BODY);
    std::size_t accept_budget = 32;
    std::size_t io_budget = 64 * 1024;
    std::chrono::milliseconds idle_timeout{10000};
    std::chrono::milliseconds shutdown_timeout{5000};
    std::chrono::milliseconds accept_retry_delay{100};
    bool verbose = false;

    void validate() const
    {
        constexpr auto maximum_timeout = std::chrono::hours(24);
        if (bind_address.empty() || port == 0 || worker_threads == 0 ||
            max_pending_tasks == 0 || max_connections == 0 ||
            max_outstanding == 0 || max_output_bytes < HEADER_SIZE ||
            accept_budget == 0 || io_budget == 0 ||
            idle_timeout.count() <= 0 || shutdown_timeout.count() <= 0 ||
            accept_retry_delay.count() <= 0) {
            throw std::invalid_argument("invalid server configuration: limits and timeouts must be positive");
        }
        if (idle_timeout > maximum_timeout || shutdown_timeout > maximum_timeout ||
            accept_retry_delay > maximum_timeout)
            throw std::invalid_argument("timeouts must not exceed 24 hours");
    }
};

} // namespace net
