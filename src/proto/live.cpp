// SPDX-License-Identifier: GPL-3.0-or-later
#include "proto/live.hpp"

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

}  // namespace proto::gen
