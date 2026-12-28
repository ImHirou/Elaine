// SPDX-License-Identifier: GPL-3.0-or-later
// Which slots a line means: SlotSource (26.4) - "container.*", or `{type:"minecraft:filtered",slot_source:...,item_filter:...}` -
// and what is done to them (SlotCollection, SlotSelector, ItemProvider): their stacks copied, others put in their place, or each
// changed where it lies.
//
// A source is asked of somebody who has slots by number (SlotHolder: Entity.getSlot, Container.getSlot - Game::Slots, in
// server/items/slots.hpp, is the game's). The slots it means are found first, all of them, and then gone through: setting one
// does not change which come after it.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "base/types.hpp"
#include "item/slot_range.hpp"
#include "item/stack.hpp"
#include "nbt/nbt.hpp"
#include "server/items/loot_context.hpp"
#include "server/items/predicates.hpp"

namespace server {

// SlotProvider, and the SlotAccess of each of its slots.
struct SlotHolder {
    virtual ~SlotHolder() = default;
    virtual bool has(i32 number) = 0;  // getSlot(number) != null
    virtual item::ItemStack get(i32 number) = 0;
    virtual bool set(i32 number, item::ItemStack stack) = 0;  // false: it takes no such stack
    // What lies in the slot was changed where it lies: vanilla's slots hand out the stack itself, and what is done to one that
    // lies in it (a `contents` source) is done without the slot being set. False: it is more than may lie there, and what lay
    // there does.
    virtual bool changed_within(i32 number, item::ItemStack stack) = 0;
};

struct SlotSource {
    enum Kind : u8 { kEmpty, kRange, kGroup, kFiltered, kLimited, kContents, kNamed };
    // Whose slots a range is of (LootContextArg): of whom the line names, of who runs it - and, of what only a loot table's
    // context has, of `target` or of the block entity.
    enum Of : u8 { kContainer, kThis, kTarget, kBlockEntity };
    Kind kind = kEmpty;
    Of of = kContainer;
    LootTarget target = LootTarget::kThis;
    std::string name;  // kNamed: a pack's
    std::vector<i32> slots;
    std::vector<SlotSource> terms;  // kGroup: all of them; those that change another: the one
    ItemFilter filter;
    i32 limit = 0;
    u32 component = 0;

    static SlotSource named(const item::SlotRange& range);
    // A range of kThis is in it, or in what it names of these. (Of names that lead on for ever: it is said to be.)
    bool asks_who_runs_it(const packs::Library* packs) const;
};
// SlotSources.CODEC: a name, one written out, or a list of them.
bool read_slot_source(LootReading& r, nbt::Tag tag, SlotSource& out);
// ...DIRECT_CODEC. False, and `why` in words of our own.
bool read_slot_source(nbt::Tag tag, SlotSource& out, std::string& why);

// Whose slots there are, for a source that asks (null: there is no such).
struct SlotOwners {
    const packs::Library* packs = nullptr;
    SlotHolder* container = nullptr;
    SlotHolder* self = nullptr;
    SlotHolder* target[kLootTargets] = {};  // (kThis is `self`)
    SlotHolder* block = nullptr;
    LootWork* work = nullptr;  // what it is paid from (null: whoever asks counts the cost another way)
};

// ItemProvider: the stacks that are put in, one after another.
struct ItemProvider {
    enum Kind : u8 {
        kOnce,     // of(items): each once
        kCycle,    // cycle(items): over and over
        kOrEmpty,  // of(items).orElseProvide(ItemStack.EMPTY): and nothing behind them, for every slot there is
    };
    Kind kind = kOnce;
    std::vector<item::ItemStack> items;
    usize at = 0;

    bool has_next() const { return kind == kOrEmpty || (kind == kCycle ? !items.empty() : at < items.size()); }
    const item::ItemStack& peek() const;
    item::ItemStack next();
    bool find_next_non_empty();
    void restart() { at = 0; }
};

// SlotCollection: the slots a source means, found. (`source` outlives it.)
class SlotCollection {
  public:
    // SlotSource.provide: of `container`, whose slots the line is about, and `self`, who runs it (null: nobody).
    SlotCollection(const SlotSource& source, SlotHolder& container, SlotHolder* self)
        : SlotCollection(source, SlotOwners{nullptr, &container, self, {}, nullptr, nullptr}) {}
    SlotCollection(const SlotSource& source, const SlotOwners& owners, u32 names = 0);

    void copies(std::vector<item::ItemStack>& out) const;  // itemCopies: appended
    // replaceSlotItems with a TrackingSlotSelector: how many took their stack. `selected` counts the slots a stack was meant for,
    // and goes on from what it is, over all the entities of a line. (A `limit_slots` counts by itself, and anew for each of
    // them.)
    i32 replace(ItemProvider& items, i32& selected) const;
    // modifySlots, tracked so, with a CountingModifier: how many took what `change` made of theirs. (26.4: empty ones too, of
    // whom most functions make nothing.)
    i32 modify(const std::function<item::ItemStack(const item::ItemStack&)>& change, i32& selected) const;

  private:
    struct Slot;                                  // SlotAccess
    struct Selector;                              // SlotSelector
    struct Within;                                // ContainerComponent.Mutable
    using Each = std::function<i32(Slot& slot)>;  // how many slots it has changed
    i32 replace_with(ItemProvider& items, const Selector& sel) const;
    i32 modify_with(const Each& each, const Selector& sel) const;  // ...and all of them together

    bool paid(usize n) const;

    const SlotSource* source_;
    LootWork* work_;
    SlotHolder* holder_ = nullptr;
    std::vector<i32> slots_;  // kRange: those the holder has
    std::vector<SlotCollection> terms_;
};

}  // namespace server
