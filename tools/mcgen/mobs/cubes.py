# SPDX-License-Identifier: GPL-3.0-or-later
"""What hops: AbstractCubeMob, the slime and the magma cube (net.minecraft.world.entity.monster.cubemob, 26.3):
server/mobs/mob_cubes.cpp, server/mobs/cubes.hpp. (The sulfur cube is a family of its own: sulfur_cube.py.)"""

CUBEMOB = "net.minecraft.world.entity.monster.cubemob."

# registerGoals is AbstractCubeMob's, and ends in "this.addBehaviourGoals(); this.addTargetingGoals();" - which are its classes'.
SHARED_GOALS = [
    ("goal", 1, "AbstractCubeMob$CubeMobFloatGoal", "", {}),
    ("goal", 4, "AbstractCubeMob$CubeMobRandomDirectionGoal", "", {}),
    ("goal", 5, "AbstractCubeMob$CubeMobKeepOnJumpingGoal", "", {}),
]


def _fights(cls: str) -> list[tuple]:
    """The goals of a slime and of a magma cube, which are the same but for whose lambda it is."""
    return SHARED_GOALS + [
        ("goal", 2, "AbstractCubeMob$CubeMobAttackGoal", "", {}),
        ("target", 1, "NearestAttackableTargetGoal", f"Player.class, 10, 1, 0, &{cls}.lambda$addTargetingGoals$0[this]",
         {"target": "Player", "interval": 10, "must_see": True, "selector": "near its height"}),
        ("target", 3, "NearestAttackableTargetGoal", "IronGolem.class, 1", {"target": "IronGolem", "must_see": True}),
    ]


# "Math.abs(target.getY() - getY()) <= 4.0"
NEAR_ITS_HEIGHT = {"lambda$addTargetingGoals$0": ["if (Math.abs(target.getY() - this.getY()) > 4.0d) goto L23;", "goto L24;  // carrying 1"]}

CLASSES = {
    "AbstractCubeMob": {        # (an AgeableMob: no Animal, and no Monster - and an Enemy is only what it is a Slime or a MagmaCube)
        "class": CUBEMOB + "AbstractCubeMob",
        "hooks": True,
        "max_head_x": 0,
        "goals": SHARED_GOALS,
        "saves": ["Size", "wasOnGround"],
        "declares": {
            "registerGoals": "ported", "addBehaviourGoals": "ported", "addTargetingGoals": "ported",
            "defineSynchedData": "ported", "setSize": "ported", "setCubeMobHealth": "ported", "getSize": "ported", "isTiny": "ported",
            "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported",
            "getParticleType": "client", "decreaseSquish": "client",
            "tick": "ported", "getJumpDelay": "ported", "refreshDimensions": "ported", "onSyncedDataUpdated": "ported",
            "getType": "engine",        # ("return super.getType()")
            "remove": "ported", "setUpSplitCube": "ported", "getSplitCount": "ported",
            "push": "ported", "playerTouch": "ported", "dealDamage": "ported", "canDealDamage": "ported", "getAttackDamage": "ported",
            "getPassengerAttachmentPoint": "elsewhere",     # (server/entities/riding.cpp: kSeatCube)
            "getHurtSound": "ported", "getDeathSound": "ported", "getSquishSound": "ported", "getJumpSound": "ported",
            "getSoundSource": "elsewhere",      # (gen_physics.SOUND_SOURCE)
            "getSoundVolume": "ported", "getSoundPitch": "ported", "doPlayJumpSound": "ported",
            "getMaxHeadXRot": "engine", "jumpFromGround": "ported", "finalizeSpawn": "ported", "setSpawnSize": "ported",
            "getDefaultDimensions": "ported",
            "getBreedOffspring": "engine",      # ("return null": nothing breeds it, and its egg on one makes none - ageable.cpp)
        },
    },
    "Slime": {
        "class": CUBEMOB + "Slime",
        "hooks": True,
        "goals": _fights("Slime"),
        "lambdas": NEAR_ITS_HEIGHT,
        "declares": {
            "addBehaviourGoals": "ported", "addTargetingGoals": "ported", "setSize": "ported",
            "canBeABaby": "elsewhere",      # (server/mobs/ageable.cpp: can_be_baby)
            "getParticleType": "client", "getHurtSound": "ported", "getDeathSound": "ported", "getSquishSound": "ported",
            "getJumpSound": "ported", "finalizeSpawn": "ported",
            "checkSlimeSpawnRules": "elsewhere",        # (gen_spawning.RULES)
        },
    },
    "MagmaCube": {
        "class": CUBEMOB + "MagmaCube",
        "hooks": True,
        "goals": _fights("MagmaCube"),
        "lambdas": NEAR_ITS_HEIGHT,
        "declares": {
            "createAttributes": "engine", "addBehaviourGoals": "ported", "addTargetingGoals": "ported", "setSize": "ported",
            "canBeABaby": "elsewhere", "checkMagmaCubeSpawnRules": "elsewhere",
            "getLightLevelDependentMagicValue": "ported", "getParticleType": "client", "decreaseSquish": "client",
            "isOnFire": "elsewhere",        # (server/entities/potions.cpp: on_fire)
            "getJumpDelay": "ported", "jumpFromGround": "ported", "jumpInLiquid": "ported", "canDealDamage": "ported",
            "getAttackDamage": "ported", "getHurtSound": "ported", "getDeathSound": "ported", "getSquishSound": "ported",
            "getJumpSound": "ported", "finalizeSpawn": "ported",
        },
    },
}


def _goal(name: str, digest: str, flags: str, declares: set[str], every_tick: bool = False) -> dict:
    return {"flags": flags, "declares": declares, "every_tick": every_tick, "digest": {CUBEMOB + "AbstractCubeMob$" + name: digest}}


GOALS = {
    "AbstractCubeMob$CubeMobFloatGoal":
        _goal("CubeMobFloatGoal", "7ebf9bda84b9", "MOVE JUMP", {"canUse", "requiresUpdateEveryTick", "tick"}, True),
    "AbstractCubeMob$CubeMobAttackGoal":
        _goal("CubeMobAttackGoal", "e4edb46ffe18", "LOOK", {"canUse", "canContinueToUse", "start", "requiresUpdateEveryTick", "tick"}, True),
    "AbstractCubeMob$CubeMobRandomDirectionGoal": _goal("CubeMobRandomDirectionGoal", "788f83961bb6", "LOOK", {"canUse", "tick"}),
    "AbstractCubeMob$CubeMobKeepOnJumpingGoal": _goal("CubeMobKeepOnJumpingGoal", "6b3c28f9b6fb", "MOVE JUMP", {"canUse", "tick"}),
}

SELECTORS = {"near its height": "kSelectNearItsHeight"}

# Its control; what it becomes when it dies (Game::convert_common); and the slimes of an effect (Game::on_mob_removed).
HELD = {
    CUBEMOB + "AbstractCubeMob": "5fb4a00075ae",
    CUBEMOB + "Slime": "f817641911be",
    CUBEMOB + "MagmaCube": "3df148ebb676",
    CUBEMOB + "AbstractCubeMob$CubeMobMoveControl": "82271fda5244",
    "net.minecraft.world.entity.ConversionType$2": "5050aad0124c",
    "net.minecraft.world.effect.OozingMobEffect": "7dc25b235b14",
}
