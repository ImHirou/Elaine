// SPDX-License-Identifier: GPL-3.0-or-later
// The registries that a data pack may add to (RegistryDataLoader.WORLD_REGISTRIES, DIMENSION_REGISTRIES), as they are in this run
// of the server - docs/conventions/data-packs.md, "Numbers".
//
// **An entry of the jar's has the number it has in proto/gen** - `reg::enchantment::kSharpness` is a constant -, and what packs
// add comes behind the jar's, without a gap. So whoever checks a number that comes from outside - a packet, a tag, a file - asks
// `reg::enchantment::has(n)`, whoever walks over all of them goes to `count()`, and whoever wants a name looks into `names()`.
// `kCount` is how many the jar has: the length of the program's own tables.
//
// They are read once, before the world is opened (server/packs/numbers.hpp), and do not change while the server runs: a client is
// told of them as it logs in, in this order.
//
// **In a file of ours a number is another matter.** What the world has once given a number keeps it for good, whatever becomes of
// the pack: a chunk or a player's file may hold it. Whoever reads one asks from_file, and whoever writes one to_file; the two are
// what they are given while no pack has gone.
#pragma once

#include <span>
#include <string_view>

#include "base/types.hpp"

namespace proto::gen::reg {

struct Registry {
    std::string_view key;           // "minecraft:enchantment"
    bool told;                      // a client is told of it as it logs in (RegistryDataLoader.SYNCHRONIZED_REGISTRIES)
    const std::string_view* names;  // by number, in full; "" of one of the jar's that a pack's filter has taken away. Null: of a
                                    // registry that no client is told of, while no pack is on
    u32 count;                      // how many there are, the jar's first
    u32 jar;                        // ...and how many of them are the jar's, those too that a filter has taken away
    // ---- in a file
    u32 sure;  // below this a number in a file is that number here, and there is such an entry
    u32 kept;  // so many numbers were ever given: what stands in a file is less
    const u32* from =
        nullptr;  // of a number from `jar` on, what it is here (kGone: nothing); null: as it stands, as far as there are any
    const u32* to = nullptr;     // of an entry from `jar` on, its number in a file; null: the same
    const u64* taken = nullptr;  // of the jar's, a bit for each that a filter has taken away; null: none is

    std::span<const std::string_view> all() const { return {names, names ? count : 0}; }
};
extern constinit Registry registries[];  // by kRegistry; kRegistries of them
// Whether an entry of any of them has another number in a file than here: whoever writes a lot of them asks that once.
extern constinit bool apart;

inline constexpr u32 kGone = ~0u;

// Whether there is an entry of that number.
inline bool has(const Registry& r, u32 number) {
    return number < r.count && (LIKELY(!r.taken) || number >= r.jar || !(r.taken[number >> 6] >> (number & 63) & 1));
}
// Its number, by its identifier in full; kGone: there is none of that name.
u32 find(const Registry& r, std::string_view id);
// How many there are to draw from, and the n-th of them (Registry.getRandom).
u32 to_draw(const Registry& r);
u32 drawn(const Registry& r, u32 n);

// The number in this run of what a file has as `number`. kGone: what a pack held that is there no more. What a reader makes of
// that is vanilla's answer to a name it does not know, and it is written back so: a stack without that enchantment, plains for a
// biome, the first of its kind for a variant (docs/conventions/data-packs.md, "What a pack leaves behind").
u32 from_file_slow(const Registry& r, u32 number);
inline u32 from_file(const Registry& r, u32 number) { return LIKELY(number < r.sure) ? number : from_file_slow(r, number); }
// Whether that number was ever given to anything: else the file is none of ours, or broken.
inline bool in_a_file(const Registry& r, u32 number) { return number < r.kept; }
// ...and the number a file has for an entry there is.
inline u32 to_file(const Registry& r, u32 number) { return LIKELY(!r.to) || number < r.jar ? number : r.to[number - r.jar]; }

// The registry of that key, "minecraft:worldgen/biome" or without the namespace; null: no pack adds to one of that name.
const Registry* registry_named(std::string_view key);

}  // namespace proto::gen::reg
