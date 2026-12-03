/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Heard stations: last heard / distance order, detail view.
 */

#pragma once

#include "base_screen.h"

#include <array>
#include <string>
#include <vector>

namespace screen {

class HeardScreen : public BaseScreen {
public:
    HeardScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    bool handle_key(uint32_t key, bool long_pressed) override;

private:
    static constexpr std::size_t kRows = 7;

    void build_content(lv_obj_t* content) override;
    void refresh();
    std::vector<std::size_t> ordered() const;
    void open_detail();
    static void refresh_cb(lv_observer_t* observer, lv_subject_t* subject);

    lv_obj_t* header_label_{nullptr};
    std::array<lv_obj_t*, kRows> row_panels_{};
    std::array<lv_obj_t*, kRows> call_labels_{};
    std::array<lv_obj_t*, kRows> dist_labels_{};
    std::array<lv_obj_t*, kRows> age_labels_{};
    std::array<lv_obj_t*, kRows> src_labels_{};
    lv_obj_t* detail_{nullptr};
    lv_obj_t* detail_label_{nullptr};
    std::string selected_;
    std::size_t top_{0};
    bool by_distance_{false};
    bool rf_only_{false};
};

} // namespace screen
