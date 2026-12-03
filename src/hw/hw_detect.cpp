/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "hw_detect.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace hw {
namespace {

std::string read_first_line(const std::filesystem::path& p) {
    std::ifstream in(p);
    std::string line;
    std::getline(in, line);
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r' || line.back() == ' ')) line.pop_back();
    return line;
}

bool read_hex16(const std::filesystem::path& p, uint16_t& out) {
    const std::string s = read_first_line(p);
    if (s.empty()) return false;
    char* end = nullptr;
    const unsigned long v = std::strtoul(s.c_str(), &end, 16);
    if (!end || *end != '\0' || v > 0xFFFF) return false;
    out = static_cast<uint16_t>(v);
    return true;
}

} // namespace

std::vector<UsbDevice> scan_usb(const std::string& root) {
    std::vector<UsbDevice> out;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(root, ec)) {
        const std::string name = entry.path().filename().string();
        if (name.find(':') != std::string::npos) continue;  // interface, not a device
        UsbDevice d;
        d.sysfs_name = name;
        if (!read_hex16(entry.path() / "idVendor", d.vendor) || !read_hex16(entry.path() / "idProduct", d.product)) {
            continue;
        }
        d.manufacturer = read_first_line(entry.path() / "manufacturer");
        d.product_name = read_first_line(entry.path() / "product");
        out.push_back(std::move(d));
    }
    std::sort(out.begin(), out.end(), [](const UsbDevice& a, const UsbDevice& b) { return a.sysfs_name < b.sysfs_name; });
    return out;
}

bool is_rtlsdr(uint16_t v, uint16_t p) {
    static const uint16_t kKnown[][2] = {
        {0x0bda, 0x2832}, {0x0bda, 0x2838}, {0x0413, 0x6680}, {0x0413, 0x6f0f}, {0x0458, 0x707f},
        {0x0ccd, 0x00a9}, {0x0ccd, 0x00b3}, {0x0ccd, 0x00b4}, {0x0ccd, 0x00b5}, {0x0ccd, 0x00b7},
        {0x0ccd, 0x00b8}, {0x0ccd, 0x00b9}, {0x0ccd, 0x00c0}, {0x0ccd, 0x00c6}, {0x0ccd, 0x00d3},
        {0x0ccd, 0x00d7}, {0x0ccd, 0x00e0}, {0x1554, 0x5020}, {0x15f4, 0x0131}, {0x15f4, 0x0133},
        {0x185b, 0x0620}, {0x185b, 0x0650}, {0x185b, 0x0680}, {0x1b80, 0xd393}, {0x1b80, 0xd394},
        {0x1b80, 0xd395}, {0x1b80, 0xd397}, {0x1b80, 0xd398}, {0x1b80, 0xd39d}, {0x1b80, 0xd3a4},
        {0x1b80, 0xd3a8}, {0x1b80, 0xd3af}, {0x1b80, 0xd3b0}, {0x1d19, 0x1101}, {0x1d19, 0x1102},
        {0x1d19, 0x1103}, {0x1d19, 0x1104}, {0x1f4d, 0xa803}, {0x1f4d, 0xb803}, {0x1f4d, 0xc803},
        {0x1f4d, 0xd286}, {0x1f4d, 0xd803},
    };
    for (const auto& k : kKnown) {
        if (k[0] == v && k[1] == p) return true;
    }
    return false;
}

bool find_rtlsdr(const std::vector<UsbDevice>& devices, UsbDevice& out) {
    for (const auto& d : devices) {
        if (is_rtlsdr(d.vendor, d.product)) {
            out = d;
            return true;
        }
    }
    return false;
}

std::string default_route_interface(const std::string& route_file) {
    std::ifstream in(route_file);
    std::string line;
    std::getline(in, line);  // header
    while (std::getline(in, line)) {
        std::istringstream ss(line);
        std::string iface, dest, gw, flags;
        if (!(ss >> iface >> dest >> gw >> flags)) continue;
        const unsigned long f = std::strtoul(flags.c_str(), nullptr, 16);
        if (dest == "00000000" && (f & 0x1) != 0) {  // RTF_UP
            return iface;
        }
    }
    return {};
}

const char* cap_type_name(CapType type) {
    switch (type) {
        case CapType::None: return "no cap";
        case CapType::Lora1262: return "Cap LoRa-1262";
        case CapType::Cc1101: return "Cap CC1101";
        default: return "unknown";
    }
}

const char* cap_type_key(CapType type) {
    switch (type) {
        case CapType::None: return "none";
        case CapType::Lora1262: return "lora1262";
        case CapType::Cc1101: return "cc1101";
        default: return "auto";
    }
}

bool parse_cap_type(const std::string& key, CapType& out) {
    if (key == "auto" || key.empty()) { out = CapType::Unknown; return true; }
    if (key == "none") { out = CapType::None; return true; }
    if (key == "lora1262" || key == "lora" || key == "sx1262") { out = CapType::Lora1262; return true; }
    if (key == "cc1101") { out = CapType::Cc1101; return true; }
    return false;
}

} // namespace hw
