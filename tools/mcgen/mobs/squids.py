# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: the squid and the glow squid (server/mobs/mob_squid.cpp; docs/conventions/mob-ai.md, "A class's hooks").

What moves one is its own: a goal draws a way, its aiStep makes that its velocity while its arms close, and its travel is a move
by that and no more (gen_physics.DRIFTS). The air it has out of water, that no current carries it, where it spawns, what it is
worth and that a lead holds it are rows of their areas."""

SQUID = "net.minecraft.world.entity.animal.squid."

GOALS = {
    # (Neither has a flag: both run beside anything, and whichever ticks last has said where it goes.)
    "Squid$SquidRandomMovementGoal": {"flags": "", "declares": {"canUse", "tick"},
                                      "digest": {SQUID + "Squid$SquidRandomMovementGoal": "798cf93e0ceb"}},
    "Squid$SquidFleeGoal": {"flags": "", "every_tick": True, "declares": {"canUse", "start", "requiresUpdateEveryTick", "tick"},
                            "digest": {SQUID + "Squid$SquidFleeGoal": "3ba66ee69311"}},
}

CLASSES = {
    "Squid": {
        "class": SQUID + "Squid", "hooks": True,
        "ambient": "entity.squid.ambient", "volume": 0.4, "offspring": "squid", "baby": (0.5, 0.5, 0.37),
        "goals": [
            ("goal", 0, "Squid$SquidRandomMovementGoal", "", {}),
            ("goal", 1, "Squid$SquidFleeGoal", "", {}),
        ],
        "declares": {
            "registerGoals": "ported", "createAttributes": "engine", "getAmbientSound": "engine", "getHurtSound": "elsewhere",
            "getDeathSound": "elsewhere", "getSquirtSound": "ported", "canBeLeashed": "elsewhere", "getSoundVolume": "engine",
            "getMovementEmission": "engine", "getBreedOffspring": "engine",
            "getDefaultGravity": "ported",      # (0.08, whatever its attribute says: its aiStep alone asks)
            "aiStep": "ported", "hurtServer": "ported", "rotateVector": "ported", "spawnInk": "ported", "getInkParticle": "ported",
            "travel": "elsewhere",              # (gen_physics.DRIFTS)
            "handleEntityEvent": "client", "hasMovementVector": "ported",
            # ("new AgeableMobGroupData(0.05f)" is what AgeableMob's makes where it is given none: Game::finalize_animal)
            "finalizeSpawn": "ported", "getDefaultDimensions": "engine",
        },
    },
    "GlowSquid": {
        "class": SQUID + "GlowSquid", "hooks": True,
        "ambient": "entity.glow_squid.ambient", "offspring": "glow_squid", "saves": ["DarkTicksRemaining"],
        "declares": {
            "getInkParticle": "ported", "defineSynchedData": "ported", "getBreedOffspring": "engine", "getSquirtSound": "ported",
            "getAmbientSound": "engine", "getHurtSound": "elsewhere", "getDeathSound": "elsewhere", "addAdditionalSaveData": "ported",
            "readAdditionalSaveData": "ported", "aiStep": "ported", "hurtServer": "ported", "setDarkTicks": "ported",
            "getDarkTicksRemaining": "ported", "checkGlowSquidSpawnRules": "elsewhere",
        },
    },
}
