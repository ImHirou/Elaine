# SPDX-License-Identifier: GPL-3.0-or-later
"""The vex (server/mobs/mob_vex.cpp): how it flies and what goes through walls of it is gen_physics.FLIES's."""
from __future__ import annotations

from gen_mobs import ENTITY

VEX = ENTITY + "monster.Vex"

CLASSES = {
    "Vex": {
        "class": VEX,
        "hooks": True,
        "ambient": "entity.vex.ambient",
        "saves": ["bound_pos", "life_ticks", "owner"],
        "goals": [
            ("goal", 0, "FloatGoal", "", {}),
            ("goal", 4, "Vex$VexChargeAttackGoal", "", {}),
            ("goal", 8, "Vex$VexRandomMoveGoal", "", {}),
            ("goal", 9, "LookAtPlayerGoal", "Player.class, 3.0f, 1", {"distance": 3.0, "probability": 1.0}),
            ("goal", 10, "LookAtPlayerGoal", "Mob.class, 8.0f", {"distance": 8.0, "of": "Mob"}),
            ("target", 1, "HurtByTargetGoal", "Raider.class .setAlertOthers()", {"alert": True, "ignores": "Raider"}),
            ("target", 2, "Vex$VexCopyOwnerTargetGoal", "this", {}),
            ("target", 3, "NearestAttackableTargetGoal", "Player.class, 1", {"target": "Player", "must_see": True}),
        ],
        "declares": {
            # (isFlapping, isAffectedByBlocks, and noPhysics for the length of tick's "super.tick()": gen_physics.FLIES)
            "isFlapping": "elsewhere", "isAffectedByBlocks": "elsewhere", "tick": "ported",
            "registerGoals": "ported", "createAttributes": "engine", "defineSynchedData": "ported",
            "readAdditionalSaveData": "ported", "addAdditionalSaveData": "ported",
            # (whose it is goes with it to another dimension: its tag says it)
            "restoreFrom": "ported",
            "getOwner": "ported", "getOwnerReference": "ported", "setOwner": "ported",      # (Game::owner_of, owner_ref)
            "getBoundOrigin": "ported", "setBoundOrigin": "ported", "getVexFlag": "ported", "setVexFlag": "ported",
            "isCharging": "ported", "setIsCharging": "ported", "setLimitedLife": "ported",
            "getAmbientSound": "engine", "getDeathSound": "elsewhere", "getHurtSound": "elsewhere",
            "getLightLevelDependentMagicValue": "ported", "finalizeSpawn": "ported", "populateDefaultEquipmentSlots": "ported",
        },
    },
}

GOALS = {
    "Vex$VexChargeAttackGoal": {
        "flags": "MOVE", "every_tick": True, "declares": {"canUse", "canContinueToUse", "start", "stop", "requiresUpdateEveryTick", "tick"},
        "digest": {VEX + "$VexChargeAttackGoal": "99068c2ddc43"}},
    "Vex$VexRandomMoveGoal": {
        "flags": "MOVE", "declares": {"canUse", "canContinueToUse", "tick"}, "digest": {VEX + "$VexRandomMoveGoal": "bbedd3a2dcc2"}},
    # (It sets no flag: it runs beside whatever else its target selector runs.)
    "Vex$VexCopyOwnerTargetGoal": {
        "flags": "", "declares": {"canUse", "canContinueToUse", "start", "stop"},
        "digest": {VEX + "$VexCopyOwnerTargetGoal": "f342b56ac96f", "target.TargetGoal": "49958e882dbb"}},
}

HELD = {
    VEX: "608013254b68",
    VEX + "$VexMoveControl": "52a9ec4c8fa0",
}
