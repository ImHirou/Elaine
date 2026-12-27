// SPDX-License-Identifier: GPL-3.0-or-later
// The nautilus and the zombie nautilus (net.minecraft.world.entity.animal.nautilus, 26.3): they swim about, follow who holds a
// fish, and charge at whoever hurt them - and, wild, now and then at a pufferfish. One that a pufferfish tamed keeps to a home,
// is ridden by its saddle, wears an armour, dashes, and lets its rider breathe. What is their classes' own, behind their hooks
// (docs/conventions/mob-ai.md, "A class's hooks"), each function named for the method it follows:
//   AbstractNautilus   mobInteract, tryToTame, usePlayerItem, doPlayerRide, checkRestriction, tickRidden, tick (applyEffects, its
//                      dash), canJump, handleStartJump, setDashing, hurtServer, finalizeSpawn, canUseSlot,
//                      canDispenserEquipIntoSlot, getEquipSound, openCustomInventoryScreen, requiresCustomPersistence,
//                      isAggravated
//   Nautilus, ZombieNautilus   what is heard of them, canBeLeashed, updateActivity; the variant of the second (finalizeSpawn)
//   NautilusAi         initMemories, findNearestValidAttackTarget, setAngerTarget, ATTACK_TARGET_CONDITIONS
//   ChargeAttack       the behaviour of both
// Their brains are rows (tools/mcgen/mobs/nautiluses.py), and the rest of their behaviours every animal's.
//
// Elsewhere: how they swim, and that a nautilus gasps on land (gen::physics, gen::damage::kGillsNautilus: Game::gasp); who gets
// on, sits where, steers and gets off (gen::riding, server/riding.cpp); the screen (Menu::Kind::kMount,
// server/mobs/mob_horse.cpp); that `interact` has one stay (server/mobs/interact.cpp); whose it is and its young one's
// (server/mobs/tame.cpp); that the sun burns the zombie, but for what lies on its body (Game::burn_undead); its variant, shown
// and kept (entity/variants.hpp).
//
// What is NOT here:
//   * what moves one that a player steers, for that is the player's client's: getRiddenInput, getRiddenSpeed, onPlayerJump,
//     executeRidersJump, getJumpCooldown; and the bubbles behind it (spawnBubbles), a client's too.
#include <algorithm>
#include <cmath>

#include "entity/variant_choice.hpp"
#include "server/mobs/class_hooks.hpp"

#include "item/combat.hpp"
#include "phys/mth.hpp"
#include "server/mobs/jockeys.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_EFFECTS_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace attr = entity::attr;
namespace dmg = proto::gen::damage;
namespace ed = proto::gen::entity_data;
namespace entity_type = proto::gen::entity_type;
namespace eq = item::equip;
namespace fx = proto::gen::effect;
namespace snd = proto::gen::sound;

namespace {

constexpr u32 kNone = entity::kNone;

// NautilusAi.TIME_BETWEEN_NON_PLAYER_ATTACKS ("UniformInt.of(2400, 3600)"), ANGER_DURATION
constexpr i32 kPeaceLeast = 2400, kPeaceMost = 3600;
constexpr i64 kAngerTicks = 400;
// AbstractNautilus.EFFECT_DURATION, EFFECT_REFRESH_RATE
constexpr i32 kBreathTicks = 60;
constexpr u64 kBreathEvery = 40;
// ...SMALL_RESTRICTION_RADIUS, LARGE_RESTRICTION_RADIUS, RESTRICTION_RADIUS_BUFFER
constexpr i32 kSmallHome = 16, kLargeHome = 32, kHomeBuffer = 8;

struct ChargeState {     // ChargeAttack
    double velocity[3];  // chargeVelocityVector
    double from[3];      // startPosition
};

// What is heard of one: under water (isUnderWater), and out of it. (A young one dashes for nobody: getDashSound does not ask.)
struct WetOrDry {
    unsigned short under, out;
};
struct Voice {
    WetOrDry ambient, hurt, death, dash, ready;
    unsigned short eats;
};
constexpr Voice kGrown{
    {snd::kEntityNautilusAmbient, snd::kEntityNautilusAmbientLand},     {snd::kEntityNautilusHurt, snd::kEntityNautilusHurtLand},
    {snd::kEntityNautilusDeath, snd::kEntityNautilusDeathLand},         {snd::kEntityNautilusDash, snd::kEntityNautilusDashLand},
    {snd::kEntityNautilusDashReady, snd::kEntityNautilusDashReadyLand}, snd::kEntityNautilusEat};
constexpr Voice kYoung{{snd::kEntityBabyNautilusAmbient, snd::kEntityBabyNautilusAmbientLand},
                       {snd::kEntityBabyNautilusHurt, snd::kEntityBabyNautilusHurtLand},
                       {snd::kEntityBabyNautilusDeath, snd::kEntityBabyNautilusDeathLand},
                       kGrown.dash,
                       kGrown.ready,
                       snd::kEntityBabyNautilusEat};
constexpr Voice kZombie{{snd::kEntityZombieNautilusAmbient, snd::kEntityZombieNautilusAmbientLand},
                        {snd::kEntityZombieNautilusHurt, snd::kEntityZombieNautilusHurtLand},
                        {snd::kEntityZombieNautilusDeath, snd::kEntityZombieNautilusDeathLand},
                        {snd::kEntityZombieNautilusDash, snd::kEntityZombieNautilusDashLand},
                        {snd::kEntityZombieNautilusDashReady, snd::kEntityZombieNautilusDashReadyLand},
                        snd::kEntityZombieNautilusEat};

}  // namespace

struct AbstractNautilus;
template <>
struct ClassCode<AbstractNautilus> {
    using T = Game::MobTick;
    using Row = mobs::BehaviorRow;

    static NautilusOwn& own_of(ai::Mind& m) { return own<NautilusOwn>(m, mobs::kClassAbstractNautilus); }

    // ---- what is heard of it

    static const Voice& voice(const Game& g, u32 row) {
        if (g.ents_.type[row] == entity_type::kZombieNautilus) return kZombie;
        return Behaviors::is_baby(g, row) ? kYoung : kGrown;
    }
    static u32 heard(const Game& g, u32 row, const WetOrDry& what) {
        return phys::under_water(g.movers_[g.ents_.slot[row]].body) ? what.under : what.out;
    }
    static u32 ambient(Game& g, u32 row, const ai::Mind&, u32) { return heard(g, row, voice(g, row).ambient); }
    static u32 hurt_sound(const Game& g, u32 row, const entity::DamageSource&, bool death, u32) {
        const Voice& v = voice(g, row);
        return heard(g, row, death ? v.death : v.hurt);
    }
    static void eats(Game& g, u32 row) { g.make_sound(row, voice(g, row).eats); }  // playEatingSound

    // ---- a hand on it

    static bool of(std::span<const unsigned short> items, const ItemStack& stack) {
        return !stack.empty() && listed(items, stack.item());
    }

    // usePlayerItem: a fish in a bucket leaves the water it swam in.
    static bool use_item(Game& g, u32, u32 pi, u32 hand) {
        const Inventory& inv = g.players_[pi].menu.inv;
        if (!of(mobs::nautiluses::kBucketFood, hand == 0 ? inv.selected_item() : inv.items[inv::kOffhand])) return false;
        g.filled_result(pi, hand, ItemStack(gen::item::kWaterBucket, 1));
        return true;
    }

    // mobInteract, ahead of Animal's - which is asked of a young one, whatever is in the hand, and of what a tame one eats when
    // it is well: it falls in love.
    static bool interact(Game& g, u32 pi, u32 row, u32 hand, Game::Used& used) {
        if (Behaviors::is_baby(g, row)) return false;
        const u32 slot = g.ents_.slot[row];
        const bool tame = g.is_tame(row), crouches = g.players_[pi].shift;  // isSecondaryUseActive
        if (tame && crouches) {
            open_screen(g, row, pi);
            used = Game::Used::kSuccess;
            return true;
        }
        const Inventory& inv = g.players_[pi].menu.inv;
        const ItemStack held = hand == 0 ? inv.selected_item() : inv.items[inv::kOffhand];  // (a copy: the hand changes)
        // isFood: "isTame() || isBaby() ? itemStack.is(NAUTILUS_FOOD) : itemStack.is(NAUTILUS_TAMING_ITEMS)"
        const bool food = tame ? !held.empty() && is_food(mobs::kMobs[mobs::kMobOf[g.ents_.type[row]]], held.item())
                               : of(mobs::nautiluses::kTames, held);
        if (!held.empty()) {
            if (food && !tame) {
                g.use_up_food(row, pi, hand);
                try_to_tame(g, slot, pi);
                used = Game::Used::kSuccessServer;
                return true;
            }
            if (food && g.health(row) < g.max_health(row)) {
                g.feed_tame(row, pi, hand, 2.0f, 1.0f);
                used = Game::Used::kSuccess;
                return true;
            }
            // "itemStack.interactLivingEntity(player, this, hand)": its saddle, its armour
            if (used = g.equip_on_target(pi, row, hand); used != Game::Used::kPass) return true;
        }
        if (tame && !food) {  // doPlayerRide
            g.start_riding(pi, row);
            // "player.startRiding(this); if (!isVehicle()) clearHome()": whom it would not have. What is ridden keeps the home it
            // has.
            if (!g.is_vehicle(row)) g.clear_home(slot);
            used = Game::Used::kSuccess;
            return true;
        }
        // (Of a wild one that is all: the food of its type's table is a tame one's, and Animal's would have it fall in love.)
        used = Game::Used::kPass;
        return !tame;
    }

    // tryToTame: it stops where it is, if it is somebody's now - and is heard to eat either way.
    static void try_to_tame(Game& g, u32 slot, u32 pi) {
        if (g.try_to_tame(g.ents_.by_slot(slot), pi, 3))
            if (ai::Mind* const m = g.mind_of(slot)) ai::nav_stop(m->nav, g.path_pool_);
        if (const u32 row = g.ents_.by_slot(slot); row != kNone) eats(g, row);
    }

    // openCustomInventoryScreen: "if (... && (!isVehicle() || hasPassenger(player)) && isTame())
    // player.openNautilusInventory(..)"
    static void open_screen(Game& g, u32 row, u32 pi) {
        if ((!g.is_vehicle(row) || g.vehicle_of(pi) == row) && g.is_tame(row)) g.open_mount_screen(pi, row);
    }

    // ---- what it wears

    // canUseSlot: "slot != SADDLE && slot != BODY ? super.canUseSlot(slot) : isAlive() && !isBaby() && isTame()"
    static Answer can_use_slot(const Game& g, u32 row, u32 slot) {
        if (slot != eq::kSaddle && slot != eq::kBody) return Answer::kSuper;
        return answer(g.is_tame(row) && !g.dead_or_dying(row) && !Behaviors::is_baby(g, row));
    }
    // canDispenserEquipIntoSlot: "slot == BODY || slot == SADDLE || super.canDispenserEquipIntoSlot(slot)"
    static Answer dispenser_slot(const Game&, u32, u32 slot) {
        return slot == eq::kBody || slot == eq::kSaddle ? Answer::kYes : Answer::kSuper;
    }
    // getEquipSound, of a saddle; an armour's is what the stack says.
    static item::Sound equip_sound(const Game& g, u32 row, u32 slot, const item::Sound& sound) {
        if (slot != eq::kSaddle) return sound;
        return item::Sound::of(heard(g, row, {snd::kItemNautilusSaddleUnderwaterEquip, snd::kItemNautilusSaddleEquip}));
    }

    // ---- somebody on it

    // tickRidden: it turns half the way to where its rider looks, and looks half as far up or down (getRiddenRotation).
    static void ridden(Game& g, u32 row, u32 driver) {
        const float yaw = g.ents_.yaw[row], away = ai::wrap_degrees(g.ents_.yaw[driver] - yaw);
        g.turn_ridden(row, yaw + away * 0.5f, g.ents_.pitch[driver] * 0.5f);
    }

    // setDashing: "entityData.set(DASH, isDashing)" - which tells of another value alone.
    static void set_dashing(Game& g, u32 row, NautilusOwn& o, bool on) {
        if (o.dashing == on) return;
        o.dashing = on;
        g.ents_.set_shown(row, ed::abstract_nautilus::kDash, on);
        const u32 slot = g.ents_.slot[row];
        if (!g.movers_[slot].body.first_tick) o.changed();
        g.wake(slot);
    }
    static bool can_jump(const Game& g, u32 row) { return g.saddled(row); }
    // handleStartJump, however far. (That it may not dash again yet its client minds: the server asks nothing of that.)
    static void jump(Game& g, u32 row, i32) {
        ai::Mind* const m = g.mind_of(g.ents_.slot[row]);
        if (!m) return;
        g.make_sound(row, heard(g, row, voice(g, row).dash));
        g.game_event_of(events::kEntityAction, row);
        set_dashing(g, row, own_of(*m), true);
    }

    // applyEffects: the player in front breathes for as long as it sits there, and three seconds more.
    static void breath(Game& g, u32 row) {
        const u32 rider = g.first_passenger(row);
        if (LIKELY(rider >= g.players_.size())) return;  // (nobody, or a mob)
        if (g.ents_.effects.has(g.ents_.slot[rider], fx::kBreathOfTheNautilus) && g.time_ % kBreathEvery != 0) return;
        constexpr u8 kFlags = entity::Effect::kAmbient | entity::Effect::kVisible | entity::Effect::kShowIcon;
        g.add_effect(rider, {kBreathTicks, static_cast<u8>(fx::kBreathOfTheNautilus), 0, kFlags}, kNone);
    }

    // tick, behind super's.
    static bool after(Game& g, u32, u32 row, ai::Mind& m) {
        if (UNLIKELY(g.is_vehicle(row))) breath(g, row);
        NautilusOwn& o = own_of(m);
        if (LIKELY(o.dash_cooldown == 0 && !o.dashing)) return false;
        if (o.dash_over()) set_dashing(g, row, o, false);
        if (o.ready_again()) g.make_sound(row, heard(g, row, voice(g, row).ready));
        return true;
    }

    // ---- what it does of its own

    // checkRestriction: one that is somebody's, and that nobody rides or leads, keeps to where it is - sixteen blocks about it if
    // it is young or has a saddle on, else thirty-two. It is at home somewhere else once it is eight more than that away.
    static void check_restriction(T& t) {
        Game& g = t.g;
        if (LIKELY(!g.is_tame(t.row)) || g.is_vehicle(t.row) || g.leashed(t.row)) return;
        const bool small = Behaviors::is_baby(g, t.row) || !g.equipment(t.row, eq::kSaddle).empty();
        const i32 radius = small ? kSmallHome : kLargeHome;
        const BlockPos here{floor_int(t.self.x), floor_int(t.self.y), floor_int(t.self.z)};
        if (const entity::Home* const home = g.ents_.homes.find(t.slot); home && home->radius == radius) {
            // "getHomePosition().closerThan(blockPosition(), (double) (radius + 8))"
            const auto off = [](i32 a, i32 b) { return static_cast<double>(a) - static_cast<double>(b); };
            const double near = static_cast<double>(radius + kHomeBuffer);
            if (LIKELY(square(off(home->at[0], here.x), off(home->at[1], here.y), off(home->at[2], here.z)) < near * near))
                return;
        }
        g.set_home(t.slot, here, radius);
    }

    // customServerAiStep, behind "getBrain().tick(level, this)": the Ai class's updateActivity - FIGHT, else IDLE - and then
    // AbstractNautilus's.
    static void step(T& t) {
        ai::set_active_to_first_valid(*t.brain, *t.def, {t.def->type->update, t.def->type->update_count});
        check_restriction(t);
        // (It charges with its next tick, or once nobody tempts it: whom it has just found may be gone by then.)
        update_quarry(t);
    }

    static bool persists(const Game& g, u32 row) { return g.is_tame(row); }  // requiresCustomPersistence, beside Mob's
    static void removed(Game& g, u32 slot, bool) { g.close_mount_menus(slot); }

    // finalizeSpawn: "NautilusAi.initMemories(this, level.getRandom())" - a pufferfish is let be for two or three minutes -, and
    // then AgeableMob's.
    static void finalize(Game& g, u32 slot, SpawnGroup& group, SpawnReason reason) {
        if (ai::Mind* const m = g.mind_of(slot))
            if (ai::Brain* const b = brain_of(*m))
                ai::set_number(*b, brain_def(b->def), mobs::kMemoryAttackTargetCooldown,
                               g.random_between(kPeaceLeast, kPeaceMost));
        g.finalize_shared(slot, group, reason);
    }

    // ---- whom it is angry with

    // isAggravated: "getBrain().hasMemoryValue(ANGRY_AT) || getBrain().hasMemoryValue(ATTACK_TARGET)"
    static bool aggravated(const Game& g, u32 row) {
        const ai::Mind* const m = g.mind_of(g.ents_.slot[row]);
        const ai::Brain* const b = m ? brain_of(*m) : nullptr;
        if (!b) return false;
        const ai::BrainDef& d = brain_def(b->def);
        return ai::has_memory(*b, d, mobs::kMemoryAngryAt) || ai::has_memory(*b, d, mobs::kMemoryAttackTarget);
    }

    // hurtServer: "wasHurt = super.hurtServer(..); if (wasHurt && source.getEntity() instanceof LivingEntity sourceEntity)
    // NautilusAi.setAngerTarget(level, this, sourceEntity)" - a tame one, a young one and one on land too: they charge at nobody
    // for it, and are led by nobody while it lasts (isAggravated).
    static bool hurt(Game& g, u32 row, const entity::DamageSource& source, float damage) {
        const u32 slot = g.ents_.slot[row];
        const entity::Handle self = g.ents_.handle(row);
        if (!g.hurt_living(row, source, damage)) return false;
        if (source.cause == entity::kNoEntity || (row = g.ents_.resolve(self)) == kNone) return true;
        const u32 by = g.ents_.by_slot(source.cause);
        ai::Mind* const m = g.mind_of(slot);
        if (by == kNone || !g.living(by) || !m || !brain_of(*m)) return true;
        T t = g.tick_of(slot, row, *m, g.kind_of(slot, row));
        if (!Behaviors::attackable(t, by, false)) return true;  // Sensor.isEntityAttackableIgnoringLineOfSight
        ai::erase_memory(*t.brain, *t.def, mobs::kMemoryCantReachWalkTargetSince);
        ai::set_named(*t.brain, *t.def, mobs::kMemoryAngryAt, g.ents_.uuid[by], g.ents_.handle(by), kAngerTicks);
        return true;
    }

    // NautilusAi.findNearestValidAttackTarget: whoever it is angry with, once they are in water - and else, when the time between
    // two such attacks is over, on every other try the nearest pufferfish that it sees. (The time begins anew with each try.)
    static u32 find_target(T& t) {
        Game& g = t.g;
        if (!t.self.in_water || ai::has_memory(*t.brain, *t.def, mobs::kMemoryBreedTarget) || g.is_tame(t.row) ||
            Behaviors::is_baby(g, t.row))
            return kNone;
        if (const u32 who = Behaviors::living_named(t, mobs::kMemoryAngryAt);
            who != kNone && g.in_water(who) && Behaviors::attackable(t, who, false))
            return who;
        if (LIKELY(ai::has_memory(*t.brain, *t.def, mobs::kMemoryAttackTargetCooldown))) return kNone;
        ai::set_number(*t.brain, *t.def, mobs::kMemoryAttackTargetCooldown, g.random_between(kPeaceLeast, kPeaceMost));
        if (t.next_float() < 0.5f) return kNone;
        return Behaviors::visible_closest(
            t, [&](u32 who) { return listed(mobs::nautiluses::kHostiles, g.ents_.type[who]) && g.in_water(who); });
    }

    // ---- ChargeAttack: straight to where its target is as it starts, and whoever is in the way is hit and thrown.
    // (checkExtraStartConditions asks for ATTACK_TARGET, which its entry condition has asked for: gen::mobs.)

    static double square(double x, double y, double z) { return x * x + y * y + z * z; }

    static u64 life_of(const Game& g, u32 who) { return who < g.players_.size() ? g.players_[who].listed_ns : 0; }

    // ATTACK_TARGET, looked at anew. It asks the entity where it is and whether it sees it, not whether it lives or is in the
    // world: it goes on to where the one was who has left - who is remembered here where they were a tick before that, at the
    // most. False: it is after nobody.
    static bool update_quarry(T& t) {
        Game& g = t.g;
        Quarry& q = own_of(t.mind).quarry;
        const ai::Memory* const m = ai::memory_of(*t.brain, *t.def, mobs::kMemoryAttackTarget);
        if (LIKELY(!m)) {
            q.at.entity = 0;
            return false;
        }
        const u32 who = g.ents_.resolve(m->v.entity);
        if (q.at.entity != m->v.entity) {
            q = {};
            q.at.entity = m->v.entity, q.life = life_of(g, who);
        }
        if (who != kNone && life_of(g, who) == q.life) Behaviors::refresh(g, q.at);
        return true;
    }
    // "target.level() != this.level()": a player who has gone to another dimension, or will as this loop ends, is the same
    // ServerPlayer there. (Of a mob that goes another is made there, and the one it was stays where it left. Of a player who died
    // here and comes back to life there, too - but that one is taken for one who went, and the charge ends early.)
    static bool in_other_level(const Game& g, const Quarry& q) {
        const u32 who = g.ents_.resolve(q.at.entity);
        if (who < g.players_.size())
            return (g.dirty_[who] & Game::kLeaving) != 0 && !g.players_[who].dead && life_of(g, who) == q.life;
        const u32 seat = static_cast<u32>(q.at.entity) & entity::kMaxEntities;
        const Roster::Row* const away = who == kNone ? g.others_.row(seat) : nullptr;
        return away && away->listed_ns == q.life;
    }
    // "body.hasLineOfSight(attackTarget)": from its eyes to where theirs are, or were. (Nobody eleven blocks off is too far.)
    static bool sees(const T& t, const Quarry& q) {
        if (in_other_level(t.g, q)) return false;
        const double from[3] = {t.self.x, t.self.eye_y(), t.self.z};
        const double to[3] = {q.at.pos[0], q.at.pos[1] + static_cast<double>(q.at.eye), q.at.pos[2]};
        return !world::clip(t.g.world_, from, to, world::ClipBlock::kCollider, world::ClipFluid::kNone).hit;
    }

    // canStillUse: `n` - the ticks between two charges, how far one goes, how far off its target may be.
    static bool charge_can_still_use(T& t, const Row& row, void* state) {
        const ChargeState& s = *static_cast<const ChargeState*>(state);
        if (!update_quarry(t) || t.g.is_tame(t.row)) return false;
        const Quarry& q = own_of(t.mind).quarry;
        const double far = static_cast<double>(row.n[1]), off = static_cast<double>(row.n[2]);
        return square(t.self.x - s.from[0], t.self.y - s.from[1], t.self.z - s.from[2]) < far * far &&
               square(q.at.pos[0] - t.self.x, q.at.pos[1] - t.self.y, q.at.pos[2] - t.self.z) < off * off && sees(t, q) &&
               !ai::has_memory(*t.brain, *t.def, mobs::kMemoryChargeCooldownTicks);
    }

    static void charge_start(T& t, const Row& row, void* state) {
        ChargeState& s = *static_cast<ChargeState*>(state);
        const Game& g = t.g;
        s = {{0.0, 0.0, 0.0}, {t.self.x, t.self.y, t.self.z}};
        if (!update_quarry(t)) return;
        const double (&to)[3] = own_of(t.mind).quarry.at.pos;
        const double x = to[0] - t.self.x, y = to[1] - t.self.y, z = to[2] - t.self.z;
        if (const double length = std::sqrt(square(x, y, z)); !(length < 9.999999747378752E-6)) {  // Vec3.normalize
            const double speed = static_cast<double>(row.f[0]);
            s.velocity[0] = x / length * speed, s.velocity[1] = y / length * speed, s.velocity[2] = z / length * speed;
        }
        // (SoundEvents.NAUTILUS_DASH, or the zombie's, as the behaviour is made: under water, which it is.)
        if (charge_can_still_use(t, row, state)) t.g.mob_play_sound(t.row, voice(g, t.row).dash.under, 1.0f, 1.0f);
    }

    // NautilusAi.ATTACK_TARGET_CONDITIONS: "TargetingConditions.forCombat().selector((target, level) ->
    // (level.getGameRules().get(GameRules.MOB_GRIEFING) || !target.is(EntityTypes.ARMOR_STAND)) &&
    // level.getWorldBorder().isWithinBounds(target.getBoundingBox()))", of no range.
    static bool charge_would_hit(T& t, u32 who) {
        if (!t.g.mob_griefing_ && t.g.ents_.type[who] == entity_type::kArmorStand) return false;
        if (UNLIKELY(!t.g.box_in_border(t.g.box_of(who)))) return false;
        Game::Targeting how;
        how.combat = true;
        return t.g.can_target(t, who, how);
    }

    // Of two entities, whether a search of a box comes upon `a` before `b` (Level.getEntities): by section, and in one section by
    // who came into it first. That is here who has been in the world longer (Mover::order; a player's is how many there were as
    // they came) - what is different is one that walked in behind a younger one.
    static bool found_before(const Game& g, u32 a, u32 b) {
        const auto section = [&](u32 of) {
            return jockeys::Section{floor_int(g.ents_.x[of]) >> 4, floor_int(g.ents_.y[of]) >> 4, floor_int(g.ents_.z[of]) >> 4};
        };
        const jockeys::Section in_a = section(a), in_b = section(b);
        if (jockeys::before(in_a, in_b)) return true;
        if (jockeys::before(in_b, in_a)) return false;
        const u32 of_a = g.ents_.slot[a], of_b = g.ents_.slot[b];
        const u32 its = g.movers_[of_a].order, other = g.movers_[of_b].order;
        return its != other ? its < other : of_a < of_b;
    }

    // "level.getEntities(LivingEntity, body.getBoundingBox(), chargeTargeting, collidingEntities, 1)": the first of all it would
    // hit. Whoever sits on it is one of those, and where the first is such a one ("if (body.hasPassenger(closestAttackTarget))
    // return") nobody is hit in this tick, and the charge goes on - through whoever came to be there after its rider.
    static u32 in_the_way(T& t) {
        Game& g = t.g;
        const world::Aabb box = world::entity_box(t.self.x, t.self.y, t.self.z, t.self.width, t.self.height);
        u32 first = kNone;
        const auto look = [&](u32 slot) {
            const u32 who = g.ents_.by_slot(slot);
            if (who == kNone || who == t.row || !g.living(who) || !world::intersects(box, g.box_of(who)) ||
                !g.in_search(who, box))
                return;
            if ((first == kNone || found_before(g, who, first)) && charge_would_hit(t, who)) first = who;
        };
        const double reach = static_cast<double>(std::max(g.push_half_width_, g.still_half_width_));
        const i32 x0 = g.push_cell_of(box.min[0] - reach), z0 = g.push_cell_of(box.min[2] - reach);
        const i32 x1 = g.push_cell_of(box.max[0] + reach), z1 = g.push_cell_of(box.max[2] + reach);
        g.push_grid_.for_each(x0, z0, x1, z1, look);
        g.still_grid_.for_each(x0, z0, x1, z1, look);
        return first != kNone && g.vehicle_of(first) == t.row ? kNone : first;
    }

    // Mob.lookAt(target, 360.0f, 360.0f): it is turned to it at once.
    static void face(T& t, const ai::Tracker& target) {
        const double xd = target.pos[0] - t.self.x, zd = target.pos[2] - t.self.z;
        const double yd = target.pos[1] + static_cast<double>(target.eye) - t.self.eye_y();
        const double sd = std::sqrt(xd * xd + zd * zd);
        const float yaw = static_cast<float>(phys::mth_atan2(zd, xd) * 57.2957763671875) - 90.0f;
        const float pitch = static_cast<float>(-(phys::mth_atan2(yd, sd) * 57.2957763671875));
        const float up = ai::rotate_towards(t.self.pitch, pitch, 360.0f), about = ai::rotate_towards(t.self.yaw, yaw, 360.0f);
        if (std::isfinite(up)) t.self.pitch = phys::clamp_pitch(up);  // setXRot
        if (std::isfinite(about)) t.self.yaw = about;                 // setYRot
    }

    static void charge_tick(T& t, const Row& row, void* state) {
        const ChargeState& s = *static_cast<const ChargeState*>(state);
        Game& g = t.g;
        face(t, own_of(t.mind).quarry.at);  // (canStillUse was asked just before: there is one)
        g.ents_.vx[t.row] = s.velocity[0], g.ents_.vy[t.row] = s.velocity[1], g.ents_.vz[t.row] = s.velocity[2];
        if (const u32 hit = in_the_way(t); hit != kNone) {
            charge_hit(t, row, hit);
            if (LIKELY(t.row != kNone)) charge_stop(t, row, state);
        }
    }

    // dealDamageToTarget: its ATTACK_DAMAGE, as a mob's attack - of what it holds nothing is asked. And dealKnockBack, whether
    // that hurt or not: by how fast it charges and is, the way it faces, and it slows down for it itself (causeExtraKnockback).
    static void charge_hit(T& t, const Row& row, u32 target) {
        Game& g = t.g;
        const entity::Handle victim = g.ents_.handle(target);
        entity::DamageSource source;
        source.type = dmg::kMobAttack;
        source.cause = source.direct = t.slot;
        const ItemStack weapon = g.equipment(t.row, eq::kMainhand);  // (DamageSource.getWeaponItem)
        const float damage = static_cast<float>(g.ents_.attrs.value(t.slot, attr::kAttackDamage));
        if (g.hurt(target, source, damage)) g.post_attack_effects(victim, source, &weapon);
        if (UNLIKELY((t.row = g.ents_.by_slot(t.slot)) == kNone)) return;
        // "0.25f * (float) (movementSpeedLevel - movementSlowdownLevel)" (an amplifier of -1: it has none)
        const i32 faster = g.ents_.effects.amplifier(t.slot, fx::kSpeed) + 1,
                  slower = g.ents_.effects.amplifier(t.slot, fx::kSlowness) + 1;
        const float speed = static_cast<float>(g.ents_.attrs.value(t.slot, attr::kMovementSpeed));
        const float factor = ai::clamp_f(row.f[0] * speed, 0.2f, 2.0f) + 0.25f * static_cast<float>(faster - slower);
        const float force = factor * row.f[1];
        if (!(force > 0.0f) || (target = g.ents_.resolve(victim)) == kNone) return;
        const double yaw = static_cast<double>(t.self.yaw * 0.017453292f);
        g.knockback(target, static_cast<double>(force), static_cast<double>(phys::mth_sin(yaw)),
                    static_cast<double>(-phys::mth_cos(yaw)), {&source, damage});
        g.ents_.vx[t.row] = g.ents_.vx[t.row] * 0.6, g.ents_.vz[t.row] = g.ents_.vz[t.row] * 0.6;
    }

    static void charge_stop(T& t, const Row& row, void*) {
        ai::set_number(*t.brain, *t.def, mobs::kMemoryChargeCooldownTicks, row.n[0]);
        ai::erase_memory(*t.brain, *t.def, mobs::kMemoryAttackTarget);
    }
};

struct Nautilus;
template <>
struct ClassCode<Nautilus> {
    static bool can_be_leashed(const Game& g, u32 row) { return !ClassCode<AbstractNautilus>::aggravated(g, row); }
};

struct ZombieNautilus;
template <>
struct ClassCode<ZombieNautilus> {
    // "!isAggravated() && !isMobControlled()" - "getFirstPassenger() instanceof Mob"
    static bool can_be_leashed(const Game& g, u32 row) {
        const u32 rider = g.first_passenger(row);
        return !ClassCode<AbstractNautilus>::aggravated(g, row) &&
               (rider == kNone || !entity_type::kInfo[g.ents_.type[rider]].mob);
    }
    // finalizeSpawn: its variant first (VariantUtils.selectVariantToSpawn: of the variants whose conditions hold, those of the
    // highest priority - which is one, drawn all the same).
    static void finalize(Game& g, u32 slot, SpawnGroup& group, SpawnReason reason) {
        const u32 row = g.ents_.by_slot(slot);
        const BlockPos at{floor_int(g.ents_.x[row]), floor_int(g.ents_.y[row]), floor_int(g.ents_.z[row])};
        if (const entity::VariantChoice* const of = entity::variant_choice[entity::kNautilusVariants]; UNLIKELY(of != nullptr)) {
            const u32 variant = g.choose_variant(*of, at);
            if (variant != entity::VariantChoice::kNothing) g.set_variant(row, variant);
        } else {
            g.random_int(1);  // Util.getRandomSafe(selected, random)
            g.set_variant(row, listed(mobs::nautiluses::kCoralBiomes, g.biome_at(at.x, at.y, at.z))
                                   ? reg::zombie_nautilus_variant::kWarm
                                   : reg::zombie_nautilus_variant::kTemperate);
        }
        ClassCode<AbstractNautilus>::finalize(g, slot, group, reason);
    }
};

constinit const ClassHooks kHooksAbstractNautilus = {.step = ClassCode<AbstractNautilus>::step,
                                                     .after = ClassCode<AbstractNautilus>::after,
                                                     .ambient = ClassCode<AbstractNautilus>::ambient,
                                                     .hurt_sound = ClassCode<AbstractNautilus>::hurt_sound,
                                                     .hurt = ClassCode<AbstractNautilus>::hurt,
                                                     .removed = ClassCode<AbstractNautilus>::removed,
                                                     .persists = ClassCode<AbstractNautilus>::persists,
                                                     .finalize = ClassCode<AbstractNautilus>::finalize,
                                                     .interact = ClassCode<AbstractNautilus>::interact,
                                                     .eats = ClassCode<AbstractNautilus>::eats,
                                                     .use_item = ClassCode<AbstractNautilus>::use_item,
                                                     .dispenser_slot = ClassCode<AbstractNautilus>::dispenser_slot,
                                                     .can_use_slot = ClassCode<AbstractNautilus>::can_use_slot,
                                                     .equip_sound = ClassCode<AbstractNautilus>::equip_sound,
                                                     .ridden = ClassCode<AbstractNautilus>::ridden,
                                                     .can_jump = ClassCode<AbstractNautilus>::can_jump,
                                                     .jump = ClassCode<AbstractNautilus>::jump,
                                                     .open_screen = ClassCode<AbstractNautilus>::open_screen};
constinit const ClassHooks kHooksNautilus = {.can_be_leashed = ClassCode<Nautilus>::can_be_leashed};
constinit const ClassHooks kHooksZombieNautilus = {.finalize = ClassCode<ZombieNautilus>::finalize,
                                                   .can_be_leashed = ClassCode<ZombieNautilus>::can_be_leashed};

constinit const BehaviorOps kBehaviorOpsChargeAttack = {.start = ClassCode<AbstractNautilus>::charge_start,
                                                        .can_still_use = ClassCode<AbstractNautilus>::charge_can_still_use,
                                                        .tick = ClassCode<AbstractNautilus>::charge_tick,
                                                        .stop = ClassCode<AbstractNautilus>::charge_stop,
                                                        .state_size = sizeof(ChargeState)};

// (TemptingSensor(NautilusAi.getTemptations()): #nautilus_food, which its type's table has for its food.)
void kSensorFnNautilusTemptations(Game::MobTick& t) { Behaviors::sense_tempting(t); }
u32 kFinderFnNautilus(Game::MobTick& t) { return ClassCode<AbstractNautilus>::find_target(t); }

}  // namespace server
