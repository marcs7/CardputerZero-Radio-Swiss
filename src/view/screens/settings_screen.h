/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Settings: station, APRS-IS, VHF receiver and LoRa options, with an inline
 * text editor for callsign, coordinates, comment, server...
 */

#pragma once

#include "base_screen.h"

#include <array>
#include <string>
#include <vector>

namespace screen {

class SettingsScreen : public BaseScreen {
public:
    SettingsScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~SettingsScreen() override;
    bool handle_key(uint32_t key, bool long_pressed) override;

private:
    static constexpr std::size_t kRows = 7;  // visible

    void build_content(lv_obj_t* content) override;
    void refresh();
    void change(int delta);
    void activate();
    std::string value_text(std::size_t item) const;
    const char* hint_text(std::size_t item) const;

    // Text editor
    bool editing() const { return edit_item_ >= 0; }
    void open_editor(std::size_t item);
    void close_editor();
    bool commit_editor();
    void refresh_editor();
    bool editor_key(uint32_t key);

    static void refresh_cb(lv_observer_t* observer, lv_subject_t* subject);

    std::array<lv_obj_t*, kRows> row_panels_{};
    std::array<lv_obj_t*, kRows> key_labels_{};
    std::array<lv_obj_t*, kRows> value_labels_{};
    lv_obj_t* note_label_{nullptr};
    lv_obj_t* editor_{nullptr};
    lv_obj_t* editor_title_{nullptr};
    lv_obj_t* editor_value_{nullptr};
    lv_obj_t* editor_hint_{nullptr};
    std::vector<std::size_t> items_;
    std::size_t selected_{0};
    std::size_t top_{0};
    int edit_item_{-1};
    std::string buffer_;
    std::string editor_error_;
};

} // namespace screen
