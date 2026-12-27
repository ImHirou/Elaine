// SPDX-License-Identifier: GPL-3.0-or-later
// Version-specific data that is generated offline and only needs framing at startup.
#pragma once

#include <span>
#include <string>
#include <vector>

#include "base/buf.hpp"
#include "base/types.hpp"

namespace proto {

class Tags;

// What of the registries a client is told of it has not itself: it knows what its own copy of the game says (select_known_packs),
// so of that the name is enough. Of every entry that data packs have brought, and of each of the jar's that is another now, what
// it is (RegistrySynchronization.PackedRegistryEntry: `data`): a tag, its type and its payload. By the registry (kRegistry), and
// in each by the number, the lowest first. Empty: packs have brought nothing.
struct ToldEntry {
    u32 number;
    std::vector<u8> what;
};
using ToldEntries = std::vector<std::vector<ToldEntry>>;

// Append the configuration-phase data burst (all registry_data packets, then update_tags) to
// `out`, framed for `threshold`: the registries as they are in this run (proto/registries.hpp), with what of them a client has
// not itself (`brought`), and `tags` - null: the jar's. Built once; sent to every client with a single memcpy. False, with
// `err`: a registry is more than one packet can hold, or it has an entry that nobody has said a word of.
bool build_config_burst(base::ByteBuf& out, i32 threshold, const ToldEntries& brought, const Tags* tags, std::string& err);

// That update_tags packet without its id: per registry its tags with the ids of their members, as the jar has them. (Whoever
// asks what "#logs" is asks proto/tags.hpp.)
std::span<const u8> tags_body();

// The tags of the registries that no client is told of, as they stand in that body behind its packet id.
std::span<const u8> tags_not_told();

// The components every item has of its own, as tags: per item, in id order, [varint n] then
// n x ([varint component][varint length][a nameless tag]) - for item/codec.cpp.
std::span<const u8> item_defaults();

}  // namespace proto
