// SPDX-License-Identifier: GPL-3.0-or-later
// Version-specific data that is generated offline and only needs framing at startup.
#pragma once

#include <span>

#include "base/buf.hpp"

namespace proto {

// Append the configuration-phase data burst (all registry_data packets, then update_tags) to
// `out`, framed for `threshold`. Built once; sent to every client with a single memcpy.
void build_config_burst(base::ByteBuf& out, i32 threshold);

// That update_tags packet without its id: per registry its tags with the ids of their members, as the jar has them. (Whoever
// asks what "#logs" is asks proto/tags.hpp.)
std::span<const u8> tags_body();

// The tags of the registries that no client is told of, as they stand in that body behind its packet id.
std::span<const u8> tags_not_told();

// The components every item has of its own, as tags: per item, in id order, [varint n] then
// n x ([varint component][varint length][a nameless tag]) - for item/codec.cpp.
std::span<const u8> item_defaults();

}  // namespace proto
