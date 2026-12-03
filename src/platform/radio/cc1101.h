/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * TI CC1101 driver for RSSI scanning (receive only) over Linux spidev + GPIO
 * character device. Reference: CC1101 datasheet SWRS061I.
 *
 * Cap CC1101 on the CardputerZero EXT header (pins derived from the M5Stack cap
 * pinout and the EXT header map, same numbering that the Cap LoRa-1262 uses):
 *   CS = GPIO7 (SPI0 CE1 -> /dev/spidev0.1), SCK/MOSI/MISO = GPIO11/10/9,
 *   POWER_EN = GPIO26, NFC_CS (ST25R3916, kept deselected) = GPIO22,
 *   GDO0 = GPIO15, RF_SW0 = GPIO14 (both shared with the EXT UART),
 *   RF_SW1 = not on the documented pinout (configurable).
 */

#pragma once

#include "cap_power.h"
#include "gpio_line.h"
#include "scan/spectrum_source.h"
#include "spi_device.h"

#include <memory>
#include <string>

namespace platform::radio {

struct Cc1101Config {
    SpiConfig spi{"/dev/spidev0.1", 4000000, 0, 8};
    std::string gpio_chip{"/dev/gpiochip0"};
    int pin_power{26};    // POWER_EN, driven high while in use; -1 = none
    int pin_nfc_cs{22};   // CS of the NFC chip sharing the bus, driven high; -1 = none
    int pin_rf_sw0{14};   // SP3T band switch; -1 = leave alone
    int pin_rf_sw1{-1};
    uint32_t xtal_hz{26000000};
    float rssi_offset_db{74.0f};
    uint32_t settle_us{3000};  // after SRX before reading RSSI (AGC needs ~2-3 ms, measured on the cap)
    std::string power_switch{"/sys/class/leds/ext_5v_out/brightness"};
    uint32_t power_on_delay_ms{300};
};

// Reads PARTNUM/VERSION (0x00 / 0x14 or 0x04 for a genuine CC1101).
// Caller must have powered the cap. Returns false when nothing answers.
bool cc1101_probe(const Cc1101Config& config, uint8_t& partnum, uint8_t& version, std::string& error);

class Cc1101 final : public scan::SubGhzRadio {
public:
    explicit Cc1101(Cc1101Config config);
    ~Cc1101() override;

    bool begin(std::string& error) override;
    void end() override;
    const char* name() const override { return "CC1101"; }
    bool simulated() const override { return false; }
    bool measure(uint32_t freq_hz, float& dbm, std::string& error) override;

    void configure_step(uint32_t step_hz) override { step_hz_ = step_hz; }

private:
    bool strobe(uint8_t cmd, std::string& error);
    bool write_reg(uint8_t addr, uint8_t value, std::string& error);
    bool read_status(uint8_t addr, uint8_t& value, std::string& error);
    bool set_rf_path(int path, std::string& error);

    Cc1101Config config_;
    CapPower power_;
    std::unique_ptr<SpiDevice> spi_;
    std::unique_ptr<GpioLine> power_en_;
    std::unique_ptr<GpioLine> nfc_cs_;
    std::unique_ptr<GpioLine> sw0_;
    std::unique_ptr<GpioLine> sw1_;
    int rf_path_{-1};
    uint32_t step_hz_{25000};
};

} // namespace platform::radio
