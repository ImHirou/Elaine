// SPDX-License-Identifier: GPL-3.0-or-later
// An enderman (docs/conventions/mob-ai.md, "A class's own code"), and the anger of what is neutral.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   NeutralMob (isAngry, isAngryAt, updatePersistentAnger, stopBeingAngry, playerDied, add / readPersistentAngerSaveData) -
//     an interface, so no class of a mob's chain: whoever implements it keeps a NeutralOwn first in its own state;
//   Enderman (setTarget, isBeingStaredBy, aiStep, customServerAiStep, teleport, teleportTowards,
//     canRandomlyTeleportTo, repeatedlyTryToTeleport, hurtServer, hurtWithCleanWater, dropCustomDeathLoot, getAmbientSound,
//     requiresCustomPersistence, add / readAdditionalSaveData);
//   Enderman.EndermanFreezeWhenLookedAt, EndermanLeaveBlockGoal, EndermanTakeBlockGoal, EndermanLookForPlayerGoal,
//   ResetUniversalAngerTargetGoal;
//   LivingEntity (isLookingAtMe, hasLineOfSight of a height, randomTeleport, checkPositionAndTeleport, and the tail of
//     aiStep: isSensitiveToWater), Entity (teleportTo: snapTo), Mob.lookAt.
//
// What an enderman shows - that it is after somebody, that it was stared at, the block it carries - is the entity's
// (entity::Cold::monster's kCreepy and kStaredAt, Cold::carried).
//
// What is NOT here:
//   * the stare's sound: a client plays it by itself, of the two flags it is told.
#include <algorithm>
#include <cmath>

#include "server/mobs/class_hooks.hpp"
#include "server/mobs/goals.hpp"

#include "ai/control.hpp"
#include "item/food.hpp"
#include "phys/mth.hpp"
#include "server/items/loot.hpp"
#include "server/packs/enchantment_provider.hpp"
#include "server/save/tag_values.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockState;
namespace entity_type = proto::gen::entity_type;
namespace gp = proto::gen::physics;
namespace cold = entity::cold;
namespace attr = entity::attr;
namespace ed = proto::gen::entity_data;
namespace dmg = proto::gen::damage;

namespace {

constexpr u32 kNone = entity::kNone;

// Enderman.SPEED_MODIFIER_ATTACKING: "new AttributeModifier(Identifier.withDefaultNamespace("attacking"),
// 0.15000000596046448, ADD_VALUE)".
constexpr std::string_view kAttacking = "minecraft:attacking";
constexpr double kAttackingSpeed = 0.15000000596046448;

struct FreezeState {
    u64 target;  // target: the player it was after as it was last asked
};
// (An EndermanLookForPlayerGoal is a NearestAttackableTargetGoal: TargetGoal's functions read the fields they know.)
struct LookForPlayerState {
    TargetState base;
    u64 pending;        // pendingTarget: the player who stares, for the ticks before it is after them
    i32 aggro_time;     // aggroTime
    i32 teleport_time;  // teleportTime
};

bool one_of(std::span<const unsigned short> sorted, u32 id) {
    return std::binary_search(sorted.begin(), sorted.end(), static_cast<unsigned short>(id));
}

// Vec3.normalize: "dist < 1.0E-5f ? ZERO : new Vec3(x / dist, y / dist, z / dist)" (the float, as a double).
void normalize(double v[3]) {
    const double dist = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (dist < 9.999999747378752E-6) {
        v[0] = v[1] = v[2] = 0.0;
        return;
    }
    v[0] = v[0] / dist, v[1] = v[1] / dist, v[2] = v[2] / dist;
}

// Mob.rotlerp(a, b, max)
float rotlerp(float a, float b, float max) {
    float diff = wrap_degrees(b - a);
    if (diff > max) diff = max;
    if (diff < -max) diff = -max;
    return a + diff;
}

// What a thought that moved its mob reads of it from then on (a teleport: the controls look from where it is now).
void moved(Game::MobTick& t, const entity::Store& e) {
    if (t.row == kNone) return;
    t.self.x = e.x[t.row], t.self.y = e.y[t.row], t.self.z = e.z[t.row];
    t.self.who.bottom = t.self.y;
}

}  // namespace

const u16 Goals::kFreezeState = sizeof(FreezeState);
const u16 Goals::kLookForPlayerState = sizeof(LookForPlayerState);
static_assert(offsetof(LookForPlayerState, base) == 0);

// ---------------------------------------------------------------------------- NeutralMob

// The classes that implement it, of those that think here: an enderman, a zombified piglin (mob_zombified_piglin.cpp), a
// polar bear (mob_polar_bear.cpp), an iron golem (mob_iron_golem.cpp) - and whose class says so by its hook `neutral`: a wolf, a
// bee. (Each is in forgive_dead_player's list, too.)
NeutralOwn* Game::neutral_of(ai::Mind& m) {
    if (const auto fn = hooks_of(m.type).neutral) return fn(m);
    if (is_a(m, mobs::kClassEnderman)) return &own<EndermanOwn>(m, mobs::kClassEnderman).anger;
    if (is_a(m, mobs::kClassZombifiedPiglin)) return &own<ZombifiedPiglinOwn>(m, mobs::kClassZombifiedPiglin).anger;
    if (is_a(m, mobs::kClassPolarBear)) return &own<PolarBearOwn>(m, mobs::kClassPolarBear).anger;
    if (is_a(m, mobs::kClassIronGolem)) return &own<IronGolemOwn>(m, mobs::kClassIronGolem).anger;
    return nullptr;
}
const NeutralOwn* Game::neutral_of(const ai::Mind& m) const {
    return const_cast<Game*>(this)->neutral_of(const_cast<ai::Mind&>(m));
}

// NeutralMob.isAngryAt(entity, level): "if (!canAttack(entity)) return false; if (isValidPlayerTarget(entity) &&
// isAngryAtAllPlayers(level)) return true; return persistentAngerTarget != null && persistentAngerTarget.matches(entity)"
// - isAngryAtAllPlayers: "getGameRules().get(UNIVERSAL_ANGER) && isAngry() && getPersistentAngerTarget() == null". (Of whom it
// was last angry at it is not asked whether it is angry still.)
// (Whom it is angry at is asked first, can_attack after: the answer is the same, and the cheap test is the one that
// fails for nearly everybody a target goal asks of.)
bool Game::angry_at(u32 row, const ai::Mind& m, u32 target) const {
    const NeutralOwn* n = neutral_of(m);
    if (!n) return false;
    if (UNLIKELY(universal_anger_) && !n->has_angry_at) {
        if (!valid_player_target(target) || !angry(*n)) return false;
    } else if (!n->has_angry_at || ents_.uuid[target] != n->angry_at) {
        return false;
    }
    return can_attack(row, target);
}

// NeutralMob.isValidPlayerTarget
bool Game::valid_player_target(u32 who) const {
    return who < players_.size() && !players_[who].instabuild() && !players_[who].spectator() &&
           difficulty_ != Difficulty::kPeaceful;
}

// startPersistentAngerTimer: "setTimeToRemainAngry(PERSISTENT_ANGER_TIME.sample(random))" - the class's own, and every class's
// is TimeUtil.rangeOfSeconds(20, 39): UniformInt.of(400, 780), Mth.randomBetweenInclusive.
void Game::start_anger_timer(u32 row, NeutralOwn& n) {
    set_anger_end(row, n, static_cast<i64>(time_) + 400 + static_cast<i64>(random_int(381)));
}

// NeutralMob.isAngry: "endTime > 0 && endTime - level().getGameTime() > 0" (an end from a tag is above nought before
// the time is taken from it: no sum wraps).
bool Game::angry(const NeutralOwn& n) const { return n.anger_end > 0 && n.anger_end - static_cast<i64>(time_) > 0; }

// NeutralMob.setPersistentAngerEndTime - which is a value that others are shown, of some (a wolf's, a bee's).
void Game::set_anger_end(u32 row, NeutralOwn& n, i64 end) {
    n.anger_end = end;
    if (const auto fn = hooks_of(ents_.type[row]).anger_ends; UNLIKELY(fn != nullptr)) fn(*this, row, end);
}

// NeutralMob.stopBeingAngry: "setLastHurtByMob(null); setPersistentAngerTarget(null); setTarget(null);
// setPersistentAngerEndTime(-1)".
void Game::stop_being_angry(u32 row, ai::Mind& m) {
    NeutralOwn* n = neutral_of(m);
    if (!n) return;
    if (const u32 slot = ents_.slot[row]; slot < movers_.size()) {
        entity::Vitals& v = movers_[slot].vitals;
        v.by_mob = {};
        v.by_mob_tick = tick_count(row);  // setLastHurtByMob: "lastHurtByMobTimestamp = tickCount"
    }
    n->has_angry_at = false, n->angry_row = 0;
    set_target(row, m, kNone);
    set_anger_end(row, *n, -1);
}

// NeutralMob.updatePersistentAnger(level, stayAngryIfTargetPresent), at the head of its class's aiStep: whom it is
// after is whom it is angry at, for twenty to thirty-nine seconds from now (PERSISTENT_ANGER_TIME, drawn anew for
// every tick it has a target while `stay_angry`); anger that has run out is over - unless it is after a player it
// may be after and stays angry - and so is anger at a player who is given everything, or in a peaceful game.
void Game::update_persistent_anger(u32 row, ai::Mind& m, bool stay_angry) {
    NeutralOwn& n = *neutral_of(m);
    if (LIKELY(m.target == 0 && !n.has_angry_at)) return;  // (nobody it is after, nobody it was angry at: nothing is asked)
    const bool had = n.has_angry_at;
    const Uuid was = n.angry_at;
    const u64 was_row = n.angry_row;
    // "previousTarget = getTargetUnchecked()": whom it is after, whether or not it still may be.
    const u32 previous = m.target ? ents_.resolve(m.target) : kNone;
    if (previous != kNone && living(previous) && dead_or_dying(previous) && had && ents_.uuid[previous] == was &&
        previous >= players_.size() && entity_type::kInfo[ents_.type[previous]].mob) {  // "previousTarget instanceof Mob"
        stop_being_angry(row, m);
        return;
    }
    const u32 target = target_of(row, m);
    if (target != kNone) {
        const bool another = !had || !(ents_.uuid[target] == was);
        if (another) n.angry_at = ents_.uuid[target], n.angry_row = ents_.handle(target), n.has_angry_at = true;
        if (another || stay_angry) start_anger_timer(row, n);
    }
    if (had && !angry(n) && !(target != kNone && valid_player_target(target) && stay_angry)) stop_being_angry(row, m);
    // "EntityReference.getLivingEntity(persistentAngerTarget, level)", of whom it was angry at as this began - one who left
    // and came back is the one -, which matters of a player alone.
    if (!had) return;
    entity::Ref angered{was, was_row, true};
    const u32 whom = referred(angered);
    if (n.has_angry_at && n.angry_at == was) n.angry_row = angered.at;  // (as it was found: it is not looked for again)
    if (whom != kNone && whom < players_.size() &&
        (players_[whom].instabuild() || players_[whom].spectator() || difficulty_ == Difficulty::kPeaceful))
        stop_being_angry(row, m);
}

// ServerPlayer.tellNeutralMobsThatIDied: "level().getEntitiesOfClass(Mob.class, new AABB(blockPosition()).inflate(32.0,
// 10.0, 32.0), EntitySelector.NO_SPECTATORS).stream().filter(mob -> mob instanceof NeutralMob).forEach(mob ->
// mob.playerDied(level, this))" - and playerDied, while the rule forgive_dead_players is on (the caller's to ask): what was
// angry at that player is angry no more.
void Game::forgive_dead_player(u32 pi) {
    static const std::vector<unsigned short> kNeutral = [] {
        std::vector<unsigned short> types{entity_type::kEnderman, entity_type::kZombifiedPiglin, entity_type::kPolarBear,
                                          entity_type::kIronGolem};
        for (u32 type = 0; type < entity_type::kCount; ++type)
            if (hooks_of(type).neutral) types.push_back(static_cast<unsigned short>(type));
        return types;
    }();
    if (LIKELY(count_of_types(kNeutral) == 0)) return;
    const double bx = std::floor(ents_.x[pi]), by = std::floor(ents_.y[pi]), bz = std::floor(ents_.z[pi]);
    const world::Aabb area{{bx - 32.0, by - 10.0, bz - 32.0}, {bx + 1.0 + 32.0, by + 1.0 + 10.0, bz + 1.0 + 32.0}};
    const Uuid who = ents_.uuid[pi];
    const auto look = [&](u32 slot) {
        const u32 row = ents_.by_slot(slot);
        ai::Mind* m = mind_of(slot);
        if (row == kNone || !m) return;
        const NeutralOwn* n = neutral_of(*m);
        if (!n || !n->has_angry_at || !(n->angry_at == who) || !world::intersects(area, box_of(row))) return;
        stop_being_angry(row, *m);
    };
    const double reach = static_cast<double>(std::max(push_half_width_, still_half_width_));
    const i32 x0 = push_cell_of(area.min[0] - reach), z0 = push_cell_of(area.min[2] - reach);
    const i32 x1 = push_cell_of(area.max[0] + reach), z1 = push_cell_of(area.max[2] + reach);
    push_grid_.for_each(x0, z0, x1, z1, look);
    still_grid_.for_each(x0, z0, x1, z1, look);
}

// ---------------------------------------------------------------------------- what every mob may ask

// Mob.isPersistenceRequired or requiresCustomPersistence: who is on a lead, an enderman that carries a block, and a raider that
// is of a raid ("super.requiresCustomPersistence() || getCurrentRaid() != null" - of one that was stopped, too), is not taken for
// being far from everybody, and is none of those a place has enough of.
bool Game::persistent(u32 row) const {
    if (UNLIKELY(ents_.mounted(row)) && is_passenger(row)) return true;
    const entity::Cold* c = ents_.cold(row);
    if ((c && ((c->bits & cold::kPersistent) || c->carried != 0)) || leashed(row)) return true;
    // (By its class's bit, and not by a list of types: every mob is asked this every tick.)
    if (const u8 mob = mobs::kMobOf[ents_.type[row]];
        mob != mobs::kNoMob && UNLIKELY(mobs::kMobs[mob].classes & mobs::kClassRaider) && raid_id(row) != 0)
        return true;
    const auto fn = hooks_of(ents_.type[row]).persists;
    return UNLIKELY(fn != nullptr) && fn(*this, row);
}

// Entity.teleportTo(x, y, z), of a mob: "snapTo(x, y, z, getYRot(), getXRot())" - there at once, turned and moving as
// it was, and its last place is this one too (setOldPosAndRot).
void Game::snap_mob(u32 row, double x, double y, double z) {
    put_at(row, x, y, z);
    ents_.flags[row] |= entity::flag::kMoved;
    const u32 slot = ents_.slot[row];
    wake(slot);
    const PoseSize size = size_of(row);
    wake_touching(world::entity_box(x, y, z, size.width, size.height), slot);
}

// The tail of LivingEntity.aiStep: "if (isSensitiveToWater() && isInWaterOrRain()) hurtServer(level,
// damageSources().drown(), 1.0f)".
void Game::water_hurts(u32 row) {
    if (in_water_or_rain(row)) hurt(row, entity::damage_of(dmg::kDrown), 1.0f);
}

// ---------------------------------------------------------------------------- an enderman

// Enderman.setTarget(target), behind Mob's: with none, it is at ease - "targetChangeTime = 0", neither creepy nor
// stared at, no faster; with one - whether or not Mob took it for a target - "targetChangeTime = tickCount", it is
// creepy, and faster by 0.15.
void Game::enderman_set_target(u32 row, ai::Mind& m, bool some) {
    EndermanOwn& o = own<EndermanOwn>(m, mobs::kClassEnderman);
    const u32 slot = ents_.slot[row];
    if (!some) {
        o.target_change_time = 0;
        ents_.set_monster(row, cold::kCreepy, false, ed::enderman::kCreepy);
        ents_.set_monster(row, cold::kStaredAt, false, ed::enderman::kStaredAt);
        if (UNLIKELY(ents_.attrs.has_modifier(slot, attr::kMovementSpeed, kAttacking)))
            change_attribute(row, attr::kMovementSpeed,
                             [](entity::Attributes& a, u32 s) { a.remove_modifier(s, attr::kMovementSpeed, kAttacking); });
        return;
    }
    o.target_change_time = tick_count(row);
    ents_.set_monster(row, cold::kCreepy, true, ed::enderman::kCreepy);
    if (!ents_.attrs.has_modifier(slot, attr::kMovementSpeed, kAttacking))
        change_attribute(row, attr::kMovementSpeed, [](entity::Attributes& a, u32 s) {
            a.add_modifier(s, attr::kMovementSpeed, entity::make_modifier(kAttacking, kAttackingSpeed, attr::kAddValue), false);
        });
}

// Enderman.isBeingStaredBy(player): one with nothing on its head that hides a gaze (#gaze_disguise_equipment: a
// carved pumpkin) whose look - LivingEntity.isLookingAtMe(player, 0.025, true, false, getEyeY()) - is within a cone
// about the enderman's eyes that narrows with the distance, with no block's collision shape between the two pairs of
// eyes (hasLineOfSight(this, COLLIDER, NONE, gazeHeight): and not further than 128).
bool Game::stared_at_by(u32 row, u32 pi) const {
    if (const ItemStack& head = equipment(pi, item::equip::kHead);
        UNLIKELY(!head.empty()) && one_of(mobs::kGazeDisguise, head.item()))
        return false;
    const double eyes[] = {ents_.y[row] + static_cast<double>(size_of(row).eyes)};
    return looking_at(row, pi, 0.025, true, world::ClipBlock::kCollider, eyes);
}

// LivingEntity.isLookingAtMe(target, coneSize, adjustForDistance, seeThroughTransparentBlocks, gazeHeights...): of each height in
// its turn whether the target looks that way ("look.dot(dir) > 1.0 - coneSize / (adjustForDistance ? dist : 1.0)"), and
// whether it sees that far ("target.hasLineOfSight(this, block, NONE, gazeHeight)": no further than 128).
bool Game::looking_at(u32 row, u32 pi, double cone, bool narrows, world::ClipBlock shape, std::span<const double> heights) const {
    // Entity.calculateViewVector(getViewXRot(1), getViewYRot(1)): a living entity's is by its head.
    const float x_rot = ents_.pitch[pi] * 0.017453292f, y_rot = -ents_.head_yaw[pi] * 0.017453292f;
    const float y_cos = phys::mth_cos(static_cast<double>(y_rot)), y_sin = phys::mth_sin(static_cast<double>(y_rot));
    const float x_cos = phys::mth_cos(static_cast<double>(x_rot)), x_sin = phys::mth_sin(static_cast<double>(x_rot));
    double look[3] = {static_cast<double>(y_sin * x_cos), static_cast<double>(-x_sin), static_cast<double>(y_cos * x_cos)};
    normalize(look);
    const double from[3] = {ents_.x[pi], eye_y(pi), ents_.z[pi]};
    for (const double gaze : heights) {
        const double to[3] = {ents_.x[row], gaze, ents_.z[row]};
        double dir[3] = {to[0] - from[0], to[1] - from[1], to[2] - from[2]};
        const double dist = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
        normalize(dir);
        const double dot = look[0] * dir[0] + look[1] * dir[1] + look[2] * dir[2];
        if (!(dot > 1.0 - cone / (narrows ? dist : 1.0)) || dist > 128.0) continue;
        if (!world::clip(world_, from, to, shape, world::ClipFluid::kNone).hit) return true;
    }
    return false;
}

// LivingEntity.randomTeleport(x, y, z, showParticles, avoid) - down from there to the first block that can be stood on
// (#entities_can_teleport_to), and onto it if that is none of `avoid`, its body fits in with no liquid and none of them in it,
// and, of an enderman, what it would stand on holds no water (canRandomlyTeleportTo). True: it went. (Who sits on it goes with
// it: teleportPassengers.)
bool Game::random_teleport(u32 slot, double x, double y, double z, bool particles, std::span<const unsigned short> avoid) {
    constexpr u8 kEventTeleport = 46;  // EntityEvent.TELEPORT
    const u32 row = ents_.by_slot(slot);
    if (row == kNone) return false;
    x = world_.border().clamp_x(x), z = world_.border().clamp_z(z);  // "worldBorder.clampVec3ToBound(xx, y, zz)"
    // (BlockPos.containing of a place a tag may have put it at: floor_int saturates, and a chunk that far is not there.)
    const i32 bx = floor_int(x), bz = floor_int(z);
    if (!world_.find(bx >> 4, bz >> 4)) return false;  // "level.hasChunkAt(pos)"
    BlockState onto = world::kAir;
    bool found = false;
    // (Over the world there is only air to go down through, and it is taken in one step: whole numbers off a double that gets
    // no larger are exact, together as one by one.)
    if (const i32 over = floor_int(y) - (world_.max_y() + 1); UNLIKELY(over > 0)) y = y - static_cast<double>(over);
    for (i32 by = floor_int(y); by > world_.min_y(); y = y - 1.0) {
        --by;
        onto = world_.block(bx, by, bz);
        if (item::teleports_onto(world::block_of(onto))) {
            found = true;
            break;
        }
    }
    if (!found) return false;
    // checkPositionAndTeleport
    if (one_of(avoid, world::block_of(onto))) return false;
    const PoseSize size = size_of(row);
    const world::Aabb box = world::entity_box(x, y, z, size.width, size.height);
    if (!no_collision(box)) return false;
    // "level.containsAnyLiquid(aabb)", and "level.findBlocksIn(aabb).filterState(isInvalidPosition).anyMatched()".
    for (i32 cy = floor_int(box.min[1]); cy <= floor_int(box.max[1]); ++cy)
        for (i32 cz = floor_int(box.min[2]); cz <= floor_int(box.max[2]); ++cz)
            for (i32 cx = floor_int(box.min[0]); cx <= floor_int(box.max[0]); ++cx) {
                const BlockState in = world_.block(cx, cy, cz);
                if (world::fluid_of(in) != 0 || one_of(avoid, world::block_of(in))) return false;
            }
    // Enderman.canRandomlyTeleportTo: "!level().getBlockState(BlockPos.containing(x, y, z).below()).getFluidState().is(WATER)"
    if (ents_.type[row] == entity_type::kEnderman && world::holds_water(world_.block(bx, floor_int(y) - 1, bz))) return false;
    snap_mob(row, x, y, z);
    position_passengers(row);
    if (particles) entity_event(row, kEventTeleport);  // "if (showParticles) level.broadcastEntityEvent(this, 46)"
    if (ai::Mind* m = mind_of(slot)) ai::nav_stop(m->nav, path_pool_);  // "pathfinderMob.getNavigation().stop()"
    return true;
}

// Enderman.teleport(x, y, z): "randomTeleport(x, y, z, true, #enderman_does_not_teleport_to)" - and then the trail from where
// it was, and the sound, twice, where it is. True: it went. ("if (isPassenger()) return false": who sits on something stays
// there.)
bool Game::enderman_teleport_to(u32 slot, double x, double y, double z) {
    constexpr u32 kLevelEventTeleport = 2018;  // "level.levelEvent(2018, oldBlockPos, packedDiff)"
    const u32 row = ents_.by_slot(slot);
    if (row == kNone || UNLIKELY(is_passenger(row))) return false;
    const double x0 = ents_.x[row], y0 = ents_.y[row], z0 = ents_.z[row];
    if (!random_teleport(slot, x, y, z, true, mobs::kEndermanDoesNotTeleportTo)) return false;
    x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];  // (as far down as it went, and within the world border)
    game_event(events::kTeleport, x0, y0, z0, row);
    if (const entity::Cold* c = ents_.cold(row); c && (c->bits & cold::kSilent)) return true;
    // BlockUtil.clampedPackDifferenceInPosition(oldBlockPos, blockPosition(), 127, 127, 127)
    const BlockPos origin{floor_int(x0), floor_int(y0), floor_int(z0)};
    const auto packed = [](i32 from, i32 to) { return (std::clamp(to - from, -127, 127) + 127) & 255; };
    level_event(kLevelEventTeleport, origin,
                packed(origin.x, floor_int(x)) << 16 | packed(origin.y, floor_int(y)) << 8 | packed(origin.z, floor_int(z)));
    // "level.playSound(null, xo, yo, zo, ENDERMAN_TELEPORT, getSoundSource(), 1.0f, 1.0f); playSound(ENDERMAN_TELEPORT,
    // 1.0f, 1.0f)" - and xo, yo, zo are where it is now (snapTo: setOldPosAndRot): both are heard there.
    for (u32 i = 0; i < 2; ++i)
        play_sound(gen::sound::kEntityEndermanTeleport, gp::kEntity[entity_type::kEnderman].sound_source, x, y, z, 1.0f, 1.0f);
    return true;
}

// Enderman.teleport(): to somewhere within 32 blocks, if it lives.
bool Game::enderman_teleport(u32 slot) {
    const u32 row = ents_.by_slot(slot);
    if (row == kNone || !(health(row) > 0.0f)) return false;  // isAlive
    const double x = ents_.x[row] + (random_double() - 0.5) * 64.0;
    const double y = ents_.y[row] + static_cast<double>(static_cast<i32>(random_int(64)) - 32);
    const double z = ents_.z[row] + (random_double() - 0.5) * 64.0;
    return enderman_teleport_to(slot, x, y, z);
}

// Enderman.teleportTowards(entity): sixteen blocks nearer its eyes, off by up to four.
bool Game::enderman_teleport_towards(u32 slot, u32 target) {
    const u32 row = ents_.by_slot(slot);
    if (row == kNone) return false;
    const PoseSize size = size_of(row);
    const double eye = target < players_.size() ? eye_y(target) : ents_.y[target] + static_cast<double>(size_of(target).eyes);
    // "new Vec3(getX() - entity.getX(), getY(0.5) - entity.getEyeY(), getZ() - entity.getZ()).normalize()"
    double dir[3] = {ents_.x[row] - ents_.x[target], ents_.y[row] + static_cast<double>(size.height) * 0.5 - eye,
                     ents_.z[row] - ents_.z[target]};
    normalize(dir);
    const double x = ents_.x[row] + (random_double() - 0.5) * 8.0 - dir[0] * 16.0;
    const double y = ents_.y[row] + static_cast<double>(static_cast<i32>(random_int(16)) - 8) - dir[1] * 16.0;
    const double z = ents_.z[row] + (random_double() - 0.5) * 8.0 - dir[2] * 16.0;
    return enderman_teleport_to(slot, x, y, z);
}

// Enderman.repeatedlyTryToTeleport: sixty-four tries at somewhere.
void Game::enderman_dodge(u32 slot) {
    for (u32 i = 0; i < 64; ++i)
        if (enderman_teleport(slot)) return;
}

// Enderman.customServerAiStep: by day, under the sky, one that has had no target set for six hundred of its ticks
// forgets whom it was after and is elsewhere - by a draw the light makes likelier.
void Game::enderman_step(MobTick& t) {
    // (A goal of this thought that set its target made it faster, or took that back - Enderman.setTarget -, and the
    // move control behind this asks its speed: as it is now.)
    t.self.movement_speed = ents_.attrs.value(t.slot, attr::kMovementSpeed);
    if (!bright_outside()) return;
    const EndermanOwn& o = own<EndermanOwn>(t.mind, mobs::kClassEnderman);
    if (tick_count(t.row) < o.target_change_time + 600) return;
    const float br = brightness_of(t.row);
    if (!(br > 0.5f)) return;
    if (!sees_sky({floor_int(t.self.x), floor_int(t.self.y), floor_int(t.self.z)})) return;
    if (!(random_float() * 30.0f < (br - 0.4f) * 2.0f)) return;
    set_target(t.row, t.mind, kNone);
    enderman_teleport(t.slot);
    moved(t, ents_);
}

// Enderman.hurtServer: what flies does not hit it - it is elsewhere, by sixty-four tries; one that rides is hit -, and what hurt
// it that was nobody's doing sends it somewhere nine times in ten.
bool Game::enderman_hurt(u32 row, const DamageSource& source, float damage) {
    if (invulnerable_to_base(row, source) || immune_to(row, source)) return false;  // isInvulnerableTo
    const u32 slot = ents_.slot[row];
    if (source.is(dmg::kTagIsProjectile) && LIKELY(!is_passenger(row))) {
        enderman_dodge(slot);
        return false;
    }
    // A potion that was thrown hurts it if it is water (hurtWithCleanWater: PotionTags.HURTS_WATER_SENSITIVE_ENTITIES), and
    // either way it is elsewhere.
    if (source.direct != entity::kNoEntity && is_shot(source.direct) && UNLIKELY(potion_kind(shots_[source.direct].kind))) {
        const item::PotionFacts potion = item::potion_facts(ents_.item[ents_.by_slot(source.direct)]);
        const bool hurt =
            (potion.tags & proto::gen::effect::kPotionHurtsWaterSensitiveEntities) && hurt_living(row, source, damage);
        if (ents_.by_slot(slot) != kNone) enderman_dodge(slot);
        return hurt;
    }
    const bool result = hurt_living(row, source, damage);
    // "if (!(source.getEntity() instanceof LivingEntity) && random.nextInt(10) != 0) teleport()"
    const u32 by = source.cause == entity::kNoEntity ? kNone : ents_.by_slot(source.cause);
    if (!(by != kNone && living(by)) && random_int(10) != 0) enderman_teleport(slot);
    return result;
}

// Enderman.dropCustomDeathLoot, behind Mob's: what the block it carries gives to a diamond axe with silk touch
// (VanillaEnchantmentProviders.ENDERMAN_LOOT_DROP: "minecraft:single", silk_touch 1) - each stack where it stood.
void Game::enderman_drops(u32 row) {
    const BlockState carried = static_cast<BlockState>(ents_.carried(row));
    if (carried == world::kAir) return;
    ItemStack tool(gen::item::kDiamondAxe, 1);
    const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
    enchant_by(packs::kEndermanLootDrop, tool, special_multiplier({floor_int(x), floor_int(y), floor_int(z)}));
    std::vector<ItemStack> drops;
    block_drops(carried, {floor_int(x), floor_int(y), floor_int(z)}, tool, true, drops, 0, nullptr, row);
    for (ItemStack& stack : drops) spawn_item(std::move(stack), x, y, z, 10);  // spawnAtLocation: setDefaultPickUpDelay
}

// ---------------------------------------------------------------------------- Enderman.EndermanFreezeWhenLookedAt

// It stands - MOVE and JUMP are its own - for as long as the player it is after stares at it from within sixteen blocks.
bool Goals::freeze_can_use(T& t, const Row&, void* state) {
    FreezeState& s = *static_cast<FreezeState*>(state);
    Game& g = t.g;
    const u32 target = g.target_of(t.row, t.mind);
    s.target = target == kNone ? 0 : g.ents_.handle(target);
    if (target == kNone || target >= g.players_.size()) return false;  // "target instanceof Player"
    const double dx = g.ents_.x[target] - t.self.x, dy = g.ents_.y[target] - t.self.y, dz = g.ents_.z[target] - t.self.z;
    if (dx * dx + dy * dy + dz * dz > 256.0) return false;
    return g.stared_at_by(t.row, target);
}

void Goals::freeze_start(T& t, const Row&, void*) { ai::nav_stop(t.way().nav, t.env.pool); }

void Goals::freeze_tick(T& t, const Row&, void* state) {
    Game& g = t.g;
    const u64 whom = static_cast<const FreezeState*>(state)->target;
    const u32 target = whom ? g.ents_.resolve(whom) : kNone;
    if (target == kNone || target >= g.players_.size()) return;
    // "enderman.getLookControl().setLookAt(target.getX(), target.getEyeY(), target.getZ())"
    ai::set_look_at(t.mind, t.self, g.ents_.x[target], g.eye_y(target), g.ents_.z[target]);
}

// ---------------------------------------------------------------------------- EndermanLeaveBlockGoal, EndermanTakeBlockGoal

// One look in a thousand of one that carries a block, while the rule mob_griefing holds - and in the tick
// it starts in it tries one place beside it: air over what is no air, no bedrock and a whole block, where the block
// may be and nothing else stands.
bool Goals::leave_block_can_use(T& t, const Row&, void*) {
    if (LIKELY(t.g.ents_.carried(t.row) == 0) || !t.g.mob_griefing_) return false;
    return t.next_int(static_cast<u32>(ai::reduced_tick_delay(2000))) == 0;
}

void Goals::leave_block_tick(T& t, const Row&, void*) {
    Game& g = t.g;
    const u32 slot = t.slot;
    const i32 xt = floor_int(t.self.x - 1.0 + t.next_double() * 2.0);
    const i32 yt = floor_int(t.self.y + t.next_double() * 2.0);
    const i32 zt = floor_int(t.self.z - 1.0 + t.next_double() * 2.0);
    const BlockPos pos{xt, yt, zt};
    const BlockState there = g.world_.block(pos.x, pos.y, pos.z);
    const BlockState below = g.world_.block(pos.x, pos.y - 1, pos.z);
    BlockState carried = static_cast<BlockState>(g.ents_.carried(t.row));
    if (carried == world::kAir) return;
    carried = g.update_from_neighbour_shapes(carried, pos);  // Block.updateFromNeighbourShapes(carried, level, pos)
    // canPlaceBlock: "targetState.isAir() && !belowState.isAir() && !belowState.is(Blocks.BEDROCK) &&
    // belowState.isCollisionShapeFullBlock(level, below) && carried.canSurvive(level, pos) && level.getEntities(enderman,
    // AABB.unitCubeFromLowerCorner(Vec3.atLowerCornerOf(pos))).isEmpty()"
    if (!world::is_air(there) || world::is_air(below) || world::block_of(below) == world::block_of(gen::block::kBedrock)) return;
    if ((gp::kState[below] & gp::kShapeMask) != gp::kShapeCube || world::is_air(carried) || !g.can_survive(carried, pos)) return;
    const world::Aabb cube{{static_cast<double>(xt), static_cast<double>(yt), static_cast<double>(zt)},
                           {static_cast<double>(xt) + 1.0, static_cast<double>(yt) + 1.0, static_cast<double>(zt) + 1.0}};
    g.entities_in(cube, g.geyser_rows_);
    for (const u32 other : g.geyser_rows_)
        if (other != t.row) return;
    g.set_block(pos, carried);  // setBlockAndUpdate
    if ((t.row = g.ents_.by_slot(slot)) == kNone) return;
    g.game_event(events::kBlockPlace, pos, t.row, carried);
    g.ents_.set_carried(t.row, 0);
}

// One look in ten of one that carries nothing - and in the tick it starts in it looks at one block near it, and
// takes it up if it is one it holds (#enderman_holdable) and nothing is in the way from the middle of its column.
bool Goals::take_block_can_use(T& t, const Row&, void*) {
    if (t.g.ents_.carried(t.row) != 0 || !t.g.mob_griefing_) return false;
    return t.next_int(static_cast<u32>(ai::reduced_tick_delay(20))) == 0;
}

void Goals::take_block_tick(T& t, const Row&, void*) {
    Game& g = t.g;
    const u32 slot = t.slot;
    const i32 xt = floor_int(t.self.x - 2.0 + t.next_double() * 4.0);
    const i32 yt = floor_int(t.self.y + t.next_double() * 3.0);
    const i32 zt = floor_int(t.self.z - 2.0 + t.next_double() * 4.0);
    const BlockState state = g.world_.block(xt, yt, zt);
    // "level.clip(new ClipContext(from, to, ClipContext.Block.OUTLINE, ClipContext.Fluid.NONE, enderman))": a look
    // that meets nothing ends in the block it was aimed at.
    const double from[3] = {static_cast<double>(floor_int(t.self.x)) + 0.5, static_cast<double>(yt) + 0.5,
                            static_cast<double>(floor_int(t.self.z)) + 0.5};
    const double to[3] = {static_cast<double>(xt) + 0.5, static_cast<double>(yt) + 0.5, static_cast<double>(zt) + 0.5};
    const world::ClipHit hit = world::clip(g.world_, from, to, world::ClipBlock::kOutline, world::ClipFluid::kNone);
    const bool reachable = !hit.hit || (hit.x == xt && hit.y == yt && hit.z == zt);
    if (!one_of(mobs::kEndermanHoldable, world::block_of(state)) || !reachable) return;
    // "level.removeBlock(pos, false)": what its fluid leaves - none of these holds one.
    g.set_block({xt, yt, zt}, world::kAir);
    if ((t.row = g.ents_.by_slot(slot)) == kNone) return;
    g.game_event(events::kBlockDestroy, BlockPos{xt, yt, zt}, t.row, state);
    g.ents_.set_carried(t.row, world::block_info(world::block_of(state)).default_state);
}

// ---------------------------------------------------------------------------- EndermanLookForPlayerGoal

// isAngerInducing: "(enderman.isBeingStaredBy((Player) target) || enderman.isAngryAt(target, level)) &&
// !enderman.hasIndirectPassenger(target)": nobody who sits on it, or on who does.
bool Goals::anger_inducing(const T& t, u32 pi) {
    return (t.g.stared_at_by(t.row, pi) || t.g.angry_at(t.row, t.mind, pi)) && LIKELY(!carries(t, pi));
}
bool Goals::carries(const T& t, u32 who) {
    return UNLIKELY(t.g.ents_.mounted(t.row)) && t.g.ents_.riding.carries(t.slot, t.g.ents_.slot[who]);
}

// Every look: the nearest player it may attack and sees, within its follow range, who stares at it or whom it is
// angry at ("startAggroTargetConditions.range(getFollowDistance())": forCombat, with the selector).
bool Goals::look_for_player_can_use(T& t, const Row&, void* state) {
    LookForPlayerState& s = *static_cast<LookForPlayerState*>(state);
    Game& g = t.g;
    Game::Targeting how;
    how.combat = true;
    how.range = g.ents_.attrs.value(t.slot, attr::kFollowRange);
    const double within = how.range * how.range;
    const u32 found = g.nearest_player(t, how, t.self.x, t.self.y, t.self.z, [&](u32 pi) {
        // (Who is further than the range is nobody's target: asked before the look is worked out.)
        const double dx = g.ents_.x[pi] - t.self.x, dy = g.ents_.y[pi] - t.self.y, dz = g.ents_.z[pi] - t.self.z;
        return dx * dx + dy * dy + dz * dz <= within && anger_inducing(t, pi);
    });
    s.pending = found == kNone ? 0 : g.ents_.handle(found);
    return found != kNone;
}

void Goals::look_for_player_start(T& t, const Row&, void* state) {
    LookForPlayerState& s = *static_cast<LookForPlayerState*>(state);
    s.aggro_time = ai::adjusted_tick_delay(5, false);
    s.teleport_time = 0;
    t.g.ents_.set_monster(t.row, cold::kStaredAt, true, ed::enderman::kStaredAt);  // setBeingStaredAt
}

void Goals::look_for_player_stop(T& t, const Row& row, void* state) {
    static_cast<LookForPlayerState*>(state)->pending = 0;
    target_stop(t, row, state);  // "super.stop()": TargetGoal's
}

bool Goals::look_for_player_can_continue(T& t, const Row& row, void* state) {
    LookForPlayerState& s = *static_cast<LookForPlayerState*>(state);
    Game& g = t.g;
    if (s.pending) {
        const u32 pi = g.ents_.resolve(s.pending);
        if (pi == kNone || pi >= g.players_.size() || !anger_inducing(t, pi)) return false;
        // "enderman.lookAt(pendingTarget, 10.0f, 10.0f)" - Mob.lookAt: it turns itself, by ten degrees at the most.
        const double xd = g.ents_.x[pi] - t.self.x, zd = g.ents_.z[pi] - t.self.z;
        const double yd = g.eye_y(pi) - t.self.eye_y();
        const double sd = std::sqrt(xd * xd + zd * zd);
        const float y_rot = static_cast<float>(phys::mth_atan2(zd, xd) * 57.2957763671875) - 90.0f;
        const float x_rot = static_cast<float>(-(phys::mth_atan2(yd, sd) * 57.2957763671875));
        t.self.pitch = rotlerp(t.self.pitch, x_rot, 10.0f);
        t.self.yaw = rotlerp(t.self.yaw, y_rot, 10.0f);
        return true;
    }
    if (const u32 target = s.base.target ? g.ents_.resolve(s.base.target) : kNone; target != kNone) {
        if (UNLIKELY(carries(t, target))) return false;
        // "continueAggroTargetConditions.test(level, enderman, target)": forCombat().ignoreLineOfSight(), of any range.
        Game::Targeting how;
        how.combat = true, how.line_of_sight = false;
        if (g.can_target(t, target, how)) return true;
    }
    return target_can_continue(t, row, state);
}

void Goals::look_for_player_tick(T& t, const Row& row, void* state) {
    LookForPlayerState& s = *static_cast<LookForPlayerState*>(state);
    Game& g = t.g;
    if (g.target_of(t.row, t.mind) == kNone) s.base.target = 0;  // "super.setTarget(null)"
    if (s.pending) {
        if (--s.aggro_time <= 0) {
            s.base.target = s.pending;
            s.pending = 0;
            nearest_target_start(t, row, state);  // "super.start()": the mob's target, from now
        }
        return;
    }
    const u32 target = s.base.target ? g.ents_.resolve(s.base.target) : kNone;
    if (target == kNone || target >= g.players_.size()) return;
    if (UNLIKELY(g.is_passenger(t.row))) return;  // (and none of its counts goes on)
    const double dx = g.ents_.x[target] - t.self.x, dy = g.ents_.y[target] - t.self.y, dz = g.ents_.z[target] - t.self.z;
    const double far = dx * dx + dy * dy + dz * dz;
    if (g.stared_at_by(t.row, target)) {
        // Stared at from within four blocks, it is elsewhere.
        if (far < 16.0) g.enderman_teleport(t.slot);
        s.teleport_time = 0;
    } else if (far > 256.0 && s.teleport_time++ >= ai::adjusted_tick_delay(30, false) &&
               g.enderman_teleport_towards(t.slot, target)) {
        // ...and further than sixteen from one that does not look, after fifteen looks it comes nearer.
        s.teleport_time = 0;
    }
    moved(t, g.ents_);
}

// NeutralMob.forgetCurrentTargetAndRefreshUniversalAnger: "stopBeingAngry(); startPersistentAngerTimer()" - angry, and at nobody:
// at every player (Game::angry_at).
void Game::refresh_universal_anger(u32 row, ai::Mind& m) {
    NeutralOwn* n = neutral_of(m);
    if (!n) return;
    stop_being_angry(row, m);
    start_anger_timer(row, *n);
    wake(ents_.slot[row]);
}

struct ResetAngerState {
    i32 player_timestamp;  // lastHurtByPlayerTimestamp
};
const u16 Goals::kResetAngerState = sizeof(ResetAngerState);

// ResetUniversalAngerTargetGoal.canUse: "getGameRules().get(GameRules.UNIVERSAL_ANGER) && wasHurtByPlayer()": hit by one since it
// last asked. (It goes on for as long as canUse says so: not a second time.)
bool Goals::reset_anger_can_use(T& t, const Row&, void* state) {
    Game& g = t.g;
    if (LIKELY(!g.universal_anger_)) return false;
    if (g.movers_[t.slot].vitals.by_mob_tick <= static_cast<const ResetAngerState*>(state)->player_timestamp) return false;
    const u32 by = g.last_hurt_by_mob(t.row);
    return by != kNone && by < g.players_.size();
}

// start: it, and - of a goal made to (`alertOthersOfSameType`: the row's kOptAlert) - whoever of its class is within its follow
// range, ten blocks up and down, is angry at every player.
void Goals::reset_anger_start(T& t, const Row& row, void* state) {
    Game& g = t.g;
    static_cast<ResetAngerState*>(state)->player_timestamp = g.movers_[t.slot].vitals.by_mob_tick;
    g.refresh_universal_anger(t.row, t.mind);
    if (!(row.opts & mobs::kOptAlert)) return;
    const std::span<const unsigned short> types{mobs::kTypes + row.types, row.type_count};
    if (g.count_of_types(types) <= 1) return;
    const double within = g.ents_.attrs.value(t.slot, attr::kFollowRange);
    // "AABB.unitCubeFromLowerCorner(mob.position()).inflate(within, 10.0, within)"
    const world::Aabb area{{t.self.x - within, t.self.y - 10.0, t.self.z - within},
                           {t.self.x + 1.0 + within, t.self.y + 1.0 + 10.0, t.self.z + 1.0 + within}};
    const double reach = static_cast<double>(g.push_half_width_);
    // (Gathered first: whoever is woken may change what is walked here.)
    std::vector<u32> others;
    g.push_grid_.for_each(Game::push_cell_of(area.min[0] - reach), Game::push_cell_of(area.min[2] - reach),
                          Game::push_cell_of(area.max[0] + reach), Game::push_cell_of(area.max[2] + reach), [&](u32 slot) {
                              const u32 other = g.ents_.by_slot(slot);
                              if (slot == t.slot || other == kNone) return;
                              if (std::ranges::find(types, g.ents_.type[other]) == types.end()) return;
                              if (world::intersects(area, g.box_of(other))) others.push_back(slot);
                          });
    for (const u32 slot : others)
        if (ai::Mind* mind = g.mind_of(slot)) g.refresh_universal_anger(g.ents_.by_slot(slot), *mind);
}

// ---------------------------------------------------------------------------- what is kept

// NeutralMob.addPersistentAngerSaveData: "anger_end_time", and "angry_at" where it is angry at somebody. `all`: every
// key (what `/data get` shows); else what a chunk needs to make it again - a time of -1 is what one read without the
// key has.
void Game::write_anger_tag(const ai::Mind& m, nbt::Writer& w, bool all) const {
    const NeutralOwn& n = *neutral_of(m);
    if (all || n.anger_end != -1) w.put_long("anger_end_time", n.anger_end);
    if (n.has_angry_at) put_uuid(w, "angry_at", n.angry_at);
}

// Enderman.addAdditionalSaveData: "carriedBlockState" where it carries one, then the anger.
void Game::write_enderman_tag(u32 row, const ai::Mind& m, nbt::Writer& w, bool all) const {
    if (const u32 carried = ents_.carried(row); carried != 0)
        put_block_state(w, "carriedBlockState", static_cast<BlockState>(carried));
    write_anger_tag(m, w, all);
}

// Enderman.readAdditionalSaveData, once the entity is what its tag says: the block it carries is Cold's already, and
// it is shown; then the anger.
void Game::enderman_loaded(u32 row, ai::Mind& m, const MonsterTag& tag) {
    if (ents_.carried(row) != 0) ents_.dirty[row] |= 1u << ed::enderman::kCarryState;
    anger_loaded(row, m, tag);
}

// NeutralMob.readPersistentAngerSaveData - "anger_end_time", else the old "AngerTime" from now, else -1; whom it is
// angry at, and "setTarget(EntityReference.getLivingEntity(getPersistentAngerTarget(), level))": that one, if it is
// here by now - which nobody is that comes out of its own chunk with it, before or behind it (read_from_): it stays angry at
// that one, and is after nobody. (Its class's setTarget is asked: a zombified piglin's draws.)
void Game::anger_loaded(u32 row, ai::Mind& m, const MonsterTag& tag) {
    NeutralOwn& n = *neutral_of(m);
    set_anger_end(row, n,
                  tag.has_anger_end    ? tag.anger_end
                  : tag.has_anger_time ? static_cast<i64>(time_) + static_cast<i64>(tag.anger_time)
                                       : -1);
    n.has_angry_at = tag.has_angry_at, n.angry_at = tag.angry_at, n.angry_row = 0;
    u32 whom = tag.has_angry_at ? entity_with(tag.angry_at) : kNone;
    if (whom == row || whom >= read_from_ || !living(whom)) whom = kNone;  // (kNone is no less than any)
    if (whom != kNone) n.angry_row = ents_.handle(whom);
    set_target(row, m, whom);
}

// NeutralMob's persistentAngerEndTime is 0 where it starts (the field has no initializer): what a mob is that no tag
// was loaded into - a natural spawn, a birth -, and what an egg's mob keeps (TypedEntityData.loadInto saves the fresh
// entity, "anger_end_time" 0 with it, and loads that back: load_over). One that /summon makes with no tag was
// loaded from one all the same (SummonCommand.createEntity: loadEntityRecursive of {id}), and a tag without the key
// reads as -1 (readPersistentAngerSaveData): this - and so is one whose chunk had nothing to say of it (read_entity). A type
// that is no neutral one is not changed.
void Game::loaded_without_tag(u32 slot) {
    const u32 row = ents_.by_slot(slot);
    if (row != kNone && UNLIKELY(ents_.type[row] == entity_type::kZombieVillager)) draw_trade(row);
    // AbstractMinecart: "this.firstTick = input.getBooleanOr("HasTicked", false)".
    if (row != kNone && UNLIKELY(entity::is_cart(ents_.type[row]))) movers_[slot].body.first_tick = false;
    // Mob: "setCanPickUpLoot(input.getBooleanOr("CanPickUpLoot", false)); persistenceRequired =
    // input.getBooleanOr("PersistenceRequired", false)", whatever its constructor said (of the first a villager's and a
    // dolphin's, of the second an elder guardian's and a copper golem's).
    constexpr u16 kSaid = cold::kPickUpLoot | cold::kPersistent;
    if (const entity::Cold* c = row == kNone ? nullptr : ents_.cold(row); c && (c->bits & kSaid))
        ents_.make_cold(row).bits &= static_cast<u16>(~kSaid);
    // TamableAnimal.readAdditionalSaveData, of a tag that says nothing: "setTame(false, true)".
    if (row != kNone && UNLIKELY(entity::is_tamable(ents_.type[row]))) tame_loaded(row);
    ai::Mind* m = mind_of(slot);
    if (row == kNone || !m) return;
    if (neutral_of(*m)) anger_loaded(row, *m, MonsterTag{});
    if (const auto fn = hooks_of(m->type).loaded; UNLIKELY(fn != nullptr)) fn(*this, row, *m, nbt::Tag{});
}

}  // namespace server
