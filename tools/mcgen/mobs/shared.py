# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: what mobs of more than one family are made of: how what flies strolls by its Brain (server/mobs/flying.cpp), and what
they fight with (docs/conventions/mob-ai.md, "A mob's weapon"): a crossbow.

The crossbow's goal and the behaviour are server/mobs/goals_weapons.cpp and behaviors_weapons.cpp; what a mob uses in its hand is
server/mobs/item_use.cpp, which is a port of the classes under HELD."""
from __future__ import annotations

import gen_brains

A, P, R = gen_brains.A, gen_brains.P, gen_brains.R
ITEM = "net.minecraft.world.item."

GOALS = {
    # (mob, speedModifier, attackRadius)
    "RangedCrossbowAttackGoal": {"flags": "MOVE LOOK", "every_tick": True,
                                 "declares": {"canUse", "canContinueToUse", "stop", "requiresUpdateEveryTick", "tick"},
                                 "fields": {"speed": "speed", "radius": "f0"},
                                 "digest": {"RangedCrossbowAttackGoal": "68d49a35cb7e"}},
}

BEHAVIORS = {
    "CrossbowAttack": {"shape": "behavior", "duration": (1200, 1200), "requires": [("look_target", R), ("attack_target", P)],
                       "digest": {"CrossbowAttack": "11d0bb61c5cd"}},
    # RandomStroll.fly(speedModifier): "getTargetFlyPos(body, 10, 7)", whoever it is - an allay's, a ghastling's.
    "RandomStroll.fly": {"id": "RandomFly", "shape": "oneshot", "requires": [("walk_target", A)], "digest": {"RandomStroll": "8f42e028d354"}},
}

HELD = {
    "net.minecraft.world.entity.monster.CrossbowAttackMob": "3912cb458123",
    ITEM + "CrossbowItem": "44c321ec3200",
    ITEM + "ProjectileWeaponItem": "7320987d83a9",
    ITEM + "component.Consumable": "4525c5418c85",
}
