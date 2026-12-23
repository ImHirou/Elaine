// SPDX-License-Identifier: GPL-3.0-or-later
// What hops: a slime, a magma cube, and what a sulfur cube has of them (docs/conventions/mob-ai.md, "A class's hooks"). It goes
// nowhere by a path: it turns some way, and jumps that way as long as it is let. How large it is says nearly all else of it - its
// box and who sits on it, its health, its speed, how hard it hits, how loud it is, what it leaves - and one that dies becomes
// several of half its size.
//
// The rules are vanilla's, read from the 26.3 jar (net.minecraft.world.entity.monster.cubemob); each function names what it is
// of:
//   AbstractCubeMob, Slime, MagmaCube
//   AbstractCubeMob.CubeMobMoveControl, CubeMobFloatGoal, CubeMobRandomDirectionGoal, CubeMobKeepOnJumpingGoal, CubeMobAttackGoal
//   Mob.convertTo with ConversionType.SPLIT_ON_DEATH; Mob.lookAt
// and elsewhere, where the same of any mob is: how it jumps, on the ground and in lava (phys: Kind::hops, by `body` below), where
// one spawns (spawn_rules.cpp: kRuleSlime, the slime chunks and the moon), what it leaves (the loot tables ask its size:
// loot_who), who sits on it (riding.cpp: kSeatCube), that a frog eats the smallest (mob_frog.cpp), and slimes that come of an
// effect (effects.cpp: oozing). What a sulfur cube does of its own is in mob_sulfur_cube.cpp.
//
// What is NOT here:
//   * what its client makes of it: how it is squeezed (squish, targetSquish, decreaseSquish), and the particles it comes down
//     with - for which vanilla's tick draws from the entity's own random on the server too, and nobody is shown anything of it.
#include "server/mobs/cubes.hpp"

#include <algorithm>
#include <cmath>

#include "ai/control.hpp"
#include "phys/mth.hpp"
#include "server/mobs/sulfur_cube.hpp"
#include "server/records/teams.hpp"
#include "server/save/tag_values.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_EFFECTS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace attr = entity::attr;
namespace dmg = proto::gen::damage;
namespace ed = proto::gen::entity_data;
namespace entity_type = proto::gen::entity_type;
namespace snd = proto::gen::sound;

namespace {

constexpr u32 kNone = entity::kNone;
constexpr u32 kIdSize = ed::abstract_cube_mob::kIdSize;

// CubeMobRandomDirectionGoal, CubeMobAttackGoal: their fields.
struct TurnState {
    float degrees;  // chosenDegrees
    i32 next;       // nextRandomizeTime
};
struct AttackState {
    i32 tired;  // growTiredTimer
};

bool has_cube_control(Game::MobTick& t) { return is_a(t.way(), mobs::kClassAbstractCubeMob); }

}  // namespace

// It turns itself, by ten degrees at the most each way.
void CubeCode::look_at(ai::Self& self, double xd, double yd, double zd) {
    const double sd = std::sqrt(xd * xd + zd * zd);
    const float yaw_wanted = static_cast<float>(phys::mth_atan2(zd, xd) * 57.2957763671875) - 90.0f;
    const float pitch_wanted = static_cast<float>(-(phys::mth_atan2(yd, sd) * 57.2957763671875));
    const float pitch = self.pitch + ai::clamp_f(ai::wrap_degrees(pitch_wanted - self.pitch), -10.0f, 10.0f);
    if (std::isfinite(pitch)) self.pitch = phys::clamp_pitch(pitch);  // Entity.setXRot
    const float yaw = self.yaw + ai::clamp_f(ai::wrap_degrees(yaw_wanted - self.yaw), -10.0f, 10.0f);
    if (std::isfinite(yaw)) self.yaw = yaw;  // Entity.setYRot
}

// getMoveControl() - its own, or that of what it steers ("getControlledVehicle() instanceof Mob riding"; a cube steers nothing:
// #non_controlling_rider) - "instanceof CubeMobMoveControl": then CubeMobMoveControl.setWantedMovement, setDirection.
void CubeCode::wants(T& t, double speed_modifier) {
    ai::Mind& way = t.way();
    if (!is_a(way, mobs::kClassAbstractCubeMob)) return;
    way.speed_modifier = speed_modifier;
    way.move_op = ai::kMoveTo;
}
void CubeCode::heads_for(T& t, float yaw, bool aggressive) {
    ai::Mind& way = t.way();
    if (!is_a(way, mobs::kClassAbstractCubeMob)) return;
    CubeOwn& o = own<CubeOwn>(way, mobs::kClassAbstractCubeMob);
    o.yaw = yaw, o.aggressive = aggressive;
}

// ---------------------------------------------------------------------------- how large one is

bool CubeCode::is_cube(u32 type) {
    return type == entity_type::kSlime || type == entity_type::kMagmaCube || type == entity_type::kSulfurCube;
}

i32 CubeCode::size(const Game& g, u32 row) { return static_cast<i32>(g.ents_.shown(row, kIdSize)); }

// getDefaultDimensions: "getType().getDimensions().scale((float) getSize())".
PoseSize CubeCode::scaled(u32 type, i32 size) {
    const entity_type::Info& info = entity_type::kInfo[type];
    const float scale = static_cast<float>(size);
    return {info.width * scale, info.height * scale, info.eye_height * scale};
}
PoseSize CubeCode::box(const Game& g, u32 row) { return scaled(g.ents_.type[row], size(g, row)); }
float CubeCode::scale(const Game& g, u32 row) { return static_cast<float>(size(g, row)); }

// AbstractCubeMob.setSize, Slime's and MagmaCube's (and SulfurCube.setCubeMobHealth). It stands where it stood, whether or not it
// fits there (refreshDimensions: "super.refreshDimensions(); setPos(oldX, oldY, oldZ)").
void CubeCode::set_size(Game& g, u32 row, i32 size, bool heals) {
    const u32 slot = g.ents_.slot[row], type = g.ents_.type[row];
    const i32 actual = std::clamp(size, kMinSize, kMaxSize);  // "Mth.clamp(size, 1, 127)"
    if (g.ents_.set_shown(row, kIdSize, actual)) {
        // onSyncedDataUpdated: "refreshDimensions(); setYRot(yHeadRot); yBodyRot = yHeadRot; if (isInWater() &&
        // random.nextInt(20) == 0) doWaterSplashEffect()" - so one that spawns somewhere looks as its head does (head_as_made),
        // unless it is the smallest.
        g.ents_.yaw[row] = g.ents_.head_yaw[row];
        if (ai::Mind* m = g.mind_of(slot)) m->body_yaw = g.ents_.head_yaw[row];
        if (g.tracker_.viewers(row) == 0) g.tracker_.created_turned(row);
        g.grew_wider(row);
        g.wake(slot);  // (it stands in others, or on nothing, by now)
        if (g.in_water(row) && g.random_int(20) == 0) {
            const double vx = g.ents_.vx[row], vy = g.ents_.vy[row], vz = g.ents_.vz[row];
            const float loud =
                static_cast<float>(std::sqrt(vx * vx * 0.20000000298023224 + vy * vy + vz * vz * 0.20000000298023224));
            g.splash(row, g.ents_.x[row], g.ents_.y[row], g.ents_.z[row], std::min(1.0f, loud * 0.2f));
        }
    }
    const auto set_base = [&](u32 attribute, double value) {
        g.change_attribute(row, attribute, [&](entity::Attributes& at, u32 s) { at.set_base(s, attribute, value); });
    };
    set_base(attr::kMaxHealth, static_cast<double>(type == entity_type::kSulfurCube ? 4 * actual : actual * actual));
    set_base(attr::kMovementSpeed, static_cast<double>(0.2f + 0.1f * static_cast<float>(actual)));
    if (heals) g.set_health(row, g.max_health(row));
    if (type == entity_type::kSulfurCube) return;
    set_base(attr::kAttackDamage, static_cast<double>(actual));
    // "getAttribute(Attributes.ARMOR).setBaseValue((double) (size * 3))": of what it was given, and not of what that is held to.
    if (type == entity_type::kMagmaCube) set_base(attr::kArmor, static_cast<double>(java_mul(size, 3)));
}

u32 CubeCode::make(Game& g, u32 type, double x, double y, double z, i32 size) {
    if (!g.can_spawn(type) || g.ents_.full()) return kNone;
    const u32 slot = g.summon(type, x, y, z, 0.0f);
    const u32 row = g.ents_.by_slot(slot);
    head_as_made(g, row);
    set_size(g, row, size, true);
    g.ents_.yaw[row] = g.random_float() * 360.0f;  // (snapTo turns its body no more than its head)
    g.tracker_.created_as_it_is(row);
    return slot;
}

// ---------------------------------------------------------------------------- AbstractCubeMob: its hooks

// Whoever makes one says how large it is - as it spawns, splits, is read of a tag that names no `Size` -, and vanilla has no way
// that does not: what says nothing is of size one.
void CubeCode::made(Game& g, ai::Mind& m) {
    const u32 row = g.ents_.by_slot(m.slot);
    g.ents_.make_cold(row);  // (its size is its own: ClassHooks::size)
    // CubeMobMoveControl's constructor: "yRot = 180.0f * cubeMob.getYRot() / 3.1415927f", of what LivingEntity's has just turned
    // it to, "random.nextFloat() * 6.2831855f": some way or other, all round. It turns there for as long as no goal says another:
    // what is made in the air - a part of one that died - goes that way until it comes down.
    own<CubeOwn>(m, mobs::kClassAbstractCubeMob).yaw = 180.0f * (g.random_float() * 6.2831855f) / 3.1415927f;
    set_size(g, row, kMinSize, true);
}

// jumpFromGround; and MagmaCube's: "sizeJumpBoostPower = (float) getSize() * 0.1f; setDeltaMovement(movement.x, (double)
// (getJumpPower() + sizeJumpBoostPower), movement.z)", jumpInLiquid(LAVA): "(double) (0.22f + (float) getSize() * 0.05f)".
void CubeCode::body(const Game& g, u32 row, phys::Kind& k) {
    k.hops = true;
    if (g.ents_.type[row] != entity_type::kMagmaCube) return;
    const float its = static_cast<float>(size(g, row));
    k.hop_more = its * 0.1f;
    k.lava_leap = static_cast<double>(0.22f + its * 0.05f);
}

// CubeMobMoveControl.tick: it turns to where it was told to go, all of it. Where a goal wants it to go on - which it does on the
// ticks its goals are looked at, and on no other but in a fluid - it stands on the ground until its jump is due, and is as fast
// as it is in the air alone.
void CubeCode::move_control(T& t) {
    Game& g = t.g;
    ai::Mind& m = t.mind;
    CubeOwn& o = own<CubeOwn>(m, mobs::kClassAbstractCubeMob);
    if (const float yaw = ai::rotlerp(t.self.yaw, o.yaw, 90.0f); std::isfinite(yaw)) t.self.yaw = yaw;  // Entity.setYRot
    t.self.head_yaw = m.body_yaw = t.self.yaw;
    if (m.move_op != ai::kMoveTo) {
        m.steer.zza = 0.0f;
        return;
    }
    m.move_op = ai::kMoveWait;
    ai::set_speed(m, static_cast<float>(m.speed_modifier * t.self.movement_speed));
    if (!t.self.on_ground) return;
    if (o.jump_delay-- > 0) {
        m.steer.xxa = 0.0f, m.steer.zza = 0.0f;
        ai::set_speed(m, 0.0f);
        return;
    }
    // getJumpDelay: "random.nextInt(20) + 10" - MagmaCube's: "super.getJumpDelay() * 4".
    o.jump_delay = static_cast<i32>(t.next_int(20)) + 10;
    if (g.ents_.type[t.row] == entity_type::kMagmaCube) o.jump_delay *= 4;
    if (o.aggressive) o.jump_delay /= 3;
    ai::jump(m);
    // "if (doPlayJumpSound()) playSound(getJumpSound(), getSoundVolume(), getSoundPitch())" - of any that has a size.
    g.mob_play_sound(t.row, jump_sound(g, t.row), 0.4f * static_cast<float>(size(g, t.row)), jump_pitch(g, t.row));
}

// getJumpSound
u32 CubeCode::jump_sound(const Game& g, u32 row) {
    const bool tiny = size(g, row) <= 1;  // isTiny
    switch (g.ents_.type[row]) {
        case entity_type::kMagmaCube: return snd::kEntityMagmaCubeJump;
        case entity_type::kSulfurCube: return tiny ? snd::kEntitySmallSulfurCubeJump : snd::kEntitySulfurCubeJump;
        default: return tiny ? snd::kEntitySlimeJumpSmall : snd::kEntitySlimeJump;
    }
}

// getSoundPitch: "((random.nextFloat() - random.nextFloat()) * 0.2f + 1.0f) * (isTiny() ? 1.4f : 0.8f)".
float CubeCode::jump_pitch(Game& g, u32 row) {
    const float drawn = (g.random_float() - g.random_float()) * 0.2f + 1.0f;
    return drawn * (size(g, row) <= 1 ? 1.4f : 0.8f);
}

// getSquishSound
u32 CubeCode::squish_sound(const Game& g, u32 row) {
    const bool tiny = size(g, row) <= 1;
    switch (g.ents_.type[row]) {
        case entity_type::kMagmaCube: return tiny ? snd::kEntityMagmaCubeSquishSmall : snd::kEntityMagmaCubeSquish;
        case entity_type::kSulfurCube:  // "if (isTiny()) ...; if (hasBodyItem()) return SULFUR_CUBE_BOUNCE; ..."
            return tiny                                ? snd::kEntitySmallSulfurCubeSquish
                   : SulfurCubeCode::has_block(g, row) ? snd::kEntitySulfurCubeBounce
                                                       : snd::kEntitySulfurCubeSquish;
        default: return tiny ? snd::kEntitySlimeSquishSmall : snd::kEntitySlimeSquish;
    }
}

// The tail of tick(): "if (onGround() && !wasOnGround) { ... playSound(getSquishSound(), getSoundVolume(), ((random.nextFloat() -
// random.nextFloat()) * 0.2f + 1.0f) / 0.8f) } ...; wasOnGround = onGround()".
bool CubeCode::after(Game& g, u32 slot, u32 row, ai::Mind& m) {
    CubeOwn& o = own<CubeOwn>(m, mobs::kClassAbstractCubeMob);
    const bool on_ground = g.movers_[slot].body.on_ground;
    if (LIKELY(on_ground == o.was_on_ground)) return false;
    o.was_on_ground = on_ground;
    if (!on_ground) return false;
    const float pitch = ((g.random_float() - g.random_float()) * 0.2f + 1.0f) / 0.8f;
    g.mob_play_sound(row, squish_sound(g, row), 0.4f * static_cast<float>(size(g, row)), pitch);
    return false;
}

// getSoundVolume: "0.4f * (float) getSize()"
float CubeCode::volume(const Game& g, u32 row, float volume) { return volume * static_cast<float>(size(g, row)); }

// finalizeSpawn of a slime and a magma cube - "if (groupData == null) groupData = new AgeableMobGroupData(false)": none of them
// is a young one, and nothing is drawn for that -, then AbstractCubeMob's behind AgeableMob's: setSpawnSize - "sizeScale =
// random.nextInt(3); if (sizeScale < 2 && random.nextFloat() < 0.5f * difficulty.getSpecialMultiplier()) ++sizeScale; setSize(1
// << sizeScale, true)".
void CubeCode::finalize(Game& g, u32 slot, SpawnGroup& group, SpawnReason reason) {
    if (group.kind == SpawnGroup::kNone) group.kind = SpawnGroup::kAgeable, group.baby_chance = 0.0f;
    comes_by_itself(g, slot, reason);
    g.finalize_shared(slot, group, reason);
    const u32 row = g.ents_.by_slot(slot);
    if (row == kNone) return;
    const BlockPos at{floor_int(g.ents_.x[row]), floor_int(g.ents_.y[row]), floor_int(g.ents_.z[row])};
    u32 scale = g.random_int(3);
    if (scale < 2 && g.random_float() < 0.5f * g.special_multiplier(at)) ++scale;
    set_size(g, row, 1 << scale, true);
}

// (Its MoveControl was made of the same draw.)
void CubeCode::head_as_made(Game& g, u32 row) {
    ai::Mind* const m = g.mind_of(g.ents_.slot[row]);
    if (!m) return;
    g.ents_.head_yaw[row] = own<CubeOwn>(*m, mobs::kClassAbstractCubeMob).yaw * 3.1415927f / 180.0f;
    m->body_yaw = 0.0f;
}

// "mob.snapTo(x, y, z, random.nextFloat() * 360.0f, 0.0f)", which turns no head.
void CubeCode::comes_by_itself(Game& g, u32 slot, SpawnReason reason) {
    if (reason != SpawnReason::kNatural && reason != SpawnReason::kChunkGeneration) return;
    const u32 row = g.ents_.by_slot(slot);
    head_as_made(g, row);
    g.tracker_.created_turned(row);
}

// readAdditionalSaveData: "setSize(input.getIntOr("Size", 0) + 1, false); super.readAdditionalSaveData(input); wasOnGround =
// input.getBooleanOr("wasOnGround", false)" - the size first: what the tag says of its attributes is over that, and its health is
// held to what it may have by then.
void CubeCode::loading(Game& g, u32 row, const nbt::Tag& tag) { set_size(g, row, java_add(int_or(tag, "Size", 0), 1), false); }
PoseSize CubeCode::size_to_be(u32 type, const nbt::Tag& tag) {
    return scaled(type, std::clamp(java_add(int_or(tag, "Size", 0), 1), kMinSize, kMaxSize));
}
void CubeCode::loaded(Game&, u32, ai::Mind& m, const nbt::Tag& tag) {
    own<CubeOwn>(m, mobs::kClassAbstractCubeMob).was_on_ground = bool_or(tag, "wasOnGround", false);
}

// addAdditionalSaveData: "putInt("Size", getSize() - 1); putBoolean("wasOnGround", wasOnGround)".
void CubeCode::write(const Game& g, u32 row, const ai::Mind& m, nbt::Writer& w, bool all) {
    const i32 its = size(g, row);
    const bool was_on_ground = own<CubeOwn>(m, mobs::kClassAbstractCubeMob).was_on_ground;
    if (all || its != 1) w.put_int("Size", its - 1);
    if (all || was_on_ground) w.put_byte("wasOnGround", was_on_ground);
}

// remove(reason), before anything of it is gone: "if (!level.isClientSide() && size > 1 && isDeadOrDying())" two to four of half
// its size come of it, each what it was besides (Mob.convertTo: ConversionType.SPLIT_ON_DEATH) - one after the other, a quarter
// of its width to a side. Not of one that leaves with its chunk, or for another dimension: that is setRemoved. (Of a sulfur cube
// it is two, young ones, and none of one that is lit.)
void CubeCode::removed(Game& g, u32 slot, bool leaves) {
    const u32 row = g.ents_.by_slot(slot);
    const i32 its = size(g, row);
    if (LIKELY(leaves || its <= 1 || !(g.health(row) <= 0.0f))) return;
    const u32 type = g.ents_.type[row];
    const double x = g.ents_.x[row], y = g.ents_.y[row], z = g.ents_.z[row];
    const float offset = g.size_of(row).width / 2.0f;
    const i32 half = its / 2;
    const bool sulfur = type == entity_type::kSulfurCube;
    const i32 count = !sulfur                          ? 2 + static_cast<i32>(g.random_int(3))  // getSplitCount
                      : SulfurCubeCode::primed(g, row) ? 0
                                                       : 2;
    const std::string team = Game::Teams::of(g, row);  // (all of them are of it: the first takes it over from the old one)
    for (i32 i = 0; i < count; ++i) {
        const float xd = (static_cast<float>(i % 2) - 0.5f) * offset, zd = (static_cast<float>(i / 2) - 0.5f) * offset;
        if (!g.can_spawn(type) || g.ents_.full()) return;  // ("entityType.create(level(), TRIGGERED)": null, for all of them)
        // SPLIT_ON_DEATH.convert: "rootPassenger.stopRiding()" - the first of those that sit on it, each time - and "if
        // (from.getLeashHolder() != null) from.dropLeash()".
        if (const u32 rider = g.first_passenger(g.ents_.by_slot(slot)); UNLIKELY(rider != kNone)) g.stop_riding(rider);
        g.let_go(slot, true);
        const u32 made = g.summon(type, x + static_cast<double>(xd), y + 0.5, z + static_cast<double>(zd), 0.0f);
        g.convert_common(slot, made, false);
        Game::Teams::hand_on(g, slot, made, team);
        // setUpSplitCube: "cubeMob.setSize(halfSize, true); cubeMob.snapTo(..., random.nextFloat() * 360.0f, 0.0f)"
        const u32 part = g.ents_.by_slot(made);
        head_as_made(g, part);
        set_size(g, part, half, true);
        g.ents_.yaw[part] = g.random_float() * 360.0f;
        if (sulfur) g.set_age(part, Game::baby_start_age(type));  // SulfurCube.setUpSplitCube: "cubeMob.setBaby(true)"
        g.tracker_.created_as_it_is(part);
    }
}

// canDealDamage: "!isTiny() && isEffectiveAi()" - MagmaCube's: "isEffectiveAi()", a sulfur cube's: "return false".
bool CubeCode::may_hurt(const Game& g, u32 row) {
    const u32 type = g.ents_.type[row];
    if (type == entity_type::kSulfurCube || g.no_ai(row)) return false;
    return type == entity_type::kMagmaCube || size(g, row) > 1;
}

// playerTouch: "if (canDealDamage()) dealDamage(player)"
void CubeCode::touched(Game& g, u32 row, u32 pi) {
    if (may_hurt(g, row)) deal_damage(g, row, pi);
}

// push(entity), behind LivingEntity's: "if (entity instanceof IronGolem && canDealDamage()) dealDamage((LivingEntity) entity)".
// It is the one that is pushed: a golem that walks into it is hurt, not one that it hops against.
void CubeCode::pushed(Game& g, u32 row, u32 by) {
    if (g.ents_.type[by] == entity_type::kIronGolem && may_hurt(g, row)) deal_damage(g, row, by);
}

// dealDamage: "if (isAlive() && doTeamsAllowDamage(target) && isWithinMeleeAttackRange(target) && hasLineOfSight(target)) {
// source = damageSources().mobAttack(this); if (target.hurtServer(level, source, getAttackDamage())) {
// playSound(SoundEvents.SLIME_ATTACK, 1.0f, (random.nextFloat() - random.nextFloat()) * 0.2f + 1.0f);
// EnchantmentHelper.doPostAttackEffects(level, target, source); } }"
// - in every tick that it touches, which the target's own cooldown makes one hit of in ten.
void CubeCode::deal_damage(Game& g, u32 row, u32 target) {
    if (!g.alive(row)) return;
    const u32 slot = g.ents_.slot[row];
    ai::Mind* const m = g.mind_of(slot);
    if (!m) return;
    T t = g.tick_of(slot, row, *m, g.kind_of(slot, row));
    if (g.teams_spare(row, target) || !g.within_melee_range(t, target) || !g.has_line_of_sight(t, target)) return;
    // getAttackDamage: "(float) getAttributeValue(ATTACK_DAMAGE)" - MagmaCube's: "super.getAttackDamage() + 2.0f"
    float damage = static_cast<float>(g.ents_.attrs.value(slot, attr::kAttackDamage));
    if (g.ents_.type[row] == entity_type::kMagmaCube) damage = damage + 2.0f;
    entity::DamageSource source;
    source.type = dmg::kMobAttack;
    source.cause = source.direct = slot;
    const entity::Handle victim = g.ents_.handle(target);
    if (!g.hurt(target, source, damage) || (row = g.ents_.by_slot(slot)) == kNone) return;
    const float pitch = (g.random_float() - g.random_float()) * 0.2f + 1.0f;
    g.mob_play_sound(row, snd::kEntitySlimeAttack, 1.0f, pitch);
    const item::ItemStack weapon = g.equipment(row, item::equip::kMainhand);  // (a copy: what follows may move what holds it)
    g.post_attack_effects(victim, source, &weapon);
}

// ---------------------------------------------------------------------------- a slime, a magma cube

// getHurtSound, getDeathSound: "isTiny() ? SLIME_HURT_SMALL : SLIME_HURT" - `sound`, of the tables, is the smallest one's.
u32 CubeCode::hurt_sound(const Game& g, u32 row, const entity::DamageSource&, bool death, u32 sound) {
    if (size(g, row) <= 1) return sound;
    if (g.ents_.type[row] == entity_type::kMagmaCube) return death ? snd::kEntityMagmaCubeDeath : snd::kEntityMagmaCubeHurt;
    return death ? snd::kEntitySlimeDeath : snd::kEntitySlimeHurt;
}

// setSize: "xpReward = actualSize" - which is one in the tables, behind it what Mob's adds for what it holds.
i32 CubeCode::experience(Game& g, u32 row, i32 points) { return points - 1 + size(g, row); }

// MagmaCube.getLightLevelDependentMagicValue: "return 1.0f"
float CubeCode::brightness(const Game&, u32) { return 1.0f; }

// ---------------------------------------------------------------------------- its goals

// CubeMobFloatGoal: in a fluid - "cubeMob.isInLiquid() && ..." - it jumps in four ticks of five, and goes on.
bool CubeCode::float_can_use(T& t, const Row&, void*) { return (t.self.in_water || t.self.in_lava) && has_cube_control(t); }
void CubeCode::float_tick(T& t, const Row&, void*) {
    if (t.next_float() < 0.8f) ai::jump(t.mind);
    wants(t, 1.2);
}

// CubeMobRandomDirectionGoal: with nobody to be after, and something to push off from - "cubeMob.getTarget() == null &&
// (cubeMob.onGround() || cubeMob.isInLiquid() || cubeMob.hasEffect(MobEffects.LEVITATION)) && ..." - it turns some other way
// every two to five seconds.
bool CubeCode::turn_can_use(T& t, const Row&, void*) {
    Game& g = t.g;
    if (g.target_of(t.row, t.mind) != kNone) return false;
    if (!t.self.on_ground && !t.self.in_water && !t.self.in_lava && !g.ents_.effects.has(t.slot, gen::effect::kLevitation))
        return false;
    return has_cube_control(t);
}
void CubeCode::turn_tick(T& t, const Row&, void* state) {
    TurnState& s = *static_cast<TurnState*>(state);
    if (--s.next <= 0) {
        s.next = ai::adjusted_tick_delay(40 + static_cast<i32>(t.next_int(60)), false);
        s.degrees = static_cast<float>(t.next_int(360));
    }
    heads_for(t, s.degrees, false);
}

// CubeMobKeepOnJumpingGoal: it goes on, wherever it is turned - "!cubeMob.isPassenger()".
bool CubeCode::jump_can_use(T& t, const Row&, void*) { return !t.self.rides; }
void CubeCode::jump_tick(T& t, const Row&, void*) { wants(t, 1.0); }

// CubeMobAttackGoal: it turns to whom it is after, for fifteen seconds at a time, and jumps the sooner for it where it can hurt
// them.
bool CubeCode::attack_can_use(T& t, const Row&, void*) {
    Game& g = t.g;
    const u32 target = g.target_of(t.row, t.mind);
    return target != kNone && g.can_attack(t.row, target) && has_cube_control(t);
}
void CubeCode::attack_start(T&, const Row&, void* state) {
    static_cast<AttackState*>(state)->tired = ai::reduced_tick_delay(300);
}
bool CubeCode::attack_can_continue(T& t, const Row&, void* state) {
    Game& g = t.g;
    const u32 target = g.target_of(t.row, t.mind);
    if (target == kNone || !g.can_attack(t.row, target)) return false;
    return --static_cast<AttackState*>(state)->tired > 0;
}
void CubeCode::attack_tick(T& t, const Row&, void*) {
    Game& g = t.g;
    if (const u32 target = g.target_of(t.row, t.mind); target != kNone) {
        const double eyes = g.ents_.y[target] + static_cast<double>(g.size_of(target).eyes);
        look_at(t.self, g.ents_.x[target] - t.self.x, eyes - t.self.eye_y(), g.ents_.z[target] - t.self.z);
    }
    heads_for(t, t.self.yaw, may_hurt(g, t.row));
}

constinit const GoalOps kGoalOpsCubeMobFloat = {
    .can_use = CubeCode::float_can_use, .tick = CubeCode::float_tick, .made = Goals::float_made};
constinit const GoalOps kGoalOpsCubeMobRandomDirection = {
    .can_use = CubeCode::turn_can_use, .tick = CubeCode::turn_tick, .state_size = sizeof(TurnState)};
constinit const GoalOps kGoalOpsCubeMobKeepOnJumping = {.can_use = CubeCode::jump_can_use, .tick = CubeCode::jump_tick};
constinit const GoalOps kGoalOpsCubeMobAttack = {.can_use = CubeCode::attack_can_use,
                                                 .can_continue = CubeCode::attack_can_continue,
                                                 .start = CubeCode::attack_start,
                                                 .tick = CubeCode::attack_tick,
                                                 .state_size = sizeof(AttackState)};

// Of the players a slime and a magma cube look for: "Math.abs(target.getY() - getY()) <= 4.0".
bool kSelectFnNearItsHeight(const Game::MobTick& t, u32 who) { return CubeCode::near_its_height(t, who); }
bool CubeCode::near_its_height(const T& t, u32 who) { return std::fabs(t.g.ents_.y[who] - t.self.y) <= 4.0; }

constinit const ClassHooks kHooksAbstractCubeMob = {.move_control = CubeCode::move_control,
                                                    .after = CubeCode::after,
                                                    .volume = CubeCode::volume,
                                                    .removed = CubeCode::removed,
                                                    .touched = CubeCode::touched,
                                                    .pushed = CubeCode::pushed,
                                                    .made = CubeCode::made,
                                                    .finalize = CubeCode::finalize,
                                                    .size = CubeCode::box,
                                                    .size_to_be = CubeCode::size_to_be,
                                                    .scale = CubeCode::scale,
                                                    .body = CubeCode::body,
                                                    .loading = CubeCode::loading,
                                                    .loaded = CubeCode::loaded,
                                                    .write = CubeCode::write};
constinit const ClassHooks kHooksSlime = {.hurt_sound = CubeCode::hurt_sound, .experience = CubeCode::experience};
constinit const ClassHooks kHooksMagmaCube = {
    .hurt_sound = CubeCode::hurt_sound, .experience = CubeCode::experience, .brightness = CubeCode::brightness};

}  // namespace server
