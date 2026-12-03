/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "adsb_source.h"

#include "proc/child_process.h"
#include "vhf/vhf_source.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

#if defined(__linux__)
#include <poll.h>
#include <unistd.h>
#endif

namespace platform::adsb {

std::vector<std::string> rtl_sdr_args(const AdsbConfig& c) {
    std::vector<std::string> a = {c.rtl_sdr, "-f", "1090000000", "-s", "2000000", "-d", std::to_string(c.device)};
    a.push_back("-g");
    if (c.gain_tenths < 0) {
        a.push_back("0");  // automatic gain
    } else {
        char g[16];
        std::snprintf(g, sizeof(g), "%.1f", c.gain_tenths / 10.0);
        a.push_back(g);
    }
    if (c.ppm != 0) {
        a.push_back("-p");
        a.push_back(std::to_string(c.ppm));
    }
    a.push_back("-");
    return a;
}

AdsbSource::~AdsbSource() {
    stop();
}

void AdsbSource::start(const AdsbConfig& config) {
    stop();
    config_ = config;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        status_ = AdsbStatus{};
        status_.backend = backend_name();
        status_.simulated = is_simulated();
        status_.state = scan::ScanState::Starting;
        demod_ = ::adsb::Demodulator{};
        tracker_ = ::adsb::Tracker{};
        ++version_;
    }
    stop_ = false;
    worker_ = std::thread([this] { run(); });
}

void AdsbSource::stop() {
    stop_ = true;
    cv_.notify_all();
    if (worker_.joinable()) worker_.join();
    std::lock_guard<std::mutex> lock(mutex_);
    status_.state = scan::ScanState::Off;
}

AdsbStatus AdsbSource::status() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return status_;
}

void AdsbSource::set_reference(bool valid, double lat, double lon) {
    std::lock_guard<std::mutex> lock(mutex_);
    tracker_.set_reference(valid, lat, lon);
}

bool AdsbSource::snapshot(std::vector<::adsb::Aircraft>& out, uint64_t& seen) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (seen == version_) return false;
    out = tracker_.aircraft();
    seen = version_;
    return true;
}

bool AdsbSource::wait_or_stop(int ms) {
    std::unique_lock<std::mutex> lock(mutex_);
    cv_.wait_for(lock, std::chrono::milliseconds(ms), [this] { return stop_.load(); });
    return !stop_;
}

void AdsbSource::set_state(scan::ScanState state, const std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    status_.state = state;
    status_.error = error;
}

double AdsbSource::now_s() const {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void AdsbSource::process(const uint16_t* mag, std::size_t count) {
    std::vector<::adsb::Frame> frames;
    std::lock_guard<std::mutex> lock(mutex_);
    demod_.feed(mag, count, frames);
    const double now = now_s();
    bool changed = false;
    for (const auto& f : frames) changed = tracker_.update(::adsb::decode(f, ::adsb::frame_bits(f)), now) || changed;
    if (count > 0) {
        // Mean magnitude in dBFS, smoothed: tells "no antenna / no signal" apart from "no aircraft".
        double sum = 0;
        for (std::size_t i = 0; i < count; ++i) sum += mag[i];
        const double db = 20.0 * std::log10(std::max(1.0, sum / static_cast<double>(count)) / 65535.0);
        status_.level_db = status_.level_db == 0 ? static_cast<float>(db)
                                                 : static_cast<float>(0.9 * status_.level_db + 0.1 * db);
    }
    if (now - last_expire_ > 5.0) {
        const auto before = tracker_.aircraft().size();
        tracker_.expire(now);
        changed = changed || tracker_.aircraft().size() != before;
        last_expire_ = now;
    }
    const auto& st = demod_.stats();
    status_.frames = st.frames;
    status_.bad_crc = st.bad_crc;
    status_.samples = st.samples;
    status_.messages = tracker_.messages();
    if (status_.state == scan::ScanState::Starting && st.samples > 0) status_.state = scan::ScanState::Running;
    if (changed) ++version_;
}

void RtlSdrAdsb::run() {
    while (!stopping()) {
        if (!proc::find_executable(config_.rtl_sdr)) {
            set_state(scan::ScanState::Error, config_.rtl_sdr + " not found (install rtl-sdr)");
            if (!wait_or_stop(5000)) return;
            continue;
        }
        proc::ChildProcess child;
        std::string error;
        if (!child.start(rtl_sdr_args(config_), false, true, true, false, error)) {
            set_state(scan::ScanState::Error, "rtl_sdr: " + error);
            if (!wait_or_stop(5000)) return;
            continue;
        }
        set_state(scan::ScanState::Starting);
        std::string err_partial, fatal;
        std::vector<uint8_t> iq(1 << 17);
        std::size_t pending = 0;  // an odd byte left over from the last read
        std::vector<uint16_t> mag;
        bool open = true;
        // Watchdog: rtl_sdr can hang while opening a dongle that stopped answering on USB
        // (seen on the device with a low battery); without samples, restart and say why.
        auto last_data = std::chrono::steady_clock::now();
        while (!stopping() && open) {
            if (std::chrono::steady_clock::now() - last_data > std::chrono::seconds(kNoDataTimeoutS)) {
                if (fatal.empty()) fatal = "no samples from the RTL-SDR (dongle not responding: check USB / power)";
                break;
            }
#if defined(__linux__)
            pollfd fds[2] = {{child.stdout_fd(), POLLIN, 0}, {child.stderr_fd(), POLLIN, 0}};
            if (::poll(fds, 2, 200) < 0) break;
            if (fds[0].revents & (POLLIN | POLLHUP)) {
                const ssize_t n = ::read(child.stdout_fd(), iq.data() + pending, iq.size() - pending);
                if (n == 0) {
                    open = false;
                } else if (n > 0) {
                    last_data = std::chrono::steady_clock::now();
                    const std::size_t total = pending + static_cast<std::size_t>(n);
                    const std::size_t pairs = total / 2;
                    ::adsb::iq_to_magnitude(iq.data(), pairs, mag);
                    process(mag.data(), mag.size());
                    pending = total % 2;
                    if (pending) iq[0] = iq[total - 1];
                }
            }
            if (fds[1].revents & (POLLIN | POLLHUP)) {
                std::vector<std::string> lines;
                proc::read_lines(child.stderr_fd(), err_partial, lines);
                for (const auto& l : lines) {
                    const std::string e = vhf::classify_rtl_fm_line(l);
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
        set_state(scan::ScanState::Error, fatal.empty() ? "rtl_sdr exited" : fatal);
        if (!wait_or_stop(5000)) return;
    }
}

} // namespace platform::adsb
