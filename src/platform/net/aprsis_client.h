/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "aprsis_link.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace platform::net {

class AprsIsClient final : public AprsIsLink {
public:
    AprsIsClient() = default;
    ~AprsIsClient() override;

    void start(const AprsIsConfig& config) override;
    void stop() override;
    bool send(const std::string& line) override;
    bool poll_line(std::string& line) override;
    IsStatus status() const override;
    bool ready() const override;

private:
    void run();
    bool session();  // one connection; returns false when stop was requested
    int open_socket(std::string& error);
    void set_state(IsState state, const std::string& error = {});
    bool wait_or_stop(int ms);

    AprsIsConfig config_;
    std::thread worker_;
    std::atomic<bool> stop_{false};
    int wake_fds_[2]{-1, -1};
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    IsStatus status_;
    std::deque<std::string> tx_;
    std::deque<std::string> rx_;
};

} // namespace platform::net
