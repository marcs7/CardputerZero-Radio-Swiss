/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Hardware detection helpers that only read files (sysfs, procfs), so they can
 * be tested against a fake tree: USB devices / RTL-SDR dongles, default route.
 */

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace hw {

struct UsbDevice {
    std::string sysfs_name;  // e.g. "1-1.2"
    uint16_t vendor{0};
    uint16_t product{0};
    std::string manufacturer;
    std::string product_name;
};

// Lists USB devices under `root` (default /sys/bus/usb/devices), skipping hubs'
// interfaces ("1-1:1.0") and root hubs without idVendor.
std::vector<UsbDevice> scan_usb(const std::string& root = "/sys/bus/usb/devices");

// RTL2832U based DVB-T dongles supported by librtlsdr (rtl-sdr.c known_devices).
bool is_rtlsdr(uint16_t vendor, uint16_t product);
// First RTL-SDR found; false when none.
bool find_rtlsdr(const std::vector<UsbDevice>& devices, UsbDevice& out);

// Interface of the IPv4 default route from /proc/net/route ("" when none).
std::string default_route_interface(const std::string& route_file = "/proc/net/route");

// The cap plugged on the EXT header.
enum class CapType : uint8_t { Unknown, None, Lora1262, Cc1101 };
const char* cap_type_name(CapType type);   // "Cap LoRa-1262"...
const char* cap_type_key(CapType type);    // config value: auto/none/lora1262/cc1101
bool parse_cap_type(const std::string& key, CapType& out);  // "auto" -> Unknown

} // namespace hw
