/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "settings.h"

#include "ax25.h"
#include "igate.h"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace igate {

const char* position_source_name(PositionSource source) {
    return source == PositionSource::Gps ? "gps" : "fixed";
}
namespace {

// EU/IT standard first; the others are used in some countries / by fast networks.
const LoraPreset kPresets[] = {
    {"eu433", "433.775 SF12 (EU)", {433775000, 125000, 12, 5, kLoraSyncPrivate, 8, false, true}},
    {"pl433", "434.855 SF9 (PL)", {434855000, 125000, 9, 7, kLoraSyncPrivate, 8, false, true}},
    {"uk439", "439.9125 SF12 (UK)", {439912500, 125000, 12, 5, kLoraSyncPrivate, 8, false, true}},
    {"eu868", "868.000 SF12", {868000000, 125000, 12, 5, kLoraSyncPrivate, 8, false, true}},
};

} // namespace

const LoraPreset* lora_presets(std::size_t& count) {
    count = sizeof(kPresets) / sizeof(kPresets[0]);
    return kPresets;
}

int find_lora_preset(const LoraModem& m) {
    std::size_t n = 0;
    const auto* p = lora_presets(n);
    for (std::size_t i = 0; i < n; ++i) {
        const auto& q = p[i].modem;
        if (q.freq_hz == m.freq_hz && q.spreading_factor == m.spreading_factor &&
            q.bandwidth_hz == m.bandwidth_hz && q.coding_rate == m.coding_rate) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

bool callsign_configured(const Settings& s) {
    const std::string call = aprs::normalize_call(s.callsign);
    if (call.empty()) {
        return false;
    }
    const std::string base = aprs::base_call(call);
    return base != "N0CALL" && base != "NOCALL" && base != "MYCALL";
}

int effective_passcode(const Settings& s) {
    return s.passcode >= 0 ? s.passcode : aprs::aprsis_passcode(s.callsign);
}

std::string symbol_string(const Settings& s) {
    return std::string(1, s.symbol_table) + s.symbol_code;
}

bool parse_coordinate(const std::string& raw, bool latitude, double& out) {
    std::string text;
    for (char c : raw) {
        if (!std::isspace(static_cast<unsigned char>(c))) {
            text.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
        }
    }
    if (text.empty()) {
        return false;
    }
    double sign = 1.0;
    const char last = text.back();
    if (last == 'N' || last == 'S' || last == 'E' || last == 'W') {
        if (latitude != (last == 'N' || last == 'S')) {
            return false;
        }
        if (last == 'S' || last == 'W') sign = -1.0;
        text.pop_back();
    }
    // APRS form DDMM.mm / DDDMM.mm (with hemisphere letter).
    const auto dot = text.find('.');
    const std::size_t deg_digits = latitude ? 2 : 3;
    const bool aprs_form = sign != 0 && (last == 'N' || last == 'S' || last == 'E' || last == 'W') &&
                           dot == deg_digits + 2;
    char* end = nullptr;
    double v = std::strtod(text.c_str(), &end);
    if (!end || *end != '\0') {
        return false;
    }
    if (aprs_form) {
        const double deg = std::floor(v / 100.0);
        const double min = v - deg * 100.0;
        if (min >= 60.0) return false;
        v = deg + min / 60.0;
    }
    v *= sign;
    const double limit = latitude ? 90.0 : 180.0;
    if (!(v >= -limit && v <= limit)) {
        return false;
    }
    out = v;
    return true;
}

std::string format_coordinate(double value, bool latitude) {
    (void)latitude;
    char buf[24];
    std::snprintf(buf, sizeof(buf), "%.5f", value);
    return buf;
}

} // namespace igate
