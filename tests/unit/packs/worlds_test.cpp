// SPDX-License-Identifier: GPL-3.0-or-later
// The dimensions that data packs bring (server/packs/read/dimensions.cpp), as a start of the server has them: a row each, by the
// numbers that the world keeps; what keeps the server from starting; what is left of one whose pack is gone.
#include <algorithm>
#include <memory>

#include "base/workers.hpp"
#include "numbers.hpp"
#include "server/dimensions.hpp"
#include "server/options.hpp"
#include "server/packs/start.hpp"
#include "server/save/world_info.hpp"
#include "server/settings.hpp"
#include "world/gen_chunk.hpp"
#include "world/generator.hpp"
#include "worldgen/generation.hpp"
#include "worldgen/generator.hpp"
#include "worldgen/starts.hpp"

#include PROTO_GEN_STATIC_IDS_HPP
#include PROTO_GEN_DIMENSION_TYPES_HPP
#include PROTO_GEN_WORLDGEN_HPP

using namespace pack_numbers;
using server::DimensionRow;
using server::kDimensions;
using server::kNoDimension;
using server::WorldInfo;
namespace b = proto::gen::block;
namespace biome = proto::reg::worldgen_biome;
namespace wg = proto::gen::worldgen;

namespace {

std::string flat(const std::string& type, const std::string& layers, const std::string& more = R"(,"biome":"minecraft:plains")") {
    return R"({"type":")" + type + R"(","generator":{"type":"minecraft:flat","settings":{"layers":[)" + layers + "]" + more +
           "}}}";
}
std::string of_noise(const std::string& type, const std::string& settings, const std::string& source) {
    return R"({"type":")" + type + R"(","generator":{"type":"minecraft:noise","settings":)" + settings + R"(,"biome_source":)" +
           source + "}}";
}
constexpr char kLayers[] = R"({"height":1,"block":"minecraft:bedrock"},{"height":3,"block":"minecraft:sandstone"})";
constexpr char kOverworlds[] = R"({"type":"minecraft:multi_noise","preset":"minecraft:overworld"})";
constexpr char kDebug[] = R"({"type":"minecraft:the_nether","generator":{"type":"debug"}})";

struct PackWorlds : PackNumbers {
    server::Settings s;

    PackWorlds() { s.level_name = dir.path, s.level_seed = "7"; }
    // The packs of the world, in the folder where a start looks for them.
    void has(const std::string& name, const Strings& files, const std::string& filter = {}) const {
        put("datapacks/" + name, files, filter);
    }
    void takes_out(const std::string& name) const { std::filesystem::remove_all(dir.path + "/datapacks/" + name); }
    // A start of the server, as far as what its packs say. False, with `err`.
    bool starts(WorldInfo& world) {
        err.clear();
        return server::packs::find_packs(s, world, err) && server::packs::read_packs(world, nullptr, err);
    }
    // ...and as far as its world, whose files are written.
    bool opens(WorldInfo& world) {
        base::Workers workers{0};
        return starts(world) && open_world(s, workers, world, err);
    }
    // What a server says that does not start with these files; "": it does.
    std::string refuses(const Strings& files, const std::string& filter = {}) {
        has("wrong", files, filter);
        std::string said;
        {
            WorldInfo world;
            if (!starts(world)) said = err.empty() ? "?" : err;
        }
        takes_out("wrong");
        EXPECT_EQ(server::dimension_count(), 3u);  // (the table is the program's again)
        return said;
    }
};

// The names of the table, in its order; behind a stroke those that are not there.
std::string table() {
    std::string out;
    for (u32 d = 0; d < kDimensions.size(); ++d)
        out += (d == server::dimension_count() ? " | " : d ? " " : "") + std::string(kDimensions[d].name);
    return out;
}
constexpr char kThree[] = "minecraft:overworld minecraft:the_nether minecraft:the_end";

}  // namespace

// Each generator there is (ChunkGenerators): what its row says, and what is written down of it with the world.
TEST_F(PackWorlds, AreThereWithARowEach) {
    has("a", {"x/dimension/arena.json=" + flat("minecraft:overworld", kLayers, R"(,"biome":"minecraft:desert")"),
              "x/dimension/deep/nothing.json=" +
                  flat("minecraft:the_end", "", R"(,"biome":"minecraft:the_void","structure_overrides":[],"features":true)"),
              std::string("x/dimension/every.json=") + kDebug,
              "x/dimension/second.json=" + of_noise("minecraft:overworld", R"("minecraft:overworld")", kOverworlds),
              "x/dimension/burnt.json=" + of_noise("minecraft:the_nether", R"("minecraft:nether")",
                                                   R"({"type":"minecraft:fixed","biome":"minecraft:basalt_deltas"})")});
    WorldInfo world;
    ASSERT_TRUE(opens(world)) << err;
    EXPECT_EQ(table(), std::string(kThree) + " x:arena x:burnt x:deep/nothing x:every x:second");
    ASSERT_EQ(server::dimension_count(), 8u);
    EXPECT_EQ(kDimensions[1].generator, DimensionRow::kOwn);  // (the three are what they were)
    EXPECT_EQ(kDimensions[1].preset, wg::preset::kNether);

    const DimensionRow& arena = kDimensions[3];
    EXPECT_EQ(arena.path, "x/arena");
    EXPECT_STREQ(arena.thread, "tick-arena");
    EXPECT_EQ(arena.type, proto::reg::dimension_type::kOverworld);
    EXPECT_EQ(arena.generator, DimensionRow::kFlat);
    EXPECT_EQ(arena.biome, biome::kDesert);
    EXPECT_EQ(arena.sea_level, -63);  // FlatLevelSource.getSeaLevel
    ASSERT_NE(arena.flat, nullptr);
    ASSERT_EQ(arena.flat->layers.size(), 2u);
    EXPECT_EQ(arena.flat->layers[1].state, b::kSandstone);
    EXPECT_EQ(arena.flat->layers[1].height, 3u);
    EXPECT_FALSE(arena.flat->own_sets || arena.flat->features);
    EXPECT_TRUE(arena.flat->lakes.empty());

    const DimensionRow& burnt = kDimensions[4];
    EXPECT_EQ(burnt.generator, DimensionRow::kNoise);
    EXPECT_EQ(burnt.type, proto::reg::dimension_type::kTheNether);
    EXPECT_GE(burnt.preset, +wg::preset::kCount);
    EXPECT_EQ(burnt.sea_level, 32);  // noise_settings/nether.json
    EXPECT_EQ(wg::kPresets[burnt.preset].biome_source, wg::BiomeSource::kFixed);
    EXPECT_EQ(wg::kPresets[burnt.preset].name, "x:burnt");

    const DimensionRow& nothing = kDimensions[5];
    EXPECT_EQ(nothing.path, "x/deep/nothing");
    EXPECT_STREQ(nothing.thread, "tick-deep/not~5");  // (fifteen letters are all the system keeps)
    ASSERT_NE(nothing.flat, nullptr);
    EXPECT_TRUE(nothing.flat->layers.empty() && nothing.flat->own_sets && nothing.flat->sets.empty() && nothing.flat->features);

    EXPECT_EQ(kDimensions[6].generator, DimensionRow::kDebug);
    EXPECT_EQ(kDimensions[6].sea_level, 63);  // DebugLevelSource.getSeaLevel
    EXPECT_EQ(kDimensions[6].biome, biome::kPlains);
    EXPECT_EQ(kDimensions[7].generator, DimensionRow::kNoise);
    EXPECT_NE(kDimensions[7].preset, burnt.preset);

    // The numbers of a file are the world's: as the packs came, not as they are sorted today.
    EXPECT_EQ(world.kept.of(4).height, 256);
    EXPECT_EQ(world.kept.of(5).min_y, 0);
    EXPECT_EQ(world.kept.of(7).min_y, -64);
    EXPECT_FALSE(world.is_flat());  // (which is of the overworld's)
    EXPECT_TRUE(world.has_terrain(kDimensions[4]));
    EXPECT_FALSE(world.has_terrain(arena));
    EXPECT_EQ(world.chunk_dir(5), dir.path + "/chunks/x/deep/nothing");
}

// A chunk of one that noise makes, by a preset of its own: of the overworld's settings and biomes it is the overworld's; what
// differs is of the settings it names.
TEST_F(PackWorlds, NoiseMakesAChunkByTheRowsPreset) {
    has("a", {"x/dimension/as_it_is.json=" + of_noise("minecraft:overworld", R"("minecraft:overworld")", kOverworlds),
              "x/dimension/large.json=" + of_noise("minecraft:overworld", R"("minecraft:large_biomes")", kOverworlds),
              "x/dimension/low.json=" + of_noise("minecraft:the_nether", R"("minecraft:nether")",
                                                 R"({"type":"minecraft:multi_noise","preset":"minecraft:nether"})")});
    WorldInfo world;
    ASSERT_TRUE(starts(world)) << err;
    ASSERT_EQ(server::dimension_count(), 6u);
    const auto made = [](u32 preset, u32 sections) {
        auto c = std::make_unique<world::GenChunk>();
        worldgen::NoiseGenerator(7, {}, preset).make_base(5, -9, world::GenAround{}, *c);
        EXPECT_EQ(c->sections_count, sections);
        std::vector<u16> states;
        for (u32 at = 0; at < c->sections_count * world::Section::kVolume; ++at)
            states.push_back(c->sections[at / world::Section::kVolume].get(at % world::Section::kVolume));
        states.insert(states.end(), c->cells, c->cells + c->sections_count * 64);
        return states;
    };
    const auto overworlds = made(wg::preset::kOverworld, 24);
    EXPECT_EQ(made(kDimensions[3].preset, 24), overworlds);
    EXPECT_NE(made(kDimensions[4].preset, 24), overworlds);
    EXPECT_EQ(made(kDimensions[5].preset, 16), made(wg::preset::kNether, 16));
}

// FlatLevelSource with something in it: an area of four chunks a side of which the four in the middle are decorated, by the row's
// generator.
struct Area {
    std::unique_ptr<worldgen::NoiseGenerator> gen;
    std::unique_ptr<world::GenChunk> chunks[16];
    i32 min_y;

    Area(const DimensionRow& row, i64 seed, i32 x0, i32 z0)
        : gen(server::generator_of(row, seed, worldgen::own_structures())), min_y(gen->world().level_min_y()) {
        world::GenChunk* all[16];
        for (u32 i = 0; i < 16; ++i)
            chunks[i].reset(world::GenChunk::make(gen->world().level_sections())), all[i] = chunks[i].get();
        gen->make_bases(x0, z0, world::GenAround{}, all);
        gen->decorate(all, x0, z0, 1, world::GenAround{});
    }
    // By a place in the area.
    u16 at(i32 x, i32 y, i32 z) const {
        const world::GenChunk& c = *chunks[(x >> 4) + (z >> 4) * 4];
        return c.sections[(y - min_y) >> 4].get(static_cast<u32>(x) & 15, static_cast<u32>(y - min_y) & 15,
                                                static_cast<u32>(z) & 15);
    }
};

TEST_F(PackWorlds, WhatGrowsOnLayersGrows) {
    constexpr char kGround[] = R"({"height":1,"block":"minecraft:bedrock"},{"height":60,"block":"minecraft:stone"},)"
                               R"({"height":3,"block":"minecraft:dirt"},{"height":1,"block":"minecraft:grass_block"})";
    constexpr char kGrass[] = R"(,{"height":1,"block":"minecraft:short_grass"})";
    constexpr char kSea[] = R"({"height":4,"block":"minecraft:sand"},{"height":12,"block":"minecraft:water"})";
    constexpr char kRoof[] =
        R"({"height":4,"block":"minecraft:sand"},{"height":3,"block":"air"},{"height":1,"block":"minecraft:glass"})";
    const std::string none = R"(,"structure_overrides":[])";
    has("a",
        {"x/dimension/a.json=" + flat("minecraft:overworld", kGround + std::string(kGrass),
                                      R"(,"biome":"minecraft:flower_forest","features":true)" + none),
         "x/dimension/b.json=" + flat("minecraft:overworld", kSea, R"(,"biome":"minecraft:warm_ocean","features":true)" + none),
         "x/dimension/c.json=" + flat("minecraft:overworld", "", R"(,"biome":"minecraft:the_void","features":true)" + none),
         "x/dimension/d.json=" + flat("minecraft:overworld", "", R"(,"biome":"minecraft:plains","features":true)" + none),
         "x/dimension/e.json=" + flat("minecraft:overworld", kGround, R"(,"biome":"minecraft:plains","lakes":true)" + none),
         "x/dimension/f.json=" + flat("minecraft:overworld", kRoof, R"(,"biome":"minecraft:warm_ocean","features":true)" + none),
         std::string("x/dimension/g.json=") + kDebug});
    WorldInfo world;
    ASSERT_TRUE(starts(world)) << err;
    ASSERT_EQ(server::dimension_count(), 10u);
    {
        // Grass is no ground (Heightmap.Types.MOTION_BLOCKING): it is laid behind all that the biome brings, where nothing is.
        const Area a(kDimensions[3], 7, 40, 40);
        EXPECT_TRUE(a.gen->is_flat() && !a.gen->only_layers() && !a.gen->has_starts());
        EXPECT_EQ(a.gen->spawn_height(), -64 + 66);
        EXPECT_EQ(a.gen->sea_level(), -63);
        u32 other = 0;
        for (i32 x = 16; x < 48; ++x)
            for (i32 z = 16; z < 48; ++z) {
                EXPECT_EQ(a.at(x, -64, z), b::kBedrock);
                const u16 on_top = a.at(x, 1, z);
                EXPECT_NE(on_top, world::kAir) << x << " " << z;
                other += on_top != b::kShortGrass;
            }
        EXPECT_GT(other, 5u);  // (what a plain is covered with beside it)
        EXPECT_EQ(a.at(3, 0, 3), b::kGrassBlock);
        EXPECT_EQ(a.at(3, 1, 3), world::kAir);  // (a chunk that is ground and no more, so far)
    }
    {
        // Water is ground, with what grows in it.
        const Area sea(kDimensions[4], 7, 40, 40);
        EXPECT_EQ(sea.gen->spawn_height(), -64 + 16);
        u32 grown = 0;
        for (i32 x = 16; x < 48; ++x)
            for (i32 z = 16; z < 48; ++z)
                for (i32 y = -60; y < -48; ++y) {
                    ASSERT_NE(sea.at(x, y, z), world::kAir) << x << " " << y << " " << z;
                    grown += sea.at(x, y, z) != b::kWater;
                }
        EXPECT_GT(grown, 20u);  // (seagrass)
    }
    {
        // A layer over air lies where its height says.
        const Area roof(kDimensions[8], 7, 40, 40);
        EXPECT_FALSE(roof.gen->only_layers());
        for (i32 x = 16; x < 48; ++x)
            for (i32 z = 16; z < 48; ++z) ASSERT_TRUE(roof.at(x, -57, z) == b::kGlass && roof.at(x, -58, z) == world::kAir);
    }
    {
        // Nothing but air: only the void itself has something in it (voidGen) - what a player of `minecraft:the_void` stands on.
        const Area the_void(kDimensions[5], 7, -1, -1), empty(kDimensions[6], 7, -1, -1);
        EXPECT_EQ(the_void.at(16 + 8, -61, 16 + 8), b::kCobblestone);
        EXPECT_EQ(the_void.at(16 + 9, -61, 16 + 8), b::kStone);
        EXPECT_TRUE(empty.gen->only_layers());
        EXPECT_EQ(empty.gen->spawn_height(), -64);
    }
    EXPECT_FALSE(server::generator_of(kDimensions[7], 7, {})->only_layers());  // (its lakes)
    {
        const Area all(kDimensions[9], 7, -1, -1);  // (the nether's heights: from nought)
        EXPECT_FALSE(all.gen->is_flat() || all.gen->only_layers() || all.gen->has_starts());
        EXPECT_EQ(all.gen->spawn_height(), 64);
        EXPECT_EQ(all.at(16 + 1, 70, 16 + 3), b::kStone);
        EXPECT_EQ(all.at(16 + 5, 60, 16 + 9), b::kBarrier);
        EXPECT_EQ(all.at(16 + 5, 61, 16 + 9), world::kAir);
        // A chest among them has something behind it, as in any chunk (a block entity that nothing is known of yet).
        const world::GenChunk& first = *all.chunks[1 + 4];
        u32 with = 0;
        for (u32 i = 0; i < 256; ++i)
            with += (world::flags_of(first.sections[4].get(6 << 8 | i)) & world::state::kBlockEntity) != 0;
        EXPECT_EQ(first.block_entities.size(), with);
    }
}

// ChunkGeneratorStructureState.createForFlat: the sets it names and no others - of those that its biome has any of -, rings that
// no seed moves; a structure stands on the layers.
TEST_F(PackWorlds, WhatStandsOnLayersStands) {
    const std::string ground = R"({"height":30,"block":"minecraft:stone"},{"height":1,"block":"minecraft:grass_block"})";
    has("a",
        {"x/dimension/all.json=" + flat("minecraft:overworld", ground),
         "x/dimension/named.json=" + flat("minecraft:overworld", ground,
                                          R"(,"biome":"minecraft:plains","structure_overrides":["minecraft:strongholds",)"
                                          R"("minecraft:villages","minecraft:nether_complexes","minecraft:villages"])"),
         "x/dimension/none.json=" + flat("minecraft:overworld", ground,
                                         R"(,"biome":"minecraft:plains","structure_overrides":["minecraft:nether_complexes"])")});
    WorldInfo world;
    ASSERT_TRUE(starts(world)) << err;
    ASSERT_EQ(server::dimension_count(), 6u);
    const auto all = server::generator_of(kDimensions[3], 7, worldgen::own_structures());
    const auto named = server::generator_of(kDimensions[4], 7, worldgen::own_structures());
    const auto other = server::generator_of(kDimensions[4], 8, worldgen::own_structures());
    EXPECT_GT(all->placements().order().size(), 5u);
    EXPECT_EQ(named->placements().order().size(), 2u);
    EXPECT_TRUE(server::generator_of(kDimensions[5], 7, worldgen::own_structures())->only_layers());
    EXPECT_TRUE(server::generator_of(kDimensions[3], 7, {})->only_layers());  // (a world that is to have none)
    ASSERT_EQ(named->placements().ring_count(), 128u);
    worldgen::RingSearch one(named->world().noises()), two(other->world().noises());
    for (u32 i = 0; i < 128; ++i) EXPECT_EQ(named->placements().ring(i, one), other->placements().ring(i, two)) << i;

    const u32 village = worldgen::find_structure("minecraft:village_plains");
    u32 villages = 0;
    for (i32 sx = 0; sx < 4; ++sx) {
        const std::unique_ptr<world::GenStarts> square(named->make_starts(sx, 0));
        for (const worldgen::Start& start : worldgen::Starts(*square)) {
            EXPECT_EQ(start.structure, village);  // (a stronghold is further off)
            EXPECT_LE(start.box.y0, -33);
            EXPECT_GT(start.box.y1, -33);
            ++villages;
        }
    }
    EXPECT_GE(villages, 1u);
}

// Layers may lie in a world of any height there is (DimensionType: 16 to 4064): what grows and stands on them does it wherever
// they end, and is cut off where the world does.
TEST_F(PackWorlds, LayersLieInAWorldOfAnyHeight) {
    const auto type = [](const char* name, i32 min_y, i32 height) {
        return "x/dimension_type/" + std::string(name) +
               R"(.json={"ambient_light":0,"coordinate_scale":1,"has_skylight":true,"has_ceiling":false,)"
               R"("has_ender_dragon_fight":false,"monster_spawn_light_level":0,"monster_spawn_block_light_limit":0,)"
               R"("infiniburn":"#minecraft:infiniburn_overworld","logical_height":16,"min_y":)" +
               std::to_string(min_y) + R"(,"height":)" + std::to_string(height) + "}";
    };
    const auto of = [](const char* in, u32 stone, const char* more) {
        return flat(in,
                    R"({"height":)" + std::to_string(stone) +
                        R"(,"block":"minecraft:stone"},{"height":1,"block":"minecraft:grass_block"})",
                    more);
    };
    constexpr char kForest[] = R"(,"biome":"minecraft:forest","features":true,"structure_overrides":[])",
                   kVillages[] = R"(,"biome":"minecraft:plains","structure_overrides":["minecraft:villages"])";
    has("a", {type("high", -2032, 4064), type("low", 0, 16), "x/dimension/a.json=" + of("x:high", 3000, kForest),
              "x/dimension/b.json=" + of("x:high", 4062, kForest), "x/dimension/c.json=" + of("x:low", 3, kForest),
              "x/dimension/d.json=" + of("x:high", 1500, kVillages), "x/dimension/e.json=" + of("x:high", 3000, kVillages)});
    WorldInfo world;
    ASSERT_TRUE(starts(world)) << err;
    ASSERT_EQ(server::dimension_count(), 8u);
    const auto there = [&](const Area& a, i32 y) {  // (how much of that layer is no air)
        u32 n = 0;
        for (i32 x = 16; x < 48; ++x)
            for (i32 z = 16; z < 48; ++z) n += a.at(x, y, z) != world::kAir;
        return n;
    };
    constexpr i32 kTop = -2032 + 3001;
    const Area high(kDimensions[3], 7, 40, 40), full(kDimensions[4], 7, 40, 40), low(kDimensions[5], 7, 40, 40);
    EXPECT_EQ(high.gen->spawn_height(), kTop);
    EXPECT_EQ(there(high, kTop - 1), 32u * 32);
    EXPECT_GT(there(high, kTop), 20u);
    EXPECT_GT(there(high, kTop + 5), 20u) << "the crowns of trees";
    EXPECT_EQ(there(full, 2030), 32u * 32);
    EXPECT_GT(there(full, 2031), 0u) << "one block is left over the ground, for what is no higher";
    EXPECT_EQ(there(low, 3), 32u * 32);
    EXPECT_GT(there(low, 4), 20u);

    // FlatLevelSource.getBaseHeight begins at the layer that has the number of the world's highest y (2031): a village stands on
    // top where there are fewer, and where there are more in the stone, that far from the bottom.
    for (const auto& [d, stands] : {std::pair{6u, -2032 + 1501}, {7u, 0}}) {
        const auto villages = server::generator_of(kDimensions[d], 7, worldgen::own_structures());
        u32 found = 0;
        for (i32 sx = 0; sx < 4; ++sx) {
            const std::unique_ptr<world::GenStarts> square(villages->make_starts(sx, 0));
            for (const worldgen::Start& start : worldgen::Starts(*square)) {
                EXPECT_LE(start.box.y0, stands);
                EXPECT_GE(start.box.y0, stands - 24);
                EXPECT_GT(start.box.y1, stands);
                ++found;
            }
        }
        EXPECT_GE(found, 1u) << d;
    }
}

// WorldDimensions.bake: a file of a pack's is ahead of what the world was made with, of the three as well.
TEST_F(PackWorlds, OneOfTheThreeMayBeAPacks) {
    has("a",
        {"minecraft/dimension/overworld.json=" + flat("minecraft:overworld", kLayers),
         "minecraft/dimension/the_end.json=" + of_noise("minecraft:the_end", R"("minecraft:end")", R"({"type":"the_end"})")});
    WorldInfo world;
    ASSERT_TRUE(opens(world)) << err;
    EXPECT_EQ(table(), kThree);
    EXPECT_EQ(kDimensions[0].generator, DimensionRow::kFlat);
    EXPECT_EQ(kDimensions[0].preset,
              wg::preset::kOverworld);  // (in its place: whoever asks for the overworld's finds this one's)
    EXPECT_EQ(kDimensions[1].generator, DimensionRow::kOwn);
    EXPECT_EQ(kDimensions[2].generator, DimensionRow::kNoise);
    EXPECT_EQ(kDimensions[2].preset, wg::preset::kEnd);
    EXPECT_EQ(wg::kPresets[wg::preset::kEnd].name, "minecraft:the_end");
    EXPECT_TRUE(world.is_flat());
    EXPECT_EQ(world.kept.of(0).height, 0);  // (the three have the heights they always had: nothing to be written down)
}

// A world is made of its dimensions: one that is wrong keeps the server from starting, and is told by its name.
TEST_F(PackWorlds, OneThatIsWrongKeepsTheServerFromStarting) {
    const auto file = [](const std::string& text) { return Strings{"x/dimension/a.json=" + text}; };
    const auto expect = [&](const Strings& files, const char* part, const std::string& filter = {}) {
        const std::string said = refuses(files, filter);
        EXPECT_NE(said.find(part), std::string::npos) << files[0] << "\n-> " << said << "\nnot: " << part;
    };
    EXPECT_EQ(refuses(file(flat("minecraft:overworld", kLayers))), "");
    expect(file("{}"), "data/x/dimension/a.json of file/wrong: No key type");
    expect(file("[]"), "data/x/dimension/a.json of file/wrong: Not a JSON object");
    expect(file(R"({"generator":{"type":"debug"}})"), "type");
    expect(file(R"({"type":"minecraft:overworld"})"), "generator");
    expect(file(flat("minecraft:nowhere", kLayers)), "nowhere");
    expect(file(R"({"type":"minecraft:overworld","generator":{"type":"minecraft:swirl"}})"), "minecraft:swirl");
    expect(file(R"({"type":"minecraft:overworld","generator":{"type":"minecraft:flat"}})"), "settings");
    // FlatLayerInfo.CODEC: "Codec.intRange(0, DimensionType.Y_SIZE)"; FlatLevelGeneratorSettings.validateHeight
    expect(file(flat("minecraft:overworld", R"({"height":4065,"block":"stone"})")), "height");
    expect(file(flat("minecraft:overworld", R"({"height":-1,"block":"stone"})")), "height");
    expect(file(flat("minecraft:overworld", R"({"height":4064,"block":"stone"},{"height":1,"block":"stone"})")),
           "Sum of layer heights is > 4064");
    expect(file(flat("minecraft:overworld", R"({"height":1,"block":"minecraft:no_block"})")), "no_block");
    expect(file(R"({"type":"minecraft:overworld","generator":{"type":"minecraft:flat","settings":{}}})"), "layers");
    expect(file(flat("minecraft:overworld", kLayers, R"(,"lakes":1)")), "Not a boolean: 1");
    expect(file(of_noise("minecraft:overworld", R"("minecraft:none")", kOverworlds)), "none");
    expect(file(of_noise("minecraft:overworld", R"("minecraft:overworld")", R"({"type":"minecraft:multi_noise"})")),
           "No key preset");
    // What this server cannot do, and says so.
    const std::string low =
        R"("ambient_light":0,"coordinate_scale":1,"has_skylight":true,"has_ceiling":false,"has_ender_dragon_fight":false,)"
        R"("monster_spawn_light_level":0,"monster_spawn_block_light_limit":0,"logical_height":128,"min_y":0,)"
        R"("infiniburn":"#minecraft:infiniburn_overworld","height":)";
    // (A dimension may be as low as it likes, and one of the three of another's type.)
    EXPECT_EQ(refuses({"x/dimension/a.json=" + flat("x:low", kLayers), "x/dimension_type/low.json={" + low + "128}"}), "");
    EXPECT_EQ(refuses({"minecraft/dimension/overworld.json=" + flat("minecraft:the_nether", kLayers)}), "");
    expect({std::string("minecraft/dimension/overworld.json=") +
            R"({"type":"minecraft:overworld","generator":{"type":"minecraft:debug"}})"},
           "minecraft:debug");
    expect({R"(x/dimension/a.json={"type":{)" + low + R"(256},"generator":{"type":"debug"}})"}, "written out");
    // A filter over what one of the three is of.
    expect({"x/function/f.mcfunction=say hi"}, "minecraft:the_end", "dimension_type/the_end.json");
    // A name is a folder.
    expect({"x/dimension/a/../b.json=" + flat("minecraft:overworld", kLayers)}, "");
    // More than there are threads for, and one less.
    Strings many;
    for (u32 i = 0; i < server::kMostDimensions - 3; ++i)
        many.push_back("x/dimension/d" + std::to_string(i) + ".json=" + flat("minecraft:overworld", kLayers));
    EXPECT_EQ(refuses(many), "");
    many.push_back("x/dimension/more.json=" + flat("minecraft:overworld", kLayers));
    expect(many, "this server runs no more than 31");
}

// "lenientOptionalFieldOf": what is wrong of these is as if it were not there.
TEST_F(PackWorlds, AFlatOnesBiomeAndStructuresAreLenient) {
    has("a",
        {"x/dimension/a.json=" + flat("minecraft:overworld", kLayers, R"(,"biome":"x:none","structure_overrides":["x:none"])"),
         "x/dimension/b.json=" + flat("minecraft:overworld", kLayers, ""),
         "x/dimension/c.json=" +
             flat("minecraft:overworld", kLayers,
                  R"(,"biome":"minecraft:taiga","structure_overrides":["minecraft:villages","minecraft:strongholds"])"),
         "x/dimension/d.json=" + flat("minecraft:overworld", kLayers, R"(,"structure_overrides":"minecraft:villages")")});
    WorldInfo world;
    ASSERT_TRUE(starts(world)) << err;
    ASSERT_EQ(server::dimension_count(), 7u);
    for (const u32 d : {3u, 4u}) {
        EXPECT_EQ(kDimensions[d].biome, biome::kPlains) << d;
        EXPECT_FALSE(kDimensions[d].flat->own_sets) << d;
    }
    EXPECT_EQ(kDimensions[5].biome, biome::kTaiga);
    EXPECT_TRUE(kDimensions[5].flat->own_sets);
    ASSERT_EQ(kDimensions[5].flat->sets.size(), 2u);
    EXPECT_EQ(kDimensions[6].flat->sets.size(), 1u);
}

// A pack that is taken out takes its dimension with it, and what the world has of it - chunks, a border, the numbers in its
// files - is there again with the pack: under its name, whichever number it has by then.
TEST_F(PackWorlds, OneWhosePackIsGoneKeepsItsName) {
    has("m", {"x/dimension/m.json=" + flat("minecraft:overworld", kLayers)});
    {
        WorldInfo world;
        ASSERT_TRUE(opens(world)) << err;
        ASSERT_EQ(table(), std::string(kThree) + " x:m");
        EXPECT_EQ(kDimensions[3].in_file, 3);
    }
    has("a", {"a/dimension/first.json=" + flat("minecraft:overworld", kLayers)});
    {
        WorldInfo world;
        ASSERT_TRUE(opens(world)) << err;
        ASSERT_EQ(table(), std::string(kThree) + " x:m a:first");  // (as they came)
        EXPECT_EQ(kDimensions[4].in_file, 4);
    }
    takes_out("m");
    {
        WorldInfo world;
        ASSERT_TRUE(opens(world)) << err;
        ASSERT_EQ(table(), std::string(kThree) + " a:first | x:m");
        EXPECT_EQ(kDimensions[3].in_file, 4);
        EXPECT_EQ(server::dimension_from_file(4), 3u);
        const u32 gone = server::dimension_from_file(3);
        EXPECT_EQ(gone, 4u);
        EXPECT_FALSE(server::DimensionSet().has(gone));
        EXPECT_EQ(server::DimensionSet().named("x:m"), kNoDimension);
        EXPECT_EQ(server::dimension_from_file(5), kNoDimension);
    }
    takes_out("a");
    {
        WorldInfo world;  // (no pack is on: what was of one is known by its name all the same)
        ASSERT_TRUE(opens(world)) << err;
        ASSERT_EQ(table(), std::string(kThree) + " | x:m a:first");
    }
    has("m", {"x/dimension/m.json=" + flat("minecraft:overworld", kLayers)});
    WorldInfo world;
    ASSERT_TRUE(opens(world)) << err;
    ASSERT_EQ(table(), std::string(kThree) + " x:m | a:first");
    EXPECT_EQ(kDimensions[3].in_file, 3);
}

// A dimension may be of another height than when its chunks were made: they are read to the height it has (TallWorld), the server
// starts, and what the world says of it is what it is now.
TEST_F(PackWorlds, OnesHeightMayBecomeAnother) {
    const auto of_type = [&](i32 min_y, i32 height) {
        has("a", {"x/dimension/a.json=" + flat("x:t", kLayers),
                  R"(x/dimension_type/t.json={"ambient_light":0,"coordinate_scale":1,"has_skylight":true,"has_ceiling":false,)"
                  R"("has_ender_dragon_fight":false,"monster_spawn_light_level":0,"monster_spawn_block_light_limit":0,)"
                  R"("infiniburn":"#minecraft:infiniburn_overworld","logical_height":)" +
                      std::to_string(std::min(height, 128)) + R"(,"min_y":)" + std::to_string(min_y) + R"(,"height":)" +
                      std::to_string(height) + "}"});
    };
    using Height = std::pair<i32, i32>;
    const auto opened = [&] {
        WorldInfo world;
        EXPECT_TRUE(opens(world)) << err;
        return Height{world.kept.of(3).min_y, world.kept.of(3).height};
    };
    of_type(-32, 320);
    EXPECT_EQ(opened(), (Height{-32, 320}));
    of_type(-32, 256);
    EXPECT_EQ(opened(), (Height{-32, 256}));
    std::filesystem::create_directories(dir.path + "/chunks/x/a");
    std::ofstream(dir.path + "/chunks/x/a/r.0.0.bin") << "a region";
    of_type(-2032, 4064);
    EXPECT_EQ(opened(), (Height{-2032, 4064}));
    of_type(0, 16);
    EXPECT_EQ(opened(), (Height{0, 16}));
    // One that is gone is what it was, for when it is back.
    takes_out("a");
    EXPECT_EQ(opened(), (Height{0, 16}));
}

// One of the three whose type a pack says anew: its terrain is the settings' it always had, as they lie in such a level
// (NoiseSettings.clampToHeightAccessor), and the world writes its height down for as long as it is another.
TEST_F(PackWorlds, TheOverworldMayBeginElsewhere) {
    const auto overworld = [&](i32 min_y, i32 height) {
        has("a", {R"(minecraft/dimension_type/overworld.json={"ambient_light":0,"coordinate_scale":1,"has_skylight":true,)"
                  R"("has_ceiling":false,"has_ender_dragon_fight":false,"monster_spawn_light_level":0,)"
                  R"("monster_spawn_block_light_limit":0,"infiniburn":"#minecraft:infiniburn_overworld","logical_height":128,)"
                  R"("min_y":)" +
                  std::to_string(min_y) + R"(,"height":)" + std::to_string(height) + "}"});
    };
    const auto preset = [] { return wg::kPresets[wg::preset::kOverworld]; };
    {
        overworld(-32, 256);
        WorldInfo world;
        ASSERT_TRUE(opens(world)) << err;
        EXPECT_EQ(preset().level_min_y, -32);
        EXPECT_EQ(preset().level_height, 256);
        EXPECT_EQ(preset().min_y, -32);
        EXPECT_EQ(preset().height, 256);
        EXPECT_EQ(preset().noise_under, 32);  // (ChunkGenerator.getMinY is the settings' -64 yet)
        EXPECT_EQ(world.kept.of(0).min_y, -32);
        EXPECT_EQ(world.kept.of(0).height, 256);
        EXPECT_EQ(preset().biome_source, wg::BiomeSource::kMultiNoise);
    }
    {
        // As high as any may be: the noise lies in the middle of it, where it always did.
        overworld(-2032, 4064);
        WorldInfo world;
        ASSERT_TRUE(opens(world)) << err;
        EXPECT_EQ(preset().level_min_y, -2032);
        EXPECT_EQ(preset().level_height, 4064);
        EXPECT_EQ(preset().min_y, -64);
        EXPECT_EQ(preset().height, 384);
        EXPECT_EQ(preset().gen_depth, 384);
        EXPECT_EQ(preset().noise_under, 0);
        EXPECT_EQ(world.kept.of(0).min_y, -2032);
        EXPECT_EQ(world.kept.of(0).height, 4064);
    }
    takes_out("a");
    WorldInfo world;
    ASSERT_TRUE(opens(world)) << err;
    EXPECT_EQ(world.kept.of(0).height, 0);
}

// A new world is made of the preset that `level-type` names (WorldDimensionData.create), the jar's or a pack's, and is made with
// that from then on, whatever the settings and the packs say later.
TEST_F(PackWorlds, ALevelTypeIsAnyPreset) {
    const auto json_of = [&] {
        std::ifstream in(dir.path + "/world.json", std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    };
    const auto again = [&] {
        for (const char* file : {"/world.json", "/session.lock"}) std::filesystem::remove(dir.path + file);
    };
    // Normal and flat are this server's own word, with a pack as without.
    for (const char* type : {"minecraft:normal", "minecraft:flat", "minecraft:nowhere", "Not an identifier"}) {
        s.level_type = type;
        WorldInfo world;
        ASSERT_TRUE(opens(world)) << type << ": " << err;
        EXPECT_TRUE(world.kept.made_with.empty()) << type;
        EXPECT_EQ(kDimensions[0].generator, DimensionRow::kWorld) << type;
        EXPECT_EQ(world.flat, s.level_type == "minecraft:flat") << type;
        EXPECT_NE(json_of().find("\"format\": 1,"), std::string::npos);
        again();
    }
    // One of the jar's, and no pack is on. Its nether and its end are what they always are.
    s.level_type = "minecraft:large_biomes";
    {
        WorldInfo world;
        ASSERT_TRUE(opens(world)) << err;
        ASSERT_EQ(world.kept.made_with.size(), 1u);
        EXPECT_EQ(world.kept.made_with[0].first, "minecraft:overworld");
        EXPECT_EQ(kDimensions[0].generator, DimensionRow::kNoise);
        EXPECT_EQ(kDimensions[1].generator, DimensionRow::kOwn);
        EXPECT_FALSE(world.flat || world.is_flat());
        EXPECT_NE(wg::kPresets[0].continents, wg::jar::kPresets[0].continents);  // (another noise)
    }
    EXPECT_NE(json_of().find("\"format\": 3,"), std::string::npos) << json_of();
    s.level_type = "minecraft:flat";
    {
        WorldInfo world;  // (what it was made with counts)
        ASSERT_TRUE(opens(world)) << err;
        EXPECT_EQ(kDimensions[0].generator, DimensionRow::kNoise);
        has("a", {"minecraft/dimension/overworld.json=" + flat("minecraft:overworld", kLayers)}, "^dimension/");
    }
    {
        WorldInfo world;  // (...but where a pack has the dimension; a filter is about packs)
        ASSERT_TRUE(opens(world)) << err;
        EXPECT_EQ(kDimensions[0].generator, DimensionRow::kFlat);
        EXPECT_EQ(world.kept.made_with.size(), 1u);
        has("a", {"x/function/f.mcfunction=say hi"}, "^dimension/");
    }
    {
        WorldInfo world;
        ASSERT_TRUE(opens(world)) << err;
        EXPECT_EQ(kDimensions[0].generator, DimensionRow::kNoise);
    }
    takes_out("a"), again();
    // The jar's others: what makes amplified ground is no more than a chunk may cost; and a world of every state is none here.
    for (const char* type : {"minecraft:amplified", "minecraft:single_biome_surface"}) {
        s.level_type = type;
        WorldInfo world;
        ASSERT_TRUE(opens(world)) << type << ": " << err;
        EXPECT_EQ(kDimensions[0].generator, DimensionRow::kNoise) << type;
        EXPECT_EQ(kDimensions[2].generator, DimensionRow::kOwn) << type;
        EXPECT_EQ(wg::kPresets[0].biome_source == wg::BiomeSource::kFixed, s.level_type.ends_with("surface")) << type;
        again();
    }
    {
        s.level_type = "minecraft:debug_all_block_states";
        WorldInfo world;
        EXPECT_FALSE(starts(world));
        EXPECT_NE(err.find("no world whose overworld is minecraft:debug"), std::string::npos) << err;
    }

    // A pack's: with a dimension of its own, without an end, and its nether is not the jar's.
    const std::string preset = R"({"dimensions":{"overworld":)" + flat("overworld", kLayers) + R"(,"x:moon":)" +
                               flat("the_end", "") + R"(,"the_nether":)" + flat("the_nether", kLayers) + "}}";
    has("p", {"x/worldgen/world_preset/islands.json=" + preset});
    s.level_type = "x:islands";
    {
        WorldInfo world;
        ASSERT_TRUE(opens(world)) << err;
        EXPECT_EQ(table(), std::string(kThree) + " x:moon");
        for (const u32 d : {0u, 1u, 3u}) EXPECT_EQ(kDimensions[d].generator, DimensionRow::kFlat) << d;
        EXPECT_EQ(world.without, 1u << server::kEndDimension);
        EXPECT_EQ(server::dimensions_of(s.options, world.without).named("minecraft:the_end"), kNoDimension);
        EXPECT_TRUE(world.is_flat());
    }
    takes_out("p");
    {
        WorldInfo world;  // (the preset is not asked again: the world has what it said)
        ASSERT_TRUE(opens(world)) << err;
        EXPECT_EQ(table(), std::string(kThree) + " x:moon");
        EXPECT_EQ(kDimensions[1].generator, DimensionRow::kFlat);
        EXPECT_EQ(world.without, 1u << server::kEndDimension);
        EXPECT_EQ(world.kept.made_with.size(), 4u);
    }
    again();
    // A pack that says `normal` anew, which is what packs of terrain do; the nether and the end are not wanted.
    has("p", {"minecraft/worldgen/world_preset/normal.json=" + preset});
    s.level_type = "minecraft:normal", s.generate_nether_and_end = false;
    {
        WorldInfo world;
        ASSERT_TRUE(opens(world)) << err;
        EXPECT_EQ(kDimensions[0].generator, DimensionRow::kFlat);
        EXPECT_EQ(kDimensions[1].generator, DimensionRow::kOwn);
        EXPECT_EQ(table(), std::string(kThree) + " x:moon");
    }
    again();
    for (const auto& [file, part] : std::vector<std::pair<std::string, const char*>>{
             {R"({"dimensions":{"the_nether":)" + flat("the_nether", kLayers) + "}}", "Missing overworld dimension"},
             {"{}", "dimensions"},
             {R"({"dimensions":{"overworld":{"type":"overworld"}}})", "generator"}}) {
        has("p", {"minecraft/worldgen/world_preset/normal.json=" + file});
        WorldInfo world;
        EXPECT_FALSE(starts(world)) << file;
        EXPECT_NE(err.find(part), std::string::npos) << file << "\n-> " << err;
    }
}

// `generator-settings`, of a flat world: "FlatLevelGeneratorSettings.CODEC.parse(...).resultOrPartial(LOGGER::error)", and what
// is none changes nothing.
TEST_F(PackWorlds, AFlatWorldIsOfWhatTheSettingsSay) {
    s.level_type = "flat";
    s.generator_settings = std::string(R"({"layers":[)") + kLayers + R"(],"biome":"desert","structure_overrides":[]})";
    {
        WorldInfo world;
        ASSERT_TRUE(opens(world)) << err;
        ASSERT_EQ(kDimensions[0].generator, DimensionRow::kFlat);
        EXPECT_EQ(kDimensions[0].flat->layers.size(), 2u);
        EXPECT_EQ(kDimensions[0].biome, biome::kDesert);
        EXPECT_EQ(kDimensions[1].generator, DimensionRow::kOwn);
        EXPECT_TRUE(world.is_flat());
    }
    for (const char* wrong : {R"({"biome":"desert"})", R"({"layers":[{"block":"stone","height":9999}]})"}) {
        for (const char* file : {"/world.json", "/session.lock"}) std::filesystem::remove(dir.path + file);
        s.generator_settings = wrong;
        WorldInfo world;
        ASSERT_TRUE(opens(world)) << wrong << ": " << err;
        EXPECT_EQ(kDimensions[0].generator, DimensionRow::kWorld) << wrong;
        EXPECT_TRUE(world.flat && world.kept.made_with.empty()) << wrong;
    }
    // (What is no object at all vanilla does not start with: server/settings.cpp has seen to it before.)
    for (const char* wrong : {"[", "[]"}) {
        for (const char* file : {"/world.json", "/session.lock"}) std::filesystem::remove(dir.path + file);
        s.generator_settings = wrong;
        WorldInfo world;
        EXPECT_FALSE(starts(world)) << wrong;
        EXPECT_NE(err.find("generator-settings is no JSON object"), std::string::npos) << err;
    }
}

// What the world was made with is no pack's: where it and the packs are more than is read of all together, and it is the most of
// that, it is not what goes. The server does not start, and the world has lost nothing.
TEST_F(PackWorlds, WhatTheWorldWasMadeWithIsNeverTooMuch) {
    const auto json_of = [&] {
        std::ifstream in(dir.path + "/world.json", std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    };
    has("p", {R"(x/worldgen/world_preset/w.json={"dimensions":{"overworld":)" +
              flat("overworld", kLayers, R"(,"biome":"plains","note":")" + std::string(6'500'000, 'x') + '"') + "}}"});
    s.level_type = "x:w";
    {
        WorldInfo world;
        ASSERT_TRUE(opens(world)) << err;
        ASSERT_EQ(world.kept.made_with.size(), 3u);
    }
    takes_out("p");
    const std::string before = json_of();
    for (const char* name : {"a", "b", "c"})
        has(name,
            {std::string(name) + R"(/worldgen/noise/n.json={"base_octave":-5,"octave_count":3})" + std::string(4'300'000, ' ')});
    {
        WorldInfo world;
        EXPECT_FALSE(starts(world));
        EXPECT_NE(err.find("the world itself (world.json: dimensions) is not read"), std::string::npos) << err;
        EXPECT_NE(err.find("the server does not start"), std::string::npos) << err;
    }
    EXPECT_TRUE(json_of() == before);
    for (const char* name : {"a", "b", "c"}) takes_out(name);
    WorldInfo world;
    ASSERT_TRUE(opens(world)) << err;
    EXPECT_EQ(kDimensions[0].generator, DimensionRow::kFlat);
}

// Every preset of a pack's is read, whether a world is made of it or not: with a mistake in one vanilla does not start either.
// What nobody is made of may be as high as it likes, and a world of all states.
TEST_F(PackWorlds, PresetsThatNobodyUsesAreLookedAt) {
    const std::string display =
        R"({"display":"minecraft:stone","settings":{"layers":[)" + std::string(kLayers) + R"(],"biome":"plains"}})";
    EXPECT_EQ(refuses({"x/worldgen/world_preset/a.json={\"dimensions\":{\"overworld\":" + flat("the_nether", kLayers) + "}}",
                       std::string("x/worldgen/world_preset/b.json={\"dimensions\":{\"overworld\":") + kDebug + "}}",
                       "x/worldgen/flat_level_generator_preset/c.json=" + display}),
              "");
    for (const auto& [file, part] : std::vector<std::pair<std::string, const char*>>{
             {"x/worldgen/world_preset/a.json={\"dimensions\":{\"x:moon\":" + flat("the_nether", kLayers) + "}}",
              "Missing overworld"},
             {"x/worldgen/world_preset/a.json={\"dimensions\":{\"overworld\":" + flat("x:none", kLayers) + "}}", "x:none"},
             {"x/worldgen/world_preset/a.json={}", "No key dimensions"},
             {"x/worldgen/flat_level_generator_preset/c.json={\"display\":\"x:none\",\"settings\":{\"layers\":[]}}", "x:none"},
             {"x/worldgen/flat_level_generator_preset/c.json={\"display\":\"stone\",\"settings\":{}}", "No key layers"}}) {
        const std::string said = refuses({file});
        EXPECT_NE(said.find(part), std::string::npos) << file << "\n-> " << said;
    }
}

// DebugLevelSource.getBlockStateFor: 35723 states in rows of ceil(sqrt(35723)) = 190, 189 of them.
TEST(DebugWorld, HasEveryStateOnce) {
    using worldgen::every_state_at;
    ASSERT_EQ(world::state::kCount, 35723u);
    EXPECT_EQ(every_state_at(1, 1), world::kAir);  // (which is the first of all)
    EXPECT_EQ(every_state_at(1, 3), b::kStone);
    EXPECT_EQ(every_state_at(1, 4), world::kAir);
    EXPECT_EQ(every_state_at(2, 3), world::kAir);
    EXPECT_EQ(every_state_at(-1, 3), world::kAir);
    EXPECT_EQ(every_state_at(3, 1), 190);
    std::vector<u32> seen(world::state::kCount);
    for (i32 x = -20; x < 500; ++x)
        for (i32 z = -20; z < 500; ++z) ++seen[every_state_at(x, z)];
    for (u32 s = 1; s < seen.size(); ++s) ASSERT_EQ(seen[s], 1u) << s;
}
