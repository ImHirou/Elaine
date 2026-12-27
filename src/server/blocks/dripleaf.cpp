// SPDX-License-Identifier: GPL-3.0-or-later
// The big dripleaf, its stem, and the eyeblossom. Ports of (26.3):
//   BigDripleafBlock (getStateForPlacement, canSurvive, updateShape, entityInside, tick, neighborChanged,
//   onProjectileHit, setTiltAndScheduleTick, resetTilt, setTilt, canEntityTilt, placeWithRandomHeight,
//   isValidBonemealTarget, performBonemeal), BigDripleafStemBlock (canSurvive, updateShape, tick,
//   isValidBonemealTarget, performBonemeal), SmallDripleafBlock.performBonemeal
//   EyeblossomBlock (randomTick, tick, tryChangingState, entityInside)
//
// A leaf is its tilt: what stands on it makes it unstable, ten ticks on it leans, ten more and it holds nothing
// (its collision shape, by its tilt: gen_physics), a hundred more and it is up again. Who stands on it is heard
// from physics (Body::told -> Game::entity_inside), a player as anything else.
//
// What is NOT here: the trail of sparks an eyeblossom sends up as it turns (a particle with options, which no packet of
// ours writes yet).
#include <cmath>

#include "server/game.hpp"

#include PROTO_GEN_EFFECTS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace meal = proto::gen::meal;
namespace leaf = proto::gen::props::big_dripleaf;
namespace stem = proto::gen::props::big_dripleaf_stem;
namespace st = world::state;

namespace {

enum Tilt : u32 { kTiltNone, kTiltUnstable, kTiltPartial, kTiltFull };
constexpr i32 kTiltDelay[4] = {-1, 10, 10, 100};  // BigDripleafBlock.DELAY_UNTIL_NEXT_TILT_STATE

u32 tilt_of(BlockState state) { return (state - leaf::kFirst) / leaf::kTiltStride % 4; }
// `facing` as the two blocks count it: north, south, west, east.
u32 facing_of(BlockState state, u32 kind) {
    return kind == block_kind::kBigDripleaf ? (state - leaf::kFirst) / leaf::kFacingStride
                                            : (state - stem::kFirst) / stem::kFacingStride;
}
BlockState leaf_state(u32 facing, bool wet) {
    return static_cast<BlockState>(leaf::kFirst + facing * leaf::kFacingStride + (wet ? 0 : 1));
}
BlockState stem_state(u32 facing, bool wet) {
    return static_cast<BlockState>(stem::kFirst + facing * stem::kFacingStride + (wet ? 0 : 1));
}

}  // namespace

// ---------------------------------------------------------------------------- the big dripleaf

// BigDripleafBlock.getStateForPlacement: turned as the leaf or the stem it is put on - else to its placer - and
// wet in a source of water.
BlockState Game::big_dripleaf_for_placement(u32 pi, const BlockInfo&, BlockPos at) const {
    const BlockState below = state_for_client({at.x, at.y - 1, at.z});
    const u32 kind = world::block_info_of(below).kind;
    const bool part = kind == block_kind::kBigDripleaf || kind == block_kind::kBigDripleafStem;
    const u32 facing = part ? facing_of(below, kind) : world::opposite(horizontal_direction(ents_.yaw[pi])) - world::kNorth;
    return leaf_state(facing, world::holds_water_source(state_for_client(at)));
}

// BigDripleafBlock / BigDripleafStemBlock.canSurvive: a leaf on a leaf, a stem or what #supports_big_dripleaf has;
// a stem on a stem or the tag's, under a stem or a leaf.
bool Game::dripleaf_survives(const BlockInfo& info, BlockPos pos) const {
    const BlockState below = state_for_client({pos.x, pos.y - 1, pos.z});
    const u32 under = world::block_info_of(below).kind;
    const bool held = (st::kSupport[below] & info.alt[0]) != 0;
    if (info.kind == block_kind::kBigDripleaf)
        return under == block_kind::kBigDripleaf || under == block_kind::kBigDripleafStem || held;
    const u32 over = world::block_info_of(state_for_client({pos.x, pos.y + 1, pos.z})).kind;
    return (under == block_kind::kBigDripleafStem || held) &&
           (over == block_kind::kBigDripleafStem || over == block_kind::kBigDripleaf);
}

// updateShape. A leaf: gone with what it stands on, and a stem (as it is turned, as wet) under another leaf.
// A stem: one that cannot stay breaks at its tick, a tick on. (The tick of the water: Game::update_shape.)
BlockState Game::dripleaf_update(BlockState state, const BlockInfo& info, BlockPos pos, u32 dir, BlockState neighbour) {
    if (info.kind == block_kind::kBigDripleafStem) {
        if (dir < world::kNorth && !dripleaf_survives(info, pos)) schedule_tick(pos, state, 1);
        return state;
    }
    if (dir == world::kDown && !dripleaf_survives(info, pos)) return world::kAir;
    if (dir == world::kUp && world::block_info_of(neighbour).kind == block_kind::kBigDripleaf)
        return stem_state(facing_of(state, info.kind), world::fluid_of(state) != 0);  // withPropertiesOf
    return state;
}

// BigDripleafBlock.setTilt and playTiltSound ("Mth.randomBetween(random, 0.8f, 1.2f)"); `sound` 0: none.
void Game::dripleaf_set_tilt(BlockState state, BlockPos pos, u32 tilt, u32 sound) {
    set_block(pos, static_cast<BlockState>(state - tilt_of(state) * leaf::kTiltStride + tilt * leaf::kTiltStride),
              kUpdateClients);
    // "if (tilt.causesVibration() && tilt != previousTilt)" - every tilt but the unstable one
    if (tilt != kTiltUnstable && tilt != tilt_of(state)) game_event(events::kBlockChange, pos);
    if (sound)
        play_sound(sound, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f,
                   random_float() * (1.2f - 0.8f) + 0.8f);
}

// BigDripleafBlock.setTiltAndScheduleTick: ...and the tick at which the tilt goes on.
void Game::dripleaf_tilt(BlockState state, BlockPos pos, u32 tilt, u32 sound) {
    dripleaf_set_tilt(state, pos, tilt, sound);
    if (kTiltDelay[tilt] != -1) schedule_tick(pos, state, kTiltDelay[tilt]);
}

// BigDripleafBlock.resetTilt: up again, heard where it was not.
void Game::dripleaf_reset_tilt(BlockState state, BlockPos pos) {
    dripleaf_set_tilt(state, pos, kTiltNone, tilt_of(state) != kTiltNone ? gen::sound::kBlockBigDripleafTiltUp : 0);
}

// tick. A leaf: under a signal up again, else a step further down - and from the last one up. A stem that cannot
// stay breaks, and drops.
void Game::tick_dripleaf(BlockState state, const BlockInfo& info, BlockPos pos) {
    if (info.kind == block_kind::kBigDripleafStem) {
        if (!dripleaf_survives(info, pos)) break_block(pos, true);
        return;
    }
    if (has_neighbour_signal(pos)) return dripleaf_reset_tilt(state, pos);
    switch (tilt_of(state)) {
        case kTiltUnstable: dripleaf_tilt(state, pos, kTiltPartial, gen::sound::kBlockBigDripleafTiltDown); break;
        case kTiltPartial: dripleaf_tilt(state, pos, kTiltFull, gen::sound::kBlockBigDripleafTiltDown); break;
        case kTiltFull: dripleaf_reset_tilt(state, pos); break;
        default: break;
    }
}

// BigDripleafBlock.entityInside: what stands on a leaf that is up - on the ground, its feet above the leaf's
// eleven sixteenths (canEntityTilt) - makes it unstable, unless a signal holds it.
void Game::dripleaf_entity_inside(u32 row, BlockState state, BlockPos pos) {
    if (tilt_of(state) != kTiltNone || !(ents_.flags[row] & entity::flag::kOnGround)) return;
    if (ents_.y[row] <= static_cast<double>(static_cast<float>(pos.y) + 0.6875f) || has_neighbour_signal(pos)) return;
    dripleaf_tilt(state, pos, kTiltUnstable, 0);
}

// BigDripleafBlock.onProjectileHit: down at once, whatever it was and whatever signal there is.
void Game::dripleaf_shot(BlockState state, BlockPos pos) {
    dripleaf_tilt(state, pos, kTiltFull, gen::sound::kBlockBigDripleafTiltDown);
}

// Bone meal on a leaf, a stem or a small dripleaf (proto::gen::meal). False: no target now.
bool Game::meal_dripleaf(u32 how, BlockState state, const BlockInfo& info, BlockPos pos) {
    // BigDripleafBlock.canGrowInto: inside the world, and air, water (the block) or a small dripleaf there.
    const auto grows_into = [&](BlockPos p) {
        if (p.y < world_.min_y() || p.y > world_.max_y()) return false;
        const BlockState s = state_for_client(p);
        return world::is_air(s) || world::block_of(s) == world::block_of(gen::block::kWater) ||
               world::block_info_of(s).kind == block_kind::kSmallDripleaf;
    };
    const auto wet = [&](BlockPos p) { return world::holds_water_source(state_for_client(p)); };
    if (how == meal::kSmallDripleaf) {
        // SmallDripleafBlock.performBonemeal, of the lower half (the upper one hands it down): the upper half is
        // what its water is, no neighbour asked, and a big one stands from here up - two to five blocks, as far
        // as there is room (BigDripleafBlock.placeWithRandomHeight).
        namespace small = gen::props::small_dripleaf;
        const u32 off = state - info.first_state;
        if (off / small::kHalfStride % 2 == 0) {
            const BlockPos below{pos.x, pos.y - 1, pos.z};
            const BlockState lower = state_for_client(below);
            return world::block_info_of(lower).kind == block_kind::kSmallDripleaf && meal_dripleaf(how, lower, info, below);
        }
        const u32 facing = off / small::kFacingStride;
        const BlockPos above{pos.x, pos.y + 1, pos.z};
        set_block(above, st::fluid_legacy_of(state_for_client(above)), kUpdateClients | kUpdateKnownShape);
        const i32 wanted = 2 + static_cast<i32>(random_int(4));
        i32 height = 0;
        while (height < wanted && grows_into({pos.x, pos.y + height, pos.z})) ++height;
        for (i32 i = 0; i + 1 < height; ++i) {
            const BlockPos p{pos.x, pos.y + i, pos.z};
            set_block(p, stem_state(facing, wet(p)));
        }
        const BlockPos top{pos.x, pos.y + height - 1, pos.z};
        set_block(top, leaf_state(facing, wet(top)));
        return true;
    }
    // BigDripleafBlock: a stem here and the leaf one higher. BigDripleafStemBlock: the same, of the leaf at the
    // top of its column (BlockUtil.getTopConnectedBlock), turned as this stem is.
    BlockPos head = pos;
    if (how == meal::kBigDripleafStem) {
        BlockState s = state;
        while (world::block_info_of(s).kind == block_kind::kBigDripleafStem && head.y < world_.max_y())
            s = state_for_client({pos.x, ++head.y, pos.z});
        if (world::block_info_of(s).kind != block_kind::kBigDripleaf) return false;
    }
    const BlockPos above{head.x, head.y + 1, head.z};
    if (!grows_into(above)) return false;
    const u32 facing = facing_of(state, info.kind);
    // (Of a leaf "state.getFluidState()", of a stem's column "level.getFluidState(headPos)": the leaf's own water.)
    set_block(head, stem_state(facing, wet(head)));
    set_block(above, leaf_state(facing, wet(above)));
    return true;
}

// ---------------------------------------------------------------------------- the eyeblossom

// EnvironmentAttributes.EYEBLOSSOM_OPEN, asked by one that is open or is not ("toBoolean(this.type.open)"): the timeline
// "day" says yes from 12600 of the day to 23401 - and where there is no day nothing says anything (its default,
// TriState.DEFAULT): each stays as it is.
bool Game::eyeblossom_opens(bool open, BlockPos pos) const {
    if (UNLIKELY(places_ != nullptr)) {  // TriState: true, false, default
        const i32 its = says(of_place::kGameplayEyeblossomOpen, pos);
        return its == 2 ? open : its == 0;
    }
    if (!dim_type_.has_day) return open;
    const i64 day = clocks_[reg::world_clock::kOverworld].total_ticks % 24000;
    return day >= 12600 && day < 23401;
}

// EyeblossomBlock.entityInside: "if (level.getDifficulty() != PEACEFUL && entity instanceof Bee bee && Bee.attractsBees(state) &&
// !bee.hasEffect(MobEffects.POISON)) bee.addEffect(getBeeInteractionEffect())" - an open one draws bees and poisons them (of the
// two only that is #bee_attractive), for twenty-five ticks.
void Game::eyeblossom_entity_inside(u32 row, const BlockInfo& info) {
    if (ents_.type[row] != entity_type::kBee || info.alt[2] == 0 || difficulty_ == Difficulty::kPeaceful) return;
    if (ents_.effects.has(ents_.slot[row], gen::effect::kPoison)) return;
    add_effect(row, entity::Effect{25, static_cast<u8>(gen::effect::kPoison), 0});
}

// EyeblossomBlock.randomTick / tick -> tryChangingState: one that is not what the hour says turns - heard at
// length at a random tick, shortly at one it was asked for - and asks the ones of its old kind around it, three
// blocks to each side and two up and down, for theirs: five to ten ticks a block of distance.
void Game::tick_eyeblossom(BlockState state, const BlockInfo& info, BlockPos pos, bool random) {
    const bool open = info.alt[2] != 0, should = eyeblossom_opens(open, pos);
    if (open == should) return;
    set_block(pos, static_cast<BlockState>(info.alt[1]));
    game_event(events::kBlockChange, pos, kNone, state);
    // (In an order of our own: only the order the delays are drawn in differs.)
    for (i32 y = pos.y - 2; y <= pos.y + 2; ++y)
        for (i32 z = pos.z - 3; z <= pos.z + 3; ++z)
            for (i32 x = pos.x - 3; x <= pos.x + 3; ++x) {
                if (state_for_client({x, y, z}) != state) continue;
                const i32 dx = x - pos.x, dy = y - pos.y, dz = z - pos.z;
                const double distance = std::sqrt(static_cast<double>(dx * dx + dy * dy + dz * dz));
                const i32 least = static_cast<i32>(distance * 5.0), most = static_cast<i32>(distance * 10.0);
                schedule_tick({x, y, z}, state, least + static_cast<i32>(random_int(static_cast<u32>(most - least + 1))));
            }
    namespace snd = gen::sound;
    const u32 sound = should ? (random ? snd::kBlockEyeblossomOpenLong : snd::kBlockEyeblossomOpen)
                             : (random ? snd::kBlockEyeblossomCloseLong : snd::kBlockEyeblossomClose);
    play_sound(sound, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f, 1.0f);
}

}  // namespace server
