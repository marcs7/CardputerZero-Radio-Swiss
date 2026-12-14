/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Owns every radio / network service of RadioSwiss and wires them to the station
 * core: VHF APRS receiver (rtl_fm + direwolf), APRS-IS client, LoRa-APRS service
 * (SX1262), GNSS receiver, RTL-SDR scanner (rtl_power), Sub-GHz scanner (CC1101)
 * and the hardware monitor. poll() runs on the UI thread.
 *
 * Exclusive resources:
 *  - the RTL-SDR: APRS VHF receiver *or* scanner (the VHF receiver is paused
 *    while the scanner runs and resumed afterwards);
 *  - the EXT header SPI/cap: LoRa-APRS (Cap LoRa-1262) *or* Sub-GHz scanner
 *    (Cap CC1101), chosen by the detected (or configured) cap.
 */

#pragma once

#include "adsb/adsb_source.h"
#include "adsb/aircraft_lookup.h"
#include "meshtastic.h"
#include "packet_log.h"
#include "gps/gps_source.h"
#include "hw/hardware_monitor.h"
#include "igate_core.h"
#include "net/aprsis_link.h"
#include "net/mqtt_link.h"
#include "radio/cc1101.h"
#include "radio/lora_service.h"
#include "radio/sx1262.h"
#include "scan/spectrum_source.h"
#include "vhf/vhf_source.h"

#include <memory>
#include <string>
#include <unordered_set>

namespace platform::runtime {

struct RuntimeConfig {
    igate::Settings settings;
    radio::Sx1262Config sx1262;
    radio::Cc1101Config cc1101;
    ::hw::CapType cap_mode{::hw::CapType::Unknown};  // [cap] type=auto|lora1262|cc1101|none
    // auto = real hardware/network on the device, simulator on desktop builds.
    std::string vhf_backend{"auto"};      // auto | direwolf | sim
    std::string lora_backend{"auto"};     // auto | sx1262 | sim
    std::string aprsis_backend{"auto"};   // auto | tcp | sim
    std::string gps_backend{"auto"};      // auto | serial | sim
    std::string scanner_backend{"auto"};  // auto | rtl_power | sim
    std::string subghz_backend{"auto"};   // auto | cc1101 | sim
    std::string rtl_fm{"rtl_fm"};
    std::string rtl_power{"rtl_power"};
    std::string rtl_sdr{"rtl_sdr"};
    std::string adsb_backend{"auto"};     // auto | rtl_sdr | sim
    int adsb_gain_tenths{-1};             // [adsb] gain: -1 = automatic
    bool adsb_lookup{true};               // [adsb] lookup: registration/type/route from adsbdb.com
    std::string adsb_lookup_url{"https://api.adsbdb.com/v0"};
    // [mesh]: Meshtastic receiver (primary channel name + PSK, default preset index)
    std::string mesh_channel;  // empty: the preset's default name (LongFast, MediumFast...)
    std::string mesh_psk{"AQ=="};
    int mesh_preset{0};
    std::string direwolf{"direwolf"};
    std::string work_dir{"/tmp/radio-swiss"};
    std::string version{"0"};
};

enum class Tool { None, RtlScanner, SubGhz, Adsb, Mesh };

class RadioRuntime {
public:
    explicit RadioRuntime(RuntimeConfig config);
    ~RadioRuntime();

    void start();
    void stop();
    // Applies new settings, restarting only the services whose parameters changed.
    void apply_settings(const igate::Settings& settings);
    // Moves received data into the core and runs beacons. Call every ~50 ms.
    void poll();

    igate::Core& core() { return core_; }
    const igate::Core& core() const { return core_; }
    const igate::Settings& settings() const { return config_.settings; }

    vhf::VhfStatus vhf_status() const;
    net::IsStatus is_status() const;
    net::MqttStatus mqtt_status() const;
    radio::LoraStatus lora_status() const;
    gps::GpsStatus gps_status() const { return gps_status_; }  // refreshed by poll()
    hw::HardwareStatus hw_status() const;
    bool simulated() const;
    const std::string& vhf_backend() const { return vhf_backend_; }

    // Cap in use (detected or forced).
    ::hw::CapType cap() const { return cap_; }
    bool lora_available() const;   // LoRa-APRS can run (Cap LoRa-1262 or simulator)
    bool subghz_available() const; // Sub-GHz scanner can run (Cap CC1101 or simulator)
    bool gps_available() const;
    // Stops the cap services, probes the EXT header again and restarts them.
    void reprobe_cap();

    // ---- scanners (one at a time) ----
    // RTL-SDR scanner: pauses the VHF receiver until stop_tool().
    void start_rtl_scanner(const scan::ScanConfig& config);
    void start_subghz(const scan::ScanConfig& config);
    void stop_tool();
    Tool active_tool() const { return tool_; }
    bool vhf_paused() const { return tool_ == Tool::RtlScanner; }
    bool latest_spectrum(::scan::Spectrum& out, uint64_t seen_sequence) const;
    scan::ScanStatus tool_status() const;

    // ADS-B on the RTL-SDR (pauses the VHF receiver like the scanner).
    void start_adsb();
    adsb::AdsbStatus adsb_status() const;
    bool adsb_snapshot(std::vector<::adsb::Aircraft>& out, uint64_t& seen) const;
    // Online data (registration, type, operator, route); empty when lookups are off.
    adsb::AircraftDetails adsb_details(uint32_t icao, const std::string& callsign);
    bool adsb_lookup_enabled() const { return config_.adsb_lookup; }
    std::string adsb_lookup_error() const;
    // Meshtastic receiver on the Cap LoRa-1262 (LoRa-APRS is suspended meanwhile).
    // false when the PSK in [mesh] is not usable.
    bool start_mesh(int preset_index);
    int mesh_preset() const { return mesh_preset_; }
    const mesh::Tracker& mesh() const { return mesh_; }
    const mesh::PacketLog& mesh_packets() const { return mesh_packets_; }
    uint32_t mesh_version() const { return mesh_version_; }
    void clear_mesh();
    // Returns and clears the pending ADS-B emergency alert (one per aircraft per session).
    std::string take_emergency_alert();

private:
    void start_vhf();
    void start_aprsis();
    void start_mqtt();
    void publish_mqtt_packets();
    void start_lora();
    void start_gps();
    void save_session_if_changed();
    void save_session_now();
    void check_adsb_emergency();

    RuntimeConfig config_;
    igate::Core core_;
    std::string vhf_backend_;
    std::string lora_backend_;
    std::string is_backend_;
    std::string gps_backend_;
    std::string scanner_backend_;
    std::string subghz_backend_;
    std::unique_ptr<vhf::VhfSource> vhf_;
    std::unique_ptr<net::AprsIsLink> aprsis_;
    std::unique_ptr<net::MqttLink> mqtt_;
    uint64_t mqtt_last_seq_{0};
    std::unique_ptr<radio::LoraService> lora_;
    std::unique_ptr<gps::GpsSource> gps_;
    std::unique_ptr<hw::HardwareMonitor> hw_;
    std::unique_ptr<scan::SpectrumSource> tool_source_;
    std::unique_ptr<adsb::AdsbSource> adsb_;
    std::unique_ptr<adsb::AircraftLookup> adsb_lookup_;  // kept across sessions: it is the cache
    mesh::Tracker mesh_;
    mesh::PacketLog mesh_packets_;
    int mesh_preset_{0};
    uint32_t mesh_version_{0};
    std::string adsb_backend_;
    Tool tool_{Tool::None};
    ::hw::CapType cap_{::hw::CapType::Unknown};
    gps::GpsStatus gps_status_;
    uint32_t seen_fix_seq_{0};
    bool started_{false};
    uint64_t last_logged_seq_{0};
    std::string session_path_;
    uint64_t session_saved_log_version_{0};
    uint64_t session_saved_station_version_{0};
    int session_save_ticks_{0};
    bool session_save_failed_{false};
    std::unordered_set<uint32_t> emergency_alerted_;
    std::string pending_emergency_alert_;
    uint64_t emergency_alert_seen_{0};
};

std::string resolve_backend(const std::string& requested, const char* device_default);

} // namespace platform::runtime
