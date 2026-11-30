#include "gateway/outbox_uploader.hpp"
#include "gateway/mqtt_wire.hpp"

#include <stdexcept>
#include <utility>

namespace gateway {
using namespace std::chrono_literals;

OutboxUploader::OutboxUploader(net::EventLoop& loop, net::TimerQueue& timers,
                               std::shared_ptr<StorageWriter> writer, MqttConfig config,
                               std::chrono::milliseconds retry_delay, Reporter report)
    : timers_(timers), writer_(std::move(writer)), client_(loop, std::move(config)),
      retry_delay_(retry_delay), report_(std::move(report))
{
    if (!writer_ || !report_ || retry_delay_.count() <= 0)
        throw std::invalid_argument("uploader needs writer, reporter and positive retry delay");
}

void OutboxUploader::start()
{
    if (started_) throw std::logic_error("uploader can only start once");
    std::weak_ptr<OutboxUploader> weak = shared_from_this();
    started_ = running_ = true;
    client_.start(ackTopic(writer_->gatewayId()),
    //mqtt连接准备
        [weak] { if (auto self = weak.lock()) self->report_("mqtt ready: ACK subscription active"); },
    //收到mqtt消息
        [weak](std::string topic, std::string payload) {
            if (auto self = weak.lock()) self->onMessage(topic, payload);
        },
    //mqtt离线
        [weak] { if (auto self = weak.lock()) self->report_("mqtt offline: outbox retained"); });
    arm();
}

void OutboxUploader::arm()
{
    std::weak_ptr<OutboxUploader> weak = shared_from_this();
    timer_ = timers_.runAfter(100ms, [weak] {
        if (auto self = weak.lock()) {
            self->timer_ = 0;
            self->pump();
            if (self->running_) self->arm();
        }
    });
}

void OutboxUploader::pump()
{
    //是否在运行
    if (!running_) return;
    const auto now = std::chrono::steady_clock::now();
    if (current_ && business_ack_) {
        if (!confirming_ && now >= next_send_) confirmCurrent();//让 StorageWriter 删除对应的 Outbox 记录。
        return;
    }
    
    if (!client_.ready()) return;
    //mqtt连接就绪
    if (current_) {
        if (now >= next_send_ && !client_.busy()) {
            if (client_.publish(kSampleTopic, encodeRecord(*current_))) {
                sent_ = true;
                ++stats_.published;
                report_("published record_id=" + std::to_string(current_->record_id));
                next_send_ = now + retry_delay_;
            }
        }
        return;
    }
    
    if (loading_ || now < next_load_) return;
    std::weak_ptr<OutboxUploader> weak = shared_from_this();
    loading_ = true;
    if (!writer_->loadPending(1, [weak](PendingResult result) {
        if (auto self = weak.lock()) {
            self->loading_ = false;
            if (!self->running_) return;
            if (auto* records = std::get_if<std::vector<StoredRecord>>(&result)) {
                if (!records->empty()) {
                    self->current_ = std::move(records->front());
                    self->business_ack_ = false;
                    self->sent_ = false;
                    self->next_send_ = std::chrono::steady_clock::now();
                }
            } else {
                ++self->stats_.database_errors;
                self->stats_.last_error = "load pending failed: " + std::get<StorageError>(result).message;
                self->report_(self->stats_.last_error);
            }
        }
    })) loading_ = false;
    next_load_ = now + 200ms;
}

void OutboxUploader::onMessage(const std::string& topic, const std::string& payload)
{
    if (!running_) return;
    try {
        const auto ack = decodeAck(payload);
        if (topic != ackTopic(writer_->gatewayId()) || ack.gateway_id != writer_->gatewayId() ||
            !current_ || !sent_ || ack.record_id != current_->record_id) {
            ++stats_.ignored_acks;
            return;
        }
        // 此标记仅来自业务 ACK；MQTT PUBACK 只由 transport 用来释放发送额度。
        business_ack_ = true;
        next_send_ = std::chrono::steady_clock::now();
    } catch (const std::exception& error) {
        ++stats_.ignored_acks;
        report_("ignored ACK: " + std::string(error.what()));
    }
}

void OutboxUploader::confirmCurrent()
{
    std::weak_ptr<OutboxUploader> weak = shared_from_this();
    confirming_ = true;
    if (!writer_->acknowledge(current_->record_id, [weak](AckResult result) {
        if (auto self = weak.lock()) {
            self->confirming_ = false;
            if (const auto* error = std::get_if<StorageError>(&result)) {
                ++self->stats_.database_errors;
                self->stats_.last_error = "local ACK update failed: " + error->message;
                self->report_(self->stats_.last_error);
                self->next_send_ = std::chrono::steady_clock::now() + self->retry_delay_;
            } else {
                ++self->stats_.confirmed;
                self->stats_.last_confirmed_record_id = self->current_->record_id;
                self->report_("confirmed record_id=" + std::to_string(self->current_->record_id));
                self->current_.reset();
                self->business_ack_ = false;
            }
        }
    })) confirming_ = false;
}

void OutboxUploader::stop()
{
    if (!running_) return;
    running_ = false;
    if (timer_ != 0) timers_.cancel(timer_);
    timer_ = 0;
    client_.stop();
}

UploadStats OutboxUploader::stats() const
{
    auto result = stats_;
    result.ready = client_.ready();
    if (current_) result.current_record_id = current_->record_id;
    return result;
}
} // namespace gateway
