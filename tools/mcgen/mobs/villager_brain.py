# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: what a villager thinks (server/mobs/villager_brain.hpp, villager_*.cpp): its Brain as VillagerGoalPackages makes it, its
behaviours and its sensors. Its class - what it is, what it carries, what it thinks of whom - is tools/mcgen/mobs/villager.py's.

A villager makes three brains (`variant_of`): a grown one's, a farmer's - who works otherwise - and a young one's, who plays where the
others work. What a package asks of a trade beside that (which workplace may be held, which may be looked for) its behaviours ask of
the villager as they run: a villager that changes its trade gets a new brain, so the two are the same.

The activities are not made by methods that return an ActivityData each, as every other brain's are, but by a lambda of the class
Villager over "packages": lists of pairs. _held() below holds the rows here to both, word for word."""
import re

from mcgen import die

import gen_brains
from gen_brains import A, OWN, OWN2, P, R, b, gate, go_to_wanted_item, run_one, sequence, trigger_one_shuffled

ENTITY = "net.minecraft.world.entity."
VILLAGER = ENTITY + "npc.villager.Villager"
PACKAGES = ENTITY + "ai.behavior.VillagerGoalPackages"

# ---- which places a row is about (BehaviorRow::n of AcquirePoi and ValidateNearbyPoi): what the lambda it is given asks of a type.
HELD_JOB_SITE, ACQUIRABLE_JOB_SITE, HOME, MEETING = range(4)
PLACES = ["HeldJobSite", "AcquirableJobSite", "Home", "Meeting"]
NO_EVENT = 0                # AcquirePoi's onPoiAcquisitionEvent: an entity event, or none
HAPPY_VILLAGER = 14         # EntityEvent.VILLAGER_HAPPY

BEHAVIORS = {
    # ---- where it lives and works (villager_places.cpp)
    # (`memory`: which is given the place, `memory2`: which has to be empty too - "memoryToValidate", asked first.)
    "AcquirePoi": {"shape": "oneshot", "requires": [(OWN, A)],
                   "digest": {"AcquirePoi": "bf49cdedc999", "AcquirePoi$JitteredLinearRetry": "33e555b7ac01"}},
    "ValidateNearbyPoi": {"shape": "oneshot", "requires": [(OWN, P)], "digest": {"ValidateNearbyPoi": "2e16e758a7e8"}},
    "PoiCompetitorScan": {"shape": "oneshot", "requires": [("job_site", P), ("nearest_living_entities", P)],
                          "digest": {"PoiCompetitorScan": "6be982e1f18b"}},
    "YieldJobSite": {"shape": "oneshot", "digest": {"YieldJobSite": "309005291e9f"},
                     "requires": [("potential_job_site", P), ("job_site", A), ("nearest_living_entities", P), ("walk_target", R),
                                  ("look_target", R)]},
    "GoToPotentialJobSite": {"shape": "behavior", "requires": [("potential_job_site", P)], "duration": (1200, 1200),
                             "digest": {"GoToPotentialJobSite": "1a4e450225d6"}},
    "AssignProfessionFromJobSite": {"shape": "oneshot", "requires": [("potential_job_site", P), ("job_site", R)],
                                    "digest": {"AssignProfessionFromJobSite": "ad6c45d9a7e9"}},
    "ResetProfession": {"shape": "oneshot", "requires": [("job_site", A)], "digest": {"ResetProfession": "31af45ec35ad"}},
    "SetWalkTargetFromBlockMemory": {"shape": "oneshot", "digest": {"SetWalkTargetFromBlockMemory": "3bacb133ceb2"},
                                     "requires": [("cant_reach_walk_target_since", R), ("walk_target", A), (OWN, P)]},
    "GoToClosestVillage": {"shape": "oneshot", "requires": [("walk_target", A)], "digest": {"GoToClosestVillage": "7e7a362d0537"}},
    "VillageBoundRandomStroll": {"shape": "oneshot", "requires": [("walk_target", A)],
                                 "digest": {"VillageBoundRandomStroll": "a2802ab170de"}},
    # ---- its work (villager_work.cpp)
    "WorkAtPoi": {"shape": "behavior", "requires": [("job_site", P), ("look_target", R)], "duration": (60, 60),
                  "digest": {"WorkAtPoi": "860ee57a155b"}},
    "WorkAtComposter": {"shape": "behavior", "requires": [("job_site", P), ("look_target", R)], "duration": (60, 60),
                        "digest": {"WorkAtComposter": "c21ea1db82a8", "WorkAtPoi": "860ee57a155b"}},
    "HarvestFarmland": {"shape": "behavior", "duration": (60, 60), "digest": {"HarvestFarmland": "dc8aecd79612"},
                        "requires": [("look_target", A), ("walk_target", A), ("secondary_job_site", P)]},
    "UseBonemeal": {"shape": "behavior", "duration": (60, 60), "requires": [("look_target", A), ("walk_target", A)],
                    "digest": {"UseBonemeal": "7b6df8d519b4"}},
    # ---- its nights, and a bed to jump on (villager_sleep.cpp)
    "SleepInBed": {"shape": "behavior", "duration": (60, 60), "no_timeout": True, "digest": {"SleepInBed": "0f69d52cef2f"},
                   "requires": [("home", P), ("last_woken", R), ("last_slept", R), ("walk_target", R), ("cant_reach_walk_target_since", R)]},
    "WakeUp": {"shape": "oneshot", "requires": [], "digest": {"WakeUp": "6991997cf668"}},
    "SetClosestHomeAsWalkTarget": {"shape": "oneshot", "requires": [("walk_target", A), ("home", A)],
                                   "digest": {"SetClosestHomeAsWalkTarget": "337bce077fda"}},
    "InsideBrownianWalk": {"shape": "oneshot", "requires": [("walk_target", A)], "digest": {"InsideBrownianWalk": "b40e983b2e63"}},
    "JumpOnBed": {"shape": "behavior", "duration": (60, 60), "no_timeout": True, "requires": [("nearest_bed", P), ("walk_target", A)],
                  "digest": {"JumpOnBed": "cf65f1a3e484"}},
    # ---- what frightens it, and a raid (villager_raid.cpp)
    "VillagerPanicTrigger": {"shape": "behavior", "requires": [], "duration": (60, 60), "digest": {"VillagerPanicTrigger": "c0615dfa9675"}},
    "VillagerCalmDown": {"shape": "oneshot", "requires": [("hurt_by", R), ("hurt_by_entity", R), ("nearest_hostile", R)],
                         "digest": {"VillagerCalmDown": "b121fdd4e72e"}},
    "ReactToBell": {"shape": "oneshot", "requires": [("heard_bell_time", P)], "digest": {"ReactToBell": "abca20107937"}},
    "SetRaidStatus": {"shape": "oneshot", "requires": [], "digest": {"SetRaidStatus": "56f21d666795"}},
    "ResetRaidStatus": {"shape": "oneshot", "requires": [], "digest": {"ResetRaidStatus": "54c05a7c6d34"}},
    "RingBell": {"shape": "oneshot", "requires": [("meeting_point", P)], "digest": {"RingBell": "eba36c4d3925"}},
    "MoveToSkySeeingSpot": {"shape": "oneshot", "requires": [("walk_target", A)], "digest": {"MoveToSkySeeingSpot": "5474f2057ec7"}},
    "CelebrateVillagersSurvivedRaid": {"shape": "behavior", "requires": [], "duration": "args",
                                       "digest": {"CelebrateVillagersSurvivedRaid": "526853e500bd"}},
    "LocateHidingPlace": {"shape": "oneshot", "digest": {"LocateHidingPlace": "268690f94384"},
                          "requires": [("walk_target", A), ("home", R), ("hiding_place", R), ("path", R), ("look_target", R),
                                       ("breed_target", R), ("interaction_target", R)]},
    "SetHiddenState": {"shape": "oneshot", "requires": [("hiding_place", P), ("heard_bell_time", P)],
                       "digest": {"SetHiddenState": "12deb2da8d16"}},
    # ---- each other, and a player (villager_social.cpp)
    "SocializeAtBell": {"shape": "oneshot", "digest": {"SocializeAtBell": "338ed5f8bc57"},
                        "requires": [("walk_target", R), ("look_target", R), ("meeting_point", P), ("nearest_visible_living_entities", P),
                                     ("interaction_target", A)]},
    "TradeWithVillager": {"shape": "behavior", "duration": (60, 60), "digest": {"TradeWithVillager": "ee20d3ee340f"},
                          "requires": [("interaction_target", P), ("nearest_visible_living_entities", P)]},
    "VillagerMakeLove": {"shape": "behavior", "duration": (350, 350), "digest": {"VillagerMakeLove": "699faa472d3d"},
                         "requires": [("breed_target", P), ("nearest_visible_living_entities", P)]},
    "PlayTagWithOtherKids": {"shape": "oneshot", "digest": {"PlayTagWithOtherKids": "6b4b04b0dcec"},
                             "requires": [("visible_villager_babies", P), ("walk_target", A), ("look_target", R), ("interaction_target", R)]},
    "LookAndFollowTradingPlayerSink": {"shape": "behavior", "duration": (60, 60), "no_timeout": True,
                                       "requires": [("walk_target", R), ("look_target", R)],
                                       "digest": {"LookAndFollowTradingPlayerSink": "6725756a8015"}},
    "ShowTradesToPlayer": {"shape": "behavior", "duration": "args", "requires": [("interaction_target", P)],
                           "digest": {"ShowTradesToPlayer": "8889b8009a82"}},
    "GiveGiftToHero": {"shape": "behavior", "duration": "args", "digest": {"GiveGiftToHero": "be8a37e3247c"},
                       "requires": [("walk_target", R), ("look_target", R), ("interaction_target", R), ("nearest_visible_player", P)]},
}

SENSORS = {     # (villager_senses.cpp)
    "NEAREST_BED": {"class": "NearestBedSensor", "rate": 20, "digest": "d782540d8ab0", "requires": ["nearest_bed"]},
    # (NearestVisibleLivingEntitySensor's requires(): the memory it sets, and whom it is taken from.)
    "VILLAGER_HOSTILES": {"class": "VillagerHostilesSensor", "rate": 20, "digest": "ff192b369102",
                          "requires": ["nearest_hostile", "nearest_visible_living_entities"]},
    "VILLAGER_BABIES": {"class": "VillagerBabiesSensor", "rate": 20, "digest": "6a94d5eec948",
                        "requires": ["visible_villager_babies", "nearest_visible_living_entities"]},
    "SECONDARY_POIS": {"class": "SecondaryPoiSensor", "rate": 40, "digest": "2ccdddfc5513", "requires": ["secondary_job_site"]},
    "GOLEM_DETECTED": {"class": "GolemSensor", "rate": 200, "digest": "e6de6a4653c5",
                       "requires": ["nearest_living_entities", "golem_detected_recently"]},
}

# What stands before the two sequences of a raid (BehaviorBuilder.triggerIf). The first says the contrary of its name: "currentRaid !=
# null && currentRaid.isVictory()".
PREDICATES = {"VillagerGoalPackages.raidExistsAndNotVictory": "kPreRaidExistsAndNotVictory",
              "VillagerGoalPackages.raidExistsAndActive": "kPreRaidExistsAndActive"}

# ---------------------------------------------------------------------------- the packages, each as its method lists it
SPEED = 0.5                 # what Villager hands every one of them
STROLL = "0.4f"             # STROLL_SPEED_MODIFIER

UPDATE = (99, b("UpdateActivityFromSchedule.create()", "UpdateActivityFromSchedule"))
RESET_RAID = (99, b("ResetRaidStatus.create()", "ResetRaidStatus"))
GIFT = b("new GiveGiftToHero(100)", "GiveGiftToHero", duration=(100, 100))
SHOW_TRADES = b("new ShowTradesToPlayer(400, 1600)", "ShowTradesToPlayer", duration=(400, 1600))
LOOK_AND_INTERACT = b("SetLookAndInteract.create(EntityTypes.PLAYER, 4)", "SetLookAndInteract", type="player", n=[4])


def _look(what: str) -> dict:
    """SetEntityLookTarget.create(EntityTypes.CAT or MobCategory.MONSTER, 8.0f)"""
    of = {"type": what} if what in ("cat", "villager", "player") else {"category": what}
    return b(f"SetEntityLookTarget.create({'EntityTypes' if 'type' in of else 'MobCategory'}.{what.upper()}, 8.0f)", "SetEntityLookTarget",
             f=[8.0], **of)


def _nothing(least: int, most: int) -> dict:
    return b(f"new DoNothing({least}, {most})", "DoNothing", duration=(least, most))


# (Two methods return the pair, and not the behaviour of it: what a package has of them is the call.)
FULL_LOOK = (5, {**run_one([(_look("cat"), 8), (_look("villager"), 2), (_look("player"), 2)]
                           + [(_look(category), 1) for category in ("creature", "water_creature", "axolotls", "underground_water_creature",
                                                                    "water_ambient", "monster")] + [(_nothing(30, 60), 2)]),
                 "pair": "getFullLookBehavior"})
MINIMAL_LOOK = (5, {**run_one([(_look("villager"), 2), (_look("player"), 2), (_nothing(30, 60), 8)]), "pair": "getMinimalLookBehavior"})


def _interact(kind: str, memory: str = "interaction_target", **params) -> dict:
    meets = "&AgeableMob.canBreed, &AgeableMob.canBreed, " if params.get("meets") == "canBreed" else ""
    return b(f"InteractWith.of(EntityTypes.{kind.upper()}, 8, {meets}MemoryModuleType.{memory.upper()}, speedModifier, 2)", "InteractWith",
             type=kind, n=[8, 2], f=[SPEED], memory=memory, **params)


def _to_block(memory: str, close: int, too_far: int, too_long: int, speed: tuple = ("speedModifier", SPEED)) -> dict:
    return b(f"SetWalkTargetFromBlockMemory.create(MemoryModuleType.{memory.upper()}, {speed[0]}, {close}, {too_far}, {too_long})",
             "SetWalkTargetFromBlockMemory", memory=memory, f=[speed[1]], n=[close, too_far, too_long])


def _stroll(text: str, speed: float, across: int = 10, up: int = 7) -> dict:
    return b(f"VillageBoundRandomStroll.create({text})", "VillageBoundRandomStroll", f=[speed], n=[across, up])


def _validate(places: int, memory: str, said: str) -> dict:
    return b(f"ValidateNearbyPoi.create({said}, MemoryModuleType.{memory.upper()})", "ValidateNearbyPoi", memory=memory, n=[places])


def _trade(memory: str, kind: str) -> dict:
    """The gate that ends one villager's dealing with another: it forgets whom, whatever came of it."""
    return gate([(b(f"new {kind}()", kind), 1)], [], erases=[memory], run_one=True)


SAYS = "&VillagerGoalPackages.lambda$"
CORE = [
    (0, b("new Swim(0.8f)", "Swim", f=[0.8])),
    (0, b("InteractWithDoor.create()", "InteractWithDoor")),
    (0, b("new LookAtTargetSink(45, 90)", "LookAtTargetSink", duration=(45, 90))),
    (0, b("new VillagerPanicTrigger()", "VillagerPanicTrigger")),
    (0, b("WakeUp.create()", "WakeUp")),
    (0, b("ReactToBell.create()", "ReactToBell")),
    (0, b("SetRaidStatus.create()", "SetRaidStatus")),
    (0, _validate(HELD_JOB_SITE, "job_site", "profession.value().heldJobSite()")),
    (0, _validate(ACQUIRABLE_JOB_SITE, "potential_job_site", "profession.value().acquirableJobSite()")),
    (1, b("new MoveToTargetSink()", "MoveToTargetSink")),
    (2, b("PoiCompetitorScan.create()", "PoiCompetitorScan")),
    (3, b("new LookAndFollowTradingPlayerSink(speedModifier)", "LookAndFollowTradingPlayerSink", f=[SPEED])),
    # ---- "new Pair[8]": ImmutableList.of(e1 .. e12, E... others)
    (5, go_to_wanted_item("GoToWantedItem.create(speedModifier, 0, 4)", SPEED, False, 4)),
    (6, b("AcquirePoi.create(profession.value().acquirableJobSite(), MemoryModuleType.JOB_SITE, MemoryModuleType.POTENTIAL_JOB_SITE, 1, "
          f"Optional.empty(), {SAYS}getCorePackage$0)", "AcquirePoi", memory="potential_job_site", memory2="job_site",
          requires=[(OWN2, A), (OWN, A)], n=[ACQUIRABLE_JOB_SITE, 1, NO_EVENT])),
    (7, b("new GoToPotentialJobSite(speedModifier)", "GoToPotentialJobSite", f=[SPEED])),
    (8, b("YieldJobSite.create(speedModifier)", "YieldJobSite", f=[SPEED])),
    # (validateBedPoi: a bed of #villagers_can_sleep_on_bed that nobody lies in - asked of every home that is looked for.)
    (10, b(f"AcquirePoi.create({SAYS}getCorePackage$1, MemoryModuleType.HOME, 0, Optional.of(Byte.valueOf(14)), "
           "&VillagerGoalPackages.validateBedPoi)", "AcquirePoi", memory="home", n=[HOME, 0, HAPPY_VILLAGER])),
    (10, b(f"AcquirePoi.create({SAYS}getCorePackage$2, MemoryModuleType.MEETING_POINT, 1, Optional.of(Byte.valueOf(14)))", "AcquirePoi",
           memory="meeting_point", n=[MEETING, 1, HAPPY_VILLAGER])),
    (10, b("AssignProfessionFromJobSite.create()", "AssignProfessionFromJobSite")),
    (10, b("ResetProfession.create()", "ResetProfession")),
]


def _work(works: dict, harvest, bonemeal) -> list:
    """getWorkPackage, of a farmer or of anybody else: what it works with, and what a harvest and bone meal weigh with it."""
    return [
        MINIMAL_LOOK,
        (5, run_one([(works, 7),
                     (b(f"StrollAroundPoi.create(MemoryModuleType.JOB_SITE, {STROLL}, 4)", "StrollAroundPoi", memory="job_site", f=[0.4], n=[4]), 2),
                     (b(f"StrollToPoi.create(MemoryModuleType.JOB_SITE, {STROLL}, 1, 10)", "StrollToPoi", memory="job_site", f=[0.4], n=[1, 10]), 5),
                     (b("StrollToPoiList.create(MemoryModuleType.SECONDARY_JOB_SITE, speedModifier, 1, 6, MemoryModuleType.JOB_SITE)",
                        "StrollToPoiList", memory="secondary_job_site", memory2="job_site", f=[SPEED], n=[1, 6]), 5),
                     (b("new HarvestFarmland()", "HarvestFarmland"), harvest),
                     (b("new UseBonemeal()", "UseBonemeal"), bonemeal)])),
        (10, SHOW_TRADES), (10, LOOK_AND_INTERACT),
        (2, _to_block("job_site", 9, 100, 1200)),
        (3, GIFT), UPDATE,
    ]


WORK_FARMER = _work(b("new WorkAtComposter()", "WorkAtComposter"), 2, 4)
WORK = _work(b("new WorkAtPoi()", "WorkAtPoi"), 5, 7)

PLAY = [
    (0, b("new MoveToTargetSink(80, 120)", "MoveToTargetSink", duration=(80, 120))),
    FULL_LOOK,
    (5, b("PlayTagWithOtherKids.create()", "PlayTagWithOtherKids")),
    (5, run_one([(_interact("villager"), 2), (_interact("cat"), 1), (_stroll("speedModifier", SPEED), 1),
                 (b("SetWalkTargetFromLookTarget.create(speedModifier, 2)", "SetWalkTargetFromLookTarget", f=[SPEED], n=[2]), 1),
                 (b("new JumpOnBed(speedModifier)", "JumpOnBed", f=[SPEED]), 2), (_nothing(20, 40), 2)],
                requires=[("visible_villager_babies", A)])),
    UPDATE,
]
REST = [
    (2, _to_block("home", 1, 150, 1200)),
    (3, _validate(HOME, "home", f"{SAYS}getRestPackage$0")),
    (3, b("new SleepInBed()", "SleepInBed")),
    (5, run_one([(b("SetClosestHomeAsWalkTarget.create(speedModifier)", "SetClosestHomeAsWalkTarget", f=[SPEED]), 1),
                 (b("InsideBrownianWalk.create(speedModifier)", "InsideBrownianWalk", f=[SPEED]), 4),
                 (b("GoToClosestVillage.create(speedModifier, 4)", "GoToClosestVillage", f=[SPEED], n=[4]), 2), (_nothing(20, 40), 2)],
                requires=[("home", A)])),
    MINIMAL_LOOK, UPDATE,
]
MEET = [
    (2, trigger_one_shuffled([(b(f"StrollAroundPoi.create(MemoryModuleType.MEETING_POINT, {STROLL}, 40)", "StrollAroundPoi",
                                 memory="meeting_point", f=[0.4], n=[40]), 2), (b("SocializeAtBell.create()", "SocializeAtBell"), 2)])),
    (10, SHOW_TRADES), (10, LOOK_AND_INTERACT),
    (2, _to_block("meeting_point", 6, 100, 200)),
    (3, GIFT),
    (3, _validate(MEETING, "meeting_point", f"{SAYS}getMeetPackage$0")),
    (3, _trade("interaction_target", "TradeWithVillager")),
    FULL_LOOK, UPDATE,
]
IDLE = [
    (2, run_one([(_interact("villager"), 2), (_interact("villager", "breed_target", meets="canBreed"), 1), (_interact("cat"), 1),
                 (_stroll("speedModifier", SPEED), 1),
                 (b("SetWalkTargetFromLookTarget.create(speedModifier, 2)", "SetWalkTargetFromLookTarget", f=[SPEED], n=[2]), 1),
                 (b("new JumpOnBed(speedModifier)", "JumpOnBed", f=[SPEED]), 1), (_nothing(30, 60), 1)])),
    (3, GIFT), (3, LOOK_AND_INTERACT), (3, SHOW_TRADES),
    (3, _trade("interaction_target", "TradeWithVillager")),
    (3, _trade("breed_target", "VillagerMakeLove")),
    FULL_LOOK, UPDATE,
]


def _away(memory: str) -> dict:
    return b(f"SetWalkTargetAwayFrom.entity(MemoryModuleType.{memory.upper()}, runawaySpeed, 6, 0)", "SetWalkTargetAwayFrom", memory=memory,
             f=[SPEED * 1.5], n=[6, 0])


PANIC = [   # "runawaySpeed = speedModifier * 1.5f"
    (0, b("VillagerCalmDown.create()", "VillagerCalmDown")), (1, _away("nearest_hostile")), (1, _away("hurt_by_entity")),
    (3, _stroll("runawaySpeed, 2, 2", SPEED * 1.5, 2, 2)), MINIMAL_LOOK,
]
PRE_RAID = [
    (0, b("RingBell.create()", "RingBell")),
    (0, trigger_one_shuffled([(_to_block("meeting_point", 2, 150, 200, ("speedModifier * 1.5f", SPEED * 1.5)), 6),
                              (_stroll("speedModifier * 1.5f", SPEED * 1.5), 2)])),
    MINIMAL_LOOK, RESET_RAID,
]


def _if(predicate: str) -> dict:
    return b(f"BehaviorBuilder.triggerIf(&{predicate})", "BehaviorBuilder.triggerIf", pre=predicate)


RAID = [
    (0, sequence(_if("VillagerGoalPackages.raidExistsAndNotVictory"),
                 trigger_one_shuffled([(b("MoveToSkySeeingSpot.create(speedModifier)", "MoveToSkySeeingSpot", f=[SPEED]), 5),
                                       (_stroll("speedModifier * 1.1f", SPEED * 1.1), 2)]))),
    (0, b("new CelebrateVillagersSurvivedRaid(600, 600)", "CelebrateVillagersSurvivedRaid", duration=(600, 600))),
    (2, sequence(_if("VillagerGoalPackages.raidExistsAndActive"),
                 b("LocateHidingPlace.create(24, speedModifier * 1.4f, 1)", "LocateHidingPlace", f=[SPEED * 1.4], n=[24, 1]))),
    MINIMAL_LOOK, RESET_RAID,
]
HIDE = [
    # (SetHiddenState.create(seconds, closeEnoughDist): "stayHiddenTicks = seconds * 20")
    (0, b("SetHiddenState.create(15, 3)", "SetHiddenState", n=[15 * 20, 3])),
    (1, b("LocateHidingPlace.create(32, speedModifier * 1.25f, 2)", "LocateHidingPlace", f=[SPEED * 1.25], n=[32, 2])),
    MINIMAL_LOOK,
]


def _body(text: str, method: str) -> list[str]:
    """The lines of a method of a class as `fields_of` has it, its labels among them."""
    lines = text.splitlines()
    at = [i for i, line in enumerate(lines) if re.match(rf"^  (?! )(?:[\w.$<>\[\]?, ]+ )?{re.escape(method)}\(.*\) \{{$", line)]
    if len(at) != 1:
        die(f"{method}: {len(at)} methods of that name where gen_brains.BRAINS[Villager] knows one")
    return [line.strip() for line in lines[at[0] + 1:lines.index("  }", at[0])]]


def _listed(rows: list) -> list[str]:
    """The elements of the ImmutableList a package returns."""
    return [f"{row['pair']}()" if "pair" in row else f"Pair.of(Integer.valueOf({priority}), {row['text']})" for priority, row in rows]


def _held(version: str, fields_of) -> None:
    """Holds the packages, and what makes the activities of them, to the bytecode. (Called for the first of the three brains.)"""
    text = fields_of(version, PACKAGES)

    def held(method: str, lines: list[str], of: str = text) -> None:
        found = _body(of, method)
        if found != lines:
            at = next((i for i, (x, y) in enumerate(zip(found, lines)) if x != y), min(len(found), len(lines)))
            die(f"tools/mcgen/mobs/villager_brain.py: {method} reads\n         {found[at:at + 1]}\n       the rows here make\n"
                f"         {lines[at:at + 1]}\n       read the method again, and enter its rows as it has them")

    def list_of(rows: list) -> str:
        return f"return ImmutableList.of({', '.join(_listed(rows))});"

    for _, look in (FULL_LOOK, MINIMAL_LOOK):
        held(look["pair"], [f"return Pair.of(Integer.valueOf(5), {look['text']});"])
    core = _listed(CORE)
    held("getCorePackage", [f"new Pair[8][{i}] = {pair};" for i, pair in enumerate(core[12:])]
         + [f"return ImmutableList.of({', '.join(core[:12])}, new Pair[8]);"])
    ask = "if (!profession.is(VillagerProfession.FARMER)) goto "
    held("getWorkPackage", [ask + "L23;", "workAtPoi = new WorkAtComposter();", "goto L31;", "L23:", "workAtPoi = new WorkAtPoi();", "L31:",
                            ask + "L128;", "goto L129;  // carrying 2", "L128:", "L129:", ask + "L158;", "goto L160;  // carrying 4", "L158:", "L160:",
                            list_of(_work(b("workAtPoi", "WorkAtPoi"), "{2 | 5}", "{4 | 7}"))])
    held("getPlayPackage", [list_of(PLAY)])
    held("getRestPackage", [list_of(REST)])
    held("getMeetPackage", [list_of(MEET)])
    held("getIdlePackage", [list_of(IDLE)])
    held("getPanicPackage", ["runawaySpeed = speedModifier * 1.5f;", list_of(PANIC)])
    held("getPreRaidPackage", [list_of(PRE_RAID)])
    held("getRaidPackage", [list_of(RAID)])
    held("getHidePackage", ["closeEnoughDist = 2;", list_of(HIDE)])
    for package, i, said in (("Core", 0, "1"), ("Core", 1, "p.is(PoiTypes.HOME)"), ("Core", 2, "p.is(PoiTypes.MEETING)"),
                             ("Rest", 0, "p.is(PoiTypes.HOME)"), ("Meet", 0, "p.is(PoiTypes.MEETING)")):
        held(f"lambda$get{package}Package${i}", [f"return {said};"])

    # ---- and the class: which package is which activity's, in which order, and what it asks to be the active one.
    def activity(name: str, package: str, needs: str = "") -> str:
        need = f", ImmutableSet.of(Pair.of(MemoryModuleType.{needs}, MemoryStatus.VALUE_PRESENT))" if needs else ""
        return f"activities.add(ActivityData.create(Activity.{name}, VillagerGoalPackages.get{package}Package({'profession, ' if package in ('Work', 'Core') else ''}{SPEED}f){need}));"

    villager = fields_of(version, VILLAGER)
    held("lambda$static$0", ["profession = body.getVillagerData().profession();", "activities = new ArrayList();", "if (!body.isBaby()) goto L45;",
                             activity("PLAY", "Play"), "goto L77;", "L45:", activity("WORK", "Work", "JOB_SITE"), "L77:", activity("CORE", "Core"),
                             activity("MEET", "Meet", "MEETING_POINT"), activity("REST", "Rest"), activity("IDLE", "Idle"),
                             activity("PANIC", "Panic"), activity("PRE_RAID", "PreRaid"), activity("RAID", "Raid"), activity("HIDE", "Hide"),
                             "return activities;"], villager)
    held("registerBrainGoals", ["if (!this.isBaby()) goto L17;", "brain.setSchedule(EnvironmentAttributes.BABY_VILLAGER_ACTIVITY);", "goto L24;",
                                "L17:", "brain.setSchedule(EnvironmentAttributes.VILLAGER_ACTIVITY);", "L24:",
                                "brain.updateActivityFromSchedule(this.level().environmentAttributes(), this.level().getGameTime(), this.position());"],
         villager)


def _brain(first: dict, schedule: str) -> dict:
    """One of the three: `first`, what it does while the grown ones work, then what all of them do."""
    def activity(name: str, rows: list, needs: str = "") -> dict:
        return {"activity": name, "pairs": True, "rows": rows, **({"requires": [(needs, P)]} if needs else {})}
    return {
        "class": VILLAGER,
        "sensors": ["NEAREST_LIVING_ENTITIES", "NEAREST_PLAYERS", "NEAREST_ITEMS", "NEAREST_BED", "HURT_BY", "VILLAGER_HOSTILES",
                    "VILLAGER_BABIES", "SECONDARY_POIS", "GOLEM_DETECTED"],
        "ai": PACKAGES, "ai_digest": "ac45e62b8e48", "reads": _held,
        "activities": [first, activity("core", CORE), activity("meet", MEET, "meeting_point"), activity("rest", REST), activity("idle", IDLE),
                       activity("panic", PANIC), activity("pre_raid", PRE_RAID), activity("raid", RAID), activity("hide", HIDE)],
        "schedule": schedule,
    }


BRAINS = {
    "Villager": _brain({"activity": "work", "pairs": True, "rows": WORK, "requires": [("job_site", P)]}, "villager_activity"),
    "VillagerFarmer": {**_brain({"activity": "work", "pairs": True, "rows": WORK_FARMER, "requires": [("job_site", P)]}, "villager_activity"),
                       "variant_of": "Villager"},
    "VillagerBaby": {**_brain({"activity": "play", "pairs": True, "rows": PLAY}, "baby_villager_activity"), "variant_of": "Villager"},
}


def emit(j) -> str:
    # VillagerHostilesSensor: "...put(EntityTypes.DROWNED, Float.valueOf(8.0f)).put(..)", of a dozen types.
    text = j.fields_of(ENTITY + "ai.sensing.VillagerHostilesSensor")
    line = re.search(r"^    ACCEPTABLE_DISTANCE_FROM_HOSTILES = ImmutableMap\.builder\(\)(.*)\.build\(\);$", text, re.M)
    feared = re.findall(r"\.put\(EntityTypes\.(\w+), Float\.valueOf\((\d+)\.0f\)\)", line.group(1)) if line else []
    if not feared or "".join(f".put(EntityTypes.{who}, Float.valueOf({far}.0f))" for who, far in feared) != line.group(1):
        die("VillagerHostilesSensor.ACCEPTABLE_DISTANCE_FROM_HOSTILES is not whole blocks by type: villager_senses.cpp knows them so")
    within = [0] * len(j.entity_ids)
    for who, far in feared:
        within[j.entity_ids[who.lower()]] = int(far)
    # GiveGiftToHero.GIFTS: a table by the trade; UNEMPLOYED_GIFT of any that is not in it (getOrDefault).
    text = j.fields_of(ENTITY + "ai.behavior.GiveGiftToHero")
    gifts = dict(re.findall(r"\.put\(VillagerProfession\.(\w+), BuiltInLootTables\.(\w+)_GIFT\)", text))
    trades = {name.split(":", 1)[1].upper(): e["protocol_id"] for name, e in j.static_regs["minecraft:villager_profession"]["entries"].items()}
    if len(gifts) != 13 or set(gifts) - set(trades):
        die(f"GiveGiftToHero.GIFTS reads {gifts}: tools/mcgen/mobs/villager_brain.py knows thirteen trades with a table each")
    of_trade = [gifts.get(name, "UNEMPLOYED").capitalize() for name in sorted(trades, key=lambda name: trades[name])]
    # CelebrateVillagersSurvivedRaid.getFirework: "color.getFireworkColor()", of a DyeColor that is drawn.
    colours = j.game["enums"]["net.minecraft.world.item.DyeColor"]
    if [c["id"] for c in colours] != list(range(16)):
        die("DyeColor is not sixteen colours by id: villager_raid.cpp draws one of sixteen")
    return ("// Which places a behaviour of its rows is about (BehaviorRow::n[0] of AcquirePoi, ValidateNearbyPoi): what its trade may hold,\n"
            "// what one of it may look for, a bed, a bell.\n"
            + "".join(f"inline constexpr int kPlaces{word} = {i};\n" for i, word in enumerate(PLACES))
            + "// Whom it is afraid of, by the entity type: how near that one has to be (VillagerHostilesSensor), in blocks; nought: of nobody.\n"
            f"inline constexpr unsigned char kFears[entity_type::kCount] = {{{', '.join(str(far) for far in within)}}};\n"
            "// Whose table of gifts one of a trade gives of (GiveGiftToHero.GIFTS), by the trade: gen::loot::kGift<that>.\n"
            f"#define VILLAGER_GIFTS(X) {' '.join(f'X({who})' for who in of_trade)}\n"
            "// DyeColor.getFireworkColor, by its id: what a rocket is of that it sends up.\n"
            f"inline constexpr unsigned kRocketColours[16] = {{{', '.join(hex(c['fireworkColor']) for c in colours)}}};\n"
            + j.ids("kSleepsOn", j.tag("block", "villagers_can_sleep_on_bed"), "#villagers_can_sleep_on_bed")
            + j.ids("kJumpsOn", j.tag("block", "villager_babies_can_jump_on_bed"), "#villager_babies_can_jump_on_bed: what a young one jumps on"))
