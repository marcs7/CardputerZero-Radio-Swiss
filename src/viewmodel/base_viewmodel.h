/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD (modifications)
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "subjects.h"
#include "base_model.h"
#include "runtime/radio_runtime.h"

#include "lvgl.h"

#include <functional>
#include <string>

namespace viewmodel {

class BaseViewModel {
public:
    BaseViewModel();
    ~BaseViewModel();

    BaseViewModel(const BaseViewModel&) = delete;
    BaseViewModel& operator=(const BaseViewModel&) = delete;

    // ---- template-level state ----
    lv_subject_t* title_subject();
    lv_subject_t* dark_mode_subject();
    lv_subject_t* current_page_subject();
    lv_subject_t* quit_requested_subject();

    bool is_dark_mode() const;
    void set_dark_mode(bool enabled);
    void toggle_dark_mode();

    model::AppPage current_page() const;
    void show_page(model::AppPage page);
    void show_settings(model::SettingsScope scope, model::AppPage return_page);
    model::SettingsScope settings_scope() const { return settings_scope_; }
    model::AppPage settings_return_page() const { return settings_return_page_; }
    bool has_settings_return_page() const { return has_settings_return_page_; }
    void step_page(int delta);  // along the tab bar, wraps around
    void request_quit();

    // Main menu cursor, kept while visiting a module.
    int menu_index() const { return menu_index_; }
    void set_menu_index(int index) { menu_index_ = index; }

    // Short user notices shown as a toast (e.g. "APRS VHF paused").
    lv_subject_t* notice_subject();
    const std::string& notice_text() const { return notice_text_; }
    void notify(const std::string& text);

    // ---- radio services ----
    // Attaches the runtime (owned by the application) and starts polling it.
    void attach_runtime(platform::runtime::RadioRuntime* runtime);
    platform::runtime::RadioRuntime* runtime() { return runtime_; }
    const igate::Core* core() const { return runtime_ ? &runtime_->core() : nullptr; }

    lv_subject_t* log_version_subject();       // new / cleared packets
    lv_subject_t* stations_version_subject();  // heard list changed
    lv_subject_t* status_version_subject();    // ~4 Hz
    lv_subject_t* settings_version_subject();  // settings changed
    lv_subject_t* spectrum_version_subject();  // new scanner sweep

    const igate::Settings& settings() const;
    // Applies (and persists through the listener) new settings.
    void update_settings(const igate::Settings& settings);
    void beacon_now();
    void clear_log();
    void clear_stations();
    void reprobe_hardware();

    // Scanners (RTL-SDR pauses the APRS VHF receiver while it runs).
    void start_rtl_scanner(const platform::scan::ScanConfig& config);
    void start_subghz(const platform::scan::ScanConfig& config);
    void stop_tool();
    // ADS-B on the RTL-SDR (pauses APRS VHF), Meshtastic receiver on the LoRa cap.
    void start_adsb();
    bool start_mesh(int preset_index);
    const ::scan::Spectrum& spectrum() const { return spectrum_; }

    // Text entry mode: disables the arrow aliases on F/Z/X/C so they can be typed.
    void set_text_entry(bool enabled);

    // Called after any user-driven settings/theme change (persistence hook).
    void set_settings_listener(std::function<void()> listener);

private:
    void publish_all();
    void publish_title();
    static void poll_timer_cb(lv_timer_t* timer);
    void poll();

    model::BaseModel model_;
    model::SettingsScope settings_scope_{model::SettingsScope::Common};
    model::AppPage settings_return_page_{model::AppPage::Menu};
    bool has_settings_return_page_{false};
    reactive::StringSubject<40> title_subject_;
    reactive::BoolSubject dark_mode_subject_;
    reactive::IntSubject current_page_subject_;
    reactive::BoolSubject quit_requested_subject_;
    reactive::IntSubject notice_subject_;
    reactive::IntSubject log_version_subject_;
    reactive::IntSubject stations_version_subject_;
    reactive::IntSubject status_version_subject_;
    reactive::IntSubject settings_version_subject_;
    reactive::IntSubject spectrum_version_subject_;

    platform::runtime::RadioRuntime* runtime_{nullptr};
    igate::Settings fallback_settings_;
    lv_timer_t* poll_timer_{nullptr};
    uint32_t poll_ticks_{0};
    uint64_t seen_log_version_{0};
    uint64_t seen_station_version_{0};
    ::scan::Spectrum spectrum_;
    std::string notice_text_;
    int menu_index_{0};
    std::function<void()> settings_listener_;
};

} // namespace viewmodel
