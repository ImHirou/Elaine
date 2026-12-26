// SPDX-License-Identifier: GPL-3.0-or-later
// A loot modifier that is read while the server runs (LootItemFunction, 26.3: `{type:"minecraft:set_count",count:3}`, or a list
// of them) - what `/item` takes as its last argument, what a data pack has in item_modifier/, what an entry, a pool and a table
// shape their stacks with (loot_table.hpp).
//
// The functions of the jar's own tables are rows that a generator made and server/items/loot.cpp runs. What is read here is a
// small tree by the same classes' codecs, run on a whole stack in a LootContext (loot_context.hpp): a function or a condition
// that asks for a parameter its caller has not does what vanilla's does without it: nothing, or false.
#pragma once

#include <string>
#include <utility>
#include <vector>

#include "base/types.hpp"
#include "item/stack.hpp"
#include "nbt/nbt.hpp"
#include "server/items/loot.hpp"
#include "server/items/loot_context.hpp"
#include "server/items/predicates.hpp"

namespace server {

struct LootEntry;  // loot_table.hpp

struct ItemModifier {
    enum Kind : u8 {
        kSequence,
        kNamed,  // one of a pack's by its name
        kSetCount,
        kSetItem,
        kEnchantWithLevels,
        kEnchantRandomly,
        kSetEnchantments,
        kSetCustomData,
        kSetComponents,
        kSmelt,
        kEnchantedCountIncrease,
        kSetDamage,
        kSetAttributes,
        kSetName,
        kExplorationMap,
        kSetStewEffect,
        kCopyName,
        kSetContents,
        kModifyContents,
        kFiltered,
        kLimitCount,
        kApplyBonus,
        kSetLootTable,
        kExplosionDecay,
        kSetLore,
        kFillPlayerHead,
        kCopyCustomData,
        kCopyState,
        kSetBannerPattern,
        kSetPotion,
        kSetRandomDyes,
        kSetRandomPotion,
        kSetInstrument,
        kCopyComponents,
        kSetFireworks,
        kSetFireworkExplosion,
        kSetBookCover,
        kSetWrittenBookPages,
        kSetWritableBookPages,
        kToggleTooltips,
        kSetAmplifier,
        kSetCustomModelData,
        kDiscard,
    };
    // ListOperation, and what it lays over a list: values in the wire form.
    struct Listed {
        enum Mode : u8 { kReplaceAll, kReplaceSection, kInsert, kAppend } mode = kReplaceAll;
        bool there = false;  // it was written at all
        i32 offset = 0, size = -1;
        std::vector<std::vector<u8>> values;
        std::vector<LootNumber> numbers;  // ...or that are worked out first
    };
    struct Attribute {  // SetAttributesFunction.Modifier
        std::string id;
        u32 attribute = 0, operation = 0;
        LootNumber amount;
        std::vector<u8> slots;  // EquipmentSlotGroup, by its id
    };
    struct Copy {  // CopyCustomDataFunction.CopyOperation
        nbt::Path from, to;
        enum Op : u8 { kReplace, kAppend, kMerge } op = kReplace;
    };
    // Whose name, components or data is taken (LootContextArg): somebody's, the block's, the tool's, a storage's.
    enum Source : u8 { kOfEntity, kOfBlock, kOfTool, kOfStorage };

    Kind kind = kSequence;
    std::vector<LootCondition> condition;  // one, or none
    std::vector<ItemModifier> terms;       // kSequence: all; kModifyContents: the one; kFiltered: on_pass, then on_fail
    bool flag = false;                     // add, replace, append, only_compatible, use_input_count
    bool priced = false;                   // include_additional_cost_component
    bool has_pass = false;                 // kFiltered: terms begins with on_pass
    LootNumber number;
    std::vector<LootNumber> bounds;  // kLimitCount: min, then max, as has_least and has_most say
    bool has_least = false, has_most = false;
    u32 id = 0;        // an item, an enchantment, a potion, a block, a component
    bool any = false;  // no `options`: any there is
    std::vector<u16>
        ids;  // of a registry: enchantments, potions, instruments, structures; components (kCopyComponents: `include`)
    std::vector<u16> without;                      // kCopyComponents: `exclude`
    std::vector<std::pair<u16, LootNumber>> each;  // enchantments and their levels; effects and how long
    std::vector<std::pair<u16, bool>> shown;       // kToggleTooltips: components
    ItemFilter filter;
    std::vector<u8> bytes;           // a value in the wire form; kSetCustomData, kSetComponents: a tag, its type first
    std::string name;                // kNamed; a storage's identifier
    std::vector<std::string> names;  // kCopyState: properties
    Listed list[4];                  // lore, pages, explosions; floats, flags, strings, colors
    Source source = kOfEntity;
    LootTarget target = LootTarget::kThis;  // whose
    bool for_target = false;                // kSetName, kSetLore: the text is resolved for `target`
    std::vector<Attribute> attributes;
    std::vector<Copy> copies;
    std::vector<LootEntry> entries;  // kSetContents
    enum Formula : u8 { kBinomialBonus, kOreDrops, kUniformBonus } formula = kBinomialBonus;
    i32 extra = 0;  // `extra`, `bonusMultiplier`; kEnchantedCountIncrease: `limit`
    float probability = 0.0f;
    LootLevel::MapWanted map;
    // kSetBookCover, kSetFireworkExplosion, kSetFireworks: which of the fields are said, and what as.
    bool has[5] = {false, false, false, false, false};
    std::string author;
    i32 generation = 0;  // ...the shape; the flight's duration
    std::vector<i32> colors[2];
    bool trail = false, twinkle = false;

    i64 rounds = 0;  // how many draws one stack may cost that no word of the line stands for: a binomial's rounds, dyes
};
bool read_item_modifier(LootReading& r, nbt::Tag tag, ItemModifier& out);  // LootItemFunctions.CODEC: a name, one, or a list
// ...DIRECT_CODEC, as a pack's file or a line has it: names in it are taken as they are.
bool read_item_modifier(nbt::Tag tag, ItemModifier& out, std::string& why);
bool read_item_filter(nbt::Tag tag, ItemFilter& out, std::string& why);

// One of a stack, and how many there are beside it: a function may count to where no stack goes, or to less than nought, and the
// next one goes on from there - who asked for it cuts what is left at the end (ItemCommands), or parts it (LootTable).
struct LootStack {
    item::ItemStack one;
    i32 count = 0;

    LootStack() = default;
    explicit LootStack(const item::ItemStack& s) : one(s.with_count(1)), count(static_cast<i32>(s.count())) {}
    bool empty() const { return one.empty() || count <= 0; }  // ItemStack.isEmpty
    i32 shown() const { return empty() ? 0 : count; }         // getCount
    void become(const item::ItemStack& s) {                   // another stack, of so many
        count = static_cast<i32>(s.count());
        one = s.with_count(1);
    }
};
void apply_modifier(const ItemModifier& how, LootStack& stack, LootContext& ctx);  // LootItemFunction.apply

// ItemCommands.applyModifier: the function's stack, no more of it than its stacks hold
// ("newItem.limitSize(newItem.getMaxStackSize())").
item::ItemStack modified(const ItemModifier& how, const item::ItemStack& stack, LootContext& ctx);

// ---- the stacks that lie in a stack: ContainerComponentManipulators' three components
bool holds_stacks(u32 component);  // container, bundle_contents, charged_projectiles
// ContainerComponent.itemCopies: a container's empty places too. False: the stack has no such component.
bool stacks_within(const item::ItemStack& stack, u32 component, std::vector<item::ItemStack>& out);
// The stack with these in it, as the component says a list of stacks (ItemContainerContents.fromItems: without the empty places
// at the end; of the others the empty ones are left out). `pick`: the one a bundle has selected. False - and the stack as it
// was - for what no patch holds (item::kMaxPatchBytes); no more than that is put together to find out.
bool put_within(item::ItemStack& stack, u32 component, const std::vector<item::ItemStack>& items, i32 pick = -1);

}  // namespace server

#include "server/items/loot_table.hpp"  // (LootEntry, of which a modifier may hold some: whoever has the one needs the other)
