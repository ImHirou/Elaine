# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: a mob's Brain as tables (docs/conventions/mob-ai.md, "The Brain").

Emitted into mobs.hpp, by gen_mobs.emit (namespace proto::gen::mobs):
  kMemory*, kMemoryNames, kMemoryValue, kMemorySaved   the memory types that are ported, and what kind of value each keeps
  kActivity*, kActivityNames, kActivityBucket          Activity, by its id in minecraft:activity
  kSensor*, kSensorRows                                a brain's sensors, in the order its provider names them
  kBehavior*, kBehaviorRows, kConditions, kMemoryLists  a brain's behaviours as rows, in the order Brain.tick walks them
  kActivityRows, kBrains                               ...its activities, and the brain of a mob class

Nothing of a brain is worked out at run time: the order Brain.startEachNonRunningBehavior walks the behaviours in -
a TreeMap by priority, in it a HashMap by Activity (whose hashCode is its name's), in it the order they were added
in - is flattened here, and so is which memory types a brain registers (its sensors' and its behaviours').

Every entry is held to the bytecode it was read from: a behaviour class and a sensor class to its digest, the line
of an activity ("return ActivityData.create(...)") to the line the rows here make, the provider's sensors to the
field's initialiser. A class that reads otherwise stops `generate`, with the word to read it again.
"""
from __future__ import annotations

import re

from mcgen import die

AI = "net.minecraft.world.entity.ai."
BEHAVIOR = AI + "behavior."
SENSING = AI + "sensing."
ENTITY = "net.minecraft.world.entity."

# ---- what src/ai/brain.hpp and server/mobs/brains.cpp are ports of, whole: a class that reads otherwise stops `generate`.
PORTED = {
    AI + "Brain": "e457471f471c",
    AI + "Brain$Provider": "6a4bd6e54422",
    AI + "ActivityData": "1cd9cad74e02",
    AI + "memory.MemorySlot": "db443b37fc78",
    AI + "memory.WalkTarget": "30d246d0f1b0",
    AI + "memory.NearestVisibleLivingEntities": "29e1754412f3",
    AI + "memory.MemoryStatus": "0bbb0d441373",
    BEHAVIOR + "Behavior": "829be931967b",
    BEHAVIOR + "OneShot": "e5093354eb1d",
    BEHAVIOR + "GateBehavior": "b2a1de1b6e48",
    BEHAVIOR + "GateBehavior$OrderPolicy": "79d4a26a2b49",
    BEHAVIOR + "GateBehavior$RunningPolicy": "0df6c7c0372c",
    BEHAVIOR + "GateBehavior$RunningPolicy$1": "a3225be14e97",
    BEHAVIOR + "GateBehavior$RunningPolicy$2": "4b3f56aa2260",
    BEHAVIOR + "ShufflingList": "47e7fe8e2b29",
    BEHAVIOR + "ShufflingList$WeightedEntry": "9a6b0ca7d171",
    BEHAVIOR + "EntityTracker": "0bfbb2c08ed2",
    BEHAVIOR + "BlockPosTracker": "c6072ae43ece",
    BEHAVIOR + "BehaviorUtils": "3adccf5a864c",
    BEHAVIOR + "declarative.BehaviorBuilder": "021070bcbcc7",
    BEHAVIOR + "declarative.BehaviorBuilder$1": "971f2be92cbc",
    BEHAVIOR + "declarative.BehaviorBuilder$2": "c83aa03cc220",
    BEHAVIOR + "declarative.BehaviorBuilder$PureMemory": "28e03230b19c",
    BEHAVIOR + "declarative.BehaviorBuilder$PureMemory$1": "c5baedc911ce",
    BEHAVIOR + "declarative.BehaviorBuilder$TriggerWrapper": "c6c8a9c184b4",
    BEHAVIOR + "declarative.BehaviorBuilder$TriggerWrapper$1": "843cd371543c",
    BEHAVIOR + "declarative.MemoryCondition$Present": "1322cbb09af1",
    BEHAVIOR + "declarative.MemoryCondition$Absent": "2431025d1050",
    BEHAVIOR + "declarative.MemoryCondition$Registered": "0c2d8cac7855",
    SENSING + "Sensor": "5cb189974776",
    SENSING + "SensorType": "12d2ae3063f9",
    SENSING + "NearestVisibleLivingEntitySensor": "9b67ad7164ec",
    "net.minecraft.world.entity.schedule.Activity": "4b598466e741",
    # ...and what an operator is told of one (Game::tell_brain)
    "net.minecraft.util.debug.DebugBrainDump": "fa1fc53d4c46",
    "net.minecraft.util.debug.DebugBrainDump$1": "6fa2a6e1f4ad",
    "net.minecraft.network.protocol.game.DebugEntityNameGenerator": "1b849ed2015b",
}

# ---- the memory types that are ported, by the field of MemoryModuleType (the key it is registered by is another
# for some: NEAREST_LIVING_ENTITIES is "mobs"), in the order of their ids here (gen::mobs::kMemory*), and the kind of
# value each keeps (ai::MemoryValue): what the field is a type of.
#   flag      Boolean                     number  Integer                time      Long
#   entity    a LivingEntity, a Player    tracker a PositionTracker      walk      a WalkTarget
#   damage    a DamageSource              entities  a List of entities   visible   NearestVisibleLivingEntities
#   path      a Path (its navigation's: the memory says that there is one)
#   pos       a BlockPos
#   unit      Unit (that it is there is all it says)
#   places    a List of GlobalPos: places, each with the dimension it is in
#   place     a Vec3
#   uuids     a List of UUIDs - kept as the entities they are of (ai::HandleList)
#   global    a GlobalPos: one place, with the dimension it is in (ai::Place)
#   uuid      a UUID: somebody who may be elsewhere, and come back (ai::Named)
# Every type of MemoryModuleType is entered, but DUMMY: whoever ports a brain finds its memories here. (A set is a list that
# holds nothing twice: `places`. SPEAR_STATUS, an enum, is its ordinal.)
VALUE_KINDS = ["flag", "number", "time", "entity", "tracker", "walk", "damage", "entities", "visible", "path", "pos", "unit",
               "places", "place", "uuids", "global", "uuid"]
MEMORIES = {
    "walk_target": "walk",
    "look_target": "tracker",
    "path": "path",
    "cant_reach_walk_target_since": "time",
    "nearest_living_entities": "entities",
    "nearest_visible_living_entities": "visible",
    "nearest_players": "entities",
    "nearest_visible_player": "entity",
    "nearest_visible_attackable_player": "entity",
    "nearest_visible_attackable_players": "entities",
    "hurt_by": "damage",
    "hurt_by_entity": "entity",
    "is_panicking": "flag",
    "tempting_player": "entity",
    "temptation_cooldown_ticks": "number",
    "gaze_cooldown_ticks": "number",
    "breed_target": "entity",
    "nearest_visible_adult": "entity",
    "danger_detected_recently": "flag",
    "attack_target": "entity",
    "attack_cooling_down": "flag",
    # ---- a hoglin's (HoglinSpecificSensor, HoglinAi)
    "nearest_repellent": "pos",
    "nearest_visible_adult_piglin": "entity",
    "nearest_visible_adult_hoglins": "entities",
    "visible_adult_piglin_count": "number",
    "visible_adult_hoglin_count": "number",
    "avoid_target": "entity",
    "pacified": "flag",
    # a sniffer's
    "sniffer_explored_positions": "places",
    "sniffer_sniffing_target": "pos",
    "sniffer_digging": "flag",
    "sniffer_happy": "flag",
    "sniff_cooldown": "unit",
    # (a long jump: behaviors_jump.cpp)
    "long_jump_cooldown_ticks": "number",
    "long_jump_mid_jump": "flag",
    # (a goat's ram: mob_goat.cpp)
    "ram_cooldown_ticks": "number",
    "ram_target": "place",
    "nearest_visible_wanted_item": "entity",
    # (a frog's: mob_frog.cpp)
    "nearest_attackable": "entity",
    "is_in_water": "unit",
    "is_pregnant": "unit",
    "unreachable_tongue_targets": "uuids",
    # ---- what more than one brain has (behaviors_shared.cpp)
    "interaction_target": "entity",
    "doors_to_close": "places",
    "item_pickup_cooldown_ticks": "number",
    "home": "global",
    "job_site": "global",
    "potential_job_site": "global",
    "meeting_point": "global",
    "secondary_job_site": "places",
    "angry_at": "uuid",
    "celebrate_location": "pos",
    # ---- a copper golem's (mob_copper_golem.cpp)
    "visited_block_positions": "places",
    "unreachable_transport_block_positions": "places",
    "transport_items_cooldown_ticks": "number",
    # ---- a piglin's and a piglin brute's
    "universal_anger": "flag",
    "admiring_item": "flag",
    "time_trying_to_reach_admire_item": "number",
    "disable_walk_to_admire_item": "flag",
    "admiring_disabled": "flag",
    "hunted_recently": "flag",
    "dancing": "flag",
    "nearest_visible_nemesis": "entity",
    "nearest_visible_huntable_hoglin": "entity",
    "nearest_visible_baby_hoglin": "entity",
    "nearest_targetable_player_not_wearing_gold": "entity",
    "nearby_adult_piglins": "entities",
    "nearest_visible_adult_piglins": "entities",
    "nearest_visible_zombified": "entity",
    "nearest_player_holding_wanted_item": "entity",
    "ate_recently": "flag",
    "ride_target": "entity",
    "spear_fleeing_time": "number",
    "spear_fleeing_position": "place",
    "spear_charge_position": "place",
    "spear_engage_time": "number",
    "spear_status": "number",
    # ---- a villager's
    "visible_villager_babies": "entities",
    "nearest_bed": "pos",
    "nearest_hostile": "entity",
    "hiding_place": "global",
    "heard_bell_time": "time",
    "golem_detected_recently": "flag",
    "last_slept": "time",
    "last_woken": "time",
    "last_worked_at_poi": "time",
    # ---- an allay's
    "liked_player": "uuid",
    "liked_noteblock_position": "global",
    "liked_noteblock_cooldown_ticks": "number",
    # ---- an axolotl's, a nautilus's
    "play_dead_ticks": "number",
    "has_hunting_cooldown": "flag",
    "charge_cooldown_ticks": "number",
    "attack_target_cooldown": "number",
    # ---- a warden's
    "roar_target": "entity",
    "disturbance_location": "pos",
    "recent_projectile": "unit",
    "is_sniffing": "unit",
    "is_emerging": "unit",
    "roar_sound_delay": "unit",
    "dig_cooldown": "unit",
    "roar_sound_cooldown": "unit",
    "touch_cooldown": "unit",
    "vibration_cooldown": "unit",
    "sonic_boom_cooldown": "unit",
    "sonic_boom_sound_cooldown": "unit",
    "sonic_boom_sound_delay": "unit",
    # ---- a breeze's
    "breeze_jump_cooldown": "unit",
    "breeze_shoot": "unit",
    "breeze_shoot_charging": "unit",
    "breeze_shoot_recovering": "unit",
    "breeze_shoot_cooldown": "unit",
    "breeze_jump_inhaling": "unit",
    "breeze_jump_target": "pos",
    "breeze_leaving_water": "unit",
}
# What MemoryModuleType says a memory's value is, by kind: the type of its field, and - of one that is saved - its codec.
FIELD_TYPES = {
    "flag": "Boolean", "number": ("Integer", "SpearAttack$SpearStatus"), "time": "Long",
    "entity": ("LivingEntity", "Player", "AgeableMob", "Animal", "Mob", "AbstractPiglin", "ItemEntity", "Entity", "Hoglin"),
    "tracker": "PositionTracker", "walk": "WalkTarget", "damage": "DamageSource",
    "entities": ("List<LivingEntity>", "List<Player>", "List<Hoglin>", "List<AbstractPiglin>"),
    "visible": "NearestVisibleLivingEntities", "path": "Path", "pos": "BlockPos", "unit": "Unit",
    "places": ("List<GlobalPos>", "Set<GlobalPos>"), "place": "Vec3", "uuids": "List<UUID>", "global": "GlobalPos", "uuid": "UUID",
}
CODECS = {"flag": ("Codec.BOOL",), "number": ("Codec.INT",), "time": ("Codec.LONG",), "unit": ("Unit.CODEC",),
          "places": ("Codec.list(GlobalPos.CODEC)", "GlobalPos.CODEC.listOf().xmap(&Sets.newHashSet, &Lists.newArrayList)"),
          "pos": ("BlockPos.CODEC",), "global": ("GlobalPos.CODEC",), "uuid": ("UUIDUtil.CODEC",)}

P, A, R = "present", "absent", "registered"
STATUS = {P: "VALUE_PRESENT", A: "VALUE_ABSENT", R: "REGISTERED"}

# ---- a brain's sensors, by the field of SensorType: the class it makes, how often it looks (Sensor's scanRate:
# twenty ticks, where its constructor says nothing), and the memory types it says it needs (requires()). The order
# is the id of a kind in C++ (gen::mobs::kSensor*; server/mobs/brains.cpp has its function).
SENSORS = {
    "NEAREST_LIVING_ENTITIES": {"class": "NearestLivingEntitySensor", "rate": 20, "digest": "8a62eb153a9b",
                                "requires": ["nearest_living_entities", "nearest_visible_living_entities"]},
    "NEAREST_PLAYERS": {"class": "PlayerSensor", "rate": 20, "digest": "279f7371daf3",
                        "requires": ["nearest_players", "nearest_visible_player", "nearest_visible_attackable_player",
                                     "nearest_visible_attackable_players"]},
    "HURT_BY": {"class": "HurtBySensor", "rate": 20, "digest": "db5fd711836d", "requires": ["hurt_by", "hurt_by_entity"]},
    # (TemptingSensor.forAnimal: what tempts is what its Animal says is food.)
    "FOOD_TEMPTATIONS": {"class": "TemptingSensor", "rate": 20, "digest": "9d2c4f0042f9", "requires": ["tempting_player"]},
    "NEAREST_ADULT": {"class": "AdultSensor", "rate": 20, "digest": "fd375661834e",
                      "requires": ["nearest_visible_adult", "nearest_visible_living_entities"]},
    # "new MobSensor(5, Armadillo::isScaredBy, Armadillo::canStayRolledUp, DANGER_DETECTED_RECENTLY, 80)" - SensorType's.
    "ARMADILLO_SCARE_DETECTED": {"class": "MobSensor", "rate": 5, "digest": "9c97cde3266b", "requires": ["nearest_living_entities"]},
    "HOGLIN_SPECIFIC_SENSOR": {"class": "HoglinSpecificSensor", "rate": 20, "digest": "2beee5622b44",    # (server/mobs/mob_hoglins.cpp)
                               "requires": ["nearest_visible_living_entities", "nearest_repellent", "nearest_visible_adult_piglin",
                                            "nearest_visible_adult_hoglins", "visible_adult_piglin_count", "visible_adult_hoglin_count"]},
    "NEAREST_ITEMS": {"class": "NearestItemSensor", "rate": 20, "digest": "7ded884bc819", "requires": ["nearest_visible_wanted_item"]},
    # (a frog's: mob_frog.cpp. NearestVisibleLivingEntitySensor's requires(): the memory it sets, and whom it is taken
    # from; the frog's is that set and the one more it reads.)
    "FROG_ATTACKABLES": {"class": "FrogAttackablesSensor", "rate": 20, "digest": "61eaa0cfa077",
                         "requires": ["nearest_attackable", "nearest_visible_living_entities", "unreachable_tongue_targets"]},
    # (new TemptingSensor(FrogAi.getTemptations()): #frog_food, which is what its Animal says is food.)
    "FROG_TEMPTATIONS": {"class": "TemptingSensor", "rate": 20, "digest": "9d2c4f0042f9", "requires": ["tempting_player"]},
    "IS_IN_WATER": {"class": "IsInWaterSensor", "rate": 20, "digest": "6b8990ff8373", "requires": ["is_in_water"]},
}

# ---- a kind of behaviour: its class - or, of one that a static method makes (BehaviorBuilder.create), the class
# that method is of - its shape, its entry condition, how long it runs, and the digest of the bytecode
# server/mobs/behaviors_*.cpp was written from. The order is the id of a kind in C++ (gen::mobs::kBehavior*).
#   shape     "behavior"   a class of Behavior: checkExtraStartConditions, start, canStillUse, tick, stop - and a
#                          time it runs for, drawn between its two bounds
#             "oneshot"    BehaviorBuilder.create: memory conditions, then a trigger - started and stopped in one tick
#             "nothing"    DoNothing              "gate"  GateBehavior, RunOne: rows with children
#             "triggers"   TriggerGate, "sequence" BehaviorBuilder.sequence: one-shots over one-shots, which are its children
#   requires  entryCondition, or the memories of a one-shot's group(...), in the order they are asked in.
#             "memory": the row's own memory (CountDownCooldownTicks: present) - and in a list, OWN is the one
#             the row was made with (a memory type that is an argument of the method that makes the behaviour)
#   duration  (min, max) as its constructor hands them to Behavior's; "args": they are the row's (`duration`)
#   no_timeout  it overrides timedOut: never
#             OWN2 is a second one (`memory2`)
OWN = "<the row's memory>"
OWN2 = "<the row's second memory>"
BEHAVIORS = {
    # ---- what moves and turns it (behaviors_core.cpp)
    "Swim": {"shape": "behavior", "requires": [], "duration": (60, 60), "digest": {"Swim": "4ede7e56cb1a"}},
    "LookAtTargetSink": {"shape": "behavior", "requires": [("look_target", P)], "duration": "args", "digest": {"LookAtTargetSink": "a0b091f397cd"}},
    "MoveToTargetSink": {"shape": "behavior", "duration": (150, 250), "digest": {"MoveToTargetSink": "a2cabe038ac2"},
                         "requires": [("cant_reach_walk_target_since", R), ("path", A), ("walk_target", P)]},
    "CountDownCooldownTicks": {"shape": "behavior", "requires": "memory", "duration": (60, 60), "no_timeout": True,
                               "digest": {"CountDownCooldownTicks": "b6ee0d6e3a86"}},
    "SetEntityLookTargetSometimes": {"shape": "oneshot", "requires": [("look_target", A), ("nearest_visible_living_entities", P)],
                                     "digest": {"SetEntityLookTargetSometimes": "e027ef1a4eba", "SetEntityLookTargetSometimes$Ticker": "d6b42274a638"}},
    "RandomLookAround": {"shape": "behavior", "requires": [("look_target", A), ("gaze_cooldown_ticks", A)], "duration": (60, 60),
                         "digest": {"RandomLookAround": "83e9029e8d2b"}},
    "RandomStroll": {"shape": "oneshot", "requires": [("walk_target", A)], "digest": {"RandomStroll": "8f42e028d354"}},
    "SetWalkTargetFromLookTarget": {"shape": "oneshot", "requires": [("walk_target", A), ("look_target", P)],
                                    "digest": {"SetWalkTargetFromLookTarget": "0ca9cc836728"}},
    "DoNothing": {"shape": "nothing", "requires": [], "duration": "args", "digest": {"DoNothing": "11d0f290723a"}},
    "RunOne": {"shape": "gate", "digest": {"RunOne": "1c3658184b2d"}},
    # ---- an animal's (behaviors_core.cpp)
    "AnimalPanic": {"shape": "behavior", "requires": [("is_panicking", R), ("hurt_by", R)], "duration": (100, 120),
                    "digest": {"AnimalPanic": "7ea32970ee32"}},
    "AnimalMakeLove": {"shape": "behavior", "duration": (110, 110), "digest": {"AnimalMakeLove": "d8331ce80933"},
                       "requires": [("nearest_visible_living_entities", P), ("breed_target", A), ("walk_target", R),
                                    ("look_target", R), ("is_panicking", A)]},
    "FollowTemptation": {"shape": "behavior", "duration": (60, 60), "no_timeout": True, "digest": {"FollowTemptation": "11cd28902eb1"},
                         "requires": [("look_target", R), ("walk_target", R), ("temptation_cooldown_ticks", A),
                                      ("tempting_player", P), ("breed_target", A), ("is_panicking", A)]},
    "BabyFollowAdult": {"shape": "oneshot", "requires": [("nearest_visible_adult", P), ("look_target", R), ("walk_target", A)],
                        "digest": {"BabyFollowAdult": "6a80e9f60af2"}},
    # ---- a fight (behaviors_fight.cpp)
    "StartAttacking": {"shape": "oneshot", "requires": [("attack_target", A), ("cant_reach_walk_target_since", R)],
                       "digest": {"StartAttacking": "fc3ce86d68b1"}},
    "SetWalkTargetFromAttackTargetIfTargetOutOfReach": {
        "shape": "oneshot", "digest": {"SetWalkTargetFromAttackTargetIfTargetOutOfReach": "511692ff87da"},
        "requires": [("walk_target", R), ("look_target", R), ("attack_target", P), ("nearest_visible_living_entities", R)]},
    "MeleeAttack": {"shape": "oneshot", "digest": {"MeleeAttack": "bbf6a16fa91c"},
                    "requires": [("look_target", R), ("attack_target", P), ("attack_cooling_down", A),
                                 ("nearest_visible_living_entities", P)]},
    "StopAttackingIfTargetInvalid": {"shape": "oneshot", "requires": [("attack_target", P), ("cant_reach_walk_target_since", R)],
                                     "digest": {"StopAttackingIfTargetInvalid": "97c4ed80b777"}},
    # ---- an armadillo's own (mob_armadillo.cpp): the inner classes of ArmadilloAi, and its static one-shot
    "ArmadilloAi$ArmadilloPanic": {"shape": "behavior", "requires": [("is_panicking", R), ("hurt_by", R)], "duration": (100, 120),
                                   "digest": {ENTITY + "animal.armadillo.ArmadilloAi$ArmadilloPanic": "993905d30611", "AnimalPanic": "7ea32970ee32"}},
    # (An anonymous class: an operator is told of it by no name at all.)
    "ArmadilloAi$1": {"id": "ArmadilloMoveToTargetSink", "shape": "behavior", "duration": (150, 250),
                      "requires": [("cant_reach_walk_target_since", R), ("path", A), ("walk_target", P)],
                      "digest": {ENTITY + "animal.armadillo.ArmadilloAi$1": "80fad7120168", "MoveToTargetSink": "a2cabe038ac2"}},
    # ("super(Map.of(), BALL_UP_STAY_IN_STATE)": five minutes.)
    "ArmadilloAi$ArmadilloBallUp": {"shape": "behavior", "requires": [], "duration": (6000, 6000),
                                    "digest": {ENTITY + "animal.armadillo.ArmadilloAi$ArmadilloBallUp": "29b0b8528009"}},
    "ArmadilloAi.ARMADILLO_ROLLING_OUT": {"id": "ArmadilloRollOut", "shape": "oneshot", "requires": [("danger_detected_recently", A)],
                                          "digest": {ENTITY + "animal.armadillo.ArmadilloAi": "e17983340c1e"}},
    # ---- a camel's own (mob_camel.cpp): the inner classes of CamelAi
    "CamelAi$CamelPanic": {"shape": "behavior", "requires": [("is_panicking", R), ("hurt_by", R)], "duration": (100, 120),
                           "digest": {ENTITY + "animal.camel.CamelAi$CamelPanic": "f5a52e933600", "AnimalPanic": "7ea32970ee32"}},
    # ("super(ImmutableMap.of())": Behavior's own sixty ticks - it goes on for none of them.)
    "CamelAi$RandomSitting": {"shape": "behavior", "requires": [], "duration": (60, 60),
                              "digest": {ENTITY + "animal.camel.CamelAi$RandomSitting": "cd0be8049a18"}},
    # ---- what a memory drives it from, and what makes it forget (behaviors_away.cpp): a hoglin's, a piglin's
    "BecomePassiveIfMemoryPresent": {"shape": "oneshot", "requires": [("attack_target", R), ("pacified", A), (OWN, P)],
                                     "digest": {"BecomePassiveIfMemoryPresent": "1ac03801c8ed"}},
    "SetWalkTargetAwayFrom": {"shape": "oneshot", "requires": [("walk_target", R), (OWN, P)],
                              "digest": {"SetWalkTargetAwayFrom": "44c3e98cdf22"}},
    "EraseMemoryIf": {"shape": "oneshot", "requires": [(OWN, P)], "digest": {"EraseMemoryIf": "aaf2c2c86d07"}},
    # ---- a sniffer's (mob_sniffer.cpp): the inner classes of SnifferAi - three of them anonymous - and, of behaviors_core.cpp,
    # the look at somebody that asks for no interval. (The warden has a Digging and a Sniffing of its own: hence the ids.)
    "SetEntityLookTarget": {"shape": "oneshot", "requires": [("look_target", A), ("nearest_visible_living_entities", P)],
                            "digest": {"SetEntityLookTarget": "f70efdf8ba3f"}},
    "SnifferAi$1": {"id": "SnifferPanic", "shape": "behavior", "requires": [("is_panicking", R), ("hurt_by", R)], "duration": (100, 120),
                    "digest": {ENTITY + "animal.sniffer.SnifferAi$1": "3e0267b28885", "AnimalPanic": "7ea32970ee32"}},
    "SnifferAi$2": {"id": "SnifferMakeLove", "shape": "behavior", "duration": (110, 110),
                    "requires": [("nearest_visible_living_entities", P), ("breed_target", A), ("walk_target", R),
                                 ("look_target", R), ("is_panicking", A)],
                    "digest": {ENTITY + "animal.sniffer.SnifferAi$2": "052695091ad3", "AnimalMakeLove": "d8331ce80933"}},
    "SnifferAi$3": {"id": "SnifferFollowTemptation", "shape": "behavior", "duration": (60, 60), "no_timeout": True,
                    "requires": [("look_target", R), ("walk_target", R), ("temptation_cooldown_ticks", A),
                                 ("tempting_player", P), ("breed_target", A), ("is_panicking", A)],
                    "digest": {ENTITY + "animal.sniffer.SnifferAi$3": "e97c7ddf4cb1", "FollowTemptation": "11cd28902eb1"}},
    "SnifferAi$Digging": {"id": "SnifferDigging", "shape": "behavior", "duration": "args",
                          "requires": [("is_panicking", A), ("walk_target", A), ("sniffer_digging", P), ("sniff_cooldown", A)],
                          "digest": {ENTITY + "animal.sniffer.SnifferAi$Digging": "080d53a83e6b"}},
    "SnifferAi$FinishedDigging": {"id": "SnifferFinishedDigging", "shape": "behavior", "duration": "args",
                                  "requires": [("is_panicking", A), ("walk_target", A), ("sniffer_digging", P), ("sniff_cooldown", P)],
                                  "digest": {ENTITY + "animal.sniffer.SnifferAi$FinishedDigging": "caad72bfab30"}},
    "SnifferAi$FeelingHappy": {"id": "SnifferFeelingHappy", "shape": "behavior", "duration": "args", "requires": [("sniffer_happy", P)],
                               "digest": {ENTITY + "animal.sniffer.SnifferAi$FeelingHappy": "16c68ee13efa"}},
    "SnifferAi$Scenting": {"id": "SnifferScenting", "shape": "behavior", "duration": "args",
                           "requires": [("is_panicking", A), ("sniffer_digging", A), ("sniffer_sniffing_target", A),
                                        ("sniffer_happy", A), ("breed_target", A)],
                           "digest": {ENTITY + "animal.sniffer.SnifferAi$Scenting": "fc1367817444"}},
    "SnifferAi$Searching": {"id": "SnifferSearching", "shape": "behavior", "duration": (600, 600),
                            "requires": [("walk_target", P), ("is_panicking", A), ("sniffer_sniffing_target", P)],
                            "digest": {ENTITY + "animal.sniffer.SnifferAi$Searching": "635f34a73354"}},
    "SnifferAi$Sniffing": {"id": "SnifferSniffing", "shape": "behavior", "duration": "args",
                           "requires": [("walk_target", A), ("sniffer_sniffing_target", A), ("sniff_cooldown", A)],
                           "digest": {ENTITY + "animal.sniffer.SnifferAi$Sniffing": "0acd1d7b4ff9"}},
    # ---- a long jump (behaviors_jump.cpp)
    "LongJumpMidJump": {"shape": "behavior", "requires": [("look_target", R), ("long_jump_mid_jump", P)], "duration": (100, 100),
                        "digest": {"LongJumpMidJump": "e67b3b8d321e"}},
    "LongJumpToRandomPos": {"shape": "behavior", "duration": (200, 200),
                            "requires": [("look_target", R), ("long_jump_cooldown_ticks", A), ("long_jump_mid_jump", A)],
                            "digest": {"LongJumpToRandomPos": "2cfcf3108aaf", "LongJumpUtil": "c3e3a2eedaf4"}},
    # ---- a goat's ram (mob_goat.cpp)
    "RamTarget": {"shape": "behavior", "requires": [("ram_cooldown_ticks", A), ("ram_target", P)], "duration": (200, 200),
                  "digest": {"RamTarget": "60533cf9ef42"}},
    "PrepareRamNearestTarget": {"shape": "behavior", "duration": (160, 160),
                                "requires": [("look_target", R), ("ram_cooldown_ticks", A), ("nearest_visible_living_entities", P),
                                             ("ram_target", A)],
                                "digest": {"PrepareRamNearestTarget": "30dd687080ba", "PrepareRamNearestTarget$RamCandidate": "5e51d00a704c"}},
    # ---- what walks and swims (behaviors_water.cpp), and a frog's own (mob_frog.cpp)
    "GateBehavior": {"shape": "gate", "digest": {"GateBehavior": "b2a1de1b6e48"}},
    # (BehaviorBuilder.triggerIf(predicate), of no behaviour: it does nothing, and says whether the predicate holds - in
    # a RunOne, that is a turn on which nothing else is started. The predicate is the row's `pre`.)
    "BehaviorBuilder.triggerIf": {"id": "TriggerIf", "shape": "oneshot", "requires": [],
                                  "digest": {"declarative.BehaviorBuilder": "021070bcbcc7"}},
    "RandomStroll.swim": {"id": "RandomSwim", "shape": "oneshot", "requires": [("walk_target", A)], "digest": {"RandomStroll": "8f42e028d354"}},
    "TryFindLand": {"shape": "oneshot", "requires": [("attack_target", A), ("walk_target", A), ("look_target", R)],
                    "digest": {"TryFindLand": "94f49d1737a5"}},
    "TryFindLandNearLiquid": {"shape": "oneshot", "requires": [("attack_target", A), ("walk_target", A), ("look_target", R)],
                              "digest": {"TryFindLandNearLiquid": "d6b2dbe51340"}},
    "TryLaySpawnOnFluidNearLand": {"shape": "oneshot", "requires": [("attack_target", A), ("walk_target", P), ("is_pregnant", P)],
                                   "digest": {"TryLaySpawnOnFluidNearLand": "9af4d85f4885"}},
    "Croak": {"shape": "behavior", "requires": [("walk_target", A)], "duration": (100, 100), "digest": {"Croak": "bca63f510596"}},
    "ShootTongue": {"shape": "behavior", "duration": (100, 100), "digest": {ENTITY + "animal.frog.ShootTongue": "2dd5c66e9e31"},
                    "requires": [("walk_target", A), ("look_target", R), ("attack_target", P), ("is_panicking", A)]},
    "LongJumpToPreferredBlock": {"shape": "behavior", "duration": (200, 200),
                                 "requires": [("look_target", R), ("long_jump_cooldown_ticks", A), ("long_jump_mid_jump", A)],
                                 "digest": {"LongJumpToPreferredBlock": "afb1d2f1c6dc", "LongJumpToRandomPos": "2cfcf3108aaf",
                                            "LongJumpUtil": "c3e3a2eedaf4"}},
    # ---- a creaking's (mob_creaking.cpp): a Swim that jumps only while it may move
    "CreakingAi$1": {"id": "CreakingSwim", "shape": "behavior", "requires": [], "duration": (60, 60),
                     "digest": {ENTITY + "monster.creaking.CreakingAi$1": "e83063d92d9d", "Swim": "4ede7e56cb1a"}},
    # ---- out of water, the way back into it (behaviors_water.cpp): an axolotl's. `n` how far it looks, `f` its speed
    "TryFindLiquid": {"shape": "oneshot", "requires": [("attack_target", A), ("walk_target", A), ("look_target", R)],
                      "digest": {"TryFindLiquid": "6c0600cfd316"}},
    # ---- what several brains share (behaviors_shared.cpp)
    "InteractWithDoor": {"shape": "oneshot", "requires": [("path", P), ("doors_to_close", R), ("nearest_living_entities", R)],
                         "digest": {"InteractWithDoor": "6e88efc95f7e"}},
    # (Of one that does not interrupt a walk WALK_TARGET is asked for as absent: go_to_wanted_item() below makes the row.)
    "GoToWantedItem": {"shape": "oneshot", "digest": {"GoToWantedItem": "05428d352747"},
                       "requires": [("look_target", R), ("walk_target", R), ("nearest_visible_wanted_item", P),
                                    ("item_pickup_cooldown_ticks", R)]},
    "InteractWith": {"shape": "oneshot", "digest": {"InteractWith": "3b1c0b389d2c"},
                     "requires": [(OWN, R), ("look_target", R), ("walk_target", A), ("nearest_visible_living_entities", P)]},
    "SetLookAndInteract": {"shape": "oneshot", "digest": {"SetLookAndInteract": "1a9eeab5d76e"},
                           "requires": [("look_target", R), ("interaction_target", A), ("nearest_visible_living_entities", P)]},
    "GoToTargetLocation": {"shape": "oneshot", "digest": {"GoToTargetLocation": "7c7b4c6d5dfc"},
                           "requires": [(OWN, P), ("attack_target", A), ("walk_target", A), ("look_target", R)]},
    "StopBeingAngryIfTargetDead": {"shape": "oneshot", "requires": [("angry_at", P)], "digest": {"StopBeingAngryIfTargetDead": "86cb31314cfb"}},
    "StrollToPoi": {"shape": "oneshot", "requires": [("walk_target", R), (OWN, P)], "digest": {"StrollToPoi": "0092dd571dd6"}},
    "StrollAroundPoi": {"shape": "oneshot", "requires": [("walk_target", R), (OWN, P)], "digest": {"StrollAroundPoi": "71f548cb684b"}},
    "StrollToPoiList": {"shape": "oneshot", "requires": [("walk_target", R), (OWN, P), (OWN2, P)], "digest": {"StrollToPoiList": "4d60b50460da"}},
    "UpdateActivityFromSchedule": {"shape": "oneshot", "requires": [], "digest": {"UpdateActivityFromSchedule": "bb0d27b9c334"}},
    # (TriggerGate: a one-shot over triggers - no gate: its children are asked, and none of them ever runs.)
    "TriggerGate": {"shape": "triggers", "requires": [], "digest": {"TriggerGate": "c33ccc86f5fd"}},
    "BehaviorBuilder.sequence": {"id": "Sequence", "shape": "sequence", "requires": [],
                                 "digest": {"declarative.BehaviorBuilder": "021070bcbcc7"}},
}

# What BehaviorBuilder.triggerIf asks before a one-shot: a word of the port for the method it names.
PREDICATES = {"": "kPreNone", "isAdult": "kPreAdult", "isBaby": "kPreBaby", "not refuseToMove": "kPreMayMove",
              "onGround": "kPreOnGround", "isInWater": "kPreInWater", "canMove": "kPreCanMove"}
# Whom a StartAttacking takes (its TargetFinder): a word of the port for the method it names.
FINDERS = {"Zoglin.findNearestValidAttackTarget": "kFinderZoglin", "HoglinAi.findNearestValidAttackTarget": "kFinderHoglin",
           "FrogAi.NEAREST_ATTACKABLE": "kFinderFrog", "CreakingAi.NEAREST_VISIBLE_ATTACKABLE_PLAYER": "kFinderCreaking"}
# When a StopAttackingIfTargetInvalid lets one be that it may attack all the same (its StopAttackCondition): a word of the
# port for the method it names. (The first: "return false".)
STOPS = {"": "kStopNever", "not CreakingAi.isAttackTargetStillReachable": "kStopCreaking"}
# Whom a SetEntityLookTarget looks at, beside a type of entity (its Predicate<LivingEntity>): a word of the port for the method
# it names. ("a category": the row's `category`, a MobCategory.)
LOOKS = {"": "kLookAny", "a category": "kLookCategory"}
# Whom an InteractWith asks of the other and of itself (its two filters: "&AgeableMob.canBreed" of both; else anybody).
MEETS = {"": "kMeetsAny", "canBreed": "kMeetsCanBreed"}
# A Brain's schedule (Brain.setSchedule): the environment attribute it is, which a timeline says by the time of day.
SCHEDULES = {"": "kScheduleNone", "villager_activity": "kScheduleVillager", "baby_villager_activity": "kScheduleBabyVillager"}
# What an EraseMemoryIf asks of its mob before it forgets (its Predicate): a word of the port for the method it names.
FORGETS = {"HoglinAi.isBreeding": "kForgetHoglinBreeding", "HoglinAi.wantsToStopFleeing": "kForgetHoglinStopsFleeing"}
MOST_UPDATES = 7     # the most activities an updateActivity goes through (a warden's): Brain::update
# How many of each stand here: what a family enters behind them (tools/mcgen/mobs/) has its function by name (_named).
HERE = {"PREDICATES": len(PREDICATES), "FINDERS": len(FINDERS), "STOPS": len(STOPS), "FORGETS": len(FORGETS), "SENSORS": len(SENSORS), "LOOKS": len(LOOKS)}


def _named(table: dict, what: str, prefix: str) -> list[str]:
    """The words of a table that families entered, without the prefix all of them have: X(Piglin) of kFinderPiglin."""
    out = []
    for word in list(table.values())[HERE[what]:]:
        if not word.startswith(prefix) or not word[len(prefix):].isidentifier():
            die(f"gen_brains.{what}: the word of a family's entry begins with {prefix}: {word}")
        if word[len(prefix):] not in out:
            out.append(word[len(prefix):])
    return out


def kind_id(cls: str) -> str:
    """The name of a kind in C++ (gen::mobs::kBehavior<id>)."""
    return BEHAVIORS[cls].get("id") or re.split(r"[$.]", cls)[-1]


def kind_told(cls: str) -> str:
    """BehaviorControl.debugString of a class of Behavior: Class.getSimpleName - of an anonymous one, nothing."""
    name = re.split(r"[$.]", cls)[-1]
    return "" if name.isdigit() else name


def b(text: str, kind: str, **params) -> dict:
    """A behaviour of an activity: the expression that makes it, as the bytecode has it, and what the port makes of it."""
    return {"text": text, "kind": kind, **params}


def of_method(method: str, row: dict) -> dict:
    """A behaviour that a method of the brain's class makes ("createIdleMovementBehaviors()"): what the activity's line
    has is the call, and the method returns `row` - each is held to its own. (`made_first`: the lines it has before it returns.)"""
    return {**row, "text": f"{method}()", "made_by": method, "made": row["text"]}


def run_one(children: list, requires: tuple | list = ()) -> dict:
    """new RunOne([entryCondition,] [(behaviour, weight) ...])"""
    listed = ", ".join(f"Pair.of({c['text']}, Integer.valueOf({w}))" for c, w in children)
    need = ", ".join(f"MemoryModuleType.{m.upper()}, MemoryStatus.{STATUS[s]}" for m, s in requires)
    text = f"new RunOne(ImmutableMap.of({need}), ImmutableList.of({listed}))" if requires else f"new RunOne(ImmutableList.of({listed}))"
    return {"text": text, "kind": "RunOne", "requires": list(requires), "children": children, "shuffled": True, "run_one": True}


# HoglinAi.createIdleMovementBehaviors
HOGLIN_IDLE_MOVEMENT = run_one([(b("RandomStroll.stroll(0.4f)", "RandomStroll", f=[0.4]), 2),
                                (b("SetWalkTargetFromLookTarget.create(0.4f, 3)", "SetWalkTargetFromLookTarget", f=[0.4], n=[3]), 2),
                                (b("new DoNothing(30, 60)", "DoNothing", duration=(30, 60)), 1)])


def gate(children: list, requires: tuple | list, erases: tuple | list = (), run_one: bool = False) -> dict:
    """new GateBehavior(entryCondition, exitErasedMemories, ORDERED, TRY_ALL or RUN_ONE, [(behaviour, weight) ...]): its children
    are tried in the order they are listed in, every one of them or up to the first that starts; `erases`: what it forgets as it
    stops."""
    listed = ", ".join(f"Pair.of({c['text']}, Integer.valueOf({w}))" for c, w in children)
    need = ", ".join(f"MemoryModuleType.{m.upper()}, MemoryStatus.{STATUS[s]}" for m, s in requires)
    gone = ", ".join(f"MemoryModuleType.{m.upper()}" for m in erases)
    text = (f"new GateBehavior(ImmutableMap.of({need}), ImmutableSet.of({gone}), GateBehavior$OrderPolicy.ORDERED, "
            f"GateBehavior$RunningPolicy.{'RUN_ONE' if run_one else 'TRY_ALL'}, ImmutableList.of({listed}))")
    return {"text": text, "kind": "GateBehavior", "requires": list(requires), "children": children, "erases": list(erases),
            "run_one": run_one}


def trigger_one_shuffled(children: list, text: str | None = None) -> dict:
    """TriggerGate.triggerOneShuffled([(one-shot, weight) ...]): in an order that is drawn, up to the first that triggers - and it
    has triggered itself whatever they say. What its children ask of the memories it does not register (BehaviorBuilder.point has
    none): a type nothing else of the brain names is not there, and they do nothing. `text`: where the list is no ImmutableList.of."""
    listed = ", ".join(f"Pair.of({c['text']}, Integer.valueOf({w}))" for c, w in children)
    return {"text": text or f"TriggerGate.triggerOneShuffled(ImmutableList.of({listed}))", "kind": "TriggerGate", "children": children,
            "shuffled": True, "run_one": True}


def sequence(first: dict, second: dict) -> dict:
    """BehaviorBuilder.sequence(trigger, one-shot): the second, if the first triggers. (Of a triggerIf(predicate) before a
    one-shot with rows of its own `pre` is enough; before a TriggerGate this is it. The first's memories are not registered.)"""
    return {"text": f"BehaviorBuilder.sequence({first['text']}, {second['text']})", "kind": "BehaviorBuilder.sequence",
            "children": [(first, 0), (second, 0)]}


def go_to_wanted_item(text: str, speed: float, interrupts: bool, distance: int, **params) -> dict:
    """GoToWantedItem.create([predicate,] speedModifier, interruptOngoingWalk, maxDistToWalk). The predicate: the row's `pre`."""
    return b(text, "GoToWantedItem", f=[speed], n=[distance],
             requires=[("look_target", R), ("walk_target", R if interrupts else A), ("nearest_visible_wanted_item", P),
                       ("item_pickup_cooldown_ticks", R)], **params)


# ---- the brains: by the mob class that makes one (makeBrain: BRAIN_PROVIDER).
#   sensors     the provider's SensorTypes, in its order (Brain.tickSensors walks a LinkedHashMap)
#   memories    the memory types the provider names in front of them (Brain.provider(memories, sensors, activities)), if it does
#   ai          the class getActivities and updateActivity are of; `ai_digest`: all of it, where it is no mob class
#               (a mob class's methods have a word each in gen_mobs.PORTED_MOBS)
#   activities  getActivities()'s list, in its order. Of each: the method that makes it, its Activity, and its
#               behaviours - `first`: ActivityData.create(activity, first, list) numbers them from there; `pairs`:
#               each has its priority. `requires`: what the activity asks of the memories to be the active one,
#               `erases`: the memory types forgotten when another takes its place ("create(.., list, MEMORY)" is both:
#               `memory`; "create(.., pairs, requirements, memories)": `requires` and `erases`). `set`: the class whose of(...)
#               the bytecode makes them a set with (java.util.Set, if it says none). `before`: the lines in front
#               of the one that makes it
#   update      updateActivity's "setActiveActivityToFirstValid(ImmutableList.of(...))"; `update_first`: what it does before,
#               where that is more than a line (its class's own code has it). None: its class picks its activity otherwise
#               (a villager: UpdateActivityFromSchedule)
#   default     the activity makeBrain says is the default ("brain.setDefaultActivity(Activity.FIGHT)"), where that is not IDLE
#   schedule    the environment attribute its class hands Brain.setSchedule ("villager_activity": SCHEDULES)
#   variant_of  a brain its class makes as well, for a mob that is another by its age or its trade (a villager's): the key of
#               the entry in front of it, which is the one a mob is made with. Its own key is a name for it ("VillagerBaby"),
#               Game::change_brain(row, mobs::kBrainVillagerBaby) gives a mob it. All of a class's stand behind one another.
#   provider    what its provider names for the activities, where that is no lambda of its class; `handed_on`: what
#               getActivities hands a method that makes one of them
#   reads       of a brain whose activities are made otherwise than by a method of `ai` each: its family's own function, which holds
#               the rows to what makes them (called once for all of a class's brains). (A villager's.)
BRAINS = {
    "Armadillo": {
        "class": ENTITY + "animal.armadillo.Armadillo",
        "sensors": ["NEAREST_LIVING_ENTITIES", "HURT_BY", "FOOD_TEMPTATIONS", "NEAREST_ADULT", "ARMADILLO_SCARE_DETECTED"],
        "ai": ENTITY + "animal.armadillo.ArmadilloAi", "ai_digest": "e17983340c1e",
        "activities": [
            {"method": "initCoreActivity", "activity": "core", "first": 0, "rows": [
                b("new Swim(0.8f)", "Swim", f=[0.8]),
                b("new ArmadilloAi$ArmadilloPanic(2)", "ArmadilloAi$ArmadilloPanic", f=[2.0]),
                b("new LookAtTargetSink(45, 90)", "LookAtTargetSink", duration=(45, 90)),
                b("new ArmadilloAi$1()", "ArmadilloAi$1"),
                b("new CountDownCooldownTicks(MemoryModuleType.TEMPTATION_COOLDOWN_TICKS)", "CountDownCooldownTicks",
                  memory="temptation_cooldown_ticks"),
                b("new CountDownCooldownTicks(MemoryModuleType.GAZE_COOLDOWN_TICKS)", "CountDownCooldownTicks",
                  memory="gaze_cooldown_ticks"),
                b("ARMADILLO_ROLLING_OUT", "ArmadilloAi.ARMADILLO_ROLLING_OUT"),
            ]},
            {"method": "initIdleActivity", "activity": "idle", "pairs": True, "rows": [
                (0, b("SetEntityLookTargetSometimes.create(EntityTypes.PLAYER, 6.0f, UniformInt.of(30, 60))",
                      "SetEntityLookTargetSometimes", type="player", f=[6.0], n=[30, 60])),
                (1, b("new AnimalMakeLove(EntityTypes.ARMADILLO, 1, 1)", "AnimalMakeLove", type="armadillo", f=[1.0], n=[1])),
                # (The two lambdas: "return Float.valueOf(1.25f);" and "isBaby() ? 1 : 2.0d" - f[1] a young one's, f[2] a grown one's.)
                (2, run_one([(b("new FollowTemptation(&ArmadilloAi.lambda$initIdleActivity$0, &ArmadilloAi.lambda$initIdleActivity$1)",
                                "FollowTemptation", f=[1.25, 1.0, 2.0]), 1),
                             (b("BabyFollowAdult.create(ADULT_FOLLOW_RANGE, 1.25f)", "BabyFollowAdult", f=[1.25], n=[5, 16]), 1)])),
                (3, b("new RandomLookAround(UniformInt.of(150, 250), 30.0f, 0, 0)", "RandomLookAround", n=[150, 250], f=[30.0, 0.0, 0.0])),
                (4, run_one([(b("RandomStroll.stroll(1)", "RandomStroll", f=[1.0]), 1),
                             (b("SetWalkTargetFromLookTarget.create(1, 3)", "SetWalkTargetFromLookTarget", f=[1.0], n=[3]), 1),
                             (b("new DoNothing(30, 60)", "DoNothing", duration=(30, 60)), 1)],
                            requires=[("walk_target", A)])),
            ]},
            {"method": "initScaredActivity", "activity": "panic", "pairs": True,
             "requires": [("danger_detected_recently", P), ("is_panicking", A)], "rows": [
                (0, b("new ArmadilloAi$ArmadilloBallUp()", "ArmadilloAi$ArmadilloBallUp")),
            ]},
        ],
        "update": ["panic", "idle"],
        # (ADULT_FOLLOW_RANGE: what the rows above say of it.)
        "constants": {"ADULT_FOLLOW_RANGE": "UniformInt.of(5, 16)"},
    },
    "Zoglin": {
        "class": ENTITY + "monster.Zoglin",
        "sensors": ["NEAREST_LIVING_ENTITIES", "NEAREST_PLAYERS"],
        "ai": ENTITY + "monster.Zoglin",
        "activities": [
            {"method": "initCoreActivity", "activity": "core", "first": 0, "rows": [
                b("new LookAtTargetSink(45, 90)", "LookAtTargetSink", duration=(45, 90)),
                b("new MoveToTargetSink()", "MoveToTargetSink"),
            ]},
            {"method": "initIdleActivity", "activity": "idle", "first": 10, "rows": [
                b("StartAttacking.create(&Zoglin.findNearestValidAttackTarget)", "StartAttacking",
                  finder="Zoglin.findNearestValidAttackTarget"),
                b("SetEntityLookTargetSometimes.create(8.0f, UniformInt.of(30, 60))", "SetEntityLookTargetSometimes", f=[8.0], n=[30, 60]),
                run_one([(b("RandomStroll.stroll(0.4f)", "RandomStroll", f=[0.4]), 2),
                         (b("SetWalkTargetFromLookTarget.create(0.4f, 3)", "SetWalkTargetFromLookTarget", f=[0.4], n=[3]), 2),
                         (b("new DoNothing(30, 60)", "DoNothing", duration=(30, 60)), 1)]),
            ]},
            {"method": "initFightActivity", "activity": "fight", "first": 10, "memory": "attack_target", "rows": [
                b("SetWalkTargetFromAttackTargetIfTargetOutOfReach.create(1)", "SetWalkTargetFromAttackTargetIfTargetOutOfReach", f=[1.0]),
                b("BehaviorBuilder.triggerIf(&Zoglin.isAdult, MeleeAttack.create(40))", "MeleeAttack", pre="isAdult", n=[40]),
                b("BehaviorBuilder.triggerIf(&Zoglin.isBaby, MeleeAttack.create(15))", "MeleeAttack", pre="isBaby", n=[15]),
                b("StopAttackingIfTargetInvalid.create()", "StopAttackingIfTargetInvalid"),
            ]},
        ],
        "update": ["fight", "idle"],
    },
    "Camel": {
        "class": ENTITY + "animal.camel.Camel",
        "sensors": ["NEAREST_LIVING_ENTITIES", "HURT_BY", "FOOD_TEMPTATIONS", "NEAREST_ADULT"],
        "ai": ENTITY + "animal.camel.CamelAi", "ai_digest": "164dd7e0bb21",
        "activities": [
            {"method": "initCoreActivity", "activity": "core", "first": 0, "rows": [
                b("new Swim(0.8f)", "Swim", f=[0.8]),
                b("new CamelAi$CamelPanic(4.0f)", "CamelAi$CamelPanic", f=[4.0]),
                b("new LookAtTargetSink(45, 90)", "LookAtTargetSink", duration=(45, 90)),
                b("new MoveToTargetSink()", "MoveToTargetSink"),
                b("new CountDownCooldownTicks(MemoryModuleType.TEMPTATION_COOLDOWN_TICKS)", "CountDownCooldownTicks",
                  memory="temptation_cooldown_ticks"),
                b("new CountDownCooldownTicks(MemoryModuleType.GAZE_COOLDOWN_TICKS)", "CountDownCooldownTicks",
                  memory="gaze_cooldown_ticks"),
            ]},
            {"method": "initIdleActivity", "activity": "idle", "pairs": True, "rows": [
                (0, b("SetEntityLookTargetSometimes.create(EntityTypes.PLAYER, 6.0f, UniformInt.of(30, 60))",
                      "SetEntityLookTargetSometimes", type="player", f=[6.0], n=[30, 60])),
                # ("this(partnerType, 1, 2)": AnimalMakeLove's constructor of one argument.)
                (1, b("new AnimalMakeLove(EntityTypes.CAMEL)", "AnimalMakeLove", type="camel", f=[1.0], n=[2])),
                # (The two lambdas: "return Float.valueOf(2.5f);" and "isBaby() ? 2.5d : 3.5d" - f[1] a young one's, f[2] a grown one's.)
                (2, run_one([(b("new FollowTemptation(&CamelAi.lambda$initIdleActivity$0, &CamelAi.lambda$initIdleActivity$1)",
                                "FollowTemptation", f=[2.5, 2.5, 3.5]), 1),
                             (b("BehaviorBuilder.triggerIf(Predicate.not(&Camel.refuseToMove), BabyFollowAdult.create(ADULT_FOLLOW_RANGE, 2.5f))",
                                "BabyFollowAdult", pre="not refuseToMove", f=[2.5], n=[5, 16]), 1)])),
                (3, b("new RandomLookAround(UniformInt.of(150, 250), 30.0f, 0, 0)", "RandomLookAround", n=[150, 250], f=[30.0, 0.0, 0.0])),
                (4, run_one([(b("BehaviorBuilder.triggerIf(Predicate.not(&Camel.refuseToMove), RandomStroll.stroll(2))", "RandomStroll",
                                pre="not refuseToMove", f=[2.0]), 1),
                             (b("BehaviorBuilder.triggerIf(Predicate.not(&Camel.refuseToMove), SetWalkTargetFromLookTarget.create(2, 3))",
                                "SetWalkTargetFromLookTarget", pre="not refuseToMove", f=[2.0], n=[3]), 1),
                             # (minimalPoseTimeSec: twenty seconds)
                             (b("new CamelAi$RandomSitting(20)", "CamelAi$RandomSitting", n=[20]), 1),
                             (b("new DoNothing(30, 60)", "DoNothing", duration=(30, 60)), 1)],
                            requires=[("walk_target", A)])),
            ]},
        ],
        "update": ["idle"],
        "constants": {"ADULT_FOLLOW_RANGE": "UniformInt.of(5, 16)"},
    },
    "Hoglin": {
        "class": ENTITY + "monster.hoglin.Hoglin",
        "sensors": ["NEAREST_LIVING_ENTITIES", "NEAREST_PLAYERS", "NEAREST_ADULT", "HOGLIN_SPECIFIC_SENSOR"],
        "ai": ENTITY + "monster.hoglin.HoglinAi", "ai_digest": "8fbe0ddcd942",
        "activities": [
            {"method": "initCoreActivity", "activity": "core", "first": 0, "rows": [
                b("new LookAtTargetSink(45, 90)", "LookAtTargetSink", duration=(45, 90)),
                b("new MoveToTargetSink()", "MoveToTargetSink"),
            ]},
            {"method": "initIdleActivity", "activity": "idle", "first": 10, "rows": [
                b("BecomePassiveIfMemoryPresent.create(MemoryModuleType.NEAREST_REPELLENT, 200)", "BecomePassiveIfMemoryPresent",
                  memory="nearest_repellent", n=[200]),
                b("new AnimalMakeLove(EntityTypes.HOGLIN, 0.6f, 2)", "AnimalMakeLove", type="hoglin", f=[0.6], n=[2]),
                b("SetWalkTargetAwayFrom.pos(MemoryModuleType.NEAREST_REPELLENT, 1, 8, 1)", "SetWalkTargetAwayFrom",
                  memory="nearest_repellent", f=[1.0], n=[8, 1]),
                b("StartAttacking.create(&HoglinAi.findNearestValidAttackTarget)", "StartAttacking",
                  finder="HoglinAi.findNearestValidAttackTarget"),
                b("BehaviorBuilder.triggerIf(&Hoglin.isAdult, SetWalkTargetAwayFrom.entity("
                  "MemoryModuleType.NEAREST_VISIBLE_ADULT_PIGLIN, 0.4f, 8, 0))", "SetWalkTargetAwayFrom", pre="isAdult",
                  memory="nearest_visible_adult_piglin", f=[0.4], n=[8, 0]),
                b("SetEntityLookTargetSometimes.create(8.0f, UniformInt.of(30, 60))", "SetEntityLookTargetSometimes", f=[8.0], n=[30, 60]),
                b("BabyFollowAdult.create(ADULT_FOLLOW_RANGE, 0.6f)", "BabyFollowAdult", f=[0.6], n=[5, 16]),
                of_method("createIdleMovementBehaviors", HOGLIN_IDLE_MOVEMENT),
            ]},
            {"method": "initFightActivity", "activity": "fight", "first": 10, "memory": "attack_target", "rows": [
                b("BecomePassiveIfMemoryPresent.create(MemoryModuleType.NEAREST_REPELLENT, 200)", "BecomePassiveIfMemoryPresent",
                  memory="nearest_repellent", n=[200]),
                b("new AnimalMakeLove(EntityTypes.HOGLIN, 0.6f, 2)", "AnimalMakeLove", type="hoglin", f=[0.6], n=[2]),
                b("SetWalkTargetFromAttackTargetIfTargetOutOfReach.create(1)", "SetWalkTargetFromAttackTargetIfTargetOutOfReach", f=[1.0]),
                b("BehaviorBuilder.triggerIf(&Hoglin.isAdult, MeleeAttack.create(40))", "MeleeAttack", pre="isAdult", n=[40]),
                b("BehaviorBuilder.triggerIf(&AgeableMob.isBaby, MeleeAttack.create(15))", "MeleeAttack", pre="isBaby", n=[15]),
                b("StopAttackingIfTargetInvalid.create()", "StopAttackingIfTargetInvalid"),
                b("EraseMemoryIf.create(&HoglinAi.isBreeding, MemoryModuleType.ATTACK_TARGET)", "EraseMemoryIf",
                  memory="attack_target", forgets="HoglinAi.isBreeding"),
            ]},
            {"method": "initRetreatActivity", "activity": "avoid", "first": 10, "memory": "avoid_target", "rows": [
                b("SetWalkTargetAwayFrom.entity(MemoryModuleType.AVOID_TARGET, 1.3f, 15, 0)", "SetWalkTargetAwayFrom",
                  memory="avoid_target", f=[1.3], n=[15, 0]),
                of_method("createIdleMovementBehaviors", HOGLIN_IDLE_MOVEMENT),
                b("SetEntityLookTargetSometimes.create(8.0f, UniformInt.of(30, 60))", "SetEntityLookTargetSometimes", f=[8.0], n=[30, 60]),
                b("EraseMemoryIf.create(&HoglinAi.wantsToStopFleeing, MemoryModuleType.AVOID_TARGET)", "EraseMemoryIf",
                  memory="avoid_target", forgets="HoglinAi.wantsToStopFleeing"),
            ]},
        ],
        "update": ["fight", "avoid", "idle"],
        # (ADULT_FOLLOW_RANGE: what a row above says of it; RETREAT_DURATION: Game::hoglin_avoids.)
        "constants": {"ADULT_FOLLOW_RANGE": "UniformInt.of(5, 16)", "RETREAT_DURATION": "TimeUtil.rangeOfSeconds(5, 20)"},
    },
    "Sniffer": {
        "class": ENTITY + "animal.sniffer.Sniffer",
        "memories": ["sniffer_explored_positions"],
        "sensors": ["NEAREST_LIVING_ENTITIES", "HURT_BY", "NEAREST_PLAYERS", "FOOD_TEMPTATIONS"],
        "ai": ENTITY + "animal.sniffer.SnifferAi", "ai_digest": "1b5f53f9ac65",
        "activities": [
            {"method": "initCoreActivity", "activity": "core", "first": 0, "rows": [
                b("new Swim(0.8f)", "Swim", f=[0.8]),
                b("new SnifferAi$1(2)", "SnifferAi$1", f=[2.0]),
                b("new MoveToTargetSink(500, 700)", "MoveToTargetSink", duration=(500, 700)),
                b("new CountDownCooldownTicks(MemoryModuleType.TEMPTATION_COOLDOWN_TICKS)", "CountDownCooldownTicks",
                  memory="temptation_cooldown_ticks"),
            ]},
            {"method": "initIdleActivity", "activity": "idle", "pairs": True, "requires": [("sniffer_digging", A)], "rows": [
                # ("new AnimalMakeLove(type)": a speed of one, and two blocks are near enough.)
                (0, b("new SnifferAi$2(EntityTypes.SNIFFER)", "SnifferAi$2", type="sniffer", f=[1.0], n=[2])),
                # (The two lambdas: "return Float.valueOf(1.25f);" and "isBaby() ? 2.5d : 3.5d".)
                (1, b("new SnifferAi$3(&SnifferAi.lambda$initIdleActivity$0, &SnifferAi.lambda$initIdleActivity$1)",
                      "SnifferAi$3", f=[1.25, 2.5, 3.5])),
                (2, b("new LookAtTargetSink(45, 90)", "LookAtTargetSink", duration=(45, 90))),
                (3, b("new SnifferAi$FeelingHappy(40, 100)", "SnifferAi$FeelingHappy", duration=(40, 100))),
                (4, run_one([(b("SetWalkTargetFromLookTarget.create(1, 3)", "SetWalkTargetFromLookTarget", f=[1.0], n=[3]), 2),
                             (b("new SnifferAi$Scenting(40, 80)", "SnifferAi$Scenting", duration=(40, 80)), 1),
                             (b("new SnifferAi$Sniffing(40, 80)", "SnifferAi$Sniffing", duration=(40, 80)), 1),
                             (b("SetEntityLookTarget.create(EntityTypes.PLAYER, 6.0f)", "SetEntityLookTarget", type="player", f=[6.0]), 1),
                             (b("RandomStroll.stroll(1)", "RandomStroll", f=[1.0]), 1),
                             (b("new DoNothing(5, 20)", "DoNothing", duration=(5, 20)), 2)])),
            ]},
            {"method": "initSniffingActivity", "activity": "sniff", "pairs": True,
             "requires": [("is_panicking", A), ("sniffer_sniffing_target", P), ("walk_target", P)], "rows": [
                (0, b("new SnifferAi$Searching()", "SnifferAi$Searching")),
            ]},
            {"method": "initDigActivity", "activity": "dig", "pairs": True,
             "requires": [("is_panicking", A), ("walk_target", A), ("sniffer_digging", P)], "rows": [
                (0, b("new SnifferAi$Digging(160, 180)", "SnifferAi$Digging", duration=(160, 180))),
                # ("super(Map.of(..), finishedDiggingDuration, finishedDiggingDuration)")
                (0, b("new SnifferAi$FinishedDigging(40)", "SnifferAi$FinishedDigging", duration=(40, 40))),
            ]},
        ],
        "update": ["dig", "sniff", "idle"],
    },
    "Goat": {
        "class": ENTITY + "animal.goat.Goat",
        "sensors": ["NEAREST_LIVING_ENTITIES", "NEAREST_PLAYERS", "NEAREST_ITEMS", "NEAREST_ADULT", "HURT_BY", "FOOD_TEMPTATIONS"],
        "ai": ENTITY + "animal.goat.GoatAi", "ai_digest": "bc0403b3cb5a",
        "activities": [
            {"method": "initCoreActivity", "activity": "core", "first": 0, "rows": [
                b("new Swim(0.8f)", "Swim", f=[0.8]),
                b("new AnimalPanic(2)", "AnimalPanic", f=[2.0]),
                b("new LookAtTargetSink(45, 90)", "LookAtTargetSink", duration=(45, 90)),
                b("new MoveToTargetSink()", "MoveToTargetSink"),
                b("new CountDownCooldownTicks(MemoryModuleType.TEMPTATION_COOLDOWN_TICKS)", "CountDownCooldownTicks",
                  memory="temptation_cooldown_ticks"),
                b("new CountDownCooldownTicks(MemoryModuleType.LONG_JUMP_COOLDOWN_TICKS)", "CountDownCooldownTicks",
                  memory="long_jump_cooldown_ticks"),
                b("new CountDownCooldownTicks(MemoryModuleType.RAM_COOLDOWN_TICKS)", "CountDownCooldownTicks",
                  memory="ram_cooldown_ticks"),
            ]},
            {"method": "initIdleActivity", "activity": "idle", "pairs": True, "set": "ImmutableSet",
             "requires": [("ram_cooldown_ticks", P), ("long_jump_cooldown_ticks", P)], "rows": [
                (0, b("SetEntityLookTargetSometimes.create(EntityTypes.PLAYER, 6.0f, UniformInt.of(30, 60))",
                      "SetEntityLookTargetSometimes", type="player", f=[6.0], n=[30, 60])),
                # ("AnimalMakeLove(partnerType) { this(partnerType, 1.0f, 2); }")
                (0, b("new AnimalMakeLove(EntityTypes.GOAT)", "AnimalMakeLove", type="goat", f=[1.0], n=[2])),
                # (The lambda: "return Float.valueOf(1.25f);" - and "this(speedModifier, mob -> 2.5)": f[1], f[2].)
                (1, b("new FollowTemptation(&GoatAi.lambda$initIdleActivity$0)", "FollowTemptation", f=[1.25, 2.5, 2.5])),
                (2, b("BabyFollowAdult.create(ADULT_FOLLOW_RANGE, 1.25f)", "BabyFollowAdult", f=[1.25], n=[5, 16])),
                (3, run_one([(b("RandomStroll.stroll(1)", "RandomStroll", f=[1.0]), 2),
                             (b("SetWalkTargetFromLookTarget.create(1, 3)", "SetWalkTargetFromLookTarget", f=[1.0], n=[3]), 2),
                             (b("new DoNothing(30, 60)", "DoNothing", duration=(30, 60)), 1)])),
            ]},
            {"method": "initLongJumpActivity", "activity": "long_jump", "pairs": True, "set": "ImmutableSet",
             "requires": [("tempting_player", A), ("breed_target", A), ("walk_target", A), ("long_jump_cooldown_ticks", A)], "rows": [
                (0, b("new LongJumpMidJump(TIME_BETWEEN_LONG_JUMPS, SoundEvents.GOAT_STEP)", "LongJumpMidJump", n=[600, 1200])),
                (1, b("new LongJumpToRandomPos(TIME_BETWEEN_LONG_JUMPS, 5, 5, 3.5714288f, &GoatAi.lambda$initLongJumpActivity$0)",
                      "LongJumpToRandomPos", f=[3.5714288, 5.0, 5.0], n=[600, 1200])),
            ]},
            # (The lambdas - a screaming goat's times and sounds, a young one's force -: mob_goat.cpp.)
            {"method": "initRamActivity", "activity": "ram", "pairs": True, "set": "ImmutableSet",
             "requires": [("tempting_player", A), ("breed_target", A), ("ram_cooldown_ticks", A)], "rows": [
                (0, b("new RamTarget(&GoatAi.lambda$initRamActivity$0, RAM_TARGET_CONDITIONS, 3.0f, &GoatAi.lambda$initRamActivity$1, "
                      "&GoatAi.lambda$initRamActivity$2, &GoatAi.lambda$initRamActivity$3)", "RamTarget", f=[3.0, 1.0, 2.5])),
                (1, b("new PrepareRamNearestTarget(&GoatAi.lambda$initRamActivity$4, 4, 7, 1.25f, RAM_TARGET_CONDITIONS, 20, "
                      "&GoatAi.lambda$initRamActivity$5)", "PrepareRamNearestTarget", f=[1.25], n=[4, 7, 20])),
            ]},
        ],
        "update": ["ram", "long_jump", "idle"],
        "constants": {"ADULT_FOLLOW_RANGE": "UniformInt.of(5, 16)", "TIME_BETWEEN_LONG_JUMPS": "UniformInt.of(600, 1200)",
                      "TIME_BETWEEN_RAMS": "UniformInt.of(600, 6000)", "TIME_BETWEEN_RAMS_SCREAMER": "UniformInt.of(100, 300)",
                      "RAM_TARGET_CONDITIONS": "TargetingConditions.forCombat().selector(&GoatAi.lambda$static$0)"},
    },
    "Frog": {
        "class": ENTITY + "animal.frog.Frog",
        "sensors": ["NEAREST_LIVING_ENTITIES", "HURT_BY", "FROG_ATTACKABLES", "FROG_TEMPTATIONS", "IS_IN_WATER"],
        "ai": ENTITY + "animal.frog.FrogAi", "ai_digest": "99ed975f2543",
        "activities": [
            {"method": "initCoreActivity", "activity": "core", "first": 0, "rows": [
                b("new AnimalPanic(2)", "AnimalPanic", f=[2.0]),
                b("new LookAtTargetSink(45, 90)", "LookAtTargetSink", duration=(45, 90)),
                b("new MoveToTargetSink()", "MoveToTargetSink"),
                b("new CountDownCooldownTicks(MemoryModuleType.TEMPTATION_COOLDOWN_TICKS)", "CountDownCooldownTicks",
                  memory="temptation_cooldown_ticks"),
                b("new CountDownCooldownTicks(MemoryModuleType.LONG_JUMP_COOLDOWN_TICKS)", "CountDownCooldownTicks",
                  memory="long_jump_cooldown_ticks"),
            ]},
            {"method": "initIdleActivity", "activity": "idle", "pairs": True, "set": "ImmutableSet",
             "requires": [("long_jump_mid_jump", A), ("is_in_water", A)], "rows": [
                (0, b("SetEntityLookTargetSometimes.create(EntityTypes.PLAYER, 6.0f, UniformInt.of(30, 60))",
                      "SetEntityLookTargetSometimes", type="player", f=[6.0], n=[30, 60])),
                (0, b("new AnimalMakeLove(EntityTypes.FROG)", "AnimalMakeLove", type="frog", f=[1.0], n=[2])),
                # (Its lambda: "return Float.valueOf(1.25f);" - and FollowTemptation's own 2.5 for both of its distances.)
                (1, b("new FollowTemptation(&FrogAi.lambda$initIdleActivity$0)", "FollowTemptation", f=[1.25, 2.5, 2.5])),
                # (The two lambdas of each: "canAttack(body)" - it is not breeding - and its NEAREST_ATTACKABLE.)
                (2, b("StartAttacking.create(&FrogAi.lambda$initIdleActivity$1, &FrogAi.lambda$initIdleActivity$2)",
                      "StartAttacking", finder="FrogAi.NEAREST_ATTACKABLE")),
                (3, b("TryFindLand.create(6, 1)", "TryFindLand", f=[1.0], n=[6])),
                (4, run_one([(b("RandomStroll.stroll(1)", "RandomStroll", f=[1.0]), 1),
                             (b("SetWalkTargetFromLookTarget.create(1, 3)", "SetWalkTargetFromLookTarget", f=[1.0], n=[3]), 1),
                             (b("new Croak()", "Croak"), 3),
                             (b("BehaviorBuilder.triggerIf(&Entity.onGround)", "BehaviorBuilder.triggerIf", pre="onGround"), 2)],
                            requires=[("walk_target", A)])),
            ]},
            {"method": "initSwimActivity", "activity": "swim", "pairs": True, "set": "ImmutableSet",
             "requires": [("long_jump_mid_jump", A), ("is_in_water", P)], "rows": [
                (0, b("SetEntityLookTargetSometimes.create(EntityTypes.PLAYER, 6.0f, UniformInt.of(30, 60))",
                      "SetEntityLookTargetSometimes", type="player", f=[6.0], n=[30, 60])),
                (1, b("new FollowTemptation(&FrogAi.lambda$initSwimActivity$0)", "FollowTemptation", f=[1.25, 2.5, 2.5])),
                (2, b("StartAttacking.create(&FrogAi.lambda$initSwimActivity$1, &FrogAi.lambda$initSwimActivity$2)",
                      "StartAttacking", finder="FrogAi.NEAREST_ATTACKABLE")),
                (3, b("TryFindLand.create(8, 1.5f)", "TryFindLand", f=[1.5], n=[8])),
                # (stroll(1, 1): stroll(speed, mayStrollFromWater), which is what stroll(speed) is.)
                (5, gate([(b("RandomStroll.swim(0.75f)", "RandomStroll.swim", f=[0.75]), 1),
                          (b("RandomStroll.stroll(1, 1)", "RandomStroll", f=[1.0]), 1),
                          (b("SetWalkTargetFromLookTarget.create(1, 3)", "SetWalkTargetFromLookTarget", f=[1.0], n=[3]), 1),
                          (b("BehaviorBuilder.triggerIf(&Entity.isInWater)", "BehaviorBuilder.triggerIf", pre="isInWater"), 5)],
                         requires=[("walk_target", A)])),
            ]},
            {"method": "initLaySpawnActivity", "activity": "lay_spawn", "pairs": True, "set": "ImmutableSet",
             "requires": [("long_jump_mid_jump", A), ("is_pregnant", P)], "rows": [
                (0, b("SetEntityLookTargetSometimes.create(EntityTypes.PLAYER, 6.0f, UniformInt.of(30, 60))",
                      "SetEntityLookTargetSometimes", type="player", f=[6.0], n=[30, 60])),
                (1, b("StartAttacking.create(&FrogAi.lambda$initLaySpawnActivity$0, &FrogAi.lambda$initLaySpawnActivity$1)",
                      "StartAttacking", finder="FrogAi.NEAREST_ATTACKABLE")),
                (2, b("TryFindLandNearLiquid.create(8, 1, FluidTags.FROG_TRIES_TO_FIND_LAND_NEAR)", "TryFindLandNearLiquid",
                      f=[1.0], n=[8])),
                (3, b("TryLaySpawnOnFluidNearLand.create(Blocks.FROGSPAWN)", "TryLaySpawnOnFluidNearLand")),
                (4, run_one([(b("RandomStroll.stroll(1)", "RandomStroll", f=[1.0]), 2),
                             (b("SetWalkTargetFromLookTarget.create(1, 3)", "SetWalkTargetFromLookTarget", f=[1.0], n=[3]), 1),
                             (b("new Croak()", "Croak"), 2),
                             (b("BehaviorBuilder.triggerIf(&Entity.onGround)", "BehaviorBuilder.triggerIf", pre="onGround"), 1)])),
            ]},
            {"method": "initTongueActivity", "activity": "tongue", "first": 0, "memory": "attack_target", "rows": [
                b("StopAttackingIfTargetInvalid.create()", "StopAttackingIfTargetInvalid"),
                b("new ShootTongue(SoundEvents.FROG_TONGUE, SoundEvents.FROG_EAT)", "ShootTongue"),
            ]},
            {"method": "initJumpActivity", "activity": "long_jump", "pairs": True, "set": "ImmutableSet",
             "requires": [("tempting_player", A), ("breed_target", A), ("long_jump_cooldown_ticks", A), ("is_in_water", A)], "rows": [
                (0, b("new LongJumpMidJump(TIME_BETWEEN_LONG_JUMPS, SoundEvents.FROG_STEP)", "LongJumpMidJump", n=[100, 140])),
                (1, b("new LongJumpToPreferredBlock(TIME_BETWEEN_LONG_JUMPS, 2, 4, 3.5714288f, &FrogAi.lambda$initJumpActivity$0, "
                      "BlockTags.FROG_PREFER_JUMP_TO, 0.5f, &FrogAi.isAcceptableLandingSpot)", "LongJumpToPreferredBlock",
                      f=[3.5714288, 2.0, 4.0], n=[100, 140])),
            ]},
        ],
        "update": ["tongue", "lay_spawn", "long_jump", "swim", "idle"],
        "constants": {"TIME_BETWEEN_LONG_JUMPS": "UniformInt.of(100, 140)"},
    },
    "Creaking": {
        "class": ENTITY + "monster.creaking.Creaking",
        "sensors": ["NEAREST_LIVING_ENTITIES", "NEAREST_PLAYERS"],
        "ai": ENTITY + "monster.creaking.CreakingAi", "ai_digest": "24275b25b7a1",
        # (Its provider names getActivities itself, which hands the creaking on to the one activity that asks it.)
        "provider": "&CreakingAi.getActivities", "handed_on": {"initFightActivity": "creaking"},
        "activities": [
            {"method": "initCoreActivity", "activity": "core", "first": 0, "rows": [
                b("new CreakingAi$1(0.8f)", "CreakingAi$1", f=[0.8]),
                b("new LookAtTargetSink(45, 90)", "LookAtTargetSink", duration=(45, 90)),
                b("new MoveToTargetSink()", "MoveToTargetSink"),
            ]},
            {"method": "initIdleActivity", "activity": "idle", "first": 10, "rows": [
                # (Its two lambdas: "return mob.isActive();" and its NEAREST_VISIBLE_ATTACKABLE_PLAYER.)
                b("StartAttacking.create(&CreakingAi.lambda$initIdleActivity$0, &CreakingAi.lambda$initIdleActivity$1)",
                  "StartAttacking", finder="CreakingAi.NEAREST_VISIBLE_ATTACKABLE_PLAYER"),
                b("SetEntityLookTargetSometimes.create(8.0f, UniformInt.of(30, 60))", "SetEntityLookTargetSometimes", f=[8.0], n=[30, 60]),
                run_one([(b("RandomStroll.stroll(0.3f)", "RandomStroll", f=[0.3]), 2),
                         (b("SetWalkTargetFromLookTarget.create(0.3f, 3)", "SetWalkTargetFromLookTarget", f=[0.3], n=[3]), 2),
                         (b("new DoNothing(30, 60)", "DoNothing", duration=(30, 60)), 1)]),
            ]},
            # (What it asks for is a set, and no memory is forgotten when another takes its place.)
            {"method": "initFightActivity", "activity": "fight", "first": 10, "set": "ImmutableSet",
             "requires": [("attack_target", P)], "rows": [
                b("SetWalkTargetFromAttackTargetIfTargetOutOfReach.create(1)", "SetWalkTargetFromAttackTargetIfTargetOutOfReach", f=[1.0]),
                b("MeleeAttack.create(&Creaking.canMove, 40)", "MeleeAttack", pre="canMove", n=[40]),
                b("StopAttackingIfTargetInvalid.create(&CreakingAi.lambda$initFightActivity$0[body])", "StopAttackingIfTargetInvalid",
                  stops="not CreakingAi.isAttackTargetStillReachable"),
            ]},
        ],
        # (While it may not move it is idle, whatever it remembers: Game::creaking_step.)
        "update": ["fight", "idle"],
        "update_first": ["if (creaking.canMove()) goto L17;", "creaking.getBrain().useDefaultActivity();", "goto L33;"],
    },
}


def java_hash(text: str) -> int:
    """String.hashCode"""
    h = 0
    for ch in text:
        h = (31 * h + ord(ch)) & 0xFFFFFFFF
    return h


def bucket_of(name: str, capacity: int = 16) -> int:
    """Where a HashMap of that many buckets keeps a key of this hash: "(h ^ (h >>> 16)) & (n - 1)"."""
    h = java_hash(name)
    return (h ^ (h >> 16)) & (capacity - 1)


def _needs(row: dict) -> list:
    """The entry condition of a behaviour (or the memories of its group), with the row's own memory where it names one."""
    need = row["requires"] if "requires" in row else BEHAVIORS[row["kind"]]["requires"]
    if need == "memory":
        return [(row["memory"], P)]
    return [(row["memory"] if m == OWN else row["memory2"] if m == OWN2 else m, s) for m, s in need]


def brains_here() -> dict:
    """BRAINS, without those that are named and not written yet ({"left_out": who has it}: a family that enters a class whose brain
    is another family's). A type of such a class has no mind until its brain is there (gen_mobs.emit)."""
    return {name: brain for name, brain in BRAINS.items() if "left_out" not in brain}


def _activity_line(act: dict) -> str:
    """What the method that makes an activity returns, as `pseudo` prints it, of the rows entered here."""
    name = act["activity"].upper()
    tail = ""
    if act.get("requires"):
        tail = f", {act.get('set', 'Set')}.of(" + ", ".join(f"Pair.of(MemoryModuleType.{m.upper()}, MemoryStatus.{STATUS[s]})" for m, s in act["requires"]) + ")"
    if act.get("erases"):
        tail += f", {act.get('set', 'Set')}.of(" + ", ".join(f"MemoryModuleType.{m.upper()}" for m in act["erases"]) + ")"
    if act.get("pairs"):
        rows = ", ".join(f"Pair.of(Integer.valueOf({prio}), {row['text']})" for prio, row in act["rows"])
        return f"return ActivityData.create(Activity.{name}, ImmutableList.of({rows}){tail});"
    rows = ", ".join(row["text"] for row in act["rows"])
    if act.get("memory"):
        tail = f", MemoryModuleType.{act['memory'].upper()}"
    return f"return ActivityData.create(Activity.{name}, {act['first']}, ImmutableList.of({rows}){tail});"


def registered_as(version: str, fields_of, name: str) -> tuple:
    """(the key a memory type is registered by, its codec or None, the type of its value), of MemoryModuleType's field."""
    text = fields_of(version, AI + "memory.MemoryModuleType")
    m = re.search(rf'^    {name.upper()} = register\("(\w+)"(?:, (.*))?\);$', text, re.M)
    field = re.search(rf"public static final MemoryModuleType<(.*)> {name.upper()};", text)
    if not m or not field:
        die(f"MemoryModuleType has no field {name.upper()}: gen_brains.MEMORIES")
    return m.group(1), m.group(2), field.group(1)


def check(version: str, methods_of, digest_of, fields_of) -> None:
    """Every entry against the jar. `methods_of(version, class)`: {method: its lines}; `digest_of(version, class)`;
    `fields_of(version, class)`: the class as `pseudo` prints it with its fields."""
    def held(cls: str, digest: str, what: str) -> None:
        now = digest_of(version, cls)
        if now != digest:
            die(f"{cls} is not the class {what} was ported from (its bytecode reads {now}, gen_brains has {digest}):\n"
                f"       read it again (mcgen.py pseudo {cls}), port what changed, then enter {now}")

    for cls, digest in PORTED.items():
        held(cls, digest, "a brain's engine")
    for name, sensor in SENSORS.items():
        held(SENSING + sensor["class"], sensor["digest"], f"the sensor {name}")
        unknown = [m for m in sensor["requires"] if m not in MEMORIES]
        if unknown:
            die(f"gen_brains.SENSORS[{name}] requires {unknown}: no memory types of gen_brains.MEMORIES")
    for name, kind in BEHAVIORS.items():
        for cls, digest in kind["digest"].items():
            held(cls if cls.startswith("net.") else BEHAVIOR + cls, digest, f"the behaviour {name}")
        if kind["shape"] not in ("behavior", "oneshot", "nothing", "gate", "triggers", "sequence"):
            die(f"gen_brains.BEHAVIORS[{name}]: '{kind['shape']}' is no shape of a behaviour")
        for m, _ in kind.get("requires", []) if isinstance(kind.get("requires"), list) else []:
            if m not in MEMORIES and m not in (OWN, OWN2):
                die(f"gen_brains.BEHAVIORS[{name}] asks for the memory {m}, which gen_brains.MEMORIES does not have")
    # SensorType: the field a sensor is entered by names its class. MemoryModuleType: what a memory's value is.
    sensor_types = fields_of(version, SENSING + "SensorType")
    for name, sensor in SENSORS.items():
        # (`typed`: the field is of a class above it, and only what it is made with - "register(.., &AdultSensorAnyType."<init>")" - says which.)
        if not re.search(rf"public static final SensorType<{sensor.get('typed', sensor['class'])}[<>\w]*> {name};", sensor_types) or (
                "typed" in sensor and f'&{sensor["class"]}."<init>");' not in next(
                    (line for line in sensor_types.splitlines() if line.startswith(f"    {name} = ")), "")):
            die(f"SensorType.{name} is no SensorType<{sensor['class']}>: gen_brains.SENSORS")
    for name, kind in MEMORIES.items():
        wanted = FIELD_TYPES[kind]
        _, codec, field = registered_as(version, fields_of, name)
        if field not in ((wanted,) if isinstance(wanted, str) else wanted):
            die(f"MemoryModuleType.{name.upper()} is a MemoryModuleType<{field}>, gen_brains.MEMORIES has it as '{kind}'")
        if codec and codec not in CODECS.get(kind, ()):
            die(f"MemoryModuleType.{name.upper()} is saved by {codec}: a codec Game::write_brain_tag does not write for '{kind}'")
    for name, brain in brains_here().items():
        where = f"gen_brains.BRAINS[{name}]"
        if "ai_digest" in brain:
            held(brain["ai"], brain["ai_digest"], f"the brain of {name}")
        text = fields_of(version, brain["class"])
        short = brain["class"].rsplit(".", 1)[1]
        named = f"List.of({', '.join('MemoryModuleType.' + m.upper() for m in brain['memories'])}), " if "memories" in brain else ""
        provider = (f"BRAIN_PROVIDER = Brain.provider({named}List.of({', '.join('SensorType.' + s for s in brain['sensors'])}), "
                    f"{brain.get('provider', f'&{short}.lambda$static$0')});")
        found = re.search(r"^    (BRAIN_PROVIDER = .*)$", text, re.M)
        if not found or found.group(1) != provider:
            die(f"{where}.sensors: {brain['class']} reads {found.group(1) if found else None!r}, the entry makes {provider!r}")
        methods = methods_of(version, brain["ai"])
        if "reads" in brain and "variant_of" not in brain:
            brain["reads"](version, fields_of)
        handed_on = brain.get("handed_on", {})
        listed = None if "reads" in brain else \
            f"return List.of({', '.join(act['method'] + '(' + handed_on.get(act['method'], '') + ')' for act in brain['activities'])});"
        if listed and methods.get("getActivities") != [listed]:
            die(f"{where}.activities: {brain['ai']}.getActivities reads {methods.get('getActivities')}, the entry makes {listed!r}")
        for act in brain["activities"] if listed else ():
            line = _activity_line(act)
            if methods.get(act["method"]) != [*act.get("before", []), line]:
                die(f"{where}: {brain['ai']}.{act['method']} reads\n         {methods.get(act['method'])}\n       the entry makes\n"
                    f"         {[*act.get('before', []), line]}\n       read the method again, and enter its rows as it has them")
            for row in (r[1] if act.get("pairs") else r for r in act["rows"]):
                if "made_by" in row and methods.get(row["made_by"]) != (made := [*row.get("made_first", []), f"return {row['made']};"]):
                    die(f"{where}: {brain['ai']}.{row['made_by']} reads\n         {methods.get(row['made_by'])}\n       the entry makes\n"
                        f"         {made}")
        update = f"setActiveActivityToFirstValid(ImmutableList.of({', '.join('Activity.' + a.upper() for a in brain.get('update', []))}));"
        ai_text = fields_of(version, brain["ai"])
        if "update" not in brain:
            updates = "setActiveActivityToFirstValid" not in ai_text
        elif "update_first" in brain:     # (methods_of has a body down to its first label: the rest is looked for in the class)
            updates = methods.get("updateActivity") == brain["update_first"] and ai_text.count(f".{update}\n") == 1
        else:
            updates = any(line.endswith(update) for line in methods.get("updateActivity", []))
        if not updates:
            die(f"{where}.update: {brain['ai']}.updateActivity reads {methods.get('updateActivity')}")
        said = set(re.findall(r"\.setDefaultActivity\(Activity\.(\w+)\);", " ".join(methods_of(version, brain["class"]).get("makeBrain", []))))
        if said - {"IDLE"} != ({brain["default"].upper()} if "default" in brain else set()):
            die(f"{where}.default: {brain['class']}.makeBrain sets {sorted(said)}")
        if brain.get("schedule", "") not in SCHEDULES:
            die(f"{where}.schedule: {brain['schedule']} is none of gen_brains.SCHEDULES")
        for const, value in brain.get("constants", {}).items():
            if f"    {const} = {value};" not in ai_text:
                die(f"{where}.constants: {brain['ai']} does not make its {const} as '{value}'")


def schedules(timeline: dict, spoken_of: list, activity_ids: dict) -> list:
    """What a day has of each of SCHEDULES (but the first, none): [(from which tick of the day on, the activity) ...], the first
    of them the one the day ends with. `timeline`: timeline/villager_schedule.json; `spoken_of`: the environment attributes that
    a dimension type or a biome says of itself."""
    out = []
    if timeline.get("clock") != "minecraft:overworld" or timeline.get("period_ticks") != 24000:
        die("timeline/villager_schedule.json: Game::scheduled_activity knows a day of 24000 ticks of the overworld's clock")
    for name in list(SCHEDULES)[1:]:
        track = timeline["tracks"].get(f"minecraft:gameplay/{name}")
        if not track or set(track) != {"keyframes"}:
            die(f"timeline/villager_schedule.json: gameplay/{name} is {track}: Game::scheduled_activity knows keyframes alone")
        if f"minecraft:gameplay/{name}" in spoken_of:
            die(f"a dimension type or a biome says gameplay/{name} of itself: Game::scheduled_activity asks the timeline alone")
        frames = [(k["ticks"], k["value"].split(":", 1)[1]) for k in track["keyframes"]]
        if [t for t, _ in frames] != sorted(t for t, _ in frames) or any(a not in activity_ids for _, a in frames):
            die(f"timeline/villager_schedule.json: gameplay/{name}: {frames}")
        out.append((name, [(0, frames[-1][1])] * (frames[0][0] > 0) + frames))
    return out


def emit(version: str, methods_of, digest_of, fields_of, entity_ids: dict, activity_ids: dict, memory_ids: dict, cfloat32,
         timeline: dict, spoken_of: list, doors: list) -> tuple:
    """(the text of the tables, {mob class: the index of its brain in kBrains}). `timeline`, `spoken_of`: schedules()'s;
    `doors`: the numbers of the blocks of #mob_interactable_doors."""
    from gen_spawning import CATEGORIES     # (which imports gen_mobs, and that this)
    check(version, methods_of, digest_of, fields_of)
    memories = list(MEMORIES)
    keys = {name: registered_as(version, fields_of, name) for name in memories}
    for name in memories:
        if "minecraft:" + keys[name][0] not in memory_ids:
            die(f"gen_brains.MEMORIES: minecraft:memory_module_type has no {keys[name][0]}")
    activity_ids = {name.split(":", 1)[1]: i for name, i in activity_ids.items()}
    activities = sorted(activity_ids, key=lambda name: activity_ids[name])
    if len(activities) > 32:
        die("a brain keeps a bit an activity: minecraft:activity has more than thirty-two")
    kinds = list(BEHAVIORS)
    sensor_kinds = list(SENSORS)
    conditions: list[tuple] = []
    memory_lists: list[int] = []
    rows_out: list[str] = []
    sensors_out: list[str] = []
    activities_out: list[str] = []
    brains_out: list[str] = []
    brain_of: dict[str, int] = {}

    def conditions_of(listed: list) -> tuple[int, int]:
        first = len(conditions)
        conditions.extend((memories.index(m), [P, A, R].index(s)) for m, s in listed)
        return first, len(listed)

    def list_of(names: list) -> tuple[int, int]:
        first = len(memory_lists)
        memory_lists.extend(memories.index(m) for m in names)
        return first, len(names)

    def camel(name: str) -> str:
        return "".join(part.capitalize() for part in name.split("_"))

    here = brains_here()
    for name, brain in here.items():
        where = f"gen_brains.BRAINS[{name}]"
        registered: list[str] = []

        def register(names) -> None:
            for m in names:
                if m not in MEMORIES:
                    die(f"{where}: the memory {m} is none of gen_brains.MEMORIES")
                if m not in registered:
                    registered.append(m)

        register(brain.get("memories", []))
        for s in brain["sensors"]:
            register(SENSORS[s]["requires"])
        # Every behaviour, with the place its activity is added in and the order within it: the top ones sorted as
        # Brain.availableBehaviorsByPriority is walked - by priority, then by where a HashMap of sixteen buckets
        # keeps their activity, then - of two in one bucket - by which activity was added last, for computeIfAbsent puts
        # a new key ahead of those that are there ("tab[i] = newNode(hash, key, v, first)": a villager's rest is asked before
        # its core), then as they were added.
        added = [act["activity"] for act in brain["activities"]]
        if len(set(added)) != len(added) or len(added) > 12:
            die(f"{where}: an activity twice, or more than twelve (a HashMap of sixteen buckets grows then)")
        top: list[tuple] = []
        for at, act in enumerate(brain["activities"]):
            if act["activity"] not in activity_ids:
                die(f"{where}: {act['activity']} is no minecraft:activity")
            pairs = act["rows"] if act.get("pairs") else [(act["first"] + i, row) for i, row in enumerate(act["rows"])]
            for i, (prio, row) in enumerate(pairs):
                top.append(((prio, bucket_of(act["activity"]), -at, i), act["activity"], prio, row))
        top.sort(key=lambda entry: entry[0])
        flat: list[dict] = []           # every row of the brain: the top ones first, a gate's children behind them
        for (prio, bucket, at, _), activity, _, row in top:
            flat.append({"row": row, "activity": activity, "priority": prio, "group": (prio, activity), "weight": 0})
        todo = list(range(len(flat)))
        while todo:
            i = todo.pop(0)
            children = flat[i]["row"].get("children")
            if not children:
                continue
            flat[i]["children"] = (len(flat), len(children))
            for child, weight in children:
                todo.append(len(flat))
                flat.append({"row": child, "activity": flat[i]["activity"], "priority": flat[i]["priority"], "group": None, "weight": weight})
        if len(flat) > 256:
            die(f"{where}: more than 256 behaviours - a brain keeps a bit a row (ai::RowSet)")

        def required(entry: dict) -> list:
            """BehaviorControl.getRequiredMemories: its entry condition's - a gate's, with its children's; a sequence's, its
            second's ("BehaviorBuilder$2"); a TriggerGate's, none."""
            out = [m for m, _ in _needs(entry["row"])]
            shape = BEHAVIORS[entry["row"]["kind"]]["shape"]
            if "children" in entry and shape != "triggers":
                first, count = entry["children"]
                if shape == "sequence":
                    first, count = first + 1, count - 1
                for child in flat[first:first + count]:
                    out += required(child)
            return out

        for entry in flat:
            register(required(entry))
        for act in brain["activities"]:
            register([m for m, _ in act.get("requires", [])] + ([act["memory"]] if act.get("memory") else []))
        if len(registered) > 64:
            die(f"{where}: more than sixty-four memory types")
        first_row = len(rows_out)
        last_group = None
        for i, entry in enumerate(flat):
            row = entry["row"]
            kind = BEHAVIORS.get(row["kind"])
            if kind is None:
                die(f"{where}: {row['kind']} is no kind of gen_brains.BEHAVIORS")
            shape = kind["shape"]
            cond_first, cond_count = conditions_of(_needs(row))
            # (A row's own goes before its class's: "new MoveToTargetSink(500, 700)" beside "new MoveToTargetSink()".)
            duration = row.get("duration", (0, 0) if "duration" not in kind else None if kind["duration"] == "args" else kind["duration"])
            if shape in ("behavior", "nothing") and (not duration or not 0 <= duration[0] <= duration[1] <= 0xFFFF):
                die(f"{where}: {row['text']} runs for {duration} ticks")
            duration = duration or (0, 0)
            bits = []
            if entry["group"] is not None and entry["group"] != last_group:
                bits.append("kRowGroup")
            if entry["group"] is not None:
                last_group = entry["group"]
            bits += ["kRowNoTimeout"] * bool(kind.get("no_timeout")) + ["kRowShuffled"] * bool(row.get("shuffled"))
            bits += ["kRowRunOne"] * bool(row.get("run_one")) + ["kRowChild"] * (entry["group"] is None)
            child_first, child_count = entry.get("children", (0, 0))
            if child_count and shape in ("triggers", "sequence"):
                wrong = [c["row"]["kind"] for c in flat[child_first:child_first + child_count]
                         if BEHAVIORS[c["row"]["kind"]]["shape"] not in ("oneshot", "triggers", "sequence")]
                if wrong:
                    die(f"{where}: {row['text'][:60]} is over {wrong}, which are no one-shots")
            if child_count > 16:
                die(f"{where}: {row['text'][:60]} has more children than ai::kGateChildren")
            erased_first, erased_count = list_of(row.get("erases", []))
            f = list(row.get("f", [])) + [0.0] * (3 - len(row.get("f", [])))
            n = list(row.get("n", [])) + [0] * (3 - len(row.get("n", [])))
            if "finder" in row:
                n[0] = FINDERS[row["finder"]]
            if "forgets" in row:
                n[0] = FORGETS[row["forgets"]]
            if "stops" in row:
                n[0] = STOPS[row["stops"]]
            if row["kind"] == "SetEntityLookTarget":
                n[0], n[1] = LOOKS[row.get("looks", "a category" if "category" in row else "")], CATEGORIES.index(row.get("category", "misc"))
            if row["kind"] == "InteractWith":
                n[2] = MEETS[row.get("meets", "")]
            etype = "kAnyType"
            if "type" in row:
                if row["type"] not in entity_ids:
                    die(f"{where}: {row['type']} is no entity type")
                etype = str(entity_ids[row["type"]])
            memory, memory2 = (f"kMemory{camel(row[key])}" if key in row else "kNoMemory" for key in ("memory", "memory2"))
            told = kind_told(row["kind"]) if shape != "oneshot" else ""
            rows_out.append(
                f"    {{kBehavior{kind_id(row['kind'])}, kShape{shape.capitalize()}, kActivity{camel(entry['activity'])}, {entry['priority']}, "
                f"{' | '.join(bits) or '0'}, {PREDICATES[row.get('pre', '')]}, {cond_first}, {cond_count}, {duration[0]}, {duration[1]}, "
                f"{child_first}, {child_count}, {entry['weight']}, {{{', '.join(cfloat32(v) for v in f)}}}, "
                f"{{{', '.join(str(v) for v in n)}}}, {etype}, {memory}, {memory2}, {erased_first}, {erased_count}, \"{told}\"}},  "
                f"// {name} {i}: {row['text'][:70]}\n")
        first_sensor = len(sensors_out)
        for s in brain["sensors"]:
            sensors_out.append(f"    {{kSensor{camel(s.lower())}, {SENSORS[s]['rate']}}},  // {name}\n")
        first_activity = len(activities_out)
        for act in brain["activities"]:
            need = list(act.get("requires", [])) + ([(act["memory"], P)] if act.get("memory") else [])
            cond_first, cond_count = conditions_of(need)
            erased_first, erased_count = list_of([act["memory"]] if act.get("memory") else act.get("erases", []))
            activities_out.append(f"    {{kActivity{camel(act['activity'])}, {cond_first}, {cond_count}, {erased_first}, {erased_count}}},  // {name}\n")
        slots = [registered.index(m) if m in registered else None for m in memories]
        listed = brain.get("update", [])
        if len(listed) > MOST_UPDATES or any(a not in added for a in listed):
            die(f"{where}.update: more than {MOST_UPDATES} activities, or one the brain has not")
        update = [f"kActivity{camel(a)}" for a in listed] + ["0"] * (MOST_UPDATES - len(listed))
        first_of_class = brain.get("variant_of", name)
        of_class = [k for k, other in here.items() if other.get("variant_of", k) == first_of_class]
        at = list(here).index(first_of_class)
        if list(here)[at:at + len(of_class)] != of_class:
            die(f"{where}: the brains of one class ({of_class}) stand behind one another, the one it is made with first")
        if "variant_of" not in brain:
            brain_of[name] = len(brains_out)
        # (NearestItemSensor's memory: nobody can tell that it is there but by a behaviour that asks for it, and an operator.)
        seeks = any(m == "nearest_visible_wanted_item" for entry in flat for m, _ in _needs(entry["row"])) or bool(brain.get("seeks_items"))
        brains_out.append(
            f"    {{{first_row}, {len(flat)}, {len(top)}, {first_sensor}, {len(brain['sensors'])}, {first_activity}, "
            f"{len(brain['activities'])}, {len(registered)}, {{{', '.join(update)}}}, {len(listed)}, {len(of_class)}, "
            f"{SCHEDULES[brain.get('schedule', '')]}, {'true' if seeks else 'false'}, kActivity{camel(brain.get('default', 'idle'))},\n"
            f"     {{{', '.join('kNoSlot' if s is None else str(s) for s in slots)}}}}},  // {name}\n")

    o = ["""
// ---- a Brain (net.minecraft.world.entity.ai.Brain): the engine is ai/brain.hpp, the game's side server/mobs/brains.cpp.
// A memory type that is ported (MemoryModuleType), by its id here, and the kind of value it keeps.
"""]
    o += [f"inline constexpr unsigned char kMemory{camel(name)} = {i};\n" for i, name in enumerate(memories)]
    o.append(f"inline constexpr unsigned kMemoryKinds = {len(memories)};\n"
             "inline constexpr unsigned char kNoMemory = 0xFF;\n"
             "// (The path of its key in minecraft:memory_module_type: what an operator is told it by.)\n"
             "inline constexpr const char* kMemoryNames[kMemoryKinds] = {" + ", ".join(f'"{keys[name][0]}"' for name in memories) + "};\n")
    o += [f"inline constexpr unsigned char kValue{kind.capitalize()} = {i};\n" for i, kind in enumerate(VALUE_KINDS)]
    o.append("inline constexpr unsigned char kMemoryValue[kMemoryKinds] = {"
             + ", ".join(f"kValue{MEMORIES[name].capitalize()}" for name in memories) + "};\n"
             "// MemoryModuleType.canSerialize: the ones with a codec are part of an entity's tag (`Brain`).\n"
             "inline constexpr unsigned char kSavedMemories[] = {" + ", ".join(str(i) for i, name in enumerate(memories) if keys[name][1]) + "};\n"
             "// MemoryStatus, of a condition.\n"
             "inline constexpr unsigned char kStatusPresent = 0, kStatusAbsent = 1, kStatusRegistered = 2;\n"
             "struct Condition {\n    unsigned char memory, status;\n};\n"
             "inline constexpr Condition kConditions[] = {\n")
    for i in range(0, len(conditions), 8):
        o.append("    " + ", ".join(f"{{{m}, {s}}}" for m, s in conditions[i:i + 8]) + ",\n")
    o.append("};\ninline constexpr unsigned char kMemoryLists[] = {" + ", ".join(str(m) for m in memory_lists) + (", " if memory_lists else "")
             + "kNoMemory};\n\n// Activity, by its id in minecraft:activity.\n")
    o += [f"inline constexpr unsigned char kActivity{camel(name)} = {i};\n" for i, name in enumerate(activities)]
    o.append(f"inline constexpr unsigned kActivities = {len(activities)};\n"
             "inline constexpr const char* kActivityNames[kActivities] = {"
             + ", ".join(f'"{name}"' for name in activities) + "};\n"
             "// Where a HashSet of sixteen buckets keeps an activity (Activity.hashCode is its name's): the order\n"
             "// Brain.activeActivities is walked in - by bucket, and within one as they were added.\n"
             "inline constexpr unsigned char kActivityBucket[kActivities] = {"
             + ", ".join(str(bucket_of(name)) for name in activities) + "};\n\n"
             "// A sensor (SensorType): server/mobs/brains.cpp has its function. A row: the kind, and Sensor.scanRate.\n")
    o += [f"inline constexpr unsigned char kSensor{camel(name.lower())} = {i};\n" for i, name in enumerate(sensor_kinds)]
    o.append(f"inline constexpr unsigned kSensorKinds = {len(sensor_kinds)};\n"
             f"inline constexpr unsigned kFirstNamedSensor = {HERE['SENSORS']};  // (from here on a function by name)\n"
             f"#define MOBS_SENSORS(X) {' '.join(f'X({camel(name.lower())})' for name in sensor_kinds[HERE['SENSORS']:])}\n"
             "struct SensorRow {\n    unsigned char kind, rate;\n};\ninline constexpr SensorRow kSensorRows[] = {\n" + "".join(sensors_out) + "};\n\n"
             "// A kind of behaviour: a class of net.minecraft.world.entity.ai.behavior (server/mobs/behaviors_*.cpp has its functions).\n")
    o += [f"inline constexpr unsigned char kBehavior{kind_id(name)} = {i};\n" for i, name in enumerate(kinds)]
    o.append(f"inline constexpr unsigned kBehaviorKinds = {len(kinds)};\n"
             "// Every kind in the order of its id: X of one that has functions (kBehaviorOps<id>), NONE of what the engine runs itself: a gate, triggers, a\n// sequence, DoNothing.\n#define MOBS_BEHAVIORS(X, NONE) "
             + " ".join(f"{'NONE' if BEHAVIORS[name]['shape'] in ('gate', 'nothing', 'triggers', 'sequence') else 'X'}({kind_id(name)})" for name in kinds) + "\n" + """// What a behaviour is to Brain.tick.
inline constexpr unsigned char kShapeBehavior = 0;  // a class of Behavior: it runs until it times out or cannot go on
inline constexpr unsigned char kShapeOneshot = 1;   // BehaviorBuilder.create: memory conditions, then a trigger - over in the tick
inline constexpr unsigned char kShapeNothing = 2;   // DoNothing: it runs for a time that is drawn, and does nothing
inline constexpr unsigned char kShapeGate = 3;      // GateBehavior: its children are rows too
inline constexpr unsigned char kShapeTriggers = 4;  // TriggerGate: a one-shot that asks its children to trigger, in turn or shuffled
inline constexpr unsigned char kShapeSequence = 5;  // BehaviorBuilder.sequence: a one-shot, its second child if its first triggers
// BehaviorRow::bits
inline constexpr unsigned char kRowGroup = 1;       // the first of its priority and activity: where Brain asks whether that one is active
inline constexpr unsigned char kRowNoTimeout = 2;   // its class overrides timedOut: never
inline constexpr unsigned char kRowShuffled = 4;    // a gate's OrderPolicy.SHUFFLED
inline constexpr unsigned char kRowRunOne = 8;      // a gate's RunningPolicy.RUN_ONE (else TRY_ALL)
inline constexpr unsigned char kRowChild = 16;      // a gate's child: Brain.tick does not walk it
// What BehaviorBuilder.triggerIf(predicate, behaviour) asks of the mob before the behaviour.
inline constexpr unsigned char kPreNone = 0, kPreAdult = 1, kPreBaby = 2;
inline constexpr unsigned char kPreMayMove = 3;  // "Predicate.not(Camel::refuseToMove)"
inline constexpr unsigned char kPreOnGround = 4, kPreInWater = 5;  // Entity.onGround, Entity.isInWater
inline constexpr unsigned char kPreCanMove = 6;                    // Creaking.canMove: MeleeAttack's own canAttackPredicate
""" + f"inline constexpr unsigned char kFirstNamedPre = {HERE['PREDICATES']};  // (from here on a function by name: MOBS_PREDICATES)\n"
             + "".join(f"inline constexpr unsigned char kPre{word} = {HERE['PREDICATES'] + i};\n" for i, word in enumerate(_named(PREDICATES, "PREDICATES", "kPre"))) + """// Whom a StartAttacking takes (BehaviorRow::n[0]): its TargetFinder.
""" + "".join(f"inline constexpr int {word} = {i};\n" for i, word in enumerate(dict.fromkeys(FINDERS.values()))) + """// What an EraseMemoryIf asks before it forgets (BehaviorRow::n[0]): its Predicate.
""" + "".join(f"inline constexpr int {word} = {i};\n" for i, word in enumerate(dict.fromkeys(FORGETS.values()))) + """// When a StopAttackingIfTargetInvalid lets one be that it may attack (BehaviorRow::n[0]): its StopAttackCondition.
""" + "".join(f"inline constexpr int {word} = {i};\n" for i, word in enumerate(dict.fromkeys(STOPS.values()))) + """// Whom a SetEntityLookTarget looks at beside its type (BehaviorRow::n[0]): its Predicate. kLookCategory: whose type is of
// the MobCategory n[1] (spawning::kTypes).
""" + "".join(f"inline constexpr int {word} = {i};\n" for i, word in enumerate(dict.fromkeys(LOOKS.values()))) + """// Whom an InteractWith is for (BehaviorRow::n[2]): what it asks of itself and of the other.
""" + "".join(f"inline constexpr int {word} = {i};\n" for i, word in enumerate(MEETS.values())) + """// Brain.schedule, as the environment attribute its class hands it: what a mob is at by the time of day (kSchedule of it: from
// which tick of the overworld's day on it is at what; the first begins the day, with what the last ended the one before it with).
""" + "".join(f"inline constexpr unsigned char {word} = {i};\n" for i, word in enumerate(SCHEDULES.values())) + """struct ScheduleFrame {
    unsigned short from;
    unsigned char activity;
};
""" + "".join(f"inline constexpr ScheduleFrame kSchedule{camel(name)}Frames[] = {{"
              + ", ".join(f"{{{t}, kActivity{camel(a)}}}" for t, a in frames) + "};\n"
              for name, frames in schedules(timeline, spoken_of, activity_ids)) + """// The blocks of #mob_interactable_doors (InteractWithDoor), sorted.
inline constexpr unsigned short kMobInteractableDoors[] = {""" + ", ".join(str(b) for b in doors) + """};
inline constexpr unsigned short kAnyType = 0xFFFF;
""" + "".join(f"inline constexpr int kFirstNamed{one} = {HERE[what]};\n" for one, what in (("Finder", "FINDERS"), ("Forget", "FORGETS"), ("Stop", "STOPS"), ("Look", "LOOKS")))
             + "// What families entered (tools/mcgen/mobs/), in the order of their ids: a function each, by name (server/mobs/behaviors.hpp).\n"
             + f"#define MOBS_PREDICATES(X) {' '.join(f'X({w})' for w in _named(PREDICATES, 'PREDICATES', 'kPre'))}\n"
             + f"#define MOBS_LOOKS(X) {' '.join(f'X({w})' for w in _named(LOOKS, 'LOOKS', 'kLook'))}\n"
             + f"#define MOBS_FINDERS(X) {' '.join(f'X({w})' for w in _named(FINDERS, 'FINDERS', 'kFinder'))}\n"
             + f"#define MOBS_FORGETS(X) {' '.join(f'X({w})' for w in _named(FORGETS, 'FORGETS', 'kForget'))}\n"
             + f"#define MOBS_STOPS(X) {' '.join(f'X({w})' for w in _named(STOPS, 'STOPS', 'kStop'))}\n" + """// A behaviour of a brain, with what it was made with, by kind:
//   f   Swim, CreakingSwim: the chance of a jump a tick. AnimalPanic, RandomStroll, SetWalkTargetFromLookTarget, BabyFollowAdult,
//       AnimalMakeLove, SetWalkTargetFromAttackTargetIfTargetOutOfReach, SetWalkTargetAwayFrom, RandomSwim, TryFindLand,
//       TryFindLandNearLiquid, TryFindLiquid, GoToWantedItem, InteractWith, GoToTargetLocation, StrollToPoi, StrollAroundPoi, StrollToPoiList:
//       the speed modifier. FollowTemptation: the speed modifier, and how near is near enough to a
//       young one and to a grown one. SetEntityLookTargetSometimes: how far it looks. RandomLookAround: maxYaw, minPitch,
//       maxPitch. (SnifferPanic, SnifferMakeLove, SnifferFollowTemptation: as the class each extends. SetEntityLookTarget:
//       how far it looks.) LongJumpToRandomPos, LongJumpToPreferredBlock: maxJumpVelocityMultiplier, maxLongJumpHeight and
//       maxLongJumpWidth (whole numbers). PrepareRamNearestTarget: walkSpeed. RamTarget: the speed modifier, and the force
//       of its knockback - a young one's, a grown one's.
//   n   SetEntityLookTargetSometimes, RandomLookAround: the two bounds of its interval. BabyFollowAdult: the two
//       bounds of the range it follows in. AnimalMakeLove, SetWalkTargetFromLookTarget: closeEnoughDistance.
//       MeleeAttack: the ticks between two blows. StartAttacking: kFinder*. RandomSitting: the seconds it keeps a pose
//       at the least. BecomePassiveIfMemoryPresent: the ticks it is passive for. SetWalkTargetAwayFrom: desiredDistance,
//       and interruptCurrentWalk. EraseMemoryIf: kForget*. LongJumpMidJump, LongJumpToRandomPos, LongJumpToPreferredBlock:
//       the two bounds of timeBetweenLongJumps. PrepareRamNearestTarget: minRamDistance, maxRamDistance, ramPrepareTime.
//       TryFindLand, TryFindLandNearLiquid: how far. StopAttackingIfTargetInvalid: kStop*. RandomStroll: how far across and
//       up or down (nought: 10 and 7). SetEntityLookTarget: kLook*, and the category. GoToWantedItem: maxDistToWalk.
//       InteractWith: interactionRange, stopDistance, kMeets*. SetLookAndInteract: interactionRange. GoToTargetLocation:
//       closeEnoughDist. StrollToPoi, StrollToPoiList: closeEnoughDist, maxDistanceFromPoi. StrollAroundPoi: maxDistanceFromPoi.
//       (What a family's kinds are made with, their entries say: tools/mcgen/mobs/<family>.py.)
//   type    SetEntityLookTargetSometimes, SetEntityLookTarget: the entity type it looks at (kAnyType: anybody).
//           AnimalMakeLove: the partner's. InteractWith, SetLookAndInteract: the other's.
//   memory  CountDownCooldownTicks: which it counts down. BecomePassiveIfMemoryPresent: which makes it so.
//       SetWalkTargetAwayFrom: what it walks away from - a place (kValuePos) or an entity. EraseMemoryIf: what it forgets.
//       InteractWith: whom it is to deal with. GoToTargetLocation (kValuePos), StrollToPoi, StrollAroundPoi (kValueGlobal): where
//       it goes. StrollToPoiList: the places (kValuePlaces), and as memory2 the one it keeps near (kValueGlobal).
// `conditions`: kConditions[conditions .. + condition_count), its entry condition. `children`: of a gate, the rows
// kBehaviorRows[the brain's first + children .. + child_count), each with its `weight` in the gate's ShufflingList.
struct BehaviorRow {
    unsigned char kind, shape, activity, priority, bits, pre;
    unsigned short conditions, condition_count;
    unsigned short min_duration, max_duration;
    unsigned short children, child_count;
    unsigned char weight;
    float f[3];
    int n[3];
    unsigned short type;
    unsigned char memory, memory2;
    unsigned short erased, erased_count;  // GateBehavior.exitErasedMemories: kMemoryLists[erased .. + erased_count)
    const char* name;  // BehaviorControl.debugString of a class of Behavior: its simple name - of an anonymous one, nothing
};
inline constexpr BehaviorRow kBehaviorRows[] = {
""" + "".join(rows_out) + """};
// An activity of a brain: what it asks of the memories to be the active one (activityRequirements), and the memory
// types forgotten when another takes its place (kMemoryLists[erased .. + erased_count)).
struct ActivityRow {
    unsigned char activity;
    unsigned short conditions, condition_count;
    unsigned short erased, erased_count;
};
inline constexpr ActivityRow kActivityRows[] = {
""" + "".join(activities_out) + """};
// The brain of a mob class: its rows - the first `top` in the order Brain.tick walks them, its gates' children
// behind - its sensors in the provider's order, its activities in getActivities()'s, how many memory types it
// registers and where each is kept (slot_of, by kMemory*; kNoSlot: it has no such memory), and the list its class's
// updateActivity hands to setActiveActivityToFirstValid.
inline constexpr unsigned char kNoSlot = 0xFF;
struct Brain {
    unsigned short rows, row_count, top;
    unsigned short sensors, sensor_count;
    unsigned short activities, activity_count;
    unsigned char memory_count;
    unsigned char update[""" + str(MOST_UPDATES) + """], update_count;
    unsigned char of_class;  // of the one a mob is made with: how many brains its class makes, itself and those behind it
    unsigned char schedule;  // kSchedule*
    bool seeks_items;        // something of it asks for NEAREST_VISIBLE_WANTED_ITEM
    unsigned char default_activity;  // what its class's makeBrain hands setDefaultActivity; IDLE, which is Brain's own
    unsigned char slot_of[kMemoryKinds];
};
inline constexpr Brain kBrains[] = {
""" + "".join(brains_out) + """};
inline constexpr unsigned char kNoBrain = 0xFF;
""" + "".join(f"inline constexpr unsigned char kBrain{name} = {i};\n" for i, name in enumerate(here)) + """
""")
    return "".join(o), brain_of
