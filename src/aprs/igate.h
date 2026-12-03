/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * APRS-IS helpers and RF->IS gating rules (https://www.aprs-is.net/IGating.aspx,
 * https://www.aprs-is.net/q.aspx), plus LoRa-APRS framing ("<\xff\x01" + TNC2).
 */

#pragma once

#include "ax25.h"

#include <chrono>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

namespace aprs {

// APRS-IS passcode for a callsign (SSID ignored, case-insensitive).
int aprsis_passcode(const std::string& callsign);

// "user CALL pass N vers SOFT VER[ filter F]" (no line terminator).
std::string aprsis_login(const std::string& callsign, int passcode, const std::string& software,
                         const std::string& version, const std::string& filter);

enum class GateResult {
    Gate,
    Empty,        // no info field
    NoGatePath,   // TCPIP / TCPXX / NOGATE / RFONLY in the path
    Query,        // general query '?': answered locally, never gated
    BadThirdParty,// third-party packet that must not go to APRS-IS
    BadHeader,    // invalid source / destination
    Duplicate,    // same packet gated within the dupe window
    OwnPacket,    // our own transmission heard back
};

const char* gate_result_name(GateResult result);

// Applies the IGate rules to an RF packet. On Gate, `line` is the APRS-IS line
// (without CR/LF): "SRC>DST,PATH,qAO,IGATE:info". Third-party packets are unwrapped.
// Info is cut at the first CR/LF (APRS-IS is line based).
// `q` is the q construct: "qAO" for a receive-only IGate (ours: the RTL-SDR cannot
// transmit), "qAR" for a bidirectional one.
GateResult igate_rf_packet(const Packet& packet, const std::string& igate_call, std::string& line,
                           const std::string& q = "qAO");

// Remembers recently gated packets (source+destination+info) for `window`.
class DupeFilter {
public:
    explicit DupeFilter(std::chrono::seconds window = std::chrono::seconds(30)) : window_(window) {}
    // Returns true when `key` was seen within the window; records it otherwise.
    bool seen(const std::string& key, std::chrono::steady_clock::time_point now);
    static std::string key_of(const Packet& packet);
    void clear() { entries_.clear(); }

private:
    struct Entry {
        std::string key;
        std::chrono::steady_clock::time_point time;
    };
    std::chrono::seconds window_;
    std::deque<Entry> entries_;
};

// ---------------------------------------------------------------- LoRa-APRS
// Payload used by the lora-aprs / CA2RXU / OE5BPA firmwares: 0x3C 0xFF 0x01 + TNC2.
std::vector<uint8_t> lora_aprs_encode(const Packet& packet);
// Accepts the prefixed form, or bare TNC2 text. Returns false for non-APRS payloads.
bool lora_aprs_decode(const std::vector<uint8_t>& payload, Packet& packet);

// Digipeat-style copy for the VHF->LoRa bridge: keeps the used part of the path,
// drops unused aliases and appends "MYCALL*". Fails when the path is already full,
// or the packet already went through `mycall`.
bool crossband_copy(const Packet& in, const std::string& mycall, Packet& out);

// Fill-in digipeater (LoRa-APRS style, as the CA2RXU / lora-aprs digis do):
// the first unused path entry must be our call (-> "MYCALL*") or WIDE1-1
// (-> "MYCALL*"). Fails for our own packets, packets that already went through
// `mycall`, Internet packets (TCPIP/TCPXX) and paths without a usable hop.
bool digipeat_copy(const Packet& in, const std::string& mycall, Packet& out);

// LoRa time on air in milliseconds (Semtech AN1200.13), explicit header.
uint32_t lora_airtime_ms(std::size_t payload_len, uint8_t sf, uint32_t bw_hz, uint8_t cr,
                         uint16_t preamble, bool crc);

} // namespace aprs
