# SPDX-License-Identifier: GPL-3.0-or-later
"""The ghast (net.minecraft.world.entity.monster.Ghast, 26.3): server/mobs/mob_ghast.cpp; and the happy ghast
(net.minecraft.world.entity.animal.happyghast): server/mobs/mob_happy_ghast.cpp."""
from __future__ import annotations

import json

from gen_brains import A, OWN, P, R, b, run_one
from mcgen import die

GHAST = "net.minecraft.world.entity.monster.Ghast"
HAPPY = "net.minecraft.world.entity.animal.happyghast."

CLASSES = {
    "Ghast": {        # (a Mob and an Enemy, and no Monster)
        "class": GHAST,
        "hooks": True,
        "ambient": "entity.ghast.ambient", "volume": 5.0,
        "saves": ["ExplosionPower"],
        "goals": [
            ("goal", 5, "Ghast$RandomFloatAroundGoal", "", {}),
            ("goal", 7, "Ghast$GhastLookGoal", "", {}),
            ("goal", 7, "Ghast$GhastShootFireballGoal", "", {}),
            ("target", 1, "NearestAttackableTargetGoal", "Player.class, 10, 1, 0, &Ghast.lambda$registerGoals$0[this]",
             {"target": "Player", "interval": 10, "must_see": True, "selector": "Ghast.lambda$registerGoals$0"}),
        ],
        "lambdas": {"lambda$registerGoals$0": ["if (Math.abs(target.getY() - this.getY()) > 4.0d) goto L23;", "goto L24;  // carrying 1"],
                    "lambda$new$0": "return 0;"},       # (its move control is never stopped)
        "declares": {
            "registerGoals": "ported", "isCharging": "ported", "setCharging": "ported", "getExplosionPower": "ported",
            "isReflectedFireball": "ported", "isInvulnerableTo": "ported", "hurtServer": "ported",
            "checkFallDamage": "elsewhere", "onClimbable": "elsewhere", "travel": "elsewhere",      # (gen_physics, gen_steps)
            "defineSynchedData": "ported", "createAttributes": "engine", "getSoundSource": "elsewhere",
            "getAmbientSound": "engine", "getHurtSound": "elsewhere", "getDeathSound": "elsewhere", "getSoundVolume": "engine",
            "checkGhastSpawnRules": "elsewhere", "getMaxSpawnClusterSize": "elsewhere",      # (gen_spawning)
            "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported",
            # (gen_leashes: what a ghast holds four leads by, and how far each lets go)
            "supportQuadLeashAsHolder": "elsewhere", "leashElasticDistance": "elsewhere", "leashSnapDistance": "elsewhere",
            "faceMovementDirection": "ported",
        },
    },
    # An Animal that has goals while it is grown and a Brain while it is not: each is taken from it as it comes to be the other
    # (ageBoundaryReached), and its controls and its navigation with it.
    "HappyGhast": {
        "class": HAPPY + "HappyGhast",
        "hooks": True,
        "ambient": "entity.happy_ghast.ambient",
        "ambient_lines": ["if (!this.isBaby()) goto L13;", "goto L16;  // carrying SoundEvents.GHASTLING_AMBIENT"],
        "volume": 4.0, "food": "#happy_ghast_food", "offspring": "happy_ghast", "baby": ("scale", 0.2375, 0.46875),
        "saves": ["still_timeout"],
        "reads": {      # (its hook's: a place in the air, best of all two blocks over something)
            "getWalkTargetValue": ["if (level.isEmptyBlock(pos)) goto L12;", "return 0;"],
            "getHappyGhastRestrictionRadius": ["if (this.isBaby()) goto L23;",
                                               "if (!this.getItemBySlot(EquipmentSlot.BODY).isEmpty()) goto L23;", "return 64;"],
        },
        "goals": [
            ("goal", 3, "HappyGhast$HappyGhastFloatGoal", "", {}),
            # (Of one that wears its harness, #happy_ghast_food alone: the goal's function asks.)
            ("goal", 4, "TemptGoal$ForNonPathfinders", "1, &HappyGhast.lambda$registerGoals$0[this], 0, 7.0d",
             {"speed": 1.0, "items": "#happy_ghast_tempt_items", "stop": 7.0}),
            ("goal", 5, "Ghast$RandomFloatAroundGoal", "16", {"distance": 16}),
        ],
        "lambdas": {"lambda$registerGoals$0": ["if (this.isWearingBodyArmor()) goto L14;", "if (!this.isBaby()) goto L24;"],
                    "lambda$adultGhastSetup$0": "return 1;", "lambda$babyGhastSetup$0": "return 1;"},     # (every goal goes)
        "declares": {
            "setServerStillTimeout": "ported", "createBabyNavigation": "ported", "registerGoals": "ported",
            "adultGhastSetup": "ported", "babyGhastSetup": "ported", "ageBoundaryReached": "ported",
            "createAttributes": "engine",
            "sanitizeScale": "engine",      # (no larger than it is made: and the attribute `scale` is given to nobody here, attributes.md)
            "checkFallDamage": "elsewhere", "onClimbable": "elsewhere", "travel": "elsewhere", "playStepSound": "elsewhere",
            "getWalkTargetValue": "ported",
            "canBreatheUnderwater": "elsewhere",        # (gen_damage: a young one does)
            "shouldStayCloseToLeashHolder": "elsewhere",        # (gen_leashes, and what is said of it below)
            "getVoicePitch": "elsewhere", "getSoundSource": "elsewhere", "getAmbientSoundInterval": "ported",
            "getAmbientSound": "ported", "getHurtSound": "ported", "getDeathSound": "ported", "getSoundVolume": "ported",
            "getMaxSpawnClusterSize": "elsewhere", "getDefaultDimensions": "engine", "getAgeScale": "engine",
            "getBreedOffspring": "engine", "canFallInLove": "ported", "isFood": "engine",
            "canUseSlot": "elsewhere", "canDispenserEquipIntoSlot": "ported",       # (Game::can_use_slot)
            "mobInteract": "ported", "doPlayerRide": "ported", "addPassenger": "ported", "removePassenger": "ported",
            "canAddPassenger": "elsewhere", "getControllingPassenger": "elsewhere",     # (gen_riding, server/riding.cpp)
            "getRiddenInput": "client", "getRiddenRotation": "ported", "tickRidden": "ported",
            "makeBrain": "ported", "getBrain": "engine", "customServerAiStep": "ported", "tick": "ported", "aiStep": "ported",
            "getHappyGhastRestrictionRadius": "ported", "checkRestriction": "ported", "continuousHeal": "ported",
            "defineSynchedData": "ported", "setLeashHolder": "ported", "isLeashHolder": "ported", "syncStayStillFlag": "ported",
            "staysStill": "ported", "supportQuadLeashAsHolder": "elsewhere", "getQuadLeashHolderOffsets": "client",
            "getLeashOffset": "client", "leashElasticDistance": "elsewhere", "leashSnapDistance": "elsewhere",
            "onElasticLeashPull": "ported", "notifyLeashHolder": "ported",
            "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported", "isOnStillTimeout": "ported",
            "scanPlayerAboveGhast": "ported", "createBodyControl": "ported", "canBeCollidedWith": "ported",
            # (what a server throws a player out for who floats on something else: nobody is thrown out for that here)
            "isFlyingVehicle": "elsewhere", "getDismountLocationForPassenger": "elsewhere",
        },
    },
}

GOALS = {
    # (mob, distanceToBlocks): how near something is to be to where it goes; 0: anywhere
    "Ghast$RandomFloatAroundGoal": {"flags": "MOVE", "declares": {"canUse", "canContinueToUse", "start"}, "fields": {"distance": "n"},
                                    "digest": {GHAST + "$RandomFloatAroundGoal": "57fc022a1967"}},
    "Ghast$GhastLookGoal": {"flags": "LOOK", "every_tick": True, "declares": {"canUse", "requiresUpdateEveryTick", "tick"},
                            "digest": {GHAST + "$GhastLookGoal": "a1fa120ca5fd"}},
    "Ghast$GhastShootFireballGoal": {"flags": "", "every_tick": True,
                                     "declares": {"canUse", "start", "stop", "requiresUpdateEveryTick", "tick"},
                                     "digest": {GHAST + "$GhastShootFireballGoal": "06e3ea8cbd86"}},
    "HappyGhast$HappyGhastFloatGoal": {"flags": "JUMP", "every_tick": True, "declares": {"canUse", "requiresUpdateEveryTick", "tick"},
                                       "digest": {HAPPY + "HappyGhast$HappyGhastFloatGoal": "2f192bdc2ba5", "FloatGoal": "ff9ac4141e22"}},
    # (mob, speedModifier, items, canScare, stopDistance): it is no PathfinderMob, and goes straight there by its move control
    "TemptGoal$ForNonPathfinders": {"id": "TemptStraight", "flags": "MOVE LOOK",
                                    "declares": {"canUse", "canContinueToUse", "start", "stop", "tick"},
                                    "fields": {"speed": "speed", "items": "items", "stop": "f0"},
                                    "digest": {"TemptGoal$ForNonPathfinders": "7c178ded4f53", "TemptGoal": "bab68a313cec"}},
}

# "Math.abs(target.getY() - getY()) <= 4.0": whom it is after is about as high up as it is.
SELECTORS = {"Ghast.lambda$registerGoals$0": "kSelectAboutAsHigh"}

# Their move control, and what a happy ghast has in the place of Mob's other two.
HELD = {
    GHAST + "$GhastMoveControl": "da7145e773f7",
    HAPPY + "HappyGhast$HappyGhastLookControl": "d47ce1f4ab81",
    HAPPY + "HappyGhast$HappyGhastBodyRotationControl": "0e8966d03d37",
}

SENSORS = {
    # (AdultSensor's doTick: what it takes for one of them is #followable_friendly_mobs that are grown.)
    "NEAREST_ADULT_ANY_TYPE": {"class": "AdultSensorAnyType", "typed": "AdultSensor", "rate": 20, "digest": "64c0fba909ab",
                               "requires": ["nearest_visible_adult", "nearest_visible_living_entities"]},
}

# What a ghastling's brain has of others' behaviours that they are made with other words for: where one that flies runs to, that it
# looks who tempts it in the eyes and goes there, whom it follows.
BEHAVIORS = {
    "fly.AnimalPanic": {"id": "FlyingPanic", "shape": "behavior", "requires": [("is_panicking", R), ("hurt_by", R)], "duration": (100, 120),
                        "digest": {"AnimalPanic": "7ea32970ee32"}},
    "eyes.FollowTemptation": {"id": "FollowTemptationByEyes", "shape": "behavior", "duration": (60, 60), "no_timeout": True,
                              "digest": {"FollowTemptation": "11cd28902eb1"},
                              "requires": [("look_target", R), ("walk_target", R), ("temptation_cooldown_ticks", A), ("tempting_player", P),
                                           ("breed_target", A), ("is_panicking", A)]},
    "BabyFollowAdult.of": {"id": "BabyFollowSomebody", "shape": "oneshot", "requires": [(OWN, P), ("look_target", R), ("walk_target", A)],
                           "digest": {"BabyFollowAdult": "6a80e9f60af2"}},
}

BRAINS = {
    "HappyGhast": {
        "class": HAPPY + "HappyGhast",
        "sensors": ["NEAREST_LIVING_ENTITIES", "HURT_BY", "FOOD_TEMPTATIONS", "NEAREST_ADULT_ANY_TYPE", "NEAREST_PLAYERS"],
        "ai": HAPPY + "HappyGhastAi", "ai_digest": "581fd0444e43",
        "activities": [
            {"method": "initCoreActivity", "activity": "core", "first": 0, "rows": [
                b("new Swim(0.8f)", "Swim", f=[0.8]),
                b("new AnimalPanic(2, 0)", "fly.AnimalPanic", f=[2.0], n=[0]),
                b("new LookAtTargetSink(45, 90)", "LookAtTargetSink", duration=(45, 90)),
                b("new MoveToTargetSink()", "MoveToTargetSink"),
                b("new CountDownCooldownTicks(MemoryModuleType.TEMPTATION_COOLDOWN_TICKS)", "CountDownCooldownTicks",
                  memory="temptation_cooldown_ticks"),
            ]},
            {"method": "initIdleActivity", "activity": "idle", "pairs": True, "rows": [
                # (Its lambdas: "return Float.valueOf(1.25f);", "return Double.valueOf(3.0d);", and twice "return Float.valueOf(1.1f);".)
                (1, b("new FollowTemptation(&HappyGhastAi.lambda$initIdleActivity$0, &HappyGhastAi.lambda$initIdleActivity$1, 1)",
                      "eyes.FollowTemptation", f=[1.25, 3.0, 3.0])),
                (2, b("BabyFollowAdult.create(ADULT_FOLLOW_RANGE, &HappyGhastAi.lambda$initIdleActivity$2, "
                      "MemoryModuleType.NEAREST_VISIBLE_PLAYER, 1)", "BabyFollowAdult.of", f=[1.1], n=[3, 16], memory="nearest_visible_player")),
                (3, b("BabyFollowAdult.create(ADULT_FOLLOW_RANGE, &HappyGhastAi.lambda$initIdleActivity$3, "
                      "MemoryModuleType.NEAREST_VISIBLE_ADULT, 1)", "BabyFollowAdult.of", f=[1.1], n=[3, 16], memory="nearest_visible_adult")),
                (4, run_one([(b("RandomStroll.fly(1)", "RandomStroll.fly", f=[1.0]), 1),
                             (b("SetWalkTargetFromLookTarget.create(1, 3)", "SetWalkTargetFromLookTarget", f=[1.0], n=[3]), 1)])),
            ]},
            {"method": "initPanicActivity", "activity": "panic", "pairs": True, "requires": [("is_panicking", P)], "rows": []},
        ],
        "update": ["panic", "idle"],
        "constants": {"ADULT_FOLLOW_RANGE": "UniformInt.of(3, 16)"},
    },
}


def _clouds(j) -> str:
    """Where the clouds of a dimension begin (EnvironmentAttributes.CLOUD_HEIGHT where CLOUD_COLOR is not all glass: Entity.isInClouds),
    by its type: what a dimension type says. Nothing else says anything of either but how light or dark they are."""
    height, color = "minecraft:visual/cloud_height", "minecraft:visual/cloud_color"
    for name in j.data.names:
        if name.startswith("data/minecraft/worldgen/biome/") and b"visual/cloud_" in j.data.zip.read(name):
            die(f"{name} says something of the clouds: Entity.isInClouds asks where it is, and the server knows a dimension's alone")
        if name.startswith("data/minecraft/timeline/"):
            tracks = json.loads(j.data.zip.read(name)).get("tracks", {})
            said = tracks.get(color, {"modifier": "multiply", "keyframes": []})
            if height in tracks or said.get("modifier") != "multiply" or any(not k["value"].startswith("#ff") for k in said["keyframes"]):
                die(f"{name} moves the clouds or takes them away: read EnvironmentAttributes and Entity.isInClouds again")
    text = j.fields_of("net.minecraft.world.attribute.WeatherAttributes")
    if text.count("EnvironmentAttributes.CLOUD_COLOR, ColorModifier.BLEND_TO_GRAY_ARGB") != 2 or "CLOUD_HEIGHT" in text:
        die("WeatherAttributes: rain does something else to the clouds than to gray them - read it again (tools/mcgen/mobs/ghasts.py)")
    defaults = j.fields_of("net.minecraft.world.attribute.EnvironmentAttributes")
    if "CLOUD_COLOR = register(\"visual/cloud_color\", EnvironmentAttribute.builder(AttributeTypes.ARGB_COLOR).defaultValue(ARGB.vector4fFromARGB32(0))" not in defaults:
        die("EnvironmentAttributes.CLOUD_COLOR: a dimension that says nothing of it has clouds now (tools/mcgen/mobs/ghasts.py)")
    rows = []
    for name in j.data.entries("dimension_type"):
        said = json.loads(j.data.zip.read(f"data/minecraft/dimension_type/{name.split(':', 1)[1]}.json")).get("attributes", {})
        has = color in said and not said[color].startswith("#00")
        if has and (height not in said or len(said[color]) != 9):
            die(f"{name}: clouds of the color {said[color]} at {said.get(height)}")
        rows.append(f"{{{'true' if has else 'false'}, {j.cfloat32(said[height] if has else 0.0)}}},  // {name}")
    return ("// Where the clouds of a dimension begin, by its type (EnvironmentAttributes.CLOUD_HEIGHT): Entity.isInClouds.\n"
            "struct Clouds {\n    bool any;\n    float bottom;\n};\n"
            "inline constexpr Clouds kClouds[] = {\n    " + "\n    ".join(rows) + "\n};\n")


def emit(j) -> str:
    return (_clouds(j) +
            j.ids("kAvoids", j.tag("block", "happy_ghast_avoids"), "BlockTags.HAPPY_GHAST_AVOIDS: what a happy ghast flies around") +
            j.ids("kFollowable", j.tag("entity_type", "followable_friendly_mobs"),
                  "EntityTypeTags.FOLLOWABLE_FRIENDLY_MOBS: whom a ghastling follows"))
