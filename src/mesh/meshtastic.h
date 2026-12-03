/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Receive-only Meshtastic support in plain C++:
 *  - LoRa modem presets (LongFast etc.) and region frequencies;
 *  - the 16-byte over-the-air header;
 *  - channel key expansion (default "AQ==" key), channel hash, AES-128-CTR
 *    payload decryption with the (packet id, sender) nonce;
 *  - a minimal protobuf reader for Data, Position, User (NodeInfo) and text;
 *  - a node / message table.
 * Encoders for the same structures feed the simulator and the tests.
 */

#pragma once

#include "settings.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace mesh {

constexpr uint32_t kBroadcast = 0xFFFFFFFF;
constexpr uint8_t kMeshSyncWord = 0x2B;

enum Port : uint32_t {
    kPortText = 1,
    kPortRemoteHardware = 2,
    kPortPosition = 3,
    kPortNodeInfo = 4,
    kPortRouting = 5,
    kPortAdmin = 6,
    kPortTelemetry = 67,
    kPortTraceroute = 70,
    kPortNeighborInfo = 71,
    kPortMapReport = 73,
};
const char* port_name(uint32_t port);

struct Preset {
    const char* label;
    uint32_t freq_hz;
    uint32_t bandwidth_hz;
    uint8_t spreading_factor;
    uint8_t coding_rate;
    const char* channel_name;  // default primary channel name (used for the hash); "" when not Meshtastic
    uint8_t sync_word{kMeshSyncWord};
    uint16_t preamble{16};
    const char* protocol{"Meshtastic"};  // what the preset is meant for (the decoder still tries all)
};
const Preset* presets(std::size_t& count);
igate::LoraModem preset_modem(const Preset& p);

struct Header {
    uint32_t dest{0};
    uint32_t from{0};
    uint32_t id{0};
    uint8_t flags{0};
    uint8_t channel{0};  // channel hash
    uint8_t next_hop{0};
    uint8_t relay_node{0};
    int hop_limit() const { return flags & 7; }
    int hop_start() const { return (flags >> 5) & 7; }
    bool want_ack() const { return (flags >> 3) & 1; }
    bool via_mqtt() const { return (flags >> 4) & 1; }
};

bool parse_header(const std::vector<uint8_t>& frame, Header& h);
std::vector<uint8_t> build_header(const Header& h);

// "AQ==" style keys: 1 byte -> default key with the last byte changed; 16 bytes as is.
bool expand_key(const std::vector<uint8_t>& psk, std::array<uint8_t, 16>& key);
std::vector<uint8_t> default_key();
uint8_t channel_hash(const std::string& name, const std::array<uint8_t, 16>& key);
bool base64_decode(const std::string& in, std::vector<uint8_t>& out);
std::array<uint8_t, 16> nonce(uint32_t packet_id, uint32_t from);
void crypt(const std::array<uint8_t, 16>& key, uint32_t packet_id, uint32_t from, std::vector<uint8_t>& payload);

struct Data {
    uint32_t port{0};
    std::vector<uint8_t> payload;
    uint32_t request_id{0};
};
bool parse_data(const std::vector<uint8_t>& buf, Data& out);
std::vector<uint8_t> build_data(uint32_t port, const std::vector<uint8_t>& payload);

struct Position {
    bool has_lat{false};
    double lat{0}, lon{0};
    bool has_alt{false};
    int alt_m{0};
};
bool parse_position(const std::vector<uint8_t>& buf, Position& out);
std::vector<uint8_t> build_position(double lat, double lon, int alt_m);

struct User {
    std::string id, long_name, short_name;
    uint32_t hw_model{0};
};
bool parse_user(const std::vector<uint8_t>& buf, User& out);
std::vector<uint8_t> build_user(const User& u);

std::string node_id(uint32_t num);  // "!a1b2c3d4"

// Complete over-the-air frame (header + encrypted Data).
std::vector<uint8_t> build_frame(const Header& h, const std::array<uint8_t, 16>& key, uint32_t port,
                                 const std::vector<uint8_t>& payload);

struct Node {
    uint32_t num{0};
    std::string long_name, short_name;
    bool has_position{false};
    double lat{0}, lon{0};
    int alt_m{0};
    float rssi{0}, snr{0};
    int hops{-1};
    uint32_t packets{0};
    double last_heard_s{0};
};

struct TextMessage {
    uint32_t from{0};
    uint32_t to{0};
    std::string text;
    float rssi{0}, snr{0};
    double time_s{0};
};

struct RxResult {
    bool header_ok{false};
    bool decrypted{false};  // channel hash matched and the Data parsed
    Header header;
    Data data;
};

class Tracker {
public:
    void set_channel(const std::string& name, const std::array<uint8_t, 16>& key);
    RxResult receive(const std::vector<uint8_t>& frame, float rssi, float snr, double now_s);
    const std::vector<Node>& nodes() const { return nodes_; }
    const std::vector<TextMessage>& messages() const { return messages_; }  // newest last
    std::string display_name(uint32_t num) const;
    uint32_t frames() const { return frames_; }
    uint32_t decoded() const { return decoded_; }
    uint32_t other_channel() const { return other_channel_; }
    uint32_t duplicates() const { return duplicates_; }
    void clear();

private:
    Node& node(uint32_t num);
    std::string channel_name_{"LongFast"};
    std::array<uint8_t, 16> key_{};
    uint8_t hash_{0};
    std::vector<Node> nodes_;
    std::vector<TextMessage> messages_;
    std::vector<std::pair<uint32_t, uint32_t>> seen_;  // (from, id) of recent packets
    uint32_t frames_{0}, decoded_{0}, other_channel_{0}, duplicates_{0};
};

} // namespace mesh
