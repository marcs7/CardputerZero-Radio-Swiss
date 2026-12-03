/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Hardware overview: RTL-SDR, EXT cap, GPS, network, helper tools, 5 V rail.
 */

#pragma once

#include "base_screen.h"

namespace screen {

class HardwareScreen : public BaseScreen {
public:
    HardwareScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    bool handle_key(uint32_t key, bool long_pressed) override;

private:
    void build_content(lv_obj_t* content) override;
    void refresh();
    static void refresh_cb(lv_observer_t* observer, lv_subject_t* subject);

    lv_obj_t* box_{nullptr};
    lv_obj_t* text_{nullptr};
};

} // namespace screen
