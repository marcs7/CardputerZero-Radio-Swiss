/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * GNSS receiver: NMEA over a serial port (Cap LoRa-1262: ATGM336H on the EXT
 * UART, GPIO14/15 -> /dev/serial0, 115200 bps). Worker thread, retries while
 * the port is missing.
 */

#pragma once

#include "nmea.h"

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>

namespace platform::gps {

struct GpsConfig {
    std::string device{"/dev/serial0"};
    uint32_t baud{115200};
};

enum class GpsState { Off, Opening, Searching, Fixed, Error };
const char* gps_state_name(GpsState state);

struct GpsStatus {
    GpsState state{GpsState::Off};
    bool simulated{false};
    ::gps::Fix fix;
    std::string error;
    std::string device;
    uint32_t sentences{0};
    uint32_t errors{0};
    uint32_t fix_seq{0};  // increments on every parsed position update
};

class GpsSource {
public:
    virtual ~GpsSource() = default;
    virtual void start(const GpsConfig& config) = 0;
    virtual void stop() = 0;
    virtual GpsStatus status() const = 0;
};

class SerialGps final : public GpsSource {
public:
    SerialGps() = default;
    ~SerialGps() override;
    void start(const GpsConfig& config) override;
    void stop() override;
    GpsStatus status() const override;

private:
    void run();
    bool wait_or_stop(int ms);

    GpsConfig config_;
    std::thread worker_;
    std::atomic<bool> stop_{false};
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    GpsStatus status_;
};

} // namespace platform::gps
