/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Tracker / beacon: position source (fixed or GPS), GNSS status, beacon
 * channels (APRS-IS, LoRa) with countdowns, SmartBeaconing, "beacon now".
 */

#pragma once

#include "base_screen.h"

#include <array>

namespace screen {

class BeaconScreen : public BaseScreen {
public:
    BeaconScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    bool handle_key(uint32_t key, bool long_pressed) override;

private:
    static constexpr std::size_t kLines = 7;
    void build_content(lv_obj_t* content) override;
    void refresh();
    static void refresh_cb(lv_observer_t* observer, lv_subject_t* subject);

    lv_obj_t* position_{nullptr};
    lv_obj_t* source_{nullptr};
    std::array<lv_obj_t*, kLines> keys_{};
    std::array<lv_obj_t*, kLines> values_{};
    lv_obj_t* hint_{nullptr};
};

} // namespace screen
