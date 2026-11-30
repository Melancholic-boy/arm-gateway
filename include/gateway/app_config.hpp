#pragma once

#include "gateway/collection_scheduler.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace gateway {

struct StorageConfig {
    std::string path;
    std::size_t max_records{10000};
    std::size_t queue_capacity{16};
};

struct UploadConfig {
    bool enabled{false};
    int port{18883};
    std::chrono::milliseconds retry_delay{1000};
};

struct StatusConfig {
    bool enabled{false};
    std::uint16_t port{9007};
};

struct SerialBusConfig {
    SerialBus serial;
    std::size_t worker_group;
};

struct ManualSampleConfig {
    bool enabled{};
    std::string input_name;
    std::string device_id;
};

struct GatewayConfig {
    StorageConfig storage;
    UploadConfig upload;
    StatusConfig status;
    std::chrono::seconds run_for{0};
    std::vector<WorkerGroup> worker_groups;
    std::vector<CollectionPlan> devices;
    std::vector<SerialBusConfig> serial_buses;
    ManualSampleConfig manual_sample;
};

// 只读取和转换配置，不创建目录、数据库或网络连接。
// storage.path 相对于配置文件目录解析；组名在这里转换成调度器使用的索引。
GatewayConfig loadConfig(const std::string& filename);
void validateSerialDevices(const GatewayConfig& config);

} // namespace gateway
