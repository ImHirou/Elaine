# SPDX-License-Identifier: GPL-3.0-or-later
"""The rabbit (server/mobs/mob_rabbit.cpp): Rabbit, its two controls, its three goals - and what of them only the killer rabbit has.

emit: the biomes of its coats (Rabbit.getRandomRabbitVariant) and the blocks a garden is on (the block tag supports_crops).
"""
from __future__ import annotations

ENTITY = "net.minecraft.world.entity."
RABBIT = ENTITY + "animal.rabbit."

CLASSES = {
    "Rabbit": {
        "class": RABBIT + "Rabbit",
        "hooks": True,
        "ambient": "entity.rabbit.ambient", "food": "#rabbit_food", "offspring": "rabbit", "baby": (0.24, 0.4, 0.39),
        "saves": ["RabbitType", "MoreCarrotTicks"],
        "goals": [
            ("goal", 1, "FloatGoal", "", {}),
            ("goal", 1, "ClimbOnTopOfPowderSnowGoal", "this.level()", {}),
            ("goal", 1, "Rabbit$RabbitPanicGoal", "2.2d", {"speed": 2.2}),
            ("goal", 2, "BreedGoal", "0.8d", {"speed": 0.8}),
            ("goal", 3, "TemptGoal", "1, &Rabbit.lambda$registerGoals$0, 0", {"speed": 1.0, "items": "#rabbit_food"}),
            ("goal", 4, "Rabbit$RabbitAvoidEntityGoal", "Player.class, 8.0f, 2.2d, 2.2d",
             {"avoid": "Player", "distance": 8.0, "walk": 2.2, "sprint": 2.2}),
            ("goal", 4, "Rabbit$RabbitAvoidEntityGoal", "Wolf.class, 10.0f, 2.2d, 2.2d",
             {"avoid": "Wolf", "distance": 10.0, "walk": 2.2, "sprint": 2.2}),
            ("goal", 4, "Rabbit$RabbitAvoidEntityGoal", "Monster.class, 4.0f, 2.2d, 2.2d",
             {"avoid": "Monster", "distance": 4.0, "walk": 2.2, "sprint": 2.2}),
            # (super(rabbit, 0.7f, 16): verticalSearchRange is one)
            ("goal", 5, "Rabbit$RaidGardenGoal", "", {"speed": 0.699999988079071, "levels": 1}),
            ("goal", 6, "WaterAvoidingRandomStrollGoal", "0.6d", {"speed": 0.6}),
            ("goal", 11, "LookAtPlayerGoal", "Player.class, 10.0f", {"distance": 10.0}),
        ],
        # What setVariant adds of one that is the killer rabbit, and nothing takes away.
        "late": [
            ("goal", 4, "MeleeAttackGoal", "1.4d, 1", {"speed": 1.4, "follow_unseen": True}, "setVariant()"),
            ("target", 1, "HurtByTargetGoal", "new Class[0] .setAlertOthers()", {"alert": True}, "setVariant()"),
            ("target", 2, "NearestAttackableTargetGoal", "Player.class, 1", {"target": "Player", "must_see": True}, "setVariant()"),
            ("target", 2, "NearestAttackableTargetGoal", "Wolf.class, 1", {"target": "Wolf", "must_see": True}, "setVariant()"),
        ],
        "lambdas": {"lambda$registerGoals$0": "return i.is(ItemTags.RABBIT_FOOD);"},
        "declares": {
            "registerGoals": "ported", "getDefaultDimensions": "engine", "getJumpPower": "ported", "jumpFromGround": "ported",
            "getJumpCompletion": "client", "setSpeedModifier": "ported", "setJumping": "ported", "startJumping": "ported",
            "defineSynchedData": "elsewhere", "customServerAiStep": "ported", "canSpawnSprintParticle": "client", "facePoint": "ported",
            "enableJumpControl": "ported", "disableJumpControl": "ported", "setLandingDelay": "ported", "checkLandingDelay": "ported",
            "aiStep": "ported", "createAttributes": "engine", "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported",
            "getJumpSound": "ported", "getAmbientSound": "engine", "getHurtSound": "elsewhere", "getDeathSound": "elsewhere",
            "playAttackSound": "ported", "getSoundSource": "ported", "getBreedOffspring": "ported", "isFood": "engine",
            "getVariant": "ported", "setVariant": "ported",
            "get": "left out: what a stack takes of the mob (DataComponentGetter.get, for copyFrom: no path here makes a stack of a mob)",
            "applyImplicitComponents": "ported", "applyImplicitComponent": "ported", "finalizeSpawn": "ported",
            "getRandomRabbitVariant": "ported", "checkRabbitSpawnRules": "elsewhere", "wantsMoreFood": "ported", "handleEntityEvent": "client",
            "getLeashOffset": "client", "setupAnimationStates": "client", "shouldPlayIdleAnimation": "client",
            # (Its head tilts no more once somebody leads it: its client's animation. baseTick asks isClientSide.)
            "setLeashData": "client", "baseTick": "client",
        },
    },
}

GOALS = {
    # A PanicGoal that hops as it runs: "super.tick(); rabbit.setSpeedModifier(speedModifier)".
    "Rabbit$RabbitPanicGoal": {"flags": "MOVE", "declares": {"canUse", "start", "stop", "canContinueToUse", "tick"},
                               "digest": {RABBIT + "Rabbit$RabbitPanicGoal": "c152907628ee", "PanicGoal": "8038361f7b17"},
                               "fields": {"speed": "speed"}},
    # An AvoidEntityGoal of any but the killer rabbit.
    "Rabbit$RabbitAvoidEntityGoal": {"flags": "MOVE", "declares": {"canUse", "canContinueToUse", "start", "stop", "tick"},
                                     "digest": {RABBIT + "Rabbit$RabbitAvoidEntityGoal": "0667a1f3cddb", "AvoidEntityGoal": "39c6aadad431"},
                                     "as": "AvoidEntityGoal"},
    # A MoveToBlockGoal: carrots that are ripe, and a bite of them.
    "Rabbit$RaidGardenGoal": {"flags": "MOVE JUMP", "every_tick": True,
                              "declares": {"canUse", "canContinueToUse", "start", "requiresUpdateEveryTick", "tick"},
                              "digest": {RABBIT + "Rabbit$RaidGardenGoal": "012fa9bf767d", "MoveToBlockGoal": "82c14b21f458"}},
}

HELD = {
    RABBIT + "Rabbit": "330454349942",
    RABBIT + "Rabbit$Variant": "1c2caf2573d1",
    RABBIT + "Rabbit$RabbitGroupData": "653666abdd58",
    RABBIT + "Rabbit$RabbitJumpControl": "a8e6626b1fda",
    RABBIT + "Rabbit$RabbitMoveControl": "618db70592ea",
}


def emit(j) -> str:
    return (j.ids("kWhiteBiomes", j.tag("biome", "spawns_white_rabbits"), "BiomeTags.SPAWNS_WHITE_RABBITS, by worldgen/biome's id, sorted")
            + j.ids("kGoldBiomes", j.tag("biome", "spawns_gold_rabbits"), "...SPAWNS_GOLD_RABBITS")
            + j.ids("kSupportsCrops", j.tag("block", "supports_crops"), "BlockTags.SUPPORTS_CROPS: what a garden is on, by block id, sorted"))
