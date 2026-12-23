# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: what more than one family of mobs is made of (tools/mcgen/mobs/__init__.py says what a module here may have)."""
from __future__ import annotations

from gen_brains import A

BEHAVIORS = {
    # (server/mobs/flying.cpp) RandomStroll.fly(speedModifier): "getTargetFlyPos(body, 10, 7)", whoever it is - an allay's, a ghastling's.
    "RandomStroll.fly": {"id": "RandomFly", "shape": "oneshot", "requires": [("walk_target", A)], "digest": {"RandomStroll": "8f42e028d354"}},
}
