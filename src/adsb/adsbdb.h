/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Aircraft and route data from the adsbdb.com public API (https://www.adsbdb.com):
 *   GET /v0/aircraft/<icao hex>  -> registration, type, operator
 *   GET /v0/callsign/<callsign>  -> airline, origin and destination airports
 * This file only parses the JSON answers (with a small JSON reader); the network side
 * lives in platform/adsb/aircraft_lookup.
 */

#pragma once

#include <map>
#include <string>
#include <vector>

namespace adsb {

// Minimal JSON value (objects keep key order).
struct Json {
    enum class Type { Null, Bool, Number, String, Array, Object } type{Type::Null};
    bool boolean{false};
    double number{0};
    std::string text;
    std::vector<Json> items;
    std::vector<std::pair<std::string, Json>> members;

    const Json* get(const std::string& key) const;  // object member or nullptr
    std::string str(const std::string& key) const;  // member as string ("" if missing / not text)
    double num(const std::string& key, double fallback = 0) const;
};
bool parse_json(const std::string& text, Json& out);

struct AircraftInfo {
    std::string registration;   // "EI-EMK"
    std::string type;           // "737NG 8AS/W"
    std::string icao_type;      // "B738"
    std::string manufacturer;   // "Boeing"
    std::string owner;          // "Ryanair"
    std::string owner_country;  // "Ireland"
};

struct Airport {
    std::string iata, icao, name, city, country_iso;
    double lat{0}, lon{0};
};

struct RouteInfo {
    std::string airline;  // "Ryanair"
    Airport origin;
    Airport destination;
};

enum class LookupResult { Found, Unknown, Invalid };
LookupResult parse_aircraft(const std::string& json, AircraftInfo& out);
LookupResult parse_route(const std::string& json, RouteInfo& out);

// Distance (km) of a position from the great circle origin -> destination, used to tell
// whether a callsign's published route still matches where the aircraft actually is.
double route_cross_track_km(const RouteInfo& route, double lat, double lon);

} // namespace adsb
