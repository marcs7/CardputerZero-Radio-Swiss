/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "menu_screen.h"

#include "bindings.h"
#include "screen_utils.h"

#include <chrono>
#include <cstdio>
#include <string>

namespace screen {
namespace {

constexpr int kCols = 5;
constexpr int32_t kTileW = 60;
constexpr int32_t kTileH = 60;

struct TileDef {
    model::AppPage page;
    const char* icon;  // Phosphor-Fill glyph
    const char* name;
};

constexpr TileDef kTileDefs[MenuScreen::kTiles] = {
    {model::AppPage::Aprs, "\uE0F2", "APRS"},          // broadcast
    {model::AppPage::Lora, "\uEBAA", "LoRa"},          // cell tower
    {model::AppPage::Stations, "\uE4D6", "Stations"},  // users
    {model::AppPage::Map, "\uE1D6", "Map"},            // crosshair
    {model::AppPage::Beacon, "\uE316", "Beacon"},      // map pin
    {model::AppPage::Scanner, "\uE802", "Scanner"},    // waveform
    {model::AppPage::SubGhz, "\uE000", "Sub-GHz"},     // pulse
    {model::AppPage::Adsb, "\uE002", "ADS-B"},         // airplane
    {model::AppPage::Mesh, "\uEB58", "Decoder"},       // graph
    {model::AppPage::Hardware, "\uE610", "Hardware"},  // cpu
};

enum class Tone { Off, Busy, Ok, Bad };

lv_color_t tone_color(Tone t, const view::ThemePalette& c) {
    switch (t) {
        case Tone::Ok: return c.success;
        case Tone::Busy: return c.warning;
        case Tone::Bad: return c.error;
        default: return c.text_disabled;
    }
}

} // namespace

MenuScreen::MenuScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : BaseScreen(view_model, assets) {
    tile_selected_.fill(-1);
    init();
}

void MenuScreen::build_content(lv_obj_t* content) {
    auto& vm = view_model();
    const auto* icon_font = assets().load_font("Phosphor-Fill.ttf", 22);
    const auto* name_font = ui::font(assets(), 12, true);
    const auto* tiny = ui::font(assets(), 10);

    for (std::size_t i = 0; i < kTiles; ++i) {
        const int col = static_cast<int>(i) % kCols;
        const int row = static_cast<int>(i) / kCols;
        auto* tile = ui::panel(content, 3 + col * (kTileW + 3), 2 + row * (kTileH + 3), kTileW, kTileH);
        lv_obj_set_style_radius(tile, 6, 0);
        lv_obj_set_style_bg_opa(tile, LV_OPA_COVER, 0);
        lv_obj_add_flag(tile, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_user_data(tile, reinterpret_cast<void*>(static_cast<intptr_t>(i)));
        lv_obj_add_event_cb(tile, tile_clicked_cb, LV_EVENT_CLICKED, this);
        tiles_[i] = tile;

        auto* icon = lv_label_create(tile);
        lv_obj_set_style_bg_opa(icon, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(icon, 0, 0);
        lv_obj_set_style_outline_width(icon, 0, 0);
        lv_obj_set_style_pad_all(icon, 0, 0);
        lv_obj_set_style_text_font(icon, icon_font ? icon_font : &lv_font_montserrat_20, 0);
        lv_label_set_text(icon, icon_font ? kTileDefs[i].icon : LV_SYMBOL_SETTINGS);
        lv_obj_align(icon, LV_ALIGN_TOP_MID, 0, 4);
        icons_[i] = icon;

        names_[i] = ui::label(tile, name_font, 0, 28, kTileW, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_align(names_[i], LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_text(names_[i], kTileDefs[i].name);
        states_[i] = ui::label(tile, tiny, 2, 43, kTileW - 4, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_align(states_[i], LV_TEXT_ALIGN_CENTER, 0);
    }

    reactive::observe_obj(content, vm.status_version_subject(), refresh_cb, this);
    reactive::observe_obj(content, vm.dark_mode_subject(), refresh_cb, this);
    reactive::observe_obj(content, vm.settings_version_subject(), refresh_cb, this);
    refresh();
}

void MenuScreen::refresh() {
    auto& vm = view_model();
    const auto colors = view::palette(vm.is_dark_mode());
    const int sel = vm.menu_index();
    std::string state[kTiles];
    Tone tone[kTiles] = {};

    if (auto* rt = vm.runtime()) {
        const auto& s = rt->settings();
        const auto& core = rt->core();
        const auto& st = core.stats();
        const auto hw = rt->hw_status();
        char buf[48];
        // APRS VHF
        if (rt->vhf_paused()) {
            state[0] = "paused";
            tone[0] = Tone::Busy;
        } else if (!s.vhf_enabled) {
            state[0] = "off";
        } else {
            const auto v = rt->vhf_status();
            using platform::vhf::VhfState;
            if (v.state == VhfState::Running) {
                std::snprintf(buf, sizeof(buf), "RX %u", st.vhf_rx);
                state[0] = buf;
                tone[0] = Tone::Ok;
            } else if (v.retry_gave_up) {
                state[0] = "gave up";
                tone[0] = Tone::Bad;
            } else if (v.state == VhfState::Error) {
                state[0] = hw.rtlsdr_present || hw.simulated ? "error" : "no SDR";
                tone[0] = Tone::Bad;
            } else {
                state[0] = "starting";
                tone[0] = Tone::Busy;
            }
        }
        // LoRa
        if (!rt->lora_available()) {
            state[1] = rt->cap() == ::hw::CapType::Cc1101 ? "CC1101" : "no cap";
        } else if (!s.lora_enabled) {
            state[1] = "off";
        } else {
            const auto l = rt->lora_status();
            using platform::radio::LoraState;
            if (l.state == LoraState::Listening || l.state == LoraState::Transmitting) {
                std::snprintf(buf, sizeof(buf), "RX%u TX%u%s", st.lora_rx, l.tx, s.lora_digipeater ? " D" : "");
                state[1] = buf;
                tone[1] = Tone::Ok;
            } else if (l.state == LoraState::Error) {
                state[1] = "error";
                tone[1] = Tone::Bad;
            } else {
                state[1] = "starting";
                tone[1] = Tone::Busy;
            }
        }
        // Stations / map
        std::size_t with_pos = 0;
        for (const auto& station : core.stations()) {
            if (station.has_position) ++with_pos;
        }
        std::snprintf(buf, sizeof(buf), "%zu", core.stations().size());
        state[2] = buf;
        tone[2] = core.stations().empty() ? Tone::Off : Tone::Ok;
        const auto me = core.own_position();
        std::snprintf(buf, sizeof(buf), "%zu", with_pos);
        state[3] = me.valid ? buf : "no pos.";
        tone[3] = me.valid ? (with_pos ? Tone::Ok : Tone::Off) : Tone::Busy;
        // Beacon
        if (!igate::callsign_configured(s)) {
            state[4] = "no call";
            tone[4] = Tone::Bad;
        } else if (!me.valid) {
            state[4] = s.position_source == igate::PositionSource::Gps ? "wait GPS" : "no pos.";
            tone[4] = Tone::Busy;
        } else if (core.smart_beacon_active()) {
            state[4] = "smart";
            tone[4] = Tone::Ok;
        } else {
            const auto now = std::chrono::steady_clock::now();
            const int is_s = core.seconds_to_is_beacon(now);
            const int lr_s = core.seconds_to_lora_beacon(now);
            const int next = is_s < 0 ? lr_s : (lr_s < 0 ? is_s : std::min(is_s, lr_s));
            state[4] = next >= 0 ? ui::duration(next) : "off";
            tone[4] = next >= 0 ? Tone::Ok : Tone::Off;
        }
        if (me.from_gps && state[4].size() < 6) state[4] += " GPS";
        // Scanner
        if (rt->active_tool() == platform::runtime::Tool::RtlScanner) {
            state[5] = "scanning";
            tone[5] = Tone::Ok;
        } else {
            state[5] = hw.rtlsdr_present || hw.simulated ? "ready" : "no SDR";
            tone[5] = hw.rtlsdr_present || hw.simulated ? Tone::Off : Tone::Bad;
        }
        // Sub-GHz
        if (rt->active_tool() == platform::runtime::Tool::SubGhz) {
            state[6] = "scanning";
            tone[6] = Tone::Ok;
        } else {
            state[6] = rt->subghz_available() ? "ready" : "no cap";
            tone[6] = rt->subghz_available() ? Tone::Off : Tone::Bad;
        }
        // ADS-B / Meshtastic
        if (rt->active_tool() == platform::runtime::Tool::Adsb) {
            state[7] = "running";
            tone[7] = Tone::Ok;
        } else {
            state[7] = hw.rtlsdr_present || hw.simulated ? "ready" : "no SDR";
            tone[7] = hw.rtlsdr_present || hw.simulated ? Tone::Off : Tone::Bad;
        }
        if (rt->active_tool() == platform::runtime::Tool::Mesh) {
            state[8] = "running";
            tone[8] = Tone::Ok;
        } else {
            state[8] = rt->lora_available() ? "ready" : "no cap";
            tone[8] = rt->lora_available() ? Tone::Off : Tone::Bad;
        }
        // Hardware
        const bool sdr = hw.rtlsdr_present || hw.simulated;
        const char* cap = rt->cap() == ::hw::CapType::Lora1262 ? "LoRa"
                          : rt->cap() == ::hw::CapType::Cc1101 ? "CC1101"
                                                               : nullptr;
        state[9] = sdr && cap ? std::string("SDR+") + cap : sdr ? "SDR" : cap ? std::string(cap) : "none";
        tone[9] = Tone::Off;
    }

    for (std::size_t i = 0; i < kTiles; ++i) {
        const bool selected = static_cast<int>(i) == sel;
        // Only touch a style/label when it actually changes: refresh() runs on every
        // status tick (~4 Hz) and every setter invalidates the area, which would make
        // the UI repaint the whole screen continuously and pin one CPU core.
        if (tile_selected_[i] != selected) {
            tile_selected_[i] = selected;
            lv_obj_set_style_bg_color(tiles_[i], selected ? colors.primary : colors.button, 0);
            lv_obj_set_style_bg_opa(tiles_[i], selected ? LV_OPA_30 : LV_OPA_COVER, 0);
            lv_obj_set_style_border_width(tiles_[i], selected ? 2 : 1, 0);
            lv_obj_set_style_border_color(tiles_[i], selected ? colors.primary : colors.border, 0);
            lv_obj_set_style_text_color(icons_[i], selected ? colors.primary : colors.text, 0);
        }
        if (state_label_text_[i] != state[i]) {
            state_label_text_[i] = state[i];
            lv_label_set_text(states_[i], state[i].c_str());
        }
        const lv_color_t state_color = tone[i] == Tone::Off ? colors.text : tone_color(tone[i], colors);
        const lv_opa_t state_opa = tone[i] == Tone::Off ? LV_OPA_60 : LV_OPA_COVER;
        // lv_color_t has no operator!=, compare the raw pixel value instead.
        const uint32_t state_px = lv_color_to_u32(state_color);
        if (state_color_px_[i] != state_px || state_opa_full_[i] != state_opa) {
            state_color_px_[i] = state_px;
            state_opa_full_[i] = state_opa;
            lv_obj_set_style_text_color(states_[i], state_color, 0);
            lv_obj_set_style_text_opa(states_[i], state_opa, 0);
        }
    }
}

void MenuScreen::open_selected() {
    auto& vm = view_model();
    const int sel = vm.menu_index();
    if (sel >= 0 && sel < static_cast<int>(kTiles)) {
        vm.show_page(kTileDefs[sel].page);
    }
}

bool MenuScreen::handle_key(uint32_t key, bool long_pressed) {
    auto& vm = view_model();
    int sel = vm.menu_index();
    const int n = static_cast<int>(kTiles);
    switch (key) {
        case LV_KEY_LEFT: sel = (sel + n - 1) % n; break;
        case LV_KEY_RIGHT: sel = (sel + 1) % n; break;
        case LV_KEY_UP: sel = (sel + n - kCols) % n; break;
        case LV_KEY_DOWN: sel = (sel + kCols) % n; break;
        case LV_KEY_HOME: sel = 0; break;
        case LV_KEY_ENTER:
            if (!long_pressed) open_selected();
            return true;
        case 't':
        case 'T':
            if (!long_pressed) vm.toggle_dark_mode();
            return true;
        default:
            return false;
    }
    vm.set_menu_index(sel);
    refresh();
    return true;
}

void MenuScreen::tile_clicked_cb(lv_event_t* event) {
    auto* self = static_cast<MenuScreen*>(lv_event_get_user_data(event));
    auto* tile = static_cast<lv_obj_t*>(lv_event_get_current_target(event));
    if (!self || !tile) return;
    self->view_model().set_menu_index(static_cast<int>(reinterpret_cast<intptr_t>(lv_obj_get_user_data(tile))));
    self->open_selected();
}

void MenuScreen::refresh_cb(lv_observer_t* observer, lv_subject_t*) {
    auto* self = static_cast<MenuScreen*>(lv_observer_get_user_data(observer));
    if (self) self->refresh();
}

} // namespace screen
