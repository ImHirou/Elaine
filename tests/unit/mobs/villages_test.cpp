// SPDX-License-Identifier: GPL-3.0-or-later
// What hangs on a village and on who has lived in a place (docs/conventions/villages.md, spawning.md): the names a command asks
// for, vanilla's file of who holds what, the moment a siege is rolled for, what a mob costs in two biomes of the nether, and a
// chunk's inhabited time as bytes. (The index itself: poi_test.cpp.)
#include <gtest/gtest.h>

#include <cmath>
#include <limits>

#include "../nbt_bytes.hpp"
#include "nbt/nbt.hpp"
#include "server/clock.hpp"
#include "server/mobs/spawning.hpp"
#include "server/save/import.hpp"
#include "world/chunk_io.hpp"
#include "world/generator.hpp"
#include "world/poi.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_SPAWNING_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace {

using namespace world;
using namespace nbt_bytes;
namespace biome = proto::reg::worldgen_biome;
namespace entity_type = proto::gen::entity_type;
namespace sp = proto::gen::spawning;
using proto::BlockPos;
using server::SpawnCharge;

TEST(Villages, APointOfInterestIsNamedByItselfOrByATag) {
    EXPECT_EQ(poi::types_named("minecraft:home", false), poi::only(poi::kHome));
    EXPECT_EQ(poi::types_named("minecraft:lightning_rod", false), poi::only(poi::kLightningRod));
    // data/minecraft/tags/point_of_interest_type: village.json is #acquirable_job_site, home and meeting
    EXPECT_EQ(poi::types_named("minecraft:village", true), poi::village_types());
    EXPECT_EQ(poi::types_named("minecraft:bee_home", true), poi::only(poi::kBeehive) | poi::only(poi::kBeeNest));
    // A tag is no type and a type no tag; nor is what only begins so either.
    for (const char* name : {"minecraft:village", "minecraft:hom", "minecraft:home2", "home", ""})
        EXPECT_FALSE(poi::types_named(name, false)) << name;
    for (const char* name : {"minecraft:home", "minecraft:villages", "village", ""})
        EXPECT_FALSE(poi::types_named(name, true)) << name;
}

Bytes record(u32 x, u32 y, u32 z, std::string_view type, u32 free) {
    return compound({entry(11, "pos", be32(3) + be32(x) + be32(y) + be32(z)), s("type", type), i("free_tickets", free)});
}

// SectionStorage.PackedChunk, PoiSection.Packed, PoiRecord.Packed: {Sections: {"<y>": {Valid, Records: [{pos, type,
// free_tickets}]}}}. What is where is taken from it, and not who holds it: the villagers of an import are not made
// (save/import.hpp).
TEST(Villages, VanillasFileSaysWhatThereIs) {
    const Bytes tag = root(
        10,
        compound({i("DataVersion", 1),
                  c("Sections", {c("-4", {b("Valid", 1), l("Records", 10,
                                                           {
                                                               record(17, u32(-60), 5, "minecraft:home", 0),      // held
                                                               record(18, u32(-60), 5, "minecraft:meeting", 30),  // by two
                                                               record(19, u32(-60), 5, "minecraft:home", 77),
                                                               record(20, u32(-60), 5, "minecraft:meeting", u32(-5)),
                                                               record(21, u32(-60), 5, "mod:shrine", 0),     // no type here
                                                               record(3, u32(-60), 5, "minecraft:home", 0),  // another chunk's
                                                           })}),
                                 c("3", {l("Records", 10, {record(31, 48, 15, "minecraft:lodestone", 0)})}),
                                 c("4", {b("Valid", 1)}), i("5", 7)})}));
    nbt::Doc doc;
    ASSERT_EQ(doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
    std::vector<poi::Record> found;
    server::import_poi_chunk(doc.root(), 1, 0, found);
    ASSERT_EQ(found.size(), 5u);

    poi::Index index(-4, 24);
    for (const poi::Record& r : found) index.put(r);
    EXPECT_EQ(index.type_at({17, -60, 5}), poi::kHome);
    EXPECT_EQ(index.free_tickets({17, -60, 5}), 1);
    EXPECT_EQ(index.free_tickets({18, -60, 5}), 32);
    EXPECT_EQ(index.free_tickets({19, -60, 5}), 1);
    EXPECT_EQ(index.free_tickets({20, -60, 5}), 32);
    EXPECT_EQ(index.type_at({21, -60, 5}), poi::kNoType);
    EXPECT_EQ(index.type_at({3, -60, 5}), poi::kNoType);
    EXPECT_EQ(index.type_at({31, 48, 15}), poi::kLodestone);
    // So it is no village - and one as soon as somebody takes the bed.
    EXPECT_EQ(index.sections_to_village(poi::section_of({17, -60, 5})), poi::kNoVillage);
    EXPECT_TRUE(index.take_at({17, -60, 5}, poi::only(poi::kHome)));
    EXPECT_EQ(index.sections_to_village(poi::section_of({17, -60, 5})), 0);
    // put: with as many tickets as are said to be free, and no more than there are.
    index.put({{22, -60, 5}, static_cast<u8>(poi::kHome), 0});
    index.put({{23, -60, 5}, static_cast<u8>(poi::kHome), 200});
    EXPECT_EQ(index.free_tickets({22, -60, 5}), 0);
    EXPECT_EQ(index.free_tickets({23, -60, 5}), 1);
    // What is above the world or no type at all is passed over.
    index.put({{17, 400, 5}, static_cast<u8>(poi::kHome), 0});
    index.put({{17, 0, 5}, static_cast<u8>(poi::kCount), 0});
    EXPECT_EQ(index.count_in_range(poi::kAllTypes, {17, 200, 5}, 300, poi::Occupancy::kAny), 7);
    // Neither is a tag that is something else.
    for (const Bytes& odd : {root(10, compound({})), root(10, compound({i("Sections", 3)})),
                             root(10, compound({c("Sections", {c("0", {i("Records", 1)})})})),
                             root(10, compound({c("Sections", {c("0", {l("Records", 3, {be32(1)})})})}))}) {
        nbt::Doc other;
        ASSERT_EQ(other.parse(odd, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
        found.clear();
        server::import_poi_chunk(other.root(), 0, 0, found);
        EXPECT_TRUE(found.empty());
    }
}

// data/minecraft/timeline/villager_schedule.json (the marker of VillageSiege.tick): minecraft:roll_village_siege, 18000 of 24000.
TEST(Villages, ASiegeIsRolledForAtMidnight) {
    const u32 clock = proto::reg::world_clock::kOverworld;
    const auto at = [&](i64 ticks) {
        server::Clock c{};
        c.total_ticks = ticks;
        return server::at_marker(c, clock, "minecraft:roll_village_siege");
    };
    EXPECT_TRUE(at(18000));
    EXPECT_TRUE(at(18000 + 24000 * 31));
    for (const i64 t : {i64{0}, i64{17999}, i64{18001}, i64{24000}, i64{6000}}) EXPECT_FALSE(at(t)) << t;
    server::Clock midnight{};
    midnight.total_ticks = 18000;
    EXPECT_FALSE(server::at_marker(midnight, clock, "minecraft:roll_village"));
}

// data/minecraft/worldgen/biome/{soul_sand_valley,warped_forest}.json, "spawn_costs" - and PotentialCalculator by its own words.
TEST(Villages, AMobCostsSomethingInTwoBiomesOfTheNether) {
    ASSERT_EQ(std::size(sp::kCosts), 5u);
    const auto cost = [](u32 where, u32 type) -> const sp::Cost* {
        const sp::Costs& of = sp::kCostsOf[where];
        for (u32 i = of.first; i < of.first + of.count; ++i)
            if (sp::kCosts[i].type == type) return &sp::kCosts[i];
        return nullptr;
    };
    for (const u32 type : {entity_type::kEnderman, entity_type::kGhast, entity_type::kSkeleton, entity_type::kStrider}) {
        const sp::Cost* c = cost(biome::kSoulSandValley, type);
        ASSERT_NE(c, nullptr) << type;
        EXPECT_EQ(c->charge, 0.7);
        EXPECT_EQ(c->budget, 0.15);
    }
    const sp::Cost* enderman = cost(biome::kWarpedForest, entity_type::kEnderman);
    ASSERT_NE(enderman, nullptr);
    EXPECT_EQ(enderman->charge, 1.0);
    EXPECT_EQ(enderman->budget, 0.12);
    EXPECT_EQ(cost(biome::kWarpedForest, entity_type::kStrider), nullptr);

    // Nobody there: nothing. One enderman eight blocks off: 1/8, over 0.12; nine off, 1/9, under it; two at eighteen, 2/18.
    std::vector<SpawnCharge> there;
    EXPECT_EQ(server::potential_energy_change(there, {0, 70, 0}, 1.0), 0.0);
    there = {{{8, 70, 0}, 1.0}};
    EXPECT_EQ(server::potential_energy_change(there, {0, 70, 0}, 1.0), 0.125);
    EXPECT_EQ(server::potential_energy_change(there, {-1, 70, 0}, 1.0), 1.0 / 9.0);
    there = {{{18, 70, 0}, 1.0}, {{0, 70, -18}, 1.0}};
    EXPECT_EQ(server::potential_energy_change(there, {0, 70, 0}, 1.0), 1.0 / 18.0 + 1.0 / 18.0);
    // Both charges count; how far it is, is over all three axes: a 2, 3, 6 is seven.
    there = {{{2, 73, 6}, 0.7}};
    EXPECT_EQ(server::potential_energy_change(there, {0, 70, 0}, 0.7), 0.7 / 7.0 * 0.7);
    // In the very block there is no end to it; a mob that costs nothing brings nothing even there.
    there = {{{0, 70, 0}, 0.7}};
    EXPECT_EQ(server::potential_energy_change(there, {0, 70, 0}, 0.7), std::numeric_limits<double>::infinity());
    EXPECT_EQ(server::potential_energy_change(there, {0, 70, 0}, 0.0), 0.0);
    // Places as far apart as a world goes: no int is overrun.
    there = {{{-29'999'999, -64, -29'999'999}, 1.0}};
    EXPECT_NEAR(server::potential_energy_change(there, {29'999'999, 319, 29'999'999}, 1.0), 1.0 / 84'852'812.0, 1e-12);
}

// #without_zombie_sieges and #cats_spawn_in: one of each.
TEST(Villages, WhereNoSiegeComesAndWhereACatDoes) {
    for (u32 b = 0; b < sp::kBiomes; ++b) EXPECT_EQ(base::among(sp::kWithoutSieges, b), b == biome::kMushroomFields) << b;
    const sp::Override& hut = sp::kOverrides[sp::kOverrideOf[sp::kSwampHut]][sp::kMonster];
    EXPECT_EQ(hut.box, sp::kPieceBox);
}

// Chunk::inhabited: a flag and eight bytes behind all the parts; none of either where nobody was.
TEST(Villages, HowLongPlayersWereNearIsKeptWithTheChunk) {
    constexpr Layout kOverworld{-64, -4, 24, true};
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), biome::kPlains);
    std::string err;
    LoadedChunk made;
    ASSERT_TRUE(load_chunk({}, 3, -2, kOverworld, gen, made, err)) << err;
    EXPECT_EQ(made.chunk.inhabited, 0);
    const auto bytes = [&] {
        base::ByteBuf out;
        encode_chunk(made.chunk, {}, out);
        return std::vector<u8>(out.data, out.data + out.len);
    };
    const std::vector<u8> before = bytes();
    EXPECT_FALSE(before[1] & 32);
    made.chunk.inhabited = 0x0102030405LL;
    std::vector<u8> after = bytes();
    ASSERT_EQ(after.size(), before.size() + 8);
    EXPECT_EQ(after[1], before[1] | 32);
    const std::vector<u8> tail(after.end() - 8, after.end());
    EXPECT_EQ(tail, (std::vector<u8>{5, 4, 3, 2, 1, 0, 0, 0}));
    LoadedChunk back;
    ASSERT_TRUE(load_chunk(after, 3, -2, kOverworld, gen, back, err)) << err;
    EXPECT_EQ(back.chunk.inhabited, 0x0102030405LL);
    EXPECT_FALSE(back.chunk.dirty);
    // Any number may stand there: one below nought is none, one that could not be counted on from is less.
    const auto read = [&](u8 fill) {
        std::fill(after.end() - 8, after.end(), fill);
        LoadedChunk odd;
        EXPECT_TRUE(load_chunk(after, 3, -2, kOverworld, gen, odd, err)) << err;
        return odd.chunk.inhabited;
    };
    EXPECT_EQ(read(0xFF), 0);
    EXPECT_EQ(read(0x7F), i64{1} << 60);
    // A flag, and the bytes end before the number does: that is no chunk.
    after.pop_back();
    LoadedChunk cut;
    EXPECT_FALSE(load_chunk(after, 3, -2, kOverworld, gen, cut, err));
}

}  // namespace
