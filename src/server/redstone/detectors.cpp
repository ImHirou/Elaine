// SPDX-License-Identifier: GPL-3.0-or-later
// What gives a signal because of what is on it, in it or beside it: pressure plates, string and
// its hooks, the target, the copper bulb, the lightning rod, the note block. Ports of (26.3):
//   BasePressurePlateBlock (canSurvive, updateShape, tick, entityInside, checkPressed, updateNeighbours,
//   affectNeighborsAfterRemoval, getEntityCount), PressurePlateBlock / WeightedPressurePlateBlock
//   (getSignalStrength, getPressedTime)
//   TripWireBlock (getStateForPlacement, updateShape, onPlace, affectNeighborsAfterRemoval,
//   playerWillDestroy, updateSource, entityInside, tick, checkPressed, shouldConnectTo),
//   TripWireHookBlock (canSurvive, updateShape, getStateForPlacement, setPlacedBy, calculateState, tick,
//   emitState, notifyNeighbors, onRemoved)
//   TargetBlock (tick, onPlace), CopperBulbBlock (onPlace, neighborChanged, checkAndFlip),
//   LightningRodBlock (getStateForPlacement, tick, onPlace, affectNeighborsAfterRemoval, updateNeighbours)
//   NoteBlock (setInstrument, getStateForPlacement, updateShape, neighborChanged, playNote, useItemOn,
//   useWithoutItem, attack, triggerEvent)
//
// "What is on it" is asked of the entities: a block that is told what is in it hears it from
// physics (phys::Body::told: the cells an entity's box passed through), and looks for itself
// with a box when its tick comes (Game::count_entities).
//
// A rod is set off by a bolt (server/lightning.cpp: LightningRodBlock.onLightningStrike), a target by what flies
// (server/entities/projectiles.cpp, Game::shot_hits_block).
//
// What is NOT here:
//   * an entity that crosses string within one tick is seen only where its tick ends (vanilla clips
//     its path against the string's shape); the note's particle (the client's, by the block event).
#include <cmath>
#include <cstring>

#include "phys/mth.hpp"
#include "server/game.hpp"
#include "server/redstone/redstone.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using namespace redstone;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace props = proto::gen::props;
namespace st = world::state;

namespace {

constexpr i32 kTripwireRecheck = 10;  // TripWireBlock / TripWireHookBlock.RECHECK_PERIOD
constexpr i32 kWireDistMax = 42;      // TripWireHookBlock.WIRE_DIST_MAX
constexpr i32 kRodActivationTicks = 8;

bool sturdy_top_or_center(BlockState below) {  // Block.canSupportRigidBlock || canSupportCenter(level, below, UP)
    return (st::kRedstone[below] & st::kRigidTop) || world::face_sturdy_center(below, world::kUp);
}

// TripWireBlock.shouldConnectTo: a hook that faces this way, or more string.
bool string_joins(BlockState there, u32 dir) {
    if (is_hook(there)) return hook_facing(there) == world::opposite(dir);
    return is_tripwire(there);
}

}  // namespace

// ---------------------------------------------------------------------------- who is there

// Entity.isIgnoringBlockTriggers, of the classes that say so. (A marker armor stand is not made.)
static bool ignores_block_triggers(u32 type) {
    switch (type) {
        case entity_type::kBat:
        case entity_type::kBlockDisplay:
        case entity_type::kItemDisplay:
        case entity_type::kTextDisplay:
        case entity_type::kInteraction:
        case entity_type::kMarker:
        case entity_type::kOminousItemSpawner: return true;
        default: return false;
    }
}

// Level.getEntitiesOfClass(Entity / LivingEntity, box, NO_SPECTATORS and not isIgnoringBlockTriggers): how many.
u32 Game::count_entities(const world::Aabb& box, bool living_only) {
    u32 count = 0;
    const u32 np = static_cast<u32>(players_.size());
    const auto there = [&](u32 row) { return world::intersects(box_of(row), box) && in_search(row, box); };
    for (u32 pi = 0; pi < np; ++pi) count += !players_[pi].spectator() && there(pi);
    if (push_grid_.size() > np) {
        const double wide = static_cast<double>(push_half_width_);
        push_grid_.for_each(push_cell_of(box.min[0] - wide), push_cell_of(box.min[2] - wide), push_cell_of(box.max[0] + wide),
                            push_cell_of(box.max[2] + wide), [&](u32 slot) {
                                const u32 row = ents_.by_slot(slot);
                                if (row < np || ents_.type[row] == entity_type::kBat) return;
                                if (living_only && !living(row)) return;  // (a boat, a cart)
                                count += there(row);
                            });
    }
    // ...and of what nothing moves here (still_grid_): a cushion that lies on it, a frame on the floor under it, a boat.
    if (still_grid_.size() != 0) {
        const double wide = static_cast<double>(still_half_width_);
        still_grid_.for_each(push_cell_of(box.min[0] - wide), push_cell_of(box.min[2] - wide), push_cell_of(box.max[0] + wide),
                             push_cell_of(box.max[2] + wide), [&](u32 slot) {
                                 const u32 row = ents_.by_slot(slot), type = ents_.type[row];
                                 if (ignores_block_triggers(type) || (living_only && !entity_type::kInfo[type].living)) return;
                                 count += there(row);
                             });
    }
    if (living_only) return count;
    const auto in_grid = [&](const ItemGrid& grid, u32 type) {
        const double half = static_cast<double>(entity_type::kInfo[type].width / 2.0f);
        grid.for_each(item_cell_of(box.min[0] - half), item_cell_of(box.min[2] - half), item_cell_of(box.max[0] + half),
                      item_cell_of(box.max[2] + half), [&](u32 slot) { count += there(ents_.by_slot(slot)); });
    };
    in_grid(item_grid_, entity_type::kItem);
    if (orb_count_ != 0) in_grid(orb_grid_, entity_type::kExperienceOrb);
    for (const u32 slot : tnt_) count += there(ents_.by_slot(slot));
    for (const u32 slot : falling_slots_) count += there(ents_.by_slot(slot));
    for (const u32 slot : shot_slots_) count += there(ents_.by_slot(slot));  // an arrow in it
    for (const Cloud& c : clouds_) count += there(ents_.by_slot(c.slot));
    return count;
}

// What physics said of the entity in `slot` this tick: the blocks that are told it was in them.
void Game::entities_told(u32 slot) {
    phys::Body& body = movers_[slot].body;
    const u32 n = body.told;
    body.told = 0;
    i32 at[phys::Body::kMaxTold][3];
    std::memcpy(at, body.told_at, sizeof at);
    for (u32 i = 0; i < n; ++i) {
        const u32 row = ents_.by_slot(slot);  // (anew each time: what a block does about it may move rows)
        if (row == kNone) return;
        entity_inside(row, {at[i][0], at[i][1], at[i][2]});
    }
}

// BlockBehaviour.triggerEvent, for the classes that have one of their own.
bool Game::trigger_event(BlockState state, BlockPos pos, u8 b0, u8 b1) {
    switch (world::block_info_of(state).kind) {
        case block_kind::kNoteBlock: return note_block_event(state, pos);
        case block_kind::kPiston: return piston_trigger_event(state, pos, b0, b1);
        case block_kind::kShulkerBox:
            return shulker_trigger_event(pos, b0, b1);  // server/blocks/shulker_boxes.cpp
        // DecoratedPotBlockEntity.triggerEvent: EVENT_POT_WOBBLES with one of the two WobbleStyles - the client's to show.
        case block_kind::kDecoratedPot: return b0 == 1 && b1 < 2;
        case block_kind::kPotentSulfur: return true;  // PotentSulfurBlock.triggerEvent: the eruption's first tick, the client's
        case block_kind::kBell:                 // BellBlockEntity.triggerEvent: a ring, which its clients show, and who hears it
            return b0 == 1 && bell_rings(pos);  // server/blocks/bells.cpp
        case block_kind::kSpawner: return b0 == 1;  // BaseSpawner.onEventTriggered: its clients wait the least again
        case block_kind::kEndGateway: return gateway_trigger_event(pos, b0);  // server/blocks/portal_blocks.cpp
        default: return false;
    }
}

// BlockBehaviour.entityInside, of the blocks that are told (gen_physics: kInsideTold): the entity in `row`
// had its box in the cell at `pos` this tick.
void Game::entity_inside(u32 row, BlockPos pos) {
    const BlockState state = world_.block(pos.x, pos.y, pos.z);
    const BlockInfo& info = world::block_info_of(state);
    switch (info.kind) {
        case block_kind::kPlate:
        case block_kind::kWeightedPlate:  // BasePressurePlateBlock.entityInside: one that is up looks who is on it
            if (plate_signal(state, info) == 0) plate_check_pressed(pos, state, info, 0, row);
            break;
        case block_kind::kTripwire: {  // TripWireBlock.entityInside: by its own shape, and not while it waits to look again
            if (trip_flag(state, trip::kPoweredStride) || has_scheduled_tick(pos, state)) break;
            if (row < players_.size() ? players_[row].spectator() : ents_.type[row] == entity_type::kBat) break;
            if (world::intersects(box_of(row), tripwire_box(state, pos))) tripwire_set_pressed(pos, true);
            break;
        }
        case block_kind::kHopper: hopper_entity_inside(row, pos); break;
        case block_kind::kBigDripleaf: dripleaf_entity_inside(row, state, pos); break;  // server/blocks/dripleaf.cpp
        case block_kind::kCampfire: campfire_entity_inside(row, state, info); break;    // server/blocks/campfires.cpp
        case block_kind::kEyeblossom: eyeblossom_entity_inside(row, info); break;       // server/blocks/dripleaf.cpp
        case block_kind::kNetherPortal:
        case block_kind::kEndPortal:
        case block_kind::kEndGateway: portal_entity_inside(row, info, pos); break;  // server/blocks/portal_blocks.cpp
        case block_kind::kButton:  // ButtonBlock.entityInside: a wooden one that is out looks for an arrow in it
            if ((info.alt[2] & 0x100) && (state - info.first_state) % 2 != 0) button_check_pressed(state, info, pos);
            break;
        case block_kind::kDetectorRail: detector_rail_entity_inside(row, state, info, pos); break;  // server/redstone/rails.cpp
        case block_kind::kLilyPad:  // LilyPadBlock.entityInside: "if (entity instanceof AbstractBoat) level.destroyBlock(pos,
                                    // true, entity)"
            if (entity::is_boat(ents_.type[row])) break_block(pos, true, kUpdateLimit, row);
            break;
        default: break;
    }
}

// ---------------------------------------------------------------------------- pressure plates

// PressurePlateBlock / WeightedPressurePlateBlock.getSignalStrength: who stands in TOUCH_AABB (a column of 14
// sixteenths, four high) - of a plate of stone what lives alone; of the weighted ones how many, against their weight.
u32 Game::plate_signal_strength(BlockPos pos, const BlockInfo& info) {
    const world::Aabb touch{{pos.x + 0.0625, static_cast<double>(pos.y), pos.z + 0.0625},
                            {pos.x + 0.9375, pos.y + 0.25, pos.z + 0.9375}};
    if (info.kind == block_kind::kPlate) return count_entities(touch, info.alt[2] == 1) > 0 ? 15 : 0;
    const i32 max_weight = info.alt[2];
    const i32 count = std::min(static_cast<i32>(count_entities(touch, false)), max_weight);
    if (count <= 0) return 0;
    const float percent = static_cast<float>(std::min(max_weight, count)) / static_cast<float>(max_weight);
    return static_cast<u32>(std::ceil(percent * 15.0f));  // Mth.ceil
}

// BasePressurePlateBlock.checkPressed
void Game::plate_check_pressed(BlockPos pos, BlockState state, const BlockInfo& info, u32 old_signal, u32 by) {
    const u32 signal = plate_signal_strength(pos, info);
    const bool was = old_signal > 0, is = signal > 0;
    if (old_signal != signal) {
        set_block(pos, plate_with_signal(info, signal), kUpdateClients);
        const u32 block = world::block_of(state);  // updateNeighbours
        update_neighbors_at(pos, block);
        update_neighbors_at({pos.x, pos.y - 1, pos.z}, block);
    }
    if (is != was) play_sound(info.alt[is ? 0 : 1], cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f, 1.0f);
    if (is != was) game_event(is ? events::kBlockActivate : events::kBlockDeactivate, pos, by);
    if (is) schedule_tick(pos, state, info.kind == block_kind::kWeightedPlate ? 10 : 20);  // getPressedTime
}

// ---------------------------------------------------------------------------- string and its hooks

// BlockState.getShape of string, moved to where it is: a slab an eighth of a block deep off the ground for one that
// is attached (SHAPE_ATTACHED), the lower half of the block for one that is not.
world::Aabb Game::tripwire_box(BlockState state, BlockPos pos) {
    const bool attached = trip_flag(state, trip::kAttachedStride);
    return {{static_cast<double>(pos.x), pos.y + (attached ? 0.0625 : 0.0), static_cast<double>(pos.z)},
            {pos.x + 1.0, pos.y + (attached ? 0.15625 : 0.5), pos.z + 1.0}};
}

// TripWireBlock.updateSource: the hook at the end of the line, south and then west of this piece - the two ways
// a hook is looked for; a hook north or east of it looks along the line itself - works out what it is now.
void Game::tripwire_update_source(BlockPos pos, BlockState state) {
    for (const u32 dir : {static_cast<u32>(world::kSouth), static_cast<u32>(world::kWest)}) {
        for (i32 i = 1; i < kWireDistMax; ++i) {
            const BlockPos at{pos.x + world::kStepX[dir] * i, pos.y, pos.z + world::kStepZ[dir] * i};
            const BlockState there = world_.block(at.x, at.y, at.z);
            if (is_hook(there)) {
                if (hook_facing(there) == world::opposite(dir)) hook_calculate_state(at, there, false, true, i, state, true);
                break;
            }
            if (!is_tripwire(there)) break;
        }
    }
}

// TripWireBlock.checkPressed, once it is known whether something is in it.
void Game::tripwire_set_pressed(BlockPos pos, bool pressed) {
    BlockState state = world_.block(pos.x, pos.y, pos.z);
    const bool was = trip_flag(state, trip::kPoweredStride);
    if (pressed != was) {
        state = trip_with(state, trip::kPoweredStride, pressed);
        set_block(pos, state);
        tripwire_update_source(pos, state);
    }
    if (pressed)
        schedule_tick(pos, state, kTripwireRecheck);
    else if (was)
        schedule_tick(pos, state, 1);
}

// TripWireHookBlock.calculateState: a hook looks along its line - string, armed, and a hook that faces it at
// the end - and it and that hook are attached, and powered while a piece of the string is; the string between
// them is attached with them. `wire_source`: the piece that asks, with the state it is about to be.
void Game::hook_calculate_state(BlockPos pos, BlockState state, bool being_destroyed, bool can_update, i32 wire_source,
                                BlockState wire_source_state, bool has_source_state) {
    const u32 direction = hook_facing(state);
    const bool was_attached = hook_attached(state), was_powered = hook_powered(state);
    const u32 block = world::block_of(state);
    bool attached = !being_destroyed, powered = false;
    i32 receiver = 0;
    BlockState wires[kWireDistMax];
    bool has_wire[kWireDistMax] = {};
    const auto along = [&](i32 i) {
        return BlockPos{pos.x + world::kStepX[direction] * i, pos.y, pos.z + world::kStepZ[direction] * i};
    };
    for (i32 i = 1; i < kWireDistMax; ++i) {
        const BlockPos at = along(i);
        BlockState wire = world_.block(at.x, at.y, at.z);
        if (is_hook(wire)) {
            if (hook_facing(wire) == world::opposite(direction)) receiver = i;
            break;
        }
        if (is_tripwire(wire) || i == wire_source) {
            if (i == wire_source && has_source_state) wire = wire_source_state;
            // (The piece that asks is string, whatever stands there by now: its own state is passed along.)
            const bool armed = !trip_flag(wire, trip::kDisarmedStride);
            powered |= armed && trip_flag(wire, trip::kPoweredStride);
            wires[i] = wire, has_wire[i] = true;
            if (i == wire_source) {
                schedule_tick(pos, state, kTripwireRecheck);
                attached &= armed;
            }
        } else {
            attached = false;
        }
    }
    attached &= receiver > 1;
    powered &= attached;
    if (receiver > 0) {
        const BlockPos at = along(receiver);
        const u32 opposite = world::opposite(direction);
        set_block(at, hook_state(opposite, attached, powered));
        hook_notify_neighbors(block, at, opposite);
        if (!is_hook(world_.block(pos.x, pos.y, pos.z))) {
            // onRemoved(newState, level, pos): the hook this began at is gone - once more, as one being destroyed.
            // (newState is the default state with the two flags: its `facing` is north, whichever way this one looked.)
            if (attached || powered)
                hook_calculate_state(pos, hook_state(world::kNorth, attached, powered), true, false, -1, 0, false);
            if (powered) hook_notify_neighbors(block, pos, world::kNorth);
            return;
        }
        hook_emit_state(at, attached, powered, was_attached, was_powered);
    }
    hook_emit_state(pos, attached, powered, was_attached, was_powered);
    if (!being_destroyed) {
        set_block(pos, hook_state(direction, attached, powered));
        if (can_update) hook_notify_neighbors(block, pos, direction);
    }
    if (was_attached != attached) {
        for (i32 i = 1; i < receiver; ++i) {
            if (!has_wire[i]) continue;
            const BlockPos at = along(i);
            const BlockState there = world_.block(at.x, at.y, at.z);
            if (is_tripwire(there) || is_hook(there)) set_block(at, trip_with(wires[i], trip::kAttachedStride, attached));
        }
    }
}

// TripWireHookBlock.emitState: the click of a hook that is powered or not any more, or attached or not any more.
void Game::hook_emit_state(BlockPos pos, bool attached, bool powered, bool was_attached, bool was_powered) {
    const double x = pos.x + 0.5, y = pos.y + 0.5, z = pos.z + 0.5;
    namespace snd = gen::sound;
    if (powered && !was_powered) {
        play_sound(snd::kBlockTripwireClickOn, cb::Sound::kSourceBlocks, x, y, z, 0.4f, 0.6f);
        game_event(events::kBlockActivate, pos);
    } else if (!powered && was_powered) {
        play_sound(snd::kBlockTripwireClickOff, cb::Sound::kSourceBlocks, x, y, z, 0.4f, 0.5f);
        game_event(events::kBlockDeactivate, pos);
    } else if (attached && !was_attached) {
        play_sound(snd::kBlockTripwireAttach, cb::Sound::kSourceBlocks, x, y, z, 0.4f, 0.7f);
        game_event(events::kBlockAttach, pos);
    } else if (!attached && was_attached) {
        play_sound(snd::kBlockTripwireDetach, cb::Sound::kSourceBlocks, x, y, z, 0.4f, 1.2f / (random_float() * 0.2f + 0.9f));
        game_event(events::kBlockDetach, pos);
    }
}

// TripWireHookBlock.notifyNeighbors: around the hook, and around the block it hangs on.
void Game::hook_notify_neighbors(u32 block, BlockPos pos, u32 direction) {
    update_neighbors_at(pos, block);
    update_neighbors_at(step(pos, world::opposite(direction)), block);
}

// ---------------------------------------------------------------------------- the note block

// NoteBlock.setInstrument: what is over it, if that works from there (a head) - else what is under it, if that
// works from there (a block): a head under it plays the harp.
BlockState Game::note_with_instrument_at(BlockState state, BlockPos pos) const {
    const u32 above = st::kInstrument[world_.block(pos.x, pos.y + 1, pos.z)];
    if (above >= kNoteBaseInstruments) return note_with_instrument(state, above);
    const u32 below = st::kInstrument[world_.block(pos.x, pos.y - 1, pos.z)];
    return note_with_instrument(state, below >= kNoteBaseInstruments ? 0 : below);
}

// NoteBlock.playNote: a block event - unless something that is not a head stands on it.
void Game::play_note(BlockState state, BlockPos pos, u32 by) {
    if (note_instrument(state) < kNoteBaseInstruments && !world::is_air(world_.block(pos.x, pos.y + 1, pos.z))) return;
    block_event(pos.x, pos.y, pos.z, 0, 0);
    game_event(events::kNoteBlockPlay, pos, by);
}

// ---------------------------------------------------------------------------- the daylight detector

// DaylightDetectorBlock.updateSignalStrength: the sky's light where it stands, less what the hour takes - and
// by day a little less the lower the sun stands; or, turned over, what is missing of fifteen.
void Game::update_daylight_detector(BlockState state, BlockPos pos) {
    namespace day = props::daylight_detector;
    const u32 off = state - day::kFirst;
    const bool inverted = off / day::kInvertedStride == 0;
    // Level.getEffectiveSkyBrightness
    i32 target = std::max(static_cast<i32>(world_.light().light(world::LightEngine::kSky, pos.x, pos.y, pos.z)) - sky_darken_, 0);
    if (inverted) {
        target = 15 - target;
    } else if (target > 0) {
        float angle = (UNLIKELY(places_ != nullptr) ? says_number(of_place::kVisualSunAngle, pos)
                                                    : sun_angle(dim_.type, clocks_[reg::world_clock::kOverworld].total_ticks)) *
                      0.017453292f;
        const float offset = angle < 3.1415927f ? 0.0f : 6.2831855f;
        angle = angle + (offset - angle) * 0.2f;
        // Math.round(float): the floor of the value and a half
        target = java_int(std::floor(static_cast<float>(target) * phys::mth_cos(static_cast<double>(angle)) + 0.5f));
    }
    target = std::clamp(target, 0, 15);
    if (static_cast<i32>(off % day::kInvertedStride) != target)
        set_block(pos, static_cast<BlockState>(state - off % day::kInvertedStride + static_cast<u32>(target)));
}

// DaylightDetectorBlock.tickEntity, for every one of them: every twentieth tick of the game, where there is a sky.
void Game::tick_daylight_detectors() {
    if (time_ % 20 != 0 || !world_.has_skylight()) return;
    const u32 n = static_cast<u32>(gadgets_.size());
    for (u32 i = 0; i < n; ++i) {
        if (!gadgets_[i].alive) continue;
        const BlockPos pos{gadgets_[i].x, gadgets_[i].y, gadgets_[i].z};
        const BlockState state = world_.block(pos.x, pos.y, pos.z);
        if (world::block_info_of(state).kind != block_kind::kDaylightDetector) continue;
        const world::Chunk* chunk = world_.find(pos.x >> 4, pos.z >> 4);
        if (chunk && chunk->ticking && in_border(pos)) update_daylight_detector(state, pos);
    }
}

// ---------------------------------------------------------------------------- their hooks

void Game::detector_neighbor_changed(BlockState state, const BlockInfo& info, BlockPos pos) {
    switch (info.kind) {
        case block_kind::kCopperBulb: bulb_check_and_flip(state, pos); break;  // CopperBulbBlock.neighborChanged
        case block_kind::kHopper: hopper_check_powered(state, pos); break;     // HopperBlock.neighborChanged
        case block_kind::kDropper:
        case block_kind::kDispenser: dispenser_neighbor_changed(state, info, pos); break;
        case block_kind::kCrafter: crafter_neighbor_changed(state, info, pos); break;
        case block_kind::kShelf: shelf_neighbor_changed(state, info, pos); break;           // server/blocks/shelves.cpp
        case block_kind::kBell: bell_neighbor_changed(state, info, pos); break;             // server/blocks/bells.cpp
        case block_kind::kCommandBlock: command_block_neighbor_changed(state, pos); break;  // server/blocks/command_blocks.cpp
        case block_kind::kTestBlock:
        case block_kind::kStructureBlock: game_master_neighbor_changed(info, pos); break;  // server/blocks/game_master.cpp
        case block_kind::kNoteBlock: {  // NoteBlock.neighborChanged: a signal that arrives plays it
            const bool signal = has_neighbour_signal(pos);
            const bool powered = (state - note::kFirst) % 2 == 0;
            if (signal == powered) break;
            if (signal) play_note(state, pos);
            set_block(pos, static_cast<BlockState>(signal ? state - 1 : state + 1));
            break;
        }
        default: break;
    }
}

// (the pistons' neighborChanged is Game::piston_neighbor_changed: it is told who changed)

// CopperBulbBlock.checkAndFlip: a signal that arrives turns it over; one that leaves is only remembered.
void Game::bulb_check_and_flip(BlockState state, BlockPos pos) {
    const BlockInfo& info = world::block_info_of(state);
    const u32 off = state - info.first_state;
    const bool powered = off % 2 == 0, lit = off / bulb::kLitStride == 0;
    const bool signal = has_neighbour_signal(pos);
    if (signal == powered) return;
    bool now_lit = lit;
    if (!powered) {
        now_lit = !lit;
        play_sound(now_lit ? gen::sound::kBlockCopperBulbTurnOn : gen::sound::kBlockCopperBulbTurnOff, cb::Sound::kSourceBlocks,
                   pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f, 1.0f);
    }
    set_block(pos, static_cast<BlockState>(info.first_state + (now_lit ? 0 : 1) * bulb::kLitStride + (signal ? 0 : 1)));
}

BlockState Game::detector_update(BlockState state, const BlockInfo& info, BlockPos pos, u32 dir, BlockState neighbour) {
    switch (info.kind) {
        case block_kind::kPlate:
        case block_kind::kWeightedPlate:  // BasePressurePlateBlock.updateShape: gone with what it lies on
            // (canSurvive: by where it lies, not by the state alone - a shulker box under it may have its lid up.)
            return dir == world::kDown && !sturdy_top_or_center(neighbour) ? world::kAir
                   : dir == world::kDown && !can_survive(state, pos)       ? world::kAir
                                                                           : state;
        case block_kind::kTripwire:  // TripWireBlock.updateShape: an arm to string, and to a hook that faces it
            return dir >= world::kNorth ? trip_with(state, trip_side_stride(dir), string_joins(neighbour, dir)) : state;
        case block_kind::kTripwireHook:  // gone with the block it hangs on
            return world::opposite(dir) == hook_facing(state) && !can_survive(state, pos) ? world::kAir : state;
        case block_kind::kNoteBlock:  // NoteBlock.updateShape: what is over or under it changed - its instrument may have
            return dir < world::kNorth ? note_with_instrument_at(state, pos) : state;
        case block_kind::kPistonHead:  // PistonHeadBlock.updateShape: gone with its base
            return world::opposite(dir) == head_facing(state) && !piston_head_survives(state, pos) ? world::kAir : state;
        default: return state;
    }
}

void Game::detector_placed(BlockState state, const BlockInfo& info, BlockPos pos, BlockState old) {
    const bool same_block = world::block_of(old) == world::block_of(state);
    switch (info.kind) {
        case block_kind::kTripwire:  // TripWireBlock.onPlace
            if (!same_block) tripwire_update_source(pos, state);
            break;
        case block_kind::kTarget:  // TargetBlock.onPlace: one that comes powered and has no tick to end it is not
            if (!same_block && state != info.first_state && !has_scheduled_tick(pos, state))
                set_block(pos, static_cast<BlockState>(info.first_state), kUpdateClients | kUpdateKnownShape);
            break;
        case block_kind::kCopperBulb:  // CopperBulbBlock.onPlace
            if (!same_block) bulb_check_and_flip(state, pos);
            break;
        case block_kind::kLightningRod:  // LightningRodBlock.onPlace: one that comes powered goes out after its ticks
            if (!same_block && (state - info.first_state) / rod::kPoweredStride % 2 == 0 && !has_scheduled_tick(pos, state))
                schedule_tick(pos, state, kRodActivationTicks);
            break;
        case block_kind::kHopper:  // HopperBlock.onPlace
            if (!same_block) hopper_check_powered(state, pos);
            break;
        case block_kind::kShelf: shelf_placed(state, info, pos, old); break;  // ShelfBlock.onPlace: of any change of its state
        case block_kind::kPiston:  // PistonBaseBlock.onPlace (a base that has just come back has a block entity still: not then)
            if (!same_block && !world_.block_entity(pos.x, pos.y, pos.z)) piston_check_if_extend(state, pos);
            break;
        default: break;
    }
}

void Game::detector_removed(BlockState old, const BlockInfo& info, BlockPos pos, bool moved) {
    switch (info.kind) {
        case block_kind::kPlate:
        case block_kind::kWeightedPlate:  // BasePressurePlateBlock.affectNeighborsAfterRemoval: one that was down
            if (!moved && plate_signal(old, info) > 0) {
                const u32 block = world::block_of(old);
                update_neighbors_at(pos, block);
                update_neighbors_at({pos.x, pos.y - 1, pos.z}, block);
            }
            break;
        case block_kind::kTripwire:  // TripWireBlock.affectNeighborsAfterRemoval: its hooks look again - as if it were pressed
            if (!moved) tripwire_update_source(pos, trip_with(old, trip::kPoweredStride, true));
            break;
        case block_kind::kTripwireHook: {  // TripWireHookBlock.onRemoved
            if (moved) break;
            const bool attached = hook_attached(old), powered = hook_powered(old);
            if (attached || powered) hook_calculate_state(pos, old, true, false, -1, 0, false);
            if (powered) hook_notify_neighbors(world::block_of(old), pos, hook_facing(old));
            break;
        }
        case block_kind::kPistonHead: piston_head_removed(old, pos); break;  // (moved or not)
        case block_kind::kLightningRod:  // LightningRodBlock.affectNeighborsAfterRemoval (moved or not)
            if ((old - info.first_state) / rod::kPoweredStride % 2 == 0)
                update_neighbors_at(step(pos, world::opposite(kFacingOfSix[(old - info.first_state) / rod::kFacingStride])),
                                    world::block_of(old));
            break;
        default: break;
    }
}

bool Game::detector_survives(BlockState state, const BlockInfo& info, BlockPos pos) const {
    switch (info.kind) {
        case block_kind::kPlate:
        case block_kind::kWeightedPlate:
            return supports_rigid({pos.x, pos.y - 1, pos.z}) || face_sturdy_center_at({pos.x, pos.y - 1, pos.z}, world::kUp);
        case block_kind::kTripwireHook: {  // on a whole face behind it
            const u32 facing = hook_facing(state);
            return face_sturdy_at(step(pos, world::opposite(facing)), facing);
        }
        case block_kind::kPistonHead: return piston_head_survives(state, pos);
        case block_kind::kRail:
        case block_kind::kPoweredRail:
        case block_kind::kDetectorRail:  // BaseRailBlock.canSurvive: on what holds a rigid block
            return supports_rigid({pos.x, pos.y - 1, pos.z});
        default: return true;
    }
}

void Game::tick_detector(BlockState state, const BlockInfo& info, BlockPos pos) {
    switch (info.kind) {
        case block_kind::kPlate:
        case block_kind::kWeightedPlate:  // BasePressurePlateBlock.tick: one that is down looks who is still on it
            if (const u32 signal = plate_signal(state, info); signal > 0) plate_check_pressed(pos, state, info, signal, kNone);
            break;
        case block_kind::kTripwire: {  // TripWireBlock.tick: one that is pressed looks what is in it
            const BlockState now = world_.block(pos.x, pos.y, pos.z);
            if (!trip_flag(now, trip::kPoweredStride)) break;
            tripwire_set_pressed(pos, count_entities(tripwire_box(now, pos), false) > 0);
            break;
        }
        case block_kind::kTripwireHook: hook_calculate_state(pos, state, false, true, -1, 0, false); break;
        case block_kind::kTarget:  // TargetBlock.tick: its power is over
            if (state != info.first_state) set_block(pos, static_cast<BlockState>(info.first_state));
            break;
        case block_kind::kDropper:
        case block_kind::kDispenser: dispense_from(state, info, pos); break;          // DispenserBlock.tick
        case block_kind::kDetectorRail: tick_detector_rail(state, info, pos); break;  // server/redstone/rails.cpp
        case block_kind::kCrafter: crafter_dispense(state, info, pos); break;         // CrafterBlock.tick
        case block_kind::kLightningRod: {                                             // LightningRodBlock.tick: its power is over
            const u32 off = state - info.first_state;
            if (off / rod::kPoweredStride % 2 == 0) set_block(pos, static_cast<BlockState>(state + rod::kPoweredStride));
            update_neighbors_at(step(pos, world::opposite(kFacingOfSix[off / rod::kFacingStride])), world::block_of(state));
            break;
        }
        default: break;
    }
}

// Block.getStateForPlacement of the detectors that are placed as kPlaceRedstone.
BlockState Game::detector_for_placement(u32 pi, const sb::UseItemOn& u, const BlockInfo& block, BlockPos at,
                                        bool replacing_clicked) const {
    switch (block.kind) {
        case block_kind::kTripwire: {  // TripWireBlock: an arm to what joins it on each side
            BlockState s = block.default_state;
            for (const u32 dir : kHorizontal)
                s = trip_with(s, trip_side_stride(dir), string_joins(state_for_client(step(at, dir)), dir));
            return s;
        }
        case block_kind::kTripwireHook: {  // TripWireHookBlock: on the first wall its placer looks at that holds it
            u32 dirs[6];
            placement_directions(pi, u.direction, replacing_clicked, dirs);
            for (const u32 dir : dirs) {
                if (dir < world::kNorth) continue;
                const BlockState s = hook_state(world::opposite(dir), false, false);
                if (can_survive(s, at)) return s;
            }
            return world::Section::kNoState;
        }
        case block_kind::kNoteBlock: return note_with_instrument_at(block.default_state, at);
        case block_kind::kHopper: {  // HopperBlock: its spout to the face that was clicked - down, where that is above or below
            const u32 to = world::opposite(u.direction);
            return static_cast<BlockState>(block.first_state + (to < world::kNorth ? 0 : to - world::kNorth + 1));
        }
        case block_kind::kDropper:
        case block_kind::kDispenser: {  // DispenserBlock: its face to its placer
            u32 dirs[6];
            nearest_looking_directions(pi, dirs);
            return static_cast<BlockState>(block.first_state + kSixOfFacing[world::opposite(dirs[0])] * disp::kFacingStride + 1);
        }
        case block_kind::kPiston: {  // PistonBaseBlock: its face to its placer
            u32 dirs[6];
            nearest_looking_directions(pi, dirs);
            return piston_with_facing(block, world::opposite(dirs[0]));
        }
        case block_kind::kRail:
        case block_kind::kPoweredRail:
        case block_kind::kDetectorRail: return rail_for_placement(pi, block, at);  // server/redstone/rails.cpp
        case block_kind::kCrafter: return crafter_for_placement(pi, block, at);    // server/redstone/dispensers.cpp
        case block_kind::kShelf:
            return shelf_for_placement(pi, block, at);  // server/blocks/shelves.cpp
        // ChiseledBookShelfBlock.getStateForPlacement: its front to its placer, no slot occupied.
        case block_kind::kChiseledBookshelf:
            return static_cast<BlockState>(block.first_state +
                                           (world::opposite(horizontal_direction(ents_.yaw[pi])) - world::kNorth) *
                                               props::chiseled_bookshelf::kFacingStride +
                                           props::chiseled_bookshelf::kFacingStride - 1);
        // EnderChestBlock.getStateForPlacement: its front to its placer, wet in water.
        case block_kind::kEnderChest:
            return static_cast<BlockState>(block.first_state +
                                           (world::opposite(horizontal_direction(ents_.yaw[pi])) - world::kNorth) *
                                               props::ender_chest::kFacingStride +
                                           (world::holds_water_source(state_for_client(at)) ? 0 : 1));
        case block_kind::kCampfire: return campfire_for_placement(pi, block, at);  // server/blocks/campfires.cpp
        case block_kind::kLectern:
            return lectern_for_placement(pi, u, block);  // server/blocks/lecterns.cpp
        // ShulkerBoxBlock.getStateForPlacement: its lid away from the face it is put on (north, east, south, west, up, down).
        case block_kind::kShulkerBox: {
            static constexpr u8 kIndex[6] = {5, 4, 0, 2, 3, 1};  // by world::Direction: down, up, north, south, west, east
            return static_cast<BlockState>(block.first_state + kIndex[u.direction]);
        }
        case block_kind::kLightningRod:  // LightningRodBlock: pointing out of the face that was clicked, wet in a source of water
            return static_cast<BlockState>(block.first_state + kSixOfFacing[u.direction] * rod::kFacingStride +
                                           rod::kPoweredStride + (world::holds_water_source(state_for_client(at)) ? 0 : 1));
        default: return block.default_state;
    }
}

// NoteBlock.triggerEvent: the note of its instrument, three times as loud as a sound is (heard forty-eight
// blocks away) - and true: the event goes on to the clients, who show the note.
bool Game::note_block_event(BlockState state, BlockPos pos) {
    const u32 instrument = note_instrument(state);
    if (instrument + 1 == std::size(st::kNoteSounds)) return play_head_note(pos);  // CUSTOM_HEAD: the sound its head names
    float pitch = 1.0f;
    if (instrument < kNoteBaseInstruments)  // getPitchFromNote: (float)Math.pow(2.0, (note - 12) / 12.0)
        pitch = static_cast<float>(std::pow(2.0, static_cast<double>(static_cast<i32>(note_of(state)) - 12) / 12.0));
    play_sound(st::kNoteSounds[instrument], cb::Sound::kSourceRecords, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 3.0f, pitch);
    return true;
}

}  // namespace server
