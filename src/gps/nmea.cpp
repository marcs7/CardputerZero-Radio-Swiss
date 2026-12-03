/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "nmea.h"

#include <cmath>
#include <cstdlib>
#include <vector>

namespace gps {
namespace {

int hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

std::string strip_eol(const std::string& s) {
    std::size_t end = s.size();
    while (end > 0 && (s[end - 1] == '\r' || s[end - 1] == '\n' || s[end - 1] == ' ')) --end;
    return s.substr(0, end);
}

bool to_double(const std::string& s, double& out) {
    if (s.empty()) return false;
    char* end = nullptr;
    out = std::strtod(s.c_str(), &end);
    return end && *end == '\0' && std::isfinite(out);
}

bool to_int(const std::string& s, int& out) {
    if (s.empty()) return false;
    char* end = nullptr;
    const long v = std::strtol(s.c_str(), &end, 10);
    if (!end || *end != '\0') return false;
    out = static_cast<int>(v);
    return true;
}

} // namespace

bool nmea_checksum_ok(const std::string& raw, bool allow_missing) {
    const std::string s = strip_eol(raw);
    if (s.size() < 6 || (s[0] != '$' && s[0] != '!')) {
        return false;
    }
    const auto star = s.rfind('*');
    if (star == std::string::npos) {
        return allow_missing;
    }
    if (star + 3 != s.size()) {
        return false;
    }
    uint8_t sum = 0;
    for (std::size_t i = 1; i < star; ++i) {
        sum ^= static_cast<uint8_t>(s[i]);
    }
    const int hi = hex_value(s[star + 1]);
    const int lo = hex_value(s[star + 2]);
    return hi >= 0 && lo >= 0 && sum == static_cast<uint8_t>(hi * 16 + lo);
}

bool nmea_coordinate(const std::string& value, const std::string& hemisphere, double& degrees) {
    double v = 0;
    if (!to_double(value, v) || v < 0 || hemisphere.size() != 1) {
        return false;
    }
    const double deg = std::floor(v / 100.0);
    const double minutes = v - deg * 100.0;
    if (minutes >= 60.0) {
        return false;
    }
    degrees = deg + minutes / 60.0;
    const char h = hemisphere[0];
    if (h == 'S' || h == 'W') {
        degrees = -degrees;
    } else if (h != 'N' && h != 'E') {
        return false;
    }
    const bool lat = h == 'N' || h == 'S';
    return std::fabs(degrees) <= (lat ? 90.0 : 180.0);
}

void Parser::reset() {
    *this = Parser{};
}

bool Parser::feed(const std::string& raw) {
    const std::string s = strip_eol(raw);
    if (!nmea_checksum_ok(s)) {
        ++errors_;
        return false;
    }
    const auto star = s.rfind('*');
    const std::string body = s.substr(1, star - 1);
    std::vector<std::string> f;
    std::size_t start = 0;
    while (true) {
        const auto comma = body.find(',', start);
        f.push_back(body.substr(start, comma == std::string::npos ? std::string::npos : comma - start));
        if (comma == std::string::npos) break;
        start = comma + 1;
    }
    if (f.empty() || f[0].size() < 5) {
        ++errors_;
        return false;
    }
    const std::string type = f[0].substr(f[0].size() - 3);
    bool ok = false;
    if (type == "RMC") ok = parse_rmc(f.data(), f.size());
    else if (type == "GGA") ok = parse_gga(f.data(), f.size());
    else if (type == "GSV") ok = parse_gsv(f.data(), f.size());
    else return false;  // valid sentence we do not use (GSA, VTG, TXT...)
    if (ok) {
        ++sentences_;
        fix_.valid = rmc_valid_ || gga_valid_;
    } else {
        ++errors_;
    }
    return ok;
}

// $GxRMC,hhmmss.ss,A,llll.ll,a,yyyyy.yy,a,x.x,x.x,ddmmyy,x.x,a[,m[,s]]
bool Parser::parse_rmc(const std::string* f, std::size_t n) {
    if (n < 10) return false;
    rmc_valid_ = f[2] == "A";
    if (f[1].size() >= 6) {
        fix_.hour = std::atoi(f[1].substr(0, 2).c_str());
        fix_.minute = std::atoi(f[1].substr(2, 2).c_str());
        fix_.second = std::atof(f[1].substr(4).c_str());
    }
    if (f[9].size() == 6) {
        fix_.day = std::atoi(f[9].substr(0, 2).c_str());
        fix_.month = std::atoi(f[9].substr(2, 2).c_str());
        const int yy = std::atoi(f[9].substr(4, 2).c_str());
        fix_.year = yy < 80 ? 2000 + yy : 1900 + yy;
    }
    if (!rmc_valid_) {
        return true;
    }
    double lat = 0, lon = 0;
    if (!nmea_coordinate(f[3], f[4], lat) || !nmea_coordinate(f[5], f[6], lon)) {
        rmc_valid_ = false;
        return false;
    }
    fix_.latitude = lat;
    fix_.longitude = lon;
    double knots = 0;
    fix_.speed_kmh = to_double(f[7], knots) ? knots * 1.852 : 0.0;
    double course = 0;
    fix_.has_course = to_double(f[8], course);
    fix_.course_deg = fix_.has_course ? course : 0.0;
    return true;
}

// $GxGGA,hhmmss.ss,llll.ll,a,yyyyy.yy,a,q,ss,h.h,alt,M,geo,M,age,station
bool Parser::parse_gga(const std::string* f, std::size_t n) {
    if (n < 10) return false;
    int q = 0;
    to_int(f[6], q);
    fix_.quality = q;
    int sats = 0;
    if (to_int(f[7], sats)) fix_.satellites = sats;
    double hdop = 0;
    if (to_double(f[8], hdop)) fix_.hdop = static_cast<float>(hdop);
    gga_valid_ = q > 0;
    if (!gga_valid_) {
        fix_.has_altitude = false;
        return true;
    }
    double lat = 0, lon = 0;
    if (!nmea_coordinate(f[2], f[3], lat) || !nmea_coordinate(f[4], f[5], lon)) {
        gga_valid_ = false;
        return false;
    }
    fix_.latitude = lat;
    fix_.longitude = lon;
    double alt = 0;
    fix_.has_altitude = to_double(f[9], alt);
    fix_.altitude_m = fix_.has_altitude ? alt : 0.0;
    return true;
}

// $GxGSV,total,index,in_view,...
bool Parser::parse_gsv(const std::string* f, std::size_t n) {
    if (n < 4) return false;
    int in_view = 0;
    if (!to_int(f[3], in_view)) return false;
    // Each constellation reports separately: total = sum of the latest per talker.
    in_view_[f[0].substr(0, 2)] = in_view;
    int total = 0;
    for (const auto& kv : in_view_) total += kv.second;
    fix_.satellites_in_view = total;
    return true;
}

} // namespace gps
