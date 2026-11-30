#pragma once

#include <nlohmann/json.hpp>
#include <string_view>

namespace gateway {

// 应用主线程调用。每次输出一个完整 JSON 行，日志文件交给启动环境管理。
void logEvent(std::string_view level, std::string_view event,
              nlohmann::json fields = nlohmann::json::object());

} // namespace gateway
