// SPDX-License-Identifier: GPL-3.0-or-later
// Speleothems: the sulfur spike - a column that stands on what holds it or hangs from it, each block as thick as
// its place in the column says.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   SpeleothemBlock (getStateForPlacement, calculateTipDirection, calculateSpeleothemThickness,
//   isValidSpeleothemPlacement, isSpeleothemWithDirection, canSurvive, updateShape, tick, spawnFallingStalactite,
//   randomTick, isStalactiteStartPos, growStalactiteOrStalagmiteIfPossible, canGrow, findTip, findBlockVertical,
//   canTipGrow, isUnmergedTipWithDirection, grow, createSpeleothem, createMergedTips, growStalagmiteBelow,
//   isFreeHangingStalactite), SulfurSpikeBlock (getMaxGrowthLength, getStalactiteLandingSound)
// One that falls is server/falling.cpp's (what it hurts: FallingBlockEntity.causeFallDamage; what is heard of one
// that broke: Fallable.onBrokenAfterFall).
//
// The pointed dripstone is the other SpeleothemBlock, and of #speleothems: a spike beside one asks which way it
// points and how thick it is (the two have one layout), though nothing here makes a dripstone do anything.
//
// What is NOT here:
//   * a trident that breaks one (onProjectileHit): nothing throws a trident;
//   * the pointed dripstone: it drips (PointedDripstoneBlock.randomTick fills cauldrons, turns mud to clay), and
//     grows only under water.
#include "server/game.hpp"

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace props = proto::gen::props;

namespace {

namespace sp = props::sulfur_spike;  // thickness, vertical_direction (up, down), waterlogged
constexpr u32 kTipMerge = 0, kTip = 1, kFrustum = 2, kMiddle = 3, kBase = 4;  // SpeleothemThickness, as the states have it
constexpr float kGrowthChance = 0.011377778f;                                 // GROWTH_PROBABILITY_PER_RANDOM_TICK
constexpr i32 kStalagmiteSearch = 10;                                         // MAX_STALAGMITE_SEARCH_RANGE_WHEN_GROWING
constexpr i32 kStalactiteMinSize = 6,
              kStalactiteMaxDamage = 40;  // MAX_STALACTITE_HEIGHT_FOR_DAMAGE_CALCULATION, STALACTITE_MAX_DAMAGE

// BlockState.is(BlockTags.SPELEOTHEMS): the two blocks of the class (gen.py holds the tag to them).
bool speleothem(BlockState s) {
    const u32 block = world::block_of(s);
    return block == world::block_of(static_cast<BlockState>(sp::kFirst)) ||
           block == world::block_of(static_cast<BlockState>(props::pointed_dripstone::kFirst));
}
u32 thickness_of(BlockState s) { return (s - world::block_info_of(s).first_state) / sp::kThicknessStride; }
u32 tip_direction(BlockState s) {
    return (s - world::block_info_of(s).first_state) / sp::kVertical_directionStride % 2 ? world::kDown : world::kUp;
}
// isSpeleothemWithDirection
bool points(BlockState s, u32 dir) { return speleothem(s) && tip_direction(s) == dir; }
// isTip
bool tip(BlockState s, bool merged_too) {
    if (!speleothem(s)) return false;
    const u32 t = thickness_of(s);
    return t == kTip || (merged_too && t == kTipMerge);
}
BlockState made(const BlockInfo& block, u32 thickness, u32 dir, bool wet) {
    return static_cast<BlockState>(block.first_state + thickness * sp::kThicknessStride +
                                   (dir == world::kDown ? sp::kVertical_directionStride : 0) + (wet ? 0 : 1));
}
BlockPos step(BlockPos p, u32 dir) { return {p.x, p.y + world::kStepY[dir], p.z}; }

}  // namespace

// SpeleothemBlock.isValidSpeleothemPlacement: behind it - under one that points up, over one that points down -
// a whole face, or more of itself that points the same way.
bool Game::speleothem_holds(const BlockInfo& block, BlockPos pos, u32 dir) const {
    const BlockPos behind = step(pos, world::opposite(dir));
    const BlockState there = state_for_client(behind);
    return face_sturdy_at(behind, dir) || (points(there, dir) && world::block_of(there) == world::block_of(block.default_state));
}

// SpeleothemBlock.calculateSpeleothemThickness: a tip where nothing of its kind goes on before it - merged with a
// tip of its own block that points at it, if that is wanted or the other is merged already; the frustum behind a
// tip; the base where nothing of its kind is behind it; else the middle.
u32 Game::speleothem_thickness(const BlockInfo& block, BlockPos pos, u32 dir, bool merge) const {
    const u32 back = world::opposite(dir);
    const BlockState front = state_for_client(step(pos, dir));
    if (points(front, back) && world::block_of(front) == world::block_of(block.default_state))
        return merge || thickness_of(front) == kTipMerge ? kTipMerge : kTip;
    if (!points(front, dir)) return kTip;
    if (const u32 t = thickness_of(front); t == kTip || t == kTipMerge) return kFrustum;
    return points(state_for_client(step(pos, back)), dir) ? kMiddle : kBase;
}

// SpeleothemBlock.getStateForPlacement: pointing away from where its placer looks - up, looking down - or the
// other way where only that holds it; a tip that merges with the one before it unless its placer sneaks; wet in
// a source of water.
BlockState Game::speleothem_for_placement(u32 pi, const BlockInfo& block, BlockPos at) const {
    // getNearestLookingVerticalDirection().getOpposite(): "entity.getViewXRot(1) < 0 ? UP : DOWN", turned round
    u32 dir = ents_.pitch[pi] < 0.0f ? world::kDown : world::kUp;
    if (!speleothem_holds(block, at, dir)) {
        dir = world::opposite(dir);
        if (!speleothem_holds(block, at, dir)) return world::Section::kNoState;
    }
    return made(block, speleothem_thickness(block, at, dir, !players_[pi].shift), dir,
                world::holds_water_source(state_for_client(at)));
}

bool Game::speleothem_survives(BlockState state, const BlockInfo& info, BlockPos pos) const {
    return speleothem_holds(info, pos, tip_direction(state));
}

// SpeleothemBlock.updateShape, of what changed over or under it: one that hangs and waits for its tick is left
// alone; one that lost what holds it asks for the tick it breaks or falls at - two ticks on for one that hangs,
// one for one that stands; else it is as thick as its place is now.
BlockState Game::speleothem_update(BlockState state, const BlockInfo& info, BlockPos pos, u32 dir) {
    if (dir != world::kUp && dir != world::kDown) return state;
    const u32 tip_dir = tip_direction(state);
    if (tip_dir == world::kDown && has_scheduled_tick(pos, state)) return state;
    if (dir == world::opposite(tip_dir) && !speleothem_holds(info, pos, tip_dir)) {
        schedule_tick(pos, state, tip_dir == world::kDown ? 2 : 1);
        return state;
    }
    const u32 thickness = speleothem_thickness(info, pos, tip_dir, thickness_of(state) == kTipMerge);
    return static_cast<BlockState>(state + (static_cast<i32>(thickness) - static_cast<i32>(thickness_of(state))) *
                                               static_cast<i32>(sp::kThicknessStride));
}

// SpeleothemBlock.tick: one that stands and is held by nothing breaks; one that hangs falls, and every block of
// its column under it (spawnFallingStalactite) - the tip hurts what it comes down on, the more the longer the
// column was (six blocks at least are counted).
void Game::tick_speleothem(BlockState state, const BlockInfo& info, BlockPos pos) {
    if (points(state, world::kUp)) {
        if (!speleothem_holds(info, pos, world::kUp)) break_block(pos, true);
        return;
    }
    BlockPos at = pos;
    BlockState falls = state;
    while (points(falls, world::kDown)) {
        const u32 slot = fall(at, falls);
        if (tip(falls, true)) {
            if (slot != kNone) {
                const i32 size = std::max(1 + pos.y - at.y, kStalactiteMinSize);
                falling_[slot].hurts = true;
                falling_[slot].damage_per_distance = 1.0f * static_cast<float>(size);
                falling_[slot].damage_max = kStalactiteMaxDamage;
            }
            break;
        }
        at.y -= 1;
        falls = state_for_client(at);
    }
}

// SpeleothemBlock.canTipGrow: before the tip is air - or the tip of its own block that points back at it, not
// yet merged - and no fluid.
bool Game::speleothem_tip_grows(BlockState tip_state, BlockPos tip_pos) const {
    const u32 dir = tip_direction(tip_state);
    const BlockState there = state_for_client(step(tip_pos, dir));
    if (world::fluid_of(there)) return false;
    if (world::is_air(there)) return true;
    return tip(there, false) && tip_direction(there) == world::opposite(dir) &&
           world::block_of(there) == world::block_of(tip_state);
}

// SpeleothemBlock.grow, of the block `info` from `from` towards `dir`: the two tips that meet are merged
// (createMergedTips); into air, or a block of water, a new tip (createSpeleothem: wet in a source of water).
void Game::grow_speleothem(const BlockInfo& info, BlockPos from, u32 dir) {
    const BlockPos target = step(from, dir);
    const BlockState there = state_for_client(target);
    const auto create = [&](BlockPos p, u32 way, u32 thickness) {
        set_block(p, made(info, thickness, way, world::holds_water_source(state_for_client(p))));
    };
    if (tip(there, false) && tip_direction(there) == world::opposite(dir) &&
        world::block_of(there) == world::block_of(info.default_state)) {
        // (the one that hangs first, then the one that stands)
        const BlockPos hangs = tip_direction(there) == world::kUp ? BlockPos{target.x, target.y + 1, target.z} : target;
        create(hangs, world::kDown, kTipMerge);
        create({hangs.x, hangs.y - 1, hangs.z}, world::kUp, kTipMerge);
    } else if (world::is_air(there) || world::block_of(there) == world::block_of(static_cast<BlockState>(gen::block::kWater))) {
        create(target, dir, kTip);
    }
}

// SpeleothemBlock.randomTick: now and then a column that hangs under the block it grows on (canGrow), from its
// first block (isStalactiteStartPos), and is no longer than its kind allows, grows at its tip - if that hangs
// free and dry and has room: a block longer, or - as likely - the one that stands under it does
// (growStalagmiteBelow: the first tip that points up within ten blocks, or a new one on the first ground).
void Game::random_tick_speleothem(BlockState state, const BlockInfo& info, BlockPos pos) {
    if (random_float() >= kGrowthChance) return;
    const u32 own = world::block_of(state);
    const BlockState over = state_for_client({pos.x, pos.y + 1, pos.z});
    if (!points(state, world::kDown) || world::block_of(over) == own) return;                    // isStalactiteStartPos
    if (world::block_of(over) != world::block_of(static_cast<BlockState>(info.alt[0]))) return;  // canGrow
    // findTip(start, level, pos, getMaxGrowthLength(), false): itself, or the first tip down its own column -
    // findBlockVertical's steps are counted from one.
    BlockPos tip_pos = pos;
    BlockState tip_state = state;
    if (!tip(state, false)) {
        bool found = false;
        for (i32 i = 1; i < static_cast<i32>(info.alt[1]); ++i) {
            tip_pos.y -= 1;
            tip_state = state_for_client(tip_pos);
            if (tip(tip_state, false)) {
                found = true;
                break;
            }
            if (tip_pos.y < world_.min_y() || tip_pos.y > world_.max_y() || world::block_of(tip_state) != own ||
                tip_direction(tip_state) != world::kDown)
                return;
        }
        if (!found) return;
    }
    // isFreeHangingStalactite: one that hangs, a tip that is not merged, dry.
    if (!points(tip_state, world::kDown) || thickness_of(tip_state) != kTip || world::fluid_of(tip_state)) return;
    if (!speleothem_tip_grows(tip_state, tip_pos)) return;
    if (random() >> 63) {  // nextBoolean
        grow_speleothem(info, tip_pos, world::kDown);
        return;
    }
    BlockPos at = tip_pos;
    for (i32 i = 0; i < kStalagmiteSearch; ++i) {
        at.y -= 1;
        const BlockState there = state_for_client(at);
        if (world::fluid_of(there)) return;
        if (tip(there, false) && tip_direction(there) == world::kUp && world::block_of(there) == own &&
            speleothem_tip_grows(there, at)) {
            grow_speleothem(info, at, world::kUp);
            return;
        }
        if (speleothem_holds(info, at, world::kUp) && !world::holds_water(state_for_client({at.x, at.y - 1, at.z}))) {
            grow_speleothem(info, {at.x, at.y - 1, at.z}, world::kUp);
            return;
        }
    }
}

}  // namespace server
