#pragma once

#include "gateway/device_config.hpp"
#include "gateway/sample.hpp"

#include <utility>

namespace gateway {

class ModbusCollector {
public:
    explicit ModbusCollector(DeviceConfig config) : config_(std::move(config)) {}

    // 同步执行一次采集：调用线程会等待连接/响应，不能放在 Reactor I/O 回调中。
    // 上下文由本次调用局部独占，完成后关闭并释放；不在此处重试或输出日志。
    // 预期的配置/通信失败返回 CollectError；内存分配等 C++ 异常仍可向上传播。
    //[[nodiscard]]提示调用者此次返回值不应忽略
    [[nodiscard]] CollectResult readOnce() const;

private:
    DeviceConfig config_;
};

} // namespace gateway
