// SPDX-License-Identifier: GPL-3.0-or-later
// What blocks drop: the jar's loot tables, run with draws a test writes down. What a table should
// give for which tool is the table's own text in data/minecraft/loot_table/blocks - read there,
// not asked of the code under test.
#include <gtest/gtest.h>

#include <bit>
#include <ctime>
#include <initializer_list>
#include <limits>
#include <string_view>
#include <vector>

#include "entity/store.hpp"
#include "item/components.hpp"
#include "item/stack.hpp"
#include "nbt/nbt.hpp"
#include "nbt_bytes.hpp"
#include "proto/varint.hpp"
#include "server/items/loot.hpp"
#include "server/mobs/equipment.hpp"
#include "states.hpp"
#include "world/block.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_LOOT_HPP

using item::ItemStack;
using server::loot::Drop;
namespace it = proto::gen::item;
namespace comp = proto::gen::component;
namespace ench = proto::gen::reg::enchantment;

namespace {

// The draws of one run, in the order they are asked for: a test that says three and is asked for
// four has read the table wrong - and so has one that is asked for two.
struct World {
    std::vector<float> floats;
    std::vector<u32> ints;  // what nextInt(bound) answers; checked against the bound
    world::BlockState above = world::kAir, below = world::kAir;
    usize float_at = 0, int_at = 0;
    std::vector<u32> bounds = {};
};

float next_float(void* user) {
    World& w = *static_cast<World*>(user);
    if (w.float_at >= w.floats.size()) {
        ADD_FAILURE() << "a float draw nobody expected, number " << w.float_at + 1;
        return 0.0f;
    }
    return w.floats[w.float_at++];
}
u32 next_int(void* user, u32 bound) {
    World& w = *static_cast<World*>(user);
    w.bounds.push_back(bound);
    if (w.int_at >= w.ints.size()) {
        ADD_FAILURE() << "an int draw nobody expected, below " << bound;
        return 0;
    }
    EXPECT_LT(w.ints[w.int_at], bound);
    return w.ints[w.int_at++];
}
world::BlockState block_above(void* user, i32 dy) {
    const World& w = *static_cast<World*>(user);
    return dy > 0 ? w.above : w.below;
}

struct Got {
    std::vector<std::pair<u32, i32>> drops;  // (item, count), the ones of a count below one left out
    bool named = false;
    bool operator==(const std::vector<std::pair<u32, i32>>& want) const { return drops == want; }
};

Got loot(std::string_view state, const ItemStack& tool, World w = {}, bool entity = true) {
    const server::loot::Context ctx{state_of(state), &tool, entity, &w, block_above, next_float, next_int};
    Drop out[server::loot::kMaxDrops];
    const u32 n = server::loot::block_loot(ctx, out);
    Got got;
    for (u32 i = 0; i < n; ++i) {
        if (out[i].count > 0) got.drops.emplace_back(out[i].item, out[i].count);
        got.named |= out[i].named;
    }
    EXPECT_EQ(w.float_at, w.floats.size()) << state << ": float draws that were not made";
    EXPECT_EQ(w.int_at, w.ints.size()) << state << ": int draws that were not made";
    return got;
}

// ItemEnchantments as a patch holds them: the count, then (enchantment, level) by enchantment.
ItemStack enchanted(u32 item, std::initializer_list<std::pair<u32, u32>> levels) {
    u8 buf[64];
    u8* p = proto::put_varint(buf, static_cast<u32>(levels.size()));
    for (const auto& [id, level] : levels) p = proto::put_varint(proto::put_varint(p, id), level);
    item::PatchBuilder b;
    b.set(comp::kEnchantments, {buf, static_cast<usize>(p - buf)});
    item::PatchId id = 0;
    EXPECT_EQ(b.build(id), item::Verdict::kOk);
    return ItemStack(item, 1, id);
}

using Drops = std::vector<std::pair<u32, i32>>;

}  // namespace

TEST(Loot, TheToolDecidesWhatABlockGives) {
    const ItemStack hand, pick(it::kIronPickaxe, 1), shears(it::kShears, 1);
    const ItemStack silk = enchanted(it::kIronPickaxe, {{ench::kSilkTouch, 1}});
    EXPECT_EQ(silk.enchantment_level(ench::kSilkTouch), 1u);
    EXPECT_EQ(silk.enchantment_level(ench::kFortune), 0u);
    EXPECT_EQ(pick.enchantment_level(ench::kSilkTouch), 0u);
    // Stone: itself to silk touch, cobblestone to anything else. (Whether it drops at all is
    // Player.hasCorrectToolForDrops, asked before the table.)
    EXPECT_EQ(loot("minecraft:stone", pick), (Drops{{it::kCobblestone, 1}}));
    EXPECT_EQ(loot("minecraft:stone", hand), (Drops{{it::kCobblestone, 1}}));
    EXPECT_EQ(loot("minecraft:stone", silk), (Drops{{it::kStone, 1}}));
    // Glass: to silk touch alone.
    EXPECT_EQ(loot("minecraft:glass", pick), Drops{});
    EXPECT_EQ(loot("minecraft:glass", silk), (Drops{{it::kGlass, 1}}));
    // What has no table, or one without pools.
    EXPECT_EQ(loot("minecraft:air", pick), Drops{});
    EXPECT_EQ(loot("minecraft:bedrock", pick), Drops{});
    EXPECT_EQ(loot("minecraft:spawner", silk), Drops{});
    // A plain block: itself, no draw.
    EXPECT_EQ(loot("minecraft:dirt", hand), (Drops{{it::kDirt, 1}}));
    EXPECT_EQ(loot("minecraft:grass_block", hand), (Drops{{it::kDirt, 1}}));
    EXPECT_EQ(loot("minecraft:grass_block", silk), (Drops{{it::kGrassBlock, 1}}));

    // Leaves: themselves to shears or silk touch, and then nothing else is rolled. To a hand,
    // three draws - a sapling at one in twenty, sticks (one or two) at one in fifty, an apple at
    // one in two hundred.
    EXPECT_EQ(loot("minecraft:oak_leaves", shears), (Drops{{it::kOakLeaves, 1}}));
    EXPECT_EQ(loot("minecraft:oak_leaves", silk), (Drops{{it::kOakLeaves, 1}}));
    EXPECT_EQ(loot("minecraft:oak_leaves", hand, {{0.9f, 0.9f, 0.9f}, {}}), Drops{});
    EXPECT_EQ(loot("minecraft:oak_leaves", hand, {{0.049f, 0.019f, 0.0049f}, {1}}),
              (Drops{{it::kOakSapling, 1}, {it::kStick, 2}, {it::kApple, 1}}));
    EXPECT_EQ(loot("minecraft:oak_leaves", hand, {{0.051f, 0.021f, 0.0051f}, {}}), Drops{});
    // ...and fortune moves the chances along their table: a sapling at one in ten with fortune III.
    const ItemStack lucky = enchanted(it::kIronPickaxe, {{ench::kFortune, 3}});
    EXPECT_EQ(loot("minecraft:oak_leaves", lucky, {{0.099f, 0.9f, 0.9f}, {}}), (Drops{{it::kOakSapling, 1}}));
    // (A level past the end of the table is its last chance.)
    const ItemStack luckier = enchanted(it::kIronPickaxe, {{ench::kFortune, 9}});
    EXPECT_EQ(loot("minecraft:oak_leaves", luckier, {{0.099f, 0.099f, 0.0249f}, {0}}),
              (Drops{{it::kOakSapling, 1}, {it::kStick, 1}, {it::kApple, 1}}));
}

TEST(Loot, FortuneCountsAndRanges) {
    const ItemStack pick(it::kIronPickaxe, 1);
    const ItemStack silk = enchanted(it::kIronPickaxe, {{ench::kSilkTouch, 1}});
    const ItemStack lucky = enchanted(it::kIronPickaxe, {{ench::kFortune, 3}});
    // An ore (ApplyBonusCount.OreDrops): one without fortune and no draw; with fortune III a draw
    // below five, less one, and that many more times the count.
    EXPECT_EQ(loot("minecraft:diamond_ore", pick), (Drops{{it::kDiamond, 1}}));
    EXPECT_EQ(loot("minecraft:diamond_ore", silk), (Drops{{it::kDiamondOre, 1}}));
    EXPECT_EQ(loot("minecraft:diamond_ore", lucky, {{}, {0}}), (Drops{{it::kDiamond, 1}}));
    EXPECT_EQ(loot("minecraft:diamond_ore", lucky, {{}, {1}}), (Drops{{it::kDiamond, 1}}));
    EXPECT_EQ(loot("minecraft:diamond_ore", lucky, {{}, {4}}), (Drops{{it::kDiamond, 4}}));
    // Gravel: flint at one in ten, at every time with fortune III.
    EXPECT_EQ(loot("minecraft:gravel", pick, {{0.5f}, {}}), (Drops{{it::kGravel, 1}}));
    EXPECT_EQ(loot("minecraft:gravel", pick, {{0.09f}, {}}), (Drops{{it::kFlint, 1}}));
    EXPECT_EQ(loot("minecraft:gravel", lucky, {{0.999f}, {}}), (Drops{{it::kFlint, 1}}));
    EXPECT_EQ(loot("minecraft:gravel", silk), (Drops{{it::kGravel, 1}}));
    // Glowstone: two to four dust, fortune adds up to its level (a draw even without it:
    // UniformBonusCount), four at most.
    {
        World w{{}, {2, 0}};
        EXPECT_EQ(loot("minecraft:glowstone", pick, w), (Drops{{it::kGlowstoneDust, 4}}));
        World lucky_draws{{}, {1, 3}};
        EXPECT_EQ(loot("minecraft:glowstone", lucky, lucky_draws), (Drops{{it::kGlowstoneDust, 4}}));  // 3 + 3, cut to 4
        EXPECT_EQ(loot("minecraft:glowstone", silk), (Drops{{it::kGlowstone, 1}}));
    }
    // A mushroom block: from six too few to two, and nothing below one.
    EXPECT_EQ(loot("minecraft:brown_mushroom_block", pick, {{}, {0}}), Drops{});
    EXPECT_EQ(loot("minecraft:brown_mushroom_block", pick, {{}, {6}}), Drops{});
    EXPECT_EQ(loot("minecraft:brown_mushroom_block", pick, {{}, {8}}), (Drops{{it::kBrownMushroom, 2}}));
    // Wheat: seeds while it grows; grown, the wheat, a seed, and three more draws at four in seven for seeds.
    EXPECT_EQ(loot("minecraft:wheat[age=3]", pick), (Drops{{it::kWheatSeeds, 1}}));
    EXPECT_EQ(loot("minecraft:wheat[age=7]", pick, {{0.1f, 0.9f, 0.5f}, {}}), (Drops{{it::kWheat, 1}, {it::kWheatSeeds, 3}}));
    EXPECT_EQ(loot("minecraft:wheat[age=7]", lucky, {{0.9f, 0.9f, 0.9f, 0.9f, 0.9f, 0.9f}, {}}),
              (Drops{{it::kWheat, 1}, {it::kWheatSeeds, 1}}));
}

TEST(Loot, WhatAStateSaysAndWhatIsAround) {
    const ItemStack hand, shears(it::kShears, 1);
    const ItemStack silk = enchanted(it::kIronPickaxe, {{ench::kSilkTouch, 1}});
    // A slab: two for the double one. Petals: one for each.
    EXPECT_EQ(loot("minecraft:stone_slab[type=bottom]", hand), (Drops{{it::kStoneSlab, 1}}));
    EXPECT_EQ(loot("minecraft:stone_slab[type=double]", hand), (Drops{{it::kStoneSlab, 2}}));
    EXPECT_EQ(loot("minecraft:pink_petals[flower_amount=3]", hand), (Drops{{it::kPinkPetals, 3}}));
    // Snow: a snowball a layer to whoever broke it - somebody has to have - and to silk touch the layers themselves.
    EXPECT_EQ(loot("minecraft:snow[layers=3]", hand), (Drops{{it::kSnowball, 3}}));
    EXPECT_EQ(loot("minecraft:snow[layers=3]", hand, {}, false), Drops{});
    EXPECT_EQ(loot("minecraft:snow[layers=3]", silk), (Drops{{it::kSnow, 3}}));
    EXPECT_EQ(loot("minecraft:snow[layers=8]", silk), (Drops{{it::kSnowBlock, 1}}));
    // Tall grass: a half drops if the other half is there (LocationCheck) - seeds at one in eight, two short grass to shears.
    World whole;
    whole.above = state_of("minecraft:tall_grass[half=upper]");
    EXPECT_EQ(loot("minecraft:tall_grass[half=lower]", shears, whole), (Drops{{it::kShortGrass, 2}}));
    whole.floats = {0.1f};
    EXPECT_EQ(loot("minecraft:tall_grass[half=lower]", hand, whole), (Drops{{it::kWheatSeeds, 1}}));
    EXPECT_EQ(loot("minecraft:tall_grass[half=lower]", shears), Drops{});  // nothing above it
    World other;
    other.above = state_of("minecraft:large_fern[half=upper]");
    EXPECT_EQ(loot("minecraft:tall_grass[half=lower]", shears, other), Drops{});
    World upper;
    upper.below = state_of("minecraft:tall_grass[half=lower]");
    EXPECT_EQ(loot("minecraft:tall_grass[half=upper]", shears, upper), (Drops{{it::kShortGrass, 2}}));
    // What else has two halves drops by its lower one alone: a door, a tall flower - whichever half was broken,
    // the other goes by itself, and one of the two is the lower.
    EXPECT_EQ(loot("minecraft:oak_door[half=lower]", hand), (Drops{{it::kOakDoor, 1}}));
    EXPECT_EQ(loot("minecraft:oak_door[half=upper,open=true]", hand), Drops{});
    EXPECT_EQ(loot("minecraft:waxed_copper_door[half=lower,facing=east]", hand), (Drops{{it::kWaxedCopperDoor, 1}}));
    EXPECT_EQ(loot("minecraft:sunflower[half=lower]", hand), (Drops{{it::kSunflower, 1}}));
    EXPECT_EQ(loot("minecraft:sunflower[half=upper]", hand), Drops{});
    // ...and what only shears take gives each half to them, and nothing to a hand.
    EXPECT_EQ(loot("minecraft:small_dripleaf[half=upper]", shears), (Drops{{it::kSmallDripleaf, 1}}));
    EXPECT_EQ(loot("minecraft:small_dripleaf[half=lower]", hand), Drops{});
    EXPECT_EQ(loot("minecraft:tall_seagrass[half=lower]", shears), (Drops{{it::kSeagrass, 2}}));
    EXPECT_EQ(loot("minecraft:tall_seagrass[half=upper]", hand), Drops{});
    // A chest drops as itself, with its block entity's name; a stone does not ask for one.
    const Got chest = loot("minecraft:chest", hand);
    EXPECT_EQ(chest, (Drops{{it::kChest, 1}}));
    EXPECT_TRUE(chest.named);
    EXPECT_FALSE(loot("minecraft:stone", hand).named);
    // What a block entity the game does not read would add is left out, and the block drops plain:
    // a shulker box. A cracked pot drops its sherds, which are its block entity's to make: a drop of no item,
    // marked (Drop::dynamic).
    EXPECT_EQ(loot("minecraft:shulker_box", hand), (Drops{{it::kShulkerBox, 1}}));
    EXPECT_EQ(loot("minecraft:decorated_pot[cracked=true]", hand), (Drops{{0, 1}}));
    EXPECT_EQ(loot("minecraft:decorated_pot[cracked=false]", hand), (Drops{{it::kDecoratedPot, 1}}));
}

// ---------------------------------------------------------------------------- what an entity drops
//
// The tables of data/minecraft/loot_table/entities, read there: what each pool asks, and in which
// order it draws.
namespace {

namespace et = proto::gen::entity_type;
using server::loot::Who;

struct Death {
    Who dead;
    const Who* killer = nullptr;  // DamageSource.getEntity
    const Who* direct = nullptr;  // ...and getDirectEntity
    bool by_player = false;       // a player's hit is remembered
    u64 tags = 0;                 // of the damage type
};

struct Fell {
    Drops drops;
    std::vector<u16> potions;     // of the stacks in `drops`, 0xFFFF for none
    std::vector<i16> amplifiers;  // ...and of an ominous bottle among them (-1: it is none)
    bool operator==(const Drops& want) const { return drops == want; }
};

Fell dies(u32 type, World w = {}, Death d = {}) {
    static const ItemStack nothing;
    d.dead.type = type;
    server::loot::Context ctx{world::kAir, &nothing, true, &w, block_above, next_float, next_int};
    ctx.who[0] = &d.dead, ctx.who[1] = d.killer, ctx.who[2] = d.direct;
    ctx.by_player = d.by_player;
    ctx.damage_tags = d.tags;
    Drop out[server::loot::kMaxDrops];
    const u32 n = server::loot::entity_loot(ctx, out);
    Fell fell;
    for (u32 i = 0; i < n; ++i) {
        if (out[i].count <= 0) continue;
        fell.drops.emplace_back(out[i].item, out[i].count);
        fell.potions.push_back(out[i].potion);
        fell.amplifiers.push_back(out[i].amplifier);
    }
    EXPECT_EQ(w.float_at, w.floats.size()) << "float draws that were not made";
    EXPECT_EQ(w.int_at, w.ints.size()) << "int draws that were not made";
    return fell;
}

World drawn(std::vector<u32> ints, std::vector<float> floats = {}) {
    World w;
    w.ints = std::move(ints), w.floats = std::move(floats);
    return w;
}

}  // namespace

TEST(Loot, AMobDropsWhatItsTableGives) {
    // A pig: one to three porkchops (Mth.nextInt: a draw below three) - cooked if it burned.
    EXPECT_EQ(dies(et::kPig, drawn({2})), (Drops{{it::kPorkchop, 3}}));
    Death burning;
    burning.dead.on_fire = true;
    EXPECT_EQ(dies(et::kPig, drawn({0}), burning), (Drops{{it::kCookedPorkchop, 1}}));
    // A sheep: mutton, and - a pool of alternatives, each another table - the wool of its colour
    // if it was not shorn.
    EXPECT_EQ(dies(et::kSheep, drawn({1})), (Drops{{it::kMutton, 2}, {it::kWhiteWool, 1}}));
    Death shorn;
    shorn.dead.sheared = true;
    EXPECT_EQ(dies(et::kSheep, drawn({0}), shorn), (Drops{{it::kMutton, 1}}));
    Death black;
    black.dead.sheep_color = 15;
    EXPECT_EQ(dies(et::kSheep, drawn({0}), black), (Drops{{it::kMutton, 1}, {it::kBlackWool, 1}}));
    // A count that is drawn as nothing, or as less (a wither skeleton's coal: from -1 to 1), is no stack.
    EXPECT_EQ(dies(et::kWitherSkeleton, drawn({0, 0})), Drops{});
    EXPECT_EQ(dies(et::kWitherSkeleton, drawn({2, 1})), (Drops{{it::kCoal, 1}, {it::kBone, 1}}));
    // A witch: one to three rolls, each a draw by weight among six (the stick weighs two) and then the count;
    // and its redstone, four to eight.
    const Fell witch = dies(et::kWitch, drawn({1, 6, 2, 0, 1, 3}));
    EXPECT_EQ(witch, (Drops{{it::kStick, 2}, {it::kGlowstoneDust, 1}, {it::kRedstone, 7}}));
    // A turtle killed by lightning leaves a bowl (DamageSourcePredicate: the tag of the damage type).
    Death struck;
    struck.tags = proto::gen::damage::kTagIsLightning;
    EXPECT_EQ(dies(et::kTurtle, drawn({1})), (Drops{{it::kSeagrass, 1}}));
    EXPECT_EQ(dies(et::kTurtle, drawn({1}), struck), (Drops{{it::kSeagrass, 1}, {it::kBowl, 1}}));
    // The smallest slime gives slime balls, a larger one nothing and no draw. A magma cube of size one gives nothing, a larger
    // one a cream one time in four (UniformGenerator: -2 to 1).
    EXPECT_EQ(dies(et::kSlime, drawn({2})), (Drops{{it::kSlimeBall, 2}}));
    EXPECT_EQ(dies(et::kMagmaCube), Drops{});
    Death larger;
    for (const i32 size : {2, 3, 127}) {
        larger.dead.slime_size = size;
        EXPECT_EQ(dies(et::kSlime, {}, larger), Drops{}) << size;
        EXPECT_EQ(dies(et::kMagmaCube, drawn({3}), larger), (Drops{{it::kMagmaCream, 1}})) << size;
        for (const u32 draw : {0u, 1u, 2u})
            EXPECT_EQ(dies(et::kMagmaCube, drawn({draw}), larger), Drops{}) << size << ' ' << draw;
    }
    // What has no pools gives nothing, and what is not alive has no table.
    EXPECT_EQ(dies(et::kBat), Drops{});
    EXPECT_EQ(dies(et::kArmorStand), Drops{});
    EXPECT_EQ(dies(et::kItem), Drops{});
}

// entities/pillager.json: an ominous bottle, of nought to four levels more (Mth.nextInt: a draw below five), of a captain that
// has no raid - the table asks "is_captain" alone, and what it does not say of "has_raid" is no (RaiderPredicate) -, whoever did
// it. A vindicator may lead as well: its table does not ask.
TEST(Loot, ACaptainWithoutARaidLeavesItsBottle) {
    constexpr i8 kHasRaid = 1, kCaptain = 2;
    Death d;
    d.dead.raider = kCaptain;
    for (const u32 more : {0u, 3u, 4u}) {
        const Fell bottle = dies(et::kPillager, drawn({more}), d);
        EXPECT_EQ(bottle, (Drops{{it::kOminousBottle, 1}}));
        EXPECT_EQ(bottle.amplifiers, (std::vector<i16>{static_cast<i16>(more)}));
    }
    EXPECT_EQ(dies(et::kVindicator, {}, d), Drops{});
    for (const i8 other : {i8{-1}, i8{0}, kHasRaid, static_cast<i8>(kHasRaid | kCaptain)}) {
        d.dead.raider = other;
        EXPECT_EQ(dies(et::kPillager, {}, d), Drops{}) << static_cast<i32>(other);
    }
}

// entities/husk.json and zombie.json: a pool of its own for one that dies on its camel husk, on its zombie horse
// ("minecraft:vehicle"): nothing or one of what it holds, behind the rotten flesh - and no draw for it of any other.
TEST(Loot, WhoComesOnAMountHasSomethingWithIt) {
    Death mounted;
    mounted.dead.vehicle = et::kCamelHusk;
    EXPECT_EQ(dies(et::kHusk, drawn({1})), (Drops{{it::kRottenFlesh, 1}}));
    EXPECT_EQ(dies(et::kHusk, drawn({1, 1}), mounted), (Drops{{it::kRottenFlesh, 1}, {it::kRabbitFoot, 1}}));
    EXPECT_EQ(dies(et::kHusk, drawn({1, 0}), mounted), (Drops{{it::kRottenFlesh, 1}}));
    EXPECT_EQ(dies(et::kZombie, drawn({1}), mounted), (Drops{{it::kRottenFlesh, 1}}));
    mounted.dead.vehicle = et::kZombieHorse;
    EXPECT_EQ(dies(et::kZombie, drawn({1, 1}), mounted).drops.size(), 2u);
    EXPECT_EQ(dies(et::kHusk, drawn({1}), mounted), (Drops{{it::kRottenFlesh, 1}}));
    // ...and a young one that a player kills on its chicken a disc, for certain: neither a grown one, nor on its feet, nor by a
    // fall.
    Death jockey;
    jockey.dead.vehicle = et::kChicken, jockey.dead.baby = true, jockey.by_player = true;
    EXPECT_EQ(dies(et::kZombie, drawn({1}, {0.5f}), jockey), (Drops{{it::kRottenFlesh, 1}, {it::kMusicDiscLavaChicken, 1}}));
    jockey.by_player = false;
    EXPECT_EQ(dies(et::kZombie, drawn({1}), jockey), (Drops{{it::kRottenFlesh, 1}}));
    jockey.by_player = true, jockey.dead.baby = false;
    EXPECT_EQ(dies(et::kZombie, drawn({1}, {0.5f}), jockey), (Drops{{it::kRottenFlesh, 1}}));
    jockey.dead.baby = true, jockey.dead.vehicle = ~0u;
    EXPECT_EQ(dies(et::kZombie, drawn({1}, {0.5f}), jockey), (Drops{{it::kRottenFlesh, 1}}));
}

TEST(Loot, WhatAFrogEatsGivesWhatTheFrogIs) {
    // entities/slime.json: of the smallest, one of two entries - nought to two slime balls (and more for looting), or, where
    // the source's entity is a frog, one of them and no draw. entities/magma_cube.json: of the smallest nothing, but where a
    // frog killed it the light of its kind: warm pearlescent, cold verdant, temperate ochre.
    Who frog;
    frog.type = et::kFrog;
    frog.living = true;
    Death eaten;
    eaten.killer = eaten.direct = &frog;
    EXPECT_EQ(dies(et::kSlime, {}, eaten), (Drops{{it::kSlimeBall, 1}}));
    EXPECT_EQ(dies(et::kMagmaCube, {}, eaten), (Drops{{it::kOchreFroglight, 1}}));
    frog.frog_variant = 1;
    EXPECT_EQ(dies(et::kMagmaCube, {}, eaten), (Drops{{it::kPearlescentFroglight, 1}}));
    EXPECT_EQ(dies(et::kSlime, {}, eaten), (Drops{{it::kSlimeBall, 1}}));
    frog.frog_variant = 2;
    EXPECT_EQ(dies(et::kMagmaCube, {}, eaten), (Drops{{it::kVerdantFroglight, 1}}));
    // Whoever else killed it is no frog, whatever kind of one it is said to be.
    Who wolf = frog;
    wolf.type = et::kWolf;
    Death bitten;
    bitten.killer = bitten.direct = &wolf;
    EXPECT_EQ(dies(et::kMagmaCube, {}, bitten), Drops{});
    EXPECT_EQ(dies(et::kSlime, drawn({0}), bitten), Drops{});
    // And a frog itself leaves nothing.
    EXPECT_EQ(dies(et::kFrog), Drops{});
}

TEST(Loot, WhatAMobGivesWhileItLives) {
    // The tables the game names for it (BuiltInLootTables): asked of the mob - its colour, its variant - and no more.
    namespace rows = proto::gen::loot;
    const auto gives = [](u32 table, Who who, World w) {
        static const ItemStack nothing;
        server::loot::Context ctx{world::kAir, &nothing, true, &w, block_above, next_float, next_int};
        ctx.who[0] = &who;
        Drop out[server::loot::kMaxDrops];
        const u32 n = server::loot::table_loot(ctx, table, out);
        Drops drops;
        for (u32 i = 0; i < n; ++i)
            if (out[i].count > 0) drops.emplace_back(out[i].item, out[i].count);
        EXPECT_EQ(w.int_at, w.ints.size()) << "int draws that were not made";
        return drops;
    };
    // Shears on a sheep: the table of its colour - one to three rolls, a wool each - and nothing of one that is shorn.
    Who sheep;
    sheep.type = et::kSheep;
    sheep.sheep_color = 4;
    EXPECT_EQ(gives(rows::kShearSheep, sheep, drawn({2})),
              (Drops{{it::kYellowWool, 1}, {it::kYellowWool, 1}, {it::kYellowWool, 1}}));
    EXPECT_EQ(gives(rows::kShearSheep, sheep, drawn({0})), (Drops{{it::kYellowWool, 1}}));
    sheep.sheared = true;
    EXPECT_EQ(gives(rows::kShearSheep, sheep, {}), Drops{});
    // ...on a mooshroom: five mushrooms of its colour (MushroomCow.Variant: red 0, brown 1).
    Who moo;
    moo.type = et::kMooshroom;
    EXPECT_EQ(gives(rows::kShearMooshroom, moo, {}), Drops(5, {it::kRedMushroom, 1}));
    moo.variant = 1;
    EXPECT_EQ(gives(rows::kShearMooshroom, moo, {}), Drops(5, {it::kBrownMushroom, 1}));
    // What a chicken lays: an egg of its variant's colour (the registry's ids: cold, temperate, warm).
    Who hen;
    hen.type = et::kChicken;
    hen.variant = proto::reg::chicken_variant::kTemperate;
    EXPECT_EQ(gives(rows::kChickenLay, hen, {}), (Drops{{it::kEgg, 1}}));
    hen.variant = proto::reg::chicken_variant::kWarm;
    EXPECT_EQ(gives(rows::kChickenLay, hen, {}), (Drops{{it::kBrownEgg, 1}}));
    hen.variant = proto::reg::chicken_variant::kCold;
    EXPECT_EQ(gives(rows::kChickenLay, hen, {}), (Drops{{it::kBlueEgg, 1}}));
}

TEST(Loot, AChargedCreeperTakesTheHeadOfWhatItKills) {
    // Creeper.killedEntity's table (BuiltInLootTables.CHARGED_CREEPER, charged_creeper/root): the head of five types,
    // asked of the type alone ("minecraft:entity_type" of one type - no tag: a husk is no zombie, a baby zombie is
    // one), with no draw; of every other type nothing.
    const auto head = [](u32 type, bool baby = false) {
        static const ItemStack nothing;
        World w;
        server::loot::Context ctx{world::kAir, &nothing, true, &w, block_above, next_float, next_int};
        Who who;
        who.type = type, who.living = true, who.baby = baby;
        ctx.who[0] = &who;
        Drop out[server::loot::kMaxDrops];
        const u32 n = server::loot::table_loot(ctx, proto::gen::loot::kChargedCreeper, out);
        Drops drops;
        for (u32 i = 0; i < n; ++i)
            if (out[i].count > 0) drops.emplace_back(out[i].item, out[i].count);
        return drops;
    };
    EXPECT_EQ(head(et::kZombie), (Drops{{it::kZombieHead, 1}}));
    EXPECT_EQ(head(et::kZombie, true), (Drops{{it::kZombieHead, 1}}));
    EXPECT_EQ(head(et::kSkeleton), (Drops{{it::kSkeletonSkull, 1}}));
    EXPECT_EQ(head(et::kWitherSkeleton), (Drops{{it::kWitherSkeletonSkull, 1}}));
    EXPECT_EQ(head(et::kCreeper), (Drops{{it::kCreeperHead, 1}}));
    EXPECT_EQ(head(et::kPiglin), (Drops{{it::kPiglinHead, 1}}));
    EXPECT_EQ(head(et::kHusk), Drops{});
    EXPECT_EQ(head(et::kStray), Drops{});
    EXPECT_EQ(head(et::kPiglinBrute), Drops{});
    EXPECT_EQ(head(et::kZombifiedPiglin), Drops{});
    EXPECT_EQ(head(et::kPig), Drops{});
    EXPECT_EQ(head(et::kPlayer), Drops{});
}

TEST(Loot, WhoKilledItDecidesWhatAMobGives) {
    Who player;
    player.type = et::kPlayer, player.living = true;
    const ItemStack plain(it::kIronSword, 1);
    player.mainhand = &plain;
    Death by_player;
    by_player.killer = by_player.direct = &player, by_player.by_player = true;

    // A zombie: rotten flesh; nothing of what only one that rode has; and to a player's hit, at a
    // chance of 0.025 - drawn only then - one of three by weight; a potato would be baked if the zombie burned.
    EXPECT_EQ(dies(et::kZombie, drawn({1})), (Drops{{it::kRottenFlesh, 1}}));
    EXPECT_EQ(dies(et::kZombie, drawn({1}, {0.03f}), by_player), (Drops{{it::kRottenFlesh, 1}}));
    EXPECT_EQ(dies(et::kZombie, drawn({1, 2}, {0.02f}), by_player), (Drops{{it::kRottenFlesh, 1}, {it::kPotato, 1}}));
    Death burning = by_player;
    burning.dead.on_fire = true;
    EXPECT_EQ(dies(et::kZombie, drawn({1, 2}, {0.02f}), burning), (Drops{{it::kRottenFlesh, 1}, {it::kBakedPotato, 1}}));
    EXPECT_EQ(dies(et::kZombie, drawn({1, 0}, {0.02f}), by_player), (Drops{{it::kRottenFlesh, 1}, {it::kIronIngot, 1}}));

    // Looting, in the killer's main hand: more of the plain drops - its level times a float drawn
    // between none and one, rounded - and a better chance (0.035 and a hundredth a level past the first).
    const ItemStack looting = enchanted(it::kIronSword, {{ench::kLooting, 3}});
    Who looter = player;
    looter.mainhand = &looting;
    Death looted;
    looted.killer = looted.direct = &looter, looted.by_player = true;
    EXPECT_EQ(dies(et::kZombie, drawn({1}, {0.5f, 0.06f}), looted), (Drops{{it::kRottenFlesh, 3}}));  // 1 + round(1.5)
    EXPECT_EQ(dies(et::kZombie, drawn({1, 1}, {0.1f, 0.05f}), looted), (Drops{{it::kRottenFlesh, 1}, {it::kCarrot, 1}}));
    // ...of a count below one it makes what it adds (ItemStack.grow counts an empty stack as none).
    EXPECT_EQ(dies(et::kWitherSkeleton, drawn({0, 0}, {0.4f, 0.0f, 0.9f}), looted), (Drops{{it::kCoal, 1}}));
    // Fire aspect in the hand that hit (#smelts_loot) cooks what a burning mob would give cooked.
    const ItemStack fire = enchanted(it::kIronSword, {{ench::kFireAspect, 1}});
    Who burner = player;
    burner.mainhand = &fire;
    Death burned;
    burned.killer = burned.direct = &burner, burned.by_player = true;
    EXPECT_EQ(dies(et::kPig, drawn({1}), burned), (Drops{{it::kCookedPorkchop, 2}}));

    // A stray: arrows and bones, and to a player an arrow of slowness - one at most, whatever looting adds.
    const Fell stray = dies(et::kStray, drawn({2, 0, 1}), by_player);
    EXPECT_EQ(stray, (Drops{{it::kArrow, 2}, {it::kTippedArrow, 1}}));
    EXPECT_EQ(stray.potions, (std::vector<u16>{0xFFFF, 16}));  // minecraft:slowness, by its place in the registry
    EXPECT_EQ(dies(et::kStray, drawn({2, 0})), (Drops{{it::kArrow, 2}}));
    EXPECT_EQ(dies(et::kStray, drawn({0, 0, 1}, {0.0f, 0.0f, 0.9f}), looted), (Drops{{it::kTippedArrow, 1}}));

    // A creeper a skeleton killed leaves a music disc: every disc of the tag an entry, one drawn.
    Who skeleton;
    skeleton.type = et::kSkeleton, skeleton.living = true;
    Death shot;
    shot.killer = &skeleton;
    EXPECT_EQ(dies(et::kCreeper, drawn({1})), (Drops{{it::kGunpowder, 1}}));
    EXPECT_EQ(dies(et::kCreeper, drawn({0, 1}), shot), (Drops{{it::kMusicDiscCat, 1}}));
    EXPECT_EQ(dies(et::kCreeper, drawn({0, 0}), shot), (Drops{{it::kMusicDisc13, 1}}));

    // A guardian: a shard, then cod, crystals or nothing by weight (2, 2, 1); and to a player, by
    // chance, what is fished - another table, of fish by weight - cooked if the guardian burned.
    EXPECT_EQ(dies(et::kGuardian, drawn({1, 4})), (Drops{{it::kPrismarineShard, 1}}));
    EXPECT_EQ(dies(et::kGuardian, drawn({0, 0})), (Drops{{it::kCod, 1}}));
    EXPECT_EQ(dies(et::kGuardian, drawn({0, 3, 60}, {0.01f}), by_player),
              (Drops{{it::kPrismarineCrystals, 1}, {it::kSalmon, 1}}));
    EXPECT_EQ(dies(et::kGuardian, drawn({0, 4, 60}, {0.01f}), burning), (Drops{{it::kCookedSalmon, 1}}));
    // An elder: the fish weighs three; to a player a wet sponge, for certain; and to anybody one time in five the template of a
    // tide.
    EXPECT_EQ(dies(et::kElderGuardian, drawn({2, 2, 3})), (Drops{{it::kPrismarineShard, 2}, {it::kCod, 1}}));
    EXPECT_EQ(dies(et::kElderGuardian, drawn({0, 5, 4})), (Drops{{it::kTideArmorTrimSmithingTemplate, 1}}));
    EXPECT_EQ(dies(et::kElderGuardian, drawn({0, 4, 3}, {0.5f}), by_player),
              (Drops{{it::kPrismarineCrystals, 1}, {it::kWetSponge, 1}}));
    EXPECT_EQ(dies(et::kElderGuardian, drawn({0, 5, 60, 4}, {0.01f}), by_player),
              (Drops{{it::kWetSponge, 1}, {it::kSalmon, 1}, {it::kTideArmorTrimSmithingTemplate, 1}}));
}

// EnchantmentEffectComponents.PREVENT_EQUIPMENT_DROP: the curse of vanishing has it, beside whatever else is on the piece.
TEST(Loot, WhatIsLeftToNobody) {
    using server::loot::never_drops;
    EXPECT_TRUE(never_drops(enchanted(it::kIronHelmet, {{ench::kVanishingCurse, 1}})));
    EXPECT_TRUE(never_drops(enchanted(it::kIronHelmet, {{ench::kProtection, 2}, {ench::kVanishingCurse, 1}})));
    EXPECT_FALSE(never_drops(enchanted(it::kIronHelmet, {{ench::kBindingCurse, 1}, {ench::kProtection, 2}})));
    EXPECT_FALSE(never_drops(ItemStack(it::kIronHelmet, 1)));
    EXPECT_FALSE(never_drops({}));
}

// ---------------------------------------------------------------------------- what a mob is made with

namespace {

namespace eq = item::equip;
namespace equipment = server::equipment;

// The draws of Mob.populateDefaultEquipmentSlots and of a provider, as loot::Draws asks them.
i32 draws_int(void* user, i32 bound) { return static_cast<i32>(next_int(user, static_cast<u32>(bound))); }
server::loot::Draws draws_of(World& w) { return {&w, draws_int, next_float}; }

std::vector<u32> armour(float special, bool hard, u32 worn, World w) {
    u32 out[eq::kCount];
    equipment::draw_armor(draws_of(w), special, hard, worn, out);
    EXPECT_EQ(w.float_at, w.floats.size()) << "float draws that were not made";
    EXPECT_EQ(w.int_at, w.ints.size()) << "int draws that were not made";
    return {out[eq::kHead], out[eq::kChest], out[eq::kLegs], out[eq::kFeet]};
}

std::vector<float> chances_of(const nbt_bytes::Bytes& compound_payload) {
    const nbt_bytes::Bytes bytes = nbt_bytes::root(10, compound_payload);
    nbt::Doc doc;
    EXPECT_EQ(doc.parse(bytes, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
    float out[eq::kCount];
    equipment::read_drop_chances(doc.root().get("drop_chances"), out);
    return {out, out + eq::kCount};
}

}  // namespace

// Mob.getEquipmentForSlot: six tiers of four pieces; nothing for a hand, nor past the sixth tier.
TEST(MobEquipment, ATierIsAPieceForEachSlot) {
    EXPECT_EQ(equipment::armor_for(eq::kHead, 0), it::kLeatherHelmet);
    EXPECT_EQ(equipment::armor_for(eq::kChest, 1), it::kCopperChestplate);
    EXPECT_EQ(equipment::armor_for(eq::kLegs, 2), it::kGoldenLeggings);
    EXPECT_EQ(equipment::armor_for(eq::kFeet, 3), it::kChainmailBoots);
    EXPECT_EQ(equipment::armor_for(eq::kHead, 4), it::kIronHelmet);
    EXPECT_EQ(equipment::armor_for(eq::kFeet, 5), it::kDiamondBoots);
    EXPECT_EQ(equipment::armor_for(eq::kFeet, 6), equipment::kNoItem);
    EXPECT_EQ(equipment::armor_for(eq::kMainhand, 0), equipment::kNoItem);
    EXPECT_EQ(equipment::armor_for(eq::kBody, 0), equipment::kNoItem);
}

// Mob.populateDefaultEquipmentSlots: one draw against 0.15 times the multiplier; a tier of nextInt(3) and three draws
// that each make it one better; the head always, then each slot after a draw that may stop the rest.
TEST(MobEquipment, ArmourIsDrawnHeadFirstAndStopsByChance) {
    const u32 none = equipment::kNoItem;
    // Nought times anything: one draw, nothing (0.0 < 0.0 is not).
    EXPECT_EQ(armour(0.0f, true, 0, {.floats = {0.0f}}), (std::vector<u32>{none, none, none, none}));
    EXPECT_EQ(armour(1.0f, true, 0, {.floats = {0.15f}}), (std::vector<u32>{none, none, none, none}));
    // Gold (1 and one more), on hard: chest goes on (0.5 is not below 0.1), legs stop (0.05).
    EXPECT_EQ(armour(1.0f, true, 0, {.floats = {0.149f, 0.5f, 0.1f, 0.5f, 0.5f, 0.05f}, .ints = {1}}),
              (std::vector<u32>{it::kGoldenHelmet, it::kGoldenChestplate, none, none}));
    // ...where it is not hard a draw of 0.2 stops it too; the head, the first, is given with no draw.
    EXPECT_EQ(armour(1.0f, false, 0, {.floats = {0.1f, 0.5f, 0.5f, 0.5f, 0.2f}, .ints = {0}}),
              (std::vector<u32>{it::kLeatherHelmet, none, none, none}));
    // Diamond, all four: no draw stops it; a head that holds something keeps it, and is passed as the first.
    EXPECT_EQ(armour(0.5f, true, 1u << eq::kHead, {.floats = {0.07f, 0.1f, 0.1f, 0.1f, 0.1f, 0.1f, 0.1f}, .ints = {2}}),
              (std::vector<u32>{none, it::kDiamondChestplate, it::kDiamondLeggings, it::kDiamondBoots}));
}

// EnchantmentsByCostWithDifficulty.enchant of MOB_SPAWN_EQUIPMENT (min_cost 5, max_cost_span 17): the cost is drawn
// between 5 and 5 + (int) (multiplier * 17) - one value where the multiplier is nought - then selectEnchantment.
TEST(MobEquipment, WhatIsMadeIsEnchantedByCostAndDifficulty) {
    namespace rows = proto::gen::loot;
    EXPECT_EQ(rows::kMobSpawnMinCost, 5);
    EXPECT_EQ(rows::kMobSpawnCostSpan, 17);
    EXPECT_EQ(rows::kLists[rows::kMobSpawnEquipment].n, 36u);  // #on_mob_spawn_equipment: #non_treasure's 36
    server::loot::Chosen got[server::loot::kMostChosen], want[server::loot::kMostChosen];
    // What has no ENCHANTABLE: the cost, and no more.
    World bare{.ints = {3}};
    EXPECT_EQ(equipment::spawn_enchantments(draws_of(bare), it::kStick, 0, 1.0f, got), 0u);
    EXPECT_EQ(bare.bounds, (std::vector<u32>{18}));
    // An iron helmet (ENCHANTABLE 9) at a multiplier of a half: a cost of 5 + 3 of nextInt(9) - then the same draws as
    // selectEnchantment's own at that cost.
    const World scripted{.floats = {0.5f, 0.5f}, .ints = {3, 1, 0, 0, 49}};
    World a = scripted, b = scripted;
    const u32 n = equipment::spawn_enchantments(draws_of(a), it::kIronHelmet, 9, 0.5f, got);
    EXPECT_EQ(a.bounds.front(), 9u);
    b.int_at = 1;
    const u32 m = server::loot::select_enchantments(draws_of(b), it::kIronHelmet, 9, 8, rows::kMobSpawnEquipment, want);
    ASSERT_EQ(n, m);
    ASSERT_GT(n, 0u);
    for (u32 k = 0; k < n; ++k) {
        EXPECT_EQ(got[k].enchantment, want[k].enchantment);
        EXPECT_EQ(got[k].level, want[k].level);
    }
    EXPECT_EQ(a.int_at, b.int_at);
}

// SpecialDates.isHalloween: the 31st of October, and no other day.
TEST(MobEquipment, HalloweenIsTheLastOfOctober) {
    std::tm t{};
    t.tm_mon = 9, t.tm_mday = 31;
    EXPECT_TRUE(equipment::halloween(t));
    t.tm_mday = 30;
    EXPECT_FALSE(equipment::halloween(t));
    t.tm_mon = 11, t.tm_mday = 31;
    EXPECT_FALSE(equipment::halloween(t));
    t.tm_mon = 10, t.tm_mday = 1;
    EXPECT_FALSE(equipment::halloween(t));
}

// DropChances.CODEC: slots by name to a float of nought up to Float.MAX_VALUE; an entry that does not read is passed
// over, and every slot it does not name is 0.085.
TEST(MobEquipment, DropChancesAreReadAsTheirCodecReadsThem) {
    using namespace nbt_bytes;
    const float d = entity::kDefaultDropChance;
    const auto f32 = [](std::string_view name, float v) { return entry(5, name, be32(std::bit_cast<u32>(v))); };
    const auto f64 = [](std::string_view name, double v) { return entry(6, name, be64(std::bit_cast<u64>(v))); };
    // (mainhand, offhand, feet, legs, chest, head, body, saddle)
    EXPECT_EQ(chances_of(compound({})), (std::vector<float>(8, d)));
    EXPECT_EQ(chances_of(compound({s("drop_chances", "head")})), (std::vector<float>(8, d)));
    EXPECT_EQ(chances_of(compound({c("drop_chances", {f32("head", 0.0f), f32("mainhand", 2.0f), b("feet", 1)})})),
              (std::vector<float>{2.0f, d, 1.0f, d, d, 0.0f, d, d}));
    // Below nought, minus nought, a NaN, past the largest float (a double of 1e300 is infinity as a float), a word
    // that is no number, a name that is no slot: passed over, and the rest read.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    EXPECT_EQ(
        chances_of(compound({c("drop_chances", {f32("head", -0.5f), f32("chest", -0.0f), f32("legs", nan), f64("feet", 1e300),
                                                s("body", "1"), f32("hat", 1.0f), f32("saddle", 0.25f)})})),
        (std::vector<float>{d, d, d, d, d, d, d, 0.25f}));
    // A long, an int and a double as Number.floatValue hands them out.
    EXPECT_EQ(chances_of(compound({c("drop_chances", {entry(4, "offhand", be64(3)), i("legs", 7), f64("chest", 0.1)})})),
              (std::vector<float>{d, 3.0f, d, 7.0f, static_cast<float>(0.1), d, d, d}));
}
