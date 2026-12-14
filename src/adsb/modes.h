/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Mode S / ADS-B (1090 MHz) in plain C++:
 *  - CRC-24 (polynomial 0xFFF409) and frame validation;
 *  - decoding of DF17/DF18 extended squitter: identification (callsign), airborne
 *    position (CPR, global even/odd and local decoding), airborne velocity;
 *  - a pulse-position demodulator for 2 MS/s magnitude samples (rtl_sdr output);
 *  - an aircraft table;
 *  - encoders for the same messages (used by the simulator and the tests).
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace adsb {

constexpr std::size_t kLongBits = 112;
constexpr std::size_t kShortBits = 56;
using Frame = std::array<uint8_t, 14>;

uint32_t crc24(const uint8_t* data, std::size_t bits_without_parity);
// Remainder of the whole frame (0 for a valid DF17/DF18).
uint32_t crc_residual(const uint8_t* data, std::size_t bits);
bool parse_hex(const std::string& hex, Frame& out, std::size_t& bits);
std::string to_hex(const Frame& f, std::size_t bits);

struct Message {
    bool valid{false};
    int df{0};
    uint32_t icao{0};
    int type_code{0};
    // identification
    std::string callsign;
    int category{0};
    // airborne position (raw CPR)
    bool has_position{false};
    bool odd{false};
    uint32_t cpr_lat{0};
    uint32_t cpr_lon{0};
    bool has_altitude{false};
    int altitude_ft{0};
    // velocity
    bool has_velocity{false};
    double speed_kt{0};
    double heading_deg{0};
    int vertical_rate_fpm{0};
    // DF4/5/20/21: the address comes out of the parity field, so the message is only
    // trustworthy for an aircraft already known from a CRC-checked frame.
    bool from_parity{false};
    // squawk (Mode A code, e.g. 7700) from DF5/DF21 or ADS-B emergency status (TC 28)
    bool has_squawk{false};
    int squawk{0};
    int emergency{0};  // TC 28 emergency state: 0 none, 1 general, 2 medical, 3 fuel, 4 comms, 5 unlawful...
    bool has_ground{false};
    bool on_ground{false};
};

// Frame length from the downlink format (DF >= 16 are 112-bit frames).
std::size_t frame_bits(const Frame& f);
// 13-bit identity (Gillham Mode A) field -> squawk as a decimal of its octal digits (7700).
int decode_id13(uint32_t id13);
// 13-bit altitude code (DF4/DF20); false for the Gillham (Q=0) or metric (M=1) encodings.
bool decode_ac13(uint32_t ac13, int& altitude_ft);
// Emitter category of identification messages (TC 1..4 + category), "" when not set.
const char* category_name(int type_code, int category);
const char* emergency_name(int state);
bool is_emergency_squawk(int squawk);

// Decodes a frame: DF17/DF18 (CRC checked), DF11 all-call (CRC checked, IID ignored) and
// DF4/5/20/21 surveillance replies (address from the parity, `from_parity` set).
Message decode(const Frame& f, std::size_t bits);

int cpr_nl(double lat);
// Global decoding from an even and an odd frame; `latest_odd` says which one is newer.
bool cpr_global(uint32_t lat_even, uint32_t lon_even, uint32_t lat_odd, uint32_t lon_odd, bool latest_odd,
                double& lat, double& lon);
// Local decoding of one frame against a reference position within ~180 NM.
void cpr_local(uint32_t cpr_lat, uint32_t cpr_lon, bool odd, double ref_lat, double ref_lon, double& lat,
               double& lon);
// CPR encoding (17-bit, airborne).
void cpr_encode(double lat, double lon, bool odd, uint32_t& cpr_lat, uint32_t& cpr_lon);

// Encoders: complete DF17 frames with parity.
Frame encode_identification(uint32_t icao, const std::string& callsign, int category = 3);
Frame encode_position(uint32_t icao, double lat, double lon, int altitude_ft, bool odd);
Frame encode_velocity(uint32_t icao, double speed_kt, double heading_deg, int vertical_rate_fpm);
Frame encode_emergency(uint32_t icao, int squawk, int emergency_state);
// Surveillance replies: DF5 identity / DF4 altitude, 56 bits, address overlaid on the parity.
Frame encode_identity_reply(uint32_t icao, int squawk);
Frame encode_altitude_reply(uint32_t icao, int altitude_ft);

// Demodulator: feeds magnitude samples at 2 MS/s, returns the valid frames found.
// Keeps the last samples of each block so frames crossing a block border are not lost.
class Demodulator {
public:
    struct Stats {
        uint64_t samples{0};
        uint32_t preambles{0};
        uint32_t frames{0};
        uint32_t bad_crc{0};
        uint32_t parity_frames{0};  // DF4/5/20/21 candidates, checked by the tracker
    };
    void feed(const uint16_t* mag, std::size_t count, std::vector<Frame>& out);
    const Stats& stats() const { return stats_; }

private:
    std::vector<uint16_t> buf_;
    Stats stats_;
};

// 8-bit unsigned IQ (rtl_sdr) -> magnitude, scaled to 0..65535.
void iq_to_magnitude(const uint8_t* iq, std::size_t pairs, std::vector<uint16_t>& mag);
// Synthesizes clean magnitude samples of a frame (preamble + PPM bits), for tests and the simulator.
void frame_to_magnitude(const Frame& f, std::size_t bits, uint16_t high, uint16_t low, std::vector<uint16_t>& out);

// Past position of an aircraft, for the trail on the map.
struct TrackPoint {
    double lat{0};
    double lon{0};
    int altitude_ft{0};  // 0 when unknown
    double t{0};         // tracker clock
};

struct Aircraft {
    static constexpr std::size_t kTrailMax = 64;
    uint32_t icao{0};
    std::string callsign;
    bool has_altitude{false};
    int altitude_ft{0};
    bool has_position{false};
    double lat{0};
    double lon{0};
    bool has_velocity{false};
    double speed_kt{0};
    double heading_deg{0};
    int vertical_rate_fpm{0};
    uint32_t messages{0};
    double last_seen_s{0};  // tracker clock
    int type_code{0};  // of the last identification message (with `category`)
    int category{0};
    bool has_squawk{false};
    int squawk{0};
    int emergency{0};
    bool has_ground{false};
    bool on_ground{false};
    // CPR state
    bool have_even{false}, have_odd{false};
    uint32_t even_lat{0}, even_lon{0}, odd_lat{0}, odd_lon{0};
    double even_t{0}, odd_t{0};
    // Decoded positions, oldest first (at most kTrailMax): a point is added when the
    // aircraft has moved at least 300 m or 20 s have passed since the last one.
    std::vector<TrackPoint> trail;
};

// User-visible alert for an emergency aircraft (e.g. "EMERGENCY IU5SIM squawk 7700 (general)").
// Returns "" when the aircraft is not in an emergency state.
std::string emergency_alert(const Aircraft& a);

class Tracker {
public:
    // `ref_*`: receiver position for local CPR decoding (optional).
    void set_reference(bool valid, double lat, double lon);
    // Returns false when the message was dropped (parity-addressed reply of an unknown aircraft).
    bool update(const Message& m, double now_s);
    void expire(double now_s, double max_age_s = 120.0);
    const std::vector<Aircraft>& aircraft() const { return aircraft_; }
    uint32_t messages() const { return messages_; }

private:
    std::vector<Aircraft> aircraft_;
    bool ref_valid_{false};
    double ref_lat_{0}, ref_lon_{0};
    uint32_t messages_{0};
};

std::string icao_hex(uint32_t icao);

} // namespace adsb
