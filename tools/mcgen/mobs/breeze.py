# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: the breeze (net.minecraft.world.entity.monster.breeze): a monster with a Brain that jumps about whom it is after, and
shoots a charge of wind where it comes down. Its own code: server/mobs/mob_breeze.cpp."""
from gen_brains import A, P, R, b, run_one

BREEZE = "net.minecraft.world.entity.monster.breeze."

CLASSES = {
    "Breeze": {
        "class": BREEZE + "Breeze", "hooks": True,
        # (What its client makes: the server says nothing of it - playAmbientSound is its own.)
        "ambient": "entity.breeze.idle_air",
        "ambient_lines": ["if (!this.onGround()) goto L13;", "goto L16;  // carrying SoundEvents.BREEZE_IDLE_GROUND"],
        "max_head_y": 30, "head_rot_speed": 25,
        "declares": {
            "createAttributes": "engine", "getBrain": "engine", "makeBrain": "ported", "customServerAiStep": "ported",
            "getTarget": "ported", "canAttack": "ported", "getHurtBy": "ported", "withinInnerCircleRange": "ported",
            "getFiringYPosition": "ported", "isInvulnerableTo": "ported", "deflection": "elsewhere", "causeFallDamage": "ported",
            "getFluidJumpThreshold": "engine", "getMaxHeadYRot": "engine", "getHeadRotSpeed": "engine",
            "getHurtSound": "elsewhere", "getDeathSound": "elsewhere", "getMovementEmission": "engine",
            "registerDebugValues": "ported",
            # its animations, its trail of the block under it, its whirling and what it says by itself (Level.playLocalSound and
            # addParticle, which a server's level leaves empty): all of its tick() is that
            "tick": "client", "onSyncedDataUpdated": "client", "resetAnimations": "client", "resetJumpTrail": "client",
            "emitJumpTrailParticles": "client", "emitGroundParticles": "client", "playWhirlSound": "client",
            "getAmbientSound": "client", "playAmbientSound": "ported",
        },
    },
}

# What else mob_breeze.cpp, wind_charges.cpp and the debug value `breezes` are ports of.
HELD = {
    BREEZE + "Breeze": "d78084bf4124",
    BREEZE + "BreezeUtil": "3e0f619b7192",
    "net.minecraft.world.entity.projectile.hurtingprojectile.windcharge.BreezeWindCharge": "6736267e3c3c",
    "net.minecraft.util.debug.DebugBreezeInfo": "e4d34d939a32",
}

SENSORS = {
    # (NearestLivingEntitySensor's doTick, and whom of those it may attack.)
    "BREEZE_ATTACK_ENTITY_SENSOR": {"class": "BreezeAttackEntitySensor", "rate": 20, "digest": "291039685403",
                                    "requires": ["nearest_living_entities", "nearest_visible_living_entities", "nearest_attackable"]},
}

BEHAVIORS = {
    "BreezeAi$SlideToTargetSink": {"id": "BreezeSlideToTargetSink", "shape": "behavior", "duration": "args",
                                   "requires": [("cant_reach_walk_target_since", R), ("path", A), ("walk_target", P)],
                                   "digest": {BREEZE + "BreezeAi$SlideToTargetSink": "673c31f0207d", "MoveToTargetSink": "a2cabe038ac2"}},
    # ("(SHOOT_INITIAL_DELAY_TICKS + 1) + SHOOT_RECOVER_DELAY_TICKS": fifteen, one and four.)
    "Shoot": {"id": "BreezeShoot", "shape": "behavior", "duration": (20, 20), "digest": {BREEZE + "Shoot": "97f3f0ca2770"},
              "requires": [("attack_target", P), ("breeze_shoot_cooldown", A), ("breeze_shoot_charging", A), ("breeze_shoot_recovering", A),
                           ("breeze_shoot", P), ("walk_target", A), ("breeze_jump_target", A)]},
    "LongJump": {"id": "BreezeLongJump", "shape": "behavior", "duration": (200, 200),
                 "digest": {BREEZE + "LongJump": "d4ae49e9f0cc", "LongJumpUtil": "c3e3a2eedaf4"},
                 "requires": [("attack_target", P), ("breeze_jump_cooldown", A), ("breeze_jump_inhaling", R), ("breeze_jump_target", R),
                              ("breeze_shoot", A), ("walk_target", A), ("breeze_leaving_water", R)]},
    "ShootWhenStuck": {"id": "BreezeShootWhenStuck", "shape": "behavior", "duration": (60, 60),
                       "digest": {BREEZE + "ShootWhenStuck": "1493f647b4fc"},
                       "requires": [("attack_target", P), ("breeze_jump_inhaling", A), ("breeze_jump_target", A), ("walk_target", A),
                                    ("breeze_shoot", A)]},
    "Slide": {"id": "BreezeSlide", "shape": "behavior", "duration": (60, 60), "digest": {BREEZE + "Slide": "5b96a27d2156"},
              "requires": [("attack_target", P), ("walk_target", A), ("breeze_jump_cooldown", A), ("breeze_shoot", A)]},
}

FINDERS = {"BreezeAi.NEAREST_ATTACKABLE": "kFinderBreezeNearest", "BreezeAi.HURT_BY": "kFinderBreezeHurtBy"}
STOPS = {"not Sensor.wasEntityAttackableLastNTicks(100)": "kStopBreezeLosesSight"}

BRAINS = {
    "Breeze": {
        "class": BREEZE + "Breeze",
        "sensors": ["NEAREST_LIVING_ENTITIES", "HURT_BY", "NEAREST_PLAYERS", "BREEZE_ATTACK_ENTITY_SENSOR"],
        "ai": BREEZE + "BreezeAi", "ai_digest": "1e713be87b75",
        "provider": "&BreezeAi.getActivities", "handed_on": {"initFightActivity": "breeze"},
        "default": "fight",
        "activities": [
            {"method": "initCoreActivity", "activity": "core", "first": 0, "rows": [
                b("new Swim(0.8f)", "Swim", f=[0.8]),
                b("new LookAtTargetSink(45, 90)", "LookAtTargetSink", duration=(45, 90)),
            ]},
            {"method": "initIdleActivity", "activity": "idle", "pairs": True, "rows": [
                # (The two lambdas: its NEAREST_ATTACKABLE, and of its HURT_BY the entity behind it, if that lives.)
                (0, b("StartAttacking.create(&BreezeAi.lambda$initIdleActivity$0)", "StartAttacking", finder="BreezeAi.NEAREST_ATTACKABLE")),
                (1, b("StartAttacking.create(&BreezeAi.lambda$initIdleActivity$1)", "StartAttacking", finder="BreezeAi.HURT_BY")),
                (2, b("new BreezeAi$SlideToTargetSink(20, 40)", "BreezeAi$SlideToTargetSink", duration=(20, 40))),
                (3, run_one([(b("new DoNothing(20, 100)", "DoNothing", duration=(20, 100)), 1),
                             (b("RandomStroll.stroll(0.6f)", "RandomStroll", f=[0.6]), 2)])),
            ]},
            {"method": "initFightActivity", "activity": "fight", "pairs": True, "set": "ImmutableSet",
             "requires": [("attack_target", P), ("walk_target", A)],
             "before": ["Objects.requireNonNull(Sensor.wasEntityAttackableLastNTicks(body, 100).negate());"], "rows": [
                (0, b("StopAttackingIfTargetInvalid.create(&BiPredicate.test[Sensor.wasEntityAttackableLastNTicks(body, 100).negate()])",
                      "StopAttackingIfTargetInvalid", stops="not Sensor.wasEntityAttackableLastNTicks(100)")),
                (1, b("new Shoot()", "Shoot")),
                (2, b("new LongJump()", "LongJump")),
                (3, b("new ShootWhenStuck()", "ShootWhenStuck")),
                (4, b("new Slide()", "Slide")),
            ]},
        ],
        "update": ["fight", "idle"],
    },
}
