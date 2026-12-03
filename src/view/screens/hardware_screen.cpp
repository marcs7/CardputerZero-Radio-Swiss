/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "hardware_screen.h"

#include "bindings.h"
#include "screen_utils.h"

#include <string>

namespace screen {
namespace {

const char* yes_no(bool v) { return v ? "found" : "MISSING"; }

} // namespace

HardwareScreen::HardwareScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : BaseScreen(view_model, assets) {
    init();
}

void HardwareScreen::build_content(lv_obj_t* content) {
    auto& vm = view_model();
    box_ = lv_obj_create(content);
    lv_obj_remove_style_all(box_);
    lv_obj_set_size(box_, 320, view::kScreenHeight - view::kTitleBarHeight - view::kNavBarHeight);
    lv_obj_set_style_pad_hor(box_, 6, 0);
    lv_obj_set_style_pad_ver(box_, 2, 0);
    lv_obj_set_scroll_dir(box_, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(box_, LV_SCROLLBAR_MODE_ACTIVE);
    text_ = lv_label_create(box_);
    lv_obj_set_width(text_, 304);
    lv_label_set_long_mode(text_, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(text_, ui::font(assets(), 12), 0);

    reactive::observe_obj(content, vm.status_version_subject(), refresh_cb, this);
    reactive::observe_obj(content, vm.dark_mode_subject(), refresh_cb, this);
    refresh();
}

void HardwareScreen::refresh() {
    auto& vm = view_model();
    const auto colors = view::palette(vm.is_dark_mode());
    lv_obj_set_style_text_color(text_, colors.text, 0);
    auto* rt = vm.runtime();
    if (!rt) return;
    const auto hw = rt->hw_status();
    const auto g = rt->gps_status();
    std::string t;
    t += "RTL-SDR: ";
    t += hw.simulated ? "simulated" : (hw.rtlsdr_present ? hw.rtlsdr_name : "not connected (USB)");
    t += "\n  rtl_fm " + std::string(yes_no(hw.rtl_fm_found)) + ", rtl_power " + yes_no(hw.rtl_power_found) +
         ",\n  rtl_sdr " + yes_no(hw.rtl_sdr_found) + ", direwolf " + yes_no(hw.direwolf_found);
    t += "\nCap (EXT): ";
    t += ::hw::cap_type_name(rt->cap());
    if (hw.cap_forced) t += " (forced in config)";
    if (!hw.cap_detail.empty()) t += "\n  " + hw.cap_detail;
    t += "\n  5V rail: ";
    t += hw.power_rail == 1 ? "on" : hw.power_rail == 0 ? "off" : "unknown";
    t += "\nGPS: ";
    if (!rt->gps_available()) {
        t += "none (on the Cap LoRa-1262)";
    } else {
        t += (g.simulated ? std::string("simulated") : g.device) + " " + platform::gps::gps_state_name(g.state);
        t += ", " + std::to_string(g.sentences) + " NMEA";
        if (!g.error.empty()) t += "\n  " + g.error;
    }
    t += "\nNetwork: ";
    t += hw.net_iface.empty() ? (hw.simulated ? "simulated" : "no default route") : hw.net_iface + " " + hw.net_ip;
    t += "\nTool: ";
    switch (rt->active_tool()) {
        case platform::runtime::Tool::RtlScanner: t += "RTL-SDR scanner (APRS VHF paused)"; break;
        case platform::runtime::Tool::SubGhz: t += "Sub-GHz scanner"; break;
        case platform::runtime::Tool::Adsb: t += "ADS-B receiver (APRS VHF paused)"; break;
        case platform::runtime::Tool::Mesh: t += "LoRa decoder (LoRa-APRS paused)"; break;
        default: t += "none"; break;
    }
    t += "\n\nR detect the cap again   UP/DOWN scroll";
    lv_label_set_text(text_, t.c_str());
}

bool HardwareScreen::handle_key(uint32_t key, bool long_pressed) {
    switch (key) {
        case LV_KEY_UP: lv_obj_scroll_by_bounded(box_, 0, 30, LV_ANIM_ON); return true;
        case LV_KEY_DOWN: lv_obj_scroll_by_bounded(box_, 0, -30, LV_ANIM_ON); return true;
        case 'r':
        case 'R':
            if (long_pressed) return true;
            view_model().reprobe_hardware();
            view_model().notify("Cap detection done");
            refresh();
            return true;
        default: return false;
    }
}

void HardwareScreen::refresh_cb(lv_observer_t* observer, lv_subject_t*) {
    auto* self = static_cast<HardwareScreen*>(lv_observer_get_user_data(observer));
    if (self) self->refresh();
}

} // namespace screen
