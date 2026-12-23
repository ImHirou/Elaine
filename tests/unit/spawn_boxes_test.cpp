// SPDX-License-Identifier: GPL-3.0-or-later
// Where a structure says itself what spawns in it, as a chunk keeps it (worldgen/spawn_boxes.hpp) and whoever spawns mobs
// asks it (server::structure_spawns): held to vanilla's way, which asks the starts themselves, piece by piece
// (NaturalSpawner.mobsAt, ChunkGenerator.getMobsAt), written out here over the generator's own starts - of which the golden
// chunks say that they are vanilla's (structure_test.cpp).
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include "nbt/nbt.hpp"
#include "server/mobs/spawning.hpp"
#include "world/chunk_io.hpp"
#include "world/gen_chunk.hpp"
#include "worldgen/generator.hpp"
#include "worldgen/locate.hpp"
#include "worldgen/spawn_boxes.hpp"

#include PROTO_GEN_SPAWNING_HPP

using namespace worldgen;
namespace sp = proto::gen::spawning;

namespace {

struct Kind {
    std::string_view name;
    u32 preset;
};
void PrintTo(const Kind& kind, std::ostream* out) { *out << kind.name; }

// What starts about the chunks (x0, z0) .. (x0 + 3, z0 + 3), as a task of the pipeline is handed it.
struct Squares {
    std::vector<std::unique_ptr<world::GenStarts>> made;
    world::GenAround around;
    Squares(NoiseGenerator& gen, i32 x0, i32 z0) {
        around.sx0 = (x0 - 8) >> 4, around.sz0 = (z0 - 8) >> 4;
        for (i32 sz = around.sz0; sz <= (z0 + 3 + 8) >> 4; ++sz)
            for (i32 sx = around.sx0; sx <= (x0 + 3 + 8) >> 4; ++sx) {
                made.emplace_back(gen.make_starts(sx, sz));
                around.squares[(sx - around.sx0) + (sz - around.sz0) * 3] = made.back().get();
            }
    }
};

// The chunk the start of a structure that is nearest to the middle of the world is in.
Search::Claim nearest(NoiseGenerator& gen, std::string_view name) {
    Search search;
    search.wanted.push_back(static_cast<u16>(find_structure(name)));
    while (!search.done) gen.locate(search);
    EXPECT_TRUE(search.found) << name;
    return search.start;
}

// NaturalSpawner.mobsAt, as far as it asks the starts a chunk refers to. Null: the biome is asked.
const sp::List* vanillas(const References& references, u32 category, i32 x, i32 y, i32 z, bool on_nether_bricks) {
    const auto in_piece = [&](const References::Of& of) {  // StructureManager.structureHasPieceAt
        const Piece* const pieces = pieces_of(*of.start, of.base);
        return std::any_of(pieces, pieces + of.start->pieces, [&](const Piece& p) { return p.box.contains(x, y, z); });
    };
    if (category == sp::kMonster && on_nether_bricks)  // isInNetherFortressBounds
        for (const References::Of& of : references.list)
            if (of.start->structure == sp::kFortress && of.start->box.contains(x, y, z))
                return &sp::kOverrides[sp::kOverrideOf[sp::kFortress]][category].list;
    for (const References::Of& of : references.list) {
        if (sp::kOverrideOf[of.start->structure] == sp::kNoOverride) continue;
        const sp::Override& own = sp::kOverrides[sp::kOverrideOf[of.start->structure]][category];
        if (own.box == sp::kPieceBox && in_piece(of)) return &own.list;
        if (own.box == sp::kWholeBox && of.start->box.contains(x, y, z)) return &own.list;
    }
    return nullptr;
}

class SpawnBoxes : public testing::TestWithParam<Kind> {};

}  // namespace

// About every corner of every box of the nearest start, a block inside and a block out: the chunk's boxes answer what the
// starts do. And a chunk that was made before chunks kept boxes is found the same ones.
TEST_P(SpawnBoxes, AChunkAnswersAsTheStartsDo) {
    const u32 structure = find_structure(GetParam().name);
    ASSERT_LT(structure, sp::kStructures);
    ASSERT_TRUE(keeps_spawn_boxes(structure));
    NoiseGenerator gen(20261123, u64{1} << structure, GetParam().preset);
    const Search::Claim at = nearest(gen, GetParam().name);
    const Squares squares(gen, at.cx - 1, at.cz - 1);
    References references;
    std::vector<world::StructureBox> boxes, again;
    const auto chunk = std::make_unique<world::Chunk>();
    chunk->sections_count = 24;
    u32 own = 0, biomes = 0, kept = 0;
    for (i32 cx = at.cx - 1; cx <= at.cx + 2; ++cx)
        for (i32 cz = at.cz - 1; cz <= at.cz + 2; ++cz) {
            references.collect(squares.around, cx, cz);
            spawn_boxes(references, {}, cx, cz, boxes);
            kept += !boxes.empty();
            chunk->x = cx, chunk->z = cz;
            ASSERT_TRUE(gen.find_structure_boxes(*chunk, again));  // (of a hut without a floor: where it started)
            EXPECT_EQ(again, boxes) << cx << ", " << cz;
            EXPECT_TRUE(std::is_sorted(boxes.begin(), boxes.end(),
                                       [](const auto& a, const auto& b) { return a.structure < b.structure; }));
            std::vector<Box> asked;
            for (const References::Of& of : references.list) {
                asked.push_back(of.start->box);
                // (...and over and under the box around them all, whose corners may be in no chunk that is looked at here)
                asked.push_back({cx * 16 + 4, of.start->box.y0, cz * 16 + 4, cx * 16 + 8, of.start->box.y1, cz * 16 + 8});
                for (u32 i = 0; i < of.start->pieces; ++i) asked.push_back(pieces_of(*of.start, of.base)[i].box);
            }
            for (const Box& box : asked)
                for (const i32 x : {box.x0 - 1, box.x0, box.x1, box.x1 + 1})
                    for (const i32 z : {box.z0 - 1, box.z0, box.z1, box.z1 + 1}) {
                        if (x >> 4 != cx || z >> 4 != cz) continue;
                        for (const i32 y : {box.y0 - 1, box.y0, box.y1, box.y1 + 1})
                            for (const u32 category : {sp::kMonster, sp::kCreature, sp::kAxolotls})
                                for (const bool bricks : {false, true}) {
                                    if (bricks && category != sp::kMonster) continue;
                                    const sp::List* const want = vanillas(references, category, x, y, z, bricks);
                                    ASSERT_EQ(server::structure_spawns(boxes, category, x & 15, y, z & 15, bricks), want)
                                        << x << ", " << y << ", " << z << ", category " << category << ", bricks " << bricks;
                                    want ? ++own : ++biomes;
                                }
                    }
        }
    EXPECT_GT(kept, 0u);
    EXPECT_GT(own, 0u);
    EXPECT_GT(biomes, 0u);
}
INSTANTIATE_TEST_SUITE_P(
    OfEveryStructureWithItsOwnMobs, SpawnBoxes,
    testing::Values(Kind{"ancient_city", settings::preset::kOverworld}, Kind{"fortress", settings::preset::kNether},
                    Kind{"monument", settings::preset::kOverworld}, Kind{"pillager_outpost", settings::preset::kOverworld},
                    Kind{"swamp_hut", settings::preset::kOverworld}, Kind{"trial_chambers", settings::preset::kOverworld}),
    [](const auto& kind) { return std::string(kind.param.name); });

// Whoever asks whether a player is in one of those that an advancement is for finding (LocationPredicate.structures:
// StructureManager.getStructureWithPieceAt) asks the same boxes: a block is in a piece's where it is in a piece of the start's,
// and not where it is in the box around them all and in none of them.
class PieceBoxes : public testing::TestWithParam<Kind> {};
TEST_P(PieceBoxes, AChunkKnowsWhoIsInAPiece) {
    const u32 structure = find_structure(GetParam().name);
    ASSERT_LT(structure, sp::kStructures);
    ASSERT_TRUE(keeps_spawn_boxes(structure));
    NoiseGenerator gen(20261123, u64{1} << structure, GetParam().preset);
    const Search::Claim at = nearest(gen, GetParam().name);
    const Squares squares(gen, at.cx - 1, at.cz - 1);
    References references;
    std::vector<world::StructureBox> boxes, again;
    const auto chunk = std::make_unique<world::Chunk>();
    chunk->sections_count = 24;
    u32 in = 0, out = 0;
    for (i32 cx = at.cx - 1; cx <= at.cx + 2; ++cx)
        for (i32 cz = at.cz - 1; cz <= at.cz + 2; ++cz) {
            references.collect(squares.around, cx, cz);
            spawn_boxes(references, {}, cx, cz, boxes);
            chunk->x = cx, chunk->z = cz;
            ASSERT_TRUE(gen.find_structure_boxes(*chunk, again));
            EXPECT_EQ(again, boxes) << cx << ", " << cz;
            const auto in_a_piece = [&](i32 x, i32 y, i32 z) {
                return std::any_of(references.list.begin(), references.list.end(), [&](const References::Of& of) {
                    const Piece* const pieces = pieces_of(*of.start, of.base);
                    return std::any_of(pieces, pieces + of.start->pieces,
                                       [&](const Piece& p) { return p.box.contains(x, y, z); });
                });
            };
            for (const References::Of& of : references.list)
                for (u32 i = 0; i < of.start->pieces; ++i) {
                    const Box& box = pieces_of(*of.start, of.base)[i].box;
                    for (const i32 x : {box.x0 - 1, box.x0, box.x1, box.x1 + 1})
                        for (const i32 z : {box.z0 - 1, box.z0, box.z1, box.z1 + 1}) {
                            if (x >> 4 != cx || z >> 4 != cz) continue;
                            for (const i32 y : {box.y0 - 1, box.y0, box.y1, box.y1 + 1}) {
                                const bool want = in_a_piece(x, y, z);
                                ASSERT_EQ(std::any_of(boxes.begin(), boxes.end(),
                                                      [&](const world::StructureBox& b) {
                                                          return b.whole == 0 && b.structure == structure &&
                                                                 b.contains(static_cast<u32>(x) & 15, y,
                                                                            static_cast<u32>(z) & 15);
                                                      }),
                                          want)
                                    << x << ", " << y << ", " << z;
                                want ? ++in : ++out;
                            }
                        }
                }
        }
    EXPECT_GT(in, 0u);
    EXPECT_GT(out, 0u);
}
INSTANTIATE_TEST_SUITE_P(OfEveryStructureAnAdvancementIsFor, PieceBoxes,
                         testing::Values(Kind{"bastion_remnant", settings::preset::kNether},
                                         Kind{"end_city", settings::preset::kEnd}, Kind{"fortress", settings::preset::kNether},
                                         Kind{"stronghold", settings::preset::kOverworld},
                                         Kind{"trial_chambers", settings::preset::kOverworld}),
                         [](const auto& kind) { return std::string(kind.param.name); });

// A chunk of a file from before those were kept knows the boxes of whoever says what spawns in it: these stay as they are - an
// import's structures stand where its own files had them -, and the pieces it could not know of are added to them.
TEST(SpawnBoxesOf, WhatAChunkKnowsStays) {
    const u32 hut = find_structure("swamp_hut"), hold = find_structure("stronghold");
    NoiseGenerator gen(20261123, u64{1} << hut | u64{1} << hold);
    const Search::Claim at = nearest(gen, "stronghold");
    const auto chunk = std::make_unique<world::Chunk>();
    chunk->sections_count = 24;
    chunk->x = at.cx, chunk->z = at.cz;
    std::vector<world::StructureBox> all, more;
    ASSERT_TRUE(gen.find_structure_boxes(*chunk, all));
    ASSERT_FALSE(all.empty());
    EXPECT_TRUE(std::all_of(all.begin(), all.end(), [&](const auto& b) { return b.structure == hold; }));
    world::StructureBox known[] = {{static_cast<u8>(hut), 0, 1 | 7 << 4, 2 | 10 << 4, 64, 70}};
    chunk->structure_boxes = {sizeof known, reinterpret_cast<u8*>(known)};
    chunk->boxes_known = true;
    ASSERT_TRUE(gen.find_structure_boxes(*chunk, more));
    all.push_back(known[0]);  // (a hut's place among the structures is behind a stronghold's)
    EXPECT_EQ(more, all);
    // ...and nothing of one that it knows: where an import's stronghold is, this generator's is not.
    known[0] = {static_cast<u8>(hold), 0, 1 | 7 << 4, 2 | 10 << 4, -20, -14};
    ASSERT_TRUE(gen.find_structure_boxes(*chunk, more));
    EXPECT_EQ(more, std::vector<world::StructureBox>{known[0]});
    // Where a world makes no structures what is known is all there is.
    NoiseGenerator bare(20261123, 0);
    ASSERT_TRUE(bare.find_structure_boxes(*chunk, more));
    EXPECT_EQ(more, std::vector<world::StructureBox>{known[0]});
    chunk->structure_boxes = {};
}

// A build from before a stronghold's pieces were kept reads a file that has them - a box is a box to it - and writes all it has
// read, without the flag that says that they are all there. So the generator is asked once more, however often a chunk goes that
// way, and finds what is there already: each is there once, and there is nothing to write.
TEST(SpawnBoxesOf, WhatABuildFromBeforeHasWrittenIsThereOnce) {
    constexpr world::Layout kLayout{-64, -4, 24, true};
    NoiseGenerator gen(20261123, u64{1} << find_structure("stronghold"));
    const Search::Claim at = nearest(gen, "stronghold");
    const auto chunk = std::make_unique<world::Chunk>();
    chunk->sections_count = kLayout.sections, chunk->light_count = kLayout.sections + 2;
    chunk->x = at.cx, chunk->z = at.cz;
    std::vector<world::StructureBox> all;
    ASSERT_TRUE(gen.find_structure_boxes(*chunk, all));
    ASSERT_FALSE(all.empty());
    base::ByteBuf bytes;
    world::encode_chunk(*chunk, {}, bytes);
    for (u32 turn = 0; turn < 4; ++turn) {
        SCOPED_TRACE(turn);
        world::LoadedChunk read;
        std::string err;
        ASSERT_TRUE(world::load_chunk({bytes.data, bytes.len}, at.cx, at.cz, kLayout, gen, read, err)) << err;
        const std::span<const world::StructureBox> held = world::boxes_of(read.chunk);
        EXPECT_EQ(std::vector<world::StructureBox>(held.begin(), held.end()), all);
        EXPECT_EQ(read.chunk.dirty, turn == 0);  // (the first time it knew of none)
        bytes.clear();
        world::encode_chunk(read.chunk, {}, bytes);
        ASSERT_EQ(bytes.data[1] & (16 | 64), 16 | 64);
        bytes.data[1] &= static_cast<u8>(~64);
    }
}

// A thread keeps the squares of starts that it worked out for one chunk for the next (worldgen/generator.cpp: BoxedSquares) - by
// the world they are of: whoever reads the chunks of several in turn, of another seed, another dimension, with other structures,
// is told of each what is there. And what it keeps no more it works out again, the same.
TEST(SpawnBoxesOf, WorldsThatAreReadInTurnAreToldApart) {
    struct World {
        std::string_view structure;
        std::unique_ptr<NoiseGenerator> gen;
        Search::Claim at;
        World(std::string_view name, i64 seed, u32 preset)
            : structure(name),
              gen(std::make_unique<NoiseGenerator>(seed, u64{1} << find_structure(name), preset)),
              at(nearest(*gen, name)) {}
    };
    std::vector<World> worlds;
    worlds.emplace_back("monument", 20261123, settings::preset::kOverworld);
    worlds.emplace_back("monument", 7, settings::preset::kOverworld);
    worlds.emplace_back("pillager_outpost", 20261123, settings::preset::kOverworld);
    worlds.emplace_back("fortress", 20261123, settings::preset::kNether);
    const auto chunk = std::make_unique<world::Chunk>();
    chunk->sections_count = 24;
    const auto found = [&](const World& w, i32 cx, i32 cz) {
        std::vector<world::StructureBox> boxes;
        chunk->x = cx, chunk->z = cz;
        EXPECT_TRUE(w.gen->find_structure_boxes(*chunk, boxes));
        return boxes;
    };
    // Where each has its structure, as the starts of each say it.
    std::vector<std::vector<world::StructureBox>> want;
    for (const World& there : worlds)
        for (const World& w : worlds) {
            const Squares squares(*w.gen, there.at.cx, there.at.cz);
            References references;
            references.collect(squares.around, there.at.cx, there.at.cz);
            spawn_boxes(references, {}, there.at.cx, there.at.cz, want.emplace_back());
            EXPECT_TRUE(&there != &w || !want.back().empty()) << w.structure;
        }
    for (int round = 0; round < 2; ++round)
        for (usize i = 0; i < want.size(); ++i) {
            const World &there = worlds[i / worlds.size()], &w = worlds[i % worlds.size()];
            EXPECT_EQ(found(w, there.at.cx, there.at.cz), want[i]) << round << ", " << w.structure << ", " << i;
        }
    // Along a row of chunks in reach of twice as many squares as are kept, and along it again from where that began.
    const World& nether = worlds.back();
    std::vector<std::vector<world::StructureBox>> row;
    u32 some = 0;
    for (i32 cx = 0; cx < 64 * 16; ++cx) some += !row.emplace_back(found(nether, cx, 8)).empty();
    EXPECT_GT(some, 0u);
    for (i32 cx = 0; cx < 64 * 16; ++cx) ASSERT_EQ(found(nether, cx, 8), row[static_cast<usize>(cx)]) << cx;
}

// A hut stands where the ground turned out to be as it was placed, and its box with it (updateAverageGroundHeight): the chunk
// has it there - its witch says where that is, at (2, 2, 5) of the hut -, and one that was made before is found it by its floor.
TEST(SpawnBoxesOf, AHutAreWhereItWasPut) {
    NoiseGenerator gen(20261123, u64{1} << find_structure("swamp_hut"));
    const Search::Claim at = nearest(gen, "swamp_hut");
    const i32 x0 = at.cx - 1, z0 = at.cz - 1;
    const Squares squares(gen, x0, z0);
    std::vector<std::unique_ptr<world::GenChunk>> chunks;
    world::GenChunk* area[16];
    for (i32 i = 0; i < 16; ++i) {
        chunks.push_back(std::make_unique<world::GenChunk>());
        gen.make_base(x0 + (i & 3), z0 + (i >> 2), squares.around, *chunks.back());
        area[i] = chunks.back().get();
        EXPECT_TRUE(area[i]->structure_boxes.empty());
    }
    gen.decorate(area, x0, z0, 1, squares.around);
    world::GenChunk& made = *area[1 + 1 * 4];
    ASSERT_EQ(made.structure_boxes.size(), 1u);
    const world::StructureBox box = made.structure_boxes[0];
    EXPECT_EQ(box.structure, find_structure("swamp_hut"));
    EXPECT_EQ(box.whole, 0);
    EXPECT_EQ(box.y1 - box.y0, 6);
    nbt::Doc witch;
    ASSERT_GT(made.entities.size(), 4u);
    ASSERT_EQ(witch.parse({made.entities.data() + 4, load_le<u32>(made.entities.data())}), nbt::Error::kNone);
    ASSERT_EQ(witch.root().get("id").str(), "minecraft:witch");
    std::vector<double> pos;
    for (const nbt::Tag v : witch.root().get("Pos").elements()) pos.push_back(v.as_double());
    ASSERT_EQ(pos.size(), 3u);
    EXPECT_EQ(pos[1], box.y0 + 2.0);
    const auto within = [](double v) { return static_cast<u32>(static_cast<i32>(std::floor(v)) & 15); };
    EXPECT_TRUE(box.contains(within(pos[0]), box.y0 + 2, within(pos[2])));

    world::LoadedChunk out;
    out.chunk.x = made.x, out.chunk.z = made.z;
    out.chunk.sections_count = made.sections_count;
    world::finish_chunk(made, out);
    EXPECT_TRUE(out.chunk.boxes_known);
    ASSERT_EQ(world::boxes_of(out.chunk).size(), 1u);
    EXPECT_EQ(world::boxes_of(out.chunk)[0], box);
    std::vector<world::StructureBox> found;
    ASSERT_TRUE(gen.find_structure_boxes(out.chunk, found));
    EXPECT_EQ(found, std::vector<world::StructureBox>{box});
}

// What a box says that another of its kind says too is kept once, whichever comes first; and a box goes no further than its
// chunk, however far it reaches.
TEST(SpawnBoxesOf, AChunkAreCutToItAndKeptOnce) {
    const u32 rooms = find_structure("trial_chambers"), fortress = find_structure("fortress");
    std::vector<world::StructureBox> out;
    const auto kept = [&](std::initializer_list<Box> pieces) {
        out.clear();
        add_spawn_boxes(rooms, std::vector<Box>(pieces), {}, -2, 3, out);  // blocks -32 .. -17 and 48 .. 63
        return out;
    };
    const u8 id = static_cast<u8>(rooms);
    const Box room{-40, -30, 50, -20, -20, 90}, corridor{-30, -28, 52, -25, -24, 60}, elsewhere{-48, -30, 40, -33, -20, 70};
    const world::StructureBox cut{id, 0, 0 | 12 << 4, 2 | 15 << 4, -30, -20};
    EXPECT_EQ(kept({room}), std::vector<world::StructureBox>{cut});
    EXPECT_EQ(kept({room, corridor, elsewhere}), std::vector<world::StructureBox>{cut});
    EXPECT_EQ(kept({corridor, elsewhere, room}), std::vector<world::StructureBox>{cut});
    EXPECT_TRUE(kept({elsewhere}).empty());
    // (A room a block taller is another.)
    EXPECT_EQ(kept({room, {-30, -28, 52, -25, -19, 60}}).size(), 2u);
    EXPECT_EQ(kept({{INT32_MIN, INT32_MIN, INT32_MIN, INT32_MAX, INT32_MAX, INT32_MAX}}),
              (std::vector<world::StructureBox>{{id, 0, 0 | 15 << 4, 0 | 15 << 4, INT16_MIN, INT16_MAX}}));
    // A fortress has both kinds, and a piece says nothing less for the box around it all.
    out.clear();
    const Box around{-40, 40, 40, 0, 80, 80};
    add_spawn_boxes(fortress, std::vector<Box>{corridor}, around, -2, 3, out);
    ASSERT_EQ(out.size(), 2u);
    EXPECT_EQ(out[0].whole, 0);
    EXPECT_EQ(out[1], (world::StructureBox{static_cast<u8>(fortress), 1, 0 | 15 << 4, 0 | 15 << 4, 40, 80}));
    // StructureStart.getBoundingBox: twelve blocks more each way where the ground gives way (an outpost, an ancient city).
    const std::vector<Box> two{{0, 60, 0, 5, 70, 5}, {4, 62, 4, 9, 75, 20}};
    EXPECT_EQ(box_around(fortress, two), (Box{0, 60, 0, 9, 75, 20}));
    EXPECT_EQ(box_around(find_structure("pillager_outpost"), two), (Box{-12, 48, -12, 21, 87, 32}));
}
