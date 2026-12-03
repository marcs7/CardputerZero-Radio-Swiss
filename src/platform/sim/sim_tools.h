/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Desktop-only simulated GNSS receiver, RTL-SDR scanner, ADS-B receiver and CC1101, used by the
 * SDL simulator. Not compiled into the device build.
 */

#pragma once

#include "adsb/adsb_source.h"
#include "adsb/aircraft_lookup.h"
#include "gps/gps_source.h"
#include "scan/spectrum_source.h"

#include <chrono>
#include <mutex>
#include <random>

namespace platform::sim {

// Drives a slow loop around the demo area (sim_sources.h) with a GNSS fix.
class SimGps final : public gps::GpsSource {
public:
    void start(const gps::GpsConfig& config) override;
    void stop() override;
    gps::GpsStatus status() const override;

private:
    mutable std::mutex mutex_;
    bool running_{false};
    std::chrono::steady_clock::time_point started_{};
};

// Noise floor + a few carriers, like rtl_power output.
class SimRtlScanner final : public scan::ThreadedSource {
public:
    ~SimRtlScanner() override { stop(); }

protected:
    void run() override;
    const char* backend_name() const override { return "simulator"; }
    bool is_simulated() const override { return true; }
};

class SimSubGhzRadio final : public scan::SubGhzRadio {
public:
    bool begin(std::string& error) override;
    void end() override {}
    const char* name() const override { return "simulated CC1101"; }
    bool simulated() const override { return true; }
    bool measure(uint32_t freq_hz, float& dbm, std::string& error) override;

private:
    std::mt19937 rng_{7};
    std::chrono::steady_clock::time_point t0_{std::chrono::steady_clock::now()};
};

// Aircraft circling around the demo area: real DF17 frames turned into
// magnitude samples and fed through the same demodulator as rtl_sdr data.
class SimAdsb final : public adsb::AdsbSource {
public:
    ~SimAdsb() override { stop(); }

protected:
    void run() override;
    const char* backend_name() const override { return "simulator"; }
    bool is_simulated() const override { return true; }
};

// Canned adsbdb answers for the simulated aircraft (fictitious registrations), so the
// desktop build shows the online fields without network access.
adsb::FetchFn sim_lookup_fetch();

} // namespace platform::sim
