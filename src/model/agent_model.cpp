/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "agent_model.h"

#include <chrono>
#include <cstdio>
#include <random>

namespace model {

std::string AgentModel::new_thread_id() const {
    // Format: <prefix><unix_seconds>_<4 hex>. Matches the server's own
    // thread_<name>_<unix> convention closely enough for cron alignment while
    // staying recognisable in the shared backend.
    const auto now = std::chrono::system_clock::now();
    const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count();
    std::random_device device;
    std::mt19937 generator(device());
    std::uniform_int_distribution<int> distribution(0, 0xFFFF);

    char buffer[64]{};
    std::snprintf(buffer,
                  sizeof(buffer),
                  "%s%lld_%04x",
                  thread_prefix_.c_str(),
                  static_cast<long long>(seconds),
                  distribution(generator) & 0xFFFF);
    return buffer;
}

} // namespace model
