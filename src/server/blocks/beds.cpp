// SPDX-License-Identifier: GPL-3.0-or-later
// Beds: the sixteen coloured ones (BedBlock) and the one of straw (StrawBedBlock) - two blocks
// side by side, the foot where the bed is placed and the head beyond it, the way its player looked.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   AbstractBedBlock (getStateForPlacement, setPlacedBy, updateShape, playerWillDestroy, useWithoutItem),
//   BedBlock and StrawBedBlock (destroyOnUse, destroyOnLeave), kickVillagerOutOfBed;
//   LivingEntity (startSleeping, stopSleeping, and what its tick asks of one that sleeps), for whoever is no player
//
// What a bed is for is not its class's but its BedRule's - the value of an environment attribute
// where it stands, which is its dimension's (Game::bed_rule, dimension::Type::bed_rules; which of the two its class
// asks, BlockInfo::alt[0] says): in the overworld a coloured bed is slept in when it is dark and is
// where its sleeper comes back to, and one of straw is slept in when it is dark and is gone when
// its sleeper rises; in the nether and the end a click destroys either - a coloured one blows up.
//
// In 26.x a bed has no block entity: its colour is its block.
//
// What is NOT here:
//   * a piston (PushReaction.POPPED).
#include <cmath>
#include <limits>

#include "phys/mth.hpp"
#include "server/dimensions.hpp"
#include "server/game.hpp"
#include "server/mobs/goals.hpp"
#include "server/mobs/villager.hpp"
#include "server/records/criteria.hpp"
#include "text/text.hpp"

#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace props = proto::gen::props;

namespace {

constexpr const char* kRuleSays = "block.minecraft.bed.no_sleep";  // start_sleep_in_bed: what the bed's rule says (bed_message)

BlockPos step(BlockPos p, u32 dir) { return {p.x + world::kStepX[dir], p.y + world::kStepY[dir], p.z + world::kStepZ[dir]}; }

// "Vec3.atBottomCenterOf(block).subtract(from).normalize()", and the yaw that looks along it
// (LivingEntity.stopSleeping, ServerPlayer.RespawnPosAngle.calculateLookAtYaw).
float look_at_yaw(const double from[3], BlockPos block) {
    double lx = (static_cast<double>(block.x) + 0.5) - from[0], ly = static_cast<double>(block.y) - from[1],
           lz = (static_cast<double>(block.z) + 0.5) - from[2];
    const double length = std::sqrt(((lx * lx) + (ly * ly)) + (lz * lz));
    if (length < 9.999999747378752E-6)
        lx = lz = 0;
    else
        lx = lx / length, lz = lz / length;
    double yaw = std::fmod((phys::mth_atan2(lz, lx) * 57.2957763671875) - 90.0, 360.0);  // Mth.wrapDegrees(double)
    if (yaw >= 180.0) yaw = yaw - 360.0;
    if (yaw < -180.0) yaw = yaw + 360.0;
    return static_cast<float>(yaw);
}

// `part` is (head, foot), `occupied` (true, false), `facing` (north, south, west, east).
bool bed_head(BlockState state, const BlockInfo& info) { return (state - info.first_state) / props::bed::kPartStride % 2 == 0; }
bool bed_occupied(BlockState state, const BlockInfo& info) {
    return (state - info.first_state) / props::bed::kOccupiedStride % 2 == 0;
}

}  // namespace

u32 Game::bed_facing(BlockState state, const BlockInfo& info) {
    return world::kNorth + (state - info.first_state) / props::bed::kFacingStride;
}

// AbstractBedBlock.getNeighbourDirection: where the other half is - beyond the foot, behind the head.
u32 Game::bed_other_half(BlockState state, const BlockInfo& info) {
    const u32 facing = bed_facing(state, info);
    return bed_head(state, info) ? world::opposite(facing) : facing;
}

// AbstractBedBlock.getStateForPlacement: the foot, the way its player looks. (That the block beyond
// it gives way was asked before: Game::place_block.)
BlockState Game::bed_for_placement(u32 pi, const BlockInfo& block) const {
    return static_cast<BlockState>(block.default_state +
                                   (horizontal_direction(ents_.yaw[pi]) - world::kNorth) * props::bed::kFacingStride);
}

// AbstractBedBlock.setPlacedBy: the head, beyond the foot (setBlockAndUpdate).
void Game::bed_placed(BlockPos at, BlockState state) {
    const BlockInfo& info = world::block_info_of(state);
    set_block(step(at, bed_facing(state, info)), static_cast<BlockState>(state - props::bed::kPartStride));
}

// AbstractBedBlock.updateShape: a half is occupied when its other half is, and gone without it.
BlockState Game::bed_update(BlockState state, const BlockInfo& info, u32 dir, BlockState neighbour) {
    if (dir != bed_other_half(state, info)) return state;
    const BlockInfo& other = world::block_info_of(neighbour);
    if (world::block_of(neighbour) != world::block_of(state) || bed_head(neighbour, other) == bed_head(state, info))
        return world::kAir;
    if (bed_occupied(neighbour, other) == bed_occupied(state, info)) return state;
    return static_cast<BlockState>(bed_occupied(state, info) ? state + props::bed::kOccupiedStride
                                                             : state - props::bed::kOccupiedStride);
}

// AbstractBedBlock.playerWillDestroy: the foot is broken by who gets no drop of it - the head goes
// first and drops nothing (it is the head that a bed drops as), and the others see and hear it break.
void Game::bed_will_be_destroyed(u32 pi, BlockPos pos, BlockState state) {
    const BlockInfo& info = world::block_info_of(state);
    if (!players_[pi].instabuild() || bed_head(state, info)) return;
    const BlockPos head_pos = step(pos, bed_other_half(state, info));
    const BlockState head = state_for_client(head_pos);
    if (world::block_of(head) != world::block_of(state) || !bed_head(head, info)) return;
    set_block(head_pos, world::kAir, kUpdateAll | kUpdateSuppressDrops);
    level_event(kLevelEventDestroyBlock, head_pos, static_cast<i32>(head), pi);
}

// ---------------------------------------------------------------------------- lying down

// BedRule.Rule.test: always, never, or while it is dark outside (Level.isDarkOutside: the sky
// has lost four levels of its light, where the hour is not fixed).
bool Game::bed_rule_allows(u32 rule) const {
    return rule == gen::bed_rule::kAlways || (rule == gen::bed_rule::kWhenDark && dark_outside());
}
// (AbstractBedBlock.getBedRule, and what a rule says: Game::bed_rule, bed_message - server/packs/places.cpp.)

// StrawBedBlock.destroyBed: heard, and gone - "setBlockAndUpdate(pos, AIR)", the other half with it.
void Game::destroy_bed(BlockPos pos) {
    play_sound(gen::sound::kBlockStrawBedBreakLeave, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f, 1.0f);
    set_block(pos, world::kAir);
}

// destroyOnUse, of the head. BedBlock's: the head is taken away (Level.removeBlock - its foot breaks by its
// shape), then the foot, if it is a bed still, and it blows up at the middle of where the head was:
// "level.explode(null, damageSources().badRespawnPointExplosion(boomPos), null, boomPos, 5.0F, true,
// ExplosionInteraction.BLOCK)". StrawBedBlock's is destroyBed.
void Game::destroy_bed_on_use(BlockPos head, BlockState state) {
    const BlockInfo& info = world::block_info_of(state);
    if (!(info.alt[0] & gen::bed_rule::kBlasts)) return destroy_bed(head);
    remove_block(head);
    const BlockPos foot = step(head, world::opposite(bed_facing(state, info)));
    if (world::block_of(state_for_client(foot)) == world::block_of(state)) remove_block(foot);
    Blast blast = tnt_blast();
    blast.damage_type = gen::damage::kBadRespawnPoint;
    blast.from_centre = true;
    blast.fire = true;
    blast.interaction = Blast::kBlock;
    explode(head.x + 0.5, head.y + 0.5, head.z + 0.5, 5.0f, kNone, &blast);
}

// AbstractBedBlock.useWithoutItem: a click on either half is a click on the head.
Game::Used Game::use_bed(u32 pi, BlockPos pos, BlockState state, u32 hand) {
    if (hand != cb::SwingAnimation::kMainHand) return Used::kPass;
    const BlockInfo& info = world::block_info_of(state);
    const BlockState other = state_for_client(step(pos, bed_other_half(state, info)));
    if (world::block_of(other) != world::block_of(state) || bed_head(other, info) == bed_head(state, info)) return Used::kConsume;
    if (!bed_head(state, info)) {
        pos = step(pos, bed_facing(state, info));
        state = other;
    }
    // Where its rule says a click destroys it (the nether's, the end's): what it says first, if it has a message.
    if (const u32 rule = bed_rule(info, pos); rule & gen::bed_rule::kDestroyOnUse) {
        if (rule & gen::bed_rule::kErrorMessage) system_message(pi, bed_message(info, pos), true);
        destroy_bed_on_use(pos, state);
        return Used::kSuccessServer;
    }
    if (bed_occupied(state, info)) {
        if (const u32 row = villager_in_bed(pos); row != kNone)  // kickVillagerOutOfBed: "villagers.get(0).stopSleeping()"
            get_up(row);
        else
            system_message(pi, text::Text::translatable("block.minecraft.bed.occupied"), true);
        return Used::kSuccessServer;
    }
    if (const char* problem = start_sleep_in_bed(pi, pos, state))
        system_message(pi, problem == kRuleSays ? bed_message(info, pos) : text::Text::translatable(problem), true);
    return Used::kSuccessServer;
}

// ServerPlayer.startSleepInBed, in its order - which is why a bed is where its player comes back
// to before anybody asks whether it is night. What it answers: the message of the problem, if
// there is one with a message (kRuleSays: the rule's own).
const char* Game::start_sleep_in_bed(u32 pi, BlockPos head, BlockState state) {
    Player& p = players_[pi];
    const BlockInfo& info = world::block_info_of(state);
    const u32 back = world::opposite(bed_facing(state, info));
    if (sleeping(pi) || p.dead || !alive(pi)) return nullptr;  // OTHER_PROBLEM
    const u32 rule = bed_rule(info, head);
    const bool can_sleep = bed_rule_allows(rule & gen::bed_rule::kSleepMask);
    const bool can_set_spawn = bed_rule_allows((rule >> gen::bed_rule::kSpawnShift) & gen::bed_rule::kSleepMask);
    // bedInRange: within three blocks, and two up or down, of the middle of either half's floor.
    const auto reachable = [&](BlockPos at) {
        return std::fabs(ents_.x[pi] - (static_cast<double>(at.x) + 0.5)) <= 3.0 &&
               std::fabs(ents_.y[pi] - static_cast<double>(at.y)) <= 2.0 &&
               std::fabs(ents_.z[pi] - (static_cast<double>(at.z) + 0.5)) <= 3.0;
    };
    if (!reachable(head) && !reachable(step(head, back))) return "block.minecraft.bed.too_far_away";
    // bedBlocked: something that suffocates over either half (Player.freeAt).
    const BlockPos above{head.x, head.y + 1, head.z};
    if (gen::physics::suffocating(state_for_client(above)) || gen::physics::suffocating(state_for_client(step(above, back))))
        return "block.minecraft.bed.obstructed";
    if (can_set_spawn) set_respawn_position(pi, head, ents_.yaw[pi], ents_.pitch[pi], false, true);
    if (!can_sleep) return rule & gen::bed_rule::kErrorMessage ? kRuleSays : nullptr;
    if (p.mode != GameType::kCreative) {
        // A monster within eight blocks, five up or down (Monster.isPreventingPlayerRest) - of a zombified piglin, one
        // that is angry at the player (its own: "isAngryAt(player, level)").
        const world::Aabb near{{head.x + 0.5 - 8.0, static_cast<double>(head.y) - 5.0, head.z + 0.5 - 8.0},
                               {head.x + 0.5 + 8.0, static_cast<double>(head.y) + 5.0, head.z + 0.5 + 8.0}};
        living_in(near, sleep_scratch_);
        for (const entity::Handle h : sleep_scratch_) {
            const u32 row = ents_.resolve(h);
            if (row == kNone) continue;
            if (entity_type::kInfo[ents_.type[row]].prevents_rest) return "block.minecraft.bed.not_safe";
            if (const ai::Mind* m = mind_of(ents_.slot[row]); m && is_a(*m, mobs::kClassZombifiedPiglin) && angry_at(row, *m, pi))
                return "block.minecraft.bed.not_safe";
        }
    }
    if (start_sleeping(pi, head)) {
        players_[pi].sleep_counter = 0;  // Player.startSleepInBed
        // "ifRight(...)": AbstractBedBlock.getSleptInBedStatType, StrawBedBlock's; and a trigger where one may come back to it -
        // which a bed of straw is not
        award_stat(pi, info.alt[0] & gen::bed_rule::kStraw ? stat::gen::kSleepInStrawBed : stat::gen::kSleepInBed);
        if (can_set_spawn) Criteria::slept_in_bed(*this, pi);
    }
    if (!can_sleep_through_nights()) system_message(pi, text::Text::translatable("sleep.not_possible"), true);
    update_sleeping_player_list();
    return nullptr;
}

// ServerPlayer.startSleeping, with LivingEntity's in it: it lies on the bed - an eighth of a block
// over what the bed is high - the bed is occupied, and its client is put there.
bool Game::start_sleeping(u32 pi, BlockPos head) {
    const BlockState state = state_for_client(head);
    const BlockInfo& info = world::block_info_of(state);
    if (info.kind != block_kind::kBed) return false;
    // (getSleepHeight: a StrawBedBlock's is its foot's, and none without the foot - where a head
    // is asked. The head with its foot is what was clicked.)
    const double sleep_height = static_cast<double>(info.alt[1]) / 16.0;
    stop_riding(pi);  // "if (isPassenger()) stopRiding()"
    ents_.x[pi] = static_cast<double>(head.x) + 0.5;
    ents_.y[pi] = (static_cast<double>(head.y) + sleep_height) + 0.125;
    ents_.z[pi] = static_cast<double>(head.z) + 0.5;
    if (!bed_occupied(state, info)) set_block(head, static_cast<BlockState>(state - props::bed::kOccupiedStride));
    ents_.set_pose(pi, pose::kSleeping);
    ents_.set_sleeping_pos(pi, true, pack_block_pos(head.x, head.y, head.z));
    ents_.flags[pi] |= entity::flag::kNeedsSync;  // "setDeltaMovement(Vec3.ZERO); needsSync = true"
    reset_stat(pi, stat::gen::kTimeSinceRest);
    resend_position(pi);
    return true;
}

// ServerGamePacketListenerImpl.teleport(x, y, z, yRot, xRot) to where the player is: its client is
// told its place and how it is turned, and what it says of either counts again once it has answered.
void Game::resend_position(u32 pi) {
    put_down(pi);
    Player& p = players_[pi];
    await_answer(pi);
    ents_.flags[pi] |= entity::flag::kMoved;
    ents_.head_yaw[pi] = ents_.yaw[pi];
    send(pi,
         cb::PlayerPosition{p.teleport_id, ents_.x[pi], ents_.y[pi], ents_.z[pi], 0, 0, 0, ents_.yaw[pi], ents_.pitch[pi], 0});
    move_in_push_grid(ents_.slot[pi], ents_.x[pi], ents_.z[pi]);
    view_follows(pi);  // ChunkMap.move
}

// ---------------------------------------------------------------------------- rising

// ServerPlayer.stopSleepInBed, with Player's and LivingEntity.stopSleeping in it: everyone who
// sees it is shown it rise, the bed is free - and gone, if its rule says so - and it stands
// beside the bed, turned to it. `forceful`: it was woken, and may lie down again at once.
void Game::stop_sleep_in_bed(u32 pi, bool forceful, bool update_list) {
    if (!sleeping(pi)) return;
    animate(pi, static_cast<i32>(ents_.net_id(pi)), cb::Animate::kWakeUp);
    const BlockPos bed = unpack_block_pos(ents_.sleeping_pos(pi));
    const BlockState state = state_for_client(bed);
    if (const BlockInfo& info = world::block_info_of(state); info.kind == block_kind::kBed) {
        const u32 facing = bed_facing(state, info);
        if (bed_occupied(state, info)) set_block(bed, static_cast<BlockState>(state + props::bed::kOccupiedStride));
        // AbstractBedBlock.onStopSleeping -> destroyOnLeave: StrawBedBlock's is destroyBed - the foot goes
        // with the head, neither leaving anything; BedBlock's is nothing.
        if ((bed_rule(info, bed) & gen::bed_rule::kDestroyOnLeave) && !(info.alt[0] & gen::bed_rule::kBlasts)) destroy_bed(bed);
        double stand[3];
        if (!find_stand_up_position(bed, facing, ents_.yaw[pi], entity_type::kPlayer, stand)) {
            stand[0] = static_cast<double>(bed.x) + 0.5;
            stand[1] = static_cast<double>(bed.y + 1) + 0.1;
            stand[2] = static_cast<double>(bed.z) + 0.5;
        }
        ents_.x[pi] = stand[0], ents_.y[pi] = stand[1], ents_.z[pi] = stand[2];
        ents_.yaw[pi] = look_at_yaw(stand, bed);
        ents_.pitch[pi] = 0;
    }
    ents_.set_pose(pi, pose::kStanding);
    ents_.set_sleeping_pos(pi, false);
    if (update_list) update_sleeping_player_list();
    players_[pi].sleep_counter = forceful ? 0 : 100;
    resend_position(pi);
}

// Player.tick, of sleep: the counter - a hundred ticks until it sleeps deeply, ten more after it
// rose by itself - and it rises when its bed says it is no time to sleep. Then LivingEntity.tick:
// not without a bed under it, and not who may touch nothing.
void Game::tick_sleep(u32 pi) {
    Player& p = players_[pi];
    if (LIKELY(!sleeping(pi))) {
        if (UNLIKELY(p.sleep_counter > 0) && ++p.sleep_counter >= 110) p.sleep_counter = 0;
        return;
    }
    if (p.sleep_counter < 100) ++p.sleep_counter;
    // getInBlockState: the block it lies in, which is the head of its bed.
    const BlockPos lies_in{floor_int(ents_.x[pi]), floor_int(ents_.y[pi]), floor_int(ents_.z[pi])};
    const BlockState in = state_for_client(lies_in);
    if (const BlockInfo& info = world::block_info_of(in);
        info.kind == block_kind::kBed && !bed_rule_allows(bed_rule(info, lies_in) & gen::bed_rule::kSleepMask)) {
        stop_sleep_in_bed(pi, false, true);
        return;
    }
    // checkBedExists, canInteractWithLevel
    const BlockState bed = state_for_client(unpack_block_pos(ents_.sleeping_pos(pi)));
    if (world::block_info_of(bed).kind != block_kind::kBed || p.spectator() || p.dead) stop_sleep_in_bed(pi, true, true);
}

// ---------------------------------------------------------------------------- whoever else sleeps

// A villager lies in a bed as a player does (SleepInBed: server/mobs/villager_sleep.cpp), and anything that lives may be said to
// by a tag (`sleeping_pos`). Whether one does is the entity table's word, as a player's is; what a player's client has to be
// told, what counts for the night and the time in bed are players' alone.

// AbstractBedBlock.getSleepHeight: how high one lies in this block; below nought: it is no bed. (StrawBedBlock's: a head's is its
// foot's, and none without the foot.)
double Game::sleep_height(BlockPos at) const {
    const BlockState state = state_for_client(at);
    const BlockInfo& info = world::block_info_of(state);
    if (info.kind != block_kind::kBed) return -1.0;
    if (!(info.alt[0] & gen::bed_rule::kBlasts) && bed_head(state, info)) {
        const BlockState foot = state_for_client(step(at, bed_other_half(state, info)));
        if (world::block_of(foot) != world::block_of(state) || bed_head(foot, info)) return -1.0;
    }
    return static_cast<double>(info.alt[1]) / 16.0;
}

void Game::was_here(u32 row) {
    const u32 slot = ents_.slot[row];
    if (laid_.slot != slot) laid_ = {slot, ents_.x[row], ents_.z[row]};
}

// LivingEntity.setPosToBed: "bedPosition.getY() + sleepHeight + 0.125"
bool Game::put_to_bed(u32 row, BlockPos bed) {
    const double height = sleep_height(bed);
    if (height < 0.0) return false;
    was_here(row);
    put_at(row, static_cast<double>(bed.x) + 0.5, (static_cast<double>(bed.y) + height) + 0.125,
           static_cast<double>(bed.z) + 0.5);
    return true;
}

// LivingEntity.startSleeping, of who is no player. False: that is no bed. (Rows move: the block that changes may make something.)
bool Game::lie_down(u32 row, BlockPos bed) {
    if (sleep_height(bed) < 0.0) return false;
    if (is_passenger(row)) stop_riding(row);
    put_to_bed(row, bed);
    const u32 slot = ents_.slot[row];
    ents_.set_pose(row, pose::kSleeping);
    ents_.set_sleeping_pos(row, true, pack_block_pos(bed.x, bed.y, bed.z));
    ents_.vx[row] = ents_.vy[row] = ents_.vz[row] = 0.0;
    ents_.flags[row] |= entity::flag::kNeedsSync;
    wake(slot);
    const BlockState state = state_for_client(bed);
    if (!bed_occupied(state, world::block_info_of(state)))
        set_block(bed, static_cast<BlockState>(state - props::bed::kOccupiedStride));
    return true;
}

// LivingEntity.stopSleeping, of anybody: the bed is free - and gone, if its rule says so - and it stands beside it, turned to it.
// One whose bed is no more, or is not here, stands up where it is. (Rows move.)
void Game::get_up(u32 row) {
    if (row < players_.size()) return stop_sleep_in_bed(row, true, true);
    if (!ents_.sleeping(row)) return;
    const u32 slot = ents_.slot[row];
    const BlockPos bed = unpack_block_pos(ents_.sleeping_pos(row));
    const BlockState state = state_for_client(bed);  // (air, where its chunk is not in the world: "filter(level::hasChunkAt)")
    if (const BlockInfo& info = world::block_info_of(state); info.kind == block_kind::kBed) {
        const u32 facing = bed_facing(state, info);
        if (bed_occupied(state, info)) set_block(bed, static_cast<BlockState>(state + props::bed::kOccupiedStride));
        if ((bed_rule(info, bed) & gen::bed_rule::kDestroyOnLeave) && !(info.alt[0] & gen::bed_rule::kBlasts)) destroy_bed(bed);
        if ((row = ents_.by_slot(slot)) == kNone) return;
        double stand[3];
        if (!find_stand_up_position(bed, facing, ents_.yaw[row], ents_.type[row], stand)) {
            stand[0] = static_cast<double>(bed.x) + 0.5;
            stand[1] = static_cast<double>(bed.y + 1) + 0.1;
            stand[2] = static_cast<double>(bed.z) + 0.5;
        }
        was_here(row);
        put_at(row, stand[0], stand[1], stand[2]);
        ents_.yaw[row] = look_at_yaw(stand, bed);
        ents_.pitch[row] = 0;
    }
    ents_.set_pose(row, pose::kStanding);
    ents_.set_sleeping_pos(row, false);
    wake(slot);
    if (ents_.type[row] == entity_type::kVillager) Villagers::woke(*this, row);
}

// LivingEntity.tick of one that sleeps, before anything of it moves: in its first tick it is put to its bed (baseTick), in every
// one it gets up where there is no bed any more (checkBedExists), or where it is no longer of this world (canInteractWithLevel).
void Game::tick_lying(u32 slot, bool first_tick) {
    const u32 row = ents_.by_slot(slot);
    const BlockPos bed = unpack_block_pos(ents_.sleeping_pos(row));
    if (first_tick ? put_to_bed(row, bed) && alive(row) : sleep_height(bed) >= 0.0 && alive(row)) return;
    get_up(row);
}

// "level.getEntitiesOfClass(Villager.class, new AABB(pos), LivingEntity::isSleeping)", the first of them; kNone: there is none.
u32 Game::villager_in_bed(BlockPos bed) const {
    if (type_count(entity_type::kVillager) == 0) return kNone;
    const world::Aabb box{{static_cast<double>(bed.x), static_cast<double>(bed.y), static_cast<double>(bed.z)},
                          {static_cast<double>(bed.x) + 1.0, static_cast<double>(bed.y) + 1.0, static_cast<double>(bed.z) + 1.0}};
    u32 found = kNone;
    const auto look = [&](u32 slot) {
        const u32 row = ents_.by_slot(slot);
        if (row == kNone || found != kNone || ents_.type[row] != entity_type::kVillager || !ents_.sleeping(row)) return;
        if (world::intersects(box, box_of(row))) found = row;
    };
    push_grid_.for_each(push_cell_of(box.min[0] - 1.0), push_cell_of(box.min[2] - 1.0), push_cell_of(box.max[0] + 1.0),
                        push_cell_of(box.max[2] + 1.0), look);
    return found;
}

// AbstractBedBlock.findStandUpPosition: a place beside the bed - the side its sleeper looks to
// first, round the foot, round the head - or on it; one that does not hurt, if there is one.
// Over another bed (isBunkBed) the places beside the lower one come before the ones on this.
// `type`: its sleeper's - a young one's is a grown one's (EntityType.getDimensions).
bool Game::find_stand_up_position(BlockPos head, u32 forward, float yaw, u32 type, double out[3]) const {
    static constexpr u8 kClockwise[6] = {0, 0, world::kEast, world::kWest, world::kNorth, world::kSouth};
    const u32 right = kClockwise[forward];
    // Direction.isFacingAngle
    const float radians = yaw * 0.017453292f;
    const float dx = -phys::mth_sin(static_cast<double>(radians)), dz = phys::mth_cos(static_cast<double>(radians));
    const bool facing_right =
        static_cast<float>(world::kStepX[right]) * dx + static_cast<float>(world::kStepZ[right]) * dz > 0.0f;
    const u32 side = facing_right ? world::opposite(right) : right;
    const i32 sx = world::kStepX[side], sz = world::kStepZ[side], fx = world::kStepX[forward], fz = world::kStepZ[forward];
    // bedSurroundStandUpOffsets, bedAboveStandUpOffsets
    const i32 around[10][2] = {{sx, sz},           {sx - fx, sz - fz},           {sx - fx * 2, sz - fz * 2},
                               {-fx * 2, -fz * 2}, {-sx - fx * 2, -sz - fz * 2}, {-sx - fx, -sz - fz},
                               {-sx, -sz},         {-sx + fx, -sz + fz},         {fx, fz},
                               {sx + fx, sz + fz}};
    const i32 on[2][2] = {{0, 0}, {-fx, -fz}};
    const auto among = [&](BlockPos from, const i32(*offsets)[2], u32 n, bool check_dangerous) {
        for (u32 i = 0; i < n; ++i)
            if (safe_dismount_location({from.x + offsets[i][0], from.y, from.z + offsets[i][1]}, check_dangerous, type, out))
                return true;
        return false;
    };
    const BlockPos below{head.x, head.y - 1, head.z};
    if (world::block_info_of(state_for_client(below)).kind == block_kind::kBed)  // findBunkBedStandUpPosition
        return among(head, around, 10, true) || among(below, around, 10, true) || among(head, on, 2, true) ||
               among(head, around, 10, false) || among(below, around, 10, false) || among(head, on, 2, false);
    return among(head, around, 10, true) || among(head, on, 2, true) || among(head, around, 10, false) ||
           among(head, on, 2, false);
}

// DismountHelper.findSafeDismountLocation: on the floor of the block at `at` - what stands in it, or what the block below
// reaches up to - if one of this type has room there; a player not in a portal of the end or a gateway. (What is dangerous is so
// to a player, and to a villager.)
bool Game::safe_dismount_location(BlockPos at, bool check_dangerous, u32 type, double out[3]) const {
    namespace st = world::state;
    const BlockState in = state_for_client(at), below = state_for_client({at.x, at.y - 1, at.z});
    if (check_dangerous && (st::kStand[in] & st::kStandDangerous)) return false;
    const double floor = floor_height(at, true);
    if (std::isinf(floor) || floor >= 1.0) return false;  // isBlockFloorValid
    if (check_dangerous && floor <= 0.0 && (st::kStand[below] & st::kStandDangerous)) return false;
    const double x = static_cast<double>(at.x) + 0.5, y = static_cast<double>(at.y) + floor, z = static_cast<double>(at.z) + 0.5;
    const entity_type::Info& its = entity_type::kInfo[type];
    const world::Aabb box = world::entity_box(x, y, z, its.width, its.height);
    if (!world::no_collision(world_, box) || !box_in_border(box)) return false;
    if (type == entity_type::kPlayer &&
        ((st::kStand[in] | st::kStand[state_for_client({at.x, at.y + 1, at.z})]) & st::kStandNoSpawn))
        return false;
    out[0] = x, out[1] = y, out[2] = z;
    return true;
}

// ---------------------------------------------------------------------------- where it comes back to

// ServerPlayer.setRespawnPosition(new RespawnConfig(RespawnData.of(...), forced), showMessage): told,
// in the chat, where it is another place than it was.
void Game::set_respawn_position(u32 pi, BlockPos pos, float yaw, float pitch, bool forced, bool show_message, u32 dimension) {
    Player::Respawn& r = players_[pi].respawn;
    if (dimension == kNone) dimension = dimension_;  // (a bed: this level. A command: its source's)
    // (RespawnConfig.isSamePosition: the same block of the same dimension.)
    if (show_message && !(r.set && r.dimension == dimension && r.pos.x == pos.x && r.pos.y == pos.y && r.pos.z == pos.z))
        system_message(pi, text::Text::translatable("block.minecraft.set_spawn"));
    r = {true, forced, pos, wrap_degrees(yaw), std::clamp(pitch, -90.0f, 90.0f), static_cast<u8>(dimension)};
}

// The blocks a place to come back to is asked about lie within three blocks of it: are their
// chunks in the world? Those that are not are asked for.
bool Game::respawn_chunks_ready(BlockPos pos) {
    bool ready = true;
    for (i32 cz = (pos.z - 3) >> 4; cz <= (pos.z + 3) >> 4; ++cz) {
        for (i32 cx = (pos.x - 3) >> 4; cx <= (pos.x + 3) >> 4; ++cx) {
            if (world_.find(cx, cz)) continue;
            world_.request(cx, cz);
            ready = false;
        }
    }
    return ready;
}

// ServerPlayer.findRespawnAndUseSpawnBlock: beside the bed, if it is there and its rule makes it
// such a place now, turned to it; else - of a place a command said - right there, if one can
// stand in the two blocks. And beside an anchor that works and has a charge, which that takes; one that a command said need have
// none, and keeps what it has.
bool Game::find_respawn_place(const Player::Respawn& r, bool uses_it, double out[3], float& yaw, float& pitch) {
    namespace st = world::state;
    const BlockState state = state_for_client(r.pos);
    const BlockInfo& info = world::block_info_of(state);
    if (info.kind == block_kind::kRespawnAnchor && (r.forced || state != info.first_state) && anchor_works(r.pos)) {
        if (!stand_beside_anchor(r.pos, out)) return false;
        if (!r.forced && uses_it) set_block(r.pos, static_cast<BlockState>(state - 1));  // (CHARGE: one less)
        yaw = look_at_yaw(out, r.pos);
        pitch = 0.0f;
        return true;
    }
    if (info.kind == block_kind::kBed &&
        bed_rule_allows((bed_rule(info, r.pos) >> gen::bed_rule::kSpawnShift) & gen::bed_rule::kSleepMask)) {
        if (!find_stand_up_position(r.pos, bed_facing(state, info), r.yaw, entity_type::kPlayer, out)) return false;
        yaw = look_at_yaw(out, r.pos);
        pitch = 0.0f;
        return true;
    }
    if (!r.forced) return false;
    // Block.isPossibleToRespawnInThis, of the block and the one above it.
    if (!(st::kStand[state] & st::kStand[state_for_client({r.pos.x, r.pos.y + 1, r.pos.z})] & st::kStandRespawnIn)) return false;
    out[0] = static_cast<double>(r.pos.x) + 0.5, out[1] = static_cast<double>(r.pos.y) + 0.1,
    out[2] = static_cast<double>(r.pos.z) + 0.5;
    yaw = r.yaw, pitch = r.pitch;
    return true;
}

// ---------------------------------------------------------------------------- the night

// ServerLevel.updateSleepingPlayerList, with announceSleepStatus: who is in the level and no
// spectator is counted, and who of them sleeps; when a count is another than it was while anybody
// sleeps or slept, everyone reads over the hotbar how many sleep of how many it takes - or that
// the night passes.
void Game::update_sleeping_player_list() {
    const u32 n = static_cast<u32>(players_.size());
    if (n == 0) return;
    i32 active = 0, asleep = 0;
    for (u32 pi = 0; pi < n; ++pi) {
        if (players_[pi].spectator() || (ents_.flags[pi] & entity::flag::kGone)) continue;
        ++active;
        asleep += sleeping(pi);
    }
    if (!sleep::update(sleep_, active, asleep) || !can_sleep_through_nights()) return;
    text::Text message = text::Text::translatable(
        sleep::enough_sleeping(sleep_, sleeping_percentage_) ? "sleep.skipping_night" : "sleep.players_sleeping");
    if (!sleep::enough_sleeping(sleep_, sleeping_percentage_))
        message.arg(sleep_.sleeping).arg(sleep::sleepers_needed(sleep_, sleeping_percentage_));
    for (u32 pi = 0; pi < n; ++pi)
        if (!(ents_.flags[pi] & entity::flag::kGone)) system_message(pi, message, true);
}

// ServerLevel.tick, of sleep: when as many sleep as the rule asks, and as many of them deeply (a
// hundred ticks in bed), the day's clock goes on to the morning - if time passes at all - and
// everyone rises - and the rain, if there is any and the weather goes its way at all, is over.
void Game::tick_sleep_status() {
    if (!sleep::enough_sleeping(sleep_, sleeping_percentage_)) return;
    const u32 n = static_cast<u32>(players_.size());
    i32 deep = 0;
    for (u32 pi = 0; pi < n; ++pi) deep += sleeping(pi) && players_[pi].sleep_counter >= 100;
    if (!sleep::enough_deep_sleeping(sleep_, sleeping_percentage_, deep)) return;
    // (the game rule advance_time; "dimensionType().defaultClock()": the overworld's, and none in the nether)
    if (const u32 clock = default_clock(dim_.type); advance_time_ && clock < clock_count()) {
        move_to_marker(clocks_[clock], clock, "minecraft:wake_up_from_sleep");
        clock_changed(clock);
    }
    // wakeUpAllPlayers
    sleep_.sleeping = 0;
    for (u32 pi = 0; pi < n; ++pi)
        if (sleeping(pi)) stop_sleep_in_bed(pi, false, false);
    if (advance_weather_ && raining()) reset_weather_cycle();  // (the game rule advance_weather)
}

}  // namespace server
