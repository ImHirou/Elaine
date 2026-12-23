# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: a panda (server/mobs/mob_panda.cpp; docs/conventions/mob-ai.md, "A class's hooks")."""
from __future__ import annotations

from gen_mobs import ENTITY

PANDA = ENTITY + "animal.panda.Panda"
_MOVES = {"speed": "speed"}


def _own(name: str, digest: str, declares: str, flags: str = "", above: dict | None = None, **more) -> dict:
    """An inner class of Panda's: its digest first, those of what it is a class of behind it."""
    return {**more, "flags": flags, "declares": set(declares.split()), "digest": {f"{PANDA}${name}": digest, **(above or {})}}


GOALS = {
    "Panda$PandaPanicGoal": _own("PandaPanicGoal", "8e40e605ed72", "canUse canContinueToUse start stop", "MOVE",
                                 {"PanicGoal": "8038361f7b17"}, fields={**_MOVES, "environmental": "f1"}),
    "Panda$PandaBreedGoal": _own("PandaBreedGoal", "85105df3c882", "canUse canContinueToUse stop tick", "MOVE LOOK",
                                 {"BreedGoal": "ca527ce24d5d"}, fields=_MOVES),
    "Panda$PandaAttackGoal": _own("PandaAttackGoal", "97a2db74dcb1", "canUse canContinueToUse start stop requiresUpdateEveryTick tick",
                                  "MOVE LOOK", {"MeleeAttackGoal": "2172e3a53d63"}, every_tick=True),
    "Panda$PandaAvoidGoal": {**_own("PandaAvoidGoal", "5c251b327f39", "canUse canContinueToUse start stop tick", "MOVE",
                                    {"AvoidEntityGoal": "39c6aadad431"}), "as": "AvoidEntityGoal"},
    "Panda$PandaSitGoal": _own("PandaSitGoal", "b4ba599a7deb", "canUse canContinueToUse start stop tick", "MOVE"),
    "Panda$PandaLieOnBackGoal": _own("PandaLieOnBackGoal", "c78c0b44697a", "canUse canContinueToUse start stop"),
    "Panda$PandaSneezeGoal": _own("PandaSneezeGoal", "301df34201a4", "canUse canContinueToUse start"),
    "Panda$PandaLookAtPlayerGoal": {**_own("PandaLookAtPlayerGoal", "0a5185d7d2ef", "canUse canContinueToUse start stop tick", "LOOK",
                                           {"LookAtPlayerGoal": "39baeb9c2d5c"}), "as": "LookAtPlayerGoal"},
    "Panda$PandaRollGoal": _own("PandaRollGoal", "c39d324e7546", "canUse canContinueToUse isInterruptable start", "MOVE LOOK JUMP", kept=True),
    "Panda$PandaHurtByTargetGoal": _own("PandaHurtByTargetGoal", "51a800a80391", "canUse canContinueToUse start stop", "TARGET",
                                        {"target.HurtByTargetGoal": "c367db0579e8", "target.TargetGoal": "49958e882dbb"}),
}

CLASSES = {
    "Panda": {
        "class": PANDA, "hooks": True,
        "ambient": "entity.panda.ambient",
        "ambient_lines": ["if (!this.isAggressive()) goto L11;", "return SoundEvents.PANDA_AGGRESSIVE_AMBIENT;"],
        "food": "#panda_food", "offspring": "panda", "baby": ("scale", 0.5, 0.28125),
        # (Its control is held while it sits, eats, rolls, lies on its back or is scared: whether it rests is asked of its path.
        # ClassCode<Panda>::move_control)
        "move_control": "Panda$PandaMoveControl",
        "saves": ["MainGene", "HiddenGene", "CanPickUpLoot"],
        "goals": [
            ("goal", 0, "FloatGoal", "", {}),
            # ("super(mob, speedModifier, DamageTypeTags.PANIC_ENVIRONMENTAL_CAUSES)")
            ("goal", 2, "Panda$PandaPanicGoal", "2.0d", {"speed": 2.0, "environmental": 1}),
            ("goal", 2, "Panda$PandaBreedGoal", "1", {"speed": 1.0}),
            ("goal", 3, "Panda$PandaAttackGoal", "1.2000000476837158d, 1", {"speed": 1.2000000476837158, "follow_unseen": True}),
            ("goal", 4, "TemptGoal", "1, &Panda.lambda$registerGoals$0, 0", {"speed": 1.0, "items": "#panda_food"}),
            ("goal", 6, "Panda$PandaAvoidGoal", "Player.class, 8.0f, 2.0d, 2.0d", {"avoid": "Player", "distance": 8.0, "walk": 2.0, "sprint": 2.0}),
            ("goal", 6, "Panda$PandaAvoidGoal", "Monster.class, 4.0f, 2.0d, 2.0d", {"avoid": "Monster", "distance": 4.0, "walk": 2.0, "sprint": 2.0}),
            ("goal", 7, "Panda$PandaSitGoal", "", {}),
            ("goal", 8, "Panda$PandaLieOnBackGoal", "", {}),
            ("goal", 8, "Panda$PandaSneezeGoal", "", {}),
            ("goal", 9, "Panda$PandaLookAtPlayerGoal", "Player.class, 6.0f", {"distance": 6.0}),
            ("goal", 10, "RandomLookAroundGoal", "", {}),
            ("goal", 12, "Panda$PandaRollGoal", "", {}),
            ("goal", 13, "FollowParentGoal", "1.25d", {"speed": 1.25}),
            ("goal", 14, "WaterAvoidingRandomStrollGoal", "1", {"speed": 1.0}),
            # (`alert`: whom it calls its own code asks - alertOther: of the pandas about it the aggressive ones)
            ("target", 1, "Panda$PandaHurtByTargetGoal", "new Class[0] .setAlertOthers()", {"alert": False}),
        ],
        "lambdas": {"lambda$registerGoals$0": "return i.is(ItemTags.PANDA_FOOD);"},
        "declares": {
            "canDispenserEquipIntoSlot": "ported", "getUnhappyCounter": "ported", "setUnhappyCounter": "ported", "isSneezing": "ported",
            "isSitting": "ported", "sit": "ported", "isOnBack": "ported", "setOnBack": "ported", "isEating": "ported", "eat": "ported",
            "getEatCounter": "ported", "setEatCounter": "ported", "sneeze": "ported", "getSneezeCounter": "ported",
            "setSneezeCounter": "ported", "getMainGene": "ported", "setMainGene": "ported", "getHiddenGene": "ported",
            "setHiddenGene": "ported", "isRolling": "ported", "roll": "ported", "defineSynchedData": "ported", "getFlag": "ported",
            "setFlag": "ported", "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported", "getBreedOffspring": "ported",
            "registerGoals": "ported", "createAttributes": "engine", "getVariant": "ported", "isLazy": "ported", "isWorried": "ported",
            "isPlayful": "ported", "isBrown": "client", "isWeak": "ported", "isAggressive": "ported",
            "canBeLeashed": "elsewhere",        # (gen_leashes)
            "doHurtTarget": "ported", "playAttackSound": "ported", "tick": "ported", "isScared": "ported", "handleEating": "ported",
            "addEatingParticles": "ported",     # (what of it is heard: its crumbs are its client's)
            "updateSitAmount": "client", "updateOnBackAnimation": "client", "updateRollAmount": "client", "getSitAmount": "client",
            "getLieOnBackAmount": "client", "getRollAmount": "client", "handleRoll": "ported", "afterSneeze": "ported",
            "pickUpItem": "ported", "hurtServer": "ported", "finalizeSpawn": "ported", "setGeneFromParents": "ported",
            "getOneOfGenesRandomly": "ported", "setAttributes": "ported", "tryToSit": "ported", "mobInteract": "ported",
            "getAmbientSound": "ported", "playStepSound": "engine", "isFood": "engine", "getDeathSound": "elsewhere",
            "getHurtSound": "elsewhere", "canPerformAction": "ported", "getDefaultDimensions": "engine", "canPickUpAndEat": "ported",
        },
    },
}

# The rest of what mob_panda.cpp is a port of: the class itself (its lambdas, its constants), its genes, its control.
HELD = {PANDA: "f999bbe66ec9", PANDA + "$Gene": "c85f34558445", PANDA + "$PandaMoveControl": "3c5c38b4ff45"}


def emit(j) -> str:
    return j.ids("kEatsFromGround", j.tag("item", "panda_eats_from_ground"), "Panda.canPickUpAndEat, handleEating: #panda_eats_from_ground")
