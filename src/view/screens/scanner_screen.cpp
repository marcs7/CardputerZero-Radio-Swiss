/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "scanner_screen.h"

#include "bindings.h"
#include "screen_utils.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace screen {
namespace {

constexpr int32_t kChartX = 4;
constexpr int32_t kChartY = 14;
constexpr int32_t kChartW = 312;
constexpr int32_t kChartH = 80;

std::string mhz3(uint64_t hz) {
    char buf[24];
    std::snprintf(buf, sizeof(buf), "%.3f", static_cast<double>(hz) / 1e6);
    return buf;
}

} // namespace

ScannerScreen::ScannerScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets, Mode mode)
    : BaseScreen(view_model, assets), mode_(mode) {
    init();
    start();
}

ScannerScreen::~ScannerScreen() {
    view_model().stop_tool();
}

std::size_t ScannerScreen::preset_count() const {
    std::size_t n = 0;
    if (mode_ == Mode::Rtl) {
        ::scan::rtl_presets(n);
        return n;
    }
    ::scan::subghz_presets(n);
    return n + 1;  // + analyzer
}

std::string ScannerScreen::preset_label() const {
    std::size_t n = 0;
    if (mode_ == Mode::Rtl) {
        return ::scan::rtl_presets(n)[preset_].label;
    }
    if (analyzer()) return "Analyzer";
    return ::scan::subghz_presets(n)[preset_ - 1].label;
}

uint64_t ScannerScreen::freq_of_bin(const ::scan::Spectrum& s, std::size_t i) const {
    if (analyzer()) {
        std::size_t n = 0;
        const auto* f = ::scan::subghz_common_frequencies(n);
        return i < n ? f[i] : 0;
    }
    return s.bin_hz(i);
}

void ScannerScreen::build_content(lv_obj_t* content) {
    auto& vm = view_model();
    const auto colors = view::palette(vm.is_dark_mode());
    const auto* tiny = ui::font(assets(), 10);
    const auto* tiny_bold = ui::font(assets(), 10, true);
    const auto* bold = ui::font(assets(), 12, true);

    header_ = ui::label(content, tiny_bold, 6, 1, 308, LV_LABEL_LONG_DOT);

    chart_ = lv_chart_create(content);
    lv_obj_set_pos(chart_, kChartX, kChartY);
    lv_obj_set_size(chart_, kChartW, kChartH);
    lv_chart_set_type(chart_, LV_CHART_TYPE_LINE);
    lv_chart_set_div_line_count(chart_, 4, 0);
    lv_chart_set_update_mode(chart_, LV_CHART_UPDATE_MODE_SHIFT);
    lv_obj_set_style_pad_all(chart_, 0, 0);
    lv_obj_set_style_radius(chart_, 2, 0);
    lv_obj_set_style_border_width(chart_, 1, 0);
    lv_obj_set_style_border_color(chart_, colors.border, 0);
    lv_obj_set_style_bg_color(chart_, colors.background, 0);
    lv_obj_set_style_line_color(chart_, colors.border, LV_PART_MAIN);
    lv_obj_set_style_line_width(chart_, 1, LV_PART_ITEMS);
    lv_obj_set_style_size(chart_, 0, 0, LV_PART_INDICATOR);
    lv_obj_clear_flag(chart_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(chart_, LV_OBJ_FLAG_CLICKABLE);
    lv_chart_set_point_count(chart_, kPoints);
    peak_series_ = lv_chart_add_series(chart_, colors.warning, LV_CHART_AXIS_PRIMARY_Y);
    live_ = lv_chart_add_series(chart_, colors.primary, LV_CHART_AXIS_PRIMARY_Y);
    lv_chart_set_all_values(chart_, peak_series_, LV_CHART_POINT_NONE);
    lv_chart_set_all_values(chart_, live_, LV_CHART_POINT_NONE);

    marker_ = ui::panel(content, kChartX, kChartY, 1, kChartH);
    lv_obj_set_style_bg_opa(marker_, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(marker_, colors.error, 0);
    lv_obj_add_flag(marker_, LV_OBJ_FLAG_HIDDEN);
    scale_hi_ = ui::label(content, tiny, kChartX + 2, kChartY + 1, LV_SIZE_CONTENT);
    scale_lo_ = ui::label(content, tiny, kChartX + 2, kChartY + kChartH - 13, LV_SIZE_CONTENT);

    peak_label_ = ui::label(content, bold, 6, kChartY + kChartH + 2, 308, LV_LABEL_LONG_DOT);
    peaks_label_ = ui::label(content, tiny, 6, kChartY + kChartH + 18, 308, LV_LABEL_LONG_DOT);

    reactive::observe_obj(content, vm.spectrum_version_subject(), spectrum_cb, this);
    reactive::observe_obj(content, vm.status_version_subject(), status_cb, this);
    refresh_header();
}

void ScannerScreen::start() {
    auto& vm = view_model();
    platform::scan::ScanConfig c;
    std::size_t n = 0;
    if (mode_ == Mode::Rtl) {
        const auto& p = ::scan::rtl_presets(n)[preset_];
        c.start_hz = p.start_hz;
        c.stop_hz = p.stop_hz;
        c.bin_hz = p.bin_hz;
        vm.start_rtl_scanner(c);
    } else {
        if (analyzer()) {
            const auto* f = ::scan::subghz_common_frequencies(n);
            c.frequencies.assign(f, f + n);
        } else {
            const auto& p = ::scan::subghz_presets(n)[preset_ - 1];
            c.start_hz = p.start_hz;
            c.stop_hz = p.stop_hz;
            c.bin_hz = p.bin_hz;
        }
        vm.start_subghz(c);
    }
    running_ = true;
    hold_.clear();
    hold_full_.clear();
    peaks_.clear();
    selected_peak_ = 0;
    if (chart_) {
        for (auto* b : hold_bars_) lv_obj_add_flag(b, LV_OBJ_FLAG_HIDDEN);
        for (auto* b : live_bars_) lv_obj_add_flag(b, LV_OBJ_FLAG_HIDDEN);
        lv_chart_set_all_values(chart_, peak_series_, LV_CHART_POINT_NONE);
        lv_chart_set_all_values(chart_, live_, LV_CHART_POINT_NONE);
        lv_label_set_text(peak_label_, "");
        lv_label_set_text(peaks_label_, "");
        lv_obj_add_flag(marker_, LV_OBJ_FLAG_HIDDEN);
    }
    refresh_header();
}

void ScannerScreen::stop() {
    view_model().stop_tool();
    running_ = false;
    refresh_header();
}

void ScannerScreen::refresh_header() {
    auto& vm = view_model();
    const auto colors = view::palette(vm.is_dark_mode());
    auto* rt = vm.runtime();
    std::string text = "< " + preset_label() + " >  ";
    lv_color_t color = colors.text;
    if (mode_ == Mode::SubGhz && rt && !rt->subghz_available()) {
        text += "needs the Cap CC1101 (" + std::string(::hw::cap_type_name(rt->cap())) + ")";
        color = colors.error;
    } else if (!running_) {
        text += "paused  (ENTER to scan)";
        color = colors.text_disabled;
    } else if (rt) {
        const auto st = rt->tool_status();
        using platform::scan::ScanState;
        if (st.state == ScanState::Error) {
            text += st.error;
            color = colors.error;
        } else if (st.state == ScanState::Running) {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%s  %u sweeps", st.backend.c_str(), st.sweeps);
            text += buf;
            if (st.sweep_ms >= 1000) {
                std::snprintf(buf, sizeof(buf), "  %.1f s", st.sweep_ms / 1000.0f);
                text += buf;
            } else if (st.sweep_ms >= 1) {
                std::snprintf(buf, sizeof(buf), "  %u ms", static_cast<unsigned>(st.sweep_ms));
                text += buf;
            }
            color = colors.success;
        } else {
            text += "starting " + (st.backend.empty() ? std::string("...") : st.backend);
            color = colors.warning;
        }
    }
    lv_label_set_text(header_, text.c_str());
    lv_obj_set_style_text_color(header_, color, 0);
    const auto c = colors;
    lv_obj_set_style_text_color(scale_hi_, c.text, 0);
    lv_obj_set_style_text_color(scale_lo_, c.text, 0);
    for (auto* l : {scale_hi_, scale_lo_}) {
        lv_obj_set_style_text_opa(l, LV_OPA_80, 0);
        lv_obj_set_style_bg_color(l, c.background, 0);
        lv_obj_set_style_bg_opa(l, LV_OPA_70, 0);
    }
    lv_obj_set_style_text_color(peak_label_, c.primary, 0);
    lv_obj_set_style_text_color(peaks_label_, c.text, 0);
}

void ScannerScreen::update_bars(const std::vector<float>& live, int lo, int hi, const view::ThemePalette& colors) {
    const std::size_t n = live.size();
    auto* parent = lv_obj_get_parent(chart_);
    while (hold_bars_.size() < n) {
        for (auto* list : {&hold_bars_, &live_bars_}) {
            auto* b = lv_obj_create(parent);
            lv_obj_remove_style_all(b);
            lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
            lv_obj_remove_flag(b, LV_OBJ_FLAG_CLICKABLE);
            list->push_back(b);
        }
    }
    const double slot = static_cast<double>(kChartW - 2) / static_cast<double>(n ? n : 1);
    const int32_t bar_w = std::max<int32_t>(2, static_cast<int32_t>(slot) - 4);
    const int32_t live_w = std::max<int32_t>(1, bar_w / 2);
    auto height = [&](float v) {
        if (!std::isfinite(v) || v < -150.0f) return 0;
        const double f = (static_cast<double>(v) - lo) / static_cast<double>(std::max(1, hi - lo));
        return static_cast<int>(std::lround(std::clamp(f, 0.0, 1.0) * (kChartH - 2)));
    };
    for (std::size_t i = 0; i < hold_bars_.size(); ++i) {
        if (i >= n) {
            lv_obj_add_flag(hold_bars_[i], LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(live_bars_[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        const int32_t x = kChartX + 1 + static_cast<int32_t>(i * slot + (slot - bar_w) / 2);
        const int hh = peak_hold_ && i < hold_.size() ? height(hold_[i]) : 0;
        const int lh = height(live[i]);
        lv_obj_set_style_bg_color(hold_bars_[i], colors.warning, 0);
        lv_obj_set_style_bg_color(live_bars_[i], colors.primary, 0);
        lv_obj_set_pos(hold_bars_[i], x, kChartY + kChartH - 1 - hh);
        lv_obj_set_size(hold_bars_[i], bar_w, hh);
        lv_obj_set_pos(live_bars_[i], x + (bar_w - live_w) / 2, kChartY + kChartH - 1 - lh);
        lv_obj_set_size(live_bars_[i], live_w, lh);
        lv_obj_set_flag(hold_bars_[i], LV_OBJ_FLAG_HIDDEN, hh <= 0);
        lv_obj_set_flag(live_bars_[i], LV_OBJ_FLAG_HIDDEN, lh <= 0);
    }
    lv_obj_move_foreground(marker_);
    lv_obj_move_foreground(scale_hi_);
    lv_obj_move_foreground(scale_lo_);
}

void ScannerScreen::refresh_spectrum() {
    const auto& s = view_model().spectrum();
    if (s.empty() || !running_) return;
    const auto colors = view::palette(view_model().is_dark_mode());
    const std::size_t width = analyzer() ? s.db.size() : kPoints;
    const auto live = ::scan::resample_max(s.db, width);
    if (hold_.size() != width) hold_.assign(width, -200.0f);
    for (std::size_t i = 0; i < width; ++i) hold_[i] = std::max(hold_[i], live[i]);
    if (hold_full_.size() != s.db.size()) hold_full_.assign(s.db.size(), -200.0f);
    for (std::size_t i = 0; i < s.db.size(); ++i) {
        if (std::isfinite(s.db[i])) hold_full_[i] = std::max(hold_full_[i], s.db[i]);
    }
    // Peaks come from the held maximum: remotes and sensors only key up briefly.
    ::scan::Spectrum ps = s;
    if (peak_hold_) {
        for (std::size_t i = 0; i < ps.db.size(); ++i) {
            if (hold_full_[i] > -150.0f) ps.db[i] = hold_full_[i];
        }
    }

    // Vertical range from the noise floor to the strongest value seen.
    const float floor = ::scan::noise_floor(s.db);
    float top = floor + 30.0f;
    for (float v : (peak_hold_ ? hold_ : live)) top = std::max(top, v + 4.0f);
    const int lo = static_cast<int>(std::floor(floor - 8.0f));
    const int hi = static_cast<int>(std::ceil(top));
    lv_chart_set_range(chart_, LV_CHART_AXIS_PRIMARY_Y, lo, hi);
    if (analyzer()) {
        update_bars(live, lo, hi, colors);
        lv_chart_set_all_values(chart_, live_, LV_CHART_POINT_NONE);
        lv_chart_set_all_values(chart_, peak_series_, LV_CHART_POINT_NONE);
    }
    lv_chart_set_point_count(chart_, static_cast<uint32_t>(width));
    for (std::size_t i = 0; i < width && !analyzer(); ++i) {
        lv_chart_set_value_by_id(chart_, live_, static_cast<uint32_t>(i),
                                 live[i] < -150 ? LV_CHART_POINT_NONE : static_cast<int32_t>(std::lround(live[i])));
        lv_chart_set_value_by_id(chart_, peak_series_, static_cast<uint32_t>(i),
                                 peak_hold_ && hold_[i] > -150 ? static_cast<int32_t>(std::lround(hold_[i]))
                                                               : LV_CHART_POINT_NONE);
    }
    lv_chart_set_series_color(chart_, live_, colors.primary);
    lv_chart_set_series_color(chart_, peak_series_, colors.warning);
    lv_chart_refresh(chart_);
    const char* unit = mode_ == Mode::Rtl ? "dB" : "dBm";
    lv_label_set_text_fmt(scale_hi_, "%d %s", hi, unit);
    lv_label_set_text_fmt(scale_lo_, "%d %s", lo, unit);

    // Strongest signals.
    peaks_.clear();
    if (analyzer()) {
        std::vector<std::size_t> idx(ps.db.size());
        for (std::size_t i = 0; i < idx.size(); ++i) idx[i] = i;
        std::sort(idx.begin(), idx.end(), [&](std::size_t a, std::size_t b) {
            const float va = std::isfinite(ps.db[a]) ? ps.db[a] : -200.f;
            const float vb = std::isfinite(ps.db[b]) ? ps.db[b] : -200.f;
            return va > vb;
        });
        for (std::size_t k = 0; k < idx.size() && k < 4; ++k) {
            if (!std::isfinite(ps.db[idx[k]])) continue;
            peaks_.push_back({freq_of_bin(ps, idx[k]), ps.db[idx[k]], ps.db[idx[k]] - floor});
        }
    } else {
        peaks_ = ::scan::find_peaks(ps, mode_ == Mode::Rtl ? 6.0f : 10.0f, ps.step_hz * 6, 4);
    }
    if (selected_peak_ >= peaks_.size()) selected_peak_ = 0;
    if (peaks_.empty()) {
        lv_label_set_text_fmt(peak_label_, "No signal above the floor (%.0f %s)", floor, unit);
        lv_obj_add_flag(marker_, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text_fmt(peaks_label_, "%s - %s MHz", mhz3(s.start_hz).c_str(),
                              mhz3(analyzer() ? freq_of_bin(s, s.db.size() - 1) : s.stop_hz()).c_str());
        return;
    }
    const auto& p = peaks_[selected_peak_];
    lv_label_set_text_fmt(peak_label_, "%u> %s MHz  %.0f %s  (+%.0f dB)", static_cast<unsigned>(selected_peak_ + 1),
                          mhz3(p.freq_hz).c_str(), p.db, unit, p.above_floor_db);
    std::string rest;
    for (std::size_t i = 0; i < peaks_.size(); ++i) {
        if (i == selected_peak_) continue;
        char buf[40];
        std::snprintf(buf, sizeof(buf), "%s%s %.0f", rest.empty() ? "" : "   ", mhz3(peaks_[i].freq_hz).c_str(),
                      peaks_[i].db);
        rest += buf;
    }
    lv_label_set_text(peaks_label_, rest.empty() ? "UP/DOWN peaks  P hold  LEFT/RIGHT band" : rest.c_str());
    // Marker on the selected peak.
    double frac = 0;
    if (analyzer()) {
        for (std::size_t i = 0; i < s.db.size(); ++i) {
            if (freq_of_bin(s, i) == p.freq_hz) frac = (i + 0.5) / static_cast<double>(s.db.size());
        }
    } else {
        frac = static_cast<double>(p.freq_hz - s.start_hz) / static_cast<double>(s.stop_hz() - s.start_hz);
    }
    lv_obj_set_x(marker_, kChartX + static_cast<int32_t>(frac * kChartW));
    lv_obj_set_style_bg_color(marker_, colors.error, 0);
    lv_obj_remove_flag(marker_, LV_OBJ_FLAG_HIDDEN);
}

bool ScannerScreen::handle_key(uint32_t key, bool long_pressed) {
    if (long_pressed) return false;
    const std::size_t n = preset_count();
    switch (key) {
        case LV_KEY_LEFT:
            preset_ = (preset_ + n - 1) % n;
            start();
            return true;
        case LV_KEY_RIGHT:
            preset_ = (preset_ + 1) % n;
            start();
            return true;
        case LV_KEY_ENTER:
            if (running_) stop(); else start();
            return true;
        case LV_KEY_UP:
            if (!peaks_.empty()) selected_peak_ = (selected_peak_ + peaks_.size() - 1) % peaks_.size();
            refresh_spectrum();
            return true;
        case LV_KEY_DOWN:
            if (!peaks_.empty()) selected_peak_ = (selected_peak_ + 1) % peaks_.size();
            refresh_spectrum();
            return true;
        case 'p':
        case 'P':
            peak_hold_ = !peak_hold_;
            hold_.clear();
            hold_full_.clear();
            view_model().notify(peak_hold_ ? "Peak hold on" : "Peak hold off");
            refresh_spectrum();
            return true;
        default:
            return false;
    }
}

void ScannerScreen::spectrum_cb(lv_observer_t* observer, lv_subject_t*) {
    auto* self = static_cast<ScannerScreen*>(lv_observer_get_user_data(observer));
    if (self) self->refresh_spectrum();
}

void ScannerScreen::status_cb(lv_observer_t* observer, lv_subject_t*) {
    auto* self = static_cast<ScannerScreen*>(lv_observer_get_user_data(observer));
    if (self) self->refresh_header();
}

} // namespace screen
