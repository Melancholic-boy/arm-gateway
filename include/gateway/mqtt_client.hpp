#pragma once

#include <functional>
#include <memory>
#include <string>

namespace net { class EventLoop; }

namespace gateway {

struct MqttConfig {
    std::string host{"127.0.0.1"};
    int port{1883};
    std::string client_id;
};

// 公开方法、状态读取和析构都在 EventLoop 线程执行；loop 必须活得更久。
// 可直接作为栈对象使用。内部网络线程只复制事件，再投递给 EventLoop。
class MqttClient {
public:
    MqttClient(net::EventLoop& loop, MqttConfig config);
    ~MqttClient();
    MqttClient(const MqttClient&) = delete;
    MqttClient& operator=(const MqttClient&) = delete;

    // 每个实例仅 start 一次；每次重连后重新订阅，SUBACK 成功后才 on_ready。
    void start(std::string subscription, std::function<void()> on_ready,
               std::function<void(std::string topic, std::string payload)> on_message,
               std::function<void()> on_offline);

    // QoS 1、retain=false。最多一个未收到 MQTT PUBACK 的发布。
    // true 表示交给 MQTT 层；不表示接收程序已落库或收到业务 ACK。
    bool publish(const std::string& topic, const std::string& payload);
    void stop();
    bool ready() const;
    bool busy() const;

private:
    struct State;
    std::shared_ptr<State> state_;
};

} // namespace gateway
