# SPDX-License-Identifier: GPL-3.0-or-later
"""The phantom (net.minecraft.world.entity.monster.Phantom, 26.3): server/mobs/mob_phantom.cpp, server/mobs/phantoms.hpp; and
PhantomSpawner, which brings it: server/mobs/spawner_phantoms.cpp."""
import json

from mcgen import die

PHANTOM = "net.minecraft.world.entity.monster.Phantom"

CLASSES = {
    "Phantom": {        # (a Mob and an Enemy, and no Monster: nobody's sleep is kept from them by one)
        "class": PHANTOM,
        "hooks": True,
        "ambient": "entity.phantom.ambient",
        "saves": ["anchor_pos", "size"],
        "goals": [
            ("goal", 1, "Phantom$PhantomAttackStrategyGoal", "", {}),
            ("goal", 2, "Phantom$PhantomSweepAttackGoal", "", {}),
            ("goal", 3, "Phantom$PhantomCircleAroundAnchorGoal", "", {}),
            ("target", 1, "Phantom$PhantomAttackPlayerTargetGoal", "", {}),
        ],
        "declares": {
            "isFlapping": "elsewhere", "getUniqueFlapTickOffset": "elsewhere",      # (gen_physics.FLIES)
            "createBodyControl": "ported", "registerGoals": "ported", "defineSynchedData": "ported", "setPhantomSize": "ported",
            "updatePhantomSizeInfo": "ported", "getPhantomSize": "ported", "onSyncedDataUpdated": "ported",
            "tick": "client",       # (the sound of its wings and the spores that fall from them)
            "checkFallDamage": "elsewhere", "onClimbable": "elsewhere", "travel": "elsewhere",      # (gen_physics)
            "finalizeSpawn": "ported", "readAdditionalSaveData": "ported", "addAdditionalSaveData": "ported",
            "shouldRenderAtSqrDistance": "client", "getSoundSource": "elsewhere", "getAmbientSound": "engine",
            "getHurtSound": "elsewhere", "getDeathSound": "elsewhere", "getDefaultDimensions": "ported", "canAttack": "ported",
        },
    },
}

# Its four goals, each an inner class: none asks for every tick, and those that send it somewhere are PhantomMoveTargetGoals.
GOALS = {
    "Phantom$PhantomAttackStrategyGoal": {"flags": "", "declares": {"canUse", "start", "stop", "tick"},
                                          "digest": {PHANTOM + "$PhantomAttackStrategyGoal": "8829f04e3477"}},
    "Phantom$PhantomSweepAttackGoal": {"flags": "MOVE", "declares": {"canUse", "canContinueToUse", "stop", "tick"},
                                       "digest": {PHANTOM + "$PhantomSweepAttackGoal": "4c433029e55e", PHANTOM + "$PhantomMoveTargetGoal": "b7f532de030b"}},
    "Phantom$PhantomCircleAroundAnchorGoal": {"flags": "MOVE", "declares": {"canUse", "start", "tick"},
                                              "digest": {PHANTOM + "$PhantomCircleAroundAnchorGoal": "725aecdc19a1",
                                                         PHANTOM + "$PhantomMoveTargetGoal": "b7f532de030b"}},
    "Phantom$PhantomAttackPlayerTargetGoal": {"flags": "", "declares": {"canUse", "canContinueToUse"},
                                              "digest": {PHANTOM + "$PhantomAttackPlayerTargetGoal": "dc1ae177fe8a"}},
}

# Its controls, and what brings it.
HELD = {
    PHANTOM + "$PhantomMoveControl": "d777f4bb6bb3",
    PHANTOM + "$PhantomLookControl": "a5e960fbfba2",
    PHANTOM + "$PhantomBodyRotationControl": "8f4e516afe7d",
    "net.minecraft.world.level.levelgen.PhantomSpawner": "0f9759688a4e",
}


def emit(j) -> str:
    """What a cat says to a phantom (Cat.hiss: "makeSound(getSoundSet().hissSound().value())"): by its sound variant, one that is
    grown and a young one."""
    if j.methods_of("net.minecraft.world.entity.animal.feline.Cat").get("hiss") != ["this.makeSound(this.getSoundSet().hissSound().value());"]:
        die("tools/mcgen/mobs/phantom.py: Cat.hiss is another - read it again (ClassCode<Phantom>::cats_hiss)")
    rows = []
    for name in j.data.entries("cat_sound_variant"):
        v = json.loads(j.data.zip.read(f"data/minecraft/cat_sound_variant/{name.split(':', 1)[1]}.json"))
        rows.append(f"{{{j.sound_ids[v['adult_sounds']['hiss_sound']]}, {j.sound_ids[v['baby_sounds']['hiss_sound']]}}}")
    return ("// What a cat hisses with, by its sound variant: grown, and young.\n"
            f"inline constexpr unsigned short kCatHiss[][2] = {{{', '.join(rows)}}};")
