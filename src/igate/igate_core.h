/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * iGate logic, independent from threads, sockets and radios (host-testable):
 *   VHF frame / LoRa payload / APRS-IS line in  ->  packet log, heard list, statistics
 *   RF packets -> APRS-IS (IGate rules, dupe filter), beacons to APRS-IS and LoRa,
 *   optional VHF -> LoRa cross-band bridge.
 * All methods run on one thread (the UI thread); outputs go through sink callbacks.
 */

#pragma once

#include "aprs_parse.h"
#include "ax25.h"
#include "igate.h"
#include "settings.h"
#include "tracker.h"

#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <vector>

namespace igate {

using SteadyTime = std::chrono::steady_clock::time_point;
using WallTime = std::chrono::system_clock::time_point;

constexpr const char* kToCall = "APZRSW";  // experimental APZ range (CardputerZero RadioSwiss)
constexpr const char* kSoftware = "RadioSwiss";

enum class Origin : uint8_t { Vhf, Lora, AprsIs, LocalIs, LocalLora };
const char* origin_tag(Origin origin);  // "VHF", "LoRa", "IS", "TX>IS", "TX>LR"

struct PacketRecord {
    uint64_t seq{0};
    WallTime time{};
    Origin origin{Origin::Vhf};
    aprs::Packet packet;
    aprs::Decoded decoded;
    std::string tnc2;          // printable TNC2 line
    bool gated{false};         // sent to APRS-IS
    bool bridged{false};       // re-sent on LoRa
    bool digipeated{false};    // repeated on LoRa by our digipeater
    std::string note;          // why it was not gated, decode error...
    float rssi_dbm{0};         // LoRa only
    float snr_db{0};           // LoRa only
    bool has_rf_level{false};
};

struct Station {
    std::string name;     // source call, or object/item name
    Origin origin{Origin::Vhf};
    WallTime last_heard{};
    uint32_t count{0};
    bool has_position{false};
    double latitude{0};
    double longitude{0};
    char symbol_table{'/'};
    char symbol_code{' '};
    double distance_km{-1};
    double bearing{0};
    std::string comment;
    std::string last_info;
    std::string via;      // digipeaters (VHF) / RSSI (LoRa)
    int speed_kmh{-1};
    int course{-1};
    bool heard_vhf{false};
    bool heard_lora{false};
    bool heard_is{false};
};

struct Stats {
    uint32_t vhf_rx{0};
    uint32_t vhf_bad{0};
    uint32_t lora_rx{0};
    uint32_t lora_bad{0};
    uint32_t is_rx{0};
    uint32_t gated{0};
    uint32_t not_gated{0};
    uint32_t dupes{0};
    uint32_t is_beacons{0};
    uint32_t lora_beacons{0};
    uint32_t bridged{0};
    uint32_t lora_tx_fail{0};
    uint32_t digipeated{0};
    uint32_t smart_beacons{0};
};

// Live position from the GNSS receiver.
struct LivePosition {
    bool valid{false};
    double latitude{0};
    double longitude{0};
    double speed_kmh{0};
    double course_deg{0};
    bool has_course{false};
    double altitude_m{0};
    bool has_altitude{false};
};

// Our position as used for beacons and distances.
struct OwnPosition {
    bool valid{false};
    bool from_gps{false};
    double latitude{0};
    double longitude{0};
};

class Core {
public:
    static constexpr std::size_t kMaxLog = 300;
    static constexpr std::size_t kMaxStations = 200;

    using LineSink = std::function<bool(const std::string& line)>;     // APRS-IS, no CR/LF
    using LoraSink = std::function<bool(const std::vector<uint8_t>&)>;  // queued LoRa TX
    using ReadyFn = std::function<bool()>;

    explicit Core(Settings settings = {});

    void set_settings(const Settings& settings, SteadyTime now);
    const Settings& settings() const { return settings_; }

    void set_aprsis(LineSink send, ReadyFn ready);
    void set_lora(LoraSink send, ReadyFn ready);

    void on_vhf_frame(const std::vector<uint8_t>& ax25, SteadyTime now, WallTime wall);
    void on_lora_payload(const std::vector<uint8_t>& payload, float rssi, float snr, bool crc_error,
                         SteadyTime now, WallTime wall);
    void on_aprsis_line(const std::string& line, SteadyTime now, WallTime wall);
    // Beacons. Call periodically (e.g. 4 Hz).
    void tick(SteadyTime now, WallTime wall);

    // Forces both beacons at the next tick (UI "beacon now").
    void beacon_now();

    // GNSS position (call on every update; invalid = no fix / no receiver).
    void set_live_position(const LivePosition& position, SteadyTime now);
    const LivePosition& live_position() const { return live_; }
    // GPS when selected and fixed, otherwise the configured fixed position.
    OwnPosition own_position() const;
    // SmartBeaconing currently drives the beacons (GPS selected + fix + enabled).
    bool smart_beacon_active() const;

    const std::deque<PacketRecord>& log() const { return log_; }  // newest first
    const std::vector<Station>& stations() const { return stations_; }  // newest first
    const Stats& stats() const { return stats_; }
    void clear_log();
    void clear_stations();
    // Replace the log and heard list with a previously persisted session.
    // Best-effort: entries are clamped to the compile-time limits. Returns the number of records restored.
    std::size_t restore_session(const std::deque<PacketRecord>& log, const std::vector<Station>& stations);

    // Seconds until the next beacon (-1 = disabled / not possible).
    int seconds_to_is_beacon(SteadyTime now) const;
    int seconds_to_lora_beacon(SteadyTime now) const;
    std::string gate_call() const;  // normalized callsign used on APRS-IS
    // Why gating is off (empty when gating works): "set callsign", "APRS-IS disabled"...
    std::string gate_blocker() const;

    uint64_t log_version() const { return log_version_; }
    uint64_t station_version() const { return station_version_; }

private:
    PacketRecord& add_record(Origin origin, const aprs::Packet& packet, WallTime wall);
    void update_station(const PacketRecord& rec);
    bool gate(PacketRecord& rec, SteadyTime now);
    void maybe_bridge(PacketRecord& rec, SteadyTime now);
    void maybe_digipeat(PacketRecord& rec, SteadyTime now);
    std::string beacon_info() const;
    void refresh_distances();
    void send_is_beacon(SteadyTime now, WallTime wall);
    void send_lora_beacon(SteadyTime now, WallTime wall);
    void reschedule(SteadyTime now);

    Settings settings_;
    LineSink is_send_;
    ReadyFn is_ready_;
    LoraSink lora_send_;
    ReadyFn lora_ready_;

    std::deque<PacketRecord> log_;
    std::vector<Station> stations_;
    Stats stats_;
    uint64_t seq_{0};
    uint64_t log_version_{0};
    uint64_t station_version_{0};

    aprs::DupeFilter gate_dupes_{std::chrono::seconds(30)};
    aprs::DupeFilter bridge_dupes_{std::chrono::seconds(600)};
    aprs::DupeFilter digi_dupes_{std::chrono::seconds(30)};

    LivePosition live_;
    double ref_lat_{0};  // position the station distances were computed from
    double ref_lon_{0};
    bool ref_valid_{false};
    SteadyTime last_smart_beacon_{};
    bool smart_sent_once_{false};
    double last_smart_course_{0};
    SteadyTime last_bridge_{};
    bool bridged_once_{false};

    SteadyTime next_is_beacon_{};
    SteadyTime next_lora_beacon_{};
    bool is_was_ready_{false};
    bool lora_was_ready_{false};
    bool force_beacon_{false};
};

} // namespace igate
