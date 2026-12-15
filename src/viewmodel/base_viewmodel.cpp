/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD (modifications)
 *
 * SPDX-License-Identifier: MIT
 */

#include "base_viewmodel.h"

#include "linux_input.h"

#include <cstdio>

namespace viewmodel {
namespace {

int page_to_int(model::AppPage page) {
    return static_cast<int>(page);
}

constexpr uint32_t kPollPeriodMs = 50;
constexpr uint32_t kStatusEveryTicks = 5;  // 250 ms

} // namespace

BaseViewModel::BaseViewModel()
    : title_subject_(model_.app_title()),
      dark_mode_subject_(model_.dark_mode()),
      current_page_subject_(page_to_int(model_.current_page())),
      quit_requested_subject_(false),
      notice_subject_(0),
      log_version_subject_(0),
      stations_version_subject_(0),
      status_version_subject_(0),
      settings_version_subject_(0),
      spectrum_version_subject_(0) {
    publish_title();
}

BaseViewModel::~BaseViewModel() {
    if (poll_timer_) {
        lv_timer_delete(poll_timer_);
        poll_timer_ = nullptr;
    }
}

lv_subject_t* BaseViewModel::title_subject() { return title_subject_.native(); }
lv_subject_t* BaseViewModel::dark_mode_subject() { return dark_mode_subject_.native(); }
lv_subject_t* BaseViewModel::current_page_subject() { return current_page_subject_.native(); }
lv_subject_t* BaseViewModel::quit_requested_subject() { return quit_requested_subject_.native(); }
lv_subject_t* BaseViewModel::notice_subject() { return notice_subject_.native(); }
lv_subject_t* BaseViewModel::log_version_subject() { return log_version_subject_.native(); }
lv_subject_t* BaseViewModel::stations_version_subject() { return stations_version_subject_.native(); }
lv_subject_t* BaseViewModel::status_version_subject() { return status_version_subject_.native(); }
lv_subject_t* BaseViewModel::settings_version_subject() { return settings_version_subject_.native(); }
lv_subject_t* BaseViewModel::spectrum_version_subject() { return spectrum_version_subject_.native(); }

bool BaseViewModel::is_dark_mode() const {
    return model_.dark_mode();
}

void BaseViewModel::set_dark_mode(bool enabled) {
    model_.set_dark_mode(enabled);
    publish_all();
}

void BaseViewModel::toggle_dark_mode() {
    model_.toggle_dark_mode();
    publish_all();
}

model::AppPage BaseViewModel::current_page() const {
    return model_.current_page();
}

void BaseViewModel::show_page(model::AppPage page) {
    if (page == model::AppPage::Settings) {
        settings_scope_ = model::SettingsScope::Common;
        has_settings_return_page_ = false;
    }
    if (page == model_.current_page()) {
        publish_title();
        return;
    }
    model_.set_current_page(page);
    publish_all();
}

void BaseViewModel::show_settings(model::SettingsScope scope, model::AppPage return_page) {
    settings_scope_ = scope;
    settings_return_page_ = return_page;
    has_settings_return_page_ = true;
    if (model_.current_page() == model::AppPage::Settings) {
        publish_title();
        return;
    }
    model_.set_current_page(model::AppPage::Settings);
    publish_all();
}

void BaseViewModel::step_page(int delta) {
    const int n = model::kNavPageCount;
    const int cur = model::nav_index(model_.current_page());
    const int next = ((cur + delta) % n + n) % n;
    show_page(static_cast<model::AppPage>(next));
}

void BaseViewModel::request_quit() {
    quit_requested_subject_.set(true);
}

void BaseViewModel::notify(const std::string& text) {
    notice_text_ = text;
    notice_subject_.set(notice_subject_.value() + 1);
}

void BaseViewModel::publish_all() {
    publish_title();
    dark_mode_subject_.set(model_.dark_mode());
    current_page_subject_.set(page_to_int(model_.current_page()));
}

void BaseViewModel::publish_title() {
    char title[40];
    const bool sim = runtime_ && runtime_->simulated();
    const char* name = model_.current_page() == model::AppPage::Settings
                           ? model::settings_scope_name(settings_scope_)
                           : model::page_name(model_.current_page());
    std::snprintf(title, sizeof(title), "%s%s", name, sim ? "*" : "");
    title_subject_.set(title);
}

void BaseViewModel::attach_runtime(platform::runtime::RadioRuntime* runtime) {
    runtime_ = runtime;
    if (!poll_timer_) {
        poll_timer_ = lv_timer_create(poll_timer_cb, kPollPeriodMs, this);
    }
    publish_title();
}

const igate::Settings& BaseViewModel::settings() const {
    return runtime_ ? runtime_->settings() : fallback_settings_;
}

void BaseViewModel::update_settings(const igate::Settings& settings) {
    if (runtime_) {
        runtime_->apply_settings(settings);
    } else {
        fallback_settings_ = settings;
    }
    settings_version_subject_.set(settings_version_subject_.value() + 1);
    if (settings_listener_) {
        settings_listener_();
    }
}

void BaseViewModel::beacon_now() {
    if (runtime_) {
        runtime_->core().beacon_now();
    }
}

void BaseViewModel::clear_log() {
    if (runtime_) {
        runtime_->core().clear_log();
    }
}

void BaseViewModel::clear_stations() {
    if (runtime_) {
        runtime_->core().clear_stations();
    }
}

void BaseViewModel::reprobe_hardware() {
    if (runtime_) {
        runtime_->reprobe_cap();
        status_version_subject_.set(status_version_subject_.value() + 1);
    }
}

void BaseViewModel::start_rtl_scanner(const platform::scan::ScanConfig& config) {
    if (!runtime_) return;
    const auto hw = runtime_->hw_status();
    const bool was_receiving = settings().vhf_enabled && runtime_->active_tool() != platform::runtime::Tool::RtlScanner &&
                               (hw.rtlsdr_present || hw.simulated);
    spectrum_ = ::scan::Spectrum{};
    runtime_->start_rtl_scanner(config);
    if (was_receiving) {
        notify("APRS VHF paused while scanning");
    }
    spectrum_version_subject_.set(spectrum_version_subject_.value() + 1);
}

void BaseViewModel::start_adsb() {
    if (!runtime_) return;
    const auto hw = runtime_->hw_status();
    const bool was_receiving = settings().vhf_enabled && runtime_->active_tool() != platform::runtime::Tool::RtlScanner &&
                               runtime_->active_tool() != platform::runtime::Tool::Adsb &&
                               (hw.rtlsdr_present || hw.simulated);
    runtime_->start_adsb();
    if (was_receiving) {
        notify("APRS VHF paused while ADS-B runs");
    }
}

bool BaseViewModel::start_mesh(int preset_index) {
    if (!runtime_) return false;
    const bool ok = runtime_->start_mesh(preset_index);
    if (ok && settings().lora_enabled) {
        notify("LoRa-APRS paused while the decoder runs");
    }
    return ok;
}

void BaseViewModel::start_subghz(const platform::scan::ScanConfig& config) {
    if (!runtime_) return;
    spectrum_ = ::scan::Spectrum{};
    runtime_->start_subghz(config);
    spectrum_version_subject_.set(spectrum_version_subject_.value() + 1);
}

void BaseViewModel::stop_tool() {
    if (!runtime_) return;
    const auto hw = runtime_->hw_status();
    const auto tool = runtime_->active_tool();
    const bool resumes_vhf = (tool == platform::runtime::Tool::RtlScanner || tool == platform::runtime::Tool::Adsb) &&
                             settings().vhf_enabled &&
                             (hw.rtlsdr_present || hw.simulated);
    const bool resumes_lora = tool == platform::runtime::Tool::Mesh && settings().lora_enabled;
    runtime_->stop_tool();
    if (resumes_vhf) {
        notify("APRS VHF receiver resumed");
    } else if (resumes_lora) {
        notify("LoRa-APRS resumed");
    }
}

void BaseViewModel::set_text_entry(bool enabled) {
    platform::set_text_entry_mode(enabled);
}

void BaseViewModel::set_settings_listener(std::function<void()> listener) {
    settings_listener_ = std::move(listener);
}

void BaseViewModel::poll_timer_cb(lv_timer_t* timer) {
    auto* self = static_cast<BaseViewModel*>(lv_timer_get_user_data(timer));
    if (self) {
        self->poll();
    }
}

void BaseViewModel::poll() {
    if (!runtime_) {
        return;
    }
    runtime_->poll();
    if (const std::string alert = runtime_->take_emergency_alert(); !alert.empty()) {
        notify(alert);
    }
    const auto& core = runtime_->core();
    if (core.log_version() != seen_log_version_) {
        seen_log_version_ = core.log_version();
        log_version_subject_.set(static_cast<int32_t>(seen_log_version_ & 0x7FFFFFFF));
    }
    if (core.station_version() != seen_station_version_) {
        seen_station_version_ = core.station_version();
        stations_version_subject_.set(static_cast<int32_t>(seen_station_version_ & 0x7FFFFFFF));
    }
    if (runtime_->latest_spectrum(spectrum_, spectrum_.sequence)) {
        spectrum_version_subject_.set(spectrum_version_subject_.value() + 1);
    }
    if (++poll_ticks_ >= kStatusEveryTicks) {
        poll_ticks_ = 0;
        status_version_subject_.set(status_version_subject_.value() + 1);
    }
}

} // namespace viewmodel
