// SPDX-License-Identifier: GPL-3.0-or-later
// What opens: fence gates, trapdoors and doors. Each is a state from how it is placed, opens at
// a click, by a redstone signal and by a burst of wind, and is heard doing so.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   FenceGateBlock (getStateForPlacement, updateShape, useWithoutItem, neighborChanged, onExplosionHit)
//   TrapDoorBlock (getStateForPlacement, useWithoutItem, toggle, neighborChanged, onExplosionHit)
//   DoorBlock (getStateForPlacement, getHinge, setPlacedBy, updateShape, canSurvive, useWithoutItem,
//   setOpen, neighborChanged, onExplosionHit), WeatheringCopperDoorBlock.randomTick
//
// A family has one layout of properties (props::gate, props::trapdoor, props::door). What a block
// sounds like and whether a hand or the wind opens it is its BlockSetType's - a gate's sounds its
// WoodType's - which the generator puts into BlockInfo::alt: there is no list of blocks here.
//
// A door is two blocks. The lower one is placed, the upper one follows (setPlacedBy); from then on
// each half is what the other is (updateShape: the neighbour's state with this half's `half`),
// which is how a click, a signal, wax, an axe and the weather on one half reach the other.
//
// What is NOT here:
//   * isPathfindable: it is a table of a state's (gen_mobs.py, path types).
#include "server/game.hpp"
#include "world/shapes.hpp"

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace block_flag = world::block_flag;
namespace props = proto::gen::props;
namespace st = world::state;
using namespace world::shapes;

namespace {

BlockPos step(BlockPos p, u32 dir) { return {p.x + world::kStepX[dir], p.y + world::kStepY[dir], p.z + world::kStepZ[dir]}; }
bool horizontal(u32 dir) { return dir >= world::kNorth; }
// `facing` is (north, south, west, east) in all three: Direction's own order.
u32 facing_of(BlockState s, const BlockInfo& info, u32 stride) { return world::kNorth + (s - info.first_state) / stride % 4; }
bool is_wall(BlockState s) { return (st::kConnect[s] & st::kConnectWall) != 0; }  // FenceGateBlock.isWall: #walls

// BlockState.isCollisionShapeFullBlock: the collision shape is the whole cube. Its boxes do not
// overlap, so they are the cube when none leaves it and together they fill it.
bool collision_full(BlockState s) {
    bool dynamic = false;
    double volume = 0.0;
    for (const world::Box& b : world::collision_boxes(s, dynamic)) {
        for (int a = 0; a < 3; ++a)
            if (b.min[a] < 0.0 || b.max[a] > 1.0) return false;
        volume += (b.max[0] - b.min[0]) * (b.max[1] - b.min[1]) * (b.max[2] - b.min[2]);
    }
    return volume > 1.0 - 1.0e-7;
}

bool door_lower(BlockState s, const BlockInfo& info) { return (s - info.first_state) / props::door::kHalfStride % 2 == 1; }

}  // namespace

// Block.getStateForPlacement of the three (kPlaceGate, kPlaceTrapdoor, kPlaceDoor).
BlockState Game::openable_for_placement(u32 pi, const sb::UseItemOn& u, const BlockInfo& block, u32 kind, BlockPos at,
                                        bool replacing_clicked) const {
    switch (kind) {
        case block_flag::kPlaceGate: {  // the way the player looks, low between walls, open under a signal
            const bool powered = has_neighbour_signal(at);
            const u32 facing = horizontal_direction(ents_.yaw[pi]);
            const bool z_axis = facing <= world::kSouth;
            const bool in_wall =
                z_axis ? is_wall(state_for_client(step(at, world::kWest))) || is_wall(state_for_client(step(at, world::kEast)))
                       : is_wall(state_for_client(step(at, world::kNorth))) || is_wall(state_for_client(step(at, world::kSouth)));
            return static_cast<BlockState>(block.first_state + (facing - world::kNorth) * props::gate::kFacingStride +
                                           (in_wall ? 0 : props::gate::kInWallStride) +
                                           (powered ? 0 : props::gate::kOpenStride + props::gate::kPoweredStride));
        }
        case block_flag::kPlaceTrapdoor: {
            u32 facing;
            bool top;
            if (!replacing_clicked && horizontal(u.direction)) {  // against a side: on it, in the half that was clicked
                facing = u.direction;
                top = (static_cast<double>(u.pos.y) + static_cast<double>(u.cursor_y)) - static_cast<double>(at.y) > 0.5;
            } else {  // on a floor or under a ceiling: hinged towards the player
                facing = world::opposite(horizontal_direction(ents_.yaw[pi]));
                top = u.direction != world::kUp;
            }
            const bool powered = has_neighbour_signal(at);
            const bool wet = world::holds_water_source(state_for_client(at));  // FluidState.is(Fluids.WATER)
            return static_cast<BlockState>(block.first_state + (facing - world::kNorth) * props::trapdoor::kFacingStride +
                                           (top ? 0 : props::trapdoor::kHalfStride) +
                                           (powered ? 0 : props::trapdoor::kOpenStride + props::trapdoor::kPoweredStride) +
                                           (wet ? 0 : props::trapdoor::kWaterloggedStride));
        }
        default: {  // kPlaceDoor: the lower half. (That the block above gives way was asked before: Game::place_block.)
            const BlockPos above{at.x, at.y + 1, at.z};
            const bool powered = has_neighbour_signal(at) || has_neighbour_signal(above);
            const u32 facing = horizontal_direction(ents_.yaw[pi]);
            // DoorBlock.getHinge: away from the door beside it, towards the side with more of a wall,
            // else on the side of the block that was clicked.
            const u32 left = kCounterClockwise[facing], right = world::opposite(left);
            const BlockState left_state = state_for_client(step(at, left)), right_state = state_for_client(step(at, right));
            const int balance =
                (collision_full(left_state) ? -1 : 0) + (collision_full(state_for_client(step(above, left))) ? -1 : 0) +
                (collision_full(right_state) ? 1 : 0) + (collision_full(state_for_client(step(above, right))) ? 1 : 0);
            const auto lower_door = [](BlockState s) {
                const BlockInfo& info = world::block_info_of(s);
                return info.kind == block_kind::kDoor && door_lower(s, info);
            };
            const bool door_left = lower_door(left_state), door_right = lower_door(right_state);
            bool hinge_right;
            if ((door_left && !door_right) || balance > 0) {
                hinge_right = true;
            } else if ((door_right && !door_left) || balance < 0) {
                hinge_right = false;
            } else {
                const int step_x = world::kStepX[facing], step_z = world::kStepZ[facing];
                const double click_x =
                    (static_cast<double>(u.pos.x) + static_cast<double>(u.cursor_x)) - static_cast<double>(at.x);
                const double click_z =
                    (static_cast<double>(u.pos.z) + static_cast<double>(u.cursor_z)) - static_cast<double>(at.z);
                hinge_right = (step_x < 0 && click_z < 0.5) || (step_x > 0 && click_z > 0.5) || (step_z < 0 && click_x > 0.5) ||
                              (step_z > 0 && click_x < 0.5);
            }
            return static_cast<BlockState>(block.first_state + (facing - world::kNorth) * props::door::kFacingStride +
                                           props::door::kHalfStride + (hinge_right ? props::door::kHingeStride : 0) +
                                           (powered ? 0 : props::door::kOpenStride + props::door::kPoweredStride));
        }
    }
}

// DoorBlock.setPlacedBy: the upper half, as the lower one is.
void Game::door_placed(BlockPos at, BlockState state) {
    set_block({at.x, at.y + 1, at.z}, static_cast<BlockState>(state - props::door::kHalfStride));
}

// BlockBehaviour.updateShape of a gate and a door. (A trapdoor's asks for the tick of its water and
// no more: Game::update_shape.)
BlockState Game::openable_update(BlockState state, const BlockInfo& info, BlockPos pos, u32 dir, BlockState neighbour) const {
    if (info.kind == block_kind::kGate) {
        // FenceGateBlock: low while a wall stands on one of the sides it joins.
        const u32 facing = facing_of(state, info, props::gate::kFacingStride);
        if (!horizontal(dir) || same_axis(dir, facing)) return state;
        return with_flag(state, info, props::gate::kInWallStride,
                         is_wall(neighbour) || is_wall(state_for_client(step(pos, world::opposite(dir)))));
    }
    // DoorBlock: what the other half is, with this one's `half` - or nothing, without the other half.
    const bool lower = door_lower(state, info);
    if (dir <= world::kUp && lower == (dir == world::kUp)) {
        const BlockInfo& other = world::block_info_of(neighbour);
        if (other.kind != block_kind::kDoor || door_lower(neighbour, other) == lower) return world::kAir;
        return static_cast<BlockState>(lower ? neighbour + props::door::kHalfStride : neighbour - props::door::kHalfStride);
    }
    return lower && dir == world::kDown && !can_survive(state, pos) ? world::kAir : state;
}

// DoorBlock.canSurvive: the lower half on a whole face, the upper half on its own block.
bool Game::door_can_survive(BlockState state, const BlockInfo& info, BlockPos pos) const {
    const BlockState below = state_for_client({pos.x, pos.y - 1, pos.z});
    return door_lower(state, info) ? face_sturdy_at({pos.x, pos.y - 1, pos.z}, world::kUp)
                                   : world::block_of(below) == world::block_of(state);
}

// WeatheringCopperDoorBlock.randomTick: the lower half weathers, and the upper one is what it is.
bool Game::door_may_weather(BlockState state) const { return door_lower(state, world::block_info_of(state)); }

// DoorBlock.playSound and its like: Level.playSound(player, pos, the type's sound, BLOCKS, 1, 0.9 .. 1) -
// to everyone but `but`, whose client made the sound when it predicted the click - and the game event that each of
// the three posts beside it.
void Game::open_sound(const BlockInfo& info, BlockPos pos, bool opening, u32 but) {
    const float pitch = random_float() * 0.1f + 0.9f;
    play_sound(info.alt[opening ? 0 : 1], cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f, pitch, but);
    game_event(opening ? events::kBlockOpen : events::kBlockClose, pos, but);
}

// DoorBlock.setOpen(sourceEntity, level, state, pos, shouldOpen): what a mob does to a door - "if (!state.is(this) ||
// state.getValue(OPEN) == shouldOpen) return" - and everybody hears it: the player whose client made the sound already is
// nobody here (Level.playSound leaves out who is a player). `row`: the entity the game event is of.
void Game::set_door_open(u32 row, BlockPos pos, bool open) {
    const BlockState state = state_for_client(pos);
    const BlockInfo& info = world::block_info_of(state);
    if (info.kind != block_kind::kDoor || flag(state, info, props::door::kOpenStride) == open) return;
    const u32 slot = row == kNone ? kNone : ents_.slot[row];
    set_block(pos, with_flag(state, info, props::door::kOpenStride, open), kUpdateClients);  // (10)
    const float pitch = random_float() * 0.1f + 0.9f;
    play_sound(info.alt[open ? 0 : 1], cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f, pitch);
    game_event(open ? events::kBlockOpen : events::kBlockClose, pos, slot == kNone ? kNone : ents_.by_slot(slot));
}

// BlockBehaviour.useWithoutItem of the three: the main hand's click opens and shuts.
Game::Used Game::use_openable(u32 pi, BlockPos pos, BlockState state, u32 hand) {
    const BlockInfo& info = world::block_info_of(state);
    if (hand != cb::SwingAnimation::kMainHand) return Used::kPass;
    if (!(info.alt[2] & gen::kOpensByHand)) return Used::kPass;  // BlockSetType.canOpenByHand: not what is of iron
    switch (info.kind) {
        case block_kind::kGate: {
            // FenceGateBlock: it opens away from who opens it.
            BlockState now = state;
            const bool open = flag(state, info, props::gate::kOpenStride);
            if (!open) {
                const u32 looks = horizontal_direction(ents_.yaw[pi]);
                if (facing_of(state, info, props::gate::kFacingStride) == world::opposite(looks))
                    now = static_cast<BlockState>(now + (static_cast<i32>(looks) - static_cast<i32>(world::opposite(looks))) *
                                                            static_cast<i32>(props::gate::kFacingStride));
            }
            now = with_flag(now, info, props::gate::kOpenStride, !open);
            set_block(pos, now, kUpdateClients);  // (10: UPDATE_CLIENTS | UPDATE_IMMEDIATE)
            open_sound(info, pos, !open, pi);
            return Used::kSuccess;
        }
        case block_kind::kTrapdoor: toggle_trapdoor(state, pos, pi); return Used::kSuccess;
        default: {  // DoorBlock
            const bool open = flag(state, info, props::door::kOpenStride);
            set_block(pos, with_flag(state, info, props::door::kOpenStride, !open), kUpdateClients);
            open_sound(info, pos, !open, pi);
            return Used::kSuccess;
        }
    }
}

// TrapDoorBlock.toggle
void Game::toggle_trapdoor(BlockState state, BlockPos pos, u32 but) {
    const BlockInfo& info = world::block_info_of(state);
    const bool open = flag(state, info, props::trapdoor::kOpenStride);
    set_block(pos, with_flag(state, info, props::trapdoor::kOpenStride, !open), kUpdateClients);
    if (flag(state, info, props::trapdoor::kWaterloggedStride))
        schedule_fluid_tick(pos, world::fluid::kWater, fluid_rules(world::fluid::kWaterFamily).tick_delay);
    open_sound(info, pos, !open, but);
}

// BlockBehaviour.neighborChanged of the three: open while a signal arrives, shut when it goes.
// `source_block`: the block that was where the change is, which a door asks about.
void Game::openable_neighbor_changed(BlockState state, BlockPos pos, u32 source_block) {
    const BlockInfo& info = world::block_info_of(state);
    switch (info.kind) {
        case block_kind::kGate: {
            const bool signal = has_neighbour_signal(pos);
            if (flag(state, info, props::gate::kPoweredStride) == signal) break;
            const bool open = flag(state, info, props::gate::kOpenStride);
            set_block(
                pos,
                with_flag(with_flag(state, info, props::gate::kPoweredStride, signal), info, props::gate::kOpenStride, signal),
                kUpdateClients);
            if (open != signal) open_sound(info, pos, signal, kNone);
            break;
        }
        case block_kind::kTrapdoor: {
            const bool signal = has_neighbour_signal(pos);
            if (flag(state, info, props::trapdoor::kPoweredStride) == signal) break;
            BlockState now = state;
            if (flag(state, info, props::trapdoor::kOpenStride) != signal) {
                now = with_flag(now, info, props::trapdoor::kOpenStride, signal);
                open_sound(info, pos, signal, kNone);
            }
            set_block(pos, with_flag(now, info, props::trapdoor::kPoweredStride, signal), kUpdateClients);
            if (flag(state, info, props::trapdoor::kWaterloggedStride))
                schedule_fluid_tick(pos, world::fluid::kWater, fluid_rules(world::fluid::kWaterFamily).tick_delay);
            break;
        }
        default: {  // DoorBlock: a signal at either half - and not for a change of its own block (the other half)
            const bool lower = door_lower(state, info);
            const bool signal = has_neighbour_signal(pos) || has_neighbour_signal({pos.x, pos.y + (lower ? 1 : -1), pos.z});
            if (source_block == world::block_of(state) || signal == flag(state, info, props::door::kPoweredStride)) break;
            if (signal != flag(state, info, props::door::kOpenStride)) open_sound(info, pos, signal, kNone);
            set_block(
                pos,
                with_flag(with_flag(state, info, props::door::kPoweredStride, signal), info, props::door::kOpenStride, signal),
                kUpdateClients);
            break;
        }
    }
}

// BlockBehaviour.onExplosionHit of an explosion that triggers blocks (Explosion.canTriggerBlocks: a
// burst of wind): what the wind opens, and no signal holds, opens or shuts. Every other block
// answers such an explosion with nothing.
void Game::explosion_hit(BlockState state, BlockPos pos) {
    const BlockInfo& info = world::block_info_of(state);
    switch (info.kind) {
        case block_kind::kGate: {  // (FenceGateBlock asks its type nothing)
            if (flag(state, info, props::gate::kPoweredStride)) break;
            const bool open = flag(state, info, props::gate::kOpenStride);
            set_block(pos, with_flag(state, info, props::gate::kOpenStride, !open));
            open_sound(info, pos, !open, kNone);
            break;
        }
        case block_kind::kTrapdoor:
            if ((info.alt[2] & gen::kOpensByWind) && !flag(state, info, props::trapdoor::kPoweredStride))
                toggle_trapdoor(state, pos, kNone);
            break;
        case block_kind::kDoor: {  // by its lower half (DoorBlock.setOpen)
            if (!door_lower(state, info) || !(info.alt[2] & gen::kOpensByWind) || flag(state, info, props::door::kPoweredStride))
                break;
            const bool open = flag(state, info, props::door::kOpenStride);
            set_block(pos, with_flag(state, info, props::door::kOpenStride, !open), kUpdateClients);
            open_sound(info, pos, !open, kNone);
            break;
        }
        case block_kind::kCandle:
        case block_kind::kCandleCake: candle_blown(state, pos); break;  // AbstractCandleBlock.onExplosionHit
        case block_kind::kBell: ring_bell(pos, kNone); break;           // BellBlock.onExplosionHit (server/blocks/bells.cpp)
        case block_kind::kBeehive: anger_bees_near(pos); break;         // BeehiveBlock.onExplosionHit (server/blocks/hives.cpp)
        default: redstone_explosion_hit(state, info, pos); break;       // server/redstone/switches.cpp
    }
}

}  // namespace server
