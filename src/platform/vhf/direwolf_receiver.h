/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "vhf_source.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace platform::vhf {

class DirewolfReceiver final : public VhfSource {
public:
    DirewolfReceiver() = default;
    ~DirewolfReceiver() override;

    void start(const VhfConfig& config) override;
    void stop() override;
    void clear_retry_state() override;
    bool poll(std::vector<uint8_t>& frame) override;
    VhfStatus status() const override;

private:
    void run();
    bool run_once();  // returns false when stop was requested
    void set_state(VhfState state, const std::string& error = {});
    void set_detail(const std::string& detail);
    bool wait_or_stop(int ms);

    VhfConfig config_;
    std::thread worker_;
    std::atomic<bool> stop_{false};
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    VhfStatus status_;
    std::deque<std::vector<uint8_t>> frames_;
};

} // namespace platform::vhf
