/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "mesh_screen.h"

#include "aprs_parse.h"
#include "bindings.h"
#include "meshtastic.h"
#include "packet_log.h"
#include "screen_utils.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <vector>

namespace screen {
namespace {

double clock_s() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string age_text(double s) {
    char b[16];
    if (s < 60) std::snprintf(b, sizeof(b), "%.0fs", s);
    else if (s < 3600) std::snprintf(b, sizeof(b), "%.0fm", s / 60);
    else std::snprintf(b, sizeof(b), "%.0fh", s / 3600);
    return b;
}

std::vector<std::size_t> nodes_by_recent(const mesh::Tracker& t) {
    std::vector<std::size_t> idx(t.nodes().size());
    for (std::size_t i = 0; i < idx.size(); ++i) idx[i] = i;
    std::sort(idx.begin(), idx.end(),
              [&](std::size_t a, std::size_t b) { return t.nodes()[a].last_heard_s > t.nodes()[b].last_heard_s; });
    return idx;
}

} // namespace

MeshScreen::MeshScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : BaseScreen(view_model, assets) {
    init();
    auto* rt = view_model.runtime();
    start(rt ? rt->mesh_preset() : 0);
}

MeshScreen::~MeshScreen() {
    view_model().stop_tool();
}

void MeshScreen::start(int preset) {
    started_ = view_model().start_mesh(preset);
    selected_ = 0;
    top_ = 0;
    refresh();
}

void MeshScreen::build_content(lv_obj_t* content) {
    auto& vm = view_model();
    const auto* small = ui::font(assets(), 12);
    const auto* bold = ui::font(assets(), 12, true);
    const auto* tiny = ui::font(assets(), 10);
    const auto* tiny_bold = ui::font(assets(), 10, true);
    header1_ = ui::label(content, tiny_bold, 6, 1, 308, LV_LABEL_LONG_DOT);
    header2_ = ui::label(content, tiny, 6, 13, 308, LV_LABEL_LONG_DOT);
    for (std::size_t i = 0; i < kRows; ++i) {
        auto* row = ui::panel(content, 2, 28 + static_cast<int32_t>(i) * 16, 316, 16);
        lv_obj_set_style_radius(row, 3, 0);
        rows_[i] = row;
        left_[i] = ui::label(row, bold, 4, 1, 64, LV_LABEL_LONG_DOT);
        mid_[i] = ui::label(row, small, 70, 1, 206, LV_LABEL_LONG_DOT);
        right_[i] = ui::label(row, small, 278, 1, 34);
        lv_obj_set_style_text_align(right_[i], LV_TEXT_ALIGN_RIGHT, 0);
    }
    detail_ = lv_obj_create(content);
    lv_obj_remove_style_all(detail_);
    lv_obj_set_size(detail_, 320, view::kScreenHeight - view::kTitleBarHeight - view::kNavBarHeight);
    lv_obj_set_style_bg_opa(detail_, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(detail_, 6, 0);
    lv_obj_set_style_pad_ver(detail_, 2, 0);
    lv_obj_set_scroll_dir(detail_, LV_DIR_VER);
    detail_label_ = lv_label_create(detail_);
    lv_obj_set_width(detail_label_, 300);
    lv_label_set_long_mode(detail_label_, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(detail_label_, small, 0);
    lv_obj_add_flag(detail_, LV_OBJ_FLAG_HIDDEN);
    reactive::observe_obj(content, vm.status_version_subject(), refresh_cb, this);
    reactive::observe_obj(content, vm.dark_mode_subject(), refresh_cb, this);
}

std::size_t MeshScreen::item_count() const {
    auto* rt = const_cast<MeshScreen*>(this)->view_model().runtime();
    if (!rt) return 0;
    if (view_ == Nodes) return rt->mesh().nodes().size();
    if (view_ == Messages) return rt->mesh().messages().size();
    return rt->mesh_packets().entries().size();
}

void MeshScreen::refresh() {
    if (!header1_) return;
    auto& vm = view_model();
    auto* rt = vm.runtime();
    if (!rt) return;
    const auto colors = view::palette(vm.is_dark_mode());
    const auto& t = rt->mesh();
    std::size_t np = 0;
    const auto* presets = mesh::presets(np);
    const auto& p = presets[static_cast<std::size_t>(rt->mesh_preset()) % np];
    char buf[160];
    lv_color_t c1 = colors.text;
    if (!started_) {
        std::snprintf(buf, sizeof(buf), "< %s >  %s", p.label,
                      rt->lora_available() ? "invalid [mesh] psk in the config" : "needs the Cap LoRa-1262");
        c1 = colors.error;
    } else {
        const auto l = rt->lora_status();
        using platform::radio::LoraState;
        const bool ok = l.state == LoraState::Listening || l.state == LoraState::Transmitting;
        char state[48];
        if (ok && l.noise_dbm < 0) std::snprintf(state, sizeof(state), "RX %.0fdBm", l.noise_dbm);
        else std::snprintf(state, sizeof(state), "%s", ok ? "RX" : (l.error.empty() ? platform::radio::lora_state_name(l.state) : l.error.c_str()));
        std::snprintf(buf, sizeof(buf), "< %s >  %s SF%u %s", p.label, ui::mhz(p.freq_hz).c_str(), p.spreading_factor, state);
        c1 = ok ? colors.success : (l.state == LoraState::Error ? colors.error : colors.warning);
    }
    lv_label_set_text(header1_, buf);
    lv_obj_set_style_text_color(header1_, c1, 0);
    const auto& log = rt->mesh_packets();
    static const char* kViewNames[] = {"PACKETS", "MESSAGES", "NODES"};
    std::snprintf(buf, sizeof(buf), "%s  %u rx  MT %u MC %u LW %u raw %u  N view", kViewNames[view_], log.total(),
                  log.count(decoder::Protocol::Meshtastic), log.count(decoder::Protocol::MeshCore),
                  log.count(decoder::Protocol::LoRaWAN), log.count(decoder::Protocol::Raw));
    lv_label_set_text(header2_, buf);
    lv_obj_set_style_text_color(header2_, colors.text, 0);
    lv_obj_set_style_text_opa(header2_, LV_OPA_80, 0);

    const std::size_t n = item_count();
    if (selected_ >= n) selected_ = n ? n - 1 : 0;
    if (selected_ < top_) top_ = selected_;
    if (selected_ >= top_ + kRows) top_ = selected_ - kRows + 1;
    const auto* core = vm.core();
    const auto me = core ? core->own_position() : igate::OwnPosition{};
    const double now = clock_s();
    const auto order = nodes_by_recent(t);
    for (std::size_t r = 0; r < kRows; ++r) {
        const std::size_t k = top_ + r;
        if (k >= n) {
            if (n == 0 && r == 0) {
                lv_obj_remove_flag(rows_[0], LV_OBJ_FLAG_HIDDEN);
                lv_obj_set_style_bg_opa(rows_[0], LV_OPA_TRANSP, 0);
                lv_label_set_text(left_[0], "");
                lv_label_set_text(right_[0], "");
                lv_label_set_text(mid_[0], view_ == Nodes      ? "No Meshtastic nodes heard yet"
                                           : view_ == Messages ? "No Meshtastic text messages yet"
                                                               : "Listening, no packets yet...");
                lv_obj_set_style_text_color(mid_[0], colors.text_disabled, 0);
                continue;
            }
            lv_obj_add_flag(rows_[r], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_remove_flag(rows_[r], LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_bg_color(rows_[r], colors.primary, 0);
        lv_obj_set_style_bg_opa(rows_[r], k == selected_ ? LV_OPA_30 : LV_OPA_TRANSP, 0);
        lv_obj_set_style_text_color(left_[r], colors.primary, 0);
        lv_obj_set_style_text_color(mid_[r], colors.text, 0);
        lv_obj_set_style_text_color(right_[r], colors.text, 0);
        if (view_ == Packets) {
            const auto& e = rt->mesh_packets().entries();
            const auto& pk = e[e.size() - 1 - k];  // newest first
            lv_label_set_text(left_[r], mesh::protocol_tag(pk.decoded.protocol));
            lv_obj_set_style_text_color(left_[r], pk.crc_error                                       ? colors.error
                                                  : pk.decoded.protocol == decoder::Protocol::Raw ? colors.text_disabled
                                                                                                  : colors.primary,
                                        0);
            lv_label_set_text(mid_[r], pk.decoded.summary.c_str());
            lv_label_set_text(right_[r], age_text(now - pk.time_s).c_str());
        } else if (view_ == Nodes) {
            const auto& node = t.nodes()[order[k]];
            lv_label_set_text(left_[r], t.display_name(node.num).c_str());
            std::string mid = node.long_name.empty() ? mesh::node_id(node.num) : node.long_name;
            if (node.has_position && me.valid) {
                mid += "  " + ui::distance(aprs::distance_km(me.latitude, me.longitude, node.lat, node.lon));
            }
            std::snprintf(buf, sizeof(buf), "  %.0fdBm", node.rssi);
            mid += buf;
            if (node.hops >= 0) mid += "  " + std::to_string(node.hops) + "h";
            lv_label_set_text(mid_[r], mid.c_str());
            lv_label_set_text(right_[r], age_text(now - node.last_heard_s).c_str());
        } else {
            const auto& m = t.messages()[t.messages().size() - 1 - k];  // newest first
            lv_label_set_text(left_[r], t.display_name(m.from).c_str());
            const std::string text = m.to == mesh::kBroadcast ? m.text : "> " + t.display_name(m.to) + ": " + m.text;
            lv_label_set_text(mid_[r], text.c_str());
            lv_label_set_text(right_[r], age_text(now - m.time_s).c_str());
        }
    }
    lv_obj_set_style_bg_color(detail_, colors.background, 0);
    lv_obj_set_style_text_color(detail_label_, colors.text, 0);
}

void MeshScreen::open_detail() {
    auto* rt = view_model().runtime();
    if (!rt || selected_ >= item_count()) return;
    const auto& t = rt->mesh();
    std::string s;
    char buf[160];
    if (view_ == Packets) {
        const auto& e = rt->mesh_packets().entries();
        const auto& pk = e[e.size() - 1 - selected_];
        std::snprintf(buf, sizeof(buf), "%s  %zu bytes  %s ago\nRSSI %.0f dBm  SNR %.1f dB%s\n",
                      decoder::protocol_name(pk.decoded.protocol), pk.raw.size(), age_text(clock_s() - pk.time_s).c_str(),
                      pk.rssi, pk.snr, pk.crc_error ? "  CRC ERROR" : "");
        s = buf;
        for (const auto& f : pk.decoded.fields) s += f.key + ": " + f.value + "\n";
        s += "\n";
        for (std::size_t i = 0; i < pk.raw.size(); i += 12) {
            s += decoder::to_hex(pk.raw.data() + i, std::min<std::size_t>(12, pk.raw.size() - i)) + "\n";
        }
    } else if (view_ == Nodes) {
        const auto order = nodes_by_recent(t);
        const auto& n = t.nodes()[order[selected_]];
        s = (n.long_name.empty() ? std::string("(no name yet)") : n.long_name) + "  " + n.short_name + "\n" +
            mesh::node_id(n.num) + "\n";
        std::snprintf(buf, sizeof(buf), "Last heard %s ago, %u packets\nRSSI %.0f dBm  SNR %.1f dB%s\n",
                      age_text(clock_s() - n.last_heard_s).c_str(), n.packets, n.rssi, n.snr,
                      n.hops >= 0 ? ("  hops " + std::to_string(n.hops)).c_str() : "");
        s += buf;
        if (n.has_position) {
            std::snprintf(buf, sizeof(buf), "Position %.5f %.5f %s  %d m\n", n.lat, n.lon,
                          aprs::maidenhead(n.lat, n.lon).c_str(), n.alt_m);
            s += buf;
        }
    } else {
        const auto& m = t.messages()[t.messages().size() - 1 - selected_];
        s = t.display_name(m.from) + " (" + mesh::node_id(m.from) + ")";
        s += m.to == mesh::kBroadcast ? " to all\n" : " to " + t.display_name(m.to) + "\n";
        std::snprintf(buf, sizeof(buf), "%s ago  RSSI %.0f dBm  SNR %.1f dB\n\n", age_text(clock_s() - m.time_s).c_str(),
                      m.rssi, m.snr);
        s += buf;
        s += m.text + "\n";
    }
    s += "\nUP/DOWN scroll  ESC/ENTER close";
    lv_label_set_text(detail_label_, s.c_str());
    lv_obj_remove_flag(detail_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(detail_);
    lv_obj_scroll_to_y(detail_, 0, LV_ANIM_OFF);
}

bool MeshScreen::handle_key(uint32_t key, bool long_pressed) {
    if (!lv_obj_has_flag(detail_, LV_OBJ_FLAG_HIDDEN)) {
        if (key == LV_KEY_ESC || key == LV_KEY_ENTER || key == LV_KEY_BACKSPACE) {
            if (!long_pressed) lv_obj_add_flag(detail_, LV_OBJ_FLAG_HIDDEN);
            return true;
        }
        if (key == LV_KEY_UP) { lv_obj_scroll_by_bounded(detail_, 0, 30, LV_ANIM_ON); return true; }
        if (key == LV_KEY_DOWN) { lv_obj_scroll_by_bounded(detail_, 0, -30, LV_ANIM_ON); return true; }
        return true;
    }
    auto* rt = view_model().runtime();
    switch (key) {
        case LV_KEY_UP:
            if (selected_ > 0) --selected_;
            refresh();
            return true;
        case LV_KEY_DOWN:
            if (selected_ + 1 < item_count()) ++selected_;
            refresh();
            return true;
        default:
            break;
    }
    if (long_pressed) return false;
    switch (key) {
        case LV_KEY_LEFT:
            start((rt ? rt->mesh_preset() : 0) - 1);
            return true;
        case LV_KEY_RIGHT:
            start((rt ? rt->mesh_preset() : 0) + 1);
            return true;
        case LV_KEY_ENTER:
            open_detail();
            return true;
        case 'n':
        case 'N':
            view_ = (view_ + 1) % 3;
            selected_ = top_ = 0;
            refresh();
            return true;
        case 'e':
        case 'E':
            if (rt) rt->clear_mesh();
            selected_ = top_ = 0;
            refresh();
            return true;
        default:
            return false;
    }
}

void MeshScreen::refresh_cb(lv_observer_t* observer, lv_subject_t*) {
    auto* self = static_cast<MeshScreen*>(lv_observer_get_user_data(observer));
    if (self) self->refresh();
}

} // namespace screen
