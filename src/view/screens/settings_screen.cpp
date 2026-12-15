/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "settings_screen.h"

#include "bindings.h"
#include "screen_utils.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <vector>

#ifndef APP_VERSION
#define APP_VERSION "dev"
#endif

namespace screen {
namespace {

enum Item : std::size_t {
    kCallsign,
    kPasscode,
    kPosSource,
    kLatitude,
    kLongitude,
    kGps,
    kSmart,
    kSymbol,
    kComment,
    kAprsIs,
    kServer,
    kFilter,
    kIsBeacon,
    kVhf,
    kVhfFreq,
    kGain,
    kPpm,
    kLora,
    kLoraPreset,
    kTxPower,
    kLoraGate,
    kLoraBeacon,
    kDigipeater,
    kBridge,
    kMqtt,
    kMqttBroker,
    kMqttTopic,
    kMqttTls,
    kMqttUser,
    kMqttPass,
    kTheme,
    kItemCount,
};

constexpr const char* kNames[kItemCount] = {
    "Callsign",     "Passcode",   "Position",   "Latitude",    "Longitude",   "GPS receiver",
    "SmartBeacon",  "Symbol",     "Comment",    "APRS-IS",     "Server",      "NET filter",
    "NET beacon",   "VHF receiver", "VHF freq", "RTL gain",    "RTL ppm",     "LoRa",
    "LoRa channel", "LoRa TX power", "LoRa > NET", "LoRa beacon", "LoRa digi", "VHF > LoRa",
    "MQTT output",  "MQTT broker",   "MQTT topic",
    "MQTT TLS",     "MQTT user",     "MQTT password",
    "Theme",
};

std::vector<std::size_t> scope_items(model::SettingsScope scope) {
    switch (scope) {
        case model::SettingsScope::Aprs:
            return {kAprsIs, kServer, kFilter, kIsBeacon, kVhf, kVhfFreq, kGain, kPpm};
        case model::SettingsScope::Lora:
            return {kLora, kLoraPreset, kTxPower, kLoraGate, kLoraBeacon, kDigipeater, kBridge};
        case model::SettingsScope::Beacon:
            return {kSmart, kSymbol, kComment};
        case model::SettingsScope::Common:
        default:
            return {kCallsign, kPasscode, kPosSource, kLatitude, kLongitude, kGps, kMqtt, kMqttBroker,
                    kMqttTopic, kMqttTls, kMqttUser, kMqttPass, kTheme};
    }
}

bool is_text(std::size_t item) {
    switch (item) {
        case kCallsign: case kPasscode: case kLatitude: case kLongitude: case kComment:
        case kServer: case kFilter: case kVhfFreq: case kPpm:
        case kMqttBroker: case kMqttTopic: case kMqttUser: case kMqttPass:
            return true;
        default:
            return false;
    }
}

std::size_t max_len(std::size_t item) {
    switch (item) {
        case kCallsign: return 9;
        case kPasscode: return 5;
        case kLatitude: case kLongitude: return 12;
        case kComment: return 43;
        case kServer: return 48;
        case kFilter: return 48;
        case kVhfFreq: return 10;
        case kPpm: return 4;
        case kMqttBroker: return 48;
        case kMqttTopic: return 64;
        case kMqttUser: return 48;
        case kMqttPass: return 64;
        default: return 32;
    }
}

struct SymbolChoice {
    char table;
    char code;
    const char* label;
};
constexpr SymbolChoice kSymbols[] = {
    {'R', '&', "RX-only iGate"}, {'I', '&', "iGate"}, {'L', '&', "LoRa iGate"}, {'/', '-', "house"},
    {'/', 'k', "truck"},         {'/', '<', "motorcycle"}, {'/', 'b', "bicycle"}, {'/', 'v', "van"},
    {'/', '#', "digi"},          {'/', '>', "car"},   {'/', '[', "person"},     {'/', 'y', "yagi"},
    {'/', '_', "weather"},
};

constexpr uint32_t kVhfFreqs[] = {144800000, 144390000, 145175000, 144640000, 144660000, 145825000};
constexpr const char* kVhfNames[] = {"EU/IT", "US", "AU", "CN", "JP", "ISS"};
constexpr uint32_t kBeaconMinutes[] = {0, 5, 10, 15, 20, 30, 60};
constexpr int kGains[] = {-1,  0,   9,   14,  27,  37,  77,  87,  125, 144, 157, 166, 197, 207, 229,
                          254, 280, 297, 328, 338, 364, 372, 386, 402, 421, 434, 439, 445, 480, 496};

template <typename T, std::size_t N>
T cycle(const T (&values)[N], T current, int delta) {
    std::size_t idx = 0;
    for (std::size_t i = 0; i < N; ++i) {
        if (values[i] == current) idx = i;
    }
    const int n = static_cast<int>(N);
    const int next = ((static_cast<int>(idx) + delta) % n + n) % n;
    return values[static_cast<std::size_t>(next)];
}

std::string minutes_text(uint32_t m) {
    return m == 0 ? "off" : "every " + std::to_string(m) + " min";
}

std::string yes_no(bool v) {
    return v ? "on" : "off";
}

} // namespace

SettingsScreen::SettingsScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : BaseScreen(view_model, assets) {
    items_ = scope_items(view_model.settings_scope());
    init();
}

SettingsScreen::~SettingsScreen() {
    if (editing()) {
        view_model().set_text_entry(false);
    }
}

void SettingsScreen::build_content(lv_obj_t* content) {
    auto& vm = view_model();
    const auto* small = ui::font(assets(), 12);
    const auto* bold = ui::font(assets(), 12, true);
    const auto* big = ui::font(assets(), 14, true);
    const auto* tiny = ui::font(assets(), 10);

    for (std::size_t i = 0; i < kRows; ++i) {
        auto* row = ui::panel(content, 2, 2 + static_cast<int32_t>(i) * 15, 316, 15);
        lv_obj_set_style_radius(row, 3, 0);
        row_panels_[i] = row;
        key_labels_[i] = ui::label(row, small, 6, 0, 104);
        value_labels_[i] = ui::label(row, bold, 110, 0, 202, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_align(value_labels_[i], LV_TEXT_ALIGN_RIGHT, 0);
    }
    note_label_ = ui::label(content, tiny, 6, 2 + kRows * 15 + 3, 308, LV_LABEL_LONG_DOT);

    editor_ = ui::panel(content, 0, 0, 320, view::kScreenHeight - view::kTitleBarHeight - view::kNavBarHeight);
    lv_obj_set_style_bg_opa(editor_, LV_OPA_COVER, 0);
    editor_title_ = ui::label(editor_, bold, 8, 4, 304, LV_LABEL_LONG_DOT);
    editor_value_ = ui::label(editor_, big, 8, 24, 304, LV_LABEL_LONG_WRAP);
    lv_obj_set_height(editor_value_, 52);
    editor_hint_ = ui::label(editor_, tiny, 8, 80, 304, LV_LABEL_LONG_WRAP);
    lv_obj_set_height(editor_hint_, 28);
    lv_obj_add_flag(editor_, LV_OBJ_FLAG_HIDDEN);

    reactive::observe_obj(content, vm.settings_version_subject(), refresh_cb, this);
    reactive::observe_obj(content, vm.status_version_subject(), refresh_cb, this);
    reactive::observe_obj(content, vm.dark_mode_subject(), refresh_cb, this);
    refresh();
}

std::string SettingsScreen::value_text(std::size_t item) const {
    const auto& vm = const_cast<SettingsScreen*>(this)->view_model();
    const auto& s = vm.settings();
    char buf[96];
    switch (item) {
        case kCallsign: return igate::callsign_configured(s) ? s.callsign : "not set";
        case kPasscode:
            if (s.passcode < 0) {
                return igate::callsign_configured(s) ? "auto (" + std::to_string(igate::effective_passcode(s)) + ")"
                                                     : "auto";
            }
            return std::to_string(s.passcode);
        case kLatitude: return s.position_set ? igate::format_coordinate(s.latitude, true) : "not set";
        case kLongitude: return s.position_set ? igate::format_coordinate(s.longitude, false) : "not set";
        case kSymbol: {
            for (const auto& c : kSymbols) {
                if (c.table == s.symbol_table && c.code == s.symbol_code) {
                    return igate::symbol_string(s) + " " + c.label;
                }
            }
            return igate::symbol_string(s);
        }
        case kComment: return s.comment.empty() ? "-" : s.comment;
        case kPosSource: return igate::position_source_name(s.position_source);
        case kGps: return yes_no(s.gps_enabled);
        case kSmart: return yes_no(s.smart_beacon);
        case kDigipeater: return yes_no(s.lora_digipeater);
        case kAprsIs: return yes_no(s.aprsis_enabled);
        case kServer:
            return s.port == 14580 ? s.server : s.server + ":" + std::to_string(s.port);
        case kFilter: return s.filter.empty() ? "none" : s.filter;
        case kIsBeacon: return minutes_text(s.is_beacon_minutes);
        case kVhf: return yes_no(s.vhf_enabled);
        case kVhfFreq: {
            const char* name = "";
            for (std::size_t i = 0; i < sizeof(kVhfFreqs) / sizeof(kVhfFreqs[0]); ++i) {
                if (kVhfFreqs[i] == s.vhf_freq_hz) name = kVhfNames[i];
            }
            std::snprintf(buf, sizeof(buf), "%s MHz %s", ui::mhz(s.vhf_freq_hz).c_str(), name);
            return buf;
        }
        case kGain:
            if (s.rtl_gain_tenths < 0) return "auto";
            std::snprintf(buf, sizeof(buf), "%.1f dB", s.rtl_gain_tenths / 10.0);
            return buf;
        case kPpm: return std::to_string(s.rtl_ppm);
        case kLora: return yes_no(s.lora_enabled);
        case kLoraPreset: {
            const int idx = igate::find_lora_preset(s.lora);
            std::size_t n = 0;
            const auto* p = igate::lora_presets(n);
            if (idx >= 0) return p[idx].label;
            std::snprintf(buf, sizeof(buf), "%s SF%u custom", ui::mhz(s.lora.freq_hz).c_str(), s.lora.spreading_factor);
            return buf;
        }
        case kTxPower: return std::to_string(s.lora_tx_power_dbm) + " dBm";
        case kLoraGate: return yes_no(s.lora_gate);
        case kLoraBeacon: return minutes_text(s.lora_beacon_minutes);
        case kBridge: return yes_no(s.lora_bridge);
        case kMqtt: return yes_no(s.mqtt_enabled);
        case kMqttBroker:
            return (s.mqtt_port == 1883 && !s.mqtt_tls ? s.mqtt_host : s.mqtt_host + ":" + std::to_string(s.mqtt_port)) + (s.mqtt_tls ? " TLS" : "");
        case kMqttTopic: return s.mqtt_topic;
        case kMqttTls: return yes_no(s.mqtt_tls);
        case kMqttUser: return s.mqtt_username.empty() ? "(none)" : s.mqtt_username;
        case kMqttPass: return s.mqtt_password.empty() ? "(none)" : "••••••••";
        case kTheme: return vm.is_dark_mode() ? "dark" : "light";
        default: return "";
    }
}

const char* SettingsScreen::hint_text(std::size_t item) const {
    switch (item) {
        case kCallsign: return "Your licensed callsign, e.g. IS0ABC-10 (ENTER to edit)";
        case kPasscode: return "APRS-IS passcode: auto = computed from the callsign";
        case kLatitude:
        case kLongitude: return "Decimal degrees (39.2238) or APRS 3913.43N. Empty = no beacons";
        case kSymbol: return "R& = RX-only iGate (RTL-SDR); car, truck... for a tracker";
        case kPosSource: return "fixed = lat/lon below; gps = Cap LoRa-1262 GNSS (falls back to fixed)";
        case kGps: return "Read the GNSS receiver of the Cap LoRa-1262 (serial0)";
        case kSmart: return "With GPS: beacon rate follows speed and turns (HamHUD SmartBeaconing)";
        case kDigipeater: return "Fill-in digi: repeat WIDE1-1 LoRa packets (TX, licence needed)";
        case kComment: return "Beacon comment (max 43 characters)";
        case kAprsIs: return "Gate RF packets to the Internet (APRS-IS)";
        case kServer: return "rotate.aprs2.net or a regional server (host[:port])";
        case kFilter: return "Server filter for nearby NET stations, e.g. m/25 (empty = none)";
        case kIsBeacon: return "Position beacon of the iGate on APRS-IS";
        case kVhf: return "RTL-SDR + direwolf on the VHF APRS frequency";
        case kVhfFreq: return "LEFT/RIGHT presets, ENTER to type MHz";
        case kGain: return "RTL-SDR tuner gain; auto is fine for most antennas";
        case kPpm: return "Frequency correction of the RTL-SDR crystal";
        case kLora: return "Cap LoRa-1262 (SX1262) on the EXT header";
        case kLoraPreset: return "Cap is tuned for 868-923 MHz: 433 MHz works with less range";
        case kTxPower: return "Transmit power for LoRa beacons / bridge (licence needed)";
        case kLoraGate: return "Gate LoRa-APRS packets to APRS-IS";
        case kLoraBeacon: return "Transmit our position on LoRa (licence needed)";
        case kBridge: return "Re-transmit VHF packets on LoRa, max 1 every 30 s";
        case kMqtt: return "Publish received RF packets as JSON to an MQTT broker (QoS 0)";
        case kMqttBroker: return "Broker host[:port]; TLS is set in the config file ([mqtt] tls=yes)";
        case kMqttTopic: return "MQTT topic for packet JSON, e.g. radioswiss/packets";
        case kMqttTls: return "Verify the broker certificate (TLS on 8883); ca_file in the config for private CAs";
        case kMqttUser: return "MQTT username (empty = anonymous)";
        case kMqttPass: return "MQTT password, stored write-only in the config (never shown again)";
        case kTheme: return "Light / dark theme (also T)";
        default: return "";
    }
}

void SettingsScreen::refresh() {
    auto& vm = view_model();
    const auto colors = view::palette(vm.is_dark_mode());
    if (selected_ < top_) top_ = selected_;
    if (selected_ >= top_ + kRows) top_ = selected_ - kRows + 1;

    for (std::size_t r = 0; r < kRows; ++r) {
        const std::size_t row = top_ + r;
        if (row >= items_.size()) {
            lv_obj_add_flag(row_panels_[r], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        const std::size_t item = items_[row];
        const bool sel = row == selected_;
        lv_obj_remove_flag(row_panels_[r], LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(key_labels_[r], kNames[item]);
        lv_obj_set_style_bg_color(row_panels_[r], colors.primary, 0);
        lv_obj_set_style_bg_opa(row_panels_[r], sel ? LV_OPA_30 : LV_OPA_TRANSP, 0);
        lv_obj_set_style_text_color(key_labels_[r], colors.text, 0);
        std::string value = value_text(item);
        if (sel && !is_text(item)) {
            value = "< " + value + " >";
        } else if (sel && is_text(item) && item != kVhfFreq && item != kPpm) {
            value += " ...";
        } else if (sel && (item == kVhfFreq || item == kPpm)) {
            value = "< " + value + " >";
        }
        lv_label_set_text(value_labels_[r], value.c_str());
        const bool unset = (item == kCallsign && !igate::callsign_configured(vm.settings())) ||
                           ((item == kLatitude || item == kLongitude) && !vm.settings().position_set);
        lv_obj_set_style_text_color(value_labels_[r], unset ? colors.error : colors.primary, 0);
    }
    lv_label_set_text(note_label_, hint_text(items_[selected_]));
    lv_obj_set_style_text_color(note_label_, colors.text, 0);
    lv_obj_set_style_text_opa(note_label_, LV_OPA_70, 0);
    if (editing()) {
        refresh_editor();
    }
}

void SettingsScreen::change(int delta) {
    auto& vm = view_model();
    igate::Settings s = vm.settings();
    switch (items_[selected_]) {
        case kSymbol: {
            std::size_t idx = 0;
            const std::size_t n = sizeof(kSymbols) / sizeof(kSymbols[0]);
            for (std::size_t i = 0; i < n; ++i) {
                if (kSymbols[i].table == s.symbol_table && kSymbols[i].code == s.symbol_code) idx = i;
            }
            idx = (idx + n + static_cast<std::size_t>(delta + static_cast<int>(n))) % n;
            s.symbol_table = kSymbols[idx].table;
            s.symbol_code = kSymbols[idx].code;
            break;
        }
        case kAprsIs: s.aprsis_enabled = !s.aprsis_enabled; break;
        case kPosSource:
            s.position_source = s.position_source == igate::PositionSource::Gps ? igate::PositionSource::Fixed
                                                                                : igate::PositionSource::Gps;
            break;
        case kGps: s.gps_enabled = !s.gps_enabled; break;
        case kSmart: s.smart_beacon = !s.smart_beacon; break;
        case kDigipeater: s.lora_digipeater = !s.lora_digipeater; break;
        case kIsBeacon: s.is_beacon_minutes = cycle(kBeaconMinutes, s.is_beacon_minutes, delta); break;
        case kVhf: s.vhf_enabled = !s.vhf_enabled; break;
        case kVhfFreq: s.vhf_freq_hz = cycle(kVhfFreqs, s.vhf_freq_hz, delta); break;
        case kGain: s.rtl_gain_tenths = cycle(kGains, s.rtl_gain_tenths, delta); break;
        case kPpm: s.rtl_ppm = std::clamp(s.rtl_ppm + delta, -200, 200); break;
        case kLora: s.lora_enabled = !s.lora_enabled; break;
        case kLoraPreset: {
            std::size_t n = 0;
            const auto* p = igate::lora_presets(n);
            int idx = igate::find_lora_preset(s.lora);
            idx = idx < 0 ? 0 : ((idx + delta) % static_cast<int>(n) + static_cast<int>(n)) % static_cast<int>(n);
            s.lora = p[idx].modem;
            break;
        }
        case kTxPower: s.lora_tx_power_dbm = std::clamp(s.lora_tx_power_dbm + delta, 2, 22); break;
        case kLoraGate: s.lora_gate = !s.lora_gate; break;
        case kLoraBeacon: s.lora_beacon_minutes = cycle(kBeaconMinutes, s.lora_beacon_minutes, delta); break;
        case kBridge: s.lora_bridge = !s.lora_bridge; break;
        case kMqtt: s.mqtt_enabled = !s.mqtt_enabled; break;
        case kMqttTls: s.mqtt_tls = !s.mqtt_tls; break;
        case kTheme: vm.toggle_dark_mode(); refresh(); return;
        default: return;
    }
    vm.update_settings(s);
    refresh();
}

void SettingsScreen::activate() {
    const std::size_t item = items_[selected_];
    if (is_text(item)) {
        open_editor(item);
        return;
    }
    change(+1);
}

// ---------------------------------------------------------------- editor

void SettingsScreen::open_editor(std::size_t item) {
    const auto& s = view_model().settings();
    edit_item_ = static_cast<int>(item);
    editor_error_.clear();
    switch (item) {
        case kCallsign: buffer_ = igate::callsign_configured(s) ? s.callsign : ""; break;
        case kPasscode: buffer_ = s.passcode < 0 ? "" : std::to_string(s.passcode); break;
        case kLatitude: buffer_ = s.position_set ? igate::format_coordinate(s.latitude, true) : ""; break;
        case kLongitude: buffer_ = s.position_set ? igate::format_coordinate(s.longitude, false) : ""; break;
        case kComment: buffer_ = s.comment; break;
        case kServer: buffer_ = s.port == 14580 ? s.server : s.server + ":" + std::to_string(s.port); break;
        case kMqttBroker: buffer_ = s.mqtt_port == 1883 ? s.mqtt_host : s.mqtt_host + ":" + std::to_string(s.mqtt_port); break;
        case kMqttTopic: buffer_ = s.mqtt_topic; break;
        case kMqttUser: buffer_ = s.mqtt_username; break;
        case kMqttPass: buffer_.clear(); break;  // write-only: never pre-fill the secret
        case kFilter: buffer_ = s.filter; break;
        case kVhfFreq: buffer_ = ui::mhz(s.vhf_freq_hz); break;
        case kPpm: buffer_ = std::to_string(s.rtl_ppm); break;
        default: buffer_.clear(); break;
    }
    view_model().set_text_entry(true);
    lv_obj_remove_flag(editor_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(editor_);
    refresh_editor();
}

void SettingsScreen::close_editor() {
    edit_item_ = -1;
    view_model().set_text_entry(false);
    lv_obj_add_flag(editor_, LV_OBJ_FLAG_HIDDEN);
    refresh();
}

void SettingsScreen::refresh_editor() {
    const auto colors = view::palette(view_model().is_dark_mode());
    lv_obj_set_style_bg_color(editor_, colors.surface, 0);
    lv_obj_set_style_text_color(editor_title_, colors.primary, 0);
    lv_obj_set_style_text_color(editor_value_, colors.text, 0);
    lv_obj_set_style_text_color(editor_hint_, editor_error_.empty() ? colors.text : colors.error, 0);
    lv_obj_set_style_text_opa(editor_hint_, editor_error_.empty() ? LV_OPA_70 : LV_OPA_COVER, 0);
    const std::size_t item = static_cast<std::size_t>(edit_item_);
    char title[80];
    std::snprintf(title, sizeof(title), "%s  (%zu/%zu)", kNames[item], buffer_.size(), max_len(item));
    lv_label_set_text(editor_title_, title);
    std::string shown = buffer_ + "_";
    if (edit_item_ == static_cast<int>(kMqttPass) && !buffer_.empty()) {
        shown.assign(buffer_.size(), '\u2022');
        shown += "_";
    }
    lv_label_set_text(editor_value_, shown.c_str());
    if (!editor_error_.empty()) {
        lv_label_set_text(editor_hint_, editor_error_.c_str());
    } else {
        const std::string hint = std::string(hint_text(item)) + "\nENTER save   ESC cancel   DEL erase";
        lv_label_set_text(editor_hint_, hint.c_str());
    }
}

bool SettingsScreen::commit_editor() {
    auto& vm = view_model();
    igate::Settings s = vm.settings();
    std::string v = buffer_;
    while (!v.empty() && v.back() == ' ') v.pop_back();
    while (!v.empty() && v.front() == ' ') v.erase(v.begin());
    editor_error_.clear();
    switch (static_cast<std::size_t>(edit_item_)) {
        case kCallsign: {
            const std::string call = aprs::normalize_call(v);
            if (call.empty()) {
                editor_error_ = "Invalid callsign: 1-6 letters/digits, optional -SSID 1..15";
                return false;
            }
            s.callsign = call;
            break;
        }
        case kPasscode: {
            if (v.empty() || v == "auto" || v == "AUTO") {
                s.passcode = -1;
                break;
            }
            char* end = nullptr;
            const long p = std::strtol(v.c_str(), &end, 10);
            if (!end || *end || p < 0 || p > 32767) {
                editor_error_ = "Passcode is a number 0..32767 (empty = auto)";
                return false;
            }
            s.passcode = static_cast<int>(p);
            break;
        }
        case kLatitude:
        case kLongitude: {
            const bool lat = edit_item_ == static_cast<int>(kLatitude);
            if (v.empty()) {
                s.position_set = false;
                break;
            }
            double value = 0;
            if (!igate::parse_coordinate(v, lat, value)) {
                editor_error_ = lat ? "Latitude: -90..90 (e.g. 39.2238 or 3913.43N)"
                                    : "Longitude: -180..180 (e.g. 9.1217 or 00907.30E)";
                return false;
            }
            if (lat) {
                s.latitude = value;
            } else {
                s.longitude = value;
            }
            // Position counts as set once both values were entered at least once.
            s.position_set = s.position_set || (lat ? s.longitude != 0.0 : s.latitude != 0.0);
            break;
        }
        case kComment: s.comment = v; break;
        case kServer: {
            if (v.empty() || v.find(' ') != std::string::npos) {
                editor_error_ = "Server: host name, optional :port";
                return false;
            }
            const auto colon = v.rfind(':');
            uint16_t port = 14580;
            std::string host = v;
            if (colon != std::string::npos) {
                const long p = std::strtol(v.c_str() + colon + 1, nullptr, 10);
                if (p <= 0 || p > 65535) {
                    editor_error_ = "Invalid port";
                    return false;
                }
                port = static_cast<uint16_t>(p);
                host = v.substr(0, colon);
            }
            s.server = host;
            s.port = port;
            break;
        }
        case kFilter: s.filter = v; break;
        case kMqttUser: s.mqtt_username = v; break;
        case kMqttPass: s.mqtt_password = v; break;  // empty removes the password
        case kMqttBroker: {
            if (v.empty() || v.find(' ') != std::string::npos) {
                editor_error_ = "Broker: host name, optional :port";
                return false;
            }
            const auto colon = v.rfind(':');
            uint16_t port = s.mqtt_tls ? 8883 : 1883;
            std::string host = v;
            if (colon != std::string::npos) {
                const long p = std::strtol(v.c_str() + colon + 1, nullptr, 10);
                if (p <= 0 || p > 65535) {
                    editor_error_ = "Invalid port";
                    return false;
                }
                port = static_cast<uint16_t>(p);
                host = v.substr(0, colon);
            }
            s.mqtt_host = host;
            s.mqtt_port = port;
            break;
        }
        case kMqttTopic: {
            if (v.empty() || v.find(' ') != std::string::npos) {
                editor_error_ = "Topic: no spaces, e.g. radioswiss/packets";
                return false;
            }
            s.mqtt_topic = v;
            break;
        }
        case kVhfFreq: {
            char* end = nullptr;
            const double mhz = std::strtod(v.c_str(), &end);
            if (!end || *end || mhz < 24.0 || mhz > 1766.0) {
                editor_error_ = "Frequency in MHz, e.g. 144.800";
                return false;
            }
            s.vhf_freq_hz = static_cast<uint32_t>(mhz * 1e6 + 0.5);
            break;
        }
        case kPpm: {
            char* end = nullptr;
            const long p = std::strtol(v.c_str(), &end, 10);
            if (!end || *end || p < -200 || p > 200) {
                editor_error_ = "PPM correction -200..200";
                return false;
            }
            s.rtl_ppm = static_cast<int>(p);
            break;
        }
        default:
            return true;
    }
    vm.update_settings(s);
    return true;
}

bool SettingsScreen::editor_key(uint32_t key) {
    switch (key) {
        case LV_KEY_ESC:
            close_editor();
            return true;
        case LV_KEY_ENTER:
            if (commit_editor()) {
                close_editor();
            } else {
                refresh_editor();
            }
            return true;
        case LV_KEY_BACKSPACE:
        case LV_KEY_DEL:
        case LV_KEY_LEFT:
            if (!buffer_.empty()) buffer_.pop_back();
            editor_error_.clear();
            refresh_editor();
            return true;
        default:
            break;
    }
    if (key >= 0x20 && key < 0x7F) {
        if (buffer_.size() < max_len(static_cast<std::size_t>(edit_item_))) {
            char c = static_cast<char>(key);
            if (edit_item_ == static_cast<int>(kCallsign) && c >= 'a' && c <= 'z') {
                c = static_cast<char>(c - 'a' + 'A');
            }
            buffer_.push_back(c);
            editor_error_.clear();
            refresh_editor();
        }
        return true;
    }
    return true;  // swallow everything else (Tab, arrows...) while editing
}

bool SettingsScreen::handle_key(uint32_t key, bool long_pressed) {
    if (editing()) {
        if (long_pressed) {
            return true;  // no hold-to-exit / auto-repeat while typing
        }
        return editor_key(key);
    }
    if (long_pressed) {
        if (key == LV_KEY_UP || key == LV_KEY_DOWN) {
            const int step = key == LV_KEY_UP ? -5 : 5;
            const int last = static_cast<int>(items_.size()) - 1;
            selected_ = static_cast<std::size_t>(std::clamp(static_cast<int>(selected_) + step, 0, last));
            refresh();
            return true;
        }
        return false;
    }
    switch (key) {
        case LV_KEY_UP:
            selected_ = (selected_ + items_.size() - 1) % items_.size();
            refresh();
            return true;
        case LV_KEY_DOWN:
            selected_ = (selected_ + 1) % items_.size();
            refresh();
            return true;
        case LV_KEY_LEFT:
            if (!is_text(items_[selected_]) || items_[selected_] == kVhfFreq || items_[selected_] == kPpm) change(-1);
            return true;
        case LV_KEY_RIGHT:
            if (!is_text(items_[selected_]) || items_[selected_] == kVhfFreq || items_[selected_] == kPpm) change(+1);
            return true;
        case LV_KEY_ENTER:
            activate();
            return true;
        case 't':
        case 'T':
            view_model().toggle_dark_mode();
            return true;
        default:
            return false;
    }
}

void SettingsScreen::refresh_cb(lv_observer_t* observer, lv_subject_t*) {
    auto* self = static_cast<SettingsScreen*>(lv_observer_get_user_data(observer));
    if (self) {
        self->refresh();
    }
}

} // namespace screen
