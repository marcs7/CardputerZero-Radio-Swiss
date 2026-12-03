/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Polar plot of the heard stations around our position (north up).
 */

#pragma once

#include "base_screen.h"

#include <array>
#include <string>
#include <vector>

namespace screen {

class RadarScreen : public BaseScreen {
public:
    RadarScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    bool handle_key(uint32_t key, bool long_pressed) override;

private:
    static constexpr std::size_t kDots = 48;
    static constexpr std::size_t kRings = 3;

    void build_content(lv_obj_t* content) override;
    void refresh();
    double range_km() const;
    std::vector<std::size_t> plotted(double range) const;
    static void refresh_cb(lv_observer_t* observer, lv_subject_t* subject);

    std::array<lv_obj_t*, kRings> rings_{};
    lv_obj_t* axis_h_{nullptr};
    lv_obj_t* axis_v_{nullptr};
    lv_obj_t* north_label_{nullptr};
    lv_obj_t* center_dot_{nullptr};
    std::array<lv_obj_t*, kDots> dots_{};
    lv_obj_t* range_label_{nullptr};
    lv_obj_t* call_label_{nullptr};
    lv_obj_t* info_label_{nullptr};
    lv_obj_t* hint_label_{nullptr};
    int zoom_{-1};  // -1 = auto, else index into the range table
    std::string selected_;
};

} // namespace screen
