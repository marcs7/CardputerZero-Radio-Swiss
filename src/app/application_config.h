/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD (modifications)
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "runtime/radio_runtime.h"

#include <string>

namespace app {

struct ApplicationConfig {
    bool dark_mode = true;
    // [station] [aprsis] [vhf] [lora] [tracker] [gps] + backends / tool paths;
    // hand-edited: [radio] = SX1262 wiring, [cap] = cap type + CC1101 wiring, [tools]
    platform::runtime::RuntimeConfig runtime;
};

// Unknown keys are ignored; malformed values are reported but parsing goes on
// (the offending value keeps its default) so one typo can't brick the app.
bool load_application_config(const std::string& path,
                             ApplicationConfig& config,
                             std::string& error);

// Rewrites [application], [station], [aprsis], [vhf], [lora], [tracker] and [gps];
// other sections (the hand-edited [radio], [cap], [tools]) are preserved verbatim.
bool save_application_config(const std::string& path,
                             const ApplicationConfig& config,
                             std::string& error);

} // namespace app
