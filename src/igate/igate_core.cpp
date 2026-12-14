/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "igate_core.h"

#include <algorithm>
#include <cstdio>

namespace igate {
namespace {

constexpr auto kFirstBeaconDelay = std::chrono::seconds(20);

bool bridgeable(aprs::InfoType type) {
    switch (type) {
        case aprs::InfoType::Position:
        case aprs::InfoType::MicE:
        case aprs::InfoType::Object:
        case aprs::InfoType::Item:
        case aprs::InfoType::Weather:
        case aprs::InfoType::Status:
        case aprs::InfoType::Message:
            return true;
        default:
            return false;
    }
}

std::string digi_path(const aprs::Packet& p) {
    std::string out;
    for (const auto& h : p.path) {
        if (h.size() >= 2 && (h[0] == 'q' || h[0] == 'Q') && h[1] == 'A') {
            break;  // APRS-IS server part
        }
        if (!out.empty()) out += ",";
        out += h;
    }
    return out;
}

} // namespace

const char* origin_tag(Origin origin) {
    switch (origin) {
        case Origin::Vhf: return "VHF";
        case Origin::Lora: return "LoRa";
        case Origin::AprsIs: return "IS";
        case Origin::LocalIs: return "TX>IS";
        case Origin::LocalLora: return "TX>LR";
    }
    return "?";
}

Core::Core(Settings settings) : settings_(std::move(settings)) {}

void Core::set_settings(const Settings& settings, SteadyTime now) {
    const bool position_changed = settings.latitude != settings_.latitude ||
                                  settings.longitude != settings_.longitude ||
                                  settings.position_set != settings_.position_set ||
                                  settings.position_source != settings_.position_source;
    const bool beacon_changed = settings.is_beacon_minutes != settings_.is_beacon_minutes ||
                                settings.lora_beacon_minutes != settings_.lora_beacon_minutes ||
                                settings.smart_beacon != settings_.smart_beacon;
    settings_ = settings;
    if (position_changed) {
        refresh_distances();
    }
    if (position_changed || beacon_changed) {
        reschedule(now);
    }
}

OwnPosition Core::own_position() const {
    OwnPosition p;
    if (settings_.position_source == PositionSource::Gps && live_.valid) {
        p.valid = true;
        p.from_gps = true;
        p.latitude = live_.latitude;
        p.longitude = live_.longitude;
    } else if (settings_.position_set) {
        p.valid = true;
        p.latitude = settings_.latitude;
        p.longitude = settings_.longitude;
    }
    return p;
}

bool Core::smart_beacon_active() const {
    return settings_.smart_beacon && settings_.position_source == PositionSource::Gps && live_.valid;
}

void Core::refresh_distances() {
    const OwnPosition me = own_position();
    for (auto& st : stations_) {
        if (st.has_position && me.valid) {
            st.distance_km = aprs::distance_km(me.latitude, me.longitude, st.latitude, st.longitude);
            st.bearing = aprs::bearing_deg(me.latitude, me.longitude, st.latitude, st.longitude);
        } else {
            st.distance_km = -1;
        }
    }
    ref_valid_ = me.valid;
    ref_lat_ = me.latitude;
    ref_lon_ = me.longitude;
    ++station_version_;
}

void Core::set_live_position(const LivePosition& position, SteadyTime) {
    const bool was_valid = live_.valid;
    live_ = position;
    if (settings_.position_source != PositionSource::Gps) {
        return;
    }
    const OwnPosition me = own_position();
    // Recompute distances when the fix appears/disappears or we moved > 200 m.
    if (was_valid != live_.valid || me.valid != ref_valid_ ||
        (me.valid && aprs::distance_km(ref_lat_, ref_lon_, me.latitude, me.longitude) > 0.2)) {
        refresh_distances();
    }
}

std::string Core::beacon_info() const {
    const OwnPosition me = own_position();
    const bool gps = me.from_gps;
    const bool moving = gps && live_.has_course && live_.speed_kmh >= settings_.smart.slow_kmh;
    return tracker_position(me.latitude, me.longitude, settings_.symbol_table, settings_.symbol_code,
                            settings_.comment, moving, live_.course_deg, live_.speed_kmh,
                            gps && live_.has_altitude, live_.altitude_m);
}

void Core::set_aprsis(LineSink send, ReadyFn ready) {
    is_send_ = std::move(send);
    is_ready_ = std::move(ready);
}

void Core::set_lora(LoraSink send, ReadyFn ready) {
    lora_send_ = std::move(send);
    lora_ready_ = std::move(ready);
}

std::string Core::gate_call() const {
    return aprs::normalize_call(settings_.callsign);
}

std::string Core::gate_blocker() const {
    if (!callsign_configured(settings_)) return "set your callsign";
    if (!settings_.aprsis_enabled) return "APRS-IS disabled";
    if (!is_ready_ || !is_ready_()) return "APRS-IS offline";
    return {};
}

PacketRecord& Core::add_record(Origin origin, const aprs::Packet& packet, WallTime wall) {
    PacketRecord rec;
    rec.seq = ++seq_;
    rec.time = wall;
    rec.origin = origin;
    rec.packet = packet;
    rec.decoded = aprs::decode(packet);
    rec.tnc2 = aprs::printable(aprs::to_tnc2(packet));
    log_.push_front(std::move(rec));
    while (log_.size() > kMaxLog) {
        log_.pop_back();
    }
    ++log_version_;
    return log_.front();
}

void Core::update_station(const PacketRecord& rec) {
    const auto& d = rec.decoded;
    if (rec.origin == Origin::LocalIs || rec.origin == Origin::LocalLora) {
        return;
    }
    if (d.type == aprs::InfoType::Message || d.type == aprs::InfoType::Query ||
        d.type == aprs::InfoType::Telemetry) {
        // Still a sign of life, but do not overwrite the position/comment.
    }
    const bool is_object = (d.type == aprs::InfoType::Object || d.type == aprs::InfoType::Item) && !d.name.empty();
    const std::string name = is_object ? d.name : rec.packet.source;
    if (name.empty()) {
        return;
    }
    if (is_object && d.killed) {
        stations_.erase(std::remove_if(stations_.begin(), stations_.end(),
                                       [&](const Station& s) { return s.name == name; }),
                        stations_.end());
        ++station_version_;
        return;
    }
    auto it = std::find_if(stations_.begin(), stations_.end(), [&](const Station& s) { return s.name == name; });
    Station st;
    if (it != stations_.end()) {
        st = *it;
        stations_.erase(it);
    }
    st.name = name;
    st.origin = rec.origin;
    st.last_heard = rec.time;
    ++st.count;
    switch (rec.origin) {
        case Origin::Vhf: st.heard_vhf = true; break;
        case Origin::Lora: st.heard_lora = true; break;
        case Origin::AprsIs: st.heard_is = true; break;
        default: break;
    }
    if (d.has_position) {
        st.has_position = true;
        st.latitude = d.latitude;
        st.longitude = d.longitude;
        st.symbol_table = d.symbol_table;
        st.symbol_code = d.symbol_code;
        st.speed_kmh = d.speed_kmh;
        st.course = d.course;
        st.comment = d.comment;
        const OwnPosition me = own_position();
        if (me.valid) {
            st.distance_km = aprs::distance_km(me.latitude, me.longitude, d.latitude, d.longitude);
            st.bearing = aprs::bearing_deg(me.latitude, me.longitude, d.latitude, d.longitude);
        }
    } else if (d.type == aprs::InfoType::Status) {
        st.comment = d.text;
    }
    st.last_info = aprs::printable(rec.packet.info);
    if (rec.origin == Origin::Lora) {
        char buf[48];
        std::snprintf(buf, sizeof(buf), "RSSI %.0f SNR %.1f", rec.rssi_dbm, rec.snr_db);
        st.via = buf;
    } else {
        st.via = digi_path(rec.packet);
    }
    stations_.insert(stations_.begin(), std::move(st));
    if (stations_.size() > kMaxStations) {
        stations_.pop_back();
    }
    ++station_version_;
}

bool Core::gate(PacketRecord& rec, SteadyTime now) {
    const std::string blocker = gate_blocker();
    if (!blocker.empty()) {
        rec.note = blocker;
        return false;
    }
    std::string line;
    const auto result = aprs::igate_rf_packet(rec.packet, gate_call(), line);
    if (result != aprs::GateResult::Gate) {
        rec.note = aprs::gate_result_name(result);
        ++stats_.not_gated;
        return false;
    }
    if (gate_dupes_.seen(aprs::DupeFilter::key_of(rec.packet), now)) {
        rec.note = aprs::gate_result_name(aprs::GateResult::Duplicate);
        ++stats_.dupes;
        return false;
    }
    if (!is_send_ || !is_send_(line)) {
        rec.note = "APRS-IS send failed";
        return false;
    }
    rec.gated = true;
    ++stats_.gated;
    return true;
}

void Core::maybe_bridge(PacketRecord& rec, SteadyTime now) {
    if (!settings_.lora_bridge || !settings_.lora_enabled || !callsign_configured(settings_) ||
        !lora_send_ || !lora_ready_ || !lora_ready_()) {
        return;
    }
    if (!bridgeable(rec.decoded.type)) {
        return;
    }
    if (bridged_once_ && now - last_bridge_ < std::chrono::seconds(settings_.bridge_interval_s)) {
        return;
    }
    if (bridge_dupes_.seen(aprs::DupeFilter::key_of(rec.packet), now)) {
        return;
    }
    aprs::Packet out;
    if (!aprs::crossband_copy(rec.packet, gate_call(), out)) {
        return;
    }
    if (lora_send_(aprs::lora_aprs_encode(out))) {
        rec.bridged = true;
        last_bridge_ = now;
        bridged_once_ = true;
        ++stats_.bridged;
    } else {
        ++stats_.lora_tx_fail;
    }
}

void Core::maybe_digipeat(PacketRecord& rec, SteadyTime now) {
    if (!settings_.lora_digipeater || !settings_.lora_enabled || !callsign_configured(settings_) ||
        !lora_send_ || !lora_ready_ || !lora_ready_()) {
        return;
    }
    aprs::Packet out;
    if (!aprs::digipeat_copy(rec.packet, gate_call(), out)) {
        return;
    }
    if (digi_dupes_.seen(aprs::DupeFilter::key_of(rec.packet), now)) {
        return;
    }
    if (lora_send_(aprs::lora_aprs_encode(out))) {
        rec.digipeated = true;
        ++stats_.digipeated;
    } else {
        ++stats_.lora_tx_fail;
    }
}

void Core::on_vhf_frame(const std::vector<uint8_t>& ax25, SteadyTime now, WallTime wall) {
    aprs::Packet packet;
    std::string error;
    if (!aprs::ax25_decode(ax25.data(), ax25.size(), packet, error)) {
        ++stats_.vhf_bad;
        return;
    }
    ++stats_.vhf_rx;
    auto& rec = add_record(Origin::Vhf, packet, wall);
    gate(rec, now);
    maybe_bridge(rec, now);
    update_station(rec);
}

void Core::on_lora_payload(const std::vector<uint8_t>& payload, float rssi, float snr, bool crc_error,
                           SteadyTime now, WallTime wall) {
    aprs::Packet packet;
    if (crc_error || !aprs::lora_aprs_decode(payload, packet)) {
        ++stats_.lora_bad;
        return;
    }
    ++stats_.lora_rx;
    auto& rec = add_record(Origin::Lora, packet, wall);
    rec.rssi_dbm = rssi;
    rec.snr_db = snr;
    rec.has_rf_level = true;
    if (settings_.lora_gate) {
        gate(rec, now);
    } else {
        rec.note = "LoRa gating off";
    }
    maybe_digipeat(rec, now);
    update_station(rec);
}

void Core::on_aprsis_line(const std::string& line, SteadyTime, WallTime wall) {
    if (line.empty() || line[0] == '#') {
        return;
    }
    aprs::Packet packet;
    if (!aprs::parse_tnc2(line, packet)) {
        return;
    }
    ++stats_.is_rx;
    auto& rec = add_record(Origin::AprsIs, packet, wall);
    update_station(rec);
}

void Core::reschedule(SteadyTime now) {
    next_is_beacon_ = now + kFirstBeaconDelay;
    next_lora_beacon_ = now + kFirstBeaconDelay + std::chrono::seconds(10);
}

void Core::beacon_now() {
    force_beacon_ = true;
}

void Core::send_is_beacon(SteadyTime now, WallTime wall) {
    aprs::Packet p;
    p.source = gate_call();
    p.destination = kToCall;
    p.path = {"TCPIP*"};
    p.info = beacon_info();
    if (is_send_ && is_send_(aprs::to_tnc2(p))) {
        ++stats_.is_beacons;
        auto& rec = add_record(Origin::LocalIs, p, wall);
        rec.gated = true;
    }
    next_is_beacon_ = now + std::chrono::minutes(settings_.is_beacon_minutes ? settings_.is_beacon_minutes : 30);
}

void Core::send_lora_beacon(SteadyTime now, WallTime wall) {
    aprs::Packet p;
    p.source = gate_call();
    p.destination = kToCall;
    if (!settings_.lora_path.empty()) {
        p.path = {settings_.lora_path};
    }
    p.info = beacon_info();
    std::vector<uint8_t> unused;
    std::string error;
    if (!aprs::ax25_encode(p, unused, error)) {
        p.path.clear();  // invalid path setting: beacon without path
    }
    if (lora_send_ && lora_send_(aprs::lora_aprs_encode(p))) {
        ++stats_.lora_beacons;
        add_record(Origin::LocalLora, p, wall);
    } else {
        ++stats_.lora_tx_fail;
    }
    next_lora_beacon_ = now + std::chrono::minutes(settings_.lora_beacon_minutes ? settings_.lora_beacon_minutes : 30);
}

void Core::tick(SteadyTime now, WallTime wall) {
    const bool configured = callsign_configured(settings_) && own_position().valid;
    const bool is_ready = settings_.aprsis_enabled && is_ready_ && is_ready_();
    if (is_ready && !is_was_ready_) {
        // (Re)connected: beacon shortly after login.
        next_is_beacon_ = now + kFirstBeaconDelay;
    }
    is_was_ready_ = is_ready;
    bool force = force_beacon_;
    force_beacon_ = false;

    // SmartBeaconing replaces the fixed intervals while GPS has a fix: it fires
    // every channel that has beacons enabled.
    if (configured && smart_beacon_active() && !force) {
        const double since = smart_sent_once_
                                 ? std::chrono::duration<double>(now - last_smart_beacon_).count()
                                 : -1.0;
        if (smart_beacon_due(settings_.smart, since, live_.speed_kmh, live_.has_course, live_.course_deg,
                             last_smart_course_)) {
            const bool any = (is_ready && settings_.is_beacon_minutes > 0) ||
                             (settings_.lora_enabled && lora_ready_ && lora_ready_() &&
                              settings_.lora_beacon_minutes > 0);
            if (any) {
                force = true;
                ++stats_.smart_beacons;
            }
            last_smart_beacon_ = now;
            smart_sent_once_ = true;
            last_smart_course_ = live_.course_deg;
        }
        if (force) {
            // Only the channels that have beacons enabled.
            if (is_ready && settings_.is_beacon_minutes > 0) send_is_beacon(now, wall);
            if (settings_.lora_enabled && lora_ready_ && lora_ready_() && settings_.lora_beacon_minutes > 0) {
                send_lora_beacon(now, wall);
            }
        }
        lora_was_ready_ = settings_.lora_enabled && lora_ready_ && lora_ready_();
        return;
    }

    if (configured && is_ready && (settings_.is_beacon_minutes > 0 || force) &&
        (force || now >= next_is_beacon_)) {
        send_is_beacon(now, wall);
    }
    const bool lora_ready = settings_.lora_enabled && lora_ready_ && lora_ready_();
    if (lora_ready && !lora_was_ready_) {
        next_lora_beacon_ = now + kFirstBeaconDelay + std::chrono::seconds(10);
    }
    lora_was_ready_ = lora_ready;
    if (configured && lora_ready && (settings_.lora_beacon_minutes > 0 || force) &&
        (force || now >= next_lora_beacon_)) {
        send_lora_beacon(now, wall);
    }
}

int Core::seconds_to_is_beacon(SteadyTime now) const {
    if (!callsign_configured(settings_) || !own_position().valid || smart_beacon_active() || !settings_.aprsis_enabled ||
        settings_.is_beacon_minutes == 0 || !is_was_ready_) {
        return -1;
    }
    const auto s = std::chrono::duration_cast<std::chrono::seconds>(next_is_beacon_ - now).count();
    return s < 0 ? 0 : static_cast<int>(s);
}

int Core::seconds_to_lora_beacon(SteadyTime now) const {
    if (!callsign_configured(settings_) || !own_position().valid || smart_beacon_active() || !settings_.lora_enabled ||
        settings_.lora_beacon_minutes == 0 || !lora_ready_ || !lora_ready_()) {
        return -1;
    }
    const auto s = std::chrono::duration_cast<std::chrono::seconds>(next_lora_beacon_ - now).count();
    return s < 0 ? 0 : static_cast<int>(s);
}

void Core::clear_log() {
    log_.clear();
    ++log_version_;
}

void Core::clear_stations() {
    stations_.clear();
    ++station_version_;
}

std::size_t Core::restore_session(const std::deque<PacketRecord>& log, const std::vector<Station>& stations) {
    log_.clear();
    stations_.clear();
    uint64_t max_seq = seq_;
    // Keep the newest entries (front), drop older ones if there are too many.
    const std::size_t log_keep = std::min(log.size(), kMaxLog);
    for (std::size_t i = 0; i < log_keep; ++i) {
        log_.push_back(log[i]);
        max_seq = std::max(max_seq, log[i].seq);
    }
    const std::size_t stations_keep = std::min(stations.size(), kMaxStations);
    for (std::size_t i = 0; i < stations_keep; ++i) {
        stations_.push_back(stations[i]);
    }
    seq_ = max_seq;
    ++log_version_;
    ++station_version_;
    return log_keep + stations_keep;
}

} // namespace igate
