// SPDX-License-Identifier: GPL-3.0-or-later
// Worlds that a data pack has a say in, held to what vanilla makes of them, bit for bit: the scripts of mcgen.py worldgen_packs
// (generation_script.hpp). One is of a pack of our own, tests/unit/data/worldgen_pack.json, which has every type of density
// function, noise, material rule, carver and source of biomes in every way each can be compiled - most of which no file of the
// jar's has -, one of the noise settings of the jar's that no dimension goes by: the amplified, the large biomes, the caves, the
// floating islands.
#include "generation_script.hpp"

#include "numbers.hpp"
#include "server/packs/read/readers.hpp"
#include "worldgen/generation.hpp"

using namespace pack_numbers;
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

struct Parsed {
    yyjson_doc* const doc;

    explicit Parsed(std::string_view text) : doc(yyjson_read(text.data(), text.size(), 0)) { EXPECT_NE(doc, nullptr) << text; }
    ~Parsed() { yyjson_doc_free(doc); }
    Parsed(const Parsed&) = delete;
    Parsed& operator=(const Parsed&) = delete;
    yyjson_val* root() const { return yyjson_doc_get_root(doc); }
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
            char* const text = at.starts_with("data/mine/worldgen/biome/") ? bare(value) : yyjson_val_write(value, 0, nullptr);
            files[std::string(at.substr(5))] = text;
            put_there.push_back(std::string(at.substr(5)) + "=" + text);
            std::free(text);
        }
        put("mine", put_there);
    }
    // A biome without what it places: that is another reader's, and no chunk is decorated here.
    static char* bare(yyjson_val* biome) {
        yyjson_mut_doc* const doc = yyjson_mut_doc_new(nullptr);
        yyjson_mut_val* const its = yyjson_val_mut_copy(doc, biome);
        for (const char* key : {"features", "carvers"}) {
            yyjson_mut_obj_remove_key(its, key);
            yyjson_mut_obj_add_arr(doc, its, key);
        }
        char* const text = yyjson_mut_val_write(its, 0, nullptr);
        yyjson_mut_doc_free(doc);
        return text;
    }
};

// The worlds of a pack - or of the jar alone -, a preset each and all of their rows in place, as long as this is there.
struct Worlds {
    std::unique_ptr<PackNumbers::Run> registries;
    const Resources all;
    const Numbers numbers;
    Problems problems;
    const Compilation lines;
    const Reading reading;
    Once once;
    Generators& made;
    base::LiveTables tables;

    Worlds(PackNumbers& of, const Strings& packs)
        : registries(of.run(packs)),
          all(of.laid(packs)),
          problems(all),
          reading{all, numbers, problems, lines},
          made(Generators::of(reading, once)) {
        read_biomes(reading, once);
        for (const auto& w : problems.all()) ADD_FAILURE() << w.folder << " " << w.id << ": " << w.what;
    }
    // A preset of the overworld's of the jar's, with what `generator` says instead: {"settings": ..., "biome_source": ...}.
    // ~0u: there is none, with `why`.
    u32 add(const std::string& generator, i32 min_y, i32 height, std::string& why) {
        const Parsed json(generator);
        wg::Preset preset = wg::jar::kPresets[wg::preset::kOverworld];
        Record in(reading, json.root(), nbt::Tag{}, why);
        const u32 settings = made.settings(in, "settings");
        if (settings == Generators::kNone || !made.sources.source(in, "biome_source", preset) ||
            !made.preset(settings, min_y, height, preset, why))
            return ~0u;
        made.presets.push_back(preset);
        return static_cast<u32>(made.presets.size() - 1);
    }
    void put() {
        made.put(once.rows);
        tables.apply(once.rows.patches());
    }
};

constexpr char kOverworldsBiomes[] = R"("biome_source":{"type":"multi_noise","preset":"overworld"})";

// (What the carvers make of a chunk: with their reader, for their heights are counted from a world's bottom and top.)
constexpr bool kCarved = false;

}  // namespace

// Every file of it is one, as vanilla has it: what our own readers find wrong with it they find wrong themselves.
TEST_F(GenerationPack, EveryFileOfItIsRead) {
    lay();
    Worlds worlds(*this, {"mine"});
    for (const std::string_view name : {"every", "old", "odd", "bare"}) {
        std::string why;
        EXPECT_NE(worlds.add("{\"settings\":\"mine:" + std::string(name) + "\"," + kOverworldsBiomes + "}", -64, 384, why), ~0u)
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
                R"({"settings":{"noise":{"min_y":-64,"height":384},"default_block":"stone","default_fluid":"water","noise_router":)"
                R"({"temperature":0,"vegetation":0,"continents":0,"erosion":0,"depth":0,"ridges":0,"chunk_surface_level":0,)"
                R"("final_density":")" +
                    f.name + R"("},"material_rule":"mine:nothing","spawn_target":[],"sea_level":63,"disable_mob_generation":)" +
                    R"(false,"legacy_random_source":)" + (of.legacy ? "true" : "false") + "}," + kOverworldsBiomes + "}",
                -64, 384, why);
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
    EXPECT_GT(asked.size(), 380u);
    EXPECT_EQ(refused, 2 * 197 - asked.size());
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
        std::string why, generator;
        if (const std::string_view settings = "settings "; w.name.starts_with(settings)) {
            generator = "{\"settings\":\"" + w.name.substr(settings.size()) + "\"," + kOverworldsBiomes + "}";
        } else {
            const Parsed dimension(files["mine/dimension/" + w.name.substr(5) + ".json"]);
            char* const text = yyjson_val_write(yyjson_obj_get(dimension.root(), "generator"), 0, nullptr);
            generator = text;
            std::free(text);
        }
        const u32 preset = worlds.add(generator, w.min_y, w.height, why);
        EXPECT_NE(preset, ~0u) << w.name << ": " << why;
        if (preset != ~0u) asked.push_back({&w, preset});
    }
    worlds.put();
    gs::Compared done;
    for (const auto& [w, preset] : asked) {
        SCOPED_TRACE(w->name);
        const worldgen::NoiseWorld world(gs::kSeed, preset);
        gs::expect_same_world(gs::In(w->script), world, w->name, kCarved, done);
    }
    EXPECT_GE(done.chunks, 12 * asked.size());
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
            const u32 preset = worlds.add("{\"settings\":\"" + w.name.substr(settings.size()) + "\"," + kOverworldsBiomes + "}",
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
        gs::expect_same_world(gs::In(w->script), world, w->name, kCarved, done);
    }
    EXPECT_EQ(done.chunks, 7u * 12);
}
