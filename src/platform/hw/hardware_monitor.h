/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Hardware detection: RTL-SDR dongle (USB, sysfs), Cap module on the EXT header
 * (Cap LoRa-1262: PI4IOE5V6408 answering on I2C1; Cap CC1101: PARTNUM/VERSION over
 * SPI), network (default route + IPv4), helper programs. USB / network / tools are
 * refreshed by a background thread; the cap is probed on demand, while no radio
 * service owns the SPI bus.
 */

#pragma once

#include "hw_detect.h"
#include "radio/cc1101.h"

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>

namespace platform::hw {

struct HardwareConfig {
    ::hw::CapType cap_mode{::hw::CapType::Unknown};  // Unknown = auto-detect
    std::string usb_root{"/sys/bus/usb/devices"};
    std::string route_file{"/proc/net/route"};
    std::string power_switch{"/sys/class/leds/ext_5v_out/brightness"};
    uint32_t power_on_delay_ms{300};
    std::string lora_i2c{"/dev/i2c-1"};
    int lora_expander_address{0x43};
    radio::Cc1101Config cc1101;
    std::string rtl_fm{"rtl_fm"};
    std::string rtl_power{"rtl_power"};
    std::string rtl_sdr{"rtl_sdr"};
    std::string direwolf{"direwolf"};
    bool simulated{false};
    ::hw::CapType sim_cap{::hw::CapType::Lora1262};
};

struct HardwareStatus {
    bool simulated{false};
    bool rtlsdr_present{false};
    std::string rtlsdr_name;    // "Realtek RTL2838UHIDIR (0bda:2838)"
    ::hw::CapType cap{::hw::CapType::Unknown};
    bool cap_forced{false};
    bool cap_probed{false};
    std::string cap_detail;     // how it was detected / why not
    std::string net_iface;      // interface of the default route
    std::string net_ip;
    bool rtl_fm_found{false};
    bool rtl_power_found{false};
    bool rtl_sdr_found{false};
    bool direwolf_found{false};
    int power_rail{-1};         // EXT 5 V: 1 on, 0 off, -1 unknown
    uint32_t refreshes{0};
};

class HardwareMonitor {
public:
    explicit HardwareMonitor(HardwareConfig config);
    ~HardwareMonitor();

    void start();
    void stop();
    HardwareStatus status() const;
    // Probes the cap now (blocking, ~0.5 s). Radio services must be stopped.
    ::hw::CapType probe_cap();
    void refresh_now();

private:
    void run();
    void refresh();

    HardwareConfig config_;
    std::thread worker_;
    std::atomic<bool> stop_{false};
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    HardwareStatus status_;
};

// IPv4 address of `iface` ("" when none).
std::string interface_ipv4(const std::string& iface);

} // namespace platform::hw
