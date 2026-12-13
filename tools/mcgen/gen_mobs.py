# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: what a mob's mind reads off a block state and off its own type (docs/conventions/mob-ai.md,
pathfinding.md).

Emitted (included by src/ai/):
  mobs.hpp         path::PathType's constants with their ids and default maluses; path::kState (one byte a block
                   state: its path type and the three bits of isPathfindable); path::kFloor (how high its collision
                   shape reaches: the floor of the cell above); mobs::kMalus (per entity type, what each path type
                   costs it: the maluses its classes' constructors set)
  state_path.bin   path::kState
  state_floor.bin  path::kFloor
  state_walk.bin   path::kWalk (what following a path asks of a state: is it a door, a fence, a cauldron)
                   mobs::kMobs, kRows, kMobOf: the mob types that think - their goals as rows, in the order
                   registerGoals adds them in - and what the engine asks of a type

Nothing here is computed: a state's path type is what the extractor was answered by
WalkNodeEvaluator.getPathTypeFromState itself (gamedata `states.path_type`), and whether a state can be walked,
swum or flown through by BlockState.isPathfindable (`states.pathfindable`).

The search itself is a port by hand (src/ai/path.cpp, walk_nodes.cpp) of the classes in PORTED: it is right for
the bytecode it was read from. `generate` holds each of them to what it was then - a class that reads otherwise
stops it, with the word to read the class again.
"""
from __future__ import annotations

import hashlib
import json
import re
import zipfile

import gen_physics
import mcgen
import pseudo
from mcgen import die, jar_for

PATH_TYPE = "net.minecraft.world.level.pathfinder.PathType"
# PathType in the order of its ids, with what each costs a mob that says nothing else (PathType.getMalus).
PATH_TYPES = [
    ("BLOCKED", -1.0), ("OPEN", 0.0), ("WALKABLE", 0.0), ("WALKABLE_DOOR", 0.0), ("TRAPDOOR", 0.0), ("POWDER_SNOW", -1.0),
    ("ON_TOP_OF_POWDER_SNOW", 0.0), ("FENCE", -1.0), ("LAVA", -1.0), ("WATER", 8.0), ("WATER_BORDER", 8.0), ("RAIL", 0.0),
    ("UNPASSABLE_RAIL", -1.0), ("FIRE_IN_NEIGHBOR", 8.0), ("FIRE", 16.0), ("DAMAGING_IN_NEIGHBOR", 8.0), ("DAMAGING", -1.0),
    ("DOOR_OPEN", 0.0), ("DOOR_WOOD_CLOSED", -1.0), ("DOOR_IRON_CLOSED", -1.0), ("BREACH", 4.0), ("LEAVES", -1.0),
    ("STICKY_HONEY", 8.0), ("COCOA", 0.0), ("DAMAGE_CAUTIOUS", 0.0), ("ON_TOP_OF_TRAPDOOR", 0.0),
    ("BIG_MOBS_CLOSE_TO_DANGER", 4.0),
]
# What WalkNodeEvaluator.checkNeighbourBlocks looks for around a cell that would be WALKABLE: a section that
# holds no state of these types has nothing for it to find (Chunk::danger_sections).
DANGER = ("DAMAGING", "FIRE", "LAVA", "WATER", "DAMAGE_CAUTIOUS")

# The classes src/ai is a port of, each with the digest of its bytecode as it was read (javap -p -c -constants,
# less the numbers of its constant pool). A new one: read the class again (mcgen.py pseudo <class>), port what
# changed, then enter the digest `generate` names.
PORTED = {
    "net.minecraft.world.level.pathfinder.BinaryHeap": "78d52a680c93",
    "net.minecraft.world.level.pathfinder.Node": "cdb4afe73872",
    "net.minecraft.world.level.pathfinder.Target": "ce47c529c8cf",
    "net.minecraft.world.level.pathfinder.Path": "bde0e41858a8",
    "net.minecraft.world.level.pathfinder.PathFinder": "cc58dee729f8",
    "net.minecraft.world.level.pathfinder.NodeEvaluator": "f9321f992bb9",
    "net.minecraft.world.level.pathfinder.WalkNodeEvaluator": "97ceadd20c6b",
    "net.minecraft.world.level.pathfinder.PathfindingContext": "1aefa1716f0f",
    # ...and of what follows a path and steers (src/ai/navigation.cpp, control.cpp)
    "net.minecraft.world.entity.ai.navigation.PathNavigation": "cfb31d858bee",
    "net.minecraft.world.entity.ai.navigation.GroundPathNavigation": "893d5b7b061e",
    "net.minecraft.world.entity.ai.control.MoveControl": "c505c5b291ff",
    "net.minecraft.world.entity.ai.control.LookControl": "4d337860f5fe",
    "net.minecraft.world.entity.ai.control.JumpControl": "27fdf17567c8",
    "net.minecraft.world.entity.ai.control.BodyRotationControl": "a25e69c0311e",
}
# What MoveControl.tick and PathNavigation.trimPath ask of the block a mob stands in or a node lies in: a bit a tag.
WALK_TAGS = ("doors", "fences", "cauldrons")

# Mob.setPathfindingMalus as a class's constructor calls it: what a path type costs every mob of that class,
# where that is not PathType's own. The class nearest the entity's own counts (a constructor runs after its
# superclass's).
MALUS = {
    "Animal": {"FIRE_IN_NEIGHBOR": 16.0, "FIRE": -1.0},
    "Chicken": {"WATER": 0.0},
    "AgeableWaterCreature": {"WATER": 0.0},
    "WaterAnimal": {"WATER": 0.0},
    "Fox": {"DAMAGING_IN_NEIGHBOR": 0.0, "DAMAGING": 0.0},
    "Wolf": {"POWDER_SNOW": -1.0, "ON_TOP_OF_POWDER_SNOW": -1.0},
    "Enderman": {"WATER": -1.0},
    "Ravager": {"LEAVES": 0.0},
    "Strider": {"WATER": -1.0, "LAVA": 0.0, "FIRE_IN_NEIGHBOR": 0.0, "FIRE": 0.0},
    "AbstractPiglin": {"FIRE_IN_NEIGHBOR": 16.0, "FIRE": -1.0},
    "WitherSkeleton": {"LAVA": 8.0},
    "Drowned": {"WATER": 0.0},
    "ZombifiedPiglin": {"LAVA": 8.0},
    "AbstractVillager": {"FIRE_IN_NEIGHBOR": 16.0, "FIRE": -1.0},
    "CopperGolem": {"FIRE_IN_NEIGHBOR": 16.0, "DAMAGING_IN_NEIGHBOR": 16.0, "FIRE": -1.0},
    "Turtle": {"WATER": 0.0, "DOOR_IRON_CLOSED": -1.0, "DOOR_WOOD_CLOSED": -1.0, "DOOR_OPEN": -1.0},
    "Bee": {"FIRE": -1.0, "WATER": -1.0, "WATER_BORDER": 16.0, "COCOA": -1.0, "FENCE": -1.0},
    "Parrot": {"FIRE_IN_NEIGHBOR": -1.0, "FIRE": -1.0, "COCOA": -1.0},
    "Blaze": {"WATER": -1.0, "LAVA": 8.0, "FIRE_IN_NEIGHBOR": 0.0, "FIRE": 0.0},
    "Guardian": {"WATER": 0.0},
    "Goat": {"POWDER_SNOW": -1.0, "ON_TOP_OF_POWDER_SNOW": -1.0},
    "Frog": {"WATER": 4.0, "TRAPDOOR": -1.0},
    "Axolotl": {"WATER": 0.0},
    "Sniffer": {"WATER": -1.0, "ON_TOP_OF_POWDER_SNOW": -1.0, "DAMAGE_CAUTIOUS": -1.0},
    "Warden": {"UNPASSABLE_RAIL": 0.0, "DAMAGING": 8.0, "POWDER_SNOW": 8.0, "LAVA": 8.0, "FIRE": 0.0, "FIRE_IN_NEIGHBOR": 0.0},
    "Breeze": {"ON_TOP_OF_TRAPDOOR": -1.0, "FIRE": -1.0},
    "AbstractNautilus": {"WATER": 0.0},
}
# ...and who calls it anywhere else: a malus that changes while a mob lives is its port's to make, with the
# mob (or the goal) - until then the type's row is what its constructors set. {class: the methods}.
MALUS_ELSEWHERE = {
    "Sniffer": {"onPathfindingStart", "onPathfindingDone"},      # water costs it nothing for the length of a search
    "Creaking": {"setTransient"},                                # one a heart made walks through what hurts
    "FollowMobGoal": {"start", "stop"},                          # water is free while it follows, and its own again
    "FollowOwnerGoal": {"start", "stop"},
    "AmphibiousNodeEvaluator": {"prepare", "done"},              # water is free to what swims while it searches
}


# ---- a kind of goal (docs/conventions/mob-ai.md, "Goals are rows"): its class, the flags its constructor sets
# (Goal.setFlags), whether it asks for every tick (requiresUpdateEveryTick), and the methods of Goal it and its
# superclasses below Goal declare - with the digest of the bytecode server/goals_*.cpp was written from. The
# order is the id of a kind in C++ (gen::mobs::kGoal*); `left_out`: no kind of its own yet, and why.
GOAL = "net.minecraft.world.entity.ai.goal."
GOAL_METHODS = ("canUse", "canContinueToUse", "isInterruptable", "start", "stop", "requiresUpdateEveryTick", "tick")
GOALS = {
    "FloatGoal": {"flags": "JUMP", "every_tick": True, "declares": {"canUse", "requiresUpdateEveryTick", "tick"},
                  "digest": {"FloatGoal": "ff9ac4141e22"}},
    "PanicGoal": {"flags": "MOVE", "declares": {"canUse", "start", "stop", "canContinueToUse"}, "digest": {"PanicGoal": "8038361f7b17"}},
    "TemptGoal": {"flags": "MOVE LOOK", "declares": {"canUse", "canContinueToUse", "start", "stop", "tick"},
                  "digest": {"TemptGoal": "bab68a313cec"}},
    "WaterAvoidingRandomStrollGoal": {"flags": "MOVE", "declares": {"canUse", "canContinueToUse", "start", "stop"},
                                      "digest": {"WaterAvoidingRandomStrollGoal": "06ecfd94d729", "RandomStrollGoal": "b004d4c2b2a8"}},
    "LookAtPlayerGoal": {"flags": "LOOK", "declares": {"canUse", "canContinueToUse", "start", "stop", "tick"},
                         "digest": {"LookAtPlayerGoal": "39baeb9c2d5c"}},
    "RandomLookAroundGoal": {"flags": "MOVE LOOK", "every_tick": True,
                             "declares": {"canUse", "canContinueToUse", "start", "requiresUpdateEveryTick", "tick"},
                             "digest": {"RandomLookAroundGoal": "615607c12fe5"}},
    "BreedGoal": {"flags": "MOVE LOOK", "declares": {"canUse", "canContinueToUse", "stop", "tick"}, "digest": {"BreedGoal": "ca527ce24d5d"}},
    "FollowParentGoal": {"flags": "", "declares": {"canUse", "canContinueToUse", "start", "stop", "tick"},
                         "digest": {"FollowParentGoal": "40b168c4a302"}},
    "EatBlockGoal": {"flags": "MOVE LOOK JUMP", "declares": {"canUse", "canContinueToUse", "start", "stop", "tick"},
                     "digest": {"EatBlockGoal": "a36c52bedd29"}},
}
# (A kind that is a row and never runs - an operator is still told of it, goal_selectors - is entered with
# `left_out` and why in the place of its digest: there is none now.)
# What reads a place to go to (src/ai/random_pos.cpp), the conditions a target is held to and how a selector
# picks (src/ai/selector.hpp, server/mobs.cpp): held to their bytecode like PORTED.
PORTED_MIND = {
    # ...and what an animal is made of where it spawns and is bred (server/mob_animals.cpp)
    "net.minecraft.world.entity.animal.sheep.SheepColorSpawnRules": "ea5f2163e11c",
    "net.minecraft.world.entity.variant.VariantUtils": "34787242b5c0",
    "net.minecraft.world.entity.variant.PriorityProvider": "b28dc73ad141",
    "net.minecraft.world.entity.ConversionType": "77717155b737",
    "net.minecraft.world.entity.ConversionType$1": "101788253ad3",
    GOAL + "GoalSelector": "9a1e7e9e20c4",
    GOAL + "WrappedGoal": "0d5a1ef0479b",
    GOAL + "Goal": "7d80d19b70bf",
    "net.minecraft.world.entity.ai.util.RandomPos": "062daaa470ea",
    "net.minecraft.world.entity.ai.util.DefaultRandomPos": "d7072ec8e36e",
    "net.minecraft.world.entity.ai.util.LandRandomPos": "07614ce8638d",
    "net.minecraft.world.entity.ai.util.GoalUtils": "b61e0a230ca4",
    "net.minecraft.world.entity.ai.targeting.TargetingConditions": "ecafc80a7a88",
    "net.minecraft.world.entity.ai.sensing.Sensing": "18ac0b1d465c",
}

# ---- the mob classes that are ported: a type thinks when every class of its chain below Mob is entered here.
#   goals     the rows registerGoals adds, in its order: (selector, priority, class, the constructor's arguments
#             behind `this` as the bytecode has them, what the port makes of them). The generator reads the
#             class's registerGoals and stops where the two differ. A lambda is entered by its body; a goal
#             the class keeps in a field ("this.eatBlockGoal = new EatBlockGoal(this)") is read where it is added.
#   declares  every method the class declares, with a word for what was done about it:
#               "ported"        written here, where the comment says
#               "engine"        answered by a table of the type, or by what every mob's tick does
#               "elsewhere"     not a mind's: the game has it already, or it is another area's (what is saved, shown, bred)
#               "left out: ..." not done, and why - a type with one of these thinks "in part"
#               "client"        nothing a server does
#   and of a class that says them (each held to the method it is read from):
#     ambient     its ambient sound (getAmbientSound: a field of SoundEvents)
#     sounds      the registry of sound variants its sounds are of (getSoundSet), `sound_variants` True where an
#                 entity has one of its own (DATA_SOUND_VARIANT_ID) and False where it is the classic one's
#     interval    getAmbientSoundInterval          stays    removeWhenFarAway answers false
#     walk_value  getWalkTargetValue: "animal" (grass below), "mooshroom" (mycelium below)
#     volume      getSoundVolume
#     food        Animal.isFood: an item tag       offspring  getBreedOffspring: the entity type it makes
#     baby        its BABY_DIMENSIONS: (width, height, eye height)
#     variants    the registry its model's variant is of (DATA_VARIANT_ID), drawn where it spawns by the biome
ENTITY = "net.minecraft.world.entity."
VARIANTS = "left out: a variant off the components of a stack (a spawn egg that names one)"
PORTED_MOBS = {
    "PathfinderMob": {
        "class": ENTITY + "PathfinderMob",
        "declares": {
            "getWalkTargetValue": "engine", "checkSpawnRules": "elsewhere", "isPathFinding": "engine", "isPanicking": "ported",
            "shouldStayCloseToLeashHolder": "left out: leashes", "closeRangeLeashBehaviour": "left out: leashes",
            "whenLeashedTo": "left out: leashes", "followLeashSpeed": "left out: leashes",
        },
    },
    "AgeableMob": {     # server/ageable.cpp
        "class": ENTITY + "AgeableMob",
        "declares": {
            # (finalizeSpawn: a baby is drawn only into a group that spawns together - natural spawning's.)
            "finalizeSpawn": "elsewhere", "getBreedOffspring": "engine", "mobInteract": "ported",
            "canUseGoldenDandelion": "ported", "setAgeLockedData": "ported", "setAgeLocked": "ported",
            "defineSynchedData": "elsewhere", "canBreed": "engine", "getAge": "ported", "ageUp": "ported",
            "setAge": "ported", "addAdditionalSaveData": "elsewhere", "canBeABaby": "elsewhere", "readAdditionalSaveData": "elsewhere",
            "onSyncedDataUpdated": "elsewhere", "aiStep": "ported", "canAgeUp": "ported", "makeAgeLockedParticle": "ported",
            "ageBoundaryReached": "left out: riding (a boat that a grown one no longer fits)", "getBabyStartAge": "engine",
            "isBaby": "ported", "setBaby": "ported", "getSpeedUpSecondsWhenFeeding": "ported", "getForcedAge": "ported",
            "getForcedAgeTimer": "ported", "isAgeLocked": "ported",
        },
    },
    "Animal": {         # server/mob_animals.cpp
        "class": ENTITY + "animal.Animal",
        "interval": 120, "stays": True, "walk_value": "animal",
        "declares": {
            "createAnimalAttributes": "engine", "customServerAiStep": "ported", "aiStep": "ported",
            "actuallyHurt": "ported", "getWalkTargetValue": "ported", "addAdditionalSaveData": "ported",
            "readAdditionalSaveData": "ported", "checkAnimalSpawnRules": "elsewhere", "isBrightEnoughToSpawn": "elsewhere",
            "getAmbientSoundInterval": "engine", "removeWhenFarAway": "engine", "getBaseExperienceReward": "elsewhere",
            "isFood": "engine", "mobInteract": "ported", "playEatingSound": "engine",
            "canFallInLove": "ported", "setInLove": "ported", "setInLoveTime": "ported",
            "getInLoveTime": "ported", "getLoveCause": "ported", "isInLove": "ported",
            "resetLove": "ported", "canMate": "ported",
            "spawnChildFromBreeding": "ported", "finalizeSpawnChildFromBreeding": "ported",
            "handleEntityEvent": "client", "getDismountLocationForPassenger": "left out: riding",
        },
    },
    "AbstractCow": {
        "class": ENTITY + "animal.cow.AbstractCow",
        "sounds": "cow_sound_variant", "sound_variants": False, "volume": 0.4, "food": "#cow_food",
        "goals": [
            ("goal", 0, "FloatGoal", "", {}),
            ("goal", 1, "PanicGoal", "2.0d", {"speed": 2.0}),
            ("goal", 2, "BreedGoal", "1", {"speed": 1.0}),
            ("goal", 3, "TemptGoal", "1.25d, &AbstractCow.lambda$registerGoals$0, 0", {"speed": 1.25, "items": "#cow_food"}),
            ("goal", 4, "FollowParentGoal", "1.25d", {"speed": 1.25}),
            ("goal", 5, "WaterAvoidingRandomStrollGoal", "1", {"speed": 1.0}),
            ("goal", 6, "LookAtPlayerGoal", "Player.class, 6.0f", {"distance": 6.0}),
            ("goal", 7, "RandomLookAroundGoal", "", {}),
        ],
        "lambdas": {"lambda$registerGoals$0": "return i.is(ItemTags.COW_FOOD);"},
        "declares": {
            "registerGoals": "ported", "isFood": "engine", "createAttributes": "engine", "getAmbientSound": "engine",
            "getHurtSound": "engine", "getDeathSound": "engine", "playStepSound": "left out: footsteps",
            "getSoundVolume": "engine", "getSoundSet": "engine",
            "mobInteract": "ported", "getDefaultDimensions": "engine",
        },
    },
    "Cow": {
        "class": ENTITY + "animal.cow.Cow",
        "sounds": "cow_sound_variant", "sound_variants": True, "variants": "cow_variant", "offspring": "cow", "baby": (0.45, 0.7, 0.69),
        "declares": {
            "defineSynchedData": "ported", "addAdditionalSaveData": "ported",
            "readAdditionalSaveData": "ported", "getBreedOffspring": "ported",
            "finalizeSpawn": "ported", "setVariant": "ported", "getVariant": "ported",
            "getSoundVariant": "ported", "setSoundVariant": "ported", "getSoundSet": "engine",
            "getDefaultDimensions": "engine", "get": VARIANTS, "applyImplicitComponents": VARIANTS,
            "applyImplicitComponent": VARIANTS,
        },
    },
    "MushroomCow": {
        "class": ENTITY + "animal.cow.MushroomCow",
        "walk_value": "mooshroom", "offspring": "mooshroom", "baby": (0.45, 0.7, 0.69),
        "declares": {
            "getWalkTargetValue": "ported", "checkMushroomSpawnRules": "elsewhere", "thunderHit": "left out: lightning",
            "defineSynchedData": "ported", "mobInteract": "ported", "shear": "ported", "readyForShearing": "ported",
            "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported", "getEffectsFromItemStack": "ported",
            "setVariant": "ported", "getVariant": "ported", "get": VARIANTS, "applyImplicitComponents": VARIANTS,
            "applyImplicitComponent": VARIANTS, "getDefaultDimensions": "engine", "getBreedOffspring": "ported",
            "getOffspringVariant": "ported",
        },
    },
    "Pig": {
        "class": ENTITY + "animal.pig.Pig",
        "sounds": "pig_sound_variant", "sound_variants": True, "variants": "pig_variant", "food": "#pig_food", "offspring": "pig",
        "baby": (0.45, 0.45, 0.40625),
        "goals": [
            ("goal", 0, "FloatGoal", "", {}),
            ("goal", 1, "PanicGoal", "1.25d", {"speed": 1.25}),
            ("goal", 3, "BreedGoal", "1", {"speed": 1.0}),
            ("goal", 4, "TemptGoal", "1.2d, &Pig.lambda$registerGoals$0, 0", {"speed": 1.2, "items": "carrot_on_a_stick"}),
            ("goal", 4, "TemptGoal", "1.2d, &Pig.lambda$registerGoals$1, 0", {"speed": 1.2, "items": "#pig_food"}),
            ("goal", 5, "FollowParentGoal", "1.1d", {"speed": 1.1}),
            ("goal", 6, "WaterAvoidingRandomStrollGoal", "1", {"speed": 1.0}),
            ("goal", 7, "LookAtPlayerGoal", "Player.class, 6.0f", {"distance": 6.0}),
            ("goal", 8, "RandomLookAroundGoal", "", {}),
        ],
        "lambdas": {"lambda$registerGoals$0": "return i.is(Items.CARROT_ON_A_STICK);",
                    "lambda$registerGoals$1": "return i.is(ItemTags.PIG_FOOD);"},
        "declares": {
            "registerGoals": "ported", "createAttributes": "engine", "getControllingPassenger": "left out: riding",
            "onSyncedDataUpdated": "left out: riding", "defineSynchedData": "ported",
            "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported",
            "getAmbientSound": "engine", "getHurtSound": "engine", "getDeathSound": "engine",
            "playEatingSound": "ported", "playStepSound": "left out: footsteps",
            "mobInteract": "left out: the saddle (what is fed to it is Animal's, and is there)", "canUseSlot": "left out: the saddle",
            "canDispenserEquipIntoSlot": "left out: the saddle", "getEquipSound": "left out: the saddle",
            "thunderHit": "left out: lightning", "tickRidden": "left out: riding", "getRiddenInput": "left out: riding",
            "getRiddenSpeed": "left out: riding", "boost": "left out: riding", "getDefaultDimensions": "engine",
            "getBreedOffspring": "ported", "isFood": "engine",
            "getLeashOffset": "client", "setVariant": "ported", "getVariant": "ported",
            "getSoundVariant": "ported", "setSoundVariant": "ported",
            "getSoundSet": "engine", "get": VARIANTS,
            "applyImplicitComponents": VARIANTS, "applyImplicitComponent": VARIANTS,
            "finalizeSpawn": "ported",
        },
    },
    "Sheep": {
        "class": ENTITY + "animal.sheep.Sheep",
        "ambient": "entity.sheep.ambient", "food": "#sheep_food", "offspring": "sheep", "baby": (0.45, 0.65, 0.65625),
        "goals": [
            ("goal", 0, "FloatGoal", "", {}),
            ("goal", 1, "PanicGoal", "1.25d", {"speed": 1.25}),
            ("goal", 2, "BreedGoal", "1", {"speed": 1.0}),
            ("goal", 3, "TemptGoal", "1.1d, &Sheep.lambda$registerGoals$0, 0", {"speed": 1.1, "items": "#sheep_food"}),
            ("goal", 4, "FollowParentGoal", "1.1d", {"speed": 1.1}),
            ("goal", 5, "EatBlockGoal", "", {}),
            ("goal", 6, "WaterAvoidingRandomStrollGoal", "1", {"speed": 1.0}),
            ("goal", 7, "LookAtPlayerGoal", "Player.class, 6.0f", {"distance": 6.0}),
            ("goal", 8, "RandomLookAroundGoal", "", {}),
        ],
        "lambdas": {"lambda$registerGoals$0": "return i.is(ItemTags.SHEEP_FOOD);"},
        "declares": {
            "registerGoals": "ported", "isFood": "engine", "customServerAiStep": "client", "aiStep": "client",
            "createAttributes": "engine", "defineSynchedData": "ported", "handleEntityEvent": "client",
            "getHeadEatPositionScale": "client", "getHeadEatAngleScale": "client", "mobInteract": "ported", "shear": "ported",
            "readyForShearing": "ported", "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported",
            "getAmbientSound": "engine", "getHurtSound": "elsewhere", "getDeathSound": "elsewhere",
            "playStepSound": "left out: footsteps", "getColor": "ported", "setColor": "ported", "get": "elsewhere",
            "applyImplicitComponents": VARIANTS, "applyImplicitComponent": VARIANTS, "isSheared": "ported", "setSheared": "ported",
            "getRandomSheepColor": "ported", "getDefaultDimensions": "engine", "getBreedOffspring": "ported", "ate": "ported",
            "finalizeSpawn": "ported",
        },
    },
    "Chicken": {
        "class": ENTITY + "animal.chicken.Chicken",
        "sounds": "chicken_sound_variant", "sound_variants": True, "variants": "chicken_variant", "food": "#chicken_food",
        "offspring": "chicken", "baby": (0.3, 0.4, 0.28125),
        "goals": [
            ("goal", 0, "FloatGoal", "", {}),
            ("goal", 1, "PanicGoal", "1.4d", {"speed": 1.4}),
            ("goal", 2, "BreedGoal", "1", {"speed": 1.0}),
            ("goal", 3, "TemptGoal", "1, &Chicken.lambda$registerGoals$0, 0", {"speed": 1.0, "items": "#chicken_food"}),
            ("goal", 4, "FollowParentGoal", "1.1d", {"speed": 1.1}),
            ("goal", 5, "WaterAvoidingRandomStrollGoal", "1", {"speed": 1.0}),
            ("goal", 6, "LookAtPlayerGoal", "Player.class, 6.0f", {"distance": 6.0}),
            ("goal", 7, "RandomLookAroundGoal", "", {}),
        ],
        "lambdas": {"lambda$registerGoals$0": "return i.is(ItemTags.CHICKEN_FOOD);"},
        "declares": {
            "registerGoals": "ported", "getSoundVariant": "ported", "setSoundVariant": "ported", "getSoundSet": "engine",
            "getDefaultDimensions": "engine", "createAttributes": "engine",
            # aiStep: what it does to its fall is the physics' (gen_physics: kFlutters); its eggs are the game's.
            "aiStep": "ported", "isFlapping": "client", "onFlap": "client", "getAmbientSound": "engine", "getHurtSound": "engine",
            "getDeathSound": "engine", "playStepSound": "left out: footsteps", "getBreedOffspring": "ported",
            "finalizeSpawn": "ported", "isFood": "engine",
            "getBaseExperienceReward": "left out: a jockey", "defineSynchedData": "ported", "readAdditionalSaveData": "ported",
            "addAdditionalSaveData": "ported", "setVariant": "ported", "getVariant": "ported", "get": "elsewhere",
            "applyImplicitComponents": "elsewhere", "applyImplicitComponent": "elsewhere",
            "removeWhenFarAway": "left out: a jockey", "positionRider": "left out: a jockey", "isChickenJockey": "left out: a jockey",
            "setChickenJockey": "left out: a jockey",
        },
    },
}
# The classes every mob's chain ends in: the engine's (server/mobs.cpp, src/ai, src/phys), not entered by class.
ENGINE_CLASSES = ("Mob", "LivingEntity", "Entity")
# What Mob itself answers where no class says otherwise.
MOB_DEFAULTS = {"interval": 80, "stays": False, "walk_value": "none", "volume": 1.0, "ambient": None,
                "max_head_x": 40, "max_head_y": 75, "head_rot_speed": 10, "sounds": None, "sound_variants": False, "food": None,
                "offspring": None, "baby": None, "variants": None}
WALK_VALUES = ["none", "animal", "mooshroom"]
# The keys of a sound variant's set (CowSoundVariant; PigSoundVariant.PigSoundSet has them all), in the order of
# gen::mobs::SoundSet; and which biomes give a farm animal its warm and its cold variant (the `spawn_conditions`
# of its variants: one of priority 1 a biome tag, the temperate one of priority 0 with no condition).
SOUND_KEYS = ("ambient_sound", "hurt_sound", "death_sound", "step_sound", "eat_sound")
VARIANT_BIOMES = {"warm": "#minecraft:spawns_warm_variant_farm_animals", "cold": "#minecraft:spawns_cold_variant_farm_animals"}


def _digest(version: str, cls: str) -> str:
    text = mcgen.javap_text(version, ["-p", "-c", "-constants"], [cls])
    text = re.sub(r"#\d+(,\s*\d+)?", "#", text)
    text = "\n".join(line for line in text.splitlines() if not line.startswith("Compiled from"))
    return hashlib.sha256(text.encode()).hexdigest()[:12]


def _malus_calls(version: str) -> dict[str, dict[str, list]]:
    """{class: {method: [(path type, malus)]}} of every class of the jar that names setPathfindingMalus."""
    with zipfile.ZipFile(jar_for(version, client=False)) as z:
        named = sorted(n[:-6].replace("/", ".") for n in z.namelist()
                       if n.startswith("net/minecraft/") and n.endswith(".class") and b"setPathfindingMalus" in z.read(n))
    out: dict[str, dict[str, list]] = {}
    for fq in named:
        short = fq.rsplit(".", 1)[1]
        method = ""
        for line in pseudo.pseudo(mcgen.javap_text(version, mcgen.JAVAP_CODE, [fq]), None, fields=False).splitlines():
            m = re.match(r"^  (?! )(?:[\w.$<>\[\]?, ]+ )?([\w$<>]+)\(.*\)(?: \{|;)$", line)
            if m:
                method = "<init>" if m.group(1) == short else m.group(1)
                continue
            m = re.search(r"setPathfindingMalus\((.*)\);?$", line)
            if not m:
                continue
            args = re.fullmatch(r"PathType\.(\w+), (-?[\d.]+)f?", m.group(1))
            out.setdefault(short, {}).setdefault(method, []).append((args.group(1), float(args.group(2))) if args else m.group(1))
    return out


def _methods(version: str, cls: str) -> dict[str, list[str]]:
    """{method: its lines} of a class, as `pseudo` prints them - a name that is overloaded keeps all its bodies."""
    short = cls.rsplit(".", 1)[1]
    out: dict[str, list[str]] = {}
    name = None
    for line in pseudo.pseudo(mcgen.javap_text(version, mcgen.JAVAP_CODE, [cls]), None, fields=False).splitlines():
        m = re.match(r"^  (?! )(?:[\w.$<>\[\]?, ]+ )?([\w$<>]+)\(.*\)(?: \{|;)$", line)
        if m:
            name = m.group(1)
            if name != short:
                out.setdefault(name, [])
            continue
        if line.startswith("  ") and not line.startswith("   "):     # (a field, the static block: no method's)
            name = None
            continue
        if name and name != short and line.startswith("    "):
            out[name].append(line.strip())
    return out


def _check_facts(version: str, die_at: str, entry: dict, methods: dict[str, list[str]]) -> None:
    """What PORTED_MOBS says of a class - its food, its young, its sounds - against the method that says it."""
    where = f"gen_mobs.PORTED_MOBS[{die_at}]"

    def first(method: str) -> str:
        return (methods.get(method) or [""])[0]

    def says(key: str, method: str, expected) -> None:
        if (key in entry) != bool(methods.get(method)):       # (a method with no body is abstract: not this class's to say)
            die(f"{where}: `{key}` and {entry['class']}.{method} - one is there without the other")
        if key in entry and first(method) != expected:
            die(f"{where}.{key}: {entry['class']}.{method} reads {first(method)!r}, not {expected!r}")

    food = entry.get("food", "#")
    says("food", "isFood", f"return itemStack.is(ItemTags.{food[1:].upper()});")
    young = entry.get("offspring", "")
    if ("offspring" in entry) != (f"= EntityTypes.{young.upper()}.create(level, EntitySpawnReason.BREEDING);" in first("getBreedOffspring")):
        die(f"{where}.offspring: {entry['class']}.getBreedOffspring begins {first('getBreedOffspring')!r}")
    ambient = entry.get("ambient", "")
    if "getAmbientSound" in methods and "sounds" not in entry:
        if first("getAmbientSound") != f"return SoundEvents.{ambient.split('.', 1)[-1].replace('.', '_').upper()};":
            die(f"{where}.ambient: {entry['class']}.getAmbientSound reads {first('getAmbientSound')!r}")
    if "sounds" in entry:
        # getSoundSet: the entity's own variant (a class with DATA_SOUND_VARIANT_ID), or the classic one of the registry.
        body = " ".join(methods.get("getSoundSet", []))
        own = "this.getSoundVariant()" in body or "getSoundVariant" in methods
        if "getSoundSet" not in methods or own != entry["sound_variants"]:
            die(f"{where}.sounds: {entry['class']}.getSoundSet reads {body!r}")
        for method in ("getAmbientSound", "getHurtSound", "getDeathSound"):
            if method in methods and "this.getSoundSet()." not in first(method):
                die(f"{where}.sounds: {entry['class']}.{method} reads {first(method)!r}, not its sound set")
    text = pseudo.pseudo(mcgen.javap_text(version, mcgen.JAVAP_CODE, [entry["class"]]), None, fields=True)
    m = re.search(r"^    BABY_DIMENSIONS = (.*);$", text, re.M)
    if "baby" in entry:
        w, h, eye = entry["baby"]
        if not m or not m.group(1).startswith(f"EntityDimensions.scalable({w!r}f, {h!r}f).withEyeHeight({eye!r}f)"):
            die(f"{where}.baby: {entry['class']}.BABY_DIMENSIONS is {m.group(1) if m else None}")
    elif m and die_at != "AbstractCow":     # (AbstractCow's are nobody's: both classes below it have their own)
        die(f"{where}: {entry['class']} has BABY_DIMENSIONS ({m.group(1)}) and no `baby`")
    if "variants" in entry and "DATA_VARIANT_ID" not in text:
        die(f"{where}.variants: {entry['class']} has no DATA_VARIANT_ID")


def _mob_rows(version: str, die_at: str, entry: dict) -> list[tuple]:
    """The goals of a class as its registerGoals adds them, held to the entry: (selector, priority, class, kind's params)."""
    methods = _methods(version, entry["class"])
    declared = {name for name in methods if not name.startswith("lambda$")}
    if declared != set(entry["declares"]):
        die(f"gen_mobs.PORTED_MOBS[{die_at}] does not name the methods {entry['class']} declares:\n"
            f"       new in the jar: {sorted(declared - set(entry['declares']))}\n"
            f"       gone from it:   {sorted(set(entry['declares']) - declared)}\n"
            "       read them (mcgen.py pseudo), then enter each with a word")
    for name, word in entry["declares"].items():
        if not (word in ("ported", "engine", "elsewhere", "client") or word.startswith("left out: ")):
            die(f"gen_mobs.PORTED_MOBS[{die_at}].declares[{name}]: '{word}' is no word for what was done about a method")
    for name, body in entry.get("lambdas", {}).items():
        if methods.get(name) != [body]:
            die(f"{entry['class']}.{name} reads {methods.get(name)}, gen_mobs.PORTED_MOBS[{die_at}] has {body!r}")
    read = []
    kept: dict[str, tuple] = {}     # a goal the class keeps in a field: the field -> (its class, its arguments)
    for line in methods.get("registerGoals", []):
        if m := re.fullmatch(r"this\.(\w+) = new ([\w$]+)\(this(?:, (.*))?\);", line):
            kept[m.group(1)] = (m.group(2), m.group(3) or "")
            continue
        if (m := re.fullmatch(r"this\.(goal|target)Selector\.addGoal\((\d+), this\.(\w+)\);", line)) and m.group(3) in kept:
            read.append((m.group(1), int(m.group(2)), *kept[m.group(3)]))
            continue
        m = re.fullmatch(r"this\.(goal|target)Selector\.addGoal\((\d+), new ([\w$]+)\(this(?:, (.*))?\)\);", line)
        if not m:
            die(f"{entry['class']}.registerGoals has a line gen_mobs cannot read: {line}")
        read.append((m.group(1), int(m.group(2)), m.group(3), m.group(4) or ""))
    _check_facts(version, die_at, entry, methods)
    entered = [(sel, prio, cls, args) for sel, prio, cls, args, _ in entry.get("goals", [])]
    if read != entered:
        diff = next((f"{a} in the jar, {b} entered" for a, b in zip(read + [None] * len(entered), entered + [None] * len(read)) if a != b), "")
        die(f"gen_mobs.PORTED_MOBS[{die_at}].goals are not the goals {entry['class']}.registerGoals adds: {diff}")
    return entry.get("goals", [])


def _check_goals(version: str) -> None:
    for name, kind in GOALS.items():
        if "left_out" in kind:
            continue
        declared: set[str] = set()
        flags = None
        for cls, digest in kind["digest"].items():
            now = _digest(version, GOAL + cls)
            if now != digest:
                die(f"{GOAL + cls} is not the class its goal was ported from (its bytecode reads {now}, gen_mobs.GOALS has "
                    f"{digest}):\n       read it again (mcgen.py pseudo {GOAL + cls}), port what changed, then enter {now}")
            methods = _methods(version, GOAL + cls)
            declared |= set(methods) & set(GOAL_METHODS)
        text = mcgen.javap_text(version, mcgen.JAVAP_CODE, [GOAL + c for c in kind["digest"]])
        found = re.findall(r"setFlags\(EnumSet\.of\(([^)]*)\)\)", pseudo.pseudo(text, None, fields=False))
        flags = " ".join(sorted({f.split(".")[-1] for call in found for f in call.split(", ")}, key=["MOVE", "LOOK", "JUMP", "TARGET"].index))
        if flags != kind["flags"]:
            die(f"{name} sets the flags '{flags}', gen_mobs.GOALS has '{kind['flags']}'")
        if declared != kind["declares"]:
            die(f"{name} declares {sorted(declared)} of Goal's methods, gen_mobs.GOALS has {sorted(kind['declares'])}: read what is new")
        if ("requiresUpdateEveryTick" in declared) != bool(kind.get("every_tick")):
            die(f"{name}: requiresUpdateEveryTick, and gen_mobs.GOALS says {'every tick' if kind.get('every_tick') else 'not every tick'}")
    for cls, digest in PORTED_MIND.items():
        now = _digest(version, cls)
        if now != digest:
            die(f"{cls} is not the class the mind was ported from (its bytecode reads {now}, gen_mobs.PORTED_MIND has {digest}):\n"
                f"       read it again (mcgen.py pseudo {cls}), port what changed, then enter {now}")


def _sound_sets(data, registry: str, sound_ids: dict) -> tuple[list[tuple], int, bool]:
    """The sets of a registry of sound variants, in the order of its ids: (the rows, the classic one's id, whether a
    variant has a set for the grown and one for the young - then two rows a variant, the grown one's first)."""
    names = data.entries(registry)
    rows, young = [], None
    for name in names:
        v = json.loads(data.zip.read(f"data/minecraft/{registry}/{name.split(':', 1)[1]}.json"))
        sets = [v["adult_sounds"], v["baby_sounds"]] if "adult_sounds" in v else [v]
        if set(v) not in ({"adult_sounds", "baby_sounds"}, set(SOUND_KEYS[:4])) or young not in (None, len(sets) == 2):
            die(f"{registry}/{name}: not the sounds gen_mobs knows a variant to have ({sorted(v)})")
        young = len(sets) == 2
        for one in sets:
            if not set(SOUND_KEYS[:4]) <= set(one) <= set(SOUND_KEYS):
                die(f"{registry}/{name}: a sound set of {sorted(one)}")
            rows.append(tuple(sound_ids[one[k]] if k in one else None for k in SOUND_KEYS))
    if "minecraft:classic" not in names:
        die(f"{registry}: no classic variant (what an entity is made with)")
    return rows, names.index("minecraft:classic"), bool(young)


def _climates(data, biome_tags: dict, biome_count: int) -> tuple[list[int], dict[str, int]]:
    """Which of a farm animal's variants a biome gives it - 0 temperate, 1 warm, 2 cold - and the ids of those in
    the three registries (which must agree: one table serves the cow, the pig and the chicken)."""
    ids = None
    for registry in ("cow_variant", "pig_variant", "chicken_variant"):
        names = data.entries(registry)
        for name in names:
            short = name.split(":", 1)[1]
            v = json.loads(data.zip.read(f"data/minecraft/{registry}/{short}.json"))
            want = [{"priority": 0}] if short == "temperate" else \
                [{"condition": {"type": "minecraft:biome", "biomes": VARIANT_BIOMES.get(short)}, "priority": 1}]
            if v.get("spawn_conditions") != want:
                die(f"{registry}/{short}: spawns where {v.get('spawn_conditions')} - VariantUtils.selectVariantToSpawn "
                    "is ported for a temperate variant anywhere and a warm and a cold one by a biome tag (gen_mobs._climates)")
        here = {short: names.index("minecraft:" + short) for short in ("temperate", "warm", "cold")}
        if len(names) != 3 or (ids is not None and here != ids):
            die(f"{registry}: its variants are not the three, in the order, of the other farm animals' ({names})")
        ids = here
    climate = [0] * biome_count
    for which, (short, tag) in enumerate(VARIANT_BIOMES.items(), start=1):
        for biome in biome_tags[tag[1:]]:
            if climate[biome]:
                die(f"a biome is in both {list(VARIANT_BIOMES.values())}: which variant spawns there is a draw nobody ported")
            climate[biome] = which
    return climate, ids


def _dye_mix(data, colors: list[str]) -> list[list[int]]:
    """DyeColor.findColorMixInRecipes: what two dyes make in a crafting grid - the shapeless recipes of exactly two
    dyes whose result is a dye. [a][b]: the colour's id, -1 where there is no such recipe."""
    dye = {f"minecraft:{c}_dye": i for i, c in enumerate(colors)}
    mix = [[-1] * len(colors) for _ in colors]
    for path in data.names:
        if not path.startswith("data/minecraft/recipe/"):
            continue
        r = json.loads(data.zip.read(path))
        if r.get("type") != "minecraft:crafting_shapeless" or len(r.get("ingredients", [])) != 2:
            continue
        if not all(isinstance(i, str) and i in dye for i in r["ingredients"]):
            if any(isinstance(i, str) and i in dye for i in r["ingredients"]) and r["result"].get("id") in dye:
                die(f"{path}: a dye of a dye and something gen_mobs._dye_mix does not read")
            continue
        if r["result"].get("id") not in dye:
            continue
        x, y = (dye[i] for i in r["ingredients"])
        mix[x][y] = mix[y][x] = dye[r["result"]["id"]]
    return mix


def emit(hdr: str, version: str, game: dict, static_regs: dict, fluid_tags: dict, block_tags: dict, item_tags: dict, cfloat32,
         data, biome_tags: dict) -> dict:
    """`fluid_tags`, `block_tags`, `item_tags`, `biome_tags`: the tags of fluids, blocks, items and biomes, flattened to
    ids (a biome's: its place among the names, sorted). `data`: the jar's data (gen.VanillaData)."""
    entity_ids = {name.split(":", 1)[1]: e["protocol_id"] for name, e in static_regs["minecraft:entity_type"]["entries"].items()}
    block_ids = static_regs["minecraft:block"]["entries"]
    block_names = sorted(block_ids, key=lambda name: block_ids[name]["protocol_id"])
    states = game["states"]
    n = states["state_count"]
    cols = states["columns"]

    # ---- PathType
    enum = game["enums"].get(PATH_TYPE)
    if enum is None:
        die(f"gamedata has no enum {PATH_TYPE} - run: mcgen.py gamedata")
    if [(c["name"], c["id"], float(c["malus"])) for c in enum] != [(name, i, malus) for i, (name, malus) in enumerate(PATH_TYPES)]:
        die("PathType is not what gen_mobs.PATH_TYPES has: a constant that is new, or a malus that changed - read "
            "WalkNodeEvaluator again for what it does with it, then update PATH_TYPES\n"
            f"       the jar: {[(c['name'], c['malus']) for c in enum]}")
    if states["legend"]["path_type"] != [name for name, _ in PATH_TYPES] or states["legend"]["pathfindable"] != ["LAND", "WATER", "AIR"]:
        die("gamedata states.path_type / pathfindable are not in PathType's and PathComputationType's order - run: mcgen.py gamedata")
    if len(PATH_TYPES) > 32:
        die("path::kState keeps a path type in five bits")
    if len(cols["path_type"]) != n or len(cols["pathfindable"]) != n:
        die("gamedata states.path_type: not a value a state - run: mcgen.py gamedata")
    # Where WalkNodeEvaluator asks FluidTags.ENTITY_FLOATABLE the port asks for water (world::holds_water).
    if set(fluid_tags.get("minecraft:entity_floatable", ())) != set(fluid_tags["minecraft:water"]):
        die("the fluid tag #entity_floatable is no longer #water: src/ai/walk_nodes.cpp asks world::holds_water for it")

    # A section says of itself whether it holds a fluid (Chunk::fluid_sections) and whether it has held anything
    # else of DANGER (danger_sections): water and lava must be fluids for that to be all of it.
    dry = [i for i in range(n) if PATH_TYPES[cols["path_type"][i]][0] in ("WATER", "LAVA") and cols["fluid_state"][i] == 0]
    if dry:
        die(f"states {dry[:8]} are WATER or LAVA to a path and hold no fluid: world::Dimension::holds takes kDanger from the fluids")

    # ---- the classes the port was read from
    for cls, digest in PORTED.items():
        now = _digest(version, cls)
        if now != digest:
            die(f"{cls} is not the class src/ai was ported from (its bytecode reads {now}, gen_mobs.PORTED has {digest}):\n"
                f"       read it again (mcgen.py pseudo {cls}), port what changed, then enter {now}")

    # ---- per state
    state_path = bytes(cols["path_type"][i] | cols["pathfindable"][i] << 5 for i in range(n))
    # The top of a state's collision shape, as nobody in particular meets it (WalkNodeEvaluator.getFloorLevel:
    # "shape.isEmpty() ? 0 : shape.max(Axis.Y)" of getCollisionShape(level, pos)). One whose shape is its block
    # entity's is asked of the dimension (kFloorAsk).
    moving = {i for i in range(n) if game["blocks"][block_names[cols["block"][i]]]["class"][0] in gen_physics.MOVING_SHAPE}
    tops = [0.0]
    floor = bytearray(n)
    for i in range(n):
        shape = cols["collision_shape"][i]
        boxes = states["shapes"][shape] if shape >= 0 else []
        top = max((b[4] for b in boxes), default=0.0)
        if i in moving:
            floor[i] = 0xFF
            continue
        if top not in tops:
            tops.append(top)
        floor[i] = tops.index(top)
    if len(tops) >= 0xFF:
        die("path::kFloor is a byte: more heights of collision shapes than it counts")

    # ---- what following a path asks of a state: the tags of its block
    walk = bytearray(n)
    for bit, tag in enumerate(WALK_TAGS):
        if f"minecraft:{tag}" not in block_tags:
            die(f"the block tag #{tag} is gone: MoveControl.tick / PathNavigation.trimPath asked it - read them again")
        members = set(block_tags[f"minecraft:{tag}"])
        for i in range(n):
            if cols["block"][i] in members:
                walk[i] |= 1 << bit

    # ---- maluses, by class and then by entity type
    calls = _malus_calls(version)
    for cls, methods in sorted(calls.items()):
        ctor = methods.get("<init>", [])
        if any(isinstance(c, str) for c in ctor):
            die(f"{cls}'s constructor sets a malus that is no constant: {ctor} - read it, then gen_mobs.MALUS")
        if dict(ctor) != MALUS.get(cls, {}):
            die(f"{cls}'s constructor sets other maluses than gen_mobs.MALUS has: {ctor}")
        if set(methods) - {"<init>"} != MALUS_ELSEWHERE.get(cls, set()):
            die(f"{cls} sets a malus in {sorted(set(methods) - {'<init>'})}: read them, then gen_mobs.MALUS_ELSEWHERE")
    gone = (set(MALUS) | set(MALUS_ELSEWHERE)) - set(calls)
    if gone:
        die(f"gen_mobs.MALUS / MALUS_ELSEWHERE name classes that set no malus any more: {sorted(gone)}")
    index = {name: i for i, (name, _) in enumerate(PATH_TYPES)}
    rows: list[tuple] = [tuple(malus for _, malus in PATH_TYPES)]
    row_of = [0] * len(entity_ids)
    notes = {0: ["PathType's own"]}
    for t in game["entities"]["types"]:
        if "Mob" not in t["class"]:
            continue
        row = list(rows[0])
        for cls in reversed(t["class"]):
            for name, malus in MALUS.get(cls, {}).items():
                row[index[name]] = malus
        row = tuple(row)
        if row not in rows:
            rows.append(row)
        row_of[entity_ids[t["name"].split(":", 1)[1]]] = rows.index(row)
        notes.setdefault(rows.index(row), []).append(t["name"].split(":", 1)[1])

    def const(name: str) -> str:
        return "k" + "".join(p.capitalize() for p in name.split("_"))

    o = [hdr, """
#include "entities.hpp"

// What a mob's pathfinder reads off a block state and off its own type (tools/mcgen/gen_mobs.py).
namespace proto::gen::path {

// ---- net.minecraft.world.level.pathfinder.PathType, by id
"""]
    for i, (name, _) in enumerate(PATH_TYPES):
        o.append(f"inline constexpr unsigned {const(name)} = {i};\n")
    o.append(f"inline constexpr unsigned kTypeCount = {len(PATH_TYPES)};\n"
             "// PathType.getMalus(): what a type costs a mob whose classes say nothing else. Below nought: it does not go there.\n"
             "inline constexpr float kDefaultMalus[kTypeCount] = {" + ", ".join(cfloat32(m) for _, m in PATH_TYPES) + "};\n"
             "inline constexpr const char* kTypeNames[kTypeCount] = {\n")
    for i in range(0, len(PATH_TYPES), 6):
        o.append("    " + ", ".join(f'"{name}"' for name, _ in PATH_TYPES[i:i + 6]) + ",\n")
    o.append("};\n// The types WalkNodeEvaluator.checkNeighbourBlocks looks for around a cell: a bit a type.\n"
             "inline constexpr unsigned kDanger = " + " | ".join(f"1u << {const(name)}" for name in DANGER) + ";\n")
    o.append("""
// ---- kState[state]: WalkNodeEvaluator.getPathTypeFromState in the low five bits, then BlockState.isPathfindable
// of LAND, WATER and AIR.
inline constexpr unsigned char kTypeMask = 0x1F;
inline constexpr unsigned char kByLand = 0x20, kByWater = 0x40, kByAir = 0x80;
inline constexpr unsigned char kState[] = {
#embed "state_path.bin"
};
// ---- kFloor[state]: how high the state's collision shape reaches in its cell, as nobody in particular meets it -
// kFloorTops of it; kFloorAsk: the shape is its block entity's (world::Dimension::moving_shape).
inline constexpr unsigned char kFloorAsk = 0xFF;
inline constexpr unsigned char kFloor[] = {
#embed "state_floor.bin"
};
""")
    o.append(f"inline constexpr double kFloorTops[{len(tops)}] = {{" + ", ".join(repr(t) for t in tops) + "};\n")
    o.append("// ---- kWalk[state]: the tags of its block that following a path asks about (MoveControl.tick: a door or a\n"
             "// fence is not jumped at; PathNavigation.trimPath: a node in a cauldron is the cell above it).\n"
             + "".join(f"inline constexpr unsigned char kWalk{tag.capitalize()} = {1 << bit};  // #{tag}\n" for bit, tag in enumerate(WALK_TAGS))
             + "inline constexpr unsigned char kWalk[] = {\n#embed \"state_walk.bin\"\n};\n")
    o.append("\n}  // namespace proto::gen::path\n\nnamespace proto::gen::mobs {\n\n"
             "// ---- Mob.getPathfindingMalus: what each path type costs an entity type - kMalus[kMalusRow[type]] - as the\n"
             "// constructors of its classes set it (Mob.setPathfindingMalus). A type that is no Mob has PathType's own.\n"
             f"inline constexpr float kMalus[{len(rows)}][path::kTypeCount] = {{\n")
    for i, row in enumerate(rows):
        o.append("    {" + ", ".join(cfloat32(m) for m in row) + "},  // " + ", ".join(notes[i])[:120] + "\n")
    o.append("};\ninline constexpr unsigned char kMalusRow[entity_type::kCount] = {\n")
    for i in range(0, len(row_of), 32):
        o.append("    " + ", ".join(str(r) for r in row_of[i:i + 32]) + ",\n")
    o.append("};\n")

    # ---- the mob types that think, and their goals as rows
    _check_goals(version)
    item_ids = {name: e["protocol_id"] for name, e in static_regs["minecraft:item"]["entries"].items()}
    sound_ids = {name: e["protocol_id"] for name, e in static_regs["minecraft:sound_event"]["entries"].items()}
    categories = {c["serialized"]: c for c in game["enums"]["net.minecraft.world.entity.MobCategory"]}
    kinds = list(GOALS)
    rows_by_class = {name: _mob_rows(version, name, entry) for name, entry in PORTED_MOBS.items()}
    class_names = list(PORTED_MOBS)
    if len(class_names) > 32:
        die("gen::mobs::Mob::classes is thirty-two bits")
    colors = [c["serialized"] for c in game["enums"]["net.minecraft.world.item.DyeColor"]]
    if len(colors) != 16 or [c["id"] for c in game["enums"]["net.minecraft.world.item.DyeColor"]] != list(range(16)):
        die("DyeColor is not sixteen colours by id: a sheep keeps its wool's in four bits")
    biome_names = data.entries("worldgen/biome")
    climate, climate_ids = _climates(data, biome_tags, len(biome_names))
    dye_mix = _dye_mix(data, colors)
    if "minecraft:edible_for_sheep" not in block_tags:
        die("the block tag #edible_for_sheep is gone: EatBlockGoal asked it - read it again")
    edible = sorted(block_tags["minecraft:edible_for_sheep"])
    unlockable = data.tags("entity_type").get("minecraft:cannot_be_age_locked")
    if not unlockable or any(not isinstance(v, str) or v.startswith("#") or v.split(":", 1)[1] not in entity_ids for v in unlockable):
        die(f"the entity type tag #cannot_be_age_locked is {unlockable}: gone, or with a tag or a type that is none in it")
    unlockable = sorted(entity_ids[v.split(":", 1)[1]] for v in unlockable)
    sound_sets: list[tuple] = []
    sets_of: dict[str, tuple] = {}      # a registry of sound variants -> (its first set, the classic one's id, a set for the young)
    items: list[int] = []
    foods: dict[str, tuple] = {}

    def item_list(what: str, who: str) -> tuple[int, int]:
        """An item ("carrot_on_a_stick") or an item tag ("#cow_food") as a run of gen::mobs::kItems."""
        if what not in foods:
            members = item_tags.get("minecraft:" + what[1:]) if what.startswith("#") else [item_ids.get("minecraft:" + what)]
            if not members or None in members:
                die(f"{who}: {what} is no item or item tag")
            foods[what] = (len(items), len(members))
            items.extend(members)
        return foods[what]

    rows_out: list[str] = []
    mobs_out: list[str] = []
    mob_of = [0xFF] * len(entity_ids)
    thinking = []
    for t in sorted(game["entities"]["types"], key=lambda t: entity_ids[t["name"].split(":", 1)[1]]):
        chain = t["class"]
        if "Mob" not in chain:
            continue
        own = chain[:chain.index("Mob")]
        if not own or any(c not in PORTED_MOBS for c in own):
            continue
        facts = dict(MOB_DEFAULTS)
        for cls in reversed(own):           # (the class nearest the type's own says last)
            facts.update({k: v for k, v in PORTED_MOBS[cls].items() if k in MOB_DEFAULTS})
        # Mob's constructor runs registerGoals once: the nearest class that declares it (none here calls super's).
        goals = next((rows_by_class[c] for c in own if "registerGoals" in PORTED_MOBS[c]["declares"]), [])
        in_part = any(w.startswith("left out") for c in own for w in PORTED_MOBS[c]["declares"].values()) or any(
            "left_out" in GOALS[cls] for _, _, cls, _, _ in goals)
        first = {"goal": len(rows_out)}
        count = {"goal": 0, "target": 0}
        for selector in ("goal", "target"):
            first[selector] = len(rows_out)
            for sel, prio, cls, _, params in goals:
                if sel != selector:
                    continue
                kind = GOALS.get(cls)
                if kind is None:
                    die(f"{cls} is a goal of {t['name']} and no kind of gen_mobs.GOALS")
                flag_bits = sum({"MOVE": 1, "LOOK": 2, "JUMP": 4, "TARGET": 8}[f] for f in kind["flags"].split())
                bits = (1 if kind.get("every_tick") else 0) | (2 if "left_out" in kind else 0)
                f = [0.0, 0.0, 0.0]
                speed = 0.0
                item_first = item_count = 0
                if cls in ("PanicGoal", "TemptGoal", "WaterAvoidingRandomStrollGoal", "BreedGoal", "FollowParentGoal"):
                    speed = params["speed"]
                if cls == "LookAtPlayerGoal":
                    f[0] = params["distance"]
                if cls == "TemptGoal":
                    item_first, item_count = item_list(params["items"], t["name"])
                rows_out.append(f"    {{kGoal{cls.removesuffix('Goal')}, {prio}, {flag_bits}, {bits}, {{{', '.join(cfloat32(v) for v in f)}}}, "
                                f"{float(speed)!r}, {item_first}, {item_count}, "
                                f"\"{cls}\"}},  // {t['name'].split(':', 1)[1]}\n")
                count[selector] += 1
            if count[selector] > 32:
                die(f"{t['name']} has more than 32 goals in a selector: a mind keeps a bit a row")
        ambient = facts["ambient"]
        if ambient is not None and f"minecraft:{ambient}" not in sound_ids:
            die(f"{t['name']}: no sound event {ambient}")
        category = categories[t["category"]]
        short = t["name"].split(":", 1)[1]
        # Its sounds, where a sound variant names them: the sets of the registry, and whether it has one of its own.
        sounds = sound_default = sound_count = 0
        young_sounds = False
        ambient_id = sound_ids["minecraft:" + ambient] if ambient else None
        if facts["sounds"]:
            if facts["sounds"] not in sets_of:
                rows, classic, young = _sound_sets(data, facts["sounds"], sound_ids)
                sets_of[facts["sounds"]] = (len(sound_sets), classic, young, len(rows) // (2 if young else 1))
                sound_sets.extend(rows)
            sounds, sound_default, young_sounds, sound_count = sets_of[facts["sounds"]]
            ambient_id = sound_sets[sounds + sound_default * (2 if young_sounds else 1)][0]
            if not facts["sound_variants"]:     # (the classic one's, whatever the registry holds)
                sounds, sound_default, sound_count = sounds + sound_default * (2 if young_sounds else 1), 0, 1
        food = item_list(facts["food"], t["name"]) if facts["food"] else (0, 0)
        if facts["offspring"] and facts["offspring"] not in entity_ids:
            die(f"{t['name']}: its offspring, {facts['offspring']}, is no entity type")
        if ("Animal" in own) != bool(facts["food"] and facts["offspring"] and facts["baby"]):
            die(f"{t['name']}: an Animal has a food, an offspring and BABY_DIMENSIONS - and nothing else has them")
        baby = facts["baby"] or (0.0, 0.0, 0.0)
        variants = {None: "kVariantsNone", "cow_variant": "kVariantsCow", "pig_variant": "kVariantsPig",
                    "chicken_variant": "kVariantsChicken"}[facts["variants"]]
        mob_of[entity_ids[short]] = len(mobs_out)
        thinking.append(short + (" (in part)" if in_part else ""))
        mobs_out.append(
            f"    {{{first['goal']}, {first['target']}, {count['goal']}, {count['target']}, kNavGround, {facts['max_head_x']}, "
            f"{facts['max_head_y']}, {facts['head_rot_speed']}, {facts['interval']}, "
            f"{ambient_id if ambient_id is not None else 'kNoSound'}, {cfloat32(facts['volume'])}, "
            f"kWalkValue{facts['walk_value'].capitalize()}, {'true' if facts['stays'] else 'false'}, "
            f"{'true' if t['allowed_in_peaceful'] else 'false'}, {category['despawnDistance']}, {category['noDespawnDistance']}, "
            f"{'true' if in_part else 'false'},\n     "
            + " | ".join(f"kClass{c}" for c in reversed(own)) + f", {food[0]}, {food[1]}, "
            f"{entity_ids[facts['offspring']] if facts['offspring'] else 'kNoOffspring'}, "
            f"{{{', '.join(cfloat32(v) for v in baby)}}}, {sounds}, {sound_count}, {sound_default}, "
            f"{'true' if young_sounds else 'false'}, {variants}}},  // {short}\n")
    o.append("""
// ---- a kind of goal: a class of net.minecraft.world.entity.ai.goal (server/goals_*.cpp has its functions).
""" + "".join(f"inline constexpr unsigned char kGoal{name.removesuffix('Goal')} = {i};" + (f"  // (a row that never runs: {GOALS[name]['left_out']})" if "left_out" in GOALS[name] else "") + "\n"
              for i, name in enumerate(kinds)) + f"inline constexpr unsigned kGoalKinds = {len(kinds)};\n" + """
// Goal.Flag, a bit each in its order (GoalRow::flags), and GoalRow::bits.
inline constexpr unsigned char kFlagMove = 1, kFlagLook = 2, kFlagJump = 4, kFlagTarget = 8;
inline constexpr unsigned char kRowEveryTick = 1;  // Goal.requiresUpdateEveryTick
inline constexpr unsigned char kRowLeftOut = 2;    // its kind is not ported: the row is there, and never runs
// A goal of a mob type: GoalSelector.addGoal(priority, new <name>(mob, ...)), with what its constructor was given, by
// kind. `speed`: the speed modifier - a double, as the classes have it (PanicGoal, TemptGoal,
// WaterAvoidingRandomStrollGoal, BreedGoal, FollowParentGoal). `f`: its floats - the distance it looks over
// (LookAtPlayerGoal). `items`: what a TemptGoal follows, kItems[items .. items + item_count).
struct GoalRow {
    unsigned char kind, priority, flags, bits;
    float f[3];
    double speed;
    unsigned short items, item_count;
    const char* name;  // the class's simple name: what an operator is told (goal_selectors)
};
inline constexpr unsigned short kItems[] = {""" + ", ".join(str(i) for i in items) + """};
inline constexpr GoalRow kRows[] = {
""" + "".join(rows_out) + """};

// ---- a mob type that thinks: its rows, and what the engine asks of its classes.
inline constexpr unsigned char kNavGround = 0;  // GroundPathNavigation
inline constexpr unsigned short kNoSound = 0xFFFF;
""" + "".join(f"inline constexpr unsigned char kWalkValue{name.capitalize()} = {i};\n" for i, name in enumerate(WALK_VALUES)) + """
// The mob classes that are ported (gen_mobs.PORTED_MOBS), a bit each: Mob::classes has those of a type's chain.
""" + "".join(f"inline constexpr unsigned kClass{name} = 1u << {i};\n" for i, name in enumerate(class_names)) + """
// What a mob sounds like, where a sound variant says (CowSoundVariant; PigSoundVariant.PigSoundSet): sound events,
// kNoSound for one the set has not.
struct SoundSet {
    unsigned short ambient, hurt, death, step, eat;
};
inline constexpr SoundSet kSoundSets[] = {
""" + "".join("    {" + ", ".join("kNoSound" if v is None else str(v) for v in row) + "},\n" for row in sound_sets) + """};
inline constexpr unsigned short kNoOffspring = 0xFFFF;
// BlockTags.EDIBLE_FOR_SHEEP: the blocks an EatBlockGoal eats where its mob stands in one (by block id).
inline constexpr unsigned short kEdibleForSheep[] = {""" + ", ".join(str(b) for b in edible) + """};
// EntityTypeTags.CANNOT_BE_AGE_LOCKED: the types a golden dandelion does nothing to (AgeableMob.canUseGoldenDandelion).
inline constexpr unsigned short kCannotBeAgeLocked[] = {""" + ", ".join(str(t) for t in unlockable) + """};
// Which registry a type's model variant is of (Cow.DATA_VARIANT_ID ...): the three hold a cold, a temperate and a
// warm one, under the same ids - what a biome gives an animal that spawns in it is kClimate, by worldgen/biome's id
// (VariantUtils.selectVariantToSpawn over their spawn_conditions; SheepColorSpawnRules asks the same two tags).
inline constexpr unsigned char kVariantsNone = 0, kVariantsCow = 1, kVariantsPig = 2, kVariantsChicken = 3;
inline constexpr unsigned char kTemperate = 0, kWarm = 1, kCold = 2;
inline constexpr unsigned char kVariantOf[3] = {""" + ", ".join(str(climate_ids[k]) for k in ("temperate", "warm", "cold")) + """};  // by climate
inline constexpr unsigned char kClimate[""" + str(len(climate)) + """] = {
""" + "".join("    " + ", ".join(str(c) for c in climate[i:i + 32]) + ",\n" for i in range(0, len(climate), 32)) + """};
// DyeColor.getMixedColor, of what the recipes say: the colour two dyes make in a crafting grid, by the two
// colours' ids; kNoMix where no recipe takes the two (then it is one of them, by a draw).
inline constexpr unsigned char kNoMix = 0xFF;
inline constexpr unsigned char kDyeMix[16][16] = {
""" + "".join("    {" + ", ".join("kNoMix" if c < 0 else str(c) for c in row) + "},\n" for row in dye_mix) + """};

struct Mob {
    unsigned short goals, targets;           // the first row of the goal selector, and of the target selector
    unsigned char goal_count, target_count;
    unsigned char nav;                       // kNav*: its PathNavigation
    unsigned char max_head_x, max_head_y, head_rot_speed;  // getMaxHeadXRot, getMaxHeadYRot, getHeadRotSpeed
    unsigned short ambient_interval;         // getAmbientSoundInterval
    unsigned short ambient_sound;            // getAmbientSound: a sound event, or kNoSound
    float sound_volume;                      // getSoundVolume
    unsigned char walk_value;                // kWalkValue*: PathfinderMob.getWalkTargetValue
    bool stays;                              // removeWhenFarAway answers false: it is never taken for being far from everybody
    bool peaceful;                           // EntityType.isAllowedInPeaceful
    int despawn_distance, no_despawn_distance;  // its MobCategory's
    bool in_part;                            // a goal or a method of its classes is left out (gen_mobs.PORTED_MOBS)
    unsigned classes;                        // kClass*: the ported classes of its chain
    unsigned short food, food_count;         // Animal.isFood: kItems[food .. food + food_count)
    unsigned short offspring;                // getBreedOffspring: the entity type of its young; kNoOffspring
    float baby[3];                           // its BABY_DIMENSIONS: width, height, eye height
    // Its sounds by sound variant: kSoundSets[sounds + variant * (young_sounds ? 2 : 1) + (young_sounds && it is a
    // baby)], of `sound_count` variants (0: its sounds are no variant's; 1: the classic one's, and no entity has its
    // own), `sound_default` the one it is made with.
    unsigned short sounds;
    unsigned char sound_count, sound_default;
    bool young_sounds;
    unsigned char variants;                  // kVariants*
};
inline constexpr Mob kMobs[] = {
""" + "".join(mobs_out) + """};
// kMobOf[entity type]: its row of kMobs; kNoMob: it has no mind (it falls and is pushed, and that is all).
inline constexpr unsigned char kNoMob = 0xFF;
inline constexpr unsigned char kMobOf[entity_type::kCount] = {
""" + "".join("    " + ", ".join(str(m) for m in mob_of[i:i + 32]) + ",\n" for i in range(0, len(mob_of), 32)) + """};
// (""" + ", ".join(thinking) + """)

}  // namespace proto::gen::mobs
""")
    return {"mobs.hpp": "".join(o), "state_path.bin": state_path, "state_floor.bin": bytes(floor), "state_walk.bin": bytes(walk)}

