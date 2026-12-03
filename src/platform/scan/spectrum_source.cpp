/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "spectrum_source.h"

#include "proc/child_process.h"
#include "vhf/vhf_source.h"

#include <chrono>
#include <cmath>

#if defined(__linux__)
#include <poll.h>
#endif

namespace platform::scan {

const char* scan_state_name(ScanState state) {
    switch (state) {
        case ScanState::Off: return "off";
        case ScanState::Starting: return "starting";
        case ScanState::Running: return "scanning";
        case ScanState::Error: return "error";
    }
    return "?";
}

std::string classify_rtl_power_line(const std::string& line) {
    return vhf::classify_rtl_fm_line(line);  // same librtlsdr messages
}

ThreadedSource::~ThreadedSource() {
    // Derived destructors call stop() before their members go away.
}

void ThreadedSource::start(const ScanConfig& config) {
    stop();
    config_ = config;
    stop_ = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        status_ = ScanStatus{};
        status_.state = ScanState::Starting;
        status_.backend = backend_name();
        status_.simulated = is_simulated();
        latest_ = ::scan::Spectrum{};
    }
    worker_ = std::thread([this] { run(); });
}

void ThreadedSource::stop() {
    stop_ = true;
    cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
    std::lock_guard<std::mutex> lock(mutex_);
    status_.state = ScanState::Off;
}

bool ThreadedSource::latest(::scan::Spectrum& out, uint64_t seen) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (latest_.sequence == 0 || latest_.sequence == seen) {
        return false;
    }
    out = latest_;
    return true;
}

ScanStatus ThreadedSource::status() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return status_;
}

bool ThreadedSource::wait_or_stop(int ms) {
    std::unique_lock<std::mutex> lock(mutex_);
    cv_.wait_for(lock, std::chrono::milliseconds(ms), [this] { return stop_.load(); });
    return !stop_;
}

void ThreadedSource::publish(::scan::Spectrum spectrum, float sweep_ms) {
    std::lock_guard<std::mutex> lock(mutex_);
    spectrum.sequence = latest_.sequence + 1;
    latest_ = std::move(spectrum);
    status_.state = ScanState::Running;
    status_.error.clear();
    ++status_.sweeps;
    status_.sweep_ms = sweep_ms;
}

void ThreadedSource::set_state(ScanState state, const std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    status_.state = state;
    status_.error = error;
}

// ---------------------------------------------------------------- rtl_power

void RtlPowerScanner::run() {
    while (!stopping()) {
        proc::ChildProcess child;
        std::string error;
        const auto args = ::scan::rtl_power_args(config_.rtl_power, config_.start_hz, config_.stop_hz,
                                                 config_.bin_hz, config_.gain_tenths, config_.ppm,
                                                 config_.device, 1);
        if (!proc::find_executable(config_.rtl_power)) {
            set_state(ScanState::Error, config_.rtl_power + " not found (install rtl-sdr)");
            if (!wait_or_stop(5000)) return;
            continue;
        }
        if (!child.start(args, false, true, true, false, error)) {
            set_state(ScanState::Error, "rtl_power: " + error);
            if (!wait_or_stop(5000)) return;
            continue;
        }
        set_state(ScanState::Starting);
        ::scan::SweepAssembler assembler;
        assembler.set_range(config_.start_hz, config_.stop_hz);
        std::string out_partial, err_partial, fatal;
        auto sweep_started = std::chrono::steady_clock::now();
        bool open = true;
        while (!stopping() && open) {
#if defined(__linux__)
            pollfd fds[2] = {{child.stdout_fd(), POLLIN, 0}, {child.stderr_fd(), POLLIN, 0}};
            const int rc = ::poll(fds, 2, 200);
            if (rc < 0) break;
            if (fds[0].revents & (POLLIN | POLLHUP)) {
                std::vector<std::string> lines;
                open = proc::read_lines(child.stdout_fd(), out_partial, lines);
                for (const auto& l : lines) {
                    ::scan::RtlPowerLine line;
                    if (::scan::parse_rtl_power_line(l, line) && assembler.feed(line)) {
                        const auto now = std::chrono::steady_clock::now();
                        publish(assembler.spectrum(),
                                std::chrono::duration<float, std::milli>(now - sweep_started).count());
                        sweep_started = now;
                    }
                }
            }
            if (fds[1].revents & (POLLIN | POLLHUP)) {
                std::vector<std::string> lines;
                proc::read_lines(child.stderr_fd(), err_partial, lines);
                for (const auto& l : lines) {
                    const std::string e = classify_rtl_power_line(l);
                    if (!e.empty()) fatal = e;
                }
            }
#else
            open = false;
#endif
            if (!child.running()) break;
        }
        child.stop();
        if (stopping()) return;
        set_state(ScanState::Error, fatal.empty() ? "rtl_power exited" : fatal);
        if (!wait_or_stop(5000)) return;
    }
}

// ---------------------------------------------------------------- CC1101

void SubGhzScanner::run() {
    if (!radio_) {
        set_state(ScanState::Error, "no radio");
        return;
    }
    // Analyzer: remotes/sensors are narrow; 81 kHz RX filter keeps the floor near -95 dBm (measured:
    // 812 kHz gives -55..-70 dBm of noise on the device).
    radio_->configure_step(config_.frequencies.empty() ? config_.bin_hz : 40000);
    while (!stopping()) {
        std::string error;
        if (!radio_->begin(error)) {
            set_state(ScanState::Error, error);
            if (!wait_or_stop(5000)) return;
            continue;
        }
        std::vector<uint32_t> freqs = config_.frequencies;
        double step = 0;
        if (freqs.empty()) {
            step = config_.bin_hz > 0 ? config_.bin_hz : 25000;
            for (double f = static_cast<double>(config_.start_hz); f < static_cast<double>(config_.stop_hz) &&
                                                                     freqs.size() < 2000;
                 f += step) {
                freqs.push_back(static_cast<uint32_t>(f));
            }
        }
        bool failed = false;
        while (!stopping() && !failed) {
            const auto t0 = std::chrono::steady_clock::now();
            ::scan::Spectrum s;
            s.start_hz = freqs.empty() ? 0 : freqs.front();
            s.step_hz = step > 0 ? step : 1.0;  // list mode: index spacing
            s.db.reserve(freqs.size());
            for (uint32_t f : freqs) {
                if (stopping()) break;
                float dbm = -140.0f;
                if (!::scan::cc1101_in_band(f)) {
                    s.db.push_back(NAN);
                    continue;
                }
                if (!radio_->measure(f, dbm, error)) {
                    set_state(ScanState::Error, error);
                    failed = true;
                    break;
                }
                s.db.push_back(dbm);
            }
            if (failed || stopping()) break;
            publish(std::move(s),
                    std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count());
            if (radio_->simulated() && !wait_or_stop(150)) break;
        }
        radio_->end();
        if (stopping()) return;
        if (!wait_or_stop(3000)) return;
    }
}

} // namespace platform::scan
