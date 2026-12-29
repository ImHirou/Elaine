// SPDX-License-Identifier: GPL-3.0-or-later
// Speleothems: the sulfur spike, the pointed dripstone and the icicle - a column that stands on what holds it or hangs from
// it, each block as thick as its place in the column says. The dripstone drips: what is over the block it hangs
// from - water, lava - fills a cauldron under its tip, and makes clay of mud. The icicle melts where it is warm: all of it but
// the block it hangs or stands by falls, or breaks.
//
// The rules are vanilla's, read from the 26.4 jar; each function names the method it follows:
//   SpeleothemBlock (getStateForPlacement, calculateTipDirection, calculateSpeleothemThickness,
//   isValidSpeleothemPlacement, isSpeleothemWithDirection, updateShape, tick, spawnFallingStalactite,
//   randomTick, isStalactiteStartPos, growStalactiteOrStalagmiteIfPossible, canGrow, findTip, findBlockVertical,
//   canTipGrow, isUnmergedTipWithDirection, grow, createSpeleothem, createMergedTips, growStalagmiteBelow,
//   isFreeHangingStalactite, isStalagmiteStartPos), SulfurSpikeBlock (getMaxGrowthLength, getStalactiteLandingSound),
//   IcicleBlock (getStateForPlacement, randomTick, isStartPos, wouldMelt, isAboveMeltingBlock, isTooBright, canGrow,
//   shouldMergeTips, getNaturalGrowthDirections, getMaxGrowthLength, getStalactiteLandingSound),
//   PointedDripstoneBlock (randomTick, maybeTransferFluid, getFluidAboveStalactite and its lambda, findRootBlock,
//   findFillableCauldronBelowStalactiteTip, findStalactiteTipAboveCauldron, getCauldronFillFluidType, canFillCauldron,
//   canGrow, blocksStalagmiteScan, canDripThrough, getStalactiteLandingSound), Block.pushEntitiesUp
// One that falls is server/blocks/falling.cpp's (what it hurts: FallingBlockEntity.causeFallDamage; what is heard of one
// that broke: Fallable.onBrokenAfterFall).
//
// (the blocks of the class have one layout, ahead of which the icicle has its `attached`: gen.py). What falls onto a stalagmite's
// tip is hurt the more for it (SpeleothemBlock.fallOnDamage, of the dripstone and the icicle: gen_physics, kFallStalagmite); what
// a cauldron does with a drop is server/blocks/cauldrons.cpp. A trident that comes fast breaks one: Game::shot_hits_block
// (onProjectileHit).
//
// What is NOT here:
//   * the drops a client sees fall (animateTick: its own).
#include "server/game.hpp"
#include "world/fluid.hpp"

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace props = proto::gen::props;
namespace st = world::state;

namespace {

namespace sp = props::sulfur_spike;  // thickness, vertical_direction (up, down), waterlogged
static_assert(props::icicle::kThicknessStride == sp::kThicknessStride &&
              props::icicle::kVertical_directionStride == sp::kVertical_directionStride);
constexpr u32 kTipMerge = 0, kTip = 1, kFrustum = 2, kMiddle = 3, kBase = 4;  // SpeleothemThickness, as the states have it
constexpr float kGrowthChance = 0.011377778f;                                 // GROWTH_PROBABILITY_PER_RANDOM_TICK
constexpr i32 kStalagmiteSearch = 10;                                         // MAX_STALAGMITE_SEARCH_RANGE_WHEN_GROWING
constexpr i32 kStalactiteMinSize = 6,
              kStalactiteMaxDamage = 40;  // MAX_STALACTITE_HEIGHT_FOR_DAMAGE_CALCULATION, STALACTITE_MAX_DAMAGE
// PointedDripstoneBlock: MAX_SEARCH_LENGTH_WHEN_CHECKING_DRIP_TYPE and ..._BETWEEN_STALACTITE_TIP_AND_CAULDRON (both
// findBlockVertical's, whose steps are counted from one: ten blocks), the two chances of a random tick.
constexpr i32 kDripSearch = 11;
constexpr float kWaterTransferChance = 0.17578125f, kLavaTransferChance = 0.05859375f;
constexpr u32 kMeltsAbove = 4;         // IcicleBlock.BREAKS_IF_ABOVE_LIGHT_LEVEL
constexpr u32 kLevelEventDrip = 1504;  // LevelEvent.PARTICLES_DRIPSTONE_DRIP... : a drop is seen at the tip

// BlockState.is(BlockTags.SPELEOTHEMS). (Whoever asks reads its tip and its thickness next, which the blocks of the class have:
// what else a data pack puts into the tag is an exception there, and none of them here.)
bool speleothem(BlockState s) {
    return world::is(s, world::tag::block::kSpeleothems) && world::block_info_of(s).kind == block_kind::kSpeleothem;
}
// The one that drips, grows only under water and lets no drop through what is in the way.
bool drips(const BlockInfo& info) { return info.first_state == props::pointed_dripstone::kFirst; }
// The one that melts, grows down alone and never to meet another.
bool melts(const BlockInfo& info) { return info.first_state == props::icicle::kFirst; }
u32 thickness_of(BlockState s) { return (s - world::block_info_of(s).first_state) / sp::kThicknessStride % 5; }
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
// (An icicle is `attached` where a hand has placed it so, and nowhere else.)
BlockState made(const BlockInfo& block, u32 thickness, u32 dir, bool wet, bool attached = false) {
    return static_cast<BlockState>(block.first_state + (melts(block) && !attached ? props::icicle::kAttachedStride : 0) +
                                   thickness * sp::kThicknessStride + (dir == world::kDown ? sp::kVertical_directionStride : 0) +
                                   (wet ? 0 : 1));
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
// a source of water. An icicle is attached where it is the first of its column.
BlockState Game::speleothem_for_placement(u32 pi, const BlockInfo& block, BlockPos at) const {
    // getNearestLookingVerticalDirection().getOpposite(): "entity.getViewXRot(1) < 0 ? UP : DOWN", turned round. (It is asked of
    // the player, and of nobody - a dispenser's - vanilla has an exception, which the dispenser takes for no.)
    if (pi == kNone) return world::Section::kNoState;
    u32 dir = ents_.pitch[pi] < 0.0f ? world::kDown : world::kUp;
    if (!speleothem_holds(block, at, dir)) {
        dir = world::opposite(dir);
        if (!speleothem_holds(block, at, dir)) return world::Section::kNoState;
    }
    return made(block, speleothem_thickness(block, at, dir, !placer_sneaks(pi)), dir,
                world::holds_water_source(state_for_client(at)), speleothem_starts(block, at, dir));
}

// isStalactiteStartPos, isStalagmiteStartPos, of one that points `dir`: the block behind it is none of its own.
bool Game::speleothem_starts(const BlockInfo& block, BlockPos pos, u32 dir) const {
    return world::block_of(state_for_client(step(pos, world::opposite(dir)))) != world::block_of(block.default_state);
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
    drop_stalactite(state, pos);
}

// SpeleothemBlock.spawnFallingStalactite: every block of the column from `pos` down falls.
void Game::drop_stalactite(BlockState state, BlockPos pos) {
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

// IcicleBlock.wouldMelt: where water does not stay, where a block's light is more than four, or a block or two over what
// #melts_icicle_above has.
bool Game::icicle_melts(BlockPos pos) const {
    const auto warm = [&](i32 down) {
        return world::is(state_for_client({pos.x, pos.y - down, pos.z}), world::tag::block::kMeltsIcicleAbove);
    };
    return water_evaporates(pos) || world_.light().light(world::LightEngine::kBlock, pos.x, pos.y, pos.z) > kMeltsAbove ||
           warm(1) || warm(2);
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
        if (melts(info)) return;  // "shouldMergeTips()"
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
    if (drips(info)) transfer_fluid(state, pos, random_float());  // PointedDripstoneBlock.randomTick: first of all
    // IcicleBlock.randomTick: first of all, where it is warm, whatever is not the first of its column goes - what stands, and a
    // tip that hangs down to something, breaks; the rest falls.
    if (melts(info) && !speleothem_starts(info, pos, tip_direction(state)) && icicle_melts(pos)) {
        if (tip_direction(state) == world::kUp || (tip(state, true) && !world::is_air(state_for_client(step(pos, world::kDown)))))
            break_block(pos, true);
        else
            drop_stalactite(state, pos);
        return;
    }
    if (random_float() >= kGrowthChance) return;
    const u32 own = world::block_of(state);
    const BlockState over = state_for_client({pos.x, pos.y + 1, pos.z});
    if (!points(state, world::kDown) || world::block_of(over) == own) return;                    // isStalactiteStartPos
    if (world::block_of(over) != world::block_of(static_cast<BlockState>(info.alt[0]))) return;  // canGrow
    // ...PointedDripstoneBlock's: and over that block a source of water.
    if (drips(info) && !world::holds_water_source(state_for_client({pos.x, pos.y + 2, pos.z}))) return;
    // ...IcicleBlock's: and where it does not melt.
    if (melts(info) && icicle_melts(pos)) return;
    BlockPos tip_pos;
    if (!speleothem_tip(state, pos, static_cast<i32>(info.alt[1]), tip_pos)) return;
    const BlockState tip_state = state_for_client(tip_pos);
    // isFreeHangingStalactite: one that hangs, a tip that is not merged, dry.
    if (!points(tip_state, world::kDown) || thickness_of(tip_state) != kTip || world::fluid_of(tip_state)) return;
    if (!speleothem_tip_grows(tip_state, tip_pos)) return;
    // "naturalGrowthDirections.get(random.nextInt(size))": up or down - an icicle, down.
    if (melts(info) || random() >> 63) {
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
        if (drips(info) && !drips_through(at, there)) return;  // blocksStalagmiteScan
    }
}

// SpeleothemBlock.findTip(state, level, pos, max, false): the block itself, or the first tip - not a merged one -
// along its own column the way it points; findBlockVertical's steps are counted from one.
bool Game::speleothem_tip(BlockState state, BlockPos pos, i32 max, BlockPos& tip_pos) const {
    tip_pos = pos;
    if (tip(state, false)) return true;
    const u32 own = world::block_of(state), dir = tip_direction(state);
    for (i32 i = 1; i < max; ++i) {
        tip_pos.y += world::kStepY[dir];
        const BlockState there = state_for_client(tip_pos);
        if (tip(there, false)) return true;
        if (tip_pos.y < world_.min_y() || tip_pos.y > world_.max_y() || world::block_of(there) != own ||
            tip_direction(there) != dir)
            return false;
    }
    return false;
}

// PointedDripstoneBlock.canDripThrough: air; nothing that is solid or holds a fluid; else what leaves the middle
// of the block free - a column four sixteenths wide - of its collision shape (where it stands, for one that is
// moved: bamboo, a speleothem).
bool Game::drips_through(BlockPos pos, BlockState state) const {
    if (world::is_air(state)) return true;
    if (st::kFaceFull[state] & st::kSolidRender) return false;
    if (world::fluid_of(state)) return false;
    const auto in_the_way = [](double x0, double x1, double z0, double z1) {
        return x0 < 0.625 && x1 > 0.375 && z0 < 0.625 && z1 > 0.375;
    };
    bool dynamic = false;
    for (const world::Box& box : world::collision_boxes(state, dynamic))
        if (in_the_way(box.min[0], box.max[0], box.min[2], box.max[2])) return false;
    if (dynamic) {
        // (The others whose shape is as who asks has it - powder snow, scaffolding - have none for nobody.)
        const double* box = world::moved_collision_box(state);
        double by[3];
        if (box && (world::outline_offset(state, pos.x, pos.z, by), true) &&
            in_the_way(box[0] + by[0], box[1] + by[0], box[4] + by[2], box[5] + by[2]))
            return false;
    }
    return true;
}

// PointedDripstoneBlock.getFluidAboveStalactite, as its callers read it: the fluid a stalactite - `pos` any block
// of it - drips, fluid::kWater or kLava or none. Up its column to the block it hangs from (findRootBlock), and what
// is over that: a source of water or lava - or mud, which is water where water lasts. `source`: where that is.
u32 Game::stalactite_fluid(BlockPos pos, BlockPos* source) const {
    const BlockState state = state_for_client(pos);
    if (!points(state, world::kDown)) return world::fluid::kEmpty;
    const u32 own = world::block_of(state);
    BlockPos at = pos;
    for (i32 i = 1;; ++i) {
        if (i >= kDripSearch) return world::fluid::kEmpty;
        at.y += 1;
        const BlockState there = state_for_client(at);
        if (world::block_of(there) != own) break;
        if (at.y < world_.min_y() || at.y > world_.max_y() || tip_direction(there) != world::kDown) return world::fluid::kEmpty;
    }
    at.y += 1;
    if (source) *source = at;
    const BlockState above = state_for_client(at);
    if (world::block_of(above) == world::block_of(static_cast<BlockState>(gen::block::kMud)) && !water_evaporates(at))
        return world::fluid::kWater;
    const world::FluidState held = world::fluid_of(above);
    return world::fluid_source(held) ? world::fluid_type(held) : world::fluid::kEmpty;  // FluidInfo.canFillCauldron
}

// PointedDripstoneBlock.findStalactiteTipAboveCauldron: the first tip that hangs free within ten blocks over it,
// with nothing between that a drop does not pass.
bool Game::stalactite_over_cauldron(BlockPos cauldron, BlockPos& tip_pos) const {
    tip_pos = cauldron;
    for (i32 i = 1; i < kDripSearch; ++i) {
        tip_pos.y += 1;
        const BlockState there = state_for_client(tip_pos);
        // isFreeHangingStalactite
        if (points(there, world::kDown) && thickness_of(there) == kTip && !world::fluid_of(there)) return true;
        if (tip_pos.y < world_.min_y() || tip_pos.y > world_.max_y() || !drips_through(tip_pos, there)) return false;
    }
    return false;
}

// PointedDripstoneBlock.maybeTransferFluid, of the first block of a stalactite: by the chance of what is over the
// block it hangs from - water one random tick in six, lava one in seventeen - mud up there is clay (and a drop is
// seen at the tip), or the first cauldron within ten blocks under the tip that takes the fluid is ticked when the
// drop has fallen: fifty ticks and one a block.
void Game::transfer_fluid(BlockState state, BlockPos pos, float chance) {
    if (chance > kWaterTransferChance && chance > kLavaTransferChance) return;
    if (!points(state, world::kDown) || world::block_of(state_for_client({pos.x, pos.y + 1, pos.z})) == world::block_of(state))
        return;  // isStalactiteStartPos
    BlockPos source;
    const u32 dripped = stalactite_fluid(pos, &source);
    if (dripped == world::fluid::kEmpty) return;
    if (chance >= (dripped == world::fluid::kWater ? kWaterTransferChance : kLavaTransferChance)) return;
    BlockPos tip_pos;
    if (!speleothem_tip(state, pos, kDripSearch, tip_pos)) return;
    if (world::block_of(state_for_client(source)) == world::block_of(static_cast<BlockState>(gen::block::kMud)) &&
        dripped == world::fluid::kWater) {
        set_block(source, static_cast<BlockState>(gen::block::kClay));
        push_entities_up(source, 0.875);  // (MudBlock.SHAPE: fourteen sixteenths; clay is a whole block)
        game_event(events::kBlockChange, source, kNone, static_cast<BlockState>(gen::block::kClay));
        level_event(kLevelEventDrip, tip_pos, 0);
        return;
    }
    // findFillableCauldronBelowStalactiteTip
    BlockPos at = tip_pos;
    for (i32 i = 1; i < kDripSearch; ++i) {
        at.y -= 1;
        const BlockState there = state_for_client(at);
        if (cauldron_takes_drip(there, dripped)) {
            level_event(kLevelEventDrip, tip_pos, 0);
            schedule_tick(at, there, 50 + (tip_pos.y - at.y));
            return;
        }
        if (at.y < world_.min_y() || at.y > world_.max_y() || !drips_through(at, there)) return;
    }
}

}  // namespace server
