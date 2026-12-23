# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: a spear in a mob's hand (docs/conventions/mob-ai.md, "A mob's weapon"): the goal of the zombies, and the three
behaviours of a piglin's Brain. server/mobs/goals_weapons.cpp and behaviors_weapons.cpp; what it does to whom it touches is
KineticWeapon's (server/entities/combat.cpp) and LivingEntity.stabAttack (server/mobs/item_use.cpp)."""
from __future__ import annotations

import gen_brains

P, A = gen_brains.P, gen_brains.A

GOALS = {
    # (mob, speedModifierWhenCharging, speedModifierWhenRepositioning, approachDistance, targetInRangeRadius)
    "SpearUseGoal": {"flags": "MOVE LOOK", "declares": {"canUse", "canContinueToUse", "start", "stop", "tick"},
                     "fields": {"charging": "speed", "repositioning": "speed2", "approach": "f0", "in_range": "f1"},
                     "digest": {"SpearUseGoal": "2822abea62c3", "SpearUseGoal$SpearUseState": "cf4d980a603c"}},
}

BEHAVIORS = {
    # (speedModifierWhenRepositioning, approachDistance): f[0], f[1]
    "SpearApproach": {"shape": "behavior", "duration": (60, 60), "no_timeout": True, "requires": [("spear_status", A)],
                      "digest": {"SpearApproach": "6b9daac8ff35"}},
    # (speedModifierWhenCharging, speedModifierWhenRepositioning, targetInRangeRadius): f[0], f[1], f[2]
    "SpearAttack": {"shape": "behavior", "duration": (60, 60), "no_timeout": True, "requires": [("spear_status", P)],
                    "digest": {"SpearAttack": "8ba0b90fe4fe", "SpearAttack$SpearStatus": "5f61108a753d"}},
    # (speedModifierWhenRepositioning): f[0]
    "SpearRetreat": {"shape": "behavior", "duration": (100, 100), "requires": [("spear_status", P)], "digest": {"SpearRetreat": "f3a464f14c48"}},
}

HELD = {
    "net.minecraft.world.item.component.KineticWeapon": "8de71052dd3d",
    "net.minecraft.world.item.component.KineticWeapon$Condition": "848da6ffb821",
}
