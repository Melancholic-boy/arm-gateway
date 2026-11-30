#pragma once

#include "gateway/sqlite_store.hpp"

#include <string>

struct sqlite3;

namespace gateway {

// 最小接收程序串行使用一个连接；返回之前已完成持久化事务。
class ReceiverStore {
public:
    explicit ReceiverStore(const std::string& path);
    ~ReceiverStore();
    ReceiverStore(const ReceiverStore&) = delete;
    ReceiverStore& operator=(const ReceiverStore&) = delete;

    // true: 首次入库；false: 相同键、相同内容已存在。
    // 相同键却内容不同，或持久化失败时抛出异常，调用者不得发业务 ACK。
    bool save(const StoredRecord& record);

private:
    sqlite3* database_{};
};

} // namespace gateway
