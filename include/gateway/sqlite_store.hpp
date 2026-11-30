#pragma once

#include "gateway/sample.hpp"

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

struct sqlite3;

namespace gateway {

struct StoredRecord {
    std::string gateway_id;
    std::int64_t record_id;
    Sample sample;
};

class StoreFull : public std::runtime_error {
public:
    StoreFull() : std::runtime_error("sample storage capacity reached") {}
};

// 一个连接由一个线程串行使用；可在启动时创建，再交给专用工作线程。
// max_records 限制全部历史采样行数。满时拒绝新数据，不删除旧记录。
class SqliteStore {
public:
    explicit SqliteStore(const std::string& path, std::size_t max_records = 10000);
    ~SqliteStore();
    SqliteStore(const SqliteStore&) = delete;
    SqliteStore& operator=(const SqliteStore&) = delete;

    std::int64_t append(const Sample& sample);
    std::vector<StoredRecord> pending(std::size_t limit = 100);
    bool acknowledge(std::int64_t id);
    std::int64_t sampleCount() const;
    std::int64_t pendingCount() const;
    const std::string& gatewayId() const noexcept { return gateway_id_; }

private:
    sqlite3* database_{};
    std::size_t max_records_;
    std::string gateway_id_;
};

} // namespace gateway
