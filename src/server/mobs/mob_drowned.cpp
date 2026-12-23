// SPDX-License-Identifier: GPL-3.0-or-later
// A drowned: a zombie that has died in the water, and lives there (docs/conventions/mob-ai.md, "A class's hooks"). By day it is
// in the water, or goes there, and is after nobody who is not in it; by night it comes up from the ground and ashore. One in
// sixteen has a trident and throws it. Ports of (26.3):
//   Drowned                       addBehaviourGoals, okTarget, wantsToSwim, getAmbientSound, populateDefaultEquipmentSlots,
//                                 finalizeSpawn, performRangedAttack, closeToNextPos, wantsToPickUp, canReplaceCurrentItem,
//                                 getPreferredWeaponType, setSearchingForLand
//   Drowned$DrownedMoveControl    how it swims: slowly up to its speed, mostly by how far up or down it wants to go
//   Drowned$DrownedGoToWaterGoal, DrownedGoToBeachGoal, DrownedSwimUpGoal, DrownedAttackGoal, DrownedTridentAttackGoal
// How the water carries it, and that it is seen to swim, is its body's: Kind::water_travel, Body::wants_to_swim
// (docs/conventions/physics.md, "What swims"). What every zombie does is where every zombie's is (server/mobs/mob_monsters.cpp,
// equipment.cpp, reinforcements.cpp, goals_blocks.cpp), and how a zombie becomes a drowned as well; where one comes by itself
// is server/mobs/spawn_rules.cpp's, and the nautilus it comes riding on server/mobs/jockeys.cpp's.
#include <cmath>

#include "ai/control.hpp"
#include "base/among.hpp"
#include "item/ammo.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/mobs/drowned.hpp"
#include "server/mobs/pickup.hpp"
#include "world/block.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace cold = entity::cold;
namespace entity_type = proto::gen::entity_type;
namespace eq = item::equip;
namespace gp = proto::gen::physics;
namespace it = proto::gen::item;
namespace snd = proto::gen::sound;

namespace {

constexpr u32 kNone = entity::kNone;

struct GoToWaterState {
    double wanted[3];  // wantedX, wantedY, wantedZ
};
struct SwimUpState {
    bool stuck;
};

// What the top of is whole, of whoever asks or of some (BlockState.entityCanStandOn): what a shore may be made of.
bool may_be_stood_on(world::BlockState s) {
    const auto& m = gp::kMaterials[gp::kState[s] >> gp::kMaterialShift];
    return world::collision_face_full(s, world::kUp) || (m.flags & gp::kAskedShape) || m.inside == gp::kInsidePowderSnow;
}

// "setDeltaMovement(getDeltaMovement().add(x, y, z))": which takes no vector that is not finite.
void add_to(double vel[3], double x, double y, double z) {
    const double v[3] = {vel[0] + x, vel[1] + y, vel[2] + z};
    if (LIKELY(std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]))) vel[0] = v[0], vel[1] = v[1], vel[2] = v[2];
}

}  // namespace

namespace drowned {

void swim(ai::Mind& m, ai::Self& self, double vel[3], bool rises, bool path_done) {
    if (rises) add_to(vel, 0.0, 0.002, 0.0);
    if (m.move_op != ai::kMoveTo || path_done) return ai::set_speed(m, 0.0f);
    const double xd = m.wanted[0] - self.x, zd = m.wanted[2] - self.z;
    double yd = m.wanted[1] - self.y;
    yd /= std::sqrt(xd * xd + yd * yd + zd * zd);  // (of its height alone; right where it wants to be that is no number)
    ai::turn_to(m, self, xd, zd);
    ai::ease_speed(m, self);
    const double speed = static_cast<double>(m.steer.speed);
    add_to(vel, speed * xd * 0.005, speed * yd * 0.1, speed * zd * 0.005);
}

void sink(const ai::Self& self, double vel[3]) {
    if (!self.on_ground) add_to(vel, 0.0, -0.008, 0.0);
}

}  // namespace drowned

template <>
struct ClassCode<struct Drowned> {
    using T = Game::MobTick;
    using Row = mobs::GoalRow;

    static bool in_water(const Game& g, u32 row) {  // Entity.isInWater
        const u32 slot = g.ents_.slot[row];
        return slot < g.movers_.size() && g.movers_[slot].body.in_water;
    }
    // "if (target != null) return !level().isBrightOutside() || target.isInWater(); return false"
    static bool ok_target(const Game& g, u32 target) { return target != kNone && (!g.bright_outside() || in_water(g, target)); }
    static bool holds_trident(const Game& g, u32 row) {  // "getMainHandItem().is(Items.TRIDENT)"
        const ItemStack& held = g.equipment(row, eq::kMainhand);
        return !held.empty() && held.item() == it::kTrident;
    }

    // "if (searchingForLand) return true; LivingEntity target = getTarget(); return target != null && target.isInWater()"
    static bool wants_to_swim(const Game& g, u32 row, const ai::Mind& m) {
        if (own<DrownedOwn>(m, mobs::kClassDrowned).searching_for_land) return true;
        const u32 target = g.target_of(row, m);
        return target != kNone && in_water(g, target);
    }

    // DrownedMoveControl.tick
    static void move_control(T& t) {
        Game& g = t.g;
        ai::Mind& m = t.mind;
        const bool wants = wants_to_swim(g, t.row, m);
        // (One that rests has no base tick, and it is the next one's that has it swim, or no longer, to who sees it:
        // updateSwimming.)
        if (UNLIKELY(wants != g.movers_[t.slot].body.wants_to_swim)) g.wake(t.slot);
        double vel[3] = {g.ents_.vx[t.row], g.ents_.vy[t.row], g.ents_.vz[t.row]};
        if (wants && t.self.in_water) {
            const u32 target = g.target_of(t.row, m);
            const bool rises =
                (target != kNone && g.ents_.y[target] > t.self.y) || own<DrownedOwn>(m, mobs::kClassDrowned).searching_for_land;
            drowned::swim(m, t.self, vel, rises, t.way().nav.done());
        } else {
            drowned::sink(t.self, vel);
            ai::move_control(m, t.self, g.world_);
        }
        g.ents_.vx[t.row] = vel[0], g.ents_.vy[t.row] = vel[1], g.ents_.vz[t.row] = vel[2];
    }

    static u32 ambient(Game& g, u32 row, const ai::Mind&, u32 sound) {
        return in_water(g, row) ? u32{snd::kEntityDrownedAmbientWater} : sound;
    }

    // ---- what it holds

    // "if ((double) random.nextFloat() > 0.9)": a trident or a fishing rod, by "random.nextInt(16)" - below ten, or not. Nothing
    // of Zombie's, nor of Mob's.
    static bool equip(Game& g, u32 slot, float) {
        if (!(static_cast<double>(g.random_float()) > 0.9)) return true;
        g.set_mob_item(g.ents_.by_slot(slot), eq::kMainhand,
                       ItemStack(g.random_int(16) < 10 ? it::kTrident : it::kFishingRod, 1));
        return g.ents_.by_slot(slot) != kNone;
    }

    // finalizeSpawn, behind Zombie's: "if (getItemBySlot(OFFHAND).isEmpty() && random.nextFloat() < 0.03f)" a nautilus shell in
    // its other hand, which it is sure to leave (setGuaranteedDrop); then whether it comes riding.
    static void finalize(Game& g, u32 slot, SpawnGroup& group, SpawnReason reason) {
        g.finalize_shared(slot, group, reason);
        u32 row = g.ents_.by_slot(slot);
        if (row == kNone) return;
        if (g.equipment(row, eq::kOffhand).empty() && g.random_float() < 0.03f) {
            g.set_mob_item(row, eq::kOffhand, ItemStack(it::kNautilusShell, 1));
            if ((row = g.ents_.by_slot(slot)) == kNone) return;
            g.ents_.make_cold(row).drop_chance[eq::kOffhand] = pickup::kGuaranteedDrop;
        }
        g.come_on_nautilus(slot, reason);
    }

    // "itemStack.is(ItemTags.SPEARS) ? false : super.wantsToPickUp(level, itemStack)"
    static Answer wants(const Game&, u32, const ItemStack& stack) {
        return base::among(mobs::kSpears, stack.item()) ? Answer::kNo : Answer::kSuper;
    }
    // canReplaceCurrentItem: "currentItemStack.is(Items.NAUTILUS_SHELL) ? false : super..."
    static Answer replaces(const Game&, u32, const ItemStack&, const ItemStack& current, u32) {
        return !current.empty() && current.item() == it::kNautilusShell ? Answer::kNo : Answer::kSuper;
    }
    static std::span<const unsigned short> preferred_weapon(const Game&, u32) { return mobs::drowned::kPreferredWeapons; }

    // performRangedAttack(target, power): the trident in its hand, or a plain one if that is none by now, made at its eyes -
    // which it goes on holding, and which nobody takes up (pickup: DISALLOWED, for its owner is no player) -, thrown at a third
    // of the way up its target and a fifth of the distance higher, off by more the easier the game is.
    static void ranged(T& t, u32 target, float) {
        Game& g = t.g;
        if (UNLIKELY(g.ents_.full())) return;
        const ItemStack stack = holds_trident(g, t.row) ? g.equipment(t.row, eq::kMainhand) : ItemStack(it::kTrident, 1);
        // AbstractArrow(type, owner, level, ...): "owner.getX(), owner.getEyeY() - 0.1f, owner.getZ()"
        const double at[3] = {t.self.x, t.self.eye_y() - 0.10000000149011612, t.self.z};
        const double xd = g.ents_.x[target] - t.self.x, zd = g.ents_.z[target] - t.self.z;
        const double yd =
            g.ents_.y[target] + static_cast<double>(g.size_of(target).height) * 0.3333333333333333 - at[1];  // getY(1/3)
        const double towards[3] = {xd, yd + std::sqrt(xd * xd + zd * zd) * 0.20000000298023224, zd};
        // RangedAttackMob.rangedAttackUncertainty: "14 - difficulty.getId() * 4". (Its own, setRangedAttackUncertainty's, is
        // set by nobody.)
        const float off = static_cast<float>(14 - static_cast<i32>(g.difficulty_) * 4);
        const u32 shot = g.shoot_towards(entity_type::kTrident, at, towards, stack, 1.6f, off, t.row);
        const u32 made = g.ents_.by_slot(shot);
        g.name_after_stack(made, stack);
        g.ents_.set_trident(made, g.ents_.trident_loyalty(made), item::shines(stack));
        // AbstractArrow's constructor: "if (pickupItemStack.remove(INTANGIBLE_PROJECTILE) != null) pickup = CREATIVE_ONLY" - off
        // the stack in its hand, behind the copy that the trident keeps: of the first it throws alone.
        if (UNLIKELY(item::intangible(stack))) {
            g.shots_[shot].pickup = Game::kPickupCreativeOnly;
            g.set_mob_item(t.row, eq::kMainhand, item::without_intangible(stack));
        }
        g.spawned_of(shot, stack);
        if ((t.row = g.ents_.by_slot(t.slot)) == kNone) return;
        // "playSound(SoundEvents.DROWNED_SHOOT, 1.0f, 1.0f / (getRandom().nextFloat() * 0.4f + 0.8f))"
        const float pitch = 1.0f / (g.random_float() * 0.4f + 0.8f);
        const entity::Cold* const c = g.ents_.cold(t.row);
        if (!(c && (c->bits & cold::kSilent)))
            g.play_sound(snd::kEntityDrownedShoot, gp::kEntity[entity_type::kDrowned].sound_source, t.self.x, t.self.y, t.self.z,
                         1.0f, pitch);
    }

    // ---- DrownedGoToWaterGoal

    // "level.isBrightOutside() && !mob.isInWater()", and one of ten places about it that is water (getWaterPos: Blocks.WATER, of
    // any depth - and nothing that only holds some).
    static bool to_water_can_use(T& t, const Row&, void* state) {
        if (!t.g.bright_outside() || t.self.in_water) return false;
        const BlockPos at{floor_int(t.self.x), floor_int(t.self.y), floor_int(t.self.z)};
        for (u32 i = 0; i < 10; ++i) {
            const i32 x = at.x + static_cast<i32>(t.next_int(20)) - 10;
            const i32 y = at.y + 2 - static_cast<i32>(t.next_int(8));
            const i32 z = at.z + static_cast<i32>(t.next_int(20)) - 10;
            if (world::block_of(t.g.world_.block(x, y, z)) != world::block_of(static_cast<world::BlockState>(gen::block::kWater)))
                continue;
            double* const wanted = static_cast<GoToWaterState*>(state)->wanted;
            wanted[0] = x + 0.5, wanted[1] = static_cast<double>(y), wanted[2] = z + 0.5;  // Vec3.atBottomCenterOf
            return true;
        }
        return false;
    }
    static bool to_water_can_continue(T& t, const Row&, void*) { return !t.way().nav.done(); }
    static void to_water_start(T& t, const Row& row, void* state) {
        const double* const wanted = static_cast<const GoToWaterState*>(state)->wanted;
        ai::nav_move_to(t.way(), t.goer(), t.env, wanted[0], wanted[1], wanted[2], 1, row.speed);
    }

    // ---- DrownedGoToBeachGoal: "super(drowned, speedModifier, 8, 2)"

    // isValidTarget, behind may_be_stood_on: two blocks of air over it - "level.isEmptyBlock(above) && level.isEmptyBlock(
    // above.above())" - and "level.getBlockState(pos).entityCanStandOn(level, pos, drowned)": of the two blocks that ask who it
    // is, each is whole to who is above it - powder snow only to who walks on that, in boots of leather.
    static bool can_land(T& t, BlockPos pos) {
        if (!Goals::open_above(t, pos)) return false;
        const auto& m = gp::kMaterials[gp::kState[t.g.world_.block(pos.x, pos.y, pos.z)] >> gp::kMaterialShift];
        const bool snow = UNLIKELY(m.inside == gp::kInsidePowderSnow);
        if (LIKELY(!snow && !(m.flags & gp::kAskedShape))) return true;
        const bool above = t.self.y > static_cast<double>(pos.y) + 1.0 - 9.999999747378752e-6;  // EntityCollisionContext.isAbove
        return above && (!snow || t.self.who.snow == world::Who::kSnowAbove);
    }
    static constexpr BlockGoal kBeach{may_be_stood_on, can_land, 8};

    // "super.canUse() && !level.isBrightOutside() && drowned.isInWater() && drowned.getY() >= (double) (level.getSeaLevel() -
    // 3)". (super's look for a block is left out where the rest says no: nobody sees what it would have found.)
    static bool to_beach_can_use(T& t, const Row& row, void* state) {
        MoveToBlockState& s = *static_cast<MoveToBlockState*>(state);
        if (s.next_start > 0) {
            --s.next_start;
            return false;
        }
        s.next_start = Goals::next_start_tick(t);
        return !t.g.bright_outside() && t.self.in_water && t.self.y >= static_cast<double>(t.g.sea_level_ - 3) &&
               Goals::find_nearest_block(t, row.n, s, kBeach);
    }
    static bool to_beach_can_continue(T& t, const Row&, void* state) {
        return Goals::move_to_block_can_continue(t, *static_cast<const MoveToBlockState*>(state), kBeach);
    }
    static void to_beach_start(T& t, const Row& row, void* state) {
        own<DrownedOwn>(t.mind, mobs::kClassDrowned).searching_for_land = false;
        Goals::move_to_block_start(t, row.speed, *static_cast<MoveToBlockState*>(state));
    }
    static void to_beach_tick(T& t, const Row& row, void* state) {
        Goals::move_to_block_tick(t, row.speed, *static_cast<MoveToBlockState*>(state), kBeach);
    }

    // ---- DrownedSwimUpGoal

    static bool swim_up_can_use(T& t, const Row&, void*) {
        return !t.g.bright_outside() && t.self.in_water && t.self.y < static_cast<double>(t.g.sea_level_ - 2);
    }
    static bool swim_up_can_continue(T& t, const Row& row, void* state) {
        return swim_up_can_use(t, row, state) && !static_cast<const SwimUpState*>(state)->stuck;
    }
    static void swim_up_start(T& t, const Row&, void* state) {
        own<DrownedOwn>(t.mind, mobs::kClassDrowned).searching_for_land = true;
        static_cast<SwimUpState*>(state)->stuck = false;
    }
    static void swim_up_stop(T& t, const Row&, void*) { own<DrownedOwn>(t.mind, mobs::kClassDrowned).searching_for_land = false; }
    // closeToNextPos: within two blocks of where its path leads - of the corner of that block.
    static bool close_to_next(T& t) {
        const ai::Path* const path = t.way().nav.path;
        if (path == nullptr) return false;
        const double dx = t.self.x - path->target.x, dy = t.self.y - path->target.y, dz = t.self.z - path->target.z;
        return dx * dx + dy * dy + dz * dz < 4.0;
    }
    // Under the water's top block it swims from place to place, each drawn towards the top over it; where there is none it gives
    // up.
    static void swim_up_tick(T& t, const Row& row, void* state) {
        const double top = static_cast<double>(t.g.sea_level_ - 1);
        if (!(t.self.y < top) || !(t.way().nav.done() || close_to_next(t))) return;
        const double up[3] = {t.self.x, top, t.self.z};
        double to[3];
        if (!ai::default_random_pos_towards(Goals::pos_ask(t), 4, 8, up, 1.5707963705062866, to)) {
            static_cast<SwimUpState*>(state)->stuck = true;
            return;
        }
        ai::nav_move_to(t.way(), t.goer(), t.env, to[0], to[1], to[2], 1, row.speed);
    }

    // ---- DrownedAttackGoal: a ZombieAttackGoal, "&& drowned.okTarget(drowned.getTarget())"

    // "super.canUse() && ...": the way to whom it may not go for is looked for all the same, once in twenty ticks, and is where
    // its navigation goes from then on when a block of its path changes (PathNavigation.createPath: "targetPos =
    // path.getTarget()").
    static bool attack_can_use(T& t, const Row& row, void* state) {
        if (!Goals::melee_can_use(t, row, state)) return false;
        if (LIKELY(ok_target(t.g, t.g.target_of(t.row, t.mind)))) return true;
        Goals::melee_let_go(t, state);
        return false;
    }
    static bool attack_can_continue(T& t, const Row& row, void* state) {
        return Goals::melee_can_continue(t, row, state) && ok_target(t.g, t.g.target_of(t.row, t.mind));
    }
    // ZombieAttackGoal.tick: its arms are up from its fifth tick on while its next blow is less than half its interval away.
    static void attack_tick(T& t, const Row& row, void* state) {
        Goals::melee_tick(t, row, state);
        if (t.row == kNone) return;
        MeleeState& s = *static_cast<MeleeState*>(state);
        ++s.raise_arm_ticks;
        t.g.set_aggressive(t.row, s.raise_arm_ticks >= 5 && s.until_attack < 20 / 2);
    }

    // ---- DrownedTridentAttackGoal: a RangedAttackGoal, "&& drowned.getMainHandItem().is(Items.TRIDENT)"

    static bool trident_can_use(T& t, const Row& row, void* state) {
        return Goals::ranged_can_use(t, row, state) && holds_trident(t.g, t.row);
    }
    // "canUse() || target.isAlive() && !mob.getNavigation().isDone()", where canUse is its own.
    static bool trident_can_continue(T& t, const Row& row, void* state) {
        if (Goals::ranged_can_use(t, row, state)) return holds_trident(t.g, t.row) || !t.way().nav.done();
        return Goals::ranged_can_continue(t, row, state);
    }
    static void trident_start(T& t, const Row&, void*) {
        t.g.set_aggressive(t.row, true);
        t.g.mob_start_using(t.row, t.mind, 0);
    }
    static void trident_stop(T& t, const Row& row, void* state) {
        Goals::ranged_stop(t, row, state);
        t.g.mob_stop_using(t.row, t.mind);
        t.g.set_aggressive(t.row, false);
    }
};
using Drowneds = ClassCode<struct Drowned>;

constinit const ClassHooks kHooksDrowned = {
    .move_control = Drowneds::move_control,
    .wants_to_swim = Drowneds::wants_to_swim,
    .ambient = Drowneds::ambient,
    .ranged = Drowneds::ranged,
    .finalize = Drowneds::finalize,
    .equip = Drowneds::equip,
    .replaces = Drowneds::replaces,
    .wants = Drowneds::wants,
    .preferred_weapon = Drowneds::preferred_weapon,
};

// "okTarget(target)", of NearestAttackableTargetGoal<Player>.
bool kSelectFnDrownedOkTarget(const Game::MobTick& t, u32 who) { return Drowneds::ok_target(t.g, who); }

constinit const GoalOps kGoalOpsDrownedGoToWater = {.can_use = Drowneds::to_water_can_use,
                                                    .can_continue = Drowneds::to_water_can_continue,
                                                    .start = Drowneds::to_water_start,
                                                    .state_size = sizeof(GoToWaterState)};
constinit const GoalOps kGoalOpsDrownedGoToBeach = {.can_use = Drowneds::to_beach_can_use,
                                                    .can_continue = Drowneds::to_beach_can_continue,
                                                    .start = Drowneds::to_beach_start,
                                                    .tick = Drowneds::to_beach_tick,
                                                    .state_size = sizeof(MoveToBlockState)};
constinit const GoalOps kGoalOpsDrownedSwimUp = {.can_use = Drowneds::swim_up_can_use,
                                                 .can_continue = Drowneds::swim_up_can_continue,
                                                 .start = Drowneds::swim_up_start,
                                                 .stop = Drowneds::swim_up_stop,
                                                 .tick = Drowneds::swim_up_tick,
                                                 .state_size = sizeof(SwimUpState)};
constinit const GoalOps kGoalOpsDrownedAttack = {.can_use = Drowneds::attack_can_use,
                                                 .can_continue = Drowneds::attack_can_continue,
                                                 .start = Goals::melee_start,
                                                 .stop = Goals::melee_stop,
                                                 .tick = Drowneds::attack_tick,
                                                 .state_size = sizeof(MeleeState)};
constinit const GoalOps kGoalOpsDrownedTridentAttack = {.can_use = Drowneds::trident_can_use,
                                                        .can_continue = Drowneds::trident_can_continue,
                                                        .start = Drowneds::trident_start,
                                                        .stop = Drowneds::trident_stop,
                                                        .tick = Goals::ranged_tick,
                                                        .state_size = sizeof(RangedState)};

}  // namespace server
