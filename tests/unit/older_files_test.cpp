// SPDX-License-Identifier: GPL-3.0-or-later
// Files of ours that 26.3 wrote, read by this version (docs/conventions/what-is-kept-on-disk.md, "Files of an older version"):
// stacks, a chunk, a player's file, each put together by hand with the numbers and the forms of 26.3 - out of its reports, no
// word of which is this version's.
#include <gtest/gtest.h>

#include <bit>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "entity/attributes.hpp"
#include "item/codec.hpp"
#include "item/components.hpp"
#include "item/stack.hpp"
#include "nbt/nbt.hpp"
#include "nbt/snbt.hpp"
#include "older_bytes.hpp"
#include "proto/registries.hpp"
#include "server/save/persist.hpp"
#include "server/save/player_data.hpp"
#include "world/chunk_io.hpp"
#include "world/generator.hpp"
#include "world/ticks.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace {

namespace older = world::older;
namespace comp = proto::gen::component;
namespace it = proto::gen::item;
namespace snd = proto::gen::sound;
namespace blk = proto::gen::block;
namespace reg = proto::reg;
using item::ItemStack;
using item::Verdict;

using Bytes = std::vector<u8>;
Bytes operator+(Bytes a, const Bytes& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}
Bytes vi(u32 v) {
    u8 buf[8];
    return {buf, proto::put_varint(buf, v)};
}
Bytes be16(u32 v) { return {static_cast<u8>(v >> 8), static_cast<u8>(v)}; }
Bytes be32(u32 v) { return be16(v >> 16) + be16(v); }
Bytes f32(float v) { return be32(std::bit_cast<u32>(v)); }
Bytes f64(double v) {
    const u64 bits = std::bit_cast<u64>(v);
    return be32(static_cast<u32>(bits >> 32)) + be32(static_cast<u32>(bits));
}
Bytes le16(u32 v) { return {static_cast<u8>(v), static_cast<u8>(v >> 8)}; }
Bytes le32(u32 v) { return le16(v) + le16(v >> 16); }
Bytes str(std::string_view s) { return vi(static_cast<u32>(s.size())) + Bytes(s.begin(), s.end()); }
Bytes tag(std::string_view snbt) {  // in the network form
    base::ByteBuf out;
    nbt::SnbtError err;
    EXPECT_TRUE(nbt::read_snbt_fully(snbt, out, err)) << snbt;
    return {out.data, out.data + out.len};
}

const older::Numbers* of_26_3() {
    const older::Numbers* old = nullptr;
    EXPECT_TRUE(older::numbers_unsaid(old));
    return old;
}

// 26.3's numbers, from its reports.
namespace was {
constexpr u32 kApple = 1007, kDiamondSword = 1050, kLeatherHelmet = 1068, kBundle = 1153, kPotion = 1271, kDiscCat = 1461,
              kChest = 404, kItems = 1658;
constexpr u32 kDamage = 3, kCustomName = 6, kEnchantments = 13, kTooltipDisplay = 18, kConsumable = 24, kEquippable = 32,
              kStoredEnchantments = 45, kBundleContents = 52, kPotionContents = 53, kEntityData = 60, kJukeboxPlayable = 66,
              kBreakSound = 83, kComponents = 122;
constexpr u32 kEquipLeather = 73, kGenericEat = 702, kShearsSnip = 1447, kIntentionallyEmpty = 1119, kShieldBreak = 1460,
              kSounds = 1991;
constexpr u32 kZombie = 154, kEntityTypes = 161;
}  // namespace was

// ItemStack.OPTIONAL_UNTRUSTED_STREAM_CODEC, as a stack stands in a file.
struct Value {
    u32 type;
    Bytes bytes;
};
Bytes stack(u32 item, const std::vector<Value>& values, const std::vector<u32>& removed = {}) {
    Bytes out = vi(1) + vi(item) + vi(static_cast<u32>(values.size())) + vi(static_cast<u32>(removed.size()));
    for (const Value& v : values) out = out + vi(v.type) + vi(static_cast<u32>(v.bytes.size())) + v.bytes;
    for (const u32 r : removed) out = out + vi(r);
    return out;
}
// ...and as one lies in another: its values have no lengths.
Bytes inner(u32 item, const std::vector<Value>& values) {
    Bytes out = vi(item) + vi(1) + vi(static_cast<u32>(values.size())) + vi(0);
    for (const Value& v : values) out = out + vi(v.type) + v.bytes;
    return out;
}

// A stack of a 26.3 file as this version writes it.
struct Now {
    Verdict verdict;
    Bytes written;
};
Now now(const Bytes& file) {
    proto::Reader r(file.data(), file.size());
    ItemStack s;
    Now out{item::read_kept(r, s, of_26_3()), {}};
    if (out.verdict != Verdict::kOk) return out;
    EXPECT_TRUE(r.done()) << "it is not read to its end: whatever stands behind it is lost";
    base::ByteBuf b;
    item::write_kept(b, s);
    out.written = {b.data, b.data + b.len};
    return out;
}
#define EXPECT_NOW(file, is)                   \
    do {                                       \
        const Now made = now(file);            \
        EXPECT_EQ(made.verdict, Verdict::kOk); \
        EXPECT_EQ(made.written, (is));         \
    } while (false)

// Consumable.STREAM_CODEC of 26.3: the seconds, the animation, the sound - always -, whether it crumbles, what it does.
Bytes consumable_then(u32 sound) { return f32(1.5f) + vi(1) + vi(sound + 1) + Bytes{1} + vi(0); }
Bytes consumable_now(const Bytes& sound) { return f32(1.5f) + vi(1) + sound + Bytes{1} + vi(0); }
// Equippable.STREAM_CODEC of 26.3: the slot, a sound; no asset, no overlay, nobody it is for; five times yes or no; a sound.
const Bytes kWorn = Bytes{0, 0, 0} + Bytes{1, 1, 1, 0, 1};

// ------------------------------------------------------------------------------------------- stacks

TEST(OlderFiles, AStackIsOfTheItemItWasOf) {
    EXPECT_NOW(stack(1, {}), stack(it::kStone, {}));
    EXPECT_NOW(stack(was::kChest, {}), stack(it::kChest, {}));
    EXPECT_NOW(stack(was::kItems - 1, {}), stack(it::kCount - 1, {}));
    EXPECT_NOW(vi(0), vi(0));
    // The numbers of its components have moved as well - behind 45 -, and those of what they name.
    const Bytes sharp = vi(1) + vi(reg::enchantment::kSharpness) + vi(3);
    EXPECT_NOW(
        stack(was::kDiamondSword, {{was::kDamage, vi(7)}, {was::kEnchantments, sharp}, {was::kStoredEnchantments, sharp}}),
        stack(it::kDiamondSword, {{comp::kDamage, vi(7)}, {comp::kEnchantments, sharp}, {comp::kStoredEnchantments, sharp}}));
    // What is taken off it.
    EXPECT_NOW(stack(was::kDiscCat, {}, {was::kJukeboxPlayable}), stack(it::kMusicDiscCat, {}, {comp::kJukeboxPlayable}));
    // A song of the jar's behind the new one: 26.3's twelfth.
    EXPECT_NOW(stack(1, {{was::kJukeboxPlayable, vi(11 + 1)}}), stack(it::kStone, {{comp::kJukeboxPlayable, vi(12 + 1)}}));
    // Potions and effects stand where they stood.
    const Bytes potion = Bytes{1} + vi(25) + Bytes{0} + vi(1) + vi(38) + vi(0) + vi(200) + Bytes{0, 1, 1, 0} + Bytes{0};
    EXPECT_NOW(stack(was::kPotion, {{was::kPotionContents, potion}}), stack(it::kPotion, {{comp::kPotionContents, potion}}));
}

TEST(OlderFiles, ASoundThatWasAlwaysThereMayBeAbsentNow) {
    const Bytes eat = Bytes{1} + vi(snd::kEntityGenericEat + 1), leather = Bytes{1} + vi(snd::kItemArmorEquipLeather + 1),
                snip = Bytes{1} + vi(snd::kItemShearsSnip + 1), none{0};
    EXPECT_NOW(stack(1, {{was::kConsumable, consumable_then(was::kGenericEat)}}),
               stack(it::kStone, {{comp::kConsumable, consumable_now(eat)}}));
    EXPECT_NOW(stack(1, {{was::kEquippable, vi(5) + vi(was::kEquipLeather + 1) + kWorn + vi(was::kShearsSnip + 1)}}),
               stack(it::kStone, {{comp::kEquippable, vi(5) + leather + kWorn + snip}}));
    // Silence was a sound, and is none now.
    EXPECT_NOW(stack(1, {{was::kConsumable, consumable_then(was::kIntentionallyEmpty)}}),
               stack(it::kStone, {{comp::kConsumable, consumable_now(none)}}));
    EXPECT_NOW(
        stack(1, {{was::kEquippable, vi(5) + vi(was::kIntentionallyEmpty + 1) + kWorn + vi(was::kIntentionallyEmpty + 1)}}),
        stack(it::kStone, {{comp::kEquippable, vi(5) + none + kWorn + none}}));
    // A sound of a pack's: written out, by its name.
    const Bytes own = vi(0) + str("a:b") + Bytes{1} + f32(8.0f);
    EXPECT_NOW(stack(1, {{was::kConsumable, f32(1.5f) + vi(1) + own + Bytes{1} + vi(0)}}),
               stack(it::kStone, {{comp::kConsumable, consumable_now(Bytes{1} + own)}}));
    // Where a sound is all there is, one that is none leaves nothing: the item has its own again.
    EXPECT_NOW(stack(1, {{was::kBreakSound, vi(was::kShieldBreak + 1)}}),
               stack(it::kStone, {{comp::kBreakSound, vi(snd::kItemShieldBreak + 1)}}));
    EXPECT_NOW(stack(1, {{was::kBreakSound, vi(was::kIntentionallyEmpty + 1)}, {was::kDamage, vi(2)}}),
               stack(it::kStone, {{comp::kDamage, vi(2)}}));
}

TEST(OlderFiles, WhatATooltipHidesIsTheSameAndItsLinesAreSplit) {
    EXPECT_NOW(stack(1, {{was::kTooltipDisplay,
                          Bytes{0} + vi(3) + vi(was::kStoredEnchantments) + vi(was::kDamage) + vi(was::kBundleContents)}}),
               stack(it::kStone, {{comp::kTooltipDisplay, Bytes{1, 0} + vi(3) + vi(comp::kStoredEnchantments) +
                                                              vi(comp::kDamage) + vi(comp::kBundleContents)}}));
}

// A stack in a stack in a stack: there is no length there, so that one byte too many or too few is the end of all that follows.
TEST(OlderFiles, WhatLiesInABundleIsReadAsTheBundleIs) {
    const auto of = [](u32 bundle, u32 contents, const std::vector<std::pair<u32, std::vector<Value>>>& in) {
        Bytes list = vi(static_cast<u32>(in.size()));
        for (const auto& [item, values] : in) list = list + inner(item, values);
        return std::pair{bundle, Value{contents, list}};
    };
    const auto [then_in, then_list] =
        of(was::kBundle, was::kBundleContents,
           {{was::kApple, {{was::kConsumable, consumable_then(was::kGenericEat)}, {was::kDamage, vi(1)}}},
            {was::kLeatherHelmet, {{was::kTooltipDisplay, Bytes{1} + vi(1) + vi(was::kEntityData)}}}});
    const auto [now_in, now_list] = of(
        it::kBundle, comp::kBundleContents,
        {{it::kApple, {{comp::kDamage, vi(1)}, {comp::kConsumable, consumable_now(Bytes{1} + vi(snd::kEntityGenericEat + 1))}}},
         {it::kLeatherHelmet, {{comp::kTooltipDisplay, Bytes{1, 1} + vi(1) + vi(comp::kEntityData)}}}});
    const Bytes named = tag(R"("mine")");
    EXPECT_NOW(stack(1, {{was::kBundleContents, vi(1) + inner(then_in, {then_list})}, {was::kCustomName, named}}),
               stack(it::kStone, {{comp::kCustomName, named}, {comp::kBundleContents, vi(1) + inner(now_in, {now_list})}}));
}

// What stands in a tag has names, and goes through the data fixes: a sound that nobody named was the default.
TEST(OlderFiles, ATagInAStackIsBroughtUp) {
    const auto data = [](u32 type, std::string_view snbt) { return vi(type) + tag(snbt); };
    EXPECT_NOW(
        stack(1, {{was::kEntityData, data(was::kZombie, R"({equipment:{head:{id:"minecraft:leather_helmet",count:1,
                                         components:{"minecraft:equippable":{slot:"head"}}}}})")}}),
        stack(it::kStone,
              {{comp::kEntityData,
                data(proto::gen::entity_type::kZombie,
                     R"({equipment:{head:{components:{"minecraft:equippable":{equip_sound:"minecraft:item.armor.equip_generic",
                                     shearing_sound:"minecraft:item.shears.snip",slot:"head"}},count:1,id:"minecraft:leather_helmet"}}})")}}));
}

TEST(OlderFiles, WhatNeverWasANumberIsRefused) {
    EXPECT_EQ(now(stack(was::kItems, {})).verdict, Verdict::kMalformed);  // (this version has such an item: that one had not)
    EXPECT_EQ(now(stack(1, {{was::kComponents, {}}})).verdict, Verdict::kMalformed);
    EXPECT_EQ(now(stack(1, {}, {was::kComponents})).verdict, Verdict::kMalformed);
    EXPECT_EQ(now(stack(1, {{was::kBreakSound, vi(was::kSounds + 1)}})).verdict, Verdict::kMalformed);
    EXPECT_EQ(now(stack(1, {{was::kBreakSound, vi(0xFFFFFFFF)}})).verdict, Verdict::kMalformed);
    EXPECT_EQ(now(stack(1, {{was::kTooltipDisplay, Bytes{0} + vi(1) + vi(was::kComponents)}})).verdict, Verdict::kMalformed);
    EXPECT_EQ(now(stack(1, {{was::kBundleContents, vi(1) + inner(was::kItems, {})}})).verdict, Verdict::kMalformed);
    // A value of this version's form in a file of that one is none of that one's.
    EXPECT_EQ(now(stack(1, {{was::kConsumable, consumable_now(Bytes{1} + vi(3))}})).verdict, Verdict::kMalformed);
}

// ------------------------------------------------------------------------------------------- a chunk

constexpr world::Layout kOverworld{-64, -4, 24, true};

constexpr u32 kJukeboxThen = 8633, kStatesThen = 35723, kJukeboxBlockThen = 332;

// A chunk at (2, 3) of 26.3: a section that is one state, one of a palette, one of 4096 states, and air.
struct ChunkThen {
    u32 single = 1, first = kJukeboxThen, second = kJukeboxThen + 1, direct = 8598;  // ...(8598: a snow block)
    u32 biome = 0, one = 29, other = 66;                                             // 29: jungle, 66: the last there was
    Bytes ticks, fluid_ticks, made;

    Bytes bytes(const Bytes& head) const {
        Bytes out = head + le32(2) + le32(3) + Bytes{24, 26};
        out = out + Bytes{0} + le16(single) + le16(biome) + Bytes{0};
        // one bit each: every other block is the second
        out = out + Bytes{1} + le16(2) + le16(first) + le16(second) + Bytes(512, 0xAA) + le16(one) + Bytes{2} + le16(one) +
              le16(other) + Bytes(32, 0) + Bytes(32, 1);
        out = out + Bytes{16};
        for (u32 i = 0; i < 4096; ++i) out = out + le16(i % 2 ? direct : kJukeboxThen);
        out = out + le16(one) + Bytes{0};
        for (u32 s = 3; s < 24; ++s) out = out + Bytes{0} + le16(0) + le16(41) + Bytes{0};
        out = out + Bytes(2 * 26, 0);  // no light
        for (const Bytes& part : {Bytes{}, Bytes{}, Bytes{}, ticks, fluid_ticks, Bytes{}, made})
            out = out + le32(static_cast<u32>(part.size())) + part;
        return out;
    }
};
const Bytes kFive{5, 4}, kSix = Bytes{6, 4} + le16(5023);  // (4: with its blocks)

struct Read {
    world::FlatGenerator gen{-64, 24, world::FlatGenerator::default_layers(), reg::worldgen_biome::kPlains};
    world::LoadedChunk made;
    std::string err;
    bool ok;
    explicit Read(const Bytes& bytes) { ok = world::load_chunk(bytes, 2, 3, kOverworld, gen, made, err); }
};
// A block's name and which of its states it is.
std::string named(world::BlockState s) {
    return std::string(world::block_name(world::block_of(s))) + "+" + std::to_string(s - world::block_info_of(s).first_state);
}

// One that is none is lost alone: what stands behind it in the file is what it was.
TEST(OlderFiles, AStackThatIsNoneIsPassedBy) {
    const Bytes next = vi(5) + vi(it::kStone) + Bytes{0, 0};
    for (const Bytes& none : {
             vi(3) + vi(16000) + Bytes{0, 0},                                                  // no item
             vi(3) + vi(it::kApple) + Bytes{1, 0} + vi(comp::kDamage) + Bytes{2, 0xff, 0xff},  // a number that has no end
             vi(3) + vi(it::kApple) + Bytes{1, 1} + vi(comp::kCount + 5) + Bytes{1, 7} + vi(comp::kDamage),  // no component
             vi(120) + vi(it::kApple) + Bytes{0, 0},  // more than there can be
         }) {
        const Bytes both = none + next;
        proto::Reader r(both.data(), both.size());
        ItemStack stack;
        EXPECT_NE(item::read_kept(r, stack, nullptr), Verdict::kOk);
        ASSERT_EQ(item::read_kept(r, stack, nullptr), Verdict::kOk);
        EXPECT_TRUE(r.done());
        EXPECT_TRUE(stack.item() == it::kStone && stack.count() == 5);
    }
    // ...and one that ends too early leaves nothing.
    const Bytes cut = vi(3) + vi(it::kApple) + Bytes{1, 0} + vi(comp::kDamage) + Bytes{9, 0};
    proto::Reader r(cut.data(), cut.size());
    ItemStack stack;
    EXPECT_NE(item::read_kept(r, stack, nullptr), Verdict::kOk);
    EXPECT_FALSE(r.ok);
}

TEST(OlderFiles, AChunkHasTheBlocksItHad) {
    for (const Bytes& head : {kFive, kSix}) {
        const Read r(ChunkThen{}.bytes(head));
        ASSERT_TRUE(r.ok) << r.err;
        const world::Chunk& c = r.made.chunk;
        EXPECT_FALSE(c.dirty) << "whether it is written is the store's to say";
        EXPECT_EQ(named(c.sections[0].get(77)), "minecraft:stone+0");
        // has_record=true, false; playlist_mode was not there, and is false: +1, +3
        EXPECT_EQ(named(c.sections[1].get(0)), "minecraft:jukebox+1");
        EXPECT_EQ(named(c.sections[1].get(1)), "minecraft:jukebox+3");
        EXPECT_EQ(named(c.sections[2].get(4094)), "minecraft:jukebox+1");
        EXPECT_EQ(named(c.sections[2].get(4095)), "minecraft:snow_block+0");
        // (In the middle of each: about its edges a block has the biome of the cell beside it.)
        EXPECT_EQ(world::biome_name(c.biome_at(0, 0x888)), "minecraft:badlands");
        EXPECT_EQ(world::biome_name(c.biome_at(2, 0x888)), "minecraft:jungle");
        EXPECT_EQ(world::biome_name(c.biome_at(20, 0x888)), "minecraft:plains");
    }
}

TEST(OlderFiles, AChunksScheduledTicksAreOfTheirBlocksAndFluids) {
    const auto tick = [](u32 type, u32 y, i32 delay) {
        return le32(type << 17 | y << 8 | 2 << 4 | 1) + le32(static_cast<u32>(delay)) + Bytes{0};
    };
    ChunkThen then;
    then.ticks = Bytes{1} + le32(1) + tick(kJukeboxBlockThen, 20, 7);
    // empty 0, flowing_water 1, water 2, flowing_lava 3, lava 4
    then.fluid_ticks = Bytes{1} + le32(4) + tick(1, 20, 5) + tick(2, 20, 9) + tick(3, 21, 6) + tick(4, 22, 8);
    const Read r(then.bytes(kFive));
    ASSERT_TRUE(r.ok) << r.err;
    EXPECT_EQ(Bytes(r.made.parts.ticks.begin(), r.made.parts.ticks.end()),
              Bytes{1} + le32(1) + tick(world::block_of(blk::kJukebox), 20, 7));
    namespace fluid = proto::gen::fluid;
    EXPECT_EQ(Bytes(r.made.parts.fluid_ticks.begin(), r.made.parts.fluid_ticks.end()),
              Bytes{1} + le32(4) + tick(fluid::kWater, 20, 5) + tick(fluid::kWater, 20, 9) + tick(fluid::kLava, 21, 6) +
                  tick(fluid::kLava, 22, 8));
    // A block, a fluid there never was.
    then.ticks = Bytes{1} + le32(1) + tick(1286, 20, 7);
    EXPECT_FALSE(Read(then.bytes(kFive)).ok);
    then.ticks = {};
    then.fluid_ticks = Bytes{1} + le32(1) + tick(5, 20, 7);
    EXPECT_FALSE(Read(then.bytes(kFive)).ok);
}

TEST(OlderFiles, TheEntitiesThatAChunkStillHasToMakeAreBroughtUp) {
    const auto record = [](const Bytes& of) { return le32(static_cast<u32>(of.size())) + of; };
    const Bytes pig = tag(R"({id:"minecraft:pig"})");
    ChunkThen then;
    then.made =
        record(pig) +
        record(tag(
            R"({id:"minecraft:zombie",equipment:{mainhand:{id:"minecraft:apple",count:1,components:{"minecraft:consumable":{}}}}})"));
    const Read r(then.bytes(kFive));
    ASSERT_TRUE(r.ok) << r.err;
    const Bytes made(r.made.chunk.made_entities.bytes, r.made.chunk.made_entities.bytes + r.made.chunk.made_entities.len);
    EXPECT_EQ(
        made,
        record(pig) +
            record(tag(
                R"({id:"minecraft:zombie",equipment:{mainhand:{id:"minecraft:apple",count:1,components:{"minecraft:consumable":{sound:"minecraft:entity.generic.eat"}}}}})")));
    EXPECT_FALSE(r.made.chunk.dirty);
}

TEST(OlderFiles, AChunkOfNoVersionThereWasIsRefused) {
    const ChunkThen then;
    EXPECT_FALSE(Read(then.bytes(Bytes{6, 4} + le16(5022))).ok);
    EXPECT_FALSE(Read(then.bytes(Bytes{6, 4} + le16(0x7FFF))).ok);  // (one that is to come)
    EXPECT_FALSE(Read(then.bytes(Bytes{6, 4} + le16(0))).ok);
    // States that 26.3 had not, wherever they stand - this version has them.
    static_assert(kStatesThen < world::state::kCount);
    for (u32 ChunkThen::* const at : {&ChunkThen::single, &ChunkThen::first, &ChunkThen::second, &ChunkThen::direct}) {
        ChunkThen bad;
        bad.*at = kStatesThen;
        EXPECT_FALSE(Read(bad.bytes(kFive)).ok);
        bad.*at = kStatesThen - 1;
        EXPECT_TRUE(Read(bad.bytes(kFive)).ok);
    }
    // (A biome that never was is plains, and the chunk is written so: a biome is worth less than the chunk.)
    ChunkThen odd;
    odd.biome = 67;
    const Read r(odd.bytes(kFive));
    ASSERT_TRUE(r.ok);
    EXPECT_EQ(world::biome_name(r.made.chunk.biome[0]), "minecraft:plains");
    EXPECT_TRUE(r.made.chunk.dirty);
}

// ------------------------------------------------------------------------------------------- a player

// A file of version 22, whole: what it holds, wears and has in its ender chest, its effects, who sits on its shoulder.
TEST(OlderFiles, APlayerHasWhatItHad) {
    const auto slots = [](u32 n, std::initializer_list<std::pair<u32, Bytes>> filled) {
        Bytes out;
        for (u32 i = 0; i < n; ++i) {
            Bytes in = vi(0);
            for (const auto& [slot, bytes] : filled)
                if (slot == i) in = bytes;
            out = out + in;
        }
        return out;
    };
    const Bytes helmet =
        stack(was::kLeatherHelmet, {{was::kEquippable, vi(5) + vi(was::kEquipLeather + 1) + kWorn + vi(was::kShearsSnip + 1)}});
    const Bytes parrot = tag(R"({id:"minecraft:parrot",Variant:2})");
    const Bytes file =
        Bytes{22, 0, 1, 0, 0} + f64(1.5) + f64(70.0) + f64(-3.5) + f32(90.0f) + f32(0.0f) +
        Bytes{4} +  // where it is; the fifth slot
        vi(server::inv::kSize) + slots(server::inv::kSize, {{4, stack(was::kDiamondSword, {})}, {server::inv::kHead, helmet}}) +
        vi(0) +                                                  // attributes: none that differ
        f32(20.0f) + be16(300) + be16(0) + f64(0.0) + be32(0) +  // its health, air, fire, fall, frost
        be32(20) + f32(5.0f) + f32(0.0f) + be32(0) +             // food
        f32(0.0f) + Bytes{2} + Bytes{38, 1, 6} + be32(200) + Bytes{0} + Bytes{39, 0, 6} + be32(-1) + Bytes{0} +  // two effects
        Bytes{0, 0} + be32(3) + f32(0.5f) + be32(30) + be32(30) +                // sleep, a place; experience
        Bytes{0} + slots(27, {{26, stack(was::kDiscCat, {})}}) +                 // no pearl; the ender chest
        be32(0) + Bytes{0} + be32(0) + Bytes{0} + be32(0) + be32(0) + be32(0) +  // a seed, credits, portals, hits, warnings
        vi(0) + Bytes{0} + vi(static_cast<u32>(parrot.size())) + parrot + vi(0) +
        be32(5) +                                                                   // a vehicle, an omen, shoulders, awake
        vi(0) + vi(0) + vi(0) + Bytes{0, 0} + vi(0) + vi(0) + Bytes{0} + Bytes{0};  // deeds, places, tags, posts, icon, death
    server::PlayerData d;
    ASSERT_TRUE(server::read_player(file, d));
    EXPECT_EQ(d.x, 1.5);
    EXPECT_EQ(d.items[4].item(), u32{it::kDiamondSword});
    EXPECT_EQ(d.items[server::inv::kHead].item(), u32{it::kLeatherHelmet});
    EXPECT_EQ(d.ender[26].item(), u32{it::kMusicDiscCat});
    ASSERT_EQ(d.effects.size(), 2u);
    EXPECT_EQ(d.effects[0].now.effect, 38);
    EXPECT_EQ(d.effects[1].now.effect, 39);
    EXPECT_EQ(d.shoulders[0], parrot);
    EXPECT_EQ(d.since_rest, 5);
    // Written, it is of this version, and is the same player.
    base::ByteBuf out;
    server::write_player(out, d);
    ASSERT_EQ(out.data[0], 23);
    EXPECT_EQ(out.data[2] << 8 | out.data[3], proto::gen::kWorldVersion);
    server::PlayerData back;
    ASSERT_TRUE(server::read_player({out.data, out.len}, back));
    EXPECT_EQ(back.items[server::inv::kHead].item(), u32{it::kLeatherHelmet});
    EXPECT_TRUE(item::matches(back.items[server::inv::kHead], d.items[server::inv::kHead]));
    // One whose data version nobody knows is none, and a 26.3 file has no effect that 26.4 brought.
    out.data[2] = 0x7F;
    EXPECT_FALSE(server::read_player({out.data, out.len}, back));
    Bytes freezing = file;
    const auto at = std::ranges::search(freezing, Bytes{39, 0, 6}).begin();
    ASSERT_NE(at, freezing.end());
    *at = 40;
    EXPECT_FALSE(server::read_player(freezing, back));
}

// ------------------------------------------------------------------------------------------- what records say ahead of them

TEST(OlderFiles, RecordsSayWhoseTheirNumbersAre) {
    const auto read = [](Bytes bytes, server::record::Of& of) {
        proto::Reader r(bytes.data(), bytes.size());
        return server::record::read_of(r, server::record::kEntitiesVersion, of) && r.done();
    };
    server::record::Of of;
    for (const u8 version : {1, 7, 8}) {
        ASSERT_TRUE(read({version}, of));
        EXPECT_EQ(of.version, version);
        ASSERT_NE(of.old, nullptr);
        EXPECT_EQ(of.old->version(), 5023);
    }
    u8 now[8];
    ASSERT_TRUE(read({now, server::record::put_of(now, 9)}, of));
    EXPECT_EQ(of.version, 9);
    EXPECT_EQ(of.old, nullptr);
    ASSERT_TRUE(read(Bytes{9} + be16(5023), of));
    EXPECT_NE(of.old, nullptr);
    for (const Bytes& bad :
         {Bytes{}, Bytes{0}, Bytes{10} + be16(5023), Bytes{9}, Bytes{9, 0}, Bytes{9} + be16(5024), Bytes{9} + be16(0x7FFF)})
        EXPECT_FALSE(read(bad, of));
}

// Attributes that a later version has in other places: none has moved yet, and bytes that nobody has to turn are left as they
// are.
TEST(OlderFiles, AttributesAreWhereTheyWere) {
    base::ByteBuf out;
    EXPECT_FALSE(entity::Attributes::now(Bytes{0, 0, 0}, *of_26_3(), out));
    EXPECT_EQ(out.len, 0u);
}

}  // namespace
