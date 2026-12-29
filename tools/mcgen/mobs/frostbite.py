# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: the frostbite, and the RangedZombie that it is (docs/conventions/mob-ai.md, "A class's hooks"): a zombie of the ice caves,
which throws balls of ice from afar and comes near where it holds none, or where whom it is after is near. What it does of its own is
server/mobs/mob_frostbite.cpp; what every zombie does, and how one becomes it in powder snow, server/mobs/mob_monsters.cpp and the
files that names."""

ENTITY = "net.minecraft.world.entity."
ZOMBIE = ENTITY + "monster.zombie."

GOALS = {
    # A RangedAttackGoal while it does better from afar (RangedZombie.shouldDoRangedAttack), which goes on walking within its reach.
    "RangedZombie$RangedZombieRangedAttackGoal": {"flags": "MOVE LOOK", "every_tick": True, "as": "RangedAttackGoal",
                                                  "declares": {"canUse", "canContinueToUse", "start", "stop", "requiresUpdateEveryTick", "tick"},
                                                  "digest": {ZOMBIE + "RangedZombie$RangedZombieRangedAttackGoal": "b5c79e5f025e",
                                                             "RangedAttackGoal": "a24dab9292dd"}},
    # A ZombieAttackGoal with an interval of its own.
    "RangedZombie$RangedZombieMeleeAttackGoal": {"flags": "MOVE LOOK", "every_tick": True,
                                                 "declares": {"canUse", "canContinueToUse", "start", "stop", "requiresUpdateEveryTick", "tick"},
                                                 "digest": {ZOMBIE + "RangedZombie$RangedZombieMeleeAttackGoal": "ba48ddf5e840",
                                                            "ZombieAttackGoal": "067b40fc48a6", "MeleeAttackGoal": "b3851bf9a679"}},
}

HELD = {ENTITY + "monster.RangedAttackMob": "73ca749f2269"}

CLASSES = {
    "RangedZombie": {
        "class": ZOMBIE + "RangedZombie",
        "declares": {
            "isRanged": "ported", "shouldDoRangedAttack": "ported", "performRangedAttack": "ported", "rangedAttackUncertainty": "ported",
            "setRangedAttackUncertainty": "ported",     # (whom nothing in the server's jar calls)
            "getRangedWeaponType": "ported", "getProjectile": "ported", "getRangedAttackSound": "ported",
            "getMaxRangedAttackDistance": "ported",
        },
    },
    # Its rows are Zombie.registerGoals with its own addBehaviourGoals: no spear, no village, and it strolls anywhere.
    "Frostbite": {
        "class": ZOMBIE + "Frostbite", "hooks": True,
        "ambient": "entity.frostbite.ambient",       # (and a young one is as large as a zombie's)
        "goals": [
            ("goal", 4, "Zombie$ZombieAttackTurtleEggGoal", "this, 1, 3", {"speed": 1.0, "levels": 3}),
            ("goal", 8, "LookAtPlayerGoal", "Player.class, 8.0f", {"distance": 8.0}),
            ("goal", 8, "RandomLookAroundGoal", "", {}),
            # (addBehaviourGoals. How long it is between two of its throws goes by the difficulty: mob_frostbite.cpp; `interval` is of no use.)
            ("goal", 1, "RangedZombie$RangedZombieRangedAttackGoal",
             "1, &Frostbite.getRangedAttackIntervalMin[this], &Frostbite.getRangedAttackIntervalMax[this], 16.0f, 0, 0",
             {"speed": 1.0, "interval": 20, "radius": 16.0}),
            ("goal", 2, "RangedZombie$RangedZombieMeleeAttackGoal", "1, 0, 30, 0", {"speed": 1.0, "follow_unseen": False, "interval": 30}),
            ("goal", 3, "RandomStrollGoal", "1", {"speed": 1.0}),
            ("target", 1, "HurtByTargetGoal", "new Class[0] .setAlertOthers(ZombifiedPiglin)", {"alert": True, "but": ["ZombifiedPiglin"]}),
            ("target", 2, "NearestAttackableTargetGoal", "Player.class, 1, 0", {"target": "Player", "must_see": True}),
            ("target", 3, "NearestAttackableTargetGoal", "AbstractVillager.class, 0", {"target": "AbstractVillager", "must_see": False}),
            ("target", 3, "NearestAttackableTargetGoal", "IronGolem.class, 1", {"target": "IronGolem", "must_see": True}),
            ("target", 5, "NearestAttackableTargetGoal", "Turtle.class, 10, 1, 0, Turtle.BABY_ON_LAND_SELECTOR",
             {"target": "Turtle", "must_see": True, "selector": "Turtle.BABY_ON_LAND_SELECTOR"}),
        ],
        "declares": {
            "createAttributes": "engine", "addBehaviourGoals": "ported", "getAmbientSound": "engine", "getHurtSound": "elsewhere",
            "getDeathSound": "elsewhere", "getStepSound": "engine", "populateDefaultEquipmentSlots": "ported",
            "getRangedWeaponType": "ported", "getMaxRangedAttackDistance": "ported", "getProjectile": "ported", "getRangedAttackSound": "ported",
            "getPreferredWeaponType": "ported", "getConversionSound": "ported", "convertsToWhenDrowning": "ported", "doHurtTarget": "ported",
            "getRangedAttackIntervalMin": "ported", "getRangedAttackIntervalMax": "ported",
            "makeStuckInBlock": "elsewhere",            # (gen_physics.FREE_IN_SNOW)
            "performRangedAttack": "ported", "convertsWhenFreezing": "ported",
        },
    },
}


def emit(j) -> str:
    return j.set("kPreferredWeapons", "item", "frostbite_preferred_weapons",
                 "Frostbite.getPreferredWeaponType: ItemTags.FROSTBITE_PREFERRED_WEAPONS (server/mobs/pickup.cpp)")
