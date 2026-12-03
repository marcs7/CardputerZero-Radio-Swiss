/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "packet_log.h"

#include "loradec/packet_decoder.h"

namespace mesh {

bool PacketLog::configure(const std::string& channel, const std::string& psk_base64) {
    meshtastic_keys_ = decoder::meshtastic::default_channel_keys();
    meshcore_channels_ = decoder::meshcore::default_channels();
    if (channel.empty()) return true;
    std::vector<uint8_t> psk;
    if (!decoder::base64_decode(psk_base64, psk)) return false;
    decoder::meshtastic::ChannelKey k;
    k.name = channel;
    k.key = decoder::meshtastic::expand_psk(psk);
    meshtastic_keys_.insert(meshtastic_keys_.begin(), k);
    return true;
}

const LoggedPacket& PacketLog::add(const std::vector<uint8_t>& data, float rssi, float snr, bool crc_error,
                                   double time_s, uint8_t sync_word, uint32_t bandwidth_hz) {
    decoder::DecodeContext ctx;
    ctx.sync_word = sync_word;
    ctx.bandwidth_hz = bandwidth_hz;
    ctx.meshtastic_keys = &meshtastic_keys_;
    ctx.meshcore_channels = &meshcore_channels_;
    LoggedPacket p;
    p.decoded = decoder::decode_packet(data.data(), data.size(), ctx);
    if (crc_error) p.decoded.summary = "[CRC] " + p.decoded.summary;
    p.raw = data;
    p.rssi = rssi;
    p.snr = snr;
    p.time_s = time_s;
    p.crc_error = crc_error;
    ++counts_[static_cast<int>(p.decoded.protocol) & 3];
    ++total_;
    entries_.push_back(std::move(p));
    while (entries_.size() > kMax) entries_.pop_front();
    return entries_.back();
}

void PacketLog::clear() {
    entries_.clear();
    for (auto& c : counts_) c = 0;
    total_ = 0;
}

const char* protocol_tag(decoder::Protocol p) {
    switch (p) {
        case decoder::Protocol::Meshtastic: return "MT";
        case decoder::Protocol::MeshCore: return "MC";
        case decoder::Protocol::LoRaWAN: return "LW";
        default: return "RAW";
    }
}

} // namespace mesh
