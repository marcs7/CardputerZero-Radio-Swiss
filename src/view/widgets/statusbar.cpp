/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "statusbar.h"

#include "asset_manager.h"
#include "bindings.h"
#include "device_status.h"
#include "theme.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>

namespace view::widgets {
namespace {

// Only touch the label when the text changes: every set_text invalidates the area.
void set_text_if_changed(lv_obj_t* label, const char* text) {
    const char* cur = lv_label_get_text(label);
    if (!cur || std::strcmp(cur, text) != 0) lv_label_set_text(label, text);
}

enum class Tone { Off, Busy, Ok, Bad, Info };

lv_color_t tone_color(Tone t, const ThemePalette& c) {
    switch (t) {
        case Tone::Ok: return c.success;
        case Tone::Busy: return c.warning;
        case Tone::Bad: return c.error;
        case Tone::Info: return c.info;
        default: return c.text_disabled;
    }
}

const lv_font_t* pick(app::AssetManager& assets, uint32_t size, bool bold) {
    const auto* f = assets.load_standard_font(size, bold ? app::StandardFontWeight::Bold : app::StandardFontWeight::Regular);
    if (f) return f;
    return size <= 10 ? &lv_font_montserrat_10 : (size <= 12 ? &lv_font_montserrat_12 : &lv_font_montserrat_14);
}

} // namespace

StatusBar::StatusBar(lv_obj_t* parent, viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : BaseWidgets(parent), view_model_(view_model), assets_(assets) {}

StatusBar::~StatusBar() {
    if (clock_timer_) {
        lv_timer_delete(clock_timer_);
        clock_timer_ = nullptr;
    }
}

void StatusBar::build() {
    if (core_obj_) {
        return;
    }
    core_obj_ = lv_obj_create(parent_);
    lv_obj_remove_style_all(core_obj_);
    lv_obj_set_size(core_obj_, kScreenWidth, kTitleBarHeight);
    lv_obj_align(core_obj_, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_clear_flag(core_obj_, LV_OBJ_FLAG_SCROLLABLE);
    reactive::bind_theme(core_obj_, view_model_.dark_mode_subject(), reactive::ThemeRole::Bar);

    const auto* title_font = pick(assets_, 13, true);
    const auto* chip_font = pick(assets_, 10, true);
    const auto* small = pick(assets_, 11, false);

    title_ = lv_label_create(core_obj_);
    lv_label_bind_text(title_, view_model_.title_subject(), nullptr);
    lv_label_set_long_mode(title_, LV_LABEL_LONG_DOT);
    lv_obj_set_size(title_, 108, lv_font_get_line_height(title_font));
    lv_obj_set_style_text_font(title_, title_font, 0);
    lv_obj_align(title_, LV_ALIGN_LEFT_MID, 5, 0);

    static constexpr int32_t kChipW[kChips] = {26, 32, 25, 25};
    int32_t x = 116;
    for (std::size_t i = 0; i < kChips; ++i) {
        auto* chip = lv_label_create(core_obj_);
        lv_obj_set_style_text_font(chip, chip_font, 0);
        lv_obj_set_style_text_align(chip, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_radius(chip, 3, 0);
        lv_obj_set_style_bg_opa(chip, LV_OPA_COVER, 0);
        lv_obj_set_size(chip, kChipW[i], 13);
        lv_obj_set_style_pad_top(chip, 0, 0);
        lv_obj_align(chip, LV_ALIGN_LEFT_MID, x, 0);
        x += kChipW[i] + 2;
        chips_[i] = chip;
    }
    battery_ = lv_label_create(core_obj_);
    lv_obj_set_style_text_font(battery_, small, 0);
    lv_obj_set_size(battery_, 40, lv_font_get_line_height(small));
    lv_obj_set_style_text_align(battery_, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_align(battery_, LV_ALIGN_RIGHT_MID, -42, 0);
    clock_ = lv_label_create(core_obj_);
    lv_obj_set_style_text_font(clock_, small, 0);
    // Wide enough for "00:00" (zeros are the widest digits); clipped, never wrapped.
    lv_label_set_long_mode(clock_, LV_LABEL_LONG_CLIP);
    lv_obj_set_size(clock_, 38, lv_font_get_line_height(small));
    lv_obj_set_style_text_align(clock_, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_align(clock_, LV_ALIGN_RIGHT_MID, -2, 0);

    reactive::observe_obj(core_obj_, view_model_.status_version_subject(), refresh_cb, this);
    reactive::observe_obj(core_obj_, view_model_.dark_mode_subject(), refresh_cb, this);
    clock_timer_ = lv_timer_create(clock_timer_cb, 5000, this);
    refresh_device();
    refresh();
}

void StatusBar::refresh() {
    const auto colors = palette(view_model_.is_dark_mode());
    lv_obj_set_style_text_color(title_, colors.text, 0);
    lv_obj_set_style_text_color(battery_, colors.text, 0);
    lv_obj_set_style_text_color(clock_, colors.text, 0);

    const char* text[kChips] = {"SDR", "CAP", "GPS", "NET"};
    Tone tone[kChips] = {Tone::Off, Tone::Off, Tone::Off, Tone::Off};
    auto* rt = view_model_.runtime();
    if (rt) {
        const auto& s = rt->settings();
        const auto hw = rt->hw_status();
        // SDR: APRS receiver or scanner on the RTL-SDR.
        if (rt->active_tool() == platform::runtime::Tool::Adsb) {
            text[0] = "ADS";
            tone[0] = rt->adsb_status().state == platform::scan::ScanState::Error ? Tone::Bad : Tone::Info;
        } else if (rt->active_tool() == platform::runtime::Tool::RtlScanner) {
            text[0] = "SCN";
            tone[0] = rt->tool_status().state == platform::scan::ScanState::Error ? Tone::Bad : Tone::Info;
        } else if (s.vhf_enabled) {
            using platform::vhf::VhfState;
            const auto v = rt->vhf_status();
            tone[0] = v.state == VhfState::Running ? Tone::Ok
                      : v.state == VhfState::Error ? Tone::Bad
                                                   : Tone::Busy;
        } else if (hw.rtlsdr_present) {
            tone[0] = Tone::Off;
        }
        // Cap
        switch (rt->cap()) {
            case ::hw::CapType::Lora1262: {
                text[1] = "LoRa";
                if (rt->active_tool() == platform::runtime::Tool::Mesh) {
                    text[1] = "DEC";
                    tone[1] = Tone::Info;
                    break;
                }
                using platform::radio::LoraState;
                const auto l = rt->lora_status();
                tone[1] = !s.lora_enabled                      ? Tone::Off
                          : l.state == LoraState::Listening    ? Tone::Ok
                          : l.state == LoraState::Transmitting ? Tone::Busy
                          : l.state == LoraState::Error        ? Tone::Bad
                                                               : Tone::Busy;
                break;
            }
            case ::hw::CapType::Cc1101:
                text[1] = "CC";
                tone[1] = rt->active_tool() == platform::runtime::Tool::SubGhz ? Tone::Ok : Tone::Info;
                break;
            default:
                text[1] = "CAP";
                break;
        }
        // GPS
        using platform::gps::GpsState;
        const auto g = rt->gps_status();
        tone[2] = g.state == GpsState::Fixed       ? Tone::Ok
                  : g.state == GpsState::Searching ? Tone::Busy
                  : g.state == GpsState::Error     ? Tone::Bad
                  : g.state == GpsState::Opening   ? Tone::Busy
                                                   : Tone::Off;
        // NET: APRS-IS login.
        using platform::net::IsState;
        const auto n = rt->is_status();
        if (s.aprsis_enabled && igate::callsign_configured(s)) {
            tone[3] = n.state == IsState::Connected ? (n.verified ? Tone::Ok : Tone::Busy)
                      : n.state == IsState::Error   ? Tone::Bad
                                                    : Tone::Busy;
        }
        if (hw.net_iface.empty() && !hw.simulated) {
            tone[3] = s.aprsis_enabled ? Tone::Bad : Tone::Off;
        }
    }
    for (std::size_t i = 0; i < kChips; ++i) {
        set_text_if_changed(chips_[i], text[i]);
        const bool off = tone[i] == Tone::Off;
        lv_obj_set_style_bg_color(chips_[i], off ? colors.bar : tone_color(tone[i], colors), 0);
        lv_obj_set_style_bg_opa(chips_[i], off ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(chips_[i], off ? 1 : 0, 0);
        lv_obj_set_style_border_color(chips_[i], colors.text_disabled, 0);
        lv_obj_set_style_text_color(chips_[i], off ? colors.text_disabled : colors.background, 0);
    }
    if (++ticks_ % 20 == 0) {  // ~5 s
        refresh_device();
    }
}

void StatusBar::refresh_device() {
    const std::time_t now = std::time(nullptr);
    std::tm tm{};
    localtime_r(&now, &tm);
    char buf[8];
    std::strftime(buf, sizeof(buf), "%H:%M", &tm);
    set_text_if_changed(clock_, buf);
    const auto st = platform::read_device_status();
    if (st.battery_present) {
        std::snprintf(buf, sizeof(buf), "%s%d%%", st.battery_charging ? "+" : "", std::clamp(st.battery_percent, 0, 100));
        set_text_if_changed(battery_, buf);
    } else {
        set_text_if_changed(battery_, "");
    }
}

void StatusBar::refresh_cb(lv_observer_t* observer, lv_subject_t*) {
    auto* self = static_cast<StatusBar*>(lv_observer_get_user_data(observer));
    if (self) self->refresh();
}

void StatusBar::clock_timer_cb(lv_timer_t* timer) {
    auto* self = static_cast<StatusBar*>(lv_timer_get_user_data(timer));
    if (self) self->refresh_device();
}

} // namespace view::widgets
