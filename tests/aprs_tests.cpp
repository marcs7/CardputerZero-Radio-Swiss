/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Host unit tests: AX.25/KISS, APRS decoding (against aprslib reference vectors),
 * IGate rules, LoRa-APRS framing, settings parsing and the iGate core logic.
 */

#include "aprs_parse.h"
#include "aprslib_vectors.h"
#include "ax25.h"
#include "igate.h"
#include "igate_core.h"
#include "settings.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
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

std::string str(const std::string& s) { return s; }

std::string trim(const std::string& s) {
    std::size_t a = 0, b = s.size();
    while (a < b && s[a] == ' ') ++a;
    while (b > a && s[b - 1] == ' ') --b;
    return s.substr(a, b - a);
}

void test_aprslib_vectors() {
    for (const auto& v : kAprslibVectors) {
        aprs::Packet p;
        CHECK(aprs::parse_tnc2(v.tnc2, p));
        const auto d = aprs::decode(p);
        const bool ok_pos = d.has_position == v.has_pos;
        CHECK(ok_pos);
        if (!ok_pos) {
            std::fprintf(stderr, "  packet: %s\n", v.tnc2);
            continue;
        }
        if (v.has_pos) {
            const bool close = std::fabs(d.latitude - v.lat) < 1e-4 && std::fabs(d.longitude - v.lon) < 1e-4;
            CHECK(close);
            CHECK_EQ(d.symbol_table, v.table);
            CHECK_EQ(d.symbol_code, v.code);
            CHECK_EQ(d.course, v.course);
            const bool speed_ok = (v.speed_kmh < 0 && d.speed_kmh < 0) || std::abs(d.speed_kmh - v.speed_kmh) <= 1;
            CHECK(speed_ok);
            if (!close || !speed_ok || d.course != v.course) {
                std::fprintf(stderr, "  packet: %s -> %.6f %.6f c%d s%d (want %.6f %.6f c%d s%d)\n", v.tnc2,
                             d.latitude, d.longitude, d.course, d.speed_kmh, v.lat, v.lon, v.course, v.speed_kmh);
            }
        }
        if (v.name[0]) CHECK_EQ(d.name, trim(v.name));
        if (v.addressee[0]) CHECK_EQ(d.addressee, str(v.addressee));
        if (std::strcmp(v.format, "message") == 0) CHECK_EQ(d.text.substr(0, d.text.find('{')), str(v.text));
        if (std::strcmp(v.format, "status") == 0) CHECK_EQ(d.text, str(v.text));
    }
}

void test_passcodes() {
    for (const auto& v : kPasscodeVectors) {
        CHECK_EQ(aprs::aprsis_passcode(v.call), v.passcode);
    }
    CHECK_EQ(aprs::aprsis_login("IS0ABC-10", 18611, "RadioSwiss", "0.1.0", "m/25"),
             str("user IS0ABC-10 pass 18611 vers RadioSwiss 0.1.0 filter m/25"));
    CHECK_EQ(aprs::aprsis_login("IS0ABC-10", 18611, "RadioSwiss", "0.1.0", ""),
             str("user IS0ABC-10 pass 18611 vers RadioSwiss 0.1.0"));
}

void test_calls() {
    CHECK(aprs::valid_ax25_call("IS0ABC"));
    CHECK(aprs::valid_ax25_call("IS0ABC-15"));
    CHECK(!aprs::valid_ax25_call("IS0ABC-16"));
    CHECK(!aprs::valid_ax25_call("IS0ABCDE"));
    CHECK(!aprs::valid_ax25_call("is0abc"));
    CHECK(!aprs::valid_ax25_call("IS0ABC-"));
    CHECK(!aprs::valid_ax25_call("IS0ABC-01"));
    CHECK_EQ(aprs::normalize_call(" is0abc-10 "), str("IS0ABC-10"));
    CHECK_EQ(aprs::normalize_call("is0abc-0"), str("IS0ABC"));
    CHECK_EQ(aprs::normalize_call("bad call!"), str(""));
    CHECK_EQ(aprs::base_call("IS0ABC-10"), str("IS0ABC"));
}

// Frame captured from Direwolf's KISS port after decoding gen_packets audio
// (independent AX.25 encoder): "IS0ABC-9>APDR16,WIDE1-1:=3913.20N/00907.10E>Test 1\n".
void test_ax25_direwolf_frame() {
    const std::vector<uint8_t> frame = {
        0x82, 0xa0, 0x88, 0xa4, 0x62, 0x6c, 0xe0, 0x92, 0xa6, 0x60, 0x82, 0x84, 0x86, 0xf2,
        0xae, 0x92, 0x88, 0x8a, 0x62, 0x40, 0x63, 0x03, 0xf0};
    std::vector<uint8_t> full = frame;
    const std::string info = "=3913.20N/00907.10E>Test 1\n";
    full.insert(full.end(), info.begin(), info.end());
    aprs::Packet p;
    std::string err;
    CHECK(aprs::ax25_decode(full.data(), full.size(), p, err));
    CHECK_EQ(p.source, str("IS0ABC-9"));
    CHECK_EQ(p.destination, str("APDR16"));
    CHECK_EQ(p.path.size(), std::size_t{1});
    CHECK_EQ(p.path[0], str("WIDE1-1"));
    CHECK_EQ(p.info, info);

    // Our encoder produces the same address bytes except the source C bit
    // (gen_packets sets it as well; AX.25 2.2 command frames clear it).
    std::vector<uint8_t> enc;
    CHECK(aprs::ax25_encode(p, enc, err));
    CHECK_EQ(enc.size(), full.size());
    if (enc.size() == full.size()) {
        bool same = true;
        for (std::size_t i = 0; i < enc.size(); ++i) {
            if (i == 13) continue;
            if (enc[i] != full[i]) same = false;
        }
        CHECK(same);
        CHECK_EQ(enc[13] & 0x7F, full[13] & 0x7F);
    }
}

void test_ax25_roundtrip() {
    aprs::Packet p;
    CHECK(aprs::parse_tnc2("IW0XYZ>S5PSYR,IR0UBO,IR0ABC*,WIDE2-1:`'Wl!Y'>/]\"4T}=", p));
    std::vector<uint8_t> enc;
    std::string err;
    CHECK(aprs::ax25_encode(p, enc, err));
    aprs::Packet q;
    CHECK(aprs::ax25_decode(enc.data(), enc.size(), q, err));
    CHECK_EQ(aprs::to_tnc2(q), aprs::to_tnc2(p));
    // H bit set on both used digipeaters
    CHECK((enc[20] & 0x80) != 0);
    CHECK((enc[27] & 0x80) != 0);
    CHECK((enc[34] & 0x80) == 0);
    CHECK((enc[34] & 0x01) != 0);

    aprs::Packet bad = p;
    bad.source = "TOOLONGCALL";
    CHECK(!aprs::ax25_encode(bad, enc, err));
    const uint8_t junk[5] = {1, 2, 3, 4, 5};
    CHECK(!aprs::ax25_decode(junk, sizeof(junk), q, err));
    // Non-UI frame rejected
    std::vector<uint8_t> enc2;
    CHECK(aprs::ax25_encode(p, enc2, err));
    enc2[35] = 0x13;
    CHECK(!aprs::ax25_decode(enc2.data(), enc2.size(), q, err));
}

void test_kiss() {
    const std::vector<uint8_t> data = {0x01, 0xC0, 0x02, 0xDB, 0x03};
    const auto enc = aprs::kiss_encode(data);
    const std::vector<uint8_t> expect = {0xC0, 0x00, 0x01, 0xDB, 0xDC, 0x02, 0xDB, 0xDD, 0x03, 0xC0};
    CHECK(enc == expect);
    std::vector<std::vector<uint8_t>> frames;
    aprs::KissDecoder dec([&](uint8_t port, const std::vector<uint8_t>& f) {
        CHECK_EQ(port, 0);
        frames.push_back(f);
    });
    for (uint8_t b : enc) dec.feed(&b, 1);
    // back-to-back frames, a non-data command frame and noise before the first FEND
    std::vector<uint8_t> stream = {0x55, 0x66};
    stream.insert(stream.end(), enc.begin(), enc.end());
    stream.insert(stream.end(), {0xC0, 0x06, 0x10, 0xC0});
    stream.insert(stream.end(), enc.begin(), enc.end());
    dec.feed(stream.data(), stream.size());
    CHECK_EQ(frames.size(), std::size_t{3});
    for (const auto& f : frames) CHECK(f == data);
}

void test_igate_rules() {
    aprs::Packet p;
    std::string line;
    CHECK(aprs::parse_tnc2("IS0ABC-9>APDR16,IR0UBO*,WIDE2-1:=3913.20N/00907.10E>Test\r\n", p));
    CHECK(aprs::igate_rf_packet(p, "IS0XYZ-10", line) == aprs::GateResult::Gate);
    CHECK_EQ(line, str("IS0ABC-9>APDR16,IR0UBO*,WIDE2-1,qAO,IS0XYZ-10:=3913.20N/00907.10E>Test"));
    CHECK(aprs::igate_rf_packet(p, "IS0XYZ-10", line, "qAR") == aprs::GateResult::Gate);
    CHECK_EQ(line, str("IS0ABC-9>APDR16,IR0UBO*,WIDE2-1,qAR,IS0XYZ-10:=3913.20N/00907.10E>Test"));

    const char* blocked[] = {
        "IS0ABC>APRS,TCPIP*:!3913.20N/00907.10E-",
        "IS0ABC>APRS,NOGATE:!3913.20N/00907.10E-",
        "IS0ABC>APRS,WIDE1-1,RFONLY:!3913.20N/00907.10E-",
        "IS0ABC>APRS,TCPXX*:!3913.20N/00907.10E-",
    };
    for (const char* b : blocked) {
        CHECK(aprs::parse_tnc2(b, p));
        CHECK(aprs::igate_rf_packet(p, "IS0XYZ-10", line) == aprs::GateResult::NoGatePath);
    }
    CHECK(aprs::parse_tnc2("IS0ABC>APRS:?APRS?", p));
    CHECK(aprs::igate_rf_packet(p, "IS0XYZ-10", line) == aprs::GateResult::Query);
    CHECK(aprs::parse_tnc2("IS0ABC>APRS:", p));
    CHECK(aprs::igate_rf_packet(p, "IS0XYZ-10", line) == aprs::GateResult::Empty);
    CHECK(aprs::parse_tnc2("IS0XYZ-10>APRS:>me", p));
    CHECK(aprs::igate_rf_packet(p, "IS0XYZ-10", line) == aprs::GateResult::OwnPacket);
    CHECK(aprs::parse_tnc2("THISISBAD>APRS:>x", p));
    CHECK(aprs::igate_rf_packet(p, "IS0XYZ-10", line) == aprs::GateResult::BadHeader);

    // Third party: inner packet from RF elsewhere is gated; from the Internet is not.
    CHECK(aprs::parse_tnc2("IR0UBO>APRS:}IS0ABC>APRS,IR0AAA*:!3913.20N/00907.10E-", p));
    CHECK(aprs::igate_rf_packet(p, "IS0XYZ-10", line) == aprs::GateResult::Gate);
    CHECK_EQ(line, str("IS0ABC>APRS,IR0AAA*,qAO,IS0XYZ-10:!3913.20N/00907.10E-"));
    CHECK(aprs::parse_tnc2("IR0UBO>APRS:}IS0ABC>APRS,TCPIP,IR0UBO*:!3913.20N/00907.10E-", p));
    CHECK(aprs::igate_rf_packet(p, "IS0XYZ-10", line) == aprs::GateResult::BadThirdParty);

    aprs::DupeFilter dupes(std::chrono::seconds(30));
    const auto t0 = std::chrono::steady_clock::time_point{} + std::chrono::hours(1);
    aprs::Packet a, b;
    aprs::parse_tnc2("IS0ABC>APRS,WIDE1-1:>hello", a);
    aprs::parse_tnc2("IS0ABC>APRS,IR0UBO*,WIDE1*:>hello", b);
    CHECK(!dupes.seen(aprs::DupeFilter::key_of(a), t0));
    CHECK(dupes.seen(aprs::DupeFilter::key_of(b), t0 + std::chrono::seconds(5)));
    CHECK(!dupes.seen(aprs::DupeFilter::key_of(b), t0 + std::chrono::seconds(40)));
}

void test_lora_framing() {
    aprs::Packet p;
    aprs::parse_tnc2("IS0ABC-7>APLRT1,WIDE1-1:!3913.20N/00907.10E[LoRa", p);
    const auto payload = aprs::lora_aprs_encode(p);
    CHECK(payload.size() > 3 && payload[0] == 0x3C && payload[1] == 0xFF && payload[2] == 0x01);
    aprs::Packet q;
    CHECK(aprs::lora_aprs_decode(payload, q));
    CHECK_EQ(aprs::to_tnc2(q), aprs::to_tnc2(p));
    const std::string bare = "IS0ABC-7>APLRT1:>bare text\n";
    CHECK(aprs::lora_aprs_decode(std::vector<uint8_t>(bare.begin(), bare.end()), q));
    CHECK_EQ(q.info, str(">bare text"));
    const std::vector<uint8_t> noise = {0x3C, 0xFF, 0x01, 0x8F, '>', 0x01, ':', 'x'};
    CHECK(!aprs::lora_aprs_decode(noise, q));

    aprs::Packet out;
    aprs::parse_tnc2("IS0ABC-9>APDR16,IR0UBO*,WIDE2-1:=3913.20N/00907.10E>x", p);
    CHECK(aprs::crossband_copy(p, "IS0XYZ-10", out));
    CHECK_EQ(aprs::to_tnc2(out), str("IS0ABC-9>APDR16,IR0UBO,IS0XYZ-10*:=3913.20N/00907.10E>x"));
    aprs::parse_tnc2("IS0ABC-9>APDR16,WIDE1-1:=3913.20N/00907.10E>x", p);
    CHECK(aprs::crossband_copy(p, "IS0XYZ-10", out));
    CHECK_EQ(aprs::to_tnc2(out), str("IS0ABC-9>APDR16,IS0XYZ-10*:=3913.20N/00907.10E>x"));
    aprs::parse_tnc2("IS0ABC-9>APDR16,IS0XYZ-10*:=3913.20N/00907.10E>x", p);
    CHECK(!aprs::crossband_copy(p, "IS0XYZ-10", out));
    aprs::parse_tnc2("IS0ABC-9>APDR16,TCPIP*:=3913.20N/00907.10E>x", p);
    CHECK(!aprs::crossband_copy(p, "IS0XYZ-10", out));

    // Semtech AN1200.13: SF12 BW125 CR4/5, 8 symbol preamble, CRC, 50 bytes ~ 2302 ms
    CHECK_EQ(aprs::lora_airtime_ms(50, 12, 125000, 5, 8, true), 2302u);
    // SF7 BW125 CR4/5, 10 bytes: 41.2 ms
    CHECK_EQ(aprs::lora_airtime_ms(10, 7, 125000, 5, 8, true), 42u);
}

void test_formatting() {
    CHECK_EQ(aprs::format_latitude(39.22), str("3913.20N"));
    CHECK_EQ(aprs::format_longitude(9.118333), str("00907.10E"));
    CHECK_EQ(aprs::format_latitude(-0.999999), str("0100.00S"));
    CHECK_EQ(aprs::format_longitude(-72.029167), str("07201.75W"));
    const std::string info = aprs::format_position(39.2238, 9.1217, 'R', '&', "iGate");
    CHECK_EQ(info, str("!3913.43NR00907.30E&iGate"));
    aprs::Packet p;
    p.source = "IS0ABC";
    p.destination = "APZRSW";
    p.info = info;
    const auto d = aprs::decode(p);
    CHECK(d.has_position);
    CHECK(std::fabs(d.latitude - 39.2238) < 1e-4);
    CHECK_EQ(d.symbol_table, 'R');
    CHECK_EQ(d.symbol_code, '&');
    CHECK_EQ(d.comment, str("iGate"));
    CHECK_EQ(aprs::maidenhead(39.2238, 9.1217), str("JM49nf"));
    // Cagliari -> Rome ~ 410 km, bearing roughly NE
    const double dist = aprs::distance_km(39.2238, 9.1217, 41.9028, 12.4964);
    CHECK(dist > 400 && dist < 420);
    const double brg = aprs::bearing_deg(39.2238, 9.1217, 41.9028, 12.4964);
    CHECK(brg > 40 && brg < 50);
    CHECK_EQ(str(aprs::compass_point(brg)), str("NE"));
    CHECK_EQ(str(aprs::compass_point(359)), str("N"));

    // Item (aprslib does not decode items)
    aprs::parse_tnc2("IZ0BB>APRS:)AID #2!4903.50N/07201.75WAItem", p);
    const auto it = aprs::decode(p);
    CHECK(it.type == aprs::InfoType::Item);
    CHECK_EQ(it.name, str("AID #2"));
    CHECK(it.has_position);
    CHECK(std::fabs(it.latitude - 49.058333) < 1e-4);
    CHECK(std::fabs(it.longitude + 72.029167) < 1e-4);
    CHECK_EQ(it.symbol_code, 'A');
}

void test_settings_parsing() {
    double v = 0;
    CHECK(igate::parse_coordinate("39.2238", true, v) && std::fabs(v - 39.2238) < 1e-9);
    CHECK(igate::parse_coordinate("-9.5", false, v) && std::fabs(v + 9.5) < 1e-9);
    CHECK(igate::parse_coordinate("3913.20N", true, v) && std::fabs(v - 39.22) < 1e-9);
    CHECK(igate::parse_coordinate("00907.10E", false, v) && std::fabs(v - 9.118333) < 1e-5);
    CHECK(igate::parse_coordinate("39.5 S", true, v) && std::fabs(v + 39.5) < 1e-9);
    CHECK(!igate::parse_coordinate("91", true, v));
    CHECK(!igate::parse_coordinate("39.5E", true, v));
    CHECK(!igate::parse_coordinate("abc", true, v));
    igate::Settings s;
    CHECK(!igate::callsign_configured(s));
    s.callsign = "is0abc-10";
    CHECK(igate::callsign_configured(s));
    CHECK_EQ(igate::effective_passcode(s), 18611);
    s.passcode = 12345;
    CHECK_EQ(igate::effective_passcode(s), 12345);
    CHECK_EQ(igate::find_lora_preset(igate::LoraModem{}), 0);
}

// ---------------------------------------------------------------- core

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
    void vhf(const char* tnc2) {
        aprs::Packet p;
        aprs::parse_tnc2(tnc2, p);
        std::vector<uint8_t> f;
        std::string err;
        aprs::ax25_encode(p, f, err);
        core.on_vhf_frame(f, now, wall);
    }
};

igate::Settings station_settings() {
    igate::Settings s;
    s.callsign = "IS0XYZ-10";
    s.position_set = true;
    s.latitude = 39.2238;
    s.longitude = 9.1217;
    s.is_beacon_minutes = 30;
    s.lora_beacon_minutes = 0;
    return s;
}

void test_core_gating() {
    Harness h(station_settings());
    h.vhf("IS0ABC-9>APDR16,WIDE1-1:=3913.20N/00907.10E>Test");
    CHECK_EQ(h.is_lines.size(), std::size_t{1});
    CHECK_EQ(h.is_lines[0], str("IS0ABC-9>APDR16,WIDE1-1,qAO,IS0XYZ-10:=3913.20N/00907.10E>Test"));
    CHECK(h.core.log().front().gated);
    CHECK_EQ(h.core.stats().gated, 1u);
    // Same packet via a digipeater 3 s later: dupe
    h.advance(3);
    h.vhf("IS0ABC-9>APDR16,IR0UBO*,WIDE1*:=3913.20N/00907.10E>Test");
    CHECK_EQ(h.is_lines.size(), std::size_t{1});
    CHECK_EQ(h.core.stats().dupes, 1u);
    CHECK_EQ(h.core.log().front().note, str("duplicate"));
    // Station list: one entry, distance ~ 0.4 km from our position
    CHECK_EQ(h.core.stations().size(), std::size_t{1});
    CHECK_EQ(h.core.stations()[0].name, str("IS0ABC-9"));
    CHECK_EQ(h.core.stations()[0].count, 2u);
    CHECK(h.core.stations()[0].distance_km >= 0 && h.core.stations()[0].distance_km < 2);
    CHECK_EQ(h.core.stations()[0].via, str("IR0UBO,WIDE1*"));

    // APRS-IS offline: not gated, note says so
    h.is_ready = false;
    h.vhf("IS0DEF>APRS:>status");
    CHECK_EQ(h.is_lines.size(), std::size_t{1});
    CHECK_EQ(h.core.log().front().note, str("APRS-IS offline"));
    h.is_ready = true;

    // Unconfigured callsign: nothing gated
    auto s = station_settings();
    s.callsign = "N0CALL";
    Harness u(s);
    u.vhf("IS0ABC-9>APDR16,WIDE1-1:=3913.20N/00907.10E>Test");
    CHECK(u.is_lines.empty());
    CHECK_EQ(u.core.gate_blocker(), str("set your callsign"));

    // LoRa payload gated, RSSI recorded; gating disabled -> note
    const std::string lora = std::string("\x3c\xff\x01", 3) + "IS0LR-7>APLRT1,WIDE1-1:!3913.20N/00907.10E[LoRa";
    h.core.on_lora_payload(std::vector<uint8_t>(lora.begin(), lora.end()), -97.5f, 6.25f, false, h.now, h.wall);
    CHECK_EQ(h.is_lines.size(), std::size_t{2});
    CHECK_EQ(h.is_lines[1], str("IS0LR-7>APLRT1,WIDE1-1,qAO,IS0XYZ-10:!3913.20N/00907.10E[LoRa"));
    CHECK(h.core.log().front().has_rf_level);
    CHECK_EQ(h.core.stations()[0].via, str("RSSI -98 SNR 6.2"));
    h.core.on_lora_payload(std::vector<uint8_t>(lora.begin(), lora.end()), -97.5f, 6.25f, true, h.now, h.wall);
    CHECK_EQ(h.core.stats().lora_bad, 1u);

    // APRS-IS server traffic: logged + station, never re-gated
    h.core.on_aprsis_line("# aprsc 2.1.19", h.now, h.wall);
    h.core.on_aprsis_line("IR0ZZ>APRS,TCPIP*,qAC,T2ROMA:!4154.17N/01229.78E#Rome", h.now, h.wall);
    CHECK_EQ(h.core.stats().is_rx, 1u);
    CHECK_EQ(h.is_lines.size(), std::size_t{2});
    CHECK_EQ(h.core.stations()[0].name, str("IR0ZZ"));
    CHECK(h.core.stations()[0].heard_is);
    CHECK_EQ(h.core.stations()[0].via, str("TCPIP*"));
    CHECK(h.core.stations()[0].distance_km > 400);

    // Killed object removes the station
    h.vhf("IS0ABC>APRS:;EVENT    *092345z3913.20N/00907.10E/Fair");
    CHECK_EQ(h.core.stations()[0].name, str("EVENT"));
    const auto n = h.core.stations().size();
    h.vhf("IS0ABC>APRS:;EVENT    _092345z3913.20N/00907.10E/Fair");
    CHECK_EQ(h.core.stations().size(), n - 1);
}

void test_core_beacons() {
    Harness h(station_settings());
    h.core.tick(h.now, h.wall);  // connected now: first beacon in 20 s
    CHECK(h.is_lines.empty());
    CHECK_EQ(h.core.seconds_to_is_beacon(h.now), 20);
    h.advance(21);
    h.core.tick(h.now, h.wall);
    CHECK_EQ(h.is_lines.size(), std::size_t{1});
    CHECK_EQ(h.is_lines[0], str("IS0XYZ-10>APZRSW,TCPIP*:!3913.43NR00907.30E&RadioSwiss CardputerZero"));
    h.advance(29 * 60);
    h.core.tick(h.now, h.wall);
    CHECK_EQ(h.is_lines.size(), std::size_t{1});
    h.advance(61);
    h.core.tick(h.now, h.wall);
    CHECK_EQ(h.is_lines.size(), std::size_t{2});
    CHECK(h.lora_tx.empty());  // LoRa beacon off

    // LoRa beacon every 10 min, forced beacon works immediately
    auto s = station_settings();
    s.lora_beacon_minutes = 10;
    h.core.set_settings(s, h.now);
    h.core.tick(h.now, h.wall);
    h.advance(31);
    h.core.tick(h.now, h.wall);
    CHECK_EQ(h.lora_tx.size(), std::size_t{1});
    aprs::Packet p;
    CHECK(aprs::lora_aprs_decode(h.lora_tx[0], p));
    CHECK_EQ(aprs::to_tnc2(p), str("IS0XYZ-10>APZRSW,WIDE1-1:!3913.43NR00907.30E&RadioSwiss CardputerZero"));
    CHECK_EQ(h.core.log().front().origin, igate::Origin::LocalLora);
    h.core.beacon_now();
    h.advance(1);
    h.core.tick(h.now, h.wall);
    CHECK_EQ(h.lora_tx.size(), std::size_t{2});

    // No position: no beacons at all
    s.position_set = false;
    Harness np(s);
    np.core.beacon_now();
    np.advance(100);
    np.core.tick(np.now, np.wall);
    CHECK(np.is_lines.empty());
    CHECK(np.lora_tx.empty());
}

void test_core_bridge() {
    auto s = station_settings();
    s.is_beacon_minutes = 0;
    s.lora_bridge = true;
    s.bridge_interval_s = 30;
    Harness h(s);
    h.vhf("IS0ABC-9>APDR16,WIDE1-1:=3913.20N/00907.10E>Test");
    CHECK_EQ(h.lora_tx.size(), std::size_t{1});
    aprs::Packet p;
    CHECK(aprs::lora_aprs_decode(h.lora_tx[0], p));
    CHECK_EQ(aprs::to_tnc2(p), str("IS0ABC-9>APDR16,IS0XYZ-10*:=3913.20N/00907.10E>Test"));
    CHECK(h.core.log().front().bridged);
    // Rate limit: a different packet 10 s later is not bridged
    h.advance(10);
    h.vhf("IS0DEF-9>APDR16,WIDE1-1:=3914.20N/00907.10E>Other");
    CHECK_EQ(h.lora_tx.size(), std::size_t{1});
    // Telemetry is never bridged; position after the interval is
    h.advance(30);
    h.vhf("IS0DEF-9>APDR16:T#001,1,2,3,4,5,00000000");
    CHECK_EQ(h.lora_tx.size(), std::size_t{1});
    h.vhf("IS0DEF-9>APDR16,WIDE1-1:=3914.30N/00907.10E>Other");
    CHECK_EQ(h.lora_tx.size(), std::size_t{2});
    // LoRa not ready: no bridge
    h.lora_ready = false;
    h.advance(60);
    h.vhf("IS0GHI>APRS:>x");
    CHECK_EQ(h.lora_tx.size(), std::size_t{2});
}

} // namespace

int main() {
    test_aprslib_vectors();
    test_passcodes();
    test_calls();
    test_ax25_direwolf_frame();
    test_ax25_roundtrip();
    test_kiss();
    test_igate_rules();
    test_lora_framing();
    test_formatting();
    test_settings_parsing();
    test_core_gating();
    test_core_beacons();
    test_core_bridge();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
