# SPDX-License-Identifier: GPL-3.0-or-later
"""The illagers that cast spells (server/mobs/mob_evoker.cpp, mob_illusioner.cpp): SpellcasterIllager, Evoker, Illusioner, the goals
of their spells - and what an evoker's bite with (server/mobs/evoker_fangs.cpp).

What they are for being raiders is gen_mobs's (RAIDER_GOALS) and gen_raids.py's; a vindicator is entered in gen_mobs.py.
"""
from __future__ import annotations

from gen_mobs import ENTITY, RAIDER_GOALS

ILLAGER = ENTITY + "monster.illager."
CASTS = ILLAGER + "SpellcasterIllager$SpellcasterCastingSpellGoal"
USES = ILLAGER + "SpellcasterIllager$SpellcasterUseSpellGoal"

# "new HurtByTargetGoal(this, Raider.class).setAlertOthers()", as `pseudo` prints it.
RAIDERS_BE = ["new Class[1][0] = Raider.class;",
              "this.targetSelector.addGoal(1, new HurtByTargetGoal(this, new Class[1]).setAlertOthers(new Class[0]));"]

# (The goals of both are read by hand of `registers`: gen_mobs has no eye for a setUnseenMemoryTicks behind a constructor.)
CLASSES = {
    "SpellcasterIllager": {
        "class": ILLAGER + "SpellcasterIllager",
        "hooks": True,
        "saves": ["SpellTicks"],
        "declares": {
            "defineSynchedData": "ported", "readAdditionalSaveData": "ported", "addAdditionalSaveData": "ported",
            "getArmPose": "client", "isCastingSpell": "ported", "setIsCastingSpell": "ported",
            # (getCurrentSpell, and tick: the colour of the particles over its hands, which its client makes)
            "getCurrentSpell": "client", "customServerAiStep": "ported", "tick": "client", "getSpellCastingTime": "ported",
            "getCastingSoundEvent": "ported",
        },
    },
    "Evoker": {
        "class": ILLAGER + "Evoker",
        "hooks": True,
        "ambient": "entity.evoker.ambient",
        "registers": [
            "super.registerGoals();",
            "this.goalSelector.addGoal(0, new FloatGoal(this));",
            "this.goalSelector.addGoal(1, new Evoker$EvokerCastingSpellGoal(this));",
            "this.goalSelector.addGoal(2, new AvoidEntityGoal(this, Player.class, 8.0f, 0.6d, 1));",
            "this.goalSelector.addGoal(3, new AvoidEntityGoal(this, Creaking.class, 8.0f, 0.6d, 1));",
            "this.goalSelector.addGoal(4, new Evoker$EvokerSummonSpellGoal(this));",
            "this.goalSelector.addGoal(5, new Evoker$EvokerAttackSpellGoal(this));",
            "this.goalSelector.addGoal(6, new Evoker$EvokerWololoSpellGoal(this));",
            "this.goalSelector.addGoal(8, new RandomStrollGoal(this, 0.6d));",
            "this.goalSelector.addGoal(9, new LookAtPlayerGoal(this, Player.class, 3.0f, 1));",
            "this.goalSelector.addGoal(10, new LookAtPlayerGoal(this, Mob.class, 8.0f));",
            *RAIDERS_BE,
            "this.targetSelector.addGoal(2, new NearestAttackableTargetGoal(this, Player.class, 1).setUnseenMemoryTicks(300));",
            "this.targetSelector.addGoal(3, new NearestAttackableTargetGoal(this, AbstractVillager.class, 0).setUnseenMemoryTicks(300));",
            "this.targetSelector.addGoal(3, new NearestAttackableTargetGoal(this, IronGolem.class, 0));",
        ],
        "goals": RAIDER_GOALS + [
            ("goal", 0, "FloatGoal", "", {}),
            ("goal", 1, "Evoker$EvokerCastingSpellGoal", "", {}),
            ("goal", 2, "AvoidEntityGoal", "Player.class, 8.0f, 0.6d, 1", {"avoid": "Player", "distance": 8.0, "walk": 0.6, "sprint": 1.0}),
            ("goal", 3, "AvoidEntityGoal", "Creaking.class, 8.0f, 0.6d, 1",
             {"avoid": "Creaking", "distance": 8.0, "walk": 0.6, "sprint": 1.0}),
            ("goal", 4, "Evoker$EvokerSummonSpellGoal", "", {}),
            ("goal", 5, "Evoker$EvokerAttackSpellGoal", "", {}),
            ("goal", 6, "Evoker$EvokerWololoSpellGoal", "", {}),
            ("goal", 8, "RandomStrollGoal", "0.6d", {"speed": 0.6}),
            ("goal", 9, "LookAtPlayerGoal", "Player.class, 3.0f, 1", {"distance": 3.0, "probability": 1.0}),
            ("goal", 10, "LookAtPlayerGoal", "Mob.class, 8.0f", {"distance": 8.0, "of": "Mob"}),
            ("target", 1, "HurtByTargetGoal", "Raider.class .setAlertOthers()", {"alert": True, "ignores": "Raider"}),
            ("target", 2, "NearestAttackableTargetGoal", "Player.class, 1", {"target": "Player", "must_see": True, "memory": 300}),
            ("target", 3, "NearestAttackableTargetGoal", "AbstractVillager.class, 0",
             {"target": "AbstractVillager", "must_see": False, "memory": 300}),
            ("target", 3, "NearestAttackableTargetGoal", "IronGolem.class, 0", {"target": "IronGolem", "must_see": False}),
        ],
        "declares": {
            "registerGoals": "ported", "createAttributes": "engine", "getCelebrateSound": "elsewhere", "considersEntityAsAlly": "ported",
            "getAmbientSound": "engine", "getDeathSound": "elsewhere", "getHurtSound": "elsewhere", "setWololoTarget": "ported",
            "getWololoTarget": "ported", "getCastingSoundEvent": "ported",
            # (nothing: Game::apply_raid_buffs has no word for it)
            "applyRaidBuffs": "ported",
        },
    },
    "Illusioner": {
        "class": ILLAGER + "Illusioner",
        "hooks": True,
        "ambient": "entity.illusioner.ambient",
        "registers": [
            "super.registerGoals();",
            "this.goalSelector.addGoal(0, new FloatGoal(this));",
            "this.goalSelector.addGoal(1, new SpellcasterIllager$SpellcasterCastingSpellGoal(this));",
            "this.goalSelector.addGoal(3, new AvoidEntityGoal(this, Creaking.class, 8.0f, 1, 1.2d));",
            "this.goalSelector.addGoal(4, new Illusioner$IllusionerMirrorSpellGoal(this));",
            "this.goalSelector.addGoal(5, new Illusioner$IllusionerBlindnessSpellGoal(this));",
            "this.goalSelector.addGoal(6, new RangedBowAttackGoal(this, 0.5d, 20, 15.0f));",
            "this.goalSelector.addGoal(8, new RandomStrollGoal(this, 0.6d));",
            "this.goalSelector.addGoal(9, new LookAtPlayerGoal(this, Player.class, 3.0f, 1));",
            "this.goalSelector.addGoal(10, new LookAtPlayerGoal(this, Mob.class, 8.0f));",
            *RAIDERS_BE,
            "this.targetSelector.addGoal(2, new NearestAttackableTargetGoal(this, Player.class, 1).setUnseenMemoryTicks(300));",
            "this.targetSelector.addGoal(3, new NearestAttackableTargetGoal(this, AbstractVillager.class, 0).setUnseenMemoryTicks(300));",
            "this.targetSelector.addGoal(3, new NearestAttackableTargetGoal(this, IronGolem.class, 0).setUnseenMemoryTicks(300));",
        ],
        "goals": RAIDER_GOALS + [
            ("goal", 0, "FloatGoal", "", {}),
            ("goal", 1, "SpellcasterIllager$SpellcasterCastingSpellGoal", "", {}),
            ("goal", 3, "AvoidEntityGoal", "Creaking.class, 8.0f, 1, 1.2d", {"avoid": "Creaking", "distance": 8.0, "walk": 1.0, "sprint": 1.2}),
            ("goal", 4, "Illusioner$IllusionerMirrorSpellGoal", "", {}),
            ("goal", 5, "Illusioner$IllusionerBlindnessSpellGoal", "", {}),
            ("goal", 6, "RangedBowAttackGoal", "0.5d, 20, 15.0f", {"speed": 0.5, "interval": 20, "radius": 15.0}),
            ("goal", 8, "RandomStrollGoal", "0.6d", {"speed": 0.6}),
            ("goal", 9, "LookAtPlayerGoal", "Player.class, 3.0f, 1", {"distance": 3.0, "probability": 1.0}),
            ("goal", 10, "LookAtPlayerGoal", "Mob.class, 8.0f", {"distance": 8.0, "of": "Mob"}),
            ("target", 1, "HurtByTargetGoal", "Raider.class .setAlertOthers()", {"alert": True, "ignores": "Raider"}),
            ("target", 2, "NearestAttackableTargetGoal", "Player.class, 1", {"target": "Player", "must_see": True, "memory": 300}),
            ("target", 3, "NearestAttackableTargetGoal", "AbstractVillager.class, 0",
             {"target": "AbstractVillager", "must_see": False, "memory": 300}),
            ("target", 3, "NearestAttackableTargetGoal", "IronGolem.class, 0", {"target": "IronGolem", "must_see": False, "memory": 300}),
        ],
        "declares": {
            "registerGoals": "ported", "createAttributes": "engine", "finalizeSpawn": "ported",
            # (its four images: a client's, of whom it sees invisible)
            "aiStep": "client", "getIllusionOffsets": "client",
            "getCelebrateSound": "elsewhere", "getAmbientSound": "engine", "getDeathSound": "elsewhere", "getHurtSound": "elsewhere",
            "getCastingSoundEvent": "ported", "applyRaidBuffs": "ported", "performRangedAttack": "ported", "getArmPose": "client",
        },
    },
}

GOALS = {
    # While the time of a spell runs: it stands, and looks at whom it casts at. (As it stops, no spell is shown.)
    "SpellcasterIllager$SpellcasterCastingSpellGoal": {
        "flags": "MOVE LOOK", "declares": {"canUse", "start", "stop", "tick"}, "digest": {CASTS: "3bf47a0caaf7"}},
    "Evoker$EvokerCastingSpellGoal": {
        "flags": "MOVE LOOK", "declares": {"canUse", "start", "stop", "tick"},
        "digest": {ILLAGER + "Evoker$EvokerCastingSpellGoal": "3a4d62ec4eba", CASTS: "3bf47a0caaf7"}},
    # A spell each: SpellcasterUseSpellGoal, which has no flags and is ticked with every look of the selector.
    "Evoker$EvokerSummonSpellGoal": {
        "flags": "", "declares": {"canUse", "canContinueToUse", "start", "tick"},
        "digest": {ILLAGER + "Evoker$EvokerSummonSpellGoal": "0128555a7e8c", USES: "bee153773dbb"}},
    "Evoker$EvokerAttackSpellGoal": {
        "flags": "", "declares": {"canUse", "canContinueToUse", "start", "tick"},
        "digest": {ILLAGER + "Evoker$EvokerAttackSpellGoal": "6e3ed3728a4a", USES: "bee153773dbb"}},
    "Evoker$EvokerWololoSpellGoal": {
        "flags": "", "declares": {"canUse", "canContinueToUse", "start", "stop", "tick"},
        "digest": {ILLAGER + "Evoker$EvokerWololoSpellGoal": "8efbd44a5c88", USES: "bee153773dbb"}},
    "Illusioner$IllusionerMirrorSpellGoal": {
        "flags": "", "declares": {"canUse", "canContinueToUse", "start", "tick"},
        "digest": {ILLAGER + "Illusioner$IllusionerMirrorSpellGoal": "3a4e80911b5c", USES: "bee153773dbb"}},
    "Illusioner$IllusionerBlindnessSpellGoal": {
        "flags": "", "declares": {"canUse", "canContinueToUse", "start", "tick"},
        "digest": {ILLAGER + "Illusioner$IllusionerBlindnessSpellGoal": "a7374847380e", USES: "bee153773dbb"}},
}

HELD = {
    ILLAGER + "SpellcasterIllager": "695dcdd1904c",
    ILLAGER + "SpellcasterIllager$IllagerSpell": "959b1e5378c7",
    ILLAGER + "Evoker": "152ac1368815",
    ILLAGER + "Illusioner": "f36419ba98f7",
    ENTITY + "projectile.EvokerFangs": "e23db295b118",
}
