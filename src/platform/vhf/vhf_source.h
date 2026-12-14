/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * VHF APRS receiver: delivers AX.25 frames (no FCS) decoded from 144.800 MHz.
 * Real implementation: rtl_fm (RTL-SDR) -> audio relay -> direwolf (AFSK1200) -> KISS TCP.
 */

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace platform::vhf {

struct VhfConfig {
    uint32_t freq_hz{144800000};
    int gain_tenths{-1};  // -1 = auto gain
    int ppm{0};
    int device{0};
    uint16_t kiss_port{8105};
    uint32_t sample_rate{24000};
    std::string rtl_fm{"rtl_fm"};
    std::string direwolf{"direwolf"};
    std::string work_dir{"/tmp"};  // direwolf.conf is generated here
};

enum class VhfState { Off, Starting, Running, Error };
const char* vhf_state_name(VhfState state);

struct VhfStatus {
    VhfState state{VhfState::Off};
    bool simulated{false};
    std::string error;       // last error (kept while retrying)
    std::string detail;      // last informative line from rtl_fm / direwolf
    float audio_dbfs{-99.0f};// RMS of the demodulated audio (rtl_fm output)
    int last_dw_level{-1};   // direwolf "audio level" of the last decoded packet (ideal ~50)
    uint32_t frames{0};
    uint32_t restarts{0};
    bool retry_gave_up{false};  // permanent error: stopped retrying (needs start() again)
};

class VhfSource {
public:
    virtual ~VhfSource() = default;
    virtual void start(const VhfConfig& config) = 0;  // asynchronous, retries on failure
    virtual void stop() = 0;
    virtual void clear_retry_state() {}  // forget the retry backoff/give-up (restart attempt)
    virtual bool poll(std::vector<uint8_t>& frame) = 0;  // thread-safe, non-blocking
    virtual VhfStatus status() const = 0;
};

// Generates direwolf.conf contents for a receive-only modem on stdin.
std::string direwolf_config(const VhfConfig& config);
// rtl_fm / direwolf command lines (exposed for tests and the log).
std::vector<std::string> rtl_fm_args(const VhfConfig& config);
std::vector<std::string> direwolf_args(const VhfConfig& config, const std::string& conf_path);
// Parses direwolf's "... audio level = 47(12/9) ..." lines; -1 when absent.
int parse_direwolf_level(const std::string& line);
// Maps rtl_fm stderr lines to a user error ("" when not an error).
std::string classify_rtl_fm_line(const std::string& line);

} // namespace platform::vhf
