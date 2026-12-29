// SPDX-License-Identifier: GPL-3.0-or-later
// A frostbite: the zombie of the ice caves, and what a zombie becomes in powder snow (docs/conventions/mob-ai.md, "A class's
// hooks"). One in four comes with a ball of ice in its hand, which it throws again and again and never has less of; nearer it
// hits, and who is hit is freezing for three seconds. Ports of (26.4):
//   RangedZombie                                     shouldDoRangedAttack, performRangedAttack
//   RangedZombie$RangedZombieRangedAttackGoal        a RangedAttackGoal of one that does better from afar
//   RangedZombie$RangedZombieMeleeAttackGoal         a ZombieAttackGoal, a blow in thirty ticks (its row's: Goals::melee_*)
//   Frostbite                                        doHurtTarget, populateDefaultEquipmentSlots, getPreferredWeaponType,
//                                                    performRangedAttack, getRangedAttackIntervalMin, getRangedAttackIntervalMax
// That powder snow does not hold it is its body's (gen_physics.FREE_IN_SNOW), what the ball does
// server/entities/projectiles.cpp's, how one comes of a zombie and drowns to one server/mobs/mob_monsters.cpp's; where one comes
// by itself is of the rule that it shares with a stray (server/mobs/spawn_rules.cpp).
#include <cmath>

#include "item/ammo.hpp"
#include "server/mobs/class_hooks.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using item::ItemStack;
namespace entity_type = proto::gen::entity_type;
namespace eq = item::equip;
namespace it = proto::gen::item;
namespace snd = proto::gen::sound;

namespace {

constexpr u32 kNone = entity::kNone;
constexpr i32 kFreezingTicks = 60;                            // FREEZING_TICKS_ON_MELEE
constexpr float kFar = 16.0f;                                 // MAX_RANGED_ATTACK_DISTANCE
constexpr double kMeleeModeSqr = 9.0, kRangedModeSqr = 25.0;  // MELEE_MODE_DISTANCE_SQR, RANGED_MODE_DISTANCE_SQR

}  // namespace

struct Frostbite;
template <>
struct ClassCode<Frostbite> {
    using T = Game::MobTick;
    using Row = mobs::GoalRow;

    static bool holds_ice(const Game& g, u32 row) {  // "getMainHandItem().is(getRangedWeaponType())"
        const ItemStack& main = g.equipment(row, eq::kMainhand);
        return !main.empty() && main.item() == it::kIceBall;
    }

    // ---- what it holds

    // populateDefaultEquipmentSlots: "if ((double) random.nextFloat() > 0.75) setItemSlot(MAINHAND, ICE_BALL)". Nothing of
    // Zombie's, nor of Mob's.
    static bool equip(Game& g, u32 slot, float) {
        if (static_cast<double>(g.random_float()) > 0.75)
            g.set_mob_item(g.ents_.by_slot(slot), eq::kMainhand, ItemStack(it::kIceBall, 1));
        return g.ents_.by_slot(slot) != kNone;
    }
    static std::optional<gen::tag::Item> preferred_weapon(const Game&, u32) { return mobs::frostbite::kPreferredWeapons; }

    // ---- how it fights

    // doHurtTarget: "if (result && target instanceof LivingEntity) livingEntity.addEffect(new MobEffectInstance(FREEZING, 60),
    // this)", behind Zombie's.
    static bool attack(T& t, u32 target) {
        Game& g = t.g;
        const entity::Handle victim = g.ents_.handle(target);
        if (!g.hurt_target(t, target)) return false;
        if (t.row == kNone) return true;
        if ((target = g.ents_.resolve(victim)) != kNone && g.living(target))
            g.add_effect(target, entity::Effect{kFreezingTicks, static_cast<u8>(gen::effect::kFreezing), 0}, t.slot);
        return true;
    }

    // RangedZombie.performRangedAttack(target, power): the ball in its hand, or one of its own if there is none by now, made at
    // its eyes - which it goes on holding -, thrown at a third of the way up its target, and higher by what falls on the way
    // (getTrajectoryCorrectionFactor: "getGravity() * 4.0"), off by more the easier the game is. Then it is heard, and
    // Frostbite's: its arm swings.
    static void ranged(T& t, u32 target, float) {
        Game& g = t.g;
        if (UNLIKELY(g.ents_.full())) return;
        const ItemStack stack = holds_ice(g, t.row) ? g.equipment(t.row, eq::kMainhand) : ItemStack(it::kIceBall, 1);
        // ThrowableProjectile(type, owner, level): "owner.getX(), owner.getEyeY() - 0.1f, owner.getZ()"
        const double at[3] = {t.self.x, t.self.eye_y() - 0.10000000149011612, t.self.z};
        const double xd = g.ents_.x[target] - t.self.x, zd = g.ents_.z[target] - t.self.z;
        const double yd =
            g.ents_.y[target] + static_cast<double>(g.size_of(target).height) * 0.3333333333333333 - at[1];  // getY(1/3)
        const double falls = 0.03 * 4.0;
        const double towards[3] = {xd, yd + std::sqrt(xd * xd + zd * zd) * falls, zd};
        // rangedAttackUncertainty: RangedAttackMob's, "14 - difficulty.getId() * 4". (Its own, setRangedAttackUncertainty's, is
        // set by nobody.)
        const float off = static_cast<float>(14 - static_cast<i32>(g.difficulty_) * 4);
        const u32 shot = g.shoot_towards(entity_type::kIceBall, at, towards, stack.with_count(1), 1.6f, off, t.row);
        g.spawned_of(shot, stack);
        if ((t.row = g.ents_.by_slot(t.slot)) == kNone) return;
        const float pitch = 0.4f / (g.random_float() * 0.4f + 0.8f);
        g.mob_play_sound(t.row, snd::kEntityFrostbiteThrow, 1.0f, pitch);
        g.mob_swing(t.row);
    }

    // shouldDoRangedAttack: with a ball in its hand, of one who is within sixteen blocks: further off than five - than three,
    // while it does already -, and nearer where it cannot hit them and there is no way that leads to them. (The way it is on, or
    // where it is on none one that is looked for: which is what its navigation goes by from then on when a block of it changes.
    // Its own navigation, "this.navigation": one that sits on a chicken steers that by the chicken's, and has no way of its own.)
    static bool should_shoot(T& t) {
        Game& g = t.g;
        if (!holds_ice(g, t.row)) return false;
        const u32 target = g.target_of(t.row, t.mind);
        if (target == kNone) return false;
        const double dx = g.ents_.x[target] - t.self.x, dy = g.ents_.y[target] - t.self.y, dz = g.ents_.z[target] - t.self.z;
        const double far = dx * dx + dy * dy + dz * dz;
        if (!(far <= static_cast<double>(kFar * kFar))) return false;
        if (!(far < (own<RangedZombieOwn>(t.mind, mobs::kClassRangedZombie).is_ranged ? kMeleeModeSqr : kRangedModeSqr)))
            return true;
        if (g.within_melee_range(t, target)) return false;
        const BlockPos stands{floor_int(g.ents_.x[target]), floor_int(g.ents_.y[target]), floor_int(g.ents_.z[target])};
        const ai::Nav& nav = t.mind.nav;
        ai::Path* const found = nav.path ? nullptr : ai::nav_create_path(t.mind, t.self, t.env, stands, 0);
        const ai::Path* const path = nav.path ? nav.path : found;
        // "path != null && path.getTarget().equals(target.blockPosition()) && !path.canReach()"
        const bool no_way =
            path && path->target.x == stands.x && path->target.y == stands.y && path->target.z == stands.z && !path->reached;
        if (found && found != nav.path) t.env.pool.drop(found);
        return no_way;
    }

    // ---- RangedZombieRangedAttackGoal, which charges nothing (chargeWeapon: false)

    static bool far_can_use(T& t, const Row& row, void* state) { return Goals::ranged_can_use(t, row, state) && should_shoot(t); }
    // "super.canContinueToUse() && zombie.shouldDoRangedAttack()", where super's is "canUse() || ...": whoever is its target
    // still is asked for by the second as by the first.
    static bool far_can_continue(T& t, const Row& row, void* state) { return far_can_use(t, row, state); }
    static void far_start(T& t, const Row&, void*) {
        t.g.set_aggressive(t.row, true);
        own<RangedZombieOwn>(t.mind, mobs::kClassRangedZombie).is_ranged = true;
    }
    static void far_stop(T& t, const Row& row, void* state) {
        Goals::ranged_stop(t, row, state);
        t.g.set_aggressive(t.row, false);
        own<RangedZombieOwn>(t.mind, mobs::kClassRangedZombie).is_ranged = false;
    }
    // getRangedAttackIntervalMin, getRangedAttackIntervalMax: "(int) (20.0f * x)", by the difficulty as it is now
    static void far_tick(T& t, const Row& row, void* state) {
        const Difficulty d = t.g.difficulty_;
        const i32 least = d == Difficulty::kEasy ? 60 : d == Difficulty::kHard ? 15 : 20;
        const i32 most = d == Difficulty::kEasy ? 60 : d == Difficulty::kHard ? 30 : 40;
        Goals::ranged_tick_by(t, row, state, least, most, false);
    }
};
using Frostbites = ClassCode<Frostbite>;

constinit const ClassHooks kHooksFrostbite = {
    .attack = Frostbites::attack,
    .ranged = Frostbites::ranged,
    .equip = Frostbites::equip,
    .preferred_weapon = Frostbites::preferred_weapon,
};

constinit const GoalOps kGoalOpsRangedZombieRangedAttack = {.can_use = Frostbites::far_can_use,
                                                            .can_continue = Frostbites::far_can_continue,
                                                            .start = Frostbites::far_start,
                                                            .stop = Frostbites::far_stop,
                                                            .tick = Frostbites::far_tick,
                                                            .state_size = sizeof(RangedState)};
constinit const GoalOps kGoalOpsRangedZombieMeleeAttack = {.can_use = Goals::melee_can_use,
                                                           .can_continue = Goals::melee_can_continue,
                                                           .start = Goals::melee_start,
                                                           .stop = Goals::melee_stop,
                                                           .tick = Goals::melee_tick,
                                                           .state_size = sizeof(MeleeState)};

}  // namespace server
