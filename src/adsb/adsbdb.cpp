/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "adsbdb.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>

namespace adsb {
namespace {

struct Reader {
    const std::string& s;
    std::size_t i{0};
    int depth{0};

    void ws() {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) ++i;
    }
    bool lit(const char* w) {
        std::size_t n = 0;
        while (w[n]) ++n;
        if (s.compare(i, n, w) != 0) return false;
        i += n;
        return true;
    }
    static void utf8(uint32_t cp, std::string& out) {
        if (cp < 0x80) {
            out += static_cast<char>(cp);
        } else if (cp < 0x800) {
            out += static_cast<char>(0xC0 | (cp >> 6));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }
    bool hex4(uint32_t& v) {
        if (i + 4 > s.size()) return false;
        v = 0;
        for (int k = 0; k < 4; ++k) {
            const char c = s[i++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= static_cast<uint32_t>(c - 'A' + 10);
            else return false;
        }
        return true;
    }
    bool string(std::string& out) {
        if (i >= s.size() || s[i] != '"') return false;
        ++i;
        while (i < s.size()) {
            const char c = s[i++];
            if (c == '"') return true;
            if (c != '\\') {
                out += c;
                continue;
            }
            if (i >= s.size()) return false;
            const char e = s[i++];
            switch (e) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    uint32_t cp = 0;
                    if (!hex4(cp)) return false;
                    if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < s.size() && s[i] == '\\' && s[i + 1] == 'u') {
                        i += 2;
                        uint32_t lo = 0;
                        if (!hex4(lo)) return false;
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    }
                    utf8(cp, out);
                    break;
                }
                default: return false;
            }
        }
        return false;
    }
    bool value(Json& v) {
        if (++depth > 32) return false;
        ws();
        bool ok = false;
        if (i >= s.size()) {
            ok = false;
        } else if (s[i] == '{') {
            ++i;
            v.type = Json::Type::Object;
            ws();
            if (i < s.size() && s[i] == '}') {
                ++i;
                ok = true;
            } else {
                while (true) {
                    ws();
                    std::string key;
                    if (!string(key)) break;
                    ws();
                    if (i >= s.size() || s[i] != ':') break;
                    ++i;
                    Json child;
                    if (!value(child)) break;
                    v.members.emplace_back(std::move(key), std::move(child));
                    ws();
                    if (i < s.size() && s[i] == ',') {
                        ++i;
                        continue;
                    }
                    if (i < s.size() && s[i] == '}') {
                        ++i;
                        ok = true;
                    }
                    break;
                }
            }
        } else if (s[i] == '[') {
            ++i;
            v.type = Json::Type::Array;
            ws();
            if (i < s.size() && s[i] == ']') {
                ++i;
                ok = true;
            } else {
                while (true) {
                    Json child;
                    if (!value(child)) break;
                    v.items.push_back(std::move(child));
                    ws();
                    if (i < s.size() && s[i] == ',') {
                        ++i;
                        continue;
                    }
                    if (i < s.size() && s[i] == ']') {
                        ++i;
                        ok = true;
                    }
                    break;
                }
            }
        } else if (s[i] == '"') {
            v.type = Json::Type::String;
            ok = string(v.text);
        } else if (lit("true")) {
            v.type = Json::Type::Bool;
            v.boolean = ok = true;
        } else if (lit("false")) {
            v.type = Json::Type::Bool;
            ok = true;
        } else if (lit("null")) {
            ok = true;
        } else {
            const char* begin = s.c_str() + i;
            char* end = nullptr;
            v.number = std::strtod(begin, &end);
            if (end != begin) {
                v.type = Json::Type::Number;
                i += static_cast<std::size_t>(end - begin);
                ok = true;
            }
        }
        --depth;
        return ok;
    }
};

Airport airport(const Json* j) {
    Airport a;
    if (!j) return a;
    a.iata = j->str("iata_code");
    a.icao = j->str("icao_code");
    a.name = j->str("name");
    a.city = j->str("municipality");
    a.country_iso = j->str("country_iso_name");
    a.lat = j->num("latitude");
    a.lon = j->num("longitude");
    return a;
}

const Json* response(const std::string& text, Json& root, LookupResult& result) {
    result = LookupResult::Invalid;
    if (!parse_json(text, root) || root.type != Json::Type::Object) return nullptr;
    const Json* r = root.get("response");
    if (!r) return nullptr;
    if (r->type == Json::Type::String) {  // "unknown aircraft" / "unknown callsign"
        result = LookupResult::Unknown;
        return nullptr;
    }
    return r->type == Json::Type::Object ? r : nullptr;
}

constexpr double kEarthKm = 6371.0;
constexpr double kRad = 3.14159265358979323846 / 180.0;

} // namespace

const Json* Json::get(const std::string& key) const {
    if (type != Type::Object) return nullptr;
    for (const auto& m : members) {
        if (m.first == key) return &m.second;
    }
    return nullptr;
}

std::string Json::str(const std::string& key) const {
    const Json* v = get(key);
    return v && v->type == Type::String ? v->text : std::string();
}

double Json::num(const std::string& key, double fallback) const {
    const Json* v = get(key);
    return v && v->type == Type::Number ? v->number : fallback;
}

bool parse_json(const std::string& text, Json& out) {
    Reader r{text};
    out = Json{};
    if (!r.value(out)) return false;
    r.ws();
    return r.i == text.size();
}

LookupResult parse_aircraft(const std::string& json, AircraftInfo& out) {
    Json root;
    LookupResult result;
    const Json* r = response(json, root, result);
    if (!r) return result;
    const Json* a = r->get("aircraft");
    if (!a || a->type != Json::Type::Object) return LookupResult::Invalid;
    out = AircraftInfo{};
    out.registration = a->str("registration");
    out.type = a->str("type");
    out.icao_type = a->str("icao_type");
    out.manufacturer = a->str("manufacturer");
    out.owner = a->str("registered_owner");
    out.owner_country = a->str("registered_owner_country_name");
    return LookupResult::Found;
}

LookupResult parse_route(const std::string& json, RouteInfo& out) {
    Json root;
    LookupResult result;
    const Json* r = response(json, root, result);
    if (!r) return result;
    const Json* f = r->get("flightroute");
    if (!f || f->type != Json::Type::Object) return LookupResult::Invalid;
    out = RouteInfo{};
    if (const Json* al = f->get("airline")) out.airline = al->str("name");
    out.origin = airport(f->get("origin"));
    out.destination = airport(f->get("destination"));
    if (out.origin.icao.empty() && out.origin.iata.empty()) return LookupResult::Invalid;
    return LookupResult::Found;
}

double route_cross_track_km(const RouteInfo& route, double lat, double lon) {
    // Great-circle cross-track distance, clamped to the end points beyond the segment.
    const double la1 = route.origin.lat * kRad, lo1 = route.origin.lon * kRad;
    const double la2 = route.destination.lat * kRad, lo2 = route.destination.lon * kRad;
    const double la3 = lat * kRad, lo3 = lon * kRad;
    auto dist = [](double a1, double o1, double a2, double o2) {
        const double h = std::pow(std::sin((a2 - a1) / 2), 2) + std::cos(a1) * std::cos(a2) * std::pow(std::sin((o2 - o1) / 2), 2);
        return 2 * std::asin(std::sqrt(std::min(1.0, h)));
    };
    auto bearing = [](double a1, double o1, double a2, double o2) {
        return std::atan2(std::sin(o2 - o1) * std::cos(a2),
                          std::cos(a1) * std::sin(a2) - std::sin(a1) * std::cos(a2) * std::cos(o2 - o1));
    };
    const double d13 = dist(la1, lo1, la3, lo3);
    const double d12 = dist(la1, lo1, la2, lo2);
    const double xt = std::asin(std::sin(d13) * std::sin(bearing(la1, lo1, la3, lo3) - bearing(la1, lo1, la2, lo2)));
    const double at = std::acos(std::max(-1.0, std::min(1.0, std::cos(d13) / std::cos(xt))));
    if (std::cos(bearing(la1, lo1, la3, lo3) - bearing(la1, lo1, la2, lo2)) < 0) return d13 * kEarthKm;  // behind origin
    if (at > d12) return dist(la2, lo2, la3, lo3) * kEarthKm;                                            // past destination
    return std::fabs(xt) * kEarthKm;
}

} // namespace adsb
