# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: a fox (server/mobs/mob_fox.cpp; docs/conventions/mob-ai.md, "A class's hooks").

Every goal of a fox but three is a class of its own. What it hunts are three goals more, which its constructor makes and
setTargetGoals adds - by its colour, once it has one -: they are entered behind the one registerGoals adds, for either colour, and
each asks whether it is one of those that are there (FoxOwn::hunts)."""
from __future__ import annotations

from gen_mobs import ENTITY, TO_STACK
from mcgen import die

FOX = ENTITY + "animal.fox.Fox"
_TARGET = {"target.NearestAttackableTargetGoal": "038d5a069099", "target.TargetGoal": "49958e882dbb"}


def _own(name: str, digest: str, **more) -> dict:
    """An inner class of Fox's: its digest first, those of what it is a class of behind it."""
    above = more.pop("above", {})
    return {**more, "declares": set(more["declares"].split()), "digest": {f"{FOX}${name}": digest, **above}}


GOALS = {
    "Fox$FoxFloatGoal": _own("FoxFloatGoal", "6d0ee04bee01", flags="JUMP", every_tick=True,
                             declares="canUse start requiresUpdateEveryTick tick", above={"FloatGoal": "ff9ac4141e22"}),
    "Fox$FaceplantGoal": _own("FaceplantGoal", "5a5eb238504f", flags="MOVE LOOK JUMP", declares="canUse canContinueToUse start stop tick"),
    "Fox$FoxPanicGoal": _own("FoxPanicGoal", "2f6da519fd1b", flags="MOVE", declares="canUse canContinueToUse start stop",
                             above={"PanicGoal": "8038361f7b17"}, fields={"speed": "speed"}),
    "Fox$FoxBreedGoal": _own("FoxBreedGoal", "b14dcf510e52", flags="MOVE LOOK", declares="canUse canContinueToUse start stop tick",
                             above={"BreedGoal": "ca527ce24d5d"}, fields={"speed": "speed"}),
    "Fox$StalkPreyGoal": _own("StalkPreyGoal", "94ed26acc40f", flags="MOVE LOOK", declares="canUse start stop tick"),
    "Fox$FoxPounceGoal": _own("FoxPounceGoal", "d3156c214d79", flags="MOVE JUMP", kept=True,
                              declares="canUse canContinueToUse isInterruptable start stop tick", above={"JumpGoal": "9c5a6cd1c37e"}),
    "Fox$SeekShelterGoal": _own("SeekShelterGoal", "88b5ef6c7267", flags="MOVE", declares="canUse canContinueToUse start",
                                above={"FleeSunGoal": "ea5fd539df7b"}, fields={"speed": "speed"}),
    "Fox$FoxMeleeAttackGoal": _own("FoxMeleeAttackGoal", "c717c426e759", flags="MOVE LOOK", every_tick=True,
                                   declares="canUse canContinueToUse start stop requiresUpdateEveryTick tick",
                                   above={"MeleeAttackGoal": "2172e3a53d63"}),
    "Fox$SleepGoal": _own("SleepGoal", "35807c3e2cbf", flags="MOVE LOOK JUMP", declares="canUse canContinueToUse start stop",
                          above={f"{FOX}$FoxBehaviorGoal": "cd431041da7a"}),
    "Fox$FoxFollowParentGoal": _own("FoxFollowParentGoal", "4e6b53d76465", flags="", declares="canUse canContinueToUse start stop tick",
                                    above={"FollowParentGoal": "40b168c4a302"}, fields={"speed": "speed"}),
    "Fox$FoxStrollThroughVillageGoal": _own("FoxStrollThroughVillageGoal", "65aaa3441db5", flags="MOVE",
                                            declares="canUse canContinueToUse start tick",
                                            above={"StrollThroughVillageGoal": "e6b361df2b0a"}, fields={"interval": "n"}),
    "Fox$FoxEatBerriesGoal": _own("FoxEatBerriesGoal", "ba120e8e945d", flags="MOVE JUMP", every_tick=True,
                                  declares="canUse canContinueToUse start requiresUpdateEveryTick tick",
                                  above={"MoveToBlockGoal": "82c14b21f458"}),
    "Fox$FoxSearchForItemsGoal": _own("FoxSearchForItemsGoal", "fde94f1d75e6", flags="MOVE", declares="canUse start tick"),
    "Fox$FoxLookAtPlayerGoal": {**_own("FoxLookAtPlayerGoal", "6a426526fab7", flags="LOOK",
                                       declares="canUse canContinueToUse start stop tick", above={"LookAtPlayerGoal": "39baeb9c2d5c"}),
                                "as": "LookAtPlayerGoal"},
    "Fox$PerchAndSearchGoal": _own("PerchAndSearchGoal", "219f6f268e2c", flags="MOVE LOOK", declares="canUse canContinueToUse start stop tick",
                                   above={f"{FOX}$FoxBehaviorGoal": "cd431041da7a"}),
    "Fox$DefendTrustedTargetGoal": _own("DefendTrustedTargetGoal", "58054a2bee33", flags="TARGET",
                                        declares="canUse canContinueToUse start stop", above=_TARGET),
    # landTargetGoal, turtleEggTargetGoal, fishTargetGoal: NearestAttackableTargetGoals, which an operator is told of as that. (`colour`: of
    # which setTargetGoals the row is - 1 a red fox's, 2 one's of the snow.)
    "NearestAttackableTargetGoal of a fox": {"id": "FoxHunts", "told": "NearestAttackableTargetGoal", "flags": "TARGET",
                                             "declares": {"canUse", "canContinueToUse", "start", "stop"}, "digest": dict(_TARGET),
                                             "fields": {"colour": "f0"}},
}

# registerGoals' lambdas 2, 3 and 4: from whom a fox runs, unless it defends somebody.
SELECTORS = {"no friend of a fox": "kSelectFoxShuns", "wild, to a fox": "kSelectFoxShunsWild", "while a fox defends nobody": "kSelectFoxAtPeace"}

_LAND = {"target": "Animal", "only": ["chicken", "rabbit"], "interval": 10, "must_see": False}
_TURTLES = {"target": "Turtle", "interval": 10, "must_see": False, "selector": "Turtle.BABY_ON_LAND_SELECTOR"}
# (AbstractFish.class, "target instanceof AbstractSchoolingFish": a class of the other)
_FISH = {"target": "AbstractSchoolingFish", "interval": 20, "must_see": False}
_HUNTS, _RED, _SNOW = "NearestAttackableTargetGoal of a fox", {"colour": 1}, {"colour": 2}
_SPEED = 1.2000000476837158

CLASSES = {
    "Fox": {
        "class": FOX, "hooks": True,
        "ambient": "entity.fox.ambient",
        "ambient_lines": ["if (!this.isSleeping()) goto L11;", "return SoundEvents.FOX_SLEEP;"],
        "food": "#fox_food", "offspring": "fox", "baby": ("scale", 0.6, 0.34375),
        # (Its control is held while it lies, sits or is stuck in the snow - and what it wants is for later: whether it rests is asked
        # of its path. ClassCode<Fox>::move_control)
        "move_control": "Fox$FoxMoveControl",
        "saves": ["Trusted", "Sleeping", "Type", "Sitting", "Crouching", "CanPickUpLoot"],
        "goals": [
            ("goal", 0, "Fox$FoxFloatGoal", "", {}),
            ("goal", 0, "ClimbOnTopOfPowderSnowGoal", "this.level()", {}),
            ("goal", 1, "Fox$FaceplantGoal", "", {}),
            ("goal", 2, "Fox$FoxPanicGoal", "2.2d", {"speed": 2.2}),
            ("goal", 3, "Fox$FoxBreedGoal", "1", {"speed": 1.0}),
            ("goal", 4, "AvoidEntityGoal", "Player.class, 16.0f, 1.6d, 1.4d, &Fox.lambda$registerGoals$2[this]",
             {"avoid": "Player", "distance": 16.0, "walk": 1.6, "sprint": 1.4, "selector": "no friend of a fox"}),
            ("goal", 4, "AvoidEntityGoal", "Wolf.class, 8.0f, 1.6d, 1.4d, &Fox.lambda$registerGoals$3[this]",
             {"avoid": "Wolf", "distance": 8.0, "walk": 1.6, "sprint": 1.4, "selector": "wild, to a fox"}),
            ("goal", 4, "AvoidEntityGoal", "PolarBear.class, 8.0f, 1.6d, 1.4d, &Fox.lambda$registerGoals$4[this]",
             {"avoid": "PolarBear", "distance": 8.0, "walk": 1.6, "sprint": 1.4, "selector": "while a fox defends nobody"}),
            ("goal", 5, "Fox$StalkPreyGoal", "", {}),
            ("goal", 6, "Fox$FoxPounceGoal", "", {}),
            ("goal", 6, "Fox$SeekShelterGoal", "1.25d", {"speed": 1.25}),
            ("goal", 7, "Fox$FoxMeleeAttackGoal", "1.2000000476837158d, 1", {"speed": _SPEED, "follow_unseen": True}),
            ("goal", 7, "Fox$SleepGoal", "", {}),
            ("goal", 8, "Fox$FoxFollowParentGoal", "1.25d", {"speed": 1.25}),
            # ("super(v1, interval)": the 32 is nobody's)
            ("goal", 9, "Fox$FoxStrollThroughVillageGoal", "32, 200", {"interval": 200}),
            ("goal", 10, "Fox$FoxEatBerriesGoal", "1.2000000476837158d, 12, 1", {"speed": _SPEED, "levels": 1}),
            ("goal", 10, "LeapAtTargetGoal", "0.4f", {"yd": 0.4}),
            ("goal", 11, "WaterAvoidingRandomStrollGoal", "1", {"speed": 1.0}),
            ("goal", 11, "Fox$FoxSearchForItemsGoal", "", {}),
            ("goal", 12, "Fox$FoxLookAtPlayerGoal", "this, Player.class, 24.0f", {"distance": 24.0}),
            ("goal", 13, "Fox$PerchAndSearchGoal", "", {}),
            ("target", 3, "Fox$DefendTrustedTargetGoal", "LivingEntity.class, 0, 0, &Fox.lambda$registerGoals$5[this]",
             {"target": "LivingEntity", "interval": 10, "must_see": False}),
            # setTargetGoals, of a red one: the land and the turtles before the fish...
            ("target", 4, _HUNTS, "Animal.class, 10, 0, 0, &Fox.lambda$registerGoals$0", {**_LAND, **_RED}),
            ("target", 4, _HUNTS, "Turtle.class, 10, 0, 0, Turtle.BABY_ON_LAND_SELECTOR", {**_TURTLES, **_RED}),
            ("target", 6, _HUNTS, "AbstractFish.class, 20, 0, 0, &Fox.lambda$registerGoals$1", {**_FISH, **_RED}),
            # ...and of one of the snow: the fish first
            ("target", 4, _HUNTS, "AbstractFish.class, 20, 0, 0, &Fox.lambda$registerGoals$1", {**_FISH, **_SNOW}),
            ("target", 6, _HUNTS, "Animal.class, 10, 0, 0, &Fox.lambda$registerGoals$0", {**_LAND, **_SNOW}),
            ("target", 6, _HUNTS, "Turtle.class, 10, 0, 0, Turtle.BABY_ON_LAND_SELECTOR", {**_TURTLES, **_SNOW}),
        ],
        "registers": [
            "this.landTargetGoal = new NearestAttackableTargetGoal(this, Animal.class, 10, 0, 0, &Fox.lambda$registerGoals$0);",
            "this.turtleEggTargetGoal = new NearestAttackableTargetGoal(this, Turtle.class, 10, 0, 0, Turtle.BABY_ON_LAND_SELECTOR);",
            "this.fishTargetGoal = new NearestAttackableTargetGoal(this, AbstractFish.class, 20, 0, 0, &Fox.lambda$registerGoals$1);",
            "this.goalSelector.addGoal(0, new Fox$FoxFloatGoal(this));",
            "this.goalSelector.addGoal(0, new ClimbOnTopOfPowderSnowGoal(this, this.level()));",
            "this.goalSelector.addGoal(1, new Fox$FaceplantGoal(this));",
            "this.goalSelector.addGoal(2, new Fox$FoxPanicGoal(this, 2.2d));",
            "this.goalSelector.addGoal(3, new Fox$FoxBreedGoal(this, 1));",
            "this.goalSelector.addGoal(4, new AvoidEntityGoal(this, Player.class, 16.0f, 1.6d, 1.4d, &Fox.lambda$registerGoals$2[this]));",
            "this.goalSelector.addGoal(4, new AvoidEntityGoal(this, Wolf.class, 8.0f, 1.6d, 1.4d, &Fox.lambda$registerGoals$3[this]));",
            "this.goalSelector.addGoal(4, new AvoidEntityGoal(this, PolarBear.class, 8.0f, 1.6d, 1.4d, &Fox.lambda$registerGoals$4[this]));",
            "this.goalSelector.addGoal(5, new Fox$StalkPreyGoal(this));",
            "this.goalSelector.addGoal(6, new Fox$FoxPounceGoal(this));",
            "this.goalSelector.addGoal(6, new Fox$SeekShelterGoal(this, 1.25d));",
            "this.goalSelector.addGoal(7, new Fox$FoxMeleeAttackGoal(this, 1.2000000476837158d, 1));",
            "this.goalSelector.addGoal(7, new Fox$SleepGoal(this));",
            "this.goalSelector.addGoal(8, new Fox$FoxFollowParentGoal(this, 1.25d));",
            "this.goalSelector.addGoal(9, new Fox$FoxStrollThroughVillageGoal(this, 32, 200));",
            "this.goalSelector.addGoal(10, new Fox$FoxEatBerriesGoal(this, 1.2000000476837158d, 12, 1));",
            "this.goalSelector.addGoal(10, new LeapAtTargetGoal(this, 0.4f));",
            "this.goalSelector.addGoal(11, new WaterAvoidingRandomStrollGoal(this, 1));",
            "this.goalSelector.addGoal(11, new Fox$FoxSearchForItemsGoal(this));",
            "this.goalSelector.addGoal(12, new Fox$FoxLookAtPlayerGoal(this, this, Player.class, 24.0f));",
            "this.goalSelector.addGoal(13, new Fox$PerchAndSearchGoal(this));",
            "this.targetSelector.addGoal(3, new Fox$DefendTrustedTargetGoal(this, LivingEntity.class, 0, 0, &Fox.lambda$registerGoals$5[this]));",
        ],
        "declares": {
            "defineSynchedData": "ported", "registerGoals": "ported", "aiStep": "ported", "isImmobile": "engine", "canEat": "ported",
            "isConsumableFood": "ported", "populateDefaultEquipmentSlots": "ported", "handleEntityEvent": "client",
            "createAttributes": "engine", "getBreedOffspring": "ported", "checkFoxSpawnRules": "elsewhere", "finalizeSpawn": "ported",
            "setTargetGoals": "ported", "playEatingSound": "ported", "getDefaultDimensions": "engine", "getVariant": "ported",
            "setVariant": "ported", "get": TO_STACK, "applyImplicitComponents": "ported", "applyImplicitComponent": "ported",
            "getTrustedEntities": "ported", "addTrustedEntity": "ported", "addAdditionalSaveData": "ported",
            "readAdditionalSaveData": "ported", "clearTrusted": "ported", "isSitting": "ported", "setSitting": "ported",
            "isFaceplanted": "ported", "setFaceplanted": "ported", "isDefending": "ported", "setDefending": "ported",
            "isSleeping": "ported", "setSleeping": "ported", "setFlag": "ported", "getFlag": "ported",
            "canDispenserEquipIntoSlot": "ported", "canHoldItem": "ported", "spitOutItem": "ported", "dropItemStack": "ported",
            "pickUpItem": "ported", "tick": "ported", "isFood": "engine", "onOffspringSpawnedFromEgg": "ported",
            "isPouncing": "ported", "setIsPouncing": "ported", "isFullyCrouched": "ported", "setIsCrouching": "ported",
            "isCrouching": "ported", "setIsInterested": "ported", "isInterested": "ported", "getHeadRollAngle": "client",
            "getCrouchAmount": "client", "setTarget": "ported", "wakeUp": "ported", "clearStates": "ported", "canMove": "ported",
            "playAmbientSound": "ported", "getAmbientSound": "ported", "getHurtSound": "elsewhere", "getDeathSound": "elsewhere",
            "trusts": "ported", "dropAllDeathLoot": "ported", "isPathClear": "ported", "getLeashOffset": "client",
        },
    },
}

# The rest of what mob_fox.cpp is a port of: the class itself (its lambdas, its constants), what is no goal of its inner classes, and
# what picks the berries of cave vines.
HELD = {FOX: "aa094b8fd464", FOX + "$FoxAlertableEntitiesSelector": "12135737b172", FOX + "$FoxGroupData": "35cc12b10865",
        FOX + "$FoxLookControl": "8a1ce9aea6e1", FOX + "$FoxMoveControl": "81a43a4417fa", FOX + "$Variant": "22d89a81587d",
        "net.minecraft.world.level.block.CaveVines": "905482595c25"}


def emit(j) -> str:
    chains = {t["name"].split(":", 1)[1]: t["class"] for t in j.game["entities"]["types"]}
    startles = sorted(j.entity_ids[n] for n, chain in chains.items() if {"Chicken", "Rabbit", "Monster"} & set(chain))
    if any("TamableAnimal" in chains[n] or n == "fox" for n in chains if j.entity_ids[n] in startles):
        die("FoxAlertableEntitiesSelector: a monster that may be tame, or is a fox - read its order again")
    return (j.ids("kSnowBiomes", j.tag("biome", "spawns_snow_foxes"), "Fox.Variant.byBiome: where a fox is white (#spawns_snow_foxes)")
            + j.ids("kStartles", startles, "FoxAlertableEntitiesSelector: a chicken, a rabbit, a monster - whatever they are at"))
