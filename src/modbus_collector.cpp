#include "gateway/modbus_collector.hpp"

#include <modbus/modbus.h>

#include <array>
#include <cerrno>
#include <memory>

namespace gateway {
namespace {

struct CloseModbus {
    bool connected{};
    void operator()(modbus_t* context) const noexcept
    {
        if (connected) modbus_close(context);
        modbus_free(context);
    }
};

double decode(std::uint16_t raw, const RegisterField& field)
{
    const int word = field.signed_word && raw >= 0x8000 ? static_cast<int>(raw) - 0x10000 : raw;
    return word * field.scale+field.bias;
}

} // namespace

CollectResult ModbusCollector::readOnce() const
{
    auto fail = [this](CollectStage stage, const char* operation) -> CollectResult {
        const int code = errno;
        return CollectError{config_.device_id, stage, code,
                            std::string(operation) + ": " + modbus_strerror(code)};
    };
    const bool rtu = config_.transport == Transport::Rtu;
    const auto& bus = config_.serial_bus;
    std::unique_ptr<modbus_t, CloseModbus> context(rtu
        ? modbus_new_rtu(bus.path.c_str(), bus.baud, bus.parity, bus.data_bits, bus.stop_bits)
        : modbus_new_tcp(config_.address.c_str(), config_.port));
    if (!context) return fail(CollectStage::CreateContext, "create Modbus context");

    // 配置解析保证站号与超时有效。一次响应共用一个超时预算，不逐字节续期。
    auto* ctx = context.get();
    const auto ms = config_.response_timeout.count();
    modbus_set_slave(ctx, config_.unit_id);
    modbus_set_response_timeout(ctx, ms / 1000, ms % 1000 * 1000);
    modbus_set_byte_timeout(ctx, 0, 0);
    if (modbus_connect(ctx) == -1)
        return fail(CollectStage::Connect, rtu ? "open serial port" : "connect TCP");
    context.get_deleter().connected = true;

    const auto& map = config_.registers;
    std::array<std::uint16_t, MODBUS_MAX_READ_REGISTERS> words;
    const auto read = map.function == 3 ? modbus_read_registers : modbus_read_input_registers;
    if (read(ctx, map.start_address, map.count, words.data()) == -1)
        return fail(CollectStage::Read, map.function == 3 ? "read holding registers" : "read input registers");

    const auto temperature = words[map.temperature.offset];
    const auto humidity = words[map.humidity.offset];
    return Sample{config_.device_id, std::chrono::system_clock::now(), {temperature, humidity},
                  decode(temperature, map.temperature), decode(humidity, map.humidity)};
}

} // namespace gateway
