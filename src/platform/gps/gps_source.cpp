/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "gps_source.h"

#include <cerrno>
#include <chrono>
#include <cstring>

#if defined(__linux__)
#include <fcntl.h>
#include <poll.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace platform::gps {
namespace {

#if defined(__linux__)
speed_t baud_constant(uint32_t baud) {
    switch (baud) {
        case 4800: return B4800;
        case 9600: return B9600;
        case 19200: return B19200;
        case 38400: return B38400;
        case 57600: return B57600;
        case 230400: return B230400;
        case 460800: return B460800;
        default: return B115200;
    }
}
#endif

} // namespace

const char* gps_state_name(GpsState state) {
    switch (state) {
        case GpsState::Off: return "off";
        case GpsState::Opening: return "opening";
        case GpsState::Searching: return "no fix";
        case GpsState::Fixed: return "fix";
        case GpsState::Error: return "error";
    }
    return "?";
}

SerialGps::~SerialGps() {
    stop();
}

void SerialGps::start(const GpsConfig& config) {
    stop();
    config_ = config;
    stop_ = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        status_ = GpsStatus{};
        status_.state = GpsState::Opening;
        status_.device = config.device;
    }
    worker_ = std::thread(&SerialGps::run, this);
}

void SerialGps::stop() {
    stop_ = true;
    cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
    std::lock_guard<std::mutex> lock(mutex_);
    status_.state = GpsState::Off;
}

GpsStatus SerialGps::status() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return status_;
}

bool SerialGps::wait_or_stop(int ms) {
    std::unique_lock<std::mutex> lock(mutex_);
    cv_.wait_for(lock, std::chrono::milliseconds(ms), [this] { return stop_.load(); });
    return !stop_;
}

void SerialGps::run() {
#if defined(__linux__)
    while (!stop_) {
        const int fd = ::open(config_.device.c_str(), O_RDONLY | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                status_.state = GpsState::Error;
                status_.error = config_.device + ": " + std::strerror(errno) +
                                (errno == EACCES ? " (need the dialout group)" : "");
            }
            if (!wait_or_stop(5000)) break;
            continue;
        }
        termios tio{};
        if (tcgetattr(fd, &tio) == 0) {
            cfmakeraw(&tio);
            cfsetispeed(&tio, baud_constant(config_.baud));
            cfsetospeed(&tio, baud_constant(config_.baud));
            tio.c_cflag |= CLOCAL | CREAD;
            tcsetattr(fd, TCSANOW, &tio);
            tcflush(fd, TCIFLUSH);
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            status_.state = GpsState::Searching;
            status_.error.clear();
        }
        ::gps::Parser parser;
        std::string line;
        auto last_data = std::chrono::steady_clock::now();
        char buf[256];
        while (!stop_) {
            pollfd p{fd, POLLIN, 0};
            const int rc = ::poll(&p, 1, 200);
            if (rc < 0 && errno != EINTR) break;
            if (rc > 0 && (p.revents & POLLIN)) {
                const ssize_t n = ::read(fd, buf, sizeof(buf));
                if (n <= 0 && errno != EAGAIN) break;
                for (ssize_t i = 0; i < n; ++i) {
                    const char c = buf[i];
                    if (c == '$') line.clear();
                    if (c == '\n') {
                        if (parser.feed(line)) {
                            last_data = std::chrono::steady_clock::now();
                            std::lock_guard<std::mutex> lock(mutex_);
                            status_.fix = parser.fix();
                            status_.state = parser.fix().valid ? GpsState::Fixed : GpsState::Searching;
                            ++status_.fix_seq;
                            status_.error.clear();
                        }
                        line.clear();
                    } else if (line.size() < 120) {
                        line.push_back(c);
                    }
                }
                std::lock_guard<std::mutex> lock(mutex_);
                status_.sentences = parser.sentences();
                status_.errors = parser.errors();
            }
            if (std::chrono::steady_clock::now() - last_data > std::chrono::seconds(5)) {
                std::lock_guard<std::mutex> lock(mutex_);
                status_.state = GpsState::Error;
                status_.fix.valid = false;
                status_.error = parser.errors() > 0 ? "garbage on " + config_.device + " (baud rate?)"
                                                    : "no NMEA data on " + config_.device;
            }
        }
        ::close(fd);
        if (!wait_or_stop(2000)) break;
    }
#else
    std::lock_guard<std::mutex> lock(mutex_);
    status_.state = GpsState::Error;
    status_.error = "serial ports not available on this platform";
#endif
}

} // namespace platform::gps
