# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: the axolotl (tools/mcgen/mobs/__init__.py says what a family has; server/mobs/mob_axolotl.cpp is its code).

It walks and swims along one path, hunts what lives in the water, plays dead when it is hurt there, and helps who helps it."""
from __future__ import annotations

from gen_brains import A, ENTITY, P, R, b, gate, run_one

AXOLOTL = ENTITY + "animal.axolotl."

CLASSES = {
    "Axolotl": {
        "class": AXOLOTL + "Axolotl", "hooks": True,
        # ("isInWater() ? AXOLOTL_IDLE_WATER : AXOLOTL_IDLE_AIR": the `ambient` hook has the other.)
        "ambient": "entity.axolotl.idle_air",
        "ambient_lines": ["if (!this.isInWater()) goto L13;", "goto L16;  // carrying SoundEvents.AXOLOTL_IDLE_WATER"],
        "food": "#axolotl_food", "offspring": "axolotl", "baby": (0.375, 0.21, 0.09375), "walk_value": "none",
        "stays": False,     # (its `stays` hook: whoever was in a bucket, or has a name)
        "max_head_x": 1, "max_head_y": 1, "nav": "amphibious",
        # (Both controls are the smooth ones, and a question before them: whether it plays dead.)
        "smooth_swim": (85, 10, 0.1, 0.5, False), "move_control": "Axolotl$AxolotlMoveControl",
        "smooth_look": 20, "look_control": "Axolotl$AxolotlLookControl",
        "declares": {
            "getWalkTargetValue": "engine", "defineSynchedData": "ported", "addAdditionalSaveData": "elsewhere",
            "readAdditionalSaveData": "elsewhere",      # (what it is one of, and its bucket: server/items/mob_buckets.cpp)
            "playAmbientSound": "ported", "finalizeSpawn": "ported",
            # (handleAirSupply: gen_damage.GILLS, Game::gasp; a client's animations behind it)
            "baseTick": "elsewhere", "handleAirSupply": "elsewhere", "tickBabyAnimations": "client", "soloAnimation": "client",
            "tickAdultAnimations": "client", "rehydrate": "elsewhere", "getMaxAirSupply": "elsewhere",
            "getVariant": "ported", "setVariant": "ported", "get": "elsewhere",     # (what a bucket takes of it: Game::save_to_bucket)
            "applyImplicitComponents": "elsewhere", "applyImplicitComponent": "elsewhere", "useRareVariant": "ported",
            "checkSpawnObstruction": "elsewhere", "isPushedByFluid": "elsewhere", "setPlayingDead": "ported",
            "isPlayingDead": "ported", "fromBucket": "elsewhere", "setFromBucket": "elsewhere", "getBreedOffspring": "ported",
            "isFood": "engine", "canBeLeashed": "elsewhere", "customServerAiStep": "ported", "createAttributes": "engine",
            "createNavigation": "engine", "playAttackSound": "ported", "hurtServer": "ported", "getMaxHeadXRot": "engine",
            "getMaxHeadYRot": "engine", "mobInteract": "ported", "saveToBucketTag": "ported", "loadFromBucketTag": "ported",
            "getBucketItemStack": "elsewhere", "getPickupSound": "elsewhere", "canBeSeenAsEnemy": "ported",
            "onStopAttacking": "ported", "applySupportingEffects": "ported", "requiresCustomPersistence": "ported",
            "getHurtSound": "elsewhere", "getDeathSound": "elsewhere", "getAmbientSound": "ported", "getSwimSplashSound": "elsewhere",
            "getSwimSound": "engine", "makeBrain": "ported", "getBrain": "engine", "travelInWater": "elsewhere",
            "usePlayerItem": "ported", "removeWhenFarAway": "ported", "getTarget": "ported", "checkAxolotlSpawnRules": "elsewhere",
            "getDefaultDimensions": "engine",
        },
    },
}

# What its C++ was written from beside the classes above: how fast its group makes young ones, its two controls, its variants, and
# what a bucket keeps of anybody.
# (Itself too: its numbers - a draw in three, one in twelve hundred, twenty blocks - are written into the C++, and held by nothing else.)
HELD = {
    AXOLOTL + "Axolotl": "536c712d1aed",
    AXOLOTL + "Axolotl$AxolotlGroupData": "6f9b9a239989",
    AXOLOTL + "Axolotl$AxolotlMoveControl": "b49442d9ca04",
    AXOLOTL + "Axolotl$AxolotlLookControl": "ac9c13fd146e",
    AXOLOTL + "Axolotl$Variant": "fce07895aa69",
    ENTITY + "Bucketable": "7c9ff318e62d",
}

SENSORS = {
    # (NearestVisibleLivingEntitySensor's requires(), and the memory it reads)
    "AXOLOTL_ATTACKABLES": {"class": "AxolotlAttackablesSensor", "rate": 20, "digest": "61ad5593cf62",
                            "requires": ["nearest_attackable", "nearest_visible_living_entities", "has_hunting_cooldown"]},
}
PREDICATES = {"RandomStroll.stroll(.., mayStrollFromWater = false)": "kPreOutOfWater"}
FINDERS = {"AxolotlAi.findNearestValidAttackTarget": "kFinderAxolotl"}
FORGETS = {"an axolotl's: BehaviorUtils.isBreeding": "kForgetAxolotlBreeds"}

# The behaviours that AxolotlAi hands a function of its own - how fast it goes in water and on land, whether what it looks at is as
# wet as it is, what it does when it lets somebody be - are kinds of their own over the shared ones' functions. (A row's `f` has the
# speed in water.)
BEHAVIORS = {
    "PlayDead": {"shape": "behavior", "requires": [("play_dead_ticks", P), ("hurt_by_entity", P)], "duration": (200, 200),
                 "digest": {AXOLOTL + "PlayDead": "fe76010a3946"}},
    "ValidatePlayDead": {"shape": "oneshot", "requires": [("play_dead_ticks", P), ("hurt_by_entity", R)],
                         "digest": {AXOLOTL + "ValidatePlayDead": "90c22f7ad938"}},
    "AxolotlAi.FollowTemptation": {
        "id": "AxolotlFollowTemptation", "shape": "behavior", "duration": (60, 60), "no_timeout": True,
        "digest": {"FollowTemptation": "11cd28902eb1"},
        "requires": [("look_target", R), ("walk_target", R), ("temptation_cooldown_ticks", A), ("tempting_player", P),
                     ("breed_target", A), ("is_panicking", A)]},
    "AxolotlAi.BabyFollowAdult": {
        "id": "AxolotlBabyFollowAdult", "shape": "oneshot", "digest": {"BabyFollowAdult": "6a80e9f60af2"},
        "requires": [("nearest_visible_adult", P), ("look_target", R), ("walk_target", A)]},
    "AxolotlAi.SetWalkTargetFromLookTarget": {
        "id": "AxolotlWalkTargetFromLookTarget", "shape": "oneshot", "digest": {"SetWalkTargetFromLookTarget": "0ca9cc836728"},
        "requires": [("walk_target", A), ("look_target", P)]},
    "AxolotlAi.SetWalkTargetFromAttackTargetIfTargetOutOfReach": {
        "id": "AxolotlWalkTargetFromAttackTarget", "shape": "oneshot",
        "digest": {"SetWalkTargetFromAttackTargetIfTargetOutOfReach": "511692ff87da"},
        "requires": [("walk_target", R), ("look_target", R), ("attack_target", P), ("nearest_visible_living_entities", R)]},
    "AxolotlAi.StopAttackingIfTargetInvalid": {
        "id": "AxolotlStopAttacking", "shape": "oneshot", "digest": {"StopAttackingIfTargetInvalid": "97c4ed80b777"},
        "requires": [("attack_target", P), ("cant_reach_walk_target_since", R)]},
}

BRAINS = {
    "Axolotl": {
        "class": AXOLOTL + "Axolotl",
        "sensors": ["NEAREST_LIVING_ENTITIES", "NEAREST_ADULT", "HURT_BY", "AXOLOTL_ATTACKABLES", "FOOD_TEMPTATIONS"],
        "ai": AXOLOTL + "AxolotlAi", "ai_digest": "f2af8886617b",
        "activities": [
            {"method": "initCoreActivity", "activity": "core", "first": 0, "rows": [
                b("new LookAtTargetSink(45, 90)", "LookAtTargetSink", duration=(45, 90)),
                b("new MoveToTargetSink()", "MoveToTargetSink"),
                b("ValidatePlayDead.create()", "ValidatePlayDead"),
                b("new CountDownCooldownTicks(MemoryModuleType.TEMPTATION_COOLDOWN_TICKS)", "CountDownCooldownTicks",
                  memory="temptation_cooldown_ticks"),
            ]},
            {"method": "initIdleActivity", "activity": "idle", "pairs": True, "rows": [
                (0, b("SetEntityLookTargetSometimes.create(EntityTypes.PLAYER, 6.0f, UniformInt.of(30, 60))",
                      "SetEntityLookTargetSometimes", type="player", f=[6.0], n=[30, 60])),
                (1, b("new AnimalMakeLove(EntityTypes.AXOLOTL, 0.2f, 2)", "AnimalMakeLove", type="axolotl", f=[0.2], n=[2])),
                # (getSpeedModifier: "isInWater() ? 0.5f : 0.15f" - and FollowTemptation's own 2.5 for both of its distances;
                # getSpeedModifierFollowingAdult: "isInWater() ? 0.6f : 0.15f".)
                (2, run_one([(b("new FollowTemptation(&AxolotlAi.getSpeedModifier)", "AxolotlAi.FollowTemptation", f=[0.5, 2.5, 2.5]), 1),
                             (b("BabyFollowAdult.create(ADULT_FOLLOW_RANGE, &AxolotlAi.getSpeedModifierFollowingAdult, "
                                "MemoryModuleType.NEAREST_VISIBLE_ADULT, 0)", "AxolotlAi.BabyFollowAdult", f=[0.6], n=[5, 16]), 1)])),
                (3, b("StartAttacking.create(&AxolotlAi.findNearestValidAttackTarget)", "StartAttacking",
                      finder="AxolotlAi.findNearestValidAttackTarget")),
                (3, b("TryFindLiquid.create(6, 0.15f, FluidTags.AXOLOTL_TRIES_TO_FIND)", "TryFindLiquid", f=[0.15], n=[6])),
                (4, gate([(b("RandomStroll.swim(0.5f)", "RandomStroll.swim", f=[0.5]), 2),
                          (b("RandomStroll.stroll(0.15f, 0)", "RandomStroll", f=[0.15],
                             pre="RandomStroll.stroll(.., mayStrollFromWater = false)"), 2),
                          (b("SetWalkTargetFromLookTarget.create(&AxolotlAi.canSetWalkTargetFromLookTarget, &AxolotlAi.getSpeedModifier, 3)",
                             "AxolotlAi.SetWalkTargetFromLookTarget", f=[0.5], n=[3]), 3),
                          (b("BehaviorBuilder.triggerIf(&Entity.isInWater)", "BehaviorBuilder.triggerIf", pre="isInWater"), 5),
                          (b("BehaviorBuilder.triggerIf(&Entity.onGround)", "BehaviorBuilder.triggerIf", pre="onGround"), 5)],
                         requires=[("walk_target", A)])),
            ]},
            {"method": "initFightActivity", "activity": "fight", "first": 0, "memory": "attack_target", "rows": [
                b("StopAttackingIfTargetInvalid.create(&Axolotl.onStopAttacking)", "AxolotlAi.StopAttackingIfTargetInvalid"),
                # (getSpeedModifierChasing: "isInWater() ? 0.6f : 0.15f")
                b("SetWalkTargetFromAttackTargetIfTargetOutOfReach.create(&AxolotlAi.getSpeedModifierChasing)",
                  "AxolotlAi.SetWalkTargetFromAttackTargetIfTargetOutOfReach", f=[0.6]),
                b("MeleeAttack.create(20)", "MeleeAttack", n=[20]),
                b("EraseMemoryIf.create(&BehaviorUtils.isBreeding, MemoryModuleType.ATTACK_TARGET)", "EraseMemoryIf",
                  memory="attack_target", forgets="an axolotl's: BehaviorUtils.isBreeding"),
            ]},
            {"method": "initPlayDeadActivity", "activity": "play_dead", "pairs": True, "set": "ImmutableSet",
             "requires": [("play_dead_ticks", P)], "erases": ["play_dead_ticks"], "rows": [
                (0, b("new PlayDead()", "PlayDead")),
                (1, b("EraseMemoryIf.create(&BehaviorUtils.isBreeding, MemoryModuleType.PLAY_DEAD_TICKS)", "EraseMemoryIf",
                      memory="play_dead_ticks", forgets="an axolotl's: BehaviorUtils.isBreeding")),
            ]},
        ],
        # (Not of one that plays dead: ValidatePlayDead ends that. Its class's `step` has the question before it, and what comes
        # behind a fight.)
        "update": ["play_dead", "fight", "idle"],
        "constants": {"ADULT_FOLLOW_RANGE": "UniformInt.of(5, 16)"},
    },
}


def emit(j) -> str:
    return (j.ids("kAlwaysHostiles", j.tag("entity_type", "axolotl_always_hostiles"),
                  "EntityTypeTags.AXOLOTL_ALWAYS_HOSTILES: whom it is after in the water whatever it has eaten")
            + j.ids("kHuntTargets", j.tag("entity_type", "axolotl_hunt_targets"),
                    "EntityTypeTags.AXOLOTL_HUNT_TARGETS: whom it hunts, and then not for two minutes"))
