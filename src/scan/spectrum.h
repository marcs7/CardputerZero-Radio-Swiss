/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Spectrum sweeps shared by the RTL-SDR scanner (rtl_power) and the CC1101
 * Sub-GHz scanner: rtl_power CSV parsing, sweep assembly, display binning,
 * noise floor and peak search, band presets. Pure C++, host-testable.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace scan {

// One sweep: power (dB / dBm) of equally spaced bins from start_hz.
struct Spectrum {
    uint64_t start_hz{0};
    double step_hz{0};
    std::vector<float> db;
    uint64_t sequence{0};  // increments for every completed sweep

    bool empty() const { return db.empty() || step_hz <= 0; }
    uint64_t stop_hz() const { return start_hz + static_cast<uint64_t>(step_hz * static_cast<double>(db.size())); }
    uint64_t bin_hz(std::size_t i) const { return start_hz + static_cast<uint64_t>(step_hz * (static_cast<double>(i) + 0.5)); }
};

struct Peak {
    uint64_t freq_hz{0};
    float db{0};
    float above_floor_db{0};
};

// Median of the bins (robust noise floor estimate). 0 when empty.
float noise_floor(const std::vector<float>& db);
// Local maxima at least `min_above_db` over the floor, strongest first, at least
// `min_spacing_hz` apart.
std::vector<Peak> find_peaks(const Spectrum& s, float min_above_db, double min_spacing_hz, std::size_t max_peaks);
// Max-pools (or stretches) the sweep to `width` display columns.
std::vector<float> resample_max(const std::vector<float>& db, std::size_t width);

// ---------------------------------------------------------------- rtl_power
// "2026-12-03, 10:15:02, 144000000, 146000000, 7812.50, 12, -31.2, -30.8, ..."
struct RtlPowerLine {
    std::string date;
    std::string time;
    uint64_t hz_low{0};
    uint64_t hz_high{0};
    double hz_step{0};
    uint32_t samples{0};
    std::vector<float> db;
};
bool parse_rtl_power_line(const std::string& line, RtlPowerLine& out);
// rtl_power reports the first bins of every row several dB too high (-10, -21, -26 over a -27 dB
// floor on an R820T). For rows of at least 32 bins, the first 3 bins above the median of bins
// 3..15 + 1 dB are replaced by that median. Called by parse_rtl_power_line.
void suppress_rtl_power_edge(std::vector<float>& db);

// Joins the hops of one rtl_power sweep (several lines with the same timestamp,
// increasing hz_low) into a Spectrum restricted to [start, stop].
class SweepAssembler {
public:
    void set_range(uint64_t start_hz, uint64_t stop_hz);
    // Returns true when `line` completed a sweep (available in `spectrum()`).
    bool feed(const RtlPowerLine& line);
    const Spectrum& spectrum() const { return done_; }

private:
    bool finish();
    uint64_t start_{0};
    uint64_t stop_{0};
    std::string stamp_;
    std::vector<RtlPowerLine> hops_;
    Spectrum done_;
};

// rtl_power command line: one sweep per `interval_s`, output on stdout.
std::vector<std::string> rtl_power_args(const std::string& exe, uint64_t start_hz, uint64_t stop_hz,
                                        uint32_t bin_hz, int gain_tenths, int ppm, int device,
                                        int interval_s);

// ---------------------------------------------------------------- presets
struct BandPreset {
    const char* key;
    const char* label;
    uint64_t start_hz;
    uint64_t stop_hz;
    uint32_t bin_hz;  // RTL-SDR resolution / CC1101 step
};
// RTL-SDR scanner bands (24..1766 MHz).
const BandPreset* rtl_presets(std::size_t& count);
// CC1101 bands (300-348, 387-464, 779-928 MHz).
const BandPreset* subghz_presets(std::size_t& count);

// Frequencies typically used by Sub-GHz remotes / sensors ("analyzer" mode).
const uint32_t* subghz_common_frequencies(std::size_t& count);

// ---------------------------------------------------------------- CC1101
constexpr uint32_t kCc1101XtalHz = 26000000;
// FREQ2..0 word for `freq_hz` (FREQ = f * 2^16 / f_xosc).
uint32_t cc1101_freq_word(uint32_t freq_hz, uint32_t xtal_hz = kCc1101XtalHz);
uint32_t cc1101_freq_from_word(uint32_t word, uint32_t xtal_hz = kCc1101XtalHz);
// RSSI status register to dBm (datasheet 17.3, RSSI_offset 74 dB).
float cc1101_rssi_dbm(uint8_t raw, float offset_db = 74.0f);
// True when the CC1101 can tune `freq_hz` (300-348, 387-464, 779-928 MHz).
bool cc1101_in_band(uint32_t freq_hz);
// RF switch setting of the Cap CC1101 SP3T switch for a frequency:
// 0 = 315 MHz path, 1 = 433 MHz path, 2 = 868/915 MHz path.
int cap_cc1101_rf_path(uint32_t freq_hz);

} // namespace scan
