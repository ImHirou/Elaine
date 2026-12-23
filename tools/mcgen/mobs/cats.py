# SPDX-License-Identifier: GPL-3.0-or-later
"""The cat and the ocelot (server/mobs/mob_felines.cpp)."""
import json

import worldgen
from mcgen import die

GOAL = "net.minecraft.world.entity.ai.goal."
ENTITY = "net.minecraft.world.entity."
FELINE = ENTITY + "animal.feline."

TEMPT = {"canUse", "canContinueToUse", "start", "stop", "tick"}
MOVE_TO_BLOCK = {"canUse", "canContinueToUse", "start", "stop", "requiresUpdateEveryTick", "tick"}
GOALS = {
    # A TemptGoal of what can be scared off by whoever tempts it: not by a player it has taken to while it was at it (a cat's), not
    # once it trusts (an ocelot's).
    "Cat$CatTemptGoal": {"as": "TemptGoal", "flags": "MOVE LOOK", "declares": TEMPT,
                         "digest": {FELINE + "Cat$CatTemptGoal": "1155f17ff7de", "TemptGoal": "bab68a313cec"}},
    "Ocelot$OcelotTemptGoal": {"as": "TemptGoal", "flags": "MOVE LOOK", "declares": TEMPT,
                               "digest": {FELINE + "Ocelot$OcelotTemptGoal": "fb2201cb4b73", "TemptGoal": "bab68a313cec"}},
    # An AvoidEntityGoal of the players, of one that is nobody's, or trusts nobody.
    "Cat$CatAvoidEntityGoal": {"as": "AvoidEntityGoal", "flags": "MOVE", "declares": TEMPT,
                               "digest": {FELINE + "Cat$CatAvoidEntityGoal": "257b26e3e284", "AvoidEntityGoal": "39c6aadad431"}},
    "Ocelot$OcelotAvoidEntityGoal": {"as": "AvoidEntityGoal", "flags": "MOVE", "declares": TEMPT,
                                     "digest": {FELINE + "Ocelot$OcelotAvoidEntityGoal": "a422dadf3a98", "AvoidEntityGoal": "39c6aadad431"}},
    # It lies down by its owner who sleeps, and brings them something in the morning.
    "Cat$CatRelaxOnOwnerGoal": {"flags": "", "declares": TEMPT, "digest": {FELINE + "Cat$CatRelaxOnOwnerGoal": "11f622d5fa14"}},
    # Two MoveToBlockGoals (goals_blocks.cpp): onto a bed, to lie there; onto a chest, a furnace that burns or a bed's foot, to sit.
    "CatLieOnBlockGoal": {"flags": "MOVE JUMP", "every_tick": True, "declares": MOVE_TO_BLOCK,
                          "digest": {"CatLieOnBlockGoal": "8988c8971c90", "MoveToBlockGoal": "82c14b21f458"}},
    "CatSitOnBlockGoal": {"flags": "MOVE JUMP", "every_tick": True, "declares": MOVE_TO_BLOCK,
                          "digest": {"CatSitOnBlockGoal": "46f51109bea2", "MoveToBlockGoal": "82c14b21f458"}},
    # How both of them hunt.
    "OcelotAttackGoal": {"flags": "MOVE LOOK", "every_tick": True,
                         "declares": {"canUse", "canContinueToUse", "stop", "requiresUpdateEveryTick", "tick"},
                         "digest": {"OcelotAttackGoal": "ee358d52fc9b"}},
}

AVOIDS_PLAYERS = {"avoid": "Player", "distance": 16.0, "walk": 0.8, "sprint": 1.33}
CLASSES = {
    "Cat": {
        "class": FELINE + "Cat", "hooks": True,
        "interval": 120, "food": "#cat_food", "offspring": "cat", "baby": (0.3, 0.35, 0.34375),
        "saves": ["CollarColor"],       # (whose it is, and that it sits: every tamable's; what it is one of: entity/variants.hpp)
        "goals": [
            ("goal", 1, "FloatGoal", "", {}),
            ("goal", 1, "TamableAnimal$TamableAnimalPanicGoal", "1.5d", {"speed": 1.5}),
            ("goal", 2, "SitWhenOrderedToGoal", "", {}),
            ("goal", 3, "Cat$CatRelaxOnOwnerGoal", "", {}),
            ("goal", 4, "Cat$CatTemptGoal", "0.6d, &Cat.lambda$registerGoals$0, 1", {"speed": 0.6, "items": "#cat_food"}),
            ("goal", 5, "CatLieOnBlockGoal", "1.1d, 8", {"speed": 1.1, "levels": 6}),   # (super(cat, speedModifier, searchRange, 6))
            ("goal", 6, "FollowOwnerGoal", "1, 10.0f, 5.0f", {"speed": 1.0, "start": 10.0, "stop": 5.0}),
            ("goal", 7, "CatSitOnBlockGoal", "0.8d", {"speed": 0.8, "levels": 1}),      # (super(cat, speedModifier, 8))
            ("goal", 8, "LeapAtTargetGoal", "0.3f", {"yd": 0.3}),
            ("goal", 9, "OcelotAttackGoal", "", {}),
            ("goal", 10, "BreedGoal", "0.8d", {"speed": 0.8}),
            ("goal", 11, "WaterAvoidingRandomStrollGoal", "0.8d, 1.0000001E-5f", {"speed": 0.8, "probability": 1.0000001e-05}),
            ("goal", 12, "LookAtPlayerGoal", "Player.class, 10.0f", {"distance": 10.0}),
            ("target", 1, "NonTameRandomTargetGoal", "Rabbit.class, 0, null", {"target": "Rabbit", "must_see": False}),
            ("target", 1, "NonTameRandomTargetGoal", "Turtle.class, 0, Turtle.BABY_ON_LAND_SELECTOR",
             {"target": "Turtle", "must_see": False, "selector": "Turtle.BABY_ON_LAND_SELECTOR"}),
        ],
        # (reassessTameGoals: there while it is nobody's.)
        "late": [("goal", 4, "Cat$CatAvoidEntityGoal", "Player.class, 16.0f, 0.8d, 1.33d", AVOIDS_PLAYERS, "avoidPlayersGoal")],
        "lambdas": {"lambda$registerGoals$0": "return i.is(ItemTags.CAT_FOOD);"},
        # (It purrs, it says what one says that is somebody's, or what a stray does: its `ambient` hook.)
        "reads": {"getAmbientSound": ["if (!this.isTame()) goto L75;", "if (!this.isInLove()) goto L30;",
                                      "return this.getSoundSet().purrSound().value();"]},
        "declares": {
            "registerGoals": "ported", "getVariant": "ported", "setVariant": "ported", "getSoundVariant": "ported",
            "setSoundVariant": "ported", "getSoundSet": "ported",
            "get": "elsewhere",       # (what a stack takes of the mob: as the farm animals', gen_mobs.TO_STACK)
            "applyImplicitComponents": "ported", "applyImplicitComponent": "ported", "setLying": "ported", "isLying": "ported",
            "setRelaxStateOne": "ported", "isRelaxStateOne": "ported", "getCollarColor": "ported", "setCollarColor": "ported",
            "defineSynchedData": "ported", "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported",
            "customServerAiStep": "ported", "getAmbientSound": "ported", "getAmbientSoundInterval": "engine",
            "hiss": "elsewhere",      # (a phantom has them hiss: PhantomSweepAttackGoal.canContinueToUse)
            "getHurtSound": "ported", "getDeathSound": "ported", "createAttributes": "engine", "getDefaultDimensions": "engine",
            "playEatingSound": "ported", "tick": "ported", "handleLieDown": "ported",
            # (what its client draws it lying by: nobody on a server asks)
            "isLyingOnTopOfSleepingPlayer": "client", "updateLieDownAmount": "client", "updateRelaxStateOneAmount": "client",
            "getLieDownAmount": "client", "getLieDownAmountTail": "client", "getRelaxStateOneAmount": "client",
            "getBreedOffspring": "ported", "canMate": "ported", "finalizeSpawn": "ported", "mobInteract": "ported", "isFood": "engine",
            "removeWhenFarAway": "ported", "setTame": "ported", "reassessTameGoals": "ported", "tryToTame": "ported",
            "isSteppingCarefully": "ported",
        },
    },
    "Ocelot": {
        "class": FELINE + "Ocelot", "hooks": True,
        "ambient": "entity.ocelot.ambient", "interval": 900, "food": "#ocelot_food", "offspring": "ocelot", "baby": (0.3, 0.35, 0.34375),
        "saves": ["Trusting"],
        "goals": [
            ("goal", 1, "FloatGoal", "", {}),
            ("goal", 3, "Ocelot$OcelotTemptGoal", "0.6d, &Ocelot.lambda$registerGoals$0, 1", {"speed": 0.6, "items": "#ocelot_food"}),
            ("goal", 7, "LeapAtTargetGoal", "0.3f", {"yd": 0.3}),
            ("goal", 8, "OcelotAttackGoal", "", {}),
            ("goal", 9, "BreedGoal", "0.8d", {"speed": 0.8}),
            ("goal", 10, "WaterAvoidingRandomStrollGoal", "0.8d, 1.0000001E-5f", {"speed": 0.8, "probability": 1.0000001e-05}),
            ("goal", 11, "LookAtPlayerGoal", "Player.class, 10.0f", {"distance": 10.0}),
            ("target", 1, "NearestAttackableTargetGoal", "Chicken.class, 0", {"target": "Chicken", "must_see": False}),
            ("target", 1, "NearestAttackableTargetGoal", "Turtle.class, 10, 0, 0, Turtle.BABY_ON_LAND_SELECTOR",
             {"target": "Turtle", "must_see": False, "selector": "Turtle.BABY_ON_LAND_SELECTOR"}),
        ],
        # (reassessTrustingGoals: there while it trusts nobody.)
        "late": [("goal", 4, "Ocelot$OcelotAvoidEntityGoal", "Player.class, 16.0f, 0.8d, 1.33d", AVOIDS_PLAYERS, "ocelotAvoidPlayersGoal")],
        "lambdas": {"lambda$registerGoals$0": "return i.is(ItemTags.OCELOT_FOOD);"},
        "declares": {
            "registerGoals": "ported", "isTrusting": "ported", "setTrusting": "ported", "addAdditionalSaveData": "ported",
            "readAdditionalSaveData": "ported", "defineSynchedData": "ported", "customServerAiStep": "ported",
            "removeWhenFarAway": "ported", "createAttributes": "engine", "getAmbientSound": "engine", "getAmbientSoundInterval": "engine",
            "getHurtSound": "elsewhere", "getDeathSound": "elsewhere", "mobInteract": "ported", "handleEntityEvent": "client",
            "spawnTrustingParticles": "client", "reassessTrustingGoals": "ported", "getDefaultDimensions": "engine",
            "getBreedOffspring": "engine", "isFood": "engine", "checkOcelotSpawnRules": "elsewhere", "checkSpawnObstruction": "elsewhere",
            "finalizeSpawn": "ported", "getLeashOffset": "client", "isSteppingCarefully": "ported",
        },
    },
}

# ...whole, for what of a method no table above looks at; which cat one is made as; and the chest one sits on (Game::chest_blocked).
HELD = {
    FELINE + "Cat": "3a3863c0f658",
    FELINE + "Ocelot": "d4f5a05f03d9",
    FELINE + "CatSoundVariants": "c9611d6fa54e",
    ENTITY + "variant.MoonBrightnessCheck": "306769425d78",
    ENTITY + "variant.StructureCheck": "78fcf4ddf295",
    "net.minecraft.world.level.block.ChestBlock": "7a58ff550cd4",
}

# The keys of a cat's sounds (CatSoundVariant.CatSoundSet), in the order of cats::SoundSet.
SOUNDS = ("ambient_sound", "stray_ambient_sound", "hiss_sound", "hurt_sound", "death_sound", "eat_sound", "beg_for_food_sound", "purr_sound",
          "purreow_sound")
GIFT_CHANCE = "minecraft:gameplay/cat_waking_up_gift_chance"


def _spawns_as(j) -> tuple[dict[tuple[bool, bool], list[int]], float, list[int]]:
    """PriorityProvider.select over data/minecraft/cat_variant, of a cat that stands in a structure the variants name or not, under a
    moon that is as bright as they ask or not: {(in one, bright): the variants, by their ids}; how bright; and which structures."""
    names = j.data.entries("cat_variant")
    bright, places = set(), set()
    asks: list[tuple[int, int, str | None]] = []        # (priority, the variant's id, what it asks)
    for at, name in enumerate(names):
        for one in json.loads(j.data.zip.read(f"data/minecraft/cat_variant/{name.split(':', 1)[1]}.json"))["spawn_conditions"]:
            condition = one.get("condition")
            kind = condition["type"] if condition else None
            if kind == "minecraft:moon_brightness" and set(condition["range"]) == {"min"}:
                bright.add(condition["range"]["min"])
            elif kind == "minecraft:structure" and isinstance(condition["structures"], str) and condition["structures"].startswith("#"):
                places.add(condition["structures"][1:])
            elif kind is not None:
                die(f"cat_variant/{name} spawns where {condition}: mobs/cats.py knows a moon that is bright enough, and structures of a tag")
            asks.append((one["priority"], at, kind))
    if len(bright) != 1 or len(places) != 1:
        die(f"the cat variants ask for moons of {bright} and for structures of {places}: mobs/cats.py knows one of each")
    in_tag = j.data.tags("worldgen/structure").get(places.pop())
    structures = [s["name"] for s in worldgen.load(j.version, "structures")["structures"]]
    if not in_tag or any(not isinstance(v, str) or v.startswith("#") for v in in_tag):
        die(f"the structures in which cats are black are {in_tag}")
    out = {}
    for inside in (False, True):
        for moon in (False, True):
            holds = [(p, at) for p, at, kind in asks
                     if kind is None or (kind == "minecraft:structure" and inside) or (kind == "minecraft:moon_brightness" and moon)]
            most = max(p for p, _ in holds)
            out[inside, moon] = [at for p, at in holds if p == most]
    return out, bright.pop(), [structures.index(v.split(":", 1)[1]) for v in in_tag]


def _gift(j) -> tuple[int, int, float]:
    """EnvironmentAttributes.CAT_WAKING_UP_GIFT_CHANCE: nought where nothing says it, and "maximum" the day's - from one keyframe to
    the other, round the end of the day. (from, until, how likely)"""
    says = [n for n in j.data.names if n.endswith(".json") and n.startswith(("data/minecraft/timeline/", "data/minecraft/dimension_type/",
                                                                              "data/minecraft/worldgen/biome/")) and GIFT_CHANCE.encode() in j.data.zip.read(n)]
    if says != ["data/minecraft/timeline/day.json"]:
        die(f"{GIFT_CHANCE} is said by {says}, not by the timeline day alone")
    day = json.loads(j.data.zip.read(says[0]))
    track = day["tracks"][GIFT_CHANCE]
    keys = track["keyframes"]
    if (day.get("period_ticks") != 24000 or day.get("clock") != "minecraft:overworld" or track.get("modifier") != "maximum"
            or track.get("ease") != "constant" or len(keys) != 2 or keys[0]["value"] != 0 or not 0 < keys[1]["value"] <= 1):
        die(f"timeline/day.json: {GIFT_CHANCE} is {track} - mob_felines.cpp knows a day of 24000 ticks with a chance from one keyframe on, and none from the other")
    return keys[1]["ticks"], keys[0]["ticks"], keys[1]["value"]


def emit(j) -> str:
    o = ["// CatSoundVariant, by its id: what a grown one sounds like, and a young one (CatSoundSet).\n"
         "struct SoundSet {\n    unsigned short ambient, stray_ambient, hiss, hurt, death, eat, beg_for_food, purr, purreow;\n};\n"
         "inline constexpr SoundSet kSounds[][2] = {\n"]
    # (A phantom has them hiss: ClassCode<Phantom>::cats_hiss.)
    if j.methods_of("net.minecraft.world.entity.animal.feline.Cat").get("hiss") != ["this.makeSound(this.getSoundSet().hissSound().value());"]:
        die("tools/mcgen/mobs/cats.py: Cat.hiss is another - read it again (server/mobs/mob_phantom.cpp)")
    names = j.data.entries("cat_sound_variant")
    for name in names:
        v = json.loads(j.data.zip.read(f"data/minecraft/cat_sound_variant/{name.split(':', 1)[1]}.json"))
        if set(v) != {"adult_sounds", "baby_sounds"} or any(set(one) != set(SOUNDS) for one in v.values()):
            die(f"cat_sound_variant/{name}: not the sounds mobs/cats.py knows ({v})")
        row = ", ".join("{" + ", ".join(str(j.sound_ids[v[age][k]]) for k in SOUNDS) + "}" for age in ("adult_sounds", "baby_sounds"))
        o.append(f"    {{{row}}},  // {name.split(':', 1)[1]}\n")
    o.append("};\n")

    kinds, bright, places = _spawns_as(j)
    most = max(map(len, kinds.values()))
    o.append("// Which cat one is made as (VariantUtils.selectVariantToSpawn): one of so many variants, by their ids - of one that stands in a\n"
             "// structure where cats are black, and of any other; each under a moon that is not as bright as kBrightMoon, and under one that is.\n"
             f"struct Kinds {{\n    unsigned char count, ids[{most}];\n}};\n"
             "inline constexpr Kinds kKinds[2][2] = {\n")
    for inside in (False, True):
        o.append("    {" + ", ".join(f"{{{len(kinds[inside, moon])}, {{{', '.join(map(str, kinds[inside, moon]))}}}}}" for moon in (False, True)) + "},\n")
    o.append(f"}};\ninline constexpr double kBrightMoon = {bright!r};\n")
    o.append(j.ids("kBlackIn", places, "#cats_spawn_as_black: the structures, by their places in the registry (world::StructureBox::structure)"))

    begins, ends, chance = _gift(j)
    o.append("// EnvironmentAttributes.CAT_WAKING_UP_GIFT_CHANCE: from the one tick of the day on, round its end, to the other - and nought else.\n"
             f"inline constexpr int kGiftFrom = {begins}, kGiftUntil = {ends};\ninline constexpr float kGiftChance = {j.cfloat32(chance)};\n")
    o.append(j.ids("kNoTeleport", j.tag("block", "cat_does_not_teleport_to"), "#cat_does_not_teleport_to"))
    o.append(j.ids("kLieOn", j.tag("block", "cats_can_lie_on"), "#cats_can_lie_on"))
    o.append(j.ids("kSitOn", j.tag("block", "cats_can_sit_on"), "#cats_can_sit_on"))
    o.append(j.ids("kBeds", j.tag("block", "beds"), "#beds"))
    o.append(j.ids("kCollarDyes", j.tag("item", "cat_collar_dyes"), "#cat_collar_dyes"))
    return "".join(o)
