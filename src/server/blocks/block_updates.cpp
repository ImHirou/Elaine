// SPDX-License-Identifier: GPL-3.0-or-later
// A block changes - and what follows from it: the blocks around it hear of it and take the
// shape they have beside it, ticks that were asked for come due, and the random ticks fall.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   Level.setBlock, LevelChunk.setBlockState (what a change does, and in which order)
//   CollectingNeighborUpdater (addAndRun, runUpdates, its four kinds of update), NeighborUpdater
//   (UPDATE_ORDER, executeShapeUpdate, executeUpdate), BlockBehaviour.UPDATE_SHAPE_ORDER,
//   BlockStateBase.updateNeighbourShapes, Block.updateOrDestroy / updateFromNeighbourShapes
//   Level.destroyBlock / removeBlock, Block.dropResources / popResource, ServerLevel.levelEvent
//   ServerLevel.tick (tickTime, then blockTicks.tick), tickBlock; LevelTicks is world/ticks.hpp
//   (the fluids' ticks, which run next, and what a fluid does are server/blocks/fluids.cpp)
//   ServerChunkCache.tickChunks, ServerLevel.tickChunk, Level.getBlockRandomPos (random ticks; what
//   falls and freezes ahead of them is server/precipitation.cpp, lightning server/lightning.cpp)
// and, for the blocks that have a part in any of it:
//   SnowyBlock, SpreadingSnowyBlock (grass, mycelium), NyliumBlock, ChangeOverTimeBlock /
//   WeatheringCopper, BuddingAmethystBlock, AmethystClusterBlock, BaseTorchBlock, WallTorchBlock,
//   RedstoneLampBlock, FallingBlock, ConcretePowderBlock, TntBlock, ChestBlock, CopperChestBlock,
//   BarrelBlock, VegetationBlock and what is one, LiquidBlock, SpongeBlock, WetSpongeBlock (their
//   hooks; what the last three do is server/blocks/fluids.cpp), SimpleWaterloggedBlock's part of
//   updateShape (the tick of the water in a block that holds it)
// The blocks whose state is their shape - stairs, fences, panes, walls, lanterns, mushroom
// blocks - answer updateShape in server/blocks/block_shapes.cpp.
//
// The order is the point. A neighbour update is not run where it is made: it is put on a stack,
// and what an update makes while it runs is run before what was waiting (depth first, in the
// order made). Redstone - and every machine players build out of blocks that react to each
// other - is that order, so it is kept as it is: records on a stack instead of vanilla's
// objects, and nothing else changed.
//
// A block of a class that is not ported has no hook here (state::kHooks is empty for it): an
// imported world's lever or lava is told of a change and does nothing, as it does nothing else.
//
// What is NOT here:
//   * comparators (Level.updateNeighbourForOutputSignal, affectNeighborsAfterRemoval of the
//     containers), redstone wire's updateIndirectNeighbourShapes: there are none.
#include "base/log.hpp"
#include "server/game.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace block_flag = world::block_flag;
namespace props = proto::gen::props;
namespace st = world::state;

namespace {

constexpr double kLevelEventRange = 64.0;      // ServerLevel.levelEvent
constexpr u64 kPopPickupDelay = 10;            // ItemEntity.setDefaultPickUpDelay
constexpr i32 kFallDelay = 2;                  // FallingBlock.getDelayAfterPlace
constexpr i32 kLampOffDelay = 4;               // RedstoneLampBlock.neighborChanged
constexpr float kWeatherChance = 0.05688889f;  // ChangeOverTimeBlock.changeOverTime
constexpr i32 kWeatherScan = 4;                // ChangeOverTimeBlock.SCAN_DISTANCE

// NeighborUpdater.UPDATE_ORDER and BlockBehaviour.UPDATE_SHAPE_ORDER: not the same order.
constexpr u8 kNeighborOrder[6] = {world::kWest, world::kEast, world::kDown, world::kUp, world::kNorth, world::kSouth};
constexpr u8 kShapeOrder[6] = {world::kWest, world::kEast, world::kNorth, world::kSouth, world::kDown, world::kUp};

BlockPos step(BlockPos p, u32 dir) { return {p.x + world::kStepX[dir], p.y + world::kStepY[dir], p.z + world::kStepZ[dir]}; }

// ---- AmethystClusterBlock's state: facing (north, east, south, west, up, down), waterlogged.
// The four blocks of the family share the layout (mcgen checks each).
namespace cluster = props::amethyst_cluster;
constexpr u8 kClusterFacing[6] = {world::kNorth, world::kEast, world::kSouth, world::kWest, world::kUp, world::kDown};
constexpr u8 kClusterIndex[6] = {5, 4, 0, 2, 3, 1};  // by Direction
u32 cluster_facing(BlockState s, const world::BlockInfo& info) {
    return kClusterFacing[(s - info.first_state) / cluster::kFacingStride];
}
BlockState cluster_state(u32 first, u32 facing, bool waterlogged) {
    return static_cast<BlockState>(first + kClusterIndex[facing] * cluster::kFacingStride + (waterlogged ? 0 : 1));
}
// WallTorchBlock's: facing (north, south, west, east) - Direction's own order.
u32 wall_torch_facing(BlockState s, const world::BlockInfo& info) { return world::kNorth + (s - info.first_state); }
// RedstoneLampBlock's: lit (true, false).
bool lamp_lit(BlockState s) { return s == props::redstone_lamp::kFirst; }
BlockState lamp_state(bool lit) { return static_cast<BlockState>(props::redstone_lamp::kFirst + (lit ? 0 : 1)); }

}  // namespace

// ---------------------------------------------------------------------------- a block is set

// Level.setBlock(pos, state, flags, updateLimit), with LevelChunk.setBlockState inside it: the
// state is stored (world::Dimension: heightmaps, light, the change for the clients); the block
// entity of the block that went goes, and spills what it held; the new block is told it was
// placed, and gets its block entity; the six neighbours hear that a block changed beside them;
// and each of them takes the shape it has beside the new block. Every change of a block the
// game makes goes through here. `flags` are vanilla's (kUpdate*): what a player does is
// kUpdateAll; a command leaves parts of it out.
bool Game::set_block(BlockPos pos, BlockState state, u32 flags, i32 limit) {
    const BlockState old = world_.block(pos.x, pos.y, pos.z);
    if (!world_.set_block(pos.x, pos.y, pos.z, state, (flags & (kUpdateClients | kUpdateUnseen)) != kUpdateUnseen)) return false;
    ++signal_serial_;            // (what dust was told so far it may be told again: wire_memo_)
    DCHECK(!expect_no_change_);  // a section that was counted as having nothing to do did something
    wake_near(pos);              // what lay at rest on it, or beside it
    // ServerLevel.sendBlockUpdated: the mobs whose way goes by it look for their way again.
    if (UNLIKELY(!walkers_.empty()) && (flags & kUpdateClients)) paths_near(pos, old, state);
    const u32 old_block = world::block_of(old), new_block = world::block_of(state);
    const world::BlockInfo& was = world::block_info(old_block);
    const world::BlockInfo& now = world::block_info(new_block);
    // PoiManager.onBlockStateChange: where the portal's blocks are is known without their chunks (server/portals.cpp).
    if (const u32 portal = world::block_of(static_cast<BlockState>(gen::block::kNetherPortal));
        UNLIKELY((old_block == portal) != (new_block == portal)))
        portal_block_changed(pos, new_block == portal);
    // ServerLevel.updatePOIOnBlockStateChange: every point of interest (world/poi.hpp).
    if (UNLIKELY(world::poi::kOfState[old] != world::poi::kOfState[state])) poi_.changed(pos, old, state);
    if (UNLIKELY(now.kind == block_kind::kCauldron && was.kind != block_kind::kCauldron))
        sky_chunks_.add(pos.x >> 4, pos.z >> 4, SkyChunks::kCauldron);
    // ...and where the lightning rods are, by chunk (server/lightning.cpp).
    if (UNLIKELY(now.kind == block_kind::kLightningRod && was.kind != block_kind::kLightningRod))
        note_rod(pos.x >> 4, pos.z >> 4);
    // A block entity that went with the old block: its entry stays (dead, and empty) until the
    // menus that are open on it have been closed.
    u32 gone_kind = block_kind::kPlain, gone = 0;
    // BlockState.shouldChangedStateKeepBlockEntity: a copper chest that becomes another copper
    // chest - weathered, or the block of the chest it joined - is the chest it was ("oldState.is(BlockTags.COPPER_CHESTS)").
    // ...and a copper golem's statue that becomes another (CopperGolemStatueBlock: "oldState.is(COPPER_GOLEM_STATUES)").
    const bool kept = (was.kind == block_kind::kChest && now.kind == block_kind::kChest && copper_chest(now) &&
                       world::is(old, world::tag::block::kCopperChests)) ||
                      (was.kind == block_kind::kGolemStatue && now.kind == block_kind::kGolemStatue &&
                       world::is(old, world::tag::block::kCopperGolemStatues));
    const bool goes = old_block != new_block && !kept && (world::flags_of(old) & st::kBlockEntity);
    if (UNLIKELY(ear_kind(now.kind)) && old_block == new_block) ear_state_changed(pos);  // (does it listen still? again?)
    if (goes) tag_goes(pos);
    if (goes && world_.remove_block_entity(pos.x, pos.y, pos.z, gone)) {
        // BaseContainerBlockEntity.preRemoveSideEffects: Containers.dropContents...
        // ...unless the change says to leave that out: then what it held is gone with it.
        gone_kind = was.kind;
        const bool spill = !(flags & kUpdateSkipContainer);
        if (gone & kOpaqueBlockEntity) {
            // One that is kept as the tag it came with: nobody here knows what it held. It
            // goes with its block and spills nothing.
            free_block_entity(gone_kind, gone);
            gone_kind = block_kind::kPlain;
        } else if (chest_kind(gone_kind)) {
            chests_[gone].alive = false;  // ChestBlockEntity.stopOpen does nothing for a removed chest
            // (Containers.dropContents asks the chest for each stack: one that is still to be filled is filled first)
            // (ShulkerBoxBlockEntity.preRemoveSideEffects does nothing: what a shulker box holds goes with its item,
            // or with the block.)
            // (JukeboxBlockEntity.preRemoveSideEffects is popOutTheItem, and its setRemoved is heard:
            // server/blocks/jukeboxes.cpp.) (LecternBlockEntity.preRemoveSideEffects lays its book on top of it:
            // server/blocks/lecterns.cpp.)
            const bool spills = spill && gone_kind != block_kind::kShulkerBox && gone_kind != block_kind::kJukebox &&
                                gone_kind != block_kind::kLectern;
            if (spills) unpack_loot(gone, true, container_size(gone_kind));
            if (spills) drop_contents(pos, chests_[gone].items, container_size(gone_kind));
            if (gone_kind == block_kind::kJukebox) jukebox_removed(gone, spill);
            if (gone_kind == block_kind::kLectern && spill) lectern_removed(gone, old, pos);
        } else if (gone_kind == block_kind::kFurnace) {
            furnaces_[gone].alive = false;
            if (spill) drop_contents(pos, furnaces_[gone].items, Furnace::kSlots);
            // AbstractFurnaceBlockEntity.preRemoveSideEffects: ...and the experience it owes, out of the middle of its block.
            if (spill) pop_furnace_experience(furnaces_[gone], pos.x + 0.5, pos.y + 0.5, pos.z + 0.5);
        } else if (sign_kind(gone_kind) || gone_kind == block_kind::kConduit || gadget_kind(gone_kind) ||
                   gone_kind == block_kind::kMovingPiston) {
            // CreakingHeartBlockEntity.preRemoveSideEffects: its creaking falls to pieces with it.
            if (UNLIKELY(gone_kind == block_kind::kCreakingHeart) && spill) remove_protector(gone, nullptr);
            // Nothing to spill, nobody to tell: gone at once. (PistonMovingBlockEntity.preRemoveSideEffects is its
            // finalTick, which finds another block where it was and only ends.)
            // (SculkShriekerBlockEntity.preRemoveSideEffects: one that shrieks is answered at once.)
            if (UNLIKELY(gone_kind == block_kind::kSculkShrieker) && spill) shrieker_gone(gone, old, pos);
            free_block_entity(gone_kind, gone);
            gone_kind = block_kind::kPlain;
        }
    }
    // BlockState.affectNeighborsAfterRemoval: the block that went tells what it powered, or what read it.
    // (LevelChunk.setBlockState: "if (blockChanged || newBlock instanceof BaseRailBlock) ... if ((flags & 1) != 0
    // || movedByPiston)" - and nothing more of this change if that left another block here.)
    const bool moved = (flags & kUpdateMoveByPiston) != 0;
    bool still = true;
    if (old_block != new_block && ((flags & kUpdateNeighbors) || moved) && (st::kHooks[old] & st::kHookRemoved)) {
        affect_neighbors_after_removal(old, pos, moved);
        still = world::block_of(world_.block(pos.x, pos.y, pos.z)) == new_block;
    }
    if (still && !(flags & kUpdateSkipOnPlace)) {
        placing_moved_ = moved;
        on_place(state, pos, old);
    }
    // EntityBlock.newBlockEntity - if the block is still the one that was set, and has none yet.
    if (still && old_block != new_block &&
        (chest_kind(now.kind) || now.kind == block_kind::kFurnace || sign_kind(now.kind) || now.kind == block_kind::kConduit ||
         gadget_kind(now.kind)) &&
        world::block_of(world_.block(pos.x, pos.y, pos.z)) == new_block && !(kept && world_.block_entity(pos.x, pos.y, pos.z))) {
        const u32 data = chest_kind(now.kind)               ? new_chest(pos)
                         : sign_kind(now.kind)              ? new_sign(pos)
                         : now.kind == block_kind::kConduit ? new_conduit(pos)
                         : gadget_kind(now.kind)            ? new_gadget(pos)
                                                            : new_furnace(pos, cooker_of(now.block_entity));
        world_.add_block_entity(pos.x, pos.y, pos.z, now.block_entity, data);
        if (sign_kind(now.kind)) show_sign(data);  // (what a client is shown of it: an empty sign's text)
        if (shown_gadget(now.kind)) show_decor(pos);
        if (now.kind == block_kind::kShelf) show_shelf(pos);       // (ShelfBlockEntity.getUpdateTag is never empty)
        if (now.kind == block_kind::kCampfire) show_items(pos);    // (nor is CampfireBlockEntity's)
        if (now.kind == block_kind::kDecoratedPot) show_pot(pos);  // (an empty tag, which goes out all the same)
    }
    // Back in Level.setBlock: the rest happens only if the block is what was asked for - onPlace
    // may have made it something else, with a setBlock of its own (a TNT that went off).
    if (still && world_.block(pos.x, pos.y, pos.z) == state) {
        if (flags & kUpdateNeighbors) {
            update_neighbors_at(pos, old_block);
            // ("if (blockState.hasAnalogOutputSignal()) updateNeighbourForOutputSignal(pos, block)")
            if (st::kRedstone[state] & st::kAnalogOutput) update_neighbour_for_output_signal(pos, new_block);
        }
        if (!(flags & kUpdateKnownShape) && limit > 0) {
            const u32 shape_flags = flags & ~(kUpdateNeighbors | kUpdateSuppressDrops);
            update_indirect_neighbour_shapes(old, pos, shape_flags, limit - 1);
            update_neighbour_shapes(state, pos, shape_flags, limit - 1);
            update_indirect_neighbour_shapes(state, pos, shape_flags, limit - 1);
        }
    }
    if (gone_kind != block_kind::kPlain) {
        // In vanilla a menu finds its container gone at its player's next tick: it shows the
        // slots that emptied, then closes (stillValid). Here that happens now, once the
        // neighbours have heard of the change - the other half of a double chest is a chest of
        // its own by the time its lid is heard to fall.
        close_menus_on(gone_kind, gone);
        free_block_entity(gone_kind, gone);
    }
    return true;
}

// Level.removeBlock(pos, false): what stays is the block of the fluid the state held.
bool Game::remove_block(BlockPos pos) {
    return set_block(pos, static_cast<BlockState>(st::fluid_legacy_of(world_.block(pos.x, pos.y, pos.z))));
}

// Level.destroyBlock(pos, dropResources, `by`, updateLimit): the block breaks by itself, or by whom `by` names - whoever
// is near sees and hears it, it drops what its loot table gives no tool, and that one or nobody (Block.dropResources:
// server/items/loot.cpp; snow and a chorus flower drop nothing where there is nobody), and is gone.
bool Game::break_block(BlockPos pos, bool drop, i32 limit, u32 by) {
    const BlockState state = world_.block(pos.x, pos.y, pos.z);
    if (world::is_air(state)) return false;
    const u32 breaker = by == kNone ? kNone : ents_.slot[by];  // (what comes out of a block is an entity: rows move)
    spawn_destroy_particles(pos, state);
    if (drop) {
        if (UNLIKELY(breaker != kNone) && world::block_info_of(state).kind == block_kind::kBeehive)
            hive_broken_by(pos, state, breaker);  // BeehiveBlock.getDrops (server/blocks/hives.cpp)
        drop_resources(state, pos, {}, breaker != kNone, breaker == kNone ? kNone : ents_.by_slot(breaker));
    }
    if (!set_block(pos, static_cast<BlockState>(st::fluid_legacy_of(state)), kUpdateAll, limit)) return false;
    game_event(events::kBlockDestroy, pos, breaker == kNone ? kNone : ents_.by_slot(breaker), state);
    return true;
}

// Block.spawnDestroyParticles(level, pos, state): whoever is near sees and hears a block break
// that breaks by itself - by the event of its class (StrawBedBlock has its own).
void Game::spawn_destroy_particles(BlockPos pos, BlockState state) {
    const world::BlockInfo& info = world::block_info_of(state);
    // (BaseFireBlock.spawnDestroyByEntityParticles is empty: a fire that goes is not seen to break.)
    if (info.kind == block_kind::kFire || info.kind == block_kind::kSoulFire) return;
    level_event(info.kind == block_kind::kBed ? info.alt[2] : kLevelEventDestroyBlock, pos, static_cast<i32>(state));
}

// Block.popResource: near the middle of the block, tossed up.
void Game::pop_resource(BlockPos pos, ItemStack stack) {
    if (!block_drops_) return;
    const double x = pos.x + 0.5 + (random_double() * 0.5 - 0.25);
    const double y = pos.y + 0.5 + (random_double() * 0.5 - 0.25) - 0.125;
    const double z = pos.z + 0.5 + (random_double() * 0.5 - 0.25);
    spawn_item(std::move(stack), x, y, z, kPopPickupDelay);
}

// Block.popResourceFromFace: out of a face of the block, and away from it - half an item beyond the
// face, anywhere along the other two axes. (An item is a quarter of a block each way.)
void Game::pop_resource_from_face(BlockPos pos, u32 face, ItemStack stack) {
    if (!block_drops_) return;
    const i32 sx = world::kStepX[face], sy = world::kStepY[face], sz = world::kStepZ[face];
    const auto between = [&](double lo, double hi) { return lo + random_double() * (hi - lo); };  // Mth.nextDouble
    const double x = pos.x + 0.5 + (sx == 0 ? between(-0.25, 0.25) : sx * (0.5 + 0.125));
    const double y = pos.y + 0.5 + (sy == 0 ? between(-0.25, 0.25) : sy * (0.5 + 0.125)) - 0.125;
    const double z = pos.z + 0.5 + (sz == 0 ? between(-0.25, 0.25) : sz * (0.5 + 0.125));
    const double vx = sx == 0 ? between(-0.1, 0.1) : sx * 0.1;
    const double vy = sy == 0 ? between(0.0, 0.1) : sy * 0.1 + 0.1;
    const double vz = sz == 0 ? between(-0.1, 0.1) : sz * 0.1;
    spawn_item(std::move(stack), x, y, z, vx, vy, vz, kPopPickupDelay, 0);
}

// ServerLevel.levelEvent(source, type, pos, data): to everyone within 64 blocks - but for the
// player that caused it (`except`), whose client has shown it already.
u32 Game::tell_level_event(u32 type, BlockPos pos, i32 data, u32 except) {
    if (UNLIKELY(!may_be_loud())) return 0;
    scratch_.clear();
    write_packet(scratch_, s_.compression_threshold, cb::LevelEvent{type, pos.x, pos.y, pos.z, data, false});
    const u32 n = static_cast<u32>(players_.size());
    u32 told = 0;
    for (u32 i = 0; i < n; ++i) {
        const double dx = pos.x - ents_.x[i], dy = pos.y - ents_.y[i], dz = pos.z - ents_.z[i];
        if (i != except && dx * dx + dy * dy + dz * dz < kLevelEventRange * kLevelEventRange)
            out(i).append(scratch_.data, scratch_.len), ++told;
    }
    return told;
}

// ---------------------------------------------------------------------------- the neighbours are told

// Level.updateNeighborsAt(pos, block): the six blocks around `pos` hear that it changed.
void Game::update_neighbors_at(BlockPos pos, u32 source_block) {
    add_update({NeighborUpdate::kMulti, kNoSide, 0, false, 0, static_cast<u16>(source_block), pos, {}, 0, 0});
}

// ServerLevel.updateNeighboursOnBlockSet: what a command does about a block it set - the change itself told
// nobody (no UPDATE_NEIGHBORS) - once it has set them all: the block that went says so, the neighbours hear of
// the block that is there now, and so do the comparators that read it.
void Game::update_neighbours_on_block_set(BlockPos pos, BlockState old) {
    const BlockState now = world_.block(pos.x, pos.y, pos.z);
    const u32 block = world::block_of(now);
    if (world::block_of(old) != block && (st::kHooks[old] & st::kHookRemoved)) affect_neighbors_after_removal(old, pos, false);
    update_neighbors_at(pos, block);
    if (st::kRedstone[now] & st::kAnalogOutput) update_neighbour_for_output_signal(pos, block);
}

// NeighborUpdater.updateNeighborsAtExceptFromFacing: ...five of them - not the one in direction `skip`.
void Game::update_neighbors_at_except(BlockPos pos, u32 source_block, u32 skip) {
    add_update({NeighborUpdate::kMulti, static_cast<u8>(skip), 0, false, 0, static_cast<u16>(source_block), pos, {}, 0, 0});
}

// Level.neighborChanged(pos, block, orientation): the block at `pos` alone hears that something changed.
void Game::neighbor_changed_at(BlockPos pos, u32 source_block) {
    add_update({NeighborUpdate::kSimple, kNoSide, 0, false, 0, static_cast<u16>(source_block), pos, {}, 0, 0});
}

// BlockStateBase.updateIndirectNeighbourShapes: of the classes that have one - dust, whose arms reach
// a step up and down to dust that is no neighbour of it (server/redstone/wire.cpp).
void Game::update_indirect_neighbour_shapes(BlockState state, BlockPos pos, u32 flags, i32 limit) {
    constexpr u32 kWireStates = 3 * 3 * 16 * 3 * 3;  // (props::redstone_wire: four sides of three, sixteen powers)
    if (UNLIKELY(static_cast<u32>(state - props::redstone_wire::kFirst) < kWireStates))
        wire_indirect_shapes(state, pos, flags, limit);
}

// BlockBehaviour.affectNeighborsAfterRemoval, for the classes that have one (state::kHookRemoved): what read
// a container hears that it is gone (Containers.updateNeighboursAfterDestroy), what a source powered that
// it is no more.
void Game::affect_neighbors_after_removal(BlockState old, BlockPos pos, bool moved) {
    const world::BlockInfo& info = world::block_info_of(old);
    switch (info.kind) {
        case block_kind::kChest:
        case block_kind::kBarrel:
        case block_kind::kShulkerBox:
        case block_kind::kHopper:
        case block_kind::kDropper:
        case block_kind::kDispenser:
        case block_kind::kCrafter:
        case block_kind::kDecoratedPot:
        case block_kind::kChiseledBookshelf:
        case block_kind::kJukebox:
        case block_kind::kBrewingStand:
        case block_kind::kGolemStatue:  // CopperGolemStatueBlock: what read its pose
        case block_kind::kCreakingHeart:
        case block_kind::kFurnace: update_neighbour_for_output_signal(pos, world::block_of(old)); break;
        case block_kind::kLectern: lectern_gone(old, pos); break;        // server/blocks/lecterns.cpp
        case block_kind::kSculkSensor: sensor_removed(old, pos); break;  // server/blocks/sculk_sensors.cpp
        case block_kind::kShelf:  // ShelfBlock: ...and the shelves beside it are a row without it
            update_neighbour_for_output_signal(pos, world::block_of(old));
            shelf_removed(old, info, pos);
            break;
        // (ChestBlock's the same - a trapped chest's too: what it powered hears of it when its neighbours do.)
        default: redstone_removed(old, info, pos, moved); break;  // server/redstone/redstone.cpp
    }
}

// BlockStateBase.updateNeighbourShapes: each of the six takes the shape it has beside `state`.
void Game::update_neighbour_shapes(BlockState state, BlockPos pos, u32 flags, i32 limit) {
    for (const u32 dir : kShapeOrder)
        add_update({NeighborUpdate::kShape, static_cast<u8>(world::opposite(dir)), 0, false, state, 0, step(pos, dir), pos, flags,
                    limit});
}

// CollectingNeighborUpdater.addAndRun: the first update of a chain is run at once, with
// everything it sets off; one that is made while another runs waits for that one to finish.
void Game::add_update(const NeighborUpdate& update) {
    const bool running = update_count_ > 0;
    const i32 max = s_.max_chained_neighbor_updates;
    const bool too_many = max >= 0 && update_count_ >= static_cast<u32>(max);
    ++update_count_;
    if (!too_many) {
        (running ? update_added_ : update_stack_).push_back(update);
    } else if (update_count_ - 1 == static_cast<u32>(max)) {
        LOG_ERROR("Too many chained neighbor updates. Skipping the rest. First skipped position: %d, %d, %d", update.pos.x,
                  update.pos.y, update.pos.z);
    }
    if (!running) {
        ++signal_serial_;  // (whatever happened since the last updates ran, by whatever way)
        run_updates();
    }
}

// CollectingNeighborUpdater.runUpdates
void Game::run_updates() {
    while (!update_stack_.empty() || !update_added_.empty()) {
        // What the last one made goes on top, the first of it uppermost.
        for (usize i = update_added_.size(); i-- > 0;) update_stack_.push_back(update_added_[i]);
        update_added_.clear();
        const usize top = update_stack_.size() - 1;
        while (update_added_.empty()) {
            if (!run_next(top)) {
                update_stack_.pop_back();
                break;
            }
        }
    }
    update_count_ = 0;
}

// NeighborUpdates.runNext: one step of the update at `at`; true while it has more.
bool Game::run_next(usize at) {
    NeighborUpdate& u = update_stack_[at];  // (nothing below touches the stack: what it makes goes to update_added_)
    switch (u.kind) {
        case NeighborUpdate::kShape: {  // NeighborUpdater.executeShapeUpdate
            const NeighborUpdate s = u;
            const BlockState current = world_.block(s.pos.x, s.pos.y, s.pos.z);
            if (LIKELY(!(st::kHooks[current] & st::kHookShape))) return false;
            // ("if ((updateFlags & 128) != 0 && currentState.is(Blocks.REDSTONE_WIRE)) return")
            if (UNLIKELY(s.flags & kUpdateSkipWireShape) && world::block_info_of(current).kind == block_kind::kWire) return false;
            const BlockState shaped = update_shape(current, s.pos, s.dir, s.from, s.state);
            if (shaped == current) return false;
            // Block.updateOrDestroy: a block that cannot stay breaks, and drops unless told not to.
            if (world::is_air(shaped))
                break_block(s.pos, !(s.flags & kUpdateSuppressDrops), s.limit);
            else
                set_block(s.pos, shaped, s.flags & ~kUpdateSuppressDrops, s.limit);
            return false;
        }
        case NeighborUpdate::kSimple: {
            const BlockPos pos = u.pos;
            const u32 block = u.block;
            neighbor_changed(world_.block(pos.x, pos.y, pos.z), pos, block);
            return false;
        }
        case NeighborUpdate::kFull: {
            const NeighborUpdate f = u;
            told_moved_ = f.moved;
            neighbor_changed(f.state, f.pos, f.block);
            told_moved_ = false;
            return false;
        }
        default: {  // kMulti: the next of the six, in NeighborUpdater.UPDATE_ORDER
            if (u.next < 6 && kNeighborOrder[u.next] == u.dir) ++u.next;  // (the constructor's skip)
            const BlockPos pos = step(u.pos, kNeighborOrder[u.next++]);
            const u32 block = u.block;
            if (u.next < 6 && kNeighborOrder[u.next] == u.dir) ++u.next;
            const bool more = u.next < 6;
            neighbor_changed(world_.block(pos.x, pos.y, pos.z), pos, block);
            return more;
        }
    }
}

// ---------------------------------------------------------------------------- what a block does about it

// BlockBehaviour.neighborChanged, for the classes that have one.
void Game::neighbor_changed(BlockState state, BlockPos pos, u32 source_block) {
    if (LIKELY(!(st::kHooks[state] & st::kHookNeighbor))) return;
    switch (world::block_info_of(state).kind) {
        case block_kind::kTnt:  // TntBlock: a signal beside it sets it off
            if (has_neighbour_signal(pos)) {
                if (prime_tnt(pos, 80, true)) remove_block(pos);
            }
            break;
        case block_kind::kLamp: {  // RedstoneLampBlock: on at once, off four ticks after the signal went
            const bool lit = lamp_lit(state);
            if (lit == has_neighbour_signal(pos)) break;
            if (lit)
                schedule_tick(pos, state, kLampOffDelay);
            else
                set_block(pos, lamp_state(true), kUpdateClients);
            break;
        }
        case block_kind::kLiquid: liquid_changed(state, pos); break;  // LiquidBlock: its fluid is ticked
        case block_kind::kSponge: try_absorb_water(pos); break;       // SpongeBlock: water has come beside it, perhaps
        case block_kind::kFrostedIce:  // FrostedIceBlock: the ice beside it went, and too little is left - it melts
            if (world::block_info(source_block).kind == block_kind::kFrostedIce && fewer_frosted_than(pos, 2)) melt_ice(pos);
            break;
        case block_kind::kGate:
        case block_kind::kTrapdoor:
        case block_kind::kDoor: openable_neighbor_changed(state, pos, source_block); break;  // open while a signal arrives
        case block_kind::kWire: wire_neighbor_changed(state, pos); break;                    // server/redstone/wire.cpp
        case block_kind::kSkull:
        case block_kind::kWallSkull:
            head_neighbor_changed(state, world::block_info_of(state), pos);
            break;                      // server/blocks/heads.cpp
        case block_kind::kBigDripleaf:  // BigDripleafBlock: a signal brings it up again
            if (has_neighbour_signal(pos)) dripleaf_reset_tilt(state, pos);
            break;
        default:
            redstone_neighbor_changed(state, world::block_info_of(state), pos, source_block);
            break;  // server/redstone/redstone.cpp
    }
}

// BlockBehaviour.updateShape: what `state` at `pos` becomes when its neighbour in direction `dir`
// (at `neighbour_pos`) is `neighbour` - for the classes that override it, itself for the others.
// Air: it cannot stay. A block may ask for a tick here (ScheduledTickAccess).
BlockState Game::update_shape(BlockState state, BlockPos pos, u32 dir, BlockPos neighbour_pos, BlockState neighbour) {
    if (!(st::kHooks[state] & st::kHookShape)) return state;
    const world::BlockInfo& info = world::block_info_of(state);
    const BlockState shaped = shape_beside(state, info, pos, dir, neighbour_pos, neighbour);
    // SimpleWaterloggedBlock: a block that holds water asks for the water's tick whenever its shape
    // is asked - every class of them, the first thing it does; but a sign, which looks first
    // whether it can stay, and asks only if it does (SignBlock.updateShape, behind its subclasses').
    if (info.wet_stride && world::fluid_of(state) && !(sign_kind(info.kind) && world::is_air(shaped)))
        schedule_fluid_tick(pos, world::fluid::kWater, fluid_rules(world::fluid::kWaterFamily).tick_delay);
    return shaped;
}

// ...the shape itself, class by class.
BlockState Game::shape_beside(BlockState state, const world::BlockInfo& info, BlockPos pos, u32 dir, BlockPos neighbour_pos,
                              BlockState neighbour) {
    switch (info.kind) {
        case block_kind::kWire: return wire_update_shape(state, pos, dir, neighbour);  // server/redstone/wire.cpp
        case block_kind::kRedstoneTorch:
        case block_kind::kRedstoneWallTorch:
        case block_kind::kRepeater:
        case block_kind::kComparator:
        case block_kind::kLever:
        case block_kind::kButton:
        case block_kind::kObserver:
        case block_kind::kPlate:
        case block_kind::kWeightedPlate:
        case block_kind::kTripwire:
        case block_kind::kTripwireHook:
        case block_kind::kPistonHead:
        case block_kind::kNoteBlock:
            return redstone_update(state, info, pos, dir, neighbour_pos, neighbour);  // server/redstone/diodes.cpp
        case block_kind::kChest: return chest_update_shape(state, dir, neighbour);
        case block_kind::kCampfire: return campfire_update_shape(state, dir, neighbour);  // server/blocks/campfires.cpp
        case block_kind::kBeehive: return hive_update_shape(state, pos, neighbour);       // server/blocks/hives.cpp
        case block_kind::kNetherPortal:
            return nether_portal_update_shape(state, pos, dir, neighbour);  // server/blocks/portal_blocks.cpp
        case block_kind::kSnowy:
        case block_kind::kSpreading:  // SnowyBlock: snowy while what lies on it is snow
            return dir == world::kUp ? info.alt[world::is(neighbour, world::tag::block::kSnow) ? 1 : 0] : state;
        case block_kind::kTorch:  // BaseTorchBlock: it stands on something, or not at all
            return dir == world::kDown && !can_survive(state, pos) ? world::kAir : state;
        case block_kind::kWallTorch:
            return world::opposite(dir) == wall_torch_facing(state, info) && !can_survive(state, pos) ? world::kAir : state;
        // A sign: gone with what it stands on, hangs against or hangs from. (One that hangs
        // between walls stays whatever goes: WallHangingSignBlock has no canSurvive of its own.)
        case block_kind::kSign: return dir == world::kDown && !can_survive(state, pos) ? world::kAir : state;
        case block_kind::kCake:
            return dir == world::kDown && !can_survive(state, pos) ? world::kAir : state;  // CakeBlock.updateShape
        case block_kind::kWallSign:
            return world::opposite(dir) == sign_facing(state) && !can_survive(state, pos) ? world::kAir : state;
        case block_kind::kHangingSign: return dir == world::kUp && !can_survive(state, pos) ? world::kAir : state;
        case block_kind::kAmethystCluster:
            return dir == world::opposite(cluster_facing(state, info)) && !can_survive(state, pos) ? world::kAir : state;
        case block_kind::kBigDripleaf:
        case block_kind::kBigDripleafStem:
            return dripleaf_update(state, info, pos, dir, neighbour);  // server/blocks/dripleaf.cpp
        case block_kind::kPlant:
        case block_kind::kEyeblossom:
        case block_kind::kSegmented:  // VegetationBlock: whatever changes beside it, it looks at what it stands on
        case block_kind::kBerryBush:
        case block_kind::kSmallMushroom:
        case block_kind::kSapling:
        case block_kind::kCrop:
        case block_kind::kStem:
        case block_kind::kSeaPickle:
        case block_kind::kNetherWart: return can_survive(state, pos) ? state : world::kAir;
        case block_kind::kSeagrass:  // SeagrassBlock: a plant, and the water it is asks for its tick while it stays
            if (!can_survive(state, pos)) return world::kAir;
            schedule_fluid_tick(pos, world::fluid::kWater, fluid_rules(world::fluid::kWaterFamily).tick_delay);
            return state;
        case block_kind::kCoralBlock:
        case block_kind::kCoral:
        case block_kind::kCoralWallFan: return coral_update(state, info, pos, dir);  // server/blocks/water_plants.cpp
        case block_kind::kPropagule:
        case block_kind::kLeaves: return tree_update(state, info, pos, dir, neighbour);  // server/blocks/trees.cpp
        case block_kind::kHangingRoots: return dir == world::kUp && !can_survive(state, pos) ? world::kAir : state;
        case block_kind::kAttachedStem:  // AttachedStemBlock: its fruit gone, it is a grown stem again
            if (dir == world::kNorth + static_cast<u32>(state - info.first_state) &&
                world::block_of(neighbour) != world::block_of(info.alt[0]))
                return info.alt[1];
            return can_survive(state, pos) ? state : world::kAir;
        case block_kind::kFarmland:  // FarmlandBlock: under what is solid it is dirt again, a tick on
            if (dir == world::kUp && !farmland_survives(pos)) schedule_tick(pos, state, 1);
            return state;
        case block_kind::kSugarCane:
        case block_kind::kCactus:
        case block_kind::kGrowHead:
        case block_kind::kGrowBody:
        case block_kind::kCocoa:
        case block_kind::kVine:
        case block_kind::kBambooSapling:
        case block_kind::kBamboo:
        case block_kind::kChorusFlower:
        case block_kind::kChorusPlant: return grower_update(state, info, pos, dir, neighbour);  // server/blocks/growers.cpp
        case block_kind::kDoublePlant:
        case block_kind::kTallSeagrass:
        case block_kind::kSmallDripleaf: return double_plant_update(state, info, pos, dir, neighbour);
        case block_kind::kPitcherCrop: return pitcher_crop_update(state, info, pos, dir, neighbour);  // server/blocks/crops.cpp
        case block_kind::kGate:
        case block_kind::kDoor: return openable_update(state, info, pos, dir, neighbour);
        case block_kind::kBed: return bed_update(state, info, dir, neighbour);
        case block_kind::kConcretePowder:  // ConcretePowderBlock: water beside it makes it concrete
            if (touches_water(pos)) return info.alt[0];
            [[fallthrough]];
        case block_kind::kFalling:  // FallingBlock: it looks whether it still lies on something
        case block_kind::kAnvil:
        case block_kind::kBrushable:  // (BrushableBlock.updateShape: the same two ticks)
            schedule_tick(pos, state, kFallDelay);
            return state;
        case block_kind::kLiquid:  // LiquidBlock: a source, or what has one beside it, flows on (server/blocks/fluids.cpp)
            liquid_shape_changed(state, pos, dir, neighbour);
            return state;
        case block_kind::kBubbleColumn:  // BubbleColumnBlock: it looks again whether it is still one
            bubbles_shape_changed(state, pos, dir, neighbour);
            return state;
        case block_kind::kDragonEgg:  // (a FallingBlock that waits five ticks)
            schedule_tick(pos, state, 5);
            return state;
        case block_kind::kCandleCake:  // CandleCakeBlock: gone with what it stands on
            return dir == world::kDown && !can_survive(state, pos) ? world::kAir : state;
        case block_kind::kCarpet:
        case block_kind::kMossyCarpet:
        case block_kind::kLadder:
        case block_kind::kLilyPad:
        case block_kind::kSnowLayer:
        case block_kind::kMultiface:
        case block_kind::kHangingMoss:
        case block_kind::kPath:
        case block_kind::kSporeBlossom:
        case block_kind::kShelfMushroom:
        case block_kind::kScaffolding: return attached_update(state, info, pos, dir, neighbour);  // server/blocks/attached.cpp
        case block_kind::kBanner:
        case block_kind::kWallBanner: return decor_update(state, info, pos, dir);           // server/blocks/heads.cpp
        case block_kind::kFrogspawn: return frogspawn_survives(pos) ? state : world::kAir;  // FrogspawnBlock.updateShape
        case block_kind::kSpeleothem: return speleothem_update(state, info, pos, dir);      // server/blocks/speleothems.cpp
        case block_kind::kPotentSulfur: return potent_sulfur_update(state, pos);            // server/blocks/geysers.cpp
        case block_kind::kBell: return bell_update(state, info, pos, dir);                  // server/blocks/bells.cpp
        case block_kind::kCreakingHeart:  // CreakingHeartBlock.updateShape: it looks in a tick whether it has its logs
            schedule_tick(pos, state, 1);
            return state;
        case block_kind::kFire:
        case block_kind::kSoulFire: return fire_update_shape(state, pos);  // server/blocks/fire.cpp
        default: return shaped_update(state, info, pos, dir, neighbour);   // server/blocks/block_shapes.cpp
    }
}

// Block.updateFromNeighbourShapes: the state as its six neighbours would have it, asked in
// vanilla's order (BlockBehaviour.UPDATE_SHAPE_ORDER: west, east, north, south, down, up).
BlockState Game::update_from_neighbour_shapes(BlockState state, BlockPos pos) {
    for (const u32 dir : kShapeOrder) {
        const BlockPos at = step(pos, dir);
        state = update_shape(state, pos, dir, at, state_for_client(at));
    }
    return state;
}

// BlockBehaviour.onPlace: `state` was put where `old` was.
void Game::on_place(BlockState state, BlockPos pos, BlockState old) {
    if (LIKELY(!(st::kHooks[state] & st::kHookPlace))) return;
    switch (world::block_info_of(state).kind) {
        case block_kind::kTnt:  // TntBlock: next to a redstone signal it goes off at once
            if (world::block_of(old) != world::block_of(state) && has_neighbour_signal(pos)) {
                if (prime_tnt(pos, 80, true)) remove_block(pos);
            }
            break;
        case block_kind::kFalling:
        case block_kind::kAnvil:
        case block_kind::kBrushable:                                                     // (BrushableBlock.onPlace)
        case block_kind::kConcretePowder: schedule_tick(pos, state, kFallDelay); break;  // FallingBlock
        case block_kind::kLiquid: liquid_changed(state, pos); break;                     // LiquidBlock: its fluid is ticked
        case block_kind::kSponge:  // SpongeBlock: it takes up the water around it (not when it was a sponge already)
            if (world::block_of(old) != world::block_of(state)) try_absorb_water(pos);
            break;
        case block_kind::kWetSponge: wet_sponge_placed(pos); break;  // WetSpongeBlock: dry at once where water does not stay
        case block_kind::kCarvedPumpkin:  // CarvedPumpkinBlock: on snow or iron in the right shape it is a golem
            if (world::block_of(old) != world::block_of(state)) try_spawn_golem(pos);
            break;
        case block_kind::kCoral:
        case block_kind::kCoralWallFan: coral_die_tick(state, pos); break;  // a living coral: it looks for water
        case block_kind::kFrostedIce:  // FrostedIceBlock: "scheduleTick(pos, this, Mth.nextInt(random, 60, 120))"
            schedule_tick(pos, state, 60 + static_cast<i32>(random_int(61)));
            break;
        case block_kind::kScaffolding: schedule_tick(pos, state, 1); break;  // ScaffoldingBlock: it looks what holds it
        case block_kind::kDragonEgg:
        case block_kind::kComposter: clicked_placed(state, world::block_info_of(state), pos); break;  // server/blocks/clicked.cpp
        case block_kind::kWire: wire_placed(state, pos, old); break;                                  // server/redstone/wire.cpp
        case block_kind::kTurtleEgg:
        case block_kind::kSnifferEgg:
        case block_kind::kFrogspawn: egg_placed(state, world::block_info_of(state), pos); break;  // server/blocks/eggs.cpp
        case block_kind::kFire:
        case block_kind::kSoulFire: fire_placed(state, pos, old); break;                // server/blocks/fire.cpp
        case block_kind::kPotentSulfur: potent_sulfur_placed(state, pos); break;        // server/blocks/geysers.cpp
        case block_kind::kSculkSensor: sensor_placed(state, pos, old); break;           // server/blocks/sculk_sensors.cpp
        default: redstone_placed(state, world::block_info_of(state), pos, old); break;  // server/redstone/redstone.cpp
    }
}

// BlockBehaviour.canSurvive: may `state` be at `pos`, with what is around it?
bool Game::can_survive(BlockState state, BlockPos pos) const {
    const world::BlockInfo& info = world::block_info_of(state);
    switch (info.kind) {
        case block_kind::kTorch:  // Block.canSupportCenter(level, below, UP)
            return face_sturdy_center_at({pos.x, pos.y - 1, pos.z}, world::kUp);
        case block_kind::kWallTorch: {  // the block behind it has a whole face towards it
            const u32 facing = wall_torch_facing(state, info);
            return face_sturdy_at(step(pos, world::opposite(facing)), facing);
        }
        // StandingSignBlock / WallSignBlock: on, or against, a block that is solid (isSolid).
        case block_kind::kSign: return world::is_solid(state_for_client({pos.x, pos.y - 1, pos.z}));
        case block_kind::kCake: return world::is_solid(state_for_client({pos.x, pos.y - 1, pos.z}));  // CakeBlock.canSurvive
        case block_kind::kWallSign: return world::is_solid(state_for_client(step(pos, world::opposite(sign_facing(state)))));
        // CeilingHangingSignBlock: under a block whose middle holds something (SupportType.CENTER).
        case block_kind::kHangingSign: return face_sturdy_center_at({pos.x, pos.y + 1, pos.z}, world::kDown);
        case block_kind::kAmethystCluster: {
            const u32 facing = cluster_facing(state, info);
            return face_sturdy_at(step(pos, world::opposite(facing)), facing);
        }
        // VegetationBlock.mayPlaceOn of the block below, and LeafLitterBlock.canSurvive: what the
        // plant's class asks is a bit of that state, and the plant says which (state::kSupport).
        case block_kind::kBigDripleaf:
        case block_kind::kBigDripleafStem: return dripleaf_survives(info, pos);  // server/blocks/dripleaf.cpp
        case block_kind::kPlant:
        case block_kind::kEyeblossom:
        case block_kind::kBerryBush:
        case block_kind::kSapling:
        case block_kind::kSeagrass:  // (SeagrassBlock.mayPlaceOn)
        case block_kind::kSegmented: return (st::kSupport[state_for_client({pos.x, pos.y - 1, pos.z})] & info.alt[0]) != 0;
        case block_kind::kCoral:
        case block_kind::kCoralWallFan: return coral_survives(state, info, pos);
        case block_kind::kSeaPickle: return sea_pickle_survives(pos);
        case block_kind::kCandle:  // CandleBlock.canSurvive: Block.canSupportCenter(level, below, UP)
            return face_sturdy_center_at({pos.x, pos.y - 1, pos.z}, world::kUp);
        case block_kind::kCandleCake: return world::is_solid(state_for_client({pos.x, pos.y - 1, pos.z}));
        case block_kind::kCarpet:
        case block_kind::kMossyCarpet:
        case block_kind::kLadder:
        case block_kind::kLilyPad:
        case block_kind::kSnowLayer:
        case block_kind::kMultiface:
        case block_kind::kHangingMoss:
        case block_kind::kPath:
        case block_kind::kSporeBlossom:
        case block_kind::kShelfMushroom:
        case block_kind::kScaffolding: return attached_survives(state, info, pos);  // server/blocks/attached.cpp
        case block_kind::kBanner:
        case block_kind::kWallBanner: return decor_survives(state, info, pos);  // server/blocks/heads.cpp
        case block_kind::kFrogspawn: return frogspawn_survives(pos);
        case block_kind::kSpeleothem: return speleothem_survives(state, info, pos);
        case block_kind::kBell: return bell_survives(state, pos);  // server/blocks/bells.cpp
        case block_kind::kFire:
        case block_kind::kSoulFire: return fire_survives(state, pos);  // server/blocks/fire.cpp
        case block_kind::kBubbleColumn: return bubbles_survive(pos);
        case block_kind::kPropagule: return propagule_survives(state, info, pos);
        case block_kind::kHangingRoots:  // HangingRootsBlock.canSurvive: under a whole face
            return face_sturdy_at({pos.x, pos.y + 1, pos.z}, world::kDown);
        case block_kind::kNetherWart:  // NetherWartBlock.mayPlaceOn
            return (st::kGrow[state_for_client({pos.x, pos.y - 1, pos.z})] & st::kSupportsNetherWart) != 0;
        case block_kind::kCrop: return crop_survives(info, pos);
        case block_kind::kStem:
        case block_kind::kAttachedStem:  // StemBlock / AttachedStemBlock.mayPlaceOn
            return world::is(state_for_client({pos.x, pos.y - 1, pos.z}), info.alt[0] == gen::block::kPumpkin
                                                                              ? world::tag::block::kSupportsPumpkinStem
                                                                              : world::tag::block::kSupportsMelonStem);
        case block_kind::kFarmland: return farmland_survives(pos);
        case block_kind::kDoublePlant:
        case block_kind::kTallSeagrass:
        case block_kind::kSmallDripleaf: return double_plant_can_survive(state, info, pos);
        case block_kind::kPitcherCrop: return pitcher_crop_survives(state, info, pos);
        case block_kind::kDoor: return door_can_survive(state, info, pos);
        case block_kind::kWire: return wire_survives(pos);
        case block_kind::kRedstoneTorch:
        case block_kind::kRedstoneWallTorch:
        case block_kind::kRepeater:
        case block_kind::kComparator:
        case block_kind::kLever:
        case block_kind::kButton:
        case block_kind::kPlate:
        case block_kind::kWeightedPlate:
        case block_kind::kPistonHead:
        case block_kind::kTripwireHook: return redstone_survives(state, info, pos);  // server/redstone/switches.cpp
        case block_kind::kLantern: {  // LanternBlock: Block.canSupportCenter of what it hangs from or stands on
            if ((state - info.first_state) / props::lantern::kHangingStride != 0)  // (hanging: true, false)
                return face_sturdy_center_at({pos.x, pos.y - 1, pos.z}, world::kUp);
            const BlockState above = state_for_client({pos.x, pos.y + 1, pos.z});
            return !(st::kConnect[above] & st::kUnstableBottomCenter) && world::face_sturdy_center(above, world::kDown);
        }
        default: return grower_survives(state, info, pos);  // server/blocks/growers.cpp
    }
}

// ConcretePowderBlock.touchesLiquid: water on one of its sides, not held off by a whole face -
// written as vanilla has it, with the block it looks at before it has moved there (the block
// below counts only when the powder's own place holds water).
bool Game::touches_water(BlockPos pos) const {
    BlockPos test = pos;
    for (u32 dir = 0; dir < 6; ++dir) {  // Direction.values()
        BlockState there = state_for_client(test);
        if (dir == world::kDown && !world::holds_water(there)) continue;
        test = step(pos, dir);
        there = state_for_client(test);
        if (world::holds_water(there) && !world::face_sturdy(there, world::opposite(dir))) return true;
    }
    return false;
}

// ---------------------------------------------------------------------------- scheduled ticks

// ServerLevel.tick: blockTicks.tick(gameTime, 65536, this::tickBlock).
void Game::run_block_ticks() {
    world::LevelTicks& ticks = world_.block_ticks();
    ticks.collect(static_cast<i64>(time_));
    world::LevelTicks::Due due;
    while (ticks.next(due)) {
        const BlockState state = world_.block(due.x, due.y, due.z);
        if (world::block_of(state) != due.type) continue;  // tickBlock: the block is another one by now
        tick_block(state, {due.x, due.y, due.z});
    }
    ticks.finish();
}

// BlockBehaviour.tick, for the classes that have one.
void Game::tick_block(BlockState state, BlockPos pos) {
    if (!(st::kHooks[state] & st::kHookTick)) return;
    switch (world::block_info_of(state).kind) {
        case block_kind::kChest:
        case block_kind::kEnderChest:
        case block_kind::kBarrel: recheck_chest(pos); break;         // ChestBlock / BarrelBlock / EnderChestBlock: recheckOpen
        case block_kind::kLectern: tick_lectern(state, pos); break;  // server/blocks/lecterns.cpp
        case block_kind::kLamp:                                      // RedstoneLampBlock
            if (lamp_lit(state) && !has_neighbour_signal(pos)) set_block(pos, lamp_state(false), kUpdateClients);
            break;
        case block_kind::kFalling:
        case block_kind::kConcretePowder:  // FallingBlock: nothing under it - it falls
            if ((st::kHooks[state_for_client({pos.x, pos.y - 1, pos.z})] & st::kFallThrough) && pos.y >= world_.min_y())
                fall(pos, state);
            break;
        case block_kind::kAnvil:  // ...and AnvilBlock.falling: it hurts what it comes down on, two a block and forty at most
            if ((st::kHooks[state_for_client({pos.x, pos.y - 1, pos.z})] & st::kFallThrough) && pos.y >= world_.min_y()) {
                if (const u32 slot = fall(pos, state); slot != kNone) {
                    falling_[slot].hurts = true;
                    falling_[slot].damage_per_distance = 2.0f;
                    falling_[slot].damage_max = 40;
                }
            }
            break;
        case block_kind::kBrushable: tick_brushable(state, pos); break;  // server/blocks/brushing.cpp
        case block_kind::kFarmland:                                      // FarmlandBlock.tick
            if (!farmland_survives(pos)) turn_to_base_block(state, pos);
            break;
        case block_kind::kSugarCane:
        case block_kind::kCactus:
        case block_kind::kGrowHead:
        case block_kind::kGrowBody:
        case block_kind::kBamboo:
        case block_kind::kChorusFlower:
        case block_kind::kChorusPlant:  // what grows by itself (server/blocks/growers.cpp): where it cannot stand, it breaks
            if (!can_survive(state, pos)) break_block(pos, true);
            break;
        case block_kind::kLeaves: tick_leaves(state, pos); break;  // LeavesBlock: how far the log is now
        case block_kind::kLiquid:  // LiquidBlock: a source of water over what makes bubbles is a column of them
            // (updateColumn(column, level, pos, below) reads what is there now: a chunk's first tick comes with what was.)
            if (bubbles_occupy(state))
                update_bubble_column(pos, state_for_client(pos), state_for_client({pos.x, pos.y - 1, pos.z}));
            break;
        case block_kind::kBubbleColumn: update_bubble_column(pos, state, state_for_client({pos.x, pos.y - 1, pos.z})); break;
        case block_kind::kFrostedIce: tick_frosted_ice(state, pos); break;  // server/blocks/ice.cpp
        case block_kind::kDragonEgg:                                        // DragonEggBlock: a FallingBlock
            if ((st::kHooks[state_for_client({pos.x, pos.y - 1, pos.z})] & st::kFallThrough) && pos.y >= world_.min_y())
                fall(pos, state);
            break;
        case block_kind::kComposter: tick_clicked(state, world::block_info_of(state), pos); break;  // server/blocks/clicked.cpp
        case block_kind::kSnifferEgg:
        case block_kind::kFrogspawn: tick_egg(state, world::block_info_of(state), pos); break;  // server/blocks/eggs.cpp
        case block_kind::kHangingMoss:
        case block_kind::kPath:
        case block_kind::kScaffolding:
            tick_attached(state, world::block_info_of(state), pos);
            break;  // server/blocks/attached.cpp
        case block_kind::kCoralBlock:
        case block_kind::kCoral:
        case block_kind::kCoralWallFan: tick_coral(state, world::block_info_of(state), pos); break;  // dead, out of water
        case block_kind::kDriedGhast: tick_dried_ghast(state, pos); break;                           // server/blocks/statues.cpp
        case block_kind::kBigDripleaf:
        case block_kind::kBigDripleafStem:
            tick_dripleaf(state, world::block_info_of(state), pos);
            break;  // server/blocks/dripleaf.cpp
        case block_kind::kEyeblossom: tick_eyeblossom(state, world::block_info_of(state), pos, false); break;
        case block_kind::kSpeleothem:
            tick_speleothem(state, world::block_info_of(state), pos);
            break;                                                               // server/blocks/speleothems.cpp
        case block_kind::kTestBlock: tick_test_block(state, pos); break;         // server/blocks/game_master.cpp
        case block_kind::kCommandBlock: command_block_tick(state, pos); break;   // server/blocks/command_blocks.cpp
        case block_kind::kCauldron: tick_cauldron(state, pos); break;            // server/blocks/cauldrons.cpp
        case block_kind::kFire: tick_fire(state, pos); break;                    // server/blocks/fire.cpp
        case block_kind::kSculkCatalyst: tick_catalyst(state, pos); break;       // server/blocks/sculk.cpp
        case block_kind::kCreakingHeart: tick_heart_block(state, pos); break;    // server/blocks/creaking_hearts.cpp
        case block_kind::kSculkSensor: tick_sensor(state, pos); break;           // server/blocks/sculk_sensors.cpp
        case block_kind::kSculkShrieker: tick_shrieker(state, pos); break;       // server/blocks/sculk_shriekers.cpp
        default: tick_redstone(state, world::block_info_of(state), pos); break;  // server/redstone/redstone.cpp
    }
}

// ---------------------------------------------------------------------------- random ticks

// ServerChunkCache.tickChunks -> ServerLevel.tickChunk: in every chunk that is simulated, each
// section with a block that ticks at random has random-tick-speed of its cells picked, and what
// is picked ticks if it is such a block. world::Dimension knows which sections have anything to
// do (random_chunks(), Chunk::active_sections); the rest are passed by.
void Game::run_random_ticks() {
    // (With DCHECKs: how many cells a tick of a section that has nothing to do are looked at, to see that it has not. As many as
    // are picked, in a world that somebody plays in; a scenario that picks four thousand looks at each of them often enough so.)
    constexpr u32 kMostAsleep = 512;
    const u32 speed = static_cast<u32>(random_tick_speed_);
    if (!speed || world_.random_chunks().empty()) return;
    // A copy: a tick changes blocks, a changed block changes which chunks are in the list.
    random_scratch_.assign(world_.random_chunks().begin(), world_.random_chunks().end());
    const i32 min_y = world_.min_y();
    for (world::Chunk* c : random_scratch_) {
        u32 sections = world::kCheckDormantSections ? c->ticking_sections : c->active_sections;
        for (; sections; sections &= sections - 1) {
            const u32 si = static_cast<u32>(std::countr_zero(sections));
            const bool asleep = world::kCheckDormantSections && !((c->active_sections >> si) & 1);
            for (u32 i = 0, n = asleep ? std::min(speed, kMostAsleep) : speed; i < n; ++i) {
                // Level.getBlockRandomPos
                random_value_ = random_value_ * 3u + 1013904223u;
                const u32 v = random_value_ >> 2;
                const u32 lx = v & 15, lz = (v >> 8) & 15, ly = (v >> 16) & 15;
                const BlockState state = c->sections[si].get(world::Section::index(lx, ly, lz));
                if (LIKELY(!(st::kRandom[state] & st::kRandomTick))) continue;
                const bool dormant = !((c->active_sections >> si) & 1);
                if (dormant && !world::kCheckDormantSections) break;  // (a tick before this one put it to rest)
                expect_no_change_ = dormant;
                random_tick(state, {c->x * 16 + static_cast<i32>(lx), min_y + static_cast<i32>(si * 16 + ly),
                                    c->z * 16 + static_cast<i32>(lz)});
                expect_no_change_ = false;
            }
        }
    }
}

// BlockBehaviour.randomTick, for the classes whose random tick is ported (state::kRandomTick).
void Game::random_tick(BlockState state, BlockPos pos) {
    const world::BlockInfo& info = world::block_info_of(state);
    if (info.next_stage) {  // copper, whatever else its class is
        // WeatheringCopperChestBlock.randomTick: the left half of a pair weathers, and takes the
        // right one with it (CopperChestBlock.updateShape) - while nobody has the chest open.
        if (info.kind == block_kind::kChest && !copper_chest_may_weather(state, pos)) return;
        if (info.kind == block_kind::kDoor && !door_may_weather(state)) return;
        return tick_weathering(state, pos);
    }
    switch (info.kind) {
        case block_kind::kSpreading: tick_spreading(state, pos); break;
        case block_kind::kNylium:  // NyliumBlock: netherrack under what shuts the light out
            if (st::kRandom[state_for_client({pos.x, pos.y + 1, pos.z})] & st::kSmothersNylium)
                set_block(pos, static_cast<BlockState>(gen::block::kNetherrack));
            break;
        case block_kind::kBuddingAmethyst: tick_budding_amethyst(pos); break;
        case block_kind::kFarmland: tick_farmland(state, pos); break;
        case block_kind::kCrop: tick_crop(state, pos); break;
        case block_kind::kStem: tick_stem(state, pos); break;
        case block_kind::kPitcherCrop: tick_pitcher_crop(state, pos); break;
        case block_kind::kDriedGhast: random_tick_dried_ghast(state, pos); break;       // server/blocks/statues.cpp
        case block_kind::kEyeblossom: tick_eyeblossom(state, info, pos, true); break;   // server/blocks/dripleaf.cpp
        case block_kind::kSpeleothem: random_tick_speleothem(state, info, pos); break;  // server/blocks/speleothems.cpp
        case block_kind::kNetherWart:  // NetherWartBlock: one tick in ten it is a stage older (no light asked)
            if (random_int(10) == 0) set_block(pos, static_cast<BlockState>(state + 1), kUpdateClients);
            break;
        case block_kind::kSapling:
        case block_kind::kPropagule:
        case block_kind::kLeaves: tick_tree(state, pos); break;           // server/blocks/trees.cpp
        case block_kind::kFlowerPot: tick_pot(state, info, pos); break;   // server/blocks/pots.cpp
        case block_kind::kSnowLayer: tick_snow_layer(state, pos); break;  // server/blocks/attached.cpp
        case block_kind::kTurtleEgg: tick_turtle_egg(state, pos); break;  // server/blocks/eggs.cpp
        case block_kind::kIce: tick_ice(state, pos); break;               // server/blocks/ice.cpp
        case block_kind::kRedstoneOre:                                    // RedStoneOreBlock.randomTick: a lit one is dark again
            set_block(pos, static_cast<BlockState>(state + props::redstone_ore::kLitStride));
            break;
        case block_kind::kLiquid:
            // Lava (the one fluid whose isRandomlyTicking is true): ServerLevel.tickChunk runs the block's
            // random tick - LiquidBlock.randomTick, which is its fluid's - and then the fluid's own. Two
            // goes at setting something alight for every cell that is picked.
            lava_random_tick(pos);
            lava_random_tick(pos);
            break;
        case block_kind::kNetherPortal: random_tick_portal(pos); break;  // server/blocks/portal_blocks.cpp
        default: tick_grower(state, pos); break;                         // server/blocks/growers.cpp
    }
}

// LevelLightEngine.getRawBrightness(pos, darken): the brighter of the block's light and the
// sky's - the sky's less `darken`. Level.getMaxLocalRawBrightness passes what the time of day
// and the weather take (sky_darken_: none on a clear day, eleven levels in the middle of the
// night) - grass asks so; a crop passes nothing, and grows by night under an open sky.
u32 Game::raw_brightness(BlockPos pos, i32 darken) const {
    const world::LightEngine& light = world_.light();
    const i32 block = static_cast<i32>(light.light(world::LightEngine::kBlock, pos.x, pos.y, pos.z));
    const i32 sky = world_.has_skylight() ? static_cast<i32>(light.light(world::LightEngine::kSky, pos.x, pos.y, pos.z)) : 0;
    return static_cast<u32>(std::max(block, sky - darken));
}

// SpreadingSnowyBlock.randomTick (grass, mycelium): soil again under what smothers it; in the
// light, four tries at a soil block near it - one to each side, three down, one up - that has
// room above. (The questions are answered per state by mcgen: state::kSmothers, kNoSpread.)
void Game::tick_spreading(BlockState state, BlockPos pos) {
    const world::BlockInfo& info = world::block_info_of(state);
    const BlockPos above{pos.x, pos.y + 1, pos.z};
    if (st::kRandom[state_for_client(above)] & st::kSmothers) {  // !canStayAlive
        set_block(pos, info.alt[2]);
        return;
    }
    if (raw_brightness(above) < 9) return;
    for (u32 i = 0; i < 4; ++i) {
        const i32 dx = static_cast<i32>(random_int(3)) - 1, dy = static_cast<i32>(random_int(5)) - 3;
        const BlockPos to{pos.x + dx, pos.y + dy, pos.z + static_cast<i32>(random_int(3)) - 1};
        if (!(st::kRandom[state_for_client(to)] & st::kSoil)) continue;
        const BlockState over = state_for_client({to.x, to.y + 1, to.z});
        if (st::kRandom[over] & st::kNoSpread) continue;  // !canPropagate
        set_block(to, info.alt[world::is(over, world::tag::block::kSnow) ? 1 : 0]);
    }
}

// ChangeOverTimeBlock.changeOverTime / getNextState (copper): now and then it looks at the
// copper within four blocks - anything less weathered than itself holds it back, and the more
// of what is around has gone further, the likelier it follows.
void Game::tick_weathering(BlockState state, BlockPos pos) {
    if (random_float() >= kWeatherChance) return;
    const world::BlockInfo& info = world::block_info_of(state);
    const u32 own = info.weather;
    u32 same = 0, older = 0;
    for (i32 dy = -kWeatherScan; dy <= kWeatherScan; ++dy) {  // BlockPos.withinManhattan(pos, 4), in an order of our own
        const i32 left = kWeatherScan - std::abs(dy);
        for (i32 dz = -left; dz <= left; ++dz) {
            const i32 reach = left - std::abs(dz);
            for (i32 dx = -reach; dx <= reach; ++dx) {
                if (!(dx | dy | dz)) continue;
                const u32 age = world::block_info_of(state_for_client({pos.x + dx, pos.y + dy, pos.z + dz})).weather;
                if (!age) continue;
                if (age < own) return;
                ++(age > own ? older : same);
            }
        }
    }
    const float chance = static_cast<float>(older + 1) / static_cast<float>(older + same + 1);
    const float modified = chance * chance * (own == 1 ? 0.75f : 1.0f);  // WeatheringCopper.getChanceModifier
    // WeatheringCopper.getNext(state): the next block, with this one's properties.
    if (random_float() < modified) set_block(pos, static_cast<BlockState>(info.next_stage + (state - info.first_state)));
}

// BuddingAmethystBlock.randomTick: one time in five a bud on one of its sides grows a stage -
// or a small one appears where there is air, or water.
void Game::tick_budding_amethyst(BlockPos pos) {
    if (random_int(5) != 0) return;
    const u32 dir = random_int(6);
    const BlockPos at = step(pos, dir);
    const BlockState there = state_for_client(at);
    const world::BlockInfo& info = world::block_info_of(there);
    u32 next = 0;
    // canClusterGrowAtState: air, or a block of water that is full (a source, or falling: of the
    // states of water those are the ones that smother what is under them).
    if (world::is_air(there) ||
        (world::block_of(there) == world::block_of(gen::block::kWater) && (st::kRandom[there] & st::kSmothers))) {
        next = props::small_amethyst_bud::kFirst;
    } else if (info.kind == block_kind::kAmethystCluster && cluster_facing(there, info) == dir) {
        next = info.first_state == props::small_amethyst_bud::kFirst    ? props::medium_amethyst_bud::kFirst
               : info.first_state == props::medium_amethyst_bud::kFirst ? props::large_amethyst_bud::kFirst
               : info.first_state == props::large_amethyst_bud::kFirst  ? props::amethyst_cluster::kFirst
                                                                        : 0u;
    }
    if (next) set_block(at, cluster_state(next, dir, world::holds_water_source(there)));
}

}  // namespace server
