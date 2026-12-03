/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "igate.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace aprs {
namespace {

std::string upper(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

std::string strip_star(const std::string& s) {
    return (!s.empty() && s.back() == '*') ? s.substr(0, s.size() - 1) : s;
}

bool path_blocks_gating(const std::vector<std::string>& path) {
    for (const auto& raw : path) {
        const std::string p = upper(strip_star(raw));
        if (p == "TCPIP" || p == "TCPXX" || p == "NOGATE" || p == "RFONLY") {
            return true;
        }
    }
    return false;
}

std::string cut_line(const std::string& info) {
    const auto pos = info.find_first_of("\r\n");
    return pos == std::string::npos ? info : info.substr(0, pos);
}

// APRS-IS accepts source calls up to 9 chars of [A-Z0-9-]; RF sources must be AX.25 valid anyway.
bool valid_header(const Packet& p) {
    return valid_ax25_call(p.source) && valid_ax25_call(p.destination);
}

} // namespace

int aprsis_passcode(const std::string& callsign) {
    const std::string call = upper(base_call(callsign));
    int hash = 0x73e2;
    for (std::size_t i = 0; i < call.size(); i += 2) {
        hash ^= static_cast<unsigned char>(call[i]) << 8;
        if (i + 1 < call.size()) {
            hash ^= static_cast<unsigned char>(call[i + 1]);
        }
    }
    return hash & 0x7fff;
}

std::string aprsis_login(const std::string& callsign, int passcode, const std::string& software,
                         const std::string& version, const std::string& filter) {
    std::string line = "user " + callsign + " pass " + std::to_string(passcode) + " vers " + software +
                       " " + version;
    if (!filter.empty()) {
        line += " filter " + filter;
    }
    return line;
}

const char* gate_result_name(GateResult result) {
    switch (result) {
        case GateResult::Gate: return "gated";
        case GateResult::Empty: return "empty";
        case GateResult::NoGatePath: return "no-gate path";
        case GateResult::Query: return "query";
        case GateResult::BadThirdParty: return "3rd-party";
        case GateResult::BadHeader: return "bad header";
        case GateResult::Duplicate: return "duplicate";
        case GateResult::OwnPacket: return "own packet";
    }
    return "?";
}

GateResult igate_rf_packet(const Packet& packet, const std::string& igate_call, std::string& line,
                           const std::string& q) {
    line.clear();
    if (!valid_header(packet)) {
        return GateResult::BadHeader;
    }
    if (path_blocks_gating(packet.path)) {
        return GateResult::NoGatePath;
    }
    const std::string info = cut_line(packet.info);
    if (info.empty()) {
        return GateResult::Empty;
    }
    if (upper(packet.source) == upper(igate_call)) {
        return GateResult::OwnPacket;
    }
    if (info[0] == '?') {
        return GateResult::Query;
    }
    if (info[0] == '}') {
        // Third-party: gate the inner packet unless it came from the Internet.
        Packet inner;
        if (!parse_tnc2(info.substr(1), inner) || inner.info.empty()) {
            return GateResult::BadThirdParty;
        }
        if (path_blocks_gating(inner.path) || inner.source.empty()) {
            return GateResult::BadThirdParty;
        }
        for (const auto& p : inner.path) {
            if (p.size() >= 2 && (p[0] == 'q' || p[0] == 'Q') && p[1] == 'A') {
                return GateResult::BadThirdParty;
            }
        }
        inner.info = cut_line(inner.info);
        line = to_tnc2(Packet{inner.source, inner.destination, inner.path, ""});
        line.pop_back();  // drop ':'
        line += "," + q + "," + igate_call + ":" + inner.info;
        return GateResult::Gate;
    }
    Packet copy = packet;
    copy.info.clear();
    line = to_tnc2(copy);
    line.pop_back();
    line += "," + q + "," + igate_call + ":" + info;
    return GateResult::Gate;
}

bool DupeFilter::seen(const std::string& key, std::chrono::steady_clock::time_point now) {
    while (!entries_.empty() && now - entries_.front().time > window_) {
        entries_.pop_front();
    }
    for (const auto& e : entries_) {
        if (e.key == key) {
            return true;
        }
    }
    entries_.push_back({key, now});
    if (entries_.size() > 512) {
        entries_.pop_front();
    }
    return false;
}

std::string DupeFilter::key_of(const Packet& packet) {
    // Path is excluded on purpose: the same packet via different digipeaters is a dupe.
    return upper(packet.source) + ">" + upper(packet.destination) + ":" + cut_line(packet.info);
}

std::vector<uint8_t> lora_aprs_encode(const Packet& packet) {
    std::vector<uint8_t> out = {0x3C, 0xFF, 0x01};
    const std::string text = to_tnc2(packet);
    out.insert(out.end(), text.begin(), text.end());
    return out;
}

bool lora_aprs_decode(const std::vector<uint8_t>& payload, Packet& packet) {
    std::size_t start = 0;
    if (payload.size() >= 3 && payload[0] == 0x3C && payload[1] == 0xFF && payload[2] == 0x01) {
        start = 3;
    }
    std::string text(payload.begin() + static_cast<std::ptrdiff_t>(start), payload.end());
    while (!text.empty() && (text.back() == '\0' || text.back() == '\r' || text.back() == '\n')) {
        text.pop_back();
    }
    if (!parse_tnc2(text, packet)) {
        return false;
    }
    // Header must look like callsigns (LoRa noise often decodes to garbage with ':' and '>').
    if (packet.source.empty() || packet.source.size() > 9) {
        return false;
    }
    for (char c : packet.source) {
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '-')) {
            return false;
        }
    }
    return true;
}

bool crossband_copy(const Packet& in, const std::string& mycall, Packet& out) {
    out = in;
    out.path.clear();
    std::size_t last_used = 0;
    bool any_used = false;
    for (std::size_t i = 0; i < in.path.size(); ++i) {
        if (upper(strip_star(in.path[i])) == upper(mycall)) {
            return false;
        }
        if (!in.path[i].empty() && in.path[i].back() == '*') {
            last_used = i;
            any_used = true;
        }
    }
    if (path_blocks_gating(in.path)) {
        // RFONLY/NOGATE are fine on RF, TCPIP/TCPXX came from the Internet: never relay those.
        for (const auto& raw : in.path) {
            const std::string p = upper(strip_star(raw));
            if (p == "TCPIP" || p == "TCPXX") {
                return false;
            }
        }
    }
    if (any_used) {
        for (std::size_t i = 0; i <= last_used; ++i) {
            const std::string p = strip_star(in.path[i]);
            const std::string u = upper(p);
            // Fully used WIDEn-N aliases (e.g. "WIDE2*") add no information.
            if (u.rfind("WIDE", 0) == 0 && u.find('-') == std::string::npos) {
                continue;
            }
            out.path.push_back(p);
        }
    }
    if (out.path.size() >= 8) {
        return false;
    }
    out.path.push_back(mycall + "*");
    return true;
}

bool digipeat_copy(const Packet& in, const std::string& mycall, Packet& out) {
    const std::string me = upper(mycall);
    if (me.empty() || upper(in.source) == me) {
        return false;
    }
    int first_unused = -1;
    for (std::size_t i = 0; i < in.path.size(); ++i) {
        const std::string p = upper(strip_star(in.path[i]));
        if (p == "TCPIP" || p == "TCPXX") {
            return false;
        }
        const bool used = !in.path[i].empty() && in.path[i].back() == '*';
        if (first_unused < 0 && !used) {
            first_unused = static_cast<int>(i);
        }
        if (p == me && (used || first_unused != static_cast<int>(i))) {
            return false;  // already digipeated by us
        }
    }
    if (first_unused < 0) {
        return false;
    }
    const std::string hop = upper(in.path[static_cast<std::size_t>(first_unused)]);
    if (hop != me && hop != "WIDE1-1") {
        return false;
    }
    out = in;
    out.path[static_cast<std::size_t>(first_unused)] = mycall + "*";
    return true;
}

uint32_t lora_airtime_ms(std::size_t payload_len, uint8_t sf, uint32_t bw_hz, uint8_t cr,
                         uint16_t preamble, bool crc) {
    const double t_sym = std::ldexp(1.0, sf) / static_cast<double>(bw_hz);  // seconds
    const int de = t_sym >= 0.016 ? 1 : 0;
    const int ih = 0;
    const int crc_on = crc ? 1 : 0;
    const int cr_idx = std::clamp(static_cast<int>(cr) - 4, 1, 4);
    const double num = 8.0 * static_cast<double>(payload_len) - 4.0 * sf + 28 + 16 * crc_on - 20 * ih;
    const double den = 4.0 * (sf - 2 * de);
    const double n_payload = 8 + std::max(std::ceil(num / den) * (cr_idx + 4), 0.0);
    const double t_preamble = (preamble + 4.25) * t_sym;
    return static_cast<uint32_t>(std::ceil((t_preamble + n_payload * t_sym) * 1000.0));
}

} // namespace aprs
