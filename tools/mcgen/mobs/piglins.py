# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: the piglin and the piglin brute (docs/conventions/mob-brains.md, "Piglins"; server/mobs/mob_piglins.cpp and
behaviors_piglins.cpp): AbstractPiglin, Piglin, PiglinBrute, PiglinAi, PiglinBruteAi, their two sensors, and the behaviours
nobody else has.

What a piglin does with a crossbow and with a spear are the behaviours of mobs/shared.py and mobs/spears.py."""
from __future__ import annotations

from gen_brains import A, BEHAVIOR, ENTITY, OWN, OWN2, P, R, b, go_to_wanted_item, of_method, run_one, sequence, trigger_one_shuffled

PIGLIN = ENTITY + "monster.piglin."

CLASSES = {
    # AbstractPiglin's constructor: "setCanPickUpLoot(true); applyOpenDoorsAbility()", and the maluses gen_mobs.MALUS has.
    "AbstractPiglin": {
        "class": PIGLIN + "AbstractPiglin", "hooks": True,
        "saves": ["CanPickUpLoot", "IsImmuneToZombification", "TimeInOverworld"],
        "declares": {
            "applyOpenDoorsAbility": "ported", "canHunt": "ported", "setImmuneToZombification": "ported", "isImmuneToZombification": "ported",
            "defineSynchedData": "ported", "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported",
            "customServerAiStep": "ported", "setTimeInOverworld": "ported", "isConverting": "ported", "finishConversion": "ported",
            "isAdult": "ported", "getArmPose": "client", "getTarget": "engine", "isHoldingMeleeWeapon": "client",
            "playAmbientSound": "ported", "playConvertedSound": "ported",
        },
    },
    "Piglin": {
        "class": PIGLIN + "Piglin", "hooks": True,
        "saves": ["IsBaby", "CannotHunt", "Inventory"],
        "ambient": "entity.piglin.ambient", "ambient_class": PIGLIN + "PiglinAi",
        "ambient_lines": ["if (!this.level().isClientSide()) goto L12;", "return null;"],
        "baby": (0.49, 0.98, 0.78),
        "declares": {
            "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported", "getInventory": "ported",
            "dropCustomDeathLoot": "ported", "addToInventory": "ported", "canAddToInventory": "ported",
            # (SlotRanges: /item, and what a predicate asks of an entity's slots, know a mob's hands and what it wears.)
            "getSlot": "left out: /item does not know what an entity carries in an inventory of its own",
            "defineSynchedData": "ported", "onSyncedDataUpdated": "engine", "createAttributes": "engine",
            "checkPiglinSpawnRules": "elsewhere", "finalizeSpawn": "ported", "populateDefaultEquipmentSlots": "ported",
            "maybeWearArmor": "ported", "makeBrain": "ported", "getBrain": "engine", "mobInteract": "ported",
            "getDefaultDimensions": "engine", "setBaby": "ported", "isBaby": "ported", "setCannotHunt": "ported", "canHunt": "ported",
            "customServerAiStep": "ported", "getBaseExperienceReward": "elsewhere", "finishConversion": "ported",
            "createSpawnWeapon": "ported", "getPreferredWeaponType": "ported", "isChargingCrossbow": "ported",
            "setChargingCrossbow": "ported", "onCrossbowAttackPerformed": "ported", "getArmPose": "client", "isDancing": "ported",
            "setDancing": "ported", "hurtServer": "ported", "performRangedAttack": "ported", "canUseNonMeleeWeapon": "ported",
            "holdInMainHand": "ported", "holdInOffHand": "ported", "wantsToPickUp": "ported", "canReplaceCurrentItem": "ported",
            "pickUpItem": "ported", "startRiding": "ported", "getTopPassenger": "ported", "getAmbientSound": "ported",
            "getHurtSound": "elsewhere", "getDeathSound": "elsewhere", "playStepSound": "engine", "playConvertedSound": "ported",
        },
    },
    "PiglinBrute": {
        "class": PIGLIN + "PiglinBrute", "hooks": True, "ambient": "entity.piglin_brute.ambient",
        "declares": {
            "createAttributes": "engine", "finalizeSpawn": "ported", "populateDefaultEquipmentSlots": "ported", "makeBrain": "ported",
            "getBrain": "engine", "canHunt": "ported", "wantsToPickUp": "ported", "customServerAiStep": "ported",
            "getArmPose": "client", "hurtServer": "ported", "getAmbientSound": "engine", "getHurtSound": "elsewhere",
            "getDeathSound": "elsewhere", "playStepSound": "engine", "playAngrySound": "ported", "playConvertedSound": "ported",
        },
    },
}

SENSORS = {
    "PIGLIN_SPECIFIC_SENSOR": {
        "class": "PiglinSpecificSensor", "rate": 20, "digest": "869ed8c10bc5",
        # (What it finds of the zombified is not among them: NEAREST_VISIBLE_ZOMBIFIED is there by the behaviour that asks for it.)
        "requires": ["nearest_visible_living_entities", "nearest_living_entities", "nearest_visible_nemesis",
                     "nearest_targetable_player_not_wearing_gold", "nearest_player_holding_wanted_item", "nearest_visible_huntable_hoglin",
                     "nearest_visible_baby_hoglin", "nearest_visible_adult_piglins", "nearby_adult_piglins", "visible_adult_piglin_count",
                     "visible_adult_hoglin_count", "nearest_repellent"]},
    "PIGLIN_BRUTE_SPECIFIC_SENSOR": {
        "class": "PiglinBruteSpecificSensor", "rate": 20, "digest": "d3d7021e3b56",
        "requires": ["nearest_visible_living_entities", "nearest_visible_nemesis", "nearby_adult_piglins"]},
}

BEHAVIORS = {
    # n[0]: how long it admires what it sees (admireDuration)
    "StartAdmiringItemIfSeen": {
        "shape": "oneshot", "digest": {PIGLIN + "StartAdmiringItemIfSeen": "bf57cf5bbaef"},
        "requires": [("nearest_visible_wanted_item", P), ("admiring_item", A), ("admiring_disabled", A), ("disable_walk_to_admire_item", A)]},
    "StopHoldingItemIfNoLongerAdmiring": {"shape": "oneshot", "requires": [("admiring_item", A)],
                                          "digest": {PIGLIN + "StopHoldingItemIfNoLongerAdmiring": "086b3878adba"}},
    # n[0]: maxDistanceToItem
    "StopAdmiringIfItemTooFarAway": {"shape": "oneshot", "requires": [("admiring_item", P), ("nearest_visible_wanted_item", R)],
                                     "digest": {PIGLIN + "StopAdmiringIfItemTooFarAway": "8ff40330a401"}},
    # n[0]: maxTimeToReachItem, n[1]: disableTime
    "StopAdmiringIfTiredOfTryingToReachItem": {
        "shape": "oneshot", "digest": {PIGLIN + "StopAdmiringIfTiredOfTryingToReachItem": "33d2b7a8272f"},
        "requires": [("admiring_item", P), ("nearest_visible_wanted_item", P), ("time_trying_to_reach_admire_item", R),
                     ("disable_walk_to_admire_item", R)]},
    "StartHuntingHoglin": {
        "shape": "oneshot", "digest": {PIGLIN + "StartHuntingHoglin": "e87dab868c6e"},
        "requires": [("nearest_visible_huntable_hoglin", P), ("angry_at", A), ("hunted_recently", A), ("nearest_visible_adult_piglins", R)]},
    "RememberIfHoglinWasKilled": {"shape": "oneshot", "requires": [("attack_target", P), ("hunted_recently", R)],
                                  "digest": {PIGLIN + "RememberIfHoglinWasKilled": "6271fc83811d"}},
    # n[0]: celebrateDuration (its dancePredicate is PiglinAi.wantsToDance)
    "StartCelebratingIfTargetDead": {
        "shape": "oneshot", "digest": {"StartCelebratingIfTargetDead": "6a105c819753"},
        "requires": [("attack_target", P), ("angry_at", R), ("celebrate_location", A), ("dancing", R)]},
    # (copyIfTrue, sourceMemory, targetMemory, durationOfCopy): n[0], n[1] the bounds of how long - and f[0], f[1], where there are
    # any, those of a SetEntityLookTargetSometimes.Ticker, which counts only when all else would have it copied.
    "CopyMemoryWithExpiry": {"shape": "oneshot", "requires": [(OWN, P), (OWN2, A)],
                             "digest": {"CopyMemoryWithExpiry": "99df4e16a39c", "SetEntityLookTargetSometimes$Ticker": "d6b42274a638"}},
    # n[0]: tooCloseDistance, f[0]: strafeSpeed
    "BackUpIfTooClose": {
        "shape": "oneshot", "digest": {"BackUpIfTooClose": "25ba8d805398"},
        "requires": [("walk_target", A), ("look_target", R), ("attack_target", P), ("nearest_visible_living_entities", P)]},
    # f[0]: speedModifier
    "Mount": {"shape": "oneshot", "requires": [("look_target", R), ("walk_target", A), ("ride_target", P)], "digest": {"Mount": "d3f5db37d701"}},
    # n[0]: maxWalkDistToRideTarget (its dontRideIf is PiglinAi.wantsToStopRiding)
    "DismountOrSkipMounting": {"shape": "oneshot", "requires": [("ride_target", R)], "digest": {"DismountOrSkipMounting": "3a19ead83630"}},
}

PREDICATES = {
    "canHunt": "kPrePiglinHunts", "isNearZombified": "kPrePiglinNearZombified", "hasCrossbow": "kPrePiglinHasCrossbow",
    "isDancing": "kPrePiglinDances", "not isDancing": "kPrePiglinDoesNotDance",
    "isNotHoldingLovedItemInOffHand": "kPrePiglinOffHandFree", "doesntSeeAnyPlayerHoldingLovedItem": "kPrePiglinSeesNoGold",
    "isPassenger": "kPrePiglinRides",
}
FINDERS = {"PiglinAi.findNearestValidAttackTarget": "kFinderPiglin", "PiglinBruteAi.findNearestValidAttackTarget": "kFinderPiglinBrute"}
STOPS = {"not PiglinAi.isNearestValidAttackTarget": "kStopPiglin", "not PiglinBruteAi.isNearestValidAttackTarget": "kStopPiglinBrute"}
FORGETS = {"PiglinAi.isNearZombified": "kForgetPiglinNearZombified", "PiglinAi.wantsToStopFleeing": "kForgetPiglinStopsFleeing"}
LOOKS = {"PiglinAi.isPlayerHoldingLovedItem": "kLookPiglinLovedItem"}

HELD = {
    PIGLIN + "PiglinArmPose": "3fad88e2b532",           # what a client makes of the values it is shown (Piglin.getArmPose)
    "net.minecraft.world.entity.npc.InventoryCarrier": "fbf0f521c9ea",
    "net.minecraft.world.SimpleContainer": "0693598a18a7",
}


def look(kind: str | None, distance: float) -> dict:
    """SetEntityLookTarget.create([type,] maxDist)"""
    if kind is None:
        return b(f"SetEntityLookTarget.create({distance!r}f)", "SetEntityLookTarget", f=[distance])
    return b(f"SetEntityLookTarget.create(EntityTypes.{kind.upper()}, {distance!r}f)", "SetEntityLookTarget", type=kind, f=[distance])


def look_at_gold(distance: float) -> dict:
    return b(f"SetEntityLookTarget.create(&PiglinAi.isPlayerHoldingLovedItem, {distance!r}f)", "SetEntityLookTarget",
             looks="PiglinAi.isPlayerHoldingLovedItem", f=[distance])


def meet(kind: str) -> dict:
    return b(f"InteractWith.of(EntityTypes.{kind.upper()}, 8, MemoryModuleType.INTERACTION_TARGET, 0.6f, 2)", "InteractWith",
             type=kind, memory="interaction_target", f=[0.6], n=[8, 2])


STROLL = b("RandomStroll.stroll(0.6f)", "RandomStroll", f=[0.6])
WAIT = b("new DoNothing(30, 60)", "DoNothing", duration=(30, 60))
# PiglinAi.createLookBehaviors: "ImmutableList.of(Pair.of(.., 1), ..)", which two others begin their list with.
LOOKING = [(look("player", 8.0), 1), (look("piglin", 8.0), 1), (look(None, 8.0), 1)]


def built_on_looking(last: dict) -> str:
    return f"ImmutableList.builder().addAll(createLookBehaviors()).add(Pair.of({last['text']}, Integer.valueOf(1))).build()"


PIGLIN_LOOKS = of_method("createIdleLookBehaviors", {**run_one([*LOOKING, (WAIT, 1)]), "text": f"new RunOne({built_on_looking(WAIT)})"})
PIGLIN_MOVES = of_method("createIdleMovementBehaviors", run_one([
    (STROLL, 2), (meet("piglin"), 2),
    (b("BehaviorBuilder.triggerIf(&PiglinAi.doesntSeeAnyPlayerHoldingLovedItem, SetWalkTargetFromLookTarget.create(0.6f, 3))",
       "SetWalkTargetFromLookTarget", pre="doesntSeeAnyPlayerHoldingLovedItem", f=[0.6], n=[3]), 2),
    (WAIT, 1)]))
AVOID_REPELLENT = of_method("avoidRepellent", b("SetWalkTargetAwayFrom.pos(MemoryModuleType.NEAREST_REPELLENT, 1, 8, 0)",
                                                "SetWalkTargetAwayFrom", memory="nearest_repellent", f=[1.0], n=[8, 0]))


def copies(method: str, asks: str, source: str, target: str, duration: str, ticks: tuple[int, int], **params) -> dict:
    """CopyMemoryWithExpiry.create(predicate, sourceMemory, targetMemory, duration): the predicate asks for nothing that draws or
    counts, so it may be asked first (the row's `pre`)."""
    return of_method(method, b(f"CopyMemoryWithExpiry.create({asks}, MemoryModuleType.{source.upper()}, MemoryModuleType.{target.upper()}, {duration})",
                               "CopyMemoryWithExpiry", memory=source, memory2=target, n=list(ticks), **params))


ALWAYS = b("BehaviorBuilder.triggerIf(&PiglinAi.lambda$initRideHoglinActivity$0)", "BehaviorBuilder.triggerIf")     # ("return 1;")

BRAINS = {
    "Piglin": {
        "class": PIGLIN + "Piglin",
        "memories": ["universal_anger", "ate_recently", "spear_fleeing_time", "spear_fleeing_position", "spear_charge_position", "spear_engage_time"],
        "sensors": ["NEAREST_LIVING_ENTITIES", "NEAREST_PLAYERS", "NEAREST_ITEMS", "HURT_BY", "PIGLIN_SPECIFIC_SENSOR"],
        "ai": PIGLIN + "PiglinAi", "ai_digest": "f7172f4bc272",
        "provider": "&PiglinAi.getActivities", "handed_on": {"initFightActivity": "piglin"},
        "activities": [
            {"method": "initCoreActivity", "activity": "core", "first": 0, "rows": [
                b("new LookAtTargetSink(45, 90)", "LookAtTargetSink", duration=(45, 90)),
                b("new MoveToTargetSink()", "MoveToTargetSink"),
                b("InteractWithDoor.create()", "InteractWithDoor"),
                copies("babyAvoidNemesis", "&Piglin.isBaby", "nearest_visible_nemesis", "avoid_target", "BABY_AVOID_NEMESIS_DURATION",
                       (100, 140), pre="isBaby"),
                copies("avoidZombified", "&PiglinAi.isNearZombified", "nearest_visible_zombified", "avoid_target", "AVOID_ZOMBIFIED_DURATION",
                       (100, 140), pre="isNearZombified"),
                b("StopHoldingItemIfNoLongerAdmiring.create()", "StopHoldingItemIfNoLongerAdmiring"),
                b("StartAdmiringItemIfSeen.create(119)", "StartAdmiringItemIfSeen", n=[119]),
                b("StartCelebratingIfTargetDead.create(300, &PiglinAi.wantsToDance)", "StartCelebratingIfTargetDead", n=[300]),
                b("StopBeingAngryIfTargetDead.create()", "StopBeingAngryIfTargetDead"),
            ]},
            {"method": "initIdleActivity", "activity": "idle", "first": 10, "rows": [
                look_at_gold(14.0),
                # (Its lambda, and that of the celebration below: "return piglin.isAdult();")
                b("StartAttacking.create(&PiglinAi.lambda$initIdleActivity$0, &PiglinAi.findNearestValidAttackTarget)", "StartAttacking",
                  pre="isAdult", finder="PiglinAi.findNearestValidAttackTarget"),
                b("BehaviorBuilder.triggerIf(&Piglin.canHunt, StartHuntingHoglin.create())", "StartHuntingHoglin", pre="canHunt"),
                AVOID_REPELLENT,
                # (The lambda: "e.isBaby() && ticker.tickDownAndCheck(random)" - the ticker is the row's own: f.)
                {**copies("babySometimesRideBabyHoglin", "&PiglinAi.lambda$babySometimesRideBabyHoglin$0[ticker]", "nearest_visible_baby_hoglin",
                          "ride_target", "RIDE_DURATION", (200, 600), pre="isBaby", f=[200.0, 800.0]),
                 "made_first": ["ticker = new SetEntityLookTargetSometimes$Ticker(RIDE_START_INTERVAL);"]},
                PIGLIN_LOOKS,
                PIGLIN_MOVES,
                b("SetLookAndInteract.create(EntityTypes.PLAYER, 4)", "SetLookAndInteract", type="player", n=[4]),
            ]},
            {"method": "initAdmireItemActivity", "activity": "admire_item", "first": 10, "memory": "admiring_item", "rows": [
                go_to_wanted_item("GoToWantedItem.create(&PiglinAi.isNotHoldingLovedItemInOffHand, 1, 1, 9)", 1.0, True, 9,
                                  pre="isNotHoldingLovedItemInOffHand"),
                b("StopAdmiringIfItemTooFarAway.create(9)", "StopAdmiringIfItemTooFarAway", n=[9]),
                b("StopAdmiringIfTiredOfTryingToReachItem.create(200, 200)", "StopAdmiringIfTiredOfTryingToReachItem", n=[200, 200]),
            ]},
            {"method": "initFightActivity", "activity": "fight", "first": 10, "memory": "attack_target", "rows": [
                # (The lambda: "return !isNearestValidAttackTarget(level, body, target);")
                b("StopAttackingIfTargetInvalid.create(&PiglinAi.lambda$initFightActivity$0[body])", "StopAttackingIfTargetInvalid",
                  stops="not PiglinAi.isNearestValidAttackTarget"),
                b("BehaviorBuilder.triggerIf(&PiglinAi.hasCrossbow, BackUpIfTooClose.create(5, 0.75f))", "BackUpIfTooClose", pre="hasCrossbow",
                  n=[5], f=[0.75]),
                b("SetWalkTargetFromAttackTargetIfTargetOutOfReach.create(1)", "SetWalkTargetFromAttackTargetIfTargetOutOfReach", f=[1.0]),
                b("new SpearApproach(1, 10.0f)", "SpearApproach", f=[1.0, 10.0]),
                b("new SpearAttack(1, 1, 2)", "SpearAttack", f=[1.0, 1.0, 2.0]),
                b("new SpearRetreat(1)", "SpearRetreat", f=[1.0]),
                b("MeleeAttack.create(20)", "MeleeAttack", n=[20]),
                b("new CrossbowAttack()", "CrossbowAttack"),
                b("RememberIfHoglinWasKilled.create()", "RememberIfHoglinWasKilled"),
                b("EraseMemoryIf.create(&PiglinAi.isNearZombified, MemoryModuleType.ATTACK_TARGET)", "EraseMemoryIf", memory="attack_target",
                  forgets="PiglinAi.isNearZombified"),
            ]},
            {"method": "initCelebrateActivity", "activity": "celebrate", "first": 10, "memory": "celebrate_location", "rows": [
                AVOID_REPELLENT,
                look_at_gold(14.0),
                b("StartAttacking.create(&PiglinAi.lambda$initCelebrateActivity$0, &PiglinAi.findNearestValidAttackTarget)", "StartAttacking",
                  pre="isAdult", finder="PiglinAi.findNearestValidAttackTarget"),
                # (The lambda: "!piglin.isDancing()")
                b("BehaviorBuilder.triggerIf(&PiglinAi.lambda$initCelebrateActivity$1, GoToTargetLocation.create(MemoryModuleType.CELEBRATE_LOCATION, 2, 1))",
                  "GoToTargetLocation", pre="not isDancing", memory="celebrate_location", n=[2], f=[1.0]),
                b("BehaviorBuilder.triggerIf(&Piglin.isDancing, GoToTargetLocation.create(MemoryModuleType.CELEBRATE_LOCATION, 4, 0.6f))",
                  "GoToTargetLocation", pre="isDancing", memory="celebrate_location", n=[4], f=[0.6]),
                run_one([(look("piglin", 8.0), 1),
                         (b("RandomStroll.stroll(0.6f, 2, 1)", "RandomStroll", f=[0.6], n=[2, 1]), 1),
                         (b("new DoNothing(10, 20)", "DoNothing", duration=(10, 20)), 1)]),
            ]},
            {"method": "initRetreatActivity", "activity": "avoid", "first": 10, "memory": "avoid_target", "rows": [
                b("SetWalkTargetAwayFrom.entity(MemoryModuleType.AVOID_TARGET, 1, 12, 1)", "SetWalkTargetAwayFrom", memory="avoid_target",
                  f=[1.0], n=[12, 1]),
                PIGLIN_LOOKS,
                PIGLIN_MOVES,
                b("EraseMemoryIf.create(&PiglinAi.wantsToStopFleeing, MemoryModuleType.AVOID_TARGET)", "EraseMemoryIf", memory="avoid_target",
                  forgets="PiglinAi.wantsToStopFleeing"),
            ]},
            {"method": "initRideHoglinActivity", "activity": "ride", "first": 10, "memory": "ride_target", "rows": [
                b("Mount.create(0.8f)", "Mount", f=[0.8]),
                look_at_gold(8.0),
                sequence(b("BehaviorBuilder.triggerIf(&Entity.isPassenger)", "BehaviorBuilder.triggerIf", pre="isPassenger"),
                         trigger_one_shuffled([*LOOKING, (ALWAYS, 1)], f"TriggerGate.triggerOneShuffled({built_on_looking(ALWAYS)})")),
                b("DismountOrSkipMounting.create(8, &PiglinAi.wantsToStopRiding)", "DismountOrSkipMounting", n=[8]),
            ]},
        ],
        "update": ["admire_item", "fight", "avoid", "celebrate", "ride", "idle"],
        # (BABY_AVOID_NEMESIS_DURATION, AVOID_ZOMBIFIED_DURATION, RIDE_DURATION, RIDE_START_INTERVAL: what rows above say of them;
        # the others: server/mobs/mob_piglins.cpp. TimeUtil.rangeOfSeconds: twenty ticks a second, both ends in it.)
        "constants": {"TIME_BETWEEN_HUNTS": "TimeUtil.rangeOfSeconds(30, 120)", "RIDE_START_INTERVAL": "TimeUtil.rangeOfSeconds(10, 40)",
                      "RIDE_DURATION": "TimeUtil.rangeOfSeconds(10, 30)", "RETREAT_DURATION": "TimeUtil.rangeOfSeconds(5, 20)",
                      "AVOID_ZOMBIFIED_DURATION": "TimeUtil.rangeOfSeconds(5, 7)", "BABY_AVOID_NEMESIS_DURATION": "TimeUtil.rangeOfSeconds(5, 7)",
                      "BARTERING_ITEM": "Items.GOLD_INGOT"},
    },
    "PiglinBrute": {
        "class": PIGLIN + "PiglinBrute",
        "memories": ["nearest_visible_adult_piglins"],
        "sensors": ["NEAREST_LIVING_ENTITIES", "NEAREST_PLAYERS", "NEAREST_ITEMS", "HURT_BY", "PIGLIN_BRUTE_SPECIFIC_SENSOR"],
        "ai": PIGLIN + "PiglinBruteAi", "ai_digest": "4fe4ef4d6fc4",
        "provider": "&PiglinBruteAi.getActivities", "handed_on": {"initFightActivity": "piglin"},
        "activities": [
            {"method": "initCoreActivity", "activity": "core", "first": 0, "rows": [
                b("new LookAtTargetSink(45, 90)", "LookAtTargetSink", duration=(45, 90)),
                b("new MoveToTargetSink()", "MoveToTargetSink"),
                b("InteractWithDoor.create()", "InteractWithDoor"),
                b("StopBeingAngryIfTargetDead.create()", "StopBeingAngryIfTargetDead"),
            ]},
            {"method": "initIdleActivity", "activity": "idle", "first": 10, "rows": [
                b("StartAttacking.create(&PiglinBruteAi.findNearestValidAttackTarget)", "StartAttacking",
                  finder="PiglinBruteAi.findNearestValidAttackTarget"),
                of_method("createIdleLookBehaviors", run_one([(look("player", 8.0), 1), (look("piglin", 8.0), 1), (look("piglin_brute", 8.0), 1),
                                                              (look(None, 8.0), 1), (WAIT, 1)])),
                of_method("createIdleMovementBehaviors", run_one([
                    (STROLL, 2), (meet("piglin"), 2), (meet("piglin_brute"), 2),
                    (b("StrollToPoi.create(MemoryModuleType.HOME, 0.6f, 2, 100)", "StrollToPoi", memory="home", f=[0.6], n=[2, 100]), 2),
                    (b("StrollAroundPoi.create(MemoryModuleType.HOME, 0.6f, 5)", "StrollAroundPoi", memory="home", f=[0.6], n=[5]), 2),
                    (WAIT, 1)])),
                b("SetLookAndInteract.create(EntityTypes.PLAYER, 4)", "SetLookAndInteract", type="player", n=[4]),
            ]},
            {"method": "initFightActivity", "activity": "fight", "first": 10, "memory": "attack_target", "rows": [
                b("StopAttackingIfTargetInvalid.create(&PiglinBruteAi.lambda$initFightActivity$0[body])", "StopAttackingIfTargetInvalid",
                  stops="not PiglinBruteAi.isNearestValidAttackTarget"),
                b("SetWalkTargetFromAttackTargetIfTargetOutOfReach.create(1)", "SetWalkTargetFromAttackTargetIfTargetOutOfReach", f=[1.0]),
                b("MeleeAttack.create(20)", "MeleeAttack", n=[20]),
            ]},
        ],
        "update": ["fight", "idle"],
    },
}


def emit(j) -> str:
    out = [j.ids("kLoved", j.tag("item", "piglin_loved"), "#piglin_loved: what it admires (PiglinAi.isLovedItem)"),
           j.ids("kFood", j.tag("item", "piglin_food"), "#piglin_food (PiglinAi.isFood)"),
           j.ids("kPreferredWeapons", j.tag("item", "piglin_preferred_weapons"), "#piglin_preferred_weapons (Piglin.getPreferredWeaponType)"),
           j.ids("kSafeArmor", j.tag("item", "piglin_safe_armor"), "#piglin_safe_armor: who wears a piece of it is let be (PiglinAi.isWearingSafeArmor)"),
           j.ids("kIgnoredByBabies", j.tag("item", "ignored_by_piglin_babies"), "#ignored_by_piglin_babies"),
           j.ids("kRepellentItems", j.tag("item", "piglin_repellents"), "#piglin_repellents, of items: it takes none of them up"),
           j.ids("kRepellents", j.tag("block", "piglin_repellents"), "#piglin_repellents, of blocks: it keeps away from them (PiglinSpecificSensor)"),
           j.ids("kGuarded", j.tag("block", "guarded_by_piglins"), "#guarded_by_piglins: whoever breaks one angers those about (Block.playerWillDestroy)")]
    return "\n".join(out)
