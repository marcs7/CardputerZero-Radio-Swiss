/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * NMEA 0183 parser for GNSS receivers (the ATGM336H on the Cap LoRa-1262 talks
 * NMEA 4.1 at 115200 bps). Handles RMC, GGA and GSV from any talker (GP, GN,
 * GL, GA, BD/GB). Pure C++, host-testable.
 */

#pragma once

#include <cstdint>
#include <map>
#include <string>

namespace gps {

struct Fix {
    bool valid{false};       // RMC status A and/or GGA quality > 0
    double latitude{0};      // degrees, north positive
    double longitude{0};     // degrees, east positive
    double altitude_m{0};
    bool has_altitude{false};
    double speed_kmh{0};
    double course_deg{0};
    bool has_course{false};
    int satellites{0};       // used in the fix (GGA)
    int satellites_in_view{0};  // GSV
    int quality{0};          // GGA fix quality: 0 none, 1 GPS, 2 DGPS...
    float hdop{0};
    // UTC from RMC (date + time). 0 when unknown.
    int year{0}, month{0}, day{0}, hour{0}, minute{0};
    double second{0};
};

// Verifies "$...*HH". Accepts a sentence without checksum only when
// `allow_missing` is set. Trailing CR/LF are ignored.
bool nmea_checksum_ok(const std::string& sentence, bool allow_missing = false);

// Converts "ddmm.mmmm" + hemisphere to signed degrees. False on bad input.
bool nmea_coordinate(const std::string& value, const std::string& hemisphere, double& degrees);

// Incremental parser: feed one sentence at a time, keeps the merged fix.
class Parser {
public:
    // Returns true when the sentence was understood (checksum ok, known type).
    bool feed(const std::string& sentence);
    const Fix& fix() const { return fix_; }
    uint32_t sentences() const { return sentences_; }
    uint32_t errors() const { return errors_; }
    void reset();

private:
    bool parse_rmc(const std::string* f, std::size_t n);
    bool parse_gga(const std::string* f, std::size_t n);
    bool parse_gsv(const std::string* f, std::size_t n);

    std::map<std::string, int> in_view_;  // per talker (GP, GL, GA, GB...)

    Fix fix_;
    bool rmc_valid_{false};
    bool gga_valid_{false};
    uint32_t sentences_{0};
    uint32_t errors_{0};
};

} // namespace gps
