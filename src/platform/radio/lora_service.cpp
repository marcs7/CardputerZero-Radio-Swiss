/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "lora_service.h"

#include "igate.h"

#include <chrono>

namespace platform::radio {
namespace {

using Clock = std::chrono::steady_clock;
constexpr std::size_t kMaxRx = 32;
constexpr std::size_t kMaxTx = 8;
constexpr int kRetryMs = 10000;

} // namespace

const char* lora_state_name(LoraState state) {
    switch (state) {
        case LoraState::Off: return "off";
        case LoraState::Starting: return "starting";
        case LoraState::Listening: return "listening";
        case LoraState::Transmitting: return "TX";
        case LoraState::Error: return "error";
    }
    return "?";
}

LoraService::LoraService(std::unique_ptr<Radio> radio) : radio_(std::move(radio)) {}

LoraService::~LoraService() {
    stop();
}

void LoraService::start(const LoraModem& modem, int tx_power_dbm) {
    stop();
    modem_ = modem;
    tx_power_ = tx_power_dbm;
    stop_ = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        status_ = LoraStatus{};
        status_.state = LoraState::Starting;
        status_.modem = modem;
        status_.backend = radio_ ? radio_->name() : "none";
        status_.simulated = radio_ && radio_->simulated();
        rx_.clear();
        tx_.clear();
    }
    if (!radio_) {
        set_state(LoraState::Error, "no radio backend");
        return;
    }
    worker_ = std::thread(&LoraService::run, this);
}

void LoraService::stop() {
    stop_ = true;
    cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
    std::lock_guard<std::mutex> lock(mutex_);
    status_.state = LoraState::Off;
}

bool LoraService::poll(LoraRx& rx) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (rx_.empty()) {
        return false;
    }
    rx = std::move(rx_.front());
    rx_.pop_front();
    return true;
}

bool LoraService::transmit(const std::vector<uint8_t>& payload) {
    std::lock_guard<std::mutex> lock(mutex_);
    if ((status_.state != LoraState::Listening && status_.state != LoraState::Transmitting) ||
        tx_.size() >= kMaxTx || payload.empty() || payload.size() > 255) {
        return false;
    }
    tx_.push_back(payload);
    return true;
}

LoraStatus LoraService::status() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return status_;
}

bool LoraService::ready() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return status_.state == LoraState::Listening || status_.state == LoraState::Transmitting;
}

void LoraService::set_state(LoraState state, const std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    status_.state = state;
    if (state == LoraState::Listening) {
        status_.error.clear();
    } else if (!error.empty()) {
        status_.error = error;
    }
}

bool LoraService::wait_or_stop(int ms) {
    std::unique_lock<std::mutex> lock(mutex_);
    cv_.wait_for(lock, std::chrono::milliseconds(ms), [this] { return stop_.load(); });
    return !stop_;
}

void LoraService::run() {
    while (!stop_) {
        set_state(LoraState::Starting);
        std::string error;
        if (!radio_->begin(error) || !radio_->configure(modem_, error) || !radio_->start_rx(0, error)) {
            radio_->end();
            set_state(LoraState::Error, error);
            if (!wait_or_stop(kRetryMs)) break;
            continue;
        }
        set_state(LoraState::Listening);
        auto last_rssi = Clock::now();
        int consecutive_errors = 0;
        while (!stop_) {
            // Pending transmission?
            std::vector<uint8_t> payload;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (!tx_.empty()) {
                    payload = std::move(tx_.front());
                    tx_.pop_front();
                }
            }
            if (!payload.empty()) {
                set_state(LoraState::Transmitting);
                const bool ok = radio_->transmit(payload, static_cast<int8_t>(tx_power_), error);
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    if (ok) {
                        ++status_.tx;
                        status_.last_airtime_ms = aprs::lora_airtime_ms(
                            payload.size(), modem_.spreading_factor, modem_.bandwidth_hz, modem_.coding_rate,
                            modem_.preamble, modem_.crc_on);
                    } else {
                        ++status_.tx_fail;
                        status_.error = "TX: " + error;
                    }
                }
                if (!radio_->start_rx(0, error)) {
                    break;
                }
                set_state(LoraState::Listening);
                continue;
            }

            RxPacket packet;
            const RadioEvent ev = radio_->poll(packet, error);
            if (!error.empty()) {
                if (++consecutive_errors > 20) {
                    break;  // radio gone (cap unplugged?): restart from begin()
                }
                error.clear();
            } else {
                consecutive_errors = 0;
            }
            if (ev == RadioEvent::RxDone) {
                std::lock_guard<std::mutex> lock(mutex_);
                if (packet.crc_error) {
                    ++status_.rx_crc_errors;
                } else {
                    ++status_.rx;
                }
                status_.last_rssi = packet.rssi_dbm;
                status_.last_snr = packet.snr_db;
                if (rx_.size() < kMaxRx) {
                    rx_.push_back({std::move(packet.data), packet.rssi_dbm, packet.snr_db, packet.crc_error});
                }
            } else if (ev == RadioEvent::Timeout || ev == RadioEvent::HeaderError) {
                radio_->start_rx(0, error);
                error.clear();
            }
            if (Clock::now() - last_rssi > std::chrono::seconds(1)) {
                last_rssi = Clock::now();
                float dbm = 0;
                std::string rssi_error;
                if (radio_->read_rssi(dbm, rssi_error)) {
                    std::lock_guard<std::mutex> lock(mutex_);
                    status_.noise_dbm = status_.noise_dbm == 0 ? dbm : status_.noise_dbm * 0.8f + dbm * 0.2f;
                }
            }
            if (!wait_or_stop(10)) {
                break;
            }
        }
        radio_->end();
        if (!stop_) {
            set_state(LoraState::Error, error.empty() ? "radio stopped responding" : error);
            if (!wait_or_stop(kRetryMs)) break;
        }
    }
}

} // namespace platform::radio
