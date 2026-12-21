// SPDX-License-Identifier: GPL-3.0-or-later
// Redstone, the parts that are tables and arithmetic: the order dust tells its neighbours in, what a
// state gives of a signal, what dust joins. What the blocks do is held by the scenarios
// (tests/integration/run.py) and by a vanilla server (tools/vanilla/block_probe.py).
#include <gtest/gtest.h>

#include "server/redstone/redstone.hpp"
#include "states.hpp"

namespace {

namespace st = world::state;
using proto::BlockPos;

// DefaultRedstoneWireEvaluator.updatePowerStrength walks a java.util.HashSet<BlockPos> of the position and
// its six neighbours. The expected orders are a JDK's own: a HashSet of records with Vec3i's hashCode
// ((y + z * 31) * 31 + x), filled in vanilla's order and iterated - 0 is the position, 1..6 its neighbour
// down, up, north, south, west, east.
TEST(Redstone, DustTellsItsNeighboursInAHashSetsOrder) {
    struct Case {
        BlockPos pos;
        u8 order[7];
    };
    static constexpr Case kCases[] = {
        {{0, 0, 0}, {0, 3, 5, 4, 6, 1, 2}},
        {{8, -60, 12}, {0, 1, 4, 6, 2, 3, 5}},
        {{-1, 64, -1}, {2, 3, 5, 0, 1, 4, 6}},
        {{100, 70, -200}, {2, 3, 5, 1, 4, 6, 0}},
        {{-30000000, 319, 29999999}, {2, 3, 5, 1, 4, 6, 0}},
        {{17, -64, 33}, {2, 3, 5, 0, 1, 4, 6}},
        {{5, 5, 5}, {2, 3, 5, 0, 1, 4, 6}},
        {{-7, 12, 3}, {0, 1, 4, 6, 2, 3, 5}},
        {{1234, -33, -4321}, {2, 3, 5, 0, 1, 4, 6}},
        {{15, 255, 15}, {1, 4, 6, 2, 3, 5, 0}},
    };
    for (const Case& c : kCases) {
        BlockPos got[7];
        server::redstone::wire_update_order(c.pos, got);
        for (u32 i = 0; i < 7; ++i) {
            const BlockPos want = c.order[i] == 0 ? c.pos : server::redstone::step(c.pos, c.order[i] - 1u);
            EXPECT_TRUE(got[i].x == want.x && got[i].y == want.y && got[i].z == want.z)
                << "at " << c.pos.x << ", " << c.pos.y << ", " << c.pos.z << ": place " << i;
        }
    }
}

// BlockState.getSignal(level, pos, direction) / getDirectSignal, as the table has them.
u32 weak(std::string_view spec, u32 dir) { return st::kSignalRows[st::kSignalRow[state_of(spec)]].weak >> (4 * dir) & 15; }
u32 strong(std::string_view spec, u32 dir) { return st::kSignalRows[st::kSignalRow[state_of(spec)]].strong >> (4 * dir) & 15; }

TEST(Redstone, WhatAStateGivesOfASignal) {
    using namespace world;
    for (u32 dir = 0; dir < 6; ++dir) {
        // PoweredBlock: fifteen every way, into nothing.
        EXPECT_EQ(weak("minecraft:redstone_block", dir), 15u);
        EXPECT_EQ(strong("minecraft:redstone_block", dir), 0u);
        EXPECT_EQ(weak("minecraft:stone", dir), 0u);
        // A lever on a floor (it sticks up): every way, and strongly into what it is on - which asks about
        // it with the direction up.
        EXPECT_EQ(weak("minecraft:lever[face=floor,powered=true]", dir), 15u);
        EXPECT_EQ(strong("minecraft:lever[face=floor,powered=true]", dir), dir == kUp ? 15u : 0u);
        EXPECT_EQ(weak("minecraft:lever[face=floor,powered=false]", dir), 0u);
        EXPECT_EQ(strong("minecraft:lever[face=ceiling,powered=true]", dir), dir == kDown ? 15u : 0u);
        EXPECT_EQ(strong("minecraft:stone_button[face=wall,facing=west,powered=true]", dir), dir == kWest ? 15u : 0u);
        // RedstoneTorchBlock.getSignal: not to what asks with the direction up - the block it stands on;
        // getDirectSignal: to what asks with the direction down - the block over it.
        EXPECT_EQ(weak("minecraft:redstone_torch", dir), dir == kUp ? 0u : 15u);
        EXPECT_EQ(strong("minecraft:redstone_torch", dir), dir == kDown ? 15u : 0u);
        EXPECT_EQ(weak("minecraft:redstone_torch[lit=false]", dir), 0u);
        EXPECT_EQ(weak("minecraft:redstone_wall_torch[facing=east]", dir), dir == kEast ? 0u : 15u);
        EXPECT_EQ(strong("minecraft:redstone_wall_torch[facing=east]", dir), dir == kDown ? 15u : 0u);
        // A diode gives out of its front: to what asks with the direction it faces.
        EXPECT_EQ(weak("minecraft:repeater[facing=south,powered=true]", dir), dir == kSouth ? 15u : 0u);
        EXPECT_EQ(strong("minecraft:repeater[facing=south,powered=true]", dir), dir == kSouth ? 15u : 0u);
        EXPECT_EQ(weak("minecraft:repeater[facing=south]", dir), 0u);
        EXPECT_EQ(weak("minecraft:observer[facing=up,powered=true]", dir), dir == kUp ? 15u : 0u);
    }
    // Dust asks the level which way it points: no row of its own.
    EXPECT_EQ(st::kSignalRow[state_of("minecraft:redstone_wire[power=7]")], st::kSignalDynamic);
}

TEST(Redstone, WhatDustJoins) {
    using namespace world;
    const auto joins = [](std::string_view spec, u32 dir) { return (st::kWireConnect[state_of(spec)] >> dir & 1) != 0; };
    for (u32 dir = kNorth; dir <= kEast; ++dir) {
        EXPECT_TRUE(joins("minecraft:redstone_block", dir));  // a signal source, from any side
        EXPECT_TRUE(joins("minecraft:lever", dir));
        EXPECT_TRUE(joins("minecraft:redstone_wire", dir));
        EXPECT_FALSE(joins("minecraft:stone", dir));
        EXPECT_FALSE(joins("minecraft:redstone_lamp", dir));
        // A repeater at its two ends, an observer at its back (the direction from the dust to it is its facing).
        EXPECT_EQ(joins("minecraft:repeater[facing=north]", dir), dir == kNorth || dir == kSouth);
        EXPECT_EQ(joins("minecraft:observer[facing=west]", dir), dir == kWest);
    }
    // ...and what is a step up or down is asked without a direction: only dust says yes.
    EXPECT_TRUE(st::kWireConnect[state_of("minecraft:redstone_wire")] & st::kWireConnectNone);
    EXPECT_FALSE(st::kWireConnect[state_of("minecraft:redstone_block")] & st::kWireConnectNone);
    EXPECT_TRUE(st::kRedstone[state_of("minecraft:repeater")] & st::kDiode);
    EXPECT_FALSE(st::kRedstone[state_of("minecraft:redstone_torch")] & st::kDiode);
    // What a diode stands on: a whole top face that is rigid - not a leaf, whose face is sturdy to a torch alone.
    EXPECT_TRUE(st::kRedstone[state_of("minecraft:stone")] & st::kRigidTop);
    EXPECT_FALSE(st::kRedstone[state_of("minecraft:glass_pane")] & st::kRigidTop);
}

// ServerboundContainerSlotStateChangedPacket (26.3): slotId VarInt, containerId VarInt (writeContainerId), newState bool.
TEST(Redstone, SlotStatePacketLayout) {
    const u8 bytes[] = {0x08, 0x2A, 0x01};
    proto::Reader r(bytes);
    const auto p = proto::sb::ContainerSlotStateChanged::decode(r);
    EXPECT_TRUE(r.ok);
    EXPECT_TRUE(r.done());
    EXPECT_EQ(p.slot, 8u);
    EXPECT_EQ(p.container_id, 42u);
    EXPECT_TRUE(p.enabled);
    const u8 two[] = {0x80, 0x01, 0x03, 0x00};  // (a slot of two bytes: nothing the server takes, but it reads)
    proto::Reader r2(two);
    const auto q = proto::sb::ContainerSlotStateChanged::decode(r2);
    EXPECT_TRUE(r2.ok && r2.done());
    EXPECT_EQ(q.slot, 128u);
    EXPECT_EQ(q.container_id, 3u);
    EXPECT_FALSE(q.enabled);
    const u8 cut[] = {0x08, 0x2A};
    proto::Reader r3(cut);
    proto::sb::ContainerSlotStateChanged::decode(r3);
    EXPECT_FALSE(r3.ok);
}

// A rail's states: RailShape's order, two a shape (waterlogged); of one that carries a signal twelve a `powered`.
TEST(Redstone, RailLayouts) {
    namespace props = proto::gen::props;
    EXPECT_EQ(state_of("minecraft:rail[shape=north_east]") - state_of("minecraft:rail[shape=north_south]"),
              9 * props::rail::kShapeStride);
    EXPECT_EQ(state_of("minecraft:powered_rail[powered=false,shape=ascending_south]") -
                  state_of("minecraft:powered_rail[powered=true,shape=north_south]"),
              props::powered_rail::kPoweredStride + 5 * props::powered_rail::kShapeStride);
    EXPECT_EQ(state_of("minecraft:detector_rail[powered=true]") + props::powered_rail::kPoweredStride,
              state_of("minecraft:detector_rail"));
    // A powered detector rail gives a signal every way, and strongly into what it lies on alone.
    EXPECT_TRUE(world::state::kRedstone[state_of("minecraft:detector_rail")] & world::state::kSignalSource);
    EXPECT_FALSE(world::state::kRedstone[state_of("minecraft:powered_rail")] & world::state::kSignalSource);
}

}  // namespace
