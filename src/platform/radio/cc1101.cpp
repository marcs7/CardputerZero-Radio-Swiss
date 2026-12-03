/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "cc1101.h"

#include "spectrum.h"

#include <chrono>
#include <cstdio>
#include <thread>

namespace platform::radio {
namespace {

// Header bits
constexpr uint8_t kRead = 0x80;
constexpr uint8_t kBurst = 0x40;

// Strobes
constexpr uint8_t kSRES = 0x30;
constexpr uint8_t kSRX = 0x34;
constexpr uint8_t kSIDLE = 0x36;

// Registers
constexpr uint8_t kIOCFG2 = 0x00;
constexpr uint8_t kIOCFG0 = 0x02;
constexpr uint8_t kPKTCTRL0 = 0x08;
constexpr uint8_t kFSCTRL1 = 0x0B;
constexpr uint8_t kFREQ2 = 0x0D;
constexpr uint8_t kFREQ1 = 0x0E;
constexpr uint8_t kFREQ0 = 0x0F;
constexpr uint8_t kMDMCFG4 = 0x10;
constexpr uint8_t kMDMCFG3 = 0x11;
constexpr uint8_t kMDMCFG2 = 0x12;
constexpr uint8_t kMCSM0 = 0x18;
constexpr uint8_t kAGCCTRL2 = 0x1B;
constexpr uint8_t kAGCCTRL1 = 0x1C;
constexpr uint8_t kAGCCTRL0 = 0x1D;
constexpr uint8_t kFREND1 = 0x21;
constexpr uint8_t kFSCAL3 = 0x23;
constexpr uint8_t kFSCAL2 = 0x24;
constexpr uint8_t kFSCAL1 = 0x25;
constexpr uint8_t kFSCAL0 = 0x26;
constexpr uint8_t kTEST2 = 0x2C;
constexpr uint8_t kTEST1 = 0x2D;
constexpr uint8_t kTEST0 = 0x2E;

// Status registers (read with the burst bit)
constexpr uint8_t kPARTNUM = 0x30;
constexpr uint8_t kVERSION = 0x31;
constexpr uint8_t kRSSI = 0x34;
constexpr uint8_t kMARCSTATE = 0x35;

constexpr uint8_t kMarcRx = 0x0D;

void sleep_us(uint32_t us) {
    std::this_thread::sleep_for(std::chrono::microseconds(us));
}

bool read_status_raw(SpiDevice& spi, uint8_t addr, uint8_t& value, std::string& error) {
    const uint8_t tx[2] = {static_cast<uint8_t>(addr | kRead | kBurst), 0x00};
    uint8_t rx[2] = {};
    if (!spi.transfer(tx, rx, 2, error)) return false;
    value = rx[1];
    return true;
}

// RX filter bandwidth = f_xosc / (8 * (4 + M) * 2^E): pick ~2x the step, 58..325 kHz.
uint8_t mdmcfg4_for_step(uint32_t step_hz) {
    struct Bw { uint32_t hz; uint8_t e, m; };
    static const Bw kBw[] = {{58000, 3, 3}, {81000, 3, 0}, {116000, 2, 3}, {162000, 2, 0},
                             {232000, 1, 3}, {325000, 1, 0}};
    const uint32_t want = step_hz * 2;
    for (const auto& b : kBw) {
        if (b.hz >= want) return static_cast<uint8_t>((b.e << 6) | (b.m << 4) | 0x07);
    }
    return static_cast<uint8_t>((1 << 6) | (0 << 4) | 0x07);
}

} // namespace

bool cc1101_probe(const Cc1101Config& config, uint8_t& partnum, uint8_t& version, std::string& error) {
    // Keep the NFC chip off the bus (pull-up on its CS) and the cap powered.
    std::string gpio_error;
    auto nfc = config.pin_nfc_cs >= 0
                   ? GpioLine::request(config.gpio_chip, static_cast<unsigned>(config.pin_nfc_cs),
                                       GpioLine::Direction::Input, false, "radio-swiss", gpio_error,
                                       GpioLine::Bias::PullUp)
                   : nullptr;
    auto power = config.pin_power >= 0
                     ? GpioLine::request(config.gpio_chip, static_cast<unsigned>(config.pin_power),
                                         GpioLine::Direction::Output, true, "radio-swiss", gpio_error)
                     : nullptr;
    sleep_us(20000);
    auto spi = SpiDevice::open(config.spi, error);
    if (!spi) return false;
    const uint8_t reset = kSRES;
    if (!spi->transfer(&reset, nullptr, 1, error)) return false;
    sleep_us(2000);
    if (!read_status_raw(*spi, kPARTNUM, partnum, error) || !read_status_raw(*spi, kVERSION, version, error)) {
        return false;
    }
    // Genuine parts: PARTNUM 0x00, VERSION 0x14 (0x04 old silicon); some clones 0x17.
    const bool ok = partnum == 0x00 && (version == 0x14 || version == 0x04 || version == 0x17);
    if (!ok) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "no CC1101 (PARTNUM %02X VERSION %02X)", partnum, version);
        error = buf;
    }
    return ok;
}

Cc1101::Cc1101(Cc1101Config config) : config_(std::move(config)) {}

Cc1101::~Cc1101() {
    end();
}

bool Cc1101::strobe(uint8_t cmd, std::string& error) {
    return spi_->transfer(&cmd, nullptr, 1, error);
}

bool Cc1101::write_reg(uint8_t addr, uint8_t value, std::string& error) {
    const uint8_t tx[2] = {addr, value};
    return spi_->transfer(tx, nullptr, 2, error);
}

bool Cc1101::read_status(uint8_t addr, uint8_t& value, std::string& error) {
    return read_status_raw(*spi_, addr, value, error);
}

bool Cc1101::begin(std::string& error) {
    end();
    if (!power_.on(config_.power_switch, config_.power_on_delay_ms, error)) {
        return false;
    }
    const auto request = [&](int pin, GpioLine::Direction dir, bool initial, std::unique_ptr<GpioLine>& out,
                             const char* what) {
        if (pin < 0) return true;
        std::string gpio_error;
        out = GpioLine::request(config_.gpio_chip, static_cast<unsigned>(pin), dir, initial, "radio-swiss",
                                gpio_error);
        if (!out) {
            error = std::string(what) + ": " + gpio_error;
            return false;
        }
        return true;
    };
    if (!request(config_.pin_power, GpioLine::Direction::Output, true, power_en_, "power pin") ||
        !request(config_.pin_nfc_cs, GpioLine::Direction::Output, true, nfc_cs_, "NFC CS pin") ||
        !request(config_.pin_rf_sw0, GpioLine::Direction::Output, true, sw0_, "RF_SW0 pin") ||
        !request(config_.pin_rf_sw1, GpioLine::Direction::Output, false, sw1_, "RF_SW1 pin")) {
        end();
        return false;
    }
    sleep_us(20000);
    spi_ = SpiDevice::open(config_.spi, error);
    if (!spi_) {
        end();
        return false;
    }
    if (!strobe(kSRES, error)) {
        end();
        return false;
    }
    sleep_us(2000);
    uint8_t part = 0xFF, version = 0xFF;
    if (!read_status(kPARTNUM, part, error) || !read_status(kVERSION, version, error)) {
        end();
        return false;
    }
    if (part != 0x00 || (version != 0x14 && version != 0x04 && version != 0x17)) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "CC1101 not detected on %s (PARTNUM %02X VERSION %02X)",
                      config_.spi.path.c_str(), part, version);
        error = buf;
        end();
        return false;
    }
    // Receiver set up for RSSI measurements: ASK/OOK, no sync, autocalibration
    // on IDLE->RX, RX filter sized to the sweep step (SmartRF FSCAL/TEST values).
    const uint8_t regs[][2] = {
        {kIOCFG2, 0x2E},  {kIOCFG0, 0x2E},  {kPKTCTRL0, 0x32}, {kFSCTRL1, 0x06},
        {kMDMCFG4, mdmcfg4_for_step(step_hz_)}, {kMDMCFG3, 0x93}, {kMDMCFG2, 0x30},
        {kMCSM0, 0x18},   {kAGCCTRL2, 0x07}, {kAGCCTRL1, 0x00}, {kAGCCTRL0, 0x91},
        {kFREND1, 0x56},  {kFSCAL3, 0xE9},  {kFSCAL2, 0x2A},  {kFSCAL1, 0x00},
        {kFSCAL0, 0x1F},  {kTEST2, 0x81},   {kTEST1, 0x35},   {kTEST0, 0x09},
    };
    for (const auto& r : regs) {
        if (!write_reg(r[0], r[1], error)) {
            end();
            return false;
        }
    }
    rf_path_ = -1;
    return true;
}

void Cc1101::end() {
    if (spi_) {
        std::string ignored;
        strobe(kSIDLE, ignored);
    }
    spi_.reset();
    sw0_.reset();
    sw1_.reset();
    nfc_cs_.reset();
    power_en_.reset();
    power_.restore();
}

bool Cc1101::set_rf_path(int path, std::string& error) {
    if (path == rf_path_) return true;
    // SP3T truth table (M5Stack): SW0=0 SW1=1 315 MHz, SW0=1 SW1=0 433 MHz, SW0=1 SW1=1 868/915 MHz.
    const bool sw0 = path != 0;
    const bool sw1 = path != 1;
    if (sw0_ && !sw0_->set(sw0, error)) return false;
    if (sw1_ && !sw1_->set(sw1, error)) return false;
    rf_path_ = path;
    return true;
}

bool Cc1101::measure(uint32_t freq_hz, float& dbm, std::string& error) {
    if (!spi_) {
        error = "CC1101 not started";
        return false;
    }
    if (!set_rf_path(::scan::cap_cc1101_rf_path(freq_hz), error)) return false;
    const uint32_t word = ::scan::cc1101_freq_word(freq_hz, config_.xtal_hz);
    if (!strobe(kSIDLE, error) || !write_reg(kFREQ2, static_cast<uint8_t>(word >> 16), error) ||
        !write_reg(kFREQ1, static_cast<uint8_t>(word >> 8), error) ||
        !write_reg(kFREQ0, static_cast<uint8_t>(word), error) || !strobe(kSRX, error)) {
        return false;
    }
    // Wait for RX (calibration ~720 us), then let the RSSI settle.
    uint8_t marc = 0;
    for (int i = 0; i < 20; ++i) {
        sleep_us(250);
        if (!read_status(kMARCSTATE, marc, error)) return false;
        if ((marc & 0x1F) == kMarcRx) break;
    }
    if ((marc & 0x1F) != kMarcRx) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "CC1101 does not enter RX (MARCSTATE %02X)", marc);
        error = buf;
        return false;
    }
    sleep_us(config_.settle_us);
    // Mean of three reads: the max of two biased the noise floor upwards.
    float sum = 0;
    for (int i = 0; i < 3; ++i) {
        uint8_t raw = 0;
        if (i > 0) sleep_us(200);
        if (!read_status(kRSSI, raw, error)) return false;
        sum += ::scan::cc1101_rssi_dbm(raw, config_.rssi_offset_db);
    }
    dbm = sum / 3.0f;
    return true;
}

} // namespace platform::radio
