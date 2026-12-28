# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: the camel husk (CamelHusk extends Camel): a camel in all that it does - its Brain is Camel's (gen_brains.BRAINS), its body
and its hand too (server/mobs/mob_camel.cpp) -, but for what is said here and in server/mobs/mob_camel_husk.cpp."""
from __future__ import annotations

ENTITY = "net.minecraft.world.entity."

CLASSES = {
    "CamelHusk": {
        "class": ENTITY + "animal.camel.CamelHusk", "hooks": True,
        "ambient": "entity.camel_husk.ambient", "food": "#camel_husk_food", "offspring": "nothing", "stays": False,
        "reads": {
            "isMobControlled": "return this.getFirstPassenger() instanceof Mob;",
            "canMate": "return 0;", "canFallInLove": "return 0;",
            "interact": ["this.setPersistenceRequired();", "return super.interact(player, hand, location);"],
            "chargeSpeedModifier": "return 4.0f;",      # (Goals::charge_speed: goals_weapons.cpp)
        },
        "declares": {
            "removeWhenFarAway": "engine",
            "isMobControlled": "ported",                # (what CamelAi.CamelPanic asks: Behaviors::camel_panic_can_start)
            "interact": "ported",                       # (Game::interact_on: whatever comes of the hand)
            "canBeLeashed": "elsewhere",                # (gen_leashes.CAN)
            "isFood": "engine", "getAmbientSound": "engine",
            "canMate": "ported", "canFallInLove": "ported", "getBreedOffspring": "engine", "canBeABaby": "engine",
            "getDeathSound": "elsewhere", "getHurtSound": "elsewhere", "playStepSound": "engine",
            "getDashingSound": "ported", "getDashReadySound": "ported",     # (mounts.cpp)
            "getEatingSound": "ported", "getStandUpSound": "ported", "getSitDownSound": "ported", "getSaddleEquipSound": "ported",
            "chargeSpeedModifier": "ported",
        },
    },
}
