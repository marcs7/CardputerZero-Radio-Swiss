/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * LoRa-APRS worker thread: keeps the radio in continuous RX, queues received
 * payloads and performs queued transmissions (beacons, bridged packets).
 */

#pragma once

#include "radio.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>

namespace platform::radio {

enum class LoraState { Off, Starting, Listening, Transmitting, Error };
const char* lora_state_name(LoraState state);

struct LoraStatus {
    LoraState state{LoraState::Off};
    bool simulated{false};
    std::string backend;
    std::string error;
    LoraModem modem;
    uint32_t rx{0};
    uint32_t rx_crc_errors{0};
    uint32_t tx{0};
    uint32_t tx_fail{0};
    float last_rssi{0};
    float last_snr{0};
    float noise_dbm{0};
    uint32_t last_airtime_ms{0};
};

struct LoraRx {
    std::vector<uint8_t> data;
    float rssi_dbm{0};
    float snr_db{0};
    bool crc_error{false};
};

class LoraService {
public:
    explicit LoraService(std::unique_ptr<Radio> radio);
    ~LoraService();

    void start(const LoraModem& modem, int tx_power_dbm);
    void stop();
    bool poll(LoraRx& rx);
    // Queues a payload for transmission; false when the radio is not ready or the queue is full.
    bool transmit(const std::vector<uint8_t>& payload);
    LoraStatus status() const;
    bool ready() const;

private:
    void run();
    void set_state(LoraState state, const std::string& error = {});
    bool wait_or_stop(int ms);

    std::unique_ptr<Radio> radio_;
    LoraModem modem_;
    int tx_power_{17};
    std::thread worker_;
    std::atomic<bool> stop_{false};
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    LoraStatus status_;
    std::deque<LoraRx> rx_;
    std::deque<std::vector<uint8_t>> tx_;
};

} // namespace platform::radio
