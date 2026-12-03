/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Desktop-only simulated backends (VHF receiver, LoRa radio, APRS-IS server) that
 * generate plausible APRS traffic for the SDL simulator and the host tests.
 * Not compiled into the device build.
 */

#pragma once

#include "net/aprsis_link.h"
#include "radio/radio.h"
#include "vhf/vhf_source.h"

#include <chrono>
#include <mutex>
#include <random>
#include <string>
#include <vector>

namespace platform::sim {

// Demo station area (Florence, IT) used by the simulated traffic.
constexpr double kDemoLat = 43.7696;
constexpr double kDemoLon = 11.2558;

class SimVhfSource final : public vhf::VhfSource {
public:
    explicit SimVhfSource(uint32_t seed = 1, int min_interval_ms = 3000, int max_interval_ms = 7000);
    void start(const vhf::VhfConfig& config) override;
    void stop() override;
    bool poll(std::vector<uint8_t>& frame) override;
    vhf::VhfStatus status() const override;

private:
    mutable std::mutex mutex_;
    std::mt19937 rng_;
    int min_ms_;
    int max_ms_;
    bool running_{false};
    std::chrono::steady_clock::time_point next_{};
    std::chrono::steady_clock::time_point started_{};
    vhf::VhfStatus status_;
    std::size_t index_{0};
};

class SimLoraRadio final : public radio::Radio {
public:
    explicit SimLoraRadio(uint32_t seed = 2);
    bool begin(std::string& error) override;
    void end() override;
    const char* name() const override { return "SIM"; }
    bool simulated() const override { return true; }
    bool configure(const radio::LoraModem& modem, std::string& error) override;
    bool set_frequency(uint32_t freq_hz, std::string& error) override;
    bool start_rx(uint32_t timeout_ms, std::string& error) override;
    bool start_cad(uint32_t rx_timeout_ms, std::string& error) override;
    bool standby(std::string& error) override;
    radio::RadioEvent poll(radio::RxPacket& packet, std::string& error) override;
    bool read_rssi(float& dbm, std::string& error) override;
    bool transmit(const std::vector<uint8_t>& payload, int8_t power_dbm, std::string& error) override;

    std::size_t transmitted() const { return transmitted_; }

private:
    std::mt19937 rng_;
    std::chrono::steady_clock::time_point next_{};
    std::size_t index_{0};
    std::size_t transmitted_{0};
    bool mesh_{false};  // decoder presets (Meshtastic 0x2B, MeshCore 0x12, LoRaWAN 0x34): send that traffic
    uint8_t sync_{0};
    uint32_t mesh_id_{0x5100};
};

class SimAprsIs final : public net::AprsIsLink {
public:
    explicit SimAprsIs(uint32_t seed = 3);
    void start(const net::AprsIsConfig& config) override;
    void stop() override;
    bool send(const std::string& line) override;
    bool poll_line(std::string& line) override;
    net::IsStatus status() const override;
    bool ready() const override;

    std::vector<std::string> sent() const;

private:
    mutable std::mutex mutex_;
    std::mt19937 rng_;
    net::IsStatus status_;
    std::chrono::steady_clock::time_point started_{};
    std::chrono::steady_clock::time_point next_{};
    std::vector<std::string> sent_;
    std::size_t index_{0};
};

} // namespace platform::sim
