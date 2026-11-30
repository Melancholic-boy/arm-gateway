#pragma once

#include "gateway/sqlite_store.hpp"

#include <cstdint>
#include <string>

namespace gateway {

inline constexpr char kSampleTopic[] = "gateway/v1/samples";

struct BusinessAck {
    std::string gateway_id;
    std::int64_t record_id;
};

// 版本 1 的 JSON 协议；非法字段、不可表示的时间或超大载荷均抛出异常。
// record_id 用十进制字符串传输，避免 JSON 消费者的浮点整数精度损失。
std::string ackTopic(const std::string& gateway_id);
std::string encodeRecord(const StoredRecord& record);
StoredRecord decodeRecord(const std::string& payload);
std::string encodeAck(const BusinessAck& ack);
BusinessAck decodeAck(const std::string& payload);

} // namespace gateway
