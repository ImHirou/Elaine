// SPDX-License-Identifier: GPL-3.0-or-later
// What the numbers in a file mean that an older version of the game wrote (docs/conventions/what-is-kept-on-disk.md, "Files of an
// older version").
//
// A file of ours has numbers where vanilla's has names: a block state is two bytes in a chunk, an item one or two in a stack.
// They are those of the version that wrote it, and the next version puts its own things in between. So every file, and every part
// of one that is read by itself, says of which data version it is, and whoever reads a number of a registry out of it asks what
// that is now. Nothing is turned ahead of time: a world is opened as it is, and each file is in today's numbers from when it is
// next written.
//
//     const older::Numbers* old;
//     if (!older::numbers_of(version, old)) ...           // no version this server reads
//     const u32 item = older::now(old, Kind::kItem, r.varint());
//
// `old` is null for a file of this version: a comparison is all it pays.
//
// The numbers of an older version are worked out of this one's names and of a few rows a version step (older_rows.hpp, which
// tools/mcgen/older.py writes): which runs of the later version's list make the earlier one's. They are held to a number of all
// the names there were, so rows that are wrong, or a registry that moved and is not in them, are found before a file is read by
// them.
#pragma once

#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "base/types.hpp"
#include "proto/gen/current.hpp"
#include "proto/registries.hpp"

namespace world::older {

using proto::reg::kGone;

// The registries of the program's own that a file may have a number of. (Those a data pack may add to are proto/registries.hpp's,
// and go by themselves.) tools/mcgen/older.py has the same list, OWN, in the same order.
enum class Kind : u8 {
    kBlock,
    kItem,
    kComponent,
    kEntityType,
    kBlockEntityType,
    kEffect,
    kPotion,
    kSound,
    kAttribute,
    kPoi,
    kFluid,
    kVillagerType,
    kCustomStat,
    kCount
};

// The data version of what does not say one: until 26.4 no file did.
inline constexpr i32 kUnsaid = 5023;  // 26.3
// Versions that a reader asks for by name, for something is laid out or meant otherwise since.
inline constexpr i32 k26_4 = 5136;

class Numbers {
  public:
    // The data version that wrote the file.
    i32 version() const { return version_; }

    // What was `number` then is this now. kGone: it is there no more, or never was one (`had` tells the two apart).
    u32 now(Kind kind, u32 number) const { return own_[static_cast<u32>(kind)].now(number); }
    bool had(Kind kind, u32 number) const { return number < count(kind); }
    u32 count(Kind kind) const { return own_[static_cast<u32>(kind)].count; }
    bool same(Kind kind) const { return own_[static_cast<u32>(kind)].number.empty(); }  // each is what it was
    u32 state(u32 number) const { return states_.now(number); }
    u32 state_count() const { return states_.count; }
    // ...of a registry that packs add to, whose numbers in a file are the world's: this and reg::from_file in one. (Of those that
    // no file has a number of - features, noises: what has no names here - nothing is known, and every number is none.)
    u32 now(const proto::reg::Registry& r, u32 number) const {
        const Table& t = data_[&r - proto::reg::registries];
        if (UNLIKELY(number >= t.count)) {  // (what packs brought stood behind the jar's, of which there may be more now)
            const u32 behind = number - t.count;
            return behind < proto::reg::kMostNumbers ? proto::reg::from_file(r, r.jar + behind) : kGone;
        }
        const u32 here = t.now(number);
        return here == kGone ? kGone : proto::reg::from_file(r, here);
    }

    // How many of the jar's a registry had. (What world.json says of what packs added counts from there.)
    u32 jar(const proto::reg::Registry& r) const { return data_[&r - proto::reg::registries].count; }

  private:
    friend struct Making;
    struct Table {
        u32 count = 0;            // how many there were
        std::vector<u16> number;  // none: each is what it was
        u32 now(u32 n) const {
            if (UNLIKELY(n >= count)) return kGone;
            if (number.empty()) return n;
            return number[n] == kNone ? kGone : number[n];
        }
    };
    static constexpr u16 kNone = 0xffff;
    i32 version_ = 0;
    Table own_[static_cast<u32>(Kind::kCount)];
    Table states_;
    Table data_[proto::reg::kRegistries];
};

// The numbers of a file of that data version. False: it is of none that this server reads - a newer one, or one there never was a
// release of -, and `out` is not to be used. Any thread may ask.
bool older_numbers(i32 version, const Numbers*& out);
inline bool numbers_of(i32 version, const Numbers*& out) {
    if (LIKELY(version == proto::gen::kWorldVersion)) return out = nullptr, true;
    return older_numbers(version, out);
}
// Whether what every older version's numbers are can be worked out, by all its steps: asked as a world is opened, whichever
// version it was last written by, for files of each may be in it still - and one that cannot be read is made anew. False, with
// `err`: this build is wrong, and is to open none.
bool all_worked_out(std::string& err);
// ...of one that says none, for it is of before any did.
inline bool numbers_unsaid(const Numbers*& out) { return numbers_of(kUnsaid, out); }

// Whether the file's version is one before `version`.
inline bool before(const Numbers* old, i32 version) { return UNLIKELY(old != nullptr) && old->version() < version; }

inline u32 now(const Numbers* old, Kind kind, u32 number) { return LIKELY(!old) ? number : old->now(kind, number); }
inline u32 state(const Numbers* old, u32 number) { return LIKELY(!old) ? number : old->state(number); }
inline u32 now(const Numbers* old, const proto::reg::Registry& r, u32 number) {
    return LIKELY(!old) ? proto::reg::from_file(r, number) : old->now(r, number);
}
inline u32 jar_count(const Numbers* old, const proto::reg::Registry& r) { return old ? old->jar(r) : r.jar; }

// Which recipe of now each of 26.3's is, by the keys of those there are (item::recipe_key). None: they are not those it had.
std::vector<u16> recipes_26_3(std::span<const u64> keys);

// ---------------------------------------------------------------------------- a step, as older_rows.hpp has it

inline constexpr u16 kGoneRun = 0xffff;
// `count` entries of the earlier version that stand one behind the other in the later one, from `from` on; or, with kGoneRun,
// that are not there any more: they are the next of Step::gone.
struct Run {
    u16 from, count;
};
struct Moved {
    std::string_view registry;  // "item", "worldgen/biome"
    std::span<const Run> runs;
};
struct Gone {
    std::string_view registry, name;
    std::string_view becomes;  // what it is in the later version; "": nothing
};
// A block that got one property more: of `values` values, the states of which lie `stride` apart; what was before has `is` of
// them.
struct Shape {
    std::string_view block;
    u16 stride, values, is;
};
struct Step {
    i32 version;  // of which the numbers are that this is about, as they lie among those of the step behind it
    std::string_view name;
    u64 names;  // what `sum` makes of all the names there were
    std::span<const Moved> moved;
    std::span<const Gone> gone;
    std::span<const Shape> shapes;
    std::span<const std::string_view> came;  // registries that the later version brought
};

// The lists of a version: of every registry its entries by number, each with what it is in this one.
struct Lists {
    struct Entry {
        std::string_view name;
        u32 now;
    };
    struct Of {
        std::string_view registry;
        std::vector<Entry> entries;
    };
    std::vector<Of> of;                    // the program's own by Kind, then those of proto/registries.hpp that have names
    std::vector<std::vector<u32>> states;  // by block: each of its states, as it is in this version
};
Lists of_this_version();
// From a version's lists to those of the one before it. False: the step is not one from there.
bool undo(const Step& step, Lists& lists);
u64 sum(const Lists& lists);

}  // namespace world::older
