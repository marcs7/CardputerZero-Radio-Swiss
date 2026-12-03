/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Persistent status bar (top 20 px of every screen): page title, one chip per
 * radio resource (SDR, cap, GPS, NET) coloured by its state, battery and clock.
 */

#pragma once

#include "base_widget.h"
#include "base_viewmodel.h"

#include <array>

namespace app {
class AssetManager;
}

namespace view::widgets {

class StatusBar : public BaseWidgets {
public:
    StatusBar(lv_obj_t* parent, viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~StatusBar() override;

    void build() override;

private:
    static constexpr std::size_t kChips = 4;
    void refresh();
    void refresh_device();
    static void refresh_cb(lv_observer_t* observer, lv_subject_t* subject);
    static void clock_timer_cb(lv_timer_t* timer);

    viewmodel::BaseViewModel& view_model_;
    app::AssetManager& assets_;
    lv_obj_t* title_{nullptr};
    std::array<lv_obj_t*, kChips> chips_{};
    lv_obj_t* battery_{nullptr};
    lv_obj_t* clock_{nullptr};
    lv_timer_t* clock_timer_{nullptr};
    uint32_t ticks_{0};
};

} // namespace view::widgets
