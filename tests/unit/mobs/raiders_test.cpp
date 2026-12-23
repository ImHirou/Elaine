// SPDX-License-Identifier: GPL-3.0-or-later
// What a ravager asks of physics behind its tick, with no game: the cells it passed (Entity.checkInsideBlocks, for the crops that
// it breaks) and the jump it makes at a wall (LivingEntity.jumpFromGround) - and the tables of the raiders' family.
//
// The cases are worked by hand from the jar's code: a ravager is 1.95 blocks wide, so one that stands at 0.5 is in the cells -1,
// 0 and 1, and at 2.0 in 1 and 2.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <iterator>
#include <string_view>
#include <utility>
#include <vector>

#include "phys/physics.hpp"
#include "proto/frame.hpp"
#include "world/block.hpp"
#include "world/dimension.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

#include "../states.hpp"

using namespace world;
namespace mobs = proto::gen::mobs;
namespace entity_type = proto::gen::entity_type;

namespace {

using Cells = std::vector<std::array<i32, 3>>;
constexpr i32 kY = -60;  // on the grass of the flat world

struct Field {
    FlatGenerator gen{-64, 24, FlatGenerator::default_layers(), 39};
    Dimension dim{proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression};
    phys::Scratch scratch;
    Field() {
        for (i32 cx = -1; cx <= 1; ++cx)
            for (i32 cz = -1; cz <= 1; ++cz) dim.ticking(cx, cz);
    }
    void put(i32 x, i32 y, i32 z, std::string_view what) { dim.set_block(x, y, z, state_of(what)); }
    Cells passed(const phys::Body& b) {
        phys::World w{dim, scratch};
        const auto cells = phys::cells_passed(w, phys::living_kind(entity_type::kRavager), b);
        return {cells.begin(), cells.end()};
    }
};

phys::Body moved(std::array<double, 3> from, std::array<double, 3> to, bool ordered = true, bool z_first = false) {
    phys::Body b;
    b.finals = 1;
    for (u32 a = 0; a < 3; ++a) b.last[0].from[a] = from[a], b.last[0].to[a] = to[a];
    b.last[0].ordered = ordered, b.last[0].z_first = z_first;
    return b;
}

}  // namespace

TEST(Raiders, ARavagerPassedTheCellsItsBoxWasIn) {
    Field f;
    // One behind its box and one ahead of it; where it began, on its way, and where it is - none of the air between.
    for (const i32 x : {-2, 0, 2, 3}) f.put(x, kY, 0, "minecraft:wheat");
    f.put(2, kY, 1, "minecraft:carrots");
    EXPECT_EQ(f.passed(moved({0.5, kY, 0.5}, {2.0, kY, 0.5})), (Cells{{0, kY, 0}, {2, kY, 0}, {2, kY, 1}}));
    // What it stands on is no cell of its: the box is asked a hundred-thousandth less wide and high.
    EXPECT_EQ(f.passed(moved({0.5, kY, 0.5}, {0.5, kY, 0.5}, false)), (Cells{{0, kY, 0}}));
}

TEST(Raiders, ItWentAxisByAxis) {
    Field f;
    // From the cells 0 and 1 of both axes to 3 and 4: by x first it is in (3, 0) on its way, and never in (0, 3).
    const std::array<double, 3> from{1.0, kY, 1.0}, to{4.0, kY, 4.0};
    f.put(3, kY, 0, "minecraft:wheat");
    f.put(0, kY, 3, "minecraft:wheat");
    f.put(4, kY, 4, "minecraft:wheat");
    EXPECT_EQ(f.passed(moved(from, to)), (Cells{{3, kY, 0}, {4, kY, 4}}));
    EXPECT_EQ(f.passed(moved(from, to, true, true)), (Cells{{0, kY, 3}, {4, kY, 4}}));
}

TEST(Raiders, ACellIsGivenOnce) {
    Field f;
    f.put(1, kY, 0, "minecraft:wheat");
    phys::Body b = moved({0.5, kY, 0.5}, {1.5, kY, 0.5});
    b.finals = 2;  // (what was recorded, and what put it elsewhere behind that)
    b.last[1] = b.last[0];
    for (u32 a = 0; a < 3; ++a) b.last[1].from[a] = b.last[0].to[a], b.last[1].to[a] = b.last[0].from[a];
    EXPECT_EQ(f.passed(b), (Cells{{1, kY, 0}}));
}

TEST(Raiders, AtAWallItJumps) {
    Field f;
    phys::World w{f.dim, f.scratch};
    const phys::Kind& ravager = phys::living_kind(entity_type::kRavager);
    const auto jumps = [&](double vy) {
        phys::Motion m{{0.5, kY, 0.5}, {0.25, vy, -0.125}};
        phys::Body b;
        b.on_ground = true;
        phys::jump_from_ground(w, ravager, m, b);
        EXPECT_TRUE(b.needs_sync);
        EXPECT_EQ(m.vel[0], 0.25);
        EXPECT_EQ(m.vel[2], -0.125);
        return m.vel[1];
    };
    EXPECT_EQ(jumps(-0.0784), static_cast<double>(0.42f));
    EXPECT_EQ(jumps(0.5), 0.5);  // "Math.max(jumpPower, movement.y)"
    f.put(0, kY - 1, 0, "minecraft:honey_block");
    EXPECT_EQ(jumps(0.0), static_cast<double>(0.42f * 0.5f));
}

TEST(Raiders, WhoTheyAre) {
    using entity_type::kEvoker, entity_type::kIllusioner, entity_type::kPillager, entity_type::kRavager, entity_type::kVindicator,
        entity_type::kWitch;
    // #raiders: "evoker, pillager, ravager, vindicator, illusioner, witch"
    std::vector<unsigned> raiders{kEvoker, kIllusioner, kPillager, kRavager, kVindicator, kWitch};
    std::sort(raiders.begin(), raiders.end());
    EXPECT_EQ(std::vector<unsigned>(std::begin(mobs::raiders::kRaidersTag), std::end(mobs::raiders::kRaidersTag)), raiders);
    ASSERT_EQ(std::size(mobs::raiders::kPillagerPreferredWeapons), 1u);
    EXPECT_EQ(mobs::raiders::kPillagerPreferredWeapons[0], proto::gen::item::kCrossbow);
    // A potion is what it is called.
    const std::pair<unsigned, std::string_view> potions[] = {{mobs::raiders::kWaterBreathing, "minecraft:water_breathing"},
                                                             {mobs::raiders::kFireResistance, "minecraft:fire_resistance"},
                                                             {mobs::raiders::kHealing, "minecraft:healing"},
                                                             {mobs::raiders::kSwiftness, "minecraft:swiftness"},
                                                             {mobs::raiders::kRegeneration, "minecraft:regeneration"},
                                                             {mobs::raiders::kSlowness, "minecraft:slowness"},
                                                             {mobs::raiders::kPoison, "minecraft:poison"},
                                                             {mobs::raiders::kWeakness, "minecraft:weakness"},
                                                             {mobs::raiders::kHarming, "minecraft:harming"}};
    for (const auto& [id, name] : potions) EXPECT_EQ(proto::gen::static_registry::kPotionNames[id], name);
}
