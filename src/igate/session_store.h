/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * MarcS7 - IS0LTD
 *
 * Persist the iGate session (packet log and heard stations) as JSONL:
 * one record per line, "type":"log" or "type":"station". The file is
 * rewritten atomically (tmp + rename) on each save; loads are best-effort
 * and corrupt lines are skipped.
 */

#pragma once

#include "igate_core.h"

#include <deque>
#include <string>
#include <vector>

namespace igate {

// Writes log (newest first) and stations (newest first) to <path>.
// Returns false on I/O errors; callers should treat the failure as non fatal.
bool save_session(const std::string& path, const std::deque<PacketRecord>& log,
                  const std::vector<Station>& stations);

// Reads <path>. Lines that fail to parse are ignored; it is not an error if
// some lines are skipped. Returns false only when the file cannot be read.
bool load_session(const std::string& path, std::deque<PacketRecord>& log,
                  std::vector<Station>& stations);

} // namespace igate
