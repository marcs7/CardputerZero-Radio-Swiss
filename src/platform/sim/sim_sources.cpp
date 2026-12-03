/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "sim_sources.h"

#include "ax25.h"
#include "igate.h"
#include "meshtastic.h"
#include "loradec/meshcore.h"

#include <array>
#include <ctime>
#include <thread>

namespace platform::sim {
namespace {

using Clock = std::chrono::steady_clock;

// Fictitious stations around the demo area (calls with "SIM" are not issued).
const char* const kVhfTraffic[] = {
    "IU5SIM-9>APDR16,IR5SIM*,WIDE2-1:=4346.69N/01113.12E>APRSdroid mobile",
    "IW5SIM>APMI06,WIDE2-2:@011200z4349.10N/01109.80E_180/004g009t054r000p000P000h71b10153WX Sesto",
    "IR5SIM>APNU19,WIDE2-2:!4352.40N/01117.70E#PHG5360 Digi Monte Morello",
    "IK5SIM-7>APK102,IR5SIM*,WIDE2-1:=4344.20N/01120.05E[Kenwood walk",
    "IZ5SIM-5>APRS,WIDE1-1:>QRV 145.500",
    "IU5SIM-9>APDR16,WIDE1-1:=4346.90N/01114.02E>090/036APRSdroid mobile",
    "IW5SIM-1>APOT30,IR5SIM*,WIDE2-1:!4341.85N/01105.60E-House Scandicci 13.8V",
    "IZ5SIM-5>APRS,WIDE1-1::IU5SIM-9 :ciao, sei in zona?{17",
    "IR5SIM>APNU19,WIDE2-2:;FIERA    *011200z4346.40N/01114.90E/Radio fair",
    "IK5SIM-7>APK102,WIDE1-1:=4344.32N/01120.30E[Kenwood walk",
    "IS5SIM-9>APAT51,WIDE1-1:!4338.20N/01120.80Ek Truck A1",
};

const char* const kLoraTraffic[] = {
    "IU5LRA-7>APLRT1,WIDE1-1:!4347.20N/01115.40E[LoRa tracker",
    "IZ5LRA-10>APLRG1,WIDE1-1:!4348.10NL01116.20E&LoRa iGate Fiesole",
    "IK5LRA-9>APLRT1,WIDE1-1:!4345.00N/01112.10E>LoRa car",
    "IU5LRA-7>APLRT1,WIDE1-1:!4347.31N/01115.62E[LoRa tracker",
};

const char* const kIsTraffic[] = {
    "IR5SIM-10>APMI06,TCPIP*,qAC,T2ITALY:!4355.20N/01106.30EI#Prato gateway",
    "IU5NET>APWW11,TCPIP*,qAC,T2ROMA:=4350.00N/01122.00E-Home on APRS-IS",
    "IZ5NET-9>APDR16,TCPIP*,qAC,T2ITALY:=4343.10N/01110.40E>APRSdroid",
};

} // namespace

// ---------------------------------------------------------------- VHF

SimVhfSource::SimVhfSource(uint32_t seed, int min_interval_ms, int max_interval_ms)
    : rng_(seed), min_ms_(min_interval_ms), max_ms_(max_interval_ms) {}

void SimVhfSource::start(const vhf::VhfConfig&) {
    std::lock_guard<std::mutex> lock(mutex_);
    running_ = true;
    started_ = Clock::now();
    next_ = started_ + std::chrono::milliseconds(1500);
    status_ = vhf::VhfStatus{};
    status_.simulated = true;
    status_.state = vhf::VhfState::Starting;
    status_.detail = "simulated rtl_fm + direwolf";
}

void SimVhfSource::stop() {
    std::lock_guard<std::mutex> lock(mutex_);
    running_ = false;
    status_.state = vhf::VhfState::Off;
}

bool SimVhfSource::poll(std::vector<uint8_t>& frame) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!running_) {
        return false;
    }
    const auto now = Clock::now();
    if (status_.state == vhf::VhfState::Starting && now - started_ > std::chrono::milliseconds(800)) {
        status_.state = vhf::VhfState::Running;
    }
    std::uniform_real_distribution<float> noise(-17.0f, -13.0f);
    status_.audio_dbfs = noise(rng_);
    if (now < next_) {
        return false;
    }
    std::uniform_int_distribution<int> gap(min_ms_, max_ms_);
    next_ = now + std::chrono::milliseconds(gap(rng_));
    aprs::Packet p;
    aprs::parse_tnc2(kVhfTraffic[index_++ % (sizeof(kVhfTraffic) / sizeof(kVhfTraffic[0]))], p);
    std::string error;
    if (!aprs::ax25_encode(p, frame, error)) {
        return false;
    }
    std::uniform_int_distribution<int> level(35, 62);
    status_.last_dw_level = level(rng_);
    ++status_.frames;
    return true;
}

vhf::VhfStatus SimVhfSource::status() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return status_;
}

// ---------------------------------------------------------------- LoRa

SimLoraRadio::SimLoraRadio(uint32_t seed) : rng_(seed) {}

bool SimLoraRadio::begin(std::string&) {
    next_ = Clock::now() + std::chrono::seconds(4);
    return true;
}

void SimLoraRadio::end() {}

bool SimLoraRadio::configure(const radio::LoraModem& modem, std::string&) {
    sync_ = modem.sync_word;
    // 0x12 is also the LoRa-APRS sync word: MeshCore presets are the 62.5 kHz ones and 869.525.
    const bool meshcore = sync_ == 0x12 && (modem.bandwidth_hz == 62500 || modem.freq_hz == 869525000);
    if (sync_ == 0x12 && !meshcore) sync_ = 0;
    mesh_ = sync_ == mesh::kMeshSyncWord || meshcore || sync_ == 0x34;
    next_ = Clock::now() + std::chrono::milliseconds(mesh_ ? 1500 : 3000);
    return true;
}
bool SimLoraRadio::set_frequency(uint32_t, std::string&) { return true; }
bool SimLoraRadio::start_rx(uint32_t, std::string&) { return true; }
bool SimLoraRadio::start_cad(uint32_t, std::string&) { return true; }
bool SimLoraRadio::standby(std::string&) { return true; }

radio::RadioEvent SimLoraRadio::poll(radio::RxPacket& packet, std::string&) {
    const auto now = Clock::now();
    if (now < next_) {
        return radio::RadioEvent::None;
    }
    std::uniform_int_distribution<int> gap(mesh_ ? 2500 : 7000, mesh_ ? 6000 : 14000);
    next_ = now + std::chrono::milliseconds(gap(rng_));
    if (mesh_ && sync_ != mesh::kMeshSyncWord) {
        const uint32_t ts = static_cast<uint32_t>(std::time(nullptr));
        if (sync_ == 0x12) {
            // MeshCore: adverts of two fictitious repeaters and Public channel messages.
            static const char* kNames[] = {"FI-Rpt Sim", "Fiesole Sim"};
            static const char* kTexts[] = {"ciao dal public", "test meshcore", "ricevuto, 3 hop"};
            if (index_ % 2 == 0) {
                uint8_t key[32];
                for (int i = 0; i < 32; ++i) key[i] = static_cast<uint8_t>(0x40 + i + (index_ / 2) % 2);
                const int k = static_cast<int>((index_ / 2) % 2);
                packet.data = decoder::meshcore::encode_advert(key, ts, 2, true, kDemoLat + 0.02 * k, kDemoLon - 0.03 * k,
                                                               kNames[k], static_cast<uint8_t>(index_ % 3));
            } else {
                packet.data = decoder::meshcore::encode_group_text(decoder::meshcore::public_channel(), ts, "SimUser",
                                                                   kTexts[index_ % 3], static_cast<uint8_t>(index_ % 4));
            }
        } else {
            // LoRaWAN unconfirmed data up from a TTN DevAddr (payload stays encrypted).
            const uint32_t dev = 0x260B1A2Cu + static_cast<uint32_t>(index_ % 3);
            const uint16_t fcnt = static_cast<uint16_t>(100 + index_);
            packet.data = {0x40, static_cast<uint8_t>(dev), static_cast<uint8_t>(dev >> 8), static_cast<uint8_t>(dev >> 16),
                           static_cast<uint8_t>(dev >> 24), 0x80, static_cast<uint8_t>(fcnt), static_cast<uint8_t>(fcnt >> 8),
                           0x01};
            for (int i = 0; i < 12; ++i) packet.data.push_back(static_cast<uint8_t>(rng_()));
        }
        ++index_;
        std::uniform_real_distribution<float> rssi(-122.0f, -90.0f);
        std::uniform_real_distribution<float> snr(-15.0f, 7.0f);
        packet.rssi_dbm = rssi(rng_);
        packet.snr_db = snr(rng_);
        packet.signal_rssi_dbm = packet.rssi_dbm;
        packet.crc_error = false;
        return radio::RadioEvent::RxDone;
    }
    if (mesh_) {
        // Fictitious nodes around the demo area on the default LongFast channel.
        struct SimNode {
            uint32_t num;
            const char* long_name;
            const char* short_name;
            double dlat, dlon;
        };
        static const SimNode kNodes[] = {
            {0x1a2b3c01, "Firenze Base", "FIBS", 0.010, -0.020},
            {0x1a2b3c02, "Fiesole Hill", "FSL", 0.035, 0.030},
            {0x1a2b3c03, "Bike tracker", "BK1", -0.018, 0.012},
            {0x1a2b3c04, "Router Monte", "RTM", -0.060, -0.045},
        };
        static const char* kTexts[] = {"ciao a tutti", "test mesh da Fiesole", "qualcuno in ascolto?",
                                       "segnale ok, 2 hop", "buona serata"};
        std::array<uint8_t, 16> key{};
        mesh::expand_key({1}, key);
        const auto& n = kNodes[index_ % 4];
        mesh::Header h;
        h.dest = mesh::kBroadcast;
        h.from = n.num;
        h.id = mesh_id_++;
        const int hops = static_cast<int>(index_ % 3);
        h.flags = static_cast<uint8_t>((3 << 5) | (3 - hops));
        h.channel = mesh::channel_hash("LongFast", key);
        h.relay_node = static_cast<uint8_t>(n.num);
        const int kind = static_cast<int>(index_ % 3);  // with 4 nodes: every node sends every kind
        if (kind == 0) {
            mesh::User u;
            u.id = mesh::node_id(n.num);
            u.long_name = n.long_name;
            u.short_name = n.short_name;
            packet.data = mesh::build_frame(h, key, mesh::kPortNodeInfo, mesh::build_user(u));
        } else if (kind == 1) {
            packet.data = mesh::build_frame(h, key, mesh::kPortPosition,
                                            mesh::build_position(kDemoLat + n.dlat, kDemoLon + n.dlon, 60));
        } else {
            const std::string t = kTexts[index_ % 5];
            packet.data = mesh::build_frame(h, key, mesh::kPortText, std::vector<uint8_t>(t.begin(), t.end()));
        }
        ++index_;
        std::uniform_real_distribution<float> rssi(-120.0f, -85.0f);
        std::uniform_real_distribution<float> snr(-14.0f, 8.0f);
        packet.rssi_dbm = rssi(rng_);
        packet.snr_db = snr(rng_);
        packet.signal_rssi_dbm = packet.rssi_dbm;
        packet.crc_error = false;
        return radio::RadioEvent::RxDone;
    }
    aprs::Packet p;
    aprs::parse_tnc2(kLoraTraffic[index_++ % (sizeof(kLoraTraffic) / sizeof(kLoraTraffic[0]))], p);
    packet.data = aprs::lora_aprs_encode(p);
    std::uniform_real_distribution<float> rssi(-118.0f, -88.0f);
    std::uniform_real_distribution<float> snr(-12.0f, 9.0f);
    packet.rssi_dbm = rssi(rng_);
    packet.snr_db = snr(rng_);
    packet.signal_rssi_dbm = packet.rssi_dbm;
    packet.crc_error = false;
    return radio::RadioEvent::RxDone;
}

bool SimLoraRadio::read_rssi(float& dbm, std::string&) {
    std::uniform_real_distribution<float> n(-121.0f, -117.0f);
    dbm = n(rng_);
    return true;
}

bool SimLoraRadio::transmit(const std::vector<uint8_t>& payload, int8_t, std::string&) {
    std::this_thread::sleep_for(std::chrono::milliseconds(50 + payload.size()));
    ++transmitted_;
    return true;
}

// ---------------------------------------------------------------- APRS-IS

SimAprsIs::SimAprsIs(uint32_t seed) : rng_(seed) {}

void SimAprsIs::start(const net::AprsIsConfig&) {
    std::lock_guard<std::mutex> lock(mutex_);
    status_ = net::IsStatus{};
    status_.simulated = true;
    status_.state = net::IsState::Connecting;
    status_.peer = "simulator";
    started_ = Clock::now();
    next_ = started_ + std::chrono::seconds(5);
}

void SimAprsIs::stop() {
    std::lock_guard<std::mutex> lock(mutex_);
    status_.state = net::IsState::Off;
    status_.verified = false;
}

bool SimAprsIs::send(const std::string& line) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (status_.state != net::IsState::Connected) {
        return false;
    }
    sent_.push_back(line);
    ++status_.lines_tx;
    return true;
}

bool SimAprsIs::poll_line(std::string& line) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto now = Clock::now();
    if (status_.state == net::IsState::Connecting && now - started_ > std::chrono::milliseconds(1200)) {
        status_.state = net::IsState::Connected;
        status_.verified = true;
        status_.server_name = "T2SIM";
        status_.connected_since = now;
        ++status_.connects;
    }
    if (status_.state != net::IsState::Connected || now < next_) {
        return false;
    }
    std::uniform_int_distribution<int> gap(9000, 20000);
    next_ = now + std::chrono::milliseconds(gap(rng_));
    line = kIsTraffic[index_++ % (sizeof(kIsTraffic) / sizeof(kIsTraffic[0]))];
    ++status_.lines_rx;
    return true;
}

net::IsStatus SimAprsIs::status() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return status_;
}

bool SimAprsIs::ready() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return status_.state == net::IsState::Connected && status_.verified;
}

std::vector<std::string> SimAprsIs::sent() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return sent_;
}

} // namespace platform::sim
