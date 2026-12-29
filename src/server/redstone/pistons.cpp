// SPDX-License-Identifier: GPL-3.0-or-later
// Pistons. Ports of (26.3):
//   PistonBaseBlock (setPlacedBy, neighborChanged, onPlace, getStateForPlacement, checkIfExtend,
//   getNeighborSignal, triggerEvent, isPushable, moveBlocks), PistonStructureResolver (all of it)
//   PistonHeadBlock (isFittingBase, updateShape, neighborChanged, affectNeighborsAfterRemoval,
//   playerWillDestroy), MovingPistonBlock (destroy, useWithoutItem)
//   PistonMovingBlockEntity (tick, finalTick, moveCollidedEntities, moveStuckEntities, getMovement,
//   moveByPositionAndProgress, fixEntityWithinPistonBase), PistonMath.getMovementArea
//
// A piston does nothing where it hears of its signal: it asks for a block event (Level.blockEvent),
// and the event - run with the others of the tick, in the order they were asked for - looks at the
// signal again and moves the blocks: each block that is pushed is a `moving_piston` where it is
// going, with a block entity that carries its state for the two ticks of the way and sets it down
// at the third. The client moves them by itself, from the event.
//
// The orders are vanilla's, and two of them are a hash map's: the places the blocks leave are
// cleared, and their neighbours' shapes asked, in the order a java.util.HashMap<BlockPos, ...>
// hands its keys out (redstone::java_hash_bucket) - twelve entries at most, so sixteen buckets.
//
// What a block on its way is to an entity is its block entity's to say (getCollisionShape: the moved block's
// shape, as far along as it is - and nothing to what the piston itself is pushing that way, NOCLIP); the
// dimension asks for it where a collision query meets one (Game::moving_shape_of). A player is pushed as any
// entity is: its client does the same by itself, and the place it then reports is the place it has here.
//
// What is NOT here:
//   * the shape of a block on its way is its boxes, each for itself, not the grid Shapes.or makes of them
//     (world::block_collisions).
#include <algorithm>
#include <cmath>

#include "server/game.hpp"
#include "server/redstone/redstone.hpp"
#include "world/shapes.hpp"

#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using namespace redstone;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace props = proto::gen::props;
namespace st = world::state;
namespace be_type = proto::gen::block_entity_type;

namespace {

constexpr u32 kMaxPushDepth = 12;  // PistonStructureResolver.MAX_PUSH_DEPTH
// PistonBaseBlock.TRIGGER_EXTEND, TRIGGER_CONTRACT, TRIGGER_DROP
constexpr u8 kTriggerExtend = 0, kTriggerContract = 1, kTriggerDrop = 2;

bool is_piston_base(BlockState s) { return world::block_info_of(s).kind == block_kind::kPiston; }
bool is_moving(BlockState s) { return world::block_info_of(s).kind == block_kind::kMovingPiston; }
bool sticky_block(BlockState s) {  // PistonStructureResolver.isSticky
    const u32 block = world::block_of(s);
    return block == world::block_of(gen::block::kSlimeBlock) || block == world::block_of(gen::block::kHoneyBlock);
}
bool can_stick(BlockState a, BlockState b) {  // canStickToEachOther: slime and honey do not hold each other
    const u32 slime = world::block_of(gen::block::kSlimeBlock), honey = world::block_of(gen::block::kHoneyBlock);
    const u32 x = world::block_of(a), y = world::block_of(b);
    if ((x == honey && y == slime) || (x == slime && y == honey)) return false;
    return sticky_block(a) || sticky_block(b);
}
bool same(BlockPos a, BlockPos b) { return a.x == b.x && a.y == b.y && a.z == b.z; }

// PistonBaseBlock.isPushable
bool is_pushable(const world::Dimension& w, BlockState state, BlockPos pos, u32 direction, bool allow_destroyable,
                 u32 connection_direction) {
    if (pos.y < w.min_y() || pos.y > w.max_y() || !w.border().within_block(pos.x, pos.z)) return false;
    if (world::is_air(state)) return true;
    if (direction == world::kDown && pos.y == w.min_y()) return false;
    if (direction == world::kUp && pos.y == w.max_y()) return false;
    if (is_piston_base(state)) {
        if (piston_extended(state, world::block_info_of(state))) return false;
    } else {
        const u8 push = st::kPush[state];
        if (push & st::kUnbreakable) return false;
        switch (push & st::kPushMask) {
            case st::kImmoveable: return false;
            case st::kPopped: return allow_destroyable;
            case st::kPushOnly: return direction == connection_direction;
            default: break;
        }
    }
    return !(st::kFlags[state] & st::kBlockEntity);
}

// PistonStructureResolver: which blocks a piston moves, and which it breaks - in the order they are moved.
struct Resolver {
    const world::Dimension& w;
    BlockPos piston_pos, start;
    u32 push_direction, piston_direction;
    bool extending;
    BlockPos to_push[kMaxPushDepth + 1];
    u32 pushed = 0;
    std::vector<BlockPos> to_destroy;

    Resolver(const world::Dimension& world, BlockPos pos, u32 direction, bool extends)
        : w(world), piston_pos(pos), piston_direction(direction), extending(extends) {
        push_direction = extends ? direction : world::opposite(direction);
        start = extends ? step(pos, direction)
                        : BlockPos{pos.x + 2 * world::kStepX[direction], pos.y + 2 * world::kStepY[direction],
                                   pos.z + 2 * world::kStepZ[direction]};
    }
    BlockState at(BlockPos p) const { return w.block(p.x, p.y, p.z); }
    i32 index_of(BlockPos p) const {
        for (u32 i = 0; i < pushed; ++i)
            if (same(to_push[i], p)) return static_cast<i32>(i);
        return -1;
    }
    static BlockPos relative(BlockPos p, u32 dir, i32 n) {
        return {p.x + world::kStepX[dir] * n, p.y + world::kStepY[dir] * n, p.z + world::kStepZ[dir] * n};
    }

    bool resolve() {
        pushed = 0;
        to_destroy.clear();
        const BlockState next = at(start);
        if (!is_pushable(w, next, start, push_direction, false, piston_direction)) {
            if (extending && (st::kPush[next] & st::kPushMask) == st::kPopped) {
                to_destroy.push_back(start);
                return true;
            }
            return false;
        }
        if (!add_block_line(start, push_direction)) return false;
        for (u32 i = 0; i < pushed; ++i) {
            const BlockPos pos = to_push[i];
            if (sticky_block(at(pos)) && !add_branching_blocks(pos)) return false;
        }
        return true;
    }

    bool add_block_line(BlockPos from, u32 direction) {
        BlockState next = at(from);
        if (world::is_air(next)) return true;
        if (!is_pushable(w, next, from, push_direction, false, direction)) return true;
        if (same(from, piston_pos)) return true;
        if (index_of(from) >= 0) return true;
        u32 count = 1;
        if (count + pushed > kMaxPushDepth) return false;
        const u32 back = world::opposite(push_direction);
        while (sticky_block(next)) {  // what a sticky block holds behind it comes along
            const BlockPos pos = relative(from, back, static_cast<i32>(count));
            const BlockState previous = next;
            next = at(pos);
            if (world::is_air(next) || !can_stick(previous, next) || !is_pushable(w, next, pos, push_direction, false, back) ||
                same(pos, piston_pos))
                break;
            if (++count + pushed > kMaxPushDepth) return false;
        }
        u32 added = 0;
        for (i32 i = static_cast<i32>(count) - 1; i >= 0; --i) {
            to_push[pushed++] = relative(from, back, i);
            ++added;
        }
        for (i32 i = 1;; ++i) {
            const BlockPos pos = relative(from, push_direction, i);
            const i32 collision = index_of(pos);
            if (collision > -1) {
                reorder_list_at_collision(added, static_cast<u32>(collision));
                for (u32 j = 0; j <= static_cast<u32>(collision) + added; ++j) {
                    const BlockPos p = to_push[j];
                    if (sticky_block(at(p)) && !add_branching_blocks(p)) return false;
                }
                return true;
            }
            next = at(pos);
            if (world::is_air(next)) return true;
            if (!is_pushable(w, next, pos, push_direction, true, push_direction) || same(pos, piston_pos)) return false;
            if ((st::kPush[next] & st::kPushMask) == st::kPopped) {
                to_destroy.push_back(pos);
                return true;
            }
            if (pushed >= kMaxPushDepth) return false;
            to_push[pushed++] = pos;
            ++added;
        }
    }

    // The line that was just added goes before what it ran into: [head][last line][collision..].
    void reorder_list_at_collision(u32 added, u32 collision) {
        BlockPos out[kMaxPushDepth + 1];
        u32 n = 0;
        for (u32 i = 0; i < collision; ++i) out[n++] = to_push[i];
        for (u32 i = pushed - added; i < pushed; ++i) out[n++] = to_push[i];
        for (u32 i = collision; i < pushed - added; ++i) out[n++] = to_push[i];
        std::copy(out, out + n, to_push);
    }

    bool add_branching_blocks(BlockPos from) {
        const BlockState from_state = at(from);
        for (u32 dir = 0; dir < 6; ++dir) {
            if ((dir >> 1) == (push_direction >> 1)) continue;  // (the same axis)
            const BlockPos neighbour = step(from, dir);
            if (can_stick(at(neighbour), from_state) && !add_block_line(neighbour, dir)) return false;
        }
        return true;
    }
};

}  // namespace

// ---------------------------------------------------------------------------- the block entity

u32 Game::new_moving_piston(BlockPos pos, BlockState moved, u32 direction, bool extending, bool source) {
    u32 data;
    if (!moving_free_.empty()) {
        data = moving_free_.back();
        moving_free_.pop_back();
    } else {
        data = static_cast<u32>(moving_.size());
        moving_.emplace_back();
    }
    MovingPiston& m = moving_[data];
    m = {};
    m.alive = true;
    m.x = pos.x, m.y = pos.y, m.z = pos.z;
    m.moved = moved, m.direction = static_cast<u8>(direction), m.extending = extending, m.source = source;
    moving_order_.push_back(data);
    return data;
}

// Level.setBlockEntity(MovingPistonBlock.newMovingBlockEntity(...)): the block at `pos` is a moving_piston already.
void Game::set_moving_piston(BlockPos pos, BlockState moved, u32 direction, bool extending, bool source) {
    u32 old = 0;
    if (world_.remove_block_entity(pos.x, pos.y, pos.z, old)) free_block_entity(block_kind::kMovingPiston, old);
    const u32 data = new_moving_piston(pos, moved, direction, extending, source);
    world_.add_block_entity(pos.x, pos.y, pos.z, be_type::kPiston, data);
    show_moving_piston(data);
}

MovingPiston* Game::moving_piston_at(BlockPos pos) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity) || ref->type != be_type::kPiston) return nullptr;
    return &moving_[ref->data];
}

// Block.canSupportRigidBlock(level, pos): does the top of the block there hold a rail, a repeater? A table by
// state (state::kRigidTop) - but for a block on its way, whose shape is where it is now
// (PistonMovingBlockEntity.getCollisionShape: the moved block's, carried along; BlockState.isFaceSturdy asks the
// shape itself where a block's is dynamic). It has a whole top where it has arrived (a block that is set down
// on one that arrives in the same tick is held), and where a whole block is half a block higher than its place -
// VoxelShape.getFaceShape cuts just under the top of the cell.
bool Game::supports_rigid(BlockPos pos) const {
    const BlockState s = world_.block(pos.x, pos.y, pos.z);
    if (LIKELY(!is_moving(s))) {
        // (A shulker box that is not shut holds what is under its lid alone: ShulkerBoxBlock.getBlockSupportShape.)
        if (UNLIKELY(world::block_info_of(s).kind == block_kind::kShulkerBox)) return shulker_holds(pos, s, world::kUp);
        return (st::kRedstone[s] & st::kRigidTop) != 0;
    }
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity) || ref->type != be_type::kPiston) return false;  // (no shape at all)
    const MovingPiston& m = moving_[ref->data];
    const bool arrived = !(m.progress < 1.0f);
    if (m.source) {
        // A head on its way out: the head's own shape, where it has arrived. A base that takes its head back: the
        // shape of a base that is out - whole on top where it points down - and with the head home, whole.
        if (m.extending) return arrived && (st::kRedstone[piston_head_state(m.direction, false, false)] & st::kRigidTop) != 0;
        return arrived || m.direction == world::kDown;
    }
    if (!(st::kRedstone[m.moved] & st::kRigidTop)) return false;
    // getExtendedProgress: how far before its place it is, along the piston's facing - behind it on the way out.
    const float offset = m.extending ? m.progress - 1.0f : 1.0f - m.progress;
    if (offset == 0.0f) return true;
    return world::kStepY[m.direction] * offset == 0.5f;
}

// Level.removeBlockEntity + setRemoved, of the one at `pos` whose entry is `data`.
void Game::remove_moving_piston(BlockPos pos, u32 data) {
    u32 gone = 0;
    if (world_.remove_block_entity(pos.x, pos.y, pos.z, gone) && gone == data) free_block_entity(block_kind::kMovingPiston, data);
}

// PistonMovingBlockEntity.finalTick: the block is set down at once, wherever it is on its way.
void Game::moving_piston_final_tick(u32 data) {
    MovingPiston& m = moving_[data];
    if (!(m.progress_o < 1.0f)) return;
    const BlockPos pos{m.x, m.y, m.z};
    const BlockState moved = m.moved;
    const bool source = m.source;
    m.progress = m.progress_o = 1.0f;
    remove_moving_piston(pos, data);
    if (!is_moving(world_.block(pos.x, pos.y, pos.z))) return;
    const BlockState now = source ? world::kAir : update_from_neighbour_shapes(moved, pos);
    set_block(pos, now);
    neighbor_changed_at(pos, world::block_of(now));
}

// PistonMovingBlockEntity.tick, for every one of them, in the order they were made (the level's list of
// block entity tickers): half the way a tick, and at the third the block is what it was, where it went.
void Game::tick_moving_pistons() {
    // (By index, over a copy of how many there were: what is set down may set others going, which tick from the next
    // tick on - "pendingBlockEntityTickers" - and entries end while the list is walked.)
    const usize n = moving_order_.size();
    for (usize i = 0; i < n; ++i) {
        const u32 data = moving_order_[i];
        if (data == kNone) continue;
        MovingPiston& m = moving_[data];
        const BlockPos pos{m.x, m.y, m.z};
        const world::Chunk* chunk = world_.find(pos.x >> 4, pos.z >> 4);
        if (UNLIKELY(!chunk || !chunk->ticking || !in_border(pos))) continue;
        world_.mark_dirty(pos.x, pos.z);
        m.last_ticked = time_;
        m.progress_o = m.progress;
        if (m.progress_o >= 1.0f) {
            const BlockState moved = m.moved;
            remove_moving_piston(pos, data);
            if (!is_moving(world_.block(pos.x, pos.y, pos.z))) continue;
            BlockState now = update_from_neighbour_shapes(moved, pos);
            if (world::is_air(now)) {
                // It cannot be there: set all the same, and broken as what cannot stay is (Block.updateOrDestroy).
                set_block(pos, moved, kUpdateUnseen | kUpdateKnownShape | kUpdateMoveByPiston | kUpdateSkipContainer);
                break_block(pos, true);
            } else {
                // (A block that holds water arrives dry.)
                const BlockInfo& info = world::block_info_of(now);
                if (info.wet_stride && world::fluid_of(now)) now = static_cast<BlockState>(now + info.wet_stride);
                set_block(pos, now, kUpdateAll | kUpdateMoveByPiston);
                neighbor_changed_at(pos, world::block_of(now));
            }
            continue;
        }
        const float progress = m.progress + 0.5f;
        move_collided_entities(data, progress);
        move_stuck_entities(data, progress);
        MovingPiston& again = moving_[data];  // (what was pushed may have made entities: the store does not move, but be sure)
        again.progress = progress >= 1.0f ? 1.0f : progress;
    }
    // The entries that ended go, the order of the rest stays.
    usize kept = 0;
    for (usize i = 0; i < moving_order_.size(); ++i)
        if (moving_order_[i] != kNone) moving_order_[kept++] = moving_order_[i];
    moving_order_.resize(kept);
}

// ---------------------------------------------------------------------------- the base

// PistonBaseBlock.getNeighborSignal: a signal at any side but its face - or at the block over it (which is why a
// piston is set off by what powers the block above it, and does not notice when that goes).
bool Game::piston_neighbor_signal(BlockPos pos, u32 push_direction) const {
    for (u32 dir = 0; dir < 6; ++dir)
        if (dir != push_direction && has_signal(step(pos, dir), dir)) return true;
    if (has_signal(pos, world::kDown)) return true;
    const BlockPos above{pos.x, pos.y + 1, pos.z};
    for (u32 dir = 0; dir < 6; ++dir)
        if (dir != world::kDown && has_signal(step(above, dir), dir)) return true;
    return false;
}

// PistonBaseBlock.checkIfExtend
void Game::piston_check_if_extend(BlockState state, BlockPos pos) {
    const BlockInfo& info = world::block_info_of(state);
    const u32 direction = piston_facing(state, info);
    const bool extend = piston_neighbor_signal(pos, direction), extended = piston_extended(state, info);
    if (extend && !extended) {
        if (Resolver(world_, pos, direction, true).resolve())
            block_event(pos.x, pos.y, pos.z, kTriggerExtend, static_cast<u8>(direction));
    } else if (!extend && extended) {
        const BlockPos pushed{pos.x + 2 * world::kStepX[direction], pos.y + 2 * world::kStepY[direction],
                              pos.z + 2 * world::kStepZ[direction]};
        const BlockState there = world_.block(pushed.x, pushed.y, pushed.z);
        u8 event = kTriggerContract;
        // A block it pushed is still on its way and has only begun: it is left where it is (a one-tick pulse drops its block).
        if (is_moving(there) && moving_facing(there) == direction) {
            if (const MovingPiston* m = moving_piston_at(pushed);
                m && m->extending && (m->progress_o < 0.5f || time_ == m->last_ticked || handling_tick_))
                event = kTriggerDrop;
        }
        block_event(pos.x, pos.y, pos.z, event, static_cast<u8>(direction));
    }
}

// PistonBaseBlock.triggerEvent
bool Game::piston_trigger_event(BlockState state, BlockPos pos, u8 b0, u8 b1) {
    const BlockInfo& info = world::block_info_of(state);
    const u32 direction = piston_facing(state, info);
    const BlockState extended_state = piston_with_extended(state, info, true);
    const bool sticky = world::block_of(state) == world::block_of(gen::block::kStickyPiston);
    const bool extend = piston_neighbor_signal(pos, direction);
    if (extend && (b0 == kTriggerContract || b0 == kTriggerDrop)) {
        set_block(pos, extended_state, kUpdateClients);
        return false;
    }
    if (!extend && b0 == kTriggerExtend) return false;
    const double x = pos.x + 0.5, y = pos.y + 0.5, z = pos.z + 0.5;
    if (b0 == kTriggerExtend) {
        if (!piston_move_blocks(pos, direction, true, sticky)) return false;
        set_block(pos, extended_state, kUpdateAll | kUpdateMoveByPiston);
        play_sound(gen::sound::kBlockPistonExtend, cb::Sound::kSourceBlocks, x, y, z, 0.5f, random_float() * 0.25f + 0.6f);
        game_event(events::kBlockActivate, pos, kNone, extended_state);
    } else if (b0 == kTriggerContract || b0 == kTriggerDrop) {
        const BlockPos arm = step(pos, direction);
        if (MovingPiston* previous = moving_piston_at(arm)) moving_piston_final_tick(static_cast<u32>(previous - moving_.data()));
        const BlockState moving = moving_state(direction, sticky);
        set_block(pos, moving, kUpdateUnseen | kUpdateKnownShape | kUpdateSkipContainer);
        // (The base on its way back: "defaultBlockState().setValue(FACING, Direction.from3DDataValue(b1 & 7))".)
        set_moving_piston(pos, piston_with_facing(info, (b1 & 7) % 6), direction, false, true);
        update_neighbors_at(pos, world::block_of(moving));
        update_neighbour_shapes(moving, pos, kUpdateClients, kUpdateLimit);
        if (sticky) {
            const BlockPos two{pos.x + 2 * world::kStepX[direction], pos.y + 2 * world::kStepY[direction],
                               pos.z + 2 * world::kStepZ[direction]};
            const BlockState moving_state_there = world_.block(two.x, two.y, two.z);
            bool piston_piece = false;
            if (is_moving(moving_state_there)) {
                if (MovingPiston* m = moving_piston_at(two); m && m->direction == direction && m->extending) {
                    moving_piston_final_tick(static_cast<u32>(m - moving_.data()));
                    piston_piece = true;
                }
            }
            if (!piston_piece) {
                if (b0 == kTriggerContract && !world::is_air(moving_state_there) &&
                    is_pushable(world_, moving_state_there, two, world::opposite(direction), false, direction) &&
                    ((st::kPush[moving_state_there] & st::kPushMask) == st::kPushPull || is_piston_base(moving_state_there)))
                    piston_move_blocks(pos, direction, false, sticky);
                else
                    remove_block(arm);
            }
        } else {
            remove_block(arm);
        }
        play_sound(gen::sound::kBlockPistonContract, cb::Sound::kSourceBlocks, x, y, z, 0.5f, random_float() * 0.15f + 0.6f);
        game_event(events::kBlockDeactivate, pos, kNone, moving);
    }
    return true;
}

// PistonBaseBlock.moveBlocks
bool Game::piston_move_blocks(BlockPos piston_pos, u32 direction, bool extending, bool sticky) {
    const BlockPos arm = step(piston_pos, direction);
    if (!extending && world::block_info_of(world_.block(arm.x, arm.y, arm.z)).kind == block_kind::kPistonHead)
        set_block(arm, world::kAir, kUpdateUnseen | kUpdateKnownShape | kUpdateSkipContainer);
    Resolver resolver(world_, piston_pos, direction, extending);
    if (!resolver.resolve()) return false;
    const u32 n = resolver.pushed, destroyed = static_cast<u32>(resolver.to_destroy.size());
    // deleteAfterMove: a HashMap of the places the blocks leave, by where they are. What is still in it once the
    // blocks have moved is walked in the map's own order: by bucket, and within one by when it was put in.
    struct Leaving {
        BlockPos pos;
        BlockState state;
        bool there;
    };
    Leaving leaving[kMaxPushDepth + 1];
    BlockState shapes[kMaxPushDepth + 1];
    for (u32 i = 0; i < n; ++i) {
        const BlockPos pos = resolver.to_push[i];
        shapes[i] = world_.block(pos.x, pos.y, pos.z);
        leaving[i] = {pos, shapes[i], true};
    }
    const auto forget = [&](BlockPos pos) {
        for (u32 i = 0; i < n; ++i)
            if (same(leaving[i].pos, pos)) leaving[i].there = false;
    };
    std::vector<BlockState>& to_update = piston_scratch_;
    to_update.clear();
    const u32 push_direction = extending ? direction : world::opposite(direction);
    for (u32 i = destroyed; i-- > 0;) {
        const BlockPos pos = resolver.to_destroy[i];
        const BlockState state = world_.block(pos.x, pos.y, pos.z);
        drop_resources(state, pos);
        set_block(pos, world::kAir, kUpdateClients | kUpdateKnownShape);
        game_event(events::kBlockDestroy, pos, kNone, state);
        to_update.push_back(state);
    }
    for (u32 i = n; i-- > 0;) {
        BlockPos pos = resolver.to_push[i];
        const BlockState state = world_.block(pos.x, pos.y, pos.z);
        pos = step(pos, push_direction);
        forget(pos);
        const BlockState moving = moving_state(direction, false);
        set_block(pos, moving, kUpdateUnseen | kUpdateMoveByPiston | kUpdateSkipContainer);
        set_moving_piston(pos, shapes[i], direction, extending, false);
        to_update.push_back(state);
    }
    if (extending) {
        const BlockState head = piston_head_state(direction, false, sticky);
        forget(arm);
        set_block(arm, moving_state(direction, sticky), kUpdateUnseen | kUpdateMoveByPiston | kUpdateSkipContainer);
        set_moving_piston(arm, head, direction, true, true);
    }
    // The map's order.
    u32 order[kMaxPushDepth + 1], left = 0;
    for (u32 bucket = 0; bucket < 16; ++bucket)
        for (u32 i = 0; i < n; ++i)
            if (leaving[i].there && java_hash_bucket(leaving[i].pos) == bucket) order[left++] = i;
    for (u32 k = 0; k < left; ++k)
        set_block(leaving[order[k]].pos, world::kAir, kUpdateClients | kUpdateKnownShape | kUpdateMoveByPiston);
    for (u32 k = 0; k < left; ++k) {
        const Leaving& l = leaving[order[k]];
        update_indirect_neighbour_shapes(l.state, l.pos, kUpdateClients, kUpdateLimit);
        update_neighbour_shapes(world::kAir, l.pos, kUpdateClients, kUpdateLimit);
        update_indirect_neighbour_shapes(world::kAir, l.pos, kUpdateClients, kUpdateLimit);
    }
    // (piston_scratch_ may be used again by what the updates below set off: a copy of the few states.)
    BlockState updates[2 * kMaxPushDepth + 2];
    const u32 update_count = std::min<u32>(static_cast<u32>(to_update.size()), 2 * kMaxPushDepth + 2);
    std::copy(to_update.begin(), to_update.begin() + update_count, updates);
    u32 index = 0;
    for (u32 i = destroyed; i-- > 0 && index < update_count;) {
        const BlockState state = updates[index++];
        const BlockPos pos = resolver.to_destroy[i];
        if (st::kHooks[state] & st::kHookRemoved) affect_neighbors_after_removal(state, pos, false);
        update_indirect_neighbour_shapes(state, pos, kUpdateClients, kUpdateLimit);
        update_neighbors_at(pos, world::block_of(state));
    }
    for (u32 i = n; i-- > 0 && index < update_count;) update_neighbors_at(resolver.to_push[i], world::block_of(updates[index++]));
    if (extending) update_neighbors_at(arm, world::block_of(gen::block::kPistonHead));
    return true;
}

// ---------------------------------------------------------------------------- what is in the way

// PistonMovingBlockEntity.moveCollidedEntities: what the block runs into on this half of its way is pushed ahead
// of it.
void Game::move_collided_entities(u32 data, float new_progress) {
    const MovingPiston m = moving_[data];
    const BlockPos pos{m.x, m.y, m.z};
    const u32 movement = m.extending ? m.direction : world::opposite(m.direction);
    const double delta_progress = static_cast<double>(new_progress - m.progress);
    // getCollisionRelatedBlockState: the base on its way back counts as its head, short once it is a quarter in.
    BlockState shape_state = m.moved;
    if (!m.extending && m.source && is_piston_base(m.moved)) {
        const BlockInfo& info = world::block_info_of(m.moved);
        shape_state = piston_head_state(piston_facing(m.moved, info), m.progress > 0.25f,
                                        world::block_of(m.moved) == world::block_of(gen::block::kStickyPiston));
    }
    bool dynamic = false;
    const std::span<const world::Box> boxes = world::collision_boxes(shape_state, dynamic);
    if (boxes.empty()) return;
    // moveByPositionAndProgress: where the shape is now - the block's place, less what is left of the way.
    const double current = static_cast<double>(m.extending ? m.progress - 1.0f : 1.0f - m.progress);
    const double ox = pos.x + current * world::kStepX[m.direction], oy = pos.y + current * world::kStepY[m.direction],
                 oz = pos.z + current * world::kStepZ[m.direction];
    const auto moved_box = [&](const world::Box& b) {
        return world::Aabb{{b.min[0] + ox, b.min[1] + oy, b.min[2] + oz}, {b.max[0] + ox, b.max[1] + oy, b.max[2] + oz}};
    };
    // PistonMath.getMovementArea: the slab the box's leading face sweeps over.
    const auto movement_area = [&](const world::Aabb& box) {
        const u32 axis = movement == world::kWest || movement == world::kEast ? 0 : movement < world::kNorth ? 1 : 2;
        const bool positive = movement == world::kEast || movement == world::kUp || movement == world::kSouth;
        const double delta = delta_progress * (positive ? 1.0 : -1.0);
        const double lo = std::min(delta, 0.0), hi = std::max(delta, 0.0);
        world::Aabb area = box;
        const double face = positive ? box.max[axis] : box.min[axis];
        area.min[axis] = face + lo, area.max[axis] = face + hi;
        return area;
    };
    world::Aabb bounds = moved_box(boxes[0]);
    for (const world::Box& b : boxes) {
        const world::Aabb a = moved_box(b);
        for (u32 k = 0; k < 3; ++k)
            bounds.min[k] = std::min(bounds.min[k], a.min[k]), bounds.max[k] = std::max(bounds.max[k], a.max[k]);
    }
    world::Aabb search = movement_area(bounds);
    for (u32 k = 0; k < 3; ++k)
        search.min[k] = std::min(search.min[k], bounds.min[k]), search.max[k] = std::max(search.max[k], bounds.max[k]);
    piston_entities_.clear();
    collect_entities(search, piston_entities_);
    if (piston_entities_.empty()) return;
    const bool bounce = world::block_of(m.moved) == world::block_of(gen::block::kSlimeBlock);
    for (usize e = 0; e < piston_entities_.size(); ++e) {
        u32 row = ents_.resolve(piston_entities_[e]);
        if (row == kNone) continue;
        // (A player too - "entity.canSimulateMovement()": its velocity on the server, as its client's by the same block.)
        if (bounce) {  // a block of slime throws what it pushes: its speed along the way is one
            if (movement == world::kWest || movement == world::kEast)
                ents_.vx[row] = world::kStepX[movement];
            else if (movement < world::kNorth)
                ents_.vy[row] = world::kStepY[movement];
            else
                ents_.vz[row] = world::kStepZ[movement];
        }
        const world::Aabb entity = box_of(row);
        double delta = 0;
        for (const world::Box& b : boxes) {
            const world::Aabb moving = movement_area(moved_box(b));
            if (!world::intersects(moving, entity)) continue;
            // getMovement: how far the entity has to go to be clear of it
            double out;
            switch (movement) {
                case world::kEast: out = moving.max[0] - entity.min[0]; break;
                case world::kWest: out = entity.max[0] - moving.min[0]; break;
                case world::kUp: out = moving.max[1] - entity.min[1]; break;
                case world::kDown: out = entity.max[1] - moving.min[1]; break;
                case world::kSouth: out = moving.max[2] - entity.min[2]; break;
                default: out = entity.max[2] - moving.min[2]; break;
            }
            delta = std::max(delta, out);
            if (delta >= delta_progress) break;
        }
        if (delta <= 0) continue;
        delta = std::min(delta, delta_progress) + 0.01;
        move_entity_by_piston(row, movement, movement, delta);
        // "if (!self.extending && self.isSourcePiston) fixEntityWithinPistonBase(pos, entity, movement, deltaProgress)"
        if (!m.extending && m.source && (row = ents_.resolve(piston_entities_[e])) != kNone)
            fix_entity_within_piston_base(pos, row, movement, delta_progress);
    }
}

// PistonMovingBlockEntity.fixEntityWithinPistonBase: what the head pushed back into the base it is drawn into
// is put out of the base again, the way it came - if it is in it no deeper than it reaches into it.
void Game::fix_entity_within_piston_base(BlockPos pos, u32 row, u32 direction, double delta_progress) {
    const world::Aabb entity = box_of(row);
    const world::Aabb box{{static_cast<double>(pos.x), static_cast<double>(pos.y), static_cast<double>(pos.z)},
                          {pos.x + 1.0, pos.y + 1.0, pos.z + 1.0}};
    if (!world::intersects(entity, box)) return;
    const u32 opposite = world::opposite(direction);
    world::Aabb both;  // AABB.intersect
    for (u32 k = 0; k < 3; ++k)
        both.min[k] = std::max(entity.min[k], box.min[k]), both.max[k] = std::min(entity.max[k], box.max[k]);
    const auto movement = [&](const world::Aabb& of) {  // getMovement(box, opposite, of)
        switch (opposite) {
            case world::kEast: return box.max[0] - of.min[0];
            case world::kWest: return of.max[0] - box.min[0];
            case world::kUp: return box.max[1] - of.min[1];
            case world::kDown: return of.max[1] - box.min[1];
            case world::kSouth: return box.max[2] - of.min[2];
            default: return of.max[2] - box.min[2];
        }
    };
    double delta = movement(entity) + 0.01;
    const double delta_intersected = movement(both) + 0.01;
    if (!(std::fabs(delta - delta_intersected) < 0.01)) return;
    delta = std::min(delta, delta_progress) + 0.01;
    move_entity_by_piston(row, direction, opposite, delta);
}

// PistonMovingBlockEntity.moveStuckEntities: what stands on a block of honey that moves sideways goes with it.
void Game::move_stuck_entities(u32 data, float new_progress) {
    const MovingPiston m = moving_[data];
    if (world::block_of(m.moved) != world::block_of(gen::block::kHoneyBlock)) return;
    const u32 movement = m.extending ? m.direction : world::opposite(m.direction);
    if (movement < world::kNorth) return;
    const BlockPos pos{m.x, m.y, m.z};
    bool dynamic = false;
    double top = 0;
    for (const world::Box& b : world::collision_boxes(m.moved, dynamic)) top = std::max(top, b.max[1]);
    const double current = static_cast<double>(m.extending ? m.progress - 1.0f : 1.0f - m.progress);
    const double ox = pos.x + current * world::kStepX[m.direction], oy = pos.y + current * world::kStepY[m.direction],
                 oz = pos.z + current * world::kStepZ[m.direction];
    const world::Aabb area{{ox, oy + top, oz}, {ox + 1.0, oy + 1.5000010000000001, oz + 1.0}};
    const double delta = static_cast<double>(new_progress - m.progress);
    piston_entities_.clear();
    collect_entities(area, piston_entities_);
    for (usize e = 0; e < piston_entities_.size(); ++e) {
        const u32 row = ents_.resolve(piston_entities_[e]);
        if (row == kNone) continue;
        // matchesStickyCritera: on the ground, and on this block or within it from above
        if (!(ents_.flags[row] & entity::flag::kOnGround)) continue;
        if (ents_.x[row] < area.min[0] || ents_.x[row] > area.max[0] || ents_.z[row] < area.min[2] || ents_.z[row] > area.max[2])
            continue;
        move_entity_by_piston(row, movement, movement, delta);
    }
}

// Level.getEntities(null, box): everything that is no spectator and touches the box, as handles.
void Game::collect_entities(const world::Aabb& box, std::vector<entity::Handle>& out) {
    const u32 np = static_cast<u32>(players_.size());
    const auto take = [&](u32 row) {
        if (!out_of_search(ents_.y[row], box.max[1]) && world::intersects(box_of(row), box) && !out_of_sections(row, box))
            out.push_back(ents_.handle(row));
    };
    if (push_grid_.size() != 0) {
        const double wide = static_cast<double>(push_half_width_);
        push_grid_.for_each(push_cell_of(box.min[0] - wide), push_cell_of(box.min[2] - wide), push_cell_of(box.max[0] + wide),
                            push_cell_of(box.max[2] + wide), [&](u32 slot) {
                                const u32 row = ents_.by_slot(slot);
                                if (row >= np || !players_[row].spectator()) take(row);  // (EntitySelector.NO_SPECTATORS)
                            });
    }
    const auto in_grid = [&](const ItemGrid& grid, u32 type) {
        const double half = static_cast<double>(entity_type::kInfo[type].width / 2.0f);
        grid.for_each(item_cell_of(box.min[0] - half), item_cell_of(box.min[2] - half), item_cell_of(box.max[0] + half),
                      item_cell_of(box.max[2] + half), [&](u32 slot) { take(ents_.by_slot(slot)); });
    };
    in_grid(item_grid_, entity_type::kItem);
    if (orb_count_ != 0) in_grid(orb_grid_, entity_type::kExperienceOrb);
    // The arrows in the ground, tridents too, those that a push has just brought out of it, and a trident on its way back, which
    // goes through everything and is shifted all the same (sync_arrow_grid; Entity.move: "if (noPhysics) setPos(...)"). (Left
    // out: whatever else flies - it is by before the block is.)
    if (UNLIKELY(arrow_grid_.size() != 0)) {
        arrow_grid_.for_each(item_cell_of(box.min[0] - 0.25), item_cell_of(box.min[2] - 0.25), item_cell_of(box.max[0] + 0.25),
                             item_cell_of(box.max[2] + 0.25), [&](u32 slot) { take(ents_.by_slot(slot)); });
    }
    // (Of what nothing moves, what hangs, and a lead's knot too: it is taken down.)
    if (UNLIKELY(!hung_.empty() || type_count(proto::gen::entity_type::kLeashKnot) != 0)) {
        const double wide = static_cast<double>(still_half_width_);
        still_grid_.for_each(push_cell_of(box.min[0] - wide), push_cell_of(box.min[2] - wide), push_cell_of(box.max[0] + wide),
                             push_cell_of(box.max[2] + wide), [&](u32 slot) {
                                 if (const u32 row = ents_.by_slot(slot); attached(row)) take(row);
                             });
    }
    for (const u32 slot : tnt_) take(ents_.by_slot(slot));
    for (const u32 slot : falling_slots_) take(ents_.by_slot(slot));
    // (...and beside that an end crystal and an evoker's fangs can be moved, and nothing else: Game::move_entity.)
    if (UNLIKELY(type_count(entity_type::kEndCrystal) != 0)) {
        std::vector<u32>& rows = crystal_rows_;
        crystals_in(box, rows);
        for (const u32 row : rows) out.push_back(ents_.handle(row));
    }
    if (UNLIKELY(!fangs_.none())) fangs_.each([&](u32 slot, const Fangs&) { take(ents_.by_slot(slot)); });
}

// PistonMovingBlockEntity.moveEntityByPiston: Entity.move(MoverType.PISTON, ...) - no more than 0.51 a tick along
// each axis (Entity.limitPistonMovement) - with the blocks that go the piston's way out of its way (`noclip`), and
// the blocks it is in then are told.
void Game::move_entity_by_piston(u32 row, u32 noclip, u32 movement, double delta) {
    const u32 slot = ents_.slot[row];
    if (UNLIKELY(row >= players_.size() && attached(row))) {  // BlockAttachedEntity.move: "delta.lengthSqr() > 0.0"
        if (delta != 0.0) knock_off(row);
        return;
    }
    if (slot >= movers_.size()) return;
    Mover& mv = movers_[slot];
    double d[3] = {delta * world::kStepX[movement], delta * world::kStepY[movement], delta * world::kStepZ[movement]};
    // Entity.limitPistonMovement: what pistons have moved it this tick, a signed sum an axis, stops at 0.51. (Not of what goes
    // through blocks, as an item that is in one: "if (noPhysics)" stands before it in Entity.move, and returns.)
    if (LIKELY(!mv.body.no_physics)) {
        if (mv.piston_tick != time_) mv.piston_tick = time_, mv.piston_delta[0] = mv.piston_delta[1] = mv.piston_delta[2] = 0;
        for (u32 a = 0; a < 3; ++a) {
            if (d[a] == 0) continue;
            const double total = std::clamp(d[a] + mv.piston_delta[a], -0.51, 0.51);
            d[a] = total - mv.piston_delta[a];
            mv.piston_delta[a] = total;
            if (std::fabs(d[a]) <= 9.999999747378752e-6) d[a] = 0;
        }
        if (d[0] == 0 && d[1] == 0 && d[2] == 0) return;
    }
    piston_noclip_ = noclip;
    move_entity(row, d[0], d[1], d[2], true);
    piston_noclip_ = kNone;
}

// Entity.move(mover, delta) from outside the entity's own tick - a piston's push, a shulker box's lid - and, of a
// piston's (`effects`), Entity.applyEffectsFromBlocks for where that took it.
//
// A player's body is moved the same way: where it is, is the server's to say between two of its client's reports,
// and the client - which moves itself by the same block - reports the same place next. Nothing else of the body
// is touched: what it stands on and how far it fell is asked when that report comes (phys::player_moved). But the way
// counts towards its next step, which may be due with it.
void Game::move_entity(u32 row, double dx, double dy, double dz, bool effects) {
    // BlockAttachedEntity.move: "delta.lengthSqr() > 0.0" takes it down - a lid, a shulker that opens. (Its row is gone then.)
    if (UNLIKELY(row >= players_.size() && attached(row))) {
        if (dx * dx + dy * dy + dz * dz > 0.0) knock_off(row);
        return;
    }
    const u32 slot = ents_.slot[row];
    if (slot >= movers_.size()) return;
    Mover& mv = movers_[slot];
    namespace gp = proto::gen::physics;
    if (row < players_.size()) {
        phys::OwnWay& own = players_[row].own;
        phys::Body body = mv.body;
        body.no_physics = players_[row].spectator();
        body.on_ground = own.on_ground;
        phys::Motion m = motion_of(row);
        // "if (moverType != MoverType.PISTON) delta = delta.multiply(stuckSpeedMultiplier)": a cobweb does not hold a piston
        // back - and lets go, as of any move.
        if (UNLIKELY(body.stuck[0] != 0) && effects)
            for (u32 a = 0; a < 3; ++a) body.stuck[a] = m.vel[a] = 0;
        phys::World w = phys_world();
        phys::move(w, player_kind(row), m, body, dx, dy, dz);
        keep_velocity(row, m);
        for (u32 a = 0; a < 3; ++a) own.heard_at[a] = m.pos[a], mv.body.stuck[a] = body.stuck[a];
        own.on_ground = body.on_ground;
        own.stands = false;  // (its next travel finds what is under it there)
        mv.body.vertical_collision_below = body.vertical_collision_below;
        mv.body.move_dist = body.move_dist, mv.body.next_step = body.next_step;
        ents_.x[row] = m.pos[0], ents_.y[row] = m.pos[1], ents_.z[row] = m.pos[2];
        ents_.flags[row] |= entity::flag::kMoved;
        // "if (movedVertically || isLocalInstanceAuthoritative()) setOnGroundWithMovement(verticalCollisionBelow, ...)":
        // what is pushed up or down is on the ground if that stopped it, and in the air if not - until its client
        // says (which is why being lifted is no jump: handleMovePlayer asks whether it was on the ground).
        if (dy != 0) {
            if (body.on_ground)
                ents_.flags[row] |= entity::flag::kOnGround;
            else
                ents_.flags[row] &= static_cast<u16>(~entity::flag::kOnGround);
        }
        move_in_push_grid(slot, m.pos[0], m.pos[2]);
        const i32 cx = chunk_of(m.pos[0]), cz = chunk_of(m.pos[2]);
        if (UNLIKELY(cx != pcx_[row] || cz != pcz_[row])) apply_view(row, cx, cz, pview_[row]);
        if (UNLIKELY(body.happened)) tell_move(row, body);
        if (UNLIKELY(body.heard)) play_step(row, body);
        return;
    }
    if (mv.kind == gp::kMoverNone) return;
    wake(slot);
    phys::Kind own;
    const bool living = mv.kind == gp::kMoverLiving || mv.kind == gp::kMoverArmorStand || mv.kind == gp::kMoverDragon;
    // (Entity.collide asks getBoundingBox: a calf is pushed on to where a cow is stopped.)
    const entity::Cold* const cold = ents_.cold(row);
    const bool own_body = living && (mv.own_physics || (UNLIKELY(cold != nullptr) && has_own_size(row, *cold)));
    if (UNLIKELY(own_body)) own = kind_of(slot, row);
    const bool arrow = mv.kind == gp::kMoverShot;  // (of what flies, what stays where it hits: collect_entities)
    const phys::Kind& kind = UNLIKELY(arrow)             ? (shots_[slot].arrow.in_ground ? phys::kArrowInGround : phys::kArrow)
                             : mv.kind == gp::kMoverItem ? phys::kItem
                             : mv.kind == gp::kMoverTnt  ? phys::kTnt
                             : mv.kind == gp::kMoverFallingBlock ? phys::kFallingBlock
                             : mv.kind == gp::kMoverOrb          ? phys::kOrb
                             : mv.kind == kMoverCrystal          ? phys::kCrystal
                             : mv.kind == kMoverFangs            ? phys::kFangs
                             : mv.kind == gp::kMoverBoat         ? phys::kBoat
                             : mv.kind == gp::kMoverMinecart     ? phys::kMinecart
                             : own_body                          ? own
                                                                 : phys::living_kind(ents_.type[row]);
    phys::Motion m = motion_of(row);
    phys::World w = phys_world(slot);
    const double before[3] = {m.pos[0], m.pos[1], m.pos[2]};
    // Entity.move: "if (moverType != MoverType.PISTON) delta = delta.multiply(stuckSpeedMultiplier)", and whoever the mover is,
    // it is stuck no longer and has no velocity: a cobweb takes its part of what a lid pushes - a shulker box's, a shulker's -
    // and does not hold a piston back.
    if (double* const stuck = mv.body.stuck; UNLIKELY(stuck[0] != 0) && !mv.body.no_physics) {
        if (!effects) dx = dx * stuck[0], dy = dy * stuck[1], dz = dz * stuck[2];
        for (u32 a = 0; a < 3; ++a) stuck[a] = m.vel[a] = 0;
    }
    // (A shulker that is open at a wall or a ceiling is no upright body: what stops the box it has - getBoundingBox - stops it.
    // The body that is moved then is as much of that box as stands upright where it is.)
    if (UNLIKELY(ents_.type[row] == entity_type::kShulker)) {
        const world::Aabb box = box_of(row);
        const double push[3] = {dx, dy, dz};
        double left[3];
        std::vector<world::Aabb>& walls = phys_scratch_.walls;
        walls.clear();
        walls_in(world::expand_towards(world::expand_towards(box, dx, dy, dz), 0.0, static_cast<double>(kind.max_up_step), 0.0),
                 slot, &walls);
        world::collide(world_, box, push, kind.max_up_step, mv.body.on_ground, left, phys_scratch_.collide, world::kAskSections,
                       {world::Who::kSnowNone, m.pos[1], true}, walls);
        dx = left[0], dy = left[1], dz = left[2];
        own.height = static_cast<float>(box.max[1] - m.pos[1]);
    }
    // (What a piston does to it is no way of its tick: "entity.removeLatestMovementRecording()", below.)
    const phys::Movement way = mv.body.last[0];
    const u8 ways = mv.body.moves;
    const double went_before = mv.body.went_before;
    phys::move(w, kind, m, mv.body, dx, dy, dz);
    if (UNLIKELY(arrow)) {  // AbstractArrow.move: out of what it was in it falls - and is pushed on, with the rest of the way
        if (phys::arrow_pushed(w, m, shots_[slot].arrow, &random_float_of, this))
            ents_.set_arrow_flag(row, entity::shot::kInGround, false);
        shots_[slot].loose_until = time_ + 1;
    }
    // AbstractMinecart.move: "super.move(moverType, delta); applyEffectsFromBlocks(); updateFallDistanceAndCheckFallDamage(...)"
    // - over no way, from where it is to where it is, and then over the way: it comes down from as high as it had fallen before,
    // and once more. Nothing of the way is left for its own tick to ask.
    if (UNLIKELY(mv.kind == gp::kMoverMinecart)) {
        phys::fell(w, kind, m, mv.body, 0.0);
        phys::fell(w, kind, m, mv.body, m.pos[1] - before[1]);
        mv.body.moves = 0;
    }
    // "entity.applyEffectsFromBlocks(previousPos, entity.position()); entity.removeLatestMovementRecording()": over that way,
    // here and now, and its own tick asks nothing of it any more. (What a lid pushes its own tick alone asks.)
    if (effects) {
        phys::apply_effects_over(w, kind, m, mv.body, before);
        mv.body.last[0] = way, mv.body.moves = ways, mv.body.went_before = went_before;
    }
    if (UNLIKELY(mv.kind == gp::kMoverBoat) && effects) boats_.find(slot)->way.last_yd = m.vel[1];  // (its checkFallDamage)
    // (Entity.move puts it there by setPos - and a shulker's is the middle of a block: Shulker.setPos.)
    if (UNLIKELY(ents_.type[row] == entity_type::kShulker)) {
        mv.body.on_ground = false;
        return shulker_set_pos(row, m.pos[0], m.pos[1], m.pos[2]);
    }
    // (Entity.move sets no hasImpulse: who watches hears of it when the tracker next looks, as of any move.)
    store_motion(row, m, mv.body);
    // What is pushed is heard to go, as what walks is. (Pushed sideways that is a stroke or a climb alone: such a move ends
    // off the ground - "verticalCollisionBelow" of one with no height is false - and its step comes in its own next tick.)
    if (UNLIKELY(mv.body.happened)) tell_move(row, mv.body);
    if (UNLIKELY(mv.body.heard)) play_step(row, mv.body);
    if (mv.kind == gp::kMoverItem)
        move_item_cell(slot, before[0], before[2]);
    else if (mv.kind == gp::kMoverOrb)
        move_orb_cell(slot, before[0], before[2]);
    else if (UNLIKELY(mv.kind == kMoverCrystal || mv.kind == kMoverFangs))
        move_in_still_grid(slot, m.pos[0], m.pos[2]);
    else if (UNLIKELY(arrow)) {
        sync_arrow_grid(slot);
        if (UNLIKELY(shot_cells_kept_)) move_in_shot_cells(slot);
    } else if (living || mv.kind == gp::kMoverBoat || mv.kind == gp::kMoverMinecart) {
        move_in_push_grid(slot, m.pos[0], m.pos[2]);
        // (It came there by other means than its own tick, as by a teleport: who rests there pushes it in the next.)
        wake_touching(box_of(row), slot);
        if (UNLIKELY(mv.wall != kNone)) wake_at_wall(row);  // (and a boat is a wall to what lies there)
    }
}

// ---------------------------------------------------------------------------- what it is to an entity

// Dimension::moving_shape: the collision shape of a block whose shape is its block entity's.
i32 Game::moving_shape_of(const void* game, i32 x, i32 y, i32 z, BlockState s, double out[][6]) {
    const Game& g = *static_cast<const Game*>(game);
    if (world::block_info_of(s).kind == block_kind::kShulkerBox) return g.shulker_shape({x, y, z}, s, out);
    return g.moving_piston_shape({x, y, z}, out);
}

// PistonMovingBlockEntity.getCollisionShape, moved to its block: the moved block's shape where it is on its way
// (a piston's own piece: the head, short for the last quarter of its way in or the first of its way out) - and,
// of a base that draws its head in, the base's shape besides. To what a piston pushes its own way just now
// (piston_noclip_) only that base is there. As boxes, each for itself.
i32 Game::moving_piston_shape(BlockPos pos, double out[][6]) const {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity) || ref->type != be_type::kPiston) return 0;
    const MovingPiston& m = moving_[ref->data];
    u32 n = 0;
    const auto add = [&](BlockState state, double dx, double dy, double dz) {
        bool dynamic = false;
        for (const world::Box& b : world::collision_boxes(state, dynamic)) {
            if (n == world::Dimension::kMovingBoxes) return;
            // VoxelShape.move twice - by how far along it is, then to its block: (coordinate + offset) + block.
            double* o = out[n++];
            o[0] = b.min[0] + dx + pos.x, o[1] = b.min[1] + dy + pos.y, o[2] = b.min[2] + dz + pos.z;
            o[3] = b.max[0] + dx + pos.x, o[4] = b.max[1] + dy + pos.y, o[5] = b.max[2] + dz + pos.z;
        }
    };
    const bool base = !m.extending && m.source && is_piston_base(m.moved);
    if (base) add(piston_with_extended(m.moved, world::block_info_of(m.moved), true), 0.0, 0.0, 0.0);
    const u32 movement = m.extending ? m.direction : world::opposite(m.direction);
    if (static_cast<double>(m.progress) < 1.0 && piston_noclip_ == movement) return static_cast<i32>(n);
    const BlockState state =
        m.source ? piston_head_state(m.direction, m.extending != (1.0f - m.progress < 0.25f), false) : m.moved;
    const float extended = m.extending ? m.progress - 1.0f : 1.0f - m.progress;  // getExtendedProgress
    add(state, static_cast<double>(static_cast<float>(world::kStepX[m.direction]) * extended),
        static_cast<double>(static_cast<float>(world::kStepY[m.direction]) * extended),
        static_cast<double>(static_cast<float>(world::kStepZ[m.direction]) * extended));
    return static_cast<i32>(n);
}

// ---------------------------------------------------------------------------- the hooks of the three blocks

void Game::piston_neighbor_changed(BlockState state, const BlockInfo& info, BlockPos pos, u32 source_block) {
    if (info.kind == block_kind::kPiston) return piston_check_if_extend(state, pos);
    // PistonHeadBlock.neighborChanged: the base behind it hears what it heard.
    if (info.kind == block_kind::kPistonHead && can_survive(state, pos))
        neighbor_changed_at(step(pos, world::opposite(head_facing(state))), source_block);
}

// PistonHeadBlock.affectNeighborsAfterRemoval: the base goes with its head, and drops.
void Game::piston_head_removed(BlockState old, BlockPos pos) {
    const BlockPos behind = step(pos, world::opposite(head_facing(old)));
    if (world::shapes::fits_head(old, world_.block(behind.x, behind.y, behind.z))) break_block(behind, true);
}

}  // namespace server
