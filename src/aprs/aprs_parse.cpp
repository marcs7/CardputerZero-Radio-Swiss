/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "aprs_parse.h"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace aprs {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kEarthRadiusKm = 6371.0088;

std::string trim(const std::string& s) {
    std::size_t a = 0;
    std::size_t b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

// "DDMM.hhN" (8 chars). Ambiguity spaces count as '0' (lower-left of the box, as
// most decoders do).
bool parse_lat(const std::string& s, double& out) {
    if (s.size() != 8 || s[4] != '.') return false;
    std::string d = s;
    for (int i = 0; i < 7; ++i) {
        if (i == 4) continue;
        if (d[static_cast<std::size_t>(i)] == ' ') d[static_cast<std::size_t>(i)] = '0';
        if (!is_digit(d[static_cast<std::size_t>(i)])) return false;
    }
    const char hemi = static_cast<char>(std::toupper(static_cast<unsigned char>(d[7])));
    if (hemi != 'N' && hemi != 'S') return false;
    const int deg = (d[0] - '0') * 10 + (d[1] - '0');
    const double min = std::atof(d.substr(2, 5).c_str());
    if (deg > 90 || min >= 60.0) return false;
    out = deg + min / 60.0;
    if (hemi == 'S') out = -out;
    return true;
}

// "DDDMM.hhE" (9 chars).
bool parse_lon(const std::string& s, double& out) {
    if (s.size() != 9 || s[5] != '.') return false;
    std::string d = s;
    for (int i = 0; i < 8; ++i) {
        if (i == 5) continue;
        if (d[static_cast<std::size_t>(i)] == ' ') d[static_cast<std::size_t>(i)] = '0';
        if (!is_digit(d[static_cast<std::size_t>(i)])) return false;
    }
    const char hemi = static_cast<char>(std::toupper(static_cast<unsigned char>(d[8])));
    if (hemi != 'E' && hemi != 'W') return false;
    const int deg = (d[0] - '0') * 100 + (d[1] - '0') * 10 + (d[2] - '0');
    const double min = std::atof(d.substr(3, 5).c_str());
    if (deg > 180 || min >= 60.0) return false;
    out = deg + min / 60.0;
    if (hemi == 'W') out = -out;
    return true;
}

bool is_base91(char c) {
    return c >= '!' && c <= '{';
}

bool is_compressed_table(char c) {
    return c == '/' || c == '\\' || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'j');
}

// Parses a position at body[0..]; returns the number of bytes consumed (0 on failure).
std::size_t parse_position(const std::string& body, Decoded& d) {
    if (body.size() >= 19 && (is_digit(body[0]) || body[0] == ' ')) {
        double lat = 0;
        double lon = 0;
        if (!parse_lat(body.substr(0, 8), lat) || !parse_lon(body.substr(9, 9), lon)) {
            return 0;
        }
        d.latitude = lat;
        d.longitude = lon;
        d.symbol_table = body[8];
        d.symbol_code = body[18];
        d.has_position = true;
        std::size_t used = 19;
        // Course/speed extension "CCC/SSS".
        if (body.size() >= used + 7 && body[used + 3] == '/' && is_digit(body[used]) &&
            is_digit(body[used + 1]) && is_digit(body[used + 2]) && is_digit(body[used + 4]) &&
            is_digit(body[used + 5]) && is_digit(body[used + 6])) {
            const int course = std::atoi(body.substr(used, 3).c_str());
            const int speed = std::atoi(body.substr(used + 4, 3).c_str());
            if (course >= 1 && course <= 360) d.course = course;
            if (course > 0 || speed > 0) d.speed_kmh = static_cast<int>(std::lround(speed * 1.852));
        }
        return used;
    }
    if (body.size() >= 13 && is_compressed_table(body[0])) {
        for (int i = 1; i <= 8; ++i) {
            if (!is_base91(body[static_cast<std::size_t>(i)])) return 0;
        }
        const auto b91 = [&](std::size_t off) {
            long v = 0;
            for (std::size_t i = 0; i < 4; ++i) v = v * 91 + (static_cast<unsigned char>(body[off + i]) - 33);
            return v;
        };
        d.latitude = 90.0 - static_cast<double>(b91(1)) / 380926.0;
        d.longitude = -180.0 + static_cast<double>(b91(5)) / 190463.0;
        char table = body[0];
        if (table >= 'a' && table <= 'j') table = static_cast<char>('0' + (table - 'a'));
        d.symbol_table = table;
        d.symbol_code = body[9];
        d.compressed = true;
        d.has_position = d.latitude >= -90.0 && d.latitude <= 90.0 && d.longitude >= -180.0 &&
                         d.longitude <= 180.0;
        const unsigned char c = static_cast<unsigned char>(body[10]);
        const unsigned char s = static_cast<unsigned char>(body[11]);
        const unsigned char t = static_cast<unsigned char>(body[12]);
        if (c != ' ' && t >= 33) {
            const bool altitude = ((t - 33) & 0x18) == 0x10;
            if (!altitude && c >= '!' && c <= 'z' && s >= 33) {
                const int course = (c - 33) * 4;
                d.course = course == 0 ? -1 : course;
                d.speed_kmh = static_cast<int>(std::lround((std::pow(1.08, s - 33) - 1.0) * 1.852));
            }
        }
        return 13;
    }
    return 0;
}

// Mic-E destination digit for the latitude (APRS 1.0.1 chapter 10, table "Mic-E
// destination address field encoding"). Returns -1 when invalid.
int mice_lat_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'J') return c - 'A';
    if (c >= 'P' && c <= 'Y') return c - 'P';
    if (c == 'K' || c == 'L' || c == 'Z') return 0;  // ambiguity (space)
    return -1;
}

bool decode_mice(const Packet& p, Decoded& d) {
    const std::string dest = base_call(p.destination);
    const std::string& info = p.info;
    if (dest.size() != 6 || info.size() < 9) return false;
    int digits[6];
    for (int i = 0; i < 6; ++i) {
        digits[i] = mice_lat_digit(dest[static_cast<std::size_t>(i)]);
        if (digits[i] < 0) return false;
    }
    const auto upper_half = [&](int i) {
        const char c = dest[static_cast<std::size_t>(i)];
        return (c >= 'P' && c <= 'Z');
    };
    double lat = digits[0] * 10 + digits[1] + (digits[2] * 10 + digits[3] + (digits[4] * 10 + digits[5]) / 100.0) / 60.0;
    if (!upper_half(3)) lat = -lat;  // 4th char: P-Z = North
    const bool lon_offset = upper_half(4);
    const bool west = upper_half(5);

    const auto u = [&](std::size_t i) { return static_cast<int>(static_cast<unsigned char>(info[i])) - 28; };
    int lon_deg = u(1);
    if (lon_offset) lon_deg += 100;
    if (lon_deg >= 180 && lon_deg <= 189) lon_deg -= 80;
    else if (lon_deg >= 190 && lon_deg <= 199) lon_deg -= 190;
    int lon_min = u(2);
    if (lon_min >= 60) lon_min -= 60;
    const int lon_hun = u(3);
    if (lon_deg < 0 || lon_deg > 179 || lon_min < 0 || lon_min > 59 || lon_hun < 0 || lon_hun > 99) return false;
    double lon = lon_deg + (lon_min + lon_hun / 100.0) / 60.0;
    if (west) lon = -lon;
    if (lat < -90 || lat > 90) return false;

    const int sp = u(4);
    const int dc = u(5);
    const int se = u(6);
    int speed = sp * 10 + dc / 10;
    int course = (dc % 10) * 100 + se;
    if (speed >= 800) speed -= 800;
    if (course >= 400) course -= 400;
    d.speed_kmh = speed >= 0 ? static_cast<int>(std::lround(speed * 1.852)) : -1;
    d.course = (course > 0 && course <= 360) ? course : -1;
    d.symbol_code = info[7];
    d.symbol_table = info[8];
    d.latitude = lat;
    d.longitude = lon;
    d.has_position = true;
    d.comment = trim(info.substr(9));
    return true;
}

void decode_into(const Packet& p, Decoded& d, int depth) {
    const std::string& info = p.info;
    if (info.empty()) {
        d.type = InfoType::Unknown;
        return;
    }
    const char t = info[0];
    switch (t) {
        case '!':
        case '=': {
            d.type = InfoType::Position;
            const std::size_t used = parse_position(info.substr(1), d);
            if (used) d.comment = trim(info.substr(1 + used));
            break;
        }
        case '/':
        case '@': {
            d.type = InfoType::Position;
            if (info.size() > 8) {
                const std::size_t used = parse_position(info.substr(8), d);
                if (used) d.comment = trim(info.substr(8 + used));
            }
            break;
        }
        case '`':
        case '\'':
        case 0x1C:
        case 0x1D:
            d.type = InfoType::MicE;
            decode_mice(p, d);
            break;
        case ';': {
            d.type = InfoType::Object;
            if (info.size() >= 18) {
                d.name = trim(info.substr(1, 9));
                d.killed = info[10] == '_';
                const std::size_t used = parse_position(info.substr(18), d);
                if (used) d.comment = trim(info.substr(18 + used));
            }
            break;
        }
        case ')': {
            d.type = InfoType::Item;
            const auto end = info.find_first_of("!_", 1);
            if (end != std::string::npos && end >= 4 && end <= 10) {
                d.name = info.substr(1, end - 1);
                d.killed = info[end] == '_';
                const std::size_t used = parse_position(info.substr(end + 1), d);
                if (used) d.comment = trim(info.substr(end + 1 + used));
            }
            break;
        }
        case ':':
            d.type = InfoType::Message;
            if (info.size() >= 11 && info[10] == ':') {
                d.addressee = trim(info.substr(1, 9));
                d.text = info.substr(11);
            }
            break;
        case '>':
            d.type = InfoType::Status;
            d.text = trim(info.substr(1));
            break;
        case '_':
            d.type = InfoType::Weather;
            break;
        case 'T':
            d.type = info.size() > 1 && info[1] == '#' ? InfoType::Telemetry : InfoType::Other;
            break;
        case '?':
            d.type = InfoType::Query;
            break;
        case '<':
            d.type = InfoType::Capabilities;
            break;
        case '$':
            d.type = InfoType::Nmea;
            break;
        case '}': {
            Packet inner;
            if (depth < 2 && parse_tnc2(info.substr(1), inner)) {
                decode_into(inner, d, depth + 1);
                if (d.type == InfoType::Unknown) d.type = InfoType::ThirdParty;
            } else {
                d.type = InfoType::ThirdParty;
            }
            break;
        }
        default:
            d.type = InfoType::Other;
            break;
    }
}

} // namespace

const char* info_type_name(InfoType type) {
    switch (type) {
        case InfoType::Position: return "Position";
        case InfoType::MicE: return "Mic-E";
        case InfoType::Object: return "Object";
        case InfoType::Item: return "Item";
        case InfoType::Message: return "Message";
        case InfoType::Status: return "Status";
        case InfoType::Weather: return "Weather";
        case InfoType::Telemetry: return "Telemetry";
        case InfoType::Query: return "Query";
        case InfoType::ThirdParty: return "3rd party";
        case InfoType::Capabilities: return "Capabilities";
        case InfoType::Nmea: return "NMEA";
        case InfoType::Other: return "Other";
        default: return "Unknown";
    }
}

Decoded decode(const Packet& packet) {
    Decoded d;
    decode_into(packet, d, 0);
    if (d.symbol_code == '_' && d.type == InfoType::Position) {
        // Position with weather symbol: still a position, but flag it in the text.
        if (d.text.empty()) d.text = "weather";
    }
    return d;
}

double distance_km(double lat1, double lon1, double lat2, double lon2) {
    const double p1 = lat1 * kPi / 180.0;
    const double p2 = lat2 * kPi / 180.0;
    const double dp = (lat2 - lat1) * kPi / 180.0;
    const double dl = (lon2 - lon1) * kPi / 180.0;
    const double a = std::sin(dp / 2) * std::sin(dp / 2) +
                     std::cos(p1) * std::cos(p2) * std::sin(dl / 2) * std::sin(dl / 2);
    return 2.0 * kEarthRadiusKm * std::atan2(std::sqrt(a), std::sqrt(1.0 - a));
}

double bearing_deg(double lat1, double lon1, double lat2, double lon2) {
    const double p1 = lat1 * kPi / 180.0;
    const double p2 = lat2 * kPi / 180.0;
    const double dl = (lon2 - lon1) * kPi / 180.0;
    const double y = std::sin(dl) * std::cos(p2);
    const double x = std::cos(p1) * std::sin(p2) - std::sin(p1) * std::cos(p2) * std::cos(dl);
    double b = std::atan2(y, x) * 180.0 / kPi;
    if (b < 0) b += 360.0;
    return b;
}

const char* compass_point(double bearing) {
    static constexpr const char* kPoints[] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
    int idx = static_cast<int>(std::floor((bearing + 22.5) / 45.0)) % 8;
    if (idx < 0) idx += 8;
    return kPoints[idx];
}

const char* symbol_name(char table, char code) {
    const bool primary = table == '/';
    switch (code) {
        case '>': return "car";
        case '-': return primary ? "house" : "house";
        case '#': return "digi";
        case '&': return primary ? "gateway" : "iGate";
        case '_': return "weather";
        case '[': return "person";
        case 'k': return "truck";
        case 'u': return "truck";
        case 'v': return "van";
        case 'j': return "jeep";
        case 'b': return "bike";
        case '<': return "motorbike";
        case 'Y': return "yacht";
        case 's': return "ship";
        case 'O': return "balloon";
        case '^': return "aircraft";
        case 'X': return "heli";
        case 'R': return "RV";
        case 'r': return primary ? "antenna" : "restroom";
        case 'y': return "yagi";
        case 'a': return primary ? "ambulance" : "ARRL";
        case 'f': return "fire";
        case 'U': return "bus";
        case 'l': return "laptop";
        case '$': return primary ? "phone" : "bank";
        case 'n': return primary ? "node" : "triangle";
        case 'E': return "eyeball";
        case '\'': return "plane";
        case 'p': return "dog";
        case 'L': return "logged";
        case 'I': return "TCP/IP";
        case 'Q': return "quake";
        case 'm': return "mic-rep";
        default: return "";
    }
}

std::string format_latitude(double lat) {
    const char hemi = lat < 0 ? 'S' : 'N';
    long hundredths = std::lround(std::fabs(lat) * 6000.0);  // minutes * 100
    if (hundredths > 90L * 6000L) hundredths = 90L * 6000L;
    const long deg = hundredths / 6000;
    const long rem = hundredths % 6000;
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%02ld%02ld.%02ld%c", deg, rem / 100, rem % 100, hemi);
    return buf;
}

std::string format_longitude(double lon) {
    const char hemi = lon < 0 ? 'W' : 'E';
    long hundredths = std::lround(std::fabs(lon) * 6000.0);
    if (hundredths > 180L * 6000L) hundredths = 180L * 6000L;
    const long deg = hundredths / 6000;
    const long rem = hundredths % 6000;
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%03ld%02ld.%02ld%c", deg, rem / 100, rem % 100, hemi);
    return buf;
}

std::string format_position(double lat, double lon, char table, char code,
                            const std::string& comment, bool messaging) {
    std::string out;
    out.push_back(messaging ? '=' : '!');
    out += format_latitude(lat);
    out.push_back(table);
    out += format_longitude(lon);
    out.push_back(code);
    out += comment;
    return out;
}

std::string maidenhead(double lat, double lon) {
    double x = lon + 180.0;
    double y = lat + 90.0;
    if (x < 0) x = 0;
    if (x >= 360) x = 359.9999;
    if (y < 0) y = 0;
    if (y >= 180) y = 179.9999;
    std::string out(6, ' ');
    out[0] = static_cast<char>('A' + static_cast<int>(x / 20));
    out[1] = static_cast<char>('A' + static_cast<int>(y / 10));
    out[2] = static_cast<char>('0' + static_cast<int>(std::fmod(x, 20) / 2));
    out[3] = static_cast<char>('0' + static_cast<int>(std::fmod(y, 10)));
    out[4] = static_cast<char>('a' + static_cast<int>(std::fmod(x, 2) * 12));
    out[5] = static_cast<char>('a' + static_cast<int>(std::fmod(y, 1) * 24));
    return out;
}

} // namespace aprs
