/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * References: ICAO Annex 10 vol. IV, DO-260B; "The 1090 MHz Riddle" (Junzi Sun) for
 * the CPR formulas and the test messages.
 */

#include "modes.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace adsb {
namespace {

constexpr uint32_t kPoly = 0xFFF409;
constexpr double kPi = 3.14159265358979323846;
const char kCharset[] = "#ABCDEFGHIJKLMNOPQRSTUVWXYZ##### ###############0123456789######";

uint32_t bits_at(const Frame& f, std::size_t first, std::size_t count) {  // 1-based first bit
    uint32_t v = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t b = first - 1 + i;
        v = (v << 1) | ((f[b / 8] >> (7 - b % 8)) & 1u);
    }
    return v;
}

void set_bits(Frame& f, std::size_t first, std::size_t count, uint32_t value) {
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t b = first - 1 + i;
        const bool bit = (value >> (count - 1 - i)) & 1u;
        if (bit) f[b / 8] |= static_cast<uint8_t>(0x80 >> (b % 8));
        else f[b / 8] &= static_cast<uint8_t>(~(0x80 >> (b % 8)));
    }
}

double modp(double x, double y) {
    const double r = std::fmod(x, y);
    return r < 0 ? r + y : r;
}

void finish(Frame& f) {
    const uint32_t crc = crc24(f.data(), kLongBits - 24);
    f[11] = static_cast<uint8_t>(crc >> 16);
    f[12] = static_cast<uint8_t>(crc >> 8);
    f[13] = static_cast<uint8_t>(crc);
}

void header(Frame& f, uint32_t icao) {
    f.fill(0);
    f[0] = 0x8D;  // DF17, CA5
    f[1] = static_cast<uint8_t>(icao >> 16);
    f[2] = static_cast<uint8_t>(icao >> 8);
    f[3] = static_cast<uint8_t>(icao);
}

} // namespace

uint32_t crc24(const uint8_t* data, std::size_t bits) {
    uint32_t crc = 0;
    for (std::size_t i = 0; i < bits; ++i) {
        const uint32_t bit = (data[i / 8] >> (7 - i % 8)) & 1u;
        const uint32_t top = (crc >> 23) & 1u;
        crc = (crc << 1) & 0xFFFFFF;
        if (top ^ bit) crc ^= kPoly;
    }
    return crc;
}

uint32_t crc_residual(const uint8_t* data, std::size_t bits) {
    const std::size_t bytes = bits / 8;
    const uint32_t parity = (static_cast<uint32_t>(data[bytes - 3]) << 16) |
                            (static_cast<uint32_t>(data[bytes - 2]) << 8) | data[bytes - 1];
    return crc24(data, bits - 24) ^ parity;
}

bool parse_hex(const std::string& hex, Frame& out, std::size_t& bits) {
    if (hex.size() != 28 && hex.size() != 14) return false;
    out.fill(0);
    for (std::size_t i = 0; i < hex.size(); i += 2) {
        unsigned v = 0;
        if (std::sscanf(hex.c_str() + i, "%2x", &v) != 1) return false;
        out[i / 2] = static_cast<uint8_t>(v);
    }
    bits = hex.size() * 4;
    return true;
}

std::string to_hex(const Frame& f, std::size_t bits) {
    std::string s;
    char b[3];
    for (std::size_t i = 0; i < bits / 8; ++i) {
        std::snprintf(b, sizeof(b), "%02X", f[i]);
        s += b;
    }
    return s;
}

std::string icao_hex(uint32_t icao) {
    char b[8];
    std::snprintf(b, sizeof(b), "%06X", icao & 0xFFFFFF);
    return b;
}

std::size_t frame_bits(const Frame& f) {
    return (f[0] >> 3) >= 16 ? kLongBits : kShortBits;
}

int decode_id13(uint32_t id) {
    // C1 A1 C2 A2 C4 A4 X B1 D1 B2 D2 B4 D4, MSB first
    auto bit = [&](int n) { return static_cast<int>((id >> n) & 1u); };
    const int a = bit(11) | bit(9) << 1 | bit(7) << 2;
    const int b = bit(5) | bit(3) << 1 | bit(1) << 2;
    const int c = bit(12) | bit(10) << 1 | bit(8) << 2;
    const int d = bit(4) | bit(2) << 1 | bit(0) << 2;
    return a * 1000 + b * 100 + c * 10 + d;
}

bool decode_ac13(uint32_t ac, int& altitude_ft) {
    if (ac == 0 || (ac & 0x40) || !(ac & 0x10)) return false;  // M=1 metric, Q=0 Gillham
    const uint32_t n = ((ac & 0x1F80) >> 2) | ((ac & 0x20) >> 1) | (ac & 0x0F);
    altitude_ft = static_cast<int>(n) * 25 - 1000;
    return true;
}

const char* category_name(int tc, int cat) {
    if (cat == 0) return "";
    static const char* kA[] = {"", "Light", "Small", "Large", "High vortex", "Heavy", "High performance", "Rotorcraft"};
    static const char* kB[] = {"", "Glider", "Lighter than air", "Parachutist", "Ultralight", "", "UAV", "Space vehicle"};
    static const char* kC[] = {"", "Emergency vehicle", "", "Service vehicle", "Obstacle", "Obstacle", "Obstacle", "Obstacle"};
    if (cat < 0 || cat > 7) return "";
    if (tc == 4) return kA[cat];
    if (tc == 3) return kB[cat];
    if (tc == 2) return kC[cat];
    return "";
}

const char* emergency_name(int s) {
    static const char* k[] = {"", "Emergency", "Medical", "Minimum fuel", "No comms", "Unlawful interference",
                              "Downed aircraft", "Reserved"};
    return s >= 0 && s <= 7 ? k[s] : "";
}

bool is_emergency_squawk(int sq) {
    return sq == 7500 || sq == 7600 || sq == 7700;
}

std::string emergency_alert(const Aircraft& a) {
    const bool squawk_em = a.has_squawk && is_emergency_squawk(a.squawk);
    if (!squawk_em && a.emergency <= 0) {
        return {};
    }
    std::string callsign = a.callsign;
    if (callsign.empty()) {
        char icao_buf[8];
        std::snprintf(icao_buf, sizeof(icao_buf), "%06X", a.icao);
        callsign = icao_buf;
    }
    char buf[128];
    if (squawk_em) {
        const char* name = a.squawk == 7700 ? "general emergency"
                         : a.squawk == 7600 ? "communication failure"
                                              : "hijack";
        std::snprintf(buf, sizeof(buf), "EMERGENCY %s squawk %d (%s)", callsign.c_str(), a.squawk, name);
        return buf;
    }
    const char* state = emergency_name(a.emergency);
    std::snprintf(buf, sizeof(buf), "EMERGENCY %s (%s)", callsign.c_str(), state[0] ? state : "unknown");
    return buf;
}

Message decode(const Frame& f, std::size_t bits) {
    Message m;
    m.df = static_cast<int>(bits_at(f, 1, 5));
    if (bits != frame_bits(f)) return m;
    if (m.df == 4 || m.df == 5 || m.df == 20 || m.df == 21) {
        m.from_parity = true;
        m.valid = true;
        m.icao = crc_residual(f.data(), bits);
        const uint32_t fs = bits_at(f, 6, 3);
        if (fs <= 3) {
            m.has_ground = true;
            m.on_ground = fs == 1 || fs == 3;
        }
        const uint32_t field = bits_at(f, 20, 13);
        if (m.df == 4 || m.df == 20) {
            m.has_altitude = decode_ac13(field, m.altitude_ft);
        } else {
            m.squawk = decode_id13(field);
            m.has_squawk = true;
        }
        return m;
    }
    if (m.df == 11) {
        if ((crc_residual(f.data(), bits) & ~0x7Fu) != 0) return m;  // low bits: interrogator id
        m.valid = true;
        m.icao = bits_at(f, 9, 24);
        const uint32_t ca = bits_at(f, 6, 3);
        if (ca == 4 || ca == 5) {
            m.has_ground = true;
            m.on_ground = ca == 4;
        }
        return m;
    }
    if (m.df != 17 && m.df != 18) return m;
    if (crc_residual(f.data(), bits) != 0) return m;
    m.valid = true;
    m.icao = bits_at(f, 9, 24);
    if (m.df == 17) {
        const uint32_t ca = bits_at(f, 6, 3);
        if (ca == 4 || ca == 5) {
            m.has_ground = true;
            m.on_ground = ca == 4;
        }
    }
    m.type_code = static_cast<int>(bits_at(f, 33, 5));
    const int tc = m.type_code;
    if (tc >= 5 && tc <= 8) {
        m.has_ground = true;  // surface position (position itself needs a surface CPR decode)
        m.on_ground = true;
    } else if (tc == 28 && bits_at(f, 38, 3) == 1) {
        m.emergency = static_cast<int>(bits_at(f, 41, 3));
        m.squawk = decode_id13(bits_at(f, 44, 13));
        m.has_squawk = true;
    }
    if (tc >= 1 && tc <= 4) {
        m.category = static_cast<int>(bits_at(f, 38, 3));
        std::string cs;
        for (int i = 0; i < 8; ++i) cs += kCharset[bits_at(f, 41 + i * 6, 6)];
        while (!cs.empty() && (cs.back() == ' ' || cs.back() == '#')) cs.pop_back();
        m.callsign = cs;
    } else if (tc >= 9 && tc <= 18) {
        m.has_ground = true;
        m.on_ground = false;
        const uint32_t alt = bits_at(f, 41, 12);
        if (alt != 0) {
            const bool q = (alt >> 4) & 1u;
            if (q) {
                const uint32_t n = ((alt >> 5) << 4) | (alt & 0xF);
                m.altitude_ft = static_cast<int>(n) * 25 - 1000;
                m.has_altitude = true;
            }
        }
        m.odd = bits_at(f, 54, 1) != 0;
        m.cpr_lat = bits_at(f, 55, 17);
        m.cpr_lon = bits_at(f, 72, 17);
        m.has_position = true;
    } else if (tc == 19) {
        const int st = static_cast<int>(bits_at(f, 38, 3));
        if (st == 1 || st == 2) {
            const int mult = st == 2 ? 4 : 1;
            const int dew = static_cast<int>(bits_at(f, 46, 1));
            const int vew = static_cast<int>(bits_at(f, 47, 10));
            const int dns = static_cast<int>(bits_at(f, 57, 1));
            const int vns = static_cast<int>(bits_at(f, 58, 10));
            if (vew != 0 && vns != 0) {
                const double vx = (dew ? -1.0 : 1.0) * (vew - 1) * mult;
                const double vy = (dns ? -1.0 : 1.0) * (vns - 1) * mult;
                m.speed_kt = std::sqrt(vx * vx + vy * vy);
                m.heading_deg = modp(std::atan2(vx, vy) * 180.0 / kPi, 360.0);
                m.has_velocity = true;
            }
        } else if (st == 3 || st == 4) {
            if (bits_at(f, 46, 1)) {
                m.heading_deg = bits_at(f, 47, 10) * 360.0 / 1024.0;
                const int as = static_cast<int>(bits_at(f, 58, 10));
                if (as != 0) {
                    m.speed_kt = (as - 1) * (st == 4 ? 4 : 1);
                    m.has_velocity = true;
                }
            }
        }
        const int svr = static_cast<int>(bits_at(f, 69, 1));
        const int vr = static_cast<int>(bits_at(f, 70, 9));
        if (vr != 0) m.vertical_rate_fpm = (svr ? -1 : 1) * (vr - 1) * 64;
    }
    return m;
}

int cpr_nl(double lat) {
    lat = std::fabs(lat);
    if (lat == 0) return 59;
    if (lat == 87) return 2;
    if (lat > 87) return 1;
    const double nz = 15.0;
    const double a = 1.0 - std::cos(kPi / (2.0 * nz));
    const double b = std::pow(std::cos(kPi / 180.0 * lat), 2.0);
    return static_cast<int>(std::floor(2.0 * kPi / std::acos(1.0 - a / b)));
}

bool cpr_global(uint32_t lat_even, uint32_t lon_even, uint32_t lat_odd, uint32_t lon_odd, bool latest_odd,
                double& lat, double& lon) {
    const double s = 131072.0;
    const double le = lat_even / s, lo = lat_odd / s, ge = lon_even / s, go = lon_odd / s;
    const double dlat_e = 360.0 / 60.0, dlat_o = 360.0 / 59.0;
    const double j = std::floor(59.0 * le - 60.0 * lo + 0.5);
    double lat_e = dlat_e * (modp(j, 60.0) + le);
    double lat_o = dlat_o * (modp(j, 59.0) + lo);
    if (lat_e >= 270.0) lat_e -= 360.0;
    if (lat_o >= 270.0) lat_o -= 360.0;
    if (cpr_nl(lat_e) != cpr_nl(lat_o)) return false;  // different zones: wait for a new pair
    lat = latest_odd ? lat_o : lat_e;
    const int nl = cpr_nl(lat);
    const int ni = std::max(nl - (latest_odd ? 1 : 0), 1);
    const double m = std::floor(ge * (nl - 1) - go * nl + 0.5);
    const double dlon = 360.0 / ni;
    lon = dlon * (modp(m, ni) + (latest_odd ? go : ge));
    if (lon >= 180.0) lon -= 360.0;
    return true;
}

void cpr_local(uint32_t cpr_lat, uint32_t cpr_lon, bool odd, double ref_lat, double ref_lon, double& lat,
               double& lon) {
    const double s = 131072.0;
    const double dlat = 360.0 / (odd ? 59.0 : 60.0);
    const double y = cpr_lat / s;
    const double j = std::floor(ref_lat / dlat) + std::floor(modp(ref_lat, dlat) / dlat - y + 0.5);
    lat = dlat * (j + y);
    const int ni = std::max(cpr_nl(lat) - (odd ? 1 : 0), 1);
    const double dlon = 360.0 / ni;
    const double x = cpr_lon / s;
    const double m = std::floor(ref_lon / dlon) + std::floor(modp(ref_lon, dlon) / dlon - x + 0.5);
    lon = dlon * (m + x);
}

void cpr_encode(double lat, double lon, bool odd, uint32_t& cpr_lat, uint32_t& cpr_lon) {
    const double s = 131072.0;
    const double dlat = 360.0 / (odd ? 59.0 : 60.0);
    const double yz = std::floor(s * modp(lat, dlat) / dlat + 0.5);
    const double rlat = dlat * (yz / s + std::floor(lat / dlat));
    const int ni = std::max(cpr_nl(rlat) - (odd ? 1 : 0), 1);
    const double dlon = 360.0 / ni;
    const double xz = std::floor(s * modp(lon, dlon) / dlon + 0.5);
    cpr_lat = static_cast<uint32_t>(modp(yz, s));
    cpr_lon = static_cast<uint32_t>(modp(xz, s));
}

Frame encode_identification(uint32_t icao, const std::string& callsign, int category) {
    Frame f;
    header(f, icao);
    set_bits(f, 33, 5, 4);
    set_bits(f, 38, 3, static_cast<uint32_t>(category));
    for (int i = 0; i < 8; ++i) {
        const char c = i < static_cast<int>(callsign.size()) ? callsign[static_cast<std::size_t>(i)] : ' ';
        uint32_t code = 32;
        for (uint32_t k = 0; k < 64; ++k) {
            if (kCharset[k] == c && c != '#') {
                code = k;
                break;
            }
        }
        set_bits(f, 41 + static_cast<std::size_t>(i) * 6, 6, code);
    }
    finish(f);
    return f;
}

namespace {
uint32_t encode_id13(int squawk) {
    const int a = squawk / 1000 % 10, b = squawk / 100 % 10, cc = squawk / 10 % 10, d = squawk % 10;
    auto bit = [](int v, int n) { return static_cast<uint32_t>((v >> n) & 1); };
    return bit(cc, 0) << 12 | bit(a, 0) << 11 | bit(cc, 1) << 10 | bit(a, 1) << 9 | bit(cc, 2) << 8 | bit(a, 2) << 7 |
           bit(b, 0) << 5 | bit(d, 0) << 4 | bit(b, 1) << 3 | bit(d, 1) << 2 | bit(b, 2) << 1 | bit(d, 2);
}

Frame short_reply(int df, uint32_t field13, uint32_t icao) {
    Frame f{};
    set_bits(f, 1, 5, static_cast<uint32_t>(df));
    set_bits(f, 20, 13, field13);
    const uint32_t ap = crc24(f.data(), kShortBits - 24) ^ (icao & 0xFFFFFF);
    f[4] = static_cast<uint8_t>(ap >> 16);
    f[5] = static_cast<uint8_t>(ap >> 8);
    f[6] = static_cast<uint8_t>(ap);
    return f;
}
} // namespace

Frame encode_emergency(uint32_t icao, int squawk, int emergency_state) {
    Frame f;
    header(f, icao);
    set_bits(f, 33, 5, 28);
    set_bits(f, 38, 3, 1);
    set_bits(f, 41, 3, static_cast<uint32_t>(emergency_state));
    set_bits(f, 44, 13, encode_id13(squawk));
    finish(f);
    return f;
}

Frame encode_identity_reply(uint32_t icao, int squawk) {
    return short_reply(5, encode_id13(squawk), icao);
}

Frame encode_altitude_reply(uint32_t icao, int altitude_ft) {
    const uint32_t n = static_cast<uint32_t>(std::max(0, (altitude_ft + 1000) / 25));
    const uint32_t ac = ((n >> 5) << 7) | (((n >> 4) & 1u) << 5) | (1u << 4) | (n & 0xF);
    return short_reply(4, ac, icao);
}

Frame encode_position(uint32_t icao, double lat, double lon, int altitude_ft, bool odd) {
    Frame f;
    header(f, icao);
    set_bits(f, 33, 5, 11);
    const uint32_t n = static_cast<uint32_t>(std::max(0, (altitude_ft + 1000) / 25));
    const uint32_t alt = ((n >> 4) << 5) | (1u << 4) | (n & 0xF);
    set_bits(f, 41, 12, alt);
    set_bits(f, 54, 1, odd ? 1 : 0);
    uint32_t clat = 0, clon = 0;
    cpr_encode(lat, lon, odd, clat, clon);
    set_bits(f, 55, 17, clat);
    set_bits(f, 72, 17, clon);
    finish(f);
    return f;
}

Frame encode_velocity(uint32_t icao, double speed_kt, double heading_deg, int vertical_rate_fpm) {
    Frame f;
    header(f, icao);
    set_bits(f, 33, 5, 19);
    set_bits(f, 38, 3, 1);
    const double h = heading_deg * kPi / 180.0;
    const double vx = speed_kt * std::sin(h);
    const double vy = speed_kt * std::cos(h);
    set_bits(f, 46, 1, vx < 0 ? 1 : 0);
    set_bits(f, 47, 10, static_cast<uint32_t>(std::lround(std::fabs(vx))) + 1);
    set_bits(f, 57, 1, vy < 0 ? 1 : 0);
    set_bits(f, 58, 10, static_cast<uint32_t>(std::lround(std::fabs(vy))) + 1);
    set_bits(f, 69, 1, vertical_rate_fpm < 0 ? 1 : 0);
    set_bits(f, 70, 9, static_cast<uint32_t>(std::abs(vertical_rate_fpm) / 64 + 1));
    finish(f);
    return f;
}

// ---------------------------------------------------------------- demodulator

void iq_to_magnitude(const uint8_t* iq, std::size_t pairs, std::vector<uint16_t>& mag) {
    static uint16_t table[256][256];
    static bool ready = false;
    if (!ready) {
        for (int i = 0; i < 256; ++i) {
            for (int q = 0; q < 256; ++q) {
                const double fi = (i - 127.5) / 128.0, fq = (q - 127.5) / 128.0;
                table[i][q] = static_cast<uint16_t>(std::min(65535.0, std::sqrt(fi * fi + fq * fq) * 46341.0));
            }
        }
        ready = true;
    }
    mag.resize(pairs);
    for (std::size_t k = 0; k < pairs; ++k) mag[k] = table[iq[2 * k]][iq[2 * k + 1]];
}

void frame_to_magnitude(const Frame& f, std::size_t bits, uint16_t high, uint16_t low, std::vector<uint16_t>& out) {
    // Preamble: pulses at 0, 1, 3.5 and 4.5 us -> samples 0, 2, 7, 9 at 2 MS/s.
    const std::size_t start = out.size();
    out.resize(start + 16 + bits * 2, low);
    for (int p : {0, 2, 7, 9}) out[start + static_cast<std::size_t>(p)] = high;
    for (std::size_t i = 0; i < bits; ++i) {
        const bool bit = (f[i / 8] >> (7 - i % 8)) & 1u;
        out[start + 16 + 2 * i + (bit ? 0 : 1)] = high;
    }
}

void Demodulator::feed(const uint16_t* mag, std::size_t count, std::vector<Frame>& out) {
    constexpr std::size_t kFrameSamples = 16 + kLongBits * 2;
    buf_.insert(buf_.end(), mag, mag + count);
    stats_.samples += count;
    if (buf_.size() < kFrameSamples + 1) return;
    const std::size_t limit = buf_.size() - kFrameSamples;
    std::size_t j = 0;
    while (j < limit) {
        const uint16_t* m = buf_.data() + j;
        // Pulses higher than the gaps around them (dump1090-style preamble check).
        if (!(m[0] > m[1] && m[1] < m[2] && m[2] > m[3] && m[3] < m[0] && m[4] < m[0] && m[5] < m[0] &&
              m[6] < m[0] && m[7] > m[8] && m[8] < m[9] && m[9] > m[6])) {
            ++j;
            continue;
        }
        const uint32_t high = (static_cast<uint32_t>(m[0]) + m[2] + m[7] + m[9]) / 6;
        if (m[4] >= high || m[5] >= high || m[11] >= high || m[12] >= high || m[13] >= high || m[14] >= high) {
            ++j;
            continue;
        }
        ++stats_.preambles;
        Frame f{};
        for (std::size_t i = 0; i < kLongBits; ++i) {
            const uint16_t a = m[16 + 2 * i], b = m[17 + 2 * i];
            if (a > b) f[i / 8] |= static_cast<uint8_t>(0x80 >> (i % 8));
        }
        const int df = f[0] >> 3;
        if ((df == 17 || df == 18) && crc_residual(f.data(), kLongBits) == 0) {
            ++stats_.frames;
            out.push_back(f);
            j += kFrameSamples;
            continue;
        }
        if (df == 11) {
            Frame s{};
            std::copy(f.begin(), f.begin() + 7, s.begin());
            if ((crc_residual(s.data(), kShortBits) & ~0x7Fu) == 0) {
                ++stats_.frames;
                out.push_back(s);
                j += 16 + kShortBits * 2;
                continue;
            }
        }
        if (df == 4 || df == 5 || df == 20 || df == 21) {
            // Unverifiable here: the tracker keeps it only for an aircraft it already knows.
            Frame s{};
            const std::size_t n = df >= 16 ? 14 : 7;
            std::copy(f.begin(), f.begin() + static_cast<std::ptrdiff_t>(n), s.begin());
            ++stats_.parity_frames;
            out.push_back(s);
            ++j;
            continue;
        }
        if (df == 17 || df == 18) ++stats_.bad_crc;
        ++j;
    }
    buf_.erase(buf_.begin(), buf_.begin() + static_cast<std::ptrdiff_t>(j));
}

// ---------------------------------------------------------------- tracker

void Tracker::set_reference(bool valid, double lat, double lon) {
    ref_valid_ = valid;
    ref_lat_ = lat;
    ref_lon_ = lon;
}

namespace {

// Adds the current position to the trail when it moved far enough or enough time passed.
void append_trail(Aircraft& a, double now_s) {
    constexpr double kMinMoveKm = 0.3;
    constexpr double kMinGapS = 20.0;
    if (!a.trail.empty()) {
        const auto& last = a.trail.back();
        const double dy = (a.lat - last.lat) * 111.2;
        const double dx = (a.lon - last.lon) * 111.2 * std::cos(a.lat * 3.14159265358979323846 / 180.0);
        if (dx * dx + dy * dy < kMinMoveKm * kMinMoveKm && now_s - last.t < kMinGapS) return;
    }
    if (a.trail.size() >= Aircraft::kTrailMax) a.trail.erase(a.trail.begin());
    a.trail.push_back({a.lat, a.lon, a.has_altitude ? a.altitude_ft : 0, now_s});
}

} // namespace

bool Tracker::update(const Message& m, double now_s) {
    if (!m.valid) return false;
    auto it = std::find_if(aircraft_.begin(), aircraft_.end(), [&](const Aircraft& a) { return a.icao == m.icao; });
    if (it == aircraft_.end() && m.from_parity) return false;
    ++messages_;
    if (it == aircraft_.end()) {
        aircraft_.push_back(Aircraft{});
        it = aircraft_.end() - 1;
        it->icao = m.icao;
    }
    Aircraft& a = *it;
    ++a.messages;
    a.last_seen_s = now_s;
    if (!m.callsign.empty()) a.callsign = m.callsign;
    if (m.type_code >= 1 && m.type_code <= 4) {
        a.type_code = m.type_code;
        a.category = m.category;
    }
    if (m.has_squawk) {
        a.has_squawk = true;
        a.squawk = m.squawk;
    }
    if (m.df == 17 || m.df == 18) {
        if (m.type_code == 28) a.emergency = m.emergency;
    }
    if (m.has_ground) {
        a.has_ground = true;
        a.on_ground = m.on_ground;
    }
    if (m.has_altitude) {
        a.altitude_ft = m.altitude_ft;
        a.has_altitude = true;
    }
    if (m.has_velocity) {
        a.speed_kt = m.speed_kt;
        a.heading_deg = m.heading_deg;
        a.vertical_rate_fpm = m.vertical_rate_fpm;
        a.has_velocity = true;
    }
    if (m.has_position) {
        if (m.odd) {
            a.have_odd = true;
            a.odd_lat = m.cpr_lat;
            a.odd_lon = m.cpr_lon;
            a.odd_t = now_s;
        } else {
            a.have_even = true;
            a.even_lat = m.cpr_lat;
            a.even_lon = m.cpr_lon;
            a.even_t = now_s;
        }
        double lat = 0, lon = 0;
        bool ok = false;
        if (a.have_even && a.have_odd && std::fabs(a.even_t - a.odd_t) <= 10.0) {
            ok = cpr_global(a.even_lat, a.even_lon, a.odd_lat, a.odd_lon, m.odd, lat, lon);
        }
        if (!ok && (a.has_position || ref_valid_)) {
            cpr_local(m.cpr_lat, m.cpr_lon, m.odd, a.has_position ? a.lat : ref_lat_, a.has_position ? a.lon : ref_lon_,
                      lat, lon);
            ok = true;
        }
        if (ok && std::fabs(lat) <= 90 && std::fabs(lon) <= 180) {
            a.lat = lat;
            a.lon = lon;
            a.has_position = true;
            append_trail(a, now_s);
        }
    }
    return true;
}

void Tracker::expire(double now_s, double max_age_s) {
    aircraft_.erase(std::remove_if(aircraft_.begin(), aircraft_.end(),
                                   [&](const Aircraft& a) { return now_s - a.last_seen_s > max_age_s; }),
                    aircraft_.end());
}

} // namespace adsb
