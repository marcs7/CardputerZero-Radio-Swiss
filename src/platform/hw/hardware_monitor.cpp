/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "hardware_monitor.h"

#include "proc/child_process.h"
#include "radio/cap_power.h"
#include "radio/io_expander.h"

#include <chrono>
#include <cstdio>
#include <cstring>

#if defined(__linux__)
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#endif

namespace platform::hw {

std::string interface_ipv4(const std::string& iface) {
#if defined(__linux__)
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) != 0) return {};
    std::string out;
    for (ifaddrs* a = list; a; a = a->ifa_next) {
        if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET || iface != a->ifa_name) continue;
        char buf[INET_ADDRSTRLEN] = {};
        inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(a->ifa_addr)->sin_addr, buf, sizeof(buf));
        out = buf;
        break;
    }
    freeifaddrs(list);
    return out;
#else
    (void)iface;
    return {};
#endif
}

HardwareMonitor::HardwareMonitor(HardwareConfig config) : config_(std::move(config)) {
    status_.simulated = config_.simulated;
    status_.cap_forced = config_.cap_mode != ::hw::CapType::Unknown;
    status_.cap = config_.cap_mode;
}

HardwareMonitor::~HardwareMonitor() {
    stop();
}

void HardwareMonitor::start() {
    if (worker_.joinable()) return;
    stop_ = false;
    refresh();
    worker_ = std::thread(&HardwareMonitor::run, this);
}

void HardwareMonitor::stop() {
    stop_ = true;
    cv_.notify_all();
    if (worker_.joinable()) worker_.join();
}

HardwareStatus HardwareMonitor::status() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return status_;
}

void HardwareMonitor::refresh_now() {
    refresh();
}

void HardwareMonitor::run() {
    while (!stop_) {
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait_for(lock, std::chrono::seconds(3), [this] { return stop_.load(); });
        }
        if (stop_) break;
        refresh();
    }
}

void HardwareMonitor::refresh() {
    HardwareStatus s = status();
    if (config_.simulated) {
        s.rtlsdr_present = true;
        s.rtlsdr_name = "simulated RTL-SDR";
        s.net_iface = "sim0";
        s.net_ip = "192.0.2.10";
        s.rtl_fm_found = s.rtl_power_found = s.rtl_sdr_found = s.direwolf_found = true;
        s.power_rail = 1;
    } else {
        const auto devices = ::hw::scan_usb(config_.usb_root);
        ::hw::UsbDevice sdr;
        s.rtlsdr_present = ::hw::find_rtlsdr(devices, sdr);
        if (s.rtlsdr_present) {
            char ids[16];
            std::snprintf(ids, sizeof(ids), "%04x:%04x", sdr.vendor, sdr.product);
            std::string name = sdr.manufacturer;
            if (!sdr.product_name.empty()) name += (name.empty() ? "" : " ") + sdr.product_name;
            s.rtlsdr_name = (name.empty() ? std::string("RTL-SDR") : name) + " (" + ids + ")";
        } else {
            s.rtlsdr_name.clear();
        }
        s.net_iface = ::hw::default_route_interface(config_.route_file);
        s.net_ip = s.net_iface.empty() ? std::string() : interface_ipv4(s.net_iface);
        // Tools rarely change: look them up on the first refreshes and then every ~30 s.
        if (s.refreshes % 10 == 0) {
            s.rtl_fm_found = proc::find_executable(config_.rtl_fm);
            s.rtl_power_found = proc::find_executable(config_.rtl_power);
            s.rtl_sdr_found = proc::find_executable(config_.rtl_sdr);
            s.direwolf_found = proc::find_executable(config_.direwolf);
        }
        s.power_rail = config_.power_switch.empty() ? -1 : radio::cap_power_state(config_.power_switch);
    }
    ++s.refreshes;
    std::lock_guard<std::mutex> lock(mutex_);
    // The cap fields belong to probe_cap(): keep the latest values.
    s.cap = status_.cap;
    s.cap_probed = status_.cap_probed;
    s.cap_detail = status_.cap_detail;
    s.cap_forced = status_.cap_forced;
    status_ = s;
}

::hw::CapType HardwareMonitor::probe_cap() {
    ::hw::CapType cap = ::hw::CapType::None;
    std::string detail;
    if (config_.cap_mode != ::hw::CapType::Unknown) {
        cap = config_.cap_mode;
        detail = std::string("set in the config (cap=") + ::hw::cap_type_key(cap) + ")";
    } else if (config_.simulated) {
        cap = config_.sim_cap;
        detail = "simulated";
    } else {
        radio::CapPower power;
        std::string error;
        if (!power.on(config_.power_switch, config_.power_on_delay_ms, error)) {
            cap = ::hw::CapType::Unknown;
            detail = error;
        } else {
            std::string i2c_error;
            uint8_t part = 0, version = 0;
            std::string spi_error;
            char buf[96];
            if (radio::pi4ioe5v6408_present(config_.lora_i2c, static_cast<uint8_t>(config_.lora_expander_address),
                                            i2c_error)) {
                cap = ::hw::CapType::Lora1262;
                std::snprintf(buf, sizeof(buf), "PI4IOE5V6408 at 0x%02X on %s", config_.lora_expander_address,
                              config_.lora_i2c.c_str());
                detail = buf;
            } else if (radio::cc1101_probe(config_.cc1101, part, version, spi_error)) {
                cap = ::hw::CapType::Cc1101;
                std::snprintf(buf, sizeof(buf), "CC1101 version 0x%02X on %s", version,
                              config_.cc1101.spi.path.c_str());
                detail = buf;
            } else {
                cap = ::hw::CapType::None;
                detail = "nothing on I2C 0x43 / SPI (" + spi_error + ")";
            }
        }
        power.restore();
    }
    std::lock_guard<std::mutex> lock(mutex_);
    status_.cap = cap;
    status_.cap_probed = true;
    status_.cap_detail = detail;
    return cap;
}

} // namespace platform::hw
