// SPDX-License-Identifier: GPL-3.0-or-later
// Item stacks and component patches: what a client may send, what is kept of it, and what a
// stack answers about itself. The byte strings are written out by hand from the components'
// StreamCodecs in the 26.3 jar, not produced by the code under test.
#include <gtest/gtest.h>

#include <initializer_list>
#include <string>
#include <vector>

#include "item/codec.hpp"
#include "item/food.hpp"
#include "item/stack.hpp"
#include "nbt/snbt.hpp"
#include "nbt_bytes.hpp"
#include "proto/packets.hpp"
#include "stack_bytes.hpp"
#include "world/block.hpp"

#include PROTO_GEN_EFFECTS_HPP
#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_ITEMS_HPP

using namespace proto;
using item::ItemStack;
using item::PatchId;
using item::Verdict;
namespace comp = proto::gen::component;
namespace it = proto::gen::item;
namespace n = nbt_bytes;

namespace {

using Bytes = std::vector<u8>;

Bytes operator+(Bytes a, const Bytes& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}
Bytes vi(u32 v) {
    u8 buf[8];
    return {buf, put_varint(buf, v)};
}
Bytes be32(u32 v) { return {static_cast<u8>(v >> 24), static_cast<u8>(v >> 16), static_cast<u8>(v >> 8), static_cast<u8>(v)}; }
Bytes f32(float v) { return be32(std::bit_cast<u32>(v)); }
Bytes str(std::string_view s) { return vi(static_cast<u32>(s.size())) + Bytes(s.begin(), s.end()); }

struct Added {
    u32 type;
    Bytes value;
};
// DataComponentPatch.DELIMITED_STREAM_CODEC: counts, (type, length, value)..., removed types.
Bytes untrusted_patch(std::initializer_list<Added> added, std::initializer_list<u32> removed = {}) {
    Bytes out = vi(static_cast<u32>(added.size())) + vi(static_cast<u32>(removed.size()));
    for (const Added& a : added) out = out + vi(a.type) + vi(static_cast<u32>(a.value.size())) + a.value;
    for (const u32 type : removed) out = out + vi(type);
    return out;
}
// DataComponentPatch.STREAM_CODEC: the same without the lengths.
Bytes trusted_patch(std::initializer_list<Added> added, std::initializer_list<u32> removed = {}) {
    Bytes out = vi(static_cast<u32>(added.size())) + vi(static_cast<u32>(removed.size()));
    for (const Added& a : added) out = out + vi(a.type) + a.value;
    for (const u32 type : removed) out = out + vi(type);
    return out;
}

struct Read {
    Verdict verdict;
    Bytes wire;     // what the patch became, as it would be sent to a client
    bool consumed;  // the reader stopped exactly at the end
};
Read read_patch(const Bytes& in) {
    Reader r(in.data(), in.size());
    PatchId id = 0;
    Read out{item::patches().read_untrusted(r, id), {}, r.done()};
    if (id) {
        const auto w = item::patches().wire(id);
        out.wire.assign(w.begin(), w.end());
        item::patches().release(id);
    }
    return out;
}
// One component with this value: the verdict, and (kOk) the value as it is kept.
Verdict read_value(u32 type, const Bytes& value, Bytes* kept = nullptr) {
    const Read r = read_patch(untrusted_patch({{type, value}}));
    if (r.verdict == Verdict::kOk && kept) {
        const Bytes head = vi(1) + vi(0) + vi(type);
        EXPECT_GE(r.wire.size(), head.size());
        kept->assign(r.wire.begin() + static_cast<long>(head.size()), r.wire.end());
    }
    return r.verdict;
}
void expect_kept(u32 type, const Bytes& sent, const Bytes& expected) {
    Bytes kept;
    EXPECT_EQ(read_value(type, sent, &kept), Verdict::kOk) << "component " << type;
    EXPECT_EQ(kept, expected) << "component " << type;
}

ItemStack with_patch(u32 item_id, u32 count, const Bytes& patch) {
    Bytes in = vi(count) + vi(item_id) + patch;
    Reader r(in.data(), in.size());
    ItemStack s;
    EXPECT_EQ(item::read_untrusted(r, s), Verdict::kOk);
    EXPECT_TRUE(r.done());
    return s;
}

}  // namespace

// ---------------------------------------------------------------------------- stacks

TEST(ItemStack, EmptyIsAirOrNothing) {
    static_assert(sizeof(ItemStack) == 8);
    EXPECT_TRUE(ItemStack().empty());
    EXPECT_TRUE(ItemStack(it::kAir, 5).empty());
    EXPECT_TRUE(ItemStack(it::kStone, 0).empty());
    const ItemStack stone(it::kStone, 3);
    EXPECT_FALSE(stone.empty());
    EXPECT_EQ(stone.item(), it::kStone);
    EXPECT_EQ(stone.count(), 3u);
    // An emptied stack answers like no stack at all...
    ItemStack gone = stone;
    gone.shrink(3);
    EXPECT_TRUE(gone.empty());
    EXPECT_EQ(gone.item(), 0u);
    EXPECT_EQ(gone.count(), 0u);
    EXPECT_TRUE(item::matches(gone, ItemStack()));
    EXPECT_TRUE(item::same_item_same_components(gone, ItemStack(it::kDirt, 0)));
    EXPECT_FALSE(item::same_item(gone, stone));
}

TEST(ItemStack, SplitGrowAndCompare) {
    ItemStack a(it::kStone, 10);
    ItemStack b = a.split(4);
    EXPECT_EQ(a.count(), 6u);
    EXPECT_EQ(b.count(), 4u);
    EXPECT_TRUE(item::same_item_same_components(a, b));
    EXPECT_FALSE(item::matches(a, b));
    b.grow(2);
    EXPECT_TRUE(item::matches(a, b));
    EXPECT_EQ(a.split(99).count(), 6u);  // no more than there is
    EXPECT_TRUE(a.empty());
    EXPECT_TRUE(a.split(1).empty());
    EXPECT_FALSE(item::same_item(b, ItemStack(it::kDirt, 6)));
    ItemStack c = b.take();
    EXPECT_TRUE(b.empty());
    EXPECT_EQ(c.count(), 6u);
    EXPECT_EQ(c.with_count(1).count(), 1u);
    EXPECT_TRUE(ItemStack().with_count(5).empty());
}

TEST(ItemStack, DefaultsComeFromTheItem) {
    EXPECT_EQ(ItemStack(it::kStone, 1).max_stack(), 64u);
    EXPECT_EQ(ItemStack(it::kEnderPearl, 1).max_stack(), 16u);
    EXPECT_EQ(ItemStack(it::kDiamondSword, 1).max_stack(), 1u);
    EXPECT_TRUE(ItemStack(it::kStone, 1).stackable());
    EXPECT_FALSE(ItemStack(it::kDiamondSword, 1).stackable());
    EXPECT_TRUE(ItemStack(it::kDiamondSword, 1).damageable());
    EXPECT_FALSE(ItemStack(it::kDiamondSword, 1).damaged());
    EXPECT_FALSE(ItemStack(it::kStone, 1).damageable());
    EXPECT_FALSE(ItemStack(it::kStone, 1).enchanted());

    namespace equip = item::equip;
    EXPECT_EQ(ItemStack(it::kDiamondHelmet, 1).equip_slot(), equip::kHead);
    EXPECT_EQ(ItemStack(it::kElytra, 1).equip_slot(), equip::kChest);
    EXPECT_EQ(ItemStack(it::kIronLeggings, 1).equip_slot(), equip::kLegs);
    EXPECT_EQ(ItemStack(it::kLeatherBoots, 1).equip_slot(), equip::kFeet);
    EXPECT_EQ(ItemStack(it::kShield, 1).equip_slot(), equip::kOffhand);
    EXPECT_EQ(ItemStack(it::kCarvedPumpkin, 1).equip_slot(), equip::kHead);
    EXPECT_EQ(ItemStack(it::kStone, 1).equip_slot(), item::kNoEquipSlot);
    EXPECT_EQ(ItemStack(it::kDiamondHelmet, 0).equip_slot(), item::kNoEquipSlot);  // an empty stack is nothing
    EXPECT_TRUE(ItemStack(it::kDiamondHelmet, 1).players_may_wear());
    // Horse armour goes on a body, but not on a player's.
    EXPECT_EQ(ItemStack(it::kDiamondHorseArmor, 1).equip_slot(), equip::kBody);
    EXPECT_FALSE(ItemStack(it::kDiamondHorseArmor, 1).players_may_wear());
    EXPECT_TRUE(item::humanoid_armor(equip::kFeet) && item::humanoid_armor(equip::kHead));
    EXPECT_FALSE(item::humanoid_armor(equip::kOffhand) || item::humanoid_armor(equip::kBody) ||
                 item::humanoid_armor(equip::kMainhand));

    // getAttackAnimation: a whack of 6 ticks, except for the spears - each a stab of its own length.
    namespace swing = proto::swing_animation;
    const auto attack = [](u32 item_id, u32 count = 1) {
        const proto::Swing s = ItemStack(item_id, count).attack_swing();
        return std::pair<u32, u32>(s.type, s.ticks);
    };
    EXPECT_EQ(attack(it::kStone), std::pair(swing::kWhack, 6u));
    EXPECT_EQ(attack(it::kDiamondSword), std::pair(swing::kWhack, 6u));
    EXPECT_EQ(attack(it::kWoodenSpear), std::pair(swing::kStab, 13u));
    EXPECT_EQ(attack(it::kNetheriteSpear), std::pair(swing::kStab, 23u));
    EXPECT_EQ(attack(it::kWoodenSpear, 0), std::pair(swing::kWhack, 6u));  // an empty hand
    const ItemStack none;
    EXPECT_EQ(none.attack_swing().type, swing::kWhack);
}

// ---------------------------------------------------------------------------- patches

TEST(Patches, EmptyPatchIsNoPatch) {
    const u32 live = item::patches().live();
    const Read r = read_patch(untrusted_patch({}));
    EXPECT_EQ(r.verdict, Verdict::kOk);
    EXPECT_TRUE(r.wire.empty());
    EXPECT_TRUE(r.consumed);
    EXPECT_EQ(item::patches().live(), live);
}

TEST(Patches, StoredAsTheTrustedEncodingSortedByType) {
    // Sent out of order, with a value length in front of each value.
    const Bytes sent = untrusted_patch({{comp::kRepairCost, vi(7)}, {comp::kDamage, vi(300)}, {comp::kUnbreakable, {}}},
                                       {comp::kLore, comp::kCustomName});
    const Read r = read_patch(sent);
    ASSERT_EQ(r.verdict, Verdict::kOk);
    EXPECT_TRUE(r.consumed);
    EXPECT_EQ(r.wire, trusted_patch({{comp::kDamage, vi(300)}, {comp::kUnbreakable, {}}, {comp::kRepairCost, vi(7)}},
                                    {comp::kCustomName, comp::kLore}));
}

TEST(Patches, EqualPatchesAreOnePatch) {
    const u32 live = item::patches().live();
    const Bytes one = untrusted_patch({{comp::kDamage, vi(5)}, {comp::kRepairCost, vi(1)}});
    const Bytes other =
        untrusted_patch({{comp::kRepairCost, vi(1)}, {comp::kDamage, {0x85, 0x00}}});  // reordered, a padded VarInt
    {
        const ItemStack a = with_patch(it::kDiamondSword, 1, one);
        const ItemStack b = with_patch(it::kDiamondSword, 1, other);
        const ItemStack c = with_patch(it::kDiamondSword, 1, untrusted_patch({{comp::kDamage, vi(6)}}));
        EXPECT_NE(a.patch(), 0u);
        EXPECT_EQ(a.patch(), b.patch());
        EXPECT_NE(a.patch(), c.patch());
        EXPECT_TRUE(item::matches(a, b));
        EXPECT_FALSE(item::same_item_same_components(a, c));
        EXPECT_FALSE(item::same_item_same_components(a, ItemStack(it::kDiamondSword, 1)));
        EXPECT_EQ(item::patches().live(), live + 2);
        const ItemStack copy = a;  // a third holder of the first patch
        EXPECT_EQ(copy.patch(), a.patch());
    }
    EXPECT_EQ(item::patches().live(), live);  // the last holder gone, the patch is gone
}

TEST(Patches, ManyDistinctPatchesSurviveGrowthAndReuse) {
    const u32 live = item::patches().live();
    std::vector<ItemStack> held;
    for (u32 i = 0; i < 500; ++i) held.push_back(with_patch(it::kDiamondSword, 1, untrusted_patch({{comp::kDamage, vi(i + 1)}})));
    EXPECT_EQ(item::patches().live(), live + 500);
    for (u32 i = 0; i < 500; i += 2) held[i] = {};  // free every other one: holes in the table
    EXPECT_EQ(item::patches().live(), live + 250);
    for (u32 i = 1; i < 500; i += 2) {
        const ItemStack again = with_patch(it::kDiamondSword, 1, untrusted_patch({{comp::kDamage, vi(i + 1)}}));
        EXPECT_EQ(again.patch(), held[i].patch()) << i;  // still found after the removals around it
    }
    for (u32 i = 0; i < 500; i += 2) held[i] = with_patch(it::kDiamondSword, 1, untrusted_patch({{comp::kDamage, vi(i + 1)}}));
    EXPECT_EQ(item::patches().live(), live + 500);
    for (u32 i = 0; i < 500; ++i) {
        const auto found = item::patches().find(held[i].patch(), comp::kDamage);
        ASSERT_EQ(found.state, item::Patches::State::kSet);
        EXPECT_EQ(Bytes(found.value.begin(), found.value.end()), vi(i + 1));
    }
    held.clear();
    EXPECT_EQ(item::patches().live(), live);
}

// What is to be read of a patch once is read once, however many stacks have it and however often they take turns - and
// a patch that is made where another was is a new one.
TEST(Patches, APatchIsLookedAtForTheFirstTimeOnce) {
    ItemStack a = with_patch(it::kDiamondSword, 1, untrusted_patch({{comp::kDamage, vi(901)}}));
    const ItemStack b = with_patch(it::kDiamondSword, 1, untrusted_patch({{comp::kDamage, vi(902)}}));
    EXPECT_TRUE(item::patches().first_look(a.patch()));
    EXPECT_TRUE(item::patches().first_look(b.patch()));
    for (u32 i = 0; i < 3; ++i) {
        EXPECT_FALSE(item::patches().first_look(a.patch()));
        EXPECT_FALSE(item::patches().first_look(b.patch()));
    }
    const ItemStack again = with_patch(it::kDiamondPickaxe, 1, untrusted_patch({{comp::kDamage, vi(901)}}));
    EXPECT_EQ(again.patch(), a.patch());  // the same patch on another stack
    EXPECT_FALSE(item::patches().first_look(again.patch()));
    const item::PatchId was = b.patch();
    a = {};
    EXPECT_FALSE(item::patches().first_look(again.patch()));  // (one stack fewer has it)
    ItemStack c = with_patch(it::kDiamondSword, 1, untrusted_patch({{comp::kDamage, vi(903)}}));
    EXPECT_TRUE(item::patches().first_look(c.patch()));
    const item::PatchId gone = c.patch();
    c = {};
    const ItemStack next = with_patch(it::kDiamondSword, 1, untrusted_patch({{comp::kDamage, vi(904)}}));
    EXPECT_EQ(next.patch(), gone);  // its number is given out again...
    EXPECT_TRUE(item::patches().first_look(next.patch()));
    EXPECT_FALSE(item::patches().first_look(was));
}

// While no patch has a lodestone_tracker nobody's stacks are looked through for one: counted by the patch, not by the stack.
TEST(Patches, TheOnesThatTrackALodestoneAreCounted) {
    const u32 before = item::patches().trackers();
    const auto made = [](bool tracked) {
        item::PatchBuilder patch;
        const u8 nowhere[] = {0, tracked};
        patch.set(comp::kLodestoneTracker, nowhere);
        item::PatchId id = 0;
        EXPECT_EQ(patch.build(id), Verdict::kOk);
        return ItemStack(gen::item::kCompass, 1, id);
    };
    ItemStack one = made(true), same = made(true), other = made(false);
    EXPECT_EQ(item::patches().trackers(), before + 2);
    one = {};
    EXPECT_EQ(item::patches().trackers(), before + 2);
    same = {};
    EXPECT_EQ(item::patches().trackers(), before + 1);
    other = {};
    EXPECT_EQ(item::patches().trackers(), before);
    const u8 one_less[] = {1};
    item::PatchBuilder plain;
    plain.set(comp::kDamage, one_less);
    item::PatchId id = 0;
    ASSERT_EQ(plain.build(id), Verdict::kOk);
    const ItemStack worn(gen::item::kIronSword, 1, id);
    EXPECT_EQ(item::patches().trackers(), before);
}

TEST(Patches, LaterEntryWinsAndRemovalBeatsValue) {
    // Vanilla reads the entries into a map: values first, removals after.
    Read r = read_patch(untrusted_patch({{comp::kDamage, vi(1)}, {comp::kDamage, vi(2)}}));
    ASSERT_EQ(r.verdict, Verdict::kOk);
    EXPECT_EQ(r.wire, trusted_patch({{comp::kDamage, vi(2)}}));
    r = read_patch(untrusted_patch({{comp::kDamage, vi(1)}}, {comp::kDamage}));
    ASSERT_EQ(r.verdict, Verdict::kOk);
    EXPECT_EQ(r.wire, trusted_patch({}, {comp::kDamage}));
}

TEST(Patches, FindSaysSetRemovedOrInherited) {
    const ItemStack s = with_patch(it::kDiamondSword, 1, untrusted_patch({{comp::kDamage, vi(9)}}, {comp::kMaxStackSize}));
    using State = item::Patches::State;
    EXPECT_EQ(item::patches().find(s.patch(), comp::kDamage).state, State::kSet);
    EXPECT_EQ(item::patches().find(s.patch(), comp::kMaxStackSize).state, State::kRemoved);
    EXPECT_EQ(item::patches().find(s.patch(), comp::kRepairCost).state, State::kInherit);
    EXPECT_EQ(item::patches().entries(s.patch()).size(), 2u);
}

TEST(Patches, EnvelopeErrorsAreMalformed) {
    EXPECT_EQ(read_patch({}).verdict, Verdict::kMalformed);                      // no counts
    EXPECT_EQ(read_patch(vi(1) + vi(0)).verdict, Verdict::kMalformed);           // an entry promised, none there
    EXPECT_EQ(read_patch(vi(0xFFFFFFFF) + vi(0)).verdict, Verdict::kMalformed);  // a negative count
    EXPECT_EQ(read_patch(vi(1) + vi(0) + vi(comp::kCount) + vi(0)).verdict, Verdict::kMalformed);  // no such component type
    EXPECT_EQ(read_patch(vi(0) + vi(1) + vi(comp::kCount)).verdict, Verdict::kMalformed);          // ...not to remove either
    EXPECT_EQ(read_patch(vi(1) + vi(0) + vi(comp::kDamage) + vi(5) + vi(1)).verdict,
              Verdict::kMalformed);  // value shorter than its length
    EXPECT_EQ(read_patch(vi(1) + vi(0) + vi(comp::kDamage) + vi(0)).verdict, Verdict::kMalformed);  // a VarInt in zero bytes
}

// CAN_BREAK of one block predicate - no blocks, no properties, no tag, no components - with one test of a component.
const Bytes kNotRead = {1, 0, 0, 0, 0, 1, 0};

TEST(Patches, WhatTheServerCannotCheckIsUnsupportedNotWrong) {
    // A test of a component (`predicates`), of a block that can be broken: well-formed here or not, it is not this server's to
    // say.
    Read r = read_patch(untrusted_patch({{comp::kCanBreak, kNotRead}}));
    EXPECT_EQ(r.verdict, Verdict::kUnsupported);
    EXPECT_TRUE(r.consumed);  // the length says where it ends: what follows the stack can still be read
    EXPECT_TRUE(r.wire.empty());
    // One unsupported component spoils the stack, whatever else it carries...
    EXPECT_EQ(read_patch(untrusted_patch({{comp::kDamage, vi(1)}, {comp::kCanBreak, kNotRead}})).verdict, Verdict::kUnsupported);
    // ...but removing a component needs no understanding of it.
    EXPECT_EQ(read_patch(untrusted_patch({}, {comp::kTool, comp::kAttributeModifiers})).verdict, Verdict::kOk);
    // Malformed beats unsupported when it is noticed.
    EXPECT_EQ(read_patch(untrusted_patch({{comp::kCanBreak, kNotRead}, {comp::kDamage, vi(0xFFFFFFFF)}})).verdict,
              Verdict::kMalformed);
}

TEST(Patches, TooLargeIsUnsupported) {
    // 400 custom potion effects: more than the creative inventory ever sends, and kept.
    Bytes effects = vi(400);
    for (u32 i = 0; i < 400; ++i) effects = effects + vi(i % 40) + Bytes{0, 1, 0, 1, 1, 0};
    const Bytes potion = Bytes{0, 0} + effects + Bytes{0};
    EXPECT_EQ(read_patch(untrusted_patch({{comp::kPotionContents, potion}})).verdict, Verdict::kOk);
    // Custom model data of 300 000 floats: fine for vanilla, more than a stack may carry here.
    Bytes model = vi(300000);
    model.resize(model.size() + 4 * 300000);
    model = model + vi(0) + vi(0) + vi(0);
    ASSERT_GT(model.size(), item::kMaxPatchBytes);
    const Read r = read_patch(untrusted_patch({{comp::kCustomModelData, model}}));
    EXPECT_EQ(r.verdict, Verdict::kUnsupported);
    EXPECT_TRUE(r.consumed);
    // ...and 250 000 are within it: a heavy stack, which is counted where it costs.
    Bytes fits = vi(250000);
    fits.resize(fits.size() + 4 * 250000);
    fits = vi(1) + vi(it::kStone) + untrusted_patch({{comp::kCustomModelData, fits + vi(0) + vi(0) + vi(0)}});
    Reader in(fits.data(), fits.size());
    ItemStack heavy;
    ASSERT_EQ(item::read_untrusted(in, heavy), Verdict::kOk);
    EXPECT_GT(item::heavy_bytes(heavy), 1000000u);
    EXPECT_EQ(item::heavy_bytes(ItemStack(it::kStone, 1)), 0u);
}

// ---------------------------------------------------------------------------- component values

TEST(Components, IntegersWithRanges) {
    expect_kept(comp::kMaxStackSize, vi(1), vi(1));
    expect_kept(comp::kMaxStackSize, vi(99), vi(99));
    EXPECT_EQ(read_value(comp::kMaxStackSize, vi(0)), Verdict::kMalformed);
    EXPECT_EQ(read_value(comp::kMaxStackSize, vi(100)), Verdict::kMalformed);
    expect_kept(comp::kMaxDamage, vi(1561), vi(1561));
    EXPECT_EQ(read_value(comp::kMaxDamage, vi(0)), Verdict::kMalformed);  // POSITIVE_INT
    expect_kept(comp::kDamage, vi(0), vi(0));
    EXPECT_EQ(read_value(comp::kDamage, vi(0xFFFFFFFF)), Verdict::kMalformed);  // -1: NON_NEGATIVE_INT
    expect_kept(comp::kRepairCost, vi(0x7FFFFFFF), vi(0x7FFFFFFF));
    EXPECT_EQ(read_value(comp::kRepairCost, vi(0x80000000)), Verdict::kMalformed);
    expect_kept(comp::kOminousBottleAmplifier, vi(4), vi(4));
    EXPECT_EQ(read_value(comp::kOminousBottleAmplifier, vi(5)), Verdict::kMalformed);
    expect_kept(comp::kMapId, vi(0xFFFFFFFF), vi(0xFFFFFFFF));  // any int
    // What vanilla would write, not what was sent: a padded VarInt, bytes after the value.
    expect_kept(comp::kDamage, {0x83, 0x80, 0x00}, vi(3));
    expect_kept(comp::kDamage, {0x03, 0xAA, 0xBB}, vi(3));
}

TEST(Components, UnitsBoolsEnumsFloats) {
    expect_kept(comp::kUnbreakable, {}, {});
    expect_kept(comp::kGlider, {0x01, 0x02}, {});  // lengthPrefixed drops what the codec does not read
    expect_kept(comp::kWaxed, {}, {});
    expect_kept(comp::kEnchantmentGlintOverride, {0x00}, {0x00});
    expect_kept(comp::kEnchantmentGlintOverride, {0x7F}, {0x01});  // readBoolean: anything but zero
    EXPECT_EQ(read_value(comp::kEnchantmentGlintOverride, {}), Verdict::kMalformed);
    // ByIdMap with OutOfBoundsStrategy.ZERO: an id outside the enum is its first value.
    expect_kept(comp::kRarity, vi(3), vi(3));
    expect_kept(comp::kRarity, vi(4), vi(0));
    expect_kept(comp::kDye, vi(15), vi(15));
    expect_kept(comp::kBaseColor, vi(16), vi(0));
    expect_kept(comp::kCushionColor, vi(0xFFFFFFFF), vi(0));
    expect_kept(comp::kDyedColor, be32(0xFFA06540), be32(0xFFA06540));
    EXPECT_EQ(read_value(comp::kDyedColor, {1, 2, 3}), Verdict::kMalformed);
    // Float ranges are Float.compareTo's: NaN is above everything, -0.0 is below 0.0.
    expect_kept(comp::kMinimumAttackCharge, f32(0.0f), f32(0.0f));
    expect_kept(comp::kMinimumAttackCharge, f32(1.0f), f32(1.0f));
    EXPECT_EQ(read_value(comp::kMinimumAttackCharge, f32(1.5f)), Verdict::kMalformed);
    EXPECT_EQ(read_value(comp::kMinimumAttackCharge, f32(-0.0f)), Verdict::kMalformed);
    EXPECT_EQ(read_value(comp::kMinimumAttackCharge, f32(std::numeric_limits<float>::quiet_NaN())), Verdict::kMalformed);
    expect_kept(comp::kPotionDurationScale, f32(3.4028235e38f), f32(3.4028235e38f));
    EXPECT_EQ(read_value(comp::kPotionDurationScale, f32(std::numeric_limits<float>::infinity())), Verdict::kMalformed);
    EXPECT_EQ(read_value(comp::kPotionDurationScale, f32(-1.0f)), Verdict::kMalformed);
}

TEST(Components, IdentifiersAreParsedAndWrittenInFull) {
    expect_kept(comp::kItemModel, str("minecraft:stone"), str("minecraft:stone"));
    expect_kept(comp::kItemModel, str("stone"), str("minecraft:stone"));  // Identifier.parse adds the namespace
    expect_kept(comp::kItemModel, str(":stone"), str("minecraft:stone"));
    expect_kept(comp::kTooltipStyle, str("my-pack:a/b.c_d"), str("my-pack:a/b.c_d"));
    expect_kept(comp::kNoteBlockSound, str("a:"), str("a:"));                    // an empty path is a path
    EXPECT_EQ(read_value(comp::kItemModel, str("Stone")), Verdict::kMalformed);  // upper case
    EXPECT_EQ(read_value(comp::kItemModel, str("a:b:c")), Verdict::kMalformed);  // ':' is not a path character
    EXPECT_EQ(read_value(comp::kItemModel, str("a/b:c")), Verdict::kMalformed);  // '/' is not a namespace character
    EXPECT_EQ(read_value(comp::kItemModel, str("..:c")), Verdict::kMalformed);
    EXPECT_EQ(read_value(comp::kItemModel, str("caf\xC3\xA9")), Verdict::kMalformed);
    EXPECT_EQ(read_value(comp::kItemModel, vi(5) + Bytes{'a', 'b'}), Verdict::kMalformed);  // shorter than it says
}

TEST(Components, EnchantmentsAreAMapWithLevels) {
    namespace ench = proto::reg::enchantment;
    // {sharpness: 5, unbreaking: 3}, sent in the other order and with a repeated key.
    const Bytes sent = vi(3) + vi(ench::kUnbreaking) + vi(1) + vi(ench::kSharpness) + vi(5) + vi(ench::kUnbreaking) + vi(3);
    const u32 lo = std::min(ench::kSharpness, ench::kUnbreaking), hi = std::max(ench::kSharpness, ench::kUnbreaking);
    const Bytes kept = vi(2) + vi(lo) + vi(lo == ench::kSharpness ? 5 : 3) + vi(hi) + vi(hi == ench::kSharpness ? 5 : 3);
    expect_kept(comp::kEnchantments, sent, kept);
    expect_kept(comp::kStoredEnchantments, sent, kept);
    expect_kept(comp::kEnchantments, vi(0), vi(0));
    EXPECT_EQ(read_value(comp::kEnchantments, vi(1) + vi(ench::kCount) + vi(1)), Verdict::kMalformed);  // no such enchantment
    EXPECT_EQ(read_value(comp::kEnchantments, vi(1) + vi(0) + vi(0)), Verdict::kMalformed);             // level 0
    EXPECT_EQ(read_value(comp::kEnchantments, vi(1) + vi(0) + vi(256)), Verdict::kMalformed);           // level 256
    EXPECT_EQ(read_value(comp::kEnchantments, vi(2) + vi(0) + vi(1)), Verdict::kMalformed);             // one entry short
    EXPECT_EQ(read_value(comp::kEnchantments, vi(0xFFFFFFFF)), Verdict::kMalformed);                    // a negative count

    const ItemStack book = with_patch(it::kDiamondSword, 1, untrusted_patch({{comp::kEnchantments, sent}}));
    EXPECT_TRUE(book.enchanted());
    EXPECT_FALSE(with_patch(it::kDiamondSword, 1, untrusted_patch({{comp::kEnchantments, vi(0)}})).enchanted());
    EXPECT_FALSE(with_patch(it::kEnchantedBook, 1, untrusted_patch({{comp::kStoredEnchantments, sent}}))
                     .enchanted());  // stored is not applied
}

TEST(Components, PotionContents) {
    namespace sreg = proto::gen::static_registry;
    // A potion id, no colour, no custom effects, no name: what the creative inventory sends.
    expect_kept(comp::kPotionContents, Bytes{1} + vi(7) + Bytes{0} + vi(0) + Bytes{0},
                Bytes{1} + vi(7) + Bytes{0} + vi(0) + Bytes{0});
    // Everything set: colour, one effect with a hidden effect below it, a name. The hidden
    // effect is read and dropped, as a vanilla server was seen to (component_probe.py).
    const Bytes effect = vi(3) /* effect */ + vi(300) /* amplifier, clamped */ + vi(600) + Bytes{1, 1, 0} +
                         Bytes{1} /* hidden */ + vi(1) + vi(0xFFFFFFFF) /* infinite */ + Bytes{0, 9, 1} + Bytes{0};
    const Bytes kept = vi(3) + vi(255) + vi(600) + Bytes{1, 1, 0} + Bytes{0};
    expect_kept(comp::kPotionContents, Bytes{0} + Bytes{1} + be32(0x00FF8800) + vi(1) + effect + Bytes{1} + str("Brew"),
                Bytes{0} + Bytes{1} + be32(0x00FF8800) + vi(1) + kept + Bytes{1} + str("Brew"));
    EXPECT_EQ(read_value(comp::kPotionContents, Bytes{1} + vi(sreg::kPotionCount) + Bytes{0} + vi(0) + Bytes{0}),
              Verdict::kMalformed);
    EXPECT_EQ(
        read_value(comp::kPotionContents, Bytes{0, 0} + vi(1) + vi(sreg::kMobEffectCount) + Bytes{0, 0, 0, 0, 0, 0} + Bytes{0}),
        Verdict::kMalformed);
    EXPECT_EQ(read_value(comp::kPotionContents, Bytes{0, 0} + vi(0)), Verdict::kMalformed);  // ends before the name flag
    // Hidden effects nested deeper than anything real: refused, not followed.
    Bytes deep = Bytes{0, 0} + vi(1) + vi(0);
    for (int i = 0; i < 40; ++i) deep = deep + Bytes{0, 0, 0, 0, 0, 1};
    deep = deep + Bytes{0, 0, 0, 0, 0, 0} + Bytes{0};
    EXPECT_EQ(read_value(comp::kPotionContents, deep), Verdict::kUnsupported);
}

TEST(Components, StewFireworksAndLists) {
    expect_kept(comp::kSuspiciousStewEffects, vi(2) + vi(1) + vi(160) + vi(5) + vi(7), vi(2) + vi(1) + vi(160) + vi(5) + vi(7));
    EXPECT_EQ(read_value(comp::kSuspiciousStewEffects, vi(1) + vi(proto::gen::effect::kCount) + vi(1)), Verdict::kMalformed);

    const Bytes star =
        vi(9) /* shape: out of range */ + vi(2) + be32(0xFF0000) + be32(0x00FF00) + vi(1) + be32(0x0000FF) + Bytes{5, 0};
    const Bytes star_kept = vi(0) + vi(2) + be32(0xFF0000) + be32(0x00FF00) + vi(1) + be32(0x0000FF) + Bytes{1, 0};
    expect_kept(comp::kFireworkExplosion, star, star_kept);
    expect_kept(comp::kFireworks, vi(3) + vi(2) + star + star, vi(3) + vi(2) + star_kept + star_kept);
    expect_kept(comp::kFireworks, vi(1) + vi(0), vi(1) + vi(0));                    // a plain rocket
    EXPECT_EQ(read_value(comp::kFireworks, vi(256) + vi(0)), Verdict::kMalformed);  // flight duration is an unsigned byte
    EXPECT_EQ(read_value(comp::kFireworks, vi(1) + vi(257)), Verdict::kMalformed);  // at most 256 explosions
    EXPECT_EQ(read_value(comp::kFireworkExplosion, vi(0) + vi(3) + be32(1)), Verdict::kMalformed);  // three colours promised

    // tooltip_display: whether long lines are split, whether there is a tooltip, and the hidden components, a set that keeps the
    // order they came in (what a vanilla server sent back: tools/vanilla/component_probe.py).
    expect_kept(comp::kTooltipDisplay, Bytes{0, 1} + vi(3) + vi(comp::kLore) + vi(comp::kDamage) + vi(comp::kLore),
                Bytes{0, 1} + vi(2) + vi(comp::kLore) + vi(comp::kDamage));
    expect_kept(comp::kTooltipDisplay, Bytes{7, 0} + vi(0), Bytes{1, 0} + vi(0));
    EXPECT_EQ(read_value(comp::kTooltipDisplay, Bytes{1, 0} + vi(1) + vi(comp::kCount)), Verdict::kMalformed);
}

TEST(Components, HoldersAreReferencesOnly) {
    namespace reg = proto::reg;
    // ByteBufCodecs.holder: id + 1, or 0 and an inline definition.
    expect_kept(comp::kInstrument, vi(1), vi(1));
    expect_kept(comp::kInstrument, vi(reg::instrument::kCount), vi(reg::instrument::kCount));
    EXPECT_EQ(read_value(comp::kInstrument, vi(reg::instrument::kCount + 1)), Verdict::kMalformed);
    EXPECT_EQ(read_value(comp::kInstrument, vi(0) + Bytes{1, 2, 3}), Verdict::kUnsupported);  // inline: not read yet
    expect_kept(comp::kPaintingVariant, vi(reg::painting_variant::kCount), vi(reg::painting_variant::kCount));
    // jukebox_playable: JukeboxSong.STREAM_CODEC, a holder of minecraft:jukebox_song.
    expect_kept(comp::kJukeboxPlayable, vi(reg::jukebox_song::kCount), vi(reg::jukebox_song::kCount));
    EXPECT_EQ(read_value(comp::kJukeboxPlayable, vi(reg::jukebox_song::kCount + 1)), Verdict::kMalformed);
    EXPECT_EQ(read_value(comp::kJukeboxPlayable, vi(0) + Bytes{1, 2, 3}), Verdict::kUnsupported);  // a song of its own
    EXPECT_EQ(read_value(comp::kPaintingVariant, vi(reg::painting_variant::kCount + 1)), Verdict::kMalformed);
    // banner_patterns: layers of (pattern, colour), in order.
    expect_kept(comp::kBannerPatterns, vi(2) + vi(5) + vi(14) + vi(1) + vi(99), vi(2) + vi(5) + vi(14) + vi(1) + vi(0));
    EXPECT_EQ(read_value(comp::kBannerPatterns, vi(1) + vi(reg::banner_pattern::kCount + 1) + vi(0)), Verdict::kMalformed);
    EXPECT_EQ(read_value(comp::kBannerPatterns, vi(1) + vi(0) + str("a:b") + str("x") + vi(0)), Verdict::kUnsupported);
}

TEST(Components, BlockStateIsAMapOfStrings) {
    expect_kept(comp::kBlockState, vi(1) + str("level") + str("7"), vi(1) + str("level") + str("7"));
    // A map: sorted by name here, the last value of a repeated name.
    expect_kept(comp::kBlockState, vi(3) + str("waterlogged") + str("true") + str("level") + str("1") + str("level") + str("9"),
                vi(2) + str("level") + str("9") + str("waterlogged") + str("true"));
    expect_kept(comp::kBlockState, vi(0), vi(0));
    EXPECT_EQ(read_value(comp::kBlockState, vi(1) + str("level")), Verdict::kMalformed);
    Bytes many = vi(17);
    for (int i = 0; i < 17; ++i) many = many + str(std::string(1, static_cast<char>('a' + i))) + str("x");
    EXPECT_EQ(read_value(comp::kBlockState, many), Verdict::kUnsupported);
}

// ---------------------------------------------------------------------------- text and NBT
//
// `n::` builds NBT by hand (nbt_bytes.hpp); the entry order expected of a text component is
// vanilla's (text_test.cpp), that of any other compound is by name.

TEST(Components, StringsAreUtf8OfLimitedLength) {
    const auto potion_named = [](const Bytes& name) { return Bytes{0, 0} + vi(0) + Bytes{1} + name; };
    expect_kept(comp::kPotionContents, potion_named(str("\xD0\x97\xD0\xB5\xD0\xBB\xD1\x8C\xD0\xB5 \xF0\x9F\x98\x80")),
                potion_named(str("\xD0\x97\xD0\xB5\xD0\xBB\xD1\x8C\xD0\xB5 \xF0\x9F\x98\x80")));
    // Bytes Java would decode with a U+FFFD and so write back differently: not kept.
    for (const Bytes& bad : {Bytes{0xFF}, Bytes{0xC3}, Bytes{0xC0, 0x80}, Bytes{0xED, 0xA0, 0x80}, Bytes{0xF4, 0x90, 0x80, 0x80},
                             Bytes{0x80}, Bytes{0xE2, 0x82}})
        EXPECT_EQ(read_value(comp::kPotionContents, potion_named(vi(static_cast<u32>(bad.size())) + bad)), Verdict::kUnsupported);
    EXPECT_EQ(read_value(comp::kBlockState, vi(1) + str("level") + vi(1) + Bytes{0xFF}), Verdict::kUnsupported);
    EXPECT_EQ(read_value(comp::kPotionContents, potion_named(vi(0xFFFFFFFF))), Verdict::kMalformed);  // a negative length
}

// A text with a part this server does not read: a shadow's colour in four parts (text/component.hpp says which there are).
Bytes not_read() {  // (an address that java.net.URI takes and we do not)
    const Bytes click =
        Bytes{10} + n::str("click_event") + n::compound({n::s("action", "open_url"), n::s("url", "https://[::1]/")});
    return n::root(10, n::compound({n::s("text", "x"), click}));
}

TEST(Components, NamesAreTextComponents) {
    const Bytes hi = n::root(8, n::str("hi"));
    for (const u32 type : {comp::kCustomName, comp::kItemName}) {
        expect_kept(type, hi, hi);
        // The spellings of one text are one text, and what is kept is what vanilla writes for it.
        expect_kept(type, n::root(10, n::compound({n::s("text", "hi")})), hi);
        expect_kept(type, n::root(9, n::list(8, {n::str("hi")})), hi);
        expect_kept(type, n::root(10, n::compound({n::b("italic", 0), n::s("text", "Excalibur"), n::s("color", "gold")})),
                    n::root(10, n::compound({n::s("color", "gold"), n::s("text", "Excalibur"), n::b("italic", 0)})));
        expect_kept(type, hi + Bytes{0xAA, 0xBB}, hi);  // lengthPrefixed drops what the codec does not read
        // No tag, half a tag, a tag that is no component.
        EXPECT_EQ(read_value(type, {}), Verdict::kMalformed);
        EXPECT_EQ(read_value(type, {0x00}), Verdict::kMalformed);  // TAG_End
        EXPECT_EQ(read_value(type, {0x08, 0x00, 0x05, 'h', 'i'}), Verdict::kMalformed);
        EXPECT_EQ(read_value(type, n::root(3, n::be32(5))), Verdict::kMalformed);
        EXPECT_EQ(read_value(type, n::root(10, n::compound({n::s("color", "red")}))), Verdict::kMalformed);
        EXPECT_EQ(read_value(type, n::root(8, n::be16(1) + Bytes{0x80})), Verdict::kMalformed);  // not modified UTF-8
        // A component with parts this server does not read, and strings it would not write back as they came.
        EXPECT_EQ(read_value(type, not_read()), Verdict::kUnsupported);
        EXPECT_EQ(read_value(type, n::root(8, n::be16(1) + Bytes{0x00})), Verdict::kUnsupported);
    }
    // Nests deeper than vanilla's reader goes.
    Bytes deep = n::root(9, {});
    for (int i = 0; i < 512; ++i) deep = deep + Bytes{9} + n::be32(1);
    EXPECT_EQ(read_value(comp::kCustomName, deep + Bytes{0} + n::be32(0)), Verdict::kMalformed);

    // Two stacks named the same are the same stack, however their clients spelled the name.
    const ItemStack a = with_patch(it::kStone, 1, untrusted_patch({{comp::kCustomName, hi}}));
    const ItemStack b =
        with_patch(it::kStone, 1, untrusted_patch({{comp::kCustomName, n::root(10, n::compound({n::s("text", "hi")}))}}));
    const ItemStack c = with_patch(it::kStone, 1, untrusted_patch({{comp::kCustomName, n::root(8, n::str("ho"))}}));
    EXPECT_NE(a.patch(), 0u);
    EXPECT_TRUE(item::same_item_same_components(a, b));
    EXPECT_FALSE(item::same_item_same_components(a, c));
    EXPECT_FALSE(item::same_item_same_components(a, ItemStack(it::kStone, 1)));
}

TEST(Components, LoreIsAListOfLines) {
    const Bytes one = n::root(8, n::str("one")), two = n::root(10, n::compound({n::s("text", "two"), n::s("color", "gray")}));
    const Bytes two_kept = n::root(10, n::compound({n::s("color", "gray"), n::s("text", "two")}));
    expect_kept(comp::kLore, vi(2) + one + two, vi(2) + one + two_kept);
    expect_kept(comp::kLore, vi(0), vi(0));
    EXPECT_EQ(read_value(comp::kLore, vi(2) + one), Verdict::kMalformed);  // a line short
    EXPECT_EQ(read_value(comp::kLore, vi(1) + n::root(1, {1})), Verdict::kMalformed);
    EXPECT_EQ(read_value(comp::kLore, vi(2) + one + not_read()), Verdict::kUnsupported);
    Bytes many = vi(257);
    for (int i = 0; i < 257; ++i) many = many + n::root(8, n::str(""));
    EXPECT_EQ(read_value(comp::kLore, many), Verdict::kMalformed);  // ItemLore: at most 256
    Bytes most = vi(256);
    for (int i = 0; i < 256; ++i) most = most + n::root(8, n::str(""));
    expect_kept(comp::kLore, most, most);
}

TEST(Components, CustomDataIsACompound) {
    // Kept as vanilla would write the compound after loading it, entries by name.
    const Bytes in =
        n::root(10, n::compound({n::i("uses", 3), n::s("owner", "Notch"), n::c("nested", {n::b("z", 1), n::b("a", 2)}),
                                 n::i("uses", 4), n::l("tags", 10, {n::compound({n::s("", "x")})})}));
    const Bytes kept = n::root(10, n::compound({n::c("nested", {n::b("a", 2), n::b("z", 1)}), n::s("owner", "Notch"),
                                                n::l("tags", 8, {n::str("x")}), n::i("uses", 4)}));
    expect_kept(comp::kCustomData, in, kept);
    expect_kept(comp::kCustomData, kept, kept);
    expect_kept(comp::kCustomData, n::root(10, n::compound({})), n::root(10, n::compound({})));
    expect_kept(comp::kBucketEntityData, in, kept);
    EXPECT_EQ(read_value(comp::kCustomData, n::root(3, n::be32(1))), Verdict::kMalformed);
    EXPECT_EQ(read_value(comp::kCustomData, n::root(9, n::list(0, {}))), Verdict::kMalformed);
    EXPECT_EQ(read_value(comp::kCustomData, {0x00}), Verdict::kMalformed);
    EXPECT_EQ(read_value(comp::kCustomData, {0x0A, 0x01}), Verdict::kMalformed);
    // The Codec of custom_data takes SNBT in a string too; the stream codec of the bucket's data does not.
    EXPECT_EQ(read_value(comp::kCustomData, n::root(8, n::str("{a:1}"))), Verdict::kUnsupported);
    EXPECT_EQ(read_value(comp::kBucketEntityData, n::root(8, n::str("{a:1}"))), Verdict::kMalformed);
    // A tag past vanilla's quota is not kept: these 50 000 empty compounds weigh 2.6 MiB there.
    Bytes heavy = n::root(10, Bytes{9} + n::str("l") + Bytes{10} + n::be32(50000));
    heavy.resize(heavy.size() + 50000, 0);
    EXPECT_EQ(read_value(comp::kCustomData, heavy + Bytes{0}), Verdict::kUnsupported);
    // A long name is a name: 20 000 characters fit a stack (item::kMaxPatchBytes).
    EXPECT_EQ(read_value(comp::kCustomName, n::root(8, n::str(std::string(20000, 'x')))), Verdict::kOk);
    EXPECT_EQ(read_value(comp::kCustomName, n::root(8, n::be16(8000) + Bytes(7999, 'x'))), Verdict::kMalformed);

    // The same data in another order is the same data.
    const ItemStack a = with_patch(it::kStone, 1, untrusted_patch({{comp::kCustomData, in}}));
    const ItemStack b = with_patch(it::kStone, 1, untrusted_patch({{comp::kCustomData, kept}}));
    EXPECT_NE(a.patch(), 0u);
    EXPECT_EQ(a.patch(), b.patch());
}

TEST(ItemStack, ASpawnEggNamesWhatItMakes) {
    // TypedEntityData.getType reads the ENTITY_DATA of the stack, its item's by default; byId is the
    // other way round. Every egg names a type /summon may make, and that type's egg is the egg. (Since 26.4 a boat and a minecart
    // name theirs as well: "new Item.Properties().spawns(type)".)
    namespace et = proto::gen::entity_type;
    namespace kinds = proto::gen::item_kind;
    u32 eggs = 0, vehicles = 0;
    for (u32 i = 0; i < world::item_count(); ++i) {
        const auto kind = world::item_info(i).kind;
        if (kind != kinds::kSpawnEgg && kind != kinds::kBoat && kind != kinds::kMinecart) {
            EXPECT_EQ(item::default_of(i, comp::kEntityData).has, false) << world::item_name(i);
            continue;
        }
        const item::Patches::Found data = item::effective(ItemStack(i, 1), comp::kEntityData);
        ASSERT_EQ(data.state, item::Patches::State::kSet) << world::item_name(i);
        Reader r(data.value);
        const u32 type = r.varint();
        EXPECT_TRUE(r.ok && world::summonable(type)) << world::item_name(i);
        EXPECT_EQ(r.bytes(r.remaining()).size(), 2u) << world::item_name(i);  // and an empty tag: {id} alone
        if (kind == kinds::kSpawnEgg) {
            ++eggs;
            EXPECT_EQ(world::spawn_egg_of(type), i) << world::item_name(i);
        } else {
            ++vehicles;
            EXPECT_EQ(et::kNames[type], world::item_name(i)) << "of the same name, each of them";
        }
    }
    EXPECT_GT(eggs, 80u);
    EXPECT_GT(vehicles, 20u);
    EXPECT_EQ(world::spawn_egg_of(et::kPig), it::kPigSpawnEgg);
    EXPECT_EQ(world::spawn_egg_of(et::kArmorStand), 0u);
    EXPECT_EQ(world::spawn_egg_of(et::kCount), 0u);
}

TEST(Components, EntityDataHasATypeInFront) {
    namespace sreg = proto::gen::static_registry;
    namespace et = proto::gen::entity_type;
    const Bytes data = n::root(10, n::compound({n::s("CustomName", "Bob"), n::b("NoAI", 1)}));
    expect_kept(comp::kEntityData, vi(5) + data, vi(5) + data);
    expect_kept(comp::kEntityData, vi(et::kCount - 1) + data, vi(et::kCount - 1) + data);
    // The registry of entity types has a default: a type that does not exist is a pig, not an error.
    expect_kept(comp::kEntityData, vi(et::kCount) + data, vi(et::kPig) + data);
    expect_kept(comp::kEntityData, vi(0xFFFFFFFF) + data, vi(et::kPig) + data);
    EXPECT_EQ(read_value(comp::kEntityData, vi(5)), Verdict::kMalformed);
    EXPECT_EQ(read_value(comp::kEntityData, vi(5) + n::root(8, n::str("x"))), Verdict::kMalformed);
    // TypedEntityData.stripId: the type is in front, and what the tag calls "id" is taken out - at its top, wherever it stands
    // and whatever it is. (A client's own stack has lost it, so its click says the hash of one without.)
    const Bytes named = n::root(10, n::compound({n::s("id", "minecraft:creeper"), n::s("CustomName", "Bob"), n::i("id", 5),
                                                 n::b("NoAI", 1), n::c("inner", {n::s("id", "kept")})}));
    const Bytes stripped =
        n::root(10, n::compound({n::s("CustomName", "Bob"), n::b("NoAI", 1), n::c("inner", {n::s("id", "kept")})}));
    expect_kept(comp::kEntityData, vi(5) + named, vi(5) + stripped);
    expect_kept(comp::kBlockEntityData, vi(0) + named, vi(0) + stripped);
    expect_kept(comp::kBees, vi(1) + vi(et::kBee) + named + vi(5) + vi(2400), vi(1) + vi(et::kBee) + stripped + vi(5) + vi(2400));
    expect_kept(comp::kCustomData, n::root(10, n::compound({n::s("id", "x")})), n::root(10, n::compound({n::s("id", "x")})));
    // That of block entity types has none.
    expect_kept(comp::kBlockEntityData, vi(sreg::kBlockEntityTypeCount - 1) + data, vi(sreg::kBlockEntityTypeCount - 1) + data);
    EXPECT_EQ(read_value(comp::kBlockEntityData, vi(sreg::kBlockEntityTypeCount) + data), Verdict::kMalformed);
}

TEST(Components, WhatAMobIsIsAnIdOfARegistryOrAnEnum) {
    namespace reg = proto::reg;
    namespace sreg = proto::gen::static_registry;
    // ByteBufCodecs.holderRegistry: an id the registry has.
    expect_kept(comp::kWolfVariant, vi(reg::wolf_variant::kCount - 1), vi(reg::wolf_variant::kCount - 1));
    EXPECT_EQ(read_value(comp::kWolfVariant, vi(reg::wolf_variant::kCount)), Verdict::kMalformed);
    expect_kept(comp::kVillagerVariant, vi(3), vi(3));
    EXPECT_EQ(read_value(comp::kVillagerVariant, vi(sreg::kVillagerTypeCount)), Verdict::kMalformed);
    EXPECT_EQ(read_value(comp::kCatSoundVariant, vi(reg::cat_sound_variant::kCount)), Verdict::kMalformed);
    expect_kept(comp::kProvidesPotteryPattern, vi(0), vi(0));
    // ByteBufCodecs.idMapper: what an id outside the enum becomes is the enum's own choice.
    expect_kept(comp::kFoxVariant, vi(1), vi(1));
    expect_kept(comp::kFoxVariant, vi(7), vi(0));  // ZERO
    expect_kept(comp::kAxolotlVariant, vi(0xFFFFFFFF), vi(0));
    expect_kept(comp::kSalmonSize, vi(9), vi(2));  // CLAMP
    expect_kept(comp::kSalmonSize, vi(0xFFFFFFFF), vi(0));
    expect_kept(comp::kParrotVariant, vi(4), vi(4));
    expect_kept(comp::kLlamaVariant, vi(100), vi(3));
    expect_kept(comp::kMooshroomVariant, vi(2), vi(1));
    expect_kept(comp::kHorseVariant, vi(9), vi(2));  // WRAP: 7 colours
    expect_kept(comp::kHorseVariant, vi(0xFFFFFFFF), vi(6));
    expect_kept(comp::kRabbitVariant, vi(99), vi(99));  // sparse: the killer rabbit is 99
    expect_kept(comp::kRabbitVariant, vi(6), vi(0));
    expect_kept(comp::kTropicalFishPattern, vi(257), vi(257));  // sparse: size | pattern << 8
    expect_kept(comp::kTropicalFishPattern, vi(2), vi(0));
    // The three that only travel.
    expect_kept(comp::kCreativeSlotLock, {}, {});
    expect_kept(comp::kAdditionalTradeCost, vi(0xFFFFFFFB), vi(0xFFFFFFFB));
    expect_kept(comp::kMapPostProcessing, vi(1), vi(1));
    expect_kept(comp::kMapPostProcessing, vi(2), vi(0));
}

TEST(Components, StacksInStacks) {
    const u32 held = item::patches().live();  // (the recipes keep a few stacks with components)
    // ItemStackTemplate.STREAM_CODEC: item, count, and a patch whose values have no length.
    const Bytes stones = vi(it::kStone) + vi(3) + trusted_patch({});
    const Bytes sword =
        vi(it::kDiamondSword) + vi(1) + trusted_patch({{comp::kDamage, vi(7)}, {comp::kMaxStackSize, vi(1)}}, {comp::kLore});
    // ...kept with its entries by type, as a patch of a stack is.
    const Bytes sword_kept =
        vi(it::kDiamondSword) + vi(1) + trusted_patch({{comp::kMaxStackSize, vi(1)}, {comp::kDamage, vi(7)}}, {comp::kLore});
    ASSERT_LT(comp::kMaxStackSize, comp::kDamage);
    // container: at most 256 slots, each a flag and then a template.
    expect_kept(comp::kContainer, vi(0), vi(0));
    expect_kept(comp::kContainer, vi(3) + Bytes{1} + stones + Bytes{0} + Bytes{1} + sword + Bytes{0x55},
                vi(3) + Bytes{1} + stones + Bytes{0} + Bytes{1} + sword_kept);
    expect_kept(comp::kContainer, vi(2) + Bytes{1} + stones + Bytes{0},
                vi(2) + Bytes{1} + stones + Bytes{0});  // an empty slot at the end stays
    {
        Bytes many = vi(257);
        for (u32 i = 0; i < 257; ++i) many = many + Bytes{0};
        EXPECT_EQ(read_value(comp::kContainer, many), Verdict::kMalformed);
    }
    EXPECT_EQ(read_value(comp::kContainer, vi(1) + Bytes{1} + vi(it::kStone)), Verdict::kMalformed);  // ends in the stack
    // The template refuses air and a count of 0; and no count but 1..99 can be written into a tag,
    // which is tried with what a client sends.
    EXPECT_EQ(read_value(comp::kSulfurCubeContent, vi(it::kAir) + vi(1) + trusted_patch({})), Verdict::kMalformed);
    EXPECT_EQ(read_value(comp::kSulfurCubeContent, vi(it::kCount) + vi(1) + trusted_patch({})), Verdict::kMalformed);
    EXPECT_EQ(read_value(comp::kSulfurCubeContent, vi(it::kStone) + vi(0) + trusted_patch({})), Verdict::kMalformed);
    EXPECT_EQ(read_value(comp::kSulfurCubeContent, vi(it::kStone) + vi(100) + trusted_patch({})), Verdict::kMalformed);
    EXPECT_EQ(read_value(comp::kSulfurCubeContent, vi(it::kStone) + vi(0xFFFFFFFF) + trusted_patch({})), Verdict::kMalformed);
    expect_kept(comp::kSulfurCubeContent, stones, stones);
    // What is in the stack inside is read as any component is.
    EXPECT_EQ(
        read_value(comp::kBundleContents, vi(1) + vi(it::kStone) + vi(1) + trusted_patch({{comp::kDamage, vi(0xFFFFFFFF)}})),
        Verdict::kMalformed);
    EXPECT_EQ(read_value(comp::kBundleContents, vi(1) + vi(it::kStone) + vi(1) + trusted_patch({{comp::kCanBreak, kNotRead}})),
              Verdict::kUnsupported);
    EXPECT_EQ(read_value(comp::kBundleContents, vi(1) + vi(it::kStone) + vi(1) + trusted_patch({{comp::kCount, {}}})),
              Verdict::kMalformed);
    expect_kept(comp::kBundleContents, vi(2) + sword + stones, vi(2) + sword_kept + stones);
    // charged_projectiles: at most 1024.
    expect_kept(comp::kChargedProjectiles, vi(1) + stones, vi(1) + stones);
    {
        Bytes many = vi(1025);
        for (u32 i = 0; i < 1025; ++i) many = many + stones;
        EXPECT_EQ(read_value(comp::kChargedProjectiles, many), Verdict::kMalformed);
    }
    // A stack in a stack in a stack: a shulker box in a bundle in a bundle.
    const Bytes box = vi(it::kShulkerBox) + vi(1) + trusted_patch({{comp::kContainer, vi(1) + Bytes{1} + sword}});
    const Bytes box_kept = vi(it::kShulkerBox) + vi(1) + trusted_patch({{comp::kContainer, vi(1) + Bytes{1} + sword_kept}});
    const Bytes bundle = vi(it::kBundle) + vi(1) + trusted_patch({{comp::kBundleContents, vi(1) + box}});
    const Bytes bundle_kept = vi(it::kBundle) + vi(1) + trusted_patch({{comp::kBundleContents, vi(1) + box_kept}});
    expect_kept(comp::kBundleContents, vi(1) + bundle, vi(1) + bundle_kept);
    {
        Bytes deep = vi(1) + stones;  // ...and one that goes deeper than any real one: not followed
        for (u32 i = 0; i < item::kMaxPatchDepth + 1; ++i)
            deep = vi(1) + vi(it::kBundle) + vi(1) + trusted_patch({{comp::kBundleContents, deep}});
        EXPECT_EQ(read_value(comp::kBundleContents, deep), Verdict::kUnsupported);
    }
    // pot_decorations: back, left, right, front.
    expect_kept(comp::kPotDecorations, Bytes{1} + stones + Bytes{0, 0} + Bytes{1} + sword,
                Bytes{1} + stones + Bytes{0, 0} + Bytes{1} + sword_kept);
    EXPECT_EQ(read_value(comp::kPotDecorations, Bytes{0, 0, 0}), Verdict::kMalformed);
    // bees: the entity as typed data, how long it has been in, how long it must be.
    namespace et = proto::gen::entity_type;
    const Bytes bee = vi(et::kBee) + n::root(10, n::compound({n::b("NoAI", 1)})) + vi(5) + vi(2400);
    expect_kept(comp::kBees, vi(2) + bee + bee, vi(2) + bee + bee);
    EXPECT_EQ(read_value(comp::kBees, vi(1) + vi(et::kBee) + n::root(8, n::str("x")) + vi(5) + vi(5)), Verdict::kMalformed);
    EXPECT_EQ(item::patches().live(), held);
}

TEST(Components, TheRestOfWhatIsOnlyData) {
    const u32 held = item::patches().live();  // (the recipes keep a few stacks with components)
    namespace reg = proto::reg;
    namespace sreg = proto::gen::static_registry;
    // custom_model_data: floats, flags, strings, colours.
    const Bytes model = vi(2) + f32(1.5f) + f32(-0.0f) + vi(2) + Bytes{1, 0} + vi(1) + str("a") + vi(1) + be32(0x00FF8800);
    expect_kept(comp::kCustomModelData, model, model);
    expect_kept(comp::kCustomModelData, vi(0) + vi(1) + Bytes{7} + vi(0) + vi(0), vi(0) + vi(1) + Bytes{1} + vi(0) + vi(0));
    EXPECT_EQ(read_value(comp::kCustomModelData, vi(2) + f32(1.0f)), Verdict::kMalformed);
    EXPECT_EQ(read_value(comp::kCustomModelData, vi(0) + vi(0) + vi(0)), Verdict::kMalformed);
    // trim: material and pattern, each id + 1 - or 0 and the entry itself, which is not read.
    expect_kept(comp::kTrim, vi(1) + vi(reg::trim_pattern::kCount), vi(1) + vi(reg::trim_pattern::kCount));
    EXPECT_EQ(read_value(comp::kTrim, vi(0)), Verdict::kUnsupported);
    EXPECT_EQ(read_value(comp::kTrim, vi(reg::trim_material::kCount + 1) + vi(1)), Verdict::kMalformed);
    EXPECT_EQ(read_value(comp::kTrim, vi(1) + vi(reg::trim_pattern::kCount + 1)), Verdict::kMalformed);
    expect_kept(comp::kProvidesTrimMaterial, vi(2), vi(2));
    // provides_banner_patterns: a HolderSet - 0 and a tag the registry has, or n + 1 and n ids.
    expect_kept(comp::kProvidesBannerPatterns, vi(0) + str("pattern_item/globe"), vi(0) + str("minecraft:pattern_item/globe"));
    EXPECT_EQ(read_value(comp::kProvidesBannerPatterns, vi(0) + str("minecraft:no_such_tag")), Verdict::kMalformed);
    expect_kept(comp::kProvidesBannerPatterns, vi(3) + vi(4) + vi(0), vi(3) + vi(4) + vi(0));
    expect_kept(comp::kProvidesBannerPatterns, vi(1), vi(1));
    EXPECT_EQ(read_value(comp::kProvidesBannerPatterns, vi(2) + vi(reg::banner_pattern::kCount)), Verdict::kMalformed);
    // lodestone_tracker: perhaps a dimension and a position, and whether it is tracked.
    const Bytes pos = be32(0x12345678) + be32(0x9ABCDEF0);
    expect_kept(comp::kLodestoneTracker, Bytes{1} + str("the_nether") + pos + Bytes{1},
                Bytes{1} + str("minecraft:the_nether") + pos + Bytes{1});
    expect_kept(comp::kLodestoneTracker, Bytes{0, 0}, Bytes{0, 0});
    EXPECT_EQ(read_value(comp::kLodestoneTracker, Bytes{1} + str("Bad Name") + pos + Bytes{1}), Verdict::kMalformed);
    EXPECT_EQ(read_value(comp::kLodestoneTracker, Bytes{1} + str("a") + be32(1)), Verdict::kMalformed);
    // break_sound: id + 1, or 0 and the sound itself - its identifier, perhaps a range.
    expect_kept(comp::kBreakSound, vi(sreg::kSoundEventCount), vi(sreg::kSoundEventCount));
    EXPECT_EQ(read_value(comp::kBreakSound, vi(sreg::kSoundEventCount + 1)), Verdict::kMalformed);
    expect_kept(comp::kBreakSound, vi(0) + str("my:sound") + Bytes{1} + f32(16.0f),
                vi(0) + str("my:sound") + Bytes{1} + f32(16.0f));
    expect_kept(comp::kBreakSound, vi(0) + str("sound") + Bytes{0}, vi(0) + str("minecraft:sound") + Bytes{0});
    // profile: a whole game profile or a part of one, and a skin patch.
    const Bytes uuid = be32(1) + be32(2) + be32(3) + be32(4);
    const Bytes no_skin = Bytes{0, 0, 0, 0};
    const Bytes textures = str("textures") + str("abc") + Bytes{1} + str("sig"), other = str("other") + str("v") + Bytes{0},
                again = str("textures") + str("def") + Bytes{0};
    expect_kept(comp::kProfile, Bytes{1} + uuid + str("Notch") + vi(0) + no_skin,
                Bytes{1} + uuid + str("Notch") + vi(0) + no_skin);
    // (its properties are a multimap: those of one name stand together)
    expect_kept(comp::kProfile, Bytes{1} + uuid + str("Notch") + vi(3) + textures + other + again + no_skin,
                Bytes{1} + uuid + str("Notch") + vi(3) + textures + again + other + no_skin);
    const Bytes skin = Bytes{1} + str("my:skin") + Bytes{0} + Bytes{1} + str("wings") + Bytes{1, 7};
    expect_kept(comp::kProfile, Bytes{0} + Bytes{1} + str("Steve") + Bytes{0} + vi(0) + skin,
                Bytes{0} + Bytes{1} + str("Steve") + Bytes{0} + vi(0) + Bytes{1} + str("my:skin") + Bytes{0} + Bytes{1} +
                    str("minecraft:wings") + Bytes{1, 1});
    expect_kept(comp::kProfile, Bytes{0, 0} + Bytes{1} + uuid + vi(0) + no_skin, Bytes{0, 0} + Bytes{1} + uuid + vi(0) + no_skin);
    expect_kept(comp::kProfile, Bytes{0, 0, 0} + vi(0) + no_skin, Bytes{0, 0, 0} + vi(0) + no_skin);
    EXPECT_EQ(read_value(comp::kProfile, Bytes{1} + uuid + str("SeventeenLettersXY") + vi(0) + no_skin), Verdict::kMalformed);
    EXPECT_EQ(read_value(comp::kProfile, Bytes{1} + uuid + str("Notch") + vi(17)), Verdict::kMalformed);
    EXPECT_EQ(read_value(comp::kProfile, Bytes{1} + uuid + str("Notch") + vi(0) + Bytes{0, 0}), Verdict::kMalformed);
    EXPECT_EQ(read_value(comp::kProfile, Bytes{1} + be32(1)), Verdict::kMalformed);
    // lock: no StreamCodec - the tag of an ItemPredicate.
    expect_kept(comp::kLock, n::root(10, n::compound({n::s("items", "stone"), n::c("count", {n::i("min", 2), n::i("max", 2)})})),
                n::root(10, n::compound({n::i("count", 2), n::s("items", "minecraft:stone")})));
    EXPECT_EQ(read_value(comp::kLock, n::root(10, n::compound({n::s("items", "no_such_item")}))), Verdict::kMalformed);
    EXPECT_EQ(read_value(comp::kLock, n::root(10, n::compound({n::c("predicates", {n::c("damage", {})})}))),
              Verdict::kUnsupported);
    // What has no StreamCodec travels as the tag its Codec writes - and is kept as that Codec
    // writes it again, the entries of a compound in the order of vanilla's HashMap.
    expect_kept(comp::kIntangibleProjectile, n::root(10, n::compound({n::b("x", 1)})), n::root(10, n::compound({})));
    EXPECT_EQ(read_value(comp::kIntangibleProjectile, n::root(1, Bytes{1})), Verdict::kMalformed);
    expect_kept(comp::kRecipes, n::root(9, n::list(8, {n::str("stick"), n::str("my:recipe")})),
                n::root(9, n::list(8, {n::str("minecraft:stick"), n::str("my:recipe")})));
    EXPECT_EQ(read_value(comp::kRecipes, n::root(9, n::list(8, {n::str("Not An Id")}))), Verdict::kMalformed);
    EXPECT_EQ(read_value(comp::kRecipes, n::root(8, n::str("stick"))), Verdict::kMalformed);
    expect_kept(comp::kContainerLoot,
                n::root(10, n::compound({n::s("loot_table", "chests/simple_dungeon"), n::entry(4, "seed", n::be64(0))})),
                n::root(10, n::compound({n::s("loot_table", "minecraft:chests/simple_dungeon")})));
    EXPECT_EQ(read_value(comp::kContainerLoot, n::root(10, n::compound({n::entry(4, "seed", n::be64(5))}))), Verdict::kMalformed);
    EXPECT_EQ(read_value(comp::kDebugStickState, n::root(10, n::compound({n::s("minecraft:oak_stairs", "nope")}))),
              Verdict::kMalformed);
    EXPECT_EQ(read_value(comp::kDebugStickState, n::root(10, n::compound({n::s("minecraft:no_block", "facing")}))),
              Verdict::kMalformed);
    expect_kept(comp::kDebugStickState, n::root(10, n::compound({n::s("oak_stairs", "facing")})),
                n::root(10, n::compound({n::s("minecraft:oak_stairs", "facing")})));
    EXPECT_EQ(read_value(comp::kMapDecorations, n::root(10, n::compound({n::s("a", "b")}))), Verdict::kMalformed);
    EXPECT_EQ(item::patches().live(), held);
}

TEST(Components, Books) {
    // writable_book_content: pages of text, each perhaps with what a chat filter made of it.
    expect_kept(comp::kWritableBookContent, vi(2) + str("page one") + Bytes{0} + str("page two") + Bytes{1} + str("p*** two"),
                vi(2) + str("page one") + Bytes{0} + str("page two") + Bytes{1} + str("p*** two"));
    expect_kept(comp::kWritableBookContent, vi(0), vi(0));
    expect_kept(comp::kWritableBookContent, vi(1) + str(std::string(900, 'x')) + Bytes{0},
                vi(1) + str(std::string(900, 'x')) + Bytes{0});
    // A page may have 1024 characters; a book of a hundred such pages is a stack like any other.
    expect_kept(comp::kWritableBookContent, vi(1) + str(std::string(1024, 'x')) + Bytes{0},
                vi(1) + str(std::string(1024, 'x')) + Bytes{0});
    {
        Bytes book = vi(100);
        for (int i = 0; i < 100; ++i) book = book + str(std::string(1024, static_cast<char>('a' + i % 26))) + Bytes{0};
        expect_kept(comp::kWritableBookContent, book, book);
    }
    EXPECT_EQ(read_value(comp::kWritableBookContent, vi(1) + str(std::string(1025, 'x')) + Bytes{0}), Verdict::kMalformed);
    EXPECT_EQ(read_value(comp::kWritableBookContent, vi(1) + str("page")), Verdict::kMalformed);  // the filtered flag is missing
    Bytes pages = vi(101);
    for (int i = 0; i < 101; ++i) pages = pages + str("") + Bytes{0};
    EXPECT_EQ(read_value(comp::kWritableBookContent, pages), Verdict::kMalformed);  // at most 100

    // written_book_content: title, author, generation, pages of components, resolved.
    const Bytes page = n::root(10, n::compound({n::s("text", "Once"), n::b("bold", 1)}));
    const Bytes book = str("Title") + Bytes{1} + str("T****") + str("Author") + vi(2) + vi(2) + page + Bytes{0} +
                       n::root(8, n::str("The end")) + Bytes{1} + n::root(8, n::str("The ***")) + Bytes{7};
    const Bytes book_kept = str("Title") + Bytes{1} + str("T****") + str("Author") + vi(2) + vi(2) + page + Bytes{0} +
                            n::root(8, n::str("The end")) + Bytes{1} + n::root(8, n::str("The ***")) + Bytes{1};
    expect_kept(comp::kWrittenBookContent, book, book_kept);
    const auto titled = [](const Bytes& title, u32 generation) {
        return title + Bytes{0} + str("A") + vi(generation) + vi(0) + Bytes{0};
    };
    expect_kept(comp::kWrittenBookContent, titled(str(std::string(32, 't')), 3), titled(str(std::string(32, 't')), 3));
    EXPECT_EQ(read_value(comp::kWrittenBookContent, titled(str(std::string(33, 't')), 0)), Verdict::kMalformed);
    // 32 characters, not bytes: sixteen of U+1F600 are 32 UTF-16 units in 64 bytes.
    std::string faces;
    for (int i = 0; i < 16; ++i) faces += "\xF0\x9F\x98\x80";
    expect_kept(comp::kWrittenBookContent, titled(str(faces), 0), titled(str(faces), 0));
    EXPECT_EQ(read_value(comp::kWrittenBookContent, titled(str(faces + "x"), 0)), Verdict::kMalformed);
    EXPECT_EQ(read_value(comp::kWrittenBookContent, titled(str("t"), 4)), Verdict::kMalformed);  // generation: 0 .. 3
    EXPECT_EQ(read_value(comp::kWrittenBookContent, titled(str("t"), 0xFFFFFFFF)), Verdict::kMalformed);
    EXPECT_EQ(read_value(comp::kWrittenBookContent,
                         str("t") + Bytes{0} + str("A") + vi(0) + vi(1) + n::root(3, n::be32(1)) + Bytes{0, 0}),
              Verdict::kMalformed);  // a page that is no component
}

TEST(Components, SignText) {
    const Bytes a = n::root(8, n::str("a")), b = n::root(8, n::str("b")), empty = n::root(8, n::str(""));
    const Bytes lines = a + b + empty + empty;
    // Four lines without a count, no filtered lines, the dye, the glow.
    expect_kept(comp::kSignTextFront, lines + Bytes{0} + vi(4) + Bytes{1}, lines + Bytes{0} + vi(4) + Bytes{1});
    expect_kept(comp::kSignTextBack, lines + Bytes{0} + vi(99) + Bytes{9}, lines + Bytes{0} + vi(0) + Bytes{1});
    // Filtered lines that say the same - however spelled - are not sent on.
    const Bytes same = n::root(10, n::compound({n::s("text", "a")})) + b + empty + empty;
    expect_kept(comp::kSignTextFront, lines + Bytes{1} + same + vi(0) + Bytes{0}, lines + Bytes{0} + vi(0) + Bytes{0});
    const Bytes other = a + n::root(8, n::str("*")) + empty + empty;
    expect_kept(comp::kSignTextFront, lines + Bytes{1} + other + vi(0) + Bytes{0}, lines + Bytes{1} + other + vi(0) + Bytes{0});
    EXPECT_EQ(read_value(comp::kSignTextFront, a + b + empty + Bytes{0} + vi(0) + Bytes{0}), Verdict::kMalformed);  // three lines
    EXPECT_EQ(read_value(comp::kSignTextFront, lines + Bytes{1} + a + vi(0) + Bytes{0}), Verdict::kMalformed);
    EXPECT_EQ(read_value(comp::kSignTextFront, lines + Bytes{0} + vi(0)), Verdict::kMalformed);
}

// ---------------------------------------------------------------------------- what a patch changes

TEST(ItemStack, PatchOverridesTheItemsDefaults) {
    const ItemStack big = with_patch(it::kEnderPearl, 1, untrusted_patch({{comp::kMaxStackSize, vi(99)}}));
    EXPECT_EQ(big.max_stack(), 99u);
    const ItemStack single = with_patch(it::kStone, 1, untrusted_patch({}, {comp::kMaxStackSize}));
    EXPECT_EQ(single.max_stack(), 1u);  // getOrDefault(MAX_STACK_SIZE, 1)
    EXPECT_FALSE(single.stackable());

    const ItemStack worn = with_patch(it::kDiamondSword, 1, untrusted_patch({{comp::kDamage, vi(10)}}));
    EXPECT_TRUE(worn.damageable() && worn.damaged());
    const ItemStack fresh = with_patch(it::kDiamondSword, 1, untrusted_patch({{comp::kDamage, vi(0)}}));
    EXPECT_FALSE(fresh.damaged());
    const ItemStack forever =
        with_patch(it::kDiamondSword, 1, untrusted_patch({{comp::kDamage, vi(10)}, {comp::kUnbreakable, {}}}));
    EXPECT_FALSE(forever.damageable() || forever.damaged());
    const ItemStack no_bar = with_patch(it::kDiamondSword, 1, untrusted_patch({{comp::kDamage, vi(10)}}, {comp::kMaxDamage}));
    EXPECT_FALSE(no_bar.damageable());
    // Damage on something that has no max damage means nothing.
    EXPECT_FALSE(with_patch(it::kStone, 1, untrusted_patch({{comp::kDamage, vi(10)}})).damaged());
    EXPECT_TRUE(with_patch(it::kStone, 1,
                           untrusted_patch({{comp::kDamage, vi(10)}, {comp::kMaxDamage, vi(50)}, {comp::kMaxStackSize, vi(1)}}))
                    .damaged());

    namespace equip = item::equip;
    EXPECT_EQ(with_patch(it::kDiamondHelmet, 1, untrusted_patch({{comp::kDamage, vi(1)}})).equip_slot(), equip::kHead);
    EXPECT_EQ(with_patch(it::kDiamondHelmet, 1, untrusted_patch({}, {comp::kEquippable})).equip_slot(), item::kNoEquipSlot);

    // A spear whose attack animation was taken away swings like anything else.
    const ItemStack blunt = with_patch(it::kWoodenSpear, 1, untrusted_patch({}, {comp::kAttackAnimation}));
    EXPECT_EQ(blunt.attack_swing().type, proto::swing_animation::kWhack);
    EXPECT_EQ(blunt.attack_swing().ticks, 6u);
    EXPECT_EQ(with_patch(it::kWoodenSpear, 1, untrusted_patch({{comp::kDamage, vi(1)}})).attack_swing().ticks, 13u);
}

// ---------------------------------------------------------------------------- whole stacks on the wire

TEST(ItemWire, UntrustedStack) {
    const auto read = [](const Bytes& in, ItemStack& s, bool* done = nullptr) {
        Reader r(in.data(), in.size());
        const Verdict v = item::read_untrusted(r, s);
        if (done) *done = r.done();
        return v;
    };
    ItemStack s(it::kDirt, 1);
    bool done = false;
    EXPECT_EQ(read(vi(0), s, &done), Verdict::kOk);  // an empty stack is one byte
    EXPECT_TRUE(s.empty() && done);
    EXPECT_EQ(read(vi(0xFFFFFFFF), s, &done), Verdict::kOk);  // so is a negative count
    EXPECT_TRUE(s.empty() && done);
    EXPECT_EQ(read(vi(64) + vi(it::kStone) + vi(0) + vi(0), s, &done), Verdict::kOk);
    EXPECT_TRUE(done);
    EXPECT_TRUE(item::matches(s, ItemStack(it::kStone, 64)));
    EXPECT_EQ(read(vi(99) + vi(it::kStone) + vi(0) + vi(0), s),
              Verdict::kOk);  // more than a stack of stone: the handler's business
    EXPECT_EQ(s.count(), 99u);
    EXPECT_EQ(read(vi(100) + vi(it::kStone) + vi(0) + vi(0), s), Verdict::kMalformed);  // ItemStack.CODEC: 1..99
    EXPECT_TRUE(s.empty());
    EXPECT_EQ(read(vi(1) + vi(it::kCount) + vi(0) + vi(0), s), Verdict::kMalformed);  // no such item
    EXPECT_EQ(read(vi(1) + vi(it::kStone), s), Verdict::kMalformed);                  // the patch is missing
    EXPECT_EQ(read(vi(5) + vi(it::kAir) + vi(0) + vi(0), s, &done), Verdict::kOk);    // air is nothing
    EXPECT_TRUE(s.empty() && done);
    const u32 live = item::patches().live();
    EXPECT_EQ(read(vi(200) + vi(it::kAir) + untrusted_patch({{comp::kDamage, vi(1)}}), s, &done), Verdict::kOk);
    EXPECT_TRUE(s.empty() && done);
    EXPECT_EQ(read(vi(100) + vi(it::kStone) + untrusted_patch({{comp::kDamage, vi(1)}}), s), Verdict::kMalformed);
    EXPECT_EQ(item::patches().live(), live);  // neither kept its patch
    EXPECT_EQ(read(vi(1) + vi(it::kStone) + untrusted_patch({{comp::kCanBreak, kNotRead}}) + Bytes{0x77}, s, &done),
              Verdict::kUnsupported);
    EXPECT_TRUE(s.empty());
    EXPECT_FALSE(done);  // the reader stands behind the stack, at the 0x77
}

TEST(ItemWire, TrustedStack) {
    u8 buf[256];
    const auto put = [&](const ItemStack& s) {
        const ItemView v = item::view(s);
        const u8* end = put_item(buf, v);
        EXPECT_LE(static_cast<usize>(end - buf), item_bound(v));
        return Bytes(buf, buf + (end - buf));
    };
    const Bytes no_patch{0, 0};  // DataComponentPatch.EMPTY: no added entries, no removed ones
    EXPECT_EQ(put(ItemStack()), Bytes{0});
    EXPECT_EQ(put(ItemStack(it::kStone, 0)), Bytes{0});
    EXPECT_EQ(put(ItemStack(it::kStone, 64)), vi(64) + vi(it::kStone) + no_patch);
    EXPECT_EQ(put(ItemStack(it::kDiamondSword, 1)), vi(1) + vi(it::kDiamondSword) + no_patch);  // a two-byte item id
    const ItemStack worn = with_patch(it::kDiamondSword, 1, untrusted_patch({{comp::kDamage, vi(300)}}, {comp::kLore}));
    EXPECT_EQ(put(worn), vi(1) + vi(it::kDiamondSword) + trusted_patch({{comp::kDamage, vi(300)}}, {comp::kLore}));
    EXPECT_EQ(item_bound(item::view(ItemStack(it::kStone, 64))), 4u);  // tight: it decides the frame header
}

// ---------------------------------------------------------------------------- components as tags
//
// The Codec side (item/codec.hpp). A value is given as the SNBT a command would carry - read by
// the SNBT reader, which has tests of its own - and compared with what comes back out of the
// store: Codec in, StreamCodec kept, Codec out. What a vanilla server writes for the same
// values is compared by tools/vanilla/component_probe.py (`data get ... SelectedItem`).

namespace {

// The component as its Codec writes it after reading `snbt`; "malformed" / "unsupported".
std::string through(u32 type, std::string_view snbt) {
    base::ByteBuf tag, wire, back;
    nbt::SnbtError why;
    EXPECT_TRUE(nbt::read_snbt_fully(snbt, tag, why)) << snbt;
    nbt::Doc doc;
    EXPECT_EQ(doc.parse({tag.data, tag.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
    const Verdict v = item::value_from_nbt(type, doc.root(), wire);
    if (v != Verdict::kOk) return v == Verdict::kMalformed ? "malformed" : "unsupported";
    nbt::Writer w(back);
    w.root(nbt::kCompound);
    item::value_to_nbt(type, {wire.data, wire.len}, w, "v");
    w.end_compound();
    nbt::Doc out;
    EXPECT_EQ(out.parse({back.data, back.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
    std::string text;
    nbt::print_snbt(out.root().get("v"), text);
    return text;
}

}  // namespace

TEST(ComponentCodec, NumbersNamesAndUnits) {
    EXPECT_EQ(through(comp::kDamage, "3"), "3");
    EXPECT_EQ(through(comp::kDamage, "3b"), "3");    // Codec.INT takes any number
    EXPECT_EQ(through(comp::kDamage, "3.9f"), "3");  // ...as Number.intValue()
    EXPECT_EQ(through(comp::kDamage, "-1"), "malformed");
    EXPECT_EQ(through(comp::kDamage, "\"3\""), "malformed");
    EXPECT_EQ(through(comp::kMaxStackSize, "99"), "99");
    EXPECT_EQ(through(comp::kMaxStackSize, "100"), "malformed");
    EXPECT_EQ(through(comp::kUnbreakable, "{}"), "{}");
    EXPECT_EQ(through(comp::kUnbreakable, "{a:1}"), "{}");
    EXPECT_EQ(through(comp::kUnbreakable, "1b"), "malformed");
    EXPECT_EQ(through(comp::kEnchantmentGlintOverride, "true"), "1b");
    EXPECT_EQ(through(comp::kEnchantmentGlintOverride, "0"), "0b");
    EXPECT_EQ(through(comp::kEnchantmentGlintOverride, "256"), "1b");  // NbtOps.getBooleanValue: "doubleValue() != 0.0"
    EXPECT_EQ(through(comp::kMinimumAttackCharge, "0.5"), "0.5f");
    EXPECT_EQ(through(comp::kMinimumAttackCharge, "1.5f"), "malformed");
    EXPECT_EQ(through(comp::kRarity, "epic"), "\"epic\"");
    EXPECT_EQ(through(comp::kRarity, "\"legendary\""), "malformed");
    EXPECT_EQ(through(comp::kBaseColor, "light_blue"), "\"light_blue\"");
    EXPECT_EQ(through(comp::kItemModel, "\"stick\""), "\"minecraft:stick\"");
    EXPECT_EQ(through(comp::kItemModel, "\"Not An Id\""), "malformed");
    EXPECT_EQ(through(comp::kDyedColor, "16711680"), "16711680");
    EXPECT_EQ(through(comp::kDyedColor, "[1.0f,0.5f,0.0f]"), "-33024");  // ARGB.colorFromFloat(1, r, g, b)
    EXPECT_EQ(through(comp::kCanBreak, "{predicates:{damage:{}}}"), "unsupported");
}

TEST(ComponentCodec, TextAndTags) {
    EXPECT_EQ(through(comp::kCustomName, "\"hi\""), "\"hi\"");
    EXPECT_EQ(through(comp::kCustomName, "{text:\"hi\",color:\"red\",unknown:1}"), "{color:\"red\",text:\"hi\"}");
    EXPECT_EQ(through(comp::kCustomName, "5"), "malformed");
    EXPECT_EQ(through(comp::kLore, "[\"a\",{text:\"b\",bold:true}]"), "[\"a\",{bold:1b,text:\"b\"}]");
    EXPECT_EQ(through(comp::kLore, "[]"), "[]");
    EXPECT_EQ(through(comp::kCustomData, "{b:1,a:{c:2}}"), "{a:{c:2},b:1}");
    EXPECT_EQ(through(comp::kCustomData, "\"{a:1b}\""), "{a:1b}");  // its SNBT in a string
    EXPECT_EQ(through(comp::kCustomData, "5"), "malformed");
    EXPECT_EQ(through(comp::kEntityData, "{id:\"pig\",Health:5f}"), "{Health:5.0f,id:\"minecraft:pig\"}");
    EXPECT_EQ(through(comp::kEntityData, "{Health:5f}"), "malformed");  // no type
    EXPECT_EQ(through(comp::kBlockEntityData, "{id:\"minecraft:chest\",Items:[]}"), "{Items:[],id:\"minecraft:chest\"}");
    EXPECT_EQ(through(comp::kBlockEntityData, "{id:\"nothing\"}"), "malformed");
}

TEST(ComponentCodec, AttributeModifiers) {
    const auto of = [](std::string_view more) {
        return through(comp::kAttributeModifiers,
                       "[{type:luck,id:\"a:b\",amount:2,operation:add_value" + std::string(more) + "}]");
    };
    const auto is = [](std::string_view more) {
        return "[{amount:2.0d," + std::string(more) + "id:\"a:b\",operation:\"add_value\"";
    };
    EXPECT_EQ(of(""), is("") + ",type:\"minecraft:luck\"}]");
    EXPECT_EQ(of(",slot:any,display:{type:default}"),
              is("") + ",type:\"minecraft:luck\"}]");  // (what is so by itself is not said)
    EXPECT_EQ(of(",slot:armor"), is("") + ",slot:\"armor\",type:\"minecraft:luck\"}]");
    EXPECT_EQ(of(",display:{type:hidden}"), is("display:{type:\"hidden\"},") + ",type:\"minecraft:luck\"}]");
    EXPECT_EQ(of(",display:{type:override,value:\"x\"}"),
              is("display:{type:\"override\",value:\"x\"},") + ",type:\"minecraft:luck\"}]");
    EXPECT_EQ(of(",display:{type:override}"), "malformed");
    EXPECT_EQ(of(",slot:nonsense"), "malformed");
    EXPECT_EQ(through(comp::kAttributeModifiers, "[]"), "[]");
    EXPECT_EQ(through(comp::kAttributeModifiers, "[{type:nonsense,id:a,amount:1,operation:add_value}]"), "malformed");
    // On the wire: the attribute (registry number), the id, the amount, the operation, the slots, how it is shown.
    const Bytes two{0x40, 0, 0, 0, 0, 0, 0, 0};
    const Bytes hidden = vi(1) + vi(3) + str("a:b") + two + vi(1) + vi(8) + vi(1);
    expect_kept(comp::kAttributeModifiers, hidden, hidden);
    expect_kept(comp::kAttributeModifiers, vi(1) + vi(3) + str("a:b") + two + vi(9) + vi(99) + vi(7),
                vi(1) + vi(3) + str("a:b") + two + vi(0) + vi(0) + vi(0));  // ByIdMap's ZERO, of what is none of them
    EXPECT_EQ(read_value(comp::kAttributeModifiers, vi(1) + vi(3) + str("a:b") + Bytes{0x40, 0}), Verdict::kMalformed);
    EXPECT_EQ(read_value(comp::kAttributeModifiers, vi(1) + vi(999) + str("a:b") + two + vi(0) + vi(0) + vi(0)),
              Verdict::kMalformed);
}

TEST(ComponentCodec, Records) {
    EXPECT_EQ(through(comp::kEnchantments, "{sharpness:5,\"minecraft:unbreaking\":3}"),
              "{\"minecraft:sharpness\":5,\"minecraft:unbreaking\":3}");
    EXPECT_EQ(through(comp::kEnchantments, "{sharpness:0}"), "malformed");
    EXPECT_EQ(through(comp::kEnchantments, "{nothing:1}"), "malformed");
    EXPECT_EQ(through(comp::kTooltipDisplay, "{}"), "{}");
    EXPECT_EQ(through(comp::kTooltipDisplay, "{hide_tooltip:1b,hidden_components:[\"damage\",\"minecraft:lore\"]}"),
              "{hidden_components:[\"minecraft:damage\",\"minecraft:lore\"],hide_tooltip:1b}");
    EXPECT_EQ(through(comp::kTooltipDisplay, "{split_lines:1b,hide_tooltip:0b,hidden_components:[]}"), "{}");
    EXPECT_EQ(through(comp::kTooltipDisplay, "{split_lines:0b}"), "{split_lines:0b}");
    EXPECT_EQ(through(comp::kPotionContents, "\"swiftness\""), "{potion:\"minecraft:swiftness\"}");
    EXPECT_EQ(
        through(
            comp::kPotionContents,
            "{custom_color:255,custom_effects:[{id:\"speed\",amplifier:2b,duration:100,show_particles:0b}],custom_name:\"x\"}"),
        "{custom_color:255,custom_effects:[{amplifier:2b,duration:100,id:\"minecraft:speed\",show_icon:0b,show_particles:0b}],"
        "custom_name:\"x\"}");
    EXPECT_EQ(through(comp::kSuspiciousStewEffects, "[{id:\"blindness\"},{id:\"speed\",duration:5}]"),
              "[{id:\"minecraft:blindness\"},{duration:5,id:\"minecraft:speed\"}]");
    EXPECT_EQ(through(comp::kFireworkExplosion, "{shape:\"star\",colors:[I;1,2],has_trail:1b}"),
              "{colors:[1,2],has_trail:1b,shape:\"star\"}");
    EXPECT_EQ(through(comp::kFireworkExplosion, "{shape:\"cube\"}"), "malformed");
    // Codec.BOOL asks for the number, not for its byte: 256 is true, and a half.
    EXPECT_EQ(through(comp::kFireworkExplosion, "{shape:\"star\",has_trail:256,has_twinkle:0.5d}"),
              "{has_trail:1b,has_twinkle:1b,shape:\"star\"}");
    EXPECT_EQ(through(comp::kFireworks, "{flight_duration:2b,explosions:[{shape:\"burst\",colors:[5]}]}"),
              "{explosions:[{colors:[5],shape:\"burst\"}],flight_duration:2b}");
    EXPECT_EQ(through(comp::kBannerPatterns, "[{pattern:\"creeper\",color:\"red\"}]"),
              "[{color:\"red\",pattern:\"minecraft:creeper\"}]");
    EXPECT_EQ(through(comp::kBlockState, "{lit:\"true\",facing:\"north\"}"), "{facing:\"north\",lit:\"true\"}");
    EXPECT_EQ(through(comp::kBlockState, "{lit:1b}"), "malformed");
    EXPECT_EQ(through(comp::kWritableBookContent, "{pages:[\"one\",{raw:\"two\",filtered:\"2\"}]}"),
              "{pages:[{raw:\"one\"},{filtered:\"2\",raw:\"two\"}]}");
    EXPECT_EQ(through(comp::kWritableBookContent, "{}"), "{}");
    EXPECT_EQ(through(comp::kWrittenBookContent, "{title:\"T\",author:\"A\",pages:[\"p\",{text:\"q\",bold:1b}],resolved:1b}"),
              "{author:\"A\",pages:[{raw:\"p\"},{raw:{bold:1b,text:\"q\"}}],resolved:1b,title:{raw:\"T\"}}");
    EXPECT_EQ(through(comp::kWrittenBookContent, "{title:\"T\"}"), "malformed");  // no author
    EXPECT_EQ(through(comp::kSignTextFront, "{messages:[\"a\",\"b\",\"\",\"\"],color:\"red\"}"),
              "{color:\"red\",has_glowing_text:0b,messages:[\"a\",\"b\",\"\",\"\"]}");
    EXPECT_EQ(through(comp::kSignTextFront, "{messages:[\"a\"]}"), "malformed");
    EXPECT_EQ(through(comp::kInstrument, "\"ponder_goat_horn\""), "\"minecraft:ponder_goat_horn\"");
    EXPECT_EQ(through(comp::kInstrument, "{sound_event:\"x\"}"), "unsupported");  // an instrument of its own
    EXPECT_EQ(through(comp::kJukeboxPlayable, "\"pigstep\""), "\"minecraft:pigstep\"");
    EXPECT_EQ(through(comp::kJukeboxPlayable, "\"minecraft:no_such_song\""), "malformed");
}

TEST(ComponentCodec, StacksAndPatches) {
    const u32 held = item::patches().live();  // (the recipes keep a few stacks with components)
    const auto stack = [](std::string_view snbt) -> std::string {
        base::ByteBuf tag, back;
        nbt::SnbtError why;
        EXPECT_TRUE(nbt::read_snbt_fully(snbt, tag, why)) << snbt;
        nbt::Doc doc;
        EXPECT_EQ(doc.parse({tag.data, tag.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
        ItemStack s;
        const Verdict v = item::stack_from_nbt(doc.root(), s);
        if (v != Verdict::kOk) return v == Verdict::kMalformed ? "malformed" : "unsupported";
        nbt::Writer w(back);
        w.root(nbt::kCompound);
        item::stack_to_nbt(s, w);
        w.end_compound();
        nbt::Doc out;
        EXPECT_EQ(out.parse({back.data, back.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
        std::string text;
        nbt::print_snbt(out.root(), text);
        return text;
    };
    EXPECT_EQ(stack("{id:\"stone\"}"), "{count:1,id:\"minecraft:stone\"}");
    EXPECT_EQ(stack("{id:\"minecraft:stone\",count:64}"), "{count:64,id:\"minecraft:stone\"}");
    EXPECT_EQ(stack("{id:\"stone\",count:5,components:{damage:3,\"!minecraft:lore\":{},\"minecraft:unbreakable\":{}}}"),
              "{components:{\"!minecraft:lore\":{},\"minecraft:damage\":3,\"minecraft:unbreakable\":{}},count:5,id:\"minecraft:"
              "stone\"}");
    EXPECT_EQ(stack("{id:\"stone\",components:{}}"), "{count:1,id:\"minecraft:stone\"}");
    EXPECT_EQ(stack("{id:\"air\"}"), "malformed");
    EXPECT_EQ(stack("{id:\"nothing\"}"), "malformed");
    EXPECT_EQ(stack("{id:\"stone\",count:0}"), "malformed");
    EXPECT_EQ(stack("{id:\"stone\",count:100}"), "malformed");
    EXPECT_EQ(stack("{count:1}"), "malformed");
    EXPECT_EQ(stack("{id:\"stone\",components:{nothing:1}}"), "malformed");
    EXPECT_EQ(stack("{id:\"stone\",components:{damage:-1}}"), "malformed");
    EXPECT_EQ(stack("{id:\"stone\",components:{can_break:{predicates:{damage:{}}}}}"), "unsupported");
    EXPECT_EQ(item::patches().live(), held);

    // The names of components: with the namespace or without.
    EXPECT_EQ(item::find_component("damage"), comp::kDamage);
    EXPECT_EQ(item::find_component("minecraft:damage"), comp::kDamage);
    EXPECT_EQ(item::find_component("other:damage"), item::kNoComponent);
    EXPECT_EQ(item::component_name(comp::kDamage), "minecraft:damage");
    EXPECT_TRUE(item::has_codec(comp::kDamage) && item::has_codec(comp::kUnbreakable) &&
                !item::has_codec(comp::kCreativeSlotLock));

    // A patch the server makes: over another one, a value set, one removed, one put back.
    PatchId base = 0;
    {
        base::ByteBuf tag;
        nbt::SnbtError why;
        ASSERT_TRUE(nbt::read_snbt_fully("{damage:3,max_damage:10,\"!lore\":{}}", tag, why));
        nbt::Doc doc;
        ASSERT_EQ(doc.parse({tag.data, tag.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
        ASSERT_EQ(item::patch_from_nbt(doc.root(), base), Verdict::kOk);
    }
    item::PatchBuilder b(base);
    const u8 seven[] = {7};
    b.set(comp::kDamage, seven);
    b.remove(comp::kMaxDamage);
    b.erase(comp::kLore);
    PatchId made = 0;
    ASSERT_EQ(b.build(made), Verdict::kOk);
    EXPECT_EQ(item::patches().find(made, comp::kDamage).value[0], 7);
    EXPECT_EQ(item::patches().find(made, comp::kMaxDamage).state, item::Patches::State::kRemoved);
    EXPECT_EQ(item::patches().find(made, comp::kLore).state, item::Patches::State::kInherit);
    item::patches().release(made);
    item::patches().release(base);
    EXPECT_EQ(item::patches().live(), held);
}

// What an item has of its own: the generated table of default components, read by the same
// code that reads a command's `stone[...]` - so every default of vanilla's is a test of it.
TEST(ComponentCodec, StacksInStacksAndTheRestOfTheData) {
    const u32 held = item::patches().live();  // (the recipes keep a few stacks with components)
    // ItemStackTemplate.CODEC: a compound - or the item's name alone. A count of 1 and no
    // components are a field's default: left out.
    EXPECT_EQ(through(comp::kSulfurCubeContent, "\"stone\""), "{id:\"minecraft:stone\"}");
    EXPECT_EQ(through(comp::kSulfurCubeContent, "{id:\"stone\",count:1,components:{}}"), "{id:\"minecraft:stone\"}");
    EXPECT_EQ(through(comp::kSulfurCubeContent, "{id:\"diamond_sword\",count:2b,components:{damage:3,\"!lore\":{}}}"),
              "{components:{\"!minecraft:lore\":{},\"minecraft:damage\":3},count:2,id:\"minecraft:diamond_sword\"}");
    EXPECT_EQ(through(comp::kSulfurCubeContent, "{id:\"air\"}"), "malformed");
    EXPECT_EQ(through(comp::kSulfurCubeContent, "{id:\"stone\",count:100}"), "malformed");
    EXPECT_EQ(through(comp::kSulfurCubeContent, "{id:\"stone\",count:0}"), "malformed");
    EXPECT_EQ(through(comp::kSulfurCubeContent, "{id:\"stone\",components:{damage:-1}}"), "malformed");
    EXPECT_EQ(through(comp::kSulfurCubeContent, "{id:\"stone\",components:{can_break:{predicates:{damage:{}}}}}"), "unsupported");
    EXPECT_EQ(through(comp::kSulfurCubeContent, "{id:\"stone\",components:{creative_slot_lock:{}}}"), "malformed");  // no Codec
    // container: {slot, item}, whatever order they come in; a slot twice is its last.
    EXPECT_EQ(through(comp::kContainer, "[{slot:2,item:{id:\"stone\",count:5}},{slot:0,item:\"dirt\"},{slot:2,item:\"sand\"}]"),
              "[{item:{id:\"minecraft:dirt\"},slot:0},{item:{id:\"minecraft:sand\"},slot:2}]");
    EXPECT_EQ(through(comp::kContainer, "[]"), "[]");
    EXPECT_EQ(through(comp::kContainer, "[{slot:256,item:\"dirt\"}]"), "malformed");
    EXPECT_EQ(through(comp::kContainer, "[{slot:0}]"), "malformed");
    EXPECT_EQ(through(comp::kBundleContents, "[\"stone\",{id:\"shulker_box\",components:{container:[{slot:1,item:\"dirt\"}]}}]"),
              "[{id:\"minecraft:stone\"},{components:{\"minecraft:container\":[{item:{id:\"minecraft:dirt\"},slot:1}]},id:"
              "\"minecraft:shulker_box\"}]");
    EXPECT_EQ(through(comp::kChargedProjectiles, "[{id:\"arrow\"}]"), "[{id:\"minecraft:arrow\"}]");
    EXPECT_EQ(through(comp::kPotDecorations, "{front:\"brick\",back:{id:\"angler_pottery_sherd\"}}"),
              "{back:{id:\"minecraft:angler_pottery_sherd\"},front:{id:\"minecraft:brick\"}}");
    EXPECT_EQ(through(comp::kPotDecorations, "{}"), "{}");
    EXPECT_EQ(through(comp::kBees, "[{entity_data:{id:\"bee\",NoAI:1b},ticks_in_hive:5,min_ticks_in_hive:2400}]"),
              "[{entity_data:{NoAI:1b,id:\"minecraft:bee\"},min_ticks_in_hive:2400,ticks_in_hive:5}]");
    EXPECT_EQ(through(comp::kBees, "[{entity_data:{id:\"bee\"},ticks_in_hive:5}]"), "malformed");
    // One entry of a registry, one constant of an enum: by name.
    EXPECT_EQ(through(comp::kWolfVariant, "\"snowy\""), "\"minecraft:snowy\"");
    EXPECT_EQ(through(comp::kWolfVariant, "\"nope\""), "malformed");
    EXPECT_EQ(through(comp::kVillagerVariant, "\"minecraft:taiga\""), "\"minecraft:taiga\"");
    EXPECT_EQ(through(comp::kRabbitVariant, "\"evil\""), "\"evil\"");
    EXPECT_EQ(through(comp::kRabbitVariant, "\"minecraft:evil\""), "malformed");
    EXPECT_EQ(through(comp::kTropicalFishPattern, "\"stripey\""), "\"stripey\"");
    EXPECT_EQ(through(comp::kHorseVariant, "\"dark_brown\""), "\"dark_brown\"");
    EXPECT_EQ(through(comp::kFoxVariant, "1"), "malformed");
    // The rest.
    EXPECT_EQ(through(comp::kCustomModelData, "{floats:[1.5f,2],flags:[1b,0b,5],strings:[\"a\"],colors:[255]}"),
              "{colors:[255],flags:[1b,0b,1b],floats:[1.5f,2.0f],strings:[\"a\"]}");
    EXPECT_EQ(through(comp::kCustomModelData, "{}"), "{}");
    EXPECT_EQ(through(comp::kCustomModelData, "{floats:[\"a\"]}"), "malformed");
    EXPECT_EQ(through(comp::kTrim, "{material:\"gold\",pattern:\"minecraft:coast\"}"),
              "{material:\"minecraft:gold\",pattern:\"minecraft:coast\"}");
    EXPECT_EQ(through(comp::kTrim, "{material:\"gold\"}"), "malformed");
    EXPECT_EQ(through(comp::kTrim, "{material:{asset_name:\"x\"},pattern:\"coast\"}"), "unsupported");
    EXPECT_EQ(through(comp::kProvidesTrimMaterial, "\"iron\""), "\"minecraft:iron\"");
    EXPECT_EQ(through(comp::kProvidesBannerPatterns, "\"#pattern_item/globe\""), "\"#minecraft:pattern_item/globe\"");
    EXPECT_EQ(through(comp::kProvidesBannerPatterns, "\"#no_such_tag\""), "malformed");
    EXPECT_EQ(through(comp::kProvidesBannerPatterns, "\"globe\""), "\"minecraft:globe\"");
    EXPECT_EQ(through(comp::kProvidesBannerPatterns, "[\"globe\",\"creeper\"]"), "[\"minecraft:globe\",\"minecraft:creeper\"]");
    EXPECT_EQ(through(comp::kProvidesBannerPatterns, "[]"), "[]");
    EXPECT_EQ(through(comp::kLodestoneTracker, "{target:{dimension:\"overworld\",pos:[I;-5,70,1000]},tracked:0b}"),
              "{target:{dimension:\"minecraft:overworld\",pos:[I;-5,70,1000]},tracked:0b}");
    EXPECT_EQ(through(comp::kLodestoneTracker, "{target:{dimension:\"overworld\",pos:[1,-64,-3]}}"),
              "{target:{dimension:\"minecraft:overworld\",pos:[I;1,-64,-3]}}");
    EXPECT_EQ(through(comp::kLodestoneTracker, "{}"), "{}");
    EXPECT_EQ(through(comp::kLodestoneTracker, "{target:{dimension:\"overworld\",pos:[I;1,2]}}"), "malformed");
    EXPECT_EQ(through(comp::kBreakSound, "\"item.shield.break\""), "\"minecraft:item.shield.break\"");
    EXPECT_EQ(through(comp::kBreakSound, "\"no.such.sound\""), "malformed");
    EXPECT_EQ(through(comp::kBreakSound, "{sound_id:\"my:sound\",range:16}"), "{range:16.0f,sound_id:\"my:sound\"}");
    EXPECT_EQ(through(comp::kIntangibleProjectile, "{}"), "{}");
    EXPECT_EQ(through(comp::kRecipes, "[\"stick\",\"my:recipe\"]"), "[\"minecraft:stick\",\"my:recipe\"]");
    EXPECT_EQ(through(comp::kRecipes, "[]"), "[]");
    EXPECT_EQ(through(comp::kContainerLoot, "{loot_table:\"chests/simple_dungeon\",seed:5}"),
              "{loot_table:\"minecraft:chests/simple_dungeon\",seed:5L}");
    EXPECT_EQ(through(comp::kMapDecorations, "{a:{type:\"red_x\",x:1,z:2.5d,rotation:90}}"),
              "{a:{rotation:90.0f,type:\"minecraft:red_x\",x:1.0d,z:2.5d}}");
    EXPECT_EQ(through(comp::kMapDecorations, "{a:{type:\"nope\",x:1,z:2,rotation:0}}"), "malformed");
    EXPECT_EQ(through(comp::kDebugStickState, "{oak_stairs:\"facing\"}"), "{\"minecraft:oak_stairs\":\"facing\"}");
    // profile: a name alone, a whole profile, any part of one; its properties as a list or as a map.
    EXPECT_EQ(through(comp::kProfile, "\"Notch\""), "{name:\"Notch\"}");
    EXPECT_EQ(through(comp::kProfile,
                      "{id:[I;1,2,3,4],name:\"Bob\",properties:[{name:\"textures\",value:\"abc\",signature:\"s\"}],"
                      "texture:\"my:skin\",model:\"slim\"}"),
              "{id:[I;1,2,3,4],model:\"slim\",name:\"Bob\",properties:[{name:\"textures\",signature:\"s\",value:\"abc\"}],"
              "texture:\"my:skin\"}");
    EXPECT_EQ(through(comp::kProfile, "{properties:{textures:[\"a\",\"b\"]},id:[1,2,3,4]}"),
              "{id:[I;1,2,3,4],properties:[{name:\"textures\",value:\"a\"},{name:\"textures\",value:\"b\"}]}");
    EXPECT_EQ(through(comp::kProfile, "{}"), "{}");
    EXPECT_EQ(through(comp::kProfile, "{model:\"wide\",cape:\"cape\"}"), "{cape:\"minecraft:cape\",model:\"wide\"}");
    EXPECT_EQ(through(comp::kProfile, "{name:\"has space\"}"), "malformed");
    EXPECT_EQ(through(comp::kProfile, "\"SeventeenLettersXY\""), "malformed");
    EXPECT_EQ(through(comp::kProfile, "{id:[I;1,2,3]}"), "malformed");
    EXPECT_EQ(through(comp::kProfile, "{model:\"fat\"}"), "malformed");
    // lock: an ItemPredicate - which items, how many, with which components exactly.
    EXPECT_EQ(through(comp::kLock, "{items:\"#logs\",count:{min:1,max:1},components:{damage:3b}}"),
              "{components:{\"minecraft:damage\":3},count:1,items:\"#minecraft:logs\"}");
    EXPECT_EQ(through(comp::kLock, "{items:[\"stone\"],count:{min:2}}"), "{count:{min:2},items:\"minecraft:stone\"}");
    EXPECT_EQ(through(comp::kLock, "{items:[\"stone\",\"dirt\"],count:{}}"), "{items:[\"minecraft:stone\",\"minecraft:dirt\"]}");
    EXPECT_EQ(through(comp::kLock, "{}"), "{}");
    EXPECT_EQ(through(comp::kLock, "{count:{min:5,max:1}}"), "malformed");
    EXPECT_EQ(through(comp::kLock, "{items:\"#no_such_tag\"}"), "malformed");
    EXPECT_EQ(through(comp::kLock, "{components:{damage:-1}}"), "malformed");
    EXPECT_EQ(through(comp::kLock, "{predicates:{damage:{}}}"), "unsupported");
    // enchantable: {value: a positive int} - what an enchanting table asks of an item.
    EXPECT_EQ(through(comp::kEnchantable, "{value:5}"), "{value:5}");
    EXPECT_EQ(through(comp::kEnchantable, "{value:0}"), "malformed");
    EXPECT_EQ(through(comp::kVillagerFood, "{nutrition:4}"), "{nutrition:4}");
    EXPECT_EQ(through(comp::kVillagerFood, "{nutrition:0}"), "malformed");
    EXPECT_EQ(through(comp::kVillagerFood, "{}"), "malformed");
    // How many of the 123 are read (docs/architecture.md says so too).
    {
        base::ByteBuf scratch;
        u32 read = 0;
        for (u32 type = 0; type < comp::kCount; ++type) read += item::check_value(type, {}, scratch) != Verdict::kUnsupported;
        EXPECT_EQ(read, 123u);
    }
    // The three that only travel are no part of a tag.
    EXPECT_FALSE(item::has_codec(comp::kCreativeSlotLock) || item::has_codec(comp::kAdditionalTradeCost) ||
                 item::has_codec(comp::kMapPostProcessing));
    EXPECT_EQ(through(comp::kAdditionalTradeCost, "5"), "malformed");
    EXPECT_EQ(item::patches().live(), held);
}

namespace {

// What `value` (SNBT) is as the component `type`, as a stack holds it; and that read once more as a client's bytes.
Verdict stored(u32 type, std::string_view snbt, Bytes& wire) {
    base::ByteBuf tag, out;
    nbt::SnbtError why;
    EXPECT_TRUE(nbt::read_snbt_fully(snbt, tag, why)) << why.key;
    nbt::Doc doc;
    EXPECT_EQ(doc.parse({tag.data, tag.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
    const Verdict v = item::value_from_nbt(type, doc.root(), out);
    wire.assign(out.data, out.data + (v == Verdict::kOk ? out.len : 0));
    return v;
}
// `inner` in so many locks, each the one component that the lock around it asks for.
std::string locks(u32 depth, std::string inner) {
    for (u32 k = 0; k < depth; ++k) inner = "{components:{lock:" + inner + "}}";
    return inner;
}
// ...in so many boxes, as what the outermost holds: stacks in stacks, whose patches lie in one another.
std::string boxes(u32 depth, std::string inner) {
    for (u32 k = 0; k < depth; ++k) inner = "[{slot:0,item:{id:shulker_box,components:{container:" + inner + "}}}]";
    return inner;
}
// ...in so many names, each that of the item the text around it shows.
std::string names(u32 depth, std::string inner) {
    for (u32 k = 0; k < depth; ++k)
        inner = "{text:a,hover_event:{action:show_item,id:stone,components:{custom_name:" + inner + "}}}";
    return inner;
}

}  // namespace

// A value that holds values was read, and what came of it read again, at every level: what lies in seven others two to the
// seventh times - and a map's marks each looked for among all of them.
TEST(ComponentCodec, WhatLiesDeepIsReadOnce) {
    constexpr u32 kMarks = 3000;  // (some four thousand fit the two mebibytes a client's tag may weigh)
    std::string marks = "{";
    for (u32 k = 0; k < kMarks; ++k)
        marks += "m" + std::to_string(k) + ":{type:red_x,x:1,z:" + std::to_string(k) + ",rotation:90},";
    marks.back() = '}';
    Bytes wire, again;
    ASSERT_EQ(stored(comp::kLock, locks(6, "{components:{map_decorations:" + marks + "}}"), wire), Verdict::kOk);
    // Six locks down is the seventh, and in it the marks, as their codec writes them.
    nbt::Doc doc;
    ASSERT_EQ(doc.parse(wire), nbt::Error::kNone);
    nbt::Tag at = doc.root();
    for (u32 k = 0; k < 6; ++k) at = at.get("components").get("minecraft:lock");
    at = at.get("components").get("minecraft:map_decorations");
    ASSERT_EQ(at.size(), kMarks);
    EXPECT_EQ(at.get("m2999").get("type").str(), "minecraft:red_x");
    EXPECT_EQ(at.get("m2999").get("z").as_int(), 2999);
    // A client that sends it as it is held is answered the same bytes.
    EXPECT_EQ(read_value(comp::kLock, wire, &again), Verdict::kOk);
    EXPECT_EQ(again, wire);

    // How deep is a limit of this server's, and one for both forms: what a client may send comes back from a file.
    EXPECT_EQ(stored(comp::kLock, locks(8, "{}"), wire), Verdict::kUnsupported);
    ASSERT_EQ(stored(comp::kLock, locks(7, "{count:2}"), wire), Verdict::kOk);  // eight, one in another
    // {components:{"minecraft:lock":<it>}}, by hand: one more
    const Bytes ninth =
        n::root(10, n::compound({n::c("components", {n::entry(10, "minecraft:lock", {wire.begin() + 1, wire.end()})})}));
    EXPECT_EQ(read_value(comp::kLock, wire, &again), Verdict::kOk);
    EXPECT_EQ(read_value(comp::kLock, ninth), Verdict::kUnsupported);

    // Stacks in stacks: a patch in so many others is read, one in one more is not - a lock between them or none.
    constexpr u32 kDeep = item::kMaxPatchDepth;
    const std::string bottom = "[{slot:0,item:{id:stone,components:{damage:1}}}]";
    ASSERT_EQ(stored(comp::kContainer, boxes(kDeep - 1, bottom), wire), Verdict::kOk);
    EXPECT_EQ(read_value(comp::kContainer, wire, &again), Verdict::kOk);
    EXPECT_EQ(again, wire);
    EXPECT_EQ(stored(comp::kContainer, boxes(kDeep, bottom), wire), Verdict::kUnsupported);
    const auto locked = [&](u32 above, u32 below) {
        return boxes(above, "[{slot:0,item:{id:chest,components:{lock:{components:{container:" + boxes(below, bottom) + "}}}}}]");
    };
    ASSERT_EQ(stored(comp::kContainer, locked(kDeep / 2 - 1, kDeep / 2 - 1), wire), Verdict::kOk);
    EXPECT_EQ(read_value(comp::kContainer, wire, &again), Verdict::kOk);
    EXPECT_EQ(again, wire);
    EXPECT_EQ(stored(comp::kContainer, locked(kDeep / 2, kDeep / 2 - 1), wire), Verdict::kUnsupported);
    EXPECT_EQ(stored(comp::kContainer, locked(kDeep / 2 - 1, kDeep / 2), wire), Verdict::kUnsupported);

    // An item in a text, whose name is a text that shows an item: twelve texts (text/component.cpp: kMaxLevels).
    ASSERT_EQ(stored(comp::kCustomName, names(11, "b"), wire), Verdict::kOk);
    EXPECT_EQ(read_value(comp::kCustomName, wire, &again), Verdict::kOk);
    EXPECT_EQ(again, wire);
    EXPECT_EQ(stored(comp::kCustomName, names(12, "b"), wire), Verdict::kUnsupported);
}

// A map in a tag that names one thing twenty thousand times, or as many things once: each name was looked for among all of them.
TEST(ComponentCodec, MapsOfManyNames) {
    constexpr u32 kMany = 100000;
    const auto repeated = [](const Bytes& each, const Bytes& last) {
        Bytes out;
        out.reserve(each.size() * kMany + last.size() + 2);
        out.push_back(10);
        for (u32 k = 0; k < kMany; ++k) out.insert(out.end(), each.begin(), each.end());
        out.insert(out.end(), last.begin(), last.end());
        out.push_back(0);
        return out;
    };
    const auto text = [](u32 type, const Bytes& tag) -> std::string {
        nbt::Doc doc;
        EXPECT_EQ(doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
        base::ByteBuf wire, back;
        if (item::value_from_nbt(type, doc.root(), wire) != Verdict::kOk) return "refused";
        nbt::Writer w(back);
        w.root(nbt::kCompound);
        item::value_to_nbt(type, {wire.data, wire.len}, w, "v");
        w.end_compound();
        EXPECT_EQ(doc.parse({back.data, back.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
        std::string out;
        nbt::print_snbt(doc.root().get("v"), out);
        return out;
    };
    // The last of a name is what a map holds: what the others say, right or wrong, is not looked at.
    EXPECT_EQ(text(comp::kDebugStickState, repeated(n::i("oak_stairs", 5), n::s("oak_stairs", "facing"))),
              "{\"minecraft:oak_stairs\":\"facing\"}");
    EXPECT_EQ(text(comp::kMapDecorations,
                   repeated(n::i("a", 5), n::c("a", {n::s("type", "red_x"), n::i("x", 1), n::i("z", 2), n::i("rotation", 90)}))),
              "{a:{rotation:90.0f,type:\"minecraft:red_x\",x:1.0d,z:2.0d}}");
    // A patch, as a command's tag has it and as a saved one, in which what is no component is passed over.
    const auto patch = [](const Bytes& tag, bool partial) -> std::string {
        nbt::Doc doc;
        EXPECT_EQ(doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
        PatchId id = 0;
        if (item::patch_from_nbt(doc.root(), id, partial) != Verdict::kOk) return "refused";
        if (!id) return "none";
        std::string out;
        for (const item::Patches::Entry& e : item::patches().entries(id))
            out += std::string(item::component_name(e.type)) + "=" + std::to_string(item::patches().wire(id)[e.off]) + " ";
        item::patches().release(id);
        return out;
    };
    const u32 held = item::patches().live();
    EXPECT_EQ(patch(repeated(n::i("damage", 5), n::i("damage", 7)), false), "minecraft:damage=7 ");
    EXPECT_EQ(patch(repeated(n::i("nothing", 5), n::i("damage", 7)), false), "refused");
    EXPECT_EQ(patch(repeated(n::i("nothing", 5), n::i("damage", 7)), true), "minecraft:damage=7 ");
    EXPECT_EQ(item::patches().live(), held);
}

// Registry.get(TagKey), of the tags in the packet every client is sent: fifty-eight kilobytes, and a stack may name hundreds.
TEST(ComponentCodec, TagsAreFoundByName) {
    EXPECT_TRUE(item::registry_has_tag("minecraft:item", "minecraft:logs"));
    EXPECT_TRUE(item::registry_has_tag("minecraft:banner_pattern", "minecraft:pattern_item/globe"));
    EXPECT_FALSE(item::registry_has_tag("minecraft:item", "minecraft:pattern_item/globe"));  // another registry's
    EXPECT_FALSE(item::registry_has_tag("minecraft:item", "minecraft:no_such_tag"));
    EXPECT_FALSE(item::registry_has_tag("minecraft:no_such_registry", "minecraft:logs"));
    EXPECT_FALSE(item::registry_has_tag("", ""));
    u32 found = 0;
    for (u32 k = 0; k < 500000; ++k) found += item::registry_has_tag("minecraft:item", "minecraft:logs");
    EXPECT_EQ(found, 500000u);
}

TEST(ComponentCodec, WhatAFailedDecodeLeavesAndStacksOutOfTemplates) {
    const u32 held = item::patches().live();
    const auto read = [](std::string_view snbt, bool partial, ItemStack& out) {
        base::ByteBuf tag;
        nbt::SnbtError why;
        EXPECT_TRUE(nbt::read_snbt_fully(snbt, tag, why)) << snbt;
        nbt::Doc doc;
        EXPECT_EQ(doc.parse({tag.data, tag.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
        return item::stack_from_nbt(doc.root(), out, partial);
    };
    // A saved tag is read by a ValueInput, which goes on with what a failed decode left: an
    // optional field that is wrong is its default, an entry of a map that is wrong is not there.
    // A command's tag is read in full or not at all.
    ItemStack s;
    EXPECT_EQ(read("{id:\"apple\",count:100}", false, s), Verdict::kMalformed);
    ASSERT_EQ(read("{id:\"apple\",count:100}", true, s), Verdict::kOk);
    EXPECT_EQ(s.count(), 1u);
    ASSERT_EQ(read("{id:\"apple\",count:\"x\",components:5}", true, s), Verdict::kOk);
    EXPECT_TRUE(s.count() == 1 && !s.has_patch());
    EXPECT_EQ(read("{id:\"diamond_sword\",components:{damage:-1,nope:1,rarity:\"epic\"}}", false, s), Verdict::kMalformed);
    ASSERT_EQ(read("{id:\"diamond_sword\",components:{damage:-1,nope:1,rarity:\"epic\",creative_slot_lock:{}}}", true, s),
              Verdict::kOk);
    ASSERT_TRUE(s.has_patch());
    ASSERT_EQ(item::patches().entries(s.patch()).size(), 1u);
    EXPECT_EQ(item::patches().entries(s.patch())[0].type, comp::kRarity);
    EXPECT_EQ(read("{id:\"nope\"}", true, s), Verdict::kMalformed);  // a required field: nothing is left
    EXPECT_EQ(read("{id:\"apple\",components:{can_break:{predicates:{damage:{}}}}}", true, s),
              Verdict::kUnsupported);  // not read is not "wrong"

    // ItemStackTemplate.create: the stacks a container holds, as stacks.
    ASSERT_EQ(read("{id:\"shulker_box\",components:{container:[{slot:0,item:{id:\"stone\",count:5}},"
                   "{slot:3,item:{id:\"diamond_sword\",components:{damage:7,max_stack_size:1,\"!lore\":{}}}},"
                   "{slot:5,item:{id:\"diamond_sword\",count:2}}]}}",
                   false, s),
              Verdict::kOk);
    std::vector<item::Contained> inside;
    item::contained(comp::kContainer, item::effective(s, comp::kContainer).value, inside);
    ASSERT_EQ(inside.size(), 3u);
    EXPECT_EQ(inside[1].slot, 3u);
    const ItemStack stones = item::stack_of(inside[0]), sword = item::stack_of(inside[1]);
    EXPECT_TRUE(stones.item() == it::kStone && stones.count() == 5 && !stones.has_patch());
    ASSERT_TRUE(sword.item() == it::kDiamondSword && sword.has_patch());
    // (What a patch says that the item says anyway is no part of the stack's: max_stack_size=1, of a sword.)
    ASSERT_EQ(item::patches().entries(sword.patch()).size(), 2u);
    EXPECT_EQ(item::patches().entries(sword.patch())[0].type, comp::kDamage);
    EXPECT_TRUE(item::patches().entries(sword.patch())[1].removed);
    EXPECT_TRUE(item::stack_of(inside[2]).empty());  // two swords are more than a stack of them: validateStrict, no stack
    EXPECT_EQ(item::find_nested(inside[1].patch, comp::kDamage).value.size(), 1u);
    EXPECT_EQ(item::find_nested(inside[1].patch, comp::kLore).state, item::Patches::State::kRemoved);
    EXPECT_EQ(item::find_nested(inside[0].patch, comp::kDamage).state, item::Patches::State::kInherit);
    s = {};
    EXPECT_EQ(item::patches().live(), held + 1);  // the sword's
}

// ItemStack.validateStrict: what a line, a pack, a container may not make a stack of - in vanilla's words.
TEST(ComponentCodec, WhatNoStackMayBe) {
    const auto why = [](const char* snbt) {
        std::string said;
        const bool valid = item::valid_stack(stack_bytes::stack(snbt), &said);
        EXPECT_EQ(valid, said.empty()) << snbt;
        return said;
    };
    for (const char* good :
         {"{id:stone,count:64}", "{id:iron_sword}", "{id:iron_sword,components:{damage:249}}", "{id:stone,components:{damage:9}}",
          "{id:iron_sword,components:{damage:250,unbreakable:{}}}", "{id:iron_sword,components:{damage:250,\"!max_damage\":{}}}"})
        EXPECT_EQ(why(good), "") << good;
    EXPECT_EQ(why("{id:iron_sword,count:2}"), "Item stack with stack size of 2 was larger than maximum: 1");
    EXPECT_EQ(why("{id:iron_sword,components:{max_stack_size:2}}"), "Item cannot be both damageable and stackable");
    // One that is worn down to its end is broken, and there is none (26.4).
    EXPECT_EQ(why("{id:iron_sword,components:{damage:250}}"), "Item stack damage 250 was equal to or greater than maximum: 250");
    EXPECT_EQ(why("{id:iron_sword,components:{damage:7,max_damage:5}}"),
              "Item stack damage 5 was equal to or greater than maximum: 5");
    EXPECT_EQ(why("{id:bundle,components:{bundle_contents:[{id:stone,count:65}]}}"),
              "Item stack with count of 65 was larger than maximum: 64");
}

// JukeboxSong.fromStack: a disc's own jukebox_playable names its song - by its id in the registry a client is
// sent, sorted by name - and the generated table has how long it is and what a comparator reads of it
// (data/minecraft/jukebox_song/11.json: 71 seconds, 11).
TEST(ComponentCodec, ADiscHasItsSong) {
    item::Song song;
    ASSERT_TRUE(item::song_of(item::ItemStack(it::kMusicDisc11, 1), song));
    EXPECT_EQ(song.id, proto::reg::jukebox_song::k11);
    EXPECT_EQ(song.ticks, 1420u);
    EXPECT_EQ(song.comparator, 11u);
    EXPECT_FALSE(song.finished(1439));  // (twenty ticks past its end)
    EXPECT_TRUE(song.finished(1440));
    ASSERT_TRUE(item::song_of(item::ItemStack(it::kMusicDiscPigstep, 1), song));
    EXPECT_EQ(song.id, proto::reg::jukebox_song::kPigstep);
    EXPECT_EQ(song.comparator, 13u);
    EXPECT_FALSE(item::song_of(item::ItemStack(it::kStone, 1), song));
    EXPECT_FALSE(item::song_of(item::ItemStack(), song));
    EXPECT_TRUE(item::is_bookshelf_book(it::kEnchantedBook) && item::is_bookshelf_book(it::kWrittenBook));
    EXPECT_FALSE(item::is_bookshelf_book(it::kPaper));
    EXPECT_TRUE(item::douses_campfires(it::kWoodenShovel) && !item::douses_campfires(it::kWoodenHoe));
}

TEST(ComponentCodec, DefaultsAndWhatAPatchNeedNotSay) {
    const u32 held = item::patches().live();
    EXPECT_EQ(item::unread_defaults(), 0u);  // every default of a component that is read here is read
    const item::Default size = item::default_of(it::kStone, comp::kMaxStackSize);
    ASSERT_TRUE(size.has && size.read);
    EXPECT_EQ(Bytes(size.value.begin(), size.value.end()), vi(64));
    const item::Default transformer = item::default_of(it::kDiamondAxe, comp::kBlockTransformer);
    EXPECT_TRUE(transformer.has && transformer.read);
    EXPECT_FALSE(item::default_of(it::kStone, comp::kDamage).has);

    const auto stack = [](std::string_view snbt) {
        base::ByteBuf tag;
        nbt::SnbtError why;
        EXPECT_TRUE(nbt::read_snbt_fully(snbt, tag, why)) << snbt;
        nbt::Doc doc;
        EXPECT_EQ(doc.parse({tag.data, tag.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
        ItemStack s;
        EXPECT_EQ(item::stack_from_nbt(doc.root(), s), Verdict::kOk) << snbt;
        return s;
    };
    // PatchedDataComponentMap: what the item says anyway is no part of a patch, nor is taking
    // away what it does not have.
    EXPECT_EQ(stack("{id:\"stone\",components:{max_stack_size:64,lore:[],rarity:\"common\"}}").patch(), 0u);
    EXPECT_EQ(stack("{id:\"stone\",components:{\"!damage\":{}}}").patch(), 0u);
    EXPECT_NE(stack("{id:\"stone\",components:{max_stack_size:16}}").patch(), 0u);
    EXPECT_NE(stack("{id:\"stone\",components:{\"!lore\":{}}}").patch(), 0u);
    EXPECT_NE(stack("{id:\"diamond_sword\",components:{\"!tool\":{}}}").patch(), 0u);
    {
        const ItemStack worn = stack("{id:\"diamond_sword\",components:{damage:0,max_damage:1561,unbreakable:{}}}");
        ASSERT_NE(worn.patch(), 0u);
        ASSERT_EQ(item::patches().entries(worn.patch()).size(), 1u);  // the two it has anyway are gone
        EXPECT_EQ(item::patches().entries(worn.patch())[0].type, comp::kUnbreakable);
        EXPECT_EQ(item::effective(worn, comp::kMaxDamage).value.size(), vi(1561).size());
    }
    // A stack a client sends is held against its item the same way.
    {
        const Bytes sent =
            vi(1) + vi(it::kStone) + untrusted_patch({{comp::kMaxStackSize, vi(64)}, {comp::kRarity, vi(0)}}, {comp::kDamage});
        proto::Reader r(sent.data(), sent.size());
        ItemStack s;
        ASSERT_EQ(item::read_untrusted(r, s), Verdict::kOk);
        EXPECT_EQ(s.patch(), 0u);
    }

    // The items that name themselves by what they hold.
    EXPECT_EQ(item::computed_name_key(stack("{id:\"potion\"}")), "item.minecraft.potion.effect.empty");
    EXPECT_EQ(item::computed_name_key(stack("{id:\"potion\",components:{potion_contents:\"long_swiftness\"}}")),
              "item.minecraft.potion.effect.swiftness");
    EXPECT_EQ(item::computed_name_key(stack("{id:\"tipped_arrow\",components:{potion_contents:{potion:\"strong_healing\"}}}")),
              "item.minecraft.tipped_arrow.effect.healing");
    EXPECT_EQ(item::computed_name_key(stack("{id:\"splash_potion\",components:{potion_contents:{custom_effects:[{id:\"speed\","
                                            "hidden_effect:{duration:5}}],custom_name:\"x\"}}}")),
              "item.minecraft.splash_potion.effect.x");
    EXPECT_EQ(item::computed_name_key(stack("{id:\"shield\",components:{base_color:\"red\"}}")), "item.minecraft.shield.red");
    EXPECT_EQ(item::computed_name_key(stack("{id:\"shield\"}")), "");
    EXPECT_EQ(item::computed_name_key(stack("{id:\"stone\"}")), "");
    EXPECT_EQ(item::computed_name_key(stack("{id:\"compass\"}")), "");
    EXPECT_EQ(item::computed_name_key(stack("{id:\"compass\",components:{lodestone_tracker:{}}}")),
              "item.minecraft.lodestone_compass");
    std::string whose;
    EXPECT_EQ(item::computed_name_key(stack("{id:\"player_head\",components:{profile:\"Notch\"}}"), &whose),
              "block.minecraft.player_head.named");
    EXPECT_EQ(whose, "Notch");
    EXPECT_EQ(item::computed_name_key(stack("{id:\"player_head\",components:{profile:{id:[I;1,2,3,4]}}}")), "");
    EXPECT_EQ(item::computed_name_key(stack("{id:\"player_head\"}")), "");
    EXPECT_EQ(item::book_title(stack("{id:\"written_book\",components:{written_book_content:{title:\"T\",author:\"A\"}}}")), "T");
    EXPECT_EQ(item::book_title(stack("{id:\"written_book\",components:{written_book_content:{title:\"  \",author:\"A\"}}}")), "");
    EXPECT_EQ(item::patches().live(), held);
}

// ---------------------------------------------------------------------------- HashOps
//
// The numbers are what Guava's Hashing.crc32c() answered when it was fed, by hand, what HashOps
// feeds it (jshell over the guava jar alone): the tags are written out here byte by byte.

namespace {

u32 hash_of(u8 type, const Bytes& payload) {
    const Bytes tag = Bytes{type} + payload;
    return item::hash_tag(tag);
}
// What HashOps makes of the component that `snbt` is read as.
u32 component_hash(u32 type, std::string_view snbt) {
    base::ByteBuf tag, wire;
    nbt::SnbtError why;
    EXPECT_TRUE(nbt::read_snbt_fully(snbt, tag, why)) << snbt;
    nbt::Doc doc;
    EXPECT_EQ(doc.parse({tag.data, tag.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
    EXPECT_EQ(item::value_from_nbt(type, doc.root(), wire), Verdict::kOk) << snbt;
    u32 hash = 0;
    EXPECT_TRUE(item::value_hash(type, {wire.data, wire.len}, hash));
    return hash;
}

}  // namespace

TEST(ComponentHash, TagsAsHashOpsHashesThem) {
    EXPECT_EQ(hash_of(3, be32(5)), 0x2672e6efu);                         // createInt: 8, the int lowest byte first
    EXPECT_EQ(hash_of(2, {1, 2}), 0xc1ba74feu);                          // createShort(258)
    EXPECT_EQ(hash_of(4, {1, 2, 3, 4, 5, 6, 7, 8}), 0x5d79fceau);        // createLong
    EXPECT_EQ(hash_of(5, f32(1.5f)), 0x9a13eb94u);                       // createFloat
    EXPECT_EQ(hash_of(6, {0x3f, 0xf8, 0, 0, 0, 0, 0, 0}), 0xad470e4eu);  // createDouble(1.5)
    EXPECT_EQ(hash_of(1, {1}), 0xc336cec2u);                             // a byte of a Codec is a boolean
    EXPECT_EQ(hash_of(1, {0}), 0x315d4dc1u);
    EXPECT_EQ(hash_of(8, n::str("h\xc3\xa9")), 0x300f0ef3u);  // createString: two UTF-16 units
    // U+1F600 and U+0000 in modified UTF-8: two surrogates of three bytes, and c0 80.
    EXPECT_EQ(hash_of(8, n::str(std::string_view("\xed\xa0\xbd\xed\xb8\x80\xc0\x80", 8))), 0xb66bee7cu);
    EXPECT_EQ(hash_of(9, n::list(3, {be32(1), be32(2)})), 0xae1b0624u);  // createList: the elements' hashes
    EXPECT_EQ(hash_of(9, n::list(0, {})), 0x8a1a0212u);
    EXPECT_EQ(hash_of(11, be32(2) + be32(1) + be32(0xfffffffeu)), 0xfaff5235u);  // createIntList
    EXPECT_EQ(hash_of(10, n::compound({})), 0xc574b4c8u);
    // A map is hashed in the order of its entries' hashes, whatever order it was written in.
    EXPECT_EQ(hash_of(10, n::compound({n::b("a", 1), n::i("bb", 7)})), 0xe1bf80c5u);
    EXPECT_EQ(hash_of(10, n::compound({n::i("bb", 7), n::b("a", 1)})), 0xe1bf80c5u);
    EXPECT_EQ(hash_of(10, n::compound({n::i("k5", 5), n::i("k1", 1), n::i("k4", 4), n::i("k2", 2), n::i("k3", 3)})), 0xa228f256u);
    // ["a", {text: "b", bold: true}] as a list travels: the string in a wrapper, which is no part of it.
    EXPECT_EQ(hash_of(9, n::list(10, {n::compound({n::s("", "a")}), n::compound({n::s("text", "b"), n::b("bold", 1)})})),
              0xe50417e1u);
}

// In a list {"": x} stands for x, and {"": x, more} for itself. What is in the second was hashed as x, and hashed again with the
// rest: a list that holds such a compound, whose x is a list that does, two to the power of how deep they go. (The numbers:
// mcproto.py's hash_ops.)
TEST(ComponentHash, WhatLooksLikeAWrapperIsHashedOnce) {
    const auto nested = [](u32 depth) {  // [{"": [{"": ... 7, x: 1}], x: 1}]
        Bytes v = be32(7);
        for (u32 k = 0; k < depth; ++k) v = n::list(10, {n::compound({n::entry(k ? 9 : 3, "", v), n::i("x", 1)})});
        return v;
    };
    EXPECT_EQ(hash_of(9, n::list(10, {n::compound({n::i("", 7)}), n::compound({n::i("", 7), n::i("x", 1)})})), 0xde17f722u);
    EXPECT_EQ(hash_of(9, nested(1)), 0x0f2a8888u);
    EXPECT_EQ(hash_of(9, nested(2)), 0xaeccb134u);
    EXPECT_EQ(hash_of(9, nested(200)), 0x53edbfecu);
    // As a click has it asked for: the custom data of a stack a client gave itself, of a kilobyte.
    const ItemStack stack = with_patch(
        it::kStone, 1, untrusted_patch({{comp::kCustomData, n::root(10, n::compound({n::entry(9, "l", nested(200))}))}}));
    const Bytes claimed = vi(1) + vi(comp::kCustomData) + be32(5) + vi(0);
    u32 differs = item::kNoComponent;
    EXPECT_FALSE(item::matches_hashed(stack, claimed, &differs));
    EXPECT_EQ(differs, static_cast<u32>(comp::kCustomData));
}

TEST(ComponentHash, ComponentsAsTheirCodecsEncodeThem) {
    EXPECT_EQ(component_hash(comp::kDamage, "3"), 0xe237f49du);
    EXPECT_EQ(component_hash(comp::kEnchantments, "{sharpness:5}"), 0x66a963efu);  // {"minecraft:sharpness": 5}
    EXPECT_EQ(component_hash(comp::kUnbreakable, "{}"), 0xc574b4c8u);
    EXPECT_EQ(component_hash(comp::kEnchantmentGlintOverride, "true"), 0xc336cec2u);
    // ExtraCodecs.UNSIGNED_BYTE: a byte that is one, where every other byte of a Codec is a boolean.
    EXPECT_EQ(component_hash(comp::kFireworks, "{flight_duration:2}"), 0x822950d0u);
    // Codec.PASSTHROUGH: the tag type for type - {a: 1b} keeps its byte, the list its two kinds.
    EXPECT_EQ(component_hash(comp::kCustomData, "{a:1b,l:[1,\"x\"]}"), 0x9b575913u);
    // Lines of two kinds: no wrapper is hashed.
    EXPECT_EQ(component_hash(comp::kLore, "[\"a\",{text:\"b\",bold:true}]"), 0xe50417e1u);
}

// A text is hashed as its Codec encodes it, whose bytes are booleans - but for what a click hands on, which is a tag type for
// type (ExtraCodecs.NBT, CompoundTag.CODEC: NbtOps.convertTo, "outOps.createByte(value)"). The numbers: mcproto.py's hash_ops,
// which has a boolean and a byte for two things.
TEST(ComponentHash, WhatAClickHandsOnKeepsItsBytes) {
    EXPECT_EQ(component_hash(comp::kCustomName, "{text:x,click_event:{action:custom,id:a,payload:{a:2b}}}"), 0xeb7ca5b9u);
    EXPECT_NE(component_hash(comp::kCustomName, "{text:x,click_event:{action:custom,id:a,payload:{a:1b}}}"), 0xeb7ca5b9u);
    EXPECT_EQ(component_hash(comp::kCustomName, "{text:x,bold:1b,click_event:{action:custom,id:a,payload:1b}}"), 0x4ecfe626u);
    EXPECT_EQ(component_hash(comp::kCustomName, "{text:x,click_event:{action:custom,id:a,payload:[1b,s,{b:0b}]}}"), 0xb7792b59u);
    EXPECT_EQ(
        component_hash(comp::kCustomName,
                       "{text:x,click_event:{action:show_dialog,dialog:{type:notice,title:T,pause:0b,action:{label:G,action:{"
                       "type:\"dynamic/custom\",id:a,additions:{a:1b}}}}}}"),
        0x7dea33cau);
}

TEST(ComponentHash, AHashedPatchNamesAStacksPatch) {
    const u32 held = item::patches().live();
    {
        base::ByteBuf tag;
        nbt::SnbtError why;
        ASSERT_TRUE(nbt::read_snbt_fully("{id:\"diamond_sword\",components:{damage:3,enchantments:{sharpness:5},\"!lore\":{}}}",
                                         tag, why));
        nbt::Doc doc;
        ASSERT_EQ(doc.parse({tag.data, tag.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
        ItemStack sword;
        ASSERT_EQ(item::stack_from_nbt(doc.root(), sword, true), Verdict::kOk);
        const auto hashed = [](std::initializer_list<std::pair<u32, u32>> added, std::initializer_list<u32> removed) {
            Bytes out = vi(static_cast<u32>(added.size()));
            for (const auto& [type, hash] : added) out = out + vi(type) + be32(hash);
            out = out + vi(static_cast<u32>(removed.size()));
            for (const u32 type : removed) out = out + vi(type);
            return out;
        };
        const std::span<const item::Patches::Entry> entries = item::patches().entries(sword.patch());
        const bool lore_removed = entries.size() == 3;  // (a sword has no lore of its own: the removal may be dropped)
        const std::initializer_list<u32> gone = {comp::kLore}, none = {};
        const auto& removed = lore_removed ? gone : none;
        u32 differs = item::kNoComponent;
        EXPECT_TRUE(item::matches_hashed(sword, hashed({{comp::kDamage, 0xe237f49d}, {comp::kEnchantments, 0x66a963ef}}, removed),
                                         &differs));
        EXPECT_TRUE(item::matches_hashed(
            sword, hashed({{comp::kEnchantments, 0x66a963ef}, {comp::kDamage, 0xe237f49d}}, removed)));  // (asked again: kept)
        EXPECT_EQ(differs, item::kNoComponent);
        EXPECT_FALSE(item::matches_hashed(
            sword, hashed({{comp::kDamage, 0xe237f49e}, {comp::kEnchantments, 0x66a963ef}}, removed), &differs));
        EXPECT_EQ(differs, static_cast<u32>(comp::kDamage));
        differs = item::kNoComponent;
        EXPECT_FALSE(item::matches_hashed(sword, hashed({{comp::kDamage, 0xe237f49d}}, removed), &differs));  // one too few
        EXPECT_FALSE(item::matches_hashed(
            sword, hashed({{comp::kDamage, 0xe237f49d}, {comp::kEnchantments, 0x66a963ef}, {comp::kRepairCost, 1}}, removed),
            &differs));
        EXPECT_FALSE(item::matches_hashed(
            sword, hashed({{comp::kDamage, 0xe237f49d}, {comp::kEnchantments, 0x66a963ef}}, {comp::kRarity}), &differs));
        EXPECT_FALSE(item::matches_hashed(sword, hashed({}, {}), &differs));
        EXPECT_EQ(differs, item::kNoComponent);  // not a hash that differed: the types did
        const Bytes cut = {2, static_cast<u8>(comp::kDamage)};
        EXPECT_FALSE(item::matches_hashed(sword, cut));
        // A stack without a patch is named by an empty one only.
        const ItemStack plain(it::kStone, 3);
        EXPECT_TRUE(item::matches_hashed(plain, hashed({}, {})));
        EXPECT_FALSE(item::matches_hashed(plain, hashed({{comp::kDamage, 0xe237f49d}}, {})));
        EXPECT_FALSE(item::matches_hashed(plain, hashed({}, {comp::kLore})));
    }
    EXPECT_EQ(item::patches().live(), held);
}
