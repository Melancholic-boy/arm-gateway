#pragma once

#include "gateway/app_config.hpp"
#include "gateway/outbox_uploader.hpp"
#include "gateway/sample_key.hpp"
#include "gateway/status_server.hpp"
#include "gateway/storage_writer.hpp"
#include "net/signal_watcher.hpp"

#include <chrono>
#include <cstddef>
#include <memory>
#include <string>

namespace gateway {

// 应用层只负责组装和生命周期，采集、存储、上传仍由原模块实现。
class GatewayApplication {
public:
    explicit GatewayApplication(GatewayConfig config);
    int run(); // 主线程调用一次；直到定时结束或收到 SIGINT/SIGTERM。
    GatewayApplication(const GatewayApplication&) = delete;
    GatewayApplication& operator=(const GatewayApplication&) = delete;

private:
    void onCollection(CollectResult result);
    void onStored(WriteResult result);
    void requestStop(const std::string& reason);
    std::string statusJson() const;

    GatewayConfig config_;
    std::chrono::steady_clock::time_point started_at_{std::chrono::steady_clock::now()};
    net::EventLoop loop_;
    net::TimerQueue timers_;
    // 声明顺序决定初始化顺序：必须先屏蔽信号，再创建任何工作线程。
    net::SignalWatcher signals_;
    SampleKey key_{loop_};
    std::shared_ptr<StorageWriter> writer_;
    std::shared_ptr<CollectionScheduler> scheduler_;
    std::shared_ptr<OutboxUploader> uploader_;
    std::shared_ptr<StatusServer> status_server_;
    bool started_{};
    bool stopping_{};
    std::size_t unsaved_{};
};

} // namespace gateway
