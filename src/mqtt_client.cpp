#include "gateway/mqtt_client.hpp"
#include "net/event_loop.hpp"

#include <mosquitto.h>

#include <cerrno>
#include <cstddef>
#include <exception>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace gateway {
namespace {

constexpr std::size_t max_payload_bytes = 8192;

void check(int result, const char* operation)
{
    if (result != MOSQ_ERR_SUCCESS) {
        throw std::runtime_error(std::string(operation) + ": " + mosquitto_strerror(result));
    }
}

// lib_init 不是线程安全的；C++ 静态初始化保证整个进程只执行一次。
struct LibraryLifetime {
    LibraryLifetime() { check(mosquitto_lib_init(), "mosquitto_lib_init"); }
    ~LibraryLifetime() { mosquitto_lib_cleanup(); }
};

void initialiseLibrary()
{
    static LibraryLifetime library;
}

bool validCString(const std::string& text)
{
    return !text.empty() && text.size() <= 65535 && text.find('\0') == std::string::npos;
}

} // namespace

struct MqttClient::State {
    State(net::EventLoop& event_loop, MqttConfig settings)
        : loop(event_loop), config(std::move(settings))
    {
        // 首版只接本机 Broker，避免把 DNS 查询或远端连接等待带入主循环。
        if (config.host != "127.0.0.1" || config.port < 1 || config.port > 65535 ||
            !validCString(config.client_id)) {
            throw std::invalid_argument("MQTT requires 127.0.0.1, a valid port and a nonempty client ID");
        }
        initialiseLibrary();
        client = mosquitto_new(config.client_id.c_str(), true, this);
        if (!client) throw std::system_error(errno, std::generic_category(), "mosquitto_new");
        try {
            check(mosquitto_int_option(client, MOSQ_OPT_PROTOCOL_VERSION, MQTT_PROTOCOL_V311),
                  "set MQTT 3.1.1");
            check(mosquitto_int_option(client, MOSQ_OPT_SEND_MAXIMUM, 1), "set MQTT inflight limit");
            check(mosquitto_reconnect_delay_set(client, 1, 5, true), "set MQTT reconnect delay");
            mosquitto_connect_callback_set(client, connected);
            mosquitto_disconnect_callback_set(client, disconnected);
            mosquitto_subscribe_callback_set(client, subscribed);
            mosquitto_publish_callback_set(client, published);
            mosquitto_message_callback_set(client, received);
        } catch (...) {
            mosquitto_destroy(client);
            client = nullptr;
            throw;
        }
    }

    ~State() { shutdown(); }
    State(const State&) = delete;
    State& operator=(const State&) = delete;

    // 这里在网络线程执行；业务函数和状态变更要等主线程取出回调才执行。
    template<class Function>
    void post(Function function) noexcept
    {
        try {
            const auto weak = lifetime;
            loop.queueInLoop([weak, function = std::move(function)]() mutable {
                if (auto state = weak.lock(); state && state->active) function(*state);
            });
        } catch (...) {
            // 投递基础设施失败时不能静默丢掉 PUBACK/断线事件，也不跨 C ABI 抛异常。
            std::terminate();
        }
    }

    void start(std::string topic, std::function<void()> ready_callback,
               std::function<void(std::string, std::string)> message_callback,
               std::function<void()> offline_callback)
    {
        if (started || !client) throw std::logic_error("MqttClient can only be started once");
        if (!validCString(topic) || mosquitto_sub_topic_check(topic.c_str()) != MOSQ_ERR_SUCCESS) {
            throw std::invalid_argument("invalid MQTT subscription");
        }
        subscription = std::move(topic);
        on_ready = std::move(ready_callback);
        on_message = std::move(message_callback);
        on_offline = std::move(offline_callback);
        started = true;
        active = true;
        try {
            // 先启线程，发布网络包时由库线程处理；connect_async 支持这个调用顺序。
            check(mosquitto_loop_start(client), "mosquitto_loop_start");
            thread_started = true;
            const int result = mosquitto_connect_async(client, config.host.c_str(), config.port, 5);
            // Broker 尚未启动也是正常离线状态。host/port 已保存在库中，网络循环会重连。
            if (result != MOSQ_ERR_SUCCESS && result != MOSQ_ERR_ERRNO &&
                result != MOSQ_ERR_CONN_REFUSED && result != MOSQ_ERR_NO_CONN) {
                check(result, "mosquitto_connect_async");
            }
        } catch (...) {
            shutdown();
            throw;
        }
    }

    bool publish(const std::string& topic, const std::string& payload)
    {
        if (!is_ready || publishing_mid != 0 || !client) return false;
        if (!validCString(topic) || payload.size() > max_payload_bytes ||
            mosquitto_pub_topic_check(topic.c_str()) != MOSQ_ERR_SUCCESS) return false;

        int mid = 0;
        const int result = mosquitto_publish(client, &mid, topic.c_str(),
                                             static_cast<int>(payload.size()), payload.data(), 1, false);
        // libmosquitto 2.x 的 QoS 1 消息先入内部队列；断线竞态中的 NO_CONN 仍可能已入队。
        // 这时保留唯一 mid，由库在重连后重发，不再接收第二条发布。
        if (result == MOSQ_ERR_SUCCESS || result == MOSQ_ERR_NO_CONN) {
            publishing_mid = mid;
            return true;
        }
        // 其它错误可能发生在入队前或入队后，不能猜测队列状态并继续追加消息。
        // 结束本 transport，释放内存中的队列；持久化 outbox 仍由上层保留。
        shutdown();
        check(result, "mosquitto_publish");
        return false;
    }

    void shutdown() noexcept
    {
        active = false;
        is_ready = false;
        subscribing_mid = 0;
        publishing_mid = 0;
        if (!client) return;
        if (thread_started) {
            // disconnect 会设置停止重连标记；loop_stop 唤醒并等待网络线程结束。
            // 不使用强制线程取消，避免在 C++ 回调中触发 pthread cancellation。
            mosquitto_disconnect(client);
            mosquitto_loop_stop(client, false);
            thread_started = false;
        }
        mosquitto_destroy(client);
        client = nullptr;
    }

    void offline()
    {
        is_ready = false;
        subscribing_mid = 0;
        // 不清 publishing_mid：clean_session 不会清掉本机未收到 PUBACK 的 QoS 1 消息。
        if (on_offline) on_offline();
    }

    static void connected(mosquitto*, void* userdata, int result) noexcept
    {
        static_cast<State*>(userdata)->post([result](State& state) {
            state.is_ready = false;
            state.subscribing_mid = 0;
            if (result != 0) {
                state.offline();
                return;
            }
            int mid = 0;
            const int subscribed = mosquitto_subscribe(state.client, &mid, state.subscription.c_str(), 1);
            if (subscribed == MOSQ_ERR_SUCCESS) state.subscribing_mid = mid;
            else state.offline();
        });
    }

    static void disconnected(mosquitto*, void* userdata, int) noexcept
    {
        static_cast<State*>(userdata)->post([](State& state) { state.offline(); });
    }

    static void subscribed(mosquitto*, void* userdata, int mid,
                           int qos_count, const int* granted_qos) noexcept
    {
        const bool accepted = qos_count == 1 && granted_qos &&
                              granted_qos[0] >= 0 && granted_qos[0] <= 1;
        static_cast<State*>(userdata)->post([mid, accepted](State& state) {
            if (mid != state.subscribing_mid) return;
            state.subscribing_mid = 0;
            if (!accepted) {
                state.offline();
                return;
            }
            state.is_ready = true;
            if (state.on_ready) state.on_ready();
        });
    }

    static void published(mosquitto*, void* userdata, int mid) noexcept
    {
        // 本封装只发 QoS 1，因此此回调表示收到对应 MQTT PUBACK。
        static_cast<State*>(userdata)->post([mid](State& state) {
            if (mid == state.publishing_mid) state.publishing_mid = 0;
        });
    }
//别人发消息、Broker 转发给我，我收到这条消息
    static void received(mosquitto*, void* userdata, const mosquitto_message* message) noexcept
    {
        // 保留消息不能作为本轮业务 ACK；过大的输入不进入业务回调队列。
        if (message->retain || message->payloadlen < 0 ||
            static_cast<std::size_t>(message->payloadlen) > max_payload_bytes) return;
        try {
            std::string topic(message->topic);
            std::string payload;
            if (message->payloadlen != 0) {
                payload.assign(static_cast<const char*>(message->payload), message->payloadlen);
            }
            static_cast<State*>(userdata)->post(
                [topic = std::move(topic), payload = std::move(payload)](State& state) mutable {
                    if (state.on_message) state.on_message(std::move(topic), std::move(payload));
                });
        } catch (...) {
            std::terminate();
        }
    }

    net::EventLoop& loop;
    MqttConfig config;
    mosquitto* client{};
    std::weak_ptr<State> lifetime;
    std::string subscription;//要订阅的主题
    std::function<void()> on_ready;//连接客户端执行
    std::function<void(std::string, std::string)> on_message;//收到ack执行
    std::function<void()> on_offline;//断开执行
    bool started{};//start () 是否被调用过
    bool active{};//客户端是否处于 “想要在线、尝试维持连接” 的状态
    bool thread_started{};//mosquitto 的后台读线程是否已经启动
    bool is_ready{};//业务就绪标记（连上 broker + 订阅成功）
    int subscribing_mid{};
    int publishing_mid{};
};

MqttClient::MqttClient(net::EventLoop& loop, MqttConfig config)
    : state_(std::make_shared<State>(loop, std::move(config)))
{
    state_->lifetime = state_;
}

MqttClient::~MqttClient() { stop(); }

void MqttClient::start(std::string subscription, std::function<void()> on_ready,
                       std::function<void(std::string, std::string)> on_message,
                       std::function<void()> on_offline)
{
    state_->start(std::move(subscription), std::move(on_ready),
                  std::move(on_message), std::move(on_offline));
}

bool MqttClient::publish(const std::string& topic, const std::string& payload)
{
    return state_->publish(topic, payload);
}

void MqttClient::stop() { state_->shutdown(); }
bool MqttClient::ready() const { return state_->is_ready; }
bool MqttClient::busy() const { return state_->publishing_mid != 0; }

} // namespace gateway
