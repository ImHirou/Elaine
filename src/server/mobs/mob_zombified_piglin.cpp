// SPDX-License-Identifier: GPL-3.0-or-later
// A zombified piglin (docs/conventions/mob-ai.md, "A class's own code"): a zombie of the nether that is neutral - it
// lets a player be until the player hurts it, and then it and its kind about it are after that player.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   ZombifiedPiglin (setTarget, customServerAiStep, maybePlayFirstAngerSound, playAngerSound, maybeAlertOthers;
//     alertOthers is HurtByTargetGoal's walk: Game::alert_others) - and elsewhere: getAmbientSound (Game::ambient_sound),
//     isPreventingPlayerRest (beds.cpp), populateDefaultEquipmentSlots and randomizeReinforcementsChance
//     (Game::finalize_monster, zombie_attributes), add / readAdditionalSaveData (write_monster_tag, monster_loaded);
//   its anger is NeutralMob's (server/mobs/mob_enderman.cpp), as an enderman's is.
//
// What is NOT here:
//   * what one made with a golden spear does with it (SpearUseGoal: a row that never runs);
//   * the enchantment Mob.populateDefaultEquipmentEnchantments may put on what it is made holding: the draw that
//     decides it is made, the enchantment is not;
//   * Zombie's reinforcements (hurtServer, on hard: a draw against its chance - not here). Its base chance is nought
//     (randomizeReinforcementsChance), but a leader's bonus (Zombie.handleAttributes: "nextFloat() < special * 0.05f",
//     leader_zombie_bonus of 0.5 to 0.75) is put on it as on a zombie (zombie_attributes) - a chance nothing asks yet;
//   * what it picks up (wantsToPickUp), a pig struck by lightning (no lightning), a portal that makes one
//     (NetherPortalBlock.randomTick: portal_blocks.cpp);
//   * the game rule universal_anger: as it is made, off (ResetUniversalAngerTargetGoal never runs).
#include "server/mobs/goals.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace cold = entity::cold;
namespace attr = entity::attr;

namespace {

constexpr u32 kNone = entity::kNone;

// ZombifiedPiglin.SPEED_MODIFIER_ATTACKING: "new AttributeModifier(Identifier.withDefaultNamespace("attacking"), 0.05,
// ADD_VALUE)".
constexpr std::string_view kAttacking = "minecraft:attacking";
constexpr double kAttackingSpeed = 0.05;

// getEntitiesOfClass(ZombifiedPiglin.class, ...): no class is below it.
constexpr unsigned short kOwnKind[] = {proto::gen::entity_type::kZombifiedPiglin};

}  // namespace

// ZombifiedPiglin.setTarget(target), before Mob's: one that was after nobody and is given somebody is heard to be
// angry within a second (FIRST_ANGER_SOUND_DELAY: TimeUtil.rangeOfSeconds(0, 1), UniformInt.of(0, 20)) and calls its
// kind in four to six (ALERT_INTERVAL: UniformInt.of(80, 120)) - "Mth.randomBetweenInclusive", by whom getTarget
// names: one that may no longer be attacked is nobody.
void Game::zombified_piglin_set_target(u32 row, ai::Mind& m, u32 target) {
    if (target == kNone || target_of(row, m) != kNone) return;
    ZombifiedPiglinOwn& o = own<ZombifiedPiglinOwn>(m, mobs::kClassZombifiedPiglin);
    o.first_anger_sound_in = static_cast<i32>(random_int(21));
    o.until_next_alert = 80 + static_cast<i32>(random_int(41));
}

// ZombifiedPiglin.customServerAiStep: while it is angry one that is no baby is faster by 0.05 (a transient modifier),
// and it is heard to be angry once (maybePlayFirstAngerSound); at ease the modifier goes. Then
// NeutralMob.updatePersistentAnger(level, true), and while it is after somebody it calls its kind to them every four to six
// seconds - when it sees them then (maybeAlertOthers). Mob's own is nothing.
void Game::zombified_piglin_step(MobTick& t) {
    ZombifiedPiglinOwn& o = own<ZombifiedPiglinOwn>(t.mind, mobs::kClassZombifiedPiglin);
    if (angry(o.anger)) {
        if (!ents_.monster(t.row, cold::kBabyZombie) && !ents_.attrs.has_modifier(t.slot, attr::kMovementSpeed, kAttacking))
            change_attribute(t.row, attr::kMovementSpeed, [](entity::Attributes& a, u32 s) {
                a.add_modifier(s, attr::kMovementSpeed, entity::make_modifier(kAttacking, kAttackingSpeed, attr::kAddValue),
                               false);
            });
        // playAngerSound: "playSound(SoundEvents.ZOMBIFIED_PIGLIN_ANGRY, getSoundVolume() * 2, getVoicePitch() * 1.8f)"
        if (o.first_anger_sound_in > 0 && --o.first_anger_sound_in == 0)
            make_sound(t.row, gen::sound::kEntityZombifiedPiglinAngry, 2.0f, 1.8f);
    } else if (UNLIKELY(ents_.attrs.has_modifier(t.slot, attr::kMovementSpeed, kAttacking))) {
        change_attribute(t.row, attr::kMovementSpeed,
                         [](entity::Attributes& a, u32 s) { a.remove_modifier(s, attr::kMovementSpeed, kAttacking); });
    }
    update_persistent_anger(t.row, t.mind, true);
    if (const u32 target = target_of(t.row, t.mind); target != kNone) {
        if (o.until_next_alert > 0) {
            --o.until_next_alert;
        } else {
            // "if (getSensing().hasLineOfSight(getTarget())) alertOthers()": the others are after getTarget() too.
            if (sees(t, target)) alert_others(t, kOwnKind, target);
            o.until_next_alert = 80 + static_cast<i32>(random_int(41));
        }
    }
    // (The move control behind this asks its speed: as it is now.)
    t.self.movement_speed = ents_.attrs.value(t.slot, attr::kMovementSpeed);
}

}  // namespace server
