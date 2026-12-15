/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD (modifications)
 *
 * SPDX-License-Identifier: MIT
 */

#include "base_model.h"

namespace model {

const char* settings_scope_name(SettingsScope scope) {
    switch (scope) {
        case SettingsScope::Common: return "Settings";
        case SettingsScope::Aprs: return "APRS Settings";
        case SettingsScope::Lora: return "LoRa Settings";
        case SettingsScope::Beacon: return "Beacon Settings";
    }
    return "Settings";
}

const char* page_name(AppPage page) {
    switch (page) {
        case AppPage::Menu: return "RadioSwiss";
        case AppPage::Aprs: return "APRS VHF";
        case AppPage::Lora: return "LoRa-APRS";
        case AppPage::Stations: return "Stations";
        case AppPage::Settings: return "Settings";
        case AppPage::Map: return "Map";
        case AppPage::Beacon: return "Beacon";
        case AppPage::Scanner: return "Scanner";
        case AppPage::SubGhz: return "Sub-GHz";
        case AppPage::Hardware: return "Hardware";
        case AppPage::Adsb: return "ADS-B";
        case AppPage::Mesh: return "LoRa Decoder";
    }
    return "?";
}

int nav_index(AppPage page) {
    const int i = static_cast<int>(page);
    return i < kNavPageCount ? i : 0;
}

const char* BaseModel::app_title() const {
    return "RadioSwiss";
}

bool BaseModel::dark_mode() const {
    return dark_mode_;
}

void BaseModel::set_dark_mode(bool enabled) {
    dark_mode_ = enabled;
}

void BaseModel::toggle_dark_mode() {
    dark_mode_ = !dark_mode_;
}

AppPage BaseModel::current_page() const {
    return current_page_;
}

void BaseModel::set_current_page(AppPage page) {
    current_page_ = page;
}

} // namespace model
