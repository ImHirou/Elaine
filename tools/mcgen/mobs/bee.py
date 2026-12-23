# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: the bee (server/mobs/mob_bee.cpp; the hive it lives in is server/blocks/hives.cpp)."""
from __future__ import annotations

import json

from mcgen import die

BEE = "net.minecraft.world.entity.animal.bee.Bee"
HIVE = "net.minecraft.world.level.block.entity.BeehiveBlockEntity"
BLOCK = "net.minecraft.world.level.block."
_TARGET = {"target.TargetGoal": "49958e882dbb"}
_BEE_USES = {"canUse", "canContinueToUse"}


def _bee_goal(name: str, digest: str, flags: str = "", more: tuple = (), **facts) -> dict:
    """A class of Bee.BaseBeeGoal: "canBeeUse() && !isAngry()", and as much to go on."""
    return {"flags": flags, "declares": _BEE_USES | set(more), "digest": {f"{BEE}${name}": digest, f"{BEE}$BaseBeeGoal": "4515655cda40"}, **facts}


GOALS = {
    "Bee$BeeAttackGoal": {"flags": "MOVE LOOK", "every_tick": True,
                          "declares": {"canUse", "canContinueToUse", "start", "stop", "requiresUpdateEveryTick", "tick"},
                          "digest": {f"{BEE}$BeeAttackGoal": "7c38e162100c", "MeleeAttackGoal": "2172e3a53d63"}},
    "Bee$BeeEnterHiveGoal": _bee_goal("BeeEnterHiveGoal", "41f8f9739693", more=("start",)),
    "Bee$ValidateHiveGoal": _bee_goal("ValidateHiveGoal", "052991d9534a", more=("start",)),
    "Bee$ValidateFlowerGoal": _bee_goal("ValidateFlowerGoal", "5cefb453a54f", more=("start",)),
    "Bee$BeePollinateGoal": _bee_goal("BeePollinateGoal", "72b5d2d15344", "MOVE", ("start", "stop", "requiresUpdateEveryTick", "tick"),
                                      every_tick=True),
    "Bee$BeeLocateHiveGoal": _bee_goal("BeeLocateHiveGoal", "a91ea04e5750", more=("start",)),
    "Bee$BeeGoToHiveGoal": _bee_goal("BeeGoToHiveGoal", "64e64e973c05", "MOVE", ("start", "stop", "tick")),
    "Bee$BeeGoToKnownFlowerGoal": _bee_goal("BeeGoToKnownFlowerGoal", "06729e979973", "MOVE", ("start", "stop", "tick")),
    "Bee$BeeGrowCropGoal": _bee_goal("BeeGrowCropGoal", "ab43fd8b3e8d", more=("tick",)),
    "Bee$BeeWanderGoal": {"flags": "MOVE", "declares": {"canUse", "canContinueToUse", "start"}, "digest": {f"{BEE}$BeeWanderGoal": "7c495876ca79"}},
    "Bee$BeeHurtByOtherGoal": {"flags": "TARGET", "declares": {"canUse", "canContinueToUse", "start", "stop"},
                               "digest": {f"{BEE}$BeeHurtByOtherGoal": "4904e63d2ee8", "target.HurtByTargetGoal": "c367db0579e8", **_TARGET}},
    "Bee$BeeBecomeAngryTargetGoal": {"flags": "TARGET", "declares": {"canUse", "canContinueToUse", "start", "stop"},
                                     "digest": {f"{BEE}$BeeBecomeAngryTargetGoal": "bdb391f1dcf8",
                                                "target.NearestAttackableTargetGoal": "038d5a069099", **_TARGET}},
}

# What else mob_bee.cpp and hives.cpp are a port of.
HELD = {
    BEE: "ebb63bd11ed0",
    f"{BEE}$BeeLookControl": "1c850987cba6",
    HIVE: "46ca32c44b05",
    f"{HIVE}$Occupant": "f8f2820899a2",
    f"{HIVE}$BeeData": "7156a5f6ae7b",
    BLOCK + "BeehiveBlock": "7ab9da2cd7ae",
    BLOCK + "WitherRoseBlock": "9b3bd04b93a4",
    BLOCK + "EyeblossomBlock": "1c016dcaa923",
    "net.minecraft.util.debug.DebugBeeInfo": "d39cbfcfbc9f",
}

CLASSES = {
    "Bee": {
        "class": BEE,
        "hooks": True,
        "ambient": None, "volume": 0.4, "food": "#bee_food", "offspring": "bee", "baby": ("half",),
        "nav": "bee", "nav_says": {"path_length": 48.0}, "fly_control": (20, True),
        "reads": {"getWalkTargetValue": ["if (!level.getBlockState(pos).isAir()) goto L16;", "return 10.0f;"]},
        "saves": ["hive_pos", "flower_pos", "HasNectar", "HasStung", "TicksSincePollination", "CannotEnterHiveTicks",
                  "CropsGrownSincePollination", "anger_end_time", "AngerTime", "angry_at"],
        "times": ["anger_end_time"],
        "goals": [
            ("goal", 0, "Bee$BeeAttackGoal", "this, 1.399999976158142d, 1", {"speed": 1.399999976158142, "follow_unseen": True}),
            ("goal", 1, "Bee$BeeEnterHiveGoal", "", {}),
            ("goal", 2, "BreedGoal", "1", {"speed": 1.0}),
            ("goal", 3, "TemptGoal", "1.25d, &Bee.lambda$registerGoals$0, 0", {"speed": 1.25, "items": "#bee_food"}),
            ("goal", 3, "Bee$ValidateHiveGoal", "", {}),
            ("goal", 3, "Bee$ValidateFlowerGoal", "", {}),
            ("goal", 4, "Bee$BeePollinateGoal", "", {}),
            ("goal", 5, "FollowParentGoal", "1.25d", {"speed": 1.25}),
            ("goal", 5, "Bee$BeeLocateHiveGoal", "", {}),
            ("goal", 5, "Bee$BeeGoToHiveGoal", "", {}),
            ("goal", 6, "Bee$BeeGoToKnownFlowerGoal", "", {}),
            ("goal", 7, "Bee$BeeGrowCropGoal", "", {}),
            ("goal", 8, "Bee$BeeWanderGoal", "", {}),
            ("goal", 9, "FloatGoal", "", {}),
            ("target", 1, "Bee$BeeHurtByOtherGoal", "this .setAlertOthers()", {"alert": True}),
            # ("super(bee, Player.class, 10, true, false, bee::isAngryAt)")
            ("target", 2, "Bee$BeeBecomeAngryTargetGoal", "", {"target": "Player", "interval": 10, "must_see": True,
                                                               "selector": "NeutralMob.isAngryAt"}),
            ("target", 3, "ResetUniversalAngerTargetGoal", "1", {}),
        ],
        "lambdas": {"lambda$registerGoals$0": "return i.is(ItemTags.BEE_FOOD);"},
        "declares": {
            "registerGoals": "ported", "createAttributes": "engine", "createNavigation": "engine", "defineSynchedData": "ported",
            "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported", "getWalkTargetValue": "ported",
            "doHurtTarget": "ported", "hurtServer": "ported", "mobInteract": "ported", "isFood": "engine",
            "getBreedOffspring": "engine", "customServerAiStep": "ported", "aiStep": "ported",
            # (behind super's it draws for the nectar that drips, which its client shows by itself, and how far it is rolled)
            "tick": "client", "spawnFluidParticle": "client", "getRollAmount": "client", "updateRollAmount": "client",
            "attractsBees": "ported", "pathfindRandomlyTowards": "ported", "wantsToEnterHive": "ported",
            "isTiredOfLookingForNectar": "ported", "isHiveNearFire": "ported", "isHiveValid": "ported", "doesHiveHaveSpace": "ported",
            "getBeehiveBlockEntity": "ported", "isTooFarAway": "ported", "closerThan": "ported", "dropHive": "ported",
            "dropFlower": "ported", "dropOffNectar": "ported", "setStayOutOfHiveCountdown": "ported", "hasHive": "ported",
            "getHivePos": "ported", "setHivePos": "ported", "hasSavedFlowerPos": "ported", "getSavedFlowerPos": "ported",
            "setSavedFlowerPos": "ported", "resetTicksWithoutNectarSinceExitingHive": "ported",
            "getCropsGrownSincePollination": "ported", "resetNumCropsGrownSincePollination": "ported",
            "incrementNumCropsGrownSincePollination": "ported", "hasNectar": "ported", "setHasNectar": "ported", "hasStung": "ported",
            "setHasStung": "ported", "isRolling": "ported", "setRolling": "ported", "getFlag": "ported", "setFlag": "ported",
            "startPersistentAngerTimer": "ported", "setPersistentAngerEndTime": "ported", "getPersistentAngerEndTime": "ported",
            "setPersistentAngerTarget": "ported", "getPersistentAngerTarget": "ported",
            "getAmbientSound": "engine", "getHurtSound": "elsewhere", "getDeathSound": "elsewhere", "getSoundVolume": "engine",
            "playStepSound": "engine",
            # (gen_physics.FLIES, gen_steps.NEVER_LAND; gen_leashes)
            "checkFallDamage": "elsewhere", "isFlapping": "elsewhere", "isFlying": "elsewhere", "omnidirectionalAirMover": "elsewhere",
            "jumpInLiquid": "elsewhere", "getLeashOffset": "elsewhere",
            # (what an operator is told of it: Game::tell_minds)
            "registerDebugValues": "ported", "getTravellingTicks": "ported", "getBlacklistedHives": "ported",
        },
    },
}

# FlowerBlock.getBeeInteractionEffect: null, but of these. {class: (effect, ticks, how the method reads)}
FLOWER_EFFECTS = {"WitherRoseBlock": ("wither", 40, "return new MobEffectInstance(MobEffects.WITHER, 40);"),
                  "EyeblossomBlock": ("poison", 25, "return new MobEffectInstance(MobEffects.POISON, 25);")}


def emit(j) -> str:
    blocks = j.game["blocks"]
    out = ["// Bee.attractsBees: #bee_attractive - dry (`waterlogged`, where a block has that), and of a sunflower the upper half. And what\n"
           "// a bee that has nectar grows as it flies over: #bee_growables. By the blocks' numbers.\n",
           j.ids("kAttractive", j.tag("block", "bee_attractive")), j.ids("kGrowables", j.tag("block", "bee_growables"))]
    sunflower = blocks["minecraft:sunflower"]
    half = sunflower["properties"]
    if [p["name"] for p in half] != ["half"] or half[0]["values"] != ["upper", "lower"]:
        die(f"mobs/bee.py: a sunflower has the properties {half}")
    out.append(f"inline constexpr unsigned short kSunflowerLower = {sunflower['first_state'] + half[0]['values'].index('lower') * half[0]['stride']};\n")

    # The flowers that do something to a bee that is fed them: BEE_FOOD whose block says so.
    for cls, (_, _, line) in FLOWER_EFFECTS.items():
        if j.methods_of(BLOCK + cls).get("getBeeInteractionEffect") != [line]:
            die(f"mobs/bee.py: {cls}.getBeeInteractionEffect reads {j.methods_of(BLOCK + cls).get('getBeeInteractionEffect')}")
    food = set(j.tag("item", "bee_food"))
    rows = []
    effects = j.static_regs["minecraft:mob_effect"]["entries"]
    for b in blocks.values():
        cls = next((c for c in b["class"] if c in FLOWER_EFFECTS), None)
        if cls and b.get("item") and j.item_ids[b["item"]] in food:
            effect, ticks, _ = FLOWER_EFFECTS[cls]
            rows.append(f"{{{j.item_ids[b['item']]}, {effects['minecraft:' + effect]['protocol_id']}, {ticks}}}")
    if len(rows) != 2:      # (a wither rose and an open eyeblossom; one that is shut is no food)
        die(f"mobs/bee.py: {len(rows)} flowers of #bee_food do something to a bee")
    out.append("// FlowerBlock.getBeeInteractionEffect of those a bee is fed: a wither rose, an open eyeblossom.\n"
               "struct FlowerEffect {\n    unsigned short item;\n    unsigned char effect;  // minecraft:mob_effect\n    unsigned char ticks;\n};\n"
               f"inline constexpr FlowerEffect kFlowerEffects[] = {{{', '.join(rows)}}};\n")

    # EnvironmentAttributes.BEES_STAY_IN_HIVE: false; the day's timeline says "or true" for the night, and the weather's layer
    # that it is so while it rains at all (WeatherAttributes.RAIN and THUNDER: a boolean's stateChangeLerp is a step at nought).
    day = json.loads(j.data.zip.read("data/minecraft/timeline/day.json"))
    track = day["tracks"].get("minecraft:gameplay/bees_stay_in_hive")
    if (day.get("period_ticks") != 24000 or day.get("clock") != "minecraft:overworld" or not track or track.get("modifier") != "or"
            or [k["value"] for k in track["keyframes"]] != [True, False]):
        die(f"timeline/day.json: gameplay/bees_stay_in_hive is {track} - Game::bees_stay_in knows a night from one keyframe to the other")
    for n in j.data.names:
        if n.endswith(".json") and n.startswith(("data/minecraft/dimension_type/", "data/minecraft/worldgen/biome/")):
            if "minecraft:gameplay/bees_stay_in_hive" in json.loads(j.data.zip.read(n)).get("attributes", {}):
                die(f"{n} says gameplay/bees_stay_in_hive of itself: Game::bees_stay_in asks the day and the rain alone")
    since, until = (k["ticks"] for k in track["keyframes"])
    out.append("// EnvironmentAttributes.BEES_STAY_IN_HIVE, of a dimension that has a day: from this tick of it to that one.\n"
               f"inline constexpr int kStayFrom = {since}, kStayUntil = {until};\n")
    return "".join(out)
