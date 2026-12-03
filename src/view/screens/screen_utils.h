/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Small helpers shared by the iGate screens (fonts, labels, formatting).
 */

#pragma once

#include "asset_manager.h"
#include "igate_core.h"
#include "theme.h"

#include "lvgl.h"

#include <chrono>
#include <string>

namespace screen::ui {

const lv_font_t* font(app::AssetManager& assets, uint32_t size, bool bold = false);

lv_obj_t* label(lv_obj_t* parent, const lv_font_t* font, int32_t x, int32_t y, int32_t w,
                lv_label_long_mode_t mode = LV_LABEL_LONG_CLIP);

lv_obj_t* panel(lv_obj_t* parent, int32_t x, int32_t y, int32_t w, int32_t h);

std::string time_hms(std::chrono::system_clock::time_point time);
std::string age(std::chrono::system_clock::time_point time);  // "12s", "5m", "2h"
std::string duration(int seconds);                             // "4:05", "1h12m"
std::string distance(double km);                               // "850 m", "12.4 km", "312 km"
std::string mhz(uint32_t hz);                                  // "144.800"
const char* origin_short(igate::Origin origin);                // "V", "L", "I", "TX"
lv_color_t origin_color(igate::Origin origin, const view::ThemePalette& colors);

} // namespace screen::ui
