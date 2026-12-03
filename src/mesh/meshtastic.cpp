/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Wire format from the Meshtastic firmware (RadioInterface.h PacketHeader,
 * CryptoEngine nonce, Channels::getHash) and meshtastic/protobufs (mesh.proto).
 */

#include "meshtastic.h"

#include "aes128.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace mesh {
namespace {

constexpr uint8_t kDefaultKey[16] = {0xd4, 0xf1, 0xbb, 0x3a, 0x20, 0x29, 0x07, 0x59,
                                     0xf0, 0xbc, 0xff, 0xab, 0xcf, 0x4e, 0x69, 0x01};

// Meshtastic slots follow the firmware's djb2 rule; MeshCore presets come from the community
// list used by LoRa Decoder (EU Narrow = LoRaSardegna / EU reference); LoRaWAN listens on one
// uplink channel at one SF (the decoder reads the MAC header only).
constexpr Preset kPresets[] = {
    {"EU868 LongFast", 869525000, 250000, 11, 5, "LongFast"},
    {"EU868 MediumFast", 869525000, 250000, 9, 5, "MediumFast"},
    {"EU868 LongSlow", 869525000, 125000, 12, 8, "LongSlow"},
    {"EU433 LongFast", 433875000, 250000, 11, 5, "LongFast"},
    {"US LongFast", 906875000, 250000, 11, 5, "LongFast"},
    {"MeshCore EU Narrow", 869618000, 62500, 8, 8, "", 0x12, 32, "MeshCore"},
    {"MeshCore EU Legacy", 869525000, 250000, 11, 5, "", 0x12, 16, "MeshCore"},
    {"MeshCore US", 910525000, 62500, 7, 5, "", 0x12, 32, "MeshCore"},
    {"LoRaWAN 868.1 SF7", 868100000, 125000, 7, 5, "", 0x34, 8, "LoRaWAN"},
    {"LoRaWAN 868.1 SF12", 868100000, 125000, 12, 5, "", 0x34, 8, "LoRaWAN"},
};

uint32_t rd32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

void wr32(std::vector<uint8_t>& v, uint32_t x) {
    for (int i = 0; i < 4; ++i) v.push_back(static_cast<uint8_t>(x >> (8 * i)));
}

// ---- protobuf helpers
struct Reader {
    const uint8_t* p;
    const uint8_t* end;
    bool varint(uint64_t& v) {
        v = 0;
        for (int shift = 0; shift < 64 && p < end; shift += 7) {
            const uint8_t b = *p++;
            v |= static_cast<uint64_t>(b & 0x7F) << shift;
            if (!(b & 0x80)) return true;
        }
        return false;
    }
    // Calls f(field, wire, value, data, len) for each field; false on malformed input.
    template <typename F>
    bool each(F f) {
        while (p < end) {
            uint64_t key = 0;
            if (!varint(key)) return false;
            const uint32_t field = static_cast<uint32_t>(key >> 3);
            const int wire = static_cast<int>(key & 7);
            uint64_t value = 0;
            const uint8_t* data = nullptr;
            std::size_t len = 0;
            switch (wire) {
                case 0:
                    if (!varint(value)) return false;
                    break;
                case 1:
                    if (end - p < 8) return false;
                    for (int i = 7; i >= 0; --i) value = (value << 8) | p[i];
                    p += 8;
                    break;
                case 2: {
                    uint64_t l = 0;
                    if (!varint(l) || l > static_cast<uint64_t>(end - p)) return false;
                    data = p;
                    len = static_cast<std::size_t>(l);
                    p += len;
                    break;
                }
                case 5:
                    if (end - p < 4) return false;
                    value = rd32(p);
                    p += 4;
                    break;
                default:
                    return false;
            }
            if (field == 0) return false;
            f(field, wire, value, data, len);
        }
        return true;
    }
};

void put_varint(std::vector<uint8_t>& v, uint64_t x) {
    while (x >= 0x80) {
        v.push_back(static_cast<uint8_t>(x | 0x80));
        x >>= 7;
    }
    v.push_back(static_cast<uint8_t>(x));
}
void put_key(std::vector<uint8_t>& v, uint32_t field, int wire) {
    put_varint(v, (static_cast<uint64_t>(field) << 3) | static_cast<uint64_t>(wire));
}
void put_bytes(std::vector<uint8_t>& v, uint32_t field, const void* data, std::size_t len) {
    put_key(v, field, 2);
    put_varint(v, len);
    const auto* b = static_cast<const uint8_t*>(data);
    v.insert(v.end(), b, b + len);
}
void put_fixed32(std::vector<uint8_t>& v, uint32_t field, uint32_t x) {
    put_key(v, field, 5);
    wr32(v, x);
}

std::string clean_text(const uint8_t* data, std::size_t len, std::size_t max) {
    std::string s(reinterpret_cast<const char*>(data), std::min(len, max));
    for (auto& c : s) {
        if (static_cast<unsigned char>(c) < 0x20) c = ' ';
    }
    return s;
}

} // namespace

const char* port_name(uint32_t port) {
    switch (port) {
        case kPortText: return "text";
        case kPortRemoteHardware: return "remote hw";
        case kPortPosition: return "position";
        case kPortNodeInfo: return "nodeinfo";
        case kPortRouting: return "routing";
        case kPortAdmin: return "admin";
        case kPortTelemetry: return "telemetry";
        case kPortTraceroute: return "traceroute";
        case kPortNeighborInfo: return "neighbors";
        case kPortMapReport: return "map report";
        default: return "other";
    }
}

const Preset* presets(std::size_t& count) {
    count = sizeof(kPresets) / sizeof(kPresets[0]);
    return kPresets;
}

igate::LoraModem preset_modem(const Preset& p) {
    igate::LoraModem m;
    m.freq_hz = p.freq_hz;
    m.bandwidth_hz = p.bandwidth_hz;
    m.spreading_factor = p.spreading_factor;
    m.coding_rate = p.coding_rate;
    m.sync_word = p.sync_word;
    m.preamble = p.preamble;
    m.iq_inverted = false;
    m.crc_on = true;
    return m;
}

bool parse_header(const std::vector<uint8_t>& frame, Header& h) {
    if (frame.size() < 16) return false;
    const uint8_t* p = frame.data();
    h.dest = rd32(p);
    h.from = rd32(p + 4);
    h.id = rd32(p + 8);
    h.flags = p[12];
    h.channel = p[13];
    h.next_hop = p[14];
    h.relay_node = p[15];
    return h.from != 0 && h.from != kBroadcast;
}

std::vector<uint8_t> build_header(const Header& h) {
    std::vector<uint8_t> v;
    wr32(v, h.dest);
    wr32(v, h.from);
    wr32(v, h.id);
    v.push_back(h.flags);
    v.push_back(h.channel);
    v.push_back(h.next_hop);
    v.push_back(h.relay_node);
    return v;
}

std::vector<uint8_t> default_key() {
    return std::vector<uint8_t>(kDefaultKey, kDefaultKey + 16);
}

bool expand_key(const std::vector<uint8_t>& psk, std::array<uint8_t, 16>& key) {
    if (psk.size() == 16) {
        std::copy(psk.begin(), psk.end(), key.begin());
        return true;
    }
    if (psk.size() == 1 && psk[0] != 0) {
        std::copy(kDefaultKey, kDefaultKey + 16, key.begin());
        key[15] = static_cast<uint8_t>(key[15] + psk[0] - 1);
        return true;
    }
    return false;  // no encryption (0) or AES-256 keys are not supported
}

uint8_t channel_hash(const std::string& name, const std::array<uint8_t, 16>& key) {
    uint8_t h = 0;
    for (char c : name) h ^= static_cast<uint8_t>(c);
    for (uint8_t b : key) h ^= b;
    return h;
}

bool base64_decode(const std::string& in, std::vector<uint8_t>& out) {
    out.clear();
    uint32_t acc = 0;
    int bits = 0;
    for (char c : in) {
        int v;
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
        else if (c >= '0' && c <= '9') v = c - '0' + 52;
        else if (c == '+' || c == '-') v = 62;
        else if (c == '/' || c == '_') v = 63;
        else if (c == '=') break;
        else if (c == ' ' || c == '\n' || c == '\r') continue;
        else return false;
        acc = (acc << 6) | static_cast<uint32_t>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<uint8_t>(acc >> bits));
        }
    }
    return true;
}

std::array<uint8_t, 16> nonce(uint32_t packet_id, uint32_t from) {
    std::array<uint8_t, 16> n{};
    for (int i = 0; i < 4; ++i) n[static_cast<std::size_t>(i)] = static_cast<uint8_t>(packet_id >> (8 * i));
    // bytes 4..7: high half of the 64-bit packet id (0)
    for (int i = 0; i < 4; ++i) n[static_cast<std::size_t>(8 + i)] = static_cast<uint8_t>(from >> (8 * i));
    return n;
}

void crypt(const std::array<uint8_t, 16>& key, uint32_t packet_id, uint32_t from, std::vector<uint8_t>& payload) {
    const auto n = nonce(packet_id, from);
    aes128_ctr(key.data(), n.data(), payload.data(), payload.size());
}

bool parse_data(const std::vector<uint8_t>& buf, Data& out) {
    out = Data{};
    bool has_port = false;
    Reader r{buf.data(), buf.data() + buf.size()};
    const bool ok = r.each([&](uint32_t field, int wire, uint64_t value, const uint8_t* data, std::size_t len) {
        if (field == 1 && wire == 0) {
            out.port = static_cast<uint32_t>(value);
            has_port = true;
        } else if (field == 2 && wire == 2) {
            out.payload.assign(data, data + len);
        } else if (field == 6 && wire == 5) {
            out.request_id = static_cast<uint32_t>(value);
        }
    });
    return ok && has_port && out.port != 0 && out.port < 512;
}

std::vector<uint8_t> build_data(uint32_t port, const std::vector<uint8_t>& payload) {
    std::vector<uint8_t> v;
    put_key(v, 1, 0);
    put_varint(v, port);
    put_bytes(v, 2, payload.data(), payload.size());
    return v;
}

bool parse_position(const std::vector<uint8_t>& buf, Position& out) {
    out = Position{};
    bool lat = false, lon = false;
    Reader r{buf.data(), buf.data() + buf.size()};
    const bool ok = r.each([&](uint32_t field, int wire, uint64_t value, const uint8_t*, std::size_t) {
        if (field == 1 && wire == 5) {
            out.lat = static_cast<int32_t>(static_cast<uint32_t>(value)) * 1e-7;
            lat = true;
        } else if (field == 2 && wire == 5) {
            out.lon = static_cast<int32_t>(static_cast<uint32_t>(value)) * 1e-7;
            lon = true;
        } else if (field == 3 && wire == 0) {
            out.alt_m = static_cast<int32_t>(static_cast<uint32_t>(value));
            out.has_alt = true;
        }
    });
    out.has_lat = lat && lon && !(out.lat == 0 && out.lon == 0);
    return ok;
}

std::vector<uint8_t> build_position(double lat, double lon, int alt_m) {
    std::vector<uint8_t> v;
    put_fixed32(v, 1, static_cast<uint32_t>(static_cast<int32_t>(lat * 1e7)));
    put_fixed32(v, 2, static_cast<uint32_t>(static_cast<int32_t>(lon * 1e7)));
    put_key(v, 3, 0);
    put_varint(v, static_cast<uint32_t>(alt_m));
    return v;
}

bool parse_user(const std::vector<uint8_t>& buf, User& out) {
    out = User{};
    Reader r{buf.data(), buf.data() + buf.size()};
    return r.each([&](uint32_t field, int wire, uint64_t value, const uint8_t* data, std::size_t len) {
        if (wire == 2 && field == 1) out.id = clean_text(data, len, 16);
        else if (wire == 2 && field == 2) out.long_name = clean_text(data, len, 40);
        else if (wire == 2 && field == 3) out.short_name = clean_text(data, len, 8);
        else if (wire == 0 && field == 5) out.hw_model = static_cast<uint32_t>(value);
    });
}

std::vector<uint8_t> build_user(const User& u) {
    std::vector<uint8_t> v;
    put_bytes(v, 1, u.id.data(), u.id.size());
    put_bytes(v, 2, u.long_name.data(), u.long_name.size());
    put_bytes(v, 3, u.short_name.data(), u.short_name.size());
    if (u.hw_model) {
        put_key(v, 5, 0);
        put_varint(v, u.hw_model);
    }
    return v;
}

std::string node_id(uint32_t num) {
    char b[12];
    std::snprintf(b, sizeof(b), "!%08x", num);
    return b;
}

std::vector<uint8_t> build_frame(const Header& h, const std::array<uint8_t, 16>& key, uint32_t port,
                                 const std::vector<uint8_t>& payload) {
    auto frame = build_header(h);
    auto data = build_data(port, payload);
    crypt(key, h.id, h.from, data);
    frame.insert(frame.end(), data.begin(), data.end());
    return frame;
}

// ---------------------------------------------------------------- tracker

void Tracker::set_channel(const std::string& name, const std::array<uint8_t, 16>& key) {
    channel_name_ = name;
    key_ = key;
    hash_ = channel_hash(name, key);
}

void Tracker::clear() {
    nodes_.clear();
    messages_.clear();
    seen_.clear();
    frames_ = decoded_ = other_channel_ = duplicates_ = 0;
}

Node& Tracker::node(uint32_t num) {
    auto it = std::find_if(nodes_.begin(), nodes_.end(), [&](const Node& n) { return n.num == num; });
    if (it != nodes_.end()) return *it;
    if (nodes_.size() >= 200) {
        auto oldest = std::min_element(nodes_.begin(), nodes_.end(),
                                       [](const Node& a, const Node& b) { return a.last_heard_s < b.last_heard_s; });
        nodes_.erase(oldest);
    }
    nodes_.push_back(Node{});
    nodes_.back().num = num;
    return nodes_.back();
}

std::string Tracker::display_name(uint32_t num) const {
    if (num == kBroadcast) return "all";
    for (const auto& n : nodes_) {
        if (n.num == num) {
            if (!n.short_name.empty()) return n.short_name;
            if (!n.long_name.empty()) return n.long_name;
        }
    }
    return node_id(num);
}

RxResult Tracker::receive(const std::vector<uint8_t>& frame, float rssi, float snr, double now_s) {
    RxResult res;
    ++frames_;
    if (!parse_header(frame, res.header)) return res;
    res.header_ok = true;
    const auto& h = res.header;
    // Every relayed copy of a packet carries the same (from, id): count it once.
    const auto key = std::make_pair(h.from, h.id);
    const bool dup = std::find(seen_.begin(), seen_.end(), key) != seen_.end();
    if (dup) {
        ++duplicates_;
    } else {
        seen_.push_back(key);
        if (seen_.size() > 64) seen_.erase(seen_.begin());
    }
    Node& n = node(h.from);
    if (!dup) {
        ++n.packets;
        n.rssi = rssi;
        n.snr = snr;
        n.last_heard_s = now_s;
        n.hops = h.hop_start() >= h.hop_limit() && h.hop_start() > 0 ? h.hop_start() - h.hop_limit() : -1;
    }
    if (h.channel != hash_) {
        ++other_channel_;
        return res;
    }
    std::vector<uint8_t> payload(frame.begin() + 16, frame.end());
    crypt(key_, h.id, h.from, payload);
    if (!parse_data(payload, res.data)) return res;
    res.decrypted = true;
    if (dup) return res;
    ++decoded_;
    switch (res.data.port) {
        case kPortText: {
            TextMessage m;
            m.from = h.from;
            m.to = h.dest;
            m.text = clean_text(res.data.payload.data(), res.data.payload.size(), 240);
            m.rssi = rssi;
            m.snr = snr;
            m.time_s = now_s;
            messages_.push_back(std::move(m));
            if (messages_.size() > 100) messages_.erase(messages_.begin());
            break;
        }
        case kPortPosition: {
            Position p;
            if (parse_position(res.data.payload, p) && p.has_lat) {
                n.has_position = true;
                n.lat = p.lat;
                n.lon = p.lon;
                n.alt_m = p.alt_m;
            }
            break;
        }
        case kPortNodeInfo: {
            User u;
            if (parse_user(res.data.payload, u)) {
                if (!u.long_name.empty()) n.long_name = u.long_name;
                if (!u.short_name.empty()) n.short_name = u.short_name;
            }
            break;
        }
        default:
            break;
    }
    return res;
}

} // namespace mesh
