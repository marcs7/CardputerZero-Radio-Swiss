/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ADS-B aircraft list (RTL-SDR on 1090 MHz, decoded in the app). The APRS VHF
 * receiver is paused while the page is open.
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
};

} // namespace screen
