/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Config file tests: the shipped config/radio-swiss.conf parses without errors and
 * matches the built-in defaults; saving updates values in place and keeps comments,
 * unknown keys and the hand-edited sections.
 */

#include "application_config.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <unistd.h>

#ifndef RADIOSWISS_SOURCE_DIR
#define RADIOSWISS_SOURCE_DIR "."
#endif

namespace {

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        ++g_checks;                                                              \
        if (!(cond)) {                                                           \
            ++g_failures;                                                        \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                        \
    } while (0)

std::string read_all(const std::string& path) {
    std::ifstream f(path);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

bool contains(const std::string& text, const std::string& what) {
    return text.find(what) != std::string::npos;
}

void test_shipped_config() {
    app::ApplicationConfig c;
    std::string error;
    CHECK(app::load_application_config(RADIOSWISS_SOURCE_DIR "/config/radio-swiss.conf", c, error));
    CHECK(error.empty());
    if (!error.empty()) std::fprintf(stderr, "  shipped config: %s\n", error.c_str());
    const auto& s = c.runtime.settings;
    CHECK(s.callsign == "N0CALL");
    CHECK(!igate::callsign_configured(s));
    CHECK(s.vhf_freq_hz == 144800000);
    CHECK(s.lora.freq_hz == 433775000);
    CHECK(s.lora.spreading_factor == 12);
    CHECK(s.lora.bandwidth_hz == 125000);
    CHECK(s.lora.coding_rate == 5);
    CHECK(!s.lora_digipeater);
    CHECK(s.lora_beacon_minutes == 0);  // never transmit out of the box
    CHECK(!s.mqtt_enabled);
    CHECK(s.mqtt_topic == "radioswiss/packets");
    CHECK(!s.mqtt_tls);
    CHECK(s.position_source == igate::PositionSource::Fixed);
    CHECK(s.gps_device == "/dev/serial0");
    CHECK(c.runtime.cap_mode == ::hw::CapType::Unknown);  // auto detection
    CHECK(c.runtime.cc1101.pin_power == 26);
    CHECK(c.runtime.cc1101.pin_nfc_cs == 22);
    CHECK(c.runtime.cc1101.settle_us == 3000);
    CHECK(c.runtime.rtl_sdr == "rtl_sdr");
    CHECK(c.runtime.adsb_gain_tenths == -1);
    CHECK(c.runtime.adsb_lookup);
    CHECK(c.runtime.adsb_lookup_url == "https://api.adsbdb.com/v0");
    CHECK(c.runtime.mesh_preset == 0);
    CHECK(c.runtime.mesh_psk == "AQ==");
    CHECK(c.runtime.mesh_channel.empty());
}

void test_save_keeps_comments(const std::string& dir) {
    const std::string path = dir + "/test.conf";
    {
        std::ofstream f(path);
        f << "# header comment\n"
             "\n"
             "[station]\n"
             "# my callsign comment\n"
             "callsign=N0CALL\n"
             "unknown_key=keep me\n"
             "comment=old\n"
             "\n"
             "[radio]\n"
             "# wiring\n"
             "pin_reset=26\n"
             "\n"
             "[lora]\n"
             "enabled=yes\n";
    }
    app::ApplicationConfig c;
    std::string error;
    CHECK(app::load_application_config(path, c, error));
    c.runtime.settings.callsign = "IS0ABC-7";
    c.runtime.settings.comment = "new # comment";
    c.runtime.settings.lora_digipeater = true;
    c.runtime.settings.position_source = igate::PositionSource::Gps;
    c.runtime.settings.mqtt_enabled = true;
    c.runtime.settings.mqtt_host = "broker.example.net";
    c.runtime.settings.mqtt_topic = "radioswiss/test";
    c.runtime.settings.mqtt_tls = true;
    c.runtime.settings.mqtt_ca_file = "/etc/ssl/certs/private-ca.pem";
    c.runtime.settings.mqtt_password = "s3cr3t";
    CHECK(app::save_application_config(path, c, error));
    CHECK(error.empty());
    const auto text = read_all(path);
    CHECK(text.rfind("# header comment\n", 0) == 0);
    CHECK(contains(text, "# my callsign comment\ncallsign=IS0ABC-7\n"));
    CHECK(contains(text, "unknown_key=keep me\n"));
    CHECK(contains(text, "comment=new # comment\n"));
    CHECK(contains(text, "[radio]\n# wiring\npin_reset=26\n"));
    CHECK(contains(text, "digipeater=yes"));
    CHECK(contains(text, "[tracker]\nposition_source=gps\n"));
    CHECK(contains(text, "[gps]\n"));
    CHECK(!std::filesystem::exists(path + ".tmp"));
    // Every key appears once.
    std::size_t n = 0;
    for (std::size_t pos = 0; (pos = text.find("\ncallsign=", pos)) != std::string::npos; ++pos) ++n;
    CHECK(n == 1);

    app::ApplicationConfig back;
    CHECK(app::load_application_config(path, back, error));
    CHECK(error.empty());
    CHECK(back.runtime.settings.callsign == "IS0ABC-7");
    CHECK(back.runtime.settings.comment == "new # comment");
    CHECK(back.runtime.settings.lora_digipeater);
    CHECK(back.runtime.settings.position_source == igate::PositionSource::Gps);
    CHECK(back.runtime.settings.mqtt_enabled);
    CHECK(back.runtime.settings.mqtt_host == "broker.example.net");
    CHECK(back.runtime.settings.mqtt_topic == "radioswiss/test");
    CHECK(back.runtime.settings.mqtt_tls);
    CHECK(back.runtime.settings.mqtt_ca_file == "/etc/ssl/certs/private-ca.pem");
    CHECK(back.runtime.settings.mqtt_password == "s3cr3t");
    // The config can hold the MQTT password: owner-only permissions.
    const auto perms = std::filesystem::status(path).permissions();
    CHECK((perms & std::filesystem::perms::group_read) == std::filesystem::perms::none);
    CHECK((perms & std::filesystem::perms::others_read) == std::filesystem::perms::none);
    // The secret never leaks into the rendered text beyond the config value itself.
    CHECK(contains(text, "password=s3cr3t"));
    CHECK(contains(text, "[mqtt]\nenabled=yes\nhost=broker.example.net\nport=1883\ntls=yes\nca_file=/etc/ssl/certs/private-ca.pem\ntopic=radioswiss/test"));

    // Saving again is stable.
    CHECK(app::save_application_config(path, back, error));
    CHECK(read_all(path) == text);
}

} // namespace

int main() {
    char tmpl[] = "/tmp/radioswiss-config-XXXXXX";
    const char* dir = mkdtemp(tmpl);
    test_shipped_config();
    if (dir) {
        test_save_keeps_comments(dir);
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
