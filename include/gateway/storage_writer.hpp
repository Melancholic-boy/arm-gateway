#pragma once

#include "gateway/sqlite_store.hpp"
#include "net/event_loop.hpp"
#include "net/thread_pool.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <variant>
#include <vector>

namespace gateway {

struct SavedSample {
    std::string gateway_id;
    std::int64_t record_id{};
    std::string device_id;
    std::uint64_t manual_request_id{};
};
struct StorageError {
    std::string device_id;
    std::string message;
    std::uint64_t manual_request_id{};
};
using WriteResult = std::variant<SavedSample, StorageError>;
using PendingResult = std::variant<std::vector<StoredRecord>, StorageError>;
using AckResult = std::variant<bool, StorageError>;

struct WriterStats {
    std::uint64_t accepted{};
    std::uint64_t committed{};
    std::uint64_t failed{};
    std::size_t pending{}; // 已入队，但主线程尚未处理完成通知。
    // 启动时读取一次，之后随 SQL 完成通知更新；查询状态不访问数据库。
    std::int64_t total_records{};
    std::int64_t outbox_records{};
    std::string last_error;
};

class StorageWriter : public std::enable_shared_from_this<StorageWriter> {
public:
    using ResultHandler = std::function<void(WriteResult)>;
    StorageWriter(net::EventLoop& loop, const std::string& path,
                  std::size_t max_records, std::size_t queue_capacity, ResultHandler on_result);

    // make_shared 创建；公开方法和析构均在 loop 线程，loop 要比 writer 活得久。
    // true 只表示进入内存队列，SavedSample 才表示事务提交成功。
    bool submit(Sample sample);
    // 查询和确认也进入同一个数据库线程，避免另开并发写连接。
    bool loadPending(std::size_t limit, std::function<void(PendingResult)> callback);
    bool acknowledge(std::int64_t id, std::function<void(AckResult)> callback);
    void close(std::function<void()> on_drained);
    WriterStats stats() const { return stats_; }
    std::int64_t recoveredPending() const { return recovered_pending_; }
    const std::string& gatewayId() const { return gateway_id_; }

private:
    void complete(WriteResult result);
    void finishCloseIfIdle();

    net::EventLoop& loop_;
    // 启动时创建连接/表；移交给唯一 worker 后，主线程不再访问该连接。
    std::shared_ptr<SqliteStore> store_;
    std::int64_t recovered_pending_{};
    std::string gateway_id_;
    ResultHandler on_result_;
    std::function<void()> on_drained_;
    WriterStats stats_;
    std::size_t operations_{}; // 写入、待发查询、ACK 更新的全部未回传操作。
    bool closing_{};
    net::ThreadPool pool_; // 最先析构：等待所有已接收写入，再释放数据库。
};
} // namespace gateway
