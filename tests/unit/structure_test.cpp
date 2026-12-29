// SPDX-License-Identifier: GPL-3.0-or-later
// Where structures start, against what vanilla computes: tests/unit/data/worldgen_structures.bin,
// written by tools/mcgen/extract/WorldgenStructures.java (`mcgen.py worldgen golden --emit`) from
// the 26.3 jar's own classes. The layout is in the Java file, beside the code that writes it.
#include <gtest/gtest.h>

#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "golden_chunk.hpp"
#include "nbt/nbt.hpp"
#include "nbt/snbt.hpp"
#include "terrain_steps.hpp"
#include "world/block.hpp"
#include "worldgen/beard.hpp"
#include "worldgen/density.hpp"
#include "worldgen/generator.hpp"
#include "worldgen/java_hash.hpp"
#include "worldgen/names.hpp"
#include "worldgen/pieces.hpp"
#include "worldgen/starts.hpp"
#include "worldgen/structure.hpp"

#include PROTO_GEN_WORLDGEN_STRUCTURES_HPP

using namespace worldgen;
namespace st = proto::gen::worldgen::structure;

namespace {

constexpr unsigned char kStructures[] = {
#embed "data/worldgen_structures.bin"
};
constexpr unsigned char kNetherStructures[] = {
#embed "data/worldgen_structures_nether.bin"
};
constexpr unsigned char kEndStructures[] = {
#embed "data/worldgen_structures_end.bin"
};

struct In {
    const unsigned char* p = kStructures;
    const unsigned char* end = kStructures + sizeof kStructures;

    template <class T>
    T num() {
        EXPECT_LE(p + sizeof(T), end);
        const T v = load_le<T>(p);
        p += sizeof(T);
        return v;
    }
    std::string str() {
        const u32 n = num<u32>();
        std::string text(reinterpret_cast<const char*>(p), n);
        p += n;
        return text;
    }
};

constexpr u64 kFnv = 0xcbf29ce484222325ull;
u64 fnv(u64 h, u32 v) {
    for (u32 i = 0; i < 4; ++i) h = (h ^ ((v >> (8 * i)) & 0xFF)) * 0x100000001b3ull;
    return h;
}

// A start's tag as the script holds it (WorldgenStructures.brief): the text, or - of a start of many
// pieces - how long the text is and a number made of it. With STRUCTURE_TEXTS=<directory> in the
// environment every such text is written there, as the script's are with WORLDGEN_TEXTS.
std::string brief(const std::string& what, const std::string& text) {
    if (text.size() <= 2048) return text;
    if (const char* dir = std::getenv("STRUCTURE_TEXTS"); dir && *dir) {
        std::string lines;
        for (usize i = 0; i < text.size(); ++i) {  // (a piece a line)
            if (text.compare(i, 3, "},{") == 0) {
                lines += "},\n";
                ++i;
            } else {
                lines += text[i];
            }
        }
        if (std::FILE* f = std::fopen((std::string(dir) + "/ours " + what + ".txt").c_str(), "w")) {
            std::fputs(lines.c_str(), f);
            std::fputc('\n', f);
            std::fclose(f);
        }
    }
    u64 h = kFnv;
    for (const char c : text) h = (h ^ static_cast<u8>(c)) * 0x100000001b3ull;
    char out[48];
    std::snprintf(out, sizeof out, "#%llx:%zu", static_cast<unsigned long long>(h), text.size());
    return out;
}

// The script, read once: its parts lie one behind the other.
struct Golden {
    struct Region {
        i32 x0, z0, size;
        std::vector<std::vector<ChunkAt>> sets;  // of each set, the chunks of the region that are its
    };
    struct World {
        i64 seed;
        std::vector<std::string> sets;
        std::vector<Region> regions;
        std::vector<ChunkAt> rings;
    };
    struct Column {
        i32 x, z, surface, floor;
        u64 hash;
        bool whole;
        std::vector<std::pair<i32, i32>> runs;  // so many blocks of a state, from the bottom up
    };
    struct Question {
        u8 kind;
        i32 x, y, z, y0, y1, structure;
        u8 answer;
    };
    struct Script {
        i32 cx, cz;
        std::vector<Question> questions;
    };
    struct Order {
        std::vector<i64> added, walked;
    };
    struct Beard {
        struct Rigid {
            i32 box[6];
            u8 adjustment;
            i32 delta;
        };
        struct Point {
            i32 x, y, z;
            float value;
        };
        struct Volume {
            i32 v[9];
            u64 hash;
            i32 bent;
        };
        std::vector<Rigid> rigids;
        std::vector<std::array<i32, 3>> junctions;
        std::vector<Point> points;
        Volume volumes[2];
    };

    std::vector<World> worlds;
    std::vector<Column> columns;
    std::vector<std::string> biomes;
    std::vector<Script> scripts;
    std::vector<Order> orders;
    u64 kernel_hash = 0;
    std::vector<Beard> beards;
    const unsigned char* sites = nullptr;  // where the sites of the ported structures begin: read by their test

    Golden() {
        In in;
        EXPECT_EQ(std::string_view(reinterpret_cast<const char*>(in.p), 8), "WGSTRU03");
        in.p += 8;
        worlds.resize(in.num<u32>());
        for (World& w : worlds) {
            w.seed = in.num<i64>();
            w.sets.resize(in.num<u32>());
            for (std::string& name : w.sets) name = in.str();
            w.regions.resize(in.num<u32>());
            for (Region& r : w.regions) {
                r.x0 = in.num<i32>();
                r.z0 = in.num<i32>();
                r.size = in.num<i32>();
                r.sets.resize(w.sets.size());
                for (auto& of : r.sets) {
                    of.resize(in.num<u32>());
                    for (ChunkAt& at : of) {
                        at.x = r.x0 + in.num<u8>();
                        at.z = r.z0 + in.num<u8>();
                    }
                }
            }
            for (const std::string& name : w.sets) {
                if (name != "strongholds") continue;  // (the one set in rings)
                w.rings.resize(in.num<u32>());
                for (ChunkAt& at : w.rings) {
                    at.x = in.num<i32>();
                    at.z = in.num<i32>();
                }
            }
        }
        columns.resize(in.num<u32>());
        for (Column& c : columns) {
            c.x = in.num<i32>();
            c.z = in.num<i32>();
            c.surface = in.num<i32>();
            c.floor = in.num<i32>();
            c.hash = in.num<u64>();
            c.whole = in.num<u8>() != 0;
            if (!c.whole) continue;
            c.runs.resize(in.num<u32>());
            for (auto& run : c.runs) {
                run.first = in.num<i32>();
                run.second = in.num<i32>();
            }
        }
        biomes.resize(in.num<u32>());
        for (std::string& name : biomes) name = in.str();
        scripts.resize(in.num<u32>());
        const u32 questions = in.num<u32>();
        for (Script& s : scripts) {
            s.cx = in.num<i32>();
            s.cz = in.num<i32>();
            s.questions.resize(questions);
            for (Question& q : s.questions) {
                q = {};
                q.kind = in.num<u8>();
                q.x = in.num<i32>();
                if (q.kind == 0) {
                    q.y = in.num<i32>();
                    q.z = in.num<i32>();
                } else {
                    q.z = in.num<i32>();
                    q.y0 = in.num<i32>();
                    q.y1 = in.num<i32>();
                    q.structure = in.num<i32>();
                }
                q.answer = in.num<u8>();
            }
        }
        orders.resize(in.num<u32>());
        for (Order& o : orders) {
            const u32 n = in.num<u32>();
            o.added.resize(n);
            o.walked.resize(n);
            for (i64& key : o.added) key = in.num<i64>();
            for (i64& key : o.walked) key = in.num<i64>();
        }
        kernel_hash = in.num<u64>();
        beards.resize(in.num<u32>());
        for (Beard& b : beards) {
            b.rigids.resize(in.num<u32>());
            for (Beard::Rigid& r : b.rigids) {
                for (i32& v : r.box) v = in.num<i32>();
                r.adjustment = in.num<u8>();
                r.delta = in.num<i32>();
            }
            b.junctions.resize(in.num<u32>());
            for (auto& j : b.junctions)
                for (i32& v : j) v = in.num<i32>();
            b.points.resize(in.num<u32>());
            for (Beard::Point& p : b.points) {
                p.x = in.num<i32>();
                p.y = in.num<i32>();
                p.z = in.num<i32>();
                p.value = in.num<float>();
            }
            for (Beard::Volume& v : b.volumes) {
                for (i32& c : v.v) c = in.num<i32>();
                v.hash = in.num<u64>();
                v.bent = in.num<i32>();
            }
        }
        sites = in.p;
    }
};

const Golden& golden() {
    static const Golden g;
    return g;
}

constexpr u64 kAll = (u64{1} << st::kStructureCount) - 1;

std::string show(const std::vector<ChunkAt>& chunks) {
    std::string text;
    for (const ChunkAt& at : chunks) text += std::to_string(at.x) + "," + std::to_string(at.z) + " ";
    return text;
}

}  // namespace

// StructurePlacement.isStructureChunk of every set, for every chunk of three regions of three
// worlds: the spread, the four ways a set is thinned out, the outposts that keep away from
// villages, and the strongholds that lie there.
TEST(Structure, SetsHaveTheChunksVanillasHave) {
    for (const Golden::World& w : golden().worlds) {
        const NoiseWorld world(w.seed);
        const StructurePlacements placements(world, kAll);
        RingSearch search(world.noises());
        std::vector<u32> sets;  // the world's sets, in the order a chunk tries them
        for (u32 set = 0; set < st::kSetCount; ++set)
            if (placements.possible(set)) sets.push_back(set);
        ASSERT_EQ(sets.size(), w.sets.size());
        for (u32 i = 0; i < sets.size(); ++i) ASSERT_TRUE(is_named(st::kSets[sets[i]].name, w.sets[i])) << w.sets[i];
        u32 found = 0;
        for (const Golden::Region& r : w.regions)
            for (u32 i = 0; i < sets.size(); ++i) {
                std::vector<ChunkAt> got;
                for (i32 x = 0; x < r.size; ++x)
                    for (i32 z = 0; z < r.size; ++z)
                        if (placements.is_structure_chunk(sets[i], r.x0 + x, r.z0 + z, search))
                            got.push_back({r.x0 + x, r.z0 + z});
                found += static_cast<u32>(got.size());
                ASSERT_EQ(got, r.sets[i]) << "seed " << w.seed << ", " << w.sets[i] << " from " << r.x0 << ", " << r.z0 << ": "
                                          << show(got) << "- vanilla's: " << show(r.sets[i]);
            }
        EXPECT_GT(found, 300u);
    }
}

// ChunkGeneratorStructureState.generateRingPositions: where the 128 strongholds of a world are -
// the rings, and the biome each of them moved to.
TEST(Structure, StrongholdsAreWhereVanillasAre) {
    for (const Golden::World& w : golden().worlds) {
        const NoiseWorld world(w.seed);
        const StructurePlacements placements(world, kAll);
        RingSearch search(world.noises());
        ASSERT_EQ(placements.ring_count(), w.rings.size());
        for (u32 i = 0; i < placements.ring_count(); ++i) {
            const ChunkAt at = placements.ring(i, search);
            ASSERT_EQ(at, w.rings[i]) << "seed " << w.seed << ", stronghold " << i << ": " << at.x << ", " << at.z
                                      << " - vanilla's is at " << w.rings[i].x << ", " << w.rings[i].z;
            ASSERT_EQ(placements.ring(i, search), at);  // (and what is kept of it is the same)
        }
    }
}

// ChunkGenerator.getFirstFreeHeight and getBaseColumn: a column of terrain asked without a chunk. (What is solid is written as
// stone, for which block it is the surface says; the overworld's fluid is lava under -54, "y < Math.min(-54, seaLevel)", and
// water above.)
TEST(Structure, AColumnOfTerrainIsVanillas) {
    const Golden& g = golden();
    const NoiseWorld world(g.worlds[0].seed);
    Sampler sampler(world.noises());
    std::vector<Filled> column(static_cast<usize>(world.height()));
    const auto state_at = [&](usize i) -> u32 {
        if (column[i] == Filled::kEmpty) return world::kAir;
        if (column[i] == Filled::kSolid) return proto::gen::block::kStone;
        return world.min_y() + static_cast<i32>(i) < -54 ? proto::gen::block::kLava : proto::gen::block::kWater;
    };
    u32 whole = 0;
    for (const Golden::Column& c : g.columns) {
        ASSERT_EQ(base_height(world, sampler, c.x, c.z, settings::kWorldSurfaceWg), c.surface) << c.x << ", " << c.z;
        ASSERT_EQ(base_height(world, sampler, c.x, c.z, settings::kOceanFloorWg), c.floor) << c.x << ", " << c.z;
        base_column(world, sampler, c.x, c.z, column.data());
        if (c.whole) {
            ++whole;
            u32 y = 0;
            for (const auto& [count, state] : c.runs)
                for (i32 i = 0; i < count; ++i, ++y)
                    ASSERT_EQ(state_at(y), state)
                        << c.x << ", " << y + world.min_y() << ", " << c.z << ": "
                        << world::block_name(world::block_of(static_cast<u16>(state_at(y)))) << ", vanilla's is "
                        << world::block_name(world::block_of(static_cast<u16>(state)));
            ASSERT_EQ(y, column.size());
        }
        u64 hash = kFnv;
        for (usize i = 0; i < column.size(); ++i) hash = fnv(hash, state_at(i));
        ASSERT_EQ(hash, c.hash) << c.x << ", " << c.z;
    }
    EXPECT_GT(whole, 50u);
}

// Structure.GenerationContext: the biome at a point and whether a structure's biome is in a
// column, asked one after the other of one climate sampler as a chunk's starts ask.
TEST(Structure, AStartIsToldTheBiomesVanillaTellsIt) {
    const Golden& g = golden();
    const NoiseWorld world(g.worlds[0].seed);
    const StructurePlacements placements(world, kAll);
    Sampler sampler(world.noises());
    std::vector<u32> biome;
    for (const std::string& name : g.biomes) {
        biome.push_back(world::find_biome(name));
        ASSERT_NE(biome.back(), world::kNoId) << name;
    }
    u32 could = 0;
    for (u32 s = 0; s < g.scripts.size(); ++s) {
        const Golden::Script& script = g.scripts[s];
        sampler.reset();
        StartClimate climate{sampler, world.generation()};
        for (u32 k = 0; k < script.questions.size(); ++k) {
            const Golden::Question& q = script.questions[k];
            if (q.kind == 0) {
                const u16 got = climate.biome(q.x >> 2, q.y >> 2, q.z >> 2);
                ASSERT_EQ(got, biome[q.answer])
                    << "script " << s << ", question " << k << " at " << q.x << ", " << q.y << ", " << q.z << ": "
                    << world::biome_name(got) << ", vanilla's is " << g.biomes[q.answer];
            } else {
                const bool got =
                    climate.could_exist_in_column(placements.biomes(static_cast<u32>(q.structure)), q.x, q.z, q.y0, q.y1);
                could += got;
                ASSERT_EQ(got, q.answer != 0) << "script " << s << ", question " << k << ": " << st::kStructures[q.structure].name
                                              << " in the column " << q.x << ", " << q.z << " from " << q.y0 << " to " << q.y1;
            }
        }
    }
    EXPECT_GT(could, 20u);
}

// A chunk's references to the starts of one structure are a fastutil LongOpenHashSet, and a chunk
// places them in the order that set is walked in.
TEST(Structure, ASetOfChunksHasFastutilsOrder) {
    u32 grown = 0;
    for (u32 n = 0; n < golden().orders.size(); ++n) {
        const Golden::Order& o = golden().orders[n];
        LongOpenHashSet set;
        for (const i64 key : o.added) ASSERT_TRUE(set.add(key));
        for (const i64 key : o.added) ASSERT_FALSE(set.add(key));
        ASSERT_EQ(set.size(), o.added.size());
        std::vector<i64> walked;
        set.each([&](i64 key) { walked.push_back(key); });
        ASSERT_EQ(walked, o.walked) << "set " << n << " of " << o.added.size();
        grown += o.added.size() > 24;
    }
    EXPECT_GT(grown, 3u);  // (sets whose table grew: 24 is what the first holds)
}

// ChunkGenerator.createReferences and StructureManager.startsForStructure, the long way: every
// chunk within eight asked for its starts, x by x and z by z, a set of chunks a structure - and
// the structures in the order of the registry.
TEST(Structure, AChunkRefersToTheStartsThatReachIt) {
    LegacyRandom random(20261128);
    u32 several = 0, with_origin = 0;
    for (u32 round = 0; round < 400; ++round) {
        // Nine squares, some of them not there, around the origin in every fourth round.
        const i32 sx0 = round % 4 == 0 ? -1 : random.next_int(2000) - 1000,
                  sz0 = round % 4 == 0 ? -1 : random.next_int(2000) - 1000;
        std::vector<std::unique_ptr<world::GenStarts>> squares;
        world::GenAround around;
        around.sx0 = sx0;
        around.sz0 = sz0;
        const u32 structures = 1 + static_cast<u32>(random.next_int(4));
        for (i32 i = 0; i < 9; ++i) {
            const i32 sx = sx0 + i % 3, sz = sz0 + i / 3;
            const bool origin = round % 4 == 0 && sx == 0 && sz == 0;
            if (!origin && random.next_int(8) == 0) continue;
            StartsBuilder made;
            bool taken[256][4] = {};
            if (origin) {
                // (The chunk at 0, 0 is the key 0, which fastutil's set keeps apart: it comes first.)
                taken[0][0] = true;
                made.add(0, 0, 0, 0, Box{-140, 0, -140, 140, 90, 140}, nullptr, 0);
            }
            for (i32 n = random.next_int(30); n > 0; --n) {
                const i32 x = random.next_int(16), z = random.next_int(16);
                const u32 structure = static_cast<u32>(random.next_int(static_cast<i32>(structures)));
                if (taken[x * 16 + z][structure]) continue;  // (a chunk has one start of a structure)
                taken[x * 16 + z][structure] = true;
                const i32 cx = sx * 16 + x, cz = sz * 16 + z;
                const i32 west = random.next_int(140), north = random.next_int(140);
                const Box box{
                    cx * 16 - west, 0, cz * 16 - north, cx * 16 + random.next_int(140), 90, cz * 16 + random.next_int(140)};
                const u64 held = static_cast<u64>(cx) * 31 + static_cast<u64>(cz);
                made.add(cx, cz, structure, 1, box, &held, random.next_int(3) == 0 ? 0 : sizeof held);
            }
            squares.push_back(std::make_unique<world::GenStarts>(world::GenStarts{sx, sz, made.finish()}));
            around.squares[i] = squares.back().get();
        }
        const i32 near = round % 4 == 0 ? 6 : 0;  // (the middle square, or about the origin)
        const i32 cx = near ? random.next_int(12) - near : (sx0 + 1) * 16 + random.next_int(16);
        const i32 cz = near ? random.next_int(12) - near : (sz0 + 1) * 16 + random.next_int(16);

        std::vector<LongOpenHashSet> sets(structures);
        for (i32 x = cx - 8; x <= cx + 8; ++x)
            for (i32 z = cz - 8; z <= cz + 8; ++z)
                if (const world::GenStarts* square = around.square_of(x, z))
                    for (const Start& start : Starts(*square))
                        if (start.cx == x && start.cz == z && start.box.intersects(cx * 16, cz * 16, cx * 16 + 15, cz * 16 + 15))
                            sets[start.structure].add(pack_chunk(x, z));
        std::vector<const Start*> want;
        for (u32 structure = 0; structure < structures; ++structure) {
            several += sets[structure].size() > 2;
            sets[structure].each([&](i64 key) {
                with_origin += key == 0;
                const world::GenStarts* square = around.square_of(static_cast<i32>(key), static_cast<i32>(key >> 32));
                for (const Start& start : Starts(*square))
                    if (start.structure == structure && pack_chunk(start.cx, start.cz) == key) want.push_back(&start);
            });
        }

        References references;
        references.collect(around, cx, cz);
        std::vector<const Start*> got;
        for (const References::Of& of : references.list) {
            got.push_back(of.start);
            ASSERT_EQ(of.base, Starts(*around.square_of(of.start->cx, of.start->cz)).base);
        }
        ASSERT_EQ(got, want) << "round " << round << ", chunk " << cx << ", " << cz;
    }
    EXPECT_GT(several, 100u);
    EXPECT_GT(with_origin, 10u);
}

// Beardifier, made of pieces and joints drawn at random: what it adds to the density at a block
// and over a volume - a chunk's, as buildTerrain asks, and one of cells some blocks apart - bit for bit.
TEST(Structure, TheGroundGivesWayAsVanillas) {
    const Golden& g = golden();
    u64 kernel = kFnv;
    for (u32 i = 0; i < 24 * 24 * 24; ++i) kernel = fnv(kernel, load_le<u32>(beard_kernel() + 4 * i));
    ASSERT_EQ(kernel, g.kernel_hash);
    u32 bent_points = 0, kinds[5] = {};
    std::vector<float> out;
    for (u32 n = 0; n < g.beards.size(); ++n) {
        const Golden::Beard& b = g.beards[n];
        Beard beard;
        EXPECT_TRUE(beard.empty());
        for (const Golden::Beard::Rigid& r : b.rigids) {
            ASSERT_LT(r.adjustment, 5u);
            ++kinds[r.adjustment];
            beard.add(Box{r.box[0], r.box[1], r.box[2], r.box[3], r.box[4], r.box[5]},
                      static_cast<Beard::Adjustment>(r.adjustment), r.delta);
        }
        for (const auto& j : b.junctions) beard.add_junction(j[0], j[1], j[2]);
        ASSERT_FALSE(beard.empty());
        for (const Golden::Beard::Point& p : b.points) {
            const float got = beard.value(p.x, p.y, p.z);
            bent_points += got != 0.0f;
            ASSERT_EQ(std::bit_cast<u32>(got), std::bit_cast<u32>(p.value))
                << "beard " << n << " at " << p.x << ", " << p.y << ", " << p.z << ": " << got << ", vanilla's is " << p.value;
        }
        for (const Golden::Beard::Volume& want : b.volumes) {
            const Volume v{want.v[0], want.v[1], want.v[2], want.v[3], want.v[4], want.v[5], want.v[6], want.v[7], want.v[8]};
            out.assign(v.size(), std::numeric_limits<float>::quiet_NaN());
            beard.volume(out.data(), v);
            u64 hash = kFnv;
            i32 bent = 0;
            terrain_steps::in_vanillas_order(v, [&](u32 at) {
                hash = fnv(hash, std::bit_cast<u32>(out[at]));
                bent += out[at] != 0.0f;
            });
            ASSERT_EQ(bent, want.bent) << "beard " << n << ", a volume of " << v.size_x << " x " << v.size_y << " x " << v.size_z;
            ASSERT_EQ(hash, want.hash) << "beard " << n << ", a volume of " << v.size_x << " x " << v.size_y << " x " << v.size_z;
        }
    }
    EXPECT_GT(bent_points, 500u);
    for (u32 kind = Beard::kBury; kind <= Beard::kEncapsulate; ++kind) EXPECT_GT(kinds[kind], 10u) << kind;
}

// The beard of a chunk is the last thing its density adds, whichever way the density is asked;
// and a chunk without one is the chunk it was.
TEST(Structure, ABeardIsAddedToTheFinalDensity) {
    namespace wg = proto::gen::worldgen;
    const NoiseWorld world(golden().worlds[0].seed);
    Sampler bound(world.noises()), plain(world.noises());
    const i32 cx = 3, cz = -7;
    Beard beard;
    beard.add(Box{cx * 16 + 2, 70, cz * 16 + 3, cx * 16 + 11, 76, cz * 16 + 12}, Beard::kBeardThin, 1);
    beard.add(Box{cx * 16 - 9, 20, cz * 16 + 1, cx * 16 + 4, 30, cz * 16 + 9}, Beard::kBury, 0);
    beard.add_junction(cx * 16 + 14, 68, cz * 16 + 14);
    const Volume v{16, world.height(), 16, cx * 16, world.min_y(), cz * 16};
    std::vector<float> with(v.size()), without(v.size()), below(v.size()), added(v.size());
    bound.reset();
    bound.bind_beard(&beard);
    bound.volume(wg::root::kRouterFinalDensity, with.data(), v);
    plain.volume(wg::root::kRouterFinalDensity, without.data(), v);
    // (The final density is a sum: what the terrain is of itself, and what is bound to the beardifier's key.)
    ASSERT_EQ(wg::kNodes[wg::root::kRouterFinalDensity].op, wg::Op::kAdd);
    plain.reset();
    plain.volume(wg::kNodes[wg::root::kRouterFinalDensity].a, below.data(), v);
    beard.volume(added.data(), v);
    u32 bent = 0;
    for (u32 i = 0; i < v.size(); ++i) {
        ASSERT_EQ(std::bit_cast<u32>(with[i]), std::bit_cast<u32>(below[i] + added[i])) << i;
        bent += with[i] != without[i];
    }
    EXPECT_GT(bent, 2000u);
    // At a block: the same sum, of the two values.
    bound.reset();
    bound.bind_beard(&beard);
    plain.reset();
    for (i32 y = 60; y < 84; ++y) {
        const i32 x = cx * 16 + 6, z = cz * 16 + 7;
        const float got = bound.value(wg::root::kRouterFinalDensity, x, y, z);
        ASSERT_EQ(std::bit_cast<u32>(got),
                  std::bit_cast<u32>(plain.value(wg::kNodes[wg::root::kRouterFinalDensity].a, x, y, z) + beard.value(x, y, z)))
            << y;
    }
    // A context that is begun anew has nothing bound.
    bound.reset();
    bound.volume(wg::root::kRouterFinalDensity, with.data(), v);
    for (u32 i = 0; i < v.size(); ++i) ASSERT_EQ(std::bit_cast<u32>(with[i]), std::bit_cast<u32>(without[i])) << i;
}

// The entities of a chunk against the script's: what each is, where it stands and how it is turned.
void expect_entities(In& in, const world::GenChunk& c, const std::string& where, u32& seen) {
    const u32 entities = in.num<u32>();
    ASSERT_EQ(c.entity_count, entities) << where << ": the entities of chunk " << c.x << ", " << c.z;
    const u8* p = c.entities.data();
    for (u32 e = 0; e < entities; ++e) {
        const u32 len = load_le<u32>(p);
        nbt::Doc doc;
        ASSERT_EQ(doc.parse({p + 4, len}), nbt::Error::kNone);
        p += 4 + len;
        const nbt::Tag tag = doc.root();
        const std::string id = in.str();
        EXPECT_EQ(tag.get("id").str(), id) << where;
        u32 at = 0;
        for (const nbt::Tag v : tag.get("Pos").elements()) {
            const double want_at = in.num<double>();
            EXPECT_EQ(v.as_double(), want_at) << where << ": where the " << id << " stands (" << at << ")";
            ++at;
        }
        EXPECT_EQ(at, 3u);
        at = 0;
        for (const nbt::Tag v : tag.get("Rotation").elements()) {
            const float want_turn = in.num<float>();
            // (NaN: a turn the entity drew from a source of its own, which no seed makes - an end city's shulker)
            if (!std::isnan(want_turn)) {
                EXPECT_EQ(static_cast<float>(v.as_double()), want_turn)
                    << where << ": how the " << id << " is turned (" << at << ")";
            }
            ++at;
        }
        EXPECT_EQ(at, 2u);
        ++seen;
    }
}

// The same bytes of a script, passed over: what expect_chunk (golden_chunk.hpp) and expect_entities read of a chunk...
void skip_chunk(In& in, u32& entities_seen) {
    in.p += 8 + 8 + (4 + 8) + 3 * 4 + 8;  // blocks, heightmaps, marks, the counts of ticks and block entities, their tags
    const u32 entities = in.num<u32>();
    for (u32 e = 0; e < entities; ++e) {
        in.str();
        in.p += 3 * sizeof(double) + 2 * sizeof(float);
    }
    entities_seen += entities;
}
// ...what is read of a site...
void skip_site(In& in, u32& entities_seen) {
    in.num<i64>();
    in.str();
    in.p += (2 + 4) * sizeof(i32);
    const u32 starts = in.num<u32>();
    for (u32 i = 0; i < starts; ++i) {
        in.p += 3 * sizeof(i32);
        in.str();
    }
    in.p += 4 * sizeof(i64);
    for (u32 i = 0; i < 16; ++i) skip_chunk(in, entities_seen);
}
// ...and of a wide one.
void skip_wide(In& in, u32& entities_seen) {
    in.num<i64>();
    in.str();
    in.p += 2 * sizeof(i32);
    const i32 side = 4 * in.num<i32>();
    const u32 decorated = in.num<u32>();
    in.p += decorated * (2 * sizeof(i32) + sizeof(i64));
    for (i32 i = 0; i < side * side; ++i) skip_chunk(in, entities_seen);
}

// The structures that are ported, each where it starts (WorldgenStructures.sites): in a world
// that has those structures and no other, what starts in the squares around a site is what
// vanilla starts there, piece for piece as the tag a chunk saves; and the area of 4 x 4 chunks
// about the start, its inner four decorated - structures, then features, step by step - is
// vanilla's: blocks, heightmaps, marks, ticks, block entities with their tags, the entities with
// their places, and the region's source after each chunk as far on as vanilla's.
// `slice` of `slices`: these sites alone, one in so many, and past the others - all of the overworld's are three minutes
// of making chunks, and a shard of the tests takes a slice (tools/check.py).
void expect_sites(In& in, u32 preset, u32 slice = 0, u32 slices = 1) {
    const i32 min_y = settings::kPresets[preset].level_min_y;
    // The dimension's own: the structures of the sets one of whose structures has a biome there.
    base::Bits of_dimension;
    for (u32 set = 0; set < st::kSetCount; ++set) {
        const st::Set& s = st::kSets[set];
        base::Bits members;
        bool has = false;
        for (u32 e = s.first; e < static_cast<u32>(s.first + s.entries); ++e) {
            const st::Structure& of = st::kStructures[st::kEntries[e].structure];
            members.set(st::kEntries[e].structure);
            has |= of.biomes.meets(settings::kPresets[preset].biomes);
        }
        if (has) of_dimension.add(members);
    }
    std::vector<std::string> ported(in.num<u32>());
    base::Bits mask;
    for (std::string& name : ported) {
        name = in.str();
        const u32 id = find_structure(name);
        ASSERT_NE(id, ~0u) << name;
        mask.set(id);
    }
    of_dimension.keep(ported_structures());
    ASSERT_TRUE(mask == of_dimension)
        << "the script was written for other structures than are ported now: mcgen.py worldgen golden --emit";
    const u32 sites = in.num<u32>();
    ASSERT_TRUE(sites != 0 || ported.empty());
    const auto region_work = std::make_unique<RegionWork>();
    FeatureWork feature_work;
    std::unique_ptr<NoiseGenerator> generator;
    u32 starts_seen = 0, entities_seen = 0;
    for (u32 site = 0; site < sites; ++site) {
        In next = in;
        u32 theirs = 0;
        skip_site(next, theirs);
        if (site % slices != slice) {
            in = next, entities_seen += theirs;
            continue;
        }
        const i64 seed = in.num<i64>();
        const std::string name = in.str();
        const i32 cx = in.num<i32>(), cz = in.num<i32>(), x0 = cx - 1, z0 = cz - 1;
        const std::string where =
            name + " at " + std::to_string(cx) + ", " + std::to_string(cz) + " of the world " + std::to_string(seed);
        if (!generator || generator->world().seed() != seed) generator = std::make_unique<NoiseGenerator>(seed, ~u64{0}, preset);
        ASSERT_TRUE(generator->has_starts());

        // What starts in the squares a task there is handed.
        const i32 sx0 = in.num<i32>(), sz0 = in.num<i32>(), sx1 = in.num<i32>(), sz1 = in.num<i32>();
        ASSERT_EQ(sx0, (x0 - 8) >> 4);
        ASSERT_EQ(sz0, (z0 - 8) >> 4);
        ASSERT_LE(sx1 - sx0, 2);
        ASSERT_LE(sz1 - sz0, 2);
        std::vector<std::unique_ptr<world::GenStarts>> squares;
        world::GenAround around;
        around.sx0 = sx0;
        around.sz0 = sz0;
        std::vector<std::string> made;
        for (i32 sx = sx0; sx <= sx1; ++sx)
            for (i32 sz = sz0; sz <= sz1; ++sz) {
                squares.emplace_back(generator->make_starts(sx, sz));
                around.squares[(sx - sx0) + (sz - sz0) * 3] = squares.back().get();
                const Starts square(*squares.back());
                i32 last_x = INT32_MIN, last_z = INT32_MIN;
                u32 last_structure = 0;
                for (const Start& start : square) {
                    // (chunk by chunk - x, then z - and in a chunk by structure, as the script lists them)
                    ASSERT_TRUE(
                        start.cx > last_x ||
                        (start.cx == last_x && (start.cz > last_z || (start.cz == last_z && start.structure > last_structure))))
                        << where;
                    last_x = start.cx, last_z = start.cz, last_structure = start.structure;
                    ASSERT_EQ(start.cx >> 4, sx);
                    ASSERT_EQ(start.cz >> 4, sz);
                    base::ByteBuf tag;
                    nbt::Writer w(tag);
                    w.root(nbt::kCompound);
                    write_start_tag(w, start, square.base);
                    nbt::Doc doc;
                    ASSERT_EQ(doc.parse({tag.data, tag.len}), nbt::Error::kNone);
                    const std::string text =
                        std::to_string(start.cx) + " " + std::to_string(start.cz) + " " + std::to_string(start.structure) + " ";
                    std::string tag_text;
                    nbt::print_snbt(doc.root(), tag_text);
                    made.push_back(text + brief(std::to_string(seed) + " " + text, tag_text));
                }
            }
        std::vector<std::string> want(in.num<u32>());
        for (std::string& text : want) {
            const i32 x = in.num<i32>(), z = in.num<i32>(), structure = in.num<i32>();
            text = std::to_string(x) + " " + std::to_string(z) + " " + std::to_string(structure) + " " + in.str();
        }
        ASSERT_EQ(made, want) << where << ": what starts around it";
        starts_seen += static_cast<u32>(made.size());

        // The area, as a decoration's own steps - with what the region's source has come to after each chunk...
        std::vector<std::unique_ptr<world::GenChunk>> owned;
        world::GenChunk* sixteen[16];
        for (i32 i = 0; i < 16; ++i) {
            owned.push_back(std::make_unique<world::GenChunk>());
            generator->make_base(x0 + (i & 3), z0 + (i >> 2), around, *owned.back());
            sixteen[i] = owned.back().get();
        }
        {
            Region region(*region_work, generator->world(), sixteen, x0, z0, 4, 4);
            References references;
            for (i32 i = 0; i < 4; ++i) {
                const i32 x = x0 + 1 + (i & 1), z = z0 + 1 + (i >> 1);
                region.begin(x, z);
                references.collect(around, x, z);
                Decorator decorator(region, feature_work);
                decorator.set_starts(&references);
                decorator.decorate();
                ASSERT_EQ(region.random().next_long(), in.num<i64>())
                    << where << ": the region's source after chunk " << x << ", " << z;
            }
            EXPECT_EQ(region.counts().far_reads, 0u) << where;
            EXPECT_EQ(region.counts().refused_writes, 0u) << where;
            EXPECT_EQ(region.counts().far_entities, 0u) << where;
            EXPECT_EQ(region.counts().unported_shapes, 0u) << where;
            region.commit();
        }
        // ...and as one task of the generator's: the same chunks.
        std::vector<std::unique_ptr<world::GenChunk>> again;
        world::GenChunk* task[16];
        for (i32 i = 0; i < 16; ++i) {
            again.push_back(std::make_unique<world::GenChunk>());
            generator->make_base(x0 + (i & 3), z0 + (i >> 2), around, *again.back());
            task[i] = again.back().get();
        }
        generator->decorate(task, x0, z0, 1, around);
        for (i32 i = 0; i < 16; ++i) {
            const world::GenChunk& c = *sixteen[i];
            const world::GenChunk& t = *task[i];
            u32 differ = 0;
            for (u32 si = 0; si < c.sections_count; ++si)
                for (u32 b = 0; b < 4096; ++b) differ += t.sections[si].get(b) != c.sections[si].get(b);
            EXPECT_EQ(differ, 0u) << where << ": chunk " << c.x << ", " << c.z << " as a task of the generator's";
            EXPECT_EQ(t.entities, c.entities);
            EXPECT_EQ(t.tags, c.tags);
            expect_chunk(in, c, where, min_y);
            expect_entities(in, c, where, entities_seen);
        }
        ASSERT_EQ(in.p, next.p) << where << ": what was read of it is not what is passed over of one";
    }

    // The structures that reach further than a site's four chunks, once more and wide
    // (WorldgenStructures.wide): a square of areas where world/gen_pipeline.hpp has them, every chunk
    // that an area wholly inside the square has in its middle decorated in the pipeline's order -
    // pass by pass, area by area - with the region's source after each; then every chunk of the square.
    const u32 wide = in.num<u32>();
    for (u32 site = 0; site < wide; ++site) {
        In next = in;
        u32 theirs = 0;
        skip_wide(next, theirs);
        if (site % slices != slice) {
            in = next, entities_seen += theirs;
            continue;
        }
        const i64 seed = in.num<i64>();
        const std::string name = in.str();
        const i32 x0 = in.num<i32>(), z0 = in.num<i32>(), n = in.num<i32>(), side = 4 * n;
        const std::string where =
            name + ", wide, from " + std::to_string(x0) + ", " + std::to_string(z0) + " of the world " + std::to_string(seed);
        ASSERT_TRUE(n >= 1 && n <= 4) << where;
        if (!generator || generator->world().seed() != seed) generator = std::make_unique<NoiseGenerator>(seed, ~u64{0}, preset);
        const i32 sx0 = (x0 - 8) >> 4, sz0 = (z0 - 8) >> 4, sx1 = (x0 + side - 1 + 8) >> 4, sz1 = (z0 + side - 1 + 8) >> 4;
        ASSERT_LE(sx1 - sx0, 2) << where;
        ASSERT_LE(sz1 - sz0, 2) << where;
        std::vector<std::unique_ptr<world::GenStarts>> squares;
        world::GenAround around;
        around.sx0 = sx0;
        around.sz0 = sz0;
        for (i32 sx = sx0; sx <= sx1; ++sx)
            for (i32 sz = sz0; sz <= sz1; ++sz) {
                squares.emplace_back(generator->make_starts(sx, sz));
                around.squares[(sx - sx0) + (sz - sz0) * 3] = squares.back().get();
            }
        std::vector<std::unique_ptr<world::GenChunk>> chunks;
        for (i32 i = 0; i < side * side; ++i) {
            chunks.push_back(std::make_unique<world::GenChunk>());
            generator->make_base(x0 + i % side, z0 + i / side, around, *chunks.back());
        }
        const u32 decorated = in.num<u32>();
        u32 seen = 0;
        static constexpr i32 kShiftX[5] = {0, 0, 2, 2, 0},
                             kShiftZ[5] = {0, 0, 0, 2, 2};  // GenPipeline::kShiftX / kShiftZ, by pass
        for (i32 pass = 1; pass <= 4; ++pass)
            for (i32 az = z0 + kShiftZ[pass]; az + 4 <= z0 + side; az += 4)
                for (i32 ax = x0 + kShiftX[pass]; ax + 4 <= x0 + side; ax += 4) {
                    world::GenChunk* sixteen[16];
                    for (i32 i = 0; i < 16; ++i)
                        sixteen[i] = chunks[static_cast<usize>((ax + (i & 3) - x0) + (az + (i >> 2) - z0) * side)].get();
                    Region region(*region_work, generator->world(), sixteen, ax, az, 4, 4);
                    References references;
                    for (i32 i = 0; i < 4; ++i) {
                        const i32 x = ax + 1 + (i & 1), z = az + 1 + (i >> 1);
                        ASSERT_LT(seen, decorated) << where;
                        ASSERT_EQ(in.num<i32>(), x) << where << ": the order chunks are decorated in";
                        ASSERT_EQ(in.num<i32>(), z) << where << ": the order chunks are decorated in";
                        ++seen;
                        region.begin(x, z);
                        references.collect(around, x, z);
                        Decorator decorator(region, feature_work);
                        decorator.set_starts(&references);
                        decorator.decorate();
                        EXPECT_EQ(region.random().next_long(), in.num<i64>())
                            << where << ": the region's source after chunk " << x << ", " << z << " (pass " << pass << ")";
                    }
                    EXPECT_EQ(region.counts().far_reads, 0u) << where;
                    EXPECT_EQ(region.counts().refused_writes, 0u) << where;
                    EXPECT_EQ(region.counts().far_entities, 0u) << where;
                    EXPECT_EQ(region.counts().unported_shapes, 0u) << where;
                    region.commit();
                }
        ASSERT_EQ(seen, decorated) << where;
        for (const std::unique_ptr<world::GenChunk>& c : chunks) {
            expect_chunk(in, *c, where, min_y);
            expect_entities(in, *c, where, entities_seen);
        }
        ASSERT_EQ(in.p, next.p) << where << ": what was read of it is not what is passed over of one";
    }
    EXPECT_EQ(in.p, in.end);
    if (!ported.empty()) {
        EXPECT_GT(starts_seen, 0u);
    }
    if (preset == settings::preset::kOverworld && ported_structures().has(find_structure("swamp_hut"))) {
        EXPECT_GT(entities_seen, 0u);
    }
}

constexpr u32 kSlices = 8;
class PortedStructures : public testing::TestWithParam<u32> {};
TEST_P(PortedStructures, AreVanillas) {
    In in;
    in.p = golden().sites;
    expect_sites(in, settings::preset::kOverworld, GetParam(), kSlices);
}
INSTANTIATE_TEST_SUITE_P(Structure, PortedStructures, testing::Range(0u, kSlices));

// The same of another dimension (WorldgenStructures.goldenOf): its name, then its sites.
void expect_sites_of(std::span<const unsigned char> script, std::string_view name) {
    In in;
    in.p = script.data();
    in.end = script.data() + script.size();
    ASSERT_EQ(std::string_view(reinterpret_cast<const char*>(in.p), 8), "WGDSTR01");
    in.p += 8;
    ASSERT_EQ(in.str(), name);
    const u32 preset = preset_named(name);
    ASSERT_LT(preset, settings::preset::kCount);
    expect_sites(in, preset);
}

TEST(Structure, TheNethersStructuresAreVanillas) { expect_sites_of(kNetherStructures, "nether"); }
TEST(Structure, TheEndsStructuresAreVanillas) { expect_sites_of(kEndStructures, "end"); }

// A world without structures has no square to wait for, and a square of a world none of whose
// structures is made yet is empty.
TEST(Structure, NothingStartsWhereNothingIsMade) {
    NoiseGenerator none(20261123);
    EXPECT_FALSE(none.has_starts());
    NoiseGenerator all(20261123, ~u64{0});
    EXPECT_TRUE(all.placements().enabled() == ported_structures());
    EXPECT_EQ(all.has_starts(), ported_structures().any());
    const std::unique_ptr<world::GenStarts> square(all.make_starts(-3, 5));
    ASSERT_TRUE(square);
    if (!ported_structures().any()) {
        EXPECT_EQ(Starts(*square).count, 0u);
    }
}

// The tables: every structure of the registry with a place in its decoration step, every set of
// the overworld with entries that are structures.
TEST(Structure, TablesAreWhole) {
    u32 in_step[16] = {};
    for (u32 i = 0; i < st::kStructureCount; ++i) {
        const st::Structure& s = st::kStructures[i];
        ASSERT_LT(s.step, 11u);
        EXPECT_EQ(s.index, in_step[s.step]++) << s.name;
        EXPECT_EQ(st::kStepStructures[st::kStepFirst[s.step] + s.index], i) << s.name;
    }
    for (u32 set = 0; set < st::kSetCount; ++set) {
        const st::Set& s = st::kSets[set];
        ASSERT_GT(s.entries, 0u) << s.name;
        for (u32 e = s.first; e < static_cast<u32>(s.first + s.entries); ++e)
            ASSERT_LT(st::kEntries[e].structure, st::kStructureCount);
        if (s.exclusion_set >= 0) {
            EXPECT_NE(static_cast<u32>(s.exclusion_set), set);
        }
    }
}

// ---------------------------------------------------------------------------- /locate

namespace {

Search located(NoiseGenerator& generator, std::string_view name, i32 x, i32 y, i32 z) {
    Search search;
    search.x = x, search.y = y, search.z = z;
    if (name.starts_with('#')) {
        EXPECT_TRUE(structure_tag(name.substr(1), search.wanted)) << name;
    } else {
        EXPECT_NE(find_structure(name), ~0u) << name;
        search.wanted.push_back(static_cast<u16>(find_structure(name)));
    }
    while (!search.done) generator.locate(search);
    return search;
}

}  // namespace

// ChunkGenerator.findNearestMapStructure. The answers are a vanilla 26.3 server's for this seed, in a
// world with the structures entered below (`tools/vanilla/structure_probe.py locate`, which asks for
// every structure and every tag from these two places among others): a structure by its name, a tag
// by the first of its structures that a ring has, a set whose every chunk may start one (a treasure,
// fifty rings out), and what has no place in the overworld.
TEST(WorldgenLocate, TheNearestStartIsTheOneAVanillaServerNames) {
    base::Bits structures;
    for (const std::string_view name : {"buried_treasure",      "mineshaft",
                                        "mineshaft_mesa",       "shipwreck",
                                        "shipwreck_beached",    "ocean_ruin_cold",
                                        "ocean_ruin_warm",      "ruined_portal",
                                        "ruined_portal_desert", "ruined_portal_jungle",
                                        "ruined_portal_swamp",  "ruined_portal_mountain",
                                        "ruined_portal_ocean",  "ruined_portal_nether",
                                        "pillager_outpost",     "village_plains",
                                        "village_desert",       "village_savanna",
                                        "village_snowy",        "village_taiga"}) {
        ASSERT_NE(find_structure(name), ~0u) << name;
        structures.set(find_structure(name));
    }
    structures.each([](u32 structure) { ASSERT_TRUE(ported_structures().has(structure)); });
    NoiseGenerator generator(20261123, structures);
    struct Case {
        std::string_view asked;
        i32 x, y, z;
        std::string_view found;  // "": none
        i32 at_x, at_z;
    };
    static constexpr Case kCases[] = {
        {"village_plains", 0, 64, 0, "village_plains", 944, 96},
        {"#village", 0, 64, 0, "village_snowy", 368, 592},
        {"buried_treasure", 0, 64, 0, "buried_treasure", -295, 57},
        {"#ruined_portal", 0, 64, 0, "ruined_portal_ocean", 96, 304},
        {"ruined_portal_nether", 0, 64, 0, "", 0, 0},
        {"fortress", 0, 64, 0, "", 0, 0},
        {"#mineshaft", 0, 64, 0, "mineshaft", -48, 0},
        {"#dolphin_located", 0, 64, 0, "shipwreck", 48, 112},
        {"village_snowy", -7100, -30, 5200, "village_snowy", -7952, 1344},
        {"#village", -7100, -30, 5200, "village_desert", -7280, 5008},
        {"pillager_outpost", -7100, -30, 5200, "pillager_outpost", -5792, 3680},
        {"#on_treasure_maps", -7100, -30, 5200, "buried_treasure", -6359, 5977},
    };
    for (const Case& c : kCases) {
        const Search search = located(generator, c.asked, c.x, c.y, c.z);
        SCOPED_TRACE(std::string(c.asked) + " from " + std::to_string(c.x) + ", " + std::to_string(c.z));
        ASSERT_EQ(search.found, !c.found.empty());
        if (!search.found) continue;
        EXPECT_TRUE(is_named(structure_name(search.structure), c.found)) << structure_name(search.structure);
        EXPECT_EQ(search.at[0], c.at_x);
        EXPECT_EQ(search.at[1], 0);
        EXPECT_EQ(search.at[2], c.at_z);
    }
    // A world without structures has none to find, and a search of it is one step.
    NoiseGenerator bare(20261123, 0);
    EXPECT_FALSE(located(bare, "#village", 0, 64, 0).found);
}

// A search asks a chunk whether the structure could start there before it makes the chunk's starts,
// and walks the rings of a set's squares: held to the starts themselves, as the squares of chunks
// that a world is made from have them (make_starts). Every chunk is a square of the treasures' set:
// no start of a ring before the one that was found, and of that ring the first, x by x and z by z.
TEST(WorldgenLocate, NoRingBeforeTheOneFoundHasAStart) {
    const u32 treasure = find_structure("buried_treasure");
    NoiseGenerator generator(20261123, ported_structures());
    const Search search = located(generator, "buried_treasure", 40, 70, -25);
    ASSERT_TRUE(search.found);
    const i32 origin_x = 40 >> 4, origin_z = -25 >> 4;
    const i32 found_x = (search.at[0] - 9) >> 4, found_z = (search.at[2] - 9) >> 4;  // (the set's locate_offset: 9, 0, 9)
    const i32 radius = std::max(std::abs(found_x - origin_x), std::abs(found_z - origin_z));
    ASSERT_GT(radius, 4);
    bool first = true;
    const i32 shift = world::kStartsShift;
    for (i32 sx = (origin_x - radius) >> shift; sx <= (origin_x + radius) >> shift; ++sx)
        for (i32 sz = (origin_z - radius) >> shift; sz <= (origin_z + radius) >> shift; ++sz) {
            const std::unique_ptr<world::GenStarts> square(generator.make_starts(sx, sz));
            for (const Start& s : Starts(*square)) {
                if (s.structure != treasure) continue;
                const i32 ring = std::max(std::abs(s.cx - origin_x), std::abs(s.cz - origin_z));
                EXPECT_GE(ring, radius) << s.cx << ", " << s.cz;
                // (Of the ring itself, none that the walk comes to earlier.)
                if (ring == radius && (s.cx < found_x || (s.cx == found_x && s.cz < found_z))) first = false;
            }
        }
    EXPECT_TRUE(first);
}
