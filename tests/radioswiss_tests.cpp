/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Host unit tests for the RadioSwiss modules: NMEA (GNSS), SmartBeaconing and
 * tracker position, LoRa digipeater, rtl_power parsing / sweep assembly,
 * spectrum peaks, CC1101 register math, sysfs hardware detection.
 *
 * Reference values: NMEA RMC/GGA examples published with their checksums
 * (*6A / *47, the classic gpsd / NMEA reference sentences); CC1101 FREQ words
 * from the TI SmartRF settings (433.92 MHz = 0x10B071, 868.0 MHz = 0x216276);
 * RSSI conversion from the CC1101 datasheet section 17.3.
 */

#include "adsb/modes.h"
#include "aprs_parse.h"
#include "ax25.h"
#include "hw_detect.h"
#include "igate.h"
#include "igate_core.h"
#include "nmea.h"
#include "session_store.h"
#include "settings.h"
#include "spectrum.h"
#include "tracker.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>
#include <vector>

namespace {

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                                  \
    do {                                                                             \
        ++g_checks;                                                                  \
        if (!(cond)) {                                                               \
            ++g_failures;                                                            \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);     \
        }                                                                            \
    } while (0)

#define CHECK_EQ(a, b)                                                               \
    do {                                                                             \
        ++g_checks;                                                                  \
        const auto va = (a);                                                         \
        const auto vb = (b);                                                         \
        if (!(va == vb)) {                                                           \
            ++g_failures;                                                            \
            std::fprintf(stderr, "FAIL %s:%d: %s == %s\n", __FILE__, __LINE__, #a, #b); \
        }                                                                            \
    } while (0)

#define CHECK_NEAR(a, b, eps) CHECK(std::fabs(static_cast<double>(a) - static_cast<double>(b)) <= (eps))

std::string str(const std::string& s) { return s; }

// ---------------------------------------------------------------- NMEA
void test_nmea() {
    CHECK(gps::nmea_checksum_ok("$GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W*6A"));
    CHECK(gps::nmea_checksum_ok("$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47\r\n"));
    CHECK(!gps::nmea_checksum_ok("$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*48"));
    CHECK(!gps::nmea_checksum_ok("$GPGGA,123519"));
    CHECK(gps::nmea_checksum_ok("$GPGGA,123519", true));
    CHECK(!gps::nmea_checksum_ok("garbage*00"));

    double d = 0;
    CHECK(gps::nmea_coordinate("4807.038", "N", d));
    CHECK_NEAR(d, 48.1173, 1e-6);
    CHECK(gps::nmea_coordinate("01131.000", "W", d));
    CHECK_NEAR(d, -11.516666667, 1e-6);
    CHECK(!gps::nmea_coordinate("4860.000", "N", d));  // 60 minutes
    CHECK(!gps::nmea_coordinate("", "N", d));
    CHECK(!gps::nmea_coordinate("4807.038", "X", d));

    gps::Parser p;
    CHECK(p.feed("$GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W*6A"));
    CHECK(p.fix().valid);
    CHECK_NEAR(p.fix().latitude, 48.1173, 1e-6);
    CHECK_NEAR(p.fix().longitude, 11.516666667, 1e-6);
    CHECK_NEAR(p.fix().speed_kmh, 22.4 * 1.852, 1e-6);
    CHECK_NEAR(p.fix().course_deg, 84.4, 1e-9);
    CHECK(p.fix().has_course);
    CHECK_EQ(p.fix().year, 1994);
    CHECK_EQ(p.fix().month, 3);
    CHECK_EQ(p.fix().day, 23);
    CHECK_EQ(p.fix().hour, 12);
    CHECK_EQ(p.fix().minute, 35);
    CHECK(p.feed("$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47"));
    CHECK_EQ(p.fix().satellites, 8);
    CHECK_EQ(p.fix().quality, 1);
    CHECK(p.fix().has_altitude);
    CHECK_NEAR(p.fix().altitude_m, 545.4, 1e-9);
    CHECK_NEAR(p.fix().hdop, 0.9, 1e-6);

    // ATGM336H style (GN talker, NMEA 4.1 extra fields), Cagliari.
    gps::Parser q;
    CHECK(q.feed("$GNRMC,101530.000,A,3913.4280,N,00907.3020,E,0.00,0.00,031226,,,A,V*01"));
    CHECK(q.feed("$GNGGA,101530.000,3913.4280,N,00907.3020,E,1,09,1.1,12.5,M,0.0,M,,*42"));
    CHECK(q.fix().valid);
    CHECK_NEAR(q.fix().latitude, 39.2238, 1e-6);
    CHECK_NEAR(q.fix().longitude, 9.1217, 1e-6);
    CHECK_EQ(q.fix().year, 2026);
    CHECK_EQ(q.fix().satellites, 9);
    CHECK(q.feed("$GPGSV,3,1,10,01,40,083,46,02,17,308,41,12,07,344,39,14,22,228,45*7D"));
    CHECK(q.feed("$BDGSV,1,1,03,01,40,083,46,02,17,308,41,03,07,344,39*50"));
    CHECK_EQ(q.fix().satellites_in_view, 13);
    // Fix lost.
    CHECK(q.feed("$GNRMC,101531.000,V,,,,,,,031226,,,N,V*2A"));
    CHECK(q.fix().valid);  // GGA still says fixed until the next GGA
    CHECK(q.feed("$GNGGA,101530.000,3913.4280,N,00907.3020,E,1,09,1.1,12.5,M,0.0,M,,*42"));
    CHECK_EQ(q.sentences(), 6u);
    CHECK(!q.feed("$GNGGA,101530.000,3913.4280,N,00907.3020,E,1,09,1.1,12.5,M,0.0,M,,*43"));
    CHECK_EQ(q.errors(), 1u);
}

// ---------------------------------------------------------------- tracker
void test_tracker() {
    igate::SmartBeaconParams p;  // 90 km/h 60 s, 5 km/h 1800 s, 28 deg + 255/mph, 30 s
    CHECK_EQ(igate::smart_beacon_rate_s(p, 0), 1800);
    CHECK_EQ(igate::smart_beacon_rate_s(p, 4.9), 1800);
    CHECK_EQ(igate::smart_beacon_rate_s(p, 90), 60);
    CHECK_EQ(igate::smart_beacon_rate_s(p, 130), 60);
    CHECK_EQ(igate::smart_beacon_rate_s(p, 45), 120);
    CHECK_EQ(igate::smart_beacon_rate_s(p, 5), 1080);
    CHECK_NEAR(igate::smart_beacon_turn_threshold(p, 50), 28 + 255 / (50 / 1.609344), 1e-9);
    CHECK_NEAR(igate::heading_change(350, 10), 20, 1e-9);
    CHECK_NEAR(igate::heading_change(10, 350), 20, 1e-9);
    CHECK_NEAR(igate::heading_change(0, 180), 180, 1e-9);

    CHECK(igate::smart_beacon_due(p, -1, 0, false, 0, 0));          // first beacon
    CHECK(!igate::smart_beacon_due(p, 100, 45, true, 90, 90));      // 120 s at 45 km/h
    CHECK(igate::smart_beacon_due(p, 121, 45, true, 90, 90));
    CHECK(igate::smart_beacon_due(p, 40, 50, true, 90, 40));        // 50 deg turn > 36.2
    CHECK(!igate::smart_beacon_due(p, 40, 50, true, 90, 60));       // 30 deg < 36.2
    CHECK(!igate::smart_beacon_due(p, 20, 50, true, 90, 0));        // turn_time not elapsed
    CHECK(!igate::smart_beacon_due(p, 40, 3, true, 90, 0));         // parked: no corner pegging

    CHECK_EQ(igate::tracker_position(39.2238, 9.1217, '/', '>', "Test", true, 90, 50, true, 100),
             str("!3913.43N/00907.30E>090/027/A=000328Test"));
    CHECK_EQ(igate::tracker_position(39.2238, 9.1217, '/', '>', "", true, 0, 1.852, false, 0),
             str("!3913.43N/00907.30E>360/001"));
    CHECK_EQ(igate::tracker_position(39.2238, 9.1217, '/', '-', "QTH", false, 0, 0, false, 0),
             str("!3913.43N/00907.30E-QTH"));
    // The course/speed extension decodes back with the APRS parser.
    aprs::Packet pk;
    pk.source = "IS0XYZ-9";
    pk.destination = "APZRSW";
    pk.info = igate::tracker_position(39.2238, 9.1217, '/', '>', "x", true, 225, 92.6, false, 0);
    const auto dec = aprs::decode(pk);
    CHECK(dec.has_position);
    CHECK_EQ(dec.course, 225);
    CHECK(std::abs(dec.speed_kmh - 93) <= 1);
}

// ---------------------------------------------------------------- digipeater
void test_digipeater() {
    aprs::Packet in, out;
    aprs::parse_tnc2("IS0ABC-7>APLRT1,WIDE1-1:!3913.43N/00907.30E>x", in);
    CHECK(aprs::digipeat_copy(in, "IS0XYZ-10", out));
    CHECK_EQ(aprs::to_tnc2(out), str("IS0ABC-7>APLRT1,IS0XYZ-10*:!3913.43N/00907.30E>x"));

    aprs::parse_tnc2("IS0ABC-7>APLRT1,WIDE1-1,WIDE2-1:!x", in);
    CHECK(aprs::digipeat_copy(in, "IS0XYZ-10", out));
    CHECK_EQ(aprs::to_tnc2(out), str("IS0ABC-7>APLRT1,IS0XYZ-10*,WIDE2-1:!x"));

    aprs::parse_tnc2("IS0ABC-7>APLRT1,IS0XYZ-10:!x", in);  // direct via our call
    CHECK(aprs::digipeat_copy(in, "IS0XYZ-10", out));
    CHECK_EQ(aprs::to_tnc2(out), str("IS0ABC-7>APLRT1,IS0XYZ-10*:!x"));

    aprs::parse_tnc2("IS0ABC-7>APLRT1,IS0DIG*,WIDE1-1:!x", in);  // fill-in after a used hop
    CHECK(aprs::digipeat_copy(in, "IS0XYZ-10", out));
    CHECK_EQ(aprs::to_tnc2(out), str("IS0ABC-7>APLRT1,IS0DIG*,IS0XYZ-10*:!x"));

    aprs::parse_tnc2("IS0ABC-7>APLRT1,IS0XYZ-10*:!x", in);  // already ours
    CHECK(!aprs::digipeat_copy(in, "IS0XYZ-10", out));
    aprs::parse_tnc2("IS0ABC-7>APLRT1,WIDE2-2:!x", in);     // not a fill-in hop
    CHECK(!aprs::digipeat_copy(in, "IS0XYZ-10", out));
    aprs::parse_tnc2("IS0ABC-7>APLRT1:!x", in);             // no path
    CHECK(!aprs::digipeat_copy(in, "IS0XYZ-10", out));
    aprs::parse_tnc2("IS0XYZ-10>APZRSW,WIDE1-1:!x", in);    // own packet
    CHECK(!aprs::digipeat_copy(in, "IS0XYZ-10", out));
    aprs::parse_tnc2("IS0ABC-7>APLRT1,TCPIP*,WIDE1-1:!x", in);
    CHECK(!aprs::digipeat_copy(in, "IS0XYZ-10", out));
    aprs::parse_tnc2("IS0ABC-7>APLRT1,WIDE1*:!x", in);      // all hops used
    CHECK(!aprs::digipeat_copy(in, "IS0XYZ-10", out));
}

struct Harness {
    igate::Core core;
    std::vector<std::string> is_lines;
    std::vector<std::vector<uint8_t>> lora_tx;
    bool is_ready = true;
    bool lora_ready = true;
    std::chrono::steady_clock::time_point now = std::chrono::steady_clock::time_point{} + std::chrono::hours(10);
    std::chrono::system_clock::time_point wall = std::chrono::system_clock::now();

    explicit Harness(igate::Settings s) : core(s) {
        core.set_aprsis([this](const std::string& l) { is_lines.push_back(l); return true; },
                        [this] { return is_ready; });
        core.set_lora([this](const std::vector<uint8_t>& p) { lora_tx.push_back(p); return true; },
                      [this] { return lora_ready; });
    }
    void advance(int seconds) {
        now += std::chrono::seconds(seconds);
        wall += std::chrono::seconds(seconds);
    }
    void lora(const char* tnc2) {
        aprs::Packet p;
        aprs::parse_tnc2(tnc2, p);
        core.on_lora_payload(aprs::lora_aprs_encode(p), -100, 5, false, now, wall);
    }
    void run(int seconds) {
        for (int i = 0; i < seconds; ++i) {
            advance(1);
            core.tick(now, wall);
        }
    }
};

igate::Settings station() {
    igate::Settings s;
    s.callsign = "IS0XYZ-10";
    s.position_set = true;
    s.latitude = 39.2238;
    s.longitude = 9.1217;
    s.is_beacon_minutes = 0;
    s.lora_beacon_minutes = 0;
    return s;
}

std::string lora_text(const std::vector<uint8_t>& payload) {
    aprs::Packet p;
    if (!aprs::lora_aprs_decode(payload, p)) return "?";
    return aprs::to_tnc2(p);
}

void test_core_digipeater() {
    auto s = station();
    s.lora_digipeater = true;
    s.lora_gate = false;
    Harness h(s);
    h.lora("IS0ABC-7>APLRT1,WIDE1-1:!3913.43N/00907.30E>x");
    CHECK_EQ(h.lora_tx.size(), std::size_t{1});
    CHECK_EQ(lora_text(h.lora_tx[0]), str("IS0ABC-7>APLRT1,IS0XYZ-10*:!3913.43N/00907.30E>x"));
    CHECK(h.core.log().front().digipeated);
    CHECK_EQ(h.core.stats().digipeated, 1u);
    // Same packet again within 30 s (heard from another digi): not repeated.
    h.advance(5);
    h.lora("IS0ABC-7>APLRT1,WIDE1-1:!3913.43N/00907.30E>x");
    CHECK_EQ(h.lora_tx.size(), std::size_t{1});
    // Our own digipeated copy heard back: not repeated.
    h.lora("IS0ABC-7>APLRT1,IS0XYZ-10*:!3913.43N/00907.30E>x");
    CHECK_EQ(h.lora_tx.size(), std::size_t{1});
    // Digipeater off.
    s.lora_digipeater = false;
    h.core.set_settings(s, h.now);
    h.advance(60);
    h.lora("IS0DEF-7>APLRT1,WIDE1-1:>status");
    CHECK_EQ(h.lora_tx.size(), std::size_t{1});
    // Callsign not set: never transmits.
    s.lora_digipeater = true;
    s.callsign = "N0CALL";
    h.core.set_settings(s, h.now);
    h.lora("IS0GHI-7>APLRT1,WIDE1-1:>status");
    CHECK_EQ(h.lora_tx.size(), std::size_t{1});
}

void test_core_gps_position() {
    auto s = station();
    s.position_source = igate::PositionSource::Gps;
    s.is_beacon_minutes = 30;
    Harness h(s);
    // No fix yet: falls back to the fixed position.
    CHECK(h.core.own_position().valid);
    CHECK(!h.core.own_position().from_gps);
    igate::LivePosition live;
    live.valid = true;
    live.latitude = 40.0;
    live.longitude = 9.5;
    h.core.set_live_position(live, h.now);
    CHECK(h.core.own_position().from_gps);
    CHECK_NEAR(h.core.own_position().latitude, 40.0, 1e-9);
    h.run(25);  // first beacon 20 s after APRS-IS ready
    CHECK_EQ(h.is_lines.size(), std::size_t{1});
    CHECK_EQ(h.is_lines[0], str("IS0XYZ-10>APZRSW,TCPIP*:!4000.00NR00930.00E&RadioSwiss CardputerZero"));
    // Station distances use the GPS position.
    h.core.on_aprsis_line("IS0ABC>APRS,TCPIP*,qAC,T2X:!4000.00N/00930.00E-home", h.now, h.wall);
    CHECK(!h.core.stations().empty());
    CHECK_NEAR(h.core.stations().front().distance_km, 0.0, 0.01);
    // Fixed source ignores the GPS.
    s.position_source = igate::PositionSource::Fixed;
    h.core.set_settings(s, h.now);
    CHECK(!h.core.own_position().from_gps);
    CHECK(h.core.stations().front().distance_km > 80);
}

void test_core_smart_beacon() {
    auto s = station();
    s.position_source = igate::PositionSource::Gps;
    s.smart_beacon = true;
    s.is_beacon_minutes = 30;
    s.lora_beacon_minutes = 30;
    s.symbol_table = '/';
    s.symbol_code = '>';
    s.comment = "";
    Harness h(s);
    igate::LivePosition live;
    live.valid = true;
    live.latitude = 39.2238;
    live.longitude = 9.1217;
    live.speed_kmh = 92.6;  // 50 kn
    live.course_deg = 90;
    live.has_course = true;
    h.core.set_live_position(live, h.now);
    CHECK(h.core.smart_beacon_active());
    CHECK_EQ(h.core.seconds_to_is_beacon(h.now), -1);
    h.run(1);
    CHECK_EQ(h.is_lines.size(), std::size_t{1});  // first smart beacon immediately
    CHECK_EQ(h.lora_tx.size(), std::size_t{1});
    CHECK_EQ(h.is_lines[0], str("IS0XYZ-10>APZRSW,TCPIP*:!3913.43N/00907.30E>090/050"));
    h.run(50);
    CHECK_EQ(h.is_lines.size(), std::size_t{1});
    h.run(15);  // 60 s at fast speed
    CHECK_EQ(h.is_lines.size(), std::size_t{2});
    // Sharp turn after 30 s.
    h.run(35);
    live.course_deg = 180;
    h.core.set_live_position(live, h.now);
    h.run(1);
    CHECK_EQ(h.is_lines.size(), std::size_t{3});
    // Parked: slow rate (30 min).
    live.speed_kmh = 0;
    h.core.set_live_position(live, h.now);
    h.run(600);
    CHECK_EQ(h.is_lines.size(), std::size_t{3});
    CHECK_EQ(h.core.stats().smart_beacons, 3u);
    // Fix lost: back to the fixed schedule.
    live.valid = false;
    h.core.set_live_position(live, h.now);
    CHECK(!h.core.smart_beacon_active());
}

// ---------------------------------------------------------------- spectrum
void test_rtl_power() {
    scan::RtlPowerLine l;
    CHECK(scan::parse_rtl_power_line("2026-12-03, 10:15:02, 144000000, 145000000, 250000.00, 12, -31.5, -30.0, -12.25, -29.0",
                                     l));
    CHECK_EQ(l.hz_low, 144000000ull);
    CHECK_EQ(l.hz_high, 145000000ull);
    CHECK_NEAR(l.hz_step, 250000.0, 1e-9);
    CHECK_EQ(l.samples, 12u);
    CHECK_EQ(l.db.size(), std::size_t{4});
    CHECK_NEAR(l.db[2], -12.25, 1e-6);
    {
        // Row as printed by rtl_power on the device: inflated first bins, real signal at bin 20.
        std::string row = "2026-12-03, 15:23:47, 144001465, 145998535, 4882.81, 3152, -10.61, -20.88, -25.62";
        for (int i = 3; i < 40; ++i) row += i == 20 ? ", -12.0" : ", -27.3";
        scan::RtlPowerLine e;
        CHECK(scan::parse_rtl_power_line(row, e));
        CHECK_EQ(e.db.size(), std::size_t{40});
        CHECK_NEAR(e.db[0], -27.3, 1e-4);
        CHECK_NEAR(e.db[1], -27.3, 1e-4);
        CHECK_NEAR(e.db[2], -27.3, 1e-4);
        CHECK_NEAR(e.db[20], -12.0, 1e-4);
    }
    CHECK(!scan::parse_rtl_power_line("Found 1 device(s):", l));
    CHECK(!scan::parse_rtl_power_line("2026-12-03, 10:15:02, 145000000, 144000000, 1, 1, -3", l));

    scan::SweepAssembler a;
    a.set_range(144000000, 146000000);
    scan::RtlPowerLine h1, h2, h3;
    scan::parse_rtl_power_line("2026-12-03, 10:15:02, 144000000, 145000000, 250000.00, 12, -31, -30, -12, -29", h1);
    scan::parse_rtl_power_line("2026-12-03, 10:15:02, 145000000, 146000000, 250000.00, 12, -40, -41, -42, -5", h2);
    CHECK(!a.feed(h1));
    CHECK(a.feed(h2));  // reaches the end of the range
    const auto& s = a.spectrum();
    CHECK_EQ(s.db.size(), std::size_t{8});
    CHECK_EQ(s.start_hz, 144000000ull);
    CHECK_EQ(s.stop_hz(), 146000000ull);
    CHECK_EQ(s.sequence, 1ull);
    CHECK_EQ(s.bin_hz(2), 144625000ull);
    // Next sweep, new timestamp.
    scan::parse_rtl_power_line("2026-12-03, 10:15:03, 144000000, 145000000, 250000.00, 12, -1, -2, -3, -4", h3);
    CHECK(!a.feed(h3));
    CHECK_EQ(a.spectrum().sequence, 1ull);

    const auto peaks = scan::find_peaks(s, 10.0f, 100000.0, 4);
    CHECK_EQ(peaks.size(), std::size_t{2});
    CHECK_EQ(peaks[0].freq_hz, 145875000ull);  // -5 dB
    CHECK_EQ(peaks[1].freq_hz, 144625000ull);  // -12 dB
    CHECK_NEAR(scan::noise_floor(s.db), -30.0, 1e-6);

    const auto r = scan::resample_max({1, 5, 2, 8, 3, 0}, 3);
    CHECK_EQ(r.size(), std::size_t{3});
    CHECK_NEAR(r[0], 5, 1e-6);
    CHECK_NEAR(r[1], 8, 1e-6);
    CHECK_NEAR(r[2], 3, 1e-6);
    const auto up = scan::resample_max({1, 2}, 4);
    CHECK_NEAR(up[0], 1, 1e-6);
    CHECK_NEAR(up[3], 2, 1e-6);

    const auto args = scan::rtl_power_args("rtl_power", 144000000, 146000000, 5000, 297, 2, 0, 1);
    CHECK_EQ(args[2], str("144000000:146000000:5000"));
    CHECK_EQ(args.back(), str("-"));
    bool has_gain = false;
    for (std::size_t i = 0; i + 1 < args.size(); ++i) {
        if (args[i] == "-g") has_gain = args[i + 1] == "29.7";
    }
    CHECK(has_gain);
    bool has_crop = false;
    for (std::size_t i = 0; i + 1 < args.size(); ++i) {
        if (args[i] == "-c") has_crop = args[i + 1] == "20%";
    }
    CHECK(has_crop);

    std::size_t n = 0;
    const auto* pr = scan::rtl_presets(n);
    CHECK(n >= 6);
    for (std::size_t i = 0; i < n; ++i) {
        CHECK(pr[i].start_hz < pr[i].stop_hz);
        CHECK(pr[i].start_hz >= 24000000 && pr[i].stop_hz <= 1766000000ull);
    }
    const auto* sp = scan::subghz_presets(n);
    for (std::size_t i = 0; i < n; ++i) {
        CHECK(scan::cc1101_in_band(static_cast<uint32_t>(sp[i].start_hz)));
        CHECK(scan::cc1101_in_band(static_cast<uint32_t>(sp[i].stop_hz)));
    }
    const auto* cf = scan::subghz_common_frequencies(n);
    for (std::size_t i = 0; i < n; ++i) CHECK(scan::cc1101_in_band(cf[i]));
}

void test_cc1101_math() {
    CHECK_EQ(scan::cc1101_freq_word(433920000), 0x10B071u);
    CHECK_EQ(scan::cc1101_freq_word(868000000), 0x216276u);
    CHECK_EQ(scan::cc1101_freq_word(315000000), 0x0C1D8Au);
    CHECK(std::abs(static_cast<long>(scan::cc1101_freq_from_word(0x10B071)) - 433920000L) < 400);
    CHECK_NEAR(scan::cc1101_rssi_dbm(0x00), -74.0, 1e-6);
    CHECK_NEAR(scan::cc1101_rssi_dbm(0x7F), -10.5, 1e-6);
    CHECK_NEAR(scan::cc1101_rssi_dbm(0x80), -138.0, 1e-6);
    CHECK_NEAR(scan::cc1101_rssi_dbm(0xE6), -87.0, 1e-6);  // -26/2 - 74
    CHECK(scan::cc1101_in_band(433920000));
    CHECK(!scan::cc1101_in_band(144800000));
    CHECK(!scan::cc1101_in_band(500000000));
    CHECK_EQ(scan::cap_cc1101_rf_path(315000000), 0);
    CHECK_EQ(scan::cap_cc1101_rf_path(433920000), 1);
    CHECK_EQ(scan::cap_cc1101_rf_path(868300000), 2);
}

// ---------------------------------------------------------------- hardware
void write_file(const std::filesystem::path& p, const std::string& text) {
    std::filesystem::create_directories(p.parent_path());
    std::ofstream(p) << text;
}

void test_hw_detect() {
    const auto root = std::filesystem::temp_directory_path() / ("radioswiss_hw_" + std::to_string(::getpid()));
    std::filesystem::remove_all(root);
    write_file(root / "usb/usb1/idVendor", "1d6b\n");
    write_file(root / "usb/usb1/idProduct", "0002\n");
    write_file(root / "usb/1-1/idVendor", "0bda\n");
    write_file(root / "usb/1-1/idProduct", "2838\n");
    write_file(root / "usb/1-1/manufacturer", "Realtek\n");
    write_file(root / "usb/1-1/product", "RTL2838UHIDIR\n");
    write_file(root / "usb/1-1:1.0/idVendor", "0bda\n");  // interface entry: skipped
    std::filesystem::create_directories(root / "usb/1-2");   // no ids: skipped
    const auto devs = hw::scan_usb((root / "usb").string());
    CHECK_EQ(devs.size(), std::size_t{2});
    hw::UsbDevice sdr;
    CHECK(hw::find_rtlsdr(devs, sdr));
    CHECK_EQ(sdr.sysfs_name, str("1-1"));
    CHECK_EQ(sdr.product_name, str("RTL2838UHIDIR"));
    CHECK(hw::is_rtlsdr(0x0bda, 0x2832));
    CHECK(!hw::is_rtlsdr(0x1d6b, 0x0002));
    CHECK(hw::scan_usb((root / "missing").string()).empty());

    write_file(root / "route",
               "Iface\tDestination\tGateway \tFlags\tRefCnt\tUse\tMetric\tMask\t\tMTU\tWindow\tIRTT\n"
               "wlan0\t0001A8C0\t00000000\t0001\t0\t0\t600\t00FFFFFF\t0\t0\t0\n"
               "wlan0\t00000000\t0101A8C0\t0003\t0\t0\t600\t00000000\t0\t0\t0\n");
    CHECK_EQ(hw::default_route_interface((root / "route").string()), str("wlan0"));
    write_file(root / "route2", "Iface\tDestination\n eth0\t0001A8C0\t00000000\t0001\n");
    CHECK_EQ(hw::default_route_interface((root / "route2").string()), str(""));

    hw::CapType t;
    CHECK(hw::parse_cap_type("auto", t) && t == hw::CapType::Unknown);
    CHECK(hw::parse_cap_type("cc1101", t) && t == hw::CapType::Cc1101);
    CHECK(hw::parse_cap_type("lora1262", t) && t == hw::CapType::Lora1262);
    CHECK(!hw::parse_cap_type("bogus", t));
    CHECK_EQ(str(hw::cap_type_key(hw::CapType::Cc1101)), str("cc1101"));
    std::filesystem::remove_all(root);
}

void test_emergency_alert() {
    ::adsb::Aircraft a;
    // No emergency: empty string
    CHECK(::adsb::emergency_alert(a).empty());
    // Squawk-based emergencies
    a.has_squawk = true;
    a.squawk = 7700;
    CHECK_EQ(str(::adsb::emergency_alert(a)), str("EMERGENCY 000000 squawk 7700 (general emergency)"));
    a.squawk = 7600;
    CHECK_EQ(str(::adsb::emergency_alert(a)), str("EMERGENCY 000000 squawk 7600 (communication failure)"));
    a.squawk = 7500;
    CHECK_EQ(str(::adsb::emergency_alert(a)), str("EMERGENCY 000000 squawk 7500 (hijack)"));
    // Non-emergency squawk
    a.squawk = 1200;
    CHECK(::adsb::emergency_alert(a).empty());
    // Emergency status TC 28 with callsign
    a.has_squawk = false;
    a.emergency = 3;  // minimum fuel
    a.callsign = "IBE1234";
    CHECK_EQ(str(::adsb::emergency_alert(a)), str("EMERGENCY IBE1234 (Minimum fuel)"));
    // Squawk wins when both present
    a.has_squawk = true;
    a.squawk = 7700;
    CHECK_EQ(str(::adsb::emergency_alert(a)), str("EMERGENCY IBE1234 squawk 7700 (general emergency)"));
}

void test_session_persistence() {
    const auto path = std::filesystem::temp_directory_path() / "radioswiss_session_test.jsonl";
    std::error_code ec;
    std::filesystem::remove(path, ec);
    std::deque<igate::PacketRecord> log;
    std::vector<igate::Station> stations;
    // Missing file: load fails cleanly.
    CHECK(!igate::load_session(path.string(), log, stations));

    // Populate a session from LoRa packets.
    Harness h(station());
    h.lora("IS0ABC-7>APLRT1,WIDE1-1:!3913.43N/00907.30E>car");
    h.lora("IS0DEF-9>APLRT1,WIDE1-1:>status text");
    CHECK(igate::save_session(path.string(), h.core.log(), h.core.stations()));

    log.clear();
    stations.clear();
    CHECK(igate::load_session(path.string(), log, stations));
    CHECK_EQ(log.size(), std::size_t{2});
    CHECK(!stations.empty());

    // Round-trip into a fresh core recovers the log and heard list.
    igate::Core restored;
    const std::size_t n = restored.restore_session(log, stations);
    CHECK_EQ(n, log.size() + stations.size());
    CHECK_EQ(restored.log().size(), log.size());
    CHECK_EQ(restored.stations().size(), stations.size());
    CHECK(restored.log().front().seq >= restored.log().back().seq);

    // Corrupted lines are skipped, valid ones survive.
    {
        std::ofstream out(path, std::ios::binary | std::ios::app);
        out << "this is not json\n";
        out << "{\"t\":\"log\",\"seq\":99999}\n";
    }
    log.clear();
    stations.clear();
    CHECK(igate::load_session(path.string(), log, stations));
    CHECK_EQ(log.size(), std::size_t{2});

    std::filesystem::remove(path, ec);
}

} // namespace

int main() {
    test_session_persistence();
    test_emergency_alert();
    test_nmea();
    test_tracker();
    test_digipeater();
    test_core_digipeater();
    test_core_gps_position();
    test_core_smart_beacon();
    test_rtl_power();
    test_cc1101_math();
    test_hw_detect();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
