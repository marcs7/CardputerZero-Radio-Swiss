/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * LoRa decoder (Cap LoRa-1262): listens on a Meshtastic, MeshCore or LoRaWAN preset and
 * decodes every frame (src/loradec, from LoRa Decoder). Views: packets, Meshtastic text
 * messages, Meshtastic nodes. Receive only; LoRa-APRS is paused while the page is open.
 */

#pragma once

#include "base_screen.h"

#include <array>

namespace screen {

class MeshScreen : public BaseScreen {
public:
    MeshScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~MeshScreen() override;
    bool handle_key(uint32_t key, bool long_pressed) override;

private:
    static constexpr std::size_t kRows = 6;
    void build_content(lv_obj_t* content) override;
    void start(int preset);
    void refresh();
    std::size_t item_count() const;
    void open_detail();
    static void refresh_cb(lv_observer_t* observer, lv_subject_t* subject);

    enum View { Packets = 0, Messages = 1, Nodes = 2 };
    int view_{Packets};
    bool started_{false};
    std::size_t selected_{0};  // index from the newest message / most recent node
    std::size_t top_{0};
    lv_obj_t* header1_{nullptr};
    lv_obj_t* header2_{nullptr};
    std::array<lv_obj_t*, kRows> rows_{};
    std::array<lv_obj_t*, kRows> left_{};
    std::array<lv_obj_t*, kRows> mid_{};
    std::array<lv_obj_t*, kRows> right_{};
    lv_obj_t* detail_{nullptr};
    lv_obj_t* detail_label_{nullptr};
};

} // namespace screen
