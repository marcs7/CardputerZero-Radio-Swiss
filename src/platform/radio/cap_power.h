/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * 5 V rail of the CardputerZero EXT header (feeds the Cap modules), exposed as
 * the LED node /sys/class/leds/ext_5v_out/brightness. Off by default: switched on
 * while a cap is in use and restored afterwards.
 */

#pragma once

#include <cstdint>
#include <string>

namespace platform::radio {

class CapPower {
public:
    CapPower() = default;
    ~CapPower() { restore(); }
    CapPower(const CapPower&) = delete;
    CapPower& operator=(const CapPower&) = delete;

    // Turns the rail on (waits `settle_ms` when it was off). Empty path = no-op.
    bool on(const std::string& path, uint32_t settle_ms, std::string& error);
    // Puts back the previous value (only if on() changed it).
    void restore();

private:
    std::string path_;
    std::string saved_;
};

// Current state of the rail: 1 on, 0 off, -1 unknown.
int cap_power_state(const std::string& path);

} // namespace platform::radio
