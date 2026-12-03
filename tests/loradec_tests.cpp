/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Host unit tests for the LoRa packet decoder library (no LVGL, no hardware).
 * Ported from the author's LoRa Decoder app (src/loradec), PCAP test left out.
 */

#include "loradec/aes.h"
#include "loradec/decoded_packet.h"
#include "loradec/frequency_plan.h"
#include "loradec/lorawan.h"
#include "loradec/meshtastic.h"
#include "loradec/packet_decoder.h"
#include "loradec/meshcore.h"
#include "loradec/sha256.h"
#include "loradec/protobuf_reader.h"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace decoder;

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond)                                                            \
    do {                                                                       \
        ++g_checks;                                                            \
        if (!(cond)) {                                                         \
            ++g_failures;                                                      \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
        }                                                                      \
    } while (0)

static std::vector<uint8_t> from_hex(const std::string& hex) {
    std::vector<uint8_t> out;
    for (std::size_t i = 0; i + 1 < hex.size(); i += 2) {
        out.push_back(static_cast<uint8_t>(std::stoi(hex.substr(i, 2), nullptr, 16)));
    }
    return out;
}

static std::string field(const DecodedPacket& p, const std::string& key) {
    for (const auto& f : p.fields) {
        if (f.key == key) return f.value;
    }
    return "<missing>";
}

static void test_aes() {
    // FIPS-197 Appendix C vectors
    const auto pt = from_hex("00112233445566778899aabbccddeeff");
    uint8_t out[16];
    Aes aes;
    CHECK(aes.set_key(from_hex("000102030405060708090a0b0c0d0e0f").data(), 16));
    aes.encrypt_block(pt.data(), out);
    CHECK(to_hex(out, 16, 0) == "69C4E0D86A7B0430D8CDB78070B4C55A");

    CHECK(aes.set_key(from_hex("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f").data(), 32));
    aes.encrypt_block(pt.data(), out);
    CHECK(to_hex(out, 16, 0) == "8EA2B7CA516745BFEAFC49904B496089");

    // NIST SP800-38A F.5.1 CTR-AES128
    const auto key = from_hex("2b7e151628aed2a6abf7158809cf4f3c");
    const auto ctr = from_hex("f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff");
    const auto p = from_hex("6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e51");
    std::vector<uint8_t> c(p.size());
    CHECK(aes_ctr_xcrypt(key.data(), 16, ctr.data(), p.data(), p.size(), c.data()));
    CHECK(to_hex(c.data(), c.size(), 0) ==
          "874D6191B620E3261BEF6864990DB6CE9806F66B7970FDFF8617187BB9FFFDFF");
}

static void test_meshtastic_constants() {
    meshtastic::ChannelKey lf{"LongFast", meshtastic::default_key()};
    CHECK(lf.hash() == 0x08);
    CHECK(meshtastic::expand_psk({1}) == meshtastic::default_key());

    const auto* us = meshtastic::find_region("US");
    const auto* eu = meshtastic::find_region("EU_868");
    CHECK(us && eu);
    const auto& long_fast = meshtastic::modem_presets()[0];
    CHECK(meshtastic::default_frequency_hz(*us, long_fast, "LongFast") == 906875000);
    CHECK(meshtastic::default_frequency_hz(*eu, long_fast, "LongFast") == 869525000);

    std::vector<uint8_t> b64;
    CHECK(base64_decode("AQ==", b64) && b64.size() == 1 && b64[0] == 1);
}

static std::vector<uint8_t> build_meshtastic_packet(uint32_t from, uint32_t to, uint32_t id,
                                                    const std::vector<uint8_t>& data_pb,
                                                    const std::string& channel) {
    meshtastic::ChannelKey ck{channel, meshtastic::default_key()};
    std::vector<uint8_t> pkt(16);
    auto put32 = [&](std::size_t off, uint32_t v) {
        for (int i = 0; i < 4; ++i) pkt[off + i] = static_cast<uint8_t>(v >> (8 * i));
    };
    put32(0, to);
    put32(4, from);
    put32(8, id);
    pkt[12] = static_cast<uint8_t>((3 << 5) | 3);  // hop_start 3, hop_limit 3
    pkt[13] = ck.hash();
    meshtastic::Header h;
    meshtastic::parse_header(pkt.data(), pkt.size(), h);
    std::vector<uint8_t> enc;
    meshtastic::decrypt(h, ck.key, data_pb.data(), data_pb.size(), enc);
    pkt.insert(pkt.end(), enc.begin(), enc.end());
    return pkt;
}

static void test_meshtastic_roundtrip() {
    // Data { portnum: TEXT_MESSAGE_APP(1), payload: "hello mesh" }
    std::vector<uint8_t> pb = {0x08, 0x01, 0x12, 10};
    const std::string text = "hello mesh";
    pb.insert(pb.end(), text.begin(), text.end());
    auto pkt = build_meshtastic_packet(0xdeadbeef, 0xffffffff, 0x12345678, pb, "LongFast");

    DecodeContext ctx;
    ctx.sync_word = meshtastic::kSyncWord;
    auto p = decode_packet(pkt.data(), pkt.size(), ctx);
    CHECK(p.protocol == Protocol::Meshtastic);
    CHECK(field(p, "Text") == "hello mesh");
    CHECK(field(p, "From") == "!deadbeef");
    CHECK(field(p, "To") == "^all");
    CHECK(field(p, "Channel") == "LongFast");
    CHECK(p.summary == "!deadbeef \"hello mesh\"");

    // Position: lat 45.4642040 lon 9.1899820 (sfixed32 * 1e7)
    std::vector<uint8_t> pos = {0x0d};
    int32_t lat = 454642040, lon = 91899820;
    for (int i = 0; i < 4; ++i) pos.push_back(static_cast<uint8_t>(static_cast<uint32_t>(lat) >> (8 * i)));
    pos.push_back(0x15);
    for (int i = 0; i < 4; ++i) pos.push_back(static_cast<uint8_t>(static_cast<uint32_t>(lon) >> (8 * i)));
    std::vector<uint8_t> pb2 = {0x08, 0x03, 0x12, static_cast<uint8_t>(pos.size())};
    pb2.insert(pb2.end(), pos.begin(), pos.end());
    auto pkt2 = build_meshtastic_packet(0x0a0b0c0d, 0xffffffff, 77, pb2, "MediumFast");
    auto p2 = decode_packet(pkt2.data(), pkt2.size(), ctx);
    CHECK(field(p2, "Latitude") == "45.464204");
    CHECK(field(p2, "Longitude") == "9.189982");
    CHECK(field(p2, "Channel") == "MediumFast");

    // Wrong key -> still Meshtastic, flagged encrypted
    pkt[13] ^= 0x55;
    auto p3 = decode_packet(pkt.data(), pkt.size(), ctx);
    CHECK(p3.protocol == Protocol::Meshtastic);
    CHECK(p3.summary.find("enc") != std::string::npos);
}

static void test_lorawan() {
    const auto frame = from_hex("40F17DBE4900020001954378762B11FF0D");
    auto f = lorawan::parse(frame.data(), frame.size());
    CHECK(f.valid);
    CHECK(f.mtype == lorawan::MType::UnconfirmedUp);
    CHECK(f.dev_addr == 0x49BE7DF1);
    CHECK(f.fcnt == 2);
    CHECK(f.has_fport && f.fport == 1);
    CHECK(f.frm_payload_len == 4);
    CHECK(f.mic == 0x0DFF112B);

    DecodeContext ctx;
    auto p = decode_packet(frame.data(), frame.size(), ctx);
    CHECK(p.protocol == Protocol::LoRaWAN);
    CHECK(field(p, "DevAddr") == "49BE7DF1");
    CHECK(p.summary == "UnconfUp 49BE7DF1 fc2 p1");

    // Join request: MHDR 00, JoinEUI, DevEUI, DevNonce, MIC = 23 bytes
    const auto join = from_hex("00DC0000D07ED5B37000000000000000001F09A0B1C2D3");
    CHECK(join.size() == 23);
    auto pj = decode_packet(join.data(), join.size(), ctx);
    CHECK(pj.protocol == Protocol::LoRaWAN);
    CHECK(field(pj, "JoinEUI") == "70B3D57ED00000DC");

    CHECK(lorawan::describe_dev_addr(0x26011234).find("13 (TTN)") != std::string::npos);

    // Garbage on public sync word -> raw
    const auto junk = from_hex("FF0102");
    auto pr = decode_packet(junk.data(), junk.size(), ctx);
    CHECK(pr.protocol == Protocol::Raw);
}

static void test_raw_text_and_plans() {
    const std::string t = "HELLO LORA 123";
    DecodeContext ctx;
    ctx.sync_word = 0x12;
    auto p = decode_packet(reinterpret_cast<const uint8_t*>(t.data()), t.size(), ctx);
    CHECK(p.protocol == Protocol::Raw);
    CHECK(field(p, "Text") == t);

    const auto* eu = find_band_plan("EU868");
    CHECK(eu != nullptr);
    auto targets = build_scan_targets(*eu, ScanProfile::All);
    CHECK(!targets.empty());
    CHECK(targets[0].label == "MT LongFast");
    CHECK(targets[0].modem.freq_hz == 869525000);
    auto lw = build_scan_targets(*eu, ScanProfile::LoRaWAN);
    CHECK(lw.size() == 8);
    CHECK(lw[0].sf_mask == sf_mask_range(7, 12));
    CHECK(format_mhz(868100000) == "868.100");
    CHECK(format_bw(62500) == "62.5k");

    LoraModem m;
    m.spreading_factor = 7;
    m.bandwidth_hz = 125000;
    m.preamble = 8;
    const double toa = time_on_air_ms(m, 10);
    CHECK(toa > 40.0 && toa < 42.0);  // ~41.2 ms (Semtech calculator)

    CHECK(looks_like_protobuf(reinterpret_cast<const uint8_t*>("\x08\x01"), 2));
}

static std::vector<uint8_t> pb_field_bytes(uint32_t field, const std::vector<uint8_t>& b) {
    std::vector<uint8_t> out = {static_cast<uint8_t>((field << 3) | 2), static_cast<uint8_t>(b.size())};
    out.insert(out.end(), b.begin(), b.end());
    return out;
}

static std::vector<uint8_t> pb_fixed32(uint32_t field, uint32_t v) {
    std::vector<uint8_t> out = {static_cast<uint8_t>((field << 3) | 5)};
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>(v >> (8 * i)));
    return out;
}

static std::vector<uint8_t> data_msg(uint8_t port, const std::vector<uint8_t>& payload) {
    std::vector<uint8_t> pb = {0x08, port};
    auto f = pb_field_bytes(2, payload);
    pb.insert(pb.end(), f.begin(), f.end());
    return pb;
}

static void test_more_meshtastic() {
    DecodeContext ctx;
    ctx.sync_word = meshtastic::kSyncWord;

    // WAYPOINT: name "Rifugio", lat/lon
    std::vector<uint8_t> wp = {0x08, 0x07};
    auto lat = pb_fixed32(2, 454642040), lon = pb_fixed32(3, 91899820);
    wp.insert(wp.end(), lat.begin(), lat.end());
    wp.insert(wp.end(), lon.begin(), lon.end());
    auto nm = pb_field_bytes(6, std::vector<uint8_t>({'R', 'i', 'f', 'u', 'g', 'i', 'o'}));
    wp.insert(wp.end(), nm.begin(), nm.end());
    auto pkt = build_meshtastic_packet(0x11223344, 0xffffffff, 9, data_msg(8, wp), "LongFast");
    auto p = decode_packet(pkt.data(), pkt.size(), ctx);
    CHECK(field(p, "Name") == "Rifugio");
    CHECK(field(p, "Position") == "45.46420,9.18998");
    CHECK(p.summary == "!11223344 waypoint Rifugio");

    // NEIGHBORINFO: node 0xa1b2c3d4, one neighbor 0x01020304 snr 6.5
    std::vector<uint8_t> nb = {0x08, 0xd4, 0x87, 0xcb, 0x8d, 0x0a};  // varint 0xa1b2c3d4
    std::vector<uint8_t> neigh = {0x08, 0x84, 0x86, 0x88, 0x08};    // varint 0x01020304
    float snr = 6.5f;
    uint32_t bits;
    std::memcpy(&bits, &snr, 4);
    auto s1 = pb_fixed32(2, bits);
    neigh.insert(neigh.end(), s1.begin(), s1.end());
    auto nf = pb_field_bytes(4, neigh);
    nb.insert(nb.end(), nf.begin(), nf.end());
    pkt = build_meshtastic_packet(0xa1b2c3d4, 0xffffffff, 10, data_msg(71, nb), "LongFast");
    p = decode_packet(pkt.data(), pkt.size(), ctx);
    CHECK(field(p, "Node") == "!a1b2c3d4");
    CHECK(field(p, "Neighbor") == "!01020304  SNR 6.5");
    CHECK(p.summary == "!a1b2c3d4 neighbors 1");

    // MAP_REPORT: short name + firmware
    std::vector<uint8_t> mr = pb_field_bytes(2, std::vector<uint8_t>({'M', 'I', 'B'}));
    auto fw = pb_field_bytes(5, std::vector<uint8_t>({'2', '.', '6'}));
    mr.insert(mr.end(), fw.begin(), fw.end());
    pkt = build_meshtastic_packet(0x55667788, 0xffffffff, 11, data_msg(73, mr), "LongFast");
    p = decode_packet(pkt.data(), pkt.size(), ctx);
    CHECK(field(p, "Firmware") == "2.6");
    CHECK(p.summary == "!55667788 map report MIB");

    // LongTurbo exists and fits US (500 kHz slots) but not EU_868 (250 kHz wide region)
    const meshtastic::ModemPreset* lt = nullptr;
    for (const auto& pr : meshtastic::modem_presets()) if (std::string(pr.name) == "LongTurbo") lt = &pr;
    CHECK(lt && lt->bandwidth_hz == 500000 && lt->spreading_factor == 11 && lt->coding_rate == 8);
    const uint32_t f_us = meshtastic::default_frequency_hz(*meshtastic::find_region("US"), *lt, "LongTurbo");
    CHECK(f_us > 902000000 && f_us < 928000000);
    CHECK(meshtastic::default_frequency_hz(*meshtastic::find_region("EU_868"), *lt, "LongTurbo") == 0);
}

static void test_crypto_primitives() {
    uint8_t d[32];
    sha256(reinterpret_cast<const uint8_t*>("abc"), 3, d);
    CHECK(to_hex(d, 32, 0) == "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD");
    sha256(nullptr, 0, d);
    CHECK(to_hex(d, 32, 0) == "E3B0C44298FC1C149AFBF4C8996FB92427AE41E4649B934CA495991B7852B855");
    // RFC 4231 test case 2
    const std::string key = "Jefe", msg = "what do ya want for nothing?";
    hmac_sha256(reinterpret_cast<const uint8_t*>(key.data()), key.size(),
                reinterpret_cast<const uint8_t*>(msg.data()), msg.size(), d);
    CHECK(to_hex(d, 32, 0) == "5BDCC146BF60754E6A042426089575C75A003F089D2739839DEC58B964EC3843");
    // AES-128 decrypt (FIPS-197 C.1 inverse)
    const auto k = from_hex("000102030405060708090a0b0c0d0e0f");
    const auto ct = from_hex("69c4e0d86a7b0430d8cdb78070b4c55a");
    uint8_t pt[16];
    CHECK(aes_ecb_decrypt(k.data(), 16, ct.data(), 16, pt));
    CHECK(to_hex(pt, 16, 0) == "00112233445566778899AABBCCDDEEFF");
    const auto k256 = from_hex("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f");
    const auto ct256 = from_hex("8ea2b7ca516745bfeafc49904b496089");
    CHECK(aes_ecb_decrypt(k256.data(), 32, ct256.data(), 16, pt));
    CHECK(to_hex(pt, 16, 0) == "00112233445566778899AABBCCDDEEFF");
}

static void test_meshcore() {
    using namespace decoder::meshcore;
    CHECK(public_channel().hash() == 0x11);

    // Reference GRP_TXT built with Python `cryptography` (independent implementation).
    const auto grp = from_hex("15023a7f11c6704580faadde3bc6a4be0c78d48fdb6efce565f2155dca5db83b6fd4f4685175cb");
    DecodeContext ctx;
    ctx.sync_word = kSyncWord;
    ctx.bandwidth_hz = 62500;
    auto p = decode_packet(grp.data(), grp.size(), ctx);
    CHECK(p.protocol == Protocol::MeshCore);
    CHECK(field(p, "Channel") == "Public");
    CHECK(field(p, "Sender") == "IS0LTD (unverified)");
    CHECK(field(p, "Message") == "ciao Cagliari");
    CHECK(field(p, "Path") == "3a>7f (2 hops)");
    CHECK(p.summary == "#Public IS0LTD: ciao Cagliari h2");

    // Same packet with a corrupted MAC: stays MeshCore but not decrypted.
    auto bad = grp;
    bad[5] ^= 0xFF;
    p = decode_packet(bad.data(), bad.size(), ctx);
    CHECK(p.protocol == Protocol::MeshCore);
    CHECK(p.summary.find("GRP ch 11 enc") == 0);

    // Reference advert: transport flood, 2-byte path hashes, repeater with location and name.
    const auto adv = from_hex(
        "103412000042aabbccdd000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f2035086b"
        "77777777777777777777777777777777777777777777777777777777777777777777777777777777777777777777"
        "77777777777777777777777777777777777792d404570218258b004341315f7265706561746572");
    Packet pk;
    CHECK(parse(adv.data(), adv.size(), pk));
    CHECK(pk.has_transport && pk.transport_codes[0] == 0x1234 && pk.path_hash_size == 2 && pk.path_hops == 2);
    ctx.bandwidth_hz = 125000;  // strong proof needed off the narrow channel
    p = decode_packet(adv.data(), adv.size(), ctx);
    CHECK(p.protocol == Protocol::MeshCore);
    CHECK(field(p, "Node type") == "repeater");
    CHECK(field(p, "Name") == "CA1_repeater");
    CHECK(field(p, "Position") == "39.25730,9.11900");
    CHECK(field(p, "Path") == "aabb>ccdd (2 hops)");
    CHECK(p.summary == "ADV repeater CA1_repeater h2");

    // Encoder round trips (used by the simulator).
    const auto enc = encode_group_text(public_channel(), 1795700000U, "Marco", "prova", 0);
    p = decode_packet(enc.data(), enc.size(), ctx);
    CHECK(field(p, "Message") == "prova");
    uint8_t key[32] = {};
    const auto adv2 = encode_advert(key, 1795700000U, 1, false, 0, 0, "IS0LTD-T", 1);
    p = decode_packet(adv2.data(), adv2.size(), ctx);
    CHECK(p.summary == "ADV companion IS0LTD-T h1");

    // Custom channel secret from config text (hex and base64).
    decoder::meshcore::Channel custom{"Sardegna", {}};
    CHECK(parse_secret("00112233445566778899aabbccddeeff", custom.secret));
    std::array<uint8_t, 16> b64{};
    CHECK(parse_secret("izOH6cXN6mrJ5e26oRXNcg==", b64) && b64 == public_channel().secret);
    std::vector<decoder::meshcore::Channel> channels = {custom};
    const auto priv = encode_group_text(custom, 1795700000U, "IS0LTD", "canale privato", 0);
    ctx.meshcore_channels = &channels;
    p = decode_packet(priv.data(), priv.size(), ctx);
    CHECK(field(p, "Channel") == "Sardegna");
    ctx.meshcore_channels = nullptr;

    // ASCII sensor on the same private sync word must not look like MeshCore.
    const std::string t = "T=21.5C H=48%";
    p = decode_packet(reinterpret_cast<const uint8_t*>(t.data()), t.size(), ctx);
    CHECK(p.protocol == Protocol::Raw);

    // Scan targets for Sardinia
    const auto* eu = find_band_plan("EU868");
    const auto mc = build_scan_targets(*eu, ScanProfile::MeshCore);
    CHECK(mc.size() == 4);
    CHECK(mc[0].label == "MC EU Narrow" && mc[0].modem.freq_hz == 869618000 && mc[0].modem.bandwidth_hz == 62500 &&
          mc[0].modem.spreading_factor == 8 && mc[0].modem.coding_rate == 8 && mc[0].modem.sync_word == 0x12 &&
          mc[0].modem.preamble == 32);
    bool all_has_mc = false;
    for (const auto& tg : build_scan_targets(*eu, ScanProfile::All)) all_has_mc |= tg.label == "MC EU Narrow";
    CHECK(all_has_mc);

    // Every band plan the Cap covers, except KR920/IN865, has MeshCore targets (issue: US915 was empty).
    const auto* us = find_band_plan("US915");
    const auto mcus = build_scan_targets(*us, ScanProfile::MeshCore);
    CHECK(!mcus.empty() && mcus[0].label == "MC US" && mcus[0].modem.freq_hz == 910525000 &&
          mcus[0].modem.bandwidth_hz == 62500 && mcus[0].modem.spreading_factor == 7 && mcus[0].modem.preamble == 32);
    for (const char* name : {"AU915", "AS923", "EU433"}) {
        CHECK(!build_scan_targets(*find_band_plan(name), ScanProfile::MeshCore).empty());
    }
    for (const char* name : {"EU868", "US915", "AU915", "AS923", "EU433"}) {
        const auto* plan = find_band_plan(name);
        for (const auto& tg : build_scan_targets(*plan, ScanProfile::MeshCore)) {
            CHECK(tg.modem.freq_hz >= plan->sweep_start_hz && tg.modem.freq_hz <= plan->sweep_end_hz);
        }
    }
}

int main() {
    test_aes();
    test_meshtastic_constants();
    test_meshtastic_roundtrip();
    test_lorawan();
    test_raw_text_and_plans();
    test_more_meshtastic();
    test_crypto_primitives();
    test_meshcore();
    std::printf("%d/%d checks passed\n", g_checks - g_failures, g_checks);
    return g_failures == 0 ? 0 : 1;
}
