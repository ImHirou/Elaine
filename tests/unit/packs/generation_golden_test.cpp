// SPDX-License-Identifier: GPL-3.0-or-later
// Worlds that a data pack has a say in, held to what vanilla makes of them, bit for bit: the scripts of mcgen.py worldgen_packs
// (generation_script.hpp). One is of a pack of our own, tests/unit/data/worldgen_pack.json, which has every type of density
// function, noise, material rule, carver and source of biomes in every way each can be compiled - most of which no file of the
// jar's has -, one of the noise settings of the jar's that no dimension goes by: the amplified, the large biomes, the caves, the
// floating islands.
#include "generation_script.hpp"

#include "../worldgen_twins.hpp"
#include "generation_worlds.hpp"

using namespace pack_numbers;
using namespace generation_worlds;
namespace gs = generation_script;
namespace wg = proto::gen::worldgen;

namespace {

constexpr char kPack[] = {
#embed "../data/worldgen_pack.json"
};
constexpr u8 kMine[] = {
#embed "../data/worldgen_packs_mine.bin"
};
constexpr u8 kJar[] = {
#embed "../data/worldgen_packs_jar.bin"
};

// The pack of ours, as the server has it while it is on: laid out in a folder, and all of its files read.
struct GenerationPack : PackNumbers {
    std::map<std::string, std::string> files;  // by "mine/worldgen/noise/a.json"

    void lay() {
        const Parsed pack({kPack, sizeof kPack});
        Strings put_there;
        usize i, n;
        yyjson_val *path, *value;
        yyjson_obj_foreach(pack.root(), i, n, path, value) {
            const std::string_view at = yyjson_get_str(path);
            if (!at.starts_with("data/")) continue;  // (pack.mcmeta: PackNumbers::put writes its own)
            char* const text = yyjson_val_write(value, 0, nullptr);
            files[std::string(at.substr(5))] = text;
            put_there.push_back(std::string(at.substr(5)) + "=" + text);
            std::free(text);
        }
        put("mine", put_there);
    }
    // How a world of its script is made: a dimension of the pack's, one of the jar's, or some settings with the overworld's
    // biomes.
    std::string generator_of(const gs::World& w) {
        const auto by = [](std::string_view settings, std::string_view source) {
            return "{\"settings\":\"" + std::string(settings) + "\",\"biome_source\":" + std::string(source) + "}";
        };
        if (const std::string_view settings = "settings "; w.name.starts_with(settings))
            return by(w.name.substr(settings.size()), kOverworldsBiomes);
        if (w.name == "minecraft:overworld") return by(w.name, kOverworldsBiomes);
        if (w.name == "minecraft:the_nether") return by("nether", R"({"type":"multi_noise","preset":"nether"})");
        if (w.name == "minecraft:the_end") return by("end", R"({"type":"the_end"})");
        const Parsed dimension(files["mine/dimension/" + w.name.substr(5) + ".json"]);
        char* const text = yyjson_val_write(yyjson_obj_get(dimension.root(), "generator"), 0, nullptr);
        std::string its = text;
        std::free(text);
        return its;
    }
};

}  // namespace

// Every file of it is one, as vanilla has it: what our own readers find wrong with it they find wrong themselves.
TEST_F(GenerationPack, EveryFileOfItIsRead) {
    lay();
    Worlds worlds(*this, {"mine"});
    for (const std::string_view name : {"every", "old", "odd", "bare"}) {
        std::string why;
        EXPECT_NE(worlds.add("{\"settings\":\"mine:" + std::string(name) + "\",\"biome_source\":" + kOverworldsBiomes + "}", -64,
                             384, why),
                  ~0u)
            << name << ": " << why;
    }
}

// Every function of the pack, as a world's own final density: asked by value and over volumes, by a context without caches, by
// one that was asked nothing before, and by one that was.
TEST_F(GenerationPack, ItsFunctionsAreVanillas) {
    lay();
    const gs::Script script(kMine);
    ASSERT_EQ(script.refused, "");
    ASSERT_EQ(script.no_functions, "");
    ASSERT_EQ(script.functions.size(), 2u);  // (by either source of random numbers)
    Worlds worlds(*this, {"mine"});
    std::vector<std::pair<const gs::Function*, u32>> asked;
    u32 refused = 0;
    for (const gs::Script::Of& of : script.functions)
        for (const gs::Function& f : of.functions) {
            std::string why;
            const u32 preset = worlds.add(
                R"({"settings":{"noise":{"min_y":)" + std::to_string(of.min_y) + ",\"height\":" + std::to_string(of.height) +
                    R"(},"default_fluid":"water","noise_router":)"
                    R"({"temperature":0,"vegetation":0,"continents":0,"erosion":0,"depth":0,"ridges":0,"chunk_surface_level":0,)"
                    R"("final_density":")" +
                    f.name + R"("},"material_rule":"mine:nothing","spawn_target":[],"sea_level":)" + std::to_string(of.sea) +
                    R"(,"disable_mob_generation":false,"legacy_random_source":)" + (of.legacy ? "true" : "false") +
                    "},\"biome_source\":" + kOverworldsBiomes + "}",
                of.min_y, of.height, why);
            // (What ends vanilla in an exception is refused here.)
            EXPECT_EQ(preset == ~0u, !f.wrong.empty()) << f.name << ": " << why << "; vanilla: " << f.wrong;
            refused += preset == ~0u;
            if (preset != ~0u && f.wrong.empty()) asked.push_back({&f, preset});
        }
    worlds.put();
    for (const auto& [f, preset] : asked) {
        const worldgen::NoiseWorld world(gs::kSeed, preset);
        EXPECT_TRUE(gs::same_function(gs::In(f->script), world, world.preset().final_density)) << f->name;
    }
    EXPECT_GT(asked.size(), 410u);
    EXPECT_EQ(refused, 2 * 214 - asked.size());
}

// Its dimensions, and all the settings that none of them goes by.
TEST_F(GenerationPack, ItsWorldsAreVanillas) {
    lay();
    const gs::Script script(kMine);
    Worlds worlds(*this, {"mine"});
    std::vector<std::pair<const gs::World*, u32>> asked;
    for (const gs::World& w : script.worlds) {
        if (w.name.starts_with("minecraft:")) continue;  // (the jar's own: below)
        if (!w.wrong.empty()) continue;
        std::string why;
        const u32 preset = worlds.add(generator_of(w), w.min_y, w.height, why);
        EXPECT_NE(preset, ~0u) << w.name << ": " << why;
        if (preset != ~0u) asked.push_back({&w, preset});
    }
    worlds.put();
    gs::Compared done;
    for (const auto& [w, preset] : asked) {
        SCOPED_TRACE(w->name);
        const worldgen::NoiseWorld world(gs::kSeed, preset);
        gs::expect_same_world(gs::In(w->script), world, w->name, done);
    }
    EXPECT_GE(done.chunks, 12 * asked.size());
}

// The same worlds by the quick ways, those that go by them, held to the plain way at more places than vanilla was asked about: in
// each of them something is of a make that no world of the jar's has.
TEST_F(GenerationPack, ItsWorldsAreTheSameMadeQuickly) {
    lay();
    const gs::Script script(kMine);
    Worlds worlds(*this, {"mine"});
    std::vector<std::pair<std::string, u32>> asked;
    for (const gs::World& w : script.worlds) {
        std::string why;
        const u32 preset = worlds.add(generator_of(w), w.min_y, w.height, why);
        ASSERT_NE(preset, ~0u) << w.name << ": " << why;
        asked.push_back({w.name, preset});
    }
    worlds.put();
    u32 quick = 0;
    std::string others;
    std::mt19937 random(27);
    for (const auto& [name, preset] : asked) {
        SCOPED_TRACE(name);
        const worldgen::NoiseWorld world(gs::kSeed, preset), as_vanilla(gs::kSeed, preset, true);
        if (!world.quick()) {
            others += "\n" + name + ": " + std::string(world.not_quick());
            continue;
        }
        ++quick;
        worldgen_twins::Twins twins(world, as_vanilla);
        for (u32 round = 0; round < 4; ++round) {
            const i32 cx = worldgen_twins::between(random, -4000, 4000), cz = worldgen_twins::between(random, -4000, 4000);
            ASSERT_NO_FATAL_FAILURE(twins.expect_same_chunk(random, cx, cz, round % 2)) << name << ", chunk " << cx << ", " << cz;
        }
    }
    EXPECT_GE(quick, 9u) << "of " << asked.size() << others;
}

// The jar's own: the three dimensions, and the settings that a world preset - amplified, large biomes - or nobody goes by.
TEST_F(PackNumbers, TheSettingsOfTheJarAreVanillas) {
    const gs::Script script(kJar);
    ASSERT_EQ(script.refused, "");
    Worlds worlds(*this, {});
    std::vector<std::pair<const gs::World*, u32>> asked;
    for (const gs::World& w : script.worlds) {
        ASSERT_EQ(w.wrong, "") << w.name;
        if (const std::string_view settings = "settings "; w.name.starts_with(settings)) {
            std::string why;
            const u32 preset =
                worlds.add("{\"settings\":\"" + w.name.substr(settings.size()) + "\",\"biome_source\":" + kOverworldsBiomes + "}",
                           w.min_y, w.height, why);
            ASSERT_NE(preset, ~0u) << w.name << ": " << why;
            asked.push_back({&w, preset});
            continue;
        }
        for (u32 i = 0; i < wg::preset::kCount; ++i)
            if (wg::jar::kPresets[i].dimension == w.name) asked.push_back({&w, i});
    }
    ASSERT_EQ(asked.size(), 7u);
    worlds.put();
    gs::Compared done;
    for (const auto& [w, preset] : asked) {
        SCOPED_TRACE(w->name);
        const worldgen::NoiseWorld world(gs::kSeed, preset);
        gs::expect_same_world(gs::In(w->script), world, w->name, done);
    }
    EXPECT_EQ(done.chunks, 7u * 12);
}
