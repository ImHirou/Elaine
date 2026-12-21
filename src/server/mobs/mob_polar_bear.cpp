// SPDX-License-Identifier: GPL-3.0-or-later
// A polar bear (docs/conventions/mob-ai.md, "A class's own code"): an animal that is neutral - it lets a player be until
// the player hurts it or comes near a cub of its kind - that stands up and growls before it hits, and whose cub, hurt,
// runs and calls the grown ones.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   PolarBear (tick, playWarningSound, setStanding; its three goals: PolarBearMeleeAttackGoal.checkAndPerformAttack and
//     stop, PolarBearHurtByTargetGoal.start and alertOther, PolarBearAttackPlayersGoal.canUse and getFollowDistance) -
//     and elsewhere: getAmbientSound (Game::ambient_sound), finalizeSpawn (Game::finalize_animal: the cubs of a herd),
//     add / readAdditionalSaveData (write_anger_tag, anger_loaded - save/entity_tags.cpp, save/saved_tags.cpp), the
//     PanicGoal of its lambda (goals_idle.cpp), its fox target's lambda (goals_target.cpp: kSelectGrown);
//   its anger is NeutralMob's (server/mobs/mob_enderman.cpp), as an enderman's is.
//
// What is NOT here:
//   * its footsteps (playStepSound: no mob's are heard yet);
//   * the game rule universal_anger: as it is made, off (ResetUniversalAngerTargetGoal never runs);
//   * TargetGoal.mustReach of its two goals that are made with it: only TargetGoal.canAttack asks it, which of a
//     polar bear's goals only a HurtByTargetGoal calls (elsewhere OwnerHurtByTargetGoal and OwnerHurtTargetGoal) - and
//     a polar bear's is made without it. It changes nothing in vanilla either.
#include "server/mobs/goals.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace cold = entity::cold;
namespace ed = proto::gen::entity_data;

namespace {

constexpr u32 kNone = entity::kNone;

// getEntitiesOfClass(PolarBear.class, ...): no class is below it.
constexpr unsigned short kPolarBears[] = {proto::gen::entity_type::kPolarBear};

ALWAYS_INLINE double distance_sqr(const ai::Self& self, double x, double y, double z) {
    const double dx = self.x - x, dy = self.y - y, dz = self.z - z;
    return dx * dx + dy * dy + dz * dz;
}

}  // namespace

// PolarBear.setStanding: DATA_STANDING_ID, which its client stands it up by.
void Game::set_standing(u32 row, bool standing) { ents_.set_monster(row, cold::kStanding, standing, ed::polar_bear::kStanding); }

// PolarBear.playWarningSound: "if (warningSoundTicks <= 0) { makeSound(SoundEvents.POLAR_BEAR_WARNING); warningSoundTicks =
// 40; }" - once in two seconds at the most.
void Game::polar_bear_warning(u32 row, ai::Mind& m) {
    PolarBearOwn& o = own<PolarBearOwn>(m, mobs::kClassPolarBear);
    if (o.warning_sound_ticks > 0) return;
    make_sound(row, gen::sound::kEntityPolarBearWarning);
    o.warning_sound_ticks = 40;
}

// PolarBear.tick, behind the rest of its tick (super.tick()): the warning's count goes down, and then
// NeutralMob.updatePersistentAnger(level, true). (Its stand animation is its client's.) Asked at the end of its thought,
// which is where nothing that follows in its tick changes whom it is after.
void Game::polar_bear_step(MobTick& t) {
    PolarBearOwn& o = own<PolarBearOwn>(t.mind, mobs::kClassPolarBear);
    if (o.warning_sound_ticks > 0) --o.warning_sound_ticks;
    update_persistent_anger(t.row, t.mind, true);
}

// PolarBear.addAdditionalSaveData, behind Animal's: "addPersistentAngerSaveData(output)". (Read back by
// read_entity_tag and anger_loaded: save/entity_tags.cpp.)
void Game::write_polar_bear_tag(u32 row, nbt::Writer& w, bool all) const {
    const ai::Mind* m = mind_of(ents_.slot[row]);
    if (m && is_a(*m, mobs::kClassPolarBear)) write_anger_tag(*m, w, all);
}

// PolarBear.PolarBearMeleeAttackGoal.checkAndPerformAttack, in the place of MeleeAttackGoal's (goals_attack.cpp asks the
// row's kind): within reach and in sight when it may, it hits - with no swing of its arm - and is down on all fours
// again; nearer than three blocks and the target's width it stands up for the last ten ticks before its blow is due,
// and is heard; farther, its blow waits a whole second from now.
void Goals::polar_bear_attack(T& t, i32& until_attack, u32 target) {
    Game& g = t.g;
    // canPerformAttack: "isTimeToAttack() && mob.isWithinMeleeAttackRange(target) && sensing.hasLineOfSight(target)"
    if (until_attack <= 0 && g.within_melee_range(t, target) && g.sees(t, target)) {
        until_attack = 20;  // resetAttackCooldown: adjustedTickDelay(20) of a goal that asks for every tick
        g.mob_attack(t, target);
        if (t.row == kNone) return;
        g.set_standing(t.row, false);
        return;
    }
    // "distanceToSqr(target) < (double)((target.getBbWidth() + 3.0f) * (target.getBbWidth() + 3.0f))" - in floats
    const float within = g.size_of(target).width + 3.0f;
    if (distance_sqr(t.self, g.ents_.x[target], g.ents_.y[target], g.ents_.z[target]) < static_cast<double>(within * within)) {
        if (until_attack <= 0) {  // isTimeToAttack
            g.set_standing(t.row, false);
            until_attack = 20;
        }
        if (until_attack <= 10) {  // "getTicksUntilNextAttack() <= 10"
            g.set_standing(t.row, true);
            g.polar_bear_warning(t.row, t.mind);
        }
    } else {
        until_attack = 20;
        g.set_standing(t.row, false);
    }
}

// PolarBear.PolarBearHurtByTargetGoal.start: HurtByTargetGoal's (made with no setAlertOthers) - and of a cub,
// "alertOthers(); stop()": the grown polar bears about it (alertOther: "other instanceof PolarBear && !other.isBaby()")
// are after whom hurt it, and the cub itself is after nobody.
void Goals::polar_bear_hurt_by_start(T& t, const Row& row, void* state) {
    hurt_by_start(t, row, state);
    Game& g = t.g;
    if (g.age_of(t.row) >= 0) return;
    if (const u32 by = g.last_hurt_by_mob(t.row); by != kNone) g.alert_others(t, kPolarBears, by, true);
    target_stop(t, row, state);
}

// PolarBear.PolarBearAttackPlayersGoal.canUse: not of a cub; NearestAttackableTargetGoal's - a player within half its
// follow range (getFollowDistance: "super.getFollowDistance() * 0.5"; goals_target.cpp halves it for this kind), one
// look in ten - and then only with a cub of its kind about it: "getEntitiesOfClass(PolarBear.class,
// getBoundingBox().inflate(8.0, 4.0, 8.0))", any of them a baby.
bool Goals::polar_bear_attack_players_can_use(T& t, const Row& row, void* state) {
    Game& g = t.g;
    if (g.age_of(t.row) < 0) return false;
    if (!nearest_target_can_use(t, row, state)) return false;
    if (LIKELY(g.count_of_types(kPolarBears) <= 1)) return false;  // (itself, grown)
    world::Aabb area = world::entity_box(t.self.x, t.self.y, t.self.z, t.self.width, t.self.height);
    area.min[0] -= 8.0, area.max[0] += 8.0, area.min[1] -= 4.0, area.max[1] += 4.0, area.min[2] -= 8.0, area.max[2] += 8.0;
    bool cub = false;
    const auto look = [&](u32 slot) {
        if (cub) return;
        const u32 other = g.ents_.by_slot(slot);
        if (other == kNone || g.ents_.type[other] != proto::gen::entity_type::kPolarBear) return;
        if (!world::intersects(area, g.box_of(other))) return;
        cub = g.age_of(other) < 0;
    };
    const double reach = static_cast<double>(std::max(g.push_half_width_, g.still_half_width_));
    const i32 x0 = g.push_cell_of(area.min[0] - reach), z0 = g.push_cell_of(area.min[2] - reach);
    const i32 x1 = g.push_cell_of(area.max[0] + reach), z1 = g.push_cell_of(area.max[2] + reach);
    g.push_grid_.for_each(x0, z0, x1, z1, look);
    g.still_grid_.for_each(x0, z0, x1, z1, look);
    return cub;
}

}  // namespace server
