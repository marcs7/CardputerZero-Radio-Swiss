/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "spectrum.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace scan {
namespace {

std::string trim(const std::string& s) {
    std::size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

bool to_double(const std::string& s, double& out) {
    if (s.empty()) return false;
    char* end = nullptr;
    out = std::strtod(s.c_str(), &end);
    return end && *end == '\0';
}

} // namespace

float noise_floor(const std::vector<float>& db) {
    std::vector<float> v;
    v.reserve(db.size());
    for (float x : db) {
        if (std::isfinite(x)) v.push_back(x);
    }
    if (v.empty()) return 0.0f;
    const auto mid = v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2);
    std::nth_element(v.begin(), mid, v.end());
    return *mid;
}

std::vector<Peak> find_peaks(const Spectrum& s, float min_above_db, double min_spacing_hz, std::size_t max_peaks) {
    std::vector<Peak> out;
    if (s.empty()) return out;
    const float floor = noise_floor(s.db);
    std::vector<Peak> cand;
    const std::size_t n = s.db.size();
    for (std::size_t i = 0; i < n; ++i) {
        const float v = s.db[i];
        if (!std::isfinite(v) || v - floor < min_above_db) continue;
        const float l = i > 0 ? s.db[i - 1] : -1e9f;
        const float r = i + 1 < n ? s.db[i + 1] : -1e9f;
        if (v >= l && v > r) {
            cand.push_back({s.bin_hz(i), v, v - floor});
        }
    }
    std::sort(cand.begin(), cand.end(), [](const Peak& a, const Peak& b) { return a.db > b.db; });
    for (const auto& c : cand) {
        bool close = false;
        for (const auto& o : out) {
            const double d = c.freq_hz > o.freq_hz ? double(c.freq_hz - o.freq_hz) : double(o.freq_hz - c.freq_hz);
            if (d < min_spacing_hz) close = true;
        }
        if (!close) out.push_back(c);
        if (out.size() >= max_peaks) break;
    }
    return out;
}

std::vector<float> resample_max(const std::vector<float>& db, std::size_t width) {
    std::vector<float> out(width, -200.0f);
    if (db.empty() || width == 0) return out;
    const std::size_t n = db.size();
    for (std::size_t x = 0; x < width; ++x) {
        std::size_t a = x * n / width;
        std::size_t b = (x + 1) * n / width;
        if (b <= a) b = a + 1;
        if (a >= n) a = n - 1;
        if (b > n) b = n;
        float m = -200.0f;
        for (std::size_t i = a; i < b; ++i) {
            if (std::isfinite(db[i])) m = std::max(m, db[i]);
        }
        out[x] = m;
    }
    return out;
}

bool parse_rtl_power_line(const std::string& line, RtlPowerLine& out) {
    std::vector<std::string> f;
    std::size_t start = 0;
    while (true) {
        const auto comma = line.find(',', start);
        f.push_back(trim(line.substr(start, comma == std::string::npos ? std::string::npos : comma - start)));
        if (comma == std::string::npos) break;
        start = comma + 1;
    }
    if (f.size() < 7) return false;
    double low = 0, high = 0, step = 0, samples = 0;
    if (!to_double(f[2], low) || !to_double(f[3], high) || !to_double(f[4], step) || !to_double(f[5], samples)) {
        return false;
    }
    if (low < 0 || high <= low || step <= 0) return false;
    out = RtlPowerLine{};
    out.date = f[0];
    out.time = f[1];
    out.hz_low = static_cast<uint64_t>(low);
    out.hz_high = static_cast<uint64_t>(high);
    out.hz_step = step;
    out.samples = static_cast<uint32_t>(samples);
    out.db.reserve(f.size() - 6);
    for (std::size_t i = 6; i < f.size(); ++i) {
        double v = 0;
        if (to_double(f[i], v)) {
            out.db.push_back(static_cast<float>(v));
        } else if (f[i] == "nan" || f[i] == "-nan") {
            out.db.push_back(NAN);
        } else {
            return false;
        }
    }
    suppress_rtl_power_edge(out.db);
    return !out.db.empty();
}

void suppress_rtl_power_edge(std::vector<float>& db) {
    if (db.size() < 32) return;
    std::vector<float> ref;
    for (std::size_t i = 3; i < 16; ++i) {
        if (std::isfinite(db[i])) ref.push_back(db[i]);
    }
    if (ref.size() < 5) return;
    std::nth_element(ref.begin(), ref.begin() + ref.size() / 2, ref.end());
    const float median = ref[ref.size() / 2];
    for (std::size_t i = 0; i < 3; ++i) {
        if (!std::isfinite(db[i]) || db[i] > median + 1.0f) db[i] = median;
    }
}

void SweepAssembler::set_range(uint64_t start_hz, uint64_t stop_hz) {
    start_ = start_hz;
    stop_ = stop_hz;
    hops_.clear();
    stamp_.clear();
}

bool SweepAssembler::feed(const RtlPowerLine& line) {
    const std::string stamp = line.date + " " + line.time;
    bool completed = false;
    // A new timestamp, or a hop that starts at/below the previous one, begins a new sweep.
    if (!hops_.empty() && (stamp != stamp_ || line.hz_low <= hops_.back().hz_low)) {
        completed = finish();
    }
    stamp_ = stamp;
    hops_.push_back(line);
    // The hop that reaches the end of the range completes the sweep immediately.
    if (stop_ > 0 && line.hz_high >= stop_) {
        completed = finish() || completed;
    }
    return completed;
}

bool SweepAssembler::finish() {
    if (hops_.empty()) return false;
    std::sort(hops_.begin(), hops_.end(), [](const RtlPowerLine& a, const RtlPowerLine& b) { return a.hz_low < b.hz_low; });
    Spectrum s;
    s.step_hz = hops_.front().hz_step;
    const uint64_t lo = start_ ? start_ : hops_.front().hz_low;
    const uint64_t hi = stop_ ? stop_ : hops_.back().hz_high;
    s.start_hz = lo;
    for (const auto& h : hops_) {
        for (std::size_t i = 0; i < h.db.size(); ++i) {
            const double f = static_cast<double>(h.hz_low) + h.hz_step * static_cast<double>(i);
            if (f + h.hz_step <= static_cast<double>(lo) || f >= static_cast<double>(hi)) continue;
            s.db.push_back(h.db[i]);
        }
    }
    hops_.clear();
    if (s.db.empty()) return false;
    s.sequence = done_.sequence + 1;
    done_ = std::move(s);
    return true;
}

std::vector<std::string> rtl_power_args(const std::string& exe, uint64_t start_hz, uint64_t stop_hz,
                                        uint32_t bin_hz, int gain_tenths, int ppm, int device,
                                        int interval_s) {
    std::vector<std::string> a = {exe, "-f",
                                  std::to_string(start_hz) + ":" + std::to_string(stop_hz) + ":" +
                                      std::to_string(bin_hz),
                                  "-i", std::to_string(interval_s < 1 ? 1 : interval_s), "-d",
                                  std::to_string(device)};
    if (gain_tenths >= 0) {
        char g[16];
        std::snprintf(g, sizeof(g), "%.1f", gain_tenths / 10.0);
        a.push_back("-g");
        a.push_back(g);
    }
    if (ppm != 0) {
        a.push_back("-p");
        a.push_back(std::to_string(ppm));
    }
    // Crop the hop edges: without it the first bins show a filter roll-off/DC spike that the
    // peak finder reported as a signal (seen on the device at the start of the 2 m sweep).
    a.push_back("-c");
    a.push_back("20%");
    a.push_back("-");  // CSV on stdout
    return a;
}

const BandPreset* rtl_presets(std::size_t& count) {
    static const BandPreset kPresets[] = {
        {"2m", "2 m 144-146", 144000000, 146000000, 5000},
        {"70cm", "70 cm 430-440", 430000000, 440000000, 25000},
        {"pmr", "PMR446", 446000000, 446200000, 2500},
        {"air", "Airband 118-137", 118000000, 137000000, 25000},
        {"marine", "Marine 156-163", 156000000, 163000000, 12500},
        {"fm", "FM 88-108", 88000000, 108000000, 50000},
        {"ism433", "ISM 433", 433050000, 434790000, 5000},
        {"ism868", "SRD 868", 863000000, 870000000, 25000},
        {"6m", "6 m 50-52", 50000000, 52000000, 5000},
        {"23cm", "23 cm 1240-1300", 1240000000ULL, 1300000000ULL, 100000},
    };
    count = sizeof(kPresets) / sizeof(kPresets[0]);
    return kPresets;
}

const BandPreset* subghz_presets(std::size_t& count) {
    static const BandPreset kPresets[] = {
        {"433", "ISM 433", 433050000, 434790000, 25000},
        {"868", "SRD 868", 863000000, 870000000, 50000},
        {"315", "315 MHz", 310000000, 320000000, 50000},
        {"915", "ISM 915", 902000000, 928000000, 100000},
        {"70cm", "70 cm 430-440", 430000000, 440000000, 50000},
    };
    count = sizeof(kPresets) / sizeof(kPresets[0]);
    return kPresets;
}

const uint32_t* subghz_common_frequencies(std::size_t& count) {
    static const uint32_t kFreqs[] = {
        300000000, 303875000, 304250000, 310000000, 315000000, 318000000, 390000000, 418000000,
        433075000, 433420000, 433920000, 434420000, 434775000, 438900000, 868350000, 868950000,
        915000000, 925000000,
    };
    count = sizeof(kFreqs) / sizeof(kFreqs[0]);
    return kFreqs;
}

uint32_t cc1101_freq_word(uint32_t freq_hz, uint32_t xtal_hz) {
    const double w = static_cast<double>(freq_hz) * 65536.0 / static_cast<double>(xtal_hz);
    return static_cast<uint32_t>(std::llround(w)) & 0x3FFFFF;
}

uint32_t cc1101_freq_from_word(uint32_t word, uint32_t xtal_hz) {
    return static_cast<uint32_t>(std::llround(static_cast<double>(word) * xtal_hz / 65536.0));
}

float cc1101_rssi_dbm(uint8_t raw, float offset_db) {
    const int dec = raw >= 128 ? static_cast<int>(raw) - 256 : static_cast<int>(raw);
    return static_cast<float>(dec) / 2.0f - offset_db;
}

bool cc1101_in_band(uint32_t f) {
    return (f >= 300000000 && f <= 348000000) || (f >= 387000000 && f <= 464000000) ||
           (f >= 779000000 && f <= 928000000);
}

int cap_cc1101_rf_path(uint32_t f) {
    if (f < 370000000) return 0;
    if (f < 600000000) return 1;
    return 2;
}

} // namespace scan
