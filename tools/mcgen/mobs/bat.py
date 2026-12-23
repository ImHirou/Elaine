# SPDX-License-Identifier: GPL-3.0-or-later
"""The bat (net.minecraft.world.entity.ambient.Bat, 26.3): server/mobs/mob_bat.cpp, server/mobs/bats.hpp. It has neither goals nor a
Brain: all it does is its customServerAiStep."""

CLASSES = {
    "AmbientCreature": {
        "class": "net.minecraft.world.entity.ambient.AmbientCreature",
        "declares": {"canBeLeashed": "elsewhere"},      # (gen_leashes)
    },
    "Bat": {
        "class": "net.minecraft.world.entity.ambient.Bat",
        "hooks": True,
        "ambient": "entity.bat.ambient",
        "ambient_lines": ["if (!this.isResting()) goto L22;", "if (this.random.nextInt(4) == 0) goto L22;", "return null;"],
        "saves": ["BatFlags"],
        "declares": {
            "isFlapping": "elsewhere", "defineSynchedData": "ported",
            "getSoundVolume": "elsewhere", "getVoicePitch": "elsewhere",        # (gen_damage)
            "getAmbientSound": "ported", "getHurtSound": "elsewhere", "getDeathSound": "elsewhere",
            "isPushable": "elsewhere", "doPush": "elsewhere", "pushEntities": "elsewhere",      # (gen_physics.FLIES)
            "createAttributes": "engine", "isResting": "ported", "setResting": "ported",
            "tick": "elsewhere",    # (what it leaves of a velocity, and that it hangs: gen_physics.FLIES, phys::Body::hangs)
            "customServerAiStep": "ported", "getMovementEmission": "engine", "checkFallDamage": "elsewhere",
            "isIgnoringBlockTriggers": "elsewhere",     # (server/redstone/detectors.cpp)
            "hurtServer": "ported", "readAdditionalSaveData": "ported", "addAdditionalSaveData": "ported",
            "checkBatSpawnRules": "elsewhere",      # (gen_spawning.RULES)
            "setupAnimationStates": "client",
        },
    },
}
