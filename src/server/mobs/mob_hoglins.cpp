// SPDX-License-Identifier: GPL-3.0-or-later
// The zoglin, and what it has of HoglinBase (net.minecraft.world.entity.monster.Zoglin, monster.hoglin.HoglinBase,
// 26.3): the first mob that fights with a Brain. Its brain's rows are generated (gen_brains.BRAINS); what is its
// class's own is here, each function named for the method it follows:
//   Zoglin.updateActivity (customServerAiStep, behind its brain's tick)   FIGHT while it is after somebody, else
//                                                                         IDLE; angry when a fight begins
//   Zoglin.doHurtTarget, HoglinBase.hurtAndThrowTarget, throwTarget       its blow, and where that throws
//   Zoglin.hurtServer                                                     who hurt it, it is after
//   Zoglin.blockedByItem                                                  a shield that kept it off is thrown too
//   Zoglin.finalizeSpawn, setBaby, getAmbientSound, IsBaby
//
// What is NOT here:
//   * attackAnimationRemainingTicks: a client's (it is told with the entity event of the blow);
//   * the hoglin and the piglins, whose brains are not built (docs/conventions/mob-ai.md, "The Brain").
#include <cmath>

#include "server/mobs/behaviors.hpp"

#include "phys/mth.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace attr = entity::attr;
namespace cold = entity::cold;
namespace dmg = proto::gen::damage;
namespace ed = proto::gen::entity_data;

// customServerAiStep, behind "getBrain().tick(level, this)": updateActivity.
void Game::zoglin_step(MobTick& t) {
    ai::Brain& b = *t.brain;
    const ai::BrainDef& d = *t.def;
    const u8 old = ai::active_non_core(b);
    // "brain.setActiveActivityToFirstValid(ImmutableList.of(Activity.FIGHT, Activity.IDLE))"
    ai::set_active_to_first_valid(b, d, {d.type->update, d.type->update_count});
    if (ai::active_non_core(b) == mobs::kActivityFight && old != mobs::kActivityFight)
        make_sound(t.row, gen::sound::kEntityZoglinAngry);  // playAngrySound
    set_aggressive(t.row, ai::has_memory(b, d, mobs::kMemoryAttackTarget));
}

// HoglinBase.throwTarget(body, target): thrown away from it by what its ATTACK_KNOCKBACK has over the target's
// KNOCKBACK_RESISTANCE - by a part of it that is drawn, a little to a side that is drawn, and up by another part.
// (The side is "yRot(horizontalPushAngle)": an angle in degrees handed to what takes radians - as vanilla does.)
void Game::hoglin_throw(u32 row, u32 target) {
    const double power = ents_.attrs.value(ents_.slot[row], attr::kAttackKnockback) -
                         ents_.attrs.value(ents_.slot[target], attr::kKnockbackResistance);
    if (!(power > 0.0)) return;
    const double xd = ents_.x[target] - ents_.x[row], zd = ents_.z[target] - ents_.z[row];
    const float angle = static_cast<float>(static_cast<i32>(random_int(21)) - 10);
    const double horizontal = power * static_cast<double>(random_float() * 0.5f + 0.2f);
    // "new Vec3(xd, 0, zd).normalize().scale(horizontalScale).yRot(horizontalPushAngle)"
    const double length = std::sqrt(xd * xd + 0.0 * 0.0 + zd * zd);
    const double nx = length < 9.999999747378752E-6 ? 0.0 : xd / length, nz = length < 9.999999747378752E-6 ? 0.0 : zd / length;
    const double sx = nx * horizontal, sz = nz * horizontal;
    const double c = static_cast<double>(phys::mth_cos(static_cast<double>(angle)));
    const double s = static_cast<double>(phys::mth_sin(static_cast<double>(angle)));
    const double vertical = power * static_cast<double>(random_float()) * 0.5;
    mark_hurt(target);  // "target.syncVelocity = true" (and what a player stands with: Game::mark_hurt)
    push(target, sx * c + sz * s, vertical, sz * c - sx * s);
}

// Zoglin.doHurtTarget(level, target): the blow is shown and heard, and is HoglinBase.hurtAndThrowTarget - a grown
// one's damage is half its ATTACK_DAMAGE and a draw below the whole of it, as a mob's attack; a hit that came
// through sets off what enchantments do about one, and a grown one throws what it hit. True: it came through.
bool Game::zoglin_attack(MobTick& t, u32 target) {
    if (!living(target)) return false;
    const u32 slot = t.slot;
    const entity::Handle victim = ents_.handle(target);
    entity_event(t.row, 4);
    make_sound(t.row, gen::sound::kEntityZoglinAttack);
    const float attack = static_cast<float>(ents_.attrs.value(slot, attr::kAttackDamage));
    const bool baby = baby_zombie(t.row);
    float damage = attack;
    if (!baby && static_cast<i32>(attack) > 0)
        damage = attack / 2.0f + static_cast<float>(random_int(static_cast<u32>(static_cast<i32>(attack))));
    DamageSource source;
    source.type = dmg::kMobAttack;
    source.cause = source.direct = slot;
    const ItemStack weapon = equipment(t.row, item::equip::kMainhand);  // (DamageSource.getWeaponItem: what it holds)
    const bool was_hurt = hurt(target, source, damage);
    if (UNLIKELY((t.row = ents_.by_slot(slot)) == kNone)) return was_hurt;
    if (!was_hurt) return false;
    post_attack_effects(victim, source, &weapon);  // EnchantmentHelper.doPostAttackEffects
    if (UNLIKELY((t.row = ents_.by_slot(slot)) == kNone)) return true;
    if (!baby && (target = ents_.resolve(victim)) != kNone) hoglin_throw(t.row, target);
    return true;
}

// Zoglin.hurtServer, behind LivingEntity's, of a hit that came through: what lives and is behind it - if it may
// be attacked, and is not much further off than the one it is after already
// (BehaviorUtils.isOtherTargetMuchFurtherAwayThanCurrentAttackTarget(this, attacker, 4.0)) - it is after now, for
// two hundred ticks (setAttackTarget).
void Game::zoglin_hurt(u32 row, const DamageSource& source) {
    ai::Mind* mind = mind_of(ents_.slot[row]);
    ai::Brain* b = mind ? brain_of(*mind) : nullptr;
    if (!b || source.cause == entity::kNoEntity) return;
    const u32 attacker = ents_.by_slot(source.cause);
    if (attacker == kNone || !living(attacker) || !can_attack(row, attacker)) return;
    const ai::BrainDef& d = brain_def(b->def);
    if (const ai::Memory* now = ai::memory_of(*b, d, mobs::kMemoryAttackTarget)) {
        if (const u32 current = ents_.resolve(now->v.entity); current != kNone) {
            const auto distance = [&](u32 to) {
                const double dx = ents_.x[row] - ents_.x[to], dy = ents_.y[row] - ents_.y[to], dz = ents_.z[row] - ents_.z[to];
                return dx * dx + dy * dy + dz * dz;
            };
            if (distance(attacker) > distance(current) + 4.0 * 4.0) return;
        }
    }
    ai::erase_memory(*b, d, mobs::kMemoryCantReachWalkTargetSince);
    ai::set_entity(*b, d, mobs::kMemoryAttackTarget, ents_.handle(attacker), 200);
    wake(ents_.slot[row]);
}

// Zoglin.setBaby: DATA_BABY_ID - a client makes it small - and one that is made a baby hits for half a point
// ("getAttribute(ATTACK_DAMAGE).setBaseValue(0.5)": one that is made grown again keeps that).
void Game::set_baby_zoglin(u32 row, bool baby) {
    ents_.set_monster(row, cold::kBabyZombie, baby, ed::zoglin::kBaby);
    if (baby)
        change_attribute(row, attr::kAttackDamage,
                         [](entity::Attributes& at, u32 s) { at.set_base(s, attr::kAttackDamage, 0.5); });
    wake(ents_.slot[row]);
}

}  // namespace server
