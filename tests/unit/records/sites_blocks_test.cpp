// SPDX-License-Identifier: GPL-3.0-or-later
// What physics tells of the blocks a player is in, for its advancements (docs/conventions/records.md, "What blocks say"):
// ServerPlayer.onInsideBlock, HoneyBlock.maybeDoSlideAchievement.
#include <gtest/gtest.h>

#include <algorithm>
#include <vector>

#include "phys/physics.hpp"
#include "proto/frame.hpp"
#include "world/block.hpp"
#include "world/dimension.hpp"

#include "../states.hpp"

#include PROTO_GEN_ENTITIES_HPP

using namespace world;

namespace {

constexpr double kFeet = -60.0;  // on the grass of a flat world

struct Place {
    FlatGenerator gen{-64, 24, FlatGenerator::default_layers(), 39};
    Dimension dim{proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression};
    phys::Scratch scratch;
    phys::Kind player = phys::living_kind(proto::gen::entity_type::kPlayer);
    bool slid = false;

    Place() {
        dim.ticking(0, 0);
        player.player = true;
    }
    // One tick of a player that stands at `pos`, going as fast as `vy` up or down: the blocks it says it is in.
    std::vector<BlockState> tick(const double (&pos)[3], double vy, bool on_ground, bool asked = true) {
        phys::World w{dim, scratch};
        phys::Motion m{{pos[0], pos[1], pos[2]}, {0.0, vy, 0.0}};
        phys::Body body;
        body.first_tick = false;
        body.on_ground = on_ground;
        phys::OwnWay own;
        own.on_ground = own.stands = on_ground;
        const double known[3] = {0, 0, 0};
        scratch.entered.clear();
        w.names_entered = asked;
        phys::player_tick(w, player, m, body, own, nullptr, 0, known, 0.0f, 0.0f);
        slid = w.slid;
        return scratch.entered;
    }
};

}  // namespace

// Entity.checkInsideBlocks: "if (state.isAir()) return true; ... this.onInsideBlock(state)" - of each block its box is in, and
// here of each state once: the two halves of what it stands in are one word.
TEST(SitesBlocks, APlayerNamesTheBlocksItIsIn) {
    Place p;
    const double here[3] = {8.5, kFeet, 8.5};
    EXPECT_TRUE(p.tick(here, 0.0, true).empty()) << "air is none, nor is what it stands on";
    const BlockState water = state_of("minecraft:water"), gateway = state_of("minecraft:end_gateway");
    p.dim.set_block(8, -60, 8, water);
    p.dim.set_block(8, -59, 8, water);
    EXPECT_EQ(p.tick(here, 0.0, true), std::vector<BlockState>{water});
    EXPECT_TRUE(p.tick(here, 0.0, true, false).empty()) << "nobody asked";
    // A gateway over water: both, whatever a player on the way of it is told of first.
    p.dim.set_block(8, -59, 8, gateway);
    std::vector<BlockState> both = p.tick(here, 0.0, true);
    std::sort(both.begin(), both.end());
    EXPECT_EQ(both, (std::vector<BlockState>{std::min(water, gateway), std::max(water, gateway)}));
    // Beside it: neither.
    EXPECT_TRUE(p.tick({10.5, kFeet, 8.5}, 0.0, true).empty());
}

// HoneyBlock.isSlidingDown: off the ground, below its top, faster down than 0.08 (as its velocity was before its last tick of
// gravity and drag), and pressed to a side - which the box is where it is within a sixteenth of the block.
TEST(SitesBlocks, WhoSlidesDownHoneySaysSo) {
    Place p;
    for (i32 y = -60; y < -54; ++y) p.dim.set_block(8, y, 8, state_of("minecraft:honey_block"));
    const double beside[3] = {8.5 + 0.4375 + 0.3, -58.0, 8.5};
    p.tick(beside, -0.3, false);
    EXPECT_TRUE(p.slid);
    p.tick(beside, 0.1, false);
    EXPECT_FALSE(p.slid) << "it is on its way up";
    p.tick({9.5, -58.0, 8.5}, -0.3, false);
    EXPECT_FALSE(p.slid) << "a player's breadth away from it";
    p.tick({beside[0], -54.05, 8.5}, -0.3, false);  // (in the topmost block still, and over fifteen sixteenths of it)
    EXPECT_FALSE(p.slid) << "over its top";
}
