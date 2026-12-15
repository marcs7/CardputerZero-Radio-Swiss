/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "mqtt_link.h"

#include <openssl/err.h>
#include <openssl/ssl.h>

#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace platform::net {
namespace {

using Clock = std::chrono::steady_clock;

constexpr int kConnectTimeoutMs = 10000;
constexpr int kIoTimeoutMs = 10000;
constexpr auto kKeepAlive = std::chrono::seconds(30);
constexpr std::size_t kMaxTx = 100;
constexpr std::size_t kMaxPacket = 16 * 1024;

const char* state_name(MqttState state) {
    switch (state) {
        case MqttState::Off: return "off";
        case MqttState::Connecting: return "connecting";
        case MqttState::Connected: return "connected";
        case MqttState::Error: return "error";
    }
    return "?";
}

// MQTT "remaining length" varint.
void put_remaining_length(std::string& out, std::size_t len) {
    do {
        uint8_t byte = static_cast<uint8_t>(len % 128);
        len /= 128;
        if (len > 0) byte |= 0x80;
        out.push_back(static_cast<char>(byte));
    } while (len > 0);
}

void put_utf8(std::string& out, const std::string& s) {
    const uint16_t n = static_cast<uint16_t>(std::min<std::size_t>(s.size(), 65535));
    out.push_back(static_cast<char>(n >> 8));
    out.push_back(static_cast<char>(n & 0xff));
    out.append(s, 0, n);
}

std::string mqtt_connect_packet(const MqttConfig& config, const std::string& client_id) {
    std::string vh;
    put_utf8(vh, "MQTT");
    vh.push_back('\x04');  // protocol level
    uint8_t flags = 0x02;  // clean session
    if (!config.username.empty()) flags |= 0x80;
    if (!config.password.empty()) flags |= 0x40;
    vh.push_back(static_cast<char>(flags));
    vh.push_back('\x00');  // keepalive 60 s
    vh.push_back('\x3c');
    std::string payload;
    put_utf8(payload, client_id);
    if (!config.username.empty()) put_utf8(payload, config.username);
    if (!config.password.empty()) put_utf8(payload, config.password);
    std::string out;
    out.push_back('\x10');
    put_remaining_length(out, vh.size() + payload.size());
    out += vh;
    out += payload;
    return out;
}

std::string mqtt_publish_packet(const std::string& topic, const std::string& payload) {
    std::string vh;
    put_utf8(vh, topic);
    std::string out;
    out.push_back('\x30');  // PUBLISH, QoS 0
    put_remaining_length(out, vh.size() + payload.size());
    out += vh;
    out += payload;
    return out;
}

} // namespace

const char* mqtt_state_name(MqttState state) {
    return state_name(state);
}

MqttLink::~MqttLink() {
    stop();
}

void MqttLink::start(const MqttConfig& config) {
    stop();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        config_ = config;
        tx_.clear();
        status_ = MqttStatus{};
        status_.state = MqttState::Connecting;
    }
    stop_ = false;
    worker_ = std::thread([this] { run(); });
}

void MqttLink::stop() {
    stop_ = true;
    if (worker_.joinable()) {
        worker_.join();
    }
    std::lock_guard<std::mutex> lock(mutex_);
    status_.state = MqttState::Off;
    tx_.clear();
}

bool MqttLink::publish(const std::string& payload) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (status_.state != MqttState::Connected || tx_.size() >= kMaxTx) {
        return false;
    }
    tx_.push_back(payload);
    return true;
}

MqttStatus MqttLink::status() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return status_;
}

bool MqttLink::ready() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return status_.state == MqttState::Connected;
}

void MqttLink::set_state(MqttState state, const std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    status_.state = state;
    if (!error.empty()) {
        status_.error = error;
    } else if (state == MqttState::Connected) {
        status_.error.clear();
    }
}

bool MqttLink::wait_or_stop(int ms) {
    const auto deadline = Clock::now() + std::chrono::milliseconds(ms);
    while (!stop_ && Clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return !stop_;
}

void MqttLink::close_session(int& fd, void*& ssl_ctx, void*& ssl) {
    if (ssl) {
        SSL_free(static_cast<SSL*>(ssl));
        ssl = nullptr;
    }
    if (ssl_ctx) {
        SSL_CTX_free(static_cast<SSL_CTX*>(ssl_ctx));
        ssl_ctx = nullptr;
    }
    if (fd >= 0) {
        close(fd);
        fd = -1;
    }
}

bool MqttLink::connect_socket(int& fd, std::string& error) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    const std::string port = std::to_string(config_.port);
    const int gai = getaddrinfo(config_.host.c_str(), port.c_str(), &hints, &res);
    if (gai != 0) {
        error = std::string("DNS: ") + gai_strerror(gai);
        return false;
    }
    fd = -1;
    for (addrinfo* ai = res; ai && !stop_; ai = ai->ai_next) {
        const int s = socket(ai->ai_family, ai->ai_socktype | SOCK_CLOEXEC | SOCK_NONBLOCK, ai->ai_protocol);
        if (s < 0) continue;
        int rc = connect(s, ai->ai_addr, ai->ai_addrlen);
        if (rc != 0 && errno == EINPROGRESS) {
            pollfd p{s, POLLOUT, 0};
            if (::poll(&p, 1, kConnectTimeoutMs) == 1) {
                int soerr = 0;
                socklen_t len = sizeof(soerr);
                getsockopt(s, SOL_SOCKET, SO_ERROR, &soerr, &len);
                rc = soerr == 0 ? 0 : -1;
                errno = soerr;
            } else {
                rc = -1;
                errno = ETIMEDOUT;
            }
        }
        if (rc == 0) {
            char host[NI_MAXHOST] = {};
            getnameinfo(ai->ai_addr, ai->ai_addrlen, host, sizeof(host), nullptr, 0, NI_NUMERICHOST);
            std::lock_guard<std::mutex> lock(mutex_);
            status_.peer = host;
            fd = s;
            break;
        }
        error = std::string("connect: ") + std::strerror(errno);
        close(s);
    }
    freeaddrinfo(res);
    if (fd < 0) return false;
    // Back to blocking mode: the session loop polls before each I/O.
    const int flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
    return true;
}

// Fail-closed TLS: verify the broker certificate against the system CA store
// (or ca_file for private brokers). A handshake error aborts the session and
// surfaces as MqttState::Error; nothing is published without a verified peer.
bool MqttLink::tls_handshake(int fd, void*& ssl_ctx, void*& ssl, std::string& error) {
    SSL_CTX* ctx = SSL_CTX_new(TLS_client_method());
    if (!ctx) {
        error = "TLS: context";
        return false;
    }
    SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);
    if (!config_.ca_file.empty()) {
        if (SSL_CTX_load_verify_locations(ctx, config_.ca_file.c_str(), nullptr) != 1) {
            SSL_CTX_free(ctx);
            error = "TLS: cannot load CA file " + config_.ca_file;
            return false;
        }
    } else if (SSL_CTX_set_default_verify_paths(ctx) != 1) {
        SSL_CTX_free(ctx);
        error = "TLS: no system CA store";
        return false;
    }
    SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, nullptr);
    SSL* s = SSL_new(ctx);
    if (!s) {
        SSL_CTX_free(ctx);
        error = "TLS: SSL_new";
        return false;
    }
    SSL_set_tlsext_host_name(s, config_.host.c_str());
    SSL_set1_host(s, config_.host.c_str());
    SSL_set_fd(s, fd);
    pollfd p{fd, POLLOUT, 0};
    const auto deadline = Clock::now() + std::chrono::milliseconds(kConnectTimeoutMs);
    for (;;) {
        const int rc = SSL_connect(s);
        if (rc == 1) {
            ssl_ctx = ctx;
            ssl = s;
            return true;
        }
        const int err = SSL_get_error(s, rc);
        if (err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE) {
            if (Clock::now() >= deadline) break;
            p.events = err == SSL_ERROR_WANT_READ ? POLLIN : POLLOUT;
            if (::poll(&p, 1, 500) <= 0 && errno != EINTR) break;
            continue;
        }
        char reason[256];
        const unsigned long e = ERR_peek_last_error();
        if (e != 0) {
            ERR_error_string_n(e, reason, sizeof(reason));
            error = std::string("TLS: ") + reason;
            ERR_clear_error();
        } else {
            error = "TLS: handshake failed";
        }
        break;
    }
    SSL_free(s);
    SSL_CTX_free(ctx);
    if (error.empty()) error = "TLS: timeout";
    return false;
}

bool MqttLink::io_write(int fd, void* ssl, const std::string& data) {
    const auto deadline = Clock::now() + std::chrono::milliseconds(kIoTimeoutMs);
    std::size_t off = 0;
    while (off < data.size()) {
        if (ssl) {
            const int w = SSL_write(static_cast<SSL*>(ssl), data.data() + off,
                                    static_cast<int>(data.size() - off));
            if (w > 0) {
                off += static_cast<std::size_t>(w);
                continue;
            }
            const int err = SSL_get_error(static_cast<SSL*>(ssl), w);
            if (err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE) {
                if (Clock::now() >= deadline) return false;
                pollfd p{fd, static_cast<short>(err == SSL_ERROR_WANT_READ ? POLLIN : POLLOUT), 0};
                ::poll(&p, 1, 500);
                continue;
            }
            return false;
        }
        const ssize_t w = ::send(fd, data.data() + off, data.size() - off, MSG_NOSIGNAL);
        if (w > 0) {
            off += static_cast<std::size_t>(w);
            continue;
        }
        if (w < 0 && errno == EINTR) continue;
        if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            pollfd p{fd, POLLOUT, 0};
            if (::poll(&p, 1, 5000) <= 0) return false;
            continue;
        }
        return false;
    }
    return true;
}

bool MqttLink::io_read(int fd, void* ssl, std::string& out, int timeout_ms) {
    out.clear();
    pollfd p{fd, POLLIN, 0};
    const int pr = ::poll(&p, 1, timeout_ms);
    if (pr == 0) return true;  // timeout: caller decides (keepalive)
    if (pr < 0) return errno == EINTR;
    char buf[4096];
    if (ssl) {
        const int r = SSL_read(static_cast<SSL*>(ssl), buf, sizeof(buf));
        if (r > 0) {
            out.assign(buf, static_cast<std::size_t>(r));
            return true;
        }
        const int err = SSL_get_error(static_cast<SSL*>(ssl), r);
        if (err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE || err == SSL_ERROR_ZERO_RETURN) {
            return err != SSL_ERROR_ZERO_RETURN;
        }
        return false;
    }
    const ssize_t r = ::recv(fd, buf, sizeof(buf), 0);
    if (r > 0) {
        out.assign(buf, static_cast<std::size_t>(r));
        return true;
    }
    return r == 0 ? false : (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR);
}

bool MqttLink::session() {
    set_state(MqttState::Connecting);
    std::string error;
    int fd = -1;
    if (!connect_socket(fd, error)) {
        if (!stop_) set_state(MqttState::Error, error);
        return true;
    }
    void* ssl_ctx = nullptr;
    void* ssl = nullptr;
    if (config_.tls) {
        if (!tls_handshake(fd, ssl_ctx, ssl, error)) {
            close_session(fd, ssl_ctx, ssl);
            if (!stop_) set_state(MqttState::Error, error);
            return true;
        }
    }
    std::string client_id = config_.client_id;
    if (client_id.empty()) {
        client_id = "radioswiss-" + std::to_string(static_cast<long long>(getpid()));
    }
    const std::string connect_packet = mqtt_connect_packet(config_, client_id);
    bool ok = io_write(fd, ssl, connect_packet);
    // CONNACK: 0x20 0x02 sp rc
    std::string connack;
    if (ok) {
        const auto deadline = Clock::now() + std::chrono::milliseconds(kConnectTimeoutMs);
        while (connack.size() < 4 && Clock::now() < deadline && !stop_) {
            std::string chunk;
            if (!io_read(fd, ssl, chunk, 500)) {
                ok = false;
                break;
            }
            connack += chunk;
        }
        ok = ok && connack.size() >= 4 && static_cast<unsigned char>(connack[0]) == 0x20 &&
             static_cast<unsigned char>(connack[3]) == 0x00;
    }
    if (!ok) {
        close_session(fd, ssl_ctx, ssl);
        if (!stop_) set_state(MqttState::Error, "broker refused the connection (CONNACK)");
        return true;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        ++status_.connects;
        status_.state = MqttState::Connected;
        status_.error.clear();
    }
    auto last_tx = Clock::now();
    std::string fatal;
    while (!stop_ && fatal.empty()) {
        // Outbound queue first.
        std::deque<std::string> pending;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            pending.swap(tx_);
        }
        for (const auto& payload : pending) {
            const std::string packet = mqtt_publish_packet(config_.topic, payload);
            if (!io_write(fd, ssl, packet)) {
                fatal = "publish failed";
                break;
            }
            std::lock_guard<std::mutex> lock(mutex_);
            ++status_.published;
            last_tx = Clock::now();
        }
        if (fatal.empty() && Clock::now() - last_tx > kKeepAlive) {
            if (!io_write(fd, ssl, std::string("\xC0\x00", 2))) {  // PINGREQ
                fatal = "keepalive failed";
            } else {
                last_tx = Clock::now();
            }
        }
        if (fatal.empty()) {
            std::string chunk;
            if (!io_read(fd, ssl, chunk, 200)) {
                fatal = "broker closed the connection";
            }
        }
    }
    close_session(fd, ssl_ctx, ssl);
    if (stop_) {
        return false;
    }
    set_state(MqttState::Error, fatal.empty() ? "connection lost" : fatal);
    return true;
}

void MqttLink::run() {
    int backoff_ms = 5000;
    while (!stop_) {
        const auto began = Clock::now();
        if (!session()) {
            break;
        }
        if (Clock::now() - began > std::chrono::minutes(2)) {
            backoff_ms = 5000;
        }
        if (!wait_or_stop(backoff_ms)) {
            break;
        }
        backoff_ms = std::min(backoff_ms * 2, 120000);
    }
}

} // namespace platform::net
