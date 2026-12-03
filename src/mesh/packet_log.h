/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Log of the LoRa frames heard by the decoder page, each one run through the LoRa packet
 * decoder (Meshtastic ports, MeshCore, LoRaWAN, raw: see src/loradec).
 */

#pragma once

#include "loradec/decoded_packet.h"
#include "loradec/meshcore.h"
#include "loradec/meshtastic.h"

#include <cstdint>
#include <deque>
#include <string>
#include <vector>

namespace mesh {

struct LoggedPacket {
    decoder::DecodedPacket decoded;
    std::vector<uint8_t> raw;
    float rssi{0};
    float snr{0};
    double time_s{0};
    bool crc_error{false};
};

class PacketLog {
public:
    static constexpr std::size_t kMax = 150;

    // Keys and channels used by the decoder. `psk_base64`/`channel` add the configured
    // Meshtastic primary channel to the defaults (every preset name with AQ==).
    bool configure(const std::string& channel, const std::string& psk_base64);
    const LoggedPacket& add(const std::vector<uint8_t>& data, float rssi, float snr, bool crc_error, double time_s,
                            uint8_t sync_word, uint32_t bandwidth_hz);
    const std::deque<LoggedPacket>& entries() const { return entries_; }  // oldest first
    uint32_t count(decoder::Protocol p) const { return counts_[static_cast<int>(p)]; }
    uint32_t total() const { return total_; }
    void clear();

private:
    std::vector<decoder::meshtastic::ChannelKey> meshtastic_keys_{decoder::meshtastic::default_channel_keys()};
    std::vector<decoder::meshcore::Channel> meshcore_channels_{decoder::meshcore::default_channels()};
    std::deque<LoggedPacket> entries_;
    uint32_t counts_[4]{};
    uint32_t total_{0};
};

// "MT", "MC", "LW", "RAW"
const char* protocol_tag(decoder::Protocol p);

} // namespace mesh
