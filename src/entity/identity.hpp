// SPDX-License-Identifier: GPL-3.0-or-later
// Who an entity is, beyond the row and the slot it has for now: its UUID.
//
// Ref is what somebody else keeps of it (vanilla's EntityReference); UuidIndex is the way back from a UUID to the
// entity that has it (EntityLookup.byUuid), and is Store::find's.
//
// Entities come and go by the thousand - items, orbs, arrows. Who asks for one by its UUID is a chunk that is read (of
// each it holds: is it here already?), a player that comes, an arrow for who shot it and a mob for who hurt it once that
// one is not where it was, a command: where players walk about somebody does in most ticks, where they stand at their farms
// nobody for minutes. Vanilla keeps a hash map of all there are, written by every entity that is made and every one that
// goes. Here the table pays for nobody but those who ask:
//   * while nobody has asked there is none, and making an entity is one branch;
//   * the first who asks has it made, of every row;
//   * from then on an entity that is made is entered. One that goes is not taken out - its slot is another's by and
//     by, or nobody's: an entry is believed if whoever is in its slot has the UUID that was asked for, and passed over
//     if not;
//   * so it fills up. Half full it is made anew, with four buckets for every entity there is - each pays for itself
//     and for one more at the most - or, if nobody has asked since it was last made, given up until somebody does.
// Weighed against a scan of the UUIDs for each who asks (160 KB for ten thousand entities, and an arrow whose owner is
// not here asks every tick it flies), an index of what lives alone (an owner, a selector's, a camera's may be anything),
// and one made in every tick that somebody asks in. The numbers: bench "entity: by its UUID", "entity: made and gone".
//
// Tick thread only.
#pragma once

#include <vector>

#include "base/types.hpp"

namespace entity {

// EntityReference: somebody another entity keeps in mind - who hurt it, whom a bullet is after. The UUID is who that is,
// for as long as it is remembered: what a tag and a chunk say, and what finds one whose chunk comes later and a player
// that comes back. The handle is what it was when it was last found; it is asked first (Game::referred).
struct Ref {
    Uuid id{};
    u64 at = 0;         // an entity handle; 0: it has not been found yet
    bool some = false;  // whether it is anybody: a UUID of noughts is one like any other
};

class UuidIndex {
  public:
    static constexpr u32 kNoSlot = ~0u;
    static constexpr u32 kSlotBits = 24;  // of an entry: the slot and one (0: a free bucket), under eight bits of the hash
    static constexpr u32 kLeast = 1024;   // buckets

    bool kept() const { return !at_.empty(); }
    bool asked() const { return asked_; }  // since it was last made
    usize buckets() const { return at_.size(); }

    // Made anew, of the `n` entities there are.
    void make(const Uuid* ids, const u32* slots, u32 n) {
        u32 size = kLeast;
        while (size < 4 * n) size *= 2;
        at_.assign(size, 0);
        mask_ = size - 1, used_ = 0, asked_ = false;
        for (u32 i = 0; i < n; ++i) put(hash(ids[i]), slots[i]);
    }
    void give_up() { at_.clear(); }

    // An entity was made (told while the index is kept). False: it is half full, and is to be made anew or given up.
    bool add(const Uuid& id, u32 slot) {
        if (UNLIKELY(2 * (used_ + 1) > at_.size())) return false;
        put(hash(id), slot);
        return true;
    }

    // The slot of the entity that has `id`, kNoSlot where there is none. `has(slot)`: whether the entity in that slot -
    // there may be none in it by now - has it.
    template <class Has>
    u32 find(const Uuid& id, Has&& has) {
        asked_ = true;
        return look(id, has);
    }
    // ...of one that nobody makes anew or gives up: not a word of it is written, so any thread may.
    template <class Has>
    u32 look(const Uuid& id, Has&& has) const {
        const u32 h = hash(id);
        for (u32 i = h & mask_; at_[i] != 0; i = (i + 1) & mask_) {
            if (((at_[i] ^ h) >> kSlotBits) != 0) continue;
            const u32 slot = (at_[i] & kSlotMask) - 1;
            if (has(slot)) return slot;
        }
        return kNoSlot;
    }

  private:
    static constexpr u32 kSlotMask = (1u << kSlotBits) - 1;

    // (Of a random UUID any bits would do. A player's by its name, and one that a command made up, are spread by this.)
    static u32 hash(const Uuid& id) {
        return static_cast<u32>(((id.hi ^ id.lo * 0x9E3779B97F4A7C15ull) * 0xD6E8FEB86659FD93ull) >> 32);
    }
    void put(u32 h, u32 slot) {
        u32 i = h & mask_;
        while (at_[i] != 0) i = (i + 1) & mask_;
        at_[i] = (h & ~kSlotMask) | (slot + 1);
        ++used_;
    }

    std::vector<u32> at_;
    u32 mask_ = 0, used_ = 0;  // (used: entries, of those who are gone too)
    bool asked_ = false;
};

}  // namespace entity
