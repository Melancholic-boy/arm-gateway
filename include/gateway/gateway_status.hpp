#pragma once

#include "gateway/collection_scheduler.hpp"
#include "gateway/outbox_uploader.hpp"
#include "gateway/storage_writer.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace gateway {

// 一次查询取得的值快照；在 EventLoop 线程组装，不持有模块指针或数据库连接。
struct GatewayStatus {
    std::string gateway_id; //网关唯一标识
    std::int64_t uptime_ms{};//网关程序已经运行了多少毫秒。
    bool stopping{};//是否请求停止
    std::size_t unsaved{};//未能保存的采样数量
    std::vector<DeviceStats> devices;//所有设备采集状态
    WriterStats storage;//数据库状态
    std::optional<UploadStats> upload; // 未启用上传时为空。
};
// /将 GatewayStatus 结构体转换为 JSON 字符串。
std::string encodeStatus(const GatewayStatus& status);

} // namespace gateway
