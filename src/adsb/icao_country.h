/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Country (state of registry) of an aircraft from its 24-bit ICAO address. Address blocks
 * from the allocation table of ICAO Annex 10 Vol. III, Chapter 9 (as tabulated by tar1090,
 * html/flags.js). Offline, no network needed.
 */

#pragma once

#include <cstdint>

namespace adsb {

struct CountryBlock {
    uint32_t first;
    uint32_t last;
    const char* name;  // ASCII, e.g. "Italy"
    const char* iso;   // ISO 3166 alpha-2, e.g. "IT"; empty for ICAO/international blocks
};

// nullptr when the address is in no allocated block.
const CountryBlock* icao_country(uint32_t icao);

} // namespace adsb
