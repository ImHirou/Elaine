// SPDX-License-Identifier: GPL-3.0-or-later
// What hangs on a block and goes nowhere (BlockAttachedEntity, HangingEntity): what it has beside its row of the entity table,
// and where its box is. The game's part is server/entities/hanging.cpp.
#pragma once

#include <string_view>

#include "base/types.hpp"
#include "proto/wire.hpp"
#include "world/collide.hpp"

namespace server {

struct Hung {
    u32 slot = 0;
    proto::BlockPos pos{};     // BlockAttachedEntity.pos: the block it is in, whose neighbour holds it
    world::Aabb box{};         // Entity.getBoundingBox (recalculateBoundingBox): it stands in the middle of it
    float drop_chance = 1.0f;  // ItemFrame.dropChance
    bool fixed = false;        // ItemFrame.fixed: nothing takes it down but a creative player and the void
    u32 map = ~0u;             // the map it holds, by its number: server/items/map_frames.cpp
    u32 mark = 0;              // ...where among that map's marks its own was found last,
    u64 mark_key = 0;          // and the key it is there by (MapData::frame_key); 0: it has none
    u8 due = 0;                // which of Game::hung_due_'s lists it is in (ticksSinceLastCheck)
};

// The box of what hangs in the block `pos` and faces `dir`: a sixteenth thick, its back to the block behind it.
namespace hanging {

inline constexpr double kDepth = 0.0625;         // ItemFrame.DEPTH, Painting.DEPTH
inline constexpr double kShiftToWall = 0.46875;  // "float shiftToBlockWall = 0.46875F"
inline constexpr float kFrameSide = 0.75f;       // ItemFrame.WIDTH, HEIGHT; of one that holds a map a whole block
inline constexpr float kDropOffset = 0.15f;      // HangingEntity.spawnAtLocation: in front of it
inline constexpr u32 kCheckInterval = 100;       // BlockAttachedEntity.CHECK_INTERVAL
inline constexpr i32 kTurns = 8;                 // ItemFrame.NUM_ROTATIONS

// DyeColor.CODEC, by a colour's id: what a cushion's tag calls its own.
inline constexpr std::string_view kDyes[16] = {"white", "orange", "magenta",    "light_blue", "yellow", "lime",
                                               "pink",  "gray",   "light_gray", "cyan",       "purple", "blue",
                                               "brown", "green",  "red",        "black"};

// ItemFrame.createBoundingBox. `dir`: any of the six.
world::Aabb frame_box(proto::BlockPos pos, u32 dir, bool map);
// Painting.calculateBoundingBox, of a picture so many blocks wide and high. `dir`: one of the four.
world::Aabb painting_box(proto::BlockPos pos, u32 dir, i32 width, i32 height);
// How many blocks the widest or highest picture there is has: four of the jar's, and a data pack's may have sixteen.
u32 widest_picture();
// AABB.getCenter: where it stands.
void centre_of(const world::Aabb& box, double at[3]);
// Direction.get2DDataValue: south, west, north, east. (Of up and down it is -1 there, and 0 here.)
constexpr u32 quarter(u32 dir) {
    constexpr u8 kQuarter[6] = {0, 0, 2, 0, 1, 3};
    return kQuarter[dir];
}
// Direction.from2DDataValue: "BY_2D_DATA[Mth.abs(data % BY_2D_DATA.length)]"
constexpr u32 of_quarter(i32 data) {
    constexpr u8 kFacing[4] = {3, 4, 2, 5};
    return kFacing[(data % 4 < 0 ? -(data % 4) : data % 4)];
}
// Direction.from3DDataValue: "BY_3D_DATA[Mth.abs(data % BY_3D_DATA.length)]"
constexpr u32 of_number(i32 data) { return static_cast<u32>(data % 6 < 0 ? -(data % 6) : data % 6); }

}  // namespace hanging

}  // namespace server
