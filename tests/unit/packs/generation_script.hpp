// SPDX-License-Identifier: GPL-3.0-or-later
// What vanilla makes of the worlds of a data pack, as mcgen.py worldgen_packs has written it down
// (tools/mcgen/extract/WorldgenPacks.java: the order here is the order there), and this server's own beside it: the functions of
// the pack at places and over volumes, each world's origin, router and aquifers, how high its ground is, and chunks step by step.
#pragma once

#include <gtest/gtest.h>
#include <yyjson.h>

#include <algorithm>
#include <bit>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "../terrain_steps.hpp"
#include "base/types.hpp"
#include "proto/gen/current.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/generation.hpp"
#include "world/block.hpp"
#include "worldgen/carver.hpp"
#include "worldgen/climate.hpp"
#include "worldgen/density.hpp"
#include "worldgen/material.hpp"
#include "worldgen/terrain.hpp"

#include PROTO_GEN_WORLDGEN_HPP

namespace generation_script {

namespace wg = proto::gen::worldgen;
using namespace server::packs;

inline constexpr i64 kSeed = 20261227;  // WorldgenPacks.SEED

struct In {
    const u8* p;
    const u8* end;

    explicit In(std::span<const u8> bytes) : p(bytes.data()), end(bytes.data() + bytes.size()) {}
    template <class T>
    T num() {
        if (static_cast<usize>(end - p) < sizeof(T)) {
            ADD_FAILURE() << "the script is at its end";
            p = end;
            return T{};
        }
        const T v = load_le<T>(p);
        p += sizeof(T);
        return v;
    }
    i32 whole() { return num<i32>(); }
    std::span<const u8> bytes() {
        const usize n = std::min(static_cast<usize>(num<u32>()), static_cast<usize>(end - p));
        p += n;
        return {p - n, n};
    }
    std::string str() {
        const std::span<const u8> its = bytes();
        return {reinterpret_cast<const char*>(its.data()), its.size()};
    }
    bool magic(std::string_view want) {
        const bool is = static_cast<usize>(end - p) >= want.size() && std::equal(want.begin(), want.end(), p);
        if (is) p += want.size();
        return is;
    }
};

inline constexpr u64 kFnv = 0xcbf29ce484222325ull;
inline u64 fnv(u64 h, u32 v) {
    for (u32 i = 0; i < 4; ++i) h = (h ^ (v >> (8 * i) & 0xFF)) * 0x100000001b3ull;
    return h;
}
// Float.floatToIntBits: every NaN is one.
inline u32 bits(float v) { return v != v ? 0x7fc00000u : std::bit_cast<u32>(v); }
inline u32 java_hash(std::string_view s) {
    u32 h = 0;
    for (const char c : s) h = h * 31 + static_cast<u8>(c);
    return h;
}

// WorldgenPacks.SHAPES: the size of a volume, and its steps.
inline constexpr i32 kShapes[][6] = {{3, 7, 2, 1, 1, 1},  {3, 4, 3, 4, 8, 4}, {4, 1, 4, 4, 1, 4}, {2, 5, 3, 2, 3, 5},
                                     {1, 24, 1, 1, 1, 1}, {5, 1, 5, 1, 1, 1}, {1, 1, 1, 1, 1, 1}, {2, 3, 2, 16, 16, 16}};

inline u64 volume(worldgen::Sampler& sampler, u32 node, u32 shape, i32 x, i32 y, i32 z) {
    const i32* const s = kShapes[shape];
    const worldgen::Volume v{s[0], s[1], s[2], x, y, z, s[3], s[4], s[5]};
    std::vector<float> values(v.size());
    sampler.volume(node, values.data(), v);
    u64 h = kFnv;
    terrain_steps::in_vanillas_order(v, [&](u32 at) { h = fnv(h, bits(values[at])); });
    return h;
}

// A function by every way there is of asking for it (WorldgenPacks.function). What is wrong is said once.
inline testing::AssertionResult same_function(In in, const worldgen::NoiseWorld& world, u32 node) {
    const auto wrong = [](std::string how, i32 x, i32 y, i32 z) {
        return testing::AssertionFailure() << how << " at " << x << ", " << y << ", " << z;
    };
    const auto number = [](u32 b) { return std::to_string(std::bit_cast<float>(b)); };
    worldgen::Sampler uncached(world.noises(), false), fresh(world.noises()), context(world.noises());
    for (u32 n = 0; n < 20; ++n) {
        const i32 x = in.whole(), y = in.whole(), z = in.whole();
        const u32 want = in.num<u32>(), got = bits(uncached.value(node, x, y, z));
        if (got != want) return wrong("a value is " + number(got) + " and not " + number(want), x, y, z);
    }
    for (u32 shape = 0; shape < std::size(kShapes); ++shape) {
        const i32 x = in.whole(), y = in.whole(), z = in.whole();
        fresh.reset();
        if (volume(fresh, node, shape, x, y, z) != in.num<u64>()) return wrong("volume " + std::to_string(shape), x, y, z);
    }
    // One context, asked again and again: what it answers hangs on what it was asked before.
    context.reset();
    const i32 x0 = in.whole(), y0 = in.whole(), z0 = in.whole();
    for (u32 n = 0; n < 24; ++n) {
        const u32 kind = in.num<u8>();
        const i32 x = x0 + in.num<u8>() - 16, y = y0 + in.num<u8>() - 16, z = z0 + in.num<u8>() - 16;
        const u64 want = in.num<u64>();
        const u64 got = kind == 0 ? bits(context.value(node, x, y, z)) : volume(context, node, kind - 1, x, y, z);
        if (got != want)
            return wrong(
                "question " + std::to_string(n) + " of one context, " +
                    (kind == 0 ? "a value: " + number(static_cast<u32>(got)) + " and not " + number(static_cast<u32>(want))
                               : "volume " + std::to_string(kind - 1)),
                x, y, z);
    }
    return testing::AssertionSuccess();
}

// WorldgenGolden.stage: what a chunk has come to.
struct Stage {
    u64 blocks = kFnv, heights = kFnv, marks = kFnv;
    u32 marked = 0;

    static Stage of(const worldgen::Terrain& t) {
        Stage s;
        for (u32 i = 0; i < t.sections * 4096; ++i) s.blocks = fnv(s.blocks, t.blocks[i]);
        for (const i32* map : {t.world_surface_wg, t.ocean_floor_wg})
            for (u32 i = 0; i < 256; ++i) s.heights = fnv(s.heights, static_cast<u32>(map[i]));
        for (u32 section = 0; section < t.sections; ++section)
            for (const u16 mark : t.post_process[section]) ++s.marked, s.marks = fnv(s.marks, section << 12 | mark);
        return s;
    }
    static Stage read(In& in) {
        Stage s;
        s.blocks = in.num<u64>(), s.heights = in.num<u64>(), s.marked = in.num<u32>(), s.marks = in.num<u64>();
        return s;
    }
    std::string against(const Stage& want) const {
        std::string out;
        if (blocks != want.blocks) out += " its blocks,";
        if (heights != want.heights) out += " its heights,";
        if (marked != want.marked || marks != want.marks) out += " its marks,";
        return out;
    }
};

// What there is to one world of a script: made, or what vanilla said when it was not.
struct World {
    std::string name, settings, wrong;  // ("x:dimension", or "settings x:name": those in the height of an overworld)
    i32 min_y, height;
    std::span<const u8> script;
};
struct Function {
    std::string name, wrong;
    std::span<const u8> script;
};
struct Script {
    std::string name, refused, no_functions;
    struct Of {
        bool legacy;
        i32 min_y, height, sea;  // what its heights are counted from (VerticalAnchor.Context)
        std::vector<Function> functions;
    };
    std::vector<Of> functions;
    std::vector<World> worlds;

    explicit Script(std::span<const u8> bytes) {
        In in(bytes);
        EXPECT_TRUE(in.magic("WGPACK03"));
        name = in.str(), refused = in.str();
        if (!refused.empty()) return;
        no_functions = in.str();
        In fn(in.bytes());
        for (i32 n = no_functions.empty() ? fn.whole() : 0; n > 0; --n) {
            Of& of = functions.emplace_back();
            of.legacy = fn.num<u8>() != 0;
            of.min_y = fn.whole(), of.height = fn.whole(), of.sea = fn.whole();
            for (i32 k = fn.whole(); k > 0; --k) {
                Function& f = of.functions.emplace_back();
                f.name = fn.str(), f.wrong = fn.str();
                if (f.wrong.empty()) f.script = fn.bytes();
            }
        }
        for (i32 n = in.whole(); n > 0; --n) {
            World& w = worlds.emplace_back();
            w.name = in.str(), w.settings = in.str(), w.min_y = in.whole(), w.height = in.whole(), w.wrong = in.str();
            w.script = in.bytes();
        }
        EXPECT_EQ(in.p, in.end) << "the script was not read to its end";
    }
};

// How many of a world's parts were held against vanilla's, and what of a chunk is not looked at.
struct Compared {
    u32 roots = 0, columns = 0, chunks = 0;
};

// A world, from where it begins to twelve of its chunks (WorldgenPacks.world).
inline void expect_same_world(In in, const worldgen::NoiseWorld& world, const std::string& name, Compared& done) {
    const wg::Preset& preset = world.preset();
    worldgen::Sampler sampler(world.noises()), climate(world.noises()), uncached(world.noises(), false);
    i32 x = 0, z = 0;
    worldgen::spawn_origin(sampler, preset, x, z);
    const i32 want_x = in.whole(), want_z = in.whole();
    EXPECT_TRUE(x >> 4 == want_x && z >> 4 == want_z)
        << name << " begins at chunk " << (x >> 4) << ", " << (z >> 4) << " and not at " << want_x << ", " << want_z;
    // (The components of NoiseRouter, then Aquifer.Config's, by their names in the game's code.)
    const std::map<std::string, u32> nodes = {
        {"router/temperature", preset.temperature},
        {"router/vegetation", preset.vegetation},
        {"router/continents", preset.continents},
        {"router/erosion", preset.erosion},
        {"router/depth", preset.depth},
        {"router/ridges", preset.ridges},
        {"router/chunkSurfaceLevel", preset.chunk_surface_level},
        {"router/finalDensity", preset.final_density},
        {"aquifer/barrierNoise", preset.aquifer.barrier},
        {"aquifer/fluidLevelFloodednessNoise", preset.aquifer.floodedness},
        {"aquifer/fluidLevelSpreadNoise", preset.aquifer.spread},
        {"aquifer/lavaNoise", preset.aquifer.lava},
        {"aquifer/exclusion", preset.aquifer.exclusion},
        {"aquifer/surfaceLevel", preset.aquifer.surface_level},
    };
    for (i32 n = in.whole(); n > 0; --n) {
        const std::string root = in.str();
        const auto at = nodes.find(root);
        ASSERT_NE(at, nodes.end()) << name << ": " << root;
        for (u32 k = 0; k < 6; ++k) {
            const i32 px = in.whole(), py = in.whole(), pz = in.whole();
            const u32 want = in.num<u32>(), got = bits(uncached.value(at->second, px, py, pz));
            EXPECT_EQ(got, want) << name << ": " << root << " at " << px << ", " << py << ", " << pz << " is "
                                 << std::bit_cast<float>(got) << " and not " << std::bit_cast<float>(want);
        }
        ++done.roots;
    }
    for (u32 n = 0; n < 6; ++n, ++done.columns) {
        const i32 cx = in.whole(), cz = in.whole();
        EXPECT_EQ(worldgen::base_height(world, sampler, cx, cz, wg::kWorldSurfaceWg), in.whole())
            << name << ": the height at " << cx << ", " << cz;
        EXPECT_EQ(worldgen::base_height(world, sampler, cx, cz, wg::kOceanFloorWg), in.whole())
            << name << ": the floor at " << cx << ", " << cz;
    }
    // (As the server makes a chunk: of what it shares with a square of sixteen, of which it is this one or that.)
    worldgen::TerrainArea area;
    worldgen::CarverArea carvers;
    const auto terrain = std::make_unique<worldgen::Terrain>();
    const auto grid = std::make_unique<worldgen::BiomeGrid>();
    const auto mask = std::make_unique<worldgen::CarvingMask>();
    const u32 sections = world.level_sections();
    std::vector<u16> own(sections * 64);
    for (i32 n = in.whole(); n > 0; --n, ++done.chunks) {
        const i32 cx = in.whole(), cz = in.whole();
        const std::string where = name + ", chunk " + std::to_string(cx) + ", " + std::to_string(cz);
        climate.reset();
        worldgen::fill_biome_grid(climate, world.generation(), cx, cz, world.level_min_y(), sections, *grid, own.data());
        u64 biomes = kFnv;
        for (u32 s = 0; s < sections; ++s)
            for (u32 bx = 0; bx < 4; ++bx)
                for (u32 by = 0; by < 4; ++by)
                    for (u32 bz = 0; bz < 4; ++bz)
                        biomes = fnv(biomes, java_hash(world::biome_name(own[s * 64 + (by << 4 | bz << 2 | bx)])));
        EXPECT_EQ(biomes, in.num<u64>()) << where << ": its biomes";
        biomes = kFnv;
        for (const u16 b : terrain_steps::biomes_of_blocks(world, *grid, cx, cz))
            biomes = fnv(biomes, java_hash(world::biome_name(b)));
        EXPECT_EQ(biomes, in.num<u64>()) << where << ": the biomes of its blocks";
        const Stage noise = Stage::read(in), surface = Stage::read(in), whole = Stage::read(in);
        const i32 x0 = cx - static_cast<i32>(done.chunks & 3), z0 = cz - static_cast<i32>(done.chunks >> 2 & 3);
        const auto made = [&](const Stage& want, const char* what, auto&& make) {
            terrain->begin(world, cx, cz);
            if (world.height() > 0) {
                area.begin(world, sampler, x0, z0, 4);
                worldgen::NoiseChunk chunk(world, sampler, cx, cz, nullptr, &area);
                make(chunk);
            }
            EXPECT_EQ(Stage::of(*terrain).against(want), "") << where << what;
        };
        made(noise, ", the noise", [&](worldgen::NoiseChunk& chunk) {
            terrain_steps::noise_alone(world, chunk, *terrain, static_cast<u16>(proto::gen::block::kStone));
        });
        made(surface, ", with nothing carved out of it",
             [&](worldgen::NoiseChunk& chunk) { worldgen::build_terrain(world, chunk, *grid, nullptr, *terrain); });
        made(whole, ", as it is", [&](worldgen::NoiseChunk& chunk) {
            carvers.begin(world, uncached, x0, z0, 4);
            mask->begin(world), carvers.mark(cx, cz, *mask);
            worldgen::build_terrain(world, chunk, *grid, mask.get(), *terrain);
        });
    }
    EXPECT_EQ(in.p, in.end) << name << ": the script was not read to its end";
}

}  // namespace generation_script
