// SPDX-License-Identifier: GPL-3.0-or-later
// Where a block can stay (src/world/stay.hpp) and what becomes of it beside another (src/worldgen/shape.hpp, shape_rules.hpp),
// each held to the method itself - BlockState.canSurvive, BlockState.updateShape of the 26.3 jar - for some states of every block
// there is, in worlds drawn at random (tools/mcgen/extract/WorldgenBlocks.java, which says how the file lies).
//
// What such a world cannot tell is left out there: what lava becomes, which asks how fast it flows; an attached stem, which looks
// its fruit up in the registries; and a nether portal, which looks for its frame (world/portal_shape.hpp: the game's as well).
#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

#include "base/types.hpp"
#include "world/block.hpp"
#include "worldgen/random.hpp"
#include "worldgen/shape.hpp"
#include "worldgen/survive.hpp"

// (Made with the golden scripts of data packs, tools/mcgen/extract/WorldgenPacks.java: that runs the jar.)
#if __has_embed("data/worldgen_blocks.bin")

namespace {

using world::BlockState;

constexpr unsigned char kBlocks[] = {
#embed "data/worldgen_blocks.bin"
};
constexpr u32 kStays = 128, kShapes = 192;  // WorldgenBlocks.STAYS, SHAPES

struct Mix {  // (SplitMix64: the same numbers as WorldgenSurvive.Mix)
    u64 x;
    u64 next() {
        x += 0x9E3779B97F4A7C15ull;
        u64 z = x;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
};
u64 fnv(u64 h, u32 v) {
    for (u32 i = 0; i < 4; ++i) h = (h ^ ((v >> (8 * i)) & 0xFF)) * 0x100000001b3ull;
    return h;
}

// The blocks within one of the place and two above and below it, one state for all the rest, and who is asked for a tick.
struct Cells {
    u16 cell[45], rest;
    i32 light;
    std::vector<u32> ticks;
    bool elsewhere = false, has_tick = false;
    worldgen::LegacyRandom source{0};
    worldgen::LegacyRandom& random() {  // (each updateShape is handed a source of the seed 0)
        source = worldgen::LegacyRandom(0);
        return source;
    }
    u16& at(i32 x, i32 y, i32 z) { return cell[((x + 1) * 5 + (y + 2)) * 3 + (z + 1)]; }
    u16 block(i32 x, i32 y, i32 z) { return x < -1 || x > 1 || y < -2 || y > 2 || z < -1 || z > 1 ? rest : at(x, y, z); }
    i32 raw_brightness(i32, i32, i32) const { return light; }
    i32 min_y() const { return -64 - 64; }  // (the place is at y 64 of a world that begins at -64)
    bool has_block_tick(i32, i32, i32, u32) const { return has_tick; }
    void reset_countdown(i32, i32, i32) { ticks.push_back(1u << 21); }
    void schedule_tick(i32 x, i32 y, i32 z, u32 type, bool fluid, i32 = 0) {
        elsewhere |= x != 0 || y != 0 || z != 0;
        ticks.push_back((fluid ? 1u << 20 : 0u) | type);
    }
};

}  // namespace

TEST(BlockRules, EveryBlockStaysAndTakesShapeAsVanillas) {
    const unsigned char *p = kBlocks, *const end = kBlocks + sizeof kBlocks;
    ASSERT_EQ(std::memcmp(p, "WGBLOCK1", 8), 0);
    p += 8;
    const auto word = [&] { return p += 4, load_le<u32>(p - 4); };
    std::vector<u16> telling(word());
    for (u16& state : telling) state = static_cast<u16>(word());
    u32 stayed = 0, went = 0, shaped = 0, wrong = 0, not_said[2] = {};
    for (u32 left = word(); left != 0; --left) {
        ASSERT_LE(p + 13 + kStays / 8, end);
        const u32 id = word();
        const u32 said = *p++;
        const unsigned char* const answers = p;
        p += kStays / 8;
        const u64 want = load_le<u64>(p);
        p += 8;
        const world::BlockInfo& info = world::block_info_of(static_cast<BlockState>(id));
        const std::string name =
            std::string(world::block_name(world::block_of(static_cast<BlockState>(id)))) + " (state " + std::to_string(id) + ")";
        not_said[0] += !(said & 1), not_said[1] += !(said & 2);
        u64 fold = 0xcbf29ce484222325ull;
        bool stays_right = true;
        for (u32 trial = 0; trial < kShapes; ++trial) {
            Mix mix{u64{id} * 1000003ull + trial};
            const auto pick = [&]() {
                const u64 r = mix.next(), n = r >> 2;
                const u32 kind = static_cast<u32>(r & 3);
                return static_cast<u16>(kind == 0   ? info.first_state + n % info.state_count
                                        : kind == 3 ? n % world::state::kCount
                                                    : telling[n % telling.size()]);
            };
            Cells level;
            level.light = (mix.next() & 1) != 0 ? 15 : 0;
            level.rest = pick();
            for (u16& cell : level.cell) cell = pick();
            const u32 direction = static_cast<u32>((mix.next() >> 1) % 6);
            level.has_tick = (mix.next() & 1) != 0;
            if (trial < kStays && (said & 1) && stays_right) {
                const bool can = answers[trial >> 3] >> (trial & 7) & 1;
                (can ? stayed : went) += 1;
                if (worldgen::stays_by_rule(level, id, 0, 0, 0) != can) {
                    stays_right = false;
                    if (++wrong <= 20)
                        ADD_FAILURE() << name << (can ? " can stay" : " can not stay") << " in world " << trial << ", on state "
                                      << level.block(0, -1, 0) << ", in state " << level.block(0, 0, 0);
                }
            }
            level.at(0, 0, 0) = static_cast<u16>(id);
            const u16 beside = level.block(world::kStepX[direction], world::kStepY[direction], world::kStepZ[direction]);
            const u16 made = worldgen::update_shape(level, static_cast<u16>(id), 0, 0, 0, direction, beside);
            // (BeehiveBlock: beside a fire it reaches for its block entity, to let the bees out. Of the block nothing changes,
            // and here there is nobody in it: a chunk in the making keeps its hives as they were placed.)
            if (info.kind == proto::gen::block_kind::kBeehive &&
                world::block_info_of(beside).kind == proto::gen::block_kind::kFire)
                level.reset_countdown(0, 0, 0);
            std::ranges::sort(level.ticks);
            level.ticks.erase(std::unique(level.ticks.begin(), level.ticks.end()), level.ticks.end());
            EXPECT_FALSE(level.elsewhere) << name;
            fold = fnv(fnv(fold, made), static_cast<u32>(level.ticks.size()));
            for (const u32 tick : level.ticks) fold = fnv(fold, tick);
        }
        if (!(said & 2)) continue;
        ++shaped;
        if (fold != want && ++wrong <= 20) ADD_FAILURE() << "the shape of " << name;
    }
    EXPECT_EQ(p, end);
    EXPECT_EQ(wrong, 0u);
    EXPECT_GT(stayed, 10000u);
    EXPECT_GT(went, 10000u);
    EXPECT_GT(shaped, 3000u);
    EXPECT_EQ(not_said[0], 0u);
    EXPECT_EQ(not_said[1], 18u);
}

#endif
