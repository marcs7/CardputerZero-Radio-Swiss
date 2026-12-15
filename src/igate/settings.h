/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * User settings of the iGate (station, APRS-IS, VHF receiver, LoRa-APRS).
 * Pure data + validation helpers, shared by the config file, the UI and the core.
 */

#pragma once

#include "tracker.h"

#include <cstdint>
#include <string>

namespace igate {

constexpr uint8_t kLoraSyncPrivate = 0x12;  // LoRa-APRS uses the "private" sync word

struct LoraModem {
    uint32_t freq_hz{433775000};
    uint32_t bandwidth_hz{125000};
    uint8_t spreading_factor{12};
    uint8_t coding_rate{5};  // 4/5
    uint8_t sync_word{kLoraSyncPrivate};
    uint16_t preamble{8};
    bool iq_inverted{false};
    bool crc_on{true};
};

// LoRa-APRS channel presets (frequency + modem), cycled from the settings page.
struct LoraPreset {
    const char* key;    // config value
    const char* label;  // UI
    LoraModem modem;
};
const LoraPreset* lora_presets(std::size_t& count);
// Index of the preset matching `modem` (frequency, SF, BW, CR), or -1 for custom.
int find_lora_preset(const LoraModem& modem);

enum class PositionSource : uint8_t { Fixed, Gps };
const char* position_source_name(PositionSource source);  // "fixed" / "gps"

struct Settings {
    // [station]
    std::string callsign{"N0CALL"};
    int passcode{-1};  // -1 = computed from the callsign
    bool position_set{false};
    double latitude{0.0};
    double longitude{0.0};
    char symbol_table{'R'};  // "R&" = receive-only iGate
    char symbol_code{'&'};
    std::string comment{"RadioSwiss CardputerZero"};

    // [aprsis]
    bool aprsis_enabled{true};
    std::string server{"rotate.aprs2.net"};
    uint16_t port{14580};
    std::string filter{"m/25"};      // server-side filter for the nearby-stations view
    uint32_t is_beacon_minutes{30};  // 0 = off

    // [mqtt] optional packet output (off by default). Publishes the TNC2 line of
    // every received RF packet (VHF/LoRa) as JSON to `mqtt_topic`, QoS 0.
    bool mqtt_enabled{false};
    std::string mqtt_host{"localhost"};
    uint16_t mqtt_port{1883};
    bool mqtt_tls{false};          // TLS on the broker port (typically 8883)
    std::string mqtt_ca_file;      // empty = system CA store; private brokers need this
    std::string mqtt_topic{"radioswiss/packets"};
    std::string mqtt_username;     // empty = anonymous
    std::string mqtt_password;     // stored in the user config, never on screen

    // [vhf]
    bool vhf_enabled{true};
    uint32_t vhf_freq_hz{144800000};
    int rtl_gain_tenths{-1};  // -1 = automatic gain
    int rtl_ppm{0};
    int rtl_device{0};
    uint16_t kiss_port{8105};

    // [lora]
    bool lora_enabled{true};
    LoraModem lora;
    int lora_tx_power_dbm{17};
    bool lora_gate{true};             // LoRa RX -> APRS-IS
    uint32_t lora_beacon_minutes{0};  // 0 = off (TX)
    bool lora_bridge{false};          // VHF RX -> LoRa TX (cross-band digipeat)
    uint32_t bridge_interval_s{30};   // minimum spacing between bridged packets
    std::string lora_path{"WIDE1-1"}; // path of our LoRa beacons
    bool lora_digipeater{false};      // fill-in digipeater on LoRa (WIDE1-1 / MYCALL)

    // [tracker]
    PositionSource position_source{PositionSource::Fixed};
    bool smart_beacon{false};         // with GPS: SmartBeaconing instead of fixed intervals
    SmartBeaconParams smart;

    // [gps] GNSS of the Cap LoRa-1262 (ATGM336H, UART on GPIO14/15)
    bool gps_enabled{true};
    std::string gps_device{"/dev/serial0"};
    uint32_t gps_baud{115200};
};

// Callsign is a valid AX.25 call and not a placeholder (N0CALL, NOCALL...).
bool callsign_configured(const Settings& s);
int effective_passcode(const Settings& s);
std::string symbol_string(const Settings& s);  // "R&"

// Parses "39.2200" / "-9.12" / "39 13.20N" / "3913.20N" style input. Returns false if invalid.
bool parse_coordinate(const std::string& text, bool latitude, double& out);
std::string format_coordinate(double value, bool latitude);  // "39.21993"

} // namespace igate
