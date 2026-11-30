#pragma once

#include <arpa/inet.h>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace net {

// Wire header, 12 bytes, all integers in network byte order:
// body_length:u32 | version:u16 | type:u16 | request_id:u32 | body:bytes
// body_length excludes the header. Empty/binary bodies are allowed.
// Clients must not reuse an ID while its response is outstanding.
inline constexpr std::size_t HEADER_SIZE = 12;
inline constexpr std::size_t MAX_BODY = 64 * 1024;
inline constexpr std::uint16_t VERSION = 1;
inline constexpr std::uint16_t UPPER = 1;
inline constexpr std::uint16_t PING = 2;
inline constexpr std::uint16_t UPPER_REPLY = 0x8001;
inline constexpr std::uint16_t PONG = 0x8002;
inline constexpr std::uint16_t ERROR_REPLY = 0xffff;

struct Frame {
    std::uint16_t type;
    std::uint32_t request_id;
    std::string body;
};

class ProtocolError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class FrameCodec {
public:
    // Feed bounded receive chunks, then drain tryPop() before appending again.
    // Each connection owns a separate codec; only its EventLoop uses it.
    void append(std::string_view bytes)
    {
        if (bytes.size() > MAX_BUFFER - input_.size()) {
            throw ProtocolError("receive buffer limit exceeded");
        }
        if (!bytes.empty()) input_.append(bytes.data(), bytes.size());
    }

    // nullopt means incomplete, not invalid. The partial frame stays buffered.
    std::optional<Frame> tryPop()
    {
        if (input_.size() < HEADER_SIZE) return std::nullopt;
        const char* p = input_.data();
        const auto body_length = read32(p);
        if (body_length > MAX_BODY) throw ProtocolError("body too large");
        if (read16(p + 4) != VERSION) throw ProtocolError("unsupported version");
        const auto type = read16(p + 6);
        const auto id = read32(p + 8);
        if (id == 0) throw ProtocolError("request_id must be nonzero");

        const auto total = HEADER_SIZE + static_cast<std::size_t>(body_length);
        if (input_.size() < total) return std::nullopt;

        Frame frame{type, id, std::string(p + HEADER_SIZE, body_length)};
        input_.erase(0, total);
        return frame;
    }

    // Call after draining complete frames when recv() returns zero.
    void checkEof() const
    {
        if (!input_.empty()) throw ProtocolError("EOF inside a frame");
    }

    void clear() noexcept { input_.clear(); }

    std::size_t bufferedBytes() const { return input_.size(); }

    static std::string encode(const Frame& frame)
    {
        if (frame.body.size() > MAX_BODY) throw ProtocolError("body too large");
        if (frame.request_id == 0) throw ProtocolError("request_id must be nonzero");
        std::string wire;
        wire.reserve(HEADER_SIZE + frame.body.size());
        append32(wire, static_cast<std::uint32_t>(frame.body.size()));
        append16(wire, VERSION);
        append16(wire, frame.type);
        append32(wire, frame.request_id);
        wire.append(frame.body);
        return wire;
    }

private:
    static std::uint16_t read16(const char* p)
    {
        std::uint16_t value;
        std::memcpy(&value, p, sizeof(value));
        return ntohs(value);
    }
    static std::uint32_t read32(const char* p)
    {
        std::uint32_t value;
        std::memcpy(&value, p, sizeof(value));//复制
        return ntohl(value);
    }
    static void append16(std::string& out, std::uint16_t value)
    {
        value = htons(value);
        out.append(reinterpret_cast<const char*>(&value), sizeof(value));
    }
    static void append32(std::string& out, std::uint32_t value)
    {
        value = htonl(value);
        out.append(reinterpret_cast<const char*>(&value), sizeof(value));
    }

    static constexpr std::size_t MAX_BUFFER = 2 * (HEADER_SIZE + MAX_BODY);
    std::string input_;
};

} // namespace net
