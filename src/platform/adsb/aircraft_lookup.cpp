/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "aircraft_lookup.h"

#include "modes.h"
#include "proc/child_process.h"

#include <chrono>
#include <cstdio>
#include <poll.h>
#include <unistd.h>

namespace platform::adsb {

bool valid_callsign(const std::string& cs) {
    if (cs.size() < 3 || cs.size() > 8) return false;
    for (char c : cs) {
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) return false;
    }
    return true;
}

FetchFn curl_fetch(const LookupConfig& config) {
    return [config](const std::string& url, std::string& body, std::string& error) {
        proc::ChildProcess child;
        const std::vector<std::string> argv = {config.curl, "-s", "-m", std::to_string(config.timeout_s),
                                               "-A", "RadioSwiss", "--", url};
        if (!child.start(argv, false, true, false, false, error)) return false;
        body.clear();
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(config.timeout_s + 3);
        bool eof = false;
        while (!eof && std::chrono::steady_clock::now() < deadline) {
            pollfd p{child.stdout_fd(), POLLIN, 0};
            if (::poll(&p, 1, 200) <= 0) continue;
            char buf[4096];
            const ssize_t n = ::read(child.stdout_fd(), buf, sizeof(buf));
            if (n > 0) {
                body.append(buf, static_cast<std::size_t>(n));
                if (body.size() > 256 * 1024) break;
            } else if (n == 0) {
                eof = true;
            }
        }
        for (int i = 0; i < 20 && child.running(); ++i) ::usleep(50000);
        if (child.running()) child.stop(200);
        if (!eof) {
            error = "lookup timed out";
            return false;
        }
        if (child.exit_status() != 0 || body.empty()) {
            error = "curl failed (exit " + std::to_string(child.exit_status()) + ")";
            return false;
        }
        return true;
    };
}

AircraftLookup::AircraftLookup(LookupConfig config, FetchFn fetch)
    : config_(std::move(config)), fetch_(fetch ? std::move(fetch) : curl_fetch(config_)) {
    if (config_.enabled) thread_ = std::thread(&AircraftLookup::run, this);
}

AircraftLookup::~AircraftLookup() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
}

double AircraftLookup::now() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void AircraftLookup::queue_locked(const Job& job) {
    for (const auto& j : jobs_) {
        if (j.route == job.route && j.icao == job.icao && j.callsign == job.callsign) return;
    }
    jobs_.push_back(job);
    cv_.notify_one();
}

AircraftDetails AircraftLookup::details(uint32_t icao, const std::string& callsign) {
    AircraftDetails d;
    if (!config_.enabled) return d;
    std::lock_guard<std::mutex> lock(mutex_);
    const double t = now();
    auto& a = aircraft_[icao];
    if (a.state == LookupState::None || (a.state == LookupState::Error && t - a.when > config_.retry_after_s)) {
        a.state = LookupState::Pending;
        queue_locked({false, icao, {}});
    }
    d.aircraft_state = a.state;
    d.aircraft = a.value;
    if (valid_callsign(callsign)) {
        auto& r = routes_[callsign];
        if (r.state == LookupState::None || (r.state == LookupState::Error && t - r.when > config_.retry_after_s)) {
            r.state = LookupState::Pending;
            queue_locked({true, 0, callsign});
        }
        d.route_state = r.state;
        d.route = r.value;
    }
    return d;
}

std::string AircraftLookup::last_error() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return last_error_;
}

uint64_t AircraftLookup::version() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return version_;
}

uint32_t AircraftLookup::requests() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return requests_;
}

void AircraftLookup::run() {
    double last = 0;
    std::unique_lock<std::mutex> lock(mutex_);
    while (!stop_) {
        cv_.wait(lock, [&] { return stop_ || !jobs_.empty(); });
        if (stop_) break;
        const double wait = config_.min_interval_s - (now() - last);
        if (wait > 0) {
            cv_.wait_for(lock, std::chrono::duration<double>(wait), [&] { return stop_; });
            if (stop_) break;
        }
        const Job job = jobs_.front();
        jobs_.pop_front();
        ++requests_;
        lock.unlock();
        const std::string url = config_.base_url + (job.route ? "/callsign/" + job.callsign
                                                              : "/aircraft/" + ::adsb::icao_hex(job.icao));
        std::string body, error;
        const bool ok = fetch_(url, body, error);
        last = now();
        ::adsb::AircraftInfo info;
        ::adsb::RouteInfo route;
        const auto result = !ok ? ::adsb::LookupResult::Invalid
                            : job.route ? ::adsb::parse_route(body, route)
                                        : ::adsb::parse_aircraft(body, info);
        lock.lock();
        const LookupState state = !ok                                          ? LookupState::Error
                                  : result == ::adsb::LookupResult::Found   ? LookupState::Found
                                  : result == ::adsb::LookupResult::Unknown ? LookupState::Unknown
                                                                            : LookupState::Error;
        if (!ok) last_error_ = error;
        else if (state == LookupState::Error) last_error_ = "unexpected answer from " + config_.base_url;
        else last_error_.clear();
        static const char* kStateNames[] = {"none", "pending", "found", "unknown", "error"};
        std::printf("[radioswiss][I] lookup %s: %s%s%s\n", url.c_str(), kStateNames[static_cast<int>(state)],
                    state == LookupState::Error ? " - " : "", state == LookupState::Error ? last_error_.c_str() : "");
        if (job.route) {
            auto& r = routes_[job.callsign];
            r.state = state;
            r.when = last;
            if (state == LookupState::Found) r.value = route;
        } else {
            auto& a = aircraft_[job.icao];
            a.state = state;
            a.when = last;
            if (state == LookupState::Found) a.value = info;
        }
        ++version_;
    }
}

} // namespace platform::adsb
