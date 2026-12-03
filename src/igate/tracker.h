/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Tracker helpers: SmartBeaconing (HamHUD algorithm, as used by Direwolf,
 * APRSdroid and most trackers) and the position/course/speed/altitude info field.
 */

#pragma once

#include <string>

namespace igate {

struct SmartBeaconParams {
    double fast_kmh{90};     // at or above: fast_rate
    int fast_rate_s{60};
    double slow_kmh{5};      // below: slow_rate (parked)
    int slow_rate_s{1800};
    double turn_min_deg{28}; // corner pegging: minimum heading change
    double turn_slope{255};  // degrees * mph added to the threshold at low speed
    int turn_time_s{30};     // minimum time between corner-pegged beacons
};

// Beacon interval for the current speed.
int smart_beacon_rate_s(const SmartBeaconParams& p, double speed_kmh);
// Heading change needed for a corner-pegged beacon at this speed (degrees).
double smart_beacon_turn_threshold(const SmartBeaconParams& p, double speed_kmh);
// Smallest angle between two headings (0..180).
double heading_change(double a_deg, double b_deg);
// True when a beacon is due. `since_last_s` < 0 means "never sent".
bool smart_beacon_due(const SmartBeaconParams& p, double since_last_s, double speed_kmh, bool has_course,
                      double course_deg, double last_course_deg);

// Position info field for our beacons. With `moving` the comment gets the
// "CSE/SPD" data extension (course degrees / speed knots); an altitude adds
// "/A=nnnnnn" (feet). Uses '!' (no messaging): the app does not answer messages.
std::string tracker_position(double lat, double lon, char table, char code, const std::string& comment,
                             bool moving, double course_deg, double speed_kmh, bool has_altitude,
                             double altitude_m);

} // namespace igate
