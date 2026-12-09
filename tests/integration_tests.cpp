/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ADS-B: messages and expected values from "The 1090 MHz Riddle" (J. Sun, TU Delft).
 * AES: FIPS-197 appendix C.1. Meshtastic: ciphertexts produced by the Python
 * `cryptography` package (AES-CTR with the firmware nonce layout), protobuf bytes
 * built by hand; LongFast channel hash 0x08 is the value the firmware shows.
 */

#include "adsbdb.h"
#include "aes128.h"
#include "icao_country.h"
#include "meshtastic.h"
#include "modes.h"
#include "packet_log.h"
#include "loradec/meshcore.h"

#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace {

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        ++g_checks;                                                              \
        if (!(cond)) {                                                           \
            ++g_failures;                                                        \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                        \
    } while (0)

bool near(double a, double b, double eps) { return std::fabs(a - b) <= eps; }

std::vector<uint8_t> hex(const std::string& s) {
    std::vector<uint8_t> v;
    for (std::size_t i = 0; i + 1 < s.size(); i += 2) v.push_back(static_cast<uint8_t>(std::stoul(s.substr(i, 2), nullptr, 16)));
    return v;
}

adsb::Message msg(const char* h) {
    adsb::Frame f;
    std::size_t bits = 0;
    CHECK(adsb::parse_hex(h, f, bits));
    return adsb::decode(f, bits);
}

void test_adsb_vectors() {
    const auto id = msg("8D4840D6202CC371C32CE0576098");
    CHECK(id.valid);
    CHECK(id.icao == 0x4840D6);
    CHECK(id.type_code == 4);
    CHECK(id.callsign == "KLM1023");

    const auto even = msg("8D40621D58C382D690C8AC2863A7");
    const auto odd = msg("8D40621D58C386435CC412692AD6");
    CHECK(even.valid && odd.valid);
    CHECK(!even.odd && odd.odd);
    CHECK(even.has_altitude && even.altitude_ft == 38000);
    CHECK(even.cpr_lat == 93000 && even.cpr_lon == 51372);
    CHECK(odd.cpr_lat == 74158 && odd.cpr_lon == 50194);
    double lat = 0, lon = 0;
    CHECK(adsb::cpr_global(even.cpr_lat, even.cpr_lon, odd.cpr_lat, odd.cpr_lon, false, lat, lon));
    CHECK(near(lat, 52.25720, 1e-4));
    CHECK(near(lon, 3.91937, 1e-4));
    // Local decoding against a nearby reference gives the same position.
    adsb::cpr_local(even.cpr_lat, even.cpr_lon, false, 52.258, 3.918, lat, lon);
    CHECK(near(lat, 52.25720, 1e-4));
    CHECK(near(lon, 3.91937, 1e-4));
    CHECK(adsb::cpr_nl(52.2572) == 36);

    const auto vel = msg("8D485020994409940838175B284F");
    CHECK(vel.valid && vel.has_velocity);
    CHECK(near(vel.speed_kt, 159.20, 0.05));
    CHECK(near(vel.heading_deg, 182.88, 0.05));
    CHECK(vel.vertical_rate_fpm == -832);

    // Corrupted bit -> rejected.
    adsb::Frame f;
    std::size_t bits = 0;
    adsb::parse_hex("8D4840D6202CC371C32CE0576098", f, bits);
    f[5] ^= 0x10;
    CHECK(!adsb::decode(f, bits).valid);
}

void test_adsb_encode_and_demod() {
    const uint32_t icao = 0x3C6586;
    const auto idf = adsb::encode_identification(icao, "RSW123");
    const auto id = adsb::decode(idf, adsb::kLongBits);
    CHECK(id.valid && id.callsign == "RSW123" && id.icao == icao);
    const auto e = adsb::decode(adsb::encode_position(icao, 43.7700, 11.2500, 12000, false), adsb::kLongBits);
    const auto o = adsb::decode(adsb::encode_position(icao, 43.7710, 11.2520, 12000, true), adsb::kLongBits);
    CHECK(e.valid && o.valid && e.altitude_ft == 12000);
    double lat = 0, lon = 0;
    CHECK(adsb::cpr_global(e.cpr_lat, e.cpr_lon, o.cpr_lat, o.cpr_lon, true, lat, lon));
    CHECK(near(lat, 43.7710, 1e-3) && near(lon, 11.2520, 1e-3));
    const auto v = adsb::decode(adsb::encode_velocity(icao, 250, 90, 1024), adsb::kLongBits);
    CHECK(v.valid && near(v.speed_kt, 250, 1.0) && near(v.heading_deg, 90, 0.5) && v.vertical_rate_fpm == 1024);

    // Demodulator: frames embedded in noise-free samples, split across two blocks.
    std::vector<uint16_t> mag(300, 200);
    adsb::frame_to_magnitude(idf, adsb::kLongBits, 9000, 200, mag);
    mag.insert(mag.end(), 137, 200);
    adsb::Frame known;
    std::size_t bits = 0;
    adsb::parse_hex("8D40621D58C382D690C8AC2863A7", known, bits);
    adsb::frame_to_magnitude(known, bits, 7000, 300, mag);
    mag.insert(mag.end(), 400, 250);
    adsb::Demodulator demod;
    std::vector<adsb::Frame> frames;
    const std::size_t half = 400;
    demod.feed(mag.data(), half, frames);
    demod.feed(mag.data() + half, mag.size() - half, frames);
    CHECK(frames.size() == 2);
    if (frames.size() == 2) {
        CHECK(frames[0] == idf);
        CHECK(adsb::to_hex(frames[1], 112) == "8D40621D58C382D690C8AC2863A7");
    }

    // IQ -> magnitude: a full-scale I sample is much larger than the centre.
    const uint8_t iq[4] = {255, 128, 128, 128};
    std::vector<uint16_t> m;
    adsb::iq_to_magnitude(iq, 2, m);
    CHECK(m.size() == 2 && m[0] > 40000 && m[1] < 500);

    // Tracker: identification + even/odd pair -> a positioned aircraft.
    adsb::Tracker t;
    t.update(adsb::decode(adsb::encode_identification(icao, "RSW123"), 112), 1.0);
    t.update(e, 2.0);
    t.update(o, 3.0);
    t.update(v, 3.5);
    CHECK(t.aircraft().size() == 1);
    if (!t.aircraft().empty()) {
        const auto& a = t.aircraft()[0];
        CHECK(a.callsign == "RSW123");
        CHECK(a.has_position && near(a.lat, 43.7710, 1e-3));
        CHECK(a.has_velocity && a.messages == 4);
    }
    t.expire(200.0);
    CHECK(t.aircraft().empty());
}

// Trail for the map: a point per 300 m or 20 s, capped at kTrailMax, oldest dropped.
void test_adsb_trail() {
    const uint32_t icao = 0x4CA2B1;
    adsb::Tracker t;
    double now = 0;
    auto fly = [&](double lat, double lon) {
        // Even + odd pair at the same spot, 1 s apart.
        t.update(adsb::decode(adsb::encode_position(icao, lat, lon, 30000, false), 112), now += 1.0);
        t.update(adsb::decode(adsb::encode_position(icao, lat, lon, 30000, true), 112), now += 1.0);
    };
    fly(43.70, 11.20);
    fly(43.70, 11.20);  // same place, 2 s later: no new point
    CHECK(t.aircraft().size() == 1);
    if (t.aircraft().empty()) return;
    CHECK(t.aircraft()[0].trail.size() == 1);
    fly(43.71, 11.20);  // ~1.1 km north: new point
    CHECK(t.aircraft()[0].trail.size() == 2);
    CHECK(near(t.aircraft()[0].trail.back().lat, 43.71, 1e-3));
    CHECK(t.aircraft()[0].trail.back().altitude_ft == 30000);
    now += 25.0;
    fly(43.71, 11.20);  // not moved but 25 s later: new point
    CHECK(t.aircraft()[0].trail.size() == 3);
    for (int i = 0; i < 100; ++i) fly(43.72 + i * 0.01, 11.20);
    const auto& tr = t.aircraft()[0].trail;
    CHECK(tr.size() == adsb::Aircraft::kTrailMax);
    CHECK(near(tr.back().lat, 43.72 + 99 * 0.01, 1e-3));
    CHECK(tr.front().t < tr.back().t);
}

void test_aes() {
    const auto key = hex("000102030405060708090a0b0c0d0e0f");
    const auto pt = hex("00112233445566778899aabbccddeeff");
    uint8_t out[16];
    mesh::Aes128(key.data()).encrypt_block(pt.data(), out);
    CHECK(std::vector<uint8_t>(out, out + 16) == hex("69c4e0d86a7b0430d8cdb78070b4c55a"));
}

void test_meshtastic() {
    std::vector<uint8_t> psk;
    CHECK(mesh::base64_decode("AQ==", psk) && psk.size() == 1 && psk[0] == 1);
    std::array<uint8_t, 16> key{};
    CHECK(mesh::expand_key(psk, key));
    std::vector<uint8_t> full;
    CHECK(mesh::base64_decode("1PG7OiApB1nwvP+rz05pAQ==", full));
    CHECK(std::vector<uint8_t>(key.begin(), key.end()) == full);
    CHECK(mesh::channel_hash("LongFast", key) == 0x08);
    CHECK(mesh::channel_hash("MediumFast", key) == 0x1f);

    // AES-CTR with the (packet id, sender) nonce; 69 bytes = several counter blocks.
    auto data = hex("0801124248656c6c6f206d6573682066726f6d20526164696f53776973732c20746869732074657874206973206c6f6e676572207468616e207369787465656e206279746573");
    mesh::crypt(key, 0x12345678, 0xa1b2c3d4, data);
    CHECK(data == hex("fff053dea82aaaf041309e10a97f683c01dd5206910af165be6e7a9bf9074fb377e74ef3d38e0fe9ef47e3c3ba57af740f5da97e5d645519d95120b35256492213cffc9a0980"));
    mesh::crypt(key, 0x12345678, 0xa1b2c3d4, data);
    mesh::Data d;
    CHECK(mesh::parse_data(data, d));
    CHECK(d.port == mesh::kPortText);
    CHECK(std::string(d.payload.begin(), d.payload.end()).rfind("Hello mesh from RadioSwiss", 0) == 0);

    mesh::Position p;
    CHECK(mesh::parse_position(hex("0db01361171568dc6f05180f"), p));
    CHECK(p.has_lat && near(p.lat, 39.2238, 1e-6) && near(p.lon, 9.1217, 1e-6) && p.alt_m == 15);
    CHECK(mesh::build_position(39.2238, 9.1217, 15) == hex("0db01361171568dc6f05180f"));

    mesh::User u;
    CHECK(mesh::parse_user(hex("0a09216131623263336434120b526164696f5377697373311a0452535731282b"), u));
    CHECK(u.id == "!a1b2c3d4" && u.long_name == "RadioSwiss1" && u.short_name == "RSW1" && u.hw_model == 43);

    // Whole over-the-air NodeInfo frame produced by the Python reference.
    const auto frame = hex("ffffffffd4c3b2a178563412630800d4fff553bcea46e7fd1f72c116e9737c4878e05e42aa04c67bb84e7ec3907031c054be0fab");
    mesh::Header h;
    CHECK(mesh::parse_header(frame, h));
    CHECK(h.dest == mesh::kBroadcast && h.from == 0xa1b2c3d4 && h.id == 0x12345678);
    CHECK(h.hop_limit() == 3 && h.hop_start() == 3 && h.channel == 0x08 && h.relay_node == 0xd4);
    CHECK(mesh::build_frame(h, key, mesh::kPortNodeInfo, mesh::build_user(u)) == frame);

    mesh::Tracker t;
    t.set_channel("LongFast", key);
    auto r = t.receive(frame, -95, 6.5, 10.0);
    CHECK(r.header_ok && r.decrypted && r.data.port == mesh::kPortNodeInfo);
    CHECK(t.display_name(0xa1b2c3d4) == "RSW1");
    // A relayed copy (same from/id, fewer hops) is a duplicate.
    auto relayed = frame;
    relayed[12] = 0x62;
    t.receive(relayed, -110, -3, 11.0);
    CHECK(t.duplicates() == 1 && t.decoded() == 1);
    // Text + position from another node.
    mesh::Header h2;
    h2.dest = mesh::kBroadcast;
    h2.from = 0x0badcafe;
    h2.id = 0x00000042;
    h2.flags = 0x62;  // hop_start 3, hop_limit 2: one hop away
    h2.channel = 0x08;
    const std::string text = "ciao dalla mesh";
    t.receive(mesh::build_frame(h2, key, mesh::kPortText, std::vector<uint8_t>(text.begin(), text.end())), -100, 2, 12.0);
    h2.id = 0x43;
    t.receive(mesh::build_frame(h2, key, mesh::kPortPosition, mesh::build_position(43.77, 11.25, 50)), -100, 2, 13.0);
    CHECK(t.messages().size() == 1 && t.messages()[0].text == text && t.messages()[0].from == 0x0badcafe);
    CHECK(t.nodes().size() == 2);
    for (const auto& n : t.nodes()) {
        if (n.num == 0x0badcafe) {
            CHECK(n.has_position && near(n.lat, 43.77, 1e-6) && n.hops == 1 && n.packets == 2);
        }
    }
    // Another channel: header counted, payload not decoded.
    h2.id = 0x44;
    h2.channel = 0x1f;
    r = t.receive(mesh::build_frame(h2, key, mesh::kPortText, {'x'}), -100, 2, 14.0);
    CHECK(r.header_ok && !r.decrypted && t.other_channel() == 1);
    // Garbage does not crash and is not decoded.
    r = t.receive({1, 2, 3}, -120, -10, 15.0);
    CHECK(!r.header_ok);
    std::size_t np = 0;
    const auto* ps = mesh::presets(np);
    CHECK(np >= 4 && mesh::preset_modem(ps[0]).sync_word == 0x2B && ps[0].freq_hz == 869525000);
}

} // namespace

void test_adsb_surveillance() {
    // Gillham identity codes worked out by hand from the C1 A1 C2 A2 C4 A4 X B1 D1 B2 D2 B4 D4 order.
    CHECK(adsb::decode_id13(0x0AAA) == 7700);
    CHECK(adsb::decode_id13(0x0808) == 1200);
    CHECK(adsb::decode_id13(0) == 0);
    int alt = 0;
    CHECK(adsb::decode_ac13(0x1838, alt) && alt == 38000);
    CHECK(!adsb::decode_ac13(0x1858, alt));  // M bit set: metric
    // DF4 / DF20 examples of "The 1090 MHz Riddle": altitude 38000 ft, address from the parity.
    const auto d4 = msg("20001838CA3E51");
    CHECK(d4.valid && d4.df == 4 && d4.from_parity && d4.has_altitude && d4.altitude_ft == 38000);
    CHECK(d4.has_ground && !d4.on_ground);
    const auto d20 = msg("A0001838CA3E51F0A8000047A36A");
    CHECK(d20.valid && d20.df == 20 && d20.has_altitude && d20.altitude_ft == 38000);
    // Our encoders, round trip.
    const uint32_t icao = 0x4CA853;
    const auto id = adsb::encode_identity_reply(icao, 7700);
    CHECK(adsb::frame_bits(id) == adsb::kShortBits);
    const auto mid = adsb::decode(id, adsb::kShortBits);
    CHECK(mid.valid && mid.from_parity && mid.icao == icao && mid.has_squawk && mid.squawk == 7700);
    const auto ma = adsb::decode(adsb::encode_altitude_reply(icao, 12300), adsb::kShortBits);
    CHECK(ma.icao == icao && ma.has_altitude && ma.altitude_ft == 12300);
    const auto me = adsb::decode(adsb::encode_emergency(icao, 7600, 4), adsb::kLongBits);
    CHECK(me.valid && !me.from_parity && me.type_code == 28 && me.squawk == 7600 && me.emergency == 4);
    CHECK(std::string(adsb::emergency_name(4)) == "No comms");
    CHECK(adsb::is_emergency_squawk(7700) && !adsb::is_emergency_squawk(7000));
    CHECK(std::string(adsb::category_name(4, 5)) == "Heavy");
    CHECK(std::string(adsb::category_name(4, 7)) == "Rotorcraft");
    CHECK(std::string(adsb::category_name(3, 1)) == "Glider");
    CHECK(std::string(adsb::category_name(4, 0)).empty());
    const auto mi = adsb::decode(adsb::encode_identification(icao, "RYR1", 5), adsb::kLongBits);
    CHECK(mi.category == 5 && mi.type_code == 4);

    // Tracker: a parity-addressed reply is dropped until the aircraft is known.
    adsb::Tracker t;
    CHECK(!t.update(mid, 1.0));
    CHECK(t.aircraft().empty());
    CHECK(t.update(mi, 2.0));
    CHECK(t.update(mid, 3.0));
    CHECK(t.update(me, 4.0));
    CHECK(t.aircraft().size() == 1);
    if (!t.aircraft().empty()) {
        const auto& a = t.aircraft()[0];
        CHECK(a.has_squawk && a.squawk == 7600 && a.emergency == 4 && a.category == 5 && a.type_code == 4);
    }
    // Demodulator: DF5 reply (56 bits) in a sample stream.
    std::vector<uint16_t> mag(300, 0);
    adsb::frame_to_magnitude(id, adsb::kShortBits, 1000, 0, mag);
    mag.insert(mag.end(), 300, 0);
    adsb::Demodulator dm;
    std::vector<adsb::Frame> frames;
    dm.feed(mag.data(), mag.size(), frames);
    bool found = false;
    for (const auto& f : frames) {
        const auto m = adsb::decode(f, adsb::frame_bits(f));
        found = found || (m.df == 5 && m.icao == icao && m.squawk == 7700);
    }
    CHECK(found);
}

void test_icao_country() {
    auto name = [](uint32_t icao) {
        const auto* c = adsb::icao_country(icao);
        return c ? std::string(c->name) + "/" + c->iso : std::string("-");
    };
    CHECK(name(0x4CA853) == "Ireland/IE");
    CHECK(name(0x3C6586) == "Germany/DE");
    CHECK(name(0x300123) == "Italy/IT");
    CHECK(name(0x4B1902) == "Switzerland/CH");
    CHECK(name(0xA0F1BB) == "United States/US");
    CHECK(name(0x406B2A) == "United Kingdom/GB");
    CHECK(name(0x400010) == "Bermuda/BM");  // sub-block nested in the UK block
    CHECK(name(0x000001) == "-");
}

void test_adsbdb() {
    // Real answers of api.adsbdb.com (2026-12-03).
    const std::string ac = R"({"response":{"aircraft":{"type":"737NG 8AS/W","icao_type":"B738","manufacturer":"Boeing","mode_s":"4CA853","registration":"EI-EMK","registered_owner_country_iso_name":"IE","registered_owner_country_name":"Ireland","registered_owner_operator_flag_code":"RYR","registered_owner":"Ryanair","url_photo":"https://image.airport-data.com/aircraft/001534952.jpg","url_photo_thumbnail":"https://airport-data.com/images/aircraft/thumbnails/001/534/001534952.jpg"}}})";
    adsb::AircraftInfo info;
    CHECK(adsb::parse_aircraft(ac, info) == adsb::LookupResult::Found);
    CHECK(info.registration == "EI-EMK" && info.icao_type == "B738" && info.manufacturer == "Boeing");
    CHECK(info.owner == "Ryanair" && info.owner_country == "Ireland");
    CHECK(adsb::parse_aircraft(R"({"response":"unknown aircraft"})", info) == adsb::LookupResult::Unknown);
    CHECK(adsb::parse_aircraft("<html>502</html>", info) == adsb::LookupResult::Invalid);
    const std::string rt = R"({"response":{"flightroute":{"callsign":"RYR4KM","callsign_icao":"RYR4KM","callsign_iata":"FR4KM","airline":{"name":"Ryanair","icao":"RYR","iata":"FR","country":"Ireland","country_iso":"IE","callsign":"RYANAIR"},"origin":{"country_iso_name":"ES","country_name":"Spain","elevation":12,"iata_code":"BCN","icao_code":"LEBL","latitude":41.2971,"longitude":2.07846,"municipality":"Barcelona","name":"Josep Tarradellas Barcelona-El Prat Airport"},"destination":{"country_iso_name":"PL","country_name":"Poland","elevation":791,"iata_code":"KRK","icao_code":"EPKK","latitude":50.0777,"longitude":19.7848,"municipality":"Krak\u00f3w","name":"Krak\u00f3w John Paul II International Airport"}}}})";
    adsb::RouteInfo r;
    CHECK(adsb::parse_route(rt, r) == adsb::LookupResult::Found);
    CHECK(r.airline == "Ryanair" && r.origin.iata == "BCN" && r.destination.icao == "EPKK");
    CHECK(r.destination.city == "Krak\xc3\xb3w");  // \u00f3 decoded to UTF-8
    CHECK(near(r.origin.lat, 41.2971, 1e-6));
    CHECK(adsb::parse_route(R"({"response":"unknown callsign"})", r) == adsb::LookupResult::Unknown);
    // Cross-track: Munich lies close to the BCN-KRK great circle, Rome does not.
    adsb::parse_route(rt, r);
    CHECK(adsb::route_cross_track_km(r, 48.35, 11.78) < 150);
    CHECK(adsb::route_cross_track_km(r, 41.80, 12.25) > 300);
    adsb::Json j;
    CHECK(adsb::parse_json(R"([1, -2.5e1, true, null, "a\"b"])", j) && j.items.size() == 5 && near(j.items[1].number, -25, 1e-9));
    CHECK(!adsb::parse_json("{\"a\":}", j));
}

void test_packet_log() {
    mesh::PacketLog log;
    CHECK(log.configure("LongFast", "AQ=="));
    // Meshtastic text built with our own encoder, decoded by the ported decoder.
    std::array<uint8_t, 16> key{};
    mesh::expand_key({1}, key);
    mesh::Header h;
    h.dest = mesh::kBroadcast;
    h.from = 0x1a2b3c01;
    h.id = 0x77;
    h.flags = (3 << 5) | 2;
    h.channel = mesh::channel_hash("LongFast", key);
    const std::string text = "ciao log";
    const auto mt = mesh::build_frame(h, key, mesh::kPortText, std::vector<uint8_t>(text.begin(), text.end()));
    const auto& a = log.add(mt, -100, 5, false, 1.0, 0x2B, 250000);
    CHECK(a.decoded.protocol == decoder::Protocol::Meshtastic);
    CHECK(a.decoded.summary.find("ciao log") != std::string::npos);
    // MeshCore Public channel message.
    const auto mc = decoder::meshcore::encode_group_text(decoder::meshcore::public_channel(), 1764770000u, "Sim", "hello mc");
    const auto& b = log.add(mc, -110, -3, false, 2.0, 0x12, 62500);
    CHECK(b.decoded.protocol == decoder::Protocol::MeshCore);
    CHECK(b.decoded.summary.find("hello mc") != std::string::npos);
    // LoRaWAN unconfirmed data up (TTN DevAddr).
    const std::vector<uint8_t> lw = {0x40, 0x2C, 0x1A, 0x0B, 0x26, 0x80, 0x05, 0x00, 0x01, 1, 2, 3, 4, 5, 6, 7, 8};
    const auto& d = log.add(lw, -115, -8, false, 3.0, 0x34, 125000);
    CHECK(d.decoded.protocol == decoder::Protocol::LoRaWAN);
    const auto& e = log.add({0x01, 0x02}, -120, -10, true, 4.0, 0x34, 125000);
    CHECK(e.crc_error && e.decoded.summary.rfind("[CRC]", 0) == 0);
    CHECK(log.total() == 4 && log.count(decoder::Protocol::Meshtastic) == 1 && log.count(decoder::Protocol::MeshCore) == 1);
    for (int i = 0; i < 200; ++i) log.add({0x00}, -120, 0, false, 5.0, 0x34, 125000);
    CHECK(log.entries().size() == mesh::PacketLog::kMax);
    CHECK(std::string(mesh::protocol_tag(decoder::Protocol::LoRaWAN)) == "LW");
    log.clear();
    CHECK(log.entries().empty() && log.total() == 0);
    // Presets: the MeshCore / LoRaWAN entries carry their sync word and preamble.
    std::size_t n = 0;
    const auto* p = mesh::presets(n);
    bool narrow = false;
    for (std::size_t i = 0; i < n; ++i) {
        const auto m = mesh::preset_modem(p[i]);
        if (std::string(p[i].label) == "MeshCore EU Narrow")
            narrow = m.sync_word == 0x12 && m.preamble == 32 && m.bandwidth_hz == 62500 && m.spreading_factor == 8;
        if (std::string(p[i].protocol) == "Meshtastic") CHECK(m.sync_word == 0x2B && m.preamble == 16);
    }
    CHECK(narrow);
}

int main() {
    test_adsb_vectors();
    test_packet_log();
    test_adsb_surveillance();
    test_icao_country();
    test_adsbdb();
    test_adsb_encode_and_demod();
    test_adsb_trail();
    test_aes();
    test_meshtastic();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
