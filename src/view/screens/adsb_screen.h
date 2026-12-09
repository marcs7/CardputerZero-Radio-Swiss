/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ADS-B aircraft list (RTL-SDR on 1090 MHz, decoded in the app), detail view and
 * map of the selected aircraft (trail, heading, other aircraft, route airports).
 * The APRS VHF receiver is paused while the page is open.
 */

#pragma once

#include "base_screen.h"
#include "modes.h"

#include <array>
#include <vector>

namespace screen {

class AdsbScreen : public BaseScreen {
public:
    AdsbScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~AdsbScreen() override;
    bool handle_key(uint32_t key, bool long_pressed) override;

private:
    static constexpr std::size_t kRows = 7;
    void build_content(lv_obj_t* content) override;
    void refresh();
    std::vector<std::size_t> ordered() const;
    void open_detail();
    // Map overlay
    void build_map(lv_obj_t* content);
    void open_map();
    void refresh_map();
    void close_map();
    bool map_open() const;
    double map_range_km(double selected_km, double trail_km) const;
    std::vector<std::size_t> positioned() const;  // aircraft with a position, list order
    static void refresh_cb(lv_observer_t* observer, lv_subject_t* subject);

    std::vector<::adsb::Aircraft> aircraft_;
    uint64_t seen_{~0ull};
    uint32_t selected_{0};  // ICAO
    std::size_t top_{0};
    int sort_{0};  // 0 distance, 1 altitude, 2 recent
    lv_obj_t* header_{nullptr};
    std::array<lv_obj_t*, kRows> rows_{};
    std::array<lv_obj_t*, kRows> call_{};
    std::array<lv_obj_t*, kRows> alt_{};
    std::array<lv_obj_t*, kRows> spd_{};
    std::array<lv_obj_t*, kRows> dist_{};
    std::array<lv_obj_t*, kRows> cc_{};  // country (ISO code)
    lv_obj_t* detail_{nullptr};
    lv_obj_t* detail_label_{nullptr};

    static constexpr std::size_t kRings = 3;
    static constexpr std::size_t kMapDots = 24;
    lv_obj_t* map_{nullptr};
    lv_obj_t* plot_{nullptr};
    std::array<lv_obj_t*, kRings> rings_{};
    lv_obj_t* axis_h_{nullptr};
    lv_obj_t* axis_v_{nullptr};
    lv_obj_t* north_{nullptr};
    lv_obj_t* home_{nullptr};
    std::array<lv_obj_t*, kMapDots> dots_{};
    lv_obj_t* trail_{nullptr};
    std::array<lv_point_precise_t, ::adsb::Aircraft::kTrailMax + 1> trail_pts_{};
    lv_obj_t* vector_{nullptr};
    std::array<lv_point_precise_t, 2> vector_pts_{};
    lv_obj_t* plane_{nullptr};
    std::array<lv_obj_t*, 2> airport_{};        // origin, destination
    std::array<lv_obj_t*, 2> airport_label_{};
    lv_obj_t* map_range_{nullptr};
    lv_obj_t* map_call_{nullptr};
    lv_obj_t* map_info_{nullptr};
    lv_obj_t* map_hint_{nullptr};
    int zoom_{-1};  // -1 auto, else index into the range table
    double shown_range_km_{0};  // range of the last drawn map
};

} // namespace screen
