// SPDX-License-Identifier: GPL-3.0-or-later
// Shulker boxes, all seventeen. Ports of (26.3):
//   ShulkerBoxBlock (useWithoutItem, canOpen, getStateForPlacement, playerWillDestroy, getShape,
//   getBlockSupportShape, getAnalogOutputSignal, affectNeighborsAfterRemoval)
//   ShulkerBoxBlockEntity (startOpen, stopOpen, triggerEvent, tick / updateAnimation, doNeighborUpdates,
//   getBoundingBox, moveCollidedEntities, canPlaceItemThroughFace, collectImplicitComponents of its bases)
//   Shulker.getProgressAabb / getProgressDeltaAabb, ShulkerBoxMenu, ShulkerBoxSlot,
//   ShulkerBoxDispenseBehavior + DirectionalPlaceContext
//
// A shulker box is a chest's 27 stacks (a Chest entry: what a hopper reads and fills, what is written with its
// chunk) that do not spill when the block goes: the block drops as its item, and the item carries them
// (blocks/shulker_box: copy_components - Game::block_entity_component). Its lid is the block entity's: who opens
// it asks for a block event with the count of who has it open, the event sets it opening or closing, and it then
// moves a tenth a tick for ten ticks. While it is not shut
//   * its collision shape is the box with its lid as far up as it is (world::block_collisions asks: shulker_shape);
//   * what stands in the lid's way is moved out of it (shulker_move_collided), players too;
//   * only the face under the lid holds anything (shulker_holds), and its neighbours are told as it begins to
//     open and as it has shut (doNeighborUpdates).
// It opens only where the half block before its lid is free.
//
// What is NOT here:
//   * the statistic;
//   * a dispenser places it into what `is_replaceable` alone (a single layer of snow stays);
//   * the lid's state is not kept with the chunk - vanilla's is not either: a box is shut when it is read.
#include <algorithm>
#include <cmath>

#include "item/codec.hpp"
#include "nbt/nbt.hpp"
#include "server/game.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace be_type = proto::gen::block_entity_type;
namespace comp = item::component;

namespace {

constexpr u8 kEventOpenCount = 1;  // ShulkerBoxBlockEntity.EVENT_SET_OPEN_COUNT

// ShulkerBoxBlock.FACING: north, east, south, west, up, down - the way its lid goes.
constexpr u8 kFacing[6] = {world::kNorth, world::kEast, world::kSouth, world::kWest, world::kUp, world::kDown};
u32 facing_of(BlockState state) { return kFacing[(state - world::block_info_of(state).first_state) % 6]; }

// Shulker.getProgressDeltaAabb(1.0F, direction, from, to, position): the unit cube that stands on `position`,
// grown along `direction` by the larger of the two and cut back from behind by one more than the smaller.
// (AABB.expandTowards, AABB.contract, AABB.move, in that order and with their signs.)
world::Aabb progress_delta_aabb(u32 direction, float from, float to, const double position[3]) {
    world::Aabb box{{-0.5, 0.0, -0.5}, {0.5, 1.0, 0.5}};
    const double most = static_cast<double>(std::max(from, to)), least = static_cast<double>(std::min(from, to));
    const double step[3] = {static_cast<double>(world::kStepX[direction]), static_cast<double>(world::kStepY[direction]),
                            static_cast<double>(world::kStepZ[direction])};
    for (u32 a = 0; a < 3; ++a) {
        const double grow = step[a] * most * 1.0;
        if (grow < 0.0)
            box.min[a] += grow;
        else if (grow > 0.0)
            box.max[a] += grow;
        const double cut = -step[a] * (1.0 + least) * 1.0;
        if (cut < 0.0)
            box.min[a] -= cut;
        else if (cut > 0.0)
            box.max[a] -= cut;
    }
    for (u32 a = 0; a < 3; ++a) box.min[a] += position[a], box.max[a] += position[a];
    return box;
}

}  // namespace

// ---------------------------------------------------------------------------- what it is to what is around it

// ShulkerBoxBlock.getShape: "Shapes.create(blockEntity.getBoundingBox(state))" - Shulker.getProgressAabb(1.0F,
// facing, 0.5F * getProgress(1.0F), (0.5, 0, 0.5)), moved to its block. One that is shut is the whole block the
// tables have.
i32 Game::shulker_shape(BlockPos pos, BlockState state, double out[][6]) const {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity) || ref->type != be_type::kShulkerBox) return world::Dimension::kTableShape;
    const Chest& box = chests_[ref->data];
    // (Mth.lerp(1.0F, progressOld, progress), in floats.)
    const float progress = box.progress_o + 1.0f * (box.progress - box.progress_o);
    if (LIKELY(progress == 0.0f)) return world::Dimension::kTableShape;
    static constexpr double kBottomCenter[3] = {0.5, 0.0, 0.5};
    const world::Aabb local = progress_delta_aabb(facing_of(state), -1.0f, 0.5f * progress, kBottomCenter);
    const double at[3] = {static_cast<double>(pos.x), static_cast<double>(pos.y), static_cast<double>(pos.z)};
    for (u32 a = 0; a < 3; ++a) out[0][a] = local.min[a] + at[a], out[0][3 + a] = local.max[a] + at[a];
    return 1;
}

// ShulkerBoxBlock.getBlockSupportShape, as BlockState.isFaceSturdy reads it: a box that is shut is a whole block;
// one that is not (animationStatus != CLOSED) is a sixteenth of one, under its lid - whole on that face alone.
bool Game::shulker_holds(BlockPos pos, BlockState state, u32 dir) const {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity) || ref->type != be_type::kShulkerBox) return true;
    return chests_[ref->data].lid == Chest::kLidClosed || dir == world::opposite(facing_of(state));
}

bool Game::face_sturdy_at(BlockPos pos, u32 dir) const {
    const BlockState state = state_for_client(pos);
    if (UNLIKELY(world::block_info_of(state).kind == block_kind::kShulkerBox)) return shulker_holds(pos, state, dir);
    return world::face_sturdy(state, dir);
}

bool Game::face_sturdy_center_at(BlockPos pos, u32 dir) const {
    const BlockState state = state_for_client(pos);
    if (UNLIKELY(world::block_info_of(state).kind == block_kind::kShulkerBox)) return shulker_holds(pos, state, dir);
    return world::face_sturdy_center(state, dir);
}

// ShulkerBoxBlock.canOpen: one whose lid is moving or up opens for anybody; one that is shut, where the half
// block its lid goes into is free ("level.noCollision(lidOpenBoundingBox)": of blocks, and of who is a wall - a shulker, a
// boat; anybody else is pushed out of its way).
bool Game::shulker_can_open(BlockState state, BlockPos pos, const Chest& box) const {
    if (box.lid != Chest::kLidClosed) return true;
    const double bottom_center[3] = {pos.x + 0.5, static_cast<double>(pos.y), pos.z + 0.5};
    const world::Aabb lid =
        world::inflated(progress_delta_aabb(facing_of(state), 0.0f, 0.5f, bottom_center), -1.0e-6, -1.0e-6, -1.0e-6);
    return no_collision(lid);
}

// ---------------------------------------------------------------------------- the lid

// ShulkerBoxBlockEntity.startOpen: one more has it open - said by a block event, which is what moves the lid -
// and the first is heard.
void Game::shulker_opened(u32 chest, u32 by) {
    Chest& box = chests_[chest];
    ++box.open;  // ("if (openCount < 0) openCount = 0": it is never below)
    block_event(box.x, box.y, box.z, kEventOpenCount, static_cast<u8>(box.open));
    if (box.open == 1) game_event(events::kContainerOpen, {box.x, box.y, box.z}, by);
    if (box.open == 1)
        play_sound(gen::sound::kBlockShulkerBoxOpen, cb::Sound::kSourceBlocks, box.x + 0.5, box.y + 0.5, box.z + 0.5, 0.5f,
                   random_float() * 0.1f + 0.9f);
}

// ShulkerBoxBlockEntity.stopOpen
void Game::shulker_closed(u32 chest, u32 by) {
    Chest& box = chests_[chest];
    if (box.open > 0) --box.open;
    block_event(box.x, box.y, box.z, kEventOpenCount, static_cast<u8>(box.open));
    if (box.open == 0) game_event(events::kContainerClose, {box.x, box.y, box.z}, by);
    if (box.open == 0)
        play_sound(gen::sound::kBlockShulkerBoxClose, cb::Sound::kSourceBlocks, box.x + 0.5, box.y + 0.5, box.z + 0.5, 0.5f,
                   random_float() * 0.1f + 0.9f);
}

// ShulkerBoxBlockEntity.triggerEvent: the count of who has it open, as the event has it - none: the lid comes
// down, one: it goes up.
bool Game::shulker_trigger_event(BlockPos pos, u8 b0, u8 b1) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity) || ref->type != be_type::kShulkerBox || b0 != kEventOpenCount) return false;
    Chest& box = chests_[ref->data];
    box.open = b1;
    if (b1 == 0) box.lid = Chest::kLidClosing;
    if (b1 == 1) box.lid = Chest::kLidOpening;
    if (b1 <= 1 && !box.lid_ticking) {
        box.lid_ticking = true;
        lids_.push_back(ref->data);
    }
    return true;
}

// ShulkerBoxBlockEntity.tick -> updateAnimation, of the boxes whose lid is not at rest: a tenth a tick; the
// neighbours hear of it as it leaves its seat and as it comes to rest in it or at the top (doNeighborUpdates:
// what hung on a face that holds nothing now goes), and what is in the way of a lid that goes up is moved.
void Game::tick_shulker_boxes() {
    const usize n = lids_.size();
    for (usize i = 0; i < n; ++i) {
        const u32 data = lids_[i];
        if (data == kNone) continue;
        if (!chests_[data].alive) {  // (its block went: the entry waits for its menus to close)
            chests_[data].lid_ticking = false;
            lids_[i] = kNone;
            continue;
        }
        const BlockPos pos{chests_[data].x, chests_[data].y, chests_[data].z};
        const world::Chunk* chunk = world_.find(pos.x >> 4, pos.z >> 4);
        if (UNLIKELY(!chunk || !chunk->ticking)) continue;
        const BlockState state = world_.block(pos.x, pos.y, pos.z);
        const auto neighbours = [&] {
            update_neighbour_shapes(state, pos, kUpdateAll, kUpdateLimit);
            update_neighbors_at(pos, world::block_of(state));
        };
        // (What a neighbour does when it is told may take the box away, and with it this entry.)
        const auto here = [&] { return lids_[i] == data && chests_[data].alive; };
        Chest* box = &chests_[data];
        box->progress_o = box->progress;
        bool rests = false;
        if (box->lid == Chest::kLidOpening) {
            box->progress += 0.1f;
            if (box->progress_o == 0.0f) neighbours();
            if (!here()) continue;
            box = &chests_[data];
            if (box->progress >= 1.0f) {
                box->lid = Chest::kLidOpened;
                box->progress = 1.0f;
                neighbours();
                if (!here()) continue;
                box = &chests_[data];
            }
            wake_near(pos);  // (the shape it has is another: what rests on it or against it looks again)
            shulker_move_collided(*box, state);
            if (!here()) continue;
            box = &chests_[data];
        } else if (box->lid == Chest::kLidClosing) {
            box->progress -= 0.1f;
            if (box->progress_o == 1.0f) neighbours();
            if (!here()) continue;
            box = &chests_[data];
            if (box->progress <= 0.0f) {
                box->lid = Chest::kLidClosed;
                box->progress = 0.0f;
                neighbours();
                if (!here()) continue;
                box = &chests_[data];
            }
            wake_near(pos);
            const u32 facing = facing_of(state);
            wake_near({pos.x + world::kStepX[facing], pos.y + world::kStepY[facing], pos.z + world::kStepZ[facing]});
        } else {
            // At rest: CLOSED is progress 0, OPENED progress 1 - and progressOld the same from the next tick on.
            box->progress = box->lid == Chest::kLidClosed ? 0.0f : 1.0f;
            rests = box->progress_o == box->progress;
        }
        if (rests) {
            box->lid_ticking = false;
            lids_[i] = kNone;
        }
    }
    usize kept = 0;
    for (usize i = 0; i < lids_.size(); ++i)
        if (lids_[i] != kNone) lids_[kept++] = lids_[i];
    lids_.resize(kept);
}

// ShulkerBoxBlockEntity.moveCollidedEntities: whatever touches the slice the lid went through in this tick -
// by its progress whole, not the half block it is drawn to move - is moved the lid's way by the slice's
// thickness and a hundredth (Entity.move(MoverType.SHULKER_BOX, ...): against the blocks, as any move).
void Game::shulker_move_collided(const Chest& box, BlockState state) {
    if (world::block_info_of(state).kind != block_kind::kShulkerBox) return;
    const u32 direction = facing_of(state);
    const double bottom_center[3] = {box.x + 0.5, static_cast<double>(box.y), box.z + 0.5};
    const world::Aabb slice = progress_delta_aabb(direction, box.progress_o, box.progress, bottom_center);
    piston_entities_.clear();
    collect_entities(slice, piston_entities_);
    if (piston_entities_.empty()) return;
    const double d[3] = {(slice.max[0] - slice.min[0] + 0.01) * world::kStepX[direction],
                         (slice.max[1] - slice.min[1] + 0.01) * world::kStepY[direction],
                         (slice.max[2] - slice.min[2] + 0.01) * world::kStepZ[direction]};
    // (A copy: what a move sets off may ask for entities of its own.)
    const std::vector<entity::Handle> touched = piston_entities_;
    for (const entity::Handle h : touched) {
        const u32 row = ents_.resolve(h);
        if (row == kNone) continue;
        // Shulker.move: "if (moverType == MoverType.SHULKER_BOX) teleportSomewhere()"
        if (UNLIKELY(ents_.type[row] == entity_type::kShulker))
            shulker_teleport(row);
        else
            move_entity(row, d[0], d[1], d[2], false);
    }
}

// ---------------------------------------------------------------------------- a player breaks one

// ShulkerBoxBlock.playerWillDestroy: who gets no drop of a block (a creative player) is left the box all the
// same, if there is anything in it - as its item, with all its block entity has, out of the middle of the block;
// for anybody else it is filled from its loot table now, so that the drop carries what the table gave.
void Game::shulker_will_be_destroyed(u32 pi, BlockPos pos, BlockState state) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity) || ref->type != be_type::kShulkerBox) return;
    const u32 data = ref->data;
    // (RandomizableContainerBlockEntity.isEmpty looks into it, and unpackLootTable(player) does: filled either way.
    // A table whose map is still being looked for fills when it is found - the box is gone by then.)
    // (Of who gets no drop it is isEmpty that does, and then nobody has found anything: "unpackLootTable(null)".)
    unpack_loot(data, false, 0, pi, players_[pi].instabuild() ? kNone : pi);
    if (!players_[pi].instabuild()) return;
    const Chest& box = chests_[data];
    if (std::all_of(std::begin(box.items), std::end(box.items), [](const ItemStack& s) { return s.empty(); })) return;
    // "itemStack.applyComponents(blockEntity.collectComponents())": what it gives of itself, and what it keeps.
    ItemStack stack(world::block_info_of(state).item, 1);
    std::vector<u16> types = {static_cast<u16>(comp::kCustomName), static_cast<u16>(comp::kLock),
                              static_cast<u16>(comp::kContainer), static_cast<u16>(comp::kContainerLoot)};
    nbt::Doc doc;
    if (const nbt::Tag components = kept_entry(box.keep, "components", doc); components.type == nbt::kCompound)
        for (const nbt::Tag e : components.entries())
            if (const u32 type = item::find_component(nbt::to_utf8(e.name())); type != item::kNoComponent)
                types.push_back(static_cast<u16>(type));
    copy_block_entity_components(stack, pos, types);
    spawn_item(std::move(stack), pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 10);  // setDefaultPickUpDelay
}

// ---------------------------------------------------------------------------- a dispenser places one

// ShulkerBoxDispenseBehavior: the box in the stack is placed before the dispenser - as BlockItem.place does it
// for nobody (DirectionalPlaceContext) - with its lid the dispenser's way, or up where it has something under it.
// True: it was, and the stack is one smaller.
bool Game::dispense_shulker_box(BlockPos pos, u32 facing, ItemStack& stack) {
    const world::ItemInfo& item = stack.info();
    if (item.block == gen::kNoBlock) return false;
    const world::BlockInfo& block = world::block_info(item.block);
    const BlockPos at{pos.x + world::kStepX[facing], pos.y + world::kStepY[facing], pos.z + world::kStepZ[facing]};
    if (at.y < world_.min_y() || at.y > world_.max_y()) return false;
    // "level.isEmptyBlock(relativePos.below()) ? facing : Direction.UP"
    const u32 clicked = world::is_air(state_for_client({at.x, at.y - 1, at.z})) ? facing : u32{world::kUp};
    // DirectionalPlaceContext.canPlace: what is there gives way (BlockState.canBeReplaced, of a block that asks
    // nothing of who places).
    const BlockState there = world_.block(at.x, at.y, at.z);
    if (!world::is_replaceable(there) || (world::block_info_of(there).flags & gen::block_flag::kCustomReplace)) return false;
    const BlockState state = static_cast<BlockState>(
        block.first_state + static_cast<u32>(std::find(std::begin(kFacing), std::end(kFacing), clicked) - std::begin(kFacing)));
    if (!can_apply_item_to_block(item.block, stack) || obstructed(state, at) || !set_block(at, state)) return false;
    if (stack.has_patch() && world::block_of(world_.block(at.x, at.y, at.z)) == world::block_of(state))
        apply_item_to_block(at, stack, kNone);
    play_sound(block.place_sound, cb::Sound::kSourceBlocks, at.x + 0.5, at.y + 0.5, at.z + 0.5,
               (block.sound_volume + 1.0f) / 2.0f, block.sound_pitch * 0.8f);
    game_event(events::kBlockPlace, at, kNone, world_.block(at.x, at.y, at.z));  // (BlockItem.place, by nobody)
    stack.shrink(1);
    if (stack.empty()) stack = {};
    return true;
}

}  // namespace server
