// SPDX-License-Identifier: GPL-3.0-or-later
// Natural spawning, of what asks no game: the table of the chunks about the players
// (DistanceManager.naturalSpawnChunkCounter), and the generated rows against what the 26.3 jar says of a few
// types and blocks (SpawnPlacements.<clinit>, MobCategory, Blocks.<clinit>, the biomes' files) - read there
// by hand, not by the generator.
#include <gtest/gtest.h>

#include <array>
#include <cstdio>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <utility>

#include "members.hpp"
#include "proto/frame.hpp"
#include "server/mobs/spawning.hpp"
#include "world/biomes.hpp"
#include "world/block.hpp"
#include "world/chunk.hpp"
#include "world/dimension.hpp"
#include "worldgen/structure.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_SPAWNING_HPP

namespace {

namespace sp = proto::gen::spawning;
namespace entity_type = proto::gen::entity_type;
namespace block = proto::gen::block;

TEST(Spawning, TheAreaCountsAChunkOnceHoweverManyPlayersHaveIt) {
    server::SpawnArea area;
    EXPECT_EQ(area.size(), 0u);
    EXPECT_EQ(area.find(0, 0), nullptr);
    for (i32 z = -8; z <= 8; ++z)
        for (i32 x = -8; x <= 8; ++x) area.add(x, z);
    EXPECT_EQ(area.size(), 289u);  // one player: NaturalSpawner.MAGIC_NUMBER
    for (i32 z = -8; z <= 8; ++z)
        for (i32 x = -4; x <= 12; ++x) area.add(x, z);  // a second, four chunks east
    EXPECT_EQ(area.size(), 289u + 4 * 17);
    ASSERT_NE(area.find(0, 0), nullptr);
    EXPECT_EQ(area.find(0, 0)->players, 2u);
    EXPECT_EQ(area.find(-8, 8)->players, 1u);
    EXPECT_EQ(area.find(13, 0), nullptr);
    for (i32 z = -8; z <= 8; ++z)
        for (i32 x = -8; x <= 8; ++x) area.remove(x, z);
    EXPECT_EQ(area.size(), 289u);
    EXPECT_EQ(area.find(-8, 8), nullptr);
    EXPECT_EQ(area.find(12, -8)->players, 1u);
}

// What may come in a chunk by itself, by category: what its biomes list, each section's one or a palette's many, and what a
// structure in it does. No biome of the nether or of the end lists a bat (data/minecraft/worldgen/biome/*.json: `ambient`), so
// none is looked for there - a category nothing fills is tried in every chunk on every tick.
TEST(Spawning, ACategoryIsTriedWhereAChunkListsIt) {
    namespace biome = proto::reg::worldgen_biome;
    const auto chunk = std::make_unique<world::Chunk>();
    chunk->sections_count = 4;
    const auto of = [&](u32 id) {
        for (u32 s = 0; s < chunk->sections_count; ++s) chunk->biome[s] = static_cast<u16>(id);
        return server::natural_categories(*chunk);
    };
    constexpr u32 kBats = 1u << sp::kAmbient, kMonsters = 1u << sp::kMonster, kAnimals = 1u << sp::kCreature;
    EXPECT_EQ(of(biome::kPlains) & (kBats | kMonsters | kAnimals), kBats | kMonsters | kAnimals);
    EXPECT_EQ(of(biome::kNetherWastes) & (kBats | kMonsters), kMonsters);
    EXPECT_EQ(of(biome::kCrimsonForest) & kBats, 0u);
    EXPECT_EQ(of(biome::kTheEnd), kMonsters);
    EXPECT_EQ(of(biome::kDeepDark), 0u);
    EXPECT_EQ(of(0xFFFF), 0u) << "a biome there is none of";
    // One section that is of another; and one that is of several.
    of(biome::kTheEnd);
    chunk->biome[2] = biome::kPlains;
    EXPECT_EQ(server::natural_categories(*chunk) & kBats, kBats);
    of(biome::kTheEnd);
    std::array<world::BiomeSection, 4> many{};
    std::vector<u16> ids(world::kSectionVolume, biome::kTheEnd);
    ids[4095] = biome::kPlains;
    world::ChunkArena arena;
    many[3] = world::pack_biomes(ids.data(), chunk->biome[3], [&](usize bytes) { return arena.alloc(bytes); });
    ASSERT_EQ(many[3].count, 2);
    chunk->biomes = many.data();
    EXPECT_EQ(server::natural_categories(*chunk) & kBats, kBats);
    many[3] = {};
    EXPECT_EQ(server::natural_categories(*chunk), kMonsters);
    // A fortress has monsters of its own, whatever the biome is.
    of(biome::kDeepDark);
    world::StructureBox box{sp::kFortress, 0, 0xF0, 0xF0, 0, 10};
    chunk->structure_boxes.bytes = reinterpret_cast<u8*>(&box), chunk->structure_boxes.len = sizeof box;
    EXPECT_EQ(server::natural_categories(*chunk), kMonsters);
    chunk->structure_boxes = {}, chunk->biomes = nullptr;
}

// Against a map, through enough players that come, move and go for the table to grow and its holes to close.
TEST(Spawning, TheAreaIsWhatAMapWouldBe) {
    server::SpawnArea area;
    std::map<std::pair<i32, i32>, u32> want;
    u64 seed = 0x9E3779B97F4A7C15ull;
    const auto draw = [&](u32 bound) {
        seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17;
        return static_cast<u32>(seed >> 33) % bound;
    };
    struct At {
        i32 x, z;
        bool in;
    } players[40] = {};
    const auto square = [&](const At& p, bool add) {
        for (i32 z = p.z - 8; z <= p.z + 8; ++z) {
            for (i32 x = p.x - 8; x <= p.x + 8; ++x) {
                if (add) {
                    area.add(x, z);
                    ++want[{x, z}];
                } else {
                    area.remove(x, z);
                    if (--want[{x, z}] == 0) want.erase({x, z});
                }
            }
        }
    };
    for (u32 step = 0; step < 600; ++step) {
        At& p = players[draw(40)];
        if (p.in) square(p, false);
        p.in = draw(5) != 0;
        if (p.in) {
            p.x = static_cast<i32>(draw(200)) - 100, p.z = static_cast<i32>(draw(200)) - 100;
            square(p, true);
        }
        ASSERT_EQ(area.size(), want.size()) << "step " << step;
    }
    for (const auto& [at, count] : want) {
        server::SpawnArea::Cell* cell = area.find(at.first, at.second);
        ASSERT_NE(cell, nullptr) << at.first << ", " << at.second;
        EXPECT_EQ(cell->players, count);
    }
    u32 held = 0;
    for (const server::SpawnArea::Cell& c : area.cells()) held += c.players != 0;
    EXPECT_EQ(held, want.size());
}

TEST(Spawning, TheCategoriesAreMobCategorys) {
    // "MONSTER = new MobCategory("MONSTER", 0, "monster", "MO", 70, false, false, 128)" and the others.
    EXPECT_EQ(sp::kMonster, 0u);
    EXPECT_EQ(sp::kCategory[sp::kMonster].max, 70);
    EXPECT_FALSE(sp::kCategory[sp::kMonster].friendly);
    EXPECT_FALSE(sp::kCategory[sp::kMonster].persistent);
    EXPECT_EQ(sp::kCategory[sp::kCreature].max, 10);
    EXPECT_TRUE(sp::kCategory[sp::kCreature].friendly);
    EXPECT_TRUE(sp::kCategory[sp::kCreature].persistent);
    EXPECT_EQ(sp::kCategory[sp::kAmbient].max, 15);
    EXPECT_EQ(sp::kCategory[sp::kWaterAmbient].max, 20);
    EXPECT_EQ(sp::kCategory[sp::kWaterAmbient].despawn_distance, 64);
    EXPECT_EQ(sp::kCategory[sp::kMonster].despawn_distance, 128);
    EXPECT_EQ(sp::kMisc, 7u);
}

TEST(Spawning, ATypeIsPutWhereSpawnPlacementsPutsIt) {
    const sp::Type& zombie = sp::kTypes[entity_type::kZombie];
    EXPECT_EQ(zombie.category, sp::kMonster);
    EXPECT_EQ(zombie.placement, sp::kOnGround);
    EXPECT_EQ(zombie.rule, sp::kRuleMonster);  // Monster::checkMonsterSpawnRules
    EXPECT_EQ(zombie.walk, sp::kWalkMonster);  // Monster.getWalkTargetValue
    EXPECT_EQ(zombie.cluster, 4);              // Mob.getMaxSpawnClusterSize
    EXPECT_FALSE(zombie.flags & sp::kFar);     // a monster: not beyond its despawn distance
    EXPECT_FALSE(zombie.flags & sp::kPeaceful);
    EXPECT_TRUE(zombie.flags & sp::kNatural);
    EXPECT_FLOAT_EQ(zombie.width, 0.6f);
    EXPECT_FLOAT_EQ(zombie.height, 1.95f);

    const sp::Type& cow = sp::kTypes[entity_type::kCow];
    EXPECT_EQ(cow.category, sp::kCreature);
    EXPECT_EQ(cow.rule, sp::kRuleBrightOn);  // Animal::checkAnimalSpawnRules: #animals_spawnable_on
    EXPECT_EQ(members_of(cow.on), std::vector<u32>{world::block_of(block::kGrassBlock)});
    EXPECT_EQ(cow.walk, sp::kWalkAnimal);
    EXPECT_TRUE(cow.flags & sp::kFar);
    EXPECT_TRUE(cow.flags & sp::kPeaceful);

    const sp::Type& mooshroom = sp::kTypes[entity_type::kMooshroom];
    EXPECT_EQ(members_of(mooshroom.on), std::vector<u32>{world::block_of(block::kMycelium)});  // #mooshrooms_spawnable_on
    EXPECT_EQ(mooshroom.walk, sp::kWalkMooshroom);

    EXPECT_EQ(sp::kTypes[entity_type::kHusk].rule, sp::kRuleSurfaceMonster);
    EXPECT_EQ(sp::kTypes[entity_type::kWolf].cluster, 8);   // Wolf.getMaxSpawnClusterSize
    EXPECT_EQ(sp::kTypes[entity_type::kHorse].cluster, 6);  // AbstractHorse's
    EXPECT_EQ(sp::kTypes[entity_type::kOcelot].heightmap, sp::kMotionBlocking);
    EXPECT_EQ(sp::kTypes[entity_type::kSquid].placement, sp::kInWater);
    // Every rule SpawnPlacements registers is entered (a slime's chunks, a bat's dark, a drowned's water, ...), and
    // every class's answer of a place: what spawns where and how.
    EXPECT_EQ(sp::kTypes[entity_type::kSlime].rule, sp::kRuleSlime);
    EXPECT_EQ(sp::kTypes[entity_type::kBat].rule, sp::kRuleBat);
    EXPECT_EQ(sp::kTypes[entity_type::kDrowned].rule, sp::kRuleDrowned);
    EXPECT_EQ(sp::kTypes[entity_type::kSilverfish].rule, sp::kRuleAloneMonster);  // as an endermite's
    EXPECT_EQ(sp::kTypes[entity_type::kEndermite].rule, sp::kRuleAloneMonster);
    EXPECT_EQ(sp::kTypes[entity_type::kPillager].rule, sp::kRulePatrolling);
    EXPECT_EQ(sp::kTypes[entity_type::kSulfurCube].rule, sp::kRuleNone);  // ("return 1;")
    EXPECT_EQ(sp::kTypes[entity_type::kEnderman].walk, sp::kWalkNone);    // Enderman.getWalkTargetValue: nought
    EXPECT_EQ(sp::kTypes[entity_type::kBee].walk, sp::kWalkBee);
    EXPECT_EQ(sp::kTypes[entity_type::kStrider].walk, sp::kWalkStrider);
    EXPECT_EQ(sp::kTypes[entity_type::kElderGuardian].walk, sp::kWalkGuardian);  // Guardian's, a class up
    EXPECT_EQ(sp::kTypes[entity_type::kZombie].obstruction, sp::kObstructDefault);
    EXPECT_EQ(sp::kTypes[entity_type::kZombifiedPiglin].obstruction, sp::kObstructDefault);  // the two the other way round
    EXPECT_EQ(sp::kTypes[entity_type::kDolphin].obstruction, sp::kObstructUnobstructed);
    EXPECT_EQ(sp::kTypes[entity_type::kIronGolem].obstruction, sp::kObstructIronGolem);
    EXPECT_EQ(sp::kTypes[entity_type::kOcelot].obstruction, sp::kObstructOcelot);
    EXPECT_EQ(sp::kTypes[entity_type::kRavager].obstruction, sp::kObstructNoLiquid);
    EXPECT_EQ(sp::kTypes[entity_type::kWarden].obstruction, sp::kObstructWarden);
    // A type's exact class: the boats of every wood are one Boat, a horse and a donkey are not one.
    EXPECT_EQ(sp::kTypes[entity_type::kOakBoat].klass, sp::kTypes[entity_type::kBirchBoat].klass);
    EXPECT_NE(sp::kTypes[entity_type::kOakBoat].klass, sp::kTypes[entity_type::kOakChestBoat].klass);
    EXPECT_NE(sp::kTypes[entity_type::kHorse].klass, sp::kTypes[entity_type::kDonkey].klass);
    // A school is as many as follow one (AbstractSchoolingFish.getMaxSpawnClusterSize: getMaxSchoolSize) - a salmon's
    // five, another's the eight of every fish -, and a tropical fish of no common kind ends its group (isMaxGroupSizeReached:
    // SpawnGroup::full).
    for (const auto& [type, cluster] : {std::pair{entity_type::kCod, 8},
                                        {entity_type::kTropicalFish, 8},
                                        {entity_type::kPufferfish, 8},
                                        {entity_type::kSalmon, 5}}) {
        EXPECT_TRUE(sp::kTypes[type].flags & sp::kNatural) << type;
        EXPECT_EQ(sp::kTypes[type].cluster, cluster) << type;
        EXPECT_NE(proto::gen::mobs::kMobOf[type], proto::gen::mobs::kNoMob) << type;
        EXPECT_FALSE(proto::gen::mobs::kMobs[proto::gen::mobs::kMobOf[type]].stays)
            << type;  // (AbstractFish's hook says who does)
    }
    EXPECT_TRUE(sp::kTypes[entity_type::kBat].flags & sp::kNatural);
    // A polar bear spawns now that it has a mind (spawning.cpp's `natural`: both): its rule,
    // PolarBear.checkPolarBearSpawnRules, was entered before it.
    EXPECT_TRUE(sp::kTypes[entity_type::kPolarBear].flags & sp::kNatural);
    EXPECT_NE(proto::gen::mobs::kMobOf[entity_type::kPolarBear], proto::gen::mobs::kNoMob);
    // No Mob at all.
    EXPECT_EQ(sp::kTypes[entity_type::kItem].category, sp::kMisc);
    EXPECT_FALSE(sp::kTypes[entity_type::kItem].flags & (sp::kMob | sp::kNatural));
}

// Hoglin.checkHoglinSpawnRules ("!level.getBlockState(pos.below()).is(Blocks.NETHER_WART_BLOCK)"), and what the crimson
// forest's row says of it: weight 9 in groups of three and four.
TEST(Spawning, AHoglinSpawnsInTheCrimsonForest) {
    const sp::Type& hoglin = sp::kTypes[entity_type::kHoglin];
    EXPECT_NE(proto::gen::mobs::kMobOf[entity_type::kHoglin], proto::gen::mobs::kNoMob);  // it has a mind ...
    EXPECT_TRUE(hoglin.flags & sp::kNatural);                                             // ... and its rule is entered
    EXPECT_EQ(hoglin.rule, sp::kRuleNotOnWart);
    EXPECT_EQ(hoglin.walk, sp::kWalkHoglin);
    EXPECT_EQ(hoglin.category, sp::kMonster);
    EXPECT_FALSE(hoglin.flags & sp::kPeaceful);
    EXPECT_FALSE(hoglin.flags & sp::kFar);
    EXPECT_EQ(hoglin.cluster, 4);
    const sp::List& list = sp::kSpawns[proto::reg::worldgen_biome::kCrimsonForest][sp::kMonster];
    u32 found = 0;
    for (u32 i = 0; i < list.count; ++i) {
        const sp::Entry& e = sp::kEntries[list.first + i];
        if (e.type != entity_type::kHoglin) continue;
        ++found;
        EXPECT_EQ(e.weight, 9);
        EXPECT_EQ(e.min, 3);
        EXPECT_EQ(e.max, 4);
    }
    EXPECT_EQ(found, 1u);
}

TEST(Spawning, ABlockSaysWhoSpawnsOnItAndWhoMayStandInIt) {
    const auto bits = [](world::BlockState s) { return sp::kState[s]; };
    // The default: a sturdy top that gives little light - stone, grass. Bedrock, glass: "isValidSpawn(Blocks::never)".
    EXPECT_EQ(bits(block::kStone) & sp::kSpawnSet, sp::kSetAll);
    EXPECT_EQ(bits(block::kGrassBlock) & sp::kSpawnSet, sp::kSetAll);
    EXPECT_EQ(bits(block::kBedrock) & sp::kSpawnSet, sp::kSetNone);
    EXPECT_EQ(bits(block::kGlass) & sp::kSpawnSet, sp::kSetNone);
    EXPECT_EQ(bits(block::kAir) & sp::kSpawnSet, sp::kSetNone);
    EXPECT_EQ(bits(block::kGlowstone) & sp::kSpawnSet, sp::kSetNone);  // light 15
    EXPECT_EQ(bits(block::kSoulSand) & sp::kSpawnSet, sp::kSetAll);    // "isValidSpawn(Blocks::always)"
    // Leaves: an ocelot and a parrot ("Blocks::ocelotOrParrot"). Ice: a polar bear.
    const auto set_of = [&](world::BlockState s) {
        const sp::Span span = sp::kSpawnSets[bits(s) & sp::kSpawnSet];
        return std::vector<u16>(sp::kSetTypes + span.first, sp::kSetTypes + span.first + span.count);
    };
    EXPECT_EQ(set_of(block::kOakLeaves), (std::vector<u16>{entity_type::kOcelot, entity_type::kParrot}));
    EXPECT_EQ(set_of(block::kIce), (std::vector<u16>{entity_type::kPolarBear}));
    // What a mob may be in: air, grass that is short - no stone, no water, no rail, no button's signal.
    EXPECT_TRUE(bits(block::kAir) & sp::kEmpty);
    EXPECT_TRUE(bits(block::kShortGrass) & sp::kEmpty);
    EXPECT_FALSE(bits(block::kStone) & sp::kEmpty);
    EXPECT_FALSE(bits(block::kWater) & sp::kEmpty);
    EXPECT_FALSE(bits(block::kRail) & sp::kEmpty);           // #prevent_mob_spawning_inside
    EXPECT_FALSE(bits(block::kRedstoneTorch) & sp::kEmpty);  // isSignalSource
    // What burns, what hurts.
    EXPECT_TRUE(bits(block::kFire) & sp::kBurning);
    EXPECT_TRUE(bits(block::kLava) & sp::kBurning);
    EXPECT_TRUE(bits(block::kMagmaBlock) & sp::kBurning);
    EXPECT_TRUE(bits(block::kCampfire) & sp::kBurning);  // the default state: lit
    EXPECT_FALSE(bits(block::kStone) & sp::kBurning);
    EXPECT_TRUE(bits(block::kCactus) & sp::kHurting);
    EXPECT_TRUE(bits(block::kSweetBerryBush) & sp::kHurting);
    EXPECT_FALSE(bits(block::kAir) & (sp::kBurning | sp::kHurting));
    // Where a start may not be, and what ON_GROUND steps down through.
    EXPECT_TRUE(bits(block::kStone) & sp::kConductor);
    EXPECT_FALSE(bits(block::kAir) & sp::kConductor);
    EXPECT_FALSE(bits(block::kGlass) & sp::kConductor);
    EXPECT_TRUE(bits(block::kShortGrass) & sp::kLandPath);
    EXPECT_FALSE(bits(block::kStone) & sp::kLandPath);
}

// Blocks.<clinit>: "new InfestedBlock(STONE, p)", ... "new InfestedRotatedPillarBlock(DEEPSLATE, p)" - each infested
// block and its host, by host (InfestedBlock.infestedStateByHost and hostStateByInfested go by these), and the two of a
// pair have as many states.
TEST(Spawning, AnInfestedBlockStandsForItsHost) {
    const auto id = [](world::BlockState s) { return static_cast<u16>(world::block_of(s)); };
    const std::vector<std::pair<u16, u16>> listed = {
        {id(block::kStone), id(block::kInfestedStone)},
        {id(block::kCobblestone), id(block::kInfestedCobblestone)},
        {id(block::kStoneBricks), id(block::kInfestedStoneBricks)},
        {id(block::kMossyStoneBricks), id(block::kInfestedMossyStoneBricks)},
        {id(block::kCrackedStoneBricks), id(block::kInfestedCrackedStoneBricks)},
        {id(block::kChiseledStoneBricks), id(block::kInfestedChiseledStoneBricks)},
        {id(block::kDeepslate), id(block::kInfestedDeepslate)},
    };
    std::vector<std::pair<u16, u16>> table;
    for (const sp::Infested& pair : sp::kInfested) table.emplace_back(pair.host, pair.infested);
    EXPECT_EQ(table, listed);
    for (const sp::Infested& pair : sp::kInfested)
        EXPECT_EQ(world::block_info(pair.host).state_count, world::block_info(pair.infested).state_count) << pair.host;
    EXPECT_EQ(world::block_info(id(block::kDeepslate)).state_count, 3u);  // axis
}

// data/minecraft/worldgen/structure/*.json, "spawn_overrides", as they stand in the jar: six structures of the fifty-two say
// themselves what spawns in them, by category - in their pieces, or in the box around all of these.
TEST(Spawning, AStructureSpawnsWhatItsFileSays) {
    const auto of = [](std::string_view name) {
        const u32 structure = worldgen::find_structure(name);
        EXPECT_LT(structure, sp::kStructures) << name;
        EXPECT_NE(sp::kOverrideOf[structure], sp::kNoOverride) << name;
        return sp::kOverrides[sp::kOverrideOf[structure]];
    };
    using Row = std::array<int, 4>;  // a type, its weight, how many at a time
    struct Want {
        std::string_view structure;
        u8 box;
        std::map<u32, std::vector<Row>> lists;
    };
    const Want wants[] = {
        {"fortress",
         sp::kPieceBox,
         {{sp::kMonster,
           {{entity_type::kBlaze, 10, 2, 3},
            {entity_type::kZombifiedPiglin, 5, 4, 4},
            {entity_type::kWitherSkeleton, 8, 5, 5},
            {entity_type::kSkeleton, 2, 5, 5},
            {entity_type::kMagmaCube, 3, 4, 4}}}}},
        {"monument",
         sp::kWholeBox,
         {{sp::kMonster, {{entity_type::kGuardian, 1, 2, 4}}}, {sp::kAxolotls, {}}, {sp::kUndergroundWaterCreature, {}}}},
        {"pillager_outpost", sp::kWholeBox, {{sp::kMonster, {{entity_type::kPillager, 1, 1, 1}}}}},
        {"swamp_hut",
         sp::kPieceBox,
         {{sp::kMonster, {{entity_type::kWitch, 1, 1, 1}}}, {sp::kCreature, {{entity_type::kCat, 1, 1, 1}}}}},
        {"ancient_city", sp::kWholeBox, {{0, {}}, {1, {}}, {2, {}}, {3, {}}, {4, {}}, {5, {}}, {6, {}}, {7, {}}}},
        {"trial_chambers", sp::kPieceBox, {{0, {}}, {1, {}}, {2, {}}, {3, {}}, {4, {}}, {5, {}}, {6, {}}, {7, {}}}},
    };
    for (const Want& want : wants) {
        const sp::Override* const own = of(want.structure);
        for (u32 c = 0; c < sp::kCategories; ++c) {
            const auto it = want.lists.find(c);
            EXPECT_EQ(own[c].box, it == want.lists.end() ? sp::kNoBox : want.box) << want.structure << ", category " << c;
            std::vector<Row> rows;
            int total = 0;
            for (u32 i = 0; i < own[c].list.count; ++i) {
                const sp::Entry& e = sp::kEntries[own[c].list.first + i];
                rows.push_back({e.type, e.weight, e.min, e.max});
                total += e.weight;
            }
            EXPECT_EQ(rows, it == want.lists.end() ? std::vector<Row>{} : it->second) << want.structure << ", category " << c;
            EXPECT_EQ(own[c].list.total, static_cast<unsigned>(total));
        }
    }
    u32 without = 0;
    for (const u16 row : sp::kOverrideOf) without += row == sp::kNoOverride;
    EXPECT_EQ(without, sp::kStructures - std::size(wants));
    EXPECT_EQ(sp::kFortress, worldgen::find_structure("fortress"));
}

// NaturalSpawner.mobsAt: a fortress's monsters come in its pieces, and on nether bricks anywhere in the box around them; a
// hut's witch and its cat each by their category; in a trial chamber there is a list, and nothing on it. Everything else is
// the biome's: null.
TEST(Spawning, AChunkIsAskedWhatItsStructuresSpawn) {
    const u32 fortress = sp::kFortress, hut = worldgen::find_structure("swamp_hut"),
              chamber = worldgen::find_structure("trial_chambers");
    const world::StructureBox boxes[] = {
        {fortress, 0, 0 | 4 << 4, 2 | 9 << 4, 60, 69},
        {fortress, 1, 0 | 15 << 4, 0 | 12 << 4, 48, 80},
        {hut, 0, 8 | 14 << 4, 0 | 8 << 4, 63, 69},
        {chamber, 0, 0 | 15 << 4, 0 | 15 << 4, -40, -20},
    };
    const auto first = [&](u32 category, u32 x, i32 y, u32 z, bool bricks = false) {
        const sp::List* const list = server::structure_spawns(boxes, category, x, y, z, bricks);
        return !list ? -1 : list->count == 0 ? 0 : static_cast<int>(sp::kEntries[list->first].type);
    };
    constexpr int kBlaze = entity_type::kBlaze, kWitch = entity_type::kWitch, kCat = entity_type::kCat;
    // In a piece, to its last block; beside it not, unless on bricks; on bricks out of the box around it all neither.
    EXPECT_EQ(first(sp::kMonster, 0, 60, 2), kBlaze);
    EXPECT_EQ(first(sp::kMonster, 4, 69, 9), kBlaze);
    EXPECT_EQ(first(sp::kMonster, 5, 69, 9), -1);
    EXPECT_EQ(first(sp::kMonster, 4, 70, 9), -1);
    EXPECT_EQ(first(sp::kMonster, 4, 59, 9), -1);
    EXPECT_EQ(first(sp::kMonster, 4, 69, 1), -1);
    EXPECT_EQ(first(sp::kMonster, 5, 70, 10, true), kBlaze);
    EXPECT_EQ(first(sp::kMonster, 15, 80, 12, true), kBlaze);
    EXPECT_EQ(first(sp::kMonster, 15, 81, 12, true), -1);
    EXPECT_EQ(first(sp::kMonster, 15, 80, 13, true), -1);
    EXPECT_EQ(first(sp::kCreature, 0, 60, 2), -1);
    // Where a hut stands in the box around a fortress - in no world of vanilla's -: bricks first, then whoever has the place.
    EXPECT_EQ(first(sp::kMonster, 8, 63, 0), kWitch);
    EXPECT_EQ(first(sp::kMonster, 8, 63, 0, true), kBlaze);
    EXPECT_EQ(first(sp::kCreature, 14, 69, 8), kCat);
    EXPECT_EQ(first(sp::kAmbient, 14, 69, 8), -1);
    // A list with nothing on it is an answer.
    for (u32 c = 0; c < sp::kCategories; ++c) EXPECT_EQ(first(c, 7, -30, 7), 0) << c;
    EXPECT_EQ(first(sp::kMonster, 7, -19, 7), -1);
    EXPECT_EQ(server::structure_spawns({}, sp::kMonster, 0, 60, 2, true), nullptr);
}

// data/minecraft/worldgen/biome/plains.json and mushroom_fields.json, as they stand in the jar.
TEST(Spawning, ABiomeSpawnsWhatItsFileSays) {
    namespace biome = proto::gen::reg::worldgen_biome;
    const sp::List& monsters = sp::kSpawns[biome::kPlains][sp::kMonster];
    ASSERT_EQ(monsters.count, 9);
    EXPECT_EQ(monsters.total, 100u + 90 + 5 + 5 + 100 + 100 + 100 + 10 + 5);
    const sp::Entry* e = &sp::kEntries[monsters.first];
    EXPECT_EQ(e[0].type, entity_type::kSpider);
    EXPECT_EQ(e[0].weight, 100);
    EXPECT_EQ(e[1].type, entity_type::kZombie);
    EXPECT_EQ(e[1].weight, 90);
    EXPECT_EQ(e[1].min, 4);
    EXPECT_EQ(e[1].max, 4);
    EXPECT_EQ(e[7].type, entity_type::kEnderman);  // "count": uniform 1 to 4
    EXPECT_EQ(e[7].min, 1);
    EXPECT_EQ(e[7].max, 4);
    const sp::List& creatures = sp::kSpawns[biome::kPlains][sp::kCreature];
    ASSERT_EQ(creatures.count, 6);
    EXPECT_EQ(creatures.total, 12u + 10 + 10 + 8 + 5 + 1);
    EXPECT_EQ(sp::kEntries[creatures.first].type, entity_type::kSheep);
    EXPECT_EQ(sp::kEntries[creatures.first + 4].type, entity_type::kHorse);
    EXPECT_EQ(sp::kEntries[creatures.first + 4].min, 2);
    EXPECT_EQ(sp::kEntries[creatures.first + 4].max, 6);
    // A mushroom field: mooshrooms, and no monster.
    EXPECT_EQ(sp::kSpawns[biome::kMushroomFields][sp::kMonster].count, 0);
    ASSERT_EQ(sp::kSpawns[biome::kMushroomFields][sp::kCreature].count, 1);
    EXPECT_EQ(sp::kEntries[sp::kSpawns[biome::kMushroomFields][sp::kCreature].first].type, entity_type::kMooshroom);
    // "gameplay/creature_world_gen_spawn_probability": 0.07 in a snowy plain, a tenth where nothing is said.
    EXPECT_FLOAT_EQ(sp::kCreatureChance[biome::kPlains], 0.1f);
    EXPECT_FLOAT_EQ(sp::kCreatureChance[biome::kSnowyPlains], 0.07f);
    // "monster_spawn_block_light_limit" and "monster_spawn_light_level" of a dimension type: 0 and uniform 0 to 7 in the
    // overworld; 15 (not asked) and 7 in the nether; 0 and 15 in the end.
    const auto light = [](u32 type) {
        const sp::MonsterLight& l = sp::kMonsterLight[type];
        return std::array<int, 3>{l.block_limit, l.min, l.max};
    };
    EXPECT_EQ(light(proto::reg::dimension_type::kOverworld), (std::array<int, 3>{0, 0, 7}));
    EXPECT_EQ(light(proto::reg::dimension_type::kTheNether), (std::array<int, 3>{15, 7, 7}));
    EXPECT_EQ(light(proto::reg::dimension_type::kTheEnd), (std::array<int, 3>{0, 15, 15}));
}

// NaturalSpawner.getTopNonCollidingPos where there is a ceiling: down through the roof to the first air, and through that to the
// first block that is none.
TEST(Spawning, UnderARoofTheFirstBlockIsLookedFor) {
    world::FlatGenerator gen{-64, 24, world::FlatGenerator::default_layers(), 39};
    world::Dimension dim{proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression};
    dim.ticking(0, 0);
    const auto fill = [&](i32 y0, i32 y1, world::BlockState s) {
        for (i32 y = y0; y <= y1; ++y) dim.set_block(3, y, 5, s);
    };
    // A roof of three, a cave of four over lava, and a second one under that: the lava's top.
    fill(-40, -38, block::kBedrock);
    fill(-46, -45, block::kLava);
    fill(-49, -47, block::kNetherrack);
    EXPECT_EQ(server::under_the_roof(dim, 3, -37, 5), -45);
    // One that is a block thick, and a cave of one block: neither of the two steps past what it looks for.
    fill(-44, -39, block::kNetherrack);
    fill(-42, -42, world::kAir);
    EXPECT_EQ(server::under_the_roof(dim, 3, -37, 5), -43);
    // Cave air is air; and with nothing but air under the roof it is the bottom of the world.
    fill(-42, -42, block::kCaveAir);
    EXPECT_EQ(server::under_the_roof(dim, 3, -37, 5), -43);
    fill(-64, -41, world::kAir);
    EXPECT_EQ(server::under_the_roof(dim, 3, -37, 5), -64);
}

// WorldgenRandom.seedSlimeChunk, and "nextInt(10) == 0" of it: about the world's middle, and where the products leave an int -
// the numbers by another program, of the expression in the jar. A bit is a chunk, from the west; a number a row, from the north.
TEST(Spawning, ASlimeChunkIsTheSeedsAndItsPlaces) {
    struct Square {
        i64 seed;
        i32 x, z;
        const char* rows;
    };
    const Square squares[] = {
        {20261223, -8, -8, "4000 0800 0000 08a4 0020 0800 0000 c020 0800 0400 0005 0040 0000 a000 0004 0000"},
        {-7, -8, -8, "4000 9004 0080 0000 0000 0a00 0080 8000 0000 0000 0000 0220 0102 8000 2000 0040"},
        {20261223, -1875000, 1874000, "0000 8000 0000 8244 8000 8100 0110 0001 0000 0001 0009 0202 1000 8024 0200 1040"},
        {std::numeric_limits<i64>::max(), 300, -312,
         "0012 0000 8003 0020 0400 0010 0000 9000 5440 0021 0080 8080 0000 0080 0080 0000"},
    };
    for (const Square& s : squares) {
        std::string rows;
        for (i32 z = 0; z < 16; ++z) {
            u32 row = 0;
            for (i32 x = 0; x < 16; ++x)
                row |= static_cast<u32>(server::slime_chunk(static_cast<u64>(s.seed), s.x + x, s.z + z)) << x;
            char text[12];
            std::snprintf(text, sizeof text, "%04x", row);
            rows += (z != 0 ? " " : "") + std::string(text);
        }
        EXPECT_EQ(rows, s.rows) << s.seed << ": " << s.x << ", " << s.z;
    }
}

}  // namespace
