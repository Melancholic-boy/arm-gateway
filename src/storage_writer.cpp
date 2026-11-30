#include "gateway/storage_writer.hpp"

#include <exception>
#include <stdexcept>
#include <utility>

namespace gateway {

StorageWriter::StorageWriter(net::EventLoop& loop, const std::string& path,
                             std::size_t max_records, std::size_t queue_capacity,
                             ResultHandler on_result)
    : loop_(loop), store_(std::make_shared<SqliteStore>(path, max_records)),
      recovered_pending_(store_->pendingCount()), gateway_id_(store_->gatewayId()),
      on_result_(std::move(on_result)),
      pool_(1, queue_capacity)
{
    if (!on_result_) throw std::invalid_argument("storage writer needs a result handler");
    stats_.total_records = store_->sampleCount();
    stats_.outbox_records = recovered_pending_;
}

bool StorageWriter::submit(Sample sample)
{
    if (closing_) return false;
    std::weak_ptr<StorageWriter> weak = shared_from_this();
    auto* loop = &loop_;
    try {
        (void)pool_.enqueue([weak, loop, store = store_, sample = std::move(sample)] {
            WriteResult result;
            try {
                // append 只有 COMMIT 成功才返回；编号不能提前向外发布。
                const auto id = store->append(sample);
                result = SavedSample{store->gatewayId(), id, sample.device_id, sample.manual_request_id};
            } catch (const std::exception& error) {
                result = StorageError{sample.device_id, error.what(), sample.manual_request_id};
            }
            loop->queueInLoop([weak, result = std::move(result)]() mutable {
                if (auto self = weak.lock()) self->complete(std::move(result));
            });
        });
    } catch (const net::PoolFull&) {
        return false; // 调用者必须处理拒收，不能把它当成保存成功。
    }
    ++stats_.accepted;
    ++stats_.pending;
    ++operations_;
    return true;
}

bool StorageWriter::loadPending(std::size_t limit, std::function<void(PendingResult)> callback)
{
    if (closing_) return false;
    std::weak_ptr<StorageWriter> weak = shared_from_this();
    auto* loop = &loop_;
    try {
        (void)pool_.enqueue([weak, loop, store = store_, limit, callback = std::move(callback)] {
            PendingResult result;
            try { result = store->pending(limit); }
            catch (const std::exception& error) { result = StorageError{"", error.what()}; }
            loop->queueInLoop([weak, result = std::move(result), callback]() mutable {
                if (auto self = weak.lock()) {
                    --self->operations_;
                    if (const auto* error = std::get_if<StorageError>(&result)) {
                        self->stats_.last_error = error->message;
                    }
                    callback(std::move(result));
                    self->finishCloseIfIdle();
                }
            });
        });
    } catch (const net::PoolFull&) { return false; }
    ++operations_;
    return true;
}

bool StorageWriter::acknowledge(std::int64_t id, std::function<void(AckResult)> callback)
{
    if (closing_) return false;
    std::weak_ptr<StorageWriter> weak = shared_from_this();
    auto* loop = &loop_;
    try {
        (void)pool_.enqueue([weak, loop, store = store_, id, callback = std::move(callback)] {
            AckResult result;
            try { result = store->acknowledge(id); }
            catch (const std::exception& error) { result = StorageError{"", error.what()}; }
            loop->queueInLoop([weak, result = std::move(result), callback]() mutable {
                if (auto self = weak.lock()) {
                    --self->operations_;
                    if (const auto* error = std::get_if<StorageError>(&result)) {
                        self->stats_.last_error = error->message;
                    } else if (std::get<bool>(result)) {
                        --self->stats_.outbox_records; // 重复 ACK 没有删除行，不再次扣减。
                    }
                    callback(std::move(result));
                    self->finishCloseIfIdle();
                }
            });
        });
    } catch (const net::PoolFull&) { return false; }
    ++operations_;
    return true;
}

void StorageWriter::complete(WriteResult result)
{
    --stats_.pending;
    --operations_;
    if (std::holds_alternative<SavedSample>(result)) {
        ++stats_.committed;
        ++stats_.total_records;
        ++stats_.outbox_records;
    } else {
        ++stats_.failed;
        stats_.last_error = std::get<StorageError>(result).message;
    }
    on_result_(std::move(result));
    finishCloseIfIdle();
}

void StorageWriter::close(std::function<void()> on_drained)
{
    if (closing_) return;
    closing_ = true;
    on_drained_ = std::move(on_drained);
    pool_.close();
    finishCloseIfIdle();
}

void StorageWriter::finishCloseIfIdle()
{
    if (closing_ && operations_ == 0 && on_drained_) {
        auto callback = std::move(on_drained_);
        callback();
    }
}
} // namespace gateway
