# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: the giant: a Monster with no goals, which stands where it is put. What it thinks is a Monster's alone - it despawns, and
sooner in the light -; its size and its hundred health are its type's."""
from __future__ import annotations

ENTITY = "net.minecraft.world.entity."

# (The light: what a monster's is less than nought of. No goal of it asks: whether one may come by itself does, gen_spawning.WALK.)
WALK_VALUES = ["giant"]

CLASSES = {
    "Giant": {
        "class": ENTITY + "monster.Giant",
        "walk_value": "giant",
        "declares": {"createAttributes": "engine", "getWalkTargetValue": "ported"},
    },
}
