/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "cap_power.h"

#include <chrono>
#include <fstream>
#include <thread>

namespace platform::radio {

bool CapPower::on(const std::string& path, uint32_t settle_ms, std::string& error) {
    if (path.empty()) {
        return true;
    }
    std::ifstream in(path);
    std::string current;
    if (!(in >> current)) {
        error = "cannot read cap power switch " + path;
        return false;
    }
    if (current == "0") {
        std::ofstream out(path);
        if (!(out << "1" << std::flush)) {
            error = "cannot enable cap 5V power (" + path + ", need gpio group)";
            return false;
        }
        path_ = path;
        saved_ = current;
        std::this_thread::sleep_for(std::chrono::milliseconds(settle_ms));
    }
    return true;
}

void CapPower::restore() {
    if (path_.empty() || saved_.empty()) {
        return;
    }
    std::ofstream out(path_);
    out << saved_ << std::flush;
    path_.clear();
    saved_.clear();
}

int cap_power_state(const std::string& path) {
    std::ifstream in(path);
    int v = -1;
    if (!(in >> v)) {
        return -1;
    }
    return v != 0 ? 1 : 0;
}

} // namespace platform::radio
