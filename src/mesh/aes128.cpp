/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "aes128.h"

#include <cstring>

namespace mesh {
namespace {

uint8_t sbox[256];

void init_sbox() {
    static bool done = false;
    if (done) return;
    // Generate the S-box from the multiplicative inverse in GF(2^8) + affine transform.
    uint8_t p = 1, q = 1;
    do {
        p = static_cast<uint8_t>(p ^ (p << 1) ^ ((p & 0x80) ? 0x1B : 0));  // p * 3
        q ^= static_cast<uint8_t>(q << 1);                                   // q / 3
        q ^= static_cast<uint8_t>(q << 2);
        q ^= static_cast<uint8_t>(q << 4);
        if (q & 0x80) q ^= 0x09;
        const uint8_t x = static_cast<uint8_t>(q ^ (q << 1 | q >> 7) ^ (q << 2 | q >> 6) ^ (q << 3 | q >> 5) ^
                                               (q << 4 | q >> 4));
        sbox[p] = static_cast<uint8_t>(x ^ 0x63);
    } while (p != 1);
    sbox[0] = 0x63;
    done = true;
}

uint8_t xtime(uint8_t x) {
    return static_cast<uint8_t>((x << 1) ^ ((x & 0x80) ? 0x1B : 0));
}

} // namespace

Aes128::Aes128(const uint8_t key[16]) {
    init_sbox();
    std::memcpy(round_keys_.data(), key, 16);
    uint8_t rcon = 1;
    for (int i = 16; i < 176; i += 4) {
        uint8_t t[4];
        std::memcpy(t, &round_keys_[static_cast<std::size_t>(i - 4)], 4);
        if (i % 16 == 0) {
            const uint8_t u = t[0];
            t[0] = static_cast<uint8_t>(sbox[t[1]] ^ rcon);
            t[1] = sbox[t[2]];
            t[2] = sbox[t[3]];
            t[3] = sbox[u];
            rcon = xtime(rcon);
        }
        for (int k = 0; k < 4; ++k) {
            round_keys_[static_cast<std::size_t>(i + k)] =
                static_cast<uint8_t>(round_keys_[static_cast<std::size_t>(i - 16 + k)] ^ t[k]);
        }
    }
}

void Aes128::encrypt_block(const uint8_t in[16], uint8_t out[16]) const {
    uint8_t s[16];
    for (int i = 0; i < 16; ++i) s[i] = static_cast<uint8_t>(in[i] ^ round_keys_[static_cast<std::size_t>(i)]);
    for (int round = 1; round <= 10; ++round) {
        uint8_t t[16];
        // SubBytes + ShiftRows (column-major state)
        for (int c = 0; c < 4; ++c) {
            for (int r = 0; r < 4; ++r) t[c * 4 + r] = sbox[s[((c + r) % 4) * 4 + r]];
        }
        if (round != 10) {  // MixColumns
            for (int c = 0; c < 4; ++c) {
                uint8_t* col = &t[c * 4];
                const uint8_t a0 = col[0], a1 = col[1], a2 = col[2], a3 = col[3];
                const uint8_t all = static_cast<uint8_t>(a0 ^ a1 ^ a2 ^ a3);
                col[0] = static_cast<uint8_t>(a0 ^ all ^ xtime(static_cast<uint8_t>(a0 ^ a1)));
                col[1] = static_cast<uint8_t>(a1 ^ all ^ xtime(static_cast<uint8_t>(a1 ^ a2)));
                col[2] = static_cast<uint8_t>(a2 ^ all ^ xtime(static_cast<uint8_t>(a2 ^ a3)));
                col[3] = static_cast<uint8_t>(a3 ^ all ^ xtime(static_cast<uint8_t>(a3 ^ a0)));
            }
        }
        for (int i = 0; i < 16; ++i)
            s[i] = static_cast<uint8_t>(t[i] ^ round_keys_[static_cast<std::size_t>(round * 16 + i)]);
    }
    std::memcpy(out, s, 16);
}

void aes128_ctr(const uint8_t key[16], const uint8_t nonce[16], uint8_t* data, std::size_t len) {
    const Aes128 aes(key);
    uint8_t counter[16];
    std::memcpy(counter, nonce, 16);
    uint8_t stream[16];
    for (std::size_t off = 0; off < len; off += 16) {
        aes.encrypt_block(counter, stream);
        const std::size_t n = len - off < 16 ? len - off : 16;
        for (std::size_t i = 0; i < n; ++i) data[off + i] ^= stream[i];
        for (int i = 15; i >= 0; --i) {  // big-endian increment
            if (++counter[i] != 0) break;
        }
    }
}

} // namespace mesh
