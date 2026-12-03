/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * APRS information-field decoder (APRS Protocol Reference 1.0.1 + 1.1/1.2 notes):
 * uncompressed / compressed / Mic-E positions, objects, items, messages, status,
 * weather and telemetry classification. Formatting helpers for our own beacons.
 */

#pragma once

#include "ax25.h"

#include <optional>
#include <string>

namespace aprs {

enum class InfoType {
    Unknown,
    Position,     // ! = / @
    MicE,         // ` '
    Object,       // ;
    Item,         // )
    Message,      // :
    Status,       // >
    Weather,      // _ (positionless)
    Telemetry,    // T
    Query,        // ?
    ThirdParty,   // }
    Capabilities, // <
    Nmea,         // $
    Other,
};

const char* info_type_name(InfoType type);

struct Decoded {
    InfoType type{InfoType::Unknown};
    bool has_position{false};
    double latitude{0};   // degrees, north positive
    double longitude{0};  // degrees, east positive
    char symbol_table{'/'};
    char symbol_code{' '};
    bool compressed{false};
    int course{-1};       // degrees, -1 unknown
    int speed_kmh{-1};    // -1 unknown
    std::string name;     // object / item name
    bool killed{false};   // object/item marked killed
    std::string addressee;  // message
    std::string text;       // message text / status / comment
    std::string comment;
};

// Decodes the info field of `packet` (third-party packets are unwrapped and decoded).
Decoded decode(const Packet& packet);

// Great-circle helpers.
double distance_km(double lat1, double lon1, double lat2, double lon2);
double bearing_deg(double lat1, double lon1, double lat2, double lon2);
// "N", "NE", ... for a bearing in degrees.
const char* compass_point(double bearing);
// Short label for a symbol (e.g. "car", "iGate", "digi"), empty when unknown.
const char* symbol_name(char table, char code);

// "4013.20N" / "00911.80E" style (2 decimals of minutes, rounded).
std::string format_latitude(double lat);
std::string format_longitude(double lon);
// "!DDMM.mmN/DDDMM.mmE&comment" (`messaging` selects '=' instead of '!').
std::string format_position(double lat, double lon, char table, char code,
                            const std::string& comment, bool messaging = false);

// Maidenhead locator (6 characters) for display.
std::string maidenhead(double lat, double lon);

} // namespace aprs
