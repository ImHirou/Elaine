# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: the witch, the ravager and the pillager (server/mobs/mob_witch.cpp, mob_ravager.cpp, mob_pillager.cpp).

What they are for being raiders is gen_mobs.PORTED_MOBS' (Raider, PatrollingMonster, AbstractIllager) and gen_raids.py's: what one
celebrates with, who may lead, what a late wave gives it (docs/conventions/raids.md).
"""
from __future__ import annotations

from gen_mobs import ENTITY, RAIDER_GOALS

MONSTER = ENTITY + "monster."

# Whom a ravager is after of the villagers: "!target.isBaby()" (lambda$registerGoals$0).
SELECTORS = {"Ravager: grown": "kSelectRavagerPrey"}

CLASSES = {
    "Witch": {
        "class": MONSTER + "Witch", "hooks": True,
        "ambient": "entity.witch.ambient",
        "goals": RAIDER_GOALS + [
            ("goal", 1, "FloatGoal", "", {}),
            ("goal", 2, "RangedAttackGoal", "1, 60, 10.0f", {"speed": 1.0, "interval": 60, "radius": 10.0}),
            ("goal", 2, "WaterAvoidingRandomStrollGoal", "1", {"speed": 1.0}),
            ("goal", 3, "LookAtPlayerGoal", "Player.class, 8.0f", {"distance": 8.0}),
            ("goal", 3, "RandomLookAroundGoal", "", {}),
            ("target", 1, "HurtByTargetGoal", "Raider.class", {"alert": False, "ignores": "Raider"}),
            # ("super(mob, targetClass, 500, mustSee, false, subselector)": goals_raid.cpp has the selector)
            ("target", 2, "NearestHealableRaiderTargetGoal", "Raider.class, 1, &Witch.lambda$registerGoals$0[this]",
             {"target": "Raider", "interval": 500, "must_see": True}),
            ("target", 3, "NearestAttackableWitchTargetGoal", "Player.class, 10, 1, 0, null",
             {"target": "Player", "interval": 10, "must_see": True}),
        ],
        "lambdas": {"lambda$registerGoals$0": ["if (!this.hasActiveRaid()) goto L21;", "if (target.is(EntityTypes.WITCH)) goto L21;",
                                               "goto L22;  // carrying 1"]},
        "declares": {
            "registerGoals": "ported", "defineSynchedData": "ported", "getAmbientSound": "engine", "getHurtSound": "elsewhere",
            "getDeathSound": "elsewhere", "setUsingItem": "ported", "isDrinkingPotion": "ported", "createAttributes": "engine",
            "aiStep": "ported", "getCelebrateSound": "ported", "handleEntityEvent": "client",
            "getDamageAfterMagicAbsorb": "ported",      # (Game::after_magic)
            "performRangedAttack": "ported", "rangedAttackUncertainty": "ported",
            "applyRaidBuffs": "ported", "canBeLeader": "ported",        # (nothing; no: raids.cpp, gen_raids.py)
        },
    },
    "Ravager": {
        "class": MONSTER + "Ravager", "hooks": True,
        "ambient": "entity.ravager.ambient", "max_head_y": 45,
        "saves": ["AttackTick", "StunTick", "RoarTick"],
        "goals": RAIDER_GOALS + [
            ("goal", 0, "FloatGoal", "", {}),
            ("goal", 4, "MeleeAttackGoal", "1, 1", {"speed": 1.0, "follow_unseen": True}),
            ("goal", 5, "WaterAvoidingRandomStrollGoal", "0.4d", {"speed": 0.4}),
            ("goal", 6, "LookAtPlayerGoal", "Player.class, 6.0f", {"distance": 6.0}),
            ("goal", 10, "LookAtPlayerGoal", "Mob.class, 8.0f", {"distance": 8.0, "of": "Mob"}),
            ("target", 2, "HurtByTargetGoal", "Raider.class .setAlertOthers()", {"alert": True, "ignores": "Raider"}),
            ("target", 3, "NearestAttackableTargetGoal", "Player.class, 1", {"target": "Player", "must_see": True}),
            ("target", 4, "NearestAttackableTargetGoal", "AbstractVillager.class, 1, &Ravager.lambda$registerGoals$0",
             {"target": "AbstractVillager", "must_see": True, "selector": "Ravager: grown"}),
            ("target", 4, "NearestAttackableTargetGoal", "IronGolem.class, 1", {"target": "IronGolem", "must_see": True}),
        ],
        "lambdas": {"lambda$registerGoals$0": ["if (target.isBaby()) goto L11;", "goto L12;  // carrying 1"]},
        "declares": {
            "registerGoals": "ported", "updateControlFlags": "ported", "createAttributes": "engine", "addAdditionalSaveData": "ported",
            "readAdditionalSaveData": "ported", "getCelebrateSound": "ported", "getMaxHeadYRot": "engine", "aiStep": "ported",
            # (three draws for a particle, which a server's level throws away)
            "stunEffect": "client",
            "isImmobile": "ported", "hasLineOfSight": "ported", "blockedByItem": "ported", "roar": "ported",
            "applyRoarKnockbackClient": "client", "strongKnockback": "ported", "handleEntityEvent": "client",
            "addRoarParticleEffects": "client", "getAttackTick": "client", "getStunnedTick": "client", "getRoarTick": "client",
            "doHurtTarget": "ported", "getAmbientSound": "engine", "getHurtSound": "elsewhere", "getDeathSound": "elsewhere",
            "playStepSound": "engine", "checkSpawnObstruction": "elsewhere",
            "applyRaidBuffs": "ported", "canBeLeader": "ported",        # (nothing; no: raids.cpp, gen_raids.py)
            "getAttackBoundingBox": "ported",
        },
    },
    "Pillager": {
        "class": MONSTER + "illager.Pillager", "hooks": True,
        "ambient": "entity.pillager.ambient", "walk_value": "none", "saves": ["Inventory"],
        "goals": RAIDER_GOALS + [
            ("goal", 0, "FloatGoal", "", {}),
            ("goal", 1, "AvoidEntityGoal", "Creaking.class, 8.0f, 1, 1.2d", {"avoid": "Creaking", "distance": 8.0, "walk": 1.0, "sprint": 1.2}),
            ("goal", 2, "Raider$HoldGroundAttackGoal", "10.0f", {"radius": 10.0}),
            ("goal", 3, "RangedCrossbowAttackGoal", "1, 8.0f", {"speed": 1.0, "radius": 8.0}),
            ("goal", 8, "RandomStrollGoal", "0.6d", {"speed": 0.6}),
            ("goal", 9, "LookAtPlayerGoal", "Player.class, 15.0f, 1", {"distance": 15.0, "probability": 1.0}),
            ("goal", 10, "LookAtPlayerGoal", "Mob.class, 15.0f", {"distance": 15.0, "of": "Mob"}),
            ("target", 1, "HurtByTargetGoal", "Raider.class .setAlertOthers()", {"alert": True, "ignores": "Raider"}),
            ("target", 2, "NearestAttackableTargetGoal", "Player.class, 1", {"target": "Player", "must_see": True}),
            # (it need not see a villager)
            ("target", 3, "NearestAttackableTargetGoal", "AbstractVillager.class, 0", {"target": "AbstractVillager", "must_see": False}),
            ("target", 3, "NearestAttackableTargetGoal", "IronGolem.class, 1", {"target": "IronGolem", "must_see": True}),
        ],
        "declares": {
            "registerGoals": "ported", "createAttributes": "engine", "defineSynchedData": "ported", "canUseNonMeleeWeapon": "ported",
            "isChargingCrossbow": "client", "setChargingCrossbow": "ported", "onCrossbowAttackPerformed": "ported",
            "getPreferredWeaponType": "ported", "addAdditionalSaveData": "ported", "getArmPose": "client",
            "readAdditionalSaveData": "ported", "getWalkTargetValue": "engine", "getMaxSpawnClusterSize": "elsewhere",
            "finalizeSpawn": "ported", "populateDefaultEquipmentSlots": "ported", "enchantSpawnedWeapon": "ported",
            "getAmbientSound": "engine", "getDeathSound": "elsewhere", "getHurtSound": "elsewhere", "performRangedAttack": "ported",
            "getInventory": "ported", "pickUpItem": "ported",
            "wantsItem": "left out: a white banner in a raid, which is a BannerItem and has gone to super.pickUpItem by then: never asked",
            "getSlot": "left out: /item and /loot do not reach what an entity carries",
            "applyRaidBuffs": "ported", "getCelebrateSound": "ported",      # (raids.cpp, gen_raids.py)
        },
    },
}


def emit(j) -> str:
    potions = j.static_regs["minecraft:potion"]["entries"]

    def potion(name: str) -> str:
        return f"inline constexpr unsigned k{''.join(p.capitalize() for p in name.split('_'))} = {potions['minecraft:' + name]['protocol_id']};\n"

    return ("// The potions of minecraft:potion that a witch drinks, and those that she throws.\n"
            + "".join(potion(n) for n in ("water_breathing", "fire_resistance", "healing", "swiftness",
                                          "regeneration", "slowness", "poison", "weakness", "harming"))
            + j.ids("kRaidersTag", j.tag("entity_type", "raiders"), "#raiders: who may ride a ravager and leave it its own mind")
            + j.ids("kPillagerPreferredWeapons", j.tag("item", "pillager_preferred_weapons"), "#pillager_preferred_weapons"))
