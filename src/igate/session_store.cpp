/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * MarcS7 - IS0LTD
 *
 * JSONL persistence for the iGate session. The log record stores the
 * printable TNC2 line; the packet and its decoded fields are rebuilt on
 * load (decode is deterministic), so the file stays small and line-based,
 * which keeps partial writes tolerable.
 */

#include "session_store.h"

#include "adsbdb.h"
#include "aprs_parse.h"
#include "ax25.h"
#include "igate_core.h"

#include <cstring>
#include <fstream>
#include <sstream>
#include <cstdio>
#include <unistd.h>

namespace igate {
namespace {

std::string json_escape(const std::string& in) {
    std::string out;
    out.reserve(in.size() + 8);
    for (const unsigned char c : in) {
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '"': out += "\\\""; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out += static_cast<char>(c);
                }
        }
    }
    return out;
}

std::string origin_from_tag(const char* tag) {
    if (std::strcmp(tag, "VHF") == 0) return "VHF";
    if (std::strcmp(tag, "LoRa") == 0) return "LoRa";
    if (std::strcmp(tag, "IS") == 0) return "IS";
    if (std::strcmp(tag, "TX>IS") == 0) return "TX>IS";
    if (std::strcmp(tag, "TX>LR") == 0) return "TX>LR";
    return "";
}

Origin origin_from_name(const std::string& name) {
    if (name == "VHF") return Origin::Vhf;
    if (name == "LoRa") return Origin::Lora;
    if (name == "IS") return Origin::AprsIs;
    if (name == "TX>IS") return Origin::LocalIs;
    if (name == "TX>LR") return Origin::LocalLora;
    return Origin::Vhf;
}

void put_origin(std::ostringstream& out, Origin origin) {
    out << "\"origin\":\"" << json_escape(origin_from_tag(origin_tag(origin))) << "\",";
}

std::string bool_field(bool v) { return v ? "1" : "0"; }

int64_t wall_ms(WallTime t) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(t.time_since_epoch()).count();
}
WallTime wall_from_ms(double ms) {
    return WallTime(std::chrono::milliseconds(static_cast<int64_t>(ms)));
}

std::string serialise_log(const PacketRecord& rec) {
    std::ostringstream out;
    out << "{\"t\":\"log\",\"seq\":" << rec.seq << ",\"ts\":" << wall_ms(rec.time) << ",";
    put_origin(out, rec.origin);
    out << "\"gated\":" << bool_field(rec.gated) << ",\"bridged\":" << bool_field(rec.bridged)
        << ",\"digipeated\":" << bool_field(rec.digipeated) << ",\"rf\":" << bool_field(rec.has_rf_level)
        << ",\"rssi\":" << rec.rssi_dbm << ",\"snr\":" << rec.snr_db
        << ",\"note\":\"" << json_escape(rec.note) << "\",\"tnc2\":\"" << json_escape(rec.tnc2) << "\"}\n";
    return out.str();
}

std::string serialise_station(const Station& st) {
    std::ostringstream out;
    out << "{\"t\":\"station\",\"name\":\"" << json_escape(st.name) << "\",\"ts\":" << wall_ms(st.last_heard) << ",";
    put_origin(out, st.origin);
    out << "\"count\":" << st.count
        << ",\"has_position\":" << bool_field(st.has_position)
        << ",\"lat\":" << st.latitude << ",\"lon\":" << st.longitude
        << ",\"stable\":\"" << json_escape(std::string(1, st.symbol_table)) << "\""
        << ",\"scode\":\"" << json_escape(std::string(1, st.symbol_code)) << "\""
        << ",\"distance_km\":" << st.distance_km << ",\"bearing\":" << st.bearing
        << ",\"comment\":\"" << json_escape(st.comment) << "\",\"last_info\":\"" << json_escape(st.last_info) << "\""
        << ",\"via\":\"" << json_escape(st.via) << "\""
        << ",\"speed_kmh\":" << st.speed_kmh << ",\"course\":" << st.course
        << ",\"heard_vhf\":" << bool_field(st.heard_vhf) << ",\"heard_lora\":" << bool_field(st.heard_lora)
        << ",\"heard_is\":" << bool_field(st.heard_is) << "}\n";
    return out.str();
}

bool parse_log_line(const adsb::Json& j, PacketRecord& rec) {
    rec.seq = static_cast<uint64_t>(j.num("seq", 0));
    rec.time = wall_from_ms(j.num("ts", 0));
    rec.origin = origin_from_name(j.str("origin"));
    rec.gated = j.num("gated", 0) != 0;
    rec.bridged = j.num("bridged", 0) != 0;
    rec.digipeated = j.num("digipeated", 0) != 0;
    rec.has_rf_level = j.num("rf", 0) != 0;
    rec.rssi_dbm = static_cast<float>(j.num("rssi", 0));
    rec.snr_db = static_cast<float>(j.num("snr", 0));
    rec.note = j.str("note");
    rec.tnc2 = j.str("tnc2");
    aprs::Packet packet;
    if (aprs::parse_tnc2(rec.tnc2, packet)) {
        rec.packet = packet;
        rec.decoded = aprs::decode(packet);
    }
    return rec.seq != 0 && !rec.tnc2.empty();
}

bool parse_station_line(const adsb::Json& j, Station& st) {
    st.name = j.str("name");
    if (st.name.empty()) return false;
    st.origin = origin_from_name(j.str("origin"));
    st.last_heard = wall_from_ms(j.num("ts", 0));
    st.count = static_cast<uint32_t>(j.num("count", 0));
    st.has_position = j.num("has_position", 0) != 0;
    st.latitude = j.num("lat", 0);
    st.longitude = j.num("lon", 0);
    const std::string t = j.str("stable");
    st.symbol_table = t.empty() ? '/' : t.front();
    const std::string c = j.str("scode");
    st.symbol_code = c.empty() ? ' ' : c.front();
    st.distance_km = j.num("distance_km", -1);
    st.bearing = j.num("bearing", 0);
    st.comment = j.str("comment");
    st.last_info = j.str("last_info");
    st.via = j.str("via");
    st.speed_kmh = static_cast<int>(j.num("speed_kmh", -1));
    st.course = static_cast<int>(j.num("course", -1));
    st.heard_vhf = j.num("heard_vhf", 0) != 0;
    st.heard_lora = j.num("heard_lora", 0) != 0;
    st.heard_is = j.num("heard_is", 0) != 0;
    return true;
}

} // namespace

bool save_session(const std::string& path, const std::deque<PacketRecord>& log,
                  const std::vector<Station>& stations) {
    const std::string tmp = path + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        for (const auto& rec : log) out << serialise_log(rec);   // newest first
        for (const auto& st : stations) out << serialise_station(st);
        if (!out) return false;
    }
    if (std::rename(tmp.c_str(), path.c_str()) != 0) {
        std::remove(tmp.c_str());
        return false;
    }
    return true;
}

bool load_session(const std::string& path, std::deque<PacketRecord>& log,
                  std::vector<Station>& stations) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    log.clear();
    stations.clear();
    std::string line;
    while (std::getline(in, line)) {
        const std::size_t b = line.find_first_not_of(" \t\r\n");
        if (b == std::string::npos) continue;
        adsb::Json j;
        if (!adsb::parse_json(line.substr(b), j)) continue;
        const std::string t = j.str("t");
        if (t == "log") {
            PacketRecord rec;
            if (parse_log_line(j, rec)) log.push_back(rec);
        } else if (t == "station") {
            Station st;
            if (parse_station_line(j, st)) stations.push_back(st);
        }
    }
    return true;
}

} // namespace igate
