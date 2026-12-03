/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Spectrum scanner page, two modes:
 *  - Rtl: RTL-SDR sweep through rtl_power (band presets 6 m .. 23 cm). The APRS
 *    VHF receiver is paused while the page is open.
 *  - SubGhz: CC1101 RSSI sweep (Cap CC1101), band presets plus an "analyzer"
 *    over the frequencies used by remotes and sensors.
 * Live trace, optional peak hold, strongest signals list.
 */

#pragma once

#include "base_screen.h"
#include "theme.h"
#include "spectrum.h"

#include <vector>

namespace screen {

class ScannerScreen : public BaseScreen {
public:
    enum class Mode { Rtl, SubGhz };
    ScannerScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets, Mode mode);
    ~ScannerScreen() override;
    bool handle_key(uint32_t key, bool long_pressed) override;

private:
    static constexpr uint32_t kPoints = 156;

    void build_content(lv_obj_t* content) override;
    void start();
    void stop();
    void refresh_header();
    void refresh_spectrum();
    std::size_t preset_count() const;
    std::string preset_label() const;
    bool analyzer() const { return mode_ == Mode::SubGhz && preset_ == 0; }
    uint64_t freq_of_bin(const ::scan::Spectrum& s, std::size_t i) const;
    static void spectrum_cb(lv_observer_t* observer, lv_subject_t* subject);
    static void status_cb(lv_observer_t* observer, lv_subject_t* subject);

    Mode mode_;
    std::size_t preset_{0};
    bool running_{false};
    bool peak_hold_{true};
    std::size_t selected_peak_{0};
    std::vector<float> hold_;       // resampled, for the trace
    std::vector<float> hold_full_;  // full resolution, for the peak list
    std::vector<::scan::Peak> peaks_;
    lv_obj_t* header_{nullptr};
    lv_obj_t* chart_{nullptr};
    lv_chart_series_t* live_{nullptr};
    lv_chart_series_t* peak_series_{nullptr};
    lv_obj_t* marker_{nullptr};
    // Analyzer bars drawn as plain objects (the LVGL bar chart rendered as one solid block on the
    // device's fbdev build): one held + one live bar per frequency.
    std::vector<lv_obj_t*> hold_bars_;
    std::vector<lv_obj_t*> live_bars_;
    void update_bars(const std::vector<float>& live, int lo, int hi, const view::ThemePalette& colors);
    lv_obj_t* scale_lo_{nullptr};
    lv_obj_t* scale_hi_{nullptr};
    lv_obj_t* peak_label_{nullptr};
    lv_obj_t* peaks_label_{nullptr};
};

} // namespace screen
