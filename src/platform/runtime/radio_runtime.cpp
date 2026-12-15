/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "radio_runtime.h"

#include "net/aprsis_client.h"
#include "net/mqtt_link.h"
#include "vhf/direwolf_receiver.h"
#include "session_store.h"

#if USE_DESKTOP
#include "sim/sim_sources.h"
#include "sim/sim_tools.h"
#endif

#include <chrono>
#include <cstdio>
#include <filesystem>

namespace platform::runtime {
namespace {

bool same_modem(const igate::LoraModem& a, const igate::LoraModem& b) {
    return a.freq_hz == b.freq_hz && a.bandwidth_hz == b.bandwidth_hz && a.spreading_factor == b.spreading_factor &&
           a.coding_rate == b.coding_rate && a.sync_word == b.sync_word && a.preamble == b.preamble &&
           a.iq_inverted == b.iq_inverted && a.crc_on == b.crc_on;
}

} // namespace

std::string resolve_backend(const std::string& requested, const char* device_default) {
#if USE_DESKTOP
    if (requested.empty() || requested == "auto") {
        return "sim";
    }
    return requested;
#else
    // The simulator is not built into the device binary.
    if (requested.empty() || requested == "auto" || requested == "sim") {
        return device_default;
    }
    return requested;
#endif
}

RadioRuntime::RadioRuntime(RuntimeConfig config) : config_(std::move(config)), core_(config_.settings) {
    vhf_backend_ = resolve_backend(config_.vhf_backend, "direwolf");
    lora_backend_ = resolve_backend(config_.lora_backend, "sx1262");
    is_backend_ = resolve_backend(config_.aprsis_backend, "tcp");
    gps_backend_ = resolve_backend(config_.gps_backend, "serial");
    scanner_backend_ = resolve_backend(config_.scanner_backend, "rtl_power");
    subghz_backend_ = resolve_backend(config_.subghz_backend, "cc1101");
    adsb_backend_ = resolve_backend(config_.adsb_backend, "rtl_sdr");
    mesh_preset_ = config_.mesh_preset;

#if USE_DESKTOP
    if (vhf_backend_ == "sim") vhf_ = std::make_unique<sim::SimVhfSource>();
    if (is_backend_ == "sim") aprsis_ = std::make_unique<sim::SimAprsIs>();
    if (lora_backend_ == "sim") {
        lora_ = std::make_unique<radio::LoraService>(std::make_unique<sim::SimLoraRadio>());
    }
    if (gps_backend_ == "sim") gps_ = std::make_unique<sim::SimGps>();
#endif
    if (!vhf_) vhf_ = std::make_unique<vhf::DirewolfReceiver>();
    if (!aprsis_) aprsis_ = std::make_unique<net::AprsIsClient>();
    mqtt_ = std::make_unique<net::MqttLink>();
    if (!lora_) lora_ = std::make_unique<radio::LoraService>(std::make_unique<radio::Sx1262>(config_.sx1262));
    if (!gps_) gps_ = std::make_unique<gps::SerialGps>();

    hw::HardwareConfig hc;
    hc.cap_mode = config_.cap_mode;
    hc.power_switch = config_.sx1262.power_switch;
    hc.power_on_delay_ms = config_.sx1262.power_on_delay_ms;
    hc.lora_i2c = config_.sx1262.antenna_switch_i2c;
    hc.lora_expander_address = config_.sx1262.antenna_switch_address;
    hc.cc1101 = config_.cc1101;
    hc.rtl_fm = config_.rtl_fm;
    hc.rtl_power = config_.rtl_power;
    hc.rtl_sdr = config_.rtl_sdr;
    hc.direwolf = config_.direwolf;
    hc.simulated = lora_backend_ == "sim";
    hw_ = std::make_unique<hw::HardwareMonitor>(hc);

    core_.set_aprsis([this](const std::string& line) { return aprsis_->send(line); },
                     [this] { return aprsis_->ready(); });
    // No LoRa-APRS transmissions while the radio is tuned to the Meshtastic channel.
    core_.set_lora([this](const std::vector<uint8_t>& payload) { return tool_ != Tool::Mesh && lora_->transmit(payload); },
                   [this] { return tool_ != Tool::Mesh && lora_->ready(); });
}

RadioRuntime::~RadioRuntime() {
    stop();
}

bool RadioRuntime::lora_available() const {
    return lora_backend_ == "sim" || cap_ == ::hw::CapType::Lora1262 || cap_ == ::hw::CapType::Unknown;
}

bool RadioRuntime::subghz_available() const {
    return subghz_backend_ == "sim" || cap_ == ::hw::CapType::Cc1101;
}

bool RadioRuntime::gps_available() const {
    // The GNSS receiver is on the Cap LoRa-1262; another device path means an external receiver.
    return gps_backend_ == "sim" || cap_ == ::hw::CapType::Lora1262 ||
           config_.settings.gps_device != "/dev/serial0";
}

namespace {
std::string json_escape(const std::string& in) {
    std::string out;
    out.reserve(in.size() + 8);
    for (const unsigned char c : in) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    return out;
}
} // namespace

void RadioRuntime::start_mqtt() {
    mqtt_->stop();
    const auto& s = config_.settings;
    if (!s.mqtt_enabled) {
        return;
    }
    net::MqttConfig c;
    c.host = s.mqtt_host;
    c.port = s.mqtt_port;
    c.tls = s.mqtt_tls;
    c.ca_file = s.mqtt_ca_file;
    c.topic = s.mqtt_topic;
    c.username = s.mqtt_username;
    c.password = s.mqtt_password;
    c.client_id = "radioswiss-" + aprs::normalize_call(s.callsign);
    mqtt_->start(c);
}

void RadioRuntime::publish_mqtt_packets() {
    if (!mqtt_ || !mqtt_->ready()) {
        return;
    }
    const auto& log = core_.log();
    for (const auto& rec : log) {
        if (rec.seq <= mqtt_last_seq_) {
            continue;  // log is newest first; older entries were already handled
        }
        if (rec.origin != igate::Origin::Vhf && rec.origin != igate::Origin::Lora) {
            continue;
        }
        std::string payload = "{\"origin\":\"";
        payload += igate::origin_tag(rec.origin);
        payload += "\",\"tnc2\":\"" + json_escape(rec.tnc2);
        payload += "\",\"src\":\"" + json_escape(rec.packet.source);
        payload += "\",\"gated\":";
        payload += rec.gated ? "true" : "false";
        if (rec.has_rf_level) {
            char buf[64];
            std::snprintf(buf, sizeof(buf), ",\"rssi_dbm\":%.1f,\"snr_db\":%.1f", rec.rssi_dbm, rec.snr_db);
            payload += buf;
        }
        payload += "}";
        mqtt_->publish(payload);
    }
    if (!log.empty() && log.front().seq > mqtt_last_seq_) {
        mqtt_last_seq_ = log.front().seq;
    }
}

void RadioRuntime::start_vhf() {
    vhf_->stop();
    vhf_->clear_retry_state();  // a manual/settings restart always retries again
    if (!config_.settings.vhf_enabled || tool_ == Tool::RtlScanner) {
        return;
    }
    vhf::VhfConfig c;
    c.freq_hz = config_.settings.vhf_freq_hz;
    c.gain_tenths = config_.adsb_gain_tenths;
    c.ppm = config_.settings.rtl_ppm;
    c.device = config_.settings.rtl_device;
    c.kiss_port = config_.settings.kiss_port;
    c.rtl_fm = config_.rtl_fm;
    c.direwolf = config_.direwolf;
    c.work_dir = config_.work_dir;
    vhf_->start(c);
}

void RadioRuntime::start_aprsis() {
    aprsis_->stop();
    const auto& s = config_.settings;
    if (!s.aprsis_enabled || !igate::callsign_configured(s)) {
        return;
    }
    net::AprsIsConfig c;
    c.server = s.server;
    c.port = s.port;
    c.callsign = aprs::normalize_call(s.callsign);
    c.passcode = igate::effective_passcode(s);
    c.filter = s.filter;
    c.software = igate::kSoftware;
    c.version = config_.version;
    aprsis_->start(c);
}

void RadioRuntime::start_lora() {
    if (tool_ == Tool::Mesh) {
        return;  // the radio belongs to the Meshtastic receiver until stop_tool()
    }
    lora_->stop();
    if (!config_.settings.lora_enabled || !lora_available() || tool_ == Tool::SubGhz || tool_ == Tool::Mesh) {
        return;
    }
    lora_->start(config_.settings.lora, config_.settings.lora_tx_power_dbm);
}

void RadioRuntime::start_gps() {
    gps_->stop();
    gps_status_ = gps::GpsStatus{};
    core_.set_live_position(igate::LivePosition{}, std::chrono::steady_clock::now());
    if (!config_.settings.gps_enabled || !gps_available()) {
        return;
    }
    gps::GpsConfig c;
    c.device = config_.settings.gps_device;
    c.baud = config_.settings.gps_baud;
    gps_->start(c);
}

void RadioRuntime::start() {
    if (started_) {
        return;
    }
    started_ = true;
    if (!config_.work_dir.empty()) {
        std::error_code dir_error;
        std::filesystem::create_directories(config_.work_dir, dir_error);
        session_path_ = config_.work_dir;
        if (!session_path_.empty() && session_path_.back() != '/') {
            session_path_ += '/';
        }
        session_path_ += "session.jsonl";
        std::deque<igate::PacketRecord> log;
        std::vector<igate::Station> stations;
        if (igate::load_session(session_path_, log, stations)) {
            const std::size_t n = core_.restore_session(log, stations);
            session_saved_log_version_ = core_.log_version();
            session_saved_station_version_ = core_.station_version();
            if (!log.empty()) {
                last_logged_seq_ = log.front().seq;
                mqtt_last_seq_ = log.front().seq;
            }
            std::printf("[radioswiss][I] session: restored %zu records from %s\n", n, session_path_.c_str());
        } else {
            std::printf("[radioswiss][I] session: no session file at %s\n", session_path_.c_str());
        }
        std::fflush(stdout);
    }
    hw_->start();
    cap_ = hw_->probe_cap();
    std::printf("[radioswiss][I] cap: %s (%s)\n", ::hw::cap_type_name(cap_), hw_->status().cap_detail.c_str());
    std::fflush(stdout);
    start_vhf();
    start_aprsis();
    start_mqtt();
    start_lora();
    start_gps();
}

void RadioRuntime::stop() {
    if (!started_) {
        return;
    }
    started_ = false;
    save_session_now();
    stop_tool();
    vhf_->stop();
    aprsis_->stop();
    mqtt_->stop();
    lora_->stop();
    gps_->stop();
    hw_->stop();
}

void RadioRuntime::save_session_now() {
    if (session_path_.empty()) {
        return;
    }
    if (igate::save_session(session_path_, core_.log(), core_.stations())) {
        session_saved_log_version_ = core_.log_version();
        session_saved_station_version_ = core_.station_version();
        session_save_failed_ = false;
    } else if (!session_save_failed_) {
        session_save_failed_ = true;
        std::printf("[radioswiss][W] session: failed to write %s\n", session_path_.c_str());
        std::fflush(stdout);
    }
}

void RadioRuntime::save_session_if_changed() {
    if (session_path_.empty()) {
        return;
    }
    if (core_.log_version() == session_saved_log_version_ && core_.station_version() == session_saved_station_version_) {
        return;
    }
    save_session_now();
}

void RadioRuntime::reprobe_cap() {
    if (!started_) {
        return;
    }
    if (tool_ == Tool::SubGhz || tool_ == Tool::Mesh) {
        stop_tool();
    }
    lora_->stop();
    gps_->stop();
    cap_ = hw_->probe_cap();
    start_lora();
    start_gps();
}

void RadioRuntime::apply_settings(const igate::Settings& next) {
    const igate::Settings prev = config_.settings;
    config_.settings = next;
    core_.set_settings(next, std::chrono::steady_clock::now());
    if (!started_) {
        return;
    }
    if (prev.vhf_enabled != next.vhf_enabled || prev.vhf_freq_hz != next.vhf_freq_hz ||
        prev.rtl_gain_tenths != next.rtl_gain_tenths || prev.rtl_ppm != next.rtl_ppm ||
        prev.rtl_device != next.rtl_device || prev.kiss_port != next.kiss_port) {
        start_vhf();
    }
    if (prev.aprsis_enabled != next.aprsis_enabled || prev.server != next.server || prev.port != next.port ||
        aprs::normalize_call(prev.callsign) != aprs::normalize_call(next.callsign) ||
        prev.passcode != next.passcode || prev.filter != next.filter) {
        start_aprsis();
    }
    if (prev.lora_enabled != next.lora_enabled || !same_modem(prev.lora, next.lora) ||
        prev.lora_tx_power_dbm != next.lora_tx_power_dbm) {
        start_lora();
    }
    if (prev.gps_enabled != next.gps_enabled || prev.gps_device != next.gps_device ||
        prev.gps_baud != next.gps_baud) {
        start_gps();
    }
    if (prev.mqtt_enabled != next.mqtt_enabled || prev.mqtt_host != next.mqtt_host ||
        prev.mqtt_port != next.mqtt_port || prev.mqtt_tls != next.mqtt_tls ||
        prev.mqtt_ca_file != next.mqtt_ca_file || prev.mqtt_topic != next.mqtt_topic ||
        prev.mqtt_username != next.mqtt_username || prev.mqtt_password != next.mqtt_password) {
        start_mqtt();
    }
}

void RadioRuntime::start_rtl_scanner(const scan::ScanConfig& config) {
    stop_tool();
    tool_ = Tool::RtlScanner;
    vhf_->stop();  // the RTL-SDR can only be opened by one program
#if USE_DESKTOP
    if (scanner_backend_ == "sim") tool_source_ = std::make_unique<sim::SimRtlScanner>();
#endif
    if (!tool_source_) tool_source_ = std::make_unique<scan::RtlPowerScanner>();
    scan::ScanConfig c = config;
    c.rtl_power = config_.rtl_power;
    c.gain_tenths = config_.settings.rtl_gain_tenths;
    c.ppm = config_.settings.rtl_ppm;
    c.device = config_.settings.rtl_device;
    tool_source_->start(c);
}

void RadioRuntime::start_subghz(const scan::ScanConfig& config) {
    stop_tool();
    if (!subghz_available()) {
        return;
    }
    tool_ = Tool::SubGhz;
    std::unique_ptr<scan::SubGhzRadio> radio;
#if USE_DESKTOP
    if (subghz_backend_ == "sim") radio = std::make_unique<sim::SimSubGhzRadio>();
#endif
    if (!radio) {
        lora_->stop();  // same SPI chip select (only one cap can be plugged anyway)
        radio = std::make_unique<radio::Cc1101>(config_.cc1101);
    }
    tool_source_ = std::make_unique<scan::SubGhzScanner>(std::move(radio));
    tool_source_->start(config);
}

void RadioRuntime::stop_tool() {
    const Tool was = tool_;
    if (tool_source_) {
        tool_source_->stop();
        tool_source_.reset();
    }
    if (adsb_) {
        adsb_->stop();
        adsb_.reset();
    }
    tool_ = Tool::None;
    if (!started_) {
        return;
    }
    if (was == Tool::RtlScanner || was == Tool::Adsb) {
        start_vhf();  // give the RTL-SDR back to the APRS receiver
    } else if (was == Tool::Mesh) {
        lora_->stop();
        start_lora();  // back to LoRa-APRS (or off)
    } else if (was == Tool::SubGhz && !lora_->ready()) {
        start_lora();
    }
}

bool RadioRuntime::latest_spectrum(::scan::Spectrum& out, uint64_t seen) const {
    return tool_source_ && tool_source_->latest(out, seen);
}

scan::ScanStatus RadioRuntime::tool_status() const {
    return tool_source_ ? tool_source_->status() : scan::ScanStatus{};
}

void RadioRuntime::poll() {
    const auto now = std::chrono::steady_clock::now();
    const auto wall = std::chrono::system_clock::now();
    std::vector<uint8_t> frame;
    int budget = 32;
    while (budget-- > 0 && vhf_->poll(frame)) {
        core_.on_vhf_frame(frame, now, wall);
    }
    radio::LoraRx rx;
    budget = 16;
    while (budget-- > 0 && lora_->poll(rx)) {
        if (tool_ == Tool::Mesh) {
            std::size_t np = 0;
            const auto& preset = mesh::presets(np)[static_cast<std::size_t>(mesh_preset_)];
            const double t = std::chrono::duration<double>(now.time_since_epoch()).count();
            const auto& logged = mesh_packets_.add(rx.data, rx.rssi_dbm, rx.snr_db, rx.crc_error, t, preset.sync_word,
                                                   preset.bandwidth_hz);
            if (!rx.crc_error && preset.sync_word == mesh::kMeshSyncWord) {
                mesh_.receive(rx.data, rx.rssi_dbm, rx.snr_db, t);  // nodes / text messages
            }
            ++mesh_version_;
            std::printf("[radioswiss][I] LORA  %s %s (%.0f dBm)\n", mesh::protocol_tag(logged.decoded.protocol),
                        logged.decoded.summary.c_str(), rx.rssi_dbm);
            continue;
        }
        core_.on_lora_payload(rx.data, rx.rssi_dbm, rx.snr_db, rx.crc_error, now, wall);
    }
    if (adsb_) {
        const auto me = core_.own_position();
        adsb_->set_reference(me.valid, me.latitude, me.longitude);
    }
    std::string line;
    budget = 32;
    while (budget-- > 0 && aprsis_->poll_line(line)) {
        core_.on_aprsis_line(line, now, wall);
    }

    gps_status_ = gps_->status();
    if (gps_status_.fix_seq != seen_fix_seq_ || (!gps_status_.fix.valid && core_.live_position().valid)) {
        seen_fix_seq_ = gps_status_.fix_seq;
        igate::LivePosition p;
        const auto& f = gps_status_.fix;
        p.valid = f.valid && gps_status_.state == gps::GpsState::Fixed;
        p.latitude = f.latitude;
        p.longitude = f.longitude;
        p.speed_kmh = f.speed_kmh;
        p.course_deg = f.course_deg;
        p.has_course = f.has_course;
        p.altitude_m = f.altitude_m;
        p.has_altitude = f.has_altitude;
        core_.set_live_position(p, now);
    }
    core_.tick(now, wall);
    check_adsb_emergency();

    // One console line per new packet (useful over SSH / in the launcher log).
    const auto& log = core_.log();
    std::size_t fresh = 0;
    while (fresh < log.size() && log[fresh].seq > last_logged_seq_) {
        ++fresh;
    }
    for (std::size_t i = fresh; i-- > 0;) {
        const auto& rec = log[i];
        std::printf("[radioswiss][I] %-5s %s%s %s\n", igate::origin_tag(rec.origin),
                    rec.gated ? "GATED" : (rec.note.empty() ? "-" : rec.note.c_str()),
                    rec.digipeated ? " DIGI" : "", rec.tnc2.c_str());
    }
    if (fresh > 0) {
        last_logged_seq_ = log.front().seq;
        std::fflush(stdout);
    }
    publish_mqtt_packets();
    // Persist outside the packet path: roughly every 3 s when something changed.
    if (++session_save_ticks_ >= 60) {
        session_save_ticks_ = 0;
        save_session_if_changed();
    }
}

vhf::VhfStatus RadioRuntime::vhf_status() const {
    return vhf_->status();
}

net::IsStatus RadioRuntime::is_status() const {
    return aprsis_->status();
}

net::MqttStatus RadioRuntime::mqtt_status() const {
    return mqtt_ ? mqtt_->status() : net::MqttStatus{};
}

void RadioRuntime::check_adsb_emergency() {
    if (!adsb_) {
        return;
    }
    if (!pending_emergency_alert_.empty()) {
        return;  // one alert at a time; the rest is raised on later polls
    }
    std::vector<::adsb::Aircraft> list;
    uint64_t seen = emergency_alert_seen_;
    if (!adsb_->snapshot(list, seen)) {
        return;
    }
    emergency_alert_seen_ = seen;
    for (const auto& aircraft : list) {
        const std::string alert = ::adsb::emergency_alert(aircraft);
        if (alert.empty()) {
            continue;
        }
        if (!emergency_alerted_.insert(aircraft.icao).second) {
            continue;  // already alerted this aircraft this session
        }
        pending_emergency_alert_ = alert;
        std::printf("[radioswiss][W] %s\n", alert.c_str());
        std::fflush(stdout);
        return;
    }
}

std::string RadioRuntime::take_emergency_alert() {
    std::string out;
    out.swap(pending_emergency_alert_);
    return out;
}

radio::LoraStatus RadioRuntime::lora_status() const {
    return lora_->status();
}

hw::HardwareStatus RadioRuntime::hw_status() const {
    return hw_->status();
}

bool RadioRuntime::simulated() const {
    return vhf_backend_ == "sim" || lora_backend_ == "sim" || is_backend_ == "sim";
}

void RadioRuntime::start_adsb() {
    stop_tool();
    tool_ = Tool::Adsb;
    vhf_->stop();  // the RTL-SDR can only be opened by one program
#if USE_DESKTOP
    if (adsb_backend_ == "sim") adsb_ = std::make_unique<sim::SimAdsb>();
#endif
    if (!adsb_) adsb_ = std::make_unique<adsb::RtlSdrAdsb>();
    adsb::AdsbConfig c;
    c.rtl_sdr = config_.rtl_sdr;
    c.gain_tenths = config_.settings.rtl_gain_tenths;
    c.ppm = config_.settings.rtl_ppm;
    c.device = config_.settings.rtl_device;
    const auto me = core_.own_position();
    adsb_->start(c);
    adsb_->set_reference(me.valid, me.latitude, me.longitude);
    if (!adsb_lookup_ && config_.adsb_lookup) {
        adsb::LookupConfig lc;
        lc.base_url = config_.adsb_lookup_url;
        adsb::FetchFn fetch;
#if USE_DESKTOP
        if (adsb_backend_ == "sim") fetch = sim::sim_lookup_fetch();
#endif
        adsb_lookup_ = std::make_unique<adsb::AircraftLookup>(lc, fetch);
    }
}

adsb::AircraftDetails RadioRuntime::adsb_details(uint32_t icao, const std::string& callsign) {
    return adsb_lookup_ ? adsb_lookup_->details(icao, callsign) : adsb::AircraftDetails{};
}

std::string RadioRuntime::adsb_lookup_error() const {
    return adsb_lookup_ ? adsb_lookup_->last_error() : std::string();
}

adsb::AdsbStatus RadioRuntime::adsb_status() const {
    return adsb_ ? adsb_->status() : adsb::AdsbStatus{};
}

bool RadioRuntime::adsb_snapshot(std::vector<::adsb::Aircraft>& out, uint64_t& seen) const {
    return adsb_ && adsb_->snapshot(out, seen);
}

bool RadioRuntime::start_mesh(int preset_index) {
    stop_tool();
    if (!lora_available()) return false;
    std::vector<uint8_t> psk;
    std::array<uint8_t, 16> key{};
    if (!mesh::base64_decode(config_.mesh_psk, psk)) return false;
    if (!mesh::expand_key(psk, key)) {
        if (psk.size() != 32) return false;
        mesh::expand_key({1}, key);  // AES-256: only the packet decoder handles it
    }
    std::size_t n = 0;
    const auto* p = mesh::presets(n);
    mesh_preset_ = ((preset_index % static_cast<int>(n)) + static_cast<int>(n)) % static_cast<int>(n);
    tool_ = Tool::Mesh;
    mesh_.clear();
    mesh_packets_.clear();
    const std::string channel = config_.mesh_channel.empty() ? p[mesh_preset_].channel_name : config_.mesh_channel;
    mesh_.set_channel(channel, key);
    mesh_packets_.configure(channel, config_.mesh_psk);
    ++mesh_version_;
    lora_->stop();
    lora_->start(mesh::preset_modem(p[mesh_preset_]), config_.settings.lora_tx_power_dbm);
    return true;
}

void RadioRuntime::clear_mesh() {
    mesh_.clear();
    mesh_packets_.clear();
    ++mesh_version_;
}

} // namespace platform::runtime
