// SPDX-License-Identifier: GPL-3.0-or-later
// What stands behind the commands of the land (server/commands/land.hpp), as far as it is no game's: the arguments they read, the
// order a biome is looked for in, biomes that are set anew and the packet that tells of them, ticks that are copied, the chunks
// that are forced, and what world generation gives `/place`.
//
// What is expected is read from the 26.3 jar and written out by hand; a search is held to one that looks everywhere in the order
// the jar's iterators have.
#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "proto/packets.hpp"
#include "server/commands/command.hpp"
#include "server/forced_chunks.hpp"
#include "world/biomes.hpp"
#include "world/chunk_codec.hpp"
#include "world/dimension.hpp"
#include "worldgen/climate.hpp"
#include "worldgen/feature.hpp"
#include "worldgen/generator.hpp"
#include "worldgen/names.hpp"
#include "worldgen/place.hpp"
#include "worldgen/region.hpp"
#include "worldgen/template.hpp"

#include PROTO_GEN_COMMAND_DATA_HPP
#include PROTO_GEN_DIMENSION_TYPES_HPP

using namespace server;
namespace argument = proto::gen::command::argument;
namespace suggestion = proto::gen::command::suggestion;
namespace blk = proto::gen::block;

namespace {

// ---------------------------------------------------------------------------- arguments

i32 nothing(cmd::Invocation&) { return 1; }

std::string read(const cmd::Registry& r, std::string_view line) {
    cmd::Parsed p;
    r.parse(line, cmd::kOwners, p);
    if (p.run) return "ok";
    return p.error.message.plain() + " @" + std::to_string(p.error.cursor);
}
const cmd::Value* value(const cmd::Parsed& p, usize step) { return &p.steps.at(step).value; }

cmd::Registry lines() {
    cmd::Registry r;
    r.add("forceload add <from:column_pos> [<to:column_pos>]", cmd::kGamemasters, &nothing);
    r.add("fillbiome <biome:biome> [replace <filter:biome_or_tag>]", cmd::kGamemasters, &nothing);
    r.add("feature <feature:feature> [<pos:block_pos>]", cmd::kGamemasters, &nothing);
    r.add("template <template:template> <rotation:template_rotation> [<mirror:template_mirror>]", cmd::kGamemasters, &nothing);
    r.add("jigsaw <pool:template_pool>", cmd::kGamemasters, &nothing);
    r.add("structure <structure:structure_key>", cmd::kGamemasters, &nothing);
    return r;
}

TEST(LandArguments, AColumnIsTwoWholeNumbers) {
    const cmd::Registry r = lines();
    cmd::Parsed p;
    r.parse("forceload add 10 -20 ~ ~5", cmd::kOwners, p);
    ASSERT_NE(p.run, nullptr) << p.error.message.plain();
    const cmd::Coordinates& from = value(p, 2)->coords;
    EXPECT_EQ(from.c[0].value, 10.0);
    EXPECT_FALSE(from.c[0].relative);
    EXPECT_EQ(from.c[2].value, -20.0);
    const cmd::Coordinates& to = value(p, 3)->coords;
    EXPECT_TRUE(to.c[0].relative && to.c[2].relative);
    EXPECT_EQ(to.c[2].value, 5.0);
    EXPECT_EQ(read(r, "forceload add 10"), "Incomplete (expected 2 coordinates) @14");
    // StringReader.readInt: all that may stand in a number is read, and then it is no int - told where it begins.
    EXPECT_EQ(read(r, "forceload add 1.5 2"), "Invalid integer '1.5' @14");
    // LocalCoordinates.XZ: to the left and ahead, with fractions - both of them or none.
    r.parse("forceload add ^ ^1.5", cmd::kOwners, p = {});
    ASSERT_NE(p.run, nullptr) << p.error.message.plain();
    EXPECT_TRUE(value(p, 2)->coords.local && value(p, 2)->coords.flat);
    EXPECT_EQ(value(p, 2)->coords.c[0].value, 0.0);
    EXPECT_EQ(value(p, 2)->coords.c[2].value, 1.5);
    EXPECT_EQ(read(r, "forceload add ^1"), "Incomplete (expected 2 coordinates) @14");
    EXPECT_EQ(read(r, "forceload add ^ 5"), "Cannot mix world and local coordinates (everything must either use ^ or not) @14");
    EXPECT_EQ(read(r, "forceload add 5 ^"), "Cannot mix world and local coordinates (everything must either use ^ or not) @16");
}

TEST(LandArguments, ABiomeIsLookedUpAsItIsRead) {
    const cmd::Registry r = lines();
    cmd::Parsed p;
    r.parse("fillbiome desert replace #is_ocean", cmd::kOwners, p);
    ASSERT_NE(p.run, nullptr) << p.error.message.plain();
    EXPECT_EQ(value(p, 1)->integer, static_cast<i32>(world::find_biome("minecraft:desert")));
    EXPECT_TRUE(value(p, 3)->flag);
    EXPECT_EQ(value(p, 3)->text, "minecraft:is_ocean");
    EXPECT_EQ(read(r, "fillbiome desserts"), "Can't find element 'minecraft:desserts' of type 'minecraft:worldgen/biome' @18");
    EXPECT_EQ(read(r, "fillbiome desert replace #dry"), "Can't find tag 'minecraft:dry' of type 'minecraft:worldgen/biome' @29");
    EXPECT_EQ(read(r, "fillbiome desert replace dry"),
              "Can't find element 'minecraft:dry' of type 'minecraft:worldgen/biome' @28");
}

TEST(LandArguments, WhatIsPlacedIsNamed) {
    const cmd::Registry r = lines();
    cmd::Parsed p;
    r.parse("feature oak ~ ~ ~", cmd::kOwners, p);
    ASSERT_NE(p.run, nullptr) << p.error.message.plain();
    EXPECT_EQ(value(p, 1)->text, "minecraft:oak");
    EXPECT_EQ(static_cast<u32>(value(p, 1)->integer), worldgen::find_feature("oak"));
    // ResourceOrIdArgument.ERROR_NO_SUCH_ELEMENT, behind the name.
    EXPECT_EQ(read(r, "feature oaken"), "Can't find element 'minecraft:oaken' in registry 'minecraft:worldgen/feature' @13");
    EXPECT_EQ(read(r, "feature {type:\"minecraft:no_op\"}").rfind("Failed to parse structure: ", 0), 0u);
    // A pool, a structure: one there is (ResourceArgument.ERROR_UNKNOWN_RESOURCE, behind the name). A template: an identifier.
    EXPECT_EQ(read(r, "jigsaw village/plains/town_centers"), "ok");
    EXPECT_EQ(read(r, "jigsaw no/such_pool"),
              "Can't find element 'minecraft:no/such_pool' of type 'minecraft:worldgen/template_pool' @19");
    EXPECT_EQ(read(r, "structure igloo"), "ok");
    EXPECT_EQ(read(r, "structure my:house"), "Can't find element 'my:house' of type 'minecraft:worldgen/structure' @18");
    r.parse("template igloo/top 180 front_back", cmd::kOwners, p = {});
    ASSERT_NE(p.run, nullptr) << p.error.message.plain();
    EXPECT_EQ(value(p, 2)->integer, 2);
    EXPECT_EQ(value(p, 3)->integer, 2);
    EXPECT_EQ(read(r, "template igloo/top 90"), "Invalid value '90' @21");
    EXPECT_EQ(read(r, "template igloo/top none sideways"), "Invalid value 'sideways' @32");
}

TEST(LandArguments, AClientIsToldTheirTypes) {
    // One node of a type of each: the parser's id, and what follows it.
    const auto properties = [](std::string_view type, usize from_end) {
        cmd::Registry r;
        r.add("x <y:" + std::string(type) + ">", cmd::kAll, &nothing);
        base::ByteBuf out;
        r.encode_tree(cmd::kOwners, out);
        std::string bytes(reinterpret_cast<const char*>(out.data), out.len);
        return bytes.substr(bytes.size() - 1 - from_end, from_end);  // (the root's index is the last)
    };
    const auto with = [](u32 id, std::string_view text) {
        std::string s(1, static_cast<char>(id));
        if (!text.empty()) s += std::string(1, static_cast<char>(text.size())) + std::string(text);
        return s;
    };
    const auto check = [&](std::string_view type, const std::string& want) {
        EXPECT_EQ(properties(type, want.size()), want) << type;
    };
    check("column_pos", with(argument::kColumnPos, ""));
    check("biome", with(argument::kResource, "minecraft:worldgen/biome"));
    check("biome_or_tag", with(argument::kResourceOrTag, "minecraft:worldgen/biome"));
    check("feature", with(argument::kFeature, ""));
    check("structure_key", with(argument::kResource, "minecraft:worldgen/structure"));
    check("template_pool", with(argument::kResource, "minecraft:worldgen/template_pool"));
    check("template", with(argument::kResourceLocation, "") + '\0');  // minecraft:ask_server
    check("template_rotation", with(argument::kTemplateRotation, ""));
    check("template_mirror", with(argument::kTemplateMirror, ""));
}

// ---------------------------------------------------------------------------- where a biome is looked for

TEST(LocateBiome, TheSpiralTurnsEastFirst) {
    // BlockPos.spiralAround(ZERO, radius, EAST, SOUTH): the middle, east, south, two to the west, two to the north, three to the
    // east...
    const std::vector<std::pair<i32, i32>> want = {
        {0, 0}, {1, 0}, {1, 1},  {0, 1},  {-1, 1}, {-1, 0}, {-1, -1}, {0, -1},  {1, -1},  {2, -1}, {2, 0},  {2, 1}, {2, 2},
        {1, 2}, {0, 2}, {-1, 2}, {-2, 2}, {-2, 1}, {-2, 0}, {-2, -1}, {-2, -2}, {-1, -2}, {0, -2}, {1, -2}, {2, -2}};
    worldgen::Spiral two(2);
    for (const auto& [x, z] : want) {
        ASSERT_TRUE(two.next());
        EXPECT_EQ(std::pair(two.x, two.z), std::pair(x, z));
    }
    EXPECT_FALSE(two.next());
    worldgen::Spiral none(0);
    EXPECT_TRUE(none.next());
    EXPECT_FALSE(none.next());
}

TEST(LocateBiome, HeightsGoOutFromWhereOneStands) {
    const auto heights = [](i32 origin, i32 low, i32 high) {
        std::vector<i32> out;
        worldgen::out_from_origin(origin, low, high, 64, [&](i32 y) {
            out.push_back(y);
            return true;
        });
        return out;
    };
    // Mth.outFromOrigin(70, -63, 320, 64): up before down, and on where one side has no room any more.
    EXPECT_EQ(heights(70, -63, 320), (std::vector<i32>{70, 134, 6, 198, -58, 262}));
    EXPECT_EQ(heights(400, -63, 320), (std::vector<i32>{320, 256, 192, 128, 64, 0}));
    EXPECT_EQ(heights(-64, -63, 320), (std::vector<i32>{-63, 1, 65, 129, 193, 257}));
    EXPECT_EQ(heights(INT32_MIN, 1, 256), (std::vector<i32>{1, 65, 129, 193}));
}

TEST(LocateBiome, IsTheFirstOfTheSpiralThatHasIt) {
    worldgen::NoiseGenerator generator(20261226);
    const auto found = [&](std::string_view biome, i32 x, i32 y, i32 z) {
        worldgen::BiomeSearch s;
        s.wanted.set(world::find_biome(biome));
        s.x = x, s.y = y, s.z = z;
        while (!s.done) generator.locate_biome(s);
        return s;
    };
    for (const std::string_view biome : {"minecraft:desert", "minecraft:deep_dark", "minecraft:mushroom_fields"}) {
        const worldgen::BiomeSearch s = found(biome, 100, 70, -300);
        if (!s.found) continue;
        EXPECT_EQ(s.biome, world::find_biome(biome));
        // ...by a sampler of its own, column by column from the middle: nothing before it has one, and it does.
        worldgen::Sampler sampler(generator.world().noises());
        worldgen::Spiral spiral(200);
        i32 last = worldgen::kNoLeaf;
        bool there = false;
        while (!there && spiral.next()) {
            for (const i32 y : {70, 134, 6, 198, -58, 262}) {
                const i32 bx = 100 + spiral.x * 32, bz = -300 + spiral.z * 32;
                if (worldgen::biome_by_value(sampler, generator.world().generation(), bx >> 2, y >> 2, bz >> 2, last) != s.biome)
                    continue;
                EXPECT_EQ((std::vector<i32>{s.at[0], s.at[1], s.at[2]}), (std::vector<i32>{bx, y, bz})) << biome;
                there = true;
                break;
            }
        }
        EXPECT_TRUE(there) << biome;
    }
    // One that the overworld's source does not have is not looked for at all.
    const worldgen::BiomeSearch end = found("minecraft:the_end", 0, 0, 0);
    EXPECT_TRUE(end.done);
    EXPECT_FALSE(end.found);
    EXPECT_EQ(end.spiral.leg, -1);
}

// ---------------------------------------------------------------------------- biomes that are set anew

// What a section of these biomes is packed as, and that each of its blocks has its own.
world::BiomeSection packed(const std::vector<u16>& ids, u16& one, world::ChunkArena& arena) {
    const world::BiomeSection b = world::pack_biomes(ids.data(), one, [&](usize bytes) { return arena.alloc(bytes); });
    std::vector<u16> back(ids.size());
    world::unpack_biomes(b, one, back.data());
    EXPECT_EQ(back, ids);
    for (u32 i = 0; b.bits && i < ids.size(); ++i) EXPECT_EQ(b.at(i), ids[i]) << i;
    return b;
}

TEST(FilledBiomes, AreOneOrAPaletteOrTheirNumbers) {
    world::ChunkArena arena;
    u16 one = 0;
    std::vector<u16> ids(world::kSectionVolume, 9);
    EXPECT_EQ(packed(ids, one, arena).bits, 0);
    EXPECT_EQ(one, 9);
    // The last block is of another: a bit each, and what is first in the section first in the palette.
    ids[4095] = 7;
    world::BiomeSection b = packed(ids, one, arena);
    EXPECT_EQ(b.bits, 1);
    ASSERT_EQ(b.count, 2);
    EXPECT_EQ(b.palette()[0], 9);
    EXPECT_EQ(b.palette()[1], 7);
    EXPECT_EQ(b.bytes(), 512u + 8 + 4);
    // As many as an entry has room for, and one more.
    for (const auto& [kinds, bits] : {std::pair<u32, u32>{3, 2},
                                      {4, 2},
                                      {5, 3},
                                      {8, 3},
                                      {9, 4},
                                      {16, 4},
                                      {17, 5},
                                      {33, 6},
                                      {65, 7},
                                      {129, 8},
                                      {256, 8},
                                      {257, 16},
                                      {4000, 16}}) {
        for (u32 i = 0; i < ids.size(); ++i) ids[i] = static_cast<u16>(i * 37 % kinds * 13);
        b = packed(ids, one, arena);
        EXPECT_EQ(b.bits, bits) << kinds;
        EXPECT_EQ(b.count, bits == 16 ? 0 : kinds) << kinds;
        std::set<u16> all;
        b.each([&](u16 id) { all.insert(id); });
        EXPECT_EQ(all.size(), kinds);
    }
}

TEST(FilledBiomes, AreToldInOnePacket) {
    // ClientboundChunksBiomesPacket: a list; of each chunk its place (z in the high word) and, behind a length, its bytes.
    const u8 one[] = {0, 3}, two[] = {9, 8, 7};
    const proto::cb::ChunksBiomes::Chunk chunks[] = {{-2, 5, one}, {1, -1, two}};
    const proto::cb::ChunksBiomes packet{chunks};
    std::vector<u8> out(packet.bound());
    const usize n = static_cast<usize>(packet.encode(out.data()) - out.data());
    ASSERT_LE(n, out.size());
    out.resize(n);
    EXPECT_EQ(out, (std::vector<u8>{2,                                                        //
                                    0,    0,    0,    5,    0xFF, 0xFF, 0xFF, 0xFE, 2, 0, 3,  //
                                    0xFF, 0xFF, 0xFF, 0xFF, 0,    0,    0,    1,    3, 9, 8, 7}));
}

// A world of flat chunks, all of a square loaded.
struct FlatWorld {
    world::FlatGenerator generator{-64, 24, world::FlatGenerator::default_layers(),
                                   static_cast<u16>(world::find_biome("minecraft:plains"))};
    world::Dimension dimension{proto::gen::reg::dimension_type::kOverworld, "minecraft:overworld", generator, 256};
    FlatWorld() {
        for (i32 z = -1; z <= 1; ++z)
            for (i32 x = -1; x <= 1; ++x) dimension.ticking(x, z);
    }
};

TEST(FilledBiomes, OfAChunkGoOutWithItAndAlone) {
    FlatWorld w;
    world::Chunk& c = *w.dimension.find(0, 0);
    const u16 plains = static_cast<u16>(world::find_biome("minecraft:plains")),
              desert = static_cast<u16>(world::find_biome("minecraft:desert"));
    c.dirty = false;
    // (One block; the sections over it are not looked at.)
    w.dimension.refill_biomes(c, -64, -64, [&](i32 x, i32 y, i32 z, u16 now) {
        EXPECT_LT(y, -48);
        return x == 0 && y == -64 && z == 0 ? desert : now;
    });
    EXPECT_TRUE(c.dirty);
    ASSERT_NE(c.biomes, nullptr);
    EXPECT_EQ(c.biomes[0].count, 2);
    EXPECT_EQ(c.biome_at(0, 0), desert);
    EXPECT_EQ(c.biome_at(0, 1), plains);
    EXPECT_EQ(c.biomes[1].bits, 0);
    EXPECT_EQ(c.biome_at(1, 0), plains);
    // The lowest section: one bit a block, two in the palette, 64 longs; every other: no bits, one biome.
    std::vector<u8> out(world::biomes_wire_size(c));
    ASSERT_EQ(world::put_chunk_biomes(out.data(), c), out.data() + out.size());
    std::vector<u8> want{1, 2, static_cast<u8>(desert), static_cast<u8>(plains)};
    want.insert(want.end(), {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFE});
    want.insert(want.end(), 63 * 8, 0xFF);
    for (u32 si = 1; si < 24; ++si) want.insert(want.end(), {0, static_cast<u8>(plains)});
    EXPECT_EQ(out, want);
    // Set back, each section is of one biome again.
    w.dimension.refill_biomes(c, -100, 1000, [&](i32, i32, i32, u16) { return plains; });
    for (u32 si = 0; si < 24; ++si) EXPECT_EQ(c.biomes[si].bits, 0) << si;
    EXPECT_EQ(c.biome_of(0), plains);
}

// ---------------------------------------------------------------------------- ticks that are copied

TEST(CopiedTicks, KeepTheirOrderAndGoAheadOfWhatCameSince) {
    FlatWorld w;
    world::Dimension& d = w.dimension;
    const u32 stone = world::block_of(static_cast<world::BlockState>(blk::kStone));
    d.set_time(100);
    d.schedule_tick(1, 10, 1, stone, 5, 0);
    d.schedule_tick(2, 10, 1, stone, 5, 0);
    d.schedule_tick(3, 10, 1, stone, 5, -1);  // (the first of the three to run: a higher priority)
    d.schedule_tick(9, 10, 1, stone, 5, 0);   // outside of the box
    d.schedule_tick(8, 40, 1, stone, 5, 0);   // ...and after those of it
    std::vector<world::LevelTicks::Copied> ticks;
    const i32 lo[3] = {0, 0, 0}, hi[3] = {4, 20, 4};
    d.copy_ticks(lo, hi, ticks);
    ASSERT_EQ(ticks.size(), 3u);
    for (const world::LevelTicks::Copied& t : ticks) EXPECT_EQ(t.delay, 5);
    d.paste_ticks(ticks, 0, 30, 2);
    d.paste_ticks(ticks, 0, 30, 2);  // (one per position and type)
    EXPECT_EQ(d.block_ticks().count(), 8u);
    for (i32 z = -1; z <= 1; ++z)
        for (i32 x = -1; x <= 1; ++x) d.simulate(*d.find(x, z), 1, 1);
    d.set_time(105);
    d.block_ticks().collect(105);
    std::vector<std::pair<i32, i32>> ran;
    for (world::LevelTicks::Due due; d.block_ticks().next(due);) ran.push_back({due.x, due.y});
    d.block_ticks().finish();
    // By priority, and then by the order of scheduling - where the copies stand behind the last that was copied (the second at
    // y 10) and among what has been scheduled since: "((subTickOrder - minSubTick) + maxSubTick) + 1" of 1, 2, 3 is 4, 5, 6.
    EXPECT_EQ(ran[0], std::pair(3, 10));
    EXPECT_EQ(ran[1], std::pair(3, 40));
    ASSERT_EQ(ran.size(), 8u);
    const auto place = [&](i32 x, i32 y) { return std::find(ran.begin(), ran.end(), std::pair(x, y)) - ran.begin(); };
    EXPECT_LT(place(1, 10), place(2, 10));
    EXPECT_LT(place(2, 10), place(1, 40));
    EXPECT_LT(place(1, 40), place(2, 40));
}

TEST(CopiedTicks, OfThisTickAreAmongThem) {
    FlatWorld w;
    world::Dimension& d = w.dimension;
    const u32 stone = world::block_of(static_cast<world::BlockState>(blk::kStone));
    for (i32 z = -1; z <= 1; ++z)
        for (i32 x = -1; x <= 1; ++x) d.simulate(*d.find(x, z), 1, 1);
    d.set_time(10);
    d.schedule_tick(1, 10, 1, stone, 2, 1);
    d.schedule_tick(2, 10, 1, stone, 2, 1);
    d.set_time(12);
    d.block_ticks().collect(12);
    world::LevelTicks::Due due;
    ASSERT_TRUE(d.block_ticks().next(due));
    // (alreadyRunThisTick and toRunThisTick: the one that is running, and the one behind it)
    std::vector<world::LevelTicks::Copied> ticks;
    const i32 lo[3] = {0, 0, 0}, hi[3] = {4, 20, 4};
    d.copy_ticks(lo, hi, ticks);
    ASSERT_EQ(ticks.size(), 2u);
    EXPECT_EQ(ticks[0].priority, 1);
    EXPECT_EQ(ticks[0].delay, 0);
    d.block_ticks().finish();
}

// ---------------------------------------------------------------------------- chunks that are forced

TEST(ForcedChunks, HoldThreeAboutThem) {
    ForcedChunks f;
    EXPECT_TRUE(f.force(0, 0, true));
    EXPECT_FALSE(f.force(0, 0, true));
    EXPECT_TRUE(f.force(2, 0, true));
    EXPECT_EQ(f.at(0, 0).entities, 1);
    EXPECT_EQ(f.at(1, 0).entities, 0);
    EXPECT_EQ(f.at(1, 0).blocks, 2);  // beside both
    EXPECT_EQ(f.at(0, 0).blocks, 1);
    EXPECT_EQ(f.at(0, 0).full, 2);
    EXPECT_EQ(f.at(-3, 3).held, 1);
    EXPECT_EQ(f.at(-3, 3).full, 0);
    EXPECT_EQ(f.at(-4, 0).held, 0);
    EXPECT_TRUE(f.force(0, 0, false));
    EXPECT_FALSE(f.force(0, 0, false));
    EXPECT_EQ(f.at(-3, 3).held, 0);
    EXPECT_EQ(f.at(1, 0).blocks, 1);
    EXPECT_TRUE(f.force(2, 0, false));
    EXPECT_TRUE(f.empty());
    EXPECT_EQ(f.at(2, 0).held, 0);
}

TEST(ForcedChunks, AreListedAsTheirNumbersAre) {
    // ChunkPos.pack: z in the high word, so a chunk of a z below nought is before all others, and an x below nought behind.
    ForcedChunks f;
    for (const auto& [x, z] : {std::pair{0, 0}, std::pair{-1, 0}, std::pair{5, -1}, std::pair{1, 0}, std::pair{0, 1}})
        f.force(x, z, true);
    std::vector<std::pair<i32, i32>> all;
    for (const i64 key : f.all()) all.push_back({ForcedChunks::x_of(key), ForcedChunks::z_of(key)});
    EXPECT_EQ(all, (std::vector<std::pair<i32, i32>>{{5, -1}, {0, 0}, {1, 0}, {-1, 0}, {0, 1}}));
}

// ---------------------------------------------------------------------------- what is placed

TEST(Placed, EverythingTheJarHasANameForIsThere) {
    EXPECT_EQ(worldgen::named_feature_count(), 261u);  // (the files of data/minecraft/worldgen/feature)
    for (u32 i = 0; i < worldgen::named_feature_count(); ++i) {
        const u32 row = worldgen::find_feature(worldgen::named_feature(i));
        ASSERT_LT(row, std::size(worldgen::ft::kFeatures)) << worldgen::named_feature(i);
        EXPECT_TRUE(worldgen::ft::kFeatures[row].ported) << worldgen::named_feature(i);
    }
    EXPECT_EQ(worldgen::pool_count(), 245u);
    EXPECT_NE(worldgen::find_pool("village/plains/town_centers"), ~0u);
    EXPECT_EQ(worldgen::find_pool("village/plains"), ~0u);
    u32 templates = 0;
    for (u32 i = 0; i < worldgen::template_count(); ++i) templates += worldgen::has_template(i);
    EXPECT_EQ(templates, 1511u);
    EXPECT_EQ(worldgen::find_template("igloo"), ~0u);
}

TEST(Placed, ATemplateComesOutOfTheTablesWhole) {
    worldgen::LooseTemplate t;
    worldgen::take_template(worldgen::find_template("igloo/top"), t);
    EXPECT_EQ(t.size.x, 7);
    EXPECT_EQ(t.size.y, 5);
    EXPECT_EQ(t.size.z, 8);
    ASSERT_EQ(t.palettes.size(), 1u);
    bool furnace = false;
    for (const worldgen::LooseTemplate::Block& b : t.palettes[0]) {
        EXPECT_TRUE(b.at.x >= 0 && b.at.x < 7 && b.at.y >= 0 && b.at.y < 5 && b.at.z >= 0 && b.at.z < 8);
        if (world::block_of(b.state) == world::block_of(static_cast<world::BlockState>(blk::kFurnace))) {
            furnace = true;
            ASSERT_GE(b.tag, 0);
            nbt::Doc doc;
            ASSERT_EQ(doc.parse(t.tags[static_cast<usize>(b.tag)], nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
            EXPECT_EQ(doc.root().get("id").str(), "minecraft:furnace");
        }
    }
    EXPECT_TRUE(furnace);
    // A jigsaw has what its file says of it: the words, and the state it becomes.
    worldgen::take_template(worldgen::find_template("ancient_city/city_center/city_center_1"), t);
    u32 jigsaws = 0;
    for (const std::vector<u8>& tag : t.tags) {
        nbt::Doc doc;
        ASSERT_EQ(doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
        if (doc.root().get("id").str() != "minecraft:jigsaw") continue;
        ++jigsaws;
        EXPECT_FALSE(doc.root().get("final_state").str().empty());
        EXPECT_FALSE(doc.root().get("pool").str().empty());
    }
    EXPECT_GT(jigsaws, 0u);
}

TEST(Placed, AStructureStandsOnTheLayersOfAFlatWorld) {
    // ChunkGenerator.getFirstFreeHeight of FlatLevelSource.getBaseColumn: over bedrock, two of dirt and grass, from -64 up: -60.
    const worldgen::NoiseWorld world(20261226);
    const u16 layers[] = {static_cast<u16>(blk::kBedrock), static_cast<u16>(blk::kDirt), static_cast<u16>(blk::kDirt),
                          static_cast<u16>(blk::kGrassBlock)};
    const worldgen::Ground flat{layers, -63};
    const worldgen::PlaceWorld in{world, &flat, static_cast<u16>(world::find_biome("minecraft:plains"))};
    worldgen::OwnStart start;
    ASSERT_TRUE(worldgen::start_anywhere(in, worldgen::find_structure("village_plains"), 3, -2, start));
    ASSERT_NE(start.start.start, nullptr);
    EXPECT_EQ(start.start.start->cx, 3);
    EXPECT_EQ(start.start.start->cz, -2);
    EXPECT_GT(start.start.start->pieces, 1);
    // Its first piece stands with the ground's first free block as the second of its own (groundLevelDelta 1).
    EXPECT_EQ(worldgen::pieces_of(*start.start.start, start.start.base)[0].box.y0, -61);
    // A pyramid, which a biome of its own has: any will do. A monument looks at the sea about it, and there is none.
    EXPECT_TRUE(worldgen::start_anywhere(in, worldgen::find_structure("desert_pyramid"), 0, 0, start));
    EXPECT_FALSE(worldgen::start_anywhere(in, worldgen::find_structure("monument"), 0, 0, start));
    // The same of the same place, whoever asks.
    worldgen::OwnStart again;
    ASSERT_TRUE(worldgen::start_anywhere(in, worldgen::find_structure("village_plains"), 3, -2, start));
    ASSERT_TRUE(worldgen::start_anywhere(in, worldgen::find_structure("village_plains"), 3, -2, again));
    EXPECT_EQ(start.bytes, again.bytes);
}

TEST(Placed, AJigsawGrowsFromAnyPool) {
    const worldgen::NoiseWorld world(20261226);
    const u16 plains = static_cast<u16>(world::find_biome("minecraft:plains"));
    const u16 layers[] = {static_cast<u16>(blk::kBedrock), static_cast<u16>(blk::kDirt), static_cast<u16>(blk::kDirt),
                          static_cast<u16>(blk::kGrassBlock)};
    const worldgen::Ground flat{layers, -63}, nothing_there{{}, -63};
    const worldgen::PlaceWorld in{world, &flat, plains}, in_the_void{world, &nothing_there, plains};
    std::vector<worldgen::JigsawPart> parts;
    const worldgen::Pos at{40, -60, -40};
    const u32 pool = worldgen::find_pool("village/plains/town_centers");
    ASSERT_TRUE(worldgen::jigsaw_parts(in, pool, "minecraft:bottom", 3, at, parts));
    EXPECT_GT(parts.size(), 1u);
    EXPECT_TRUE(parts[0].box.contains(at.x, at.y, at.z));  // its jigsaw of that name lies at the place
    // No deeper than it is told: the first and what is set against it.
    std::vector<worldgen::JigsawPart> shallow;
    ASSERT_TRUE(worldgen::jigsaw_parts(in, pool, "minecraft:bottom", 1, at, shallow));
    EXPECT_LT(shallow.size(), parts.size());
    // Its streets lie on the ground, wherever that is (Projection.TERRAIN_MATCHING): where there is none that is the world's
    // floor, and a piece that would reach below it is none - what stands on the first piece itself is all there is, however deep.
    ASSERT_TRUE(worldgen::jigsaw_parts(in_the_void, pool, "minecraft:bottom", 1, {40, 20, -40}, shallow));
    ASSERT_TRUE(worldgen::jigsaw_parts(in_the_void, pool, "minecraft:bottom", 3, {40, 20, -40}, parts));
    EXPECT_GT(shallow.size(), 1u);
    EXPECT_EQ(shallow.size(), parts.size());
    // "No starting jigsaw {} found in start pool {}"; and a pool of nothing.
    EXPECT_FALSE(worldgen::jigsaw_parts(in, pool, "minecraft:no_such_name", 3, at, parts));
    EXPECT_FALSE(worldgen::jigsaw_parts(in, worldgen::find_pool("empty"), "minecraft:bottom", 3, at, parts));
}

// What a placing in copies of a live world's chunks leaves to the game: the edge of a tree, for the game to fit by its own hooks
// (TreeFeature.place: "StructureTemplate.updateShapeAtEdge") - and whose neighbours are to hear of a block (StructureTemplate:
// "level.updateNeighborsAt(blockPos, newState.getBlock())"). A chunk in the making leaves nothing: it has nobody to tell.
TEST(Placed, WhatTheGameHasToDoItselfIsWrittenDown) {
    const worldgen::NoiseWorld world(20261226);
    const u16 layers[] = {static_cast<u16>(blk::kBedrock), static_cast<u16>(blk::kDirt), static_cast<u16>(blk::kDirt),
                          static_cast<u16>(blk::kGrassBlock)};
    const worldgen::Ground flat{layers, -63};
    for (const bool live : {true, false}) {
        std::vector<std::unique_ptr<world::GenChunk>> owned;
        world::GenChunk* nine[9];
        for (i32 i = 0; i < 9; ++i) {
            owned.push_back(std::make_unique<world::GenChunk>());
            owned.back()->x = i % 3 - 1, owned.back()->z = i / 3 - 1;
            owned.back()->sections_count = 24;
            nine[i] = owned.back().get();
        }
        const auto work = std::make_unique<worldgen::RegionWork>();
        worldgen::Region region(*work, world, nine, -1, -1, 3, 3);
        region.begin(0, 0);
        for (i32 z = -16; z < 32; ++z)
            for (i32 x = -16; x < 32; ++x) region.set_block(x, -61, z, static_cast<u16>(blk::kGrassBlock));
        u64 folded = 0;
        std::vector<i32> trace;
        std::vector<u32> flags;
        if (live) region.set_log(&folded), region.set_trace(&trace), region.set_trace_flags(&flags);
        worldgen::FeatureWork feature;
        feature.edge_is_callers = live;
        worldgen::FeatureRandom random{worldgen::XoroshiroRandom{u64{1}, u64{2}}};
        ASSERT_TRUE(worldgen::Decorator(region, feature).place_feature(worldgen::find_feature("oak"), random, {8, -60, 8}));
        ASSERT_EQ(feature.edges.size(), live ? 1u : 0u);
        if (live) {
            const i32* box = feature.edges[0].box;
            // (The soil under it is one of its trunk's blocks - TrunkPlacer.placeBelowTrunkBlock: "trunkSetter.accept(pos,
            // ...)".)
            EXPECT_EQ(box[1], -61);
            EXPECT_TRUE(box[0] <= 6 && box[3] >= 10 && box[2] <= 6 && box[5] >= 10 && box[4] >= -56);
            EXPECT_FALSE(feature.edges[0].shape.empty());
        }
        const auto told = [&] {
            return std::count_if(flags.begin(), flags.end(), [](u32 f) { return (f & worldgen::Region::kTold) != 0; });
        };
        EXPECT_EQ(told(), 0);
        const worldgen::PlaceWorld in{world, &flat, static_cast<u16>(world::find_biome("minecraft:plains"))};
        worldgen::OwnStart igloo;
        ASSERT_TRUE(worldgen::start_anywhere(in, worldgen::find_structure("igloo"), 0, 0, igloo));
        worldgen::place_start(region, feature, random, igloo.start);
        if (live)
            EXPECT_GT(told(), 20);
        else
            EXPECT_TRUE(flags.empty());
        EXPECT_EQ(trace.size(), flags.size() * 4);
        region.discard();
    }
}

}  // namespace
