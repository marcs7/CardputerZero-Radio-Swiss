/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD (modifications)
 *
 * SPDX-License-Identifier: MIT
 */

#include "screen_manager.h"

#include "adsb_screen.h"
#include "beacon_screen.h"
#include "hardware_screen.h"
#include "heard_screen.h"
#include "linux_input.h"
#include "log_screen.h"
#include "menu_screen.h"
#include "mesh_screen.h"
#include "radar_screen.h"
#include "scanner_screen.h"
#include "settings_screen.h"

namespace app {
namespace {

void flush_requested_page_async(void* user_data) {
    auto* manager = static_cast<ScreenManager*>(user_data);
    if (manager) {
        manager->flush_requested_page();
    }
}

void current_page_observer(lv_observer_t* observer, lv_subject_t* subject) {
    auto* manager = static_cast<ScreenManager*>(lv_observer_get_target(observer));
    if (manager) {
        manager->request_page(static_cast<model::AppPage>(lv_subject_get_int(subject)));
    }
}

} // namespace

ScreenManager::ScreenManager(viewmodel::BaseViewModel& view_model, AssetManager& assets)
    : view_model_(view_model), assets_(assets) {}

ScreenManager::~ScreenManager() {
    platform::clear_screen_key_listener(screen_key_listener, this);
    lv_async_call_cancel(flush_requested_page_async, this);
    if (page_observer_) {
        lv_observer_remove(page_observer_);
        page_observer_ = nullptr;
    }
}

void ScreenManager::start() {
    if (page_observer_) {
        return;
    }
    platform::set_screen_key_listener(screen_key_listener, this);
    page_observer_ = lv_subject_add_observer_with_target(view_model_.current_page_subject(),
                                                         current_page_observer, this, nullptr);
}

void ScreenManager::request_page(model::AppPage page) {
    requested_page_ = page;
    if (page_switch_scheduled_) {
        return;
    }
    page_switch_scheduled_ = lv_async_call(flush_requested_page_async, this) == LV_RESULT_OK;
}

void ScreenManager::flush_requested_page() {
    page_switch_scheduled_ = false;
    if (has_loaded_page_ && requested_page_ == loaded_page_) {
        return;
    }
    load_page(requested_page_);
}

void ScreenManager::load_page(model::AppPage page) {
    std::unique_ptr<screen::BaseScreen> next;
    switch (page) {
        case model::AppPage::Menu: next = std::make_unique<screen::MenuScreen>(view_model_, assets_); break;
        case model::AppPage::Aprs:
            next = std::make_unique<screen::LogScreen>(view_model_, assets_, screen::LogScreen::Mode::Aprs);
            break;
        case model::AppPage::Lora:
            next = std::make_unique<screen::LogScreen>(view_model_, assets_, screen::LogScreen::Mode::Lora);
            break;
        case model::AppPage::Stations: next = std::make_unique<screen::HeardScreen>(view_model_, assets_); break;
        case model::AppPage::Settings: next = std::make_unique<screen::SettingsScreen>(view_model_, assets_); break;
        case model::AppPage::Map: next = std::make_unique<screen::RadarScreen>(view_model_, assets_); break;
        case model::AppPage::Beacon: next = std::make_unique<screen::BeaconScreen>(view_model_, assets_); break;
        case model::AppPage::Scanner:
            next = std::make_unique<screen::ScannerScreen>(view_model_, assets_, screen::ScannerScreen::Mode::Rtl);
            break;
        case model::AppPage::SubGhz:
            next = std::make_unique<screen::ScannerScreen>(view_model_, assets_, screen::ScannerScreen::Mode::SubGhz);
            break;
        case model::AppPage::Hardware: next = std::make_unique<screen::HardwareScreen>(view_model_, assets_); break;
        case model::AppPage::Adsb: next = std::make_unique<screen::AdsbScreen>(view_model_, assets_); break;
        case model::AppPage::Mesh: next = std::make_unique<screen::MeshScreen>(view_model_, assets_); break;
    }
    if (!next || !next->root()) {
        return;
    }
    lv_screen_load(next->root());
    current_screen_ = std::move(next);
    loaded_page_ = page;
    has_loaded_page_ = true;
}

lv_obj_t* ScreenManager::current_screen() const {
    return current_screen_ ? current_screen_->root() : nullptr;
}

bool ScreenManager::screen_key_listener(uint32_t key, const char*, bool long_pressed, void* user_data) {
    auto* self = static_cast<ScreenManager*>(user_data);
    if (!self) {
        return false;
    }
    auto& vm = self->view_model_;
    if (self->current_screen_ && !self->page_switch_scheduled_ &&
        self->current_screen_->handle_key(key, long_pressed)) {
        return true;
    }
    if (long_pressed) {
        return false;
    }
    switch (key) {
        case LV_KEY_ESC:
            // Modules go back to the main menu; on the menu ESC only arms hold-to-exit.
            if (vm.current_page() != model::AppPage::Menu) {
                vm.show_page(vm.current_page() == model::AppPage::Settings && vm.has_settings_return_page()
                                 ? vm.settings_return_page()
                                 : model::AppPage::Menu);
                return true;
            }
            return false;
        case LV_KEY_NEXT: vm.step_page(+1); return true;
        case LV_KEY_PREV: vm.step_page(-1); return true;
        default: return false;
    }
}

} // namespace app
