/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Online aircraft / route lookup (adsbdb.com) for the ADS-B page: one worker thread runs
 * `curl`, at most one request per second, results cached for the session. Errors are retried
 * after two minutes. Optional: `[adsb] lookup=no` keeps everything offline.
 */

#pragma once

#include "adsbdb.h"

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>

namespace platform::adsb {

struct LookupConfig {
    bool enabled{true};
    std::string curl{"curl"};
    std::string base_url{"https://api.adsbdb.com/v0"};
    int timeout_s{8};
    double min_interval_s{1.0};
    double retry_after_s{120.0};
};

// Fetches `url` into `body`; false (with `error`) on a transport failure.
using FetchFn = std::function<bool(const std::string& url, std::string& body, std::string& error)>;
FetchFn curl_fetch(const LookupConfig& config);

enum class LookupState { None, Pending, Found, Unknown, Error };

struct AircraftDetails {
    LookupState aircraft_state{LookupState::None};
    LookupState route_state{LookupState::None};
    ::adsb::AircraftInfo aircraft;
    ::adsb::RouteInfo route;
};

class AircraftLookup {
public:
    AircraftLookup(LookupConfig config, FetchFn fetch);
    ~AircraftLookup();
    AircraftLookup(const AircraftLookup&) = delete;
    AircraftLookup& operator=(const AircraftLookup&) = delete;

    bool enabled() const { return config_.enabled; }
    // What is known so far; queues the lookups still missing (non-blocking).
    AircraftDetails details(uint32_t icao, const std::string& callsign);
    std::string last_error() const;
    uint64_t version() const;
    uint32_t requests() const;

private:
    struct Job {
        bool route{false};
        uint32_t icao{0};
        std::string callsign;
    };
    template <typename T>
    struct Entry {
        LookupState state{LookupState::None};
        T value;
        double when{0};
    };
    void run();
    void queue_locked(const Job& job);
    static double now();

    LookupConfig config_;
    FetchFn fetch_;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<Job> jobs_;
    std::map<uint32_t, Entry<::adsb::AircraftInfo>> aircraft_;
    std::map<std::string, Entry<::adsb::RouteInfo>> routes_;
    std::string last_error_;
    uint64_t version_{0};
    uint32_t requests_{0};
    bool stop_{false};
    std::thread thread_;
};

// Callsigns adsbdb can resolve: 3-8 letters/digits (no spaces).
bool valid_callsign(const std::string& callsign);

} // namespace platform::adsb
