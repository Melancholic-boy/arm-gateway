#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <string>
#include <variant>

namespace gateway {

// 采集成功的数据，还不代表已持久化。稳定 record_id 由后续存储事务生成。
struct Sample {
    std::string device_id;
    // 网关完成读取时的墙上时钟时间，不是设备自身的测量时间。
    std::chrono::system_clock::time_point collected_at{};
    std::array<std::uint16_t, 2> raw{};
    double temperature_c{};
    double humidity_percent{};
    std::uint64_t manual_request_id{}; // 仅供本次进程内日志关联，不写入数据库或 MQTT。
};

enum class CollectStage { Configuration, CreateContext, Connect, Read };

struct CollectError {
    std::string device_id;
    CollectStage stage{CollectStage::Configuration};
    int error_code{}; // 保存的 errno/libmodbus 错误码；本地校验使用 EINVAL 等明确约定。
    std::string message;
    std::uint64_t manual_request_id{};
};

using CollectResult = std::variant<Sample, CollectError>;
//std::variant: C++17提供的类型安全联合体，代表只能有一个类型CollectResult，要么sample，要么CollectError
//可通过std::holds_alternative<Sample>(result)判断是什么类型
//可通过auto* sample = std::get_if<Sample>(&result)取数据，如果是sample，那么返回指向该对象的指针

} // namespace gateway
