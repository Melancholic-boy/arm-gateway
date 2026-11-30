#include "gateway/gateway_status.hpp"

#include <nlohmann/json.hpp>
#include <utility>

namespace gateway {
namespace {
using Json = nlohmann::json;

Json recordId(const std::optional<std::int64_t>& id)
{
    // 与 MQTT 协议一致，大整数业务编号按字符串表示。
    return id ? Json(std::to_string(*id)) : Json(nullptr);
}
} // namespace

std::string encodeStatus(const GatewayStatus& status)
{
    Json devices = Json::array();
    for (const auto& device : status.devices) {
        devices.push_back({
            {"device_id", device.device_id}, {"submitted", device.submitted},
            {"succeeded", device.succeeded}, {"failed", device.failed},
            {"queue_full", device.queue_full}, {"in_flight", device.in_flight},
            {"last_elapsed_ms", device.last_elapsed.count()},
            {"last_success_at_ms", device.last_success_at_ms ? Json(*device.last_success_at_ms) : Json(nullptr)},
            {"last_error", device.last_error},
            {"transport", device.transport == Transport::Rtu ? "rtu" : "tcp"},
            {"bus", device.bus.empty() ? Json(nullptr) : Json(device.bus)},
            {"consecutive_failures", device.consecutive_failures},
            {"manual_requested", device.manual_requested}, {"manual_dispatched", device.manual_dispatched},
            {"manual_merged", device.manual_merged}});
    }
    const auto& storage = status.storage;
    // enabled=false 与 enabled=true、ready=false 含义不同：未配置上传 / 暂未就绪。
    //如果 status.upload 有值，就取出其中的 UploadStats；如果没有值，就创建一个默认的 UploadStats 用于序列化。
    const auto upload = status.upload.value_or(UploadStats{});
    return Json{
        {"schema_version", 1}, {"gateway_id", status.gateway_id},
        {"uptime_ms", status.uptime_ms}, {"stopping", status.stopping}, {"unsaved", status.unsaved},
        {"devices", std::move(devices)},
        {"storage", {
            {"accepted", storage.accepted}, {"committed", storage.committed},
            {"failed", storage.failed}, {"pending", storage.pending},
            {"total_records", storage.total_records}, {"outbox_records", storage.outbox_records},
            {"last_error", storage.last_error}}},
        {"upload", {
            {"enabled", status.upload.has_value()}, {"ready", upload.ready},
            {"published", upload.published}, {"confirmed", upload.confirmed},
            {"ignored_acks", upload.ignored_acks}, {"database_errors", upload.database_errors},
            {"current_record_id", recordId(upload.current_record_id)},
            {"last_confirmed_record_id", recordId(upload.last_confirmed_record_id)},
            {"last_error", upload.last_error}}}
    }.dump();
}

} // namespace gateway
