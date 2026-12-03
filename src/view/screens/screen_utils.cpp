/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "screen_utils.h"

#include <cstdio>
#include <ctime>

namespace screen::ui {

const lv_font_t* font(app::AssetManager& assets, uint32_t size, bool bold) {
    const auto* f = assets.load_standard_font(
        size, bold ? app::StandardFontWeight::Bold : app::StandardFontWeight::Regular);
    if (f) {
        return f;
    }
    if (size <= 10) return &lv_font_montserrat_10;
    if (size <= 12) return &lv_font_montserrat_12;
    if (size <= 14) return &lv_font_montserrat_14;
    return &lv_font_montserrat_16;
}

lv_obj_t* label(lv_obj_t* parent, const lv_font_t* font, int32_t x, int32_t y, int32_t w,
                lv_label_long_mode_t mode) {
    auto* l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_label_set_long_mode(l, mode);
    lv_obj_set_width(l, w);
    // Single-line modes need a fixed height, otherwise LVGL wraps before truncating.
    if (mode == LV_LABEL_LONG_DOT || mode == LV_LABEL_LONG_CLIP) {
        lv_obj_set_height(l, lv_font_get_line_height(font));
    }
    lv_obj_set_pos(l, x, y);
    lv_label_set_text(l, "");
    return l;
}

lv_obj_t* panel(lv_obj_t* parent, int32_t x, int32_t y, int32_t w, int32_t h) {
    auto* p = lv_obj_create(parent);
    lv_obj_remove_style_all(p);
    lv_obj_set_pos(p, x, y);
    lv_obj_set_size(p, w, h);
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    return p;
}

std::string time_hms(std::chrono::system_clock::time_point time) {
    const std::time_t t = std::chrono::system_clock::to_time_t(time);
    std::tm tm{};
    localtime_r(&t, &tm);
    char buf[12];
    std::strftime(buf, sizeof(buf), "%H:%M:%S", &tm);
    return buf;
}

std::string age(std::chrono::system_clock::time_point time) {
    const auto s = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now() - time).count();
    char buf[16];
    if (s < 60) std::snprintf(buf, sizeof(buf), "%llds", static_cast<long long>(s < 0 ? 0 : s));
    else if (s < 3600) std::snprintf(buf, sizeof(buf), "%lldm", static_cast<long long>(s / 60));
    else if (s < 86400) std::snprintf(buf, sizeof(buf), "%lldh", static_cast<long long>(s / 3600));
    else std::snprintf(buf, sizeof(buf), "%lldd", static_cast<long long>(s / 86400));
    return buf;
}

std::string duration(int seconds) {
    char buf[16];
    if (seconds < 0) seconds = 0;
    if (seconds < 3600) std::snprintf(buf, sizeof(buf), "%d:%02d", seconds / 60, seconds % 60);
    else std::snprintf(buf, sizeof(buf), "%dh%02dm", seconds / 3600, (seconds % 3600) / 60);
    return buf;
}

std::string distance(double km) {
    char buf[24];
    if (km < 0) return "-";
    if (km < 1.0) std::snprintf(buf, sizeof(buf), "%.0f m", km * 1000.0);
    else if (km < 100.0) std::snprintf(buf, sizeof(buf), "%.1f km", km);
    else std::snprintf(buf, sizeof(buf), "%.0f km", km);
    return buf;
}

std::string mhz(uint32_t hz) {
    char buf[24];
    if (hz % 1000 != 0) std::snprintf(buf, sizeof(buf), "%u.%04u", hz / 1000000, (hz % 1000000) / 100);
    else std::snprintf(buf, sizeof(buf), "%u.%03u", hz / 1000000, (hz % 1000000) / 1000);
    return buf;
}

const char* origin_short(igate::Origin origin) {
    switch (origin) {
        case igate::Origin::Vhf: return "VHF";
        case igate::Origin::Lora: return "LoRa";
        case igate::Origin::AprsIs: return "NET";
        case igate::Origin::LocalIs: return "TX";
        case igate::Origin::LocalLora: return "TX";
    }
    return "?";
}

lv_color_t origin_color(igate::Origin origin, const view::ThemePalette& colors) {
    switch (origin) {
        case igate::Origin::Vhf: return colors.success;
        case igate::Origin::Lora: return colors.info;
        case igate::Origin::AprsIs: return colors.text_disabled;
        default: return colors.warning;
    }
}

} // namespace screen::ui
