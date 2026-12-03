/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ADS-B receiver: `rtl_sdr -f 1090000000 -s 2000000 -` streams 8-bit IQ; a worker
 * thread turns it into magnitude, demodulates Mode S frames and keeps an aircraft
 * table (adsb::Tracker). Receive only.
 */

#pragma once

#include "modes.h"
#include "scan/spectrum_source.h"

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace platform::adsb {

struct AdsbConfig {
    std::string rtl_sdr{"rtl_sdr"};
    int gain_tenths{-1};  // -1 auto (rtl_sdr: -g 0)
    int ppm{0};
    int device{0};
};

struct AdsbStatus {
    scan::ScanState state{scan::ScanState::Off};
    bool simulated{false};
    std::string backend;
    std::string error;
    uint32_t frames{0};
    uint32_t bad_crc{0};
    uint32_t messages{0};
    uint64_t samples{0};
    float level_db{0};  // mean magnitude, dBFS (about -40 or lower: no signal reaching the dongle)
};

class AdsbSource {
public:
    static constexpr int kNoDataTimeoutS = 10;
    virtual ~AdsbSource();
    void start(const AdsbConfig& config);
    void stop();
    AdsbStatus status() const;
    void set_reference(bool valid, double lat, double lon);
    // Copies the aircraft table when it changed since `seen` (returns false otherwise).
    bool snapshot(std::vector<::adsb::Aircraft>& out, uint64_t& seen) const;

protected:
    virtual void run() = 0;
    virtual const char* backend_name() const = 0;
    virtual bool is_simulated() const { return false; }
    bool wait_or_stop(int ms);
    bool stopping() const { return stop_; }
    void set_state(scan::ScanState state, const std::string& error = {});
    // Demodulates magnitude samples and updates the table.
    void process(const uint16_t* mag, std::size_t count);
    double now_s() const;

    AdsbConfig config_;

private:
    std::thread worker_;
    std::atomic<bool> stop_{false};
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    AdsbStatus status_;
    ::adsb::Demodulator demod_;
    ::adsb::Tracker tracker_;
    uint64_t version_{0};
    double last_expire_{0};
};

class RtlSdrAdsb final : public AdsbSource {
public:
    ~RtlSdrAdsb() override { stop(); }

protected:
    void run() override;
    const char* backend_name() const override { return "rtl_sdr"; }
};

std::vector<std::string> rtl_sdr_args(const AdsbConfig& c);

} // namespace platform::adsb
