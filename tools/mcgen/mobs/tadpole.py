# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: the tadpole (tools/mcgen/mobs/__init__.py says what a family has; server/mobs/mob_tadpole.cpp is its code).

A fish by its class, with a Brain beside a fish's goals: Tadpole declares no registerGoals, so it has those of AbstractFish
(tools/mcgen/mobs/fish.py) as well as what TadpoleAi gives it, and both run. It grows, and is a frog then."""
from __future__ import annotations

from gen_brains import A, ENTITY, b, gate

FROG = ENTITY + "animal.frog."

CLASSES = {
    "Tadpole": {
        "class": FROG + "Tadpole", "hooks": True,
        "ambient": None, "food": "#frog_food", "nav": "water_bound",
        # (In the place of a fish's own control: "new SmoothSwimmingMoveControl(this, 85, 10, 0.02f, 0.1f, 1)".)
        "smooth_swim": (85, 10, 0.02, 0.1, True), "smooth_look": 10,
        "declares": {
            "createNavigation": "engine", "makeBrain": "ported", "getBrain": "engine", "getFlopSound": "ported",
            "customServerAiStep": "ported", "createAttributes": "engine", "aiStep": "ported",
            # (its age, that it was in a bucket, and that it is kept young: server/items/mob_buckets.cpp)
            "addAdditionalSaveData": "elsewhere", "readAdditionalSaveData": "elsewhere", "defineSynchedData": "elsewhere",
            "setAgeLocked": "elsewhere", "isAgeLocked": "elsewhere", "getAmbientSound": "engine", "getHurtSound": "elsewhere",
            "getDeathSound": "elsewhere", "mobInteract": "ported", "setAgeLockedData": "ported", "fromBucket": "ported",
            "setFromBucket": "elsewhere", "saveToBucketTag": "elsewhere", "loadFromBucketTag": "elsewhere",
            "getBucketItemStack": "elsewhere", "getPickupSound": "elsewhere", "isFood": "engine", "feed": "ported",
            "usePlayerItem": "ported", "getAge": "ported", "ageUp": "ported", "setAge": "ported", "getTicksLeftUntilAdult": "ported",
            "shouldDropExperience": "elsewhere",        # (gen_experience.SHOULD_DROP)
        },
    },
}

# (Its numbers - the age it is a frog at, the forty ticks - are written into mob_tadpole.cpp, and held by nothing else.)
HELD = {
    FROG + "Tadpole": "9556ac9e7ab7",
}

BRAINS = {
    "Tadpole": {
        "class": FROG + "Tadpole",
        "sensors": ["NEAREST_LIVING_ENTITIES", "NEAREST_PLAYERS", "HURT_BY", "FROG_TEMPTATIONS"],
        "ai": FROG + "TadpoleAi", "ai_digest": "ee641d3e92d0",
        "activities": [
            {"method": "initCoreActivity", "activity": "core", "first": 0, "rows": [
                b("new AnimalPanic(2)", "AnimalPanic", f=[2.0]),
                b("new LookAtTargetSink(45, 90)", "LookAtTargetSink", duration=(45, 90)),
                b("new MoveToTargetSink()", "MoveToTargetSink"),
                b("new CountDownCooldownTicks(MemoryModuleType.TEMPTATION_COOLDOWN_TICKS)", "CountDownCooldownTicks",
                  memory="temptation_cooldown_ticks"),
            ]},
            {"method": "initIdleActivity", "activity": "idle", "pairs": True, "rows": [
                (0, b("SetEntityLookTargetSometimes.create(EntityTypes.PLAYER, 6.0f, UniformInt.of(30, 60))",
                      "SetEntityLookTargetSometimes", type="player", f=[6.0], n=[30, 60])),
                # (Its lambda: "return Float.valueOf(1.25f);" - and FollowTemptation's own 2.5 for both of its distances.)
                (1, b("new FollowTemptation(&TadpoleAi.lambda$initIdleActivity$0)", "FollowTemptation", f=[1.25, 2.5, 2.5])),
                (2, gate([(b("RandomStroll.swim(0.5f)", "RandomStroll.swim", f=[0.5]), 2),
                          (b("SetWalkTargetFromLookTarget.create(0.5f, 3)", "SetWalkTargetFromLookTarget", f=[0.5], n=[3]), 3),
                          (b("BehaviorBuilder.triggerIf(&Entity.isInWater)", "BehaviorBuilder.triggerIf", pre="isInWater"), 5)],
                         requires=[("walk_target", A)])),
            ]},
        ],
        "update": ["idle"],
    },
}
