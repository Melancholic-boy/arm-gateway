#include "gateway/mqtt_client.hpp"
#include "gateway/mqtt_wire.hpp"
#include "gateway/receiver_store.hpp"
#include "net/event_loop.hpp"
#include "net/signal_watcher.hpp"
#include "net/timer_queue.hpp"

#include <unistd.h>

#include <charconv>
#include <chrono>
#include <exception>
#include <functional>
#include <iomanip>
#include <iostream>
#include <string>
#include <string_view>
#include <system_error>

namespace {

void usage()
{
    std::cout << "Usage: gateway_receiver DB_PATH [broker_port=1883 [run_seconds=0 [drop_first_ack=0]]]\n"
                 "Connect to 127.0.0.1; run_seconds=0 waits for SIGINT/SIGTERM.\n";
}

bool parseInteger(std::string_view text, int& result)
{
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), result);
    return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size();
}

int run(int argc, char* argv[])
{
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        usage();
        return 0;
    }
    int port = 1883;
    int run_seconds = 0;
    int drop_first_ack = 0;
    if (argc < 2 || argc > 5 ||
        (argc >= 3 && !parseInteger(argv[2], port)) ||
        (argc >= 4 && !parseInteger(argv[3], run_seconds)) ||
        (argc >= 5 && !parseInteger(argv[4], drop_first_ack)) ||
        port < 1 || port > 65535 || run_seconds < 0 ||
        drop_first_ack < 0 || drop_first_ack > 1) {
        usage();
        return 2;
    }

    std::cout << std::unitbuf;
    net::EventLoop loop;
    net::TimerQueue timers(loop);
    std::function<void()> request_stop;
    // 在 MQTT 启动网络线程之前屏蔽信号，让 SignalWatcher 统一处理退出。
    net::SignalWatcher signals(loop, [&](int) { request_stop(); });
    gateway::ReceiverStore store(argv[1]);
    gateway::MqttClient mqtt(loop, {"127.0.0.1", port,
                                  "gateway-receiver-" + std::to_string(getpid())});
    bool stopping = false;
    bool ack_dropped = false;
    request_stop = [&] {
        if (stopping) return;
        stopping = true;
        mqtt.stop();
        loop.stop();
    };

    mqtt.start(gateway::kSampleTopic,
        [&] { std::cout << "READY\n"; },
        [&](std::string topic, std::string payload) {
            if (stopping || topic != gateway::kSampleTopic) return;
            try {
                const auto record = gateway::decodeRecord(payload);
                // 独立的低吞吐学习接收器：当前线程提交数据库后才发布业务 ACK。
                const bool inserted = store.save(record);
                std::cout << (inserted ? "inserted" : "duplicate")
                          << " gateway_id=" << record.gateway_id
                          << " record_id=" << record.record_id << '\n';
                if (drop_first_ack != 0 && !ack_dropped) {
                    ack_dropped = true;
                    std::cout << "ack_dropped gateway_id=" << record.gateway_id
                              << " record_id=" << record.record_id << '\n';
                    return;
                }
                const auto ack = gateway::encodeAck({record.gateway_id, record.record_id});
                const bool queued = mqtt.publish(gateway::ackTopic(record.gateway_id), ack);
                // 只有一个 MQTT 发布槽位；忙时不积累无界 ACK，发送方超时重发会再次触发 ACK。
                std::cout << (queued ? "ack_queued" : "ack_deferred")
                          << " gateway_id=" << record.gateway_id
                          << " record_id=" << record.record_id << '\n';
            } catch (const std::exception& error) {
                std::cerr << "receive_failed reason=" << std::quoted(error.what()) << '\n';
            }
        },
        [&] { if (!stopping) std::cout << "OFFLINE\n"; });

    if (run_seconds > 0) {
        timers.runAfter(std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::seconds{run_seconds}), request_stop);
    }
    loop.loop();
    mqtt.stop();
    return 0;
}

} // namespace

int main(int argc, char* argv[])
{
    try {
        return run(argc, argv);
    } catch (const std::exception& error) {
        std::cerr << "fatal: " << error.what() << '\n';
        return 1;
    }
}
