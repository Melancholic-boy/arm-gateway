#include "gateway/app_config.hpp"
#include "gateway/gateway_application.hpp"
#include "gateway/log.hpp"

#include <exception>
#include <iostream>
#include <string_view>
#include <utility>

int main(int argc, char** argv)
{
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        std::cout << "Usage: gateway_service CONFIG_PATH [--check]\n";
        return 0;
    }
    if (argc < 2 || argc > 3 || (argc == 3 && std::string_view(argv[2]) != "--check")) {
        std::cerr << "Usage: gateway_service CONFIG_PATH [--check]\n";
        return 2;
    }
    try {
        auto config = gateway::loadConfig(argv[1]);
        if (argc == 3) {
            gateway::logEvent("info", "config_checked", {
                {"database_path", config.storage.path}, {"devices", config.devices.size()}});
            return 0;
        }
        gateway::GatewayApplication application(std::move(config));
        return application.run();
    } catch (const std::exception& error) {
        gateway::logEvent("error", "fatal", {{"message", error.what()}});
        return 1;
    }
}
