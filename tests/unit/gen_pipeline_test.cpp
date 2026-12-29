// SPDX-License-Identifier: GPL-3.0-or-later
// world::GenPipeline: chunks made in stages come out as the one order of decoration makes them -
// whoever asks, in whatever order, with however many workers, and whatever was thrown away and
// made again on the way.
#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <set>
#include <thread>
#include <vector>

#include "base/clock.hpp"
#include "world/gen_pipeline.hpp"

namespace world {
namespace {

using At = std::pair<i32, i32>;

u64 mix(u64 h, u64 v) {
    h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
    h *= 0xff51afd7ed558ccdull;
    return h ^ (h >> 33);
}

// A generator whose features cost nothing and tell on every mistake. A chunk's terrain is eight
// numbers made of where it is; decorating a chunk reads the nine chunks around it and writes into
// each of the nine what it read, mixed with what was there. A chunk that is decorated out of
// turn, or twice, or beside the wrong version of a neighbour, comes out as other numbers - and so
// does every chunk made of it afterwards.
//
// With `structures` it has those too. One starts in every fifth chunk or so and is one piece, which
// stands in the chunk and - as its numbers say - in the chunks beside it: one to three chunks a
// side. The terrain of a chunk is made of the pieces that stand in it; and a piece is placed in each
// of its chunks as the chunk is decorated, and learns while it is: the first chunk it is placed in
// gives it a "height" made of what that chunk is then, and some later chunk may set its "flag". What
// it knows goes into every chunk it is placed in afterwards. A piece is one thing for all its
// chunks: in vanilla an object they share (`shared`, where the test wants it that way), here notes
// that travel with the chunks.
class Mixer final : public ChunkGenerator {
  public:
    static constexpr u32 kNumbers = 8;
    // What a chunk is here: so many numbers, kept where a chunk has its first heightmap.
    static u16* numbers_of(GenChunk& c) { return reinterpret_cast<u16*>(c.height[0]); }
    static const u16* numbers_of(const GenChunk& c) { return reinterpret_cast<const u16*>(c.height[0]); }

    struct Piece {
        i32 x, z;            // the chunk it starts in
        i32 x0, z0, x1, z1;  // the chunks it stands in
    };
    struct Knows {
        i32 height = 0, flag = 0;
    };

    explicit Mixer(bool with_structures = false, std::map<std::pair<i32, i32>, Knows>* one_object = nullptr)
        : structures(with_structures), shared(one_object) {}

    static bool starts_at(i32 cx, i32 cz, Piece& p) {
        const u64 h = mix(mix(0x57a27, static_cast<u32>(cx)), static_cast<u32>(cz));
        if (h % 5 != 0) return false;
        p = {cx,
             cz,
             cx - static_cast<i32>(h >> 8 & 1),
             cz - static_cast<i32>(h >> 9 & 1),
             cx + static_cast<i32>(h >> 10 & 1),
             cz + static_cast<i32>(h >> 11 & 1)};
        return true;
    }

    bool staged() const override { return true; }
    bool has_starts() const override { return structures; }
    GenStarts* make_starts(i32 sx, i32 sz) override {
        auto* s = new GenStarts{sx, sz, {}};
        for (i32 x = sx << kStartsShift; x < (sx + 1) << kStartsShift; ++x)
            for (i32 z = sz << kStartsShift; z < (sz + 1) << kStartsShift; ++z) {
                Piece piece;
                if (!starts_at(x, z, piece)) continue;
                const u8* bytes = reinterpret_cast<const u8*>(&piece);
                s->bytes.insert(s->bytes.end(), bytes, bytes + sizeof piece);
            }
        squares.fetch_add(1, std::memory_order_relaxed);
        return s;
    }
    // The pieces that stand in a chunk, by where they start - x, then z - as the squares around say;
    // every square a structure could reach the chunk from must have been handed over.
    void pieces_at(const GenAround& around, i32 cx, i32 cz, std::vector<Piece>& out) {
        out.clear();
        if (!structures) return;
        for (i32 x = cx - kStartsReach; x <= cx + kStartsReach; x += kStartsReach)
            for (i32 z = cz - kStartsReach; z <= cz + kStartsReach; z += kStartsReach) {
                const GenStarts* s = around.square_of(x, z);
                if (!s || s->sx != x >> kStartsShift || s->sz != z >> kStartsShift) bad.store(true);
            }
        for (const GenStarts* s : around.squares) {
            if (!s) continue;
            for (usize at = 0; at + sizeof(Piece) <= s->bytes.size(); at += sizeof(Piece)) {
                Piece piece;
                std::memcpy(&piece, s->bytes.data() + at, sizeof piece);
                if (cx >= piece.x0 && cx <= piece.x1 && cz >= piece.z0 && cz <= piece.z1) out.push_back(piece);
            }
        }
        std::sort(out.begin(), out.end(), [](const Piece& a, const Piece& b) { return a.x != b.x ? a.x < b.x : a.z < b.z; });
        // (...and they are the ones that start around it.)
        u32 expected = 0;
        for (i32 x = cx - 1; x <= cx + 1; ++x)
            for (i32 z = cz - 1; z <= cz + 1; ++z) {
                Piece piece;
                expected += starts_at(x, z, piece) && cx >= piece.x0 && cx <= piece.x1 && cz >= piece.z0 && cz <= piece.z1;
            }
        if (expected != out.size()) bad.store(true);
    }
    void make_base(i32 cx, i32 cz, const GenAround& around, GenChunk& out) override {
        out.x = cx;
        out.z = cz;
        out.sections_count = 1;
        out.version = 0;
        out.decorated = false;
        out.notes.clear();
        for (u32 k = 0; k < kNumbers; ++k)
            numbers_of(out)[k] = static_cast<u16>(mix(mix(static_cast<u32>(cx), static_cast<u32>(cz)), k));
        std::vector<Piece> pieces;
        pieces_at(around, cx, cz, pieces);
        for (const Piece& piece : pieces)  // (the ground gives way to what stands in it)
            for (u32 k = 0; k < kNumbers; ++k)
                numbers_of(out)[k] =
                    static_cast<u16>(mix(mix(numbers_of(out)[k], static_cast<u32>(piece.x)), static_cast<u32>(piece.z)));
        const std::lock_guard<std::mutex> lock(mutex);  // (a test's own bookkeeping)
        again += !made.insert({cx, cz}).second;
    }
    // A piece placed in the chunk at (cx, cz) - `chunks(x, z)` is the chunk there, for the nine around.
    template <class Chunks>
    void place(Chunks&& chunks, i32 cx, i32 cz, const Piece& piece) {
        GenChunk& centre = *chunks(cx, cz);
        const GenNote key{piece.x, piece.z, 0, 0, 0, {0, 0}};
        const GenNote* found = nullptr;
        Knows knows;
        bool first;
        if (shared) {
            const std::lock_guard<std::mutex> lock(mutex);
            const auto it = shared->find({piece.x, piece.z});
            first = it == shared->end();
            if (!first) knows = it->second;
        } else {
            found = latest_note(chunks, cx, cz, key, piece.x0, piece.z0, piece.x1, piece.z1);
            first = !found;
            if (found) knows = {found->words[0], found->words[1]};
        }
        bool changed = first;
        if (first) knows.height = 1 + numbers_of(centre)[0] % 1000;  // what the first chunk it is placed in is like
        if (!knows.flag && mix(numbers_of(centre)[1], static_cast<u32>(piece.x)) % 3 == 0) {  // a draw of this chunk's
            knows.flag = 1 + (cx & 0xFFF) * 4096 + (cz & 0xFFF);
            changed = true;
        }
        if (shared) {
            const std::lock_guard<std::mutex> lock(mutex);
            (*shared)[{piece.x, piece.z}] = knows;
        } else {
            GenNote now = key;
            now.seq = (found ? found->seq : 0) + (changed ? 1 : 0);
            now.words[0] = knows.height;
            now.words[1] = knows.flag;
            put_note(chunks, cx, cz, now, piece.x0, piece.z0, piece.x1, piece.z1);
        }
        for (u32 k = 0; k < kNumbers; ++k)
            numbers_of(centre)[k] =
                static_cast<u16>(mix(mix(numbers_of(centre)[k], static_cast<u32>(knows.height)), static_cast<u32>(knows.flag)));
    }
    void decorate(GenChunk* const* area, i32 x0, i32 z0, u32 pass, const GenAround& around) override {
        for (i32 i = 0; i < 16; ++i)
            if (area[i]->x != x0 + (i & 3) || area[i]->z != z0 + (i >> 2) || area[i]->version != pass - 1) bad.store(true);
        if (x0 != GenPipeline::area_x0(pass, GenPipeline::area_a(pass, x0)) ||
            z0 != GenPipeline::area_z0(pass, GenPipeline::area_b(pass, z0)))
            bad.store(true);
        std::vector<Piece> pieces;
        for (i32 i = 0; i < 4; ++i) {
            const i32 cx = 1 + (i & 1), cz = 1 + (i >> 1);
            GenChunk& centre = *area[cx + cz * 4];
            if (centre.decorated) bad.store(true);
            pieces_at(around, centre.x, centre.z, pieces);
            for (const Piece& piece : pieces)
                place([&](i32 x, i32 z) { return area[(x - x0) + (z - z0) * 4]; }, centre.x, centre.z, piece);
            u64 read = 0;
            for (i32 dz = -1; dz <= 1; ++dz)
                for (i32 dx = -1; dx <= 1; ++dx)
                    for (u32 k = 0; k < kNumbers; ++k) read = mix(read, numbers_of(*area[(cx + dx) + (cz + dz) * 4])[k]);
            for (i32 dz = -1; dz <= 1; ++dz)
                for (i32 dx = -1; dx <= 1; ++dx)
                    for (u32 k = 0; k < kNumbers; ++k) {
                        u16& cell = numbers_of(*area[(cx + dx) + (cz + dz) * 4])[k];
                        cell = static_cast<u16>(mix(mix(cell, read), static_cast<u64>((dx + 1) + (dz + 1) * 3) * kNumbers + k));
                    }
            centre.decorated = true;
        }
        for (i32 i = 0; i < 16; ++i) area[i]->version = static_cast<u8>(pass);
        areas.fetch_add(1, std::memory_order_relaxed);
    }
    i32 sea_level() const override { return 63; }
    i32 spawn_height() const override { return 64; }
    bool is_flat() const override { return false; }

    const bool structures;
    std::map<std::pair<i32, i32>, Knows>* const shared;
    std::atomic<u64> areas{0}, squares{0};
    std::atomic<bool> bad{false};
    std::mutex mutex;
    std::set<std::pair<i32, i32>> made;  // the chunks whose terrain was made...
    u64 again = 0;                       // ...and how often one of them a second time
};

using Numbers = std::array<u16, Mixer::kNumbers>;

// The same world the long way: a square of terrain, then every area of pass 1 that lies in it,
// every area of pass 2 whose chunks have all been through pass 1, and so on. What has been
// through all four is what a chunk is.
// What starts around, for whoever makes chunks without a pipeline: every square, made when it is first needed.
struct Squares {
    explicit Squares(Mixer& of) : gen(of) {}
    GenAround around(i32 x0, i32 z0) {  // of the area of 4 x 4 that begins there (or of a chunk)
        GenAround out;
        if (!gen.has_starts()) return out;
        out.sx0 = (x0 - kStartsReach) >> kStartsShift;
        out.sz0 = (z0 - kStartsReach) >> kStartsShift;
        for (i32 sz = out.sz0; sz <= (z0 + 3 + kStartsReach) >> kStartsShift; ++sz)
            for (i32 sx = out.sx0; sx <= (x0 + 3 + kStartsReach) >> kStartsShift; ++sx) {
                auto& s = made[{sx, sz}];
                if (!s) s.reset(gen.make_starts(sx, sz));
                out.squares[(sx - out.sx0) + (sz - out.sz0) * 3] = s.get();
            }
        return out;
    }
    Mixer& gen;
    std::map<At, std::unique_ptr<GenStarts>> made;
};

// (With structures: a piece is what vanilla's is, one thing that every chunk it stands in changes.)
std::map<At, Numbers> the_long_way(i32 x0, i32 z0, i32 x1, i32 z1, bool structures = false) {
    constexpr i32 kMargin = 12;
    std::map<At, Mixer::Knows> pieces;
    Mixer gen(structures, &pieces);
    Squares squares(gen);
    std::map<At, std::unique_ptr<GenChunk>> chunks;
    for (i32 z = z0 - kMargin; z <= z1 + kMargin; ++z)
        for (i32 x = x0 - kMargin; x <= x1 + kMargin; ++x) {
            auto& c = chunks[{x, z}];
            c = std::make_unique<GenChunk>();
            gen.make_base(x, z, squares.around(x, z), *c);
        }
    for (u32 pass = 1; pass <= GenPipeline::kPasses; ++pass) {
        for (i32 b = GenPipeline::area_b(pass, z0 - kMargin) - 1; b <= GenPipeline::area_b(pass, z1 + kMargin) + 1; ++b)
            for (i32 a = GenPipeline::area_a(pass, x0 - kMargin) - 1; a <= GenPipeline::area_a(pass, x1 + kMargin) + 1; ++a) {
                GenChunk* area[16];
                bool whole = true;
                for (i32 i = 0; i < 16 && whole; ++i) {
                    const auto it =
                        chunks.find({GenPipeline::area_x0(pass, a) + (i & 3), GenPipeline::area_z0(pass, b) + (i >> 2)});
                    whole = it != chunks.end() && it->second->version == pass - 1;
                    if (whole) area[i] = it->second.get();
                }
                if (whole)
                    gen.decorate(area, GenPipeline::area_x0(pass, a), GenPipeline::area_z0(pass, b), pass,
                                 squares.around(GenPipeline::area_x0(pass, a), GenPipeline::area_z0(pass, b)));
            }
    }
    EXPECT_FALSE(gen.bad.load());
    std::map<At, Numbers> out;
    for (i32 z = z0; z <= z1; ++z)
        for (i32 x = x0; x <= x1; ++x) {
            const GenChunk& c = *chunks[{x, z}];
            EXPECT_EQ(c.version, GenPipeline::kPasses) << x << ", " << z;
            EXPECT_TRUE(c.decorated);
            Numbers n;
            std::copy_n(Mixer::numbers_of(c), Mixer::kNumbers, n.begin());
            out[{x, z}] = n;
        }
    return out;
}

// A pipeline, its workers, and what it has made.
struct Stand {
    explicit Stand(u32 threads, bool structures = false)
        : gen(structures), workers(threads), pipeline(workers, gen, &made, this) {}
    ~Stand() {
        pipeline.stop();
        workers.drain();
    }

    static void made(void* ctx, i32 cx, i32 cz, GenChunk* g) {
        auto& s = *static_cast<Stand*>(ctx);
        EXPECT_EQ(g->x, cx);
        EXPECT_EQ(g->z, cz);
        EXPECT_EQ(g->version, GenPipeline::kPasses);
        EXPECT_TRUE(g->decorated);
        Numbers n;
        std::copy_n(Mixer::numbers_of(*g), Mixer::kNumbers, n.begin());
        EXPECT_TRUE(s.got.emplace(At{cx, cz}, n).second) << "chunk " << cx << ", " << cz << " was made twice";
        delete g;
    }
    void request(i32 cx, i32 cz) { pipeline.request(cx, cz, seq++); }
    // Until nothing is out and nothing is waiting.
    void finish() {
        for (u32 round = 0; pipeline.waiting() != 0 || pipeline.running() != 0; ++round) {
            workers.kick();
            if (workers.poll() == 0) std::this_thread::yield();
            ASSERT_LT(round, 50'000'000u) << "the pipeline does not come to an end";
        }
    }

    Mixer gen;
    base::Workers workers;
    GenPipeline pipeline;
    std::map<At, Numbers> got;
    u64 seq = 0;
};

TEST(GenPipeline, EveryChunkIsInTheMiddleOfOneAreaWithItsNine) {
    for (i32 z = -9; z <= 9; ++z)
        for (i32 x = -9; x <= 9; ++x) {
            u32 middles = 0;
            for (u32 pass = 1; pass <= GenPipeline::kPasses; ++pass) {
                const i32 a = GenPipeline::area_a(pass, x), b = GenPipeline::area_b(pass, z);
                const i32 lx = x - GenPipeline::area_x0(pass, a), lz = z - GenPipeline::area_z0(pass, b);
                ASSERT_TRUE(lx >= 0 && lx < 4 && lz >= 0 && lz < 4);
                EXPECT_EQ(GenPipeline::area_slot(pass, x, z), static_cast<u32>(lx + lz * 4));
                middles += (lx == 1 || lx == 2) && (lz == 1 || lz == 2);
            }
            EXPECT_EQ(middles, 1u) << x << ", " << z;
        }
}

// The first chunk of a world: the terrain of 96 chunks and 13 areas - 6, 4, 2 and 1 of the four passes.
TEST(GenPipeline, OneChunkIsMadeOfItsCone) {
    Stand s(0);
    s.request(5, -3);
    s.finish();
    ASSERT_EQ(s.got.size(), 1u);
    EXPECT_EQ(s.pipeline.terrains_made(), 96u);
    EXPECT_EQ(s.pipeline.areas_made(), 13u);
    EXPECT_FALSE(s.gen.bad.load());
    EXPECT_EQ(s.got.begin()->second, (the_long_way(5, -3, 5, -3)[{5, -3}]));
    // What else came of it waits: the other fifteen of its area, finished, and halves of areas around.
    EXPECT_EQ(s.pipeline.kept_chunks(), 96u - 1);
    // A chunk of the same area is there at once; nothing is made for it.
    const At beside{GenPipeline::area_x0(4, GenPipeline::area_a(4, 5)), -3};
    s.request(beside.first, beside.second);
    EXPECT_EQ(s.got.size(), 2u);
    EXPECT_EQ(s.pipeline.terrains_made(), 96u);
    EXPECT_EQ(s.pipeline.waiting(), 0u);
}

class GenPipelineOf : public testing::TestWithParam<bool> {};  // (whether the world has structures)
INSTANTIATE_TEST_SUITE_P(Worlds, GenPipelineOf, testing::Bool(),
                         [](const auto& world) { return world.param ? "WithStructures" : "Plain"; });

TEST_P(GenPipelineOf, AWorldIsTheSameWhoeverMakesIt) {
    const bool structures = GetParam();
    const i32 x0 = -7, z0 = 3, x1 = 4, z1 = 13;
    const std::map<At, Numbers> want = the_long_way(x0, z0, x1, z1, structures);
    if (structures) EXPECT_NE(want, the_long_way(x0, z0, x1, z1, false));
    std::vector<At> all;
    for (i32 z = z0; z <= z1; ++z)
        for (i32 x = x0; x <= x1; ++x) all.push_back({x, z});
    for (const u32 threads : {0u, 1u, 4u}) {
        for (u32 order = 0; order < 3; ++order) {
            Stand s(threads, structures);
            std::vector<At> asked = all;
            if (order == 1) std::reverse(asked.begin(), asked.end());
            if (order == 2) std::shuffle(asked.begin(), asked.end(), std::mt19937(threads * 7 + 1));
            for (const At& at : asked) s.request(at.first, at.second);
            s.finish();
            EXPECT_FALSE(s.gen.bad.load());
            EXPECT_EQ(s.got, want) << threads << " threads, order " << order;
            // Nothing was thrown away, so nothing was made twice: every chunk's terrain once, every area once.
            EXPECT_EQ(s.gen.again, 0u);
            EXPECT_EQ(s.gen.made.size(), s.pipeline.terrains_made());
            EXPECT_EQ(s.gen.areas.load(), s.pipeline.areas_made());
            // ...and every square of starts once: the squares within reach of what was made.
            EXPECT_EQ(s.gen.squares.load(), s.pipeline.squares_made());
            EXPECT_EQ(s.pipeline.kept_squares(), s.pipeline.squares_made());
            EXPECT_EQ(s.pipeline.squares_made() != 0, structures);
        }
    }
}

// With no room to keep anything, whatever nobody waits for goes at every look - and is made again
// when the next chunk is asked for. The chunks are the same.
TEST_P(GenPipelineOf, WhatIsThrownAwayIsMadeAgainTheSame) {
    const bool structures = GetParam();
    const i32 x0 = 0, z0 = 0, x1 = 6, z1 = 6;
    const std::map<At, Numbers> want = the_long_way(x0, z0, x1, z1, structures);
    for (const u32 threads : {0u, 3u}) {
        Stand s(threads, structures);
        s.pipeline.set_budget(0);
        u64 now = 0;
        for (i32 z = z0; z <= z1; ++z)
            for (i32 x = x0; x <= x1; ++x) {
                s.request(x, z);
                s.finish();
                s.pipeline.tick(now += 20);
                EXPECT_EQ(s.pipeline.kept_chunks(), 0u);
                EXPECT_EQ(s.pipeline.kept_squares(), 0u);
                EXPECT_EQ(s.pipeline.kept_bytes(), 0u);
            }
        EXPECT_FALSE(s.gen.bad.load());
        EXPECT_EQ(s.got, want) << threads << " threads";
        EXPECT_EQ(s.pipeline.terrains_made(), u64{96} * want.size());  // every chunk from nothing
        EXPECT_GT(s.gen.again, 0u);
        if (structures)
            EXPECT_GT(s.pipeline.squares_made(),
                      4u * want.size());  // ...and every square (the build with DCHECKs holds each to what it was)
    }
    // ...and what has lain long enough goes too, however much room there is.
    Stand s(0);
    s.pipeline.set_keep(100);
    s.request(0, 0);
    s.finish();
    s.pipeline.tick(40);
    EXPECT_EQ(s.pipeline.kept_chunks(), 95u);
    s.pipeline.tick(120);
    EXPECT_EQ(s.pipeline.kept_chunks(), 0u);
}

// A chunk nobody waits for any more is not made - what was begun for it comes back and is kept -
// and asked for again it is the chunk it would have been.
TEST_P(GenPipelineOf, AForgottenChunkIsNotMade) {
    const bool structures = GetParam();
    const std::map<At, Numbers> want = the_long_way(-2, -2, 9, 9, structures);
    for (const u32 threads : {0u, 4u}) {
        Stand s(threads, structures);
        for (i32 z = -2; z <= 9; ++z)
            for (i32 x = -2; x <= 9; ++x) s.request(x, z);
        std::set<At> forgotten;
        for (i32 z = -2; z <= 9; ++z)
            for (i32 x = 3; x <= 9; ++x)
                if (s.pipeline.forget(x, z)) forgotten.insert({x, z});
        if (threads == 0) EXPECT_EQ(forgotten.size(), 7u * 12);  // (nothing comes back before the first poll)
        EXPECT_FALSE(s.pipeline.forget(100, 100));
        s.finish();
        EXPECT_EQ(s.got.size(), 12u * 12 - forgotten.size());
        for (const At& at : forgotten) EXPECT_FALSE(s.got.contains(at));
        const u64 made_for_some = s.pipeline.terrains_made();
        for (const At& at : forgotten) s.request(at.first, at.second);
        s.finish();
        EXPECT_GT(s.pipeline.terrains_made(), made_for_some);
        EXPECT_FALSE(s.gen.bad.load());
        EXPECT_EQ(s.got, want) << threads << " threads";
        EXPECT_FALSE(s.pipeline.forget(0, 0));  // made: nothing to forget
    }
}

// With structures the cone has what starts around it in front: the squares within reach of its 96 chunks.
TEST(GenPipeline, OneChunkWithStructuresWaitsForWhatStartsAround) {
    Stand s(0, true);
    s.request(5, -3);
    s.finish();
    ASSERT_EQ(s.got.size(), 1u);
    EXPECT_EQ(s.pipeline.terrains_made(), 96u);
    EXPECT_EQ(s.pipeline.areas_made(), 13u);
    EXPECT_GE(s.pipeline.squares_made(), 4u);
    EXPECT_LE(s.pipeline.squares_made(), 9u);
    EXPECT_FALSE(s.gen.bad.load());
    EXPECT_EQ(s.got.begin()->second, (the_long_way(5, -3, 5, -3, true)[{5, -3}]));
}

// What a piece learns where it is placed reaches every chunk it is placed in afterwards - whatever
// the order chunks are decorated in, one after the other: the notes that travel with the chunks say
// what vanilla's one object would.
TEST(GenPipeline, NotesAreWhatASharedPieceWouldKnow) {
    constexpr i32 kSide = 14;
    for (u32 round = 0; round < 40; ++round) {
        std::mt19937 random(round * 31 + 5);
        std::vector<At> order;
        for (i32 z = 1; z < kSide - 1; ++z)
            for (i32 x = 1; x < kSide - 1; ++x) order.push_back({x, z});
        std::shuffle(order.begin(), order.end(), random);
        std::map<At, Numbers> results[2];
        for (u32 way = 0; way < 2; ++way) {
            std::map<At, Mixer::Knows> pieces;
            Mixer gen(true, way == 0 ? &pieces : nullptr);
            Squares squares(gen);
            std::vector<std::unique_ptr<GenChunk>> grid(kSide * kSide);
            for (i32 z = 0; z < kSide; ++z)
                for (i32 x = 0; x < kSide; ++x) {
                    grid[x + z * kSide] = std::make_unique<GenChunk>();
                    gen.make_base(x, z, squares.around(x, z), *grid[x + z * kSide]);
                }
            std::vector<Mixer::Piece> at;
            for (const At& c : order) {
                gen.pieces_at(squares.around(c.first, c.second), c.first, c.second, at);
                for (const Mixer::Piece& piece : at) {
                    // (a piece that stands beyond the grid is none of this test's)
                    if (piece.x0 < 0 || piece.z0 < 0 || piece.x1 >= kSide || piece.z1 >= kSide) continue;
                    gen.place([&](i32 x, i32 z) { return grid[x + z * kSide].get(); }, c.first, c.second, piece);
                }
            }
            EXPECT_FALSE(gen.bad.load());
            for (const At& c : order) {
                Numbers n;
                std::copy_n(Mixer::numbers_of(*grid[c.first + c.second * kSide]), Mixer::kNumbers, n.begin());
                results[way][c] = n;
            }
        }
        EXPECT_EQ(results[0], results[1]) << "round " << round;
    }
}

TEST(GenPipeline, NothingIsStartedWhileItIsHeld) {
    Stand s(2);
    s.pipeline.hold(true);
    s.request(1, 1);
    for (u32 i = 0; i < 50; ++i) {
        s.workers.kick();
        s.workers.poll();
    }
    EXPECT_EQ(s.pipeline.running(), 0u);
    EXPECT_TRUE(s.got.empty());
    s.pipeline.hold(false);
    s.finish();
    EXPECT_EQ(s.got.size(), 1u);
}

// Whoever has many chunks to forget and to ask for holds the pipeline meanwhile: what is wanted is worked out from
// every request there is, and once for all of them - not with each step of a player who is given up a column of
// chunks behind it and asks for one ahead.
TEST(GenPipeline, ManySecondThoughtsAreWorkedOutOnce) {
    const std::map<At, Numbers> want = the_long_way(4, -2, 9, 3);
    for (const u32 threads : {0u, 4u}) {
        Stand s(threads);
        for (i32 x = -2; x <= 3; ++x)
            for (i32 z = -2; z <= 3; ++z) s.request(x, z);
        s.pipeline.hold(true);
        for (i32 step = 0; step < 6; ++step) {
            for (i32 z = -2; z <= 3; ++z) {
                EXPECT_TRUE(s.pipeline.forget(step - 2, z));
                s.request(step + 4, z);
            }
        }
        EXPECT_EQ(s.pipeline.rebuilt(), 0u);
        s.pipeline.hold(false);
        EXPECT_EQ(s.pipeline.rebuilt(), 1u);
        s.finish();
        EXPECT_EQ(s.pipeline.rebuilt(), 1u);
        EXPECT_FALSE(s.gen.bad.load());
        EXPECT_EQ(s.got, want) << threads << " threads";
    }
}

// Requests, second thoughts, polls and looks at what is kept in any order: every chunk that is
// handed out is the chunk it is, and each request is answered once.
TEST_P(GenPipelineOf, AnyOrderOfEventsMakesTheSameChunks) {
    const bool structures = GetParam();
    const i32 lo = -6, hi = 9;
    const std::map<At, Numbers> want = the_long_way(lo, lo, hi, hi, structures);
    for (const u32 threads : {0u, 4u}) {
        Stand s(threads, structures);
        s.pipeline.set_budget(usize{300} * 1024);  // a few chunks
        std::mt19937 random(threads + 99);
        std::set<At> waiting;
        std::map<At, u32> answered;
        u64 now = 0;
        for (u32 step = 0; step < 4000; ++step) {
            const u32 what = random() % 10;
            const At at{lo + static_cast<i32>(random() % (hi - lo + 1)), lo + static_cast<i32>(random() % (hi - lo + 1))};
            if (what < 5) {
                if (waiting.insert(at).second) {
                    s.got.erase(at);  // (asked for again: the world lost it)
                    s.request(at.first, at.second);
                }
            } else if (what < 7) {
                if (waiting.contains(at) && s.pipeline.forget(at.first, at.second)) waiting.erase(at);
            } else if (what < 9) {
                // (Something that is out is waited for: how much gets done must not be the machine's to say.)
                s.workers.kick();
                if (s.pipeline.running() != 0) s.workers.wait(base::now_ns() + base::kNsPerSec);
                s.workers.poll();
            } else {
                s.pipeline.tick(now += 20);
            }
            for (auto it = waiting.begin(); it != waiting.end();) {
                const auto made = s.got.find(*it);
                if (made == s.got.end()) {
                    ++it;
                    continue;
                }
                EXPECT_EQ(made->second, want.at(*it)) << "chunk " << it->first << ", " << it->second;
                ++answered[*it];
                it = waiting.erase(it);
            }
        }
        s.finish();
        for (const At& at : waiting) {
            ASSERT_TRUE(s.got.contains(at));
            EXPECT_EQ(s.got.at(at), want.at(at));
        }
        EXPECT_FALSE(s.gen.bad.load());
        EXPECT_GT(answered.size(), 50u);
    }
}

}  // namespace
}  // namespace world
