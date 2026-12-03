/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "tracker.h"

#include "aprs_parse.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace igate {

int smart_beacon_rate_s(const SmartBeaconParams& p, double speed_kmh) {
    if (speed_kmh < p.slow_kmh) {
        return p.slow_rate_s;
    }
    if (speed_kmh >= p.fast_kmh) {
        return p.fast_rate_s;
    }
    const double rate = p.fast_rate_s * p.fast_kmh / speed_kmh;
    return std::min(p.slow_rate_s, static_cast<int>(std::lround(rate)));
}

double smart_beacon_turn_threshold(const SmartBeaconParams& p, double speed_kmh) {
    const double mph = std::max(speed_kmh, 1.0) / 1.609344;
    return p.turn_min_deg + p.turn_slope / mph;
}

double heading_change(double a, double b) {
    double d = std::fmod(std::fabs(a - b), 360.0);
    return d > 180.0 ? 360.0 - d : d;
}

bool smart_beacon_due(const SmartBeaconParams& p, double since_last_s, double speed_kmh, bool has_course,
                      double course_deg, double last_course_deg) {
    if (since_last_s < 0) {
        return true;
    }
    if (since_last_s >= smart_beacon_rate_s(p, speed_kmh)) {
        return true;
    }
    if (has_course && speed_kmh >= p.slow_kmh && since_last_s >= p.turn_time_s &&
        heading_change(course_deg, last_course_deg) > smart_beacon_turn_threshold(p, speed_kmh)) {
        return true;
    }
    return false;
}

std::string tracker_position(double lat, double lon, char table, char code, const std::string& comment,
                             bool moving, double course_deg, double speed_kmh, bool has_altitude,
                             double altitude_m) {
    std::string ext;
    char buf[32];
    if (moving) {
        int cse = static_cast<int>(std::lround(course_deg)) % 360;
        if (cse <= 0) cse += 360;  // APRS: 001..360, 000 = unknown
        const int knots = std::clamp(static_cast<int>(std::lround(speed_kmh / 1.852)), 0, 999);
        std::snprintf(buf, sizeof(buf), "%03d/%03d", cse, knots);
        ext += buf;
    }
    if (has_altitude) {
        const long feet = std::clamp(std::lround(altitude_m / 0.3048), -99999L, 999999L);
        if (feet < 0) {
            std::snprintf(buf, sizeof(buf), "/A=-%05ld", -feet);
        } else {
            std::snprintf(buf, sizeof(buf), "/A=%06ld", feet);
        }
        ext += buf;
    }
    return aprs::format_position(lat, lon, table, code, ext + comment);
}

} // namespace igate
