#include "gateway/mqtt_wire.hpp"

#include <nlohmann/json.hpp>

#include <charconv>
#include <chrono>
#include <cmath>
#include <limits>
#include <ratio>
#include <stdexcept>
#include <string_view>
#include <system_error>

namespace gateway {
namespace {

using Json = nlohmann::json;
constexpr std::size_t kMaxPayloadBytes = 8192;

void validateGatewayId(const std::string& value)
{
    if (value.size() != 32 || value.find_first_not_of("0123456789abcdef") != std::string::npos) {
        throw std::invalid_argument("gateway_id must contain 32 lowercase hexadecimal characters");
    }
}

void validateRecordId(std::int64_t value)
{
    if (value <= 0) throw std::invalid_argument("record_id must be positive");
}

const std::string& stringField(const Json& object, const char* name)
{
    const auto& value = object.at(name);
    if (!value.is_string()) throw std::invalid_argument(std::string(name) + " must be a string");
    return value.get_ref<const std::string&>();
}

std::int64_t integerField(const Json& object, const char* name)
{
    const auto& value = object.at(name);
    // nlohmann::json 的 is_number_integer 也包含无符号数，先检查其范围。
    if (value.is_number_unsigned()) {
        const auto number = value.get<std::uint64_t>();
        if (number <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
            return static_cast<std::int64_t>(number);
        }
    } else if (value.is_number_integer()) {
        return value.get<std::int64_t>();
    }
    throw std::invalid_argument(std::string(name) + " must fit a signed 64-bit integer");
}

double realField(const Json& object, const char* name)
{
    const auto& value = object.at(name);
    if (!value.is_number()) throw std::invalid_argument(std::string(name) + " must be numeric");
    const double number = value.get<double>();
    if (!std::isfinite(number)) throw std::invalid_argument(std::string(name) + " must be finite");
    return number;
}

std::int64_t recordIdField(const Json& object)
{
    const auto& text = stringField(object, "record_id");
    if (text.empty() || text.front() < '1' || text.front() > '9' ||
        text.find_first_not_of("0123456789") != std::string::npos) {
        throw std::invalid_argument("record_id must be a positive decimal string without leading zeros");
    }
    std::int64_t value{};
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()) {
        throw std::invalid_argument("record_id exceeds the signed 64-bit range");
    }
    return value;
}

std::uint16_t rawField(const Json& object, const char* name)
{
    const auto number = integerField(object, name);
    if (number < 0 || number > 65535) {
        throw std::invalid_argument(std::string(name) + " must be in 0..65535");
    }
    return static_cast<std::uint16_t>(number);
}

void validateSample(const Sample& sample)
{
    if (sample.device_id.empty() || sample.device_id.size() > 256) {
        throw std::invalid_argument("device_id must contain 1..256 bytes");
    }
    if (!std::isfinite(sample.temperature_c) || !std::isfinite(sample.humidity_percent)) {
        throw std::invalid_argument("sample measurements must be finite");
    }
}

Json parseEnvelope(const std::string& payload, std::string_view kind)
{
    if (payload.empty() || payload.size() > kMaxPayloadBytes) {
        throw std::invalid_argument("MQTT payload must contain 1..8192 bytes");
    }
    auto object = Json::parse(payload);
    if (!object.is_object()) throw std::invalid_argument("MQTT payload must be a JSON object");
    if (integerField(object, "schema_version") != 1 || stringField(object, "kind") != kind) {
        throw std::invalid_argument("unsupported MQTT schema_version or kind");
    }
    validateGatewayId(stringField(object, "gateway_id"));
    return object;
}

std::string serialize(const Json& object)
{
    auto payload = object.dump();
    if (payload.size() > kMaxPayloadBytes) throw std::invalid_argument("MQTT payload exceeds 8192 bytes");
    return payload;
}

std::chrono::system_clock::time_point timeFromMilliseconds(std::int64_t value)
{
    using Duration = std::chrono::system_clock::duration;
    using Milliseconds = std::chrono::milliseconds;
    static_assert(std::ratio_less_equal<Duration::period, Milliseconds::period>::value,
                  "system_clock must have at least millisecond resolution");
    // 64 位毫秒不一定能装进 system_clock（Linux 通常是 64 位纳秒）。
    // 在 duration_cast 的乘法之前判范围，不能先转换再判断溢出。
    const auto minimum = std::chrono::duration_cast<Milliseconds>(Duration::min()).count();
    const auto maximum = std::chrono::duration_cast<Milliseconds>(Duration::max()).count();
    if (value < minimum || value > maximum) {
        throw std::invalid_argument("collected_at_ms is outside the system_clock range");
    }
    return std::chrono::system_clock::time_point{
        std::chrono::duration_cast<Duration>(Milliseconds{value})};
}

} // namespace

std::string ackTopic(const std::string& gateway_id)
{
    validateGatewayId(gateway_id);
    return "gateway/v1/acks/" + gateway_id;
}

std::string encodeRecord(const StoredRecord& record)
{
    validateGatewayId(record.gateway_id);
    validateRecordId(record.record_id);
    validateSample(record.sample);
    const auto& sample = record.sample;
    const auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(
        sample.collected_at.time_since_epoch()).count();
    return serialize(Json{
        {"schema_version", 1}, {"kind", "sample"},
        {"gateway_id", record.gateway_id}, {"record_id", std::to_string(record.record_id)},
        {"device_id", sample.device_id}, {"collected_at_ms", milliseconds},
        {"raw_temperature", sample.raw[0]}, {"raw_humidity", sample.raw[1]},
        {"temperature_c", sample.temperature_c}, {"humidity_percent", sample.humidity_percent}});
}

StoredRecord decodeRecord(const std::string& payload)
{
    const auto object = parseEnvelope(payload, "sample");
    StoredRecord record;
    record.gateway_id = stringField(object, "gateway_id");
    record.record_id = recordIdField(object);
    record.sample.device_id = stringField(object, "device_id");
    record.sample.collected_at = timeFromMilliseconds(integerField(object, "collected_at_ms"));
    record.sample.raw = {rawField(object, "raw_temperature"), rawField(object, "raw_humidity")};
    record.sample.temperature_c = realField(object, "temperature_c");
    record.sample.humidity_percent = realField(object, "humidity_percent");
    validateSample(record.sample);
    return record;
}

std::string encodeAck(const BusinessAck& ack)
{
    validateGatewayId(ack.gateway_id);
    validateRecordId(ack.record_id);
    return serialize(Json{{"schema_version", 1}, {"kind", "ack"},
                          {"gateway_id", ack.gateway_id},
                          {"record_id", std::to_string(ack.record_id)}});
}

BusinessAck decodeAck(const std::string& payload)
{
    const auto object = parseEnvelope(payload, "ack");
    return {stringField(object, "gateway_id"), recordIdField(object)};
}

} // namespace gateway
