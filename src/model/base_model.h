/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD (modifications)
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

namespace model {

// The first kNavPageCount pages sit on the bottom tab bar (keys 4..8); the
// other modules open from the main menu.
enum class AppPage {
    Menu = 0,
    Aprs = 1,
    Lora = 2,
    Stations = 3,
    Settings = 4,
    Map = 5,
    Beacon = 6,
    Scanner = 7,
    SubGhz = 8,
    Hardware = 9,
    Adsb = 10,
    Mesh = 11,
};

// Filtered settings sheets opened from the area they configure.
enum class SettingsScope { Common, Aprs, Lora, Beacon };
const char* settings_scope_name(SettingsScope scope);

constexpr int kNavPageCount = 5;
constexpr int kPageCount = 12;

const char* page_name(AppPage page);
// Tab highlighted for a page: modules opened from the menu highlight "Menu".
int nav_index(AppPage page);

class BaseModel {
public:
    const char* app_title() const;

    bool dark_mode() const;
    void set_dark_mode(bool enabled);
    void toggle_dark_mode();

    AppPage current_page() const;
    void set_current_page(AppPage page);

private:
    bool dark_mode_ = true;
    AppPage current_page_ = AppPage::Menu;
};

} // namespace model
