/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "beacon_screen.h"

#include "bindings.h"
#include "screen_utils.h"

#include <chrono>
#include <cstdio>
#include <string>

namespace screen {
namespace {

constexpr uint32_t kMinutes[] = {0, 5, 10, 15, 20, 30, 60};

uint32_t next_minutes(uint32_t current) {
    const std::size_t n = sizeof(kMinutes) / sizeof(kMinutes[0]);
    for (std::size_t i = 0; i < n; ++i) {
        if (kMinutes[i] == current) return kMinutes[(i + 1) % n];
    }
    return kMinutes[0];
}

std::string countdown(int seconds, uint32_t minutes) {
    if (minutes == 0) return "off";
    if (seconds < 0) return "every " + std::to_string(minutes) + " min (waiting)";
    return "every " + std::to_string(minutes) + " min, next " + ui::duration(seconds);
}

} // namespace

BeaconScreen::BeaconScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : BaseScreen(view_model, assets) {
    init();
}

void BeaconScreen::build_content(lv_obj_t* content) {
    auto& vm = view_model();
    const auto* big = ui::font(assets(), 14, true);
    const auto* small = ui::font(assets(), 12);
    const auto* bold = ui::font(assets(), 12, true);
    const auto* tiny = ui::font(assets(), 10);

    position_ = ui::label(content, big, 6, 2, 220, LV_LABEL_LONG_DOT);
    source_ = ui::label(content, bold, 226, 3, 88, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(source_, LV_TEXT_ALIGN_RIGHT, 0);
    for (std::size_t i = 0; i < kLines; ++i) {
        const int32_t y = 20 + static_cast<int32_t>(i) * 13;
        keys_[i] = ui::label(content, small, 6, y, 84, LV_LABEL_LONG_CLIP);
        values_[i] = ui::label(content, bold, 88, y, 226, LV_LABEL_LONG_DOT);
    }
    hint_ = ui::label(content, tiny, 6, 20 + kLines * 13 + 2, 308, LV_LABEL_LONG_DOT);

    reactive::observe_obj(content, vm.status_version_subject(), refresh_cb, this);
    reactive::observe_obj(content, vm.settings_version_subject(), refresh_cb, this);
    reactive::observe_obj(content, vm.dark_mode_subject(), refresh_cb, this);
    refresh();
}

void BeaconScreen::refresh() {
    auto& vm = view_model();
    const auto colors = view::palette(vm.is_dark_mode());
    auto* rt = vm.runtime();
    if (!rt) return;
    const auto& s = rt->settings();
    const auto& core = rt->core();
    const auto me = core.own_position();
    const auto g = rt->gps_status();
    const auto now = std::chrono::steady_clock::now();
    char buf[128];

    if (me.valid) {
        std::snprintf(buf, sizeof(buf), "%.5f %.5f %s", me.latitude, me.longitude,
                      aprs::maidenhead(me.latitude, me.longitude).c_str());
        lv_label_set_text(position_, buf);
        lv_obj_set_style_text_color(position_, colors.primary, 0);
    } else {
        lv_label_set_text(position_, "No position");
        lv_obj_set_style_text_color(position_, colors.error, 0);
    }
    const bool gps_src = s.position_source == igate::PositionSource::Gps;
    lv_label_set_text(source_, gps_src ? (me.from_gps ? "GPS" : "GPS > fixed") : "FIXED");
    lv_obj_set_style_text_color(source_, me.from_gps ? colors.success : colors.text, 0);

    std::string v[kLines];
    lv_color_t c[kLines];
    for (auto& x : c) x = colors.text;
    const char* k[kLines] = {"Callsign", "GNSS", "Fix", "APRS-IS", "LoRa", "Smart", "Sent"};

    v[0] = igate::callsign_configured(s) ? s.callsign + "  " + igate::symbol_string(s) : "not set (Cfg)";
    c[0] = igate::callsign_configured(s) ? colors.primary : colors.error;

    using platform::gps::GpsState;
    if (!rt->gps_available()) {
        v[1] = "no receiver (on Cap LoRa-1262)";
        c[1] = colors.text_disabled;
    } else if (!s.gps_enabled) {
        v[1] = "off";
        c[1] = colors.text_disabled;
    } else {
        std::snprintf(buf, sizeof(buf), "%s  %s  sats %d/%d", g.simulated ? "sim" : g.device.c_str(),
                      platform::gps::gps_state_name(g.state), g.fix.satellites, g.fix.satellites_in_view);
        v[1] = g.state == GpsState::Error && !g.error.empty() ? g.error : buf;
        c[1] = g.state == GpsState::Fixed ? colors.success : g.state == GpsState::Error ? colors.error : colors.warning;
    }
    if (g.fix.valid) {
        std::snprintf(buf, sizeof(buf), "%.0f km/h  %03.0f deg  alt %.0f m  hdop %.1f", g.fix.speed_kmh,
                      g.fix.course_deg, g.fix.altitude_m, g.fix.hdop);
        v[2] = buf;
    } else {
        v[2] = "-";
        c[2] = colors.text_disabled;
    }

    const bool smart = core.smart_beacon_active();
    if (!s.aprsis_enabled) {
        v[3] = "APRS-IS disabled";
        c[3] = colors.text_disabled;
    } else if (smart && s.is_beacon_minutes > 0) {
        v[3] = "SmartBeaconing";
        c[3] = colors.success;
    } else {
        v[3] = countdown(core.seconds_to_is_beacon(now), s.is_beacon_minutes);
    }
    if (!rt->lora_available() || !s.lora_enabled) {
        v[4] = "LoRa not available";
        c[4] = colors.text_disabled;
    } else if (smart && s.lora_beacon_minutes > 0) {
        v[4] = "SmartBeaconing (TX)";
        c[4] = colors.success;
    } else {
        v[4] = countdown(core.seconds_to_lora_beacon(now), s.lora_beacon_minutes);
        if (s.lora_beacon_minutes > 0) c[4] = colors.warning;  // transmits
    }
    if (!s.smart_beacon) {
        v[5] = "off";
    } else {
        const double speed = g.fix.valid ? g.fix.speed_kmh : 0.0;
        std::snprintf(buf, sizeof(buf), "%s  rate %s at %.0f km/h", smart ? "active" : "needs GPS fix",
                      ui::duration(igate::smart_beacon_rate_s(s.smart, speed)).c_str(), speed);
        v[5] = buf;
        c[5] = smart ? colors.success : colors.warning;
    }
    const auto& st = core.stats();
    std::snprintf(buf, sizeof(buf), "NET %u  LoRa %u  smart %u  fail %u", st.is_beacons, st.lora_beacons,
                  st.smart_beacons, st.lora_tx_fail);
    v[6] = buf;

    for (std::size_t i = 0; i < kLines; ++i) {
        lv_label_set_text(keys_[i], k[i]);
        lv_obj_set_style_text_color(keys_[i], colors.text, 0);
        lv_obj_set_style_text_opa(keys_[i], LV_OPA_70, 0);
        lv_label_set_text(values_[i], v[i].c_str());
        lv_obj_set_style_text_color(values_[i], c[i], 0);
    }
    lv_label_set_text(hint_, "B beacon  P fixed/GPS  S smart  N NET int.  L LoRa int.  A settings");
    lv_obj_set_style_text_color(hint_, colors.text, 0);
    lv_obj_set_style_text_opa(hint_, LV_OPA_60, 0);
}

bool BeaconScreen::handle_key(uint32_t key, bool long_pressed) {
    if (long_pressed) return false;
    auto& vm = view_model();
    auto s = vm.settings();
    switch (key) {
        case 'b':
        case 'B':
            vm.beacon_now();
            vm.notify(vm.core() && vm.core()->own_position().valid ? "Beacon queued" : "No position: set it first");
            return true;
        case 'p':
        case 'P':
            s.position_source = s.position_source == igate::PositionSource::Gps ? igate::PositionSource::Fixed
                                                                                : igate::PositionSource::Gps;
            break;
        case 's':
        case 'S':
            s.smart_beacon = !s.smart_beacon;
            break;
        case 'n':
        case 'N':
            s.is_beacon_minutes = next_minutes(s.is_beacon_minutes);
            break;
        case 'l':
        case 'L':
            s.lora_beacon_minutes = next_minutes(s.lora_beacon_minutes);
            if (s.lora_beacon_minutes > 0) vm.notify("LoRa beacon transmits: licence required");
            break;
        case 'a':
        case 'A':
        case LV_KEY_ENTER:
            vm.show_settings(model::SettingsScope::Beacon, model::AppPage::Beacon);
            return true;
        default:
            return false;
    }
    vm.update_settings(s);
    refresh();
    return true;
}

void BeaconScreen::refresh_cb(lv_observer_t* observer, lv_subject_t*) {
    auto* self = static_cast<BeaconScreen*>(lv_observer_get_user_data(observer));
    if (self) self->refresh();
}

} // namespace screen
