#include "gateway/app_config.hpp"

#include <nlohmann/json.hpp>
#include <arpa/inet.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <limits>
#include <set>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <sys/stat.h>

namespace gateway {
namespace {
using Json = nlohmann::json;

[[noreturn]] void invalid(const std::string& field, const std::string& reason)
{
    throw std::invalid_argument("config " + field + ": " + reason);
}

// 一个小检查避免拼错字段后悄悄使用默认值；不引入通用配置框架。
void fields(const Json& object, std::initializer_list<std::string_view> allowed,
            const std::string& path)
{
    if (!object.is_object()) invalid(path, "expected an object");
    for (const auto& item : object.items()) {
        if (std::find(allowed.begin(), allowed.end(), item.key()) == allowed.end())
            invalid(path + "." + item.key(), "unknown field");
    }
}

std::int64_t integer(const Json& object, const char* key, std::int64_t fallback,
                     std::int64_t minimum, std::int64_t maximum, const std::string& path)
{
    const auto found = object.find(key);
    if (found == object.end()) return fallback;
    const auto field = path + "." + key;
    // get<int>() 会把 JSON 浮点数截断；先确认整数类型和范围再转换。
    if (!found->is_number_integer()) invalid(field, "expected an integer");
    if (found->is_number_unsigned() &&
        found->get<std::uint64_t>() > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
        invalid(field, "integer is too large");
    const auto value = found->get<std::int64_t>();
    if (value < minimum || value > maximum)
        invalid(field, "expected " + std::to_string(minimum) + ".." + std::to_string(maximum));
    return value;
}

std::string text(const Json& object, const char* key, const std::string& path,
                 const char* fallback = nullptr)
{
    const auto found = object.find(key);
    if (found == object.end()) {
        if (fallback) return fallback;
        invalid(path + "." + key, "required field is missing");
    }
    if (!found->is_string()) invalid(path + "." + key, "expected a string");
    auto result = found->get<std::string>();
    if (result.empty() || result.find('\0') != std::string::npos)
        invalid(path + "." + key, "expected a nonempty string without NUL bytes");
    return result;
}

bool enabled(const Json& object, const std::string& path)
{
    const auto found = object.find("enabled");
    if (found == object.end()) return false;
    if (!found->is_boolean()) invalid(path + ".enabled", "expected true or false");
    return found->get<bool>();
}

const Json& array(const Json& root, const char* key, std::size_t maximum)
{
    const auto found = root.find(key);
    if (found == root.end() || !found->is_array() || found->empty() || found->size() > maximum)
        invalid(key, "expected an array with 1.." + std::to_string(maximum) + " entries");
    return *found;
}

RegisterField point(const Json& object, const std::string& path, int count)
{
    fields(object, {"offset", "type", "scale","bias"}, path);
    if (!object.contains("offset")) invalid(path + ".offset", "required field is missing");
    const auto type = text(object, "type", path);
    if (type != "i16" && type != "u16") invalid(path + ".type", "expected i16 or u16");
    if (!object.contains("scale") || !object.at("scale").is_number()) invalid(path + ".scale", "expected a number");
    const auto scale = object.at("scale").get<double>();
    if (!std::isfinite(65535 * scale)) invalid(path + ".scale", "scaled word must be finite");
    if(object.contains("bias")&&!object.at("bias").is_number())  invalid(path + ".bias", "expected a number");
    const auto bias = object.value("bias",0.0);
    return {static_cast<int>(integer(object, "offset", 0, 0, count - 1, path)), type == "i16", scale,bias};
}

RegisterMap registerMap(const Json& map, const std::string& path)
{
    fields(map, {"function", "start_address", "count", "temperature", "humidity"}, path);
    const int function = integer(map, "function", 3, 3, 4, path);
    const int start = integer(map, "start_address", 0, 0, 65535, path);
    const int count = integer(map, "count", 2, 2, 125, path);
    if (start + count > 65536) invalid(path, "register range exceeds 65535");
    const auto temperature = point(map.at("temperature"), path + ".temperature", count);
    const auto humidity = point(map.at("humidity"), path + ".humidity", count);
    if (temperature.offset == humidity.offset) invalid(path, "points must use different offsets");
    return {function, start, count, temperature, humidity};
}
} // namespace

GatewayConfig loadConfig(const std::string& filename)
{
    std::ifstream input(filename);
    if (!input) throw std::runtime_error("cannot read config file: " + filename);
    const auto root = Json::parse(input);
    fields(root, {"schema_version", "run_seconds", "storage", "mqtt", "status", "worker_groups", "devices",
                  "serial_buses", "manual_sample"}, "root");
    if (!root.contains("schema_version")) invalid("schema_version", "required field is missing");
    const bool v2 = integer(root, "schema_version", 1, 1, 2, "root") == 2;
    if (!v2 && (root.contains("serial_buses") || root.contains("manual_sample")))
        invalid("schema_version", "RTU and manual sampling require version 2");
    const auto int_max = std::numeric_limits<int>::max();
    GatewayConfig config;
    config.run_for = std::chrono::seconds(integer(root, "run_seconds", 0, 0, int_max, "root"));

    if (!root.contains("storage")) invalid("storage", "required field is missing");
    const auto& storage = root.at("storage");
    fields(storage, {"path", "max_records", "queue_capacity"}, "storage");
    auto database_path = std::filesystem::path(text(storage, "path", "storage"));
    if (database_path.is_relative())
        database_path = std::filesystem::absolute(filename).parent_path() / database_path;
    config.storage.path = database_path.lexically_normal().string();
    const auto record_limit = static_cast<std::int64_t>(std::min<std::uint64_t>(
        std::numeric_limits<std::size_t>::max(), std::numeric_limits<std::int64_t>::max()));
    config.storage.max_records = static_cast<std::size_t>(integer(
        storage, "max_records", 10000, 1, record_limit, "storage"));
    config.storage.queue_capacity = static_cast<std::size_t>(integer(
        storage, "queue_capacity", 16, 1, 4096, "storage"));

    const Json empty_object = Json::object();
    const auto& mqtt = root.contains("mqtt") ? root.at("mqtt") : empty_object;
    fields(mqtt, {"enabled", "port", "retry_ms"}, "mqtt");
    config.upload.enabled = enabled(mqtt, "mqtt");
    config.upload.port = static_cast<int>(integer(mqtt, "port", 18883, 1, 65535, "mqtt"));
    config.upload.retry_delay = std::chrono::milliseconds(integer(mqtt, "retry_ms", 1000, 1, int_max, "mqtt"));
    const auto& status = root.contains("status") ? root.at("status") : empty_object;
    fields(status, {"enabled", "port"}, "status");
    config.status.enabled = enabled(status, "status");
    config.status.port = static_cast<std::uint16_t>(integer(status, "port", 9007, 1, 65535, "status"));

    // 配置使用组名表达关系；只有转换层需要知道内部索引。
    std::unordered_map<std::string, std::size_t> group_indices;
    for (const auto& group : array(root, "worker_groups", 16)) {
        const auto path = "worker_groups[" + std::to_string(config.worker_groups.size()) + "]";
        fields(group, {"name", "threads", "queue_capacity"}, path);
        WorkerGroup settings;
        settings.name = text(group, "name", path);
        if (!group_indices.emplace(settings.name, config.worker_groups.size()).second)
            invalid(path + ".name", "duplicate worker group");
        settings.threads = static_cast<std::size_t>(integer(group, "threads", 1, 1, 8, path));
        settings.queue_capacity = static_cast<std::size_t>(integer(group, "queue_capacity", 4, 1, 4096, path));
        config.worker_groups.push_back(std::move(settings));
    }

    auto workerGroup = [&](const Json& entry, const std::string& path) {
        const auto name = text(entry, "worker_group", path);
        const auto group = group_indices.find(name);
        if (group == group_indices.end()) invalid(path + ".worker_group", "unknown worker group: " + name);
        return group->second;
    };
    std::unordered_map<std::string, std::size_t> buses;
    std::unordered_set<std::size_t> serial_groups;
    std::unordered_set<std::string> serial_paths;
    if (root.contains("serial_buses")) {
        const auto& entries = root.at("serial_buses");
        if (!entries.is_array() || entries.size() > 16) invalid("serial_buses", "expected at most 16 buses");
        for (const auto& entry : entries) {
            const auto path = "serial_buses[" + std::to_string(config.serial_buses.size()) + "]";
            fields(entry, {"id", "path", "baud", "parity", "data_bits", "stop_bits", "worker_group"}, path);
            SerialBus bus;
            bus.id = text(entry, "id", path);
            if (!buses.emplace(bus.id, config.serial_buses.size()).second) invalid(path, "duplicate bus ID");
            const auto serial = std::filesystem::path(text(entry, "path", path));
            if (!serial.is_absolute()) invalid(path + ".path", "expected an absolute TTY path");
            bus.path = serial.lexically_normal().string();
            if (!serial_paths.insert(bus.path).second) invalid(path + ".path", "duplicate serial path");
            bus.baud = integer(entry, "baud", 9600, 1200, 460800, path);
            constexpr std::array rates{1200, 1800, 2400, 4800, 9600, 19200, 38400, 57600, 115200, 230400, 460800};
            if (std::find(rates.begin(), rates.end(), bus.baud) == rates.end()) invalid(path + ".baud", "unsupported baud rate");
            const auto parity = text(entry, "parity", path, "N");
            if (parity != "N" && parity != "E" && parity != "O") invalid(path + ".parity", "expected N, E or O");
            bus.parity = parity.front();
            bus.data_bits = integer(entry, "data_bits", 8, 5, 8, path);
            bus.stop_bits = integer(entry, "stop_bits", 1, 1, 2, path);
            const auto group = workerGroup(entry, path);
            if (config.worker_groups[group].threads != 1 || !serial_groups.insert(group).second)
                invalid(path + ".worker_group", "each bus requires its own single-thread group");
            config.serial_buses.push_back({std::move(bus), group});
        }
    }

    std::unordered_set<std::string> device_ids;
    std::set<std::pair<std::size_t, int>> stations;
    for (const auto& device : array(root, "devices", 256)) {
        const auto path = "devices[" + std::to_string(config.devices.size()) + "]";
        if (!device.is_object()) invalid(path, "expected an object");
        const auto transport = v2 ? text(device, "transport", path) : "tcp";
        if (transport == "rtu")
            fields(device, {"id", "transport", "bus", "unit_id", "response_timeout_ms", "interval_ms", "retry_ms", "registers"}, path);
        else if (transport == "tcp")
            fields(device, {"id", "transport", "address", "port", "unit_id", "response_timeout_ms", "interval_ms", "retry_ms", "worker_group"}, path);
        else invalid(path + ".transport", "expected tcp or rtu");
        if (!v2 && device.contains("transport")) invalid(path + ".transport", "transport requires version 2");
        CollectionPlan plan;
        plan.device.device_id = text(device, "id", path);
        if (plan.device.device_id.size() > 256) invalid(path + ".id", "maximum 256 bytes, matching the MQTT protocol");
        if (!device_ids.insert(plan.device.device_id).second) invalid(path + ".id", "duplicate device ID");
        plan.device.unit_id = static_cast<int>(integer(device, "unit_id", 1, 1, 247, path));
        plan.device.response_timeout = std::chrono::milliseconds(integer(device, "response_timeout_ms", 1000, 1, 60000, path));
        plan.interval = std::chrono::milliseconds(integer(device, "interval_ms", 1000, 1, int_max, path));
        plan.retry_delay = std::chrono::milliseconds(integer(device, "retry_ms", 2000, 1, int_max, path));
        if (transport == "rtu") {
            const auto bus = buses.find(text(device, "bus", path));
            if (bus == buses.end()) invalid(path + ".bus", "unknown bus");
            auto& serial = config.serial_buses[bus->second];
            if (!stations.emplace(bus->second, plan.device.unit_id).second)
                invalid(path + ".unit_id", "duplicate station on this bus");
            plan.device.transport = Transport::Rtu;
            plan.device.serial_bus = serial.serial;
            plan.device.registers = registerMap(device.at("registers"), path + ".registers");
            plan.worker_group = serial.worker_group;
        } else {
            plan.device.address = text(device, "address", path, "127.0.0.1");
            in_addr address{};
            if (::inet_pton(AF_INET, plan.device.address.c_str(), &address) != 1)
                invalid(path + ".address", "expected a numeric IPv4 address");
            plan.device.port = integer(device, "port", 1502, 1, 65535, path);
            plan.worker_group = workerGroup(device, path);
            if (serial_groups.count(plan.worker_group)) invalid(path + ".worker_group", "reserved for a serial bus");
        }
        config.devices.push_back(std::move(plan));
    }
    if (v2 && root.contains("manual_sample")) {
        const auto& manual = root.at("manual_sample");
        fields(manual, {"enabled", "input_name", "device_id"}, "manual_sample");
        if (enabled(manual, "manual_sample")) {
            auto id = text(manual, "device_id", "manual_sample");
            const auto target = std::find_if(config.devices.begin(), config.devices.end(), [&](const auto& plan) {
                return plan.device.device_id == id && plan.device.transport == Transport::Rtu;
            });
            if (target == config.devices.end()) invalid("manual_sample.device_id", "expected an RTU device ID");
            config.manual_sample = {true, text(manual, "input_name", "manual_sample"), std::move(id)};
        }
    }
    return config;
}

void validateSerialDevices(const GatewayConfig& config)
{
    std::set<dev_t> serial_devices;
    for (const auto& entry : config.serial_buses) {
        struct stat info{};
        // 未连接的串口由采集重试处理；能解析的别名不能绕过总线互斥。
        if (::stat(entry.serial.path.c_str(), &info) == 0 && S_ISCHR(info.st_mode) &&
            !serial_devices.insert(info.st_rdev).second)
            invalid("serial_buses", "multiple paths refer to the same TTY: " + entry.serial.path);
    }
}

} // namespace gateway
