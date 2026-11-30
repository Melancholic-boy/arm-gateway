#include "gateway/log.hpp"

#include <chrono>
#include <iostream>

namespace gateway {

void logEvent(std::string_view level, std::string_view event, nlohmann::json fields)
{
    fields["timestamp_ms"] = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    fields["level"] = level;
    fields["event"] = event;
    auto& output = level == "error" ? std::cerr : std::cout;
    output << fields.dump() << std::endl;
}

} // namespace gateway
