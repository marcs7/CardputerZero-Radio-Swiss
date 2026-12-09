/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "adsb_screen.h"

#include "aprs_parse.h"
#include "icao_country.h"
#include "bindings.h"
#include "screen_utils.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

namespace screen {
namespace {

constexpr const char* kSortNames[] = {"distance", "altitude", "recent"};

// Map: polar plot north up, 128 x 128 on the left of the content area.
constexpr double kMapRanges[] = {5, 10, 25, 50, 100, 250, 500};
constexpr int kMapRangeCount = sizeof(kMapRanges) / sizeof(kMapRanges[0]);
constexpr int32_t kPlot = 128;
constexpr int32_t kCx = 64;
constexpr int32_t kCy = 63;
constexpr int32_t kRadius = 60;
constexpr double kPi = 3.14159265358979323846;

// Screen point of a position seen from the map centre, `range_km` at kRadius pixels.
lv_point_precise_t map_point(double clat, double clon, double lat, double lon, double range_km) {
    const double r = std::min(aprs::distance_km(clat, clon, lat, lon) / range_km * kRadius, 2000.0);
    const double a = aprs::bearing_deg(clat, clon, lat, lon) * kPi / 180.0;
    return {static_cast<lv_value_precise_t>(kCx + r * std::sin(a)), static_cast<lv_value_precise_t>(kCy - r * std::cos(a))};
}

bool is_emergency(const ::adsb::Aircraft& a) {
    return (a.has_squawk && ::adsb::is_emergency_squawk(a.squawk)) || a.emergency > 0;
}
const char* kCompass[] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};

double clock_s() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string country_iso(uint32_t icao) {
    const auto* c = ::adsb::icao_country(icao);
    return c && c->iso[0] ? c->iso : "--";
}

std::string age_text(double s) {
    char b[16];
    if (s < 60) std::snprintf(b, sizeof(b), "%.0fs", s);
    else std::snprintf(b, sizeof(b), "%.0fm", s / 60);
    return b;
}

} // namespace

AdsbScreen::AdsbScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : BaseScreen(view_model, assets) {
    init();
    view_model.start_adsb();
}

AdsbScreen::~AdsbScreen() {
    view_model().stop_tool();
}

void AdsbScreen::build_content(lv_obj_t* content) {
    auto& vm = view_model();
    const auto* small = ui::font(assets(), 12);
    const auto* bold = ui::font(assets(), 12, true);
    const auto* tiny_bold = ui::font(assets(), 10, true);
    header_ = ui::label(content, tiny_bold, 6, 1, 308, LV_LABEL_LONG_DOT);
    for (std::size_t i = 0; i < kRows; ++i) {
        auto* row = ui::panel(content, 2, 14 + static_cast<int32_t>(i) * 16, 316, 16);
        lv_obj_set_style_radius(row, 3, 0);
        rows_[i] = row;
        call_[i] = ui::label(row, bold, 4, 1, 74, LV_LABEL_LONG_DOT);
        alt_[i] = ui::label(row, small, 78, 1, 60);
        lv_obj_set_style_text_align(alt_[i], LV_TEXT_ALIGN_RIGHT, 0);
        spd_[i] = ui::label(row, small, 140, 1, 50);
        lv_obj_set_style_text_align(spd_[i], LV_TEXT_ALIGN_RIGHT, 0);
        dist_[i] = ui::label(row, small, 196, 1, 84);
        lv_obj_set_style_text_align(dist_[i], LV_TEXT_ALIGN_RIGHT, 0);
        cc_[i] = ui::label(row, small, 284, 1, 28);
        lv_obj_set_style_text_align(cc_[i], LV_TEXT_ALIGN_RIGHT, 0);
    }
    detail_ = lv_obj_create(content);
    lv_obj_remove_style_all(detail_);
    lv_obj_set_size(detail_, 320, view::kScreenHeight - view::kTitleBarHeight - view::kNavBarHeight);
    lv_obj_set_style_bg_opa(detail_, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(detail_, 6, 0);
    lv_obj_set_style_pad_ver(detail_, 2, 0);
    lv_obj_set_scroll_dir(detail_, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(detail_, LV_SCROLLBAR_MODE_AUTO);
    detail_label_ = lv_label_create(detail_);
    lv_obj_set_width(detail_label_, 300);
    lv_label_set_long_mode(detail_label_, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(detail_label_, small, 0);
    lv_obj_add_flag(detail_, LV_OBJ_FLAG_HIDDEN);
    build_map(content);

    reactive::observe_obj(content, vm.status_version_subject(), refresh_cb, this);
    reactive::observe_obj(content, vm.dark_mode_subject(), refresh_cb, this);
    refresh();
}

std::vector<std::size_t> AdsbScreen::ordered() const {
    std::vector<std::size_t> idx(aircraft_.size());
    for (std::size_t i = 0; i < idx.size(); ++i) idx[i] = i;
    const auto* core = const_cast<AdsbScreen*>(this)->view_model().core();
    const auto me = core ? core->own_position() : igate::OwnPosition{};
    auto dist = [&](const ::adsb::Aircraft& a) {
        return a.has_position && me.valid ? aprs::distance_km(me.latitude, me.longitude, a.lat, a.lon) : 1e9;
    };
    std::sort(idx.begin(), idx.end(), [&](std::size_t x, std::size_t y) {
        const auto& a = aircraft_[x];
        const auto& b = aircraft_[y];
        if (sort_ == 0) return dist(a) < dist(b);
        if (sort_ == 1) return (a.has_altitude ? a.altitude_ft : 99999) < (b.has_altitude ? b.altitude_ft : 99999);
        return a.last_seen_s > b.last_seen_s;
    });
    return idx;
}

void AdsbScreen::refresh() {
    auto& vm = view_model();
    auto* rt = vm.runtime();
    if (!rt) return;
    const auto colors = view::palette(vm.is_dark_mode());
    rt->adsb_snapshot(aircraft_, seen_);
    if (rt->adsb_lookup_enabled()) {
        // Prefetch (rate-limited, cached): the detail view opens with the data already there.
        for (const auto& a : aircraft_) rt->adsb_details(a.icao, a.callsign);
    }
    const auto st = rt->adsb_status();
    char buf[160];
    lv_color_t hc = colors.text;
    using platform::scan::ScanState;
    if (st.state == ScanState::Error) {
        std::snprintf(buf, sizeof(buf), "1090 MHz  %s", st.error.c_str());
        hc = colors.error;
    } else if (st.state == ScanState::Running) {
        if (aircraft_.empty() && !st.simulated && st.level_db != 0) {
            std::snprintf(buf, sizeof(buf), "1090 MHz %s  no aircraft  signal %.0f dBFS", st.backend.c_str(), st.level_db);
        } else {
            std::snprintf(buf, sizeof(buf), "1090 MHz %s  %zu aircraft  %u msg  by %s", st.backend.c_str(),
                          aircraft_.size(), st.messages, kSortNames[sort_]);
        }
        hc = colors.success;
    } else {
        std::snprintf(buf, sizeof(buf), "1090 MHz  starting %s...", st.backend.c_str());
        hc = colors.warning;
    }
    lv_label_set_text(header_, buf);
    lv_obj_set_style_text_color(header_, hc, 0);

    const auto order = ordered();
    int sel = -1;
    for (std::size_t k = 0; k < order.size(); ++k) {
        if (aircraft_[order[k]].icao == selected_) sel = static_cast<int>(k);
    }
    if (sel < 0 && !order.empty()) {
        sel = 0;
        selected_ = aircraft_[order[0]].icao;
    }
    if (sel >= 0) {
        if (static_cast<std::size_t>(sel) < top_) top_ = static_cast<std::size_t>(sel);
        if (static_cast<std::size_t>(sel) >= top_ + kRows) top_ = static_cast<std::size_t>(sel) - kRows + 1;
    }
    if (top_ > order.size()) top_ = 0;
    const auto* core = vm.core();
    const auto me = core ? core->own_position() : igate::OwnPosition{};
    const double now = clock_s();
    for (std::size_t r = 0; r < kRows; ++r) {
        const std::size_t k = top_ + r;
        if (k >= order.size()) {
            if (order.empty() && r == 0) {
                lv_obj_remove_flag(rows_[0], LV_OBJ_FLAG_HIDDEN);
                lv_obj_set_style_bg_opa(rows_[0], LV_OPA_TRANSP, 0);
                lv_label_set_text(call_[0], "");
                lv_label_set_text(alt_[0], "");
                lv_label_set_text(spd_[0], "");
                lv_label_set_text(cc_[0], "");
                lv_obj_set_width(dist_[0], 300);
                lv_obj_set_x(dist_[0], 6);
                lv_obj_set_style_text_align(dist_[0], LV_TEXT_ALIGN_LEFT, 0);
                lv_label_set_text(dist_[0], "No aircraft yet - 1090 MHz antenna on the RTL-SDR");
                lv_obj_set_style_text_color(dist_[0], colors.text_disabled, 0);
                continue;
            }
            lv_obj_add_flag(rows_[r], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_set_width(dist_[r], 84);
        lv_obj_set_x(dist_[r], 196);
        lv_obj_set_style_text_align(dist_[r], LV_TEXT_ALIGN_RIGHT, 0);
        const auto& a = aircraft_[order[k]];
        const bool is_sel = static_cast<int>(k) == sel;
        lv_obj_remove_flag(rows_[r], LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_bg_color(rows_[r], colors.primary, 0);
        lv_obj_set_style_bg_opa(rows_[r], is_sel ? LV_OPA_30 : LV_OPA_TRANSP, 0);
        lv_label_set_text(call_[r], a.callsign.empty() ? ::adsb::icao_hex(a.icao).c_str() : a.callsign.c_str());
        lv_obj_set_style_text_color(call_[r], a.callsign.empty() ? colors.text : colors.primary, 0);
        const bool emergency = (a.has_squawk && ::adsb::is_emergency_squawk(a.squawk)) || a.emergency > 0;
        if (a.has_ground && a.on_ground) std::snprintf(buf, sizeof(buf), "GND");
        else if (a.has_altitude) std::snprintf(buf, sizeof(buf), "%d ft", a.altitude_ft);
        else std::snprintf(buf, sizeof(buf), "-");
        lv_label_set_text(alt_[r], buf);
        if (a.has_velocity) std::snprintf(buf, sizeof(buf), "%.0f kt", a.speed_kt);
        else std::snprintf(buf, sizeof(buf), "-");
        lv_label_set_text(spd_[r], buf);
        if (a.has_position && me.valid) {
            const double km = aprs::distance_km(me.latitude, me.longitude, a.lat, a.lon);
            const double brg = aprs::bearing_deg(me.latitude, me.longitude, a.lat, a.lon);
            std::snprintf(buf, sizeof(buf), "%s %s", ui::distance(km).c_str(),
                          kCompass[static_cast<int>(std::lround(brg / 45.0)) % 8]);
        } else {
            // No own position: the aircraft's 4-character locator instead of a distance.
            std::snprintf(buf, sizeof(buf), "%s", a.has_position ? aprs::maidenhead(a.lat, a.lon).substr(0, 4).c_str() : "-");
        }
        lv_label_set_text(dist_[r], buf);
        lv_label_set_text(cc_[r], country_iso(a.icao).c_str());
        for (auto* l : {alt_[r], spd_[r], dist_[r], cc_[r]}) lv_obj_set_style_text_color(l, emergency ? colors.error : colors.text, 0);
        if (emergency) lv_obj_set_style_text_color(call_[r], colors.error, 0);
    }
    lv_obj_set_style_bg_color(detail_, colors.background, 0);
    lv_obj_set_style_text_color(detail_label_, colors.text, 0);
    if (map_open()) refresh_map();
    else if (!lv_obj_has_flag(detail_, LV_OBJ_FLAG_HIDDEN)) open_detail();
}

void AdsbScreen::open_detail() {
    const auto it = std::find_if(aircraft_.begin(), aircraft_.end(),
                                 [&](const ::adsb::Aircraft& a) { return a.icao == selected_; });
    if (it == aircraft_.end()) return;
    const auto& a = *it;
    auto* rt = view_model().runtime();
    char buf[200];
    std::string t = a.callsign.empty() ? std::string("(no callsign)") : a.callsign;
    t += "   ICAO " + ::adsb::icao_hex(a.icao);
    if (const auto* c = ::adsb::icao_country(a.icao)) t += "   " + std::string(c->name);
    t += "\n";
    if (a.has_squawk || a.emergency > 0) {
        const bool em = (a.has_squawk && ::adsb::is_emergency_squawk(a.squawk)) || a.emergency > 0;
        if (a.has_squawk) {
            std::snprintf(buf, sizeof(buf), "Squawk %04d", a.squawk);
            t += buf;
        }
        if (em) {
            const char* why = a.emergency > 0              ? ::adsb::emergency_name(a.emergency)
                              : a.squawk == 7500           ? "Unlawful interference"
                              : a.squawk == 7600           ? "Radio failure"
                                                           : "Emergency";
            t += std::string(a.has_squawk ? "  " : "") + "EMERGENCY: " + why;
        }
        t += "\n";
    }
    if (const char* cat = ::adsb::category_name(a.type_code, a.category); cat[0]) t += "Category " + std::string(cat) + "\n";
    if (rt && rt->adsb_lookup_enabled()) {
        const auto d = rt->adsb_details(a.icao, a.callsign);
        using platform::adsb::LookupState;
        if (d.aircraft_state == LookupState::Found) {
            const auto& i = d.aircraft;
            t += i.registration + "  " + i.manufacturer + " " + i.type;
            if (!i.icao_type.empty()) t += " (" + i.icao_type + ")";
            t += "\n";
            if (!i.owner.empty()) t += "Operator " + i.owner + (i.owner_country.empty() ? "" : ", " + i.owner_country) + "\n";
        }
        if (d.route_state == LookupState::Found) {
            const auto& r = d.route;
            auto ap = [](const ::adsb::Airport& p) {
                return (p.iata.empty() ? p.icao : p.iata) + (p.city.empty() ? "" : " " + p.city);
            };
            t += "Route " + ap(r.origin) + " > " + ap(r.destination);
            if (a.has_position && ::adsb::route_cross_track_km(r, a.lat, a.lon) > 300) t += " (may be outdated)";
            t += "\n";
            if (!r.airline.empty()) t += "Airline " + r.airline + "\n";
        }
        const bool pending = d.aircraft_state == LookupState::Pending || d.route_state == LookupState::Pending;
        const bool error = d.aircraft_state == LookupState::Error || d.route_state == LookupState::Error;
        if (pending) t += "Looking up registration and route...\n";
        else if (error) t += "Lookup failed: " + rt->adsb_lookup_error() + "\n";
        else if (d.aircraft_state == LookupState::Unknown && d.route_state != LookupState::Found) t += "Not in the adsbdb database\n";
    }
    if (a.has_ground && a.on_ground) {
        t += "On the ground\n";
    } else if (a.has_altitude) {
        std::snprintf(buf, sizeof(buf), "Altitude %d ft (%.0f m)\n", a.altitude_ft, a.altitude_ft * 0.3048);
        t += buf;
    }
    if (a.has_velocity) {
        std::snprintf(buf, sizeof(buf), "Speed %.0f kt (%.0f km/h), track %.0f deg, %+d ft/min\n", a.speed_kt,
                      a.speed_kt * 1.852, a.heading_deg, a.vertical_rate_fpm);
        t += buf;
    }
    if (a.has_position) {
        std::snprintf(buf, sizeof(buf), "Position %.4f %.4f %s\n", a.lat, a.lon, aprs::maidenhead(a.lat, a.lon).c_str());
        t += buf;
        const auto* core = view_model().core();
        const auto me = core ? core->own_position() : igate::OwnPosition{};
        if (me.valid) {
            std::snprintf(buf, sizeof(buf), "%s, bearing %.0f deg\n",
                          ui::distance(aprs::distance_km(me.latitude, me.longitude, a.lat, a.lon)).c_str(),
                          aprs::bearing_deg(me.latitude, me.longitude, a.lat, a.lon));
            t += buf;
        }
    }
    std::snprintf(buf, sizeof(buf), "%u messages, last %s ago\nUP/DOWN scroll  M map  ESC/ENTER close", a.messages,
                  age_text(clock_s() - a.last_seen_s).c_str());
    t += buf;
    const bool was_hidden = lv_obj_has_flag(detail_, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(detail_label_, t.c_str());
    lv_obj_remove_flag(detail_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(detail_);
    if (was_hidden) lv_obj_scroll_to_y(detail_, 0, LV_ANIM_OFF);
}

bool AdsbScreen::handle_key(uint32_t key, bool long_pressed) {
    if (map_open()) {
        switch (key) {
            case LV_KEY_ESC:
            case LV_KEY_BACKSPACE:
            case 'm':
            case 'M':
                if (!long_pressed) close_map();
                return true;
            case LV_KEY_ENTER:
                if (!long_pressed) {
                    close_map();
                    open_detail();
                }
                return true;
            case LV_KEY_UP:
            case LV_KEY_DOWN: {
                int idx = zoom_;
                if (idx < 0) {
                    idx = 0;
                    while (idx < kMapRangeCount - 1 && kMapRanges[idx] < shown_range_km_) ++idx;
                }
                zoom_ = key == LV_KEY_UP ? std::max(0, idx - 1) : std::min(kMapRangeCount - 1, idx + 1);
                refresh_map();
                return true;
            }
            case 'a':
            case 'A':
                zoom_ = -1;
                refresh_map();
                return true;
            case LV_KEY_LEFT:
            case LV_KEY_RIGHT: {
                const auto list = positioned();
                if (list.empty()) return true;
                int pos = -1;
                for (std::size_t k = 0; k < list.size(); ++k) {
                    if (aircraft_[list[k]].icao == selected_) pos = static_cast<int>(k);
                }
                const int n = static_cast<int>(list.size());
                pos = pos < 0 ? 0 : ((pos + (key == LV_KEY_RIGHT ? 1 : -1)) % n + n) % n;
                selected_ = aircraft_[list[static_cast<std::size_t>(pos)]].icao;
                refresh();
                return true;
            }
            default: return true;
        }
    }
    if (!lv_obj_has_flag(detail_, LV_OBJ_FLAG_HIDDEN)) {
        if (key == LV_KEY_ESC || key == LV_KEY_ENTER || key == LV_KEY_BACKSPACE) {
            if (!long_pressed) lv_obj_add_flag(detail_, LV_OBJ_FLAG_HIDDEN);
            return true;
        }
        if ((key == 'm' || key == 'M') && !long_pressed) {
            open_map();
            return true;
        }
        if (key == LV_KEY_UP) { lv_obj_scroll_by_bounded(detail_, 0, 30, LV_ANIM_ON); return true; }
        if (key == LV_KEY_DOWN) { lv_obj_scroll_by_bounded(detail_, 0, -30, LV_ANIM_ON); return true; }
        return true;
    }
    const auto order = ordered();
    int sel = -1;
    for (std::size_t k = 0; k < order.size(); ++k) {
        if (aircraft_[order[k]].icao == selected_) sel = static_cast<int>(k);
    }
    switch (key) {
        case LV_KEY_UP:
            if (sel > 0) selected_ = aircraft_[order[static_cast<std::size_t>(sel - 1)]].icao;
            refresh();
            return true;
        case LV_KEY_DOWN:
            if (sel >= 0 && sel + 1 < static_cast<int>(order.size()))
                selected_ = aircraft_[order[static_cast<std::size_t>(sel + 1)]].icao;
            refresh();
            return true;
        default:
            break;
    }
    if (long_pressed) return false;
    switch (key) {
        case LV_KEY_ENTER: open_detail(); return true;
        case 'm':
        case 'M':
            if (!aircraft_.empty()) open_map();
            return true;
        case 's':
        case 'S':
            sort_ = (sort_ + 1) % 3;
            top_ = 0;
            refresh();
            return true;
        default: return false;
    }
}

// ---------------------------------------------------------------------------
// Map of the selected aircraft
// ---------------------------------------------------------------------------

void AdsbScreen::build_map(lv_obj_t* content) {
    const auto* small = ui::font(assets(), 12);
    const auto* bold = ui::font(assets(), 14, true);
    const auto* tiny = ui::font(assets(), 10);
    map_ = ui::panel(content, 0, 0, 320, view::kScreenHeight - view::kTitleBarHeight - view::kNavBarHeight);
    lv_obj_set_style_bg_opa(map_, LV_OPA_COVER, 0);
    // Everything drawn on the plot is clipped to its 128 x 128 square.
    plot_ = ui::panel(map_, 0, 0, kPlot, kPlot);
    for (std::size_t i = 0; i < kRings; ++i) {
        const int32_t d = static_cast<int32_t>(2 * kRadius * (i + 1) / kRings);
        rings_[i] = ui::panel(plot_, kCx - d / 2, kCy - d / 2, d, d);
        lv_obj_set_style_radius(rings_[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(rings_[i], 1, 0);
    }
    axis_h_ = ui::panel(plot_, kCx - kRadius, kCy, 2 * kRadius, 1);
    axis_v_ = ui::panel(plot_, kCx, kCy - kRadius, 1, 2 * kRadius);
    lv_obj_set_style_bg_opa(axis_h_, LV_OPA_40, 0);
    lv_obj_set_style_bg_opa(axis_v_, LV_OPA_40, 0);
    north_ = ui::label(plot_, tiny, kCx + 3, kCy - kRadius - 1, 12);
    lv_label_set_text(north_, "N");

    auto make_line = [&](int32_t width) {
        auto* l = lv_line_create(plot_);
        lv_obj_set_pos(l, 0, 0);
        lv_obj_set_size(l, kPlot, kPlot);
        lv_obj_set_style_line_width(l, width, 0);
        lv_obj_set_style_line_rounded(l, true, 0);
        lv_obj_add_flag(l, LV_OBJ_FLAG_HIDDEN);
        return l;
    };
    trail_ = make_line(2);
    for (std::size_t i = 0; i < airport_.size(); ++i) {
        airport_[i] = ui::panel(plot_, 0, 0, 5, 5);
        lv_obj_set_style_border_width(airport_[i], 1, 0);
        airport_label_[i] = ui::label(plot_, tiny, 0, 0, 26);
        lv_obj_add_flag(airport_[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(airport_label_[i], LV_OBJ_FLAG_HIDDEN);
    }
    for (auto& d : dots_) {
        d = ui::panel(plot_, 0, 0, 4, 4);
        lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
        lv_obj_add_flag(d, LV_OBJ_FLAG_HIDDEN);
    }
    home_ = ui::panel(plot_, kCx - 3, kCy - 3, 7, 7);
    lv_obj_set_style_bg_opa(home_, LV_OPA_COVER, 0);
    vector_ = make_line(2);
    plane_ = ui::panel(plot_, 0, 0, 9, 9);
    lv_obj_set_style_radius(plane_, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(plane_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(plane_, 2, 0);
    lv_obj_add_flag(plane_, LV_OBJ_FLAG_HIDDEN);

    map_range_ = ui::label(map_, tiny, 134, 1, 182, LV_LABEL_LONG_DOT);
    map_call_ = ui::label(map_, bold, 134, 13, 182, LV_LABEL_LONG_DOT);
    map_info_ = ui::label(map_, small, 134, 31, 182, LV_LABEL_LONG_WRAP);
    lv_obj_set_height(map_info_, 80);
    map_hint_ = ui::label(map_, tiny, 134, 115, 182, LV_LABEL_LONG_DOT);
    lv_label_set_text(map_hint_, "L/R aircraft  U/D zoom  A auto");
    lv_obj_add_flag(map_, LV_OBJ_FLAG_HIDDEN);
}

bool AdsbScreen::map_open() const { return map_ && !lv_obj_has_flag(map_, LV_OBJ_FLAG_HIDDEN); }

void AdsbScreen::open_map() {
    lv_obj_add_flag(detail_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(map_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(map_);
    refresh_map();
}

void AdsbScreen::close_map() { lv_obj_add_flag(map_, LV_OBJ_FLAG_HIDDEN); }

std::vector<std::size_t> AdsbScreen::positioned() const {
    std::vector<std::size_t> out;
    for (std::size_t i : ordered()) {
        if (aircraft_[i].has_position) out.push_back(i);
    }
    return out;
}

double AdsbScreen::map_range_km(double selected_km, double trail_km) const {
    if (zoom_ >= 0) return kMapRanges[zoom_];
    // Auto: the smallest range (min 10 km) that holds the selected aircraft, or its
    // whole trail when the map is centred on the aircraft itself.
    const double need = std::max(selected_km, trail_km) * 1.1;
    for (double r : kMapRanges) {
        if (r >= 10 && r >= need) return r;
    }
    return kMapRanges[kMapRangeCount - 1];
}

void AdsbScreen::refresh_map() {
    auto& vm = view_model();
    auto* rt = vm.runtime();
    const auto colors = view::palette(vm.is_dark_mode());
    lv_obj_set_style_bg_color(map_, colors.background, 0);
    for (auto* r : rings_) lv_obj_set_style_border_color(r, colors.border, 0);
    lv_obj_set_style_bg_color(axis_h_, colors.border, 0);
    lv_obj_set_style_bg_color(axis_v_, colors.border, 0);
    lv_obj_set_style_text_color(north_, colors.primary, 0);
    lv_obj_set_style_bg_color(home_, colors.info, 0);
    lv_obj_set_style_text_color(map_range_, colors.text, 0);
    lv_obj_set_style_text_opa(map_range_, LV_OPA_70, 0);
    lv_obj_set_style_text_color(map_info_, colors.text, 0);
    lv_obj_set_style_text_color(map_hint_, colors.text, 0);
    lv_obj_set_style_text_opa(map_hint_, LV_OPA_50, 0);

    const auto it = std::find_if(aircraft_.begin(), aircraft_.end(),
                                 [&](const ::adsb::Aircraft& a) { return a.icao == selected_; });
    const ::adsb::Aircraft* sel = it == aircraft_.end() ? nullptr : &*it;
    const auto* core = vm.core();
    const auto me = core ? core->own_position() : igate::OwnPosition{};

    auto hide_plot = [&] {
        for (auto* d : dots_) lv_obj_add_flag(d, LV_OBJ_FLAG_HIDDEN);
        for (auto* o : {trail_, vector_, plane_, home_, airport_[0], airport_[1], airport_label_[0], airport_label_[1]})
            lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    };
    lv_label_set_text(map_call_, sel ? (sel->callsign.empty() ? ::adsb::icao_hex(sel->icao).c_str() : sel->callsign.c_str())
                                     : "-");
    lv_obj_set_style_text_color(map_call_, sel && is_emergency(*sel) ? colors.error : colors.primary, 0);
    if (!sel) {
        hide_plot();
        lv_label_set_text(map_range_, "");
        lv_label_set_text(map_info_, "No aircraft selected.");
        return;
    }

    // Centre: our position (fixed or GPS), else the aircraft itself.
    double clat = 0, clon = 0;
    if (me.valid) {
        clat = me.latitude;
        clon = me.longitude;
    } else if (sel->has_position) {
        clat = sel->lat;
        clon = sel->lon;
    } else {
        hide_plot();
        lv_label_set_text(map_range_, "");
        lv_label_set_text(map_info_, "No position decoded yet.\nSet your position in Cfg (8) to see the other aircraft.");
        return;
    }

    const double sel_km = sel->has_position ? aprs::distance_km(clat, clon, sel->lat, sel->lon) : 0;
    double trail_km = 0;
    if (!me.valid) {
        for (const auto& p : sel->trail) trail_km = std::max(trail_km, aprs::distance_km(clat, clon, p.lat, p.lon));
    }
    const double range = map_range_km(sel_km, trail_km);
    shown_range_km_ = range;
    char buf[200];
    std::snprintf(buf, sizeof(buf), "Range %s%s  rings %s", ui::distance(range).c_str(), zoom_ < 0 ? " auto" : "",
                  ui::distance(range / kRings).c_str());
    lv_label_set_text(map_range_, buf);

    if (me.valid) lv_obj_remove_flag(home_, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(home_, LV_OBJ_FLAG_HIDDEN);

    // Other aircraft
    std::size_t k = 0;
    for (std::size_t i : positioned()) {
        const auto& a = aircraft_[i];
        if (a.icao == sel->icao || k >= kMapDots) continue;
        const auto p = map_point(clat, clon, a.lat, a.lon, range);
        auto* d = dots_[k++];
        lv_obj_set_pos(d, static_cast<int32_t>(p.x) - 2, static_cast<int32_t>(p.y) - 2);
        lv_obj_set_style_bg_color(d, is_emergency(a) ? colors.error : colors.text, 0);
        lv_obj_set_style_bg_opa(d, is_emergency(a) ? LV_OPA_COVER : LV_OPA_60, 0);
        lv_obj_remove_flag(d, LV_OBJ_FLAG_HIDDEN);
    }
    for (; k < kMapDots; ++k) lv_obj_add_flag(dots_[k], LV_OBJ_FLAG_HIDDEN);

    // Route airports: inside the range at their place, otherwise hollow on the edge towards them.
    ::adsb::RouteInfo route;
    bool have_route = false;
    std::string reg_type;
    if (rt && rt->adsb_lookup_enabled()) {
        const auto d = rt->adsb_details(sel->icao, sel->callsign);
        using platform::adsb::LookupState;
        if (d.route_state == LookupState::Found) {
            route = d.route;
            have_route = true;
        }
        if (d.aircraft_state == LookupState::Found) {
            reg_type = d.aircraft.registration;
            const std::string type = d.aircraft.icao_type.empty() ? d.aircraft.type : d.aircraft.icao_type;
            if (!type.empty()) reg_type += (reg_type.empty() ? "" : "  ") + type;
        }
    }
    const ::adsb::Airport* ports[2] = {&route.origin, &route.destination};
    for (std::size_t i = 0; i < 2; ++i) {
        const auto& ap = *ports[i];
        if (!have_route || (ap.lat == 0 && ap.lon == 0)) {
            lv_obj_add_flag(airport_[i], LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(airport_label_[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        const double km = aprs::distance_km(clat, clon, ap.lat, ap.lon);
        const bool inside = km <= range;
        auto p = map_point(clat, clon, ap.lat, ap.lon, range);
        if (!inside) {
            const double a = aprs::bearing_deg(clat, clon, ap.lat, ap.lon) * kPi / 180.0;
            p = {static_cast<lv_value_precise_t>(kCx + (kRadius - 3) * std::sin(a)),
                 static_cast<lv_value_precise_t>(kCy - (kRadius - 3) * std::cos(a))};
        }
        const lv_color_t c = i == 0 ? colors.text : colors.warning;
        lv_obj_set_pos(airport_[i], static_cast<int32_t>(p.x) - 2, static_cast<int32_t>(p.y) - 2);
        lv_obj_set_style_border_color(airport_[i], c, 0);
        lv_obj_set_style_bg_color(airport_[i], c, 0);
        lv_obj_set_style_bg_opa(airport_[i], inside ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_remove_flag(airport_[i], LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(airport_label_[i], (ap.iata.empty() ? ap.icao : ap.iata).c_str());
        const int32_t lx = std::clamp(static_cast<int32_t>(p.x) + (p.x > kCx ? -28 : 5), 0, kPlot - 26);
        int32_t ly = std::clamp(static_cast<int32_t>(p.y) - 6, 0, kPlot - 12);
        if (ly < 12 && lx > kCx - 30 && lx < kCx + 16) ly = 12;  // keep clear of the "N"
        lv_obj_set_pos(airport_label_[i], lx, ly);
        lv_obj_set_style_text_color(airport_label_[i], c, 0);
        lv_obj_remove_flag(airport_label_[i], LV_OBJ_FLAG_HIDDEN);
    }

    // Selected aircraft: trail, heading vector, marker.
    if (sel->has_position) {
        std::size_t n = 0;
        for (const auto& p : sel->trail) trail_pts_[n++] = map_point(clat, clon, p.lat, p.lon, range);
        trail_pts_[n++] = map_point(clat, clon, sel->lat, sel->lon, range);
        if (n >= 2) {
            lv_line_set_points(trail_, trail_pts_.data(), static_cast<uint32_t>(n));
            lv_obj_set_style_line_color(trail_, colors.primary, 0);
            lv_obj_set_style_line_opa(trail_, LV_OPA_50, 0);
            lv_obj_remove_flag(trail_, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(trail_, LV_OBJ_FLAG_HIDDEN);
        }
        const auto here = trail_pts_[n - 1];
        if (sel->has_velocity && !(sel->has_ground && sel->on_ground)) {
            const double h = sel->heading_deg * kPi / 180.0;
            vector_pts_[0] = here;
            vector_pts_[1] = {static_cast<lv_value_precise_t>(here.x + 16 * std::sin(h)),
                              static_cast<lv_value_precise_t>(here.y - 16 * std::cos(h))};
            lv_line_set_points(vector_, vector_pts_.data(), 2);
            lv_obj_set_style_line_color(vector_, is_emergency(*sel) ? colors.error : colors.primary, 0);
            lv_obj_remove_flag(vector_, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(vector_, LV_OBJ_FLAG_HIDDEN);
        }
        lv_obj_set_pos(plane_, static_cast<int32_t>(here.x) - 4, static_cast<int32_t>(here.y) - 4);
        lv_obj_set_style_bg_color(plane_, is_emergency(*sel) ? colors.error : colors.primary, 0);
        lv_obj_set_style_border_color(plane_, colors.text, 0);
        lv_obj_remove_flag(plane_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(vector_);
        lv_obj_move_foreground(plane_);
    } else {
        for (auto* o : {trail_, vector_, plane_}) lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    }

    // Side panel
    std::string t;
    if (!reg_type.empty()) t += reg_type + "\n";
    if (sel->has_ground && sel->on_ground) t += "On the ground";
    else if (sel->has_altitude) t += std::to_string(sel->altitude_ft) + " ft";
    if (sel->has_velocity) {
        std::snprintf(buf, sizeof(buf), "%s%.0f kt  trk %.0f", t.empty() || t.back() == '\n' ? "" : "  ", sel->speed_kt,
                      sel->heading_deg);
        t += buf;
    }
    if (!t.empty() && t.back() != '\n') t += "\n";
    if (!sel->has_position) {
        t += "No position yet\n";
    } else if (me.valid) {
        const double brg = aprs::bearing_deg(clat, clon, sel->lat, sel->lon);
        std::snprintf(buf, sizeof(buf), "%s %s  %s\n", ui::distance(sel_km).c_str(), aprs::compass_point(brg),
                      aprs::maidenhead(sel->lat, sel->lon).substr(0, 6).c_str());
        t += buf;
    } else {
        t += aprs::maidenhead(sel->lat, sel->lon).substr(0, 6) + "\n";
    }
    if (have_route) {
        auto code = [](const ::adsb::Airport& p) { return p.iata.empty() ? p.icao : p.iata; };
        t += code(route.origin) + " > " + code(route.destination) + "\n";
    }
    if (is_emergency(*sel)) t += "EMERGENCY\n";
    if (!me.valid) t += "Centred on the aircraft\n";
    else if (sel->has_position && sel_km > range) t += "Off the map: zoom out\n";
    if (!t.empty() && t.back() == '\n') t.pop_back();
    lv_label_set_text(map_info_, t.c_str());
}

void AdsbScreen::refresh_cb(lv_observer_t* observer, lv_subject_t*) {
    auto* self = static_cast<AdsbScreen*>(lv_observer_get_user_data(observer));
    if (self) self->refresh();
}

} // namespace screen
