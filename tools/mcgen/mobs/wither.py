# SPDX-License-Identifier: GPL-3.0-or-later
"""The wither (server/mobs/mob_wither.cpp) and what it shoots (server/mobs/wither_skulls.cpp)."""

BOSS = "net.minecraft.world.entity.boss.wither."

GOALS = {
    # It has every flag but the targets' while it gathers its strength: nothing else that goes, jumps or looks begins.
    "WitherBoss$WitherDoNothingGoal": {"flags": "MOVE LOOK JUMP", "declares": {"canUse"},
                                       "digest": {BOSS + "WitherBoss$WitherDoNothingGoal": "41a794dbc109"}},
}
SELECTORS = {"WitherBoss.LIVING_ENTITY_SELECTOR": "kSelectWitherPrey"}

CLASSES = {
    # It is after all that lives and is no friend of its (#wither_friends: the undead): its middle head by its goals, the two
    # beside it each by itself, in customServerAiStep.
    "WitherBoss": {
        "class": BOSS + "WitherBoss", "hooks": True,
        "ambient": "entity.wither.ambient", "nav": "flying", "nav_says": {"float": True}, "fly_control": (10, False),
        "saves": ["Invul"],
        "goals": [
            ("goal", 0, "WitherBoss$WitherDoNothingGoal", "", {}),
            ("goal", 2, "RangedAttackGoal", "1, 40, 20.0f", {"speed": 1.0, "interval": 40, "radius": 20.0}),
            ("goal", 5, "WaterAvoidingRandomFlyingGoal", "1", {"speed": 1.0}),
            ("goal", 6, "LookAtPlayerGoal", "Player.class, 8.0f", {"distance": 8.0}),
            ("goal", 7, "RandomLookAroundGoal", "", {}),
            ("target", 1, "HurtByTargetGoal", "new Class[0]", {"alert": False}),
            ("target", 2, "NearestAttackableTargetGoal", "LivingEntity.class, 0, 0, 0, LIVING_ENTITY_SELECTOR",
             {"target": "LivingEntity", "interval": 0, "must_see": False, "selector": "WitherBoss.LIVING_ENTITY_SELECTOR"}),
        ],
        "lambdas": {
            "lambda$static$0": ["if (target.is(EntityTypeTags.WITHER_FRIENDS)) goto L21;", "if (!target.attackable()) goto L21;",
                                "goto L22;  // carrying 1"],
            "lambda$new$0": "e.setDarkenScreen(1);",
        },
        "declares": {
            "createNavigation": "engine", "registerGoals": "ported", "defineSynchedData": "ported",
            "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported", "setCustomName": "ported",
            "getAmbientSound": "engine", "getHurtSound": "elsewhere", "getDeathSound": "elsewhere",
            # (what moves it: phys::wither_heads, Game::acts_first. What it turns its two heads by is its client's to draw, and
            # nothing here asks for it: what they shoot leaves by where its body is turned.)
            "aiStep": "ported",
            "customServerAiStep": "ported", "canDestroy": "ported", "makeInvulnerable": "ported",
            "makeStuckInBlock": "engine",       # (gen_physics.FLIES: never_held)
            "startSeenByPlayer": "ported", "stopSeenByPlayer": "ported",
            "getHeadX": "ported", "getHeadY": "ported", "getHeadZ": "ported", "rotlerp": "client",
            "performRangedAttack": "ported", "hurtServer": "ported", "dropCustomDeathLoot": "ported", "checkDespawn": "ported",
            "addEffect": "engine",              # (gen_effects.NEVER_AFFECTED)
            "createAttributes": "engine", "getHeadYRots": "client", "getHeadXRots": "client",
            "getInvulnerableTicks": "ported", "setInvulnerableTicks": "ported",
            "getAlternativeTarget": "ported", "setAlternativeTarget": "ported", "isPowered": "ported",
            "canRide": "engine",                # (gen_riding.NEVER_RIDES)
            "canUsePortal": "elsewhere",        # (Game::can_use_portal)
            "canBeAffected": "engine",          # (gen_effects.CLASS_IMMUNITY)
        },
    },
}

# ...the skull it shoots, and how one is built of soul sand and three skulls (server/blocks/golems.cpp).
HELD = {
    "net.minecraft.world.entity.projectile.hurtingprojectile.WitherSkull": "0ffdc6da3d02",
    "net.minecraft.world.level.block.WitherSkullBlock": "d23806755104",
}


def emit(j) -> str:
    return j.ids("kFriends", j.tag("entity_type", "wither_friends"), "#wither_friends: whom it is not after, and who does not hurt it (entity types, sorted)")
