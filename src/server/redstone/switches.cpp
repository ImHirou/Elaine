// SPDX-License-Identifier: GPL-3.0-or-later
// What a hand switches - the lever and the buttons - and, for every block of redstone, the hooks
// that are not about a signal: where it can be, how it is placed, what a click and a burst of wind
// do to it. Ports of (26.3):
//   FaceAttachedHorizontalDirectionalBlock (canSurvive, canAttach, getStateForPlacement, updateShape,
//   getConnectedDirection)
//   LeverBlock (useWithoutItem, onExplosionHit, pull, playSound, affectNeighborsAfterRemoval,
//   updateNeighbours), ButtonBlock (useWithoutItem, onExplosionHit, press, tick, checkPressed,
//   updateNeighbours)
// What a button sounds like and how long it stays in is its BlockSetType's and its own
// (BlockInfo::alt: the click on, the click off, the ticks).
//
// An arrow in a wooden button holds it in (ButtonBlock.entityInside, checkPressed: Game::button_check_pressed).
//
// What is NOT here: the lever's particles.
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

// LeverBlock / ButtonBlock.updateNeighbours: around itself, and around the block it is on.
void Game::switch_update_neighbours(BlockState state, const BlockInfo& info, BlockPos pos) {
    const u32 block = world::block_of(state);
    update_neighbors_at(pos, block);
    update_neighbors_at(step(pos, world::opposite(attached_direction(state, info))), block);
}

// LeverBlock.pull
void Game::pull_lever(BlockState state, BlockPos pos) {
    const BlockInfo& info = world::block_info_of(state);
    const bool on = !switch_powered(state, info);
    const BlockState now = static_cast<BlockState>(on ? state - 1 : state + 1);
    set_block(pos, now);
    switch_update_neighbours(now, info, pos);
    play_sound(gen::sound::kBlockLeverClick, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 0.3f,
               on ? 0.6f : 0.5f);
    game_event(on ? events::kBlockActivate : events::kBlockDeactivate, pos);  // ("this.pull(stateBefore, level, pos, null)")
}

// ButtonBlock.press: in, and out again after its ticks. `by`: the player whose client has clicked it itself.
void Game::press_button(BlockState state, const BlockInfo& info, BlockPos pos, u32 by) {
    set_block(pos, static_cast<BlockState>(state - 1));
    switch_update_neighbours(state, info, pos);
    schedule_tick(pos, state, info.alt[2] & 0xFF);
    play_sound(info.alt[0], cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f, 1.0f, by);
    game_event(events::kBlockActivate, pos, by);
}

// ButtonBlock.checkPressed - when an entity is in one that is out (entityInside), and when the ticks of one that
// is in are over (tick): a wooden one (BlockSetType.canButtonBeActivatedByArrows) is in for as long as an arrow
// is in the bounds of its shape - "getEntitiesOfClass(AbstractArrow.class, state.getShape(level, pos).bounds()
// .move(pos))" - and looks again after its ticks; any other comes out.
void Game::button_check_pressed(BlockState state, const BlockInfo& info, BlockPos pos) {
    bool should = false;
    u32 arrow = kNone;  // firstArrow
    if (info.alt[2] & 0x100) {
        world::Aabb bounds{{1e9, 1e9, 1e9}, {-1e9, -1e9, -1e9}};
        for (const world::Box& b : world::outline_boxes(state))
            for (u32 a = 0; a < 3; ++a) {
                bounds.min[a] = std::min(bounds.min[a], b.min[a]);
                bounds.max[a] = std::max(bounds.max[a], b.max[a]);
            }
        const double at[3] = {static_cast<double>(pos.x), static_cast<double>(pos.y), static_cast<double>(pos.z)};
        for (u32 a = 0; a < 3; ++a) bounds.min[a] += at[a], bounds.max[a] += at[a];
        for (const u32 slot : shot_slots_) {
            const u8 kind = shots_[slot].kind;
            if ((kind == kShotArrow || kind == kShotSpectral) && world::intersects(box_of(ents_.by_slot(slot)), bounds)) {
                should = true, arrow = ents_.by_slot(slot);
                break;
            }
        }
    }
    const bool was = switch_powered(state, info);
    if (should != was) {
        set_block(pos, static_cast<BlockState>(should ? state - 1 : state + 1));
        switch_update_neighbours(state, info, pos);
        play_sound(info.alt[should ? 0 : 1], cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f, 1.0f);
        game_event(should ? events::kBlockActivate : events::kBlockDeactivate, pos, arrow);
    }
    if (should) schedule_tick(pos, state, info.alt[2] & 0xFF);
}

// ---------------------------------------------------------------------------- the hooks that are not a signal's

// BlockBehaviour.canSurvive
bool Game::redstone_survives(BlockState state, const BlockInfo& info, BlockPos pos) const {
    switch (info.kind) {
        case block_kind::kRedstoneTorch:  // BaseTorchBlock: Block.canSupportCenter(level, below, UP)
            return face_sturdy_center_at({pos.x, pos.y - 1, pos.z}, world::kUp);
        case block_kind::kRedstoneWallTorch: {  // WallTorchBlock.canSurvive: the block behind it has a whole face towards it
            const u32 facing = wall_torch_facing(state, info);
            return face_sturdy_at(step(pos, world::opposite(facing)), facing);
        }
        case block_kind::kRepeater:
        case block_kind::kComparator:  // DiodeBlock.canSurviveOn: isFaceSturdy(UP, SupportType.RIGID)
            return supports_rigid({pos.x, pos.y - 1, pos.z});
        case block_kind::kLever:
        case block_kind::kButton: {  // FaceAttachedHorizontalDirectionalBlock.canAttach
            const u32 out = attached_direction(state, info);
            return face_sturdy_at(step(pos, world::opposite(out)), out);
        }
        default: return detector_survives(state, info, pos);  // server/redstone/detectors.cpp
    }
}

// Block.getStateForPlacement of the classes that are placed as kPlaceRedstone.
BlockState Game::redstone_for_placement(u32 pi, const sb::UseItemOn& u, const BlockInfo& block, BlockPos at,
                                        bool replacing_clicked) const {
    switch (block.kind) {
        case block_kind::kWire: return wire_connection_state(kWireCross, at);  // getConnectionState(level, crossState, pos)
        case block_kind::kRepeater: {  // DiodeBlock: its back to its placer; RepeaterBlock: locked if it is
            const u32 facing = world::opposite(horizontal_direction(ents_.yaw[pi]));
            const BlockState s = static_cast<BlockState>(block.first_state + (facing - world::kNorth) * rep::kFacingStride +
                                                         rep::kLockedStride + 1);
            return repeater_with_locked(s, diode_locked(s, block, at));
        }
        case block_kind::kComparator:  // DiodeBlock: its back to its placer (comparing, off)
            return static_cast<BlockState>(
                block.first_state + (world::opposite(horizontal_direction(ents_.yaw[pi])) - world::kNorth) * cmp::kFacingStride +
                1);
        case block_kind::kLever:
        case block_kind::kButton: {  // on the first face its placer looks at that holds it
            u32 dirs[6];
            placement_directions(pi, u.direction, replacing_clicked, dirs);
            for (const u32 dir : dirs) {
                const BlockState s = dir < world::kNorth
                                         ? face_attached_state(block, dir == world::kUp ? kFaceCeiling : kFaceFloor,
                                                               horizontal_direction(ents_.yaw[pi]), false)
                                         : face_attached_state(block, kFaceWall, world::opposite(dir), false);
                if (can_survive(s, at)) return s;
            }
            return world::Section::kNoState;
        }
        case block_kind::kGrindstone: {
            // FaceAttachedHorizontalDirectionalBlock, of a block that stays wherever it is (GrindstoneBlock.canSurvive):
            // on the first face its placer looks at. face (floor, wall, ceiling), facing (north, south, west, east).
            u32 dirs[6];
            placement_directions(pi, u.direction, replacing_clicked, dirs);
            const u32 dir = dirs[0];
            const u32 face = dir >= world::kNorth ? kFaceWall : dir == world::kUp ? kFaceCeiling : kFaceFloor;
            const u32 facing = dir >= world::kNorth ? world::opposite(dir) : horizontal_direction(ents_.yaw[pi]);
            return static_cast<BlockState>(block.first_state + face * props::grindstone::kFaceStride +
                                           (facing - world::kNorth) * props::grindstone::kFacingStride);
        }
        case block_kind::kObserver: {  // "getNearestLookingDirection().getOpposite().getOpposite()": it looks where its placer
                                       // looks
            u32 dirs[6];
            nearest_looking_directions(pi, dirs);
            return static_cast<BlockState>(block.first_state + kSixOfFacing[dirs[0]] * obs::kFacingStride + 1);
        }
        case block_kind::kAnvil: return anvil_for_placement(pi, block);             // server/blocks/anvil.cpp
        case block_kind::kGolemStatue: return statue_for_placement(pi, block, at);  // server/blocks/statues.cpp
        case block_kind::kDriedGhast: return dried_ghast_for_placement(pi, block, at);
        case block_kind::kBigDripleaf: return big_dripleaf_for_placement(pi, block, at);  // server/blocks/dripleaf.cpp
        case block_kind::kDecoratedPot: return pot_for_placement(pi, at);                 // server/blocks/decorated_pots.cpp
        case block_kind::kSpeleothem: return speleothem_for_placement(pi, block, at);     // server/blocks/speleothems.cpp
        case block_kind::kBell: return bell_for_placement(pi, u, block, at);              // server/blocks/bells.cpp
        case block_kind::kCreakingHeart: return heart_for_placement(u, block, at);        // server/blocks/creaking_hearts.cpp
        case block_kind::kVault:  // VaultBlock.getStateForPlacement: its front to its placer (inactive, not ominous)
            return static_cast<BlockState>(block.first_state +
                                           (world::opposite(horizontal_direction(ents_.yaw[pi])) - world::kNorth) *
                                               proto::gen::props::vault::kFacingStride +
                                           proto::gen::props::vault::kOminousStride);
        case block_kind::kCommandBlock:  // (GameMasterBlockItem: a game master's, or nobody's - server/blocks/command_blocks.cpp)
            return game_master(pi) ? command_block_for_placement(pi, block) : world::Section::kNoState;
        case block_kind::kBeehive:  // BeehiveBlock.getStateForPlacement: its front to its placer, no honey (facing stride 6)
            return static_cast<BlockState>(block.first_state +
                                           (world::opposite(horizontal_direction(ents_.yaw[pi])) - world::kNorth) * 6);
        // GameMasterBlockItem.getPlacementState: a game master's, or nobody's (server/blocks/game_master.cpp).
        case block_kind::kJigsaw: return game_master(pi) ? jigsaw_for_placement(pi, u, block) : world::Section::kNoState;
        case block_kind::kTestBlock: return game_master(pi) ? test_block_for_placement(pi, u, block) : world::Section::kNoState;
        case block_kind::kStructureBlock:  // (its default: load)
            return game_master(pi) ? static_cast<BlockState>(block.first_state + 1) : world::Section::kNoState;
        case block_kind::kTestInstance:
            return game_master(pi) ? static_cast<BlockState>(block.first_state) : world::Section::kNoState;
        case block_kind::kSculkSensor: return calibrated_sensor_for_placement(pi, block, at);  // server/blocks/sculk_sensors.cpp
        case block_kind::kPotentSulfur: {  // PotentSulfurBlock.getStateForPlacement (server/blocks/geysers.cpp)
            bool starts = false;           // (a block entity of its own is made new)
            return potent_sulfur_state(static_cast<BlockState>(block.first_state), at, starts);
        }
        default: return detector_for_placement(pi, u, block, at, replacing_clicked);  // server/redstone/detectors.cpp
    }
}

// Block.setPlacedBy
void Game::redstone_placed_by(u32 pi, BlockPos pos, BlockState state, const BlockInfo& info) {
    (void)pi, (void)state;
    switch (info.kind) {
        case block_kind::kRepeater:
        case block_kind::kComparator: diode_placed_by(pos); break;
        case block_kind::kTripwireHook:
            hook_calculate_state(pos, state, false, false, -1, 0, false);
            break;                                                                    // TripWireHookBlock.setPlacedBy
        case block_kind::kPiston: piston_check_if_extend(state, pos); break;          // PistonBaseBlock.setPlacedBy
        case block_kind::kDriedGhast: dried_ghast_placed_by(pos, state); break;       // DriedGhastBlock.setPlacedBy
        case block_kind::kStructureBlock: structure_block_placed_by(pi, pos); break;  // server/blocks/game_master.cpp
        case block_kind::kCrafter:  // CrafterBlock.setPlacedBy: one that is laid where a signal is crafts, four ticks on
            if ((state - info.first_state) % 2 == 0) schedule_tick(pos, state, 4);
            break;
        default: break;
    }
}

// BlockBehaviour.useWithoutItem (the main hand's: none of them has a useItemOn)
Game::Used Game::use_redstone(u32 pi, BlockPos pos, BlockState state, const BlockInfo& info, const ItemStack& held, u32 hand) {
    // NoteBlock.useItemOn: a head put on top of it is the item's click, not the block's.
    if (info.kind == block_kind::kNoteBlock && item::is_note_block_top(held.item()) && last_use_face_ == world::kUp)
        return Used::kPass;
    if (hand != cb::SwingAnimation::kMainHand) return Used::kPass;
    switch (info.kind) {
        case block_kind::kWire: return use_wire(pi, pos, state);
        case block_kind::kRepeater: {  // RepeaterBlock: the next of its four delays
            if (!players_[pi].may_build()) return Used::kPass;
            const u32 delay = (state - info.first_state) / rep::kDelayStride;
            set_block(pos, static_cast<BlockState>(delay == 3 ? state - 3 * rep::kDelayStride : state + rep::kDelayStride));
            return Used::kSuccess;
        }
        case block_kind::kLever: pull_lever(state, pos); return Used::kSuccess;
        case block_kind::kButton:
            if (switch_powered(state, info)) return Used::kConsume;
            press_button(state, info, pos, pi);
            return Used::kSuccess;
        case block_kind::kComparator: {  // ComparatorBlock: the other mode - heard, and what it gives looked at again
            if (!players_[pi].may_build()) return Used::kPass;
            const bool subtract = !comparator_subtracts(state);
            const BlockState now = static_cast<BlockState>(subtract ? state + cmp::kModeStride : state - cmp::kModeStride);
            play_sound(gen::sound::kBlockComparatorClick, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 0.3f,
                       subtract ? 0.55f : 0.5f, pi);
            set_block(pos, now, kUpdateClients);
            if (world::block_of(world_.block(pos.x, pos.y, pos.z)) == world::block_of(state))
                comparator_refresh_output(now, info, pos);
            return Used::kSuccess;
        }
        case block_kind::kDaylightDetector: {  // DaylightDetectorBlock: turned over, and looked at again at once
            if (!players_[pi].may_build()) return Used::kPass;
            namespace day = props::daylight_detector;
            const bool inverted = (state - day::kFirst) / day::kInvertedStride == 0;
            const BlockState now =
                static_cast<BlockState>(inverted ? state + day::kInvertedStride : state - day::kInvertedStride);
            set_block(pos, now, kUpdateClients);
            game_event(events::kBlockChange, pos, pi, now);
            update_daylight_detector(now, pos);
            return Used::kSuccess;
        }
        case block_kind::kMovingPiston:  // MovingPistonBlock.useWithoutItem: one that nothing moves any more is cleared away
            if (world_.block_entity(pos.x, pos.y, pos.z)) return Used::kPass;
            remove_block(pos);
            return Used::kConsume;
        case block_kind::kNoteBlock: {  // NoteBlock.useWithoutItem: the next of its twenty-five notes, and it plays
            const u32 n = note_of(state);
            const BlockState now = static_cast<BlockState>(n == 24 ? state - 24 * note::kNoteStride : state + note::kNoteStride);
            set_block(pos, now);
            play_note(now, pos, pi);
            return Used::kSuccessServer;
        }
        default: return Used::kPass;
    }
}

// BlockBehaviour.onExplosionHit of a burst of wind (Explosion.canTriggerBlocks).
void Game::redstone_explosion_hit(BlockState state, const BlockInfo& info, BlockPos pos) {
    switch (info.kind) {
        case block_kind::kLever: pull_lever(state, pos); break;
        case block_kind::kButton:
            if (!switch_powered(state, info)) press_button(state, info, pos, kNone);
            break;
        default: break;
    }
}

}  // namespace server
