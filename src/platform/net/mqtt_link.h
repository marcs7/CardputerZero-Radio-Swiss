/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Minimal MQTT 3.1.1 publisher (QoS 0, no retain), plain TCP or TLS via OpenSSL.
 * Optional output for received packets; disabled unless [mqtt] enabled=yes.
 */

#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

namespace platform::net {

struct MqttConfig {
    std::string host{"localhost"};
    uint16_t port{1883};
    bool tls{false};
    std::string ca_file;  // empty = system CA store; set for private/self-signed brokers
    std::string topic{"radioswiss/packets"};
    std::string username;
    std::string password;
    std::string client_id;  // empty = generated from the callsign/pid
};

enum class MqttState { Off, Connecting, Connected, Error };
const char* mqtt_state_name(MqttState state);

struct MqttStatus {
    MqttState state{MqttState::Off};
    std::string error;
    std::string peer;
    uint32_t published{0};
    uint32_t connects{0};
};

class MqttLink {
public:
    MqttLink() = default;
    ~MqttLink();
    MqttLink(const MqttLink&) = delete;
    MqttLink& operator=(const MqttLink&) = delete;

    void start(const MqttConfig& config);
    void stop();
    // Queues a payload for the configured topic; false when the broker is not
    // connected or the queue is full.
    bool publish(const std::string& payload);
    MqttStatus status() const;
    bool ready() const;

private:
    void run();
    bool session();
    bool connect_socket(int& fd, std::string& error);
    bool tls_handshake(int fd, void*& ssl_ctx, void*& ssl, std::string& error);
    bool io_write(int fd, void* ssl, const std::string& data);
    bool io_read(int fd, void* ssl, std::string& out, int timeout_ms);
    void close_session(int& fd, void*& ssl_ctx, void*& ssl);
    bool wait_or_stop(int ms);
    void set_state(MqttState state, const std::string& error = {});

    MqttConfig config_;
    std::thread worker_;
    std::atomic<bool> stop_{false};
    mutable std::mutex mutex_;
    MqttStatus status_;
    std::deque<std::string> tx_;
};

} // namespace platform::net
