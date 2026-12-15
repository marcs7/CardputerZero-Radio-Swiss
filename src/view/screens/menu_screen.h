/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Main menu: one tile per module with a live status line, keyboard navigation.
 */

#pragma once

#include "base_screen.h"

#include <array>
#include <string>

namespace screen {

class MenuScreen : public BaseScreen {
public:
    MenuScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    bool handle_key(uint32_t key, bool long_pressed) override;

    static constexpr std::size_t kTiles = 10;

private:
    void build_content(lv_obj_t* content) override;
    void refresh();
    void open_selected();
    static void refresh_cb(lv_observer_t* observer, lv_subject_t* subject);
    static void tile_clicked_cb(lv_event_t* event);

    std::array<lv_obj_t*, kTiles> tiles_{};
    std::array<lv_obj_t*, kTiles> icons_{};
    std::array<lv_obj_t*, kTiles> names_{};
    std::array<lv_obj_t*, kTiles> states_{};

    // Last applied values, so refresh() only touches the LVGL objects that changed.
    std::array<int8_t, kTiles> tile_selected_{};
    std::array<std::string, kTiles> state_label_text_{};
    std::array<uint32_t, kTiles> state_color_px_{};
    std::array<lv_opa_t, kTiles> state_opa_full_{};
};

} // namespace screen
