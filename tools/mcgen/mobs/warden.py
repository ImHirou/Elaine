# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: the warden (net.minecraft.world.entity.monster.warden): a monster with a Brain that sees nobody - it hears, smells and
is touched, is the angrier at each of them for it, and goes for whom it is angry at. Its own code: server/mobs/mob_warden.cpp;
the book of whom it is angry at: warden_anger.hpp."""
from gen_brains import A, P, R, b, run_one
from mcgen import die

WARDEN = "net.minecraft.world.entity.monster.warden."

CLASSES = {
    "Warden": {
        "class": WARDEN + "Warden", "hooks": True,
        "nav": "warden", "stays": True, "walk_value": "none", "volume": 4.0,
        # (AngerLevel's of a calm one: what it says by how angry it is, and that it says nothing while it roars, digs or comes up,
        # is its hook's.)
        "ambient": "entity.warden.ambient",
        "reads": {"getAmbientSound": ["if (this.hasPose(Pose.ROARING)) goto L17;", "if (!this.isDiggingOrEmerging()) goto L19;"]},
        "saves": ["anger", "listener"],
        "declares": {
            "getAddEntityPacket": "ported", "recreateFromPacket": "client", "checkSpawnObstruction": "elsewhere",
            "getWalkTargetValue": "engine", "isInvulnerableTo": "ported", "isDiggingOrEmerging": "ported", "canRide": "elsewhere",
            "getSecondsToDisableBlocking": "ported", "nextStep": "engine", "createAttributes": "engine",
            "dampensVibrations": "elsewhere", "getSoundVolume": "engine", "getAmbientSound": "ported", "getHurtSound": "elsewhere",
            "getDeathSound": "elsewhere", "playStepSound": "engine", "doHurtTarget": "ported", "defineSynchedData": "ported",
            "getClientAngerLevel": "ported", "syncClientAngerLevel": "ported", "tick": "ported", "customServerAiStep": "ported",
            "ignoreExplosion": "ported", "makeBrain": "ported", "getBrain": "engine", "updateDynamicGameEventListener": "ported",
            "canAttack": "ported", "canTargetEntity": "ported", "applyDarknessAround": "ported", "addAdditionalSaveData": "ported",
            "readAdditionalSaveData": "ported", "playListeningSound": "ported", "getAngerLevel": "ported", "getActiveAnger": "ported",
            "clearAnger": "ported", "increaseAngerAt": "ported", "getEntityAngryAt": "ported", "getTarget": "ported",
            "removeWhenFarAway": "engine", "finalizeSpawn": "ported", "hurtServer": "ported", "setAttackTarget": "ported",
            "getDefaultDimensions": "ported", "isPushable": "ported", "doPush": "ported", "getAngerManagement": "ported",
            "createNavigation": "engine", "getVibrationData": "ported", "getVibrationUser": "ported",
            # its heart, its tendrils, the dust it digs up, what each pose sets going
            "handleEntityEvent": "client", "getHeartBeatDelay": "client", "getTendrilAnimation": "client", "getHeartAnimation": "client",
            "clientDiggingParticles": "client", "onSyncedDataUpdated": "client",
        },
    },
}

# GroundPathNavigation, whose PathFinder counts what a step is long on the ground alone ("from.distanceToXZ(to)"): ai::Walker's
# `level_steps`.
NAVIGATIONS = {"warden": "Warden$1"}
INNER_NAVIGATIONS = {"Warden$1"}

# What else mob_warden.cpp is a port of.
HELD = {
    WARDEN + "Warden": "02c4e10898dd",
    WARDEN + "Warden$1": "27592a3ddc5e",
    WARDEN + "Warden$1$1": "ea0652199ea1",
    WARDEN + "Warden$VibrationUser": "c9f4c8a9ec93",
    WARDEN + "AngerLevel": "274e3cb66825",
    WARDEN + "AngerManagement": "d2914e67b3ae",
    WARDEN + "AngerManagement$1": "67449cbef291",
    WARDEN + "AngerManagement$Sorter": "ebc85847a068",
}

SENSORS = {
    # (NearestLivingEntitySensor's doTick, and the nearest of those that it may be after: a player before anybody else.)
    "WARDEN_ENTITY_SENSOR": {"class": "WardenEntitySensor", "rate": 20, "digest": "924f564e9685",
                             "requires": ["nearest_living_entities", "nearest_visible_living_entities", "nearest_attackable"]},
}

BEHAVIORS = {
    "Digging": {"shape": "behavior", "duration": "args", "requires": [("attack_target", A), ("walk_target", A)],
                "digest": {"warden.Digging": "9e942430ecc7"}},
    "Emerging": {"shape": "behavior", "duration": "args", "requires": [("is_emerging", P), ("walk_target", A), ("look_target", R)],
                 "digest": {"warden.Emerging": "b90a761f6304"}},
    # ("super(ImmutableMap.of())": Behavior's own sixty ticks - it goes on for none of them.)
    "ForceUnmount": {"shape": "behavior", "duration": (60, 60), "requires": [], "digest": {"warden.ForceUnmount": "a5ff980bc4ba"}},
    # (WardenAi.ROAR_DURATION: below, held with the brain's constants.)
    "Roar": {"shape": "behavior", "duration": (84, 84), "digest": {"warden.Roar": "b743eae8b9d8"},
             "requires": [("roar_target", P), ("attack_target", A), ("roar_sound_cooldown", R), ("roar_sound_delay", R)]},
    "SetRoarTarget": {"shape": "oneshot", "digest": {"warden.SetRoarTarget": "e61ee5566c2c"},
                      "requires": [("roar_target", A), ("attack_target", A), ("cant_reach_walk_target_since", R)]},
    "SetWardenLookTarget": {"shape": "oneshot", "digest": {"warden.SetWardenLookTarget": "d333a7a9f926"},
                            "requires": [("look_target", R), ("disturbance_location", R), ("roar_target", R), ("attack_target", A)]},
    "Sniffing": {"shape": "behavior", "duration": "args", "digest": {"warden.Sniffing": "4be66cd5adc6"},
                 "requires": [("is_sniffing", P), ("attack_target", A), ("walk_target", A), ("look_target", R), ("nearest_attackable", R),
                              ("disturbance_location", R), ("sniff_cooldown", R)]},
    "SonicBoom": {"shape": "behavior", "duration": (60, 60), "digest": {"warden.SonicBoom": "a99b84f43ff2"},
                  "requires": [("attack_target", P), ("sonic_boom_cooldown", A), ("sonic_boom_sound_cooldown", R),
                               ("sonic_boom_sound_delay", R)]},
    "TryToSniff": {"shape": "oneshot", "digest": {"warden.TryToSniff": "63db26411869"},
                   "requires": [("is_sniffing", R), ("walk_target", R), ("sniff_cooldown", A), ("nearest_attackable", P),
                                ("disturbance_location", A)]},
    "WardenAi.DIG_COOLDOWN_SETTER": {"id": "WardenDigCooldown", "shape": "oneshot", "requires": [("dig_cooldown", R)],
                                     "digest": {WARDEN + "WardenAi": "da220d80972e"}},
    # Two of the shared kinds with what its class hands them: whom it lets be is asked of it, never of how long it could not get
    # there, and it is told of it; and it looks at the one it is after, as far as it follows.
    "StopAttackingIfTargetInvalid.warden": {"id": "WardenLetsBe", "shape": "oneshot",
                                            "requires": [("attack_target", P), ("cant_reach_walk_target_since", R)],
                                            "digest": {"StopAttackingIfTargetInvalid": "97c4ed80b777"}},
    "SetEntityLookTarget.warden": {"id": "WardenLooksAtTarget", "shape": "oneshot",
                                   "requires": [("look_target", A), ("nearest_visible_living_entities", P)],
                                   "digest": {"SetEntityLookTarget": "f70efdf8ba3f"}},
}

SET_ROAR_TARGET = b("SetRoarTarget.create(&Warden.getEntityAngryAt)", "SetRoarTarget")

BRAINS = {
    "Warden": {
        "class": WARDEN + "Warden",
        "memories": ["nearest_visible_nemesis", "recent_projectile", "touch_cooldown", "vibration_cooldown"],
        "sensors": ["NEAREST_PLAYERS", "WARDEN_ENTITY_SENSOR"],
        "ai": WARDEN + "WardenAi", "ai_digest": "da220d80972e",
        "provider": "&WardenAi.getActivities", "handed_on": {"initFightActivity": "body"},
        "activities": [
            {"method": "initCoreActivity", "activity": "core", "first": 0, "rows": [
                b("new Swim(0.8f)", "Swim", f=[0.8]),
                b("SetWardenLookTarget.create()", "SetWardenLookTarget"),
                b("new LookAtTargetSink(45, 90)", "LookAtTargetSink", duration=(45, 90)),
                b("new MoveToTargetSink()", "MoveToTargetSink"),
            ]},
            {"method": "initEmergeActivity", "activity": "emerge", "first": 5, "memory": "is_emerging", "rows": [
                b("new Emerging(EMERGE_DURATION)", "Emerging", duration=(134, 134)),
            ]},
            {"method": "initDiggingActivity", "activity": "dig", "pairs": True, "set": "ImmutableSet",
             "requires": [("roar_target", A), ("dig_cooldown", A)], "rows": [
                (0, b("new ForceUnmount()", "ForceUnmount")),
                (1, b("new Digging(DIGGING_DURATION)", "Digging", duration=(100, 100))),
            ]},
            {"method": "initIdleActivity", "activity": "idle", "first": 10, "rows": [
                SET_ROAR_TARGET,
                b("TryToSniff.create()", "TryToSniff"),
                run_one([(b("RandomStroll.stroll(0.5f)", "RandomStroll", f=[0.5]), 2),
                         (b("new DoNothing(30, 60)", "DoNothing", duration=(30, 60)), 1)],
                        requires=[("is_sniffing", A)]),
            ]},
            {"method": "initRoarActivity", "activity": "roar", "first": 10, "memory": "roar_target", "rows": [
                b("new Roar()", "Roar"),
            ]},
            {"method": "initFightActivity", "activity": "fight", "first": 10, "memory": "attack_target", "rows": [
                b("DIG_COOLDOWN_SETTER", "WardenAi.DIG_COOLDOWN_SETTER"),
                b("StopAttackingIfTargetInvalid.create(&WardenAi.lambda$initFightActivity$0[body], &WardenAi.onTargetInvalid, 0)",
                  "StopAttackingIfTargetInvalid.warden"),
                b("SetEntityLookTarget.create(&WardenAi.lambda$initFightActivity$1[body], "
                  "(float)body.getAttributeValue(Attributes.FOLLOW_RANGE))", "SetEntityLookTarget.warden"),
                b("SetWalkTargetFromAttackTargetIfTargetOutOfReach.create(1.2f)", "SetWalkTargetFromAttackTargetIfTargetOutOfReach", f=[1.2]),
                b("new SonicBoom()", "SonicBoom"),
                b("MeleeAttack.create(18)", "MeleeAttack", n=[18]),
            ]},
            {"method": "initInvestigateActivity", "activity": "investigate", "first": 5, "memory": "disturbance_location", "rows": [
                SET_ROAR_TARGET,
                b("GoToTargetLocation.create(MemoryModuleType.DISTURBANCE_LOCATION, 2, 0.7f)", "GoToTargetLocation",
                  memory="disturbance_location", f=[0.7], n=[2]),
            ]},
            {"method": "initSniffingActivity", "activity": "sniff", "first": 5, "memory": "is_sniffing", "rows": [
                SET_ROAR_TARGET,
                b("new Sniffing(SNIFFING_DURATION)", "Sniffing", duration=(84, 84)),
            ]},
        ],
        "update": ["emerge", "dig", "roar", "fight", "investigate", "sniff", "idle"],
        "constants": {"EMERGE_DURATION": "Mth.ceil(133.59999f)", "DIGGING_DURATION": "Mth.ceil(100.0f)", "ROAR_DURATION": "Mth.ceil(84.0f)",
                      "SNIFFING_DURATION": "Mth.ceil(83.2f)"},
    },
}


def emit(j) -> str:
    entities = {t["name"]: t for t in j.game["entities"]["types"]}
    chest = entities["minecraft:warden"]["attachments"].get("WARDEN_CHEST")
    if not chest or len(chest) != 1 or chest[0][0] or chest[0][2]:
        die(f"the warden's WARDEN_CHEST is {chest}: its sonic boom comes out of a place right over its feet (mob_warden.cpp: shriek)")
    return (f"// EntityAttachment.WARDEN_CHEST: how high over its feet its sonic boom comes out of it.\n"
            f"inline constexpr double kChest = {chest[0][1]!r};\n")
