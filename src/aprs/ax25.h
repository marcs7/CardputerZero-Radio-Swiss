/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * AX.25 UI frames <-> TNC2 monitor text ("SRC>DST,PATH:info"), KISS framing.
 * Pure C++, no I/O: shared by the VHF (Direwolf KISS), LoRa-APRS and APRS-IS paths.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace aprs {

// One APRS packet in TNC2 form. Path entries keep the trailing '*' of used digipeaters.
struct Packet {
    std::string source;
    std::string destination;
    std::vector<std::string> path;
    std::string info;  // raw information field (may contain any byte)
};

// "CALL-SSID" check: 1..6 alphanumerics, optional -0..15 (AX.25 rules).
bool valid_ax25_call(const std::string& call);
// Upper-cases and trims; keeps "-SSID". Returns "" when not a valid AX.25 call.
std::string normalize_call(const std::string& call);
// Base callsign without SSID ("IS0ABC-10" -> "IS0ABC").
std::string base_call(const std::string& call);

// Decodes an AX.25 UI frame without FCS (as delivered by KISS). Only UI frames
// with PID 0xF0 are accepted (APRS). Returns false with a reason otherwise.
bool ax25_decode(const uint8_t* data, std::size_t len, Packet& out, std::string& error);
// Encodes a UI frame (control 0x03, PID 0xF0), without FCS. Fails on invalid calls.
bool ax25_encode(const Packet& packet, std::vector<uint8_t>& out, std::string& error);

std::string to_tnc2(const Packet& packet);
// Parses "SRC>DST[,PATH...]:info". Header calls are not validated as AX.25 so that
// APRS-IS names (e.g. "TCPIP*", "qAR", 9-char objects) round-trip; info is kept verbatim.
bool parse_tnc2(const std::string& line, Packet& out);

// Printable rendering for the UI: control/non-ASCII bytes become '.'.
std::string printable(const std::string& text);

// ---------------------------------------------------------------- KISS
constexpr uint8_t kKissFend = 0xC0;
constexpr uint8_t kKissFesc = 0xDB;
constexpr uint8_t kKissTfend = 0xDC;
constexpr uint8_t kKissTfesc = 0xDD;

// Data frame (command 0) on `port`.
std::vector<uint8_t> kiss_encode(const std::vector<uint8_t>& frame, uint8_t port = 0);

// Streaming de-framer. Calls `on_frame(port, payload)` for every complete data frame.
class KissDecoder {
public:
    using Callback = std::function<void(uint8_t port, const std::vector<uint8_t>& frame)>;
    explicit KissDecoder(Callback on_frame) : on_frame_(std::move(on_frame)) {}
    void feed(const uint8_t* data, std::size_t len);
    void reset();

private:
    Callback on_frame_;
    std::vector<uint8_t> buffer_;
    bool in_frame_{false};
    bool escape_{false};
};

} // namespace aprs
