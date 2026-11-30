#pragma once

#include "gateway/mqtt_client.hpp"
#include "gateway/storage_writer.hpp"
#include "net/timer_queue.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace gateway {

struct UploadStats {
    std::uint64_t published{};          // 成功交给MQTT层发布出去的记录总数（调用publish返回true，进入mosquitto发送队列，不等于后端入库确认）
    std::uint64_t confirmed{};          // 收到业务ACK、后端已经成功入库的记录总数（真正完成上报）
    std::uint64_t ignored_acks{};       // 收到的业务ACK但是当前并不需要、直接丢弃不处理的数量：比如ACK对应的记录不是当前正在等待回执的这条、重复ACK、过时ACK
    std::uint64_t database_errors{};    // SQLite数据库操作失败计数，查询outbox、插入、更新、删除记录出错都会累加
    bool ready{};                       // MQTT就绪标记：MQTT连接成功 + ACK主题订阅成功，等价于 is_ready，代表可以正常发起上报
    std::optional<std::int64_t> current_record_id; // 当前正在等待业务ACK的record_id；没有待回执记录时为空
    std::optional<std::int64_t> last_confirmed_record_id; // 本次进程运行期间，最近一条收到ACK确认的记录ID；程序重启后清零，不持久化到数据库
    std::string last_error;             // 最近一次发生的错误文本，用于日志、监控排查（数据库失败、mqtt异常等）
};

// 主线程管理状态；MQTT 的网络线程由 MqttClient 管理，SQL 由 StorageWriter 管理。
class OutboxUploader : public std::enable_shared_from_this<OutboxUploader> {
public:
    using Reporter = std::function<void(const std::string&)>;
    OutboxUploader(net::EventLoop& loop, net::TimerQueue& timers,
                   std::shared_ptr<StorageWriter> writer, MqttConfig config,
                   std::chrono::milliseconds retry_delay, Reporter report);
    void start();
    void stop(); // 留下未业务确认的 outbox；随后调用 writer.close() 排空 SQL。
    UploadStats stats() const;

private:
    void arm();
    void pump();
    void onMessage(const std::string& topic, const std::string& payload);
    void confirmCurrent();

    net::TimerQueue& timers_;
    std::shared_ptr<StorageWriter> writer_;
    MqttClient client_;
    std::chrono::milliseconds retry_delay_;
    Reporter report_;
    std::optional<StoredRecord> current_;
    std::chrono::steady_clock::time_point next_send_{};
    std::chrono::steady_clock::time_point next_load_{};
    net::TimerQueue::TimerId timer_{};
    UploadStats stats_;
    bool started_{};
    bool running_{};
    bool loading_{};
    bool confirming_{};
    bool business_ack_{};
    bool sent_{};
};
} // namespace gateway
