#include "gateway/gateway_application.hpp"
#include "gateway/gateway_status.hpp"
#include "gateway/log.hpp"

#include <filesystem>
#include <stdexcept>
#include <utility>

namespace gateway {
namespace {

nlohmann::json origin(const std::string& device, std::uint64_t manual_id)
{
    nlohmann::json data{{"device_id", device}, {"source", manual_id ? "manual" : "periodic"}};
    if (manual_id) data["request_id"] = std::to_string(manual_id);
    return data;
}

} // namespace

GatewayApplication::GatewayApplication(GatewayConfig config)
    : config_(std::move(config)), timers_(loop_),
      signals_(loop_, [this](int signal) { requestStop("signal " + std::to_string(signal)); })
{
    validateSerialDevices(config_);
    std::filesystem::create_directories(std::filesystem::path(config_.storage.path).parent_path());
    writer_ = std::make_shared<StorageWriter>(loop_, config_.storage.path,
        config_.storage.max_records, config_.storage.queue_capacity,
        [this](WriteResult result) { onStored(std::move(result)); });
    scheduler_ = std::make_shared<CollectionScheduler>(loop_, timers_,
        config_.worker_groups, config_.devices,
        [this](CollectResult result) { onCollection(std::move(result)); },
        [](const std::string& device, std::uint64_t id) {
            logEvent("info", "manual_dispatched", origin(device, id));
        });
    if (config_.upload.enabled) {
        uploader_ = std::make_shared<OutboxUploader>(loop_, timers_, writer_,
            MqttConfig{"127.0.0.1", config_.upload.port, "gateway-" + writer_->gatewayId()},
            config_.upload.retry_delay,
            [](const std::string& message) { logEvent("info", "upload", {{"message", message}}); });
    }
    if (config_.status.enabled) {
        status_server_ = std::make_shared<StatusServer>(loop_, timers_, config_.status.port,
            [this] { return statusJson(); });
    }
}

int GatewayApplication::run()
{
    if (started_) throw std::logic_error("application can only run once");
    started_ = true;
    if (config_.run_for.count() > 0) {
        timers_.runAfter(std::chrono::duration_cast<std::chrono::milliseconds>(config_.run_for),
            [this] { requestStop("duration"); });
    }
    if (status_server_) status_server_->start();
    scheduler_->start();
    if (uploader_) uploader_->start();
    if (config_.manual_sample.enabled) {
        auto unavailable = [this] {
            logEvent("warning", "sample_key_unavailable", {{"input_name", config_.manual_sample.input_name}});
        };
        if (key_.start(config_.manual_sample.input_name, [this] {
            const auto& id = config_.manual_sample.device_id;
            const auto request = scheduler_->trigger(id);
            auto data = origin(id, request.id);
            data["merged"] = request.merged;
            logEvent("info", "manual_requested", std::move(data));
        }, unavailable))
            logEvent("info", "sample_key_ready", {{"input_name", config_.manual_sample.input_name}});
        else unavailable();
    }
    logEvent("info", "service_ready", {
        {"gateway_id", writer_->gatewayId()}, {"database_path", config_.storage.path},
        {"devices", config_.devices.size()}, {"recovered_pending", writer_->recoveredPending()},
        {"mqtt_enabled", config_.upload.enabled},
        {"status_port", status_server_ ? status_server_->port() : 0}});
    loop_.loop();

    const auto storage = writer_->stats();
    const auto upload = uploader_ ? uploader_->stats() : UploadStats{};
    logEvent("info", "service_stopped", {
        {"accepted", storage.accepted}, {"committed", storage.committed},
        {"failed", storage.failed}, {"pending", storage.pending}, {"unsaved", unsaved_},
        {"confirmed", upload.confirmed}, {"database_errors", upload.database_errors},
        {"outbox_records", storage.outbox_records}});
    return unsaved_ == 0 && upload.database_errors == 0 ? 0 : 1;
}

void GatewayApplication::onCollection(CollectResult result)
{
    if (const auto* sample = std::get_if<Sample>(&result)) {
        if (sample->manual_request_id) {
            auto data = origin(sample->device_id, sample->manual_request_id);
            data.update({{"raw", sample->raw}, {"temperature_c", sample->temperature_c},
                         {"humidity_percent", sample->humidity_percent}});
            logEvent("info", "manual_sampled", std::move(data));
        }
        if (!writer_->submit(*sample)) {
            ++unsaved_;
            auto data = origin(sample->device_id, sample->manual_request_id);
            data["error"] = "storage queue full";
            logEvent("error", "sample_unsaved", std::move(data));
            requestStop("storage queue full");
        }
    } else {
        const auto& error = std::get<CollectError>(result);
        auto data = origin(error.device_id, error.manual_request_id);
        data["message"] = error.message;
        data["error_code"] = error.error_code;
        logEvent("warning", "collection_failed", std::move(data));
    }
}

void GatewayApplication::onStored(WriteResult result)
{
    if (const auto* saved = std::get_if<SavedSample>(&result)) {
        auto data = origin(saved->device_id, saved->manual_request_id);
        data["record_id"] = std::to_string(saved->record_id);
        logEvent("info", "sample_saved", std::move(data));
    } else {
        const auto& error = std::get<StorageError>(result);
        ++unsaved_;
        auto data = origin(error.device_id, error.manual_request_id);
        data["error"] = error.message;
        logEvent("error", "sample_unsaved", std::move(data));
        requestStop("storage write failed");
    }
}

void GatewayApplication::requestStop(const std::string& reason)
{
    if (stopping_) return;
    stopping_ = true;
    key_.stop();
    logEvent("info", "stop_requested", {{"reason", reason}});
    // 停机只有一条路径：信号、时长和保存失败都进入这里。
    scheduler_->stop([this] {
        if (uploader_) uploader_->stop();
        writer_->close([this] {
            if (status_server_) status_server_->stop();
            loop_.stop();
        });
    });
}

std::string GatewayApplication::statusJson() const
{
    GatewayStatus status;
    status.gateway_id = writer_->gatewayId();
    status.uptime_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started_at_).count();
    status.stopping = stopping_;
    status.unsaved = unsaved_;
    status.devices = scheduler_->stats();
    status.storage = writer_->stats();
    if (uploader_) status.upload = uploader_->stats();
    return encodeStatus(status);
}

} // namespace gateway
