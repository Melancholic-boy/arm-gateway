#include "gateway/app_config.hpp"
#include "gateway/modbus_collector.hpp"

#include <algorithm>
#include <iostream>
#include <stdexcept>

int main(int argc, char** argv)
{
    if (argc != 3) {
        std::cerr << "Usage: gateway_rtu_read_once CONFIG_PATH DEVICE_ID\n";
        return 2;
    }
    try {
        const auto config = gateway::loadConfig(argv[1]);
        const auto it = std::find_if(config.devices.begin(), config.devices.end(), [&](const auto& plan) {
            return plan.device.device_id == argv[2] && plan.device.transport == gateway::Transport::Rtu;
        });
        if (it == config.devices.end()) throw std::invalid_argument("unknown RTU device");
        const auto result = gateway::ModbusCollector(it->device).readOnce();
        if (const auto* error = std::get_if<gateway::CollectError>(&result)) {
            std::cerr << error->message << " (" << error->error_code << ")\n";
            return 1;
        }
        const auto& sample = std::get<gateway::Sample>(result);
        std::cout << sample.device_id << " raw=" << sample.raw[0] << ',' << sample.raw[1]
                  << " temperature_c=" << sample.temperature_c << " humidity_percent=" << sample.humidity_percent << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
