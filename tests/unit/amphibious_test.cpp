// SPDX-License-Identifier: GPL-3.0-or-later
// What walks and swims, with no game: AmphibiousNodeEvaluator, AmphibiousPathNavigation, SmoothSwimmingMoveControl
// and a frog's classes of the three (Frog.FrogNodeEvaluator, FrogPathNavigation, FrogLookControl).
//
// The cases are worked by hand from the jar's code. What a vanilla server's frog searches is held by the
// recorded paths (tests/unit/path_test.cpp: the scenarios of a frog, once recorded), and what it does by
// tools/vanilla/mob_probe.py.
#include <gtest/gtest.h>

#include <vector>

#include "ai/control.hpp"
#include "ai/navigation.hpp"
#include "proto/frame.hpp"
#include "world/block.hpp"
#include "world/dimension.hpp"

#include "states.hpp"

using namespace world;
namespace mobs = proto::gen::mobs;
namespace path = proto::gen::path;

namespace {

// A cube of water in the air over a flat world: nine cells across, seven high, about (0, -53, 0).
constexpr i32 kMidY = -53;
struct Tank {
    FlatGenerator gen{-64, 24, FlatGenerator::default_layers(), 39};
    Dimension dim{proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression};
    ai::PathScratch scratch;
    ai::PathPool pool;
    Tank() {
        for (i32 cx = -2; cx <= 2; ++cx)
            for (i32 cz = -2; cz <= 2; ++cz) dim.ticking(cx, cz);
        const BlockState water = state_of("minecraft:water");
        for (i32 x = -4; x <= 4; ++x)
            for (i32 y = kMidY - 3; y <= kMidY + 3; ++y)
                for (i32 z = -4; z <= 4; ++z) dim.set_block(x, y, z, water);
    }
};

// A frog at a place: half a block wide and high (EntityTypes.FROG), and a step of one.
ai::Self frog_at(double x, double y, double z, bool in_water) {
    ai::Self self{};
    self.x = x, self.y = y, self.z = z;
    self.width = 0.5f, self.height = 0.5f, self.max_up_step = 1.0f, self.follow_range = 16.0f;
    self.movement_speed = 1.0;
    self.on_ground = false, self.in_water = in_water, self.max_fall = 3;
    self.malus = mobs::kMalus[mobs::kMalusRow[proto::gen::entity_type::kFrog]];
    self.who.somebody = true, self.who.bottom = y;
    return self;
}
ai::Walker walker(const ai::Self& self, u8 kind, const float* malus) {
    ai::Nav nav;
    nav.kind = kind;
    ai::Walker who = ai::walker_of(self, nav);
    who.malus = malus;
    return who;
}

struct Cell {
    i32 x, y, z;
    ai::PathType type;
    float malus;
    bool operator==(const Cell&) const = default;
};
// The neighbours of where the walker's search begins, in the order they are given.
std::vector<Cell> neighbours(Tank& tank, const ai::Walker& who) {
    tank.scratch.begin();
    ai::detail::Search q{ai::Cells(tank.dim), who, tank.scratch, 1, 1};
    const u32 from = ai::detail::walk_start(q);
    u32 out[32];
    const u32 count = ai::detail::walk_neighbors(q, from, out);
    std::vector<Cell> cells;
    for (u32 i = 0; i < count; ++i) {
        const ai::Node& n = tank.scratch.nodes[out[i]];
        cells.push_back({n.x, n.y, n.z, n.type, n.malus});
    }
    return cells;
}
constexpr Cell water(i32 x, i32 y, i32 z, float malus = 0.0f) { return {x, y, z, path::kWater, malus}; }

}  // namespace

// AmphibiousNodeEvaluator.prepare: a frog's own malus - water four, trapdoors never - but for the three it sets.
TEST(Amphibious, WaterIsFreeAndLandIsDearForTheLengthOfASearch) {
    const float* own = mobs::kMalus[mobs::kMalusRow[proto::gen::entity_type::kFrog]];
    EXPECT_EQ(own[path::kWater], 4.0f);
    EXPECT_EQ(own[path::kTrapdoor], -1.0f);
    float swimming[path::kTypeCount];
    ai::swimming_malus(own, swimming);
    for (u32 t = 0; t < path::kTypeCount; ++t) {
        const float want = t == path::kWater ? 0.0f : t == path::kWalkable ? 6.0f : t == path::kWaterBorder ? 4.0f : own[t];
        EXPECT_EQ(swimming[t], want) << path::kTypeNames[t];
    }
}

// getNeighbors in the middle of water: the four beside, the four between them, then the cell over and the cell under.
TEST(Amphibious, InWaterTheCellsOverAndUnderAreNeighbours) {
    Tank tank;
    float malus[path::kTypeCount];
    const ai::Self self = frog_at(0.5, kMidY, 0.5, true);
    ai::swimming_malus(self.malus, malus);
    ai::Walker who = walker(self, mobs::kNavFrog, malus);
    who.sea_level = -63;
    const std::vector<Cell> open = {water(0, kMidY, -1),    water(1, kMidY, 0),    water(0, kMidY, 1),  water(-1, kMidY, 0),
                                    water(1, kMidY, -1),    water(1, kMidY, 1),    water(-1, kMidY, 1), water(-1, kMidY, -1),
                                    water(0, kMidY + 1, 0), water(0, kMidY - 1, 0)};
    EXPECT_EQ(neighbours(tank, who), open);

    // Ten blocks under the level of the sea a cell of water costs one more to what prefers the shallows - at ten it
    // does not yet ("neighbor.y < level.getSeaLevel() - 10"): the one below alone is that deep here.
    who.sea_level = kMidY + 10;
    std::vector<Cell> deep = open;
    deep[9].malus = 1.0f;
    EXPECT_EQ(neighbours(tank, who), deep);
    // ...and nothing to what does not (AmphibiousPathNavigation: "new AmphibiousNodeEvaluator(false)").
    ai::Walker other = walker(self, mobs::kNavAmphibious, malus);
    other.sea_level = kMidY + 10;
    EXPECT_EQ(neighbours(tank, other), open);

    // Beside a block that is solid water is WATER_BORDER: a neighbour beside, but not one over or under
    // (isVerticalNeighborValid: "verticalNode.type == PathType.WATER").
    tank.dim.set_block(2, kMidY, 0, state_of("minecraft:stone"));
    tank.dim.set_block(0, kMidY + 2, 0, state_of("minecraft:stone"));
    who.sea_level = -63;
    std::vector<Cell> beside(open.begin(), open.end());
    beside[1] = {1, kMidY, 0, path::kWaterBorder, 4.0f};
    beside.erase(beside.begin() + 8);
    EXPECT_EQ(neighbours(tank, who), beside);
}

// Frog.FrogNodeEvaluator.getPathType: over a lily pad there is nothing to be in - the way down from there ends on the
// pad, which is a TRAPDOOR to a path, and that a frog does not enter. To anything else it is a cell of water.
TEST(Amphibious, AFrogDoesNotSwimOverALilyPad) {
    Tank tank;
    tank.dim.set_block(1, kMidY - 1, 0, state_of("minecraft:lily_pad"));
    float malus[path::kTypeCount];
    const ai::Self self = frog_at(0.5, kMidY, 0.5, true);
    ai::swimming_malus(self.malus, malus);
    const std::vector<Cell> frogs = neighbours(tank, walker(self, mobs::kNavFrog, malus));
    const std::vector<Cell> others = neighbours(tank, walker(self, mobs::kNavAmphibious, malus));
    const auto has = [](const std::vector<Cell>& cells, i32 x, i32 y, i32 z) {
        for (const Cell& c : cells)
            if (c.x == x && c.y == y && c.z == z) return true;
        return false;
    };
    EXPECT_FALSE(has(frogs, 1, kMidY, 0));
    EXPECT_FALSE(has(frogs, 1, kMidY - 1, 0));
    EXPECT_EQ(frogs.size(), 9u);
    EXPECT_TRUE(has(others, 1, kMidY, 0));
    EXPECT_EQ(others.size(), 10u);
}

// getStart in water: the corner of its box, half a block over its feet - a frog's own: at its feet.
TEST(Amphibious, ASearchInWaterBeginsAtTheCornerOfTheBox) {
    Tank tank;
    float malus[path::kTypeCount];
    const ai::Self self = frog_at(0.1, kMidY - 0.4, 0.5, true);
    ai::swimming_malus(self.malus, malus);
    const auto start = [&](u8 kind) {
        const ai::Walker who = walker(self, kind, malus);
        tank.scratch.begin();
        ai::detail::Search q{ai::Cells(tank.dim), who, tank.scratch, 1, 1};
        return tank.scratch.nodes[ai::detail::walk_start(q)];
    };
    EXPECT_EQ(start(mobs::kNavFrog).x, -1);  // (0.1 less a quarter)
    EXPECT_EQ(start(mobs::kNavFrog).y, kMidY - 1);
    EXPECT_EQ(start(mobs::kNavAmphibious).y, kMidY);
}

// AmphibiousPathNavigation: it asks for a path wherever it is, is handed the node itself to go to, and in water goes
// for the node after the one it is at as soon as nothing is between. A frog cuts no corner beside water.
TEST(Amphibious, ANavigationThatSwims) {
    Tank tank;
    ai::NavEnv env{tank.dim, tank.scratch, tank.pool, 100};
    env.sea_level = -63;
    ai::Self self = frog_at(0.5, kMidY, 0.5, true);
    ai::Mind mind;
    ai::nav_init(mind.nav, 16.0);
    mind.nav.kind = mobs::kNavFrog;
    EXPECT_FALSE(mind.nav.water_free);
    ASSERT_TRUE(ai::nav_move_to_entity(mind, self, env, {4, kMidY, 0}, 0, 1.0));
    EXPECT_TRUE(mind.nav.water_free);  // (from its first search on: AmphibiousNodeEvaluator.done gives back the other two)
    ASSERT_EQ(mind.nav.path->count, 5u);
    // (A target in water is the target: no surface is looked for.)
    EXPECT_EQ(mind.nav.path->target.y, kMidY);
    ai::nav_tick(mind, self, env);
    EXPECT_EQ(mind.nav.path->next, 1u);  // it stands at the first
    EXPECT_EQ(mind.wanted[0], 1.5);
    EXPECT_EQ(mind.wanted[1], static_cast<double>(kMidY));  // getGroundY: "target.y"
    EXPECT_EQ(mind.wanted[2], 0.5);
    // One block from the next, and not at it: a line of water - on to the one after.
    ai::nav_tick(mind, self, env);
    EXPECT_EQ(mind.nav.path->next, 2u);
    // Two blocks from that: too far to look past it.
    ai::nav_tick(mind, self, env);
    EXPECT_EQ(mind.nav.path->next, 2u);

    // Out of a liquid there is no such line; and beside water a frog goes to the node, where others do not.
    const auto next_after = [&](u8 kind, bool wet, ai::PathType type) {
        mind.nav.kind = kind;
        mind.nav.path->next = 1;
        mind.nav.path->nodes()[1].type = type;
        self.in_water = wet;
        ai::nav_tick(mind, self, env);
        return mind.nav.path->next;
    };
    EXPECT_EQ(next_after(mobs::kNavFrog, false, path::kWater), 1u);
    EXPECT_EQ(next_after(mobs::kNavFrog, true, path::kWaterBorder), 1u);
    EXPECT_EQ(next_after(mobs::kNavAmphibious, true, path::kWaterBorder), 2u);
    ai::nav_stop(mind.nav, tank.pool);

    // In the air, where a mob that walks cannot ask, it can.
    self = frog_at(0.5, -58.0, 0.5, false);
    mind.nav.kind = mobs::kNavFrog;
    ai::Path* from_air = ai::nav_create_path(mind, self, env, {3, -60, 0}, 0);
    EXPECT_NE(from_air, nullptr);
    tank.pool.drop(from_air);
    mind.nav.kind = mobs::kNavGround;
    EXPECT_EQ(ai::nav_create_path(mind, self, env, {3, -60, 0}, 0), nullptr);

    // isStableDestination: anything but air below it - to what walks, a block that is solid all through.
    const proto::BlockPos in_water{0, kMidY, 0}, in_air{0, -58, 0}, on_grass{0, -60, 0};
    ai::Nav swims, walks;
    swims.kind = mobs::kNavAmphibious;
    EXPECT_TRUE(ai::nav_stable_destination(swims, tank.dim, in_water));
    EXPECT_FALSE(ai::nav_stable_destination(walks, tank.dim, in_water));
    EXPECT_FALSE(ai::nav_stable_destination(swims, tank.dim, in_air));
    EXPECT_TRUE(ai::nav_stable_destination(swims, tank.dim, on_grass));
    EXPECT_TRUE(ai::nav_stable_destination(walks, tank.dim, on_grass));
}

// SmoothSwimmingMoveControl.tick, of a frog's (85, 10, 0.02f, 0.1f).
TEST(Amphibious, TheSmoothControlTurnsAndSwims) {
    constexpr mobs::SmoothSwim kFrogs{85, 10, true, 0.02f, 0.1f};
    ai::PathPool pool;
    ai::Mind mind;
    ai::Self self = frog_at(0.0, 0.0, 0.0, false);
    // With no path it wants nothing - and still knows where it was told to go.
    mind.steer.xxa = mind.steer.yya = mind.steer.zza = mind.steer.speed = 1.0f;
    ai::set_wanted_position(mind, 10.0, 0.0, 0.0, 1.25);
    ai::smooth_swim_control(mind, self, kFrogs);
    EXPECT_EQ(mind.steer.xxa, 0.0f);
    EXPECT_EQ(mind.steer.yya, 0.0f);
    EXPECT_EQ(mind.steer.zza, 0.0f);
    EXPECT_EQ(mind.steer.speed, 0.0f);
    EXPECT_EQ(mind.move_op, ai::kMoveTo);
    EXPECT_TRUE(ai::move_control_idle(mind, mobs::kControlSmooth));
    EXPECT_FALSE(ai::move_control_idle(mind, mobs::kControlMove));  // (a MoveControl that has somewhere to go)

    mind.nav.path = pool.make(2);
    EXPECT_FALSE(ai::move_control_idle(mind, mobs::kControlSmooth));
    // On land, a quarter turn from where it goes: ten degrees of it a tick, head and body with it, and not a step while
    // more than sixty are left.
    ai::smooth_swim_control(mind, self, kFrogs);
    EXPECT_NEAR(self.yaw, 350.0f, 1e-2f);
    EXPECT_EQ(self.head_yaw, self.yaw);
    EXPECT_EQ(mind.body_yaw, self.yaw);
    EXPECT_EQ(mind.steer.speed, 0.0f);
    // Turned to within ten of it: a tenth of its speed.
    self.yaw = -90.0f;
    ai::smooth_swim_control(mind, self, kFrogs);
    EXPECT_EQ(mind.steer.speed, 1.25f * 0.1f);
    EXPECT_EQ(mind.steer.zza, 1.25f * 0.1f);
    EXPECT_EQ(mind.steer.yya, 0.0f);
    // In water it goes by its pitch, which turns by five a tick: down, here.
    self.in_water = true;
    self.pitch = 0.0f;
    ai::set_wanted_position(mind, 10.0, -10.0, 0.0, 1.25);
    ai::smooth_swim_control(mind, self, kFrogs);
    EXPECT_EQ(self.pitch, 5.0f);
    EXPECT_EQ(mind.steer.speed, 1.25f * 0.02f);
    EXPECT_NEAR(mind.steer.zza, 1.25f * 0.99619f, 1e-3f);   // cos 5
    EXPECT_NEAR(mind.steer.yya, -1.25f * 0.08716f, 1e-3f);  // -sin 5
    // Out of the water again what lifted it stays: nothing on land writes it.
    const float lifted = mind.steer.yya;
    self.in_water = false;
    ai::smooth_swim_control(mind, self, kFrogs);
    EXPECT_EQ(mind.steer.yya, lifted);
    pool.drop(mind.nav.path);
    mind.nav.path = nullptr;

    // Frog.FrogLookControl.resetXRotOnTick: "getTongueTarget().isEmpty()".
    self.pitch = 5.0f;
    ai::look_control(mind, self, true);
    EXPECT_EQ(self.pitch, 5.0f);
    ai::look_control(mind, self);
    EXPECT_EQ(self.pitch, 0.0f);
}
