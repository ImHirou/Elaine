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
    # ...and the kinds that are rows and never run: an operator is still told of them (goal_selectors).
    "BreedGoal": {"flags": "MOVE LOOK", "left_out": "animals do not fall in love yet (mob-ai.md, step 5)"},
    "FollowParentGoal": {"flags": "", "left_out": "a baby does not follow yet (mob-ai.md, step 5)"},
}
# What reads a place to go to (src/ai/random_pos.cpp), the conditions a target is held to and how a selector
# picks (src/ai/selector.hpp, server/mobs.cpp): held to their bytecode like PORTED.
PORTED_MIND = {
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
#             class's registerGoals and stops where the two differ. A lambda is entered by its body.
#   declares  every method the class declares, with a word for what was done about it:
#               "ported"        written here, where the comment says
#               "engine"        answered by a table of the type, or by what every mob's tick does
#               "elsewhere"     not a mind's: the game has it already, or it is another area's (what is saved, shown, bred)
#               "left out: ..." not done, and why - a type with one of these thinks "in part"
#               "client"        nothing a server does
#   and of a class that says them: ambient (its ambient sound), interval (getAmbientSoundInterval),
#   stays (removeWhenFarAway answers false), walk_value (getWalkTargetValue: "animal"), volume (getSoundVolume).
ENTITY = "net.minecraft.world.entity."
PORTED_MOBS = {
    "PathfinderMob": {
        "class": ENTITY + "PathfinderMob",
        "declares": {
            "getWalkTargetValue": "engine", "checkSpawnRules": "elsewhere", "isPathFinding": "engine", "isPanicking": "engine",
            "shouldStayCloseToLeashHolder": "left out: leashes", "closeRangeLeashBehaviour": "left out: leashes",
            "whenLeashedTo": "left out: leashes", "followLeashSpeed": "left out: leashes",
        },
    },
    "AgeableMob": {
        "class": ENTITY + "AgeableMob",
        "declares": {
            "finalizeSpawn": "elsewhere", "getBreedOffspring": "left out: breeding (step 5)", "mobInteract": "elsewhere",
            "canUseGoldenDandelion": "elsewhere", "setAgeLockedData": "elsewhere", "setAgeLocked": "elsewhere",
            "defineSynchedData": "elsewhere", "canBreed": "left out: breeding (step 5)", "getAge": "elsewhere", "ageUp": "elsewhere",
            "setAge": "elsewhere", "addAdditionalSaveData": "elsewhere", "canBeABaby": "elsewhere", "readAdditionalSaveData": "elsewhere",
            "onSyncedDataUpdated": "elsewhere", "aiStep": "elsewhere", "canAgeUp": "elsewhere", "makeAgeLockedParticle": "elsewhere",
            "ageBoundaryReached": "elsewhere", "getBabyStartAge": "elsewhere", "isBaby": "elsewhere", "setBaby": "elsewhere",
            "getSpeedUpSecondsWhenFeeding": "elsewhere", "getForcedAge": "elsewhere", "getForcedAgeTimer": "elsewhere",
            "isAgeLocked": "elsewhere",
        },
    },
    "Animal": {
        "class": ENTITY + "animal.Animal",
        "interval": 120, "stays": True, "walk_value": "animal",
        "declares": {
            "createAnimalAttributes": "engine", "customServerAiStep": "left out: love (step 5)", "aiStep": "left out: love (step 5)",
            "actuallyHurt": "left out: love (step 5)", "getWalkTargetValue": "ported", "addAdditionalSaveData": "left out: love (step 5)",
            "readAdditionalSaveData": "left out: love (step 5)", "checkAnimalSpawnRules": "elsewhere", "isBrightEnoughToSpawn": "elsewhere",
            "getAmbientSoundInterval": "engine", "removeWhenFarAway": "engine", "getBaseExperienceReward": "elsewhere",
            "isFood": "left out: love (step 5)", "mobInteract": "left out: love (step 5)", "playEatingSound": "left out: love (step 5)",
            "canFallInLove": "left out: love (step 5)", "setInLove": "left out: love (step 5)", "setInLoveTime": "left out: love (step 5)",
            "getInLoveTime": "left out: love (step 5)", "getLoveCause": "left out: love (step 5)", "isInLove": "left out: love (step 5)",
            "resetLove": "left out: love (step 5)", "canMate": "left out: love (step 5)",
            "spawnChildFromBreeding": "left out: love (step 5)", "finalizeSpawnChildFromBreeding": "left out: love (step 5)",
            "handleEntityEvent": "client", "getDismountLocationForPassenger": "left out: riding",
        },
    },
    "AbstractCow": {
        "class": ENTITY + "animal.cow.AbstractCow",
        "ambient": "entity.cow.ambient", "volume": 0.4,
        "goals": [
            ("goal", 0, "FloatGoal", "", {}),
            ("goal", 1, "PanicGoal", "2.0d", {"speed": 2.0}),
            ("goal", 2, "BreedGoal", "1", {}),
            ("goal", 3, "TemptGoal", "1.25d, &AbstractCow.lambda$registerGoals$0, 0", {"speed": 1.25, "items": "#cow_food"}),
            ("goal", 4, "FollowParentGoal", "1.25d", {}),
            ("goal", 5, "WaterAvoidingRandomStrollGoal", "1", {"speed": 1.0}),
            ("goal", 6, "LookAtPlayerGoal", "Player.class, 6.0f", {"distance": 6.0}),
            ("goal", 7, "RandomLookAroundGoal", "", {}),
        ],
        "lambdas": {"lambda$registerGoals$0": "return i.is(ItemTags.COW_FOOD);"},
        "declares": {
            "registerGoals": "ported", "isFood": "left out: love (step 5)", "createAttributes": "engine", "getAmbientSound": "engine",
            "getHurtSound": "elsewhere", "getDeathSound": "elsewhere", "playStepSound": "left out: footsteps",
            "getSoundVolume": "engine", "getSoundSet": "left out: sound variants (every cow has the classic set)",
            "mobInteract": "left out: milking", "getDefaultDimensions": "elsewhere",
        },
    },
    "Cow": {
        "class": ENTITY + "animal.cow.Cow",
        "declares": {
            "defineSynchedData": "left out: variants", "addAdditionalSaveData": "left out: variants",
            "readAdditionalSaveData": "left out: variants", "getBreedOffspring": "left out: breeding (step 5)",
            "finalizeSpawn": "left out: variants", "setVariant": "left out: variants", "getVariant": "left out: variants",
            "getSoundVariant": "left out: variants", "setSoundVariant": "left out: variants", "getSoundSet": "left out: variants",
            "getDefaultDimensions": "elsewhere", "get": "left out: variants", "applyImplicitComponents": "left out: variants",
            "applyImplicitComponent": "left out: variants",
        },
    },
    "Pig": {
        "class": ENTITY + "animal.pig.Pig",
        "ambient": "entity.pig.ambient",
        "goals": [
            ("goal", 0, "FloatGoal", "", {}),
            ("goal", 1, "PanicGoal", "1.25d", {"speed": 1.25}),
            ("goal", 3, "BreedGoal", "1", {}),
            ("goal", 4, "TemptGoal", "1.2d, &Pig.lambda$registerGoals$0, 0", {"speed": 1.2, "items": "carrot_on_a_stick"}),
            ("goal", 4, "TemptGoal", "1.2d, &Pig.lambda$registerGoals$1, 0", {"speed": 1.2, "items": "#pig_food"}),
            ("goal", 5, "FollowParentGoal", "1.1d", {}),
            ("goal", 6, "WaterAvoidingRandomStrollGoal", "1", {"speed": 1.0}),
            ("goal", 7, "LookAtPlayerGoal", "Player.class, 6.0f", {"distance": 6.0}),
            ("goal", 8, "RandomLookAroundGoal", "", {}),
        ],
        "lambdas": {"lambda$registerGoals$0": "return i.is(Items.CARROT_ON_A_STICK);",
                    "lambda$registerGoals$1": "return i.is(ItemTags.PIG_FOOD);"},
        "declares": {
            "registerGoals": "ported", "createAttributes": "engine", "getControllingPassenger": "left out: riding",
            "onSyncedDataUpdated": "left out: riding", "defineSynchedData": "left out: variants, the boost",
            "addAdditionalSaveData": "left out: variants", "readAdditionalSaveData": "left out: variants",
            "getAmbientSound": "engine", "getHurtSound": "elsewhere", "getDeathSound": "elsewhere",
            "playEatingSound": "left out: love (step 5)", "playStepSound": "left out: footsteps",
            "mobInteract": "left out: the saddle", "canUseSlot": "left out: the saddle",
            "canDispenserEquipIntoSlot": "left out: the saddle", "getEquipSound": "left out: the saddle",
            "thunderHit": "left out: lightning", "tickRidden": "left out: riding", "getRiddenInput": "left out: riding",
            "getRiddenSpeed": "left out: riding", "boost": "left out: riding", "getDefaultDimensions": "elsewhere",
            "getBreedOffspring": "left out: breeding (step 5)", "isFood": "left out: love (step 5)",
            "getLeashOffset": "client", "setVariant": "left out: variants", "getVariant": "left out: variants",
            "getSoundVariant": "left out: variants", "setSoundVariant": "left out: variants",
            "getSoundSet": "left out: sound variants (every pig has the classic set)", "get": "left out: variants",
            "applyImplicitComponents": "left out: variants", "applyImplicitComponent": "left out: variants",
            "finalizeSpawn": "left out: variants",
        },
    },
}
# The classes every mob's chain ends in: the engine's (server/mobs.cpp, src/ai, src/phys), not entered by class.
ENGINE_CLASSES = ("Mob", "LivingEntity", "Entity")
# What Mob itself answers where no class says otherwise.
MOB_DEFAULTS = {"interval": 80, "stays": False, "walk_value": "none", "volume": 1.0, "ambient": None,
                "max_head_x": 40, "max_head_y": 75, "head_rot_speed": 10}
WALK_VALUES = ["none", "animal"]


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
    for line in methods.get("registerGoals", []):
        m = re.fullmatch(r"this\.(goal|target)Selector\.addGoal\((\d+), new ([\w$]+)\(this(?:, (.*))?\)\);", line)
        if not m:
            die(f"{entry['class']}.registerGoals has a line gen_mobs cannot read: {line}")
        read.append((m.group(1), int(m.group(2)), m.group(3), m.group(4) or ""))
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


def emit(hdr: str, version: str, game: dict, static_regs: dict, fluid_tags: dict, block_tags: dict, item_tags: dict, cfloat32) -> dict:
    """`fluid_tags`, `block_tags`, `item_tags`: the tags of fluids, blocks and items, flattened to ids."""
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
    items: list[int] = []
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
                item_first = item_count = 0
                if cls in ("PanicGoal", "TemptGoal", "WaterAvoidingRandomStrollGoal"):
                    f[0] = params["speed"]
                if cls == "LookAtPlayerGoal":
                    f[0] = params["distance"]
                if cls == "TemptGoal":
                    what = params["items"]
                    members = item_tags.get("minecraft:" + what[1:]) if what.startswith("#") else [item_ids.get("minecraft:" + what)]
                    if not members or None in members:
                        die(f"{t['name']}: what a TemptGoal follows, {what}, is no item or item tag")
                    item_first, item_count = len(items), len(members)
                    items += members
                rows_out.append(f"    {{kGoal{cls.removesuffix('Goal')}, {prio}, {flag_bits}, {bits}, {{{', '.join(cfloat32(v) for v in f)}}}, {item_first}, {item_count}, "
                                f"\"{cls}\"}},  // {t['name'].split(':', 1)[1]}\n")
                count[selector] += 1
            if count[selector] > 32:
                die(f"{t['name']} has more than 32 goals in a selector: a mind keeps a bit a row")
        ambient = facts["ambient"]
        if ambient is not None and f"minecraft:{ambient}" not in sound_ids:
            die(f"{t['name']}: no sound event {ambient}")
        category = categories[t["category"]]
        short = t["name"].split(":", 1)[1]
        mob_of[entity_ids[short]] = len(mobs_out)
        thinking.append(short + (" (in part)" if in_part else ""))
        mobs_out.append(
            f"    {{{first['goal']}, {first['target']}, {count['goal']}, {count['target']}, kNavGround, {facts['max_head_x']}, "
            f"{facts['max_head_y']}, {facts['head_rot_speed']}, {facts['interval']}, "
            f"{sound_ids['minecraft:' + ambient] if ambient else 'kNoSound'}, {cfloat32(facts['volume'])}, "
            f"kWalkValue{facts['walk_value'].capitalize()}, {'true' if facts['stays'] else 'false'}, "
            f"{'true' if t['allowed_in_peaceful'] else 'false'}, {category['despawnDistance']}, {category['noDespawnDistance']}, "
            f"{'true' if in_part else 'false'}}},  // {short}\n")
    o.append("""
// ---- a kind of goal: a class of net.minecraft.world.entity.ai.goal (server/goals_*.cpp has its functions).
""" + "".join(f"inline constexpr unsigned char kGoal{name.removesuffix('Goal')} = {i};" + (f"  // (a row that never runs: {GOALS[name]['left_out']})" if "left_out" in GOALS[name] else "") + "\n"
              for i, name in enumerate(kinds)) + f"inline constexpr unsigned kGoalKinds = {len(kinds)};\n" + """
// Goal.Flag, a bit each in its order (GoalRow::flags), and GoalRow::bits.
inline constexpr unsigned char kFlagMove = 1, kFlagLook = 2, kFlagJump = 4, kFlagTarget = 8;
inline constexpr unsigned char kRowEveryTick = 1;  // Goal.requiresUpdateEveryTick
inline constexpr unsigned char kRowLeftOut = 2;    // its kind is not ported: the row is there, and never runs
// A goal of a mob type: GoalSelector.addGoal(priority, new <name>(mob, ...)). `f`: what its constructor was given,
// by kind - a speed modifier (PanicGoal, TemptGoal, WaterAvoidingRandomStrollGoal), the distance it looks over
// (LookAtPlayerGoal). `items`: what a TemptGoal follows, kItems[items .. items + item_count).
struct GoalRow {
    unsigned char kind, priority, flags, bits;
    float f[3];
    unsigned short items, item_count;
    const char* name;  // the class's simple name: what an operator is told (goal_selectors)
};
inline constexpr unsigned short kItems[] = {""" + ", ".join(str(i) for i in items) + """};
inline constexpr GoalRow kRows[] = {
""" + "".join(rows_out) + """};

// ---- a mob type that thinks: its rows, and what the engine asks of its classes.
inline constexpr unsigned char kNavGround = 0;  // GroundPathNavigation
inline constexpr unsigned short kNoSound = 0xFFFF;
""" + "".join(f"inline constexpr unsigned char kWalkValue{name.capitalize()} = {i};\n" for i, name in enumerate(WALK_VALUES)) + """struct Mob {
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

