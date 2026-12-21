// SPDX-License-Identifier: GPL-3.0-or-later
// How the blocks of redstone keep what they are in their states: the properties of each class, read
// and written by arithmetic on the state id (the layouts are props::* - the generator stops when a
// version lays one out another way). For the game's own files that port them (server/redstone/wire.cpp,
// diodes.cpp, switches.cpp...): nothing here reads the world.
#pragma once

#include "server/game.hpp"

namespace server::redstone {

using world::BlockInfo;
using world::BlockState;
namespace props = proto::gen::props;
namespace block_kind = proto::gen::block_kind;

inline proto::BlockPos step(proto::BlockPos p, u32 dir) {
    return {p.x + world::kStepX[dir], p.y + world::kStepY[dir], p.z + world::kStepZ[dir]};
}
inline constexpr u8 kHorizontal[4] = {world::kNorth, world::kEast, world::kSouth, world::kWest};  // Direction.Plane.HORIZONTAL
// Direction.getClockWise / getCounterClockWise, of the four that have one.
constexpr u32 clockwise(u32 dir) {
    return dir == world::kNorth   ? world::kEast
           : dir == world::kEast  ? world::kSouth
           : dir == world::kSouth ? world::kWest
                                  : world::kNorth;
}
constexpr u32 counter_clockwise(u32 dir) { return world::opposite(clockwise(dir)); }
// A `facing` of six in the order north, east, south, west, up, down (DirectionalBlock.FACING: an observer, a
// piston, a dispenser), as a Direction and back.
inline constexpr u8 kFacingOfSix[6] = {world::kNorth, world::kEast, world::kSouth, world::kWest, world::kUp, world::kDown};
inline constexpr u8 kSixOfFacing[6] = {5, 4, 0, 2, 3, 1};

// ---- dust: east, north, power, south, west (props::redstone_wire)
namespace wire = props::redstone_wire;
inline constexpr u32 kWireStates = 3 * 3 * 16 * 3 * 3;
constexpr bool is_wire(BlockState s) { return static_cast<u32>(s - wire::kFirst) < kWireStates; }
constexpr u32 wire_power(BlockState s) { return (s - wire::kFirst) / wire::kPowerStride % 16; }
// RedstoneWireBlock.crossState: an arm to every side (the values of a side are up, side, none), no power.
inline constexpr BlockState kWireCross =
    static_cast<BlockState>(wire::kFirst + wire::kNorthStride + wire::kEastStride + wire::kSouthStride + wire::kWestStride);

// The order a java.util.HashSet<BlockPos> holding `pos` and its six neighbours (put in in that order: the
// position, then Direction.values()) is walked in - the order dust tells them in when its power changes
// (DefaultRedstoneWireEvaluator.updatePowerStrength). HashMap.hash of Vec3i.hashCode - (y + z * 31) * 31 + x,
// the upper half folded into the lower - picks one of sixteen buckets (a new HashSet has sixteen, and seven
// entries do not make it grow), the buckets are walked from the first, and what shares one comes out in the
// order it went in.
inline void wire_update_order(proto::BlockPos pos, proto::BlockPos out[7]) {
    proto::BlockPos in[7];
    u32 bucket[7];
    in[0] = pos;
    for (u32 dir = 0; dir < 6; ++dir) in[dir + 1] = step(pos, dir);
    for (u32 i = 0; i < 7; ++i) {
        const u32 h = (static_cast<u32>(in[i].y) + static_cast<u32>(in[i].z) * 31u) * 31u + static_cast<u32>(in[i].x);
        bucket[i] = (h ^ (h >> 16)) & 15;  // (java_hash_bucket, below)
    }
    u32 n = 0;
    for (u32 b = 0; b < 16 && n < 7; ++b)
        for (u32 i = 0; i < 7; ++i)
            if (bucket[i] == b) out[n++] = in[i];
}

// ---- the torch: lit (true, false); on a wall: facing (north, south, west, east), lit.
inline bool torch_lit(BlockState s, const BlockInfo& info) { return (s - info.first_state) % 2 == 0; }
inline u32 wall_torch_facing(BlockState s, const BlockInfo& info) {
    return world::kNorth + (s - info.first_state) / props::redstone_wall_torch::kFacingStride;
}
inline BlockState torch_with_lit(BlockState s, const BlockInfo& info, bool lit) {
    return static_cast<BlockState>(s - (s - info.first_state) % 2 + (lit ? 0 : 1));
}

// ---- a diode: `facing` (north, south, west, east) four states apart and `powered` (true, false) the
// last property, of the repeater and of the comparator alike.
namespace rep = props::repeater;
static_assert(rep::kFacingStride == 4 && rep::kPoweredStride == 1);
inline u32 diode_facing(BlockState s, const BlockInfo& info) { return world::kNorth + (s - info.first_state) / 4 % 4; }
inline bool diode_powered(BlockState s, const BlockInfo& info) { return (s - info.first_state) % 2 == 0; }
inline BlockState diode_with_powered(BlockState s, const BlockInfo& info, bool powered) {
    return static_cast<BlockState>(s - (s - info.first_state) % 2 + (powered ? 0 : 1));
}
// DiodeBlock.getDelay: a repeater's is twice its `delay` (1 to 4), a comparator's two.
inline i32 diode_delay(BlockState s, const BlockInfo& info) {
    return info.kind == block_kind::kRepeater ? static_cast<i32>((s - info.first_state) / rep::kDelayStride + 1) * 2 : 2;
}
inline BlockState repeater_with_locked(BlockState s, bool locked) {
    const i32 has = static_cast<i32>((s - rep::kFirst) / rep::kLockedStride % 2);
    return static_cast<BlockState>(s + ((locked ? 0 : 1) - has) * static_cast<i32>(rep::kLockedStride));
}

// ---- the observer: facing (north, east, south, west, up, down), powered (true, false).
namespace obs = props::observer;
inline u32 observer_facing(BlockState s) { return kFacingOfSix[(s - obs::kFirst) / obs::kFacingStride]; }
inline bool observer_powered(BlockState s) { return (s - obs::kFirst) % 2 == 0; }
inline BlockState observer_with_powered(BlockState s, bool powered) {
    return static_cast<BlockState>(s - (s - obs::kFirst) % 2 + (powered ? 0 : 1));
}

// ---- a lever, a button (FaceAttachedHorizontalDirectionalBlock): face (floor, wall, ceiling), facing (north,
// south, west, east), powered (true, false) - one layout for both (props::button, props::lever).
namespace button = props::button;
static_assert(props::lever::kFaceStride == button::kFaceStride && props::lever::kFacingStride == button::kFacingStride &&
              props::lever::kPoweredStride == 1 && button::kPoweredStride == 1);
inline constexpr u32 kFaceFloor = 0, kFaceWall = 1, kFaceCeiling = 2;
inline u32 attach_face(BlockState s, const BlockInfo& info) { return (s - info.first_state) / button::kFaceStride; }
inline u32 attach_facing(BlockState s, const BlockInfo& info) {
    return world::kNorth + (s - info.first_state) / button::kFacingStride % 4;
}
// FaceAttachedHorizontalDirectionalBlock.getConnectedDirection: the way it sticks out of what it is on.
inline u32 attached_direction(BlockState s, const BlockInfo& info) {
    const u32 face = attach_face(s, info);
    return face == kFaceCeiling ? u32{world::kDown} : face == kFaceFloor ? u32{world::kUp} : attach_facing(s, info);
}
inline bool switch_powered(BlockState s, const BlockInfo& info) { return (s - info.first_state) % 2 == 0; }
inline BlockState face_attached_state(const BlockInfo& info, u32 face, u32 facing, bool powered) {
    return static_cast<BlockState>(info.first_state + face * button::kFaceStride +
                                   (facing - world::kNorth) * button::kFacingStride + (powered ? 0 : 1));
}

// ---- the comparator: facing (north, south, west, east), mode (compare, subtract), powered - a diode's layout.
namespace cmp = props::comparator;
static_assert(cmp::kFacingStride == 4 && cmp::kPoweredStride == 1);
inline bool comparator_subtracts(BlockState s) { return (s - cmp::kFirst) / cmp::kModeStride % 2 == 1; }

// ---- pressure plates: powered (true, false); the weighted ones: power (0 to 15).
inline u32 plate_signal(BlockState s, const BlockInfo& info) {
    return info.kind == block_kind::kWeightedPlate ? s - info.first_state : (s == info.first_state ? 15u : 0u);
}
inline BlockState plate_with_signal(const BlockInfo& info, u32 signal) {
    return static_cast<BlockState>(info.kind == block_kind::kWeightedPlate ? info.first_state + signal
                                                                           : info.first_state + (signal > 0 ? 0 : 1));
}

// ---- string: attached, disarmed, east, north, powered, south, west (true, false each); its hook: attached,
// facing (north, south, west, east), powered.
namespace trip = props::tripwire;
namespace hook = props::tripwire_hook;
inline constexpr u32 kTripwireStates = 128, kHookStates = 16;
constexpr bool is_tripwire(BlockState s) { return static_cast<u32>(s - trip::kFirst) < kTripwireStates; }
constexpr bool is_hook(BlockState s) { return static_cast<u32>(s - hook::kFirst) < kHookStates; }
constexpr bool trip_flag(BlockState s, u32 stride) { return (s - trip::kFirst) / stride % 2 == 0; }
constexpr BlockState trip_with(BlockState s, u32 stride, bool on) {
    return static_cast<BlockState>(s + (static_cast<i32>(on ? 0 : 1) - static_cast<i32>((s - trip::kFirst) / stride % 2)) *
                                           static_cast<i32>(stride));
}
constexpr u32 trip_side_stride(u32 dir) {
    return dir == world::kNorth   ? trip::kNorthStride
           : dir == world::kEast  ? trip::kEastStride
           : dir == world::kSouth ? trip::kSouthStride
                                  : trip::kWestStride;
}
constexpr u32 hook_facing(BlockState s) { return world::kNorth + (s - hook::kFirst) / hook::kFacingStride % 4; }
constexpr bool hook_attached(BlockState s) { return (s - hook::kFirst) / hook::kAttachedStride == 0; }
constexpr bool hook_powered(BlockState s) { return (s - hook::kFirst) % 2 == 0; }
constexpr BlockState hook_state(u32 facing, bool attached, bool powered) {
    return static_cast<BlockState>(hook::kFirst + (attached ? 0 : 1) * hook::kAttachedStride +
                                   (facing - world::kNorth) * hook::kFacingStride + (powered ? 0 : 1));
}

// ---- the note block: instrument (NoteBlockInstrument's order), note (0 to 24), powered.
namespace note = props::note_block;
inline constexpr u32 kNoteBaseInstruments = 20;  // the first twenty are played by the block under it, and have a pitch
constexpr u32 note_instrument(BlockState s) { return (s - note::kFirst) / note::kInstrumentStride; }
constexpr u32 note_of(BlockState s) { return (s - note::kFirst) / note::kNoteStride % 25; }
constexpr BlockState note_with_instrument(BlockState s, u32 instrument) {
    return static_cast<BlockState>(s + (static_cast<i32>(instrument) - static_cast<i32>(note_instrument(s))) *
                                           static_cast<i32>(note::kInstrumentStride));
}

// ---- the copper bulb: lit, powered; the lightning rod: facing (of six), powered, waterlogged.
namespace bulb = props::copper_bulb;
namespace rod = props::lightning_rod;

// ---- pistons. The base: extended (true, false), facing (of six); its head: facing, short (true, false), type
// (normal, sticky); a block on its way: facing, type.
namespace pist = props::piston;
namespace phead = props::piston_head;
namespace pmove = props::moving_piston;
inline u32 piston_facing(BlockState s, const BlockInfo& info) {
    return kFacingOfSix[(s - info.first_state) % pist::kExtendedStride];
}
inline bool piston_extended(BlockState s, const BlockInfo& info) { return (s - info.first_state) / pist::kExtendedStride == 0; }
inline BlockState piston_with_extended(BlockState s, const BlockInfo& info, bool extended) {
    return static_cast<BlockState>(info.first_state + (extended ? 0 : 1) * pist::kExtendedStride +
                                   (s - info.first_state) % pist::kExtendedStride);
}
// defaultBlockState().setValue(FACING, facing): not extended.
inline BlockState piston_with_facing(const BlockInfo& info, u32 facing) {
    return static_cast<BlockState>(info.first_state + pist::kExtendedStride + kSixOfFacing[facing]);
}
constexpr u32 head_facing(BlockState s) { return kFacingOfSix[(s - phead::kFirst) / phead::kFacingStride]; }
constexpr bool head_sticky(BlockState s) { return (s - phead::kFirst) % 2 == 1; }
constexpr BlockState piston_head_state(u32 facing, bool is_short, bool sticky) {
    return static_cast<BlockState>(phead::kFirst + kSixOfFacing[facing] * phead::kFacingStride +
                                   (is_short ? 0 : 1) * phead::kShortStride + (sticky ? 1 : 0));
}
constexpr u32 moving_facing(BlockState s) { return kFacingOfSix[(s - pmove::kFirst) / pmove::kFacingStride]; }
constexpr BlockState moving_state(u32 facing, bool sticky) {
    return static_cast<BlockState>(pmove::kFirst + kSixOfFacing[facing] * pmove::kFacingStride + (sticky ? 1 : 0));
}

// ---- the hopper: enabled (true, false), facing (down, north, south, west, east); a dispenser, a dropper: facing
// (of six), triggered (true, false).
namespace hop = props::hopper;
namespace disp = props::dispenser;
constexpr bool hopper_enabled(BlockState s) { return (s - hop::kFirst) / hop::kEnabledStride == 0; }
constexpr u32 hopper_facing(BlockState s) {
    const u32 f = (s - hop::kFirst) % hop::kEnabledStride;
    return f == 0 ? u32{world::kDown} : world::kNorth + f - 1;
}

// HashMap.hash of a BlockPos, in a table of sixteen: where a java.util.HashMap or HashSet of few positions keeps it.
inline u32 java_hash_bucket(proto::BlockPos p) {
    const u32 h = (static_cast<u32>(p.y) + static_cast<u32>(p.z) * 31u) * 31u + static_cast<u32>(p.x);
    return (h ^ (h >> 16)) & 15;
}

}  // namespace server::redstone
