// SPDX-License-Identifier: GPL-3.0-or-later
// The dimensions that data packs bring (server/packs/read/dimensions.cpp), as a start of the server has them: a row each, by the
// numbers that the world keeps; what keeps the server from starting; what is left of one whose pack is gone.
#include <algorithm>
#include <memory>

#include "base/workers.hpp"
#include "numbers.hpp"
#include "server/dimensions.hpp"
#include "server/packs/start.hpp"
#include "server/save/world_info.hpp"
#include "server/settings.hpp"
#include "world/gen_chunk.hpp"
#include "world/generator.hpp"
#include "worldgen/generation.hpp"
#include "worldgen/generator.hpp"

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
    EXPECT_FALSE(arena.flat->own_sets || arena.flat->lakes || arena.flat->features);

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
        EXPECT_EQ(world.kept.of(0).min_y, -32);
        EXPECT_EQ(world.kept.of(0).height, 256);
        EXPECT_EQ(preset().biome_source, wg::BiomeSource::kMultiNoise);
    }
    takes_out("a");
    WorldInfo world;
    ASSERT_TRUE(opens(world)) << err;
    EXPECT_EQ(world.kept.of(0).height, 0);
}

// DebugLevelSource.getBlockStateFor: 35723 states in rows of ceil(sqrt(35723)) = 190, 189 of them.
TEST(DebugWorld, HasEveryStateOnce) {
    using world::DebugGenerator;
    ASSERT_EQ(world::state::kCount, 35723u);
    EXPECT_EQ(DebugGenerator::state_at(1, 1), world::kAir);  // (which is the first of all)
    EXPECT_EQ(DebugGenerator::state_at(1, 3), b::kStone);
    EXPECT_EQ(DebugGenerator::state_at(1, 4), world::kAir);
    EXPECT_EQ(DebugGenerator::state_at(2, 3), world::kAir);
    EXPECT_EQ(DebugGenerator::state_at(-1, 3), world::kAir);
    EXPECT_EQ(DebugGenerator::state_at(3, 1), 190);
    std::vector<u32> seen(world::state::kCount);
    for (i32 x = -20; x < 500; ++x)
        for (i32 z = -20; z < 500; ++z) ++seen[DebugGenerator::state_at(x, z)];
    // (A row is a hundred and ninety wide and what is asked of it may be 189, which is the next one's first: getBlockStateFor
    // has "worldZ > GRID_HEIGHT", and there are 190 places from 0 to 189.)
    for (u32 s = 1; s < seen.size(); ++s) ASSERT_EQ(seen[s], 1u) << s;

    world::ChunkArena arena;
    world::SectionAllocator alloc(arena);
    auto c = std::make_unique<world::Chunk>();
    c->x = 0, c->z = 0, c->sections_count = 16;
    DebugGenerator made(0, 7);
    made.generate(*c, alloc);
    EXPECT_EQ(c->sections[4].get(1, 6, 3), b::kStone);  // y 70
    EXPECT_EQ(c->sections[4].get(0, 6, 3), world::kAir);
    EXPECT_EQ(c->sections[3].get(5, 12, 9), b::kBarrier);  // y 60
    EXPECT_EQ(c->sections[3].get(5, 11, 9), world::kAir);
    EXPECT_EQ(c->biome[15], 7);
}
