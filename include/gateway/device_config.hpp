#pragma once

#include <chrono>
#include <string>

namespace gateway {

enum class Transport { Tcp, Rtu };
struct SerialBus {
    std::string id;
    std::string path;
    int baud{9600};
    char parity{'N'};
    int data_bits{8};
    int stop_bits{1};
};
struct RegisterField {
    int offset{};
    bool signed_word{};
    double scale{0.1};
    double bias{0.0};
};
struct RegisterMap {
    int function{3};
    int start_address{};
    int count{2}; 
    RegisterField temperature{0, false, 0.1};
    RegisterField humidity{1, false, 0.1};
};

struct DeviceConfig {
    std::string device_id{"sensor-01"};
    // 首版只接受数字 IPv4，避免把 DNS 解析混入本次采集的等待过程。
    std::string address{"127.0.0.1"};
    int port{1502};
    // 当前项目约定 1..247，并非 Modbus TCP 所有设备的通用限制。
    int unit_id{1};
    // 1..60000 ms；限制响应等待，不代表整次采集的统一截止时间。
    std::chrono::milliseconds response_timeout{1000};
    Transport transport{Transport::Tcp};
    SerialBus serial_bus;
    RegisterMap registers;
};
 
} // namespace gateway
