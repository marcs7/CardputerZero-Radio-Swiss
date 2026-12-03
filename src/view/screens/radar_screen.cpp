/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "radar_screen.h"

#include "bindings.h"
#include "screen_utils.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace screen {
namespace {

constexpr double kRanges[] = {2, 5, 10, 25, 50, 100, 250, 500};
constexpr int kRangeCount = sizeof(kRanges) / sizeof(kRanges[0]);
constexpr int32_t kCx = 64;
constexpr int32_t kCy = 63;
constexpr int32_t kRadius = 60;
constexpr double kPi = 3.14159265358979323846;

lv_obj_t* circle(lv_obj_t* parent, int32_t diameter) {
    auto* o = ui::panel(parent, kCx - diameter / 2, kCy - diameter / 2, diameter, diameter);
    lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
    return o;
}

} // namespace

RadarScreen::RadarScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : BaseScreen(view_model, assets) {
    init();
}

void RadarScreen::build_content(lv_obj_t* content) {
    auto& vm = view_model();
    const auto* small = ui::font(assets(), 12);
    const auto* bold = ui::font(assets(), 14, true);
    const auto* tiny = ui::font(assets(), 10);

    for (std::size_t i = 0; i < kRings; ++i) {
        const int32_t d = static_cast<int32_t>(2 * kRadius * (i + 1) / kRings);
        rings_[i] = circle(content, d);
        lv_obj_set_style_border_width(rings_[i], 1, 0);
        lv_obj_set_style_bg_opa(rings_[i], LV_OPA_TRANSP, 0);
    }
    axis_h_ = ui::panel(content, kCx - kRadius, kCy, 2 * kRadius, 1);
    axis_v_ = ui::panel(content, kCx, kCy - kRadius, 1, 2 * kRadius);
    lv_obj_set_style_bg_opa(axis_h_, LV_OPA_40, 0);
    lv_obj_set_style_bg_opa(axis_v_, LV_OPA_40, 0);
    north_label_ = ui::label(content, tiny, kCx + 3, kCy - kRadius - 1, 12);
    lv_label_set_text(north_label_, "N");
    center_dot_ = ui::panel(content, kCx - 2, kCy - 2, 5, 5);
    lv_obj_set_style_radius(center_dot_, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(center_dot_, LV_OPA_COVER, 0);
    for (auto& d : dots_) {
        d = ui::panel(content, 0, 0, 5, 5);
        lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
        lv_obj_add_flag(d, LV_OBJ_FLAG_HIDDEN);
    }
    range_label_ = ui::label(content, tiny, 122, 1, 194, LV_LABEL_LONG_DOT);
    call_label_ = ui::label(content, bold, 122, 16, 194, LV_LABEL_LONG_DOT);
    info_label_ = ui::label(content, small, 122, 34, 194, LV_LABEL_LONG_WRAP);
    lv_obj_set_height(info_label_, 58);
    hint_label_ = ui::label(content, tiny, 122, 95, 194, LV_LABEL_LONG_DOT);
    lv_label_set_text(hint_label_, "LEFT/RIGHT select   UP/DOWN zoom");

    reactive::observe_obj(content, vm.stations_version_subject(), refresh_cb, this);
    reactive::observe_obj(content, vm.status_version_subject(), refresh_cb, this);
    reactive::observe_obj(content, vm.dark_mode_subject(), refresh_cb, this);
    refresh();
}

double RadarScreen::range_km() const {
    if (zoom_ >= 0) {
        return kRanges[zoom_];
    }
    // Auto: smallest range holding the farthest RF station (NET-only stations ignored), min 10 km.
    const auto* core = const_cast<RadarScreen*>(this)->view_model().core();
    double far = 0;
    if (core) {
        for (const auto& s : core->stations()) {
            if (s.has_position && s.distance_km >= 0 && (s.heard_vhf || s.heard_lora)) {
                far = std::max(far, s.distance_km);
            }
        }
    }
    for (double r : kRanges) {
        if (r >= 10 && far <= r) return r;
    }
    return kRanges[kRangeCount - 1];
}

std::vector<std::size_t> RadarScreen::plotted(double range) const {
    std::vector<std::size_t> out;
    const auto* core = const_cast<RadarScreen*>(this)->view_model().core();
    if (!core) return out;
    const auto& st = core->stations();
    for (std::size_t i = 0; i < st.size() && out.size() < kDots; ++i) {
        if (st[i].has_position && st[i].distance_km >= 0 && st[i].distance_km <= range) {
            out.push_back(i);
        }
    }
    // Stable order by bearing, so LEFT/RIGHT sweep around the compass.
    std::stable_sort(out.begin(), out.end(), [&](std::size_t a, std::size_t b) { return st[a].bearing < st[b].bearing; });
    return out;
}

void RadarScreen::refresh() {
    auto& vm = view_model();
    const auto colors = view::palette(vm.is_dark_mode());
    for (auto* r : rings_) lv_obj_set_style_border_color(r, colors.border, 0);
    lv_obj_set_style_bg_color(axis_h_, colors.border, 0);
    lv_obj_set_style_bg_color(axis_v_, colors.border, 0);
    lv_obj_set_style_text_color(north_label_, colors.primary, 0);
    lv_obj_set_style_bg_color(center_dot_, colors.primary, 0);
    lv_obj_set_style_text_color(range_label_, colors.text, 0);
    lv_obj_set_style_text_opa(range_label_, LV_OPA_70, 0);
    lv_obj_set_style_text_color(call_label_, colors.primary, 0);
    lv_obj_set_style_text_color(info_label_, colors.text, 0);
    lv_obj_set_style_text_color(hint_label_, colors.text, 0);
    lv_obj_set_style_text_opa(hint_label_, LV_OPA_50, 0);

    const auto* core = vm.core();
    if (!core || !core->own_position().valid) {
        for (auto* d : dots_) lv_obj_add_flag(d, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(range_label_, "");
        lv_label_set_text(call_label_, "No position");
        lv_label_set_text(info_label_, "Set a fixed position in Cfg (8) or select GPS in Beacon to see stations around you.");
        return;
    }
    const double range = range_km();
    const auto list = plotted(range);
    const auto& st = core->stations();
    auto sel_it = std::find_if(list.begin(), list.end(), [&](std::size_t i) { return st[i].name == selected_; });
    if (sel_it == list.end() && !list.empty()) {
        // Default: the most recently heard station in range.
        std::size_t best = list.front();
        for (std::size_t i : list) {
            if (i < best) best = i;
        }
        selected_ = st[best].name;
    }

    char buf[160];
    std::snprintf(buf, sizeof(buf), "Range %s%s  rings %s   %u in view", ui::distance(range).c_str(),
                  zoom_ < 0 ? " auto" : "", ui::distance(range / kRings).c_str(), static_cast<unsigned>(list.size()));
    lv_label_set_text(range_label_, buf);

    for (std::size_t k = 0; k < kDots; ++k) {
        auto* d = dots_[k];
        if (k >= list.size()) {
            lv_obj_add_flag(d, LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        const auto& station = st[list[k]];
        const double r = station.distance_km / range * kRadius;
        const double a = station.bearing * kPi / 180.0;
        const int32_t x = kCx + static_cast<int32_t>(std::lround(r * std::sin(a)));
        const int32_t y = kCy - static_cast<int32_t>(std::lround(r * std::cos(a)));
        const bool selected = station.name == selected_;
        const int32_t size = selected ? 9 : 5;
        lv_obj_set_size(d, size, size);
        lv_obj_set_pos(d, x - size / 2, y - size / 2);
        lv_obj_set_style_bg_color(d, ui::origin_color(station.origin, colors), 0);
        lv_obj_set_style_border_width(d, selected ? 2 : 0, 0);
        lv_obj_set_style_border_color(d, colors.text, 0);
        lv_obj_remove_flag(d, LV_OBJ_FLAG_HIDDEN);
        if (selected) lv_obj_move_foreground(d);
    }

    auto it = std::find_if(st.begin(), st.end(), [&](const igate::Station& x) { return x.name == selected_; });
    if (list.empty() || it == st.end()) {
        lv_label_set_text(call_label_, "-");
        lv_label_set_text(info_label_, "No stations with a position in range yet.");
        return;
    }
    lv_label_set_text(call_label_, it->name.c_str());
    lv_obj_set_style_text_color(call_label_, ui::origin_color(it->origin, colors), 0);
    std::string via;
    if (it->heard_vhf) via += "VHF ";
    if (it->heard_lora) via += "LoRa ";
    if (it->heard_is) via += "NET";
    const char* sym = aprs::symbol_name(it->symbol_table, it->symbol_code);
    std::snprintf(buf, sizeof(buf), "%s  %.0f %s\n%s ago  %s\n%s", ui::distance(it->distance_km).c_str(),
                  it->bearing, aprs::compass_point(it->bearing), ui::age(it->last_heard).c_str(), via.c_str(),
                  sym[0] ? sym : aprs::printable(it->comment).substr(0, 28).c_str());
    lv_label_set_text(info_label_, buf);
}

bool RadarScreen::handle_key(uint32_t key, bool long_pressed) {
    if (long_pressed) return false;
    switch (key) {
        case LV_KEY_UP: {
            // Zoom in (smaller range)
            int idx = zoom_;
            if (idx < 0) {
                const double r = range_km();
                idx = 0;
                while (idx < kRangeCount - 1 && kRanges[idx] < r) ++idx;
            }
            zoom_ = std::max(0, idx - 1);
            refresh();
            return true;
        }
        case LV_KEY_DOWN: {
            int idx = zoom_;
            if (idx < 0) {
                const double r = range_km();
                idx = 0;
                while (idx < kRangeCount - 1 && kRanges[idx] < r) ++idx;
            }
            zoom_ = std::min(kRangeCount - 1, idx + 1);
            refresh();
            return true;
        }
        case 'a':
        case 'A':
            zoom_ = -1;
            refresh();
            return true;
        case LV_KEY_LEFT:
        case LV_KEY_RIGHT: {
            const auto* core = view_model().core();
            if (!core) return true;
            const auto list = plotted(range_km());
            if (list.empty()) return true;
            const auto& st = core->stations();
            int pos = 0;
            for (std::size_t k = 0; k < list.size(); ++k) {
                if (st[list[k]].name == selected_) pos = static_cast<int>(k);
            }
            const int n = static_cast<int>(list.size());
            pos = ((pos + (key == LV_KEY_RIGHT ? 1 : -1)) % n + n) % n;
            selected_ = st[list[static_cast<std::size_t>(pos)]].name;
            refresh();
            return true;
        }
        default:
            return false;
    }
}

void RadarScreen::refresh_cb(lv_observer_t* observer, lv_subject_t*) {
    auto* self = static_cast<RadarScreen*>(lv_observer_get_user_data(observer));
    if (self) {
        self->refresh();
    }
}

} // namespace screen
