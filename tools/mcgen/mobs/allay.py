# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: the allay (net.minecraft.world.entity.animal.allay). Its code is server/mobs/mob_allay.cpp."""
from __future__ import annotations

from gen_brains import R, b, go_to_wanted_item, run_one

ALLAY = "net.minecraft.world.entity.animal.allay."

CLASSES = {
    "Allay": {
        "class": ALLAY + "Allay",
        "hooks": True,
        # ("hasItemInSlot(EquipmentSlot.MAINHAND) ? SoundEvents.ALLAY_AMBIENT_WITH_ITEM : SoundEvents.ALLAY_AMBIENT_WITHOUT_ITEM")
        "ambient": "entity.allay.ambient_without_item",
        "ambient_lines": ["if (!this.hasItemInSlot(EquipmentSlot.MAINHAND)) goto L16;",
                          "goto L19;  // carrying SoundEvents.ALLAY_AMBIENT_WITH_ITEM"],
        "volume": 0.4, "stays": True,
        "nav": "flying", "nav_says": {"float": True, "path_length": 48.0}, "fly_control": (20, True),
        "saves": ["Inventory", "listener", "DuplicationCooldown"],
        "declares": {
            "makeBrain": "ported", "getBrain": "engine", "createAttributes": "engine", "createNavigation": "engine",
            "defineSynchedData": "ported", "travel": "engine", "hurtServer": "ported", "considersEntityAsAlly": "ported",
            "isLikedPlayer": "ported", "playStepSound": "engine", "checkFallDamage": "engine", "getAmbientSound": "ported",
            "getHurtSound": "engine", "getDeathSound": "engine", "getSoundVolume": "engine", "customServerAiStep": "ported",
            # (tick: what is on its way to its ears, and that who panics dances no more; the rest of it is its client's)
            "aiStep": "ported", "tick": "ported", "canPickUpLoot": "ported", "hasItemInHand": "ported",
            "canDispenserEquipIntoSlot": "ported", "isOnPickupCooldown": "ported", "mobInteract": "ported",
            "setJukeboxPlaying": "ported", "getInventory": "ported", "getPickupReach": "ported", "wantsToPickUp": "ported",
            "allayConsidersItemEqual": "ported", "hasNonMatchingPotion": "ported", "pickUpItem": "ported",
            "isFlapping": "engine", "updateDynamicGameEventListener": "ported", "isDancing": "ported", "setDancing": "ported",
            "shouldStopDancing": "ported", "getHoldingItemAnimationProgress": "client", "isSpinning": "client",
            "getSpinningProgress": "client", "equipmentHasChanged": "ported", "dropEquipment": "ported",
            "removeWhenFarAway": "engine", "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported",
            "shouldStayCloseToLeashHolder": "elsewhere",     # (gen_leashes.STAYS_CLOSE)
            "updateDuplicationCooldown": "ported", "setDuplicationCooldown": "ported", "duplicateAllay": "ported",
            "resetDuplicationCooldown": "ported", "canDuplicate": "ported", "removeInteractionItem": "ported",
            "getLeashOffset": "client", "handleEntityEvent": "client", "spawnHeartParticle": "client",
            "getVibrationData": "ported", "getVibrationUser": "ported",
        },
    },
}

# What else mob_allay.cpp is a port of.
HELD = {
    ALLAY + "Allay": "1e4d469bedc8",       # (its numbers and its mobInteract are typed into mob_allay.cpp)
    ALLAY + "Allay$JukeboxListener": "d7a657038759",
    ALLAY + "Allay$VibrationUser": "33569b79cba9",
    "net.minecraft.world.entity.npc.InventoryCarrier": "fbf0f521c9ea",
}

BEHAVIORS = {
    "GoAndGiveItemsToTarget": {"shape": "behavior", "duration": "args",
                               "requires": [("look_target", R), ("walk_target", R), ("item_pickup_cooldown_ticks", R)],
                               "digest": {"GoAndGiveItemsToTarget": "0a30db79d0dd", ALLAY + "AllayAi": "55acce65453d"}},
    "StayCloseToTarget": {"shape": "oneshot", "requires": [("look_target", R), ("walk_target", R)],
                          "digest": {"StayCloseToTarget": "f7e8ea7899bc"}},
}

BRAINS = {
    "Allay": {
        "class": ALLAY + "Allay",
        "memories": ["liked_player", "liked_noteblock_position", "liked_noteblock_cooldown_ticks"],
        "sensors": ["NEAREST_LIVING_ENTITIES", "NEAREST_PLAYERS", "HURT_BY", "NEAREST_ITEMS"],
        "ai": ALLAY + "AllayAi", "ai_digest": "55acce65453d",
        "activities": [
            {"method": "initCoreActivity", "activity": "core", "first": 0, "rows": [
                b("new Swim(0.8f)", "Swim", f=[0.8]),
                b("new AnimalPanic(2.5f)", "AnimalPanic", f=[2.5]),
                b("new LookAtTargetSink(45, 90)", "LookAtTargetSink", duration=(45, 90)),
                b("new MoveToTargetSink()", "MoveToTargetSink"),
                b("new CountDownCooldownTicks(MemoryModuleType.LIKED_NOTEBLOCK_COOLDOWN_TICKS)", "CountDownCooldownTicks",
                  memory="liked_noteblock_cooldown_ticks"),
                b("new CountDownCooldownTicks(MemoryModuleType.ITEM_PICKUP_COOLDOWN_TICKS)", "CountDownCooldownTicks",
                  memory="item_pickup_cooldown_ticks"),
            ]},
            {"method": "initIdleActivity", "activity": "idle", "first": 0, "rows": [
                # (Its predicate: "return true;".)
                go_to_wanted_item("GoToWantedItem.create(&AllayAi.lambda$initIdleActivity$0, 1.75f, 1, 32)", 1.75, True, 32),
                # (getItemDepositPosition, throwItem, hasItemToThrow: AllayAi's own. n: the ticks it picks nothing up for behind a throw.)
                b("new GoAndGiveItemsToTarget(&AllayAi.getItemDepositPosition, 2.25f, 20, &AllayAi.throwItem, "
                  "MemoryModuleType.ITEM_PICKUP_COOLDOWN_TICKS, 60, &AllayAi.hasItemToThrow)", "GoAndGiveItemsToTarget",
                  f=[2.25], n=[60], duration=(20, 20)),
                # (n: how near is near enough, and from how far it goes there.)
                b("StayCloseToTarget.create(&AllayAi.getItemDepositPosition, Predicate.not(&AllayAi.hasWantedItem), 4, 16, 2.25f)",
                  "StayCloseToTarget", f=[2.25], n=[4, 16]),
                b("SetEntityLookTargetSometimes.create(6.0f, UniformInt.of(30, 60))", "SetEntityLookTargetSometimes", f=[6.0], n=[30, 60]),
                run_one([(b("RandomStroll.fly(1)", "RandomStroll.fly", f=[1.0]), 2),
                         (b("SetWalkTargetFromLookTarget.create(1, 3)", "SetWalkTargetFromLookTarget", f=[1.0], n=[3]), 2),
                         (b("new DoNothing(30, 60)", "DoNothing", duration=(30, 60)), 1)]),
            ]},
        ],
        "update": ["idle"],
    },
}


def emit(j) -> str:
    return j.ids("kDuplicatesAllays", j.tag("item", "duplicates_allays"), "ItemTags.DUPLICATES_ALLAYS: what makes two of one that dances")
