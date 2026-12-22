// SPDX-License-Identifier: GPL-3.0-or-later
// A creaking that is bound to a heart, as far as it can be told with no game: how far from the heart its search goes
// (Creaking.HomeNodeEvaluator), what it avoids (Creaking.setTransient), what hides it from who would look at it
// (ClipContext.Block.VISUAL) - and the tables its heart goes by. What the two do in a game is held by tests/integration/run.py
// and compared by tools/vanilla/mob_probe.py, part creaking.
#include <gtest/gtest.h>

#include <algorithm>
#include <string>

#include "ai/navigation.hpp"
#include "proto/frame.hpp"
#include "world/block.hpp"
#include "world/collide.hpp"
#include "world/dimension.hpp"

#include "states.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

using namespace world;
namespace mobs = proto::gen::mobs;
namespace path = proto::gen::path;

namespace {

struct Plain {
    FlatGenerator gen{-64, 24, FlatGenerator::default_layers(), 39};
    Dimension dim{proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression};
    ai::PathScratch scratch;
    ai::PathPool pool;
    Plain() {
        for (i32 cx = -1; cx <= 4; ++cx)
            for (i32 cz = -2; cz <= 2; ++cz) dim.ticking(cx, cz);
    }
    // How far east of nought the way to (`to`, -60, 0) leads one that stands at `x` and is bound to the heart at `home`.
    i32 way(double x, i32 to, i32 home, bool bound, bool& reached) {
        reached = false;
        ai::Self self{};
        self.x = x, self.y = -60.0, self.z = 0.5;
        self.width = 0.9f, self.height = 2.7f, self.max_up_step = 1.0625f, self.follow_range = 32.0f;
        self.on_ground = true, self.max_fall = 3;
        self.malus = mobs::kHeartBoundMalus;
        self.who.somebody = true, self.who.bottom = self.y;
        self.has_home = bound;
        self.home[0] = home, self.home[1] = -60, self.home[2] = 0;
        ai::Nav nav;
        nav.kind = mobs::kNavCreaking;
        const proto::BlockPos there[1] = {{to, -60, 0}};
        ai::Path* const p = ai::find_path(dim, ai::walker_of(self, nav), there, {64.0f, 0, 1024}, scratch, pool);
        if (!p) return -1000;
        reached = p->reached;
        const i32 end = p->nodes()[p->count - 1].x;
        pool.drop(p);
        return end;
    }
};

}  // namespace

// "homeDistance > 1024.0 && !(homeDistance < homePos.distSqr(context.mobPosition()))": a cell more than thirty-two blocks from
// the heart is no way - but to one that is further off itself, for which each that is nearer than it stands is. (Asked of
// each of the three cells it is high: of the column at thirty-two the upper two are too far, and it ends at thirty-one.)
TEST(Creaking, ItsSearchEndsThirtyTwoBlocksFromItsHeart) {
    Plain w;
    bool reached = false;
    EXPECT_EQ(w.way(20.5, 38, 0, true, reached), 31);
    EXPECT_FALSE(reached);
    EXPECT_EQ(w.way(20.5, 32, 0, true, reached), 31);
    EXPECT_FALSE(reached);
    EXPECT_EQ(w.way(20.5, 31, 0, true, reached), 31);
    EXPECT_TRUE(reached);
    // One that no heart made goes where it likes.
    EXPECT_EQ(w.way(20.5, 38, 0, false, reached), 38);
    EXPECT_TRUE(reached);
    // From forty blocks off: home it goes, away it does not.
    EXPECT_EQ(w.way(40.5, 34, 0, true, reached), 34);
    EXPECT_TRUE(reached);
    EXPECT_LE(w.way(40.5, 46, 0, true, reached), 40);
    EXPECT_FALSE(reached);
}

// Creaking.setTransient: "setPathfindingMalus(DAMAGING, 8), (POWDER_SNOW, 8), (LAVA, 8), (FIRE, 0), (FIRE_IN_NEIGHBOR, 0)" - and
// the rest is any creaking's.
TEST(Creaking, WhatWouldHurtItIsNoWayItAvoids) {
    const float* const own = mobs::kMalus[mobs::kMalusRow[proto::gen::entity_type::kCreaking]];
    EXPECT_EQ(mobs::kHeartBoundMalus[path::kLava], 8.0f);
    EXPECT_EQ(mobs::kHeartBoundMalus[path::kPowderSnow], 8.0f);
    EXPECT_EQ(mobs::kHeartBoundMalus[path::kFire], 0.0f);
    EXPECT_EQ(mobs::kHeartBoundMalus[path::kFireInNeighbor], 0.0f);
    EXPECT_LT(own[path::kLava], 0.0f);
    EXPECT_EQ(own[path::kFire], 16.0f);
    EXPECT_EQ(mobs::kHeartBoundMalus[path::kWater], own[path::kWater]);
}

// ClipContext.Block.VISUAL: glass, and bars of it, hide nobody (TransparentBlock.getVisualShape: Shapes.empty()); a wall does,
// and of a block that has another shape to bump into than to see, the one to see (SoulSandBlock: a whole block).
TEST(Creaking, ItIsSeenThroughGlass) {
    Plain w;
    const auto sees = [&](std::string_view spec, double y) {
        w.dim.set_block(4, -60, 0, state_of(spec));
        const double from[3] = {0.5, y, 0.5}, to[3] = {8.5, y, 0.5};
        return !clip(w.dim, from, to, ClipBlock::kVisual, ClipFluid::kNone).hit;
    };
    EXPECT_TRUE(sees("minecraft:air", -59.5));
    EXPECT_FALSE(sees("minecraft:stone", -59.5));
    EXPECT_TRUE(sees("minecraft:glass", -59.5));
    EXPECT_TRUE(sees("minecraft:white_stained_glass", -59.5));
    EXPECT_TRUE(sees("minecraft:short_grass", -59.5));
    EXPECT_TRUE(sees("minecraft:stone_slab[type=bottom]", -59.25));
    EXPECT_FALSE(sees("minecraft:stone_slab[type=bottom]", -59.75));
    EXPECT_FALSE(sees("minecraft:soul_sand", -59.05));  // (a body sinks in to 14/16)
    // ...and to what asks for the shape that stops a body, glass is a wall.
    w.dim.set_block(4, -60, 0, state_of("minecraft:glass"));
    const double from[3] = {0.5, -59.5, 0.5}, to[3] = {8.5, -59.5, 0.5};
    EXPECT_TRUE(clip(w.dim, from, to, ClipBlock::kCollider, ClipFluid::kNone).hit);
}

// #pale_oak_logs, each of which lies along an axis and has nothing else to it - in the order x, y, z the heart's own states
// have theirs in: Game::heart_has_logs compares the two by number.
TEST(Creaking, ALogAndAHeartLieAlongTheSameAxis) {
    namespace heart = proto::gen::props::creaking_heart;
    u32 axis = 0;
    for (const char* name : {"x", "y", "z"}) {
        for (const char* log : {"pale_oak_log", "pale_oak_wood", "stripped_pale_oak_log", "stripped_pale_oak_wood"}) {
            const BlockState s = state_of(std::string("minecraft:") + log + "[axis=" + name + "]");
            EXPECT_EQ(s - block_info_of(s).first_state, axis);
            EXPECT_NE(std::find(std::begin(proto::gen::creaking::kPaleOakLogs), std::end(proto::gen::creaking::kPaleOakLogs),
                                block_of(s)),
                      std::end(proto::gen::creaking::kPaleOakLogs));
        }
        const BlockState s =
            state_of(std::string("minecraft:creaking_heart[axis=") + name + ",natural=true,creaking_heart_state=uprooted]");
        EXPECT_EQ(s - block_info_of(s).first_state, axis * heart::kAxisStride);
        ++axis;
    }
    EXPECT_EQ(state_of("minecraft:creaking_heart") - block_info_of(state_of("minecraft:creaking_heart")).first_state,
              1 * heart::kAxisStride + 1u);  // upright, uprooted, and nobody's tree grew it
}
