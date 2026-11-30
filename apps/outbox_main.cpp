#include "gateway/sqlite_store.hpp"

#include <filesystem>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>

int main(int argc, char** argv)
{
    try {
        if (argc < 2 || argc > 3) {
            std::cerr << "Usage: gateway_outbox DB_PATH [limit=10]\n";
            return 2;
        }
        if (!std::filesystem::exists(argv[1])) throw std::runtime_error("database does not exist");
        const int limit = argc > 2 ? std::stoi(argv[2]) : 10;
        if (limit <= 0 || limit > 1000) throw std::invalid_argument("limit must be 1..1000");
        gateway::SqliteStore store{argv[1]};
        std::cout << "gateway_id=" << store.gatewayId() << " samples=" << store.sampleCount()
                  << " pending=" << store.pendingCount() << '\n';
        for (const auto& record : store.pending(static_cast<std::size_t>(limit))) {
            std::cout << "pending record_id=" << record.record_id << " device_id=" << std::quoted(record.sample.device_id)
                      << " temperature_c=" << record.sample.temperature_c
                      << " humidity_percent=" << record.sample.humidity_percent << '\n';
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "fatal: " << error.what() << '\n';
        return 1;
    }
}
