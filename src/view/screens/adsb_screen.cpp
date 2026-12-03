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
    if (!lv_obj_has_flag(detail_, LV_OBJ_FLAG_HIDDEN)) open_detail();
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
    std::snprintf(buf, sizeof(buf), "%u messages, last %s ago\nUP/DOWN scroll  ESC/ENTER close", a.messages,
                  age_text(clock_s() - a.last_seen_s).c_str());
    t += buf;
    const bool was_hidden = lv_obj_has_flag(detail_, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(detail_label_, t.c_str());
    lv_obj_remove_flag(detail_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(detail_);
    if (was_hidden) lv_obj_scroll_to_y(detail_, 0, LV_ANIM_OFF);
}

bool AdsbScreen::handle_key(uint32_t key, bool long_pressed) {
    if (!lv_obj_has_flag(detail_, LV_OBJ_FLAG_HIDDEN)) {
        if (key == LV_KEY_ESC || key == LV_KEY_ENTER || key == LV_KEY_BACKSPACE) {
            if (!long_pressed) lv_obj_add_flag(detail_, LV_OBJ_FLAG_HIDDEN);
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
        case 's':
        case 'S':
            sort_ = (sort_ + 1) % 3;
            top_ = 0;
            refresh();
            return true;
        default: return false;
    }
}

void AdsbScreen::refresh_cb(lv_observer_t* observer, lv_subject_t*) {
    auto* self = static_cast<AdsbScreen*>(lv_observer_get_user_data(observer));
    if (self) self->refresh();
}

} // namespace screen
