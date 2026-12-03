/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Small AES-128 block cipher (FIPS-197, encryption only) and CTR mode with a
 * 128-bit big-endian counter, as used by Meshtastic (mbedtls_aes_crypt_ctr).
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace mesh {

class Aes128 {
public:
    explicit Aes128(const uint8_t key[16]);
    void encrypt_block(const uint8_t in[16], uint8_t out[16]) const;

private:
    std::array<uint8_t, 176> round_keys_{};
};

// Encrypts or decrypts (same operation) in place.
void aes128_ctr(const uint8_t key[16], const uint8_t nonce[16], uint8_t* data, std::size_t len);

} // namespace mesh
