/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "sim_tools.h"

#include "sim_sources.h"

#include <algorithm>
#include <cmath>

namespace platform::sim {
namespace {

constexpr double kPi = 3.14159265358979323846;

double seconds_since(std::chrono::steady_clock::time_point t) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count();
}

// A carrier of `width_hz` at `center_hz`, `level_db` over the floor.
float carrier(double f, double center_hz, double width_hz, double level_db) {
    const double x = (f - center_hz) / width_hz;
    return static_cast<float>(level_db * std::exp(-x * x));
}

} // namespace

// ---------------------------------------------------------------- GPS
void SimGps::start(const gps::GpsConfig&) {
    std::lock_guard<std::mutex> lock(mutex_);
    running_ = true;
    started_ = std::chrono::steady_clock::now();
}

void SimGps::stop() {
    std::lock_guard<std::mutex> lock(mutex_);
    running_ = false;
}

gps::GpsStatus SimGps::status() const {
    std::lock_guard<std::mutex> lock(mutex_);
    gps::GpsStatus s;
    s.simulated = true;
    s.device = "sim";
    if (!running_) {
        return s;
    }
    const double t = seconds_since(started_);
    s.sentences = static_cast<uint32_t>(t * 4);
    s.fix_seq = static_cast<uint32_t>(t);
    s.fix.satellites_in_view = 14;
    if (t < 4) {
        s.state = gps::GpsState::Searching;
        return s;
    }
    // 2 km circle, one lap in 10 minutes (~75 km/h).
    const double a = (t - 4) / 600.0 * 2 * kPi;
    const double r_km = 1.0;
    s.state = gps::GpsState::Fixed;
    s.fix.valid = true;
    s.fix.quality = 1;
    s.fix.satellites = 9;
    s.fix.hdop = 0.9f;
    s.fix.latitude = kDemoLat + (r_km / 111.2) * std::sin(a);
    s.fix.longitude = kDemoLon + (r_km / (111.2 * std::cos(kDemoLat * kPi / 180))) * std::cos(a);
    s.fix.speed_kmh = 2 * kPi * r_km / 600.0 * 3600.0;
    s.fix.has_course = true;
    s.fix.course_deg = std::fmod(360.0 - a * 180.0 / kPi + 360.0, 360.0);
    s.fix.has_altitude = true;
    s.fix.altitude_m = 52;
    return s;
}

// ---------------------------------------------------------------- RTL scanner
void SimRtlScanner::run() {
    std::mt19937 rng(11);
    std::normal_distribution<float> noise(0.0f, 1.2f);
    const auto t0 = std::chrono::steady_clock::now();
    if (!wait_or_stop(600)) return;
    while (!stopping()) {
        ::scan::Spectrum s;
        s.start_hz = config_.start_hz;
        s.step_hz = config_.bin_hz;
        const std::size_t n = static_cast<std::size_t>((config_.stop_hz - config_.start_hz) / config_.bin_hz);
        s.db.resize(std::min<std::size_t>(n, 4000));
        const double t = seconds_since(t0);
        const double span = static_cast<double>(config_.stop_hz - config_.start_hz);
        const double c1 = config_.start_hz + span * 0.40;  // steady carrier
        const double c2 = config_.start_hz + span * 0.72;  // bursty
        const bool aprs = config_.start_hz <= 144800000 && config_.stop_hz >= 144800000;
        for (std::size_t i = 0; i < s.db.size(); ++i) {
            const double f = config_.start_hz + config_.bin_hz * (i + 0.5);
            float v = -42.0f + noise(rng);
            v += carrier(f, c1, span * 0.004 + config_.bin_hz, 22);
            if (std::fmod(t, 7.0) < 2.5) v += carrier(f, c2, span * 0.006 + config_.bin_hz, 30);
            if (aprs && std::fmod(t, 9.0) < 1.0) v += carrier(f, 144800000, 8000 + config_.bin_hz, 35);
            s.db[i] = v;
        }
        publish(std::move(s), 1000.0f);
        if (!wait_or_stop(1000)) return;
    }
}

// ---------------------------------------------------------------- CC1101
bool SimSubGhzRadio::begin(std::string&) {
    return true;
}

bool SimSubGhzRadio::measure(uint32_t f, float& dbm, std::string&) {
    std::normal_distribution<float> noise(0.0f, 1.5f);
    const double t = seconds_since(t0_);
    float v = -104.0f + noise(rng_);
    // Weather sensor on 433.92 every 6 s, car key on 433.42, LoRa-ish on 868.1.
    if (std::fmod(t, 6.0) < 0.8) v += carrier(f, 433920000, 60000, 48);
    if (std::fmod(t, 11.0) < 2.0) v += carrier(f, 433420000, 50000, 38);
    v += carrier(f, 868100000, 70000, 15);
    if (std::fmod(t, 5.0) < 1.5) v += carrier(f, 315000000, 60000, 40);
    dbm = v;
    return true;
}

void SimAdsb::run() {
    struct Plane {
        uint32_t icao;
        const char* callsign;
        double radius_km, period_s, phase, alt_ft;
        int category;  // TC 4 emitter category
        int squawk;
    };
    static const Plane kPlanes[] = {
        {0x4CA2B1, "RYR4KM", 28, 1300, 0.0, 36000, 3, 4651}, {0x3C6586, "DLH9AB", 45, 1900, 2.1, 38000, 3, 1000},
        {0x300123, "ITY1471", 12, 760, 4.0, 7500, 3, 2734},  {0x4B1902, "SWR27M", 60, 2800, 1.2, 34000, 5, 6612},
        {0x4400AA, "", 20, 1500, 5.3, 2500, 1, 7000},
    };
    std::mt19937 rng(11);
    std::uniform_int_distribution<int> noise(150, 900);
    const auto t0 = std::chrono::steady_clock::now();
    uint32_t tick = 0;
    while (wait_or_stop(250)) {
        const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::vector<uint16_t> mag;
        mag.reserve(20000);
        for (const auto& p : kPlanes) {
            const double a = p.phase + 2 * 3.14159265358979 * t / p.period_s;
            const double dlat = p.radius_km / 111.0 * std::cos(a);
            const double dlon = p.radius_km / (111.0 * std::cos(kDemoLat * 3.14159265358979 / 180)) * std::sin(a);
            ::adsb::Frame f;
            std::size_t bits = ::adsb::kLongBits;
            switch ((tick + p.icao) % 4) {
                case 0:
                    if (!p.callsign[0] || tick % 3 == 0) {
                        // Surveillance reply (DF5): squawk, address only through the parity.
                        f = ::adsb::encode_identity_reply(p.icao, p.squawk);
                        bits = ::adsb::kShortBits;
                        break;
                    }
                    f = ::adsb::encode_identification(p.icao, p.callsign, p.category);
                    break;
                case 1:
                case 2:
                    f = ::adsb::encode_position(p.icao, kDemoLat + dlat, kDemoLon + dlon, static_cast<int>(p.alt_ft),
                                                (tick + p.icao) % 4 == 2);
                    break;
                default: {
                    const double speed = p.radius_km * 2 * 3.14159265358979 / p.period_s * 1943.8;  // km/s -> kt
                    const double heading = std::fmod(std::atan2(std::cos(a), -std::sin(a)) * 180 / 3.14159265358979 + 360, 360);
                    f = ::adsb::encode_velocity(p.icao, std::min(speed, 480.0), heading, p.alt_ft < 8000 ? -768 : 0);
                }
            }
            for (int k = 0; k < 400; ++k) mag.push_back(static_cast<uint16_t>(noise(rng)));
            ::adsb::frame_to_magnitude(f, bits, 12000, 600, mag);
        }
        for (int k = 0; k < 400; ++k) mag.push_back(static_cast<uint16_t>(noise(rng)));
        process(mag.data(), mag.size());
        ++tick;
    }
}

adsb::FetchFn sim_lookup_fetch() {
    return [](const std::string& url, std::string& body, std::string&) {
        struct Canned {
            const char* key;
            const char* json;
        };
        static const Canned kAnswers[] = {
            {"/aircraft/4CA2B1", R"({"response":{"aircraft":{"type":"737-800","icao_type":"B738","manufacturer":"Boeing","registration":"EI-SIM","registered_owner_country_name":"Ireland","registered_owner":"Demo Air"}}})"},
            {"/aircraft/3C6586", R"({"response":{"aircraft":{"type":"A320-214","icao_type":"A320","manufacturer":"Airbus","registration":"D-ASIM","registered_owner_country_name":"Germany","registered_owner":"Demo Lines"}}})"},
            {"/aircraft/300123", R"({"response":{"aircraft":{"type":"A220-100","icao_type":"BCS1","manufacturer":"Airbus","registration":"EI-SMA","registered_owner_country_name":"Italy","registered_owner":"Demo Italia"}}})"},
            {"/aircraft/4B1902", R"({"response":{"aircraft":{"type":"A330-300","icao_type":"A333","manufacturer":"Airbus","registration":"HB-SIM","registered_owner_country_name":"Switzerland","registered_owner":"Demo Swiss"}}})"},
            {"/callsign/RYR4KM", R"({"response":{"flightroute":{"airline":{"name":"Demo Air"},"origin":{"iata_code":"PSA","icao_code":"LIRP","name":"Pisa International Airport","municipality":"Pisa","country_iso_name":"IT","latitude":43.6839,"longitude":10.3927},"destination":{"iata_code":"BRI","icao_code":"LIBD","name":"Bari Karol Wojtyla Airport","municipality":"Bari","country_iso_name":"IT","latitude":41.1389,"longitude":16.7606}}}})"},
            {"/callsign/DLH9AB", R"({"response":{"flightroute":{"airline":{"name":"Demo Lines"},"origin":{"iata_code":"FRA","icao_code":"EDDF","name":"Frankfurt am Main Airport","municipality":"Frankfurt am Main","country_iso_name":"DE","latitude":50.0333,"longitude":8.5706},"destination":{"iata_code":"FCO","icao_code":"LIRF","name":"Leonardo da Vinci-Fiumicino Airport","municipality":"Rome","country_iso_name":"IT","latitude":41.8045,"longitude":12.2508}}}})"},
            {"/callsign/SWR27M", R"({"response":{"flightroute":{"airline":{"name":"Demo Swiss"},"origin":{"iata_code":"ZRH","icao_code":"LSZH","name":"Zurich Airport","municipality":"Zurich","country_iso_name":"CH","latitude":47.4647,"longitude":8.5492},"destination":{"iata_code":"ATH","icao_code":"LGAV","name":"Athens International Airport","municipality":"Athens","country_iso_name":"GR","latitude":37.9364,"longitude":23.9445}}}})"},
        };
        for (const auto& a : kAnswers) {
            const std::string key = a.key;
            if (url.size() >= key.size() && url.compare(url.size() - key.size(), key.size(), key) == 0) {
                body = a.json;
                return true;
            }
        }
        body = url.find("/callsign/") != std::string::npos ? R"({"response":"unknown callsign"})"
                                                            : R"({"response":"unknown aircraft"})";
        return true;
    };
}

} // namespace platform::sim
