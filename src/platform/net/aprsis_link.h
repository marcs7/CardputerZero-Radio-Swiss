/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * APRS-IS connection (TCP port 14580 of the aprs2.net servers): login, keepalive
 * supervision, automatic reconnect. Lines are exchanged without CR/LF.
 */

#pragma once

#include <chrono>
#include <cstdint>
#include <string>

namespace platform::net {

struct AprsIsConfig {
    std::string server{"rotate.aprs2.net"};
    uint16_t port{14580};
    std::string callsign;
    int passcode{-1};
    std::string filter;
    std::string software{"RadioSwiss"};
    std::string version{"0"};
};

enum class IsState { Off, Connecting, LoggingIn, Connected, Error };
const char* is_state_name(IsState state);

struct IsStatus {
    IsState state{IsState::Off};
    bool simulated{false};
    bool verified{false};
    std::string server_name;  // from "# logresp ... server T2XXX"
    std::string peer;         // address actually connected
    std::string error;
    uint32_t lines_tx{0};
    uint32_t lines_rx{0};
    uint32_t connects{0};
    std::chrono::steady_clock::time_point connected_since{};
};

class AprsIsLink {
public:
    virtual ~AprsIsLink() = default;
    virtual void start(const AprsIsConfig& config) = 0;
    virtual void stop() = 0;
    // Queues a line for the server; false when not logged in (verified).
    virtual bool send(const std::string& line) = 0;
    // Next line received from the server (comments starting with '#' excluded).
    virtual bool poll_line(std::string& line) = 0;
    virtual IsStatus status() const = 0;
    // Logged in and verified: packets we send are accepted.
    virtual bool ready() const = 0;
};

// Parses "# logresp IS0ABC-10 verified, server T2ROMA" -> verified/server.
bool parse_logresp(const std::string& line, const std::string& callsign, bool& verified, std::string& server);

} // namespace platform::net
