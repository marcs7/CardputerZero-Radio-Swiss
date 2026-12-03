/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Packet log with a live status header, newest first, with detail view.
 * Mode Aprs: VHF (RTL-SDR + direwolf), APRS-IS and our NET beacons.
 * Mode Lora: LoRa-APRS packets and our LoRa transmissions (beacons, digipeats).
 */

#pragma once

#include "base_screen.h"

#include <array>
#include <cstdint>

namespace screen {

class LogScreen : public BaseScreen {
public:
    enum class Mode { Aprs, Lora };
    LogScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets, Mode mode);
    bool handle_key(uint32_t key, bool long_pressed) override;

private:
    static constexpr std::size_t kRows = 6;

    void build_content(lv_obj_t* content) override;
    void refresh();
    void refresh_status();
    bool passes(const igate::PacketRecord& rec) const;
    int selected_index();
    void open_detail();
    void close_detail();
    static void refresh_cb(lv_observer_t* observer, lv_subject_t* subject);
    static void status_cb(lv_observer_t* observer, lv_subject_t* subject);

    Mode mode_;
    lv_obj_t* status1_{nullptr};
    lv_obj_t* status2_{nullptr};
    std::array<lv_obj_t*, kRows> row_panels_{};
    std::array<lv_obj_t*, kRows> tag_labels_{};
    std::array<lv_obj_t*, kRows> mark_labels_{};
    std::array<lv_obj_t*, kRows> row_labels_{};
    lv_obj_t* detail_{nullptr};
    lv_obj_t* detail_label_{nullptr};
    uint64_t selected_seq_{0};
    std::size_t top_{0};
    bool follow_newest_{true};
    int filter_{0};  // see kFilterNames
};

} // namespace screen
