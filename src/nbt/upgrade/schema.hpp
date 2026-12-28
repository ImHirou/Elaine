// SPDX-License-Identifier: GPL-3.0-or-later
// Where, in the tags of each version, the things lie that a step is for: vanilla's schemas (net.minecraft.util.datafix.schemas,
// V1460 and what each later one changes), as a table and a walk. A fix is written for a type ("every item stack"); the schema
// says that a chest's Items are such, and an item's BlockEntityTag a block entity.
//
// As in vanilla a place is one of its type only if all that is there reads as its version has it (DSL.optional): an entity
// without an id, or with one its version does not know, is none, and a list of entities that holds one such is no list of
// entities at all.
#pragma once

#include <array>

#include "nbt/upgrade/tags.hpp"
#include "nbt/upgrade/upgrade.hpp"

namespace nbt::upgrade {

// A version of a schema and of the fixes that make it: DataFixUtils.makeKey.
constexpr i32 key_of(i32 version, i32 sub = 0) { return version * 10 + sub; }

enum class Ref : u8 {
    kBlockState,  // {Name, Properties}
    kFlatState,   // "minecraft:stairs[facing=north]"
    kBlockName,
    kItemName,
    kEntityName,
    kGameEvent,
    kItem,
    kComponents,  // of an item, of a block entity
    kBlockEntity,
    kEntity,   // ENTITY_TREE and ENTITY: who sits on it lies in it
    kSpawner,  // UNTAGGED_SPAWNER: the tag of a spawner's block entity and of a minecart with one
    kTrade,
    kText,
    kParticle,
    kCount,
};
constexpr u32 bit(Ref r) { return u32{1} << static_cast<u32>(r); }

// Does this version have an entity, a block entity of that id? (The id with its namespace.)
bool has_entity(sv id, i32 key);
bool has_block_entity(sv id, i32 key);

// What the filter over a tag's names (upgrade.cpp: Seen) has of components beside their names, for the steps that follow an id
// wherever it stands: that one is taken off its item ("!minecraft:lock"), that one has no namespace ("lock"). And where a tooltip
// says what it hides.
inline constexpr sv kTakenOff = "!", kNoNamespace = ":", kHiddenLines = "minecraft:tooltip_display";

// What bringing up one file may cost: a file is a stranger's, and three megabytes of `{}` in a chest would hold a worker for as
// many walks as there are steps. A tag that is walked by is one, an entry that is looked at one, whatever is brought up by itself
// - a state of a palette, a block's tag - some more for the chain it is held against (upgrade.cpp). At nought every walk ends
// where it is.
struct Work {
    u64 left;
    // No step is left out because what it is for seems not to be there: how a test holds the filter to its word.
    bool every = false;
    void charge(u64 n) { left = left > n ? left - n : 0; }
};

// Calls `on` for everything of these types in `t`, which is a `ref`, and at last for `t` itself: what lies in a thing comes
// before it, as DataFixerUpper folds a type.
struct Walk {
    i32 key;   // the schema the tags are of
    u32 want;  // which types `on` is called for
    void (*on)(void* self, Ref ref, Tree& t);
    void* self;
    Work& work;
    // The tag was just read by this schema, and is made what reading makes of it: a name gets its namespace, an item's
    // BlockEntityTag the id that goes with the item (V99.addNames), an item written as its name alone becomes one
    // (V3818_5.UNPACK_PLAIN_ID).
    bool reading = false;
    // ...and what this schema cannot read is set aside for good (tags.hpp): DataFixerUpper reads a file once, by its own version.
    bool* aside = nullptr;  // set where something was
    Said* said = nullptr;   // where to say which entity, which block entity its version does not know

    void go(Ref ref, Tree& t) const;

  private:
    void place(Tree& in, const char* path, Ref ref) const;
    void at(Tree& t, bool each, const char* rest, Ref ref) const;
    void read(Ref ref, Tree& t) const;
    bool reads(Ref ref, const Tree& t) const;
    bool reads_now(Ref ref, Tree& t) const;
    bool holds(Tree& in, const char* path, Ref ref) const;
    void things(Ref owner, Tree& t) const;
};

}  // namespace nbt::upgrade
