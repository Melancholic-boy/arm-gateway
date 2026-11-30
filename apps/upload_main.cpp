#include "gateway/outbox_uploader.hpp"
#include "net/signal_watcher.hpp"

#include <charconv>
#include <filesystem>
#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <system_error>

namespace {
int integer(std::string_view text)
{
    int value{};
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size())
        throw std::invalid_argument("invalid integer argument");
    return value;
}

int run(int argc, char** argv)
{
    if (argc < 2 || argc > 5 || std::string_view{argv[1]} == "--help") {
        std::cout << "Usage: gateway_upload DB_PATH [broker_port=1883 [seconds=0 [retry_ms=1000]]]\n";
        return argc == 2 ? 0 : 2;
    }
    if (!std::filesystem::exists(argv[1])) throw std::runtime_error("source database does not exist");
    const int port = argc > 2 ? integer(argv[2]) : 1883;
    const int seconds = argc > 3 ? integer(argv[3]) : 0;
    const int retry = argc > 4 ? integer(argv[4]) : 1000;
    if (port < 1 || port > 65535 || seconds < 0 || retry < 1) throw std::invalid_argument("invalid timing or port");
    net::EventLoop loop;
    net::TimerQueue timers(loop);
    std::function<void()> request_stop;
    net::SignalWatcher signals(loop, [&](int) { request_stop(); });
    auto writer = std::make_shared<gateway::StorageWriter>(loop, argv[1], 10000, 16,
        [](gateway::WriteResult) {}); // 此入口只读取 outbox 和更新 ACK，不产生新采样。
    auto uploader = std::make_shared<gateway::OutboxUploader>(loop, timers, writer,
        gateway::MqttConfig{"127.0.0.1", port, "gateway-" + writer->gatewayId()},
        std::chrono::milliseconds{retry},
        [](const std::string& message) { std::cout << message << '\n'; });
    bool stopping = false;
    request_stop = [&] {
        if (stopping) return;
        stopping = true;
        uploader->stop();
        writer->close([&] { loop.stop(); });
    };
    if (seconds > 0) timers.runAfter(std::chrono::seconds{seconds}, [&] { request_stop(); });
    std::cout << std::unitbuf << "READY recovered_pending=" << writer->recoveredPending() << '\n';
    uploader->start();
    loop.loop();
    const auto stats = uploader->stats();
    std::cout << "upload_summary published=" << stats.published << " confirmed=" << stats.confirmed
              << " ignored_acks=" << stats.ignored_acks << " database_errors=" << stats.database_errors << '\n';
    return stats.database_errors == 0 ? 0 : 1;
}
} // namespace

int main(int argc, char** argv)
{
    try { return run(argc, argv); }
    catch (const std::exception& error) { std::cerr << "fatal: " << error.what() << '\n'; return 1; }
}
