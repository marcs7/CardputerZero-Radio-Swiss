/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "heard_screen.h"

#include "bindings.h"
#include "screen_utils.h"

#include <algorithm>
#include <cstdio>

namespace screen {

HeardScreen::HeardScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : BaseScreen(view_model, assets) {
    init();
}

void HeardScreen::build_content(lv_obj_t* content) {
    auto& vm = view_model();
    const auto* small = ui::font(assets(), 12);
    const auto* bold = ui::font(assets(), 12, true);
    const auto* tiny = ui::font(assets(), 10);

    header_label_ = ui::label(content, tiny, 6, 1, 308, LV_LABEL_LONG_DOT);
    reactive::bind_theme(header_label_, vm.dark_mode_subject(), reactive::ThemeRole::Text);
    for (std::size_t i = 0; i < kRows; ++i) {
        auto* row = ui::panel(content, 2, 14 + static_cast<int32_t>(i) * 16, 316, 16);
        lv_obj_set_style_radius(row, 3, 0);
        row_panels_[i] = row;
        call_labels_[i] = ui::label(row, bold, 4, 1, 100, LV_LABEL_LONG_DOT);
        dist_labels_[i] = ui::label(row, small, 104, 1, 100, LV_LABEL_LONG_CLIP);
        age_labels_[i] = ui::label(row, small, 204, 1, 40, LV_LABEL_LONG_CLIP);
        lv_obj_set_style_text_align(age_labels_[i], LV_TEXT_ALIGN_RIGHT, 0);
        src_labels_[i] = ui::label(row, tiny, 250, 2, 64, LV_LABEL_LONG_CLIP);
        lv_obj_set_style_text_align(src_labels_[i], LV_TEXT_ALIGN_RIGHT, 0);
    }

    detail_ = lv_obj_create(content);
    lv_obj_remove_style_all(detail_);
    lv_obj_set_size(detail_, 320, view::kScreenHeight - view::kTitleBarHeight - view::kNavBarHeight);
    lv_obj_set_pos(detail_, 0, 0);
    lv_obj_set_style_bg_opa(detail_, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(detail_, 6, 0);
    lv_obj_set_style_pad_ver(detail_, 2, 0);
    lv_obj_set_scroll_dir(detail_, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(detail_, LV_SCROLLBAR_MODE_ACTIVE);
    detail_label_ = lv_label_create(detail_);
    lv_obj_set_width(detail_label_, 300);
    lv_label_set_long_mode(detail_label_, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(detail_label_, small, 0);
    lv_obj_add_flag(detail_, LV_OBJ_FLAG_HIDDEN);

    reactive::observe_obj(content, vm.stations_version_subject(), refresh_cb, this);
    reactive::observe_obj(content, vm.status_version_subject(), refresh_cb, this);
    reactive::observe_obj(content, vm.dark_mode_subject(), refresh_cb, this);
    refresh();
}

std::vector<std::size_t> HeardScreen::ordered() const {
    std::vector<std::size_t> out;
    const auto* core = const_cast<HeardScreen*>(this)->view_model().core();
    if (!core) return out;
    const auto& st = core->stations();
    for (std::size_t i = 0; i < st.size(); ++i) {
        if (rf_only_ && !st[i].heard_vhf && !st[i].heard_lora) continue;
        out.push_back(i);
    }
    if (by_distance_) {
        std::stable_sort(out.begin(), out.end(), [&](std::size_t a, std::size_t b) {
            const double da = st[a].distance_km < 0 ? 1e9 : st[a].distance_km;
            const double db = st[b].distance_km < 0 ? 1e9 : st[b].distance_km;
            return da < db;
        });
    }
    return out;
}

void HeardScreen::refresh() {
    auto& vm = view_model();
    const auto colors = view::palette(vm.is_dark_mode());
    lv_obj_set_style_bg_color(detail_, colors.surface, 0);
    lv_obj_set_style_text_color(detail_label_, colors.text, 0);
    const auto* core = vm.core();
    if (!core) return;
    const auto& st = core->stations();
    const auto order = ordered();

    int sel = -1;
    for (std::size_t k = 0; k < order.size(); ++k) {
        if (st[order[k]].name == selected_) sel = static_cast<int>(k);
    }
    if (sel < 0 && !order.empty()) {
        sel = 0;
        selected_ = st[order[0]].name;
    }
    if (sel >= 0) {
        if (static_cast<std::size_t>(sel) < top_) top_ = static_cast<std::size_t>(sel);
        if (static_cast<std::size_t>(sel) >= top_ + kRows) top_ = static_cast<std::size_t>(sel) - kRows + 1;
    } else {
        top_ = 0;
    }
    if (order.empty()) {
        lv_label_set_text(header_label_, rf_only_ ? "No RF stations heard yet   R all" : "No stations heard yet");
    } else {
        lv_label_set_text_fmt(header_label_, "%u stations %s by %s   S sort  R %s  ENTER info",
                              static_cast<unsigned>(order.size()), rf_only_ ? "(RF)" : "",
                              by_distance_ ? "distance" : "time", rf_only_ ? "all" : "RF");
    }
    char buf[64];
    for (std::size_t i = 0; i < kRows; ++i) {
        const std::size_t k = top_ + i;
        auto* row = row_panels_[i];
        if (k >= order.size()) {
            lv_obj_add_flag(row, LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_remove_flag(row, LV_OBJ_FLAG_HIDDEN);
        const auto& s = st[order[k]];
        const bool selected = static_cast<int>(k) == sel;
        lv_obj_set_style_bg_color(row, colors.primary, 0);
        lv_obj_set_style_bg_opa(row, selected ? LV_OPA_30 : LV_OPA_TRANSP, 0);
        lv_label_set_text(call_labels_[i], s.name.c_str());
        lv_obj_set_style_text_color(call_labels_[i], ui::origin_color(s.origin, colors), 0);
        if (s.has_position && s.distance_km >= 0) {
            std::snprintf(buf, sizeof(buf), "%s %s", ui::distance(s.distance_km).c_str(), aprs::compass_point(s.bearing));
        } else if (s.has_position) {
            std::snprintf(buf, sizeof(buf), "%s", aprs::maidenhead(s.latitude, s.longitude).c_str());
        } else {
            std::snprintf(buf, sizeof(buf), "-");
        }
        lv_label_set_text(dist_labels_[i], buf);
        lv_obj_set_style_text_color(dist_labels_[i], colors.text, 0);
        lv_label_set_text(age_labels_[i], ui::age(s.last_heard).c_str());
        lv_obj_set_style_text_color(age_labels_[i], colors.text, 0);
        std::string src;
        if (s.heard_vhf) src += "VHF ";
        if (s.heard_lora) src += "LoRa ";
        if (s.heard_is && src.empty()) src += "NET";
        lv_label_set_text(src_labels_[i], src.c_str());
        lv_obj_set_style_text_color(src_labels_[i], colors.text, 0);
        lv_obj_set_style_text_opa(src_labels_[i], LV_OPA_70, 0);
    }
}

void HeardScreen::open_detail() {
    const auto* core = view_model().core();
    if (!core) return;
    const auto& st = core->stations();
    auto it = std::find_if(st.begin(), st.end(), [&](const igate::Station& s) { return s.name == selected_; });
    if (it == st.end()) return;
    const auto& s = *it;
    char buf[200];
    std::string text = s.name;
    const char* sym = aprs::symbol_name(s.symbol_table, s.symbol_code);
    if (s.has_position && sym[0]) text += std::string("  (") + sym + ")";
    text += "\n";
    std::snprintf(buf, sizeof(buf), "Heard %u times, last %s ago (%s)\n", s.count, ui::age(s.last_heard).c_str(),
                  ui::time_hms(s.last_heard).c_str());
    text += buf;
    std::string via;
    if (s.heard_vhf) via += "VHF ";
    if (s.heard_lora) via += "LoRa ";
    if (s.heard_is) via += "APRS-IS";
    text += "Via " + via + "\n";
    if (!s.via.empty()) text += "Path " + s.via + "\n";
    if (s.has_position) {
        std::snprintf(buf, sizeof(buf), "Position %.5f %.5f  %s\n", s.latitude, s.longitude,
                      aprs::maidenhead(s.latitude, s.longitude).c_str());
        text += buf;
        if (s.distance_km >= 0) {
            std::snprintf(buf, sizeof(buf), "Distance %s  bearing %.0f %s\n", ui::distance(s.distance_km).c_str(),
                          s.bearing, aprs::compass_point(s.bearing));
            text += buf;
        }
        if (s.speed_kmh > 0) {
            std::snprintf(buf, sizeof(buf), "Speed %d km/h  course %d\n", s.speed_kmh, s.course < 0 ? 0 : s.course);
            text += buf;
        }
    }
    if (!s.comment.empty()) text += "Comment: " + aprs::printable(s.comment) + "\n";
    text += "\nLast: " + s.last_info + "\n";
    lv_label_set_text(detail_label_, text.c_str());
    lv_obj_scroll_to_y(detail_, 0, LV_ANIM_OFF);
    lv_obj_remove_flag(detail_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(detail_);
}

bool HeardScreen::handle_key(uint32_t key, bool long_pressed) {
    const bool detail_open = !lv_obj_has_flag(detail_, LV_OBJ_FLAG_HIDDEN);
    if (detail_open) {
        switch (key) {
            case LV_KEY_UP: lv_obj_scroll_by_bounded(detail_, 0, 30, LV_ANIM_ON); return true;
            case LV_KEY_DOWN: lv_obj_scroll_by_bounded(detail_, 0, -30, LV_ANIM_ON); return true;
            case LV_KEY_ESC:
            case LV_KEY_ENTER:
            case LV_KEY_BACKSPACE:
                if (!long_pressed) lv_obj_add_flag(detail_, LV_OBJ_FLAG_HIDDEN);
                return !long_pressed;
            default: return false;
        }
    }
    const auto* core = view_model().core();
    if (!core) return false;
    const auto& st = core->stations();
    const auto order = ordered();
    int sel = -1;
    for (std::size_t k = 0; k < order.size(); ++k) {
        if (st[order[k]].name == selected_) sel = static_cast<int>(k);
    }
    const int step = long_pressed ? 5 : 1;
    switch (key) {
        case LV_KEY_UP:
            if (sel > 0) selected_ = st[order[static_cast<std::size_t>(std::max(0, sel - step))]].name;
            refresh();
            return true;
        case LV_KEY_DOWN:
            if (sel >= 0 && sel + 1 < static_cast<int>(order.size()))
                selected_ = st[order[static_cast<std::size_t>(std::min<int>(sel + step, static_cast<int>(order.size()) - 1))]].name;
            refresh();
            return true;
        default:
            break;
    }
    if (long_pressed) return false;
    switch (key) {
        case LV_KEY_ENTER: open_detail(); return true;
        case 's':
        case 'S': by_distance_ = !by_distance_; top_ = 0; refresh(); return true;
        case 'r':
        case 'R': rf_only_ = !rf_only_; top_ = 0; refresh(); return true;
        case 'e':
        case 'E': view_model().clear_stations(); selected_.clear(); top_ = 0; return true;
        case 'm':
        case 'M': view_model().show_page(model::AppPage::Map); return true;
        default: return false;
    }
}

void HeardScreen::refresh_cb(lv_observer_t* observer, lv_subject_t*) {
    auto* self = static_cast<HeardScreen*>(lv_observer_get_user_data(observer));
    if (self) {
        self->refresh();
    }
}

} // namespace screen
