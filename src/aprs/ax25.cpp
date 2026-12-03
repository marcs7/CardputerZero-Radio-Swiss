/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "ax25.h"

#include <cctype>

namespace aprs {
namespace {

constexpr std::size_t kMaxDigis = 8;

bool decode_address(const uint8_t* p, std::string& call, bool& h_bit, bool& last) {
    call.clear();
    for (int i = 0; i < 6; ++i) {
        if (p[i] & 0x01) {
            return false;  // extension bit set inside the callsign
        }
        const char c = static_cast<char>(p[i] >> 1);
        if (c == ' ') {
            continue;
        }
        if (!std::isalnum(static_cast<unsigned char>(c))) {
            return false;
        }
        call.push_back(c);
    }
    if (call.empty()) {
        return false;
    }
    const int ssid = (p[6] >> 1) & 0x0F;
    if (ssid) {
        call += "-" + std::to_string(ssid);
    }
    h_bit = (p[6] & 0x80) != 0;
    last = (p[6] & 0x01) != 0;
    return true;
}

bool encode_address(const std::string& text, bool h_bit, bool last, std::vector<uint8_t>& out) {
    std::string call = text;
    bool used = false;
    if (!call.empty() && call.back() == '*') {
        call.pop_back();
        used = true;
    }
    if (!valid_ax25_call(call)) {
        return false;
    }
    const auto dash = call.find('-');
    const std::string base = call.substr(0, dash);
    const int ssid = dash == std::string::npos ? 0 : std::stoi(call.substr(dash + 1));
    for (std::size_t i = 0; i < 6; ++i) {
        const char c = i < base.size() ? base[i] : ' ';
        out.push_back(static_cast<uint8_t>(static_cast<uint8_t>(c) << 1));
    }
    uint8_t s = static_cast<uint8_t>(0x60 | (ssid << 1));
    if (h_bit || used) {
        s |= 0x80;
    }
    if (last) {
        s |= 0x01;
    }
    out.push_back(s);
    return true;
}

} // namespace

bool valid_ax25_call(const std::string& call) {
    const auto dash = call.find('-');
    const std::string base = call.substr(0, dash);
    if (base.empty() || base.size() > 6) {
        return false;
    }
    for (char c : base) {
        if (!std::isalnum(static_cast<unsigned char>(c)) || std::islower(static_cast<unsigned char>(c))) {
            return false;
        }
    }
    if (dash == std::string::npos) {
        return true;
    }
    const std::string ssid = call.substr(dash + 1);
    if (ssid.empty() || ssid.size() > 2) {
        return false;
    }
    for (char c : ssid) {
        if (!std::isdigit(static_cast<unsigned char>(c))) {
            return false;
        }
    }
    if (ssid.size() == 2 && ssid[0] == '0') {
        return false;
    }
    return std::stoi(ssid) <= 15;
}

std::string normalize_call(const std::string& call) {
    std::string out;
    for (char c : call) {
        if (!std::isspace(static_cast<unsigned char>(c))) {
            out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
        }
    }
    if (out.size() > 2 && out.compare(out.size() - 2, 2, "-0") == 0) {
        out.resize(out.size() - 2);
    }
    return valid_ax25_call(out) ? out : std::string();
}

std::string base_call(const std::string& call) {
    return call.substr(0, call.find('-'));
}

bool ax25_decode(const uint8_t* data, std::size_t len, Packet& out, std::string& error) {
    out = Packet{};
    if (len < 16) {
        error = "frame too short";
        return false;
    }
    bool h = false;
    bool last = false;
    if (!decode_address(data, out.destination, h, last) || last) {
        error = "bad destination address";
        return false;
    }
    if (!decode_address(data + 7, out.source, h, last)) {
        error = "bad source address";
        return false;
    }
    std::size_t pos = 14;
    while (!last) {
        if (out.path.size() >= kMaxDigis || pos + 7 > len) {
            error = "bad digipeater list";
            return false;
        }
        std::string digi;
        if (!decode_address(data + pos, digi, h, last)) {
            error = "bad digipeater address";
            return false;
        }
        out.path.push_back(h ? digi + "*" : digi);
        pos += 7;
    }
    // Only the last repeated digipeater carries '*' in TNC2 notation.
    for (std::size_t i = 0; i + 1 < out.path.size(); ++i) {
        if (!out.path[i].empty() && out.path[i].back() == '*' && out.path[i + 1].back() == '*') {
            out.path[i].pop_back();
        }
    }
    if (pos + 2 > len) {
        error = "missing control/PID";
        return false;
    }
    if (data[pos] != 0x03) {
        error = "not a UI frame";
        return false;
    }
    if (data[pos + 1] != 0xF0) {
        error = "PID is not 0xF0";
        return false;
    }
    out.info.assign(reinterpret_cast<const char*>(data + pos + 2), len - pos - 2);
    return true;
}

bool ax25_encode(const Packet& packet, std::vector<uint8_t>& out, std::string& error) {
    out.clear();
    if (packet.path.size() > kMaxDigis) {
        error = "too many digipeaters";
        return false;
    }
    // TNC2 marks only the last used digi; every earlier one is used as well.
    std::size_t last_used = 0;
    bool any_used = false;
    for (std::size_t i = 0; i < packet.path.size(); ++i) {
        if (!packet.path[i].empty() && packet.path[i].back() == '*') {
            last_used = i;
            any_used = true;
        }
    }
    // AX.25 2.x command frame: C bit set in the destination SSID byte (as Direwolf does).
    if (!encode_address(packet.destination, true, false, out)) {
        error = "invalid destination " + packet.destination;
        return false;
    }
    if (!encode_address(packet.source, false, packet.path.empty(), out)) {
        error = "invalid source " + packet.source;
        return false;
    }
    for (std::size_t i = 0; i < packet.path.size(); ++i) {
        const bool used = any_used && i <= last_used;
        if (!encode_address(packet.path[i], used, i + 1 == packet.path.size(), out)) {
            error = "invalid path element " + packet.path[i];
            return false;
        }
    }
    out.push_back(0x03);
    out.push_back(0xF0);
    out.insert(out.end(), packet.info.begin(), packet.info.end());
    return true;
}

std::string to_tnc2(const Packet& packet) {
    std::string out = packet.source + ">" + packet.destination;
    for (const auto& p : packet.path) {
        out += "," + p;
    }
    out += ":" + packet.info;
    return out;
}

bool parse_tnc2(const std::string& line, Packet& out) {
    out = Packet{};
    const auto colon = line.find(':');
    const auto gt = line.find('>');
    if (colon == std::string::npos || gt == std::string::npos || gt > colon || gt == 0) {
        return false;
    }
    out.source = line.substr(0, gt);
    const std::string header = line.substr(gt + 1, colon - gt - 1);
    std::size_t start = 0;
    bool first = true;
    while (start <= header.size()) {
        const auto comma = header.find(',', start);
        const std::string item = header.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
        if (item.empty()) {
            return false;
        }
        if (first) {
            out.destination = item;
            first = false;
        } else {
            out.path.push_back(item);
        }
        if (comma == std::string::npos) {
            break;
        }
        start = comma + 1;
    }
    out.info = line.substr(colon + 1);
    return !out.destination.empty();
}

std::string printable(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (unsigned char c : text) {
        out.push_back(c >= 0x20 && c < 0x7F ? static_cast<char>(c) : '.');
    }
    return out;
}

// ---------------------------------------------------------------- KISS

std::vector<uint8_t> kiss_encode(const std::vector<uint8_t>& frame, uint8_t port) {
    std::vector<uint8_t> out;
    out.reserve(frame.size() + 4);
    out.push_back(kKissFend);
    out.push_back(static_cast<uint8_t>((port & 0x0F) << 4));
    for (uint8_t b : frame) {
        if (b == kKissFend) {
            out.push_back(kKissFesc);
            out.push_back(kKissTfend);
        } else if (b == kKissFesc) {
            out.push_back(kKissFesc);
            out.push_back(kKissTfesc);
        } else {
            out.push_back(b);
        }
    }
    out.push_back(kKissFend);
    return out;
}

void KissDecoder::reset() {
    buffer_.clear();
    in_frame_ = false;
    escape_ = false;
}

void KissDecoder::feed(const uint8_t* data, std::size_t len) {
    for (std::size_t i = 0; i < len; ++i) {
        const uint8_t b = data[i];
        if (b == kKissFend) {
            if (in_frame_ && !buffer_.empty()) {
                const uint8_t type = buffer_[0];
                if ((type & 0x0F) == 0 && buffer_.size() > 1) {
                    std::vector<uint8_t> payload(buffer_.begin() + 1, buffer_.end());
                    if (on_frame_) {
                        on_frame_(static_cast<uint8_t>(type >> 4), payload);
                    }
                }
            }
            buffer_.clear();
            in_frame_ = true;
            escape_ = false;
            continue;
        }
        if (!in_frame_) {
            continue;
        }
        if (escape_) {
            escape_ = false;
            if (b == kKissTfend) {
                buffer_.push_back(kKissFend);
            } else if (b == kKissTfesc) {
                buffer_.push_back(kKissFesc);
            } else {
                buffer_.push_back(b);  // protocol violation: keep the byte
            }
            continue;
        }
        if (b == kKissFesc) {
            escape_ = true;
            continue;
        }
        if (buffer_.size() < 1024) {
            buffer_.push_back(b);
        }
    }
}

} // namespace aprs
