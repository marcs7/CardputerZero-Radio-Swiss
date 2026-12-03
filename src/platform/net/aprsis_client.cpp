/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "aprsis_client.h"

#include "igate.h"

#include <algorithm>
#include <arpa/inet.h>
#include <cctype>
#include <cerrno>
#include <csignal>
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
constexpr auto kLoginTimeout = std::chrono::seconds(30);
constexpr auto kIdleTimeout = std::chrono::seconds(120);  // servers send a keepalive every ~20 s
constexpr std::size_t kMaxRx = 200;
constexpr std::size_t kMaxTx = 100;

std::string upper(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

bool send_all(int fd, const std::string& data) {
    std::size_t off = 0;
    while (off < data.size()) {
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

} // namespace

const char* is_state_name(IsState state) {
    switch (state) {
        case IsState::Off: return "off";
        case IsState::Connecting: return "connecting";
        case IsState::LoggingIn: return "login";
        case IsState::Connected: return "connected";
        case IsState::Error: return "error";
    }
    return "?";
}

bool parse_logresp(const std::string& line, const std::string& callsign, bool& verified, std::string& server) {
    // "# logresp CALL verified, server T2XXX" / "# logresp CALL unverified, server T2XXX"
    const std::string key = "# logresp ";
    if (line.rfind(key, 0) != 0) {
        return false;
    }
    std::string rest = line.substr(key.size());
    const auto sp = rest.find(' ');
    if (sp == std::string::npos) {
        return false;
    }
    if (!callsign.empty() && upper(rest.substr(0, sp)) != upper(callsign)) {
        return false;
    }
    rest = rest.substr(sp + 1);
    verified = rest.rfind("verified", 0) == 0;
    server.clear();
    const auto spos = rest.find("server ");
    if (spos != std::string::npos) {
        server = rest.substr(spos + 7);
        while (!server.empty() && std::isspace(static_cast<unsigned char>(server.back()))) server.pop_back();
    }
    return true;
}

AprsIsClient::~AprsIsClient() {
    stop();
}

void AprsIsClient::start(const AprsIsConfig& config) {
    stop();
    config_ = config;
    stop_ = false;
    if (pipe(wake_fds_) == 0) {
        for (int fd : wake_fds_) {
            fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
            fcntl(fd, F_SETFD, FD_CLOEXEC);
        }
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        status_ = IsStatus{};
        status_.state = IsState::Connecting;
        tx_.clear();
        rx_.clear();
    }
    worker_ = std::thread(&AprsIsClient::run, this);
}

void AprsIsClient::stop() {
    stop_ = true;
    cv_.notify_all();
    if (wake_fds_[1] >= 0) {
        const char c = 'x';
        (void)!write(wake_fds_[1], &c, 1);
    }
    if (worker_.joinable()) {
        worker_.join();
    }
    for (int& fd : wake_fds_) {
        if (fd >= 0) close(fd);
        fd = -1;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    status_.state = IsState::Off;
    status_.verified = false;
}

bool AprsIsClient::send(const std::string& line) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (status_.state != IsState::Connected || !status_.verified || tx_.size() >= kMaxTx) {
            return false;
        }
        tx_.push_back(line);
    }
    if (wake_fds_[1] >= 0) {
        const char c = 's';
        (void)!write(wake_fds_[1], &c, 1);
    }
    return true;
}

bool AprsIsClient::poll_line(std::string& line) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (rx_.empty()) {
        return false;
    }
    line = std::move(rx_.front());
    rx_.pop_front();
    return true;
}

IsStatus AprsIsClient::status() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return status_;
}

bool AprsIsClient::ready() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return status_.state == IsState::Connected && status_.verified;
}

void AprsIsClient::set_state(IsState state, const std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    status_.state = state;
    if (state == IsState::Connected) {
        status_.error.clear();
    } else if (!error.empty()) {
        status_.error = error;
    }
    if (state != IsState::Connected) {
        status_.verified = false;
    }
}

bool AprsIsClient::wait_or_stop(int ms) {
    std::unique_lock<std::mutex> lock(mutex_);
    cv_.wait_for(lock, std::chrono::milliseconds(ms), [this] { return stop_.load(); });
    return !stop_;
}

void AprsIsClient::run() {
    int backoff_ms = 5000;
    while (!stop_) {
        const auto began = Clock::now();
        if (!session()) {
            break;
        }
        // Reset the backoff after a session that lasted a while.
        if (Clock::now() - began > std::chrono::minutes(2)) {
            backoff_ms = 5000;
        }
        if (!wait_or_stop(backoff_ms)) {
            break;
        }
        backoff_ms = std::min(backoff_ms * 2, 120000);
    }
}

int AprsIsClient::open_socket(std::string& error) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    const std::string port = std::to_string(config_.port);
    const int gai = getaddrinfo(config_.server.c_str(), port.c_str(), &hints, &res);
    if (gai != 0) {
        error = std::string("DNS: ") + gai_strerror(gai);
        return -1;
    }
    int fd = -1;
    for (addrinfo* ai = res; ai && !stop_; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype | SOCK_CLOEXEC | SOCK_NONBLOCK, ai->ai_protocol);
        if (fd < 0) {
            continue;
        }
        int rc = connect(fd, ai->ai_addr, ai->ai_addrlen);
        if (rc != 0 && errno == EINPROGRESS) {
            pollfd p{fd, POLLOUT, 0};
            rc = ::poll(&p, 1, kConnectTimeoutMs) == 1 ? 0 : -1;
            if (rc == 0) {
                int soerr = 0;
                socklen_t len = sizeof(soerr);
                getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &len);
                if (soerr != 0) {
                    errno = soerr;
                    rc = -1;
                }
            } else {
                errno = ETIMEDOUT;
            }
        }
        if (rc == 0) {
            char host[NI_MAXHOST] = {};
            getnameinfo(ai->ai_addr, ai->ai_addrlen, host, sizeof(host), nullptr, 0, NI_NUMERICHOST);
            std::lock_guard<std::mutex> lock(mutex_);
            status_.peer = host;
            break;
        }
        error = std::string("connect: ") + std::strerror(errno);
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    if (fd >= 0) {
        int one = 1;
        setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
    }
    return fd;
}

bool AprsIsClient::session() {
    set_state(IsState::Connecting);
    std::string error;
    const int fd = open_socket(error);
    if (stop_) {
        if (fd >= 0) close(fd);
        return false;
    }
    if (fd < 0) {
        set_state(IsState::Error, error);
        return true;
    }
    set_state(IsState::LoggingIn);
    const std::string login = aprs::aprsis_login(config_.callsign, config_.passcode, config_.software,
                                                 config_.version, config_.filter);
    if (!send_all(fd, login + "\r\n")) {
        close(fd);
        set_state(IsState::Error, "login send failed");
        return true;
    }
    const auto login_at = Clock::now();
    auto last_rx = Clock::now();
    bool logged_in = false;
    std::string partial;
    std::string fatal;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        tx_.clear();
    }

    while (!stop_ && fatal.empty()) {
        pollfd fds[2] = {{fd, POLLIN, 0}, {wake_fds_[0], POLLIN, 0}};
        const int pr = ::poll(fds, wake_fds_[0] >= 0 ? 2 : 1, 1000);
        if (pr < 0 && errno != EINTR) {
            fatal = std::string("poll: ") + std::strerror(errno);
            break;
        }
        if (wake_fds_[0] >= 0 && (fds[1].revents & POLLIN)) {
            char buf[64];
            while (read(wake_fds_[0], buf, sizeof(buf)) > 0) {
            }
        }
        if (fds[0].revents & (POLLIN | POLLHUP | POLLERR)) {
            char buf[4096];
            const ssize_t r = recv(fd, buf, sizeof(buf), 0);
            if (r == 0) {
                fatal = "server closed the connection";
                break;
            }
            if (r < 0) {
                if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                    fatal = std::string("recv: ") + std::strerror(errno);
                    break;
                }
            } else {
                last_rx = Clock::now();
                for (ssize_t i = 0; i < r; ++i) {
                    const char c = buf[i];
                    if (c == '\n' || c == '\r') {
                        if (partial.empty()) continue;
                        bool verified = false;
                        std::string server;
                        if (partial[0] == '#') {
                            if (parse_logresp(partial, config_.callsign, verified, server)) {
                                logged_in = true;
                                std::lock_guard<std::mutex> lock(mutex_);
                                status_.state = IsState::Connected;
                                status_.verified = verified;
                                status_.server_name = server;
                                status_.error = verified ? "" : "unverified login (check passcode)";
                                status_.connected_since = Clock::now();
                                ++status_.connects;
                            }
                        } else {
                            std::lock_guard<std::mutex> lock(mutex_);
                            if (rx_.size() < kMaxRx) rx_.push_back(partial);
                            ++status_.lines_rx;
                        }
                        partial.clear();
                    } else if (partial.size() < 1024) {
                        partial.push_back(c);
                    }
                }
            }
        }
        // Outgoing lines
        std::deque<std::string> out;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            out.swap(tx_);
        }
        for (const auto& line : out) {
            if (!send_all(fd, line + "\r\n")) {
                fatal = "send failed";
                break;
            }
            std::lock_guard<std::mutex> lock(mutex_);
            ++status_.lines_tx;
        }
        const auto now = Clock::now();
        if (!logged_in && now - login_at > kLoginTimeout) {
            fatal = "no login response";
        } else if (now - last_rx > kIdleTimeout) {
            fatal = "server silent, reconnecting";
        }
    }
    close(fd);
    if (stop_) {
        return false;
    }
    set_state(IsState::Error, fatal);
    return true;
}

} // namespace platform::net
