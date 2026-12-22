// SPDX-License-Identifier: GPL-3.0-or-later
// The redstone torch, the repeater and the observer: what turns a signal round, holds it back
// and makes one. Ports of (26.3):
//   RedstoneTorchBlock (onPlace, affectNeighborsAfterRemoval, notifyNeighbors, hasNeighborSignal, tick,
//   neighborChanged, isToggledTooFrequently), RedstoneWallTorchBlock (canSurvive, updateShape,
//   hasNeighborSignal)
//   DiodeBlock (canSurvive, tick, neighborChanged, checkTickOnNeighbor, getInputSignal,
//   getAlternateSignal, shouldPrioritize, setPlacedBy, onPlace, affectNeighborsAfterRemoval,
//   updateNeighborsInFront), RepeaterBlock (useWithoutItem, getDelay, getStateForPlacement, updateShape,
//   isLocked)
//   ComparatorBlock (getOutputSignal, calculateOutputSignal, shouldTurnOn, getInputSignal, useWithoutItem,
//   checkTickOnNeighbor, refreshOutputState, tick), ComparatorBlockEntity; what it reads:
//   AbstractContainerMenu.getRedstoneSignalFromContainer, and getAnalogOutputSignal of the blocks that have one
//   ObserverBlock (tick, updateShape, startSignal, updateNeighborsInFront, onPlace,
//   affectNeighborsAfterRemoval, getStateForPlacement)
// What each gives of a signal is a row of state::kSignalRows (gen_game.SIGNALS).
//
// A diode's tick has a priority (TickPriority): one that turns off runs before one that turns on, and
// one that feeds another diode's side before both - that is how a line of repeaters keeps a pulse's
// length, and it is vanilla's to the letter.
//
// What is NOT here: the particles (animateTick).
#include "server/game.hpp"
#include "server/redstone/redstone.hpp"

namespace server {

using namespace proto;
using namespace redstone;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace props = proto::gen::props;
namespace st = world::state;

namespace {

constexpr u32 kTorchToggleDelay = 2;                   // RedstoneTorchBlock.TOGGLE_DELAY
constexpr u64 kRecentToggleTimer = 60;                 // RECENT_TOGGLE_TIMER
constexpr u32 kMaxRecentToggles = 8;                   // MAX_RECENT_TOGGLES
constexpr i32 kTorchRestartDelay = 160;                // RESTART_DELAY
constexpr u32 kLevelEventRedstoneTorchBurnout = 1502;  // LevelEvent.REDSTONE_TORCH_BURNOUT: the hiss, and its smoke
// TickPriority: EXTREMELY_HIGH, VERY_HIGH, HIGH
constexpr i32 kExtremelyHigh = -3, kVeryHigh = -2, kHigh = -1;

}  // namespace

// ---------------------------------------------------------------------------- the torch

// RedstoneTorchBlock / RedstoneWallTorchBlock.hasNeighborSignal: is the block it is on powered?
bool Game::torch_has_signal(BlockState state, const BlockInfo& info, BlockPos pos) const {
    if (info.kind == block_kind::kRedstoneTorch) return has_signal({pos.x, pos.y - 1, pos.z}, world::kDown);
    const u32 behind = world::opposite(wall_torch_facing(state, info));
    return has_signal(step(pos, behind), behind);
}

// RedstoneTorchBlock.notifyNeighbors: everything around each of its six neighbours hears of it.
void Game::torch_notify_neighbors(BlockPos pos, u32 block) {
    for (u32 dir = 0; dir < 6; ++dir) update_neighbors_at(step(pos, dir), block);
}

// RedstoneTorchBlock.isToggledTooFrequently: eight times at one place among the toggles that are remembered.
bool Game::torch_toggled_too_frequently(BlockPos pos, bool add) {
    if (add) torch_toggles_.push_back({pos, time_});
    u32 count = 0;
    for (const TorchToggle& t : torch_toggles_)
        if (t.pos.x == pos.x && t.pos.y == pos.y && t.pos.z == pos.z && ++count >= kMaxRecentToggles) return true;
    return false;
}

// RedstoneTorchBlock.tick: off while the block it is on is powered, on again when it is not - unless it has
// gone out too often of late: then it stays dark, hisses, and tries again in eight seconds.
void Game::tick_redstone_torch(BlockState state, const BlockInfo& info, BlockPos pos) {
    const bool signal = torch_has_signal(state, info, pos);
    usize stale = 0;
    while (stale < torch_toggles_.size() && time_ - torch_toggles_[stale].when > kRecentToggleTimer) ++stale;
    if (stale) torch_toggles_.erase(torch_toggles_.begin(), torch_toggles_.begin() + static_cast<std::ptrdiff_t>(stale));
    if (torch_lit(state, info)) {
        if (!signal) return;
        set_block(pos, torch_with_lit(state, info, false));
        if (torch_toggled_too_frequently(pos, true)) {
            level_event(kLevelEventRedstoneTorchBurnout, pos, 0);
            schedule_tick(pos, world_.block(pos.x, pos.y, pos.z), kTorchRestartDelay);
        }
    } else if (!signal && !torch_toggled_too_frequently(pos, false)) {
        set_block(pos, torch_with_lit(state, info, true));
    }
}

// ---------------------------------------------------------------------------- the diodes

// DiodeBlock.getInputSignal: what arrives at its back - and dust there counts by its power whichever way it points.
i32 Game::diode_input_signal(BlockState state, BlockPos pos) const {
    const u32 facing = diode_facing(state, world::block_info_of(state));
    const BlockPos target = step(pos, facing);
    const i32 input = get_signal(target, facing);
    if (input >= 15) return input;
    const BlockState there = world_.block(target.x, target.y, target.z);
    const u32 dust = world::block_info_of(there).kind == block_kind::kWire
                         ? (there - props::redstone_wire::kFirst) / props::redstone_wire::kPowerStride % 16
                         : 0u;
    return std::max(input, static_cast<i32>(dust));
}

// DiodeBlock.getAlternateSignal: the stronger of what its two sides take in (a repeater: of diodes alone).
i32 Game::diode_alternate_signal(BlockState state, const BlockInfo& info, BlockPos pos) const {
    const u32 facing = diode_facing(state, info);
    const u32 cw = clockwise(facing), ccw = counter_clockwise(facing);
    const bool only_diodes = info.kind == block_kind::kRepeater;  // sideInputDiodesOnly
    return std::max(control_input_signal(step(pos, cw), cw, only_diodes), control_input_signal(step(pos, ccw), ccw, only_diodes));
}

// RepeaterBlock.isLocked (DiodeBlock's: never).
bool Game::diode_locked(BlockState state, const BlockInfo& info, BlockPos pos) const {
    return info.kind == block_kind::kRepeater && diode_alternate_signal(state, info, pos) > 0;
}

// DiodeBlock.shouldTurnOn - and ComparatorBlock's: more arrives at its back than at its sides, or as much while it compares.
bool Game::diode_should_turn_on(BlockState state, const BlockInfo& info, BlockPos pos) const {
    if (info.kind != block_kind::kComparator) return diode_input_signal(state, pos) > 0;
    const i32 input = comparator_input_signal(state, pos);
    if (input == 0) return false;
    const i32 side = diode_alternate_signal(state, info, pos);
    return input > side || (input == side && !comparator_subtracts(state));
}

// DiodeBlock.checkTickOnNeighbor: its input is not what it shows - it changes after its delay, and before
// other ticks of that moment if it turns off, or feeds the side of another diode (shouldPrioritize).
void Game::diode_check_tick_on_neighbor(BlockState state, const BlockInfo& info, BlockPos pos) {
    if (diode_locked(state, info, pos)) return;
    const bool on = diode_powered(state, info);
    if (on == diode_should_turn_on(state, info, pos) || will_tick_this_tick(pos, state)) return;
    const u32 front = world::opposite(diode_facing(state, info));
    const BlockPos ahead = step(pos, front);
    const BlockState before = world_.block(ahead.x, ahead.y, ahead.z);
    const bool prioritize = (st::kRedstone[before] & st::kDiode) && diode_facing(before, world::block_info_of(before)) != front;
    schedule_tick(pos, state, diode_delay(state, info), prioritize ? kExtremelyHigh : on ? kVeryHigh : kHigh);
}

// DiodeBlock.neighborChanged: it breaks where nothing holds it; else it looks at its input.
void Game::diode_neighbor_changed(BlockState state, const BlockInfo& info, BlockPos pos) {
    if (world::block_of(world_.block(pos.x, pos.y, pos.z)) != world::block_of(state)) return;
    if (can_survive(state, pos)) {
        if (info.kind == block_kind::kComparator) return comparator_check_tick_on_neighbor(state, info, pos);
        return diode_check_tick_on_neighbor(state, info, pos);
    }
    drop_resources(state, pos);
    remove_block(pos);
    const u32 block = world::block_of(state);
    for (u32 dir = 0; dir < 6; ++dir) update_neighbors_at(step(pos, dir), block);
}

// DiodeBlock.tick: it takes the state its input asks for; one that was turned on by a pulse shorter than
// its delay turns off again after it.
void Game::tick_diode(BlockState state, const BlockInfo& info, BlockPos pos) {
    if (diode_locked(state, info, pos)) return;
    const bool on = diode_powered(state, info), should = diode_should_turn_on(state, info, pos);
    if (on && !should) {
        set_block(pos, diode_with_powered(state, info, false), kUpdateClients);
    } else if (!on) {
        set_block(pos, diode_with_powered(state, info, true), kUpdateClients);
        if (!should) schedule_tick(pos, state, diode_delay(state, info), kVeryHigh);
    }
}

// DiodeBlock.updateNeighborsInFront: the block it points at hears of it, and the five around that one.
void Game::diode_update_neighbors_in_front(BlockState state, BlockPos pos) {
    const u32 facing = diode_facing(state, world::block_info_of(state));
    const BlockPos ahead = step(pos, world::opposite(facing));
    const u32 block = world::block_of(state);
    neighbor_changed_at(ahead, block);
    update_neighbors_at_except(ahead, block, facing);
}

// DiodeBlock.setPlacedBy: one that is put down with its input on turns on a tick later.
void Game::diode_placed_by(BlockPos pos) {
    const BlockState state = world_.block(pos.x, pos.y, pos.z);
    if (diode_should_turn_on(state, world::block_info_of(state), pos)) schedule_tick(pos, state, 1);
}

// ---------------------------------------------------------------------------- the comparator

// ComparatorBlockEntity.getOutputSignal
i32 Game::comparator_output(BlockPos pos) const {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    return ref && !(ref->data & kOpaqueBlockEntity) ? gadgets_[ref->data].value : 0;
}

// ComparatorBlock.getInputSignal: a signal at its back as any diode takes it - but a block there that a comparator
// reads is read instead, and so is one behind a block that conducts.
i32 Game::comparator_input_signal(BlockState state, BlockPos pos) const {
    i32 result = diode_input_signal(state, pos);
    const u32 facing = diode_facing(state, world::block_info_of(state));
    BlockPos target = step(pos, facing);
    BlockState there = world_.block(target.x, target.y, target.z);
    // (Reading a container fills one that names a loot table, as vanilla's getItem does: not a const thing.)
    Game& game = const_cast<Game&>(*this);
    // ("targetState.getAnalogOutputSignal(level, targetPos, direction.getOpposite())")
    if (st::kRedstone[there] & st::kAnalogOutput) return game.analog_output_signal(there, target, world::opposite(facing));
    if (result < 15 && (st::kFlags[there] & st::kRedstoneConductor)) {
        target = step(target, facing);
        there = world_.block(target.x, target.y, target.z);
        // (...and there Integer.MIN_VALUE is what stands for "nothing to read": the more of what a frame says that hangs there,
        // on that block, and of what the block that is there does.)
        i32 read = frame_signal(target, facing);
        if (st::kRedstone[there] & st::kAnalogOutput)
            read = std::max(read, game.analog_output_signal(there, target, world::opposite(facing)));
        if (read != INT32_MIN) result = read;
    }
    return result;
}

// ComparatorBlock.calculateOutputSignal. (Ints, and not nought to fifteen where what it reads is not: less a side that is
// below nought it gives more than it takes in.)
i32 Game::comparator_calculate_output(BlockState state, const BlockInfo& info, BlockPos pos) const {
    const i32 input = comparator_input_signal(state, pos);
    if (input == 0) return 0;
    const i32 side = diode_alternate_signal(state, info, pos);
    if (side > input) return 0;
    return comparator_subtracts(state) ? java_sub(input, side) : input;
}

// ComparatorBlock.checkTickOnNeighbor: what it would give is not what it gives - two ticks on it is.
void Game::comparator_check_tick_on_neighbor(BlockState state, const BlockInfo& info, BlockPos pos) {
    if (will_tick_this_tick(pos, state)) return;
    const i32 output = comparator_calculate_output(state, info, pos);
    if (output == comparator_output(pos) && diode_powered(state, info) == diode_should_turn_on(state, info, pos)) return;
    const u32 front = world::opposite(diode_facing(state, info));
    const BlockPos ahead = step(pos, front);
    const BlockState before = world_.block(ahead.x, ahead.y, ahead.z);
    const bool prioritize = (st::kRedstone[before] & st::kDiode) && diode_facing(before, world::block_info_of(before)) != front;
    schedule_tick(pos, state, 2, prioritize ? kHigh : world::kTickPriorityNormal);
}

// ComparatorBlock.refreshOutputState: its block entity takes what it gives now; its block is on or off by that;
// and what is before it hears of it - always, while it compares.
void Game::comparator_refresh_output(BlockState state, const BlockInfo& info, BlockPos pos) {
    const i32 output = comparator_calculate_output(state, info, pos);
    i32 old = 0;
    if (const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z); ref && !(ref->data & kOpaqueBlockEntity)) {
        old = gadgets_[ref->data].value;
        gadgets_[ref->data].value = output;
        ++signal_serial_;  // (dust before it reads what it gives now: wire_memo_)
        if (old != output) world_.mark_dirty(pos.x, pos.z);
    }
    if (old == output && comparator_subtracts(state)) return;
    const bool source_on = diode_should_turn_on(state, info, pos), is_on = diode_powered(state, info);
    if (is_on && !source_on)
        set_block(pos, diode_with_powered(state, info, false), kUpdateClients);
    else if (!is_on && source_on)
        set_block(pos, diode_with_powered(state, info, true), kUpdateClients);
    diode_update_neighbors_in_front(state, pos);
}

// AbstractContainerMenu.getRedstoneSignalFromContainer: how full it is, by the stack sizes of what it holds -
// nothing for nothing, one for anything at all, fifteen for full. `halves`: the stacks of each half, `slots` each.
u32 Game::container_signal(const ItemStack* const* halves, u32 count, u32 slots) {
    float total = 0.0f;
    for (u32 h = 0; h < count; ++h) {
        for (u32 i = 0; i < slots; ++i) {
            const ItemStack& stack = halves[h][i];
            if (stack.empty()) continue;
            // Container.getMaxStackSize(stack): the lesser of the container's 99 and the stack's own.
            total = total + static_cast<float>(stack.count()) / static_cast<float>(std::min<u32>(99, stack.max_stack()));
        }
    }
    total = total / static_cast<float>(count * slots);
    // Mth.lerpDiscrete(total, 0, 15)
    return static_cast<u32>(floor_int(static_cast<double>(total * 14.0f)) + (total > 0.0f ? 1 : 0));
}

// BlockState.getAnalogOutputSignal, of the classes that have one and are here.
i32 Game::analog_output_signal(BlockState state, BlockPos pos, u32 direction) {
    const BlockInfo& info = world::block_info_of(state);
    const u32 off = state - info.first_state;
    switch (info.kind) {
        case block_kind::kShelf: return shelf_output_signal(state, info, pos, direction);  // server/blocks/shelves.cpp
        case block_kind::kChiseledBookshelf: return bookshelf_output_signal(pos);          // server/blocks/bookshelves.cpp
        case block_kind::kJukebox: return jukebox_output_signal(pos);                      // server/blocks/jukeboxes.cpp
        case block_kind::kLectern: return lectern_output_signal(state, pos);               // server/blocks/lecterns.cpp
        case block_kind::kGolemStatue: return statue_output_signal(state, info);           // server/blocks/statues.cpp
        case block_kind::kCauldron: return cauldron_output_signal(state);                  // server/blocks/cauldrons.cpp
        case block_kind::kDetectorRail: return detector_rail_output(state, info, pos);     // server/redstone/rails.cpp
        case block_kind::kCreakingHeart: return heart_analog_signal(state, pos);           // server/blocks/creaking_hearts.cpp
        case block_kind::kSculkSensor: return sensor_output_signal(state, pos);            // server/blocks/sculk_sensors.cpp
        case block_kind::kBeehive: return off % 6;  // BeehiveBlock: its honey_level (server/blocks/hives.cpp)
        case block_kind::kCommandBlock: {           // CommandBlock: its SuccessCount (server/blocks/command_blocks.cpp)
            const CommandBlockState* c = command_block_at(pos);
            return c ? c->success : 0;  // "commandBlockEntity.getCommandBlock().getSuccessCount()": as many as there are
        }
        case block_kind::kChest: {  // ChestBlock.getContainer(.., false): both halves of a double one - and none of a chest that
                                    // is blocked
            const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
            if (!ref || (ref->data & kOpaqueBlockEntity)) return 0;
            const auto blocked = [&](BlockPos at) {
                return (st::kFlags[world_.block(at.x, at.y + 1, at.z)] & st::kRedstoneConductor) != 0;
            };
            const ItemStack* halves[2] = {chests_[ref->data].items, nullptr};
            u32 count = 1;
            if (blocked(pos)) return 0;
            if (has_loot_table(ref->data) && !unpack_loot(ref->data)) return 0;
            BlockPos other;
            if (chest_other_half(state, pos, other)) {
                const world::BlockEntityRef* second = world_.block_entity(other.x, other.y, other.z);
                if (!second || (second->data & kOpaqueBlockEntity) || blocked(other)) return 0;
                if (has_loot_table(second->data) && !unpack_loot(second->data)) return 0;
                // (DoubleBlockCombiner: the first is the one whose `type` is right - the left half as one looks at it.)
                const bool first_is_this = (off / props::chest::kTypeStride % 3) == 2;
                halves[first_is_this ? 1 : 0] = chests_[second->data].items;
                halves[first_is_this ? 0 : 1] = chests_[ref->data].items;
                count = 2;
            }
            return container_signal(halves, count, Chest::kSlots);
        }
        case block_kind::kBarrel:
        case block_kind::kShulkerBox:
        case block_kind::kBrewingStand:
        case block_kind::kDecoratedPot:
        case block_kind::kHopper:
        case block_kind::kDropper:
        case block_kind::kDispenser: {  // getRedstoneSignalFromBlockEntity: of as many stacks as it holds
            const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
            if (!ref || (ref->data & kOpaqueBlockEntity)) return 0;
            if (has_loot_table(ref->data) && !unpack_loot(ref->data)) return 0;
            const ItemStack* half = chests_[ref->data].items;
            return container_signal(&half, 1, container_size(info.kind));
        }
        case block_kind::kFurnace: {
            const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
            if (!ref || (ref->data & kOpaqueBlockEntity)) return 0;
            const ItemStack* half = furnaces_[ref->data].items;
            return container_signal(&half, 1, Furnace::kSlots);
        }
        case block_kind::kCrafter: {  // CrafterBlockEntity.getRedstoneSignal: the slots that hold something or are shut
            const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
            if (!ref || (ref->data & kOpaqueBlockEntity)) return 0;
            const Chest& crafter = chests_[ref->data];
            u32 count = 0;
            for (u32 i = 0; i < 9; ++i) count += !crafter.items[i].empty() || (crafter.disabled >> i & 1);
            return count;
        }
        case block_kind::kCake: return (7 - off) * 2;  // CakeBlock.getOutputSignal: by its bites (its one property)
        case block_kind::kCandleCake: return 14;       // CakeBlock.FULL_CAKE_SIGNAL
        case block_kind::kComposter: return off;       // its level
        case block_kind::kEndPortalFrame: return off / props::end_portal_frame::kEyeStride == 0 ? 15 : 0;  // with an eye
        case block_kind::kRespawnAnchor:  // RespawnAnchorBlock.getScaledChargeLevel(state, 15)
            return static_cast<u32>(floor_int(static_cast<double>(static_cast<float>(off) / 4.0f * 15.0f)));
        case block_kind::kCopperBulb: return off / props::copper_bulb::kLitStride == 0 ? 15 : 0;  // lit
        default: return 0;
    }
}

void Game::container_changed(BlockPos pos) {
    const BlockState state = world_.block(pos.x, pos.y, pos.z);
    // ShelfBlockEntity.setChanged: "sendBlockUpdated" besides - what it holds is seen.
    if (UNLIKELY(world::block_info_of(state).kind == block_kind::kShelf)) {
        show_shelf(pos);
        world_.block_changed(pos.x, pos.y, pos.z);
    }
    // (A decorated pot's tag has its stack too - but nobody is told of a stack that went in or out: the chunk's.)
    if (UNLIKELY(world::block_info_of(state).kind == block_kind::kDecoratedPot)) show_pot(pos);
    if (UNLIKELY(world::block_info_of(state).kind == block_kind::kCampfire)) show_items(pos);  // (the same)
    if (!world::is_air(state)) update_neighbour_for_output_signal(pos, world::block_of(state));
}

u32 Game::new_gadget(BlockPos pos) {
    u32 data;
    if (!gadget_free_.empty()) {
        data = gadget_free_.back();
        gadget_free_.pop_back();
    } else {
        data = static_cast<u32>(gadgets_.size());
        gadgets_.emplace_back();
    }
    gadgets_[data] = {};
    gadgets_[data].alive = true;
    gadgets_[data].x = pos.x, gadgets_[data].y = pos.y, gadgets_[data].z = pos.z;
    // A sculk catalyst's hears a death (server/blocks/sculk.cpp; free_block_entity takes it out).
    const u32 kind = world::block_info_of(world_.block(pos.x, pos.y, pos.z)).kind;
    if (kind == gen::block_kind::kSculkCatalyst)
        listeners_.add(Listeners::kCatalysts, data, pos.x, pos.y, pos.z, kCatalystRadius, kCatalystRadius * kCatalystRadius);
    if (ear_kind(kind)) new_ear(data, world::block_info_of(world_.block(pos.x, pos.y, pos.z)));  // (server/vibrations.cpp)
    // Potent sulfur's ticks (server/blocks/geysers.cpp), and its countdown: none drawn yet ("waitingCountdown = -1").
    if (kind == gen::block_kind::kBeacon) new_beacon(data);               // (server/blocks/beacons.cpp)
    if (kind == gen::block_kind::kVault) new_vault(data);                 // (server/blocks/vaults.cpp)
    if (kind == gen::block_kind::kBeehive) new_hive(data);                // (server/blocks/hives.cpp)
    if (kind == gen::block_kind::kSpawner) new_spawner(data);             // (server/blocks/spawners.cpp)
    if (kind == gen::block_kind::kTrialSpawner) new_trial_spawner(data);  // (server/blocks/trial_spawners.cpp)
    if (kind == gen::block_kind::kEndGateway) new_gateway(data);          // (server/blocks/portal_blocks.cpp)
    if (kind == gen::block_kind::kCreakingHeart) new_heart(data);         // (server/blocks/creaking_hearts.cpp)
    if (kind == gen::block_kind::kCommandBlock) new_command_block(data, world_.block(pos.x, pos.y, pos.z));
    if (kind == gen::block_kind::kPotentSulfur) {
        gadgets_[data].value = -1;
        geysers_.push_back(data);
    }
    return data;
}

// ---------------------------------------------------------------------------- the observer

// ObserverBlock.updateNeighborsInFront: out of its back.
void Game::observer_update_neighbors_in_front(BlockState state, BlockPos pos) {
    const u32 facing = observer_facing(state);
    const BlockPos behind = step(pos, world::opposite(facing));
    const u32 block = world::block_of(state);
    neighbor_changed_at(behind, block);
    update_neighbors_at_except(behind, block, facing);
}

// ---------------------------------------------------------------------------- their hooks

void Game::redstone_neighbor_changed(BlockState state, const BlockInfo& info, BlockPos pos, u32 source_block) {
    switch (info.kind) {
        case block_kind::kRedstoneTorch:
        case block_kind::kRedstoneWallTorch:  // RedstoneTorchBlock.neighborChanged: what it shows is wrong - two ticks on it is
                                              // put right
            if (torch_lit(state, info) == torch_has_signal(state, info, pos) && !will_tick_this_tick(pos, state))
                schedule_tick(pos, state, kTorchToggleDelay);
            break;
        case block_kind::kRepeater:
        case block_kind::kComparator: diode_neighbor_changed(state, info, pos); break;
        case block_kind::kPiston:
        case block_kind::kPistonHead:
            piston_neighbor_changed(state, info, pos, source_block);
            break;  // server/redstone/pistons.cpp
        case block_kind::kRail:
        case block_kind::kPoweredRail:
        case block_kind::kDetectorRail:
            rail_neighbor_changed(state, info, pos, source_block);
            break;                                                    // server/redstone/rails.cpp
        default: detector_neighbor_changed(state, info, pos); break;  // server/redstone/detectors.cpp
    }
}

BlockState Game::redstone_update(BlockState state, const BlockInfo& info, BlockPos pos, u32 dir, BlockPos neighbour_pos,
                                 BlockState neighbour) {
    (void)neighbour_pos;
    switch (info.kind) {
        case block_kind::kRedstoneTorch:  // BaseTorchBlock.updateShape
            return dir == world::kDown && !can_survive(state, pos) ? world::kAir : state;
        case block_kind::kRedstoneWallTorch:
            return world::opposite(dir) == wall_torch_facing(state, info) && !can_survive(state, pos) ? world::kAir : state;
        case block_kind::kRepeater:  // RepeaterBlock.updateShape: gone with what it lies on; locked by what is at its sides
            if (dir == world::kDown && !(st::kRedstone[neighbour] & st::kRigidTop)) return world::kAir;
            // ("directionToNeighbour.getAxis() != state.getValue(FACING).getAxis()": above and below too)
            if ((dir >> 1) != (diode_facing(state, info) >> 1))
                return repeater_with_locked(state, diode_locked(state, info, pos));
            return state;
        case block_kind::kLever:
        case block_kind::kButton:  // FaceAttachedHorizontalDirectionalBlock.updateShape: gone with what it is on
            return world::opposite(attached_direction(state, info)) == dir && !can_survive(state, pos) ? world::kAir : state;
        case block_kind::kComparator:  // ComparatorBlock.updateShape: gone with what it lies on
            return dir == world::kDown && !(st::kRedstone[neighbour] & st::kRigidTop) ? world::kAir : state;
        case block_kind::kObserver:  // ObserverBlock.updateShape: what it looks at changed - a pulse, two ticks on
            if (observer_facing(state) == dir && !observer_powered(state) && !has_scheduled_tick(pos, state))
                schedule_tick(pos, state, 2);
            return state;
        default: return detector_update(state, info, pos, dir, neighbour);  // server/redstone/detectors.cpp
    }
}

void Game::redstone_placed(BlockState state, const BlockInfo& info, BlockPos pos, BlockState old) {
    switch (info.kind) {
        case block_kind::kRedstoneTorch:
        case block_kind::kRedstoneWallTorch:
            torch_notify_neighbors(pos, world::block_of(state));
            break;  // RedstoneTorchBlock.onPlace
        case block_kind::kRepeater:
        case block_kind::kComparator: diode_update_neighbors_in_front(state, pos); break;  // DiodeBlock.onPlace
        case block_kind::kObserver:  // ObserverBlock.onPlace: one that comes powered and has no tick to end it is not
            if (world::block_of(old) == world::block_of(state)) break;
            if (observer_powered(state) && !has_scheduled_tick(pos, state)) {
                const BlockState off = observer_with_powered(state, false);
                set_block(pos, off, kUpdateClients | kUpdateKnownShape);
                observer_update_neighbors_in_front(off, pos);
            }
            break;
        case block_kind::kRail:
        case block_kind::kPoweredRail:
        case block_kind::kDetectorRail: rail_placed(state, info, pos, old); break;  // server/redstone/rails.cpp
        default: detector_placed(state, info, pos, old); break;                     // server/redstone/detectors.cpp
    }
}

void Game::redstone_removed(BlockState old, const BlockInfo& info, BlockPos pos, bool moved) {
    switch (info.kind) {
        case block_kind::kWire: wire_removed(old, pos, moved); break;
        case block_kind::kRedstoneTorch:
        case block_kind::kRedstoneWallTorch:
            if (!moved) torch_notify_neighbors(pos, world::block_of(old));
            break;
        case block_kind::kRepeater:
        case block_kind::kComparator:
            if (!moved) diode_update_neighbors_in_front(old, pos);
            break;
        case block_kind::kLever:
        case block_kind::kButton:  // LeverBlock / ButtonBlock.affectNeighborsAfterRemoval: one that was on
            if (!moved && (old - info.first_state) % 2 == 0) switch_update_neighbours(old, info, pos);
            break;
        case block_kind::kObserver:  // ObserverBlock.affectNeighborsAfterRemoval (moved or not)
            if (observer_powered(old) && has_scheduled_tick(pos, old))
                observer_update_neighbors_in_front(observer_with_powered(old, false), pos);
            break;
        case block_kind::kRail:
        case block_kind::kPoweredRail:
        case block_kind::kDetectorRail: rail_removed(old, info, pos, moved); break;  // server/redstone/rails.cpp
        default: detector_removed(old, info, pos, moved); break;                     // server/redstone/detectors.cpp
    }
}

void Game::tick_redstone(BlockState state, const BlockInfo& info, BlockPos pos) {
    switch (info.kind) {
        case block_kind::kRedstoneTorch:
        case block_kind::kRedstoneWallTorch: tick_redstone_torch(state, info, pos); break;
        case block_kind::kRepeater: tick_diode(state, info, pos); break;
        case block_kind::kComparator: comparator_refresh_output(state, info, pos); break;  // ComparatorBlock.tick
        case block_kind::kButton:  // ButtonBlock.tick -> checkPressed: it comes back, unless an arrow holds it in
            if ((state - info.first_state) % 2 != 0) break;
            button_check_pressed(state, info, pos);
            break;
        case block_kind::kObserver:  // ObserverBlock.tick: on for two ticks, then off - and its back hears of both
            if (observer_powered(state)) {
                set_block(pos, observer_with_powered(state, false), kUpdateClients);
            } else {
                set_block(pos, observer_with_powered(state, true), kUpdateClients);
                schedule_tick(pos, state, 2);
            }
            observer_update_neighbors_in_front(state, pos);
            break;
        default: tick_detector(state, info, pos); break;  // server/redstone/detectors.cpp
    }
}

}  // namespace server
