/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Spectrum scanners. Both deliver complete sweeps (scan::Spectrum):
 *  - RtlPowerScanner: RTL-SDR through rtl_power (24-1766 MHz), child process;
 *  - SubGhzScanner: CC1101 RSSI sweep (300-928 MHz), worker thread on a SubGhzRadio.
 */

#pragma once

#include "spectrum.h"

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace platform::scan {

struct ScanConfig {
    uint64_t start_hz{144000000};
    uint64_t stop_hz{146000000};
    uint32_t bin_hz{5000};
    // RTL-SDR only
    int gain_tenths{-1};
    int ppm{0};
    int device{0};
    std::string rtl_power{"rtl_power"};
    // CC1101 only: explicit frequency list instead of a range ("analyzer")
    std::vector<uint32_t> frequencies;
};

enum class ScanState { Off, Starting, Running, Error };
const char* scan_state_name(ScanState state);

struct ScanStatus {
    ScanState state{ScanState::Off};
    bool simulated{false};
    std::string backend;
    std::string error;
    uint32_t sweeps{0};
    float sweep_ms{0};
};

class SpectrumSource {
public:
    virtual ~SpectrumSource() = default;
    virtual void start(const ScanConfig& config) = 0;
    virtual void stop() = 0;
    // Copies the latest sweep when it is newer than `seen_sequence`.
    virtual bool latest(::scan::Spectrum& out, uint64_t seen_sequence) const = 0;
    virtual ScanStatus status() const = 0;
};

// Shared worker plumbing.
class ThreadedSource : public SpectrumSource {
public:
    ~ThreadedSource() override;
    void start(const ScanConfig& config) override;
    void stop() override;
    bool latest(::scan::Spectrum& out, uint64_t seen_sequence) const override;
    ScanStatus status() const override;

protected:
    virtual void run() = 0;
    virtual const char* backend_name() const = 0;
    virtual bool is_simulated() const { return false; }
    bool wait_or_stop(int ms);
    void publish(::scan::Spectrum spectrum, float sweep_ms);
    void set_state(ScanState state, const std::string& error = {});
    bool stopping() const { return stop_; }

    ScanConfig config_;

private:
    std::thread worker_;
    std::atomic<bool> stop_{false};
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    ScanStatus status_;
    ::scan::Spectrum latest_;
};

class RtlPowerScanner final : public ThreadedSource {
public:
    ~RtlPowerScanner() override { stop(); }

protected:
    void run() override;
    const char* backend_name() const override { return "rtl_power"; }
};

// ---------------------------------------------------------------- CC1101
// Radio used by the Sub-GHz scanner (CC1101 driver or desktop simulator).
class SubGhzRadio {
public:
    virtual ~SubGhzRadio() = default;
    virtual bool begin(std::string& error) = 0;
    virtual void end() = 0;
    virtual const char* name() const = 0;
    virtual bool simulated() const = 0;
    // Frequency step of the coming sweep (lets the radio pick its RX filter).
    virtual void configure_step(uint32_t step_hz) { (void)step_hz; }
    // Tunes, waits for a valid RSSI and returns it in dBm.
    virtual bool measure(uint32_t freq_hz, float& dbm, std::string& error) = 0;
};

class SubGhzScanner final : public ThreadedSource {
public:
    explicit SubGhzScanner(std::unique_ptr<SubGhzRadio> radio) : radio_(std::move(radio)) {}
    ~SubGhzScanner() override { stop(); }

protected:
    void run() override;
    const char* backend_name() const override { return radio_ ? radio_->name() : "?"; }
    bool is_simulated() const override { return radio_ && radio_->simulated(); }

private:
    std::unique_ptr<SubGhzRadio> radio_;
};

// Maps rtl_power stderr lines to a user error ("" when not an error).
std::string classify_rtl_power_line(const std::string& line);

} // namespace platform::scan
