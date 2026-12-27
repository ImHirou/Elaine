// SPDX-License-Identifier: GPL-3.0-or-later
#include "proto/live.hpp"

#include <cstdint>

#include "base/live.hpp"
#include "proto/gen/current.hpp"
#include "proto/sounds.hpp"

#include PROTO_GEN_LIVE_TABLES_INC

namespace proto {
LIVE_TABLE constinit base::Rows<WrittenSound> written_sounds{nullptr, 0};
}

namespace proto::gen {

namespace {
constexpr ByEntry kByEntry[] = {
#include PROTO_GEN_LIVE_BY_ENTRY_INC
};
}  // namespace

std::span<const ByEntry> tables_by_entry() { return kByEntry; }

bool read_by_the_hub(const void* at) {
    const auto in = [&](const void* table, usize bytes) {
        const auto from = reinterpret_cast<std::uintptr_t>(table), it = reinterpret_cast<std::uintptr_t>(at);
        return it >= from && it < from + bytes;
    };
    return in(reg::registries, reg::kRegistries * sizeof(reg::Registry)) || in(&dimension::kTypes, sizeof dimension::kTypes) ||
           in(&timeline::kDefaultClock, sizeof timeline::kDefaultClock);
}

}  // namespace proto::gen
