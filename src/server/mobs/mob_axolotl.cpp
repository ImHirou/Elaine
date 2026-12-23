// SPDX-License-Identifier: GPL-3.0-or-later
// The axolotl (net.minecraft.world.entity.animal.axolotl: Axolotl, AxolotlAi, PlayDead, ValidatePlayDead; and
// AxolotlAttackablesSensor; 26.3): it walks and swims along one path, is after whatever hunts in the water and hunts what lives
// there
// - and then nobody for two minutes -, lies as if it were dead when it is hurt in it and heals meanwhile, and whoever kills what
// it is after gets some of that health too. Its brain's rows are generated (tools/mcgen/mobs/axolotl.py); each function is named
// for the method it follows:
//   AxolotlAi.updateActivity, Axolotl.customServerAiStep   what it is at, and that it is seen to play dead
//   hurtServer, PlayDead, ValidatePlayDead                 when it does, and for how long
//   AxolotlAttackablesSensor, findNearestValidAttackTarget whom it is after
//   onStopAttacking, applySupportingEffects                what a player has of it who kills that one
//   finalizeSpawn, getBreedOffspring                       what one of a group is, and a young one
//   mobInteract, usePlayerItem                             a hand on it: a bucket, a bucket with its food in it
// How it moves in water, and that it dries out of it: docs/conventions/physics.md, "What swims". What it is one of (its variant,
// that it was in a bucket) is kept and told as that of whoever goes into one: server/items/mob_buckets.cpp.
#include <algorithm>

#include "server/mobs/class_hooks.hpp"

#include "ai/control.hpp"
#include "nbt/nbt.hpp"
#include "server/save/tag_values.hpp"
#include "world/fluid.hpp"

#include PROTO_GEN_EFFECTS_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace ed = proto::gen::entity_data;
namespace fx = proto::gen::effect;

namespace {

constexpr u32 kNone = entity::kNone;
constexpr i32 kPlayDeadTicks = 200;                          // Axolotl.TOTAL_PLAYDEAD_TIME
constexpr i32 kRegenMost = 2400, kRegenBase = 100;           // REGEN_BUFF_MAX_DURATION, .._BASE_DURATION
constexpr i64 kHuntingCooldown = 2400;                       // AxolotlAi.updateActivity
constexpr float kSpeedOnLand = 0.15f;                        // AxolotlAi.SPEED_MULTIPLIER_ON_LAND
constexpr u32 kRareOneIn = 1200, kCommon = 4, kRare = 4;     // RARE_VARIANT_CHANCE; LUCY .. CYAN; BLUE
constexpr double kDetection = 8.0 * 8.0, kHelpRange = 20.0;  // AxolotlAttackablesSensor; PLAYER_REGEN_DETECTION_RANGE

template <usize N>
bool one_of(const unsigned short (&types)[N], u32 type) {
    return std::find(std::begin(types), std::end(types), type) != std::end(types);
}

}  // namespace

struct Axolotl;
template <>
struct ClassCode<Axolotl> {
    using T = Game::MobTick;
    using Row = mobs::BehaviorRow;

    static bool plays_dead(const Game& g, u32 row) { return g.ents_.shown(row, ed::axolotl::kPlayingDead) != 0; }
    static bool from_bucket(const Game& g, u32 row) {
        const entity::Cold* c = g.ents_.cold(row);
        return c && c->from_bucket;
    }
    // Entity.isInWater, as its last tick found it. (Of what has no tick here, where it stands.)
    static bool in_water(const Game& g, u32 row) {
        const u32 slot = g.ents_.slot[row];
        if (slot < g.movers_.size() && g.movers_[slot].kind != gen::physics::kMoverNone) return g.movers_[slot].body.in_water;
        return world::water_around(g.world_, g.box_of(row), g.ents_.x[row], g.ents_.y[row], g.ents_.z[row]).in;
    }

    // ---------------------------------------------------------------------------- its tick

    // customServerAiStep, behind "getBrain().tick(level, this)": AxolotlAi.updateActivity - of one that does not play dead: that
    // is over when ValidatePlayDead says so - and then "setPlayingDead(playDeadTicks.isPresent() && playDeadTicks.get() > 0)".
    // One whose fight is over hunts nobody for two minutes.
    static void step(T& t) {
        ai::Brain& b = *t.brain;
        const ai::BrainDef& d = *t.def;
        if (!ai::is_active(b, mobs::kActivityPlayDead)) {
            const bool fought = ai::is_active(b, mobs::kActivityFight);
            ai::set_active_to_first_valid(b, d, {d.type->update, d.type->update_count});
            if (fought && !ai::is_active(b, mobs::kActivityFight))
                ai::set_flag(b, d, mobs::kMemoryHasHuntingCooldown, true, kHuntingCooldown);
        }
        const ai::Memory* left = ai::memory_of(b, d, mobs::kMemoryPlayDeadTicks);
        t.g.ents_.set_shown(t.row, ed::axolotl::kPlayingDead, left && left->v.number > 0);
    }

    // AxolotlMoveControl.tick, AxolotlLookControl.tick: "if (!isPlayingDead()) super.tick()"
    static void move_control(T& t) {
        if (!plays_dead(t.g, t.row)) ai::smooth_swim_control(t.mind, t.self, t.type.smooth);
    }
    static void look_control(T& t) {
        if (!plays_dead(t.g, t.row)) ai::smooth_look_control(t.mind, t.self, t.type.smooth_look, &t.way().nav);
    }

    // playAmbientSound: "if (!isPlayingDead()) super.playAmbientSound()" - getAmbientSound: "isInWater() ?
    // SoundEvents.AXOLOTL_IDLE_WATER : SoundEvents.AXOLOTL_IDLE_AIR"
    static u32 ambient(Game& g, u32 row, const ai::Mind&, u32 sound) {
        if (plays_dead(g, row)) return mobs::kNoSound;
        return in_water(g, row) ? u32{gen::sound::kEntityAxolotlIdleWater} : sound;
    }

    // ---------------------------------------------------------------------------- a fight

    // hurtServer: hurt in the water by somebody, and not to death, it plays dead - one time in three where the hit is worth more
    // than a number drawn below three, or half its health is gone.
    static bool hurt(Game& g, u32 row, const entity::DamageSource& source, float damage) {
        const float health = g.health(row);
        if (!g.no_ai(row) && g.random_int(3) == 0 &&
            (static_cast<float>(g.random_int(3)) < damage || health / g.max_health(row) < 0.5f) && damage < health &&
            in_water(g, row) && (source.cause != entity::kNoEntity || source.direct != entity::kNoEntity) &&
            !plays_dead(g, row)) {
            ai::Brain* b;
            const ai::BrainDef* d;
            if (Behaviors::brain_at(g, row, b, d)) ai::set_number(*b, *d, mobs::kMemoryPlayDeadTicks, kPlayDeadTicks);
        }
        return g.hurt_living(row, source, damage);
    }
    // canBeSeenAsEnemy: "!isPlayingDead() && super.canBeSeenAsEnemy()"
    static bool seen_as_enemy(const Game& g, u32 row) { return !plays_dead(g, row); }
    // doHurtTarget is Mob's, which ends in playAttackSound: "playSound(SoundEvents.AXOLOTL_ATTACK, 1.0f, 1.0f)"
    static bool attack(T& t, u32 target) {
        if (!t.g.hurt_target(t, target)) return false;
        if (t.row != kNone) t.g.mob_play_sound(t.row, gen::sound::kEntityAxolotlAttack, 1.0f, 1.0f);
        return true;
    }

    // AxolotlAttackablesSensor.doTick (NearestVisibleLivingEntitySensor's): the nearest it sees within eight blocks, in water,
    // that is its enemy whatever it has eaten, or that it hunts - unless it has lately -, and that it may attack; or nobody.
    static void sense(T& t) {
        Game& g = t.g;
        ai::Brain& b = *t.brain;
        const ai::BrainDef& d = *t.def;
        const bool sated = ai::has_memory(b, d, mobs::kMemoryHasHuntingCooldown);
        const u32 found = Behaviors::visible_closest(t, [&](u32 row) {
            const u32 type = g.ents_.type[row];
            if (!one_of(mobs::axolotl::kAlwaysHostiles, type) && (sated || !one_of(mobs::axolotl::kHuntTargets, type)))
                return false;
            const double dx = g.ents_.x[row] - t.self.x, dy = g.ents_.y[row] - t.self.y, dz = g.ents_.z[row] - t.self.z;
            return dx * dx + dy * dy + dz * dz <= kDetection && in_water(g, row) && Behaviors::attackable(t, row);
        });
        if (found == kNone)
            ai::erase_memory(b, d, mobs::kMemoryNearestAttackable);
        else
            ai::set_entity(b, d, mobs::kMemoryNearestAttackable, g.ents_.handle(found));
    }
    // AxolotlAi.findNearestValidAttackTarget: nobody while it breeds, else whom its sensor last found.
    static u32 finder(T& t) {
        if (breeds(t)) return kNone;
        const ai::Memory* m = ai::memory_of(*t.brain, *t.def, mobs::kMemoryNearestAttackable);
        return m ? t.g.ents_.resolve(m->v.entity) : kNone;
    }
    // BehaviorUtils.isBreeding: "getBrain().hasMemoryValue(MemoryModuleType.BREED_TARGET)"
    static bool breeds(const T& t) { return ai::has_memory(*t.brain, *t.def, mobs::kMemoryBreedTarget); }

    // StopAttackingIfTargetInvalid.create(Axolotl::onStopAttacking): whom it is after no more it is asked about first.
    // (Whoever has died is here for twenty ticks more, and this is asked in each: one that is gone by then died in no fight of
    // its.)
    static bool stop_attacking(T& t, const Row& row, void* state) {
        const ai::Memory* after = ai::memory_of(*t.brain, *t.def, mobs::kMemoryAttackTarget);
        const u32 target = after ? t.g.ents_.resolve(after->v.entity) : kNone;
        const bool done = Behaviors::stop_attacking_trigger(t, row, state);
        if (target != kNone && !ai::has_memory(*t.brain, *t.def, mobs::kMemoryAttackTarget)) on_stop_attacking(t, target);
        return done;
    }
    // onStopAttacking: if it died, and what last hurt it in its last two seconds was a player's who is within twenty blocks of
    // the axolotl, that player is helped.
    static void on_stop_attacking(const T& t, u32 target) {
        Game& g = t.g;
        if (!g.dead_or_dying(target)) return;
        const entity::Vitals& v = g.vitals_of(target);
        if (!v.has_last_damage || g.time_ - v.last_damage_stamp > 40) return;  // getLastDamageSource
        const u32 pi = g.ents_.resolve(v.last_damage_by);
        if (pi == kNone || pi >= g.players_.size() || g.players_[pi].spectator() || (g.ents_.flags[pi] & entity::flag::kGone))
            return;
        const world::Aabb about = world::inflated(world::entity_box(t.self.x, t.self.y, t.self.z, t.self.width, t.self.height),
                                                  kHelpRange, kHelpRange, kHelpRange);
        if (world::intersects(about, g.box_of(pi))) support(g, pi, t.slot);
    }
    // applySupportingEffects: five seconds of regeneration more than it has, up to two minutes; and mining fatigue is over.
    static void support(Game& g, u32 pi, u32 by) {
        const entity::Active* has = g.ents_.effects.get(g.ents_.slot[pi], fx::kRegeneration);
        if (!has || has->now.ends_within(kRegenMost - 1)) {
            const i32 ticks = std::min(kRegenMost, kRegenBase + (has ? has->now.duration : 0));
            g.add_effect(pi, entity::Effect{ticks, static_cast<u8>(fx::kRegeneration), 0}, by);
        }
        g.remove_effect(pi, fx::kMiningFatigue);
    }

    // ---------------------------------------------------------------------------- PlayDead, ValidatePlayDead

    static bool play_dead_can_start(T& t, const Row&, void*) { return t.self.in_water; }
    // start: it goes nowhere and looks at nobody, and mends for as long as it lies.
    static void play_dead_start(T& t, const Row&, void*) {
        ai::erase_memory(*t.brain, *t.def, mobs::kMemoryWalkTarget);
        ai::erase_memory(*t.brain, *t.def, mobs::kMemoryLookTarget);
        t.g.add_effect(t.row, entity::Effect{kPlayDeadTicks, static_cast<u8>(fx::kRegeneration), 0});
    }
    static bool play_dead_can_still_use(T& t, const Row&, void*) {
        return t.self.in_water && ai::has_memory(*t.brain, *t.def, mobs::kMemoryPlayDeadTicks);
    }
    // ValidatePlayDead: a tick less of it each time it is asked - and at the end of them who hurt it is forgotten, and it is at
    // what it is by default.
    static bool validate_trigger(T& t, const Row&, void*) {
        ai::Brain& b = *t.brain;
        const ai::BrainDef& d = *t.def;
        const ai::Memory* left = ai::memory_of(b, d, mobs::kMemoryPlayDeadTicks);
        if (left->v.number > 0) {
            ai::set_number(b, d, mobs::kMemoryPlayDeadTicks, left->v.number - 1);
        } else {
            ai::erase_memory(b, d, mobs::kMemoryPlayDeadTicks);
            ai::erase_memory(b, d, mobs::kMemoryHurtByEntity);
            ai::use_default_activity(b, d);
        }
        return true;
    }

    // ---------------------------------------------------------------------------- where AxolotlAi says how fast

    // getSpeedModifier, getSpeedModifierChasing, getSpeedModifierFollowingAdult: "isInWater() ? .. : SPEED_MULTIPLIER_ON_LAND" -
    // the row has what it is in water.
    static Row by_water(const T& t, const Row& row) {
        Row its = row;
        if (!t.self.in_water) its.f[0] = kSpeedOnLand;
        return its;
    }
    static void tempt_tick(T& t, const Row& row, void* state) { Behaviors::tempt_tick(t, by_water(t, row), state); }
    static bool follow_adult_trigger(T& t, const Row& row, void* state) {
        return Behaviors::follow_adult_trigger(t, by_water(t, row), state);
    }
    static bool walk_to_attack_trigger(T& t, const Row& row, void* state) {
        return Behaviors::walk_to_attack_trigger(t, by_water(t, row), state);
    }
    // canSetWalkTargetFromLookTarget: "level.isWaterAt(lookTarget.get().currentBlockPosition()) == isInWater()"
    static bool walk_to_look_trigger(T& t, const Row& row, void* state) {
        ai::Memory* look = ai::memory_of(*t.brain, *t.def, mobs::kMemoryLookTarget);
        if (!look) return false;
        const BlockPos at = Behaviors::current_block(t.g, look->v.tracker);
        if (world::holds_water(t.env.blocks.block(at.x, at.y, at.z)) != t.self.in_water) return false;
        return Behaviors::walk_to_look_trigger(t, by_water(t, row), state);
    }

    // ---------------------------------------------------------------------------- where it is, how it is made, its young

    // requiresCustomPersistence, behind Mob's: "fromBucket()"; removeWhenFarAway: "!fromBucket() && !hasCustomName()"
    static bool persists(const Game& g, u32 row) { return from_bucket(g, row); }
    static bool stays(const Game& g, u32 row, const ai::Mind&) {
        const entity::Cold* c = g.ents_.cold(row);
        return c && (c->from_bucket || !c->name.empty());
    }

    // finalizeSpawn: none for one out of a bucket. The first of a group draws two of the common variants (AxolotlGroupData), of
    // which each of the group is one - and all but the first two are young. (No other is made young: "super(false)".)
    static void finalize(Game& g, u32 slot, SpawnGroup& group, SpawnReason reason) {
        if (reason == SpawnReason::kBucket) return;
        const u32 row = g.ents_.by_slot(slot);
        const bool young = group.kind == SpawnGroup::kAxolotl && group.size >= 2;
        if (group.kind != SpawnGroup::kAxolotl) {
            group.kind = SpawnGroup::kAxolotl;
            for (u8& one : group.pair) one = static_cast<u8>(g.random_int(kCommon));  // Variant.getCommonSpawnVariant
        }
        g.set_figure(row, group.pair[g.random_int(2)]);
        if (young) g.set_age(row, Game::baby_start_age(g.ents_.type[row]));  // "setAge(-24000)"
        if (group.size < 255) ++group.size;                                  // AgeableMob's: increaseGroupSizeByOne
        g.finalize_shared(slot, group, reason);
    }

    // getBreedOffspring: once in twelve hundred the rare one, else one of what its parents are - and it stays.
    static bool offspring(Game& g, u32 row, u32 partner, Game::Offspring& young) {
        if (g.random_int(kRareOneIn) == 0) {
            g.random_int(1);  // Variant.getRareSpawnVariant: Util.getRandom of the one there is
            young.of_class[0] = kRare;
        } else {
            young.of_class[0] = g.figure(g.random_int(2) != 0 ? row : partner);
        }
        return true;
    }
    static void born(Game& g, u32 row, const Game::Offspring& young) {
        g.set_figure(row, static_cast<i32>(young.of_class[0]));
        g.ents_.make_cold(row).bits |= entity::cold::kPersistent;
    }

    // ---------------------------------------------------------------------------- a hand on it, and its bucket

    // mobInteract: "Bucketable.bucketMobPickup(player, hand, this).orElse(super.mobInteract(player, hand))"
    static bool interact(Game& g, u32 pi, u32 row, u32 hand, Game::Used& used) {
        const Game::Player& p = g.players_[pi];
        const ItemStack held = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
        used = g.take_into_bucket(pi, row, hand, held);
        return used != Game::Used::kPass;
    }
    // usePlayerItem: of a bucket of tropical fish the bucket is left, with its water in it.
    static bool use_item(Game& g, u32, u32 pi, u32 hand) {
        const Game::Player& p = g.players_[pi];
        const ItemStack& held = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
        if (held.item() != gen::item::kTropicalFishBucket) return false;
        g.filled_result(pi, hand, ItemStack(gen::item::kWaterBucket, 1));
        return true;
    }

    // saveToBucketTag, beside its age: "if (brain.hasMemoryValue(HAS_HUNTING_COOLDOWN)) putLong("HuntingCooldown",
    // brain.getTimeUntilExpiry(HAS_HUNTING_COOLDOWN))"
    static void to_bucket(const Game& g, u32 row, nbt::Writer& w) {
        const ai::Mind* m = g.mind_of(g.ents_.slot[row]);
        const ai::Brain* b = m ? brain_of(*m) : nullptr;
        if (!b) return;
        const ai::BrainDef& d = brain_def(b->def);
        if (ai::has_memory(*b, d, mobs::kMemoryHasHuntingCooldown))
            w.put_long("HuntingCooldown", ai::time_until_expiry(*b, d, mobs::kMemoryHasHuntingCooldown));
    }
    // loadFromBucketTag: that long it hunts nobody again; where the bucket does not say, it does.
    static void from_bucket_tag(Game& g, u32 row, const nbt::Tag& tag) {
        ai::Brain* b;
        const ai::BrainDef* d;
        if (!Behaviors::brain_at(g, row, b, d)) return;
        if (const nbt::Tag ticks = tag.get("HuntingCooldown"); ticks.numeric())
            ai::set_flag(*b, *d, mobs::kMemoryHasHuntingCooldown, true, ticks.long_value());
        else
            ai::erase_memory(*b, *d, mobs::kMemoryHasHuntingCooldown);
    }
};

using AxolotlCode = ClassCode<Axolotl>;

constinit const ClassHooks kHooksAxolotl = {
    .step = AxolotlCode::step,
    .move_control = AxolotlCode::move_control,
    .look_control = AxolotlCode::look_control,
    .ambient = AxolotlCode::ambient,
    .seen_as_enemy = AxolotlCode::seen_as_enemy,
    .attack = AxolotlCode::attack,
    .hurt = AxolotlCode::hurt,
    .stays = AxolotlCode::stays,
    .persists = AxolotlCode::persists,
    .finalize = AxolotlCode::finalize,
    .offspring = AxolotlCode::offspring,
    .born = AxolotlCode::born,
    .to_bucket = AxolotlCode::to_bucket,
    .from_bucket = AxolotlCode::from_bucket_tag,
    .interact = AxolotlCode::interact,
    .use_item = AxolotlCode::use_item,
};

void kSensorFnAxolotlAttackables(Game::MobTick& t) { AxolotlCode::sense(t); }
bool kPreFnOutOfWater(Game::MobTick& t) { return !t.self.in_water; }  // RandomStroll.stroll: "!b.isInWater()"
u32 kFinderFnAxolotl(Game::MobTick& t) { return AxolotlCode::finder(t); }
bool kForgetFnAxolotlBreeds(Game::MobTick& t) { return AxolotlCode::breeds(t); }

constinit const BehaviorOps kBehaviorOpsPlayDead = {.can_start = AxolotlCode::play_dead_can_start,
                                                    .start = AxolotlCode::play_dead_start,
                                                    .can_still_use = AxolotlCode::play_dead_can_still_use};
constinit const BehaviorOps kBehaviorOpsValidatePlayDead = {.can_start = AxolotlCode::validate_trigger};
constinit const BehaviorOps kBehaviorOpsAxolotlFollowTemptation = {
    .can_still_use = Behaviors::tempt_can_still_use, .tick = AxolotlCode::tempt_tick, .stop = Behaviors::tempt_stop};
constinit const BehaviorOps kBehaviorOpsAxolotlBabyFollowAdult = {.can_start = AxolotlCode::follow_adult_trigger};
constinit const BehaviorOps kBehaviorOpsAxolotlWalkTargetFromLookTarget = {.can_start = AxolotlCode::walk_to_look_trigger};
constinit const BehaviorOps kBehaviorOpsAxolotlWalkTargetFromAttackTarget = {.can_start = AxolotlCode::walk_to_attack_trigger};
constinit const BehaviorOps kBehaviorOpsAxolotlStopAttacking = {.can_start = AxolotlCode::stop_attacking};

}  // namespace server
