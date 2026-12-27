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
import struct
import sys
import zipfile

import gen_brains
import gen_mining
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
    # ...of what walks and swims, and a frog's classes of it (walk_nodes.cpp, navigation.cpp, control.cpp)
    "net.minecraft.world.level.pathfinder.AmphibiousNodeEvaluator": "c62b58f5f10a",
    "net.minecraft.world.entity.ai.navigation.AmphibiousPathNavigation": "adfbfe308338",
    "net.minecraft.world.entity.ai.control.SmoothSwimmingMoveControl": "bfaee3ed986c",
    "net.minecraft.world.entity.animal.frog.Frog$FrogNodeEvaluator": "a622744a80ce",
    "net.minecraft.world.entity.animal.frog.Frog$FrogPathNavigation": "9f0343768508",
    "net.minecraft.world.entity.animal.frog.Frog$FrogLookControl": "fbf45ff0d5b8",
    # ...of what only swims (swim_nodes.cpp, navigation.cpp, control.cpp), a turtle's class of what does both, a fish's control
    "net.minecraft.world.level.pathfinder.SwimNodeEvaluator": "12e9ab7536cd",
    "net.minecraft.world.entity.ai.navigation.WaterBoundPathNavigation": "84fa9f28178d",
    "net.minecraft.world.entity.ai.control.SmoothSwimmingLookControl": "17a14c31c31d",
    "net.minecraft.world.entity.animal.turtle.Turtle$TurtlePathNavigation": "63f750b1a7ee",
    "net.minecraft.world.entity.animal.fish.AbstractFish$FishMoveControl": "7d13c128cd50",
    # ...of what flies (fly_nodes.cpp, navigation.cpp, control.cpp), and a bee's and a ghastling's navigation, which are that one
    # and a line or two
    "net.minecraft.world.level.pathfinder.FlyNodeEvaluator": "3fcda1893d20",
    "net.minecraft.world.entity.ai.navigation.FlyingPathNavigation": "9dbb7ed9cd8e",
    "net.minecraft.world.entity.ai.control.FlyingMoveControl": "338162d9c005",
    "net.minecraft.world.entity.animal.bee.Bee$1": "1904db346ef5",
    "net.minecraft.world.entity.animal.happyghast.HappyGhast$BabyFlyingPathNavigation": "738f81ae9c48",
    # ...and a strider's, to which lava is a place to stop at (navigation.cpp: nav_stable_destination, walker_of)
    "net.minecraft.world.entity.monster.Strider$StriderPathNavigation": "f93068ccc57f",
    # ...and a creaking's, each of which does nothing while it may not move (Game::creaking_frozen, server/mobs/mob_creaking.cpp),
    # and its search, which goes no further from its heart than thirty-two blocks (walk_nodes.cpp)
    "net.minecraft.world.entity.monster.creaking.Creaking$CreakingBodyRotationControl": "19cde1c24408",
    "net.minecraft.world.entity.monster.creaking.Creaking$CreakingJumpControl": "9217088d3adf",
    "net.minecraft.world.entity.monster.creaking.Creaking$CreakingLookControl": "7d68b37f880c",
    "net.minecraft.world.entity.monster.creaking.Creaking$CreakingMoveControl": "6c1bc9b58f02",
    "net.minecraft.world.entity.monster.creaking.Creaking$CreakingPathNavigation": "2705db1a8b0d",
    "net.minecraft.world.entity.monster.creaking.Creaking$HomeNodeEvaluator": "0c0819f32963",
}
# What MoveControl.tick and PathNavigation.trimPath ask of the block a mob stands in or a node lies in: a bit a tag -
# and Frog.FrogNodeEvaluator.getPathType of the block below a cell.
WALK_TAGS = ("doors", "fences", "cauldrons", "frog_prefer_jump_to")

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
    # water costs it nothing for the length of a search, where it is in it or burns (ported: Game::self_of gives
    # the search a row of its own, ai::Self::search_malus - the type's row stays what its constructor sets)
    "Sniffer": {"onPathfindingStart", "onPathfindingDone"},
    "Creaking": {"setTransient"},                                # one a heart made walks through what hurts (ported: HEART_BOUND)
    "FollowMobGoal": {"start", "stop"},                          # water is free while it follows, and its own again
    "FollowOwnerGoal": {"start", "stop"},
    "AmphibiousNodeEvaluator": {"prepare", "done"},              # water is free to what swims while it searches
}
# Creaking.setTransient: what a path type costs one that is bound to a heart, where that is not what its type's row has -
# gen::mobs::kHeartBoundMalus, the row Game::self_of gives such a one.
HEART_BOUND = {"DAMAGING": 8.0, "POWDER_SNOW": 8.0, "LAVA": 8.0, "FIRE": 0.0, "FIRE_IN_NEIGHBOR": 0.0}


# ---- a kind of goal (docs/conventions/mob-ai.md, "Goals are rows"): its class, the flags its constructor sets
# (Goal.setFlags), whether it asks for every tick (requiresUpdateEveryTick), and the methods of Goal it and its
# superclasses below Goal declare - with the digest of the bytecode server/mobs/goals_*.cpp was written from. The
# order is the id of a kind in C++ (gen::mobs::kGoal*); `left_out`: no kind of its own yet, and why.
GOAL = "net.minecraft.world.entity.ai.goal."
ENTITY_ = "net.minecraft.world.entity."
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
    # ---- whom it is after (goals_target.cpp). TargetGoal is the class of all of them: canContinueToUse, stop.
    "NearestAttackableTargetGoal": {"flags": "TARGET", "declares": {"canUse", "canContinueToUse", "start", "stop"},
                                    "digest": {"target.NearestAttackableTargetGoal": "038d5a069099", "target.TargetGoal": "49958e882dbb"}},
    "HurtByTargetGoal": {"flags": "TARGET", "declares": {"canUse", "canContinueToUse", "start", "stop"},
                         "digest": {"target.HurtByTargetGoal": "c367db0579e8", "target.TargetGoal": "49958e882dbb"}},
    "Spider$SpiderTargetGoal": {"flags": "TARGET", "declares": {"canUse", "canContinueToUse", "start", "stop"},
                                "digest": {ENTITY_ + "monster.spider.Spider$SpiderTargetGoal": "6b617b1c22bc",
                                           "target.NearestAttackableTargetGoal": "038d5a069099", "target.TargetGoal": "49958e882dbb"}},
    # ---- and how it fights (goals_attack.cpp)
    "MeleeAttackGoal": {"flags": "MOVE LOOK", "every_tick": True,
                        "declares": {"canUse", "canContinueToUse", "start", "stop", "requiresUpdateEveryTick", "tick"},
                        "digest": {"MeleeAttackGoal": "2172e3a53d63"}},
    "ZombieAttackGoal": {"flags": "MOVE LOOK", "every_tick": True,
                         "declares": {"canUse", "canContinueToUse", "start", "stop", "requiresUpdateEveryTick", "tick"},
                         "digest": {"ZombieAttackGoal": "76ff6dfd8c53", "MeleeAttackGoal": "2172e3a53d63"}},
    "Spider$SpiderAttackGoal": {"flags": "MOVE LOOK", "every_tick": True,
                                "declares": {"canUse", "canContinueToUse", "start", "stop", "requiresUpdateEveryTick", "tick"},
                                "digest": {ENTITY_ + "monster.spider.Spider$SpiderAttackGoal": "924f2dfa239f", "MeleeAttackGoal": "2172e3a53d63"}},
    # (An anonymous class: an operator is told of it by no name at all - Class.getSimpleName.)
    "AbstractSkeleton$1": {"id": "SkeletonMelee", "flags": "MOVE LOOK", "every_tick": True,
                           "declares": {"canUse", "canContinueToUse", "start", "stop", "requiresUpdateEveryTick", "tick"},
                           "digest": {ENTITY_ + "monster.skeleton.AbstractSkeleton$1": "79c7f25f1821", "MeleeAttackGoal": "2172e3a53d63"}},
    "SwellGoal": {"flags": "MOVE", "every_tick": True, "declares": {"canUse", "start", "stop", "requiresUpdateEveryTick", "tick"},
                  "digest": {"SwellGoal": "56e55393c8da"}},
    "AvoidEntityGoal": {"flags": "MOVE", "declares": {"canUse", "canContinueToUse", "start", "stop", "tick"},
                        "digest": {"AvoidEntityGoal": "39c6aadad431"}},
    "LeapAtTargetGoal": {"flags": "MOVE JUMP", "declares": {"canUse", "canContinueToUse", "start"},
                         "digest": {"LeapAtTargetGoal": "0735fd37374b"}},
    "RangedBowAttackGoal": {"flags": "MOVE LOOK", "every_tick": True,
                            "declares": {"canUse", "canContinueToUse", "start", "stop", "requiresUpdateEveryTick", "tick"},
                            "digest": {"RangedBowAttackGoal": "59b00a62faa3"}},
    "RestrictSunGoal": {"flags": "", "declares": {"canUse", "start", "stop"}, "digest": {"RestrictSunGoal": "c7020df3e910"}},
    "FleeSunGoal": {"flags": "MOVE", "declares": {"canUse", "canContinueToUse", "start"}, "digest": {"FleeSunGoal": "ea5fd539df7b"}},
    # ---- an enderman's (server/mobs/mob_enderman.cpp)
    "Enderman$EndermanFreezeWhenLookedAt": {"flags": "MOVE JUMP", "declares": {"canUse", "start", "tick"},
                                            "digest": {ENTITY_ + "monster.Enderman$EndermanFreezeWhenLookedAt": "bf463f51e92c"}},
    "Enderman$EndermanLeaveBlockGoal": {"flags": "", "declares": {"canUse", "tick"},
                                        "digest": {ENTITY_ + "monster.Enderman$EndermanLeaveBlockGoal": "5abf231d3bf8"}},
    "Enderman$EndermanTakeBlockGoal": {"flags": "", "declares": {"canUse", "tick"},
                                       "digest": {ENTITY_ + "monster.Enderman$EndermanTakeBlockGoal": "fe4a17cd180f"}},
    "Enderman$EndermanLookForPlayerGoal": {"flags": "TARGET", "declares": {"canUse", "canContinueToUse", "start", "stop", "tick"},
                                           "digest": {ENTITY_ + "monster.Enderman$EndermanLookForPlayerGoal": "6ad2cffe3adc",
                                                      "target.NearestAttackableTargetGoal": "038d5a069099",
                                                      "target.TargetGoal": "49958e882dbb"}},
    # (Its one argument, alertOthersOfSameType, is read off the constructor's text: kOptAlert, and the types of its class.)
    "ResetUniversalAngerTargetGoal": {"flags": "", "declares": {"canUse", "start"},
                                      "digest": {"target.ResetUniversalAngerTargetGoal": "a2c909b7ba3c"}},
    # ---- a shulker's (server/mobs/mob_shulker.cpp). Its ShulkerNearestAttackGoal is a NearestAttackableTargetGoal of a
    # player in a game that is not peaceful (its getTargetSearchArea is asked of no search for a player).
    "Shulker$ShulkerAttackGoal": {"flags": "MOVE LOOK", "every_tick": True,
                                  "declares": {"canUse", "start", "stop", "requiresUpdateEveryTick", "tick"},
                                  "digest": {ENTITY_ + "monster.Shulker$ShulkerAttackGoal": "bf16b8071730"}},
    "Shulker$ShulkerPeekGoal": {"flags": "", "declares": {"canUse", "canContinueToUse", "start", "stop", "tick"},
                                "digest": {ENTITY_ + "monster.Shulker$ShulkerPeekGoal": "45e90db7717b"}},
    "Shulker$ShulkerNearestAttackGoal": {"flags": "TARGET", "declares": {"canUse", "canContinueToUse", "start", "stop"},
                                         "digest": {ENTITY_ + "monster.Shulker$ShulkerNearestAttackGoal": "01789ef6c0c4",
                                                    "target.NearestAttackableTargetGoal": "038d5a069099",
                                                    "target.TargetGoal": "49958e882dbb"}},
    # (...and its defence of its team, of one that has any: whatever is an Enemy, out of a box that is flat along its face.)
    "Shulker$ShulkerDefenseAttackGoal": {"flags": "TARGET", "declares": {"canUse", "canContinueToUse", "start", "stop"},
                                         "digest": {ENTITY_ + "monster.Shulker$ShulkerDefenseAttackGoal": "0c517f6e4516",
                                                    "target.NearestAttackableTargetGoal": "038d5a069099",
                                                    "target.TargetGoal": "49958e882dbb"}},
    # ---- and one of a village (goals_village.cpp)
    "MoveThroughVillageGoal": {"flags": "MOVE", "declares": {"canUse", "canContinueToUse", "start", "stop"},
                               "digest": {"MoveThroughVillageGoal": "74c25943001a"},
                               "fields": {"speed": "speed", "distance": "n", "at_night": "f0"}},
    # (...and this one, whose id stands here, does: goals_blocks.cpp.)
    "Zombie$ZombieAttackTurtleEggGoal": {"flags": "MOVE JUMP", "every_tick": True,
                                         "declares": {"canUse", "canContinueToUse", "start", "stop", "requiresUpdateEveryTick", "tick"},
                                         "digest": {ENTITY_ + "monster.zombie.Zombie$ZombieAttackTurtleEggGoal": "fcdfbddc7147",
                                                    "RemoveBlockGoal": "35e0422d4252", "MoveToBlockGoal": "82c14b21f458"}},
    # ---- what an endermite and a silverfish do beside the others' (goals_idle.cpp; server/mobs/mob_mites.cpp)
    "ClimbOnTopOfPowderSnowGoal": {"flags": "JUMP", "every_tick": True, "declares": {"canUse", "requiresUpdateEveryTick", "tick"},
                                   "digest": {"ClimbOnTopOfPowderSnowGoal": "aa28882b876a"}},
    # (A silverfish's own: server/mobs/mob_mites.cpp.)
    "Silverfish$SilverfishWakeUpFriendsGoal": {"flags": "", "declares": {"canUse", "tick"},
                                               "digest": {ENTITY_ + "monster.Silverfish$SilverfishWakeUpFriendsGoal": "00e80a4eacf8"}},
    "Silverfish$SilverfishMergeWithStoneGoal": {"flags": "MOVE", "declares": {"canUse", "canContinueToUse", "start", "stop"},
                                                "digest": {ENTITY_ + "monster.Silverfish$SilverfishMergeWithStoneGoal": "dec2cb64d0b8",
                                                           "RandomStrollGoal": "b004d4c2b2a8"}},
    # ---- a blaze's (server/mobs/mob_blaze.cpp), and the way back to its home, where it has one (goals_idle.cpp)
    "Blaze$BlazeAttackGoal": {"flags": "MOVE LOOK", "every_tick": True,
                              "declares": {"canUse", "start", "stop", "requiresUpdateEveryTick", "tick"},
                              "digest": {ENTITY_ + "monster.Blaze$BlazeAttackGoal": "04403e0722b7"}},
    "MoveTowardsRestrictionGoal": {"flags": "MOVE", "declares": {"canUse", "canContinueToUse", "start"},
                                   "digest": {"MoveTowardsRestrictionGoal": "9c5122e67cea"}},
    # ---- a snow golem's (goals_attack.cpp; what it throws, server/mobs/mob_snow_golem.cpp)
    "RangedAttackGoal": {"flags": "MOVE LOOK", "every_tick": True,
                         "declares": {"canUse", "canContinueToUse", "stop", "requiresUpdateEveryTick", "tick"},
                         "digest": {"RangedAttackGoal": "4a2272b100af"}},
    # ---- a stroll anywhere, water or not (goals_idle.cpp): WaterAvoidingRandomStrollGoal's functions, with
    # DefaultRandomPos.getPos(mob, 10, 7) for its getPosition
    "RandomStrollGoal": {"flags": "MOVE", "declares": {"canUse", "canContinueToUse", "start", "stop"},
                         "digest": {"RandomStrollGoal": "b004d4c2b2a8"}},
    # ---- a polar bear's (server/mobs/mob_polar_bear.cpp): a MeleeAttackGoal that stands up before its blow, a
    # HurtByTargetGoal of which a cub calls the grown ones and is after nobody, and a NearestAttackableTargetGoal of a
    # player that only a grown one with a cub about it runs
    "PolarBear$PolarBearMeleeAttackGoal": {"flags": "MOVE LOOK", "every_tick": True,
                                           "declares": {"canUse", "canContinueToUse", "start", "stop", "requiresUpdateEveryTick", "tick"},
                                           "digest": {ENTITY_ + "animal.polarbear.PolarBear$PolarBearMeleeAttackGoal": "e5b98b95def9",
                                                      "MeleeAttackGoal": "2172e3a53d63"}},
    "PolarBear$PolarBearHurtByTargetGoal": {"flags": "TARGET", "declares": {"canUse", "canContinueToUse", "start", "stop"},
                                            "digest": {ENTITY_ + "animal.polarbear.PolarBear$PolarBearHurtByTargetGoal": "645b4dbfe782",
                                                       "target.HurtByTargetGoal": "c367db0579e8",
                                                       "target.TargetGoal": "49958e882dbb"}},
    "PolarBear$PolarBearAttackPlayersGoal": {"flags": "TARGET", "declares": {"canUse", "canContinueToUse", "start", "stop"},
                                             "digest": {ENTITY_ + "animal.polarbear.PolarBear$PolarBearAttackPlayersGoal": "849f6b8a554b",
                                                        "target.NearestAttackableTargetGoal": "038d5a069099",
                                                        "target.TargetGoal": "49958e882dbb"}},
    # ---- an iron golem's. MoveTowardsTargetGoal (goals_attack.cpp): it walks to a place towards whom it is after. The
    # two strolls of a golem are RandomStrollGoals with a getPosition of their own (goals_idle.cpp): back towards a village
    # that is near, and about in one, towards a villager that wants a golem or something of it that is held
    # (docs/conventions/villages.md). OfferFlowerGoal (mob_iron_golem.cpp): by day, now and
    # then, it holds a poppy out to a villager or a copper golem beside it.
    "MoveTowardsTargetGoal": {"flags": "MOVE", "declares": {"canUse", "canContinueToUse", "start", "stop"},
                              "digest": {"MoveTowardsTargetGoal": "0759ee8b70bf"}},
    "MoveBackToVillageGoal": {"flags": "MOVE", "declares": {"canUse", "canContinueToUse", "start", "stop"},
                              "digest": {"MoveBackToVillageGoal": "19061e81407a", "RandomStrollGoal": "b004d4c2b2a8"}},
    "GolemRandomStrollInVillageGoal": {"flags": "MOVE", "declares": {"canUse", "canContinueToUse", "start", "stop"},
                                       "digest": {"GolemRandomStrollInVillageGoal": "88fd3fddf177",
                                                  "RandomStrollGoal": "b004d4c2b2a8"}},
    "OfferFlowerGoal": {"flags": "MOVE LOOK", "declares": {"canUse", "canContinueToUse", "start", "stop", "tick"},
                        "digest": {"OfferFlowerGoal": "2260af1fe14e"}},
    # DefendVillageTargetGoal (mob_iron_golem.cpp): a player of whom a villager about it thinks a hundred worse than nothing -
    # by what that one has made of the blows it took, and has heard of others (Villagers::reputation).
    "DefendVillageTargetGoal": {"flags": "TARGET", "declares": {"canUse", "canContinueToUse", "start", "stop"},
                                "digest": {"target.DefendVillageTargetGoal": "f6c2e00b778d", "target.TargetGoal": "49958e882dbb"}},
    # ---- a zombie at a door (goals_doors.cpp; DoorInteractGoal is the class of it). A row that comes and goes: `late`.
    "BreakDoorGoal": {"flags": "", "every_tick": True,
                      "declares": {"canUse", "canContinueToUse", "start", "stop", "requiresUpdateEveryTick", "tick"},
                      "digest": {"BreakDoorGoal": "ad2f701c90a3", "DoorInteractGoal": "0ad2b0cf3957"}},
    # ---- a vindicator's (server/mobs/mob_vindicator.cpp): a NearestAttackableTargetGoal of whatever lives, of one that is
    # called Johnny.
    "Vindicator$VindicatorJohnnyAttackGoal": {"flags": "TARGET", "declares": {"canUse", "canContinueToUse", "start", "stop"},
                                              "digest": {ENTITY_ + "monster.illager.Vindicator$VindicatorJohnnyAttackGoal": "c94994274e8f",
                                                         "target.NearestAttackableTargetGoal": "038d5a069099",
                                                         "target.TargetGoal": "49958e882dbb"}},
    # ---- what patrols and what raids (server/mobs/goals_raid.cpp; docs/conventions/raids.md): the way to where a patrol goes; the
    # banner of a wave whose leader is dead; the way to the village of its raid, and from bed to bed in it; a raid that was won.
    "PatrollingMonster$LongDistancePatrolGoal": {"flags": "MOVE", "declares": {"canUse", "start", "stop", "tick"},
                                                 "digest": {ENTITY_ + "monster.PatrollingMonster$LongDistancePatrolGoal": "4169327acc69"}},
    "Raider$ObtainRaidLeaderBannerGoal": {"flags": "MOVE", "declares": {"canUse", "canContinueToUse", "start", "stop", "tick"},
                                          "digest": {ENTITY_ + "raid.Raider$ObtainRaidLeaderBannerGoal": "4e997a5ac2f9"}},
    "PathfindToRaidGoal": {"flags": "MOVE", "declares": {"canUse", "canContinueToUse", "tick"},
                           "digest": {"PathfindToRaidGoal": "720b18cc0693"}},
    "Raider$RaiderMoveThroughVillageGoal": {"flags": "MOVE", "declares": {"canUse", "canContinueToUse", "start", "stop", "tick"},
                                            "digest": {ENTITY_ + "raid.Raider$RaiderMoveThroughVillageGoal": "67a96649938f"}},
    "Raider$RaiderCelebration": {"flags": "MOVE", "declares": {"canUse", "start", "stop", "tick"},
                                 "digest": {ENTITY_ + "raid.Raider$RaiderCelebration": "9ca002bf0004"}},
    # ...a vindicator at a door, broken or opened (goals_doors.cpp), and one that is not of a raid: it stands and shouts first.
    "Vindicator$VindicatorBreakDoorGoal": {"flags": "MOVE", "every_tick": True,
                                           "declares": {"canUse", "canContinueToUse", "start", "stop", "requiresUpdateEveryTick", "tick"},
                                           "digest": {ENTITY_ + "monster.illager.Vindicator$VindicatorBreakDoorGoal": "0d366cb536fe",
                                                      "BreakDoorGoal": "ad2f701c90a3", "DoorInteractGoal": "0ad2b0cf3957"}},
    "AbstractIllager$RaiderOpenDoorGoal": {"flags": "", "every_tick": True,
                                           "declares": {"canUse", "canContinueToUse", "start", "stop", "requiresUpdateEveryTick", "tick"},
                                           "digest": {ENTITY_ + "monster.illager.AbstractIllager$RaiderOpenDoorGoal": "a5d7816ad11b",
                                                      "OpenDoorGoal": "d1d371b57088", "DoorInteractGoal": "0ad2b0cf3957"}},
    "Raider$HoldGroundAttackGoal": {"flags": "MOVE LOOK", "every_tick": True,
                                    "declares": {"canUse", "start", "stop", "requiresUpdateEveryTick", "tick"},
                                    "digest": {ENTITY_ + "raid.Raider$HoldGroundAttackGoal": "0cf38df262bd"}},
    # ---- a strider's (server/mobs/mob_strider.cpp; MoveToBlockGoal's own part: goals_blocks.cpp)
    "Strider$StriderGoToLavaGoal": {"flags": "MOVE JUMP", "every_tick": True,
                                    "declares": {"canUse", "canContinueToUse", "start", "requiresUpdateEveryTick", "tick"},
                                    "digest": {ENTITY_ + "monster.Strider$StriderGoToLavaGoal": "35450040378a",
                                               "MoveToBlockGoal": "82c14b21f458"}},
    # ---- what is a horse (server/mobs/mob_horse.cpp). MountPanicGoal is a PanicGoal of one that no mob steers
    # ("!isMobControlled() && super.shouldPanic()"). RunAroundLikeCrazyGoal: one that is not tame runs with whoever sits on it,
    # and throws them or takes to them. RandomStandGoal: now and then it rears.
    "AbstractHorse$MountPanicGoal": {"flags": "MOVE", "declares": {"canUse", "start", "stop", "canContinueToUse"},
                                     "digest": {ENTITY_ + "animal.equine.AbstractHorse$MountPanicGoal": "7c0d22f23433", "PanicGoal": "8038361f7b17"}},
    "RunAroundLikeCrazyGoal": {"flags": "MOVE", "declares": {"canUse", "canContinueToUse", "start", "tick"},
                               "digest": {"RunAroundLikeCrazyGoal": "6082d70bd55e"}},
    "RandomStandGoal": {"flags": "", "every_tick": True, "declares": {"canUse", "canContinueToUse", "start", "requiresUpdateEveryTick"},
                        "digest": {"RandomStandGoal": "ef020968ef34"}},
    # ...a skeleton horse's, of one that is a trap (`late`: setTrap adds it and takes it away): somebody comes near, and it is four
    # horsemen
    "SkeletonTrapGoal": {"flags": "", "declares": {"canUse", "tick"}, "digest": {ENTITY_ + "animal.equine.SkeletonTrapGoal": "a8b2213f5ca6"}},
    # ...and a llama's (server/mobs/mob_llama.cpp): behind the one before it, where the first of them is led; a HurtByTargetGoal
    # that is over once it has spat; a NearestAttackableTargetGoal of a wolf, over a quarter of the way it sees.
    "LlamaFollowCaravanGoal": {"flags": "MOVE", "declares": {"canUse", "canContinueToUse", "stop", "tick"},
                               "digest": {"LlamaFollowCaravanGoal": "84031da9241c"}},
    "Llama$LlamaHurtByTargetGoal": {"flags": "TARGET", "declares": {"canUse", "canContinueToUse", "start", "stop"},
                                    "digest": {ENTITY_ + "animal.equine.Llama$LlamaHurtByTargetGoal": "2669f3b80417",
                                               "target.HurtByTargetGoal": "c367db0579e8", "target.TargetGoal": "49958e882dbb"}},
    "Llama$LlamaAttackWolfGoal": {"flags": "TARGET", "declares": {"canUse", "canContinueToUse", "start", "stop"},
                                  "digest": {ENTITY_ + "animal.equine.Llama$LlamaAttackWolfGoal": "ad0ab70d3865",
                                             "target.NearestAttackableTargetGoal": "038d5a069099",
                                             "target.TargetGoal": "49958e882dbb"}},
    # ---- of what swims (server/mobs/goals_water.cpp): a RandomStrollGoal to where it can swim; the way back into water of what
    # lies by it; the way up of what has little air left, which nothing interrupts (`kept`: isInterruptable says no)
    "RandomSwimmingGoal": {"flags": "MOVE", "declares": {"canUse", "canContinueToUse", "start", "stop"},
                           "digest": {"RandomSwimmingGoal": "4b02ba0c17e8", "RandomStrollGoal": "b004d4c2b2a8"}},
    "TryFindLiquidGoal": {"flags": "", "declares": {"canUse", "start"}, "digest": {"TryFindLiquidGoal": "cd3af495f9b2"}},
    "BreathAirGoal": {"flags": "MOVE LOOK", "kept": True, "declares": {"canUse", "canContinueToUse", "isInterruptable", "start", "tick"},
                      "digest": {"BreathAirGoal": "1797761fda70"}},
    # ---- what is tame (server/mobs/goals_tame.cpp; docs/conventions/taming.md): it sits where it was told to; it follows whose it
    # is, or is there at once; whoever hurt that one, or was hurt by them, is its target; what is wild hunts; and one that panics
    # does not lose whose it is
    "SitWhenOrderedToGoal": {"flags": "MOVE JUMP", "declares": {"canUse", "canContinueToUse", "start", "stop"},
                             "digest": {"SitWhenOrderedToGoal": "a8e70e697050"}},
    "FollowOwnerGoal": {"flags": "MOVE LOOK", "declares": {"canUse", "canContinueToUse", "start", "stop", "tick"},
                        "digest": {"FollowOwnerGoal": "e48859609cf9"}},
    "OwnerHurtByTargetGoal": {"flags": "TARGET", "declares": {"canUse", "canContinueToUse", "start", "stop"},
                              "digest": {"target.OwnerHurtByTargetGoal": "0d29dbd07ac9", "target.TargetGoal": "49958e882dbb"}},
    "OwnerHurtTargetGoal": {"flags": "TARGET", "declares": {"canUse", "canContinueToUse", "start", "stop"},
                            "digest": {"target.OwnerHurtTargetGoal": "71856f7f6227", "target.TargetGoal": "49958e882dbb"}},
    "NonTameRandomTargetGoal": {"flags": "TARGET", "declares": {"canUse", "canContinueToUse", "start", "stop"},
                                "digest": {"target.NonTameRandomTargetGoal": "58fc0b92a146",
                                           "target.NearestAttackableTargetGoal": "038d5a069099",
                                           "target.TargetGoal": "49958e882dbb"}},
    "TamableAnimal$TamableAnimalPanicGoal": {"flags": "MOVE", "declares": {"canUse", "canContinueToUse", "start", "stop", "tick"},
                                             "digest": {ENTITY_ + "TamableAnimal$TamableAnimalPanicGoal": "de81f1f50eb3",
                                                        "PanicGoal": "8038361f7b17"}},
    # ---- of what flies (server/mobs/flying.cpp): RandomStrollGoal's functions, with a getPosition of its own
    "WaterAvoidingRandomFlyingGoal": {"flags": "MOVE", "declares": {"canUse", "canContinueToUse", "start", "stop"},
                                      "digest": {"WaterAvoidingRandomFlyingGoal": "f1a9240d9ca8", "WaterAvoidingRandomStrollGoal": "06ecfd94d729",
                                                 "RandomStrollGoal": "b004d4c2b2a8"}},
    # ---- a witch's (server/mobs/goals_raid.cpp), which heals the raiders of its raid and lets the players be while it may: the fields
    # of the two objects are Raider's here (RaiderOwn), for its class's aiStep counts and sets them.
    "NearestHealableRaiderTargetGoal": {"flags": "TARGET", "declares": {"canUse", "canContinueToUse", "start", "stop"},
                                        "digest": {"target.NearestHealableRaiderTargetGoal": "f0db2c022275",
                                                   "target.NearestAttackableTargetGoal": "038d5a069099",
                                                   "target.TargetGoal": "49958e882dbb"}},
    "NearestAttackableWitchTargetGoal": {"flags": "TARGET", "declares": {"canUse", "canContinueToUse", "start", "stop"},
                                         "digest": {"target.NearestAttackableWitchTargetGoal": "5adc38e759f9",
                                                    "target.NearestAttackableTargetGoal": "038d5a069099",
                                                    "target.TargetGoal": "49958e882dbb"}},
}
# (A kind that is a row and never runs - an operator is still told of it, goal_selectors - is entered with
# `left_out` and why in the place of its digest.)


# The goals that end in RangedAttackMob.performRangedAttack, and the classes whose own Game::perform_ranged_attack
# calls (server/mobs/mobs.cpp): a mob with one of the goals has one of the classes, or the generator stops.
RANGED_GOALS = {"RangedAttackGoal", "RangedBowAttackGoal", "RangedCrossbowAttackGoal"}
RANGED_ATTACKERS = {"AbstractSkeleton", "SnowGolem", "Llama"}


def goal_id(cls: str) -> str:
    """The name of a kind in C++ (gen::mobs::kGoal<id>): its class's, less what it is an inner class of."""
    return GOALS[cls].get("id") or cls.rsplit("$", 1)[-1].removesuffix("Goal")


def goal_told(cls: str) -> str:
    """Class.getSimpleName: what an operator is told a goal is - of an anonymous class, nothing. (`told`: of a kind that is a class
    of the jar with a question of its mob's before it, which is no name of the jar's.)"""
    name = GOALS[cls].get("told") or cls.rsplit("$", 1)[-1]
    return "" if name.isdigit() else name
# What reads a place to go to (src/ai/random_pos.cpp), the conditions a target is held to and how a selector
# picks (src/ai/selector.hpp, server/mobs/mobs.cpp): held to their bytecode like PORTED.
PORTED_MIND = {
    # ...and what an animal is made of where it spawns and is bred (server/mobs/mob_animals.cpp)
    "net.minecraft.world.entity.animal.sheep.SheepColorSpawnRules": "ea5f2163e11c",
    "net.minecraft.world.entity.variant.VariantUtils": "34787242b5c0",
    "net.minecraft.world.entity.variant.PriorityProvider": "b28dc73ad141",
    # ...a lead, and the knot it makes on a fence (phys/leash.hpp, server/entities/leashes.cpp)
    "net.minecraft.world.entity.Leashable": "c0b6a6dcd41a",
    "net.minecraft.world.entity.Leashable$LeashData": "4c4ebd00829a",
    "net.minecraft.world.entity.Leashable$Wrench": "7ce2018506c6",
    "net.minecraft.world.entity.decoration.LeashFenceKnotEntity": "635067f57b8b",
    "net.minecraft.world.entity.decoration.BlockAttachedEntity": "31942df149cd",
    "net.minecraft.world.item.LeadItem": "e8e2222002a0",
    "net.minecraft.world.entity.ConversionType": "77717155b737",
    "net.minecraft.world.entity.ConversionType$1": "101788253ad3",
    GOAL + "GoalSelector": "9a1e7e9e20c4",
    GOAL + "WrappedGoal": "0d5a1ef0479b",
    GOAL + "Goal": "7d80d19b70bf",
    "net.minecraft.world.entity.ai.util.RandomPos": "062daaa470ea",
    "net.minecraft.world.entity.ai.util.DefaultRandomPos": "d7072ec8e36e",
    "net.minecraft.world.entity.ai.util.LandRandomPos": "07614ce8638d",
    "net.minecraft.world.entity.ai.util.GoalUtils": "b61e0a230ca4",
    "net.minecraft.world.entity.ai.util.AirRandomPos": "6ae37d211095",
    "net.minecraft.world.entity.ai.util.AirAndWaterRandomPos": "9ea6d25f877f",
    "net.minecraft.world.entity.ai.util.HoverRandomPos": "9cdc57487207",
    "net.minecraft.world.entity.ai.targeting.TargetingConditions": "ecafc80a7a88",
    "net.minecraft.world.entity.ai.sensing.Sensing": "18ac0b1d465c",
    # ...and the anger of what is neutral - an enderman (server/mobs/mob_enderman.cpp)
    "net.minecraft.world.entity.NeutralMob": "4834fc8614ee",
    # ...and whose a mob is (server/mobs/tame.cpp)
    "net.minecraft.world.entity.OwnableEntity": "58b052566b06",
    "net.minecraft.world.entity.EntityReference": "4e1c44c0b162",
    # ...and how a hoglin and a zoglin hit (server/mobs/mob_hoglins.cpp)
    "net.minecraft.world.entity.monster.hoglin.HoglinBase": "5988db80d3f6",
}

# ---- the mob classes that are ported: a type thinks when every class of its chain below Mob is entered here.
#   goals     the rows registerGoals adds, in its order: (selector, priority, class, the constructor's arguments
#             behind `this` as the bytecode has them, what the port makes of them). The generator reads the
#             class's registerGoals and stops where the two differ. A lambda is entered by its body; a goal
#             the class keeps in a field ("this.eatBlockGoal = new EatBlockGoal(this)") is read where it is added.
#             Of any of them `flags`: what the class sets on it behind its constructor ("goal.setFlags(..)"), in the place of its
#             kind's. Of a target of LivingEntity `kinds`: the classes its selector asks for first ("target instanceof Player ||
#             target instanceof Squid"), which are the row's types then; what else it asks is its `selector`'s word.
#   declares  every method the class declares, with a word for what was done about it:
#               "ported"        written here, where the comment says
#               "engine"        answered by a table of the type, or by what every mob's tick does
#               "elsewhere"     not a mind's: the game has it already, or it is another area's (what is saved, shown, bred)
#               "left out: ..." not done, and why - a type with one of these thinks "in part"
#               "client"        nothing a server does
#   and of a class that says them (each held to the method it is read from):
#     ambient     its ambient sound (getAmbientSound: a field of SoundEvents); `ambient_class`: the class whose method
#                 names it, where that is not the mob's own (a hoglin's: HoglinAi.getSoundForActivity)
#     sounds      the registry of sound variants its sounds are of (getSoundSet), `sound_variants` True where an
#                 entity has one of its own (DATA_SOUND_VARIANT_ID) and False where it is the classic one's
#     own_sounds  the sounds of such a set that SoundSet has no place for (a wolf's growl): its family's emit has a table of them
#     interval    getAmbientSoundInterval          stays    removeWhenFarAway answers false
#     walk_value  getWalkTargetValue: "animal" (grass below), "mooshroom" (mycelium below), "silverfish" (a host below),
#                 "hoglin" (crimson nylium below, and less than nothing near what repels it: Goals::walk_value),
#                 "strider" (lava there; and to one that is in lava nothing else will do: Goals::walk_value)
#     volume      getSoundVolume
#     food        Animal.isFood: an item tag       offspring  getBreedOffspring: the entity type it makes ("nothing": null)
#     food_lines  the lines isFood begins with, of a class whose food goes by what it asks first: its own code has the rest
#     offspring_lines  the lines getBreedOffspring begins with, of a class that asks its partner first what the two make
#     branches    {method: {a line that branches: (the method it asks, what that answers)}}: a method that is read past its first
#                 label, and the question that every class whose goals it adds answers so
#     baby        its BABY_DIMENSIONS: (width, height, eye height), ("scale", its type's times that, eye height) - or
#                 ("half",) of a class that has none: LivingEntity.getAgeScale, half of all three
#                 or ("scaled", its type's times that, eyes and all) of a class whose own are no more than that
#                 or ("same",) of one whose size goes by something else than its age: its hook has it
#     sitting     its *_SITTING_DIMENSIONS, where a class has any (a camel): as they read - its own code has the numbers
#     variants    the registry its model's variant is of (DATA_VARIANT_ID), drawn where it spawns by the biome
#     fall        getMaxFallDistance, where a class has its own: "creeper" (all its health but one point)
#     nav         createNavigation, by NAVIGATIONS: "wall_climber", "amphibious", "water_bound" ... - else the ground's
#     smooth_swim the five numbers a SmoothSwimmingMoveControl is made with, of a class that makes one - or whose own control,
#                 `move_control`, is a class of it (an axolotl's: "super(axolotl, 85, 10, 0.1f, 0.5f, 0)")
#     smooth_look how far from its body a SmoothSwimmingLookControl lets the head be, likewise (`look_control`)
#     move_control  the class of the move control its constructor makes, where that is another and **never goes back to waiting**
#                 (MoveControl.tick's "operation = WAIT"): whether it wants anything is asked of its path then
#                 (ai::move_control_idle) - what swims. A fish's is ai::fish_move_control, any other ticks in its class's hook
#     look_control  the class of the look control, where it is one of SmoothSwimmingLookControl
#     bow         (getHardAttackInterval, getAttackInterval): the least ticks between a skeleton's shots, on hard and else
#     arrow       what its getArrow does to an arrow behind ProjectileUtil.getMobArrow: ("slowness", 600) - an effect of
#                 so many ticks (Arrow.addEffect) - or ("fire", 100.0) - alight for so many seconds (igniteForSeconds)
#     stroll_interval  "randomStrollGoal.setInterval(400)", in the constructor of a class: the interval of the RandomStrollGoal that
#                 the class above it made
#     late        the goals a class keeps in fields and adds or takes away while it lives (AbstractSkeleton's bow
#                 and melee goals: reassessWeaponGoal) - rows like any other, behind the type's others, and a bit of
#                 the mind says which are there. Held to the constructor that makes them.
ENTITY = "net.minecraft.world.entity."
# DataComponentGetter.get: asked by whoever makes a stack of a mob (copyFrom: Bucketable, server/items/mob_buckets.cpp), by a
# predicate that a loot table has of one (server/items/loot.cpp: `components`), and by ConversionType, of its name and its data
# alone (Game::convert_mob).
TO_STACK = "elsewhere"
# AbstractSkeleton.registerGoals - which a class below it that calls "super.registerGoals()" adds behind its own.
SKELETON_GOALS = [
    ("goal", 2, "RestrictSunGoal", "", {}),
    ("goal", 3, "FleeSunGoal", "1", {"speed": 1.0}),
    ("goal", 3, "AvoidEntityGoal", "Wolf.class, 6.0f, 1, 1.2d", {"avoid": "Wolf", "distance": 6.0, "walk": 1.0, "sprint": 1.2}),
    ("goal", 5, "WaterAvoidingRandomStrollGoal", "1", {"speed": 1.0}),
    ("goal", 6, "LookAtPlayerGoal", "Player.class, 8.0f", {"distance": 8.0}),
    ("goal", 6, "RandomLookAroundGoal", "", {}),
    ("target", 1, "HurtByTargetGoal", "new Class[0]", {"alert": False}),
    ("target", 2, "NearestAttackableTargetGoal", "Player.class, 1", {"target": "Player", "must_see": True}),
    ("target", 3, "NearestAttackableTargetGoal", "IronGolem.class, 1", {"target": "IronGolem", "must_see": True}),
    ("target", 3, "NearestAttackableTargetGoal", "Turtle.class, 10, 1, 0, Turtle.BABY_ON_LAND_SELECTOR",
     {"target": "Turtle", "must_see": True, "selector": "Turtle.BABY_ON_LAND_SELECTOR"}),
]
# PatrollingMonster.registerGoals, and Raider's behind it: each class below begins with "super.registerGoals()".
PATROL_GOALS = [("goal", 4, "PatrollingMonster$LongDistancePatrolGoal", "0.7d, 0.595d", {"speed": 0.7, "leader_speed": 0.595})]
RAIDER_GOALS = PATROL_GOALS + [
    ("goal", 1, "Raider$ObtainRaidLeaderBannerGoal", "this", {}),
    ("goal", 3, "PathfindToRaidGoal", "", {}),
    ("goal", 4, "Raider$RaiderMoveThroughVillageGoal", "1.0499999523162842d, 1", {"speed": 1.0499999523162842, "distance": 1}),
    ("goal", 5, "Raider$RaiderCelebration", "this", {}),
]
# Llama.registerGoals; TraderLlama's begins with it.
LLAMA_GOALS = [
    ("goal", 0, "FloatGoal", "", {}),
    ("goal", 1, "RunAroundLikeCrazyGoal", "1.2d", {"speed": 1.2}),
    ("goal", 2, "LlamaFollowCaravanGoal", "2.0999999046325684d", {"speed": 2.0999999046325684}),
    ("goal", 3, "RangedAttackGoal", "1.25d, 40, 20.0f", {"speed": 1.25, "interval": 40, "radius": 20.0}),
    ("goal", 3, "PanicGoal", "1.2d", {"speed": 1.2}),
    ("goal", 4, "BreedGoal", "1", {"speed": 1.0}),
    ("goal", 5, "TemptGoal", "1.25d, &Llama.lambda$registerGoals$0, 0", {"speed": 1.25, "items": "#llama_tempt_items"}),
    ("goal", 6, "FollowParentGoal", "1", {"speed": 1.0}),
    ("goal", 7, "WaterAvoidingRandomStrollGoal", "0.7d", {"speed": 0.7}),
    ("goal", 8, "LookAtPlayerGoal", "Player.class, 6.0f", {"distance": 6.0}),
    ("goal", 9, "RandomLookAroundGoal", "", {}),
    ("target", 1, "Llama$LlamaHurtByTargetGoal", "", {"alert": False}),
    # (super(llama, Wolf.class, 16, false, true, "!((Wolf) target).isTame()"))
    ("target", 2, "Llama$LlamaAttackWolfGoal", "",
     {"target": "Wolf", "interval": 16, "must_see": False, "must_reach": True, "selector": "wild wolf"}),      # (mobs/wolf.py has the word)
]
PORTED_MOBS = {
    "PathfinderMob": {
        "class": ENTITY + "PathfinderMob",
        "declares": {
            "getWalkTargetValue": "engine", "checkSpawnRules": "elsewhere", "isPathFinding": "engine", "isPanicking": "ported",
            "shouldStayCloseToLeashHolder": "elsewhere", "closeRangeLeashBehaviour": "elsewhere",
            "whenLeashedTo": "elsewhere", "followLeashSpeed": "elsewhere",
        },
    },
    "AgeableMob": {     # server/mobs/ageable.cpp
        "class": ENTITY + "AgeableMob",
        "declares": {
            # (finalizeSpawn: a baby is drawn only into a group that spawns together - Game::finalize_animal's end.)
            "finalizeSpawn": "ported", "getBreedOffspring": "engine", "mobInteract": "ported",
            "canUseGoldenDandelion": "ported", "setAgeLockedData": "ported", "setAgeLocked": "ported",
            "defineSynchedData": "elsewhere", "canBreed": "engine", "getAge": "ported", "ageUp": "ported",
            "setAge": "ported", "addAdditionalSaveData": "elsewhere", "canBeABaby": "elsewhere", "readAdditionalSaveData": "elsewhere",
            "onSyncedDataUpdated": "elsewhere", "aiStep": "ported", "canAgeUp": "ported", "makeAgeLockedParticle": "ported",
            "ageBoundaryReached": "ported", "getBabyStartAge": "engine",
            "isBaby": "ported", "setBaby": "ported", "getSpeedUpSecondsWhenFeeding": "ported", "getForcedAge": "ported",
            "getForcedAgeTimer": "ported", "isAgeLocked": "ported",
        },
    },
    # ---- what lives in the water: a fish and a squid, and what does and has young. (What they are is all of it said by tables: the
    # air they have out of it - gen_damage.GILLS, Game::gasp -, no current that carries them - gen_physics.NOT_PUSHED_BY_FLUID -,
    # where they spawn - gen_spawning -, what they are worth, and that no lead holds them.)
    "WaterAnimal": {
        "class": ENTITY + "animal.fish.WaterAnimal",
        "interval": 120,
        "declares": {
            "checkSpawnObstruction": "elsewhere", "getAmbientSoundInterval": "engine", "getBaseExperienceReward": "elsewhere",
            "handleAirSupply": "elsewhere", "baseTick": "elsewhere", "isPushedByFluid": "elsewhere", "canBeLeashed": "elsewhere",
            "checkSurfaceWaterAnimalSpawnRules": "elsewhere",
        },
    },
    "AgeableWaterCreature": {
        "class": ENTITY + "animal.AgeableWaterCreature",
        "interval": 120,
        "declares": {
            "checkSpawnObstruction": "elsewhere", "getAmbientSoundInterval": "engine", "getBaseExperienceReward": "elsewhere",
            "handleAirSupply": "elsewhere", "baseTick": "elsewhere", "isPushedByFluid": "elsewhere", "canBeLeashed": "elsewhere",
            "checkSurfaceAgeableWaterCreatureSpawnRules": "elsewhere",
        },
    },
    "Animal": {         # server/mobs/mob_animals.cpp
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
            "handleEntityEvent": "client", "getDismountLocationForPassenger": "elsewhere",     # (gen_riding: exit)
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
            "getHurtSound": "engine", "getDeathSound": "engine", "playStepSound": "engine",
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
            "getDefaultDimensions": "engine", "get": TO_STACK, "applyImplicitComponents": "ported",
            "applyImplicitComponent": "ported",
        },
    },
    "MushroomCow": {
        "class": ENTITY + "animal.cow.MushroomCow",
        "walk_value": "mooshroom", "offspring": "mooshroom", "baby": (0.45, 0.7, 0.69),
        "declares": {
            "getWalkTargetValue": "ported", "checkMushroomSpawnRules": "elsewhere", "thunderHit": "ported",
            "defineSynchedData": "ported", "mobInteract": "ported", "shear": "ported", "readyForShearing": "ported",
            "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported", "getEffectsFromItemStack": "ported",
            "setVariant": "ported", "getVariant": "ported", "get": TO_STACK, "applyImplicitComponents": "ported",
            "applyImplicitComponent": "ported", "getDefaultDimensions": "engine", "getBreedOffspring": "ported",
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
            "registerGoals": "ported", "createAttributes": "engine", "getControllingPassenger": "elsewhere",    # (gen_riding.DRIVER)
            "onSyncedDataUpdated": "client", "defineSynchedData": "ported",
            "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported",
            "getAmbientSound": "engine", "getHurtSound": "engine", "getDeathSound": "engine",
            "playEatingSound": "ported", "playStepSound": "engine",
            "mobInteract": "ported", "canUseSlot": "ported",    # (and tickRidden, boost: server/mobs/mounts.cpp)
            "canDispenserEquipIntoSlot": "ported", "getEquipSound": "ported",
            # (getRiddenInput, getRiddenSpeed: what moves it is its rider's client - canSimulateMovement is false on a server.)
            "thunderHit": "ported", "tickRidden": "ported", "getRiddenInput": "client",
            "getRiddenSpeed": "client", "boost": "ported", "getDefaultDimensions": "engine",
            "getBreedOffspring": "ported", "isFood": "engine",
            "getLeashOffset": "client", "setVariant": "ported", "getVariant": "ported",
            "getSoundVariant": "ported", "setSoundVariant": "ported",
            "getSoundSet": "engine", "get": TO_STACK,
            "applyImplicitComponents": "ported", "applyImplicitComponent": "ported",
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
            "playStepSound": "engine", "getColor": "ported", "setColor": "ported", "get": TO_STACK,
            "applyImplicitComponents": "ported", "applyImplicitComponent": "ported", "isSheared": "ported", "setSheared": "ported",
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
            # (isFlapping, onFlap: phys::fly, by the row's kFlapsByWay.)
            "aiStep": "ported", "isFlapping": "elsewhere", "onFlap": "elsewhere",
            "getAmbientSound": "engine", "getHurtSound": "engine",
            "getDeathSound": "engine", "playStepSound": "engine", "getBreedOffspring": "ported",
            "finalizeSpawn": "ported", "isFood": "engine",
            "getBaseExperienceReward": "ported", "defineSynchedData": "ported", "readAdditionalSaveData": "ported",
            "addAdditionalSaveData": "ported", "setVariant": "ported", "getVariant": "ported", "get": TO_STACK,
            "applyImplicitComponents": "ported", "applyImplicitComponent": "ported",
            "removeWhenFarAway": "ported", "positionRider": "ported", "isChickenJockey": "ported",
            "setChickenJockey": "ported",
        },
    },
    # ---- monsters (server/mobs/mob_monsters.cpp; their goals: goals_target.cpp, goals_attack.cpp)
    # What a golem is before it is one (a shulker is one): it says nothing by itself, every six seconds at the most,
    # and is not taken for being far away.
    "AbstractGolem": {
        "class": ENTITY + "animal.golem.AbstractGolem",
        "ambient": None, "interval": 120, "stays": True,
        "declares": {"getAmbientSound": "engine", "getHurtSound": "elsewhere", "getDeathSound": "elsewhere",
                     "getAmbientSoundInterval": "engine", "removeWhenFarAway": "engine"},
    },
    # A shulker (server/mobs/mob_shulker.cpp): it is where it is put, on a face of a block, and never moves; it opens to
    # look and to shoot, and is elsewhere when it cannot stay or is badly hurt.
    "Shulker": {
        "class": ENTITY + "monster.Shulker",
        "ambient": "entity.shulker.ambient", "max_head_x": 180, "max_head_y": 180,
        "goals": [
            ("goal", 1, "LookAtPlayerGoal", "Player.class, 8.0f, 0.02f, 1", {"distance": 8.0, "probability": 0.02, "horizontal": True}),
            ("goal", 4, "Shulker$ShulkerAttackGoal", "", {}),
            ("goal", 7, "Shulker$ShulkerPeekGoal", "", {}),
            ("goal", 8, "RandomLookAroundGoal", "", {}),
            ("target", 1, "HurtByTargetGoal", "this.getClass() .setAlertOthers()", {"alert": True, "ignores_own": True}),
            ("target", 2, "Shulker$ShulkerNearestAttackGoal", "this", {"target": "Player", "must_see": True}),
            # ("LivingEntity.class", of whom "e instanceof Enemy" are taken: all of those are Mobs)
            ("target", 3, "Shulker$ShulkerDefenseAttackGoal", "", {"target": "Mob", "must_see": True, "of": "Enemy"}),
        ],
        "declares": {
            "registerGoals": "ported", "getMovementEmission": "elsewhere", "getSoundSource": "elsewhere",
            "getAmbientSound": "engine", "playAmbientSound": "ported", "getDeathSound": "elsewhere", "getHurtSound": "ported",
            "defineSynchedData": "ported", "createAttributes": "engine", "createBodyControl": "ported",
            "readAdditionalSaveData": "ported", "addAdditionalSaveData": "ported", "tick": "ported",
            "findNewAttachment": "ported", "makeBoundingBox": "ported", "getPhysicalPeek": "ported",
            "getDefaultDimensions": "ported", "updatePeekAmount": "ported", "onPeekAmountChange": "ported",
            "getProgressAabb": "ported", "getProgressDeltaAabb": "ported",
            "startRiding": "ported", "stopRiding": "ported",
            "finalizeSpawn": "ported", "move": "ported", "getDeltaMovement": "engine", "setDeltaMovement": "engine",
            "setPos": "ported", "findAttachableSurface": "ported", "canStayAt": "ported", "isPositionBlocked": "ported",
            "teleportSomewhere": "ported", "createInterpolationHandler": "client", "hurtServer": "ported",
            "isClosed": "ported", "hitByShulkerBullet": "ported",
            "canBeCollidedWith": "ported",
            "getAttachFace": "ported", "setAttachFace": "ported", "onSyncedDataUpdated": "client",
            "getRawPeekAmount": "ported", "setRawPeekAmount": "ported", "getClientPeekAmount": "client",
            "recreateFromPacket": "client", "getMaxHeadXRot": "engine", "getMaxHeadYRot": "engine", "push": "engine",
            "getRenderPosition": "client", "sanitizeScale": "engine", "setVariant": "ported", "getVariant": "ported",
            "getColor": "ported", "get": TO_STACK,
            "applyImplicitComponents": "ported", "applyImplicitComponent": "ported",
        },
    },
    # A snow golem (server/mobs/mob_snow_golem.cpp): it throws snowballs at what is an Enemy, leaves snow where it
    # walks, melts where it is too warm and in water, and shears take its pumpkin off. (Its aiStep asks
    # the game rule mob_griefing before it lays snow.)
    "SnowGolem": {
        "class": ENTITY + "animal.golem.SnowGolem",
        "ambient": "entity.snow_golem.ambient", "water_sensitive": True,
        "goals": [
            ("goal", 1, "RangedAttackGoal", "1.25d, 20, 10.0f", {"speed": 1.25, "interval": 20, "radius": 10.0}),
            ("goal", 2, "WaterAvoidingRandomStrollGoal", "1, 1.0000001E-5f", {"speed": 1.0, "probability": 1.0000001e-05}),
            ("goal", 3, "LookAtPlayerGoal", "Player.class, 6.0f", {"distance": 6.0}),
            ("goal", 4, "RandomLookAroundGoal", "", {}),
            # ("target -> target instanceof Enemy": `of`, the interface the class of whom it is after implements)
            ("target", 1, "NearestAttackableTargetGoal", "Mob.class, 10, 1, 0, &SnowGolem.lambda$registerGoals$0",
             {"target": "Mob", "must_see": True, "of": "Enemy"}),
        ],
        "lambdas": {
            "lambda$registerGoals$0": "return target instanceof Enemy;",
            "lambda$performRangedAttack$0": "projectile.shoot(xd, (yd + yo) - projectile.getY(), zd, 1.6f, "
                                            "this.rangedAttackUncertainty(serverLevel));",
            "lambda$shear$0": "this.spawnAtLocation(l, drop, this.getEyeHeight());",
        },
        "declares": {
            "registerGoals": "ported", "createAttributes": "engine", "defineSynchedData": "ported",
            "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported", "isSensitiveToWater": "engine",
            "aiStep": "ported", "performRangedAttack": "ported", "rangedAttackUncertainty": "ported", "mobInteract": "ported",
            "shear": "ported",  # (by a dispenser: Game::shear_somebody, server/mobs/shearing.cpp)
            "readyForShearing": "ported", "hasPumpkin": "ported", "setPumpkin": "ported", "getAmbientSound": "engine",
            "getHurtSound": "elsewhere", "getDeathSound": "elsewhere", "getLeashOffset": "client",
        },
    },
    # An iron golem (server/mobs/mob_iron_golem.cpp): neutral (NeutralMob, as an enderman is), after what is an Enemy and
    # no creeper - and a player it is angry at -, it hits hard and throws what it hits up, cracks as it is hurt, mends with
    # iron, does not drown, and one a player built lets players be. It goes back to its village and strolls
    # about in it (docs/conventions/villages.md), and is after whom a villager about it thinks badly of.
    "IronGolem": {
        "class": ENTITY + "animal.golem.IronGolem",
        "goals": [
            ("goal", 1, "MeleeAttackGoal", "1, 1", {"speed": 1.0, "follow_unseen": True}),
            ("goal", 2, "MoveTowardsTargetGoal", "0.9d, 32.0f", {"speed": 0.9, "within": 32.0}),
            ("goal", 2, "MoveBackToVillageGoal", "0.6d, 0", {"speed": 0.6, "check_no_action": False}),
            ("goal", 4, "GolemRandomStrollInVillageGoal", "0.6d", {"speed": 0.6}),
            ("goal", 5, "OfferFlowerGoal", "", {"tag": "candidate_for_iron_golem_gift"}),
            ("goal", 7, "LookAtPlayerGoal", "Player.class, 6.0f", {"distance": 6.0}),
            ("goal", 8, "RandomLookAroundGoal", "", {}),
            ("target", 1, "DefendVillageTargetGoal", "", {}),
            ("target", 2, "HurtByTargetGoal", "new Class[0]", {"alert": False}),
            ("target", 3, "NearestAttackableTargetGoal", "Player.class, 10, 1, 0, &NeutralMob.isAngryAt[this]",
             {"target": "Player", "interval": 10, "must_see": True, "selector": "NeutralMob.isAngryAt"}),
            # ("target -> target instanceof Enemy && !(target instanceof Creeper)": `of` and `not`)
            ("target", 3, "NearestAttackableTargetGoal", "Mob.class, 5, 0, 0, &IronGolem.lambda$registerGoals$0",
             {"target": "Mob", "interval": 5, "must_see": False, "of": "Enemy", "not": "Creeper"}),
            ("target", 4, "ResetUniversalAngerTargetGoal", "0", {}),
        ],
        "lambdas": {"lambda$registerGoals$0": ["if (!(target instanceof Enemy)) goto L18;", "if (target instanceof Creeper) goto L18;",
                                               "goto L19;  // carrying 1"]},
        "declares": {
            "registerGoals": "ported", "defineSynchedData": "ported", "createAttributes": "engine",
            "decreaseAirSupply": "ported",  # (gen_damage: kKeepsAir - Game::breathe)
            "doPush": "ported", "aiStep": "ported",
            # (Entity.baseTick asks it with no client test, and an iron golem's draws random.nextInt(5) each tick it moves, for a
            # particle that a server's level does not make: of its own random, whose sequence is no vanilla's here.)
            "canSpawnSprintParticle": "client",
            "canAttack": "ported", "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported",
            "startPersistentAngerTimer": "ported", "setPersistentAngerEndTime": "ported", "getPersistentAngerEndTime": "ported",
            "setPersistentAngerTarget": "ported", "getPersistentAngerTarget": "ported", "getAttackDamage": "ported",
            "doHurtTarget": "ported", "hurtServer": "ported", "getCrackiness": "ported", "handleEntityEvent": "client",
            # (attackAnimationTick and offerFlowerTick: aiStep counts them, and nobody on a server reads them)
            "getAttackAnimationTick": "client", "offerFlower": "ported", "getHurtSound": "elsewhere",
            "getDeathSound": "elsewhere", "mobInteract": "ported", "playStepSound": "engine",
            "getOfferFlowerTick": "client", "isPlayerCreated": "ported", "setPlayerCreated": "ported",
            "die": "engine",  # ("super.die(source)" and nothing more)
            "checkSpawnObstruction": "elsewhere",  # (gen_spawning: OBSTRUCTION_KINDS)
            "getLeashOffset": "client",
        },
    },
    "Monster": {
        "class": ENTITY + "monster.Monster",
        "walk_value": "monster",
        "declares": {
            "getSoundSource": "elsewhere", "aiStep": "ported", "updateNoActionTime": "ported",
            "getSwimSound": "engine", "getSwimSplashSound": "elsewhere", "getHurtSound": "elsewhere",
            "getDeathSound": "elsewhere", "getFallSounds": "elsewhere", "getWalkTargetValue": "ported",
            "isDarkEnoughToSpawn": "elsewhere", "checkMonsterSpawnRules": "elsewhere", "checkAnyLightMonsterSpawnRules": "elsewhere",
            "checkSurfaceMonstersSpawnRules": "elsewhere", "createMonsterAttributes": "engine", "shouldDropExperience": "elsewhere",
            "shouldDropLoot": "elsewhere", "isPreventingPlayerRest": "elsewhere", "getProjectile": "ported",
        },
    },
    "Zombie": {
        "class": ENTITY + "monster.zombie.Zombie",
        "ambient": "entity.zombie.ambient", "baby": (0.49, 0.98, 0.775),
        "goals": [
            ("goal", 4, "Zombie$ZombieAttackTurtleEggGoal", "this, 1, 3", {"speed": 1.0, "levels": 3}),
            ("goal", 8, "LookAtPlayerGoal", "Player.class, 8.0f", {"distance": 8.0}),
            ("goal", 8, "RandomLookAroundGoal", "", {}),
            # (addBehaviourGoals)
            ("goal", 2, "SpearUseGoal", "1, 1, 10.0f, 2", {"charging": 1.0, "repositioning": 1.0, "approach": 10.0, "in_range": 2.0}),
            ("goal", 3, "ZombieAttackGoal", "1, 0", {"speed": 1.0, "follow_unseen": False}),
            ("goal", 6, "MoveThroughVillageGoal", "1, 1, 4, &Zombie.canBreakDoors[this]", {"speed": 1.0, "at_night": True, "distance": 4}),
            ("goal", 7, "WaterAvoidingRandomStrollGoal", "1", {"speed": 1.0}),
            ("target", 1, "HurtByTargetGoal", "new Class[0] .setAlertOthers(ZombifiedPiglin)", {"alert": True, "but": ["ZombifiedPiglin"]}),
            ("target", 2, "NearestAttackableTargetGoal", "Player.class, 1", {"target": "Player", "must_see": True}),
            ("target", 3, "NearestAttackableTargetGoal", "AbstractVillager.class, 0", {"target": "AbstractVillager", "must_see": False}),
            ("target", 3, "NearestAttackableTargetGoal", "IronGolem.class, 1", {"target": "IronGolem", "must_see": True}),
            ("target", 5, "NearestAttackableTargetGoal", "Turtle.class, 10, 1, 0, Turtle.BABY_ON_LAND_SELECTOR",
             {"target": "Turtle", "must_see": True, "selector": "Turtle.BABY_ON_LAND_SELECTOR"}),
        ],
        # setCanBreakDoors: "goalSelector.addGoal(1, breakDoorGoal)" of one that may, and "removeGoal(breakDoorGoal)".
        "late": [("goal", 1, "BreakDoorGoal", "DOOR_BREAKING_PREDICATE", {"difficulties": ("HARD",)}, "breakDoorGoal")],
        "lambdas": {"lambda$static$0": ["if (d != Difficulty.HARD) goto L11;", "goto L12;  // carrying 1"]},
        "declares": {
            "registerGoals": "ported", "addBehaviourGoals": "ported", "createAttributes": "engine", "defineSynchedData": "ported",
            # (isUnderWaterConverting, setInWaterTime, setConversionTime: no class of the server calls them; the
            # tracker's state they read and write is ported.)
            "isUnderWaterConverting": "ported", "canBreakDoors": "ported", "setCanBreakDoors": "ported", "isBaby": "ported",
            "getBaseExperienceReward": "ported", "setBaby": "ported", "onSyncedDataUpdated": "ported", "convertsInWater": "ported",
            "tick": "ported", "convertVillagerToZombieVillager": "ported", "isSunSensitive": "engine",
            "hurtServer": "ported",
            "doHurtTarget": "ported", "getAmbientSound": "engine", "getHurtSound": "elsewhere", "getDeathSound": "elsewhere",
            "getStepSound": "engine", "getConversionSound": "ported", "convertsToWhenDrowning": "ported",
            "playStepSound": "engine", "getType": "elsewhere", "canSpawnInLiquids": "elsewhere",
            "populateDefaultEquipmentSlots": "ported", "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported",
            "killedEntity": "ported", "getDefaultDimensions": "engine",
            "canHoldItem": "ported", "wantsToPickUp": "ported",
            "finalizeSpawn": "ported",
            "onOffspringSpawnedFromEgg": "ported", "setInWaterTime": "ported", "setConversionTime": "ported",
            "getSpawnAsBabyOdds": "ported", "handleAttributes": "ported", "randomizeReinforcementsChance": "ported",
        },
    },
    # A zombie of the desert: the sun does not burn it (it is not in #burn_in_daylight - isSunSensitive, which says
    # so too, is asked by nobody), its empty hand makes hungry, and under water it becomes a zombie.
    "Husk": {
        "class": ENTITY + "monster.zombie.Husk",
        "ambient": "entity.husk.ambient", "baby": (0.49, 0.98, 0.825),
        "declares": {
            "isSunSensitive": "engine", "getAmbientSound": "engine", "getHurtSound": "elsewhere", "getDeathSound": "elsewhere",
            "getStepSound": "engine", "doHurtTarget": "ported", "convertsInWater": "ported",
            "getConversionSound": "ported", "convertsToWhenDrowning": "ported", "getDefaultDimensions": "engine",
            "finalizeSpawn": "ported",
        },
    },
    "Creeper": {
        "class": ENTITY + "monster.Creeper",
        "fall": "creeper",
        "goals": [
            ("goal", 1, "FloatGoal", "", {}),
            ("goal", 2, "SwellGoal", "", {}),
            ("goal", 3, "AvoidEntityGoal", "Ocelot.class, 6.0f, 1, 1.2d", {"avoid": "Ocelot", "distance": 6.0, "walk": 1.0, "sprint": 1.2}),
            ("goal", 3, "AvoidEntityGoal", "Cat.class, 6.0f, 1, 1.2d", {"avoid": "Cat", "distance": 6.0, "walk": 1.0, "sprint": 1.2}),
            ("goal", 4, "MeleeAttackGoal", "1, 0", {"speed": 1.0, "follow_unseen": False}),
            ("goal", 5, "WaterAvoidingRandomStrollGoal", "0.8d", {"speed": 0.8}),
            ("goal", 6, "LookAtPlayerGoal", "Player.class, 8.0f", {"distance": 8.0}),
            ("goal", 6, "RandomLookAroundGoal", "", {}),
            ("target", 1, "NearestAttackableTargetGoal", "Player.class, 1", {"target": "Player", "must_see": True}),
            ("target", 2, "HurtByTargetGoal", "new Class[0]", {"alert": False}),
        ],
        "declares": {
            "registerGoals": "ported", "createAttributes": "engine", "getMaxFallDistance": "engine", "causeFallDamage": "ported",
            "defineSynchedData": "ported", "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported", "tick": "ported",
            "setTarget": "ported", "getHurtSound": "elsewhere", "getDeathSound": "elsewhere",
            "killedEntity": "ported", "doHurtTarget": "ported", "isPowered": "ported",
            "getSwelling": "client", "getSwellDir": "ported", "setSwellDir": "ported", "thunderHit": "ported",
            "mobInteract": "ported", "explodeCreeper": "ported",
            "spawnLingeringCloud": "ported", "isIgnited": "ported", "ignite": "ported",
        },
    },
    # server/mobs/mob_enderman.cpp - with NeutralMob's anger, which is an interface's and so no class of the chain: its
    # default methods are held to their digest (PORTED_MIND).
    "Enderman": {
        "class": ENTITY + "monster.Enderman",
        "ambient": "entity.enderman.ambient", "walk_value": "none", "water_sensitive": True,
        "ambient_lines": ["if (!this.isCreepy()) goto L13;", "goto L16;  // carrying SoundEvents.ENDERMAN_SCREAM"],
        "goals": [
            ("goal", 0, "FloatGoal", "", {}),
            ("goal", 1, "Enderman$EndermanFreezeWhenLookedAt", "", {}),
            ("goal", 2, "MeleeAttackGoal", "1, 0", {"speed": 1.0, "follow_unseen": False}),
            ("goal", 7, "WaterAvoidingRandomStrollGoal", "1, 0", {"speed": 1.0, "probability": 0.0}),
            ("goal", 8, "LookAtPlayerGoal", "Player.class, 8.0f", {"distance": 8.0}),
            ("goal", 8, "RandomLookAroundGoal", "", {}),
            ("goal", 10, "Enderman$EndermanLeaveBlockGoal", "", {}),
            ("goal", 11, "Enderman$EndermanTakeBlockGoal", "", {}),
            ("target", 1, "Enderman$EndermanLookForPlayerGoal", "&NeutralMob.isAngryAt[this]",
             {"target": "Player", "must_see": False}),
            ("target", 2, "HurtByTargetGoal", "new Class[0]", {"alert": False}),
            ("target", 3, "NearestAttackableTargetGoal", "Endermite.class, 1, 0", {"target": "Endermite", "must_see": True}),
            ("target", 4, "ResetUniversalAngerTargetGoal", "0", {}),
        ],
        "declares": {
            "registerGoals": "ported", "getWalkTargetValue": "engine", "createAttributes": "engine", "setTarget": "ported",
            "defineSynchedData": "ported", "startPersistentAngerTimer": "ported", "setPersistentAngerEndTime": "ported",
            "getPersistentAngerEndTime": "ported", "setPersistentAngerTarget": "ported", "getPersistentAngerTarget": "ported",
            "playStareSound": "client", "onSyncedDataUpdated": "client", "addAdditionalSaveData": "ported",
            "readAdditionalSaveData": "ported", "isBeingStaredBy": "ported", "aiStep": "ported", "isSensitiveToWater": "engine",
            "customServerAiStep": "ported", "teleport": "ported", "teleportTowards": "ported", "canRandomlyTeleportTo": "ported",
            "repeatedlyTryToTeleport": "ported", "getAmbientSound": "ported", "getHurtSound": "elsewhere",
            "getDeathSound": "elsewhere", "dropCustomDeathLoot": "ported", "setCarriedBlock": "ported",
            "getCarriedBlock": "ported", "hurtServer": "ported",
            "hurtWithCleanWater": "ported",
            "projectileReceivesSideEffectsOnHit": "elsewhere", "isCreepy": "ported", "hasBeenStaredAt": "ported",
            "setBeingStaredAt": "ported", "requiresCustomPersistence": "ported",
        },
    },
    "Spider": {
        "class": ENTITY + "monster.spider.Spider",
        "ambient": "entity.spider.ambient", "nav": "wall_climber",
        "goals": [
            ("goal", 1, "FloatGoal", "", {}),
            ("goal", 2, "AvoidEntityGoal", "Armadillo.class, 6.0f, 1, 1.2d, &Spider.lambda$registerGoals$0",
             {"avoid": "Armadillo", "distance": 6.0, "walk": 1.0, "sprint": 1.2, "selector": "not scared"}),
            ("goal", 3, "LeapAtTargetGoal", "0.4f", {"yd": 0.4}),
            ("goal", 4, "Spider$SpiderAttackGoal", "", {"speed": 1.0, "follow_unseen": True}),
            ("goal", 5, "WaterAvoidingRandomStrollGoal", "0.8d", {"speed": 0.8}),
            ("goal", 6, "LookAtPlayerGoal", "Player.class, 8.0f", {"distance": 8.0}),
            ("goal", 6, "RandomLookAroundGoal", "", {}),
            ("target", 1, "HurtByTargetGoal", "new Class[0]", {"alert": False}),
            ("target", 2, "Spider$SpiderTargetGoal", "Player.class", {"target": "Player", "must_see": True}),
            ("target", 3, "Spider$SpiderTargetGoal", "IronGolem.class", {"target": "IronGolem", "must_see": True}),
        ],
        "lambdas": {"lambda$registerGoals$0": ["if (entity.isScared()) goto L14;", "goto L15;  // carrying 1"]},
        "declares": {
            "registerGoals": "ported", "createNavigation": "engine", "defineSynchedData": "ported", "tick": "ported",
            "createAttributes": "engine", "getAmbientSound": "engine", "getHurtSound": "elsewhere", "getDeathSound": "elsewhere",
            "playStepSound": "engine", "onClimbable": "ported", "makeStuckInBlock": "ported", "canBeAffected": "elsewhere",
            "isClimbing": "ported", "setClimbing": "ported",
            "finalizeSpawn": "ported",
            "getVehicleAttachmentPoint": "ported",
        },
    },
    # A spider of the mines: smaller, its hit poisons, and it is made as nothing at all (its finalizeSpawn says
    # "return groupData" - no spider's jockey or effect, and nothing of Mob's: no bonus of its sight, no hand).
    "CaveSpider": {
        "class": ENTITY + "monster.spider.CaveSpider",
        "declares": {
            "createCaveSpider": "engine", "doHurtTarget": "ported", "finalizeSpawn": "ported",
            "getVehicleAttachmentPoint": "ported",
        },
    },
    "AbstractSkeleton": {
        "class": ENTITY + "monster.skeleton.AbstractSkeleton",
        "bow": (20, 40),
        "goals": SKELETON_GOALS,
        # reassessWeaponGoal: "goalSelector.addGoal(4, bowGoal)" with a bow in a hand, else "addGoal(4, meleeGoal)".
        "late": [
            ("goal", 4, "RangedBowAttackGoal", "1, 20, 15.0f", {"speed": 1.0, "interval": 20, "radius": 15.0}, "bowGoal"),
            ("goal", 4, "AbstractSkeleton$1", "this, 1.2d, 0", {"speed": 1.2, "follow_unseen": False}, "meleeGoal"),
        ],
        "declares": {
            "registerGoals": "ported", "createAttributes": "engine", "playStepSound": "engine",
            "getStepSound": "engine", "rideTick": "ported", "populateDefaultEquipmentSlots": "ported",
            "finalizeSpawn": "ported",
            "reassessWeaponGoal": "ported", "getHardAttackInterval": "ported", "getAttackInterval": "ported",
            # (canUseNonMeleeWeapon: a Brain that fights alone asks it - MeleeAttack, BehaviorUtils.isWithinAttackRange -, and no
            # skeleton has one: Game::can_use_non_melee, of those that have.)
            "performRangedAttack": "ported", "getArrow": "ported", "canUseNonMeleeWeapon": "elsewhere", "getPreferredWeaponType": "ported",
            "readAdditionalSaveData": "ported", "onEquipItem": "ported", "isShaking": "client", "wantsToPickUp": "ported",
        },
    },
    # Its freezingTracker (ConversionTracker): in powder snow it becomes a stray (server/mobs/mob_monsters.cpp).
    # (startFreezeConversion: no class of the server calls it; what it starts is ported.)
    "Skeleton": {
        "class": ENTITY + "monster.skeleton.Skeleton",
        "ambient": "entity.skeleton.ambient",
        "declares": {
            "defineSynchedData": "ported", "isShaking": "client", "tick": "ported", "addAdditionalSaveData": "ported",
            "readAdditionalSaveData": "ported", "startFreezeConversion": "ported", "canFreeze": "elsewhere",
            "getAmbientSound": "engine", "getHurtSound": "elsewhere", "getDeathSound": "elsewhere", "getStepSound": "engine",
        },
    },
    # A skeleton of the snow: its arrows slow (Arrow.addEffect), and it is what a skeleton becomes in powder snow.
    "Stray": {
        "class": ENTITY + "monster.skeleton.Stray",
        "ambient": "entity.stray.ambient", "arrow": ("slowness", 600),
        "declares": {
            "checkStraySpawnRules": "elsewhere", "getAmbientSound": "engine", "getHurtSound": "elsewhere",
            "getDeathSound": "elsewhere", "getStepSound": "engine", "getArrow": "ported",
        },
    },
    # A skeleton of the nether: after piglins too, made with a stone sword and a harder hit that withers; what it shoots
    # burns; wither does nothing to it (gen_effects.CLASS_IMMUNITY), nor does fire (its type is fire_immune).
    "WitherSkeleton": {
        "class": ENTITY + "monster.skeleton.WitherSkeleton",
        "ambient": "entity.wither_skeleton.ambient", "arrow": ("fire", 100.0),
        "goals": [("target", 3, "NearestAttackableTargetGoal", "AbstractPiglin.class, 1", {"target": "AbstractPiglin", "must_see": True})]
        + SKELETON_GOALS,
        "declares": {
            "registerGoals": "ported", "getAmbientSound": "engine", "getHurtSound": "elsewhere", "getDeathSound": "elsewhere",
            "getStepSound": "engine", "getPreferredWeaponType": "ported", "canHoldItem": "ported",
            "populateDefaultEquipmentSlots": "ported", "populateDefaultEquipmentEnchantments": "ported",
            "finalizeSpawn": "ported", "doHurtTarget": "ported", "getArrow": "ported", "canBeAffected": "engine",
        },
    },
    # A skeleton of the desert: its arrows weaken, it shoots more slowly, and weakness does nothing to it.
    "Parched": {
        "class": ENTITY + "monster.skeleton.Parched",
        "ambient": "entity.parched.ambient", "arrow": ("weakness", 600), "bow": (50, 70),
        "declares": {
            "getArrow": "ported", "createAttributes": "engine", "getAmbientSound": "engine", "getHurtSound": "elsewhere",
            "getDeathSound": "elsewhere", "getStepSound": "engine", "getHardAttackInterval": "ported",
            "getAttackInterval": "ported", "canBeAffected": "engine",
        },
    },
    # A skeleton of the swamp: its arrows poison, it shoots more slowly, and shears take two mushrooms off it.
    "Bogged": {
        "class": ENTITY + "monster.skeleton.Bogged",
        "ambient": "entity.bogged.ambient", "arrow": ("poison", 100), "bow": (50, 70),
        "declares": {
            "createAttributes": "engine", "defineSynchedData": "ported", "addAdditionalSaveData": "ported",
            "readAdditionalSaveData": "ported", "isSheared": "ported", "setSheared": "ported",
            "mobInteract": "ported", "getAmbientSound": "engine", "getHurtSound": "elsewhere", "getDeathSound": "elsewhere",
            "getStepSound": "engine", "getArrow": "ported", "getHardAttackInterval": "ported",
            "getAttackInterval": "ported", "shear": "ported", "spawnShearedMushrooms": "ported", "readyForShearing": "ported",
        },
    },
    # What an ender pearl leaves behind (server/mobs/mob_mites.cpp): it lives two minutes unless something keeps it, and its
    # body is turned the way it is. Its steps are never heard (getMovementEmission: EVENTS; gen_steps.py).
    "Endermite": {
        "class": ENTITY + "monster.Endermite",
        "ambient": "entity.endermite.ambient",
        "goals": [
            ("goal", 1, "FloatGoal", "", {}),
            ("goal", 1, "ClimbOnTopOfPowderSnowGoal", "this.level()", {}),
            ("goal", 2, "MeleeAttackGoal", "1, 0", {"speed": 1.0, "follow_unseen": False}),
            ("goal", 3, "WaterAvoidingRandomStrollGoal", "1", {"speed": 1.0}),
            ("goal", 7, "LookAtPlayerGoal", "Player.class, 8.0f", {"distance": 8.0}),
            ("goal", 8, "RandomLookAroundGoal", "", {}),
            ("target", 1, "HurtByTargetGoal", "new Class[0] .setAlertOthers()", {"alert": True}),
            ("target", 2, "NearestAttackableTargetGoal", "Player.class, 1", {"target": "Player", "must_see": True}),
        ],
        "declares": {
            "registerGoals": "ported", "createAttributes": "engine", "getMovementEmission": "engine",
            "getAmbientSound": "engine", "getHurtSound": "elsewhere", "getDeathSound": "elsewhere",
            "playStepSound": "engine",      # (never called: what it emits of its steps is no sound)
            "readAdditionalSaveData": "ported", "addAdditionalSaveData": "ported", "tick": "ported",
            "setYBodyRot": "ported",        # (nobody that sets an endermite's body calls it: Entity.load, of its own yaw)
            "aiStep": "ported", "checkEndermiteSpawnRules": "elsewhere",
        },
    },
    # What lives in stone (server/mobs/mob_mites.cpp): one that is hurt wakes what is infested about it, and one that has
    # nothing to do goes into a stone beside it - which is infested then. Its body is turned the way it is, and its
    # steps are never heard (getMovementEmission: EVENTS).
    "Silverfish": {
        "class": ENTITY + "monster.Silverfish",
        "ambient": "entity.silverfish.ambient", "walk_value": "silverfish",
        "goals": [
            ("goal", 1, "FloatGoal", "", {}),
            ("goal", 1, "ClimbOnTopOfPowderSnowGoal", "this.level()", {}),
            ("goal", 3, "Silverfish$SilverfishWakeUpFriendsGoal", "", {}),
            ("goal", 4, "MeleeAttackGoal", "1, 0", {"speed": 1.0, "follow_unseen": False}),
            ("goal", 5, "Silverfish$SilverfishMergeWithStoneGoal", "", {}),
            ("target", 1, "HurtByTargetGoal", "new Class[0] .setAlertOthers()", {"alert": True}),
            ("target", 2, "NearestAttackableTargetGoal", "Player.class, 1", {"target": "Player", "must_see": True}),
        ],
        "declares": {
            "registerGoals": "ported", "createAttributes": "engine", "getMovementEmission": "engine",
            "getAmbientSound": "engine", "getHurtSound": "elsewhere", "getDeathSound": "elsewhere",
            "playStepSound": "engine",      # (never called: what it emits of its steps is no sound)
            "hurtServer": "ported", "tick": "ported",
            "setYBodyRot": "ported",        # (nobody that sets a silverfish's body calls it: Entity.load, of its own yaw)
            "getWalkTargetValue": "ported", "checkSilverfishSpawnRules": "elsewhere",
        },
    },
    # What burns in the nether (server/mobs/mob_blaze.cpp): it keeps above whom it is after and shoots three fireballs at
    # a time, hits what is near, falls slowly; water hurts it and fire does not. Its light is its own (1: as bright
    # as can be), so it counts itself idle three times as fast and does not stroll for long.
    "Blaze": {
        "class": ENTITY + "monster.Blaze",
        "ambient": "entity.blaze.ambient", "water_sensitive": True,
        "goals": [
            ("goal", 4, "Blaze$BlazeAttackGoal", "", {}),
            ("goal", 5, "MoveTowardsRestrictionGoal", "1", {"speed": 1.0}),
            ("goal", 7, "WaterAvoidingRandomStrollGoal", "1, 0", {"speed": 1.0, "probability": 0.0}),
            ("goal", 8, "LookAtPlayerGoal", "Player.class, 8.0f", {"distance": 8.0}),
            ("goal", 8, "RandomLookAroundGoal", "", {}),
            ("target", 1, "HurtByTargetGoal", "new Class[0] .setAlertOthers()", {"alert": True}),
            ("target", 2, "NearestAttackableTargetGoal", "Player.class, 1", {"target": "Player", "must_see": True}),
        ],
        "declares": {
            "registerGoals": "ported", "createAttributes": "engine", "defineSynchedData": "ported",
            "getAmbientSound": "engine", "getHurtSound": "elsewhere", "getDeathSound": "elsewhere",
            "getLightLevelDependentMagicValue": "ported",  # (Game::brightness_of)
            "aiStep": "ported",  # (its fall: gen_physics.FALL_KEPT_FIRST; its sound and its smoke are its client's)
            "isSensitiveToWater": "engine", "customServerAiStep": "ported",
            "isOnFire": "ported",      # (phys::Body::charged; Game::on_fire)
            "isCharged": "ported", "setCharged": "ported",
        },
    },
    # ---- the mobs that have a Brain (gen_brains.BRAINS has it: sensors, activities, behaviours)
    "Armadillo": {      # server/mobs/mob_armadillo.cpp
        "class": ENTITY + "animal.armadillo.Armadillo",
        "ambient": "entity.armadillo.ambient", "ambient_lines": ["if (!this.isScared()) goto L9;", "return null;"],
        "food": "#armadillo_food", "offspring": "armadillo", "baby": ("scale", 0.6, 0.21875), "max_head_y": 32,
        "declares": {
            "getBreedOffspring": "ported", "createAttributes": "engine", "defineSynchedData": "ported", "isScared": "ported",
            "shouldHideInShell": "client", "shouldSwitchToScaredState": "ported", "getState": "ported", "switchToState": "ported",
            "onSyncedDataUpdated": "ported", "makeBrain": "ported", "getBrain": "engine", "customServerAiStep": "ported",
            "pickNextScuteDropTime": "ported", "tick": "ported", "getAgeScale": "client", "getDefaultDimensions": "engine",
            "setupAnimationStates": "client", "handleEntityEvent": "client", "isFood": "engine",
            "checkArmadilloSpawnRules": "elsewhere", "isScaredBy": "ported", "addAdditionalSaveData": "ported",
            "readAdditionalSaveData": "ported", "rollUp": "ported", "rollOut": "ported", "hurtServer": "ported",
            "actuallyHurt": "ported", "mobInteract": "ported", "brushOffScute": "ported", "canStayRolledUp": "ported",
            "canFallInLove": "ported", "getAmbientSound": "ported", "playEatingSound": "ported", "getDeathSound": "elsewhere",
            "getHurtSound": "ported", "playStepSound": "engine", "getMaxHeadYRot": "ported",
            "createBodyControl": "ported",
        },
    },
    "Zoglin": {         # server/mobs/mob_hoglins.cpp
        "class": ENTITY + "monster.Zoglin",
        "ambient": "entity.zoglin.ambient", "baby": (0.75, 0.85, 0.625),
        "ambient_lines": ["if (!this.level().isClientSide()) goto L12;", "return null;"],
        "lambdas": {"lambda$findNearestValidAttackTarget$0": [
            "if (target.is(EntityTypes.ZOGLIN)) goto L33;", "if (target.is(EntityTypes.CREEPER)) goto L33;",
            "if (!Sensor.isEntityAttackable(level, mob, target)) goto L33;", "goto L34;  // carrying 1"]},
        "declares": {
            "makeBrain": "ported", "getActivities": "ported", "initCoreActivity": "ported", "initIdleActivity": "ported",
            "initFightActivity": "ported", "findNearestValidAttackTarget": "ported", "getDefaultDimensions": "engine",
            "defineSynchedData": "ported", "onSyncedDataUpdated": "ported", "finalizeSpawn": "ported",
            "createAttributes": "engine", "isAdult": "ported", "doHurtTarget": "ported", "canBeLeashed": "elsewhere",
            "blockedByItem": "ported", "hurtServer": "ported", "setAttackTarget": "ported", "getBrain": "engine",
            "updateActivity": "ported", "customServerAiStep": "ported", "setBaby": "ported", "isBaby": "ported",
            "aiStep": "client", "handleEntityEvent": "client", "getAttackAnimationRemainingTicks": "client",
            "getAmbientSound": "ported", "getHurtSound": "elsewhere", "getDeathSound": "elsewhere",
            "playStepSound": "engine", "playAngrySound": "ported", "getTarget": "ported",
            "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported",
        },
    },
    # server/mobs/mob_zombified_piglin.cpp: a zombie of the nether that is neutral (NeutralMob, as an enderman is), calls
    # its kind when it is after somebody, is made with a golden sword - or one time in twenty a golden spear, whose use is
    # SpearUseGoal's (tools/mcgen/mobs/spears.py) - and never drowns. Its rows are Zombie.registerGoals with its own addBehaviourGoals.
    "ZombifiedPiglin": {
        "class": ENTITY + "monster.zombie.ZombifiedPiglin",
        "ambient": "entity.zombified_piglin.ambient", "baby": (0.49, 0.98, 0.78),
        "ambient_lines": ["if (!this.isAngry()) goto L13;", "goto L16;  // carrying SoundEvents.ZOMBIFIED_PIGLIN_ANGRY"],
        "goals": [
            ("goal", 4, "Zombie$ZombieAttackTurtleEggGoal", "this, 1, 3", {"speed": 1.0, "levels": 3}),
            ("goal", 8, "LookAtPlayerGoal", "Player.class, 8.0f", {"distance": 8.0}),
            ("goal", 8, "RandomLookAroundGoal", "", {}),
            # (addBehaviourGoals)
            ("goal", 1, "SpearUseGoal", "1, 1, 10.0f, 2", {"charging": 1.0, "repositioning": 1.0, "approach": 10.0, "in_range": 2.0}),
            ("goal", 2, "ZombieAttackGoal", "1, 0", {"speed": 1.0, "follow_unseen": False}),
            ("goal", 7, "WaterAvoidingRandomStrollGoal", "1", {"speed": 1.0}),
            ("target", 1, "HurtByTargetGoal", "new Class[0] .setAlertOthers()", {"alert": True}),
            ("target", 2, "NearestAttackableTargetGoal", "Player.class, 10, 1, 0, &NeutralMob.isAngryAt[this]",
             {"target": "Player", "interval": 10, "must_see": True, "selector": "NeutralMob.isAngryAt"}),
            ("target", 3, "ResetUniversalAngerTargetGoal", "1", {}),
        ],
        "declares": {
            "addBehaviourGoals": "ported", "createAttributes": "engine", "getDefaultDimensions": "engine",
            "convertsInWater": "ported", "customServerAiStep": "ported", "maybePlayFirstAngerSound": "ported",
            "maybeAlertOthers": "ported", "alertOthers": "ported", "playAngerSound": "ported", "setTarget": "ported",
            "startPersistentAngerTimer": "ported", "checkZombifiedPiglinSpawnRules": "elsewhere",
            "checkSpawnObstruction": "elsewhere", "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported",
            "setPersistentAngerEndTime": "ported", "getPersistentAngerEndTime": "ported",
            "setPersistentAngerTarget": "ported", "getPersistentAngerTarget": "ported", "getAmbientSound": "ported",
            "getHurtSound": "elsewhere", "getDeathSound": "elsewhere",
            "populateDefaultEquipmentSlots": "ported", "randomizeReinforcementsChance": "ported",
            "isPreventingPlayerRest": "ported", "wantsToPickUp": "ported",
        },
    },
    # server/mobs/mob_polar_bear.cpp: an animal that is neutral (NeutralMob, as an enderman is) and eats nothing - it is
    # never fed, never in love, and only an egg makes a cub of it -, stands up before it hits, is after a player who
    # comes near a cub of its kind, and a cub that is hurt calls the grown ones.
    "PolarBear": {
        "class": ENTITY + "animal.polarbear.PolarBear",
        "ambient": "entity.polar_bear.ambient", "food": "nothing", "offspring": "polar_bear", "baby": (0.7, 0.7, 0.34375),
        "ambient_lines": ["if (!this.isBaby()) goto L11;", "return SoundEvents.POLAR_BEAR_AMBIENT_BABY;"],
        "goals": [
            ("goal", 0, "FloatGoal", "", {}),
            ("goal", 1, "PolarBear$PolarBearMeleeAttackGoal", "", {"speed": 1.25, "follow_unseen": True}),
            ("goal", 1, "PanicGoal", "2.0d, &PolarBear.lambda$registerGoals$0", {"speed": 2.0, "by_age": True}),
            ("goal", 4, "FollowParentGoal", "1.25d", {"speed": 1.25}),
            ("goal", 5, "RandomStrollGoal", "1", {"speed": 1.0}),
            ("goal", 6, "LookAtPlayerGoal", "Player.class, 6.0f", {"distance": 6.0}),
            ("goal", 7, "RandomLookAroundGoal", "", {}),
            ("target", 1, "PolarBear$PolarBearHurtByTargetGoal", "", {"alert": False}),
            # ("super(this$0, Player.class, 20, true, true, null)"; getFollowDistance: half the mob's)
            ("target", 2, "PolarBear$PolarBearAttackPlayersGoal", "",
             {"target": "Player", "interval": 20, "must_see": True, "must_reach": True}),
            ("target", 3, "NearestAttackableTargetGoal", "Player.class, 10, 1, 0, &NeutralMob.isAngryAt[this]",
             {"target": "Player", "interval": 10, "must_see": True, "selector": "NeutralMob.isAngryAt"}),
            ("target", 4, "NearestAttackableTargetGoal", "Fox.class, 10, 1, 1, &PolarBear.lambda$registerGoals$1[this]",
             {"target": "Fox", "interval": 10, "must_see": True, "must_reach": True, "selector": "grown"}),
            ("target", 5, "ResetUniversalAngerTargetGoal", "0", {}),
        ],
        "lambdas": {"lambda$registerGoals$0": ["if (!bear.isBaby()) goto L13;", "goto L16;  // carrying DamageTypeTags.PANIC_CAUSES"],
                    "lambda$registerGoals$1": ["if (this.isBaby()) goto L11;", "goto L12;  // carrying 1"]},
        "declares": {
            "getBreedOffspring": "ported", "isFood": "engine", "registerGoals": "ported", "createAttributes": "engine",
            "checkPolarBearSpawnRules": "elsewhere", "readAdditionalSaveData": "ported", "addAdditionalSaveData": "ported",
            "startPersistentAngerTimer": "ported", "setPersistentAngerEndTime": "ported", "getPersistentAngerEndTime": "ported",
            "setPersistentAngerTarget": "ported", "getPersistentAngerTarget": "ported", "getAmbientSound": "ported",
            "getHurtSound": "elsewhere", "getDeathSound": "elsewhere", "playStepSound": "engine",
            "playWarningSound": "ported", "defineSynchedData": "ported", "tick": "ported",
            # (its client's stand animation is the client's: a server's polar bear is as large standing as not)
            "getDefaultDimensions": "engine", "isStanding": "ported", "setStanding": "ported",
            "getStandingAnimationScale": "client", "getWaterSlowDown": "elsewhere",     # (gen_physics.WATER_SLOW_DOWN)
            "finalizeSpawn": "ported",
        },
    },
    # server/mobs/raids.cpp, goals_raid.cpp (docs/conventions/raids.md): what patrols, what raids. And server/mobs/mob_vindicator.cpp:
    # what is an illager, and the first of them that thought.
    "PatrollingMonster": {
        "class": ENTITY + "monster.PatrollingMonster",
        "goals": PATROL_GOALS,
        "declares": {
            "registerGoals": "ported", "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported",
            "canBeLeader": "ported", "finalizeSpawn": "ported", "checkPatrollingMonsterSpawnRules": "elsewhere",
            "removeWhenFarAway": "ported", "setPatrolTarget": "ported", "getPatrolTarget": "ported", "hasPatrolTarget": "ported",
            "setPatrolLeader": "ported", "isPatrolLeader": "ported", "canJoinPatrol": "ported", "findPatrolTarget": "ported",
            "isPatrolling": "ported", "setPatrolling": "ported",
        },
    },
    "Raider": {
        "class": ENTITY + "raid.Raider",
        "goals": RAIDER_GOALS,
        "declares": {
            "registerGoals": "ported", "defineSynchedData": "ported", "applyRaidBuffs": "ported", "canJoinRaid": "ported",
            "setCanJoinRaid": "ported", "aiStep": "ported", "updateNoActionTime": "ported", "die": "ported", "canJoinPatrol": "ported",
            "setCurrentRaid": "ported", "getCurrentRaid": "ported", "hasRaid": "ported", "hasActiveRaid": "ported",
            "isCaptain": "ported",
            "setWave": "ported", "getWave": "ported", "isCelebrating": "client", "setCelebrating": "ported",
            "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported", "pickUpItem": "ported",
            "removeWhenFarAway": "ported", "requiresCustomPersistence": "ported", "getTicksOutsideRaid": "ported",
            "setTicksOutsideRaid": "ported", "hurtServer": "ported", "finalizeSpawn": "ported", "getCelebrateSound": "ported",
        },
    },
    "AbstractIllager": {
        "class": ENTITY + "monster.illager.AbstractIllager",
        "goals": RAIDER_GOALS,
        "declares": {"registerGoals": "ported", "getArmPose": "client", "canAttack": "ported", "considersEntityAsAlly": "ported"},
    },
    "Vindicator": {
        "class": ENTITY + "monster.illager.Vindicator",
        "ambient": "entity.vindicator.ambient",
        "goals": RAIDER_GOALS + [
            ("goal", 0, "FloatGoal", "", {}),
            ("goal", 1, "AvoidEntityGoal", "Creaking.class, 8.0f, 1, 1.2d", {"avoid": "Creaking", "distance": 8.0, "walk": 1.0, "sprint": 1.2}),
            # ("super(mob, 6, DOOR_BREAKING_PREDICATE)": in "Math.max(240, 6)" ticks, on normal and on hard)
            ("goal", 2, "Vindicator$VindicatorBreakDoorGoal", "", {"difficulties": ["NORMAL", "HARD"]}),
            ("goal", 3, "AbstractIllager$RaiderOpenDoorGoal", "this", {}),
            ("goal", 4, "Raider$HoldGroundAttackGoal", "10.0f", {"radius": 10.0}),
            ("goal", 5, "MeleeAttackGoal", "1, 0", {"speed": 1.0, "follow_unseen": False}),
            ("target", 1, "HurtByTargetGoal", "Raider.class .setAlertOthers()", {"alert": True, "ignores": "Raider"}),
            ("target", 2, "NearestAttackableTargetGoal", "Player.class, 1", {"target": "Player", "must_see": True}),
            ("target", 3, "NearestAttackableTargetGoal", "AbstractVillager.class, 1", {"target": "AbstractVillager", "must_see": True}),
            ("target", 3, "NearestAttackableTargetGoal", "IronGolem.class, 1", {"target": "IronGolem", "must_see": True}),
            # ("super(mob, LivingEntity.class, 0, true, true, (target, level) -> target.attackable())")
            ("target", 4, "Vindicator$VindicatorJohnnyAttackGoal", "",
             {"target": "LivingEntity", "interval": 0, "must_see": True, "must_reach": True}),
            ("goal", 8, "RandomStrollGoal", "0.6d", {"speed": 0.6}),
            ("goal", 9, "LookAtPlayerGoal", "Player.class, 3.0f, 1", {"distance": 3.0, "probability": 1.0}),
            ("goal", 10, "LookAtPlayerGoal", "Mob.class, 8.0f", {"distance": 8.0, "of": "Mob"}),
        ],
        "declares": {
            "registerGoals": "ported", "customServerAiStep": "ported", "createAttributes": "engine", "addAdditionalSaveData": "ported",
            "getArmPose": "client", "readAdditionalSaveData": "ported", "getCelebrateSound": "ported", "finalizeSpawn": "ported",
            "populateDefaultEquipmentSlots": "ported", "setCustomName": "ported", "getAmbientSound": "engine",
            "getDeathSound": "elsewhere", "getHurtSound": "elsewhere", "applyRaidBuffs": "ported",
        },
    },
    # ---- a camel (server/mobs/mob_camel.cpp), and what it is of a horse. The goals of a horse, its rearing and its taming
    # wait for the horses: no class that thinks runs them - a camel's registerGoals is empty, it cannot rear, and
    # it says it is tamed.
    # server/mobs/mob_horse.cpp: what is every horse's, and the horse. (A camel is an AbstractHorse with goals, a pose and a brain of
    # its own: mob_camel.cpp. What riding is, is server/riding.cpp's: docs/conventions/riding.md.)
    "AbstractHorse": {
        "class": ENTITY + "animal.equine.AbstractHorse",
        "interval": 400, "volume": 0.8, "food": "#horse_food",
        # (RandomStandGoal is every one's that rears: what does not - a llama, a camel - has a registerGoals of its own.)
        "branches": {"registerGoals": {"if (!this.canPerformRearing()) goto L137;": ("canPerformRearing", "return 1;")}},
        "goals": [
            ("goal", 1, "RunAroundLikeCrazyGoal", "1.2d", {"speed": 1.2}),
            ("goal", 2, "BreedGoal", "1, AbstractHorse.class", {"speed": 1.0}),
            ("goal", 4, "FollowParentGoal", "1", {"speed": 1.0}),
            ("goal", 6, "WaterAvoidingRandomStrollGoal", "0.7d", {"speed": 0.7}),
            ("goal", 7, "LookAtPlayerGoal", "Player.class, 6.0f", {"distance": 6.0}),
            ("goal", 8, "RandomLookAroundGoal", "", {}),
            ("goal", 9, "RandomStandGoal", "", {}),
            # (addBehaviourGoals)
            ("goal", 0, "FloatGoal", "", {}),
            ("goal", 1, "AbstractHorse$MountPanicGoal", "1.2d", {"speed": 1.2}),
            ("goal", 3, "TemptGoal", "1.25d, &AbstractHorse.lambda$addBehaviourGoals$0, 0",
             {"speed": 1.25, "items": "#horse_tempt_items"}),
        ],
        "lambdas": {"lambda$addBehaviourGoals$0": "return i.is(ItemTags.HORSE_TEMPT_ITEMS);"},
        "declares": {
            "registerGoals": "ported", "addBehaviourGoals": "ported", "defineSynchedData": "ported", "getFlag": "ported",
            "setFlag": "ported", "isTamed": "ported", "getOwnerReference": "ported", "setOwner": "ported", "setTamed": "ported",
            "onElasticLeashPull": "elsewhere", "supportQuadLeash": "elsewhere",
            "getQuadLeashOffsets": "client", "isEating": "ported", "isStanding": "ported", "isBred": "ported",
            "setBred": "ported", "canUseSlot": "ported", "equipBodyArmor": "ported",
            "canDispenserEquipIntoSlot": "ported", "getTemper": "ported", "setTemper": "ported", "modifyTemper": "ported",
            "isPushable": "elsewhere",      # (gen_physics.PUSHED_ANYHOW, Game::pushable)
            "eating": "ported", "causeFallDamage": "ported", "getInventorySize": "ported", "createInventory": "ported",
            "getEquipSound": "ported", "hurtServer": "ported", "canPerformRearing": "ported", "getEatingSound": "ported",
            "getAngrySound": "ported", "playStepSound": "engine", "isWoodSoundType": "engine", "playGallopSound": "ported",
            "createBaseHorseAttributes": "engine", "getMaxSpawnClusterSize": "elsewhere", "getMaxTemper": "ported",
            "getSoundVolume": "engine", "getAmbientSoundInterval": "engine", "openCustomInventoryScreen": "ported",
            "fedFood": "ported", "handleEating": "ported", "doPlayerRide": "ported", "isImmobile": "ported", "isFood": "engine",
            "moveTail": "client", "dropEquipment": "ported", "aiStep": "ported",
            # (Of a young one whose tag says Bred: setBred has no other caller. "navigation.createPath(mommy, 0)", and the
            # path is dropped: what is left of it is where a path that is made again would go - targetPos -, and a count
            # of its being stuck that begins anew.)
            "followMommy": "left out: nobody follows the path it makes, and only a tag has one make it",
            "canEatGrass": "ported", "tick": "ported", "mobInteract": "ported", "openMouth": "ported", "setEating": "ported",
            "setStanding": "ported", "clearStanding": "ported", "getAmbientStandSound": "ported", "standIfPossible": "ported",
            "makeMad": "ported", "tameWithName": "ported", "tickRidden": "ported", "getRiddenRotation": "ported",
            "addPassenger": "ported",
            # (Whoever steers it moves it on its own client: canSimulateMovement is false here.)
            "getRiddenInput": "client", "getRiddenSpeed": "client", "executeRidersJump": "client", "playJumpSound": "ported",
            "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported", "canMate": "ported", "canParent": "ported",
            "isMobControlled": "ported", "getBreedOffspring": "engine", "setOffspringAttributes": "ported",
            "setOffspringAttribute": "ported", "createOffspringAttribute": "ported", "getEatAnim": "client", "getStandAnim": "client",
            "getMouthAnim": "client", "onPlayerJump": "client", "canJump": "ported", "handleStartJump": "ported",
            "handleStopJump": "ported", "spawnTamingParticles": "client", "handleEntityEvent": "client", "positionRider": "elsewhere",
            "generateMaxHealth": "ported", "generateJumpStrength": "ported", "generateSpeed": "ported", "onClimbable": "elsewhere",
            "getSlot": "ported", "getControllingPassenger": "elsewhere",
            "getDismountLocationInDirection": "elsewhere", "getDismountLocationForPassenger": "elsewhere",
            "randomizeAttributes": "engine", "finalizeSpawn": "ported", "hasInventoryChanged": "ported",
            "getAmbientStandInterval": "ported", "getPassengerAttachmentPoint": "elsewhere", "getInventoryColumns": "ported",
        },
    },
    "Camel": {
        "class": ENTITY + "animal.camel.Camel",
        "ambient": "entity.camel.ambient", "food": "#camel_food", "offspring": "camel", "baby": (0.95, 1.4, 1.38), "max_head_y": 30,
        # (The size it has while it lies, young and grown: Game::camel_size answers with them.)
        "sitting": {"BABY_SITTING_DIMENSIONS": "EntityDimensions.scalable(0.95f, 0.425f).withEyeHeight(0.41f)",
                    "ADULT_SITTING_DIMENSIONS": "EntityDimensions.scalable(EntityTypes.CAMEL.getWidth(), "
                                                "EntityTypes.CAMEL.getHeight() - 1.43f).withEyeHeight(0.845f)"},
        "declares": {
            "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported", "createAttributes": "engine",
            "defineSynchedData": "ported", "finalizeSpawn": "ported", "checkCamelSpawnRules": "elsewhere", "makeBrain": "ported",
            "getBrain": "engine", "registerGoals": "ported", "getDefaultDimensions": "ported", "customServerAiStep": "ported",
            "tick": "ported", "setupAnimationStates": "client", "updateWalkAnimation": "client", "travel": "ported",
            # (Ridden, server/mobs/mounts.cpp. getRiddenSpeed, getRiddenInput, onPlayerJump, executeRidersJump: its rider's client
            # moves it, and leaps with it; what the server has of a dash is what it is told of one.)
            "tickRidden": "ported", "refuseToMove": "ported", "getRiddenSpeed": "client", "getRiddenRotation": "ported",
            "getRiddenInput": "client", "canJump": "ported", "onPlayerJump": "client", "canSprint": "client", "executeRidersJump": "client",
            "isDashing": "ported", "setDashing": "ported", "handleStartJump": "ported", "getDashingSound": "ported",
            "getDashReadySound": "ported", "handleStopJump": "ported", "getJumpCooldown": "client", "getAmbientSound": "engine",
            "getDeathSound": "elsewhere", "getHurtSound": "elsewhere", "playStepSound": "engine",
            "isFood": "engine", "mobInteract": "ported", "onElasticLeashPull": "elsewhere",
            "getQuadLeashOffsets": "client", "canCamelChangePose": "ported", "handleEating": "ported",
            "canPerformRearing": "ported", "canMate": "ported", "getBreedOffspring": "ported", "getEatingSound": "ported",
            # (Where its riders sit and how many there is room for: gen_riding.py, phys/riding.hpp.)
            "actuallyHurt": "ported", "getPassengerAttachmentPoint": "elsewhere", "getAgeScale": "client",
            "getBodyAnchorAnimationYOffset": "elsewhere", "getLeashOffset": "client", "getMaxHeadYRot": "engine",
            "canAddPassenger": "elsewhere", "isCamelSitting": "ported", "isCamelVisuallySitting": "client",
            "isInPoseTransition": "ported", "isVisuallySittingDown": "client", "sitDown": "ported", "standUp": "ported",
            "getStandUpSound": "ported", "getSitDownSound": "ported", "standUpInstantly": "ported",
            "resetLastPoseChangeTick": "ported", "resetLastPoseChangeTickToFullStand": "ported", "getPoseTime": "ported",
            # (onSyncedDataUpdated: "dashCooldown = dashCooldown == 0 ? 55 : dashCooldown" as DASH changes, on either side.)
            "getEquipSound": "ported", "getSaddleSound": "ported", "onSyncedDataUpdated": "ported",
            "isTamed": "ported", "openCustomInventoryScreen": "ported", "createBodyControl": "ported",
        },
    },
    # server/mobs/mob_hoglins.cpp: an Animal that is an Enemy - it is bred and grows up as one, and is a monster to where it
    # spawns, how it despawns (removeWhenFarAway) and what it is worth. It has a Brain (gen_brains.BRAINS).
    "Hoglin": {
        "class": ENTITY + "monster.hoglin.Hoglin",
        "ambient": "entity.hoglin.ambient", "ambient_class": ENTITY + "monster.hoglin.HoglinAi",
        "ambient_lines": ["if (!this.level().isClientSide()) goto L12;", "return null;"],
        "food": "#hoglin_food", "offspring": "hoglin", "baby": (0.75, 0.85, 0.625), "stays": False, "walk_value": "hoglin",
        "declares": {
            "setTimeInOverworld": "elsewhere", "canBeLeashed": "elsewhere", "createAttributes": "engine",
            "doHurtTarget": "ported", "blockedByItem": "ported", "hurtServer": "ported", "makeBrain": "ported",
            "getBrain": "engine", "customServerAiStep": "ported", "aiStep": "client", "getDefaultDimensions": "engine",
            "ageBoundaryReached": "ported", "checkHoglinSpawnRules": "elsewhere", "finalizeSpawn": "ported",
            "removeWhenFarAway": "engine", "getWalkTargetValue": "ported", "mobInteract": "ported",
            "handleEntityEvent": "client", "getAttackAnimationRemainingTicks": "client", "shouldDropExperience": "elsewhere",
            "getBaseExperienceReward": "elsewhere", "finishConversion": "ported", "isFood": "engine", "isAdult": "ported",
            "defineSynchedData": "ported", "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported",
            "setImmuneToZombification": "ported", "isImmuneToZombification": "ported", "isConverting": "ported",
            "setCannotBeHunted": "ported",
            "canBeHunted": "ported",
            "getBreedOffspring": "ported", "canFallInLove": "ported", "getSoundSource": "elsewhere",     # (gen_physics.SOUND_SOURCE)
            "getAmbientSound": "ported", "getHurtSound": "elsewhere", "getDeathSound": "elsewhere",
            "getSwimSound": "engine", "getSwimSplashSound": "elsewhere", "playStepSound": "engine",
            "getTarget": "ported",
        },
    },
    "Sniffer": {        # server/mobs/mob_sniffer.cpp: a Brain's (gen_brains.BRAINS)
        "class": ENTITY + "animal.sniffer.Sniffer",
        "ambient": "entity.sniffer.idle",
        "ambient_lines": ["if (!Set.of(Sniffer$State.DIGGING, Sniffer$State.SEARCHING).contains(this.getState())) goto L25;",
                          "goto L28;  // carrying null"],
        "food": "#sniffer_food", "offspring": "sniffer", "baby": ("half",), "max_head_y": 50,
        "declares": {
            "createAttributes": "engine", "defineSynchedData": "ported", "onPathfindingStart": "ported", "onPathfindingDone": "ported",
            "getBabyStartAge": "ported", "getDefaultDimensions": "ported", "isSearching": "client", "isTempted": "ported",
            "canSniff": "ported", "canPlayDiggingSound": "client", "getHeadBlock": "ported", "getHeadPosition": "ported",
            "getState": "ported", "setState": "ported", "onSyncedDataUpdated": "ported", "resetAnimations": "client",
            "transitionTo": "ported", "onScentingStart": "ported", "onDiggingStart": "ported", "onDiggingComplete": "ported",
            "calculateDigPosition": "ported", "canDig": "ported", "dropSeed": "ported", "emitDiggingParticles": "client",
            "storeExploredPosition": "ported", "getExploredPositions": "ported", "jumpFromGround": "ported",
            "spawnChildFromBreeding": "ported", "die": "ported", "tick": "ported", "mobInteract": "ported", "playEatingSound": "ported",
            "playSearchingSound": "client", "playStepSound": "engine", "getAmbientSound": "ported",
            "getHurtSound": "elsewhere", "getDeathSound": "elsewhere", "getMaxHeadYRot": "engine", "getBreedOffspring": "ported",
            "canMate": "ported", "isFood": "engine", "makeBrain": "ported", "getBrain": "engine", "customServerAiStep": "ported",
            "supportQuadLeash": "elsewhere", "getQuadLeashOffsets": "client",
        },
    },
    # server/mobs/mob_goat.cpp: it jumps far, and runs at what stands (GoatAi's activities: gen_brains.BRAINS); a horn
    # of it breaks off on #snaps_goat_horn. One in fifty screams (`ambient_lines`, and its other sounds).
    "Goat": {
        "class": ENTITY + "animal.goat.Goat",
        "ambient": "entity.goat.ambient",
        "ambient_lines": ["if (!this.isScreamingGoat()) goto L11;", "return SoundEvents.GOAT_SCREAMING_AMBIENT;"],
        "food": "#goat_food", "offspring": "goat", "baby": (0.45, 0.65, 0.59375), "max_head_y": 15,
        "declares": {
            "createHorn": "ported", "makeBrain": "ported", "createAttributes": "engine", "ageBoundaryReached": "ported",
            "calculateFallDamage": "ported", "getAmbientSound": "ported", "getHurtSound": "ported", "getDeathSound": "ported",
            "playStepSound": "engine", "getMilkingSound": "ported", "getBreedOffspring": "ported",
            "getAgeScale": "client", "getBrain": "engine", "customServerAiStep": "ported", "getMaxHeadYRot": "ported",
            "setYHeadRot": "ported", "playEatingSound": "ported", "isFood": "engine", "mobInteract": "ported",
            "finalizeSpawn": "ported", "getDefaultDimensions": "ported", "addAdditionalSaveData": "ported",
            "readAdditionalSaveData": "ported", "handleEntityEvent": "client", "aiStep": "client", "defineSynchedData": "ported",
            "hasLeftHorn": "ported", "hasRightHorn": "ported", "dropHorn": "ported", "isScreamingGoat": "ported",
            "setScreamingGoat": "ported", "getRammingXHeadRot": "client",
            "checkGoatSpawnRules": "elsewhere",  # (gen_spawning.RULES)
        },
    },
    # server/mobs/mob_frog.cpp: an animal that is never young - what two of them have is frogspawn, which one of them lays
    # where land meets water -, that swims and walks along one path, catches a small slime with its tongue, and leaps.
    "Frog": {
        "class": ENTITY + "animal.frog.Frog",
        "ambient": "entity.frog.ambient", "food": "#frog_food", "offspring": "frog", "variants": "frog_variant",
        "max_head_y": 5, "head_rot_speed": 35, "nav": "frog", "smooth_swim": (85, 10, 0.02, 0.1, True),
        "declares": {
            "makeBrain": "ported", "getBrain": "engine", "defineSynchedData": "ported", "eraseTongueTarget": "ported",
            "getTongueTarget": "ported", "setTongueTarget": "ported", "getHeadRotSpeed": "engine", "getMaxHeadYRot": "engine",
            "getVariant": "ported", "setVariant": "ported", "get": TO_STACK, "applyImplicitComponents": "ported",
            "applyImplicitComponent": "ported", "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported",
            # (tick, onSyncedDataUpdated, updateWalkAnimation: what its client shows of its pose and its steps)
            "customServerAiStep": "ported", "tick": "client", "onSyncedDataUpdated": "client", "updateWalkAnimation": "client",
            "playEatingSound": "ported", "getBreedOffspring": "ported", "canBeABaby": "ported", "spawnChildFromBreeding": "ported",
            "finalizeSpawn": "ported", "createAttributes": "engine", "getAmbientSound": "engine", "getHurtSound": "elsewhere",
            "getDeathSound": "elsewhere", "playStepSound": "engine",
            "isPushedByFluid": "elsewhere", "travelInWater": "elsewhere",    # (gen_physics: Kind::pushed_by_fluid, water_travel)
            "calculateFallDamage": "ported", "canEat": "ported", "createNavigation": "ported", "getTarget": "ported",
            "isFood": "engine", "checkFrogSpawnRules": "elsewhere",
        },
    },
    # server/mobs/mob_strider.cpp: it walks on lava and shivers off it, goes to lava when it is out of it, and one in thirty comes
    # with a rider, one in ten with a young one on its back. Ridden: server/mobs/mounts.cpp.
    "Strider": {
        "class": ENTITY + "monster.Strider",
        "ambient": "entity.strider.ambient",
        "ambient_lines": ["if (this.isPanicking()) goto L14;", "if (!this.isBeingTempted()) goto L16;"],
        "food": "#strider_food", "offspring": "strider", "baby": (0.45, 0.85, 0.4375), "walk_value": "strider", "nav": "strider",
        "water_sensitive": True,
        "goals": [
            ("goal", 1, "PanicGoal", "1.65d", {"speed": 1.65}),
            ("goal", 2, "BreedGoal", "1", {"speed": 1.0}),
            ("goal", 3, "TemptGoal", "1.4d, &Strider.lambda$registerGoals$0, 0", {"speed": 1.4, "items": "#strider_tempt_items"}),
            # ("super(strider, speedModifier, 8, 2)": its range is mob_strider.cpp's)
            ("goal", 4, "Strider$StriderGoToLavaGoal", "1", {"speed": 1.0, "levels": 2}),
            ("goal", 5, "FollowParentGoal", "1", {"speed": 1.0}),
            ("goal", 7, "RandomStrollGoal", "1, 60", {"speed": 1.0, "interval": 60}),
            ("goal", 8, "LookAtPlayerGoal", "Player.class, 8.0f", {"distance": 8.0}),
            ("goal", 8, "RandomLookAroundGoal", "", {}),
            ("goal", 9, "LookAtPlayerGoal", "Strider.class, 8.0f", {"distance": 8.0, "of": "Strider"}),
        ],
        "lambdas": {"lambda$registerGoals$0": "return i.is(ItemTags.STRIDER_TEMPT_ITEMS);"},
        "declares": {
            "checkStriderSpawnRules": "elsewhere", "onSyncedDataUpdated": "client", "defineSynchedData": "ported",
            "canUseSlot": "ported", "canDispenserEquipIntoSlot": "ported", "getEquipSound": "ported", "registerGoals": "ported",
            "setSuffocating": "ported", "isSuffocating": "ported",
            # (gen_physics.LAVA_WALKERS: phys::Kind::lava_walker)
            "canStandOnFluid": "elsewhere", "checkFallDamage": "elsewhere", "getLiquidCollisionShape": "elsewhere",
            "getDefaultDimensions": "engine", "getPassengerAttachmentPoint": "elsewhere", "checkSpawnObstruction": "elsewhere",
            "getControllingPassenger": "elsewhere", "getDismountLocationForPassenger": "elsewhere", "canAddPassenger": "elsewhere",
            "tickRidden": "ported", "getRiddenInput": "client", "getRiddenSpeed": "client", "nextStep": "engine",
            "playStepSound": "engine", "boost": "ported", "tick": "ported", "isBeingTempted": "ported",
            "shouldPassengersInheritMalus": "elsewhere",     # (whoever steers it goes by its navigation: docs/conventions/riding.md)
            "floatStrider": "ported", "createAttributes": "engine", "getAmbientSound": "ported", "getHurtSound": "elsewhere",
            "getDeathSound": "elsewhere", "isSensitiveToWater": "engine", "isOnFire": "elsewhere", "createNavigation": "engine",
            "getWalkTargetValue": "ported", "getBreedOffspring": "engine", "isFood": "engine", "mobInteract": "ported",
            "getLeashOffset": "client", "finalizeSpawn": "ported", "spawnJockey": "ported",
        },
    },
    "Horse": {
        "class": ENTITY + "animal.equine.Horse",
        "ambient": "entity.horse.ambient", "offspring": "horse", "baby": ("scaled", 0.7),
        "ambient_lines": ["if (!this.isBaby()) goto L13;", "goto L16;  // carrying SoundEvents.HORSE_AMBIENT_BABY"],
        "offspring_lines": ["if (!(partner instanceof Donkey)) goto L33;",
                            "baby = EntityTypes.MULE.create(level, EntitySpawnReason.BREEDING);", "if (baby == null) goto L31;",
                            "this.setOffspringAttributes(partner, baby);"],
        "declares": {
            "randomizeAttributes": "ported", "defineSynchedData": "ported", "addAdditionalSaveData": "ported",
            "readAdditionalSaveData": "ported", "setTypeVariant": "ported", "getTypeVariant": "ported",
            "setVariantAndMarkings": "ported", "getVariant": "ported", "setVariant": "ported", "get": TO_STACK,
            "applyImplicitComponents": "ported", "applyImplicitComponent": "ported", "getMarkings": "ported",
            "playGallopSound": "ported", "getAmbientSound": "ported", "getDeathSound": "ported", "getEatingSound": "ported",
            "getHurtSound": "ported", "getAngrySound": "ported", "mobInteract": "ported", "canMate": "ported",
            "getBreedOffspring": "ported", "canUseSlot": "ported",
            # (doHurtEquipment(source, damage, BODY): of one whose components say that it wears - "damage_on_hurt": false of all the game has.)
            "hurtArmor": "ported",
            "finalizeSpawn": "ported", "getDefaultDimensions": "engine",
        },
    },
    "AbstractChestedHorse": {       # (its young: half of its type's size, by a field of each - babyDimensions)
        "class": ENTITY + "animal.equine.AbstractChestedHorse",
        "baby": ("half",),
        "declares": {
            "randomizeAttributes": "ported", "defineSynchedData": "ported", "createBaseChestedHorseAttributes": "engine",
            "hasChest": "ported", "setChest": "ported", "getDefaultDimensions": "engine", "dropEquipment": "ported",
            "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported",
            "getSlot": "ported",
            "mobInteract": "ported", "equipChest": "ported", "getQuadLeashOffsets": "client",
            "playChestEquipsSound": "ported", "getInventoryColumns": "ported",
        },
    },
    "Donkey": {
        "class": ENTITY + "animal.equine.Donkey",
        "ambient": "entity.donkey.ambient", "offspring": "donkey",
        "offspring_lines": ["if (!(partner instanceof Horse)) goto L13;", "goto L16;  // carrying EntityTypes.MULE"],
        "declares": {
            "getAmbientSound": "engine", "getAngrySound": "ported", "getDeathSound": "elsewhere", "getEatingSound": "ported",
            "getHurtSound": "elsewhere", "canMate": "ported", "playJumpSound": "ported", "getBreedOffspring": "ported",
        },
    },
    "Mule": {
        "class": ENTITY + "animal.equine.Mule",
        "ambient": "entity.mule.ambient", "offspring": "mule",
        "declares": {
            "getAmbientSound": "engine", "getAngrySound": "ported", "getDeathSound": "elsewhere", "getEatingSound": "ported",
            "getHurtSound": "elsewhere", "playJumpSound": "ported", "playChestEquipsSound": "ported", "getBreedOffspring": "engine",
        },
    },
    "SkeletonHorse": {
        "class": ENTITY + "animal.equine.SkeletonHorse",
        "ambient": "entity.skeleton_horse.ambient", "offspring": "skeleton_horse", "baby": ("scaled", 0.7),
        "ambient_lines": ["if (!this.isEyeInFluid(FluidTags.WATER)) goto L14;", "return SoundEvents.SKELETON_HORSE_AMBIENT_WATER;"],
        # (AbstractHorse's, less its addBehaviourGoals: this one's is empty.)
        "goals": [
            ("goal", 1, "RunAroundLikeCrazyGoal", "1.2d", {"speed": 1.2}),
            ("goal", 2, "BreedGoal", "1, AbstractHorse.class", {"speed": 1.0}),
            ("goal", 4, "FollowParentGoal", "1", {"speed": 1.0}),
            ("goal", 6, "WaterAvoidingRandomStrollGoal", "0.7d", {"speed": 0.7}),
            ("goal", 7, "LookAtPlayerGoal", "Player.class, 6.0f", {"distance": 6.0}),
            ("goal", 8, "RandomLookAroundGoal", "", {}),
            ("goal", 9, "RandomStandGoal", "", {}),
        ],
        "late": [("goal", 1, "SkeletonTrapGoal", "", {}, "skeletonTrapGoal")],
        "declares": {
            "createAttributes": "engine", "checkSkeletonHorseSpawnRules": "elsewhere", "randomizeAttributes": "ported",
            "addBehaviourGoals": "ported", "getAmbientSound": "ported", "getDeathSound": "elsewhere", "getHurtSound": "elsewhere",
            "getSwimSound": "ported", "playSwimSound": "engine", "playJumpSound": "ported", "getDefaultDimensions": "engine",
            "aiStep": "ported", "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported",
            "getWaterSlowDown": "elsewhere",        # (gen_physics)
            "isTrap": "ported", "setTrap": "ported", "getBreedOffspring": "engine", "mobInteract": "ported", "canUseSlot": "ported",
            "canAgeUp": "ported",
        },
    },
    "ZombieHorse": {
        "class": ENTITY + "animal.equine.ZombieHorse",
        "ambient": "entity.zombie_horse.ambient", "food": "#zombie_horse_food", "offspring": "zombie_horse", "baby": ("scaled", 0.7),
        "stays": False,
        "goals": [
            ("goal", 1, "RunAroundLikeCrazyGoal", "1.2d", {"speed": 1.2}),
            ("goal", 2, "BreedGoal", "1, AbstractHorse.class", {"speed": 1.0}),
            ("goal", 4, "FollowParentGoal", "1", {"speed": 1.0}),
            ("goal", 6, "WaterAvoidingRandomStrollGoal", "0.7d", {"speed": 0.7}),
            ("goal", 7, "LookAtPlayerGoal", "Player.class, 6.0f", {"distance": 6.0}),
            ("goal", 8, "RandomLookAroundGoal", "", {}),
            ("goal", 9, "RandomStandGoal", "", {}),
            # (addBehaviourGoals)
            ("goal", 0, "FloatGoal", "", {}),
            ("goal", 3, "TemptGoal", "1.25d, &ZombieHorse.lambda$addBehaviourGoals$0, 0", {"speed": 1.25, "items": "#zombie_horse_food"}),
        ],
        "lambdas": {"lambda$addBehaviourGoals$0": "return i.is(ItemTags.ZOMBIE_HORSE_FOOD);"},
        "reads": {"chargeSpeedModifier": "return 1.4f;"},      # (Goals::charge_speed: goals_weapons.cpp)
        "declares": {
            "createAttributes": "engine", "interact": "ported", "removeWhenFarAway": "engine", "isMobControlled": "ported",
            "randomizeAttributes": "ported", "generateZombieHorseJumpStrength": "ported", "generateZombieHorseSpeed": "ported",
            "getAmbientSound": "engine", "getDeathSound": "elsewhere", "getHurtSound": "elsewhere", "getAngrySound": "ported",
            "getEatingSound": "ported", "getBreedOffspring": "engine", "canFallInLove": "ported", "addBehaviourGoals": "ported",
            "finalizeSpawn": "ported", "mobInteract": "ported", "canUseSlot": "ported", "canBeLeashed": "elsewhere",
            "isFood": "engine", "sunProtectionSlot": "ported", "getQuadLeashOffsets": "client",
            "getDefaultDimensions": "engine", "chargeSpeedModifier": "ported", "canAgeUp": "ported",
        },
    },
    "Llama": {      # server/mobs/mob_llama.cpp
        "class": ENTITY + "animal.equine.Llama",
        "ambient": "entity.llama.ambient", "food": "#llama_food", "offspring": "llama", "baby": ("scaled", 0.5),
        "offspring_lines": ["baby = this.makeNewLlama();", "if (baby == null) goto L99;", "this.setOffspringAttributes(partner, baby);",
                            "otherLlama = partner;",
                            "babyStrength = this.random.nextInt(Math.max(this.getStrength(), otherLlama.getStrength())) + 1;",
                            "if (this.random.nextFloat() >= 0.03f) goto L65;", "babyStrength += 1;",
                            "return this.getBreedOffspring(v1, v2);"],
        "goals": LLAMA_GOALS,
        "lambdas": {"lambda$registerGoals$0": "return i.is(ItemTags.LLAMA_TEMPT_ITEMS);"},
        "declares": {
            "isTraderLlama": "client", "setStrength": "ported", "setRandomStrength": "ported", "getStrength": "ported",
            "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported", "registerGoals": "ported",
            "createAttributes": "engine", "defineSynchedData": "ported", "getVariant": "ported", "setVariant": "ported",
            "get": TO_STACK, "applyImplicitComponents": "ported", "applyImplicitComponent": "ported", "isFood": "engine",
            "handleEating": "ported", "isImmobile": "ported", "finalizeSpawn": "ported", "canPerformRearing": "ported",
            "getAngrySound": "ported", "getAmbientSound": "engine", "getHurtSound": "elsewhere", "getDeathSound": "elsewhere",
            "getEatingSound": "ported", "playStepSound": "engine", "playChestEquipsSound": "ported",
            "getInventoryColumns": "ported", "canUseSlot": "ported", "getMaxTemper": "ported", "canMate": "ported",
            "getBreedOffspring": "ported", "makeNewLlama": "ported", "spit": "ported", "setDidSpit": "ported",
            "causeFallDamage": "ported", "leaveCaravan": "ported", "joinCaravan": "ported", "hasCaravanTail": "ported",
            "inCaravan": "ported", "getCaravanHead": "ported", "followLeashSpeed": "elsewhere",
            "supportQuadLeash": "elsewhere", "followMommy": "left out: as AbstractHorse's", "canEatGrass": "ported",
            "performRangedAttack": "ported", "rangedAttackUncertainty": "ported", "getLeashOffset": "client",
            "getDefaultDimensions": "engine", "getPassengerAttachmentPoint": "elsewhere",
        },
    },
    "TraderLlama": {
        "class": ENTITY + "animal.equine.TraderLlama",
        # (makeNewLlama is what it has of its own in getBreedOffspring.)
        "offspring": "trader_llama", "offspring_lines": None,
        "goals": LLAMA_GOALS + [
            ("goal", 1, "PanicGoal", "2.0d", {"speed": 2.0}),
            ("target", 1, "TraderLlama$TraderLlamaDefendWanderingTraderGoal", "", {}),
            ("target", 2, "NearestAttackableTargetGoal", "Zombie.class, 1, &TraderLlama.lambda$registerGoals$0",
             {"target": "Zombie", "must_see": True, "not": "ZombifiedPiglin"}),
            ("target", 2, "NearestAttackableTargetGoal", "AbstractIllager.class, 1", {"target": "AbstractIllager", "must_see": True}),
        ],
        "lambdas": {"lambda$registerGoals$0": ["if (target.is(EntityTypes.ZOMBIFIED_PIGLIN)) goto L14;", "goto L15;  // carrying 1"]},
        "declares": {
            "isTraderLlama": "client", "makeNewLlama": "ported", "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported",
            "registerGoals": "ported",
            "setDespawnDelay": "ported",     # (nobody calls it: its tag says it, or it is as it is made)
            "doPlayerRide": "ported", "aiStep": "ported", "maybeDespawn": "ported", "canDespawn": "ported",
            "isLeashedToWanderingTrader": "ported",
            "isLeashedToSomethingOtherThanTheWanderingTrader": "ported", "finalizeSpawn": "ported",
        },
    },
    # server/mobs/mob_creaking.cpp: it stands still while a player looks at it, and is after whoever did. One that a creaking
    # heart made (server/blocks/creaking_hearts.cpp) no blow hurts, and it is gone with its heart. It has a Brain.
    "Creaking": {
        "class": ENTITY + "monster.creaking.Creaking",
        "ambient": "entity.creaking.ambient", "ambient_lines": ["if (!this.isActive()) goto L9;", "return null;"],
        "nav": "creaking", "walk_value": "none",
        "declares": {
            "setTransient": "ported", "isHeartBound": "ported", "createBodyControl": "ported", "makeBrain": "ported",
            "defineSynchedData": "ported", "createAttributes": "engine", "canMove": "ported", "doHurtTarget": "ported",
            "hurtServer": "ported", "blameSourceForDamage": "ported", "isPushable": "ported", "push": "ported",
            "getBrain": "engine", "customServerAiStep": "ported", "aiStep": "ported", "tick": "ported", "tickDeath": "ported",
            "updateWalkAnimation": "client", "setupAnimationStates": "client", "tearDown": "ported",
            "creakingDeathEffects": "ported", "handleEntityEvent": "client", "fireImmune": "ported", "canUsePortal": "ported",
            "createNavigation": "engine", "playerIsStuckInYou": "ported", "readAdditionalSaveData": "ported",
            "addAdditionalSaveData": "ported", "setHomePos": "ported", "getHomePos": "ported", "setTearingDown": "ported",
            "isTearingDown": "ported", "hasGlowingEyes": "client", "checkEyeBlink": "client", "playAttackSound": "ported",
            "getAmbientSound": "ported", "getHurtSound": "ported", "getDeathSound": "elsewhere", "playStepSound": "engine",
            "getTarget": "ported", "knockback": "ported", "checkCanMove": "ported", "activate": "ported", "deactivate": "ported",
            "setIsActive": "ported", "isActive": "ported", "getWalkTargetValue": "engine",
        },
    },
    # server/mobs/tame.cpp: an animal that may be somebody's - a wolf, a cat, a parrot, a nautilus (docs/conventions/taming.md).
    # What a class below it says otherwise is a hook of its own.
    "TamableAnimal": {
        "class": ENTITY + "TamableAnimal",
        "declares": {
            "defineSynchedData": "ported", "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported",
            "canBeLeashed": "elsewhere", "spawnTamingParticles": "client", "handleEntityEvent": "client", "isTame": "ported",
            "setTame": "ported", "applyTamingSideEffects": "ported", "feed": "ported", "isInSittingPose": "ported",
            "setInSittingPose": "ported", "getOwnerReference": "ported", "setOwner": "ported", "setOwnerReference": "ported",
            "tame": "ported", "canAttack": "ported", "isOwnedBy": "ported", "wantsToAttack": "ported",
            "getTeam": "elsewhere", "considersEntityAsAlly": "ported", "die": "ported", "isOrderedToSit": "ported",
            "setOrderedToSit": "ported", "tryToTeleportToOwner": "ported", "shouldTryTeleportToOwner": "ported",
            "teleportToAroundBlockPos": "ported", "maybeTeleportTo": "ported", "canTeleportTo": "ported",
            "unableToMoveToOwner": "ported", "canFlyToOwner": "ported",
        },
    },
}
CLASS_WORDS = 3      # gen::mobs::ClassMask: sixty-four classes a word
# The classes every mob's chain ends in: the engine's (server/mobs/mobs.cpp, src/ai, src/phys), not entered by class.
ENGINE_CLASSES = ("Mob", "LivingEntity", "Entity")
# What Mob itself answers where no class says otherwise.
MOB_DEFAULTS = {"interval": 80, "stays": False, "walk_value": "none", "volume": 1.0, "ambient": None,
                "max_head_x": 40, "max_head_y": 75, "head_rot_speed": 10, "sounds": None, "sound_variants": False, "own_sounds": [],
                "food": None, "offspring": None, "baby": None, "variants": None, "fall": "mob", "nav": "ground", "bow": None, "arrow": None,
                "water_sensitive": False,
                # SmoothSwimmingMoveControl(mob, maxTurnX, maxTurnY, inWaterSpeedModifier, outsideWaterSpeedModifier,
                # applyGravity), of a class that makes one; None: MoveControl. SmoothSwimmingLookControl(mob, maxYRotFromCenter).
                "smooth_swim": None, "smooth_look": None, "move_control": None,
                # FlyingMoveControl(mob, maxTurn, hoversInPlace), of a class that makes one: its two numbers.
                "fly_control": None,
                # What its createNavigation tells the navigation it makes: {"float": True} (setCanFloat), {"path_length": 48.0}
                # (setRequiredPathLength). (That it opens no doors is what none does that is told nothing.)
                "nav_says": {}}
WALK_VALUES = ["none", "animal", "mooshroom", "monster", "silverfish", "hoglin", "strider"]
FALLS = ["mob", "creeper"]
NAVIGATIONS = {"ground": "GroundPathNavigation", "wall_climber": "WallClimberNavigation",
               "amphibious": "AmphibiousPathNavigation", "frog": "Frog$FrogPathNavigation",
               "creaking": "Creaking$CreakingPathNavigation", "strider": "Strider$StriderPathNavigation",
               "water_bound": "WaterBoundPathNavigation", "turtle": "Turtle$TurtlePathNavigation",
               # (a ghastling's is made as a happy ghast comes to be a baby - createBabyNavigation -, not where it is entered)
               "flying": "FlyingPathNavigation", "bee": "Bee$1", "ghastling": "HappyGhast$BabyFlyingPathNavigation"}
# ...of which an inner class that is not static is handed the mob twice: it is within it.
INNER_NAVIGATIONS = {"Creaking$CreakingPathNavigation", "Bee$1"}
# The controls that Game::think runs in Mob's place, or that are Mob's and a question before it (server/mobs/mobs.cpp).
OWN_CONTROLS = {"Shulker$ShulkerLookControl", "Camel$CamelMoveControl", "Camel$CamelLookControl", "Frog$FrogLookControl",
                "Creaking$CreakingLookControl", "Creaking$CreakingMoveControl", "FlyingMoveControl"}
# What a goal asks of whom it looks at, where its class was made with a selector: a word of the port for the
# field or the lambda that is entered beside it.
SELECTORS = {"Turtle.BABY_ON_LAND_SELECTOR": "kSelectBabyOnLand", "not scared": "kSelectNotScared",
             "NeutralMob.isAngryAt": "kSelectAngryAt", "grown": "kSelectGrown"}
SELECTORS_HERE = len(SELECTORS)     # (a word that a family enters behind these is a function by name: kSelectFn<word>)
# The registries of sound variants that mobs have their sounds of, and what gen::mobs calls the table of each (k<Name>Sounds): a data pack
# makes it longer (gen_live.BASES).
SOUND_TABLES = {"cow_sound_variant": "Cow", "pig_sound_variant": "Pig", "chicken_sound_variant": "Chicken", "wolf_sound_variant": "Wolf"}
# The keys of a sound variant's set (CowSoundVariant; PigSoundVariant.PigSoundSet has them all), in the order of
# gen::mobs::SoundSet; and which biomes give a farm animal its warm and its cold variant (the `spawn_conditions`
# of its variants: one of priority 1 a biome tag, the temperate one of priority 0 with no condition).
SOUND_KEYS = ("ambient_sound", "hurt_sound", "death_sound", "step_sound", "eat_sound")
VARIANT_BIOMES = {"warm": "#minecraft:spawns_warm_variant_farm_animals", "cold": "#minecraft:spawns_cold_variant_farm_animals"}
# ...and a frog its own: other biomes.
FROG_BIOMES = {"warm": "#minecraft:spawns_warm_variant_frogs", "cold": "#minecraft:spawns_cold_variant_frogs"}

# ---- the mobs that are entered by family, a file each (tools/mcgen/mobs/): behind the tables above
import mobs as families     # noqa: E402

families.enter(sys.modules[__name__], gen_brains)


def saved_text(chains: list[list[str]]) -> str:
    """kSavedKey, kSavedKeysOf and kSavedTimes, of what the entries of a chain's classes say."""
    keys: list[str] = []
    rows, times = [], []
    for own in chains:
        first = len(keys)
        for cls in reversed(own):
            keys += [k for k in PORTED_MOBS[cls].get("saves", []) if k not in keys[first:]]
            times += [k for k in PORTED_MOBS[cls].get("times", []) if k not in times]
        rows.append(f"{{{first}, {len(keys) - first}}}")
    return ("inline constexpr const char* kSavedKey[] = {" + ", ".join(f'"{k}"' for k in keys + [""]) + "};\n"
            "inline constexpr SavedKeys kSavedKeysOf[] = {" + ", ".join(rows) + "};\n"
            "inline constexpr const char* kSavedTimes[] = {" + ", ".join(f'"{k}"' for k in times + [""]) + "};\n")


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


def _goal_methods(version: str, name: str) -> dict[str, list[str]]:
    """_methods of a ported class - but a method of its `branches` whole, past its labels, without the lines that branch: what
    each of those asks is answered as the entry says by every class it is run for."""
    entry = PORTED_MOBS[name]
    methods = _methods(version, entry["class"])
    for method, asked in entry.get("branches", {}).items():
        text = pseudo.pseudo(mcgen.javap_text(version, mcgen.JAVAP_CODE, [entry["class"]]), None, fields=False).splitlines()
        first = next(i for i, line in enumerate(text) if re.match(rf"^  (?! )(?:[\w.$<>\[\]?, ]+ )?{method}\(.*\) \{{$", line))
        body = [line.strip() for line in text[first + 1:text.index("  }", first)] if not re.fullmatch(r"  L\d+:", line)]
        if (branching := [line for line in body if line.startswith(("if ", "goto "))]) != list(asked):
            die(f"gen_mobs.PORTED_MOBS[{name}].branches: {entry['class']}.{method} branches by {branching}")
        for other, said in PORTED_MOBS.items():
            for question, answer in asked.values():
                answered = _methods(version, said["class"]).get(question) if question in said["declares"] else None
                if answered is not None and answered != [answer] and method not in said["declares"]:
                    die(f"{said['class']}.{question} reads {answered}, and {entry['class']}.{method} asks it: enter what it adds then")
        methods[method] = [line for line in body if line not in asked]
    return methods


def _check_facts(version: str, die_at: str, entry: dict, methods: dict[str, list[str]]) -> None:
    """What PORTED_MOBS says of a class - its food, its young, its sounds - against the method that says it."""
    where = f"gen_mobs.PORTED_MOBS[{die_at}]"
    # `reads`: a method that no table here answers - its class's own code does (a hook) -, held to the lines that was written from.
    for method, lines in entry.get("reads", {}).items():
        if methods.get(method) != ([lines] if isinstance(lines, str) else lines):
            die(f"{where}.reads: {entry['class']}.{method} reads {methods.get(method)}")
    methods = {name: body for name, body in methods.items() if name not in entry.get("reads", {})}

    def first(method: str) -> str:
        return (methods.get(method) or [""])[0]

    def says(key: str, method: str, expected) -> None:
        if (key in entry) != bool(methods.get(method)):       # (a method with no body is abstract: not this class's to say)
            die(f"{where}: `{key}` and {entry['class']}.{method} - one is there without the other")
        if key in entry and first(method) != expected:
            die(f"{where}.{key}: {entry['class']}.{method} reads {first(method)!r}, not {expected!r}")

    food = entry.get("food", "#")
    if "food_lines" in entry:
        if methods.get("isFood") != entry["food_lines"]:
            die(f"{where}.food_lines: {entry['class']}.isFood reads {methods.get('isFood')}")
    else:
        # ("nothing": "return 0;" - a polar bear eats nothing, and is never fed or in love.)
        says("food", "isFood", "return 0;" if food == "nothing" else f"return itemStack.is(ItemTags.{food[1:].upper()});")
    young = entry.get("offspring", "")
    if "offspring_lines" in entry:
        if methods.get("getBreedOffspring") != entry["offspring_lines"]:
            die(f"{where}.offspring_lines: {entry['class']}.getBreedOffspring reads {methods.get('getBreedOffspring')}")
    elif young == "nothing":    # (a zombie nautilus has none: "return null;")
        if first("getBreedOffspring") != "return null;":
            die(f"{where}.offspring: {entry['class']}.getBreedOffspring begins {first('getBreedOffspring')!r}")
    elif ("offspring" in entry) != (f" EntityTypes.{young.upper()}.create(level, EntitySpawnReason.BREEDING);" in first("getBreedOffspring")):
        die(f"{where}.offspring: {entry['class']}.getBreedOffspring begins {first('getBreedOffspring')!r}")
    ambient = entry.get("ambient", "")
    if "ambient_lines" in entry:
        # (A class whose sound depends on something it asks first - an armadillo that hides says nothing, a zoglin
        # that is after somebody is angry: the lines it begins with, and its own code has the rest - Game::ambient_sound.)
        # (_methods has a body down to its first label: the sound it ends with is looked for in the class.)
        lines = methods.get("getAmbientSound", [])
        sound = f"    return SoundEvents.{ambient.split('.', 1)[-1].replace('.', '_').upper()};"
        whole = pseudo.pseudo(mcgen.javap_text(version, mcgen.JAVAP_CODE, [entry.get("ambient_class", entry["class"])]), None, fields=False)
        # (...or as the one its last line carries behind the other: "return {SoundEvents.A | SoundEvents.B};")
        either = "| " + sound.strip().removeprefix("return ").removesuffix(";") + "};"
        if lines != entry["ambient_lines"] or not any(ln == sound or ln.endswith(either) for ln in whole.splitlines()):
            die(f"{where}.ambient_lines: {entry['class']}.getAmbientSound reads {lines}")
    elif "getAmbientSound" in methods and "ambient" in entry and entry["ambient"] is None:
        if first("getAmbientSound") != "return null;":      # (AbstractGolem: it says nothing, unless a class below it does)
            die(f"{where}.ambient: {entry['class']}.getAmbientSound reads {first('getAmbientSound')!r}")
    elif "getAmbientSound" in methods and "sounds" not in entry:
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
    # (A camel's are by its pose: the young one's that stands is what a type's row has, and its sitting ones are entered
    # beside it - the class's own code answers with them.)
    m = re.search(r"^    BABY(?:_STANDING)?_DIMENSIONS = (.*);$", text, re.M)
    sitting = dict(re.findall(r"^    (\w+_SITTING_DIMENSIONS) = (.*);$", text, re.M))
    # `sizes`: the lines of a class whose own code says how large it is (its `size` hook), held as they stand.
    for name, value in entry.get("sizes", {}).items():
        if not re.search(rf"^    {name} = {re.escape(value)};$", text, re.M):
            die(f"{where}.sizes: {entry['class']} has no field {name} = {value}")
    if sitting != entry.get("sitting", {}) and "sizes" not in entry:
        die(f"{where}.sitting: {entry['class']} has the sizes {sitting}")
    if "baby" in entry and entry["baby"][0] == "scale":
        # ("EntityTypes.ARMADILLO.getDimensions().scale(0.6f).withEyeHeight(0.21875f)": its type's, scaled - emit works them out.)
        # (Behind that a dolphin's and a fox's have ".withAttachments(..)": where who rides one sits is gen_riding's.)
        _, scale, eye = entry["baby"]
        if not m or not re.fullmatch(rf"EntityTypes\.\w+\.getDimensions\(\)\.scale\({scale!r}f\)\.withEyeHeight\({eye!r}f\)(\.withAttachments\(.*\))?",
                                     m.group(1)):
            die(f"{where}.baby: {entry['class']}.BABY_DIMENSIONS is {m.group(1) if m else None}")
    elif "baby" in entry and entry["baby"][0] == "scaled":
        # ("EntityTypes.HORSE.getDimensions().withAttachments(..).scale(0.7f)": where who rides one sits is gen_riding's. A nautilus's
        # has the two the other way round.)
        scale, seats = rf"\.scale\({entry['baby'][1]!r}f\)", r"\.withAttachments\(.*\)"
        if not m or not re.fullmatch(rf"EntityTypes\.\w+\.getDimensions\(\)(?:{seats}{scale}|{scale}{seats})", m.group(1)):
            die(f"{where}.baby: {entry['class']}.BABY_DIMENSIONS is {m.group(1) if m else None}")
    elif "baby" in entry and entry["baby"][0] == "half":
        # (No size of its own for its young: LivingEntity.getDimensions scales the pose's by getAgeScale - "isBaby() ? 0.5f : 1".)
        if m or "getAgeScale" in methods:
            die(f"{where}.baby: {entry['class']} has BABY_DIMENSIONS or a getAgeScale of its own")
    elif "baby" in entry and entry["baby"][0] == "same":
        # (Its size goes by something else than its age - its class's own code has it, the `size` hook -, and a young one is as
        # large as its type is.)
        if m or "getAgeScale" in methods or not entry.get("hooks"):
            die(f"{where}.baby: {entry['class']} has BABY_DIMENSIONS, a getAgeScale of its own, or no hooks to say how large it is")
    elif "baby" in entry:
        w, h, eye = entry["baby"]
        if not m or not m.group(1).startswith(f"EntityDimensions.scalable({w!r}f, {h!r}f).withEyeHeight({eye!r}f)"):
            die(f"{where}.baby: {entry['class']}.BABY_DIMENSIONS is {m.group(1) if m else None}")
    elif m and die_at != "AbstractCow" and "sizes" not in entry:     # (AbstractCow's are nobody's: both classes below it have their own)
        die(f"{where}: {entry['class']} has BABY_DIMENSIONS ({m.group(1)}) and no `baby`")
    # (An armadillo's: "isScared() ? 0 : 32" - the head of one that hides does not turn at all: Game::self_of.)
    if ("max_head_y" in entry) != ("getMaxHeadYRot" in methods) or (
            "max_head_y" in entry and methods["getMaxHeadYRot"] != ["if (!this.isScared()) goto L9;", "return 0;"]
            and methods["getMaxHeadYRot"] != [f"return {entry['max_head_y']};"]):
        die(f"{where}.max_head_y: {entry['class']}.getMaxHeadYRot reads {methods.get('getMaxHeadYRot')}")
    says("head_rot_speed", "getHeadRotSpeed", f"return {entry.get('head_rot_speed')};")
    # AgeableMob.canBeABaby, where a class of it says no: whatever its age is, it is never a young one (Game::can_be_baby).
    if "canBeABaby" in methods and die_at != "AgeableMob" and first("canBeABaby") != "return 0;":
        die(f"{where}: {entry['class']}.canBeABaby reads {methods['canBeABaby']}")
    if ("fall" in entry) != ("getMaxFallDistance" in methods):
        die(f"{where}: `fall` and {entry['class']}.getMaxFallDistance - one is there without the other")
    # isSensitiveToWater: "return 1" - water and rain hurt it (the tail of LivingEntity.aiStep: Game::mob_after).
    if ("water_sensitive" in entry) != ("isSensitiveToWater" in methods) or (
            "water_sensitive" in entry and (not entry["water_sensitive"] or first("isSensitiveToWater") != "return 1;")):
        die(f"{where}.water_sensitive: {entry['class']}.isSensitiveToWater reads {methods.get('isSensitiveToWater')}")
    # (A silverfish's: a host of an infested block below is worth ten - Game::walk_target_value - and the rest Monster's.)
    if entry.get("walk_value") == "silverfish" and methods.get("getWalkTargetValue", [])[:2] != [
            "if (!InfestedBlock.isCompatibleHostBlock(level.getBlockState(pos.below()))) goto L19;", "return 10.0f;"]:
        die(f"{where}.walk_value: {entry['class']}.getWalkTargetValue reads {methods.get('getWalkTargetValue')}")
    # (A giant's: the light, as a monster's is the dark.)
    if entry.get("walk_value") == "giant" and methods.get("getWalkTargetValue") != ["return level.getPathfindingCostFromLightLevels(pos);"]:
        die(f"{where}.walk_value: {entry['class']}.getWalkTargetValue reads {methods.get('getWalkTargetValue')}")
    if entry.get("walk_value") == "none" and first("getWalkTargetValue") != "return 0;":    # (a creaking's, a Monster to whom dark is nothing)
        die(f"{where}.walk_value: {entry['class']}.getWalkTargetValue reads {methods.get('getWalkTargetValue')}")
    # (A hoglin's: near what repels it less than nothing, on crimson nylium ten, else nought - Goals::walk_value,
    # Game::walk_target_value.)
    if entry.get("walk_value") == "hoglin" and methods.get("getWalkTargetValue", [])[:2] != [
            "if (!HoglinAi.isPosNearNearestRepellent(this, pos)) goto L11;", "return -1.0f;"]:
        die(f"{where}.walk_value: {entry['class']}.getWalkTargetValue reads {methods.get('getWalkTargetValue')}")
    # (A strider's: lava ten; else, of one that is in lava, less than anything - Goals::walk_value - and nought.)
    if entry.get("walk_value") == "strider" and methods.get("getWalkTargetValue", [])[:2] != [
            "if (!level.getBlockState(pos).getFluidState().is(FluidTags.LAVA)) goto L23;", "return 10.0f;"]:
        die(f"{where}.walk_value: {entry['class']}.getWalkTargetValue reads {methods.get('getWalkTargetValue')}")
    nav = NAVIGATIONS.get(entry.get("nav", ""))
    handed = "this, this, level" if nav in INNER_NAVIGATIONS else "this, level"
    made, says = methods.get("createNavigation", []), {}
    if len(made) > 1 and (m := re.fullmatch(r"(\w+) = (new .*;)", made[0])) and made[-1] == f"return {m.group(1)};":
        # (One that is told something before it is handed over.)
        for line in made[1:-1]:
            told = re.fullmatch(rf"{m.group(1)}\.(\w+)\(([\d.]+)f?\);", line)
            if told and told.group(1) in ("setCanFloat", "setCanOpenDoors") and told.group(2) in "01":
                if told.group(2) == "1":
                    says[{"setCanFloat": "float", "setCanOpenDoors": "open_doors"}[told.group(1)]] = True
            elif told and told.group(1) == "setRequiredPathLength":
                says["path_length"] = float(told.group(2))
            else:
                die(f"{where}.nav_says: {entry['class']}.createNavigation says {line!r}")
        made = [f"return {m.group(2)}"]
    if ("nav" in entry) != ("createNavigation" in methods) or (nav and made != [f"return new {nav}({handed});"]):
        die(f"{where}.nav: {entry['class']}.createNavigation reads {methods.get('createNavigation')}")
    if says != entry.get("nav_says", {}) or "open_doors" in says:
        die(f"{where}.nav_says: {entry['class']}.createNavigation tells its navigation {says}")
    # The control its constructor makes in the place of Mob's.
    def control(field: str, smooth: str, own: str) -> str | None:
        """The numbers the control in `field` is made with where it is a `smooth` one, or `own`, a class of that; else None."""
        made = re.search(rf"^    this\.{field} = new ([\w$]+)\((.*)\);$", text, re.M)
        if (own in entry) != bool(made and made.group(1) == entry.get(own)):
            die(f"{where}.{own}: {entry['class']} makes a {made.group(1) if made else 'Mob'}'s")
        if made and made.group(1) not in (smooth, entry.get(own), *OWN_CONTROLS) and not entry.get("hooks"):
            die(f"{where}: {entry['class']} makes a {made.group(1)}, and has no hooks: who ticks it?")
        if own in entry:
            body = pseudo.pseudo(mcgen.javap_text(version, mcgen.JAVAP_CODE, [entry["class"].rsplit(".", 1)[0] + "." + entry[own]]),
                                 None, fields=False)
            if not re.search(rf" extends {smooth}\b", body.splitlines()[0]):
                return None
            made = re.search(r"^    super(\()(.*)\);$", body, re.M)
        elif not made or made.group(1) != smooth:
            return None
        return made.group(2).split(", ", 1)[1] if ", " in made.group(2) else ""
    said = None
    if "smooth_swim" in entry:
        turn_x, turn_y, wet, dry, gravity = entry["smooth_swim"]
        number = lambda v: str(int(v)) if v in (0.0, 1.0, 2.0) else f"{v!r}f"     # noqa: E731 (as pseudo prints a float)
        said = f"{turn_x}, {turn_y}, {number(wet)}, {number(dry)}, {int(gravity)}"
    if (swims := control("moveControl", "SmoothSwimmingMoveControl", "move_control")) != said:
        die(f"{where}.smooth_swim: {entry['class']} makes a SmoothSwimmingMoveControl({swims})")
    # (Of the numbers of an inner class's super call only those of its own constructor are read: "super(axolotl, maxYRotFromCenter)".)
    looks = control("lookControl", "SmoothSwimmingLookControl", "look_control")
    if (looks is not None) != ("smooth_look" in entry) or (looks is not None and looks != str(entry["smooth_look"]) and not (
            "look_control" in entry and looks == "maxYRotFromCenter"
            and re.search(rf"^    this\.lookControl = new [\w$]+\(.*, {entry['smooth_look']}\);$", text, re.M))):
        die(f"{where}.smooth_look: {entry['class']} makes a SmoothSwimmingLookControl({looks})")
    flies = re.search(r"^    this\.moveControl = new FlyingMoveControl\(this, (\d+), ([01])\);$", text, re.M)
    if (flies and (int(flies.group(1)), flies.group(2) == "1")) != entry.get("fly_control") and die_at != "HappyGhast":
        # (A happy ghast makes one as it comes to be a baby, not in its constructor: its own code's.)
        die(f"{where}.fly_control: {entry['class']} makes a FlyingMoveControl{flies.groups() if flies else None}")
    if [int(n) for n in re.findall(r"^    this\.\w+\.setInterval\((\d+)\);$", text, re.M)] != [entry[k] for k in ("stroll_interval",) if k in entry]:
        die(f"{where}.stroll_interval: {entry['class']} says setInterval, or does not")
    if "variants" in entry and "DATA_VARIANT_ID" not in text:
        die(f"{where}.variants: {entry['class']} has no DATA_VARIANT_ID")
    shots = (first("getHardAttackInterval"), first("getAttackInterval"))
    if ("bow" in entry) != bool(methods.get("getHardAttackInterval") or methods.get("getAttackInterval")) or (
            "bow" in entry and shots != tuple(f"return {n};" for n in entry["bow"])):
        die(f"{where}.bow: {entry['class']}.getHardAttackInterval, getAttackInterval read {shots}")
    body = " ".join(methods.get("getArrow", []))
    effect = re.search(r"\.addEffect\(new MobEffectInstance\(MobEffects\.(\w+), (\d+)\)\);", body)
    fire = re.search(r"\.igniteForSeconds\(([\d.]+)f\);", body)
    said = ("fire", float(fire.group(1))) if fire else (effect.group(1).lower(), int(effect.group(2))) if effect else None
    if entry.get("arrow") != said or (effect and fire):
        die(f"{where}.arrow: {entry['class']}.getArrow reads {body!r}")


def _mob_rows(version: str, die_at: str, entry: dict) -> list[tuple]:
    """The goals of a class as its registerGoals adds them, held to the entry: (selector, priority, class, kind's params)."""
    methods = _methods(version, entry["class"])
    declared = {name for name in methods if not name.startswith(("lambda$", "access$"))}
    if declared != set(entry["declares"]):
        die(f"gen_mobs.PORTED_MOBS[{die_at}] does not name the methods {entry['class']} declares:\n"
            f"       new in the jar: {sorted(declared - set(entry['declares']))}\n"
            f"       gone from it:   {sorted(set(entry['declares']) - declared)}\n"
            "       read them (mcgen.py pseudo), then enter each with a word")
    for name, word in entry["declares"].items():
        if not (word in ("ported", "engine", "elsewhere", "client") or word.startswith("left out: ")):
            die(f"gen_mobs.PORTED_MOBS[{die_at}].declares[{name}]: '{word}' is no word for what was done about a method")
    for name, body in entry.get("lambdas", {}).items():
        if methods.get(name) != (body if isinstance(body, list) else [body]):
            die(f"{entry['class']}.{name} reads {methods.get(name)}, gen_mobs.PORTED_MOBS[{die_at}] has {body!r}")
    # A class whose goals are left out - emit looks that no type that thinks has them.
    if entry["declares"].get("registerGoals", "").startswith("left out"):
        if entry.get("goals"):
            die(f"gen_mobs.PORTED_MOBS[{die_at}]: its registerGoals is left out, and goals are entered")
        _check_facts(version, die_at, entry, methods)
        return []
    read = []
    kept: dict[str, tuple] = {}     # a goal the class keeps in a field: the field -> (its class, its arguments)
    classes: list[str] = []         # "new Class[1][0] = ZombifiedPiglin.class;": the array the next call is given
    own_class: list[str] = []       # "new Class[1][0] = this.getClass();": the array the next constructor is given

    # The classes a call may reach, the class itself first and then those above it as a "super." call reaches them
    # (each entered too): "super.registerGoals()" reads the next one's, "this.addBehaviourGoals()" the nearest to the
    # class that declares it.
    chain = [(entry["class"], _goal_methods(version, die_at))]

    def above(level: int) -> int:
        if level + 1 == len(chain):
            cls = chain[level][0]
            text = pseudo.pseudo(mcgen.javap_text(version, mcgen.JAVAP_CODE, [cls]), None, fields=False)
            up = re.search(r" extends (\w+)", text.splitlines()[0])
            if not up or up.group(1) not in PORTED_MOBS:
                die(f"{cls} calls a method of its superclass, which gen_mobs.PORTED_MOBS does not have")
            chain.append((PORTED_MOBS[up.group(1)]["class"], _goal_methods(version, up.group(1))))
        return level + 1

    def lines_of(method: str, start: int = 0) -> None:
        level = next((i for i in range(start, len(chain)) if method in chain[i][1]), None)
        if level is None:
            return
        for line in chain[level][1][method]:
            if line == f"super.{method}();":
                lines_of(method, above(level))
                continue
            if m := re.fullmatch(r"this\.(\w+) = new ([\w$]+)\(this(?:, (.*))?\);", line):
                kept[m.group(1)] = (m.group(2), m.group(3) or "")
                continue
            if (m := re.fullmatch(r"this\.(goal|target)Selector\.addGoal\((\d+), this\.(\w+)\);", line)) and m.group(3) in kept:
                read.append((m.group(1), int(m.group(2)), *kept[m.group(3)]))
                continue
            if m := re.fullmatch(r"new Class\[\d+\]\[\d+\] = (\w+)\.class;", line):
                classes.append(m.group(1))
                continue
            if line == "new Class[1][0] = this.getClass();":    # (a shulker's: whom its HurtByTargetGoal lets be)
                own_class[:] = ["this.getClass()"]
                continue
            if (m := re.fullmatch(r"this\.(\w+)\(\);", line)) and any(m.group(1) in c for _, c in chain):    # (addBehaviourGoals)
                lines_of(m.group(1))
                continue
            m = re.fullmatch(r"this\.(goal|target)Selector\.addGoal\((\d+), new ([\w$]+)\(this(?:, (.*?))?\)"
                             r"(\.setAlertOthers\(new Class\[\d+\]\))?\);", line)
            if not m:
                die(f"{entry['class']}.registerGoals has a line gen_mobs cannot read: {line}")
            args = m.group(4) or ""
            if own_class:
                if args != "new Class[1]":
                    die(f"{entry['class']}.registerGoals: an array of its own class, and a goal that is not given it: {line}")
                args = "this.getClass()"
                del own_class[:]
            elif args == "new Class[1]" and classes:     # ("new HurtByTargetGoal(this, Raider.class)": its array is made first)
                args = f"{classes.pop(0)}.class"
            if m.group(5):
                args += f" .setAlertOthers({', '.join(classes)})"
                del classes[:]
            read.append((m.group(1), int(m.group(2)), m.group(3), args))

    if "registers" in entry:
        # (A registerGoals that is more than addGoal after addGoal - a goal in a local, a flag set on one, a loop -: its lines as they
        # stand, and the goals as somebody read them out of them.)
        if methods.get("registerGoals") != entry["registers"]:
            die(f"gen_mobs.PORTED_MOBS[{die_at}].registers: {entry['class']}.registerGoals reads {methods.get('registerGoals')}")
        read = [(sel, prio, cls, args) for sel, prio, cls, args, _ in entry.get("goals", [])]
    elif "registerGoals" not in methods and "addBehaviourGoals" in methods:
        # (A class that declares only what registerGoals above it calls - ZombifiedPiglin: Zombie's, with its own
        # addBehaviourGoals in the place of Zombie's.)
        lines_of("registerGoals", above(0))
    else:
        lines_of("registerGoals")
    _check_facts(version, die_at, entry, methods)
    entered = [(sel, prio, cls, args) for sel, prio, cls, args, _ in entry.get("goals", [])]
    if read != entered:
        diff = next((f"{a} in the jar, {b} entered" for a, b in zip(read + [None] * len(entered), entered + [None] * len(read)) if a != b), "")
        die(f"gen_mobs.PORTED_MOBS[{die_at}].goals are not the goals {entry['class']}.registerGoals adds: {diff}")
    # The goals it keeps in fields and adds as it lives: each as its constructor makes it.
    if entry.get("late"):
        ctor = pseudo.pseudo(mcgen.javap_text(version, mcgen.JAVAP_CODE, [entry["class"]]), None, fields=False)
        for sel, prio, cls, args, _, field in entry["late"]:
            if field.endswith("()"):    # (kept in no field: the method that adds it makes it - a rabbit's setVariant)
                given, alerts, _ = args.partition(" .setAlertOthers(")
                line = (f"this.{sel}Selector.addGoal({prio}, new {cls}(this{given and ', ' + given})"
                        f"{'.setAlertOthers(new Class[0])' if alerts else ''});")
                if line not in methods.get(field[:-2], []):
                    die(f"gen_mobs.PORTED_MOBS[{die_at}].late: {entry['class']}.{field} has no line '{line}'")
                continue
            if f"this.{field} = new {cls}(this{args and ', ' + args});" not in ctor:
                die(f"gen_mobs.PORTED_MOBS[{die_at}].late: {entry['class']} does not make its {field} as 'new {cls}(this, {args})'")
    return entry.get("goals", [])


def _check_goals(version: str) -> None:
    for name, kind in GOALS.items():
        if "left_out" in kind:
            continue
        declared: set[str] = set()
        flags = ""
        classes = [c if c.startswith("net.") else GOAL + c for c in kind["digest"]]
        for cls, digest in zip(classes, kind["digest"].values()):
            now = _digest(version, cls)
            if now != digest:
                die(f"{cls} is not the class its goal was ported from (its bytecode reads {now}, gen_mobs.GOALS has "
                    f"{digest}):\n       read it again (mcgen.py pseudo {cls}), port what changed, then enter {now}")
            methods = _methods(version, cls)
            declared |= set(methods) & set(GOAL_METHODS)
            # (Goal.setFlags clears what was set before it: the constructor of the class itself, which is named first, has the last
            # word, and one above it only where it says nothing.)
            found = re.findall(r"setFlags\(EnumSet\.of\(([^)]*)\)\)",
                               pseudo.pseudo(mcgen.javap_text(version, mcgen.JAVAP_CODE, [cls]), None, fields=False))
            flags = flags or " ".join(sorted({f.split(".")[-1] for call in found for f in call.split(", ")},
                                             key=["MOVE", "LOOK", "JUMP", "TARGET"].index))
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


def _sound_sets(data, registry: str, sound_ids: dict, own: list[str]) -> tuple[list[tuple], int, bool]:
    """The sets of a registry of sound variants, in the order of its ids: (the rows, the classic one's id, whether a
    variant has a set for the grown and one for the young - then two rows a variant, the grown one's first). `own`: the
    sounds of a set that no other animal has (a class's `own_sounds`), which its family's own table is for."""
    names = data.entries(registry)
    rows, young = [], None
    for name in names:
        v = json.loads(data.zip.read(f"data/minecraft/{registry}/{name.split(':', 1)[1]}.json"))
        sets = [v["adult_sounds"], v["baby_sounds"]] if "adult_sounds" in v else [v]
        if ("adult_sounds" in v and set(v) != {"adult_sounds", "baby_sounds"}) or young not in (None, len(sets) == 2):
            die(f"{registry}/{name}: not the sounds gen_mobs knows a variant to have ({sorted(v)})")
        young = len(sets) == 2
        for one in sets:
            # (A cat is not heard to step by its variant: gen_steps has what its class says.)
            if not {*SOUND_KEYS[:3], *own} <= set(one) <= {*SOUND_KEYS, *own}:
                die(f"{registry}/{name}: a sound set of {sorted(one)}")
            rows.append(tuple(sound_ids[one[k]] if k in one else None for k in SOUND_KEYS))
    if "minecraft:classic" not in names:
        die(f"{registry}: no classic variant (what an entity is made with)")
    return rows, names.index("minecraft:classic"), bool(young)


def _climates(data, biome_tags: dict, biome_count: int, registries: tuple = ("cow_variant", "pig_variant", "chicken_variant"),
              by_tag: dict = VARIANT_BIOMES) -> tuple[list[int], dict[str, int]]:
    """Which of a farm animal's variants a biome gives it - 0 temperate, 1 warm, 2 cold - and the ids of those in
    the three registries (which must agree: one table serves the cow, the pig and the chicken). Of a frog the same,
    of its own registry and by its own tags."""
    ids = None
    for registry in registries:
        names = data.entries(registry)
        for name in names:
            short = name.split(":", 1)[1]
            v = json.loads(data.zip.read(f"data/minecraft/{registry}/{short}.json"))
            want = [{"priority": 0}] if short == "temperate" else \
                [{"condition": {"type": "minecraft:biome", "biomes": by_tag.get(short)}, "priority": 1}]
            if v.get("spawn_conditions") != want:
                die(f"{registry}/{short}: spawns where {v.get('spawn_conditions')} - VariantUtils.selectVariantToSpawn "
                    "is ported for a temperate variant anywhere and a warm and a cold one by a biome tag (gen_mobs._climates)")
        here = {short: names.index("minecraft:" + short) for short in ("temperate", "warm", "cold")}
        if len(names) != 3 or (ids is not None and here != ids):
            die(f"{registry}: its variants are not the three - of a farm animal, in the order of the others' ({names})")
        ids = here
    climate = [0] * biome_count
    for which, (short, tag) in enumerate(by_tag.items(), start=1):
        for biome in biome_tags[tag[1:]]:
            if climate[biome]:
                die(f"a biome is in both {list(by_tag.values())}: which variant spawns there is a draw nobody ported")
            climate[biome] = which
    return climate, ids


def _villagers(version: str, biome_names: list[str], types: dict[str, dict]) -> list[int]:
    """Which villager a biome has (VillagerType.byBiome: "BY_BIOME.get(biome)", else VillagerData.DEFAULT_TYPE), by worldgen/biome's id."""
    package = "net.minecraft.world.entity.npc.villager."
    text = pseudo.pseudo(mcgen.javap_text(version, mcgen.JAVAP_CODE, [package + "VillagerType"]), None, fields=False)
    default = re.search(r"getstatic .*// Field net/minecraft/world/entity/npc/villager/VillagerType\.(\w+):.*\n.*putstatic .*// Field DEFAULT_TYPE:",
                        mcgen.javap_text(version, mcgen.JAVAP_CODE, [package + "VillagerData"]))
    if not default or "return biome.unwrapKey().map(&Map.get[BY_BIOME]).orElse(VillagerData.DEFAULT_TYPE);" not in text:
        die("VillagerType.byBiome is not what it was: a villager is no longer of its biome's kind, or plains (gen_mobs._villagers)")
    kind = lambda name: types[f"minecraft:{name.lower()}"]["protocol_id"]
    out = [kind(default.group(1))] * len(biome_names)
    puts = re.findall(r"map\.put\(Biomes\.(\w+), (\w+)\);", text)
    if len(puts) != text.count("map.put(") or not puts:
        die("VillagerType.BY_BIOME is filled in a way that is not read (gen_mobs._villagers)")
    for biome, name in puts:
        out[biome_names.index(f"minecraft:{biome.lower()}")] = kind(name)
    return out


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
         data, biome_tags: dict, components_of) -> dict:
    """`fluid_tags`, `block_tags`, `item_tags`, `biome_tags`: the tags of fluids, blocks, items and biomes, flattened to
    ids (a biome's: its place among the names, sorted). `data`: the jar's data (gen.VanillaData). `components_of`: the
    components an item has by default, by its name."""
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
    if dict(calls["Creaking"]["setTransient"]) != HEART_BOUND:
        die(f"Creaking.setTransient sets other maluses than gen_mobs.HEART_BOUND has: {calls['Creaking']['setTransient']}")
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
             "// fence is not jumped at; PathNavigation.trimPath: a node in a cauldron is the cell above it;\n"
             "// Frog.FrogNodeEvaluator: the cell over a lily pad or a big dripleaf is open).\n"
             + "".join(f"inline constexpr unsigned char kWalk{''.join(p.capitalize() for p in tag.split('_'))} = {1 << bit};  // #{tag}\n" for bit, tag in enumerate(WALK_TAGS))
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

    heart_bound = list(rows[row_of[entity_ids["creaking"]]])
    for name, malus in HEART_BOUND.items():
        heart_bound[index[name]] = malus
    o.append("// ...and what each costs a creaking that a creaking heart made (Creaking.setTransient).\n"
             "inline constexpr float kHeartBoundMalus[path::kTypeCount] = {" + ", ".join(cfloat32(m) for m in heart_bound) + "};\n")

    # ---- the mob types that think, and their goals as rows
    _check_goals(version)
    item_ids = {name: e["protocol_id"] for name, e in static_regs["minecraft:item"]["entries"].items()}
    sound_ids = {name: e["protocol_id"] for name, e in static_regs["minecraft:sound_event"]["entries"].items()}
    categories = {c["serialized"]: c for c in game["enums"]["net.minecraft.world.entity.MobCategory"]}
    kinds = list(GOALS)
    rows_by_class = {name: _mob_rows(version, name, entry) for name, entry in PORTED_MOBS.items()}
    class_names = list(PORTED_MOBS)
    if len(class_names) > CLASS_WORDS * 64:
        die(f"gen_mobs.PORTED_MOBS has {len(class_names)} classes and gen::mobs::ClassMask is {CLASS_WORDS} words: gen_mobs.CLASS_WORDS")
    colors = [c["serialized"] for c in game["enums"]["net.minecraft.world.item.DyeColor"]]
    if len(colors) != 16 or [c["id"] for c in game["enums"]["net.minecraft.world.item.DyeColor"]] != list(range(16)):
        die("DyeColor is not sixteen colours by id: a sheep keeps its wool's in four bits")
    biome_names = data.entries("worldgen/biome")
    climate, climate_ids = _climates(data, biome_tags, len(biome_names))
    frog_climate, frog_ids = _climates(data, biome_tags, len(biome_names), ("frog_variant",), FROG_BIOMES)
    frog_of = [frog_ids[("temperate", "warm", "cold")[c]] for c in frog_climate]
    villager_of = _villagers(version, biome_names, static_regs["minecraft:villager_type"]["entries"])
    # Where TryFindLandNearLiquid is given FluidTags.FROG_TRIES_TO_FIND_LAND_NEAR - of the fluids water, and not
    # flowing water - the port asks for a source.
    if fluid_tags.get("minecraft:frog_tries_to_find_land_near") != [static_regs["minecraft:fluid"]["entries"]["minecraft:water"]["protocol_id"]]:
        die("the fluid tag #frog_tries_to_find_land_near is not minecraft:water alone: server/mobs/behaviors_water.cpp asks "
            "world::holds_water_source for it")
    # ...and where TryFindLiquidGoal and TryFindLiquid are given a dolphin's and an axolotl's (goals_water.cpp, behaviors_water.cpp).
    for tag in ("dolphin_tries_to_find", "axolotl_tries_to_find"):
        if fluid_tags.get(f"minecraft:{tag}") != fluid_tags["minecraft:frog_tries_to_find_land_near"]:
            die(f"the fluid tag #{tag} is not minecraft:water alone: TryFindLiquidGoal and TryFindLiquid ask world::holds_water_source for it")
    dye_mix = _dye_mix(data, colors)
    if "minecraft:edible_for_sheep" not in block_tags:
        die("the block tag #edible_for_sheep is gone: EatBlockGoal asked it - read it again")
    edible = sorted(block_tags["minecraft:edible_for_sheep"])
    # Strider.tick asks #strider_warm_blocks of the block it is in and of the one it is on; the port asks for lava (strider_before).
    if list(block_tags.get("minecraft:strider_warm_blocks", ())) != [block_ids["minecraft:lava"]["protocol_id"]]:
        die("the block tag #strider_warm_blocks is no longer lava alone: server/mobs/mob_strider.cpp asks world::holds_lava for it")
    holdable = sorted(block_tags["minecraft:enderman_holdable"])
    no_teleport = sorted(block_tags["minecraft:enderman_does_not_teleport_to"])
    shulker_no_teleport = sorted(block_tags["minecraft:shulker_does_not_teleport_to"])
    repellents = sorted(block_tags.get("minecraft:hoglin_repellents") or die("the block tag #hoglin_repellents is gone (HoglinSpecificSensor)"))
    diggable = sorted(block_tags.get("minecraft:sniffer_diggable_block") or die("the block tag #sniffer_diggable_block is gone"))
    cures = sorted(block_tags.get("minecraft:speeds_up_zombie_villager_curing")
                   or die("the block tag #speeds_up_zombie_villager_curing is gone (ZombieVillager.getConversionProgress)"))
    snaps_horn = sorted(block_tags.get("minecraft:snaps_goat_horn")
                        or die("the block tag #snaps_goat_horn is gone: RamTarget.hasRammedHornBreakingBlock asked it"))
    # EnderDragon.checkWalls: what it flies through, and what it cannot take away.
    dragon_transparent, dragon_immune = (sorted(block_tags.get(f"minecraft:{tag}") or die(f"the block tag #{tag} is gone: EnderDragon.checkWalls asked it"))
                                         for tag in ("dragon_transparent", "dragon_immune"))
    # Goat.createHorn draws one of a tag's instruments (Registry.getRandomElementOf): their order is the tag's.
    instruments = {name: i for i, name in enumerate(data.entries("instrument"))}
    horns = [gen_mining.flatten_ordered(data.tags("instrument"), instruments, f"#minecraft:{tag}", "gen_mobs, Goat.createHorn")
             for tag in ("regular_goat_horns", "screaming_goat_horns")]
    if not all(horns):
        die("a tag of goat horns is empty: Goat.createHorn makes a horn of no instrument then - mob_goat.cpp draws of one that is not")
    disguise = sorted(item_tags.get("minecraft:gaze_disguise_equipment") or die("the item tag #gaze_disguise_equipment is gone"))
    unlockable = data.tags("entity_type").get("minecraft:cannot_be_age_locked")
    if not unlockable or any(not isinstance(v, str) or v.startswith("#") or v.split(":", 1)[1] not in entity_ids for v in unlockable):
        die(f"the entity type tag #cannot_be_age_locked is {unlockable}: gone, or with a tag or a type that is none in it")
    unlockable = sorted(entity_ids[v.split(":", 1)[1]] for v in unlockable)
    sets_of: dict[str, tuple] = {}      # a registry of sound variants -> (its rows, the classic one's id, a set for the young)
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

    # The entity types of a class, by id: whom a goal that names a class is after, avoids, or calls.
    chains = {t["name"].split(":", 1)[1]: t["class"] for t in game["entities"]["types"]}
    interfaces = {t["name"].split(":", 1)[1]: set(t.get("interfaces", ())) for t in game["entities"]["types"]}
    # IronGolem.doPush(entity): "entity instanceof Enemy && !(entity instanceof Creeper)" - of whatever it pushes. Every
    # type whose class implements Enemy is a Mob: the same types as its target row's of Mob.class.
    if any("Mob" not in chain for name, chain in chains.items() if "Enemy" in interfaces[name]):
        die("a type that is an Enemy and no Mob: IronGolem.doPush asks of any entity - read gen::mobs::kGolemPushes' users")
    golem_pushes = sorted(entity_ids[n] for n, chain in chains.items() if "Enemy" in interfaces[n] and "Creeper" not in chain)
    type_runs: dict[tuple, tuple] = {}
    type_ids: list[int] = []

    def type_list(members: list[str]) -> tuple[int, int]:
        key = tuple(sorted(entity_ids[m] for m in members))
        if key not in type_runs:
            type_runs[key] = (len(type_ids), len(key))
            type_ids.extend(key)
        return type_runs[key]

    def tagged_types(tag: str, who: str) -> list[str]:
        """The entity types of an entity type tag, its tags within it flattened."""
        tags = data.tags("entity_type")
        out: list[str] = []

        def walk(name: str) -> None:
            values = tags.get("minecraft:" + name)
            if not values:
                die(f"{who}: the entity type tag #{name} is gone")
            for v in values:
                if not isinstance(v, str):
                    die(f"{who}: #{name} has an entry that is no name ({v!r})")
                if v.startswith("#"):
                    walk(v[1:].split(":", 1)[1])
                elif v.split(":", 1)[1] not in out:
                    out.append(v.split(":", 1)[1])
        walk(tag)
        return out

    def of_class(cls: str, who: str) -> list[str]:
        members = [name for name, chain in chains.items() if cls in chain]
        if not members:
            die(f"{who}: no entity type is a {cls}")
        return members

    raiders = sorted(entity_ids[n] for n in of_class("Raider", "a HurtByTargetGoal of Raider.class"))
    zombies = sorted(entity_ids[n] for n in of_class("Zombie", "Zombie.killedEntity"))
    tamables = sorted(entity_ids[n] for n in of_class("TamableAnimal", "TamableAnimal"))
    illagers = sorted(entity_ids[n] for n in of_class("AbstractIllager", "AbstractIllager.considersEntityAsAlly"))
    if illagers != sorted(entity_ids[n] for n in tagged_types("illager_friends", "AbstractIllager.considersEntityAsAlly")):
        die("the entity type tag #illager_friends is not the types of class AbstractIllager any more: Game::can_target asks "
            "only of an illager whether the other is its friend, where friends that are none would ask it of them too")
    # Whom an item that says so fits (Equippable.canBeEquippedBy: allowed_entities), of the ones that do not fit
    # everybody: a saddle, a harness, the armour of animals. (The rest of the component is world::ItemInfo's.)
    wearers: list[tuple] = []
    for name in item_ids:
        equippable = components_of(name).get("minecraft:equippable")
        if equippable is None:
            continue
        if not equippable.get("dispensable", True):
            die(f"{name}: a dispenser puts it on nobody (EQUIPPABLE.dispensable) - item::dispensable says yes of every item's own")
        allowed = equippable.get("allowed_entities")
        if allowed is None:
            continue
        fits: list[str] = []
        for v in [allowed] if isinstance(allowed, str) else allowed:
            fits += tagged_types(v[1:].split(":", 1)[1], name) if v.startswith("#") else [v.split(":", 1)[1]]
        wearers.append((item_ids[name], *type_list(sorted(set(fits))), name.split(":", 1)[1]))
    if not any(name == "saddle" for *_, name in wearers):
        die("no saddle among the items that say whom they fit: read Equippable.canBeEquippedBy again")
    wearers.sort()
    # What a class makes of an item it finds (server/mobs/pickup.cpp): the tag an AbstractSkeleton would rather hold
    # (getPreferredWeaponType), the one it leaves lie (wantsToPickUp) and the one a WitherSkeleton does (canHoldItem) - and the
    # one a young zombie does that rides (Zombie.canHoldItem).
    picks = {}
    for tag in ("skeleton_preferred_weapons", "spears", "wither_skeleton_disliked_weapons", "eggs"):
        if not item_tags.get("minecraft:" + tag):
            die(f"the item tag #{tag} is gone: a mob asked it of what it picks up - read AbstractSkeleton, WitherSkeleton and "
                "Zombie again")
        picks[tag] = ", ".join(str(i) for i in sorted(item_tags["minecraft:" + tag]))

    # SuspiciousEffectHolder.tryGet(item): the block an item is of, if that is one - a FlowerBlock (no item is one by itself) - and
    # what a stew of it does. Each has one effect (FlowerBlock.makeEffectList).
    stew_flowers = []
    for name, block in game["blocks"].items():
        if "SuspiciousEffectHolder" not in block.get("interfaces", ()) or not block.get("item"):
            continue
        effects = block["fields"].get("suspiciousStewEffects")
        if "FlowerBlock" not in block["class"] or not effects or len(effects) != 1:
            die(f"{name} is a SuspiciousEffectHolder of {effects}: Game::mob_interact_shared knows a flower with one effect")
        stew_flowers.append((item_ids[block["item"]], effects[0]["id"], effects[0]["duration"], name.split(":", 1)[1]))
    if not stew_flowers:
        die("no block is a SuspiciousEffectHolder: read MushroomCow.getEffectsFromItemStack again")
    stew_effect_ids = static_regs["minecraft:mob_effect"]["entries"]
    stew_flowers = [(i, stew_effect_ids[e]["protocol_id"], d, n) for i, e, d, n in sorted(stew_flowers)]

    # EntityTypeTags.FROG_FOOD, of which Frog.canEat asks - and of a cube (AbstractCubeMob) that it be of size one
    # (Game::frog_eats).
    frog_eats = sorted(entity_ids[name] for name in tagged_types("frog_food", "a frog"))

    burns = data.tags("entity_type").get("minecraft:burn_in_daylight")
    if not burns or any(not isinstance(v, str) or v.startswith("#") for v in burns):
        die(f"the entity type tag #burn_in_daylight is {burns}: gone, or with a tag in it (Mob.aiStep asks it: burnUndead)")
    burns = {v.split(":", 1)[1] for v in burns}
    igniters = item_tags.get("minecraft:creeper_igniters")
    if not igniters:
        die("the item tag #creeper_igniters is gone: Creeper.mobInteract asked it - read it again")
    calm = data.tags("entity_type").get("minecraft:no_anger_from_wind_charge")
    if not calm or any(not isinstance(v, str) or v.startswith("#") or v.split(":", 1)[1] not in entity_ids for v in calm):
        die(f"the entity type tag #no_anger_from_wind_charge is {calm}: gone, or with a tag in it (resolveMobResponsibleForDamage)")
    calm = sorted(entity_ids[v.split(":", 1)[1]] for v in calm)
    # EnvironmentAttributes.MONSTERS_BURN: false where a dimension says nothing, and the day's timeline says "or
    # true" for a part of it - from one keyframe to the other, round the end of the day.
    day = json.loads(data.zip.read("data/minecraft/timeline/day.json"))
    track = day["tracks"].get("minecraft:gameplay/monsters_burn")
    if (day.get("period_ticks") != 24000 or day.get("clock") != "minecraft:overworld" or not track or track.get("modifier") != "or"
            or [k["value"] for k in track["keyframes"]] != [False, True]):
        die(f"timeline/day.json: gameplay/monsters_burn is {track} - Game::monsters_burn knows a day of 24000 ticks with "
            "the sun gone at one keyframe and back at the other")
    burn_until, burn_from = (k["ticks"] for k in track["keyframes"])
    if any("minecraft:gameplay/monsters_burn" in json.loads(data.zip.read(n)).get("attributes", {})
           for n in data.names if n.startswith("data/minecraft/dimension_type/")):
        die("a dimension type says gameplay/monsters_burn of itself: Game::monsters_burn asks the day alone")

    # EnvironmentAttributes.SNOW_GOLEM_MELTS (SnowGolem.aiStep): false where nothing says otherwise; a dimension type
    # says it of itself (dimension::Type::snow_golem_melts, gen.py), a biome overrides that - asked of the biome of the
    # cell of four blocks the golem is in (no interpolator: getNoiseBiomeAtPosition). Every biome that says it says
    # yes; no timeline says anything.
    melts_key = "minecraft:gameplay/snow_golem_melts"
    melt_biomes = []
    for i, biome in enumerate(biome_names):
        said = json.loads(data.zip.read(f"data/minecraft/worldgen/biome/{biome.split(':', 1)[1]}.json")).get("attributes", {})
        if melts_key in said and said[melts_key] is not True:
            die(f"biome {biome}: gameplay/snow_golem_melts is {said[melts_key]!r} - Game::snow_golem_melts knows biomes that say yes")
        if said.get(melts_key):
            melt_biomes.append(i)
    if not melt_biomes or any(melts_key.encode() in data.zip.read(n) for n in data.names if n.startswith("data/minecraft/timeline/")):
        die("gameplay/snow_golem_melts: no biome says it, or a timeline does - read EnvironmentAttributeSystem again")

    named_selectors = list(dict.fromkeys(list(SELECTORS.values())[SELECTORS_HERE:]))

    def row_of(t: dict, prio: int, cls: str, params: dict, args: str) -> str:
        """A goal as a GoalRow: what its constructor was given, by kind (`args`: the same as the jar's text)."""
        short = t["name"].split(":", 1)[1]
        kind = GOALS.get(cls)
        if kind is None:
            die(f"{cls} is a goal of {t['name']} and no kind of gen_mobs.GOALS")
        its, cls = cls, kind.get("as", cls)     # (a class of another goal that is given what that is: its row is filled as that one's)
        # (`flags` of a goal: what its class sets on it behind its constructor - "goal.setFlags(..)", held by `registers`.)
        flag_bits = sum({"MOVE": 1, "LOOK": 2, "JUMP": 4, "TARGET": 8}[f] for f in params.get("flags", kind.get("flags", "")).split())
        bits = (1 if kind.get("every_tick") else 0) | (2 if "left_out" in kind else 0) | (4 if kind.get("kept") else 0)
        f = [0.0, 0.0, 0.0]
        speed = speed2 = 0.0
        item_first = item_count = type_first = type_count = n = 0
        opts = []
        base = cls if "left_out" in kind else next(iter(kind["digest"])).rsplit(".", 1)[-1]
        melee = "MeleeAttackGoal" in kind.get("digest", {})
        targets = "target.NearestAttackableTargetGoal" in kind.get("digest", {})
        if cls in ("PanicGoal", "TemptGoal", "WaterAvoidingRandomStrollGoal", "RandomStrollGoal", "BreedGoal", "FollowParentGoal",
                   "FleeSunGoal", "RangedBowAttackGoal", "RangedAttackGoal", "MoveTowardsTargetGoal", "MoveBackToVillageGoal",
                   "GolemRandomStrollInVillageGoal", "MoveTowardsRestrictionGoal", "RunAroundLikeCrazyGoal",
                   "AbstractHorse$MountPanicGoal", "LlamaFollowCaravanGoal", "RandomSwimmingGoal", "FollowOwnerGoal",
                   "WaterAvoidingRandomFlyingGoal", "TamableAnimal$TamableAnimalPanicGoal") or melee:
            speed = params["speed"]
        if cls == "FollowOwnerGoal":
            f[0], f[1] = params["start"], params["stop"]    # FollowOwnerGoal(mob, speedModifier, startDistance, stopDistance)
        if cls == "TamableAnimal$TamableAnimalPanicGoal":
            # (mob, speedModifier, panicCausingDamageTypes = PANIC_CAUSES): f[1] is 1 where it is PANIC_ENVIRONMENTAL_CAUSES.
            f[1] = {"PANIC_CAUSES": 0.0, "PANIC_ENVIRONMENTAL_CAUSES": 1.0}[params.get("causes", "PANIC_CAUSES")]
        if cls == "MoveTowardsTargetGoal":
            f[0] = params["within"]     # MoveTowardsTargetGoal(mob, speedModifier, within)
        if cls == "MoveBackToVillageGoal":
            f[0] = float(bool(params["check_no_action"]))     # MoveBackToVillageGoal(mob, speedModifier, checkNoActionTime)
        if cls == "OfferFlowerGoal":
            # getNearestEntity(EntityTypeTags.CANDIDATE_FOR_IRON_GOLEM_GIFT, ...): the types of the tag it asks.
            type_first, type_count = type_list(tagged_types(params["tag"], t["name"]))
        if cls == "LookAtPlayerGoal":
            # LookAtPlayerGoal(mob, lookAtType, lookDistance, probability = 0.02f, onlyHorizontal = false)
            f[0], f[1], f[2] = params["distance"], params.get("probability", 0.02), float(bool(params.get("horizontal")))
            if params.get("of") == "Mob":      # (lookAtType: Player.class, but where it is Mob.class - or one that is a few types)
                opts.append("kOptMobs")
            elif "of" in params:
                type_first, type_count = type_list(of_class(params["of"], t["name"]))
        if cls == "RandomStrollGoal":
            n = params.get("interval", 120)     # RandomStrollGoal(mob, speedModifier, interval = DEFAULT_INTERVAL)
        if cls == "RandomSwimmingGoal":
            n = params["interval"]      # RandomSwimmingGoal(mob, speedModifier, interval)
        if cls == "WaterAvoidingRandomStrollGoal":
            # WaterAvoidingRandomStrollGoal(mob, speedModifier, probability): PROBABILITY, 0.001f, where it is given none.
            f[0] = params.get("probability", 0.001)
        if cls == "TemptGoal":
            item_first, item_count = item_list(params["items"], t["name"])
        if cls == "PanicGoal":
            # PanicGoal(mob, speedModifier, panicCausingDamageTypes): a polar bear's lambda - "bear.isBaby() ?
            # PANIC_CAUSES : PANIC_ENVIRONMENTAL_CAUSES" - is f[0] 1; the tag it is given else, PANIC_CAUSES, is 0.
            f[0] = float(bool(params.get("by_age")))
        if melee and params["follow_unseen"]:
            opts.append("kOptFollowUnseen")
        if targets:
            # NearestAttackableTargetGoal(mob, targetType, randomInterval = 10, mustSee, mustReach = false, selector = null)
            if params["target"] == "Player":
                opts.append("kOptPlayers")
            elif params["target"] == "LivingEntity" and "kinds" not in params:
                opts.append("kOptLiving")
            else:
                members = of_class(params["target"], t["name"])
                # A selector that begins by asking for one of a few classes ("target instanceof Player || target instanceof Squid"): those.
                if "kinds" in params:
                    members = sorted({name for of in params["kinds"] for name in of_class(of, t["name"]) if name in members})
                # A selector that asks no more than what the class of the other implements ("target instanceof Enemy"):
                # the types of the class that do, by what the jar says each type implements (gamedata `interfaces`).
                if "of" in params:
                    members = [name for name in members if params["of"] in interfaces[name]]
                    if not members:
                        die(f"{t['name']}: no entity type is a {params['target']} that implements {params['of']}")
                # ...and that is not of a class it names ("!(target instanceof Creeper)").
                if "not" in params:
                    members = [name for name in members if params["not"] not in chains[name]]
                # ...and a selector that asks for nothing but types it names (a wolf's PREY_SELECTOR: "target.is(EntityTypes.SHEEP)
                # || ..."): those, each of which has to be of the class.
                if "only" in params:
                    if set(params["only"]) - set(members):
                        die(f"{t['name']}: {sorted(set(params['only']) - set(members))} are no {params['target']}")
                    members = list(params["only"])
                type_first, type_count = type_list(members)
            n = params.get("interval", 10)
            opts += ["kOptMustSee"] * bool(params["must_see"]) + ["kOptMustReach"] * bool(params.get("must_reach"))
            # setUnseenMemoryTicks: how long it goes on after one it does not see - sixty ticks, where nobody says otherwise.
            if params.get("memory", 60) not in (60, 300):
                die(f"{t['name']}: setUnseenMemoryTicks({params['memory']}) - goals_target.cpp knows 60 and 300")
            opts += ["kOptLongMemory"] * (params.get("memory", 60) == 300)
        if "target.HurtByTargetGoal" in kind.get("digest", {}):     # (and the classes of it)
            opts.append("kOptMustSee")      # "super(mob, true)"
            # toIgnoreDamage: the classes a hit of which it lets be - its own, of the one goal that names any.
            f[0] = float(bool(params.get("ignores_own")))
            if "ignores" in params:
                if params["ignores"] != "Raider":
                    die(f"{t['name']}: a HurtByTargetGoal that lets {params['ignores']} be - goals_target.cpp knows Raider.class")
                opts.append("kOptIgnoreRaiders")
            # setAlertOthers: whoever is of the mob's own class - or of one below it - but of exactly these.
            if params["alert"]:
                opts.append("kOptAlert")
                type_first, type_count = type_list([name for name in of_class(t["class"][0], t["name"])
                                                    if chains[name][0] not in params.get("but", ())])
            elif "but" in params:
                die(f"{t['name']}: a HurtByTargetGoal that alerts nobody, and classes it does not alert")
        if cls == "ResetUniversalAngerTargetGoal" and args == "1":
            opts.append("kOptAlert")
            type_first, type_count = type_list(of_class(t["class"][0], t["name"]))
        if cls == "AvoidEntityGoal":
            type_first, type_count = type_list(of_class(params["avoid"], t["name"]))
            f[0], speed, speed2 = params["distance"], params["walk"], params["sprint"]
        if cls == "LeapAtTargetGoal":
            f[0] = params["yd"]
        if cls in ("RangedBowAttackGoal", "RangedAttackGoal"):
            # (RangedAttackGoal(mob, speedModifier, attackInterval, attackRadius): its least and its most interval are
            # the one it is given.)
            n, f[0] = params["interval"], params["radius"]
        if "BreakDoorGoal" in kind.get("digest", {}):
            # BreakDoorGoal(mob, validDifficulties): the difficulties of its predicate, a bit each by Difficulty's id, and
            # the ticks a door takes - "Math.max(240, doorBreakTime)", which is -1 where none is given (getDoorBreakTime).
            n = sum(1 << ("PEACEFUL", "EASY", "NORMAL", "HARD").index(d) for d in params["difficulties"])
            f[0] = 240.0
        if "MoveToBlockGoal" in kind.get("digest", {}):
            # MoveToBlockGoal(mob, speedModifier, searchRange, verticalSearchRange) and its classes: goals_blocks.cpp has the
            # range each gives it.
            speed, n = params["speed"], params["levels"]
        if cls == "PatrollingMonster$LongDistancePatrolGoal":
            speed, speed2 = params["speed"], params["leader_speed"]     # (mob, speedModifier, leaderSpeedModifier)
        if cls == "Raider$RaiderMoveThroughVillageGoal":
            speed, n = params["speed"], params["distance"]      # (mob, speedModifier, distanceToPoi)
        if cls == "Raider$HoldGroundAttackGoal":
            f[0] = params["radius"]     # (mob, hostileRadius)
        # ...and what a family's goal is given, by the names it has for it: `fields` {parameter: field of the row}.
        for name, field in kind.get("fields", {}).items():
            if name not in params:
                continue
            value = params[name]
            if field in ("f0", "f1", "f2"):
                f[int(field[1])] = float(value)
            elif field == "speed":
                speed = value
            elif field == "speed2":
                speed2 = value
            elif field == "n":
                n = int(value)
            elif field == "types":      # a class, or the types themselves
                type_first, type_count = type_list(of_class(value, t["name"]) if isinstance(value, str) else list(value))
            elif field == "items":
                item_first, item_count = item_list(value, t["name"])
            else:
                die(f"gen_mobs.GOALS[{its!r}].fields: a row has no {field!r}")
        select = 0
        if "selector" in params:
            word = SELECTORS[params["selector"]]
            if word in named_selectors:
                select = 1 + named_selectors.index(word)
            else:
                opts.append(word)
        return (f"    {{kGoal{goal_id(its)}, {prio}, {flag_bits}, {bits}, {{{', '.join(cfloat32(v) for v in f)}}}, "
                f"{float(speed)!r}, {float(speed2)!r}, {item_first}, {item_count}, {type_first}, {type_count}, {n}, "
                f"{' | '.join(opts) or '0'}, {select}, \"{goal_told(its)}\"}},  // {short}{'' if goal_told(its) else ': ' + its}\n")

    def fields_of(v: str, cls: str) -> str:
        return pseudo.pseudo(mcgen.javap_text(v, mcgen.JAVAP_CODE, [cls]), None, fields=True)

    if any(not w.startswith("kSelect") or not w[len("kSelect"):].isidentifier() for w in named_selectors):
        die(f"gen_mobs.SELECTORS: the word of a family's entry begins with kSelect: {named_selectors}")
    brain_text, brain_of = gen_brains.emit(
        version, _methods, _digest, fields_of, entity_ids,
        {name: e["protocol_id"] for name, e in static_regs["minecraft:activity"]["entries"].items()},
        static_regs["minecraft:memory_module_type"]["entries"], cfloat32,
        json.loads(data.zip.read("data/minecraft/timeline/villager_schedule.json")),
        [key for n in data.names if n.endswith(".json") and n.startswith(("data/minecraft/dimension_type/", "data/minecraft/worldgen/biome/"))
         for key in json.loads(data.zip.read(n)).get("attributes", {})],
        sorted(block_tags.get("minecraft:mob_interactable_doors")
               or die("the block tag #mob_interactable_doors is gone: InteractWithDoor asked it")))
    for cls in brain_of:
        if cls not in PORTED_MOBS or "makeBrain" not in PORTED_MOBS[cls]["declares"]:
            die(f"gen_brains.BRAINS[{cls}]: no class of gen_mobs.PORTED_MOBS that declares makeBrain (and no `variant_of`)")
    rows_out: list[str] = []
    mobs_out: list[str] = []
    chains_out: list[list[str]] = []
    mob_of = [0xFF] * len(entity_ids)
    thinking = []
    for t in sorted(game["entities"]["types"], key=lambda t: entity_ids[t["name"].split(":", 1)[1]]):
        chain = t["class"]
        if "Mob" not in chain:
            continue
        own = chain[:chain.index("Mob")]
        if not own or any(c not in PORTED_MOBS for c in own):
            continue
        if any("left_out" in gen_brains.BRAINS.get(c, {}) for c in own):
            continue    # (its class is here and its brain is not yet: it does not think - gen_brains.brains_here)
        facts = dict(MOB_DEFAULTS)
        for cls in reversed(own):           # (the class nearest the type's own says last)
            facts.update({k: v for k, v in PORTED_MOBS[cls].items() if k in MOB_DEFAULTS})
        # Mob's constructor runs registerGoals once: the nearest class that declares it - or that declares what it
        # calls (a zombified piglin's addBehaviourGoals, in Zombie.registerGoals: _mob_rows read the two together).
        adds = next((c for c in own if {"registerGoals", "addBehaviourGoals"} & set(PORTED_MOBS[c]["declares"])), None)
        if adds and PORTED_MOBS[adds]["declares"].get("registerGoals", "").startswith("left out"):
            die(f"{t['name']} has the goals of {adds}.registerGoals, which are left out: enter them")
        goals = rows_by_class[adds] if adds else []
        if strolls := next((PORTED_MOBS[c]["stroll_interval"] for c in own if "stroll_interval" in PORTED_MOBS[c]), None):
            goals = [(sel, prio, cls, args, {**params, "interval": strolls} if cls == "RandomStrollGoal" else params)
                     for sel, prio, cls, args, params in goals]
        # ...and behind them, what its classes add and take away while it lives (the outermost class's first).
        late = [(sel, prio, cls, args, params) for c in reversed(own) for sel, prio, cls, args, params, _ in PORTED_MOBS[c].get("late", [])]
        in_part = any(w.startswith("left out") for c in own for w in PORTED_MOBS[c]["declares"].values()) or any(
            "left_out" in GOALS[cls] for _, _, cls, _, _ in goals)
        # A goal that ends in RangedAttackMob.performRangedAttack calls the class's own (Game::perform_ranged_attack,
        # by its class): the nearest class that declares it has ported it, and that is a class the dispatch knows.
        if any(cls in RANGED_GOALS for _, _, cls, _, _ in goals + late):
            shooter = next((c for c in own if "performRangedAttack" in PORTED_MOBS[c]["declares"]), None)
            if shooter is None or PORTED_MOBS[shooter]["declares"]["performRangedAttack"] != "ported" or \
                    (shooter not in RANGED_ATTACKERS and not PORTED_MOBS[shooter].get("hooks")):
                die(f"{t['name']}: a goal of it calls performRangedAttack, which {shooter or 'none of its classes'} has not "
                    f"ported or Game::perform_ranged_attack does not call - port it, give the dispatch its class, enter "
                    f"the class in gen_mobs.RANGED_ATTACKERS")
        first = {"goal": len(rows_out)}
        count = {"goal": 0, "target": 0}
        late_of = {selector: sum(sel == selector for sel, *_ in late) for selector in count}
        for selector in ("goal", "target"):
            first[selector] = len(rows_out)
            for sel, prio, cls, args, params in goals + late:
                if sel != selector:
                    continue
                rows_out.append(row_of(t, prio, cls, params, args))
                count[selector] += 1
            if count[selector] > 32:
                die(f"{t['name']} has more than 32 goals in a selector: a mind keeps a bit a row")
        ambient = facts["ambient"]
        if ambient is not None and f"minecraft:{ambient}" not in sound_ids:
            die(f"{t['name']}: no sound event {ambient}")
        category = categories[t["category"]]
        short = t["name"].split(":", 1)[1]
        # Its sounds, where a sound variant names them: the sets of the registry, and whether it has one of its own.
        sounds, sound_default, young_sounds = "kSoundsNone", 0, False
        ambient_id = sound_ids["minecraft:" + ambient] if ambient else None
        if facts["sounds"]:
            if facts["sounds"] not in sets_of:
                if facts["sounds"] not in SOUND_TABLES:
                    die(f"{t['name']}: its sounds are of {facts['sounds']}, which gen_mobs.SOUND_TABLES has no table for (Game::sound_set)")
                sets_of[facts["sounds"]] = _sound_sets(data, facts["sounds"], sound_ids, facts["own_sounds"])
            rows, sound_default, young_sounds = sets_of[facts["sounds"]]
            ambient_id = rows[sound_default * (2 if young_sounds else 1)][0]
            sounds = "kSounds" + SOUND_TABLES[facts["sounds"]]
            if not facts["sound_variants"]:     # (the classic one's, whatever the registry holds)
                if facts["sounds"] != "cow_sound_variant":
                    die(f"{t['name']} sounds like the classic one of {facts['sounds']}: Game::sound_set knows that of a mooshroom alone")
                sounds = "kSoundsClassicCow"
        food = item_list(facts["food"], t["name"]) if facts["food"] and facts["food"] != "nothing" else (0, 0)
        if facts["offspring"] and facts["offspring"] != "nothing" and facts["offspring"] not in entity_ids:
            die(f"{t['name']}: its offspring, {facts['offspring']}, is no entity type")
        # (A class whose canBeABaby says no has no BABY_DIMENSIONS: a frog.)
        never_young = any("canBeABaby" in PORTED_MOBS[c]["declares"] for c in own if c != "AgeableMob")
        # (...and a sulfur cube is fed and has young without being one.)
        if bool({"Animal", "SulfurCube"} & set(own)) != bool(facts["food"] and facts["offspring"] and (facts["baby"] or never_young)):
            die(f"{t['name']}: an Animal has a food, an offspring and BABY_DIMENSIONS - and nothing else has them")
        # (...or one of a class above it, whose young it never is: a camel husk's is a camel's.)
        baby = (0.0, 0.0, 0.0) if never_young or not facts["baby"] else facts["baby"]
        f32 = lambda v: struct.unpack("<f", struct.pack("<f", v))[0]     # noqa: E731
        if baby[0] == "scale":      # EntityDimensions.scale: the type's width and height times it, as floats
            baby = (f32(f32(t["width"]) * f32(baby[1])), f32(f32(t["height"]) * f32(baby[1])), baby[2])
        elif baby[0] in ("half", "scaled", "same"):     # LivingEntity.getAgeScale: a half of all three; EntityDimensions.scale: of all three
            by = {"half": 0.5, "same": 1.0}.get(baby[0]) or baby[1]
            baby = tuple(f32(f32(t[key]) * f32(by)) for key in ("width", "height", "eye_height"))
        # Its brain: the nearest class of its chain that makes one (makeBrain).
        brain = next((brain_of[c] for c in own if c in brain_of), None)
        if (brain is None) != (not any("makeBrain" in PORTED_MOBS[c]["declares"] for c in own)):
            die(f"{t['name']}: a class of its chain declares makeBrain, and gen_brains.BRAINS has no brain for it")
        variants = {None: "kVariantsNone", "cow_variant": "kVariantsCow", "pig_variant": "kVariantsPig",
                    "chicken_variant": "kVariantsChicken", "frog_variant": "kVariantsFrog"}[facts["variants"]]
        bow = facts["bow"] or (0, 0)
        arrow_effect, arrow_ticks, arrow_fire = "kNoArrowEffect", 0, 0.0
        if facts["arrow"] and facts["arrow"][0] == "fire":
            arrow_fire = facts["arrow"][1]
        elif facts["arrow"]:
            effect_ids = static_regs["minecraft:mob_effect"]["entries"]
            arrow_effect = effect_ids["minecraft:" + facts["arrow"][0]]["protocol_id"]
            arrow_ticks = facts["arrow"][1]
        turns = facts["smooth_swim"] or (0, 0, 0.0, 0.0, False)
        nav = facts["nav"]
        if nav == "water_bound" and short == "dolphin":     # WaterBoundPathNavigation: "allowBreaching = mob.is(EntityTypes.DOLPHIN)"
            nav = "breaching"
        control = ("kControlSmooth" if facts["smooth_swim"] else "kControlMove" if not facts["move_control"] else
                   "kControlFish" if facts["move_control"] == "AbstractFish$FishMoveControl" else "kControlOwn")
        flies = facts["fly_control"] or (0, False)
        mob_of[entity_ids[short]] = len(mobs_out)
        chains_out.append(own)
        thinking.append(short + (" (in part)" if in_part else ""))
        mobs_out.append(
            f"    {{{first['goal']}, {first['target']}, {count['goal']}, {count['target']}, {late_of['goal']}, {late_of['target']}, "
            f"kNav{''.join(p.capitalize() for p in nav.split('_'))}, kFall{facts['fall'].capitalize()}, "
            f"{'true' if short in burns else 'false'}, {'true' if facts['water_sensitive'] else 'false'}, {facts['max_head_x']}, "
            f"{facts['max_head_y']}, {facts['head_rot_speed']}, {facts['interval']}, "
            f"{ambient_id if ambient_id is not None else 'kNoSound'}, {cfloat32(facts['volume'])}, "
            f"kWalkValue{facts['walk_value'].capitalize()}, {'true' if facts['stays'] else 'false'}, "
            f"{'true' if t['allowed_in_peaceful'] else 'false'}, {category['despawnDistance']}, {category['noDespawnDistance']}, "
            f"{'true' if in_part else 'false'},\n     "
            + (" | ".join(f"kClass{c}" for c in reversed(own)) if len(own) > 1 else f"kClass{own[0]}") + f", {food[0]}, {food[1]}, "
            f"{entity_ids[facts['offspring']] if facts['offspring'] not in (None, 'nothing') else 'kNoOffspring'}, "
            f"{{{', '.join(cfloat32(v) for v in baby)}}}, {sounds}, {sound_default}, "
            f"{'true' if young_sounds else 'false'}, {variants}, {bow[0]}, {bow[1]}, {arrow_effect}, {arrow_ticks}, "
            f"{cfloat32(arrow_fire)}, {'kNoBrain' if brain is None else brain}, "
            f"{{{turns[0]}, {turns[1]}, {'true' if turns[4] else 'false'}, {cfloat32(turns[2])}, {cfloat32(turns[3])}}}, "
            f"{control}, {facts['smooth_look'] or 0}, "
            f"{{{flies[0]}, {'true' if flies[1] else 'false'}}}, {'true' if facts['nav_says'].get('float') else 'false'}, "
            f"{cfloat32(facts['nav_says'].get('path_length', 0.0))}}},  // {short}\n")
    o.append("""
// ---- a kind of goal: a class of net.minecraft.world.entity.ai.goal (server/mobs/goals_*.cpp has its functions).
""" + "".join(f"inline constexpr unsigned char kGoal{goal_id(name)} = {i};" + (f"  // (a row that never runs: {GOALS[name]['left_out']})" if "left_out" in GOALS[name] else "") + "\n"
              for i, name in enumerate(kinds)) + f"inline constexpr unsigned kGoalKinds = {len(kinds)};\n"
             + "// Every kind in the order of its id: X of one that has functions (kGoalOps<id>), LEFT_OUT of a row that never runs.\n#define MOBS_GOALS(X, LEFT_OUT) "
             + " ".join(f"{'LEFT_OUT' if 'left_out' in GOALS[name] else 'X'}({goal_id(name)})" for name in kinds) + "\n" + """
// Goal.Flag, a bit each in its order (GoalRow::flags), and GoalRow::bits.
inline constexpr unsigned char kFlagMove = 1, kFlagLook = 2, kFlagJump = 4, kFlagTarget = 8;
inline constexpr unsigned char kRowEveryTick = 1;  // Goal.requiresUpdateEveryTick
inline constexpr unsigned char kRowLeftOut = 2;    // its kind is not ported: the row is there, and never runs
inline constexpr unsigned char kRowKept = 4;       // Goal.isInterruptable says no: nobody takes a flag from it
// GoalRow::opts: what a goal's constructor was told, of the kinds that fight.
inline constexpr unsigned short kOptPlayers = 1;       // NearestAttackableTargetGoal of Player.class: EntityGetter.getNearestPlayer
inline constexpr unsigned short kOptMustSee = 2;       // TargetGoal.mustSee
inline constexpr unsigned short kOptMustReach = 4;     // ...mustReach (asked only by TargetGoal.canAttack: of the goals ported, HurtByTargetGoal's)
inline constexpr unsigned short kOptAlert = 8;         // HurtByTargetGoal.setAlertOthers: `types` are whom it calls
inline constexpr unsigned short kOptFollowUnseen = 16; // MeleeAttackGoal.followingTargetEvenIfNotSeen
inline constexpr unsigned short kSelectBabyOnLand = 32; // Turtle.BABY_ON_LAND_SELECTOR: "e.isBaby() && !e.isInWater()"
inline constexpr unsigned short kSelectNotScared = 64;  // Spider's of an armadillo: "!armadillo.isScared()"
inline constexpr unsigned short kSelectAngryAt = 128;   // a neutral mob's "this::isAngryAt" (Game::angry_at)
inline constexpr unsigned short kSelectGrown = 256;     // a polar bear's of a fox: "!this.isBaby()" - of the mob itself
inline constexpr unsigned short kOptMobs = 512;            // LookAtPlayerGoal of Mob.class, in the place of Player.class
inline constexpr unsigned short kOptLiving = 1024;         // NearestAttackableTargetGoal of LivingEntity.class: no `types`
inline constexpr unsigned short kOptIgnoreRaiders = 2048;  // HurtByTargetGoal(this, Raider.class): a hit of kRaiders it lets be
inline constexpr unsigned short kOptLongMemory = 4096;     // NearestAttackableTargetGoal.setUnseenMemoryTicks(300)
// (Thirteen of its sixteen bits are used: a seventeenth option or selector widens GoalRow::opts again.)
// A goal of a mob type: GoalSelector.addGoal(priority, new <name>(mob, ...)), with what its constructor was given, by
// kind. `speed`: the speed modifier - a double, as the classes have it (PanicGoal, TemptGoal,
// WaterAvoidingRandomStrollGoal, BreedGoal, FollowParentGoal, MeleeAttackGoal, FleeSunGoal, RangedBowAttackGoal; of an
// AvoidEntityGoal the one it walks with, and `speed2` the one it runs with; of a LongDistancePatrolGoal `speed2` a leader's). `f`: its floats - the distance it
// looks over (LookAtPlayerGoal), keeps away over (AvoidEntityGoal) or shoots over (RangedBowAttackGoal), how high
// it leaps (LeapAtTargetGoal). `items`: what a TemptGoal follows, kItems[items .. items + item_count). `types`:
// kTypes[types .. types + type_count), the entity types of the class it is after (NearestAttackableTargetGoal),
// keeps away from (AvoidEntityGoal), calls to its side (HurtByTargetGoal) or looks at (a LookAtPlayerGoal of no player). `n`: how
// seldom it looks for a target (randomInterval) or strolls (RandomStrollGoal.interval), the ticks between two shots (attackIntervalMin) - or, of a BreakDoorGoal, the difficulties
// it breaks a door on, a bit each by Difficulty's id (`f`: the ticks that takes).
#define MOBS_SELECTORS(X) """ + " ".join(f"X({w[len('kSelect'):]})" for w in named_selectors) + """
struct GoalRow {
    unsigned char kind, priority, flags, bits;
    float f[3];
    double speed, speed2;
    unsigned short items, item_count;
    unsigned short types, type_count;
    unsigned short n;
    unsigned short opts;  // kOpt*, kSelect*
    unsigned char select;  // whom else it takes nobody but: kSelectFn<word> of MOBS_SELECTORS, from one on; 0: nobody asks
    const char* name;  // the class's simple name: what an operator is told (goal_selectors) - of an anonymous class, nothing
};
inline constexpr unsigned short kItems[] = {""" + ", ".join(str(i) for i in items) + """};
inline constexpr unsigned short kTypes[] = {""" + ", ".join(str(i) for i in type_ids) + """};
inline constexpr GoalRow kRows[] = {
""" + "".join(rows_out) + """};

// ---- a mob type that thinks: its rows, and what the engine asks of its classes.
inline constexpr unsigned char kNavGround = 0;       // GroundPathNavigation
inline constexpr unsigned char kNavWallClimber = 1;  // WallClimberNavigation: a spider's
inline constexpr unsigned char kNavCreaking = 2;     // Creaking.CreakingPathNavigation: the ground's, with Creaking.HomeNodeEvaluator
inline constexpr unsigned char kNavStrider = 3;      // Strider.StriderPathNavigation: the ground's, to which lava is ground
inline constexpr unsigned char kNavFlying = 4;       // FlyingPathNavigation
inline constexpr unsigned char kNavBee = 5;          // ...a bee's: it stops over whatever is no air
inline constexpr unsigned char kNavGhastling = 6;    // ...HappyGhast.BabyFlyingPathNavigation: a fluid is not in its way
inline constexpr unsigned char kNavWarden = 7;       // Warden's: the ground's, to which going up or down is no way at all
// (...and from here on what goes in the water: ai::in_the_water)
inline constexpr unsigned char kNavFirstOfWater = 16;
inline constexpr unsigned char kNavAmphibious = 16;  // AmphibiousPathNavigation: it walks and swims
inline constexpr unsigned char kNavFrog = 17;        // ...Frog.FrogPathNavigation, with Frog.FrogNodeEvaluator
inline constexpr unsigned char kNavTurtle = 18;      // ...Turtle.TurtlePathNavigation
inline constexpr unsigned char kNavWaterBound = 19;  // WaterBoundPathNavigation: it swims, and that is all
inline constexpr unsigned char kNavBreaching = 20;   // ...of a dolphin, which goes through the air as well
// Mob::move_control: which MoveControl it has - Mob's, SmoothSwimmingMoveControl (Mob::smooth), AbstractFish.FishMoveControl, or
// one of its class's own that never waits, as those two do not. (A class's hook, where it has one, is what ticks:
// ClassHooks::move_control.)
inline constexpr unsigned char kControlMove = 0, kControlSmooth = 1, kControlFish = 2, kControlOwn = 3;
""" + "".join(f"inline constexpr unsigned char kFall{name.capitalize()} = {i};\n" for i, name in enumerate(FALLS)) + """inline constexpr unsigned short kNoSound = 0xFFFF;
""" + "".join(f"inline constexpr unsigned char kWalkValue{name.capitalize()} = {i};\n" for i, name in enumerate(WALK_VALUES)) + """
// The mob classes that are ported (gen_mobs.PORTED_MOBS), a bit each in the order they are entered (a new one takes
// the next): Mob::classes has those of a type's chain. A test against a constant - `classes & kClassCow` - is a test of the one
// word that bit is in.
struct ClassMask {
    unsigned long long w[""" + str(CLASS_WORDS) + """];
    constexpr explicit operator bool() const {
        unsigned long long any = 0;
        for (const unsigned long long word : w) any |= word;
        return any != 0;
    }
    // (By reference: of a mask that is a constant only the words that have a bit are read.)
    friend constexpr ClassMask operator&(const ClassMask& a, const ClassMask& b) {
        ClassMask both{};
        for (unsigned i = 0; i < """ + str(CLASS_WORDS) + """; ++i) both.w[i] = a.w[i] & b.w[i];
        return both;
    }
    friend constexpr ClassMask operator|(ClassMask a, ClassMask b) {
        for (unsigned i = 0; i < """ + str(CLASS_WORDS) + """; ++i) a.w[i] |= b.w[i];
        return a;
    }
    friend constexpr bool operator==(const ClassMask&, const ClassMask&) = default;
    friend constexpr bool operator==(ClassMask a, int) { return !a; }  // (`(classes & kClassGoat) != 0`: with nought alone)
};
// One of them: its number, and - wherever a mask is asked for - its bit.
struct Class {
    unsigned char number;
    constexpr operator ClassMask() const {
        ClassMask m{};
        m.w[number >> 6] = 1ull << (number & 63);
        return m;
    }
    friend constexpr ClassMask operator|(Class a, Class b) { return ClassMask(a) | ClassMask(b); }
    // Is it one of that class? One bit is looked at: every mob is asked some twenty of these in a tick.
    friend constexpr bool operator&(const ClassMask& a, Class b) { return (a.w[b.number >> 6] >> (b.number & 63) & 1) != 0; }
};
""" + "".join(f"inline constexpr Class kClass{name}{{{i}}};\n" for i, name in enumerate(class_names)) + """inline constexpr unsigned kClassCount = """ + str(len(class_names)) + """;
// What a mob sounds like, where a sound variant says (CowSoundVariant; PigSoundVariant.PigSoundSet): sound events,
// kNoSound for one the set has not. By the variant's id - of a kind whose young ones have sounds of their own two rows a
// variant, the grown one's first (Mob::young_sounds).
struct SoundSet {
    unsigned short ambient, hurt, death, step, eat;
};
""" + "".join(f"inline constexpr SoundSet k{SOUND_TABLES[registry]}Sounds[] = {{  // minecraft:{registry}\n" +
              "".join("    {" + ", ".join("kNoSound" if v is None else str(v) for v in row) + "},\n" for row in sets_of[registry][0]) + "};\n"
              for registry in SOUND_TABLES) + """// Mob::sounds: which of them a mob's are (Game::sound_set). kSoundsClassicCow: AbstractCow.getSoundSet - the classic cow's, that of
// the program's own, whatever the registry has.
inline constexpr unsigned char kSoundsNone = 0, kSoundsClassicCow = 1""" + "".join(
              f", kSounds{name} = {i}" for i, name in enumerate(SOUND_TABLES.values(), 2)) + """;
inline constexpr unsigned short kNoOffspring = 0xFFFF;
inline constexpr unsigned char kNoArrowEffect = 0xFF;
// BlockTags.EDIBLE_FOR_SHEEP: the blocks an EatBlockGoal eats where its mob stands in one (by block id).
inline constexpr unsigned short kEdibleForSheep[] = {""" + ", ".join(str(b) for b in edible) + """};
// BlockTags.ENDERMAN_HOLDABLE: the blocks an enderman takes up (Enderman.EndermanTakeBlockGoal), and
// ENDERMAN_DOES_NOT_TELEPORT_TO: what it does not come to stand on or in (Enderman.teleport) - by block id, sorted.
inline constexpr unsigned short kEndermanHoldable[] = {""" + ", ".join(str(b) for b in holdable) + """};
inline constexpr unsigned short kEndermanDoesNotTeleportTo[] = {""" + ", ".join(str(b) for b in no_teleport) + """};
// #shulker_does_not_teleport_to: the blocks a shulker does not go to sit on (Shulker.teleportSomewhere).
inline constexpr unsigned short kShulkerDoesNotTeleportTo[] = {""" + ", ".join(str(b) for b in shulker_no_teleport) + """};
// BlockTags.HOGLIN_REPELLENTS: what a hoglin keeps away from, and is passive for (HoglinSpecificSensor).
inline constexpr unsigned short kHoglinRepellents[] = {""" + ", ".join(str(b) for b in repellents) + """};
// BlockTags.SNIFFER_DIGGABLE_BLOCK: what a sniffer digs in (Sniffer.canDig) - by block id, sorted.
inline constexpr unsigned short kSnifferDiggable[] = {""" + ", ".join(str(b) for b in diggable) + """};
// The types that are a Zombie: by whom a villager that is killed becomes a zombie villager
// (Zombie.killedEntity) - and BlockTags.SPEEDS_UP_ZOMBIE_VILLAGER_CURING, what one that is becoming a villager again likes to have
// about it (ZombieVillager.getConversionProgress), by block id. Both sorted.
inline constexpr unsigned short kZombies[] = {""" + ", ".join(str(t) for t in zombies) + """};
inline constexpr unsigned short kCuresZombieVillager[] = {""" + ", ".join(str(b) for b in cures) + """};
// BlockTags.SNAPS_GOAT_HORN: the blocks a goat that runs into one breaks a horn off on (RamTarget.hasRammedHornBreakingBlock),
// and InstrumentTags.REGULAR_GOAT_HORNS, SCREAMING_GOAT_HORNS: what the horn is an instrument of (Goat.createHorn), by
// minecraft:instrument's id, in the tag's order - it is drawn from.
inline constexpr unsigned short kSnapsGoatHorn[] = {""" + ", ".join(str(b) for b in snaps_horn) + """};
// EnderDragon.checkWalls: #dragon_transparent, which it flies through as through air, and #dragon_immune, which stops it.
inline constexpr unsigned short kDragonTransparent[] = {""" + ", ".join(str(b) for b in dragon_transparent) + """};
inline constexpr unsigned short kDragonImmune[] = {""" + ", ".join(str(b) for b in dragon_immune) + """};
inline constexpr unsigned char kRegularGoatHorns[] = {""" + ", ".join(str(i) for i in horns[0]) + """};
inline constexpr unsigned char kScreamingGoatHorns[] = {""" + ", ".join(str(i) for i in horns[1]) + """};
// ItemTags.GAZE_DISGUISE_EQUIPMENT: on a player's head, an enderman is not stared at (LivingEntity.PLAYER_NOT_WEARING_DISGUISE_ITEM).
inline constexpr unsigned short kGazeDisguise[] = {""" + ", ".join(str(i) for i in disguise) + """};
// ItemTags.CREEPER_IGNITERS: what a hand lights a creeper with (Creeper.mobInteract).
inline constexpr unsigned short kCreeperIgniters[] = {""" + ", ".join(str(i) for i in sorted(igniters)) + """};
// What a mob makes of an item that lies by it (server/mobs/pickup.cpp), by item id, sorted: ItemTags.
// SKELETON_PREFERRED_WEAPONS (AbstractSkeleton.getPreferredWeaponType), SPEARS (what its wantsToPickUp leaves lie) and
// WITHER_SKELETON_DISLIKED_WEAPONS (what WitherSkeleton.canHoldItem does), EGGS (what Zombie.canHoldItem does of a young one that rides).
inline constexpr unsigned short kSkeletonPreferredWeapons[] = {""" + picks["skeleton_preferred_weapons"] + """};
inline constexpr unsigned short kSpears[] = {""" + picks["spears"] + """};
inline constexpr unsigned short kWitherSkeletonDislikedWeapons[] = {""" + picks["wither_skeleton_disliked_weapons"] + """};
inline constexpr unsigned short kEggs[] = {""" + picks["eggs"] + """};
// SuspiciousEffectHolder.tryGet: the flowers a brown mooshroom is fed, by item id, and what the stew it gives then does
// (SuspiciousStewEffects.Entry: a mob_effect, and for how many ticks).
struct StewFlower {
    unsigned short item;
    unsigned char effect;
    unsigned short duration;
};
inline constexpr StewFlower kStewFlowers[] = {
""" + "".join(f"    {{{item}, {effect}, {ticks}}},  // {name}\n" for item, effect, ticks, name in stew_flowers) + """};
// Equippable.canBeEquippedBy of the items that say whom they fit (world::item_flag::kEquipRestricted; every other fits
// everybody): the entity types kTypes[first .. first + count), by item id.
struct Wearers {
    unsigned short item, first;
    unsigned char count;
};
inline constexpr Wearers kWearers[] = {
""" + "".join(f"    {{{item}, {first}, {count}}},  // {name}\n" for item, first, count, name in wearers) + """};
// EntityTypeTags.NO_ANGER_FROM_WIND_CHARGE: whom a charge of wind does not turn on who shot it
// (LivingEntity.resolveMobResponsibleForDamage).
inline constexpr unsigned short kNoAngerFromWindCharge[] = {""" + ", ".join(str(t) for t in calm) + """};
// The entity types whose class implements Enemy and is no Creeper, by id, sorted: what an iron golem that pushes one
// may take for its target (IronGolem.doPush).
inline constexpr unsigned short kGolemPushes[] = {""" + ", ".join(str(t) for t in golem_pushes) + """};
// The entity types of class Raider: whose hits a raider's HurtByTargetGoal lets be. And EntityTypeTags.ILLAGER_FRIENDS, which
// are those of class AbstractIllager: whom an illager takes for its ally (AbstractIllager.considersEntityAsAlly).
inline constexpr unsigned short kRaiders[] = {""" + ", ".join(str(t) for t in raiders) + """};
inline constexpr unsigned short kIllagers[] = {""" + ", ".join(str(t) for t in illagers) + """};
// "extends TamableAnimal": who may be tame (entity::is_tamable says the same of a type).
inline constexpr unsigned short kTamables[] = {""" + ", ".join(str(t) for t in tamables) + """};
// EnvironmentAttributes.MONSTERS_BURN, of the timeline `day`: the sun burns what Mob.burnUndead asks about from
// kBurnFrom of a day of 24000 ticks, round its end, until kBurnUntil.
inline constexpr int kBurnFrom = """ + str(burn_from) + """, kBurnUntil = """ + str(burn_until) + """;
// EnvironmentAttributes.SNOW_GOLEM_MELTS of a biome: where it says yes, by worldgen/biome's id (the dimension's own
// is dimension::Type::snow_golem_melts, which a biome overrides; none says no).
inline constexpr unsigned short kSnowGolemMeltsBiomes[] = {""" + ", ".join(str(b) for b in melt_biomes) + """};
// EntityTypeTags.CANNOT_BE_AGE_LOCKED: the types a golden dandelion does nothing to (AgeableMob.canUseGoldenDandelion).
inline constexpr unsigned short kCannotBeAgeLocked[] = {""" + ", ".join(str(t) for t in unlockable) + """};
// Which registry a type's model variant is of (Cow.DATA_VARIANT_ID ...): the three hold a cold, a temperate and a
// warm one, under the same ids - what a biome gives an animal that spawns in it is kClimate, by worldgen/biome's id
// (VariantUtils.selectVariantToSpawn over their spawn_conditions; SheepColorSpawnRules asks the same two tags).
inline constexpr unsigned char kVariantsNone = 0, kVariantsCow = 1, kVariantsPig = 2, kVariantsChicken = 3;
inline constexpr unsigned char kVariantsFrog = 4;  // (a registry of the same three; by its own tags: kFrogVariantOf)
inline constexpr unsigned char kTemperate = 0, kWarm = 1, kCold = 2;
inline constexpr unsigned char kVariantOf[3] = {""" + ", ".join(str(climate_ids[k]) for k in ("temperate", "warm", "cold")) + """};  // by climate
inline constexpr unsigned char kClimate[""" + str(len(climate)) + """] = {
""" + "".join("    " + ", ".join(str(c) for c in climate[i:i + 32]) + ",\n" for i in range(0, len(climate), 32)) + """};
// The variant a frog that spawns in a biome is of - an id of minecraft:frog_variant, by worldgen/biome's.
inline constexpr unsigned char kFrogVariantOf[""" + str(len(frog_of)) + """] = {
""" + "".join("    " + ", ".join(str(c) for c in frog_of[i:i + 32]) + ",\n" for i in range(0, len(frog_of), 32)) + """};
// The kind a villager is of that a biome has (VillagerType.byBiome) - an id of minecraft:villager_type, by worldgen/biome's.
inline constexpr unsigned char kVillagerOf[""" + str(len(villager_of)) + """] = {
""" + "".join("    " + ", ".join(str(c) for c in villager_of[i:i + 32]) + ",\n" for i in range(0, len(villager_of), 32)) + """};
// EntityTypeTags.FROG_FOOD: whom a frog catches with its tongue (Frog.canEat), by entity type id, sorted.
inline constexpr unsigned short kFrogEats[] = {""" + ", ".join(str(t) for t in frog_eats) + """};
// DyeColor.getMixedColor, of what the recipes say: the colour two dyes make in a crafting grid, by the two
// colours' ids; kNoMix where no recipe takes the two (then it is one of them, by a draw).
inline constexpr unsigned char kNoMix = 0xFF;
inline constexpr unsigned char kDyeMix[16][16] = {
""" + "".join("    {" + ", ".join("kNoMix" if c < 0 else str(c) for c in row) + "},\n" for row in dye_mix) + """};

""" + brain_text + """
// SmoothSwimmingMoveControl, as a class makes it: how far it turns a tick (up and down; about), what of its speed it
// has in water and out of it, and whether it is lifted in water (applyGravity: 0.005 a tick - gen::physics has the
// number, kEntity[type].control_in_water). max_turn_y 0: its mob has a MoveControl like any other.
struct SmoothSwim {
    unsigned char max_turn_x, max_turn_y;
    bool gravity;
    float in_water, outside_water;
};

// FlyingMoveControl, as a class makes it: how far it turns up or down a tick, and whether it stays without gravity where it wants
// to go nowhere. max_turn 0: its mob has another one.
struct FlyControl {
    unsigned char max_turn;
    bool hovers;
};

struct Mob {
    unsigned short goals, targets;           // the first row of the goal selector, and of the target selector
    unsigned char goal_count, target_count;
    unsigned char late;                      // the last `late` goals come and go while it lives (Mind::absent)
    unsigned char late_targets;              // ...and the last of its targets (Mind::absent_targets)
    unsigned char nav;                       // kNav*: its PathNavigation
    unsigned char fall;                      // kFall*: Mob.getMaxFallDistance, or its class's
    bool burns;                              // #burn_in_daylight: Mob.aiStep sets it alight under the sun (burnUndead)
    bool water_sensitive;                    // isSensitiveToWater: water and rain hurt it (the tail of LivingEntity.aiStep)
    unsigned char max_head_x, max_head_y, head_rot_speed;  // getMaxHeadXRot, getMaxHeadYRot, getHeadRotSpeed
    unsigned short ambient_interval;         // getAmbientSoundInterval
    unsigned short ambient_sound;            // getAmbientSound: a sound event, or kNoSound
    float sound_volume;                      // getSoundVolume
    unsigned char walk_value;                // kWalkValue*: PathfinderMob.getWalkTargetValue
    bool stays;                              // removeWhenFarAway answers false: it is never taken for being far from everybody
    bool peaceful;                           // EntityType.isAllowedInPeaceful
    int despawn_distance, no_despawn_distance;  // its MobCategory's
    bool in_part;                            // a goal or a method of its classes is left out (gen_mobs.PORTED_MOBS)
    ClassMask classes;                       // kClass*: the ported classes of its chain
    unsigned short food, food_count;         // Animal.isFood: kItems[food .. food + food_count)
    unsigned short offspring;                // getBreedOffspring: the entity type of its young; kNoOffspring
    float baby[3];                           // its BABY_DIMENSIONS: width, height, eye height
    // Its sounds by sound variant: kSounds*, whose table has them at [variant * (young_sounds ? 2 : 1) + (young_sounds && it is
    // a baby)] (kSoundsNone: its sounds are no variant's), `sound_default` the one it is made with.
    unsigned char sounds, sound_default;
    bool young_sounds;
    unsigned char variants;                  // kVariants*
    // AbstractSkeleton.getHardAttackInterval, getAttackInterval: the least ticks between its shots, on hard and else.
    unsigned char bow_hard, bow_normal;
    // What its class's getArrow does to an arrow it shoots: an effect (mob_effect id; kNoArrowEffect: none) of so many
    // ticks the arrow carries (Arrow.addEffect), or the seconds it is set alight for (0: not).
    unsigned char arrow_effect;
    unsigned short arrow_ticks;
    float arrow_fire;
    unsigned char brain;                     // kBrains[brain]: the Brain its class makes (makeBrain); kNoBrain
    SmoothSwim smooth;                       // its MoveControl, of a class that makes a SmoothSwimmingMoveControl
    unsigned char move_control;              // kControl*
    unsigned char smooth_look;               // SmoothSwimmingLookControl.maxYRotFromCenter, of a class that makes one; 0: LookControl
    FlyControl fly;                          // ...of one that makes a FlyingMoveControl
    bool nav_floats;                         // createNavigation: setCanFloat(true)
    float nav_length;                        // ...and setRequiredPathLength; 0: it says nothing of it
};
inline constexpr Mob kMobs[] = {
""" + "".join(mobs_out) + """};
// kMobOf[entity type]: its row of kMobs; kNoMob: it has no mind (it falls and is pushed, and that is all).
inline constexpr unsigned char kNoMob = 0xFF;
inline constexpr unsigned char kMobOf[entity_type::kCount] = {
""" + "".join("    " + ", ".join(str(m) for m in mob_of[i:i + 32]) + ",\n" for i in range(0, len(mob_of), 32)) + """};
// (""" + ", ".join(thinking) + """)

// ---- the classes whose own code is behind hooks (server/mobs/class_hooks.hpp: kHooks<Class>), and the chain of each type of
// kMobs: its ported classes by their numbers, the one nearest the type first; kNoClass behind the last.
#define MOBS_HOOKED_CLASSES(X) """ + " ".join(f"X({name})" for name in class_names if PORTED_MOBS[name].get("hooks")) + """
inline constexpr unsigned char kNoClass = 0xFF;
inline constexpr unsigned kMaxChain = """ + str(max(len(c) for c in chains_out)) + """;
inline constexpr unsigned char kChain[][kMaxChain] = {
""" + "".join("    {" + ", ".join([str(class_names.index(c)) for c in own] + ["kNoClass"] * (max(len(c) for c in chains_out) - len(own))) + "},  // " + ", ".join(own) + "\n"
              for own in chains_out) + """};
// What the hooks of a type's classes read of its tag by themselves (ClassHooks::loaded; an entry's "saves"): the keys that are kept
// of it, by the row of kMobs: kSavedKey[first .. first + count) - and those of all of them that are game times ("times": moved to
// the other dimension's clock with who crosses).
struct SavedKeys {
    unsigned short first, count;
};
""" + saved_text(chains_out) + families.emit(families.Jar(
        version=version, game=game, data=data, static_regs=static_regs, block_tags=block_tags, item_tags=item_tags, fluid_tags=fluid_tags,
        biome_tags=biome_tags, biome_names=biome_names, entity_ids=entity_ids, item_ids=item_ids, sound_ids=sound_ids, components_of=components_of,
        tagged_types=tagged_types, methods_of=lambda cls: _methods(version, cls), fields_of=lambda cls: fields_of(version, cls), cfloat32=cfloat32)) + """
}  // namespace proto::gen::mobs
""")
    return {"mobs.hpp": "".join(o), "state_path.bin": state_path, "state_floor.bin": bytes(floor), "state_walk.bin": bytes(walk)}

