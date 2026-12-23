# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: the dolphin (server/mobs/mob_dolphin.cpp; docs/conventions/mob-ai.md, "A class's hooks").

How it goes in water, that it holds its breath and has all of it back at once, where it spawns, what is heard of it as it goes, what
it is worth and that a lead holds it are rows of their areas (gen_physics.WATER_TRAVEL, gen_damage.GILLS, gen_spawning, gen_steps,
gen_leashes); its search for a way leaps out of the water (gen_mobs: kNavBreaching)."""

DOLPHIN = "net.minecraft.world.entity.animal.dolphin."

GOALS = {
    # (`kept`: isInterruptable says no - of the way to the treasure, and of a leap.)
    "Dolphin$DolphinSwimToTreasureGoal": {"flags": "MOVE LOOK", "kept": True,
                                          "declares": {"canUse", "canContinueToUse", "isInterruptable", "start", "stop", "tick"},
                                          "digest": {DOLPHIN + "Dolphin$DolphinSwimToTreasureGoal": "3c99e569af85"}},
    "Dolphin$DolphinSwimWithPlayerGoal": {"flags": "MOVE LOOK", "declares": {"canUse", "canContinueToUse", "start", "stop", "tick"},
                                          "fields": {"speed": "speed"},
                                          "digest": {DOLPHIN + "Dolphin$DolphinSwimWithPlayerGoal": "90738a68a1a2"}},
    "DolphinJumpGoal": {"flags": "MOVE JUMP", "kept": True,
                        "declares": {"canUse", "canContinueToUse", "isInterruptable", "start", "stop", "tick"},
                        "fields": {"interval": "n"},
                        "digest": {"DolphinJumpGoal": "9270f1ba75c8", "JumpGoal": "9c5a6cd1c37e"}},
    "Dolphin$MoveToItemGoal": {"id": "DolphinMoveToItem", "flags": "MOVE", "declares": {"canUse", "start", "stop", "tick"},
                               "digest": {DOLPHIN + "Dolphin$MoveToItemGoal": "f6d203144161", DOLPHIN + "Dolphin$ItemGoal": "5766dda115a2"}},
    "Dolphin$PlayWithItemsGoal": {"id": "DolphinPlayWithItems", "flags": "", "declares": {"canUse", "stop", "tick"},
                                  "digest": {DOLPHIN + "Dolphin$PlayWithItemsGoal": "0ba8272d9a17",
                                             DOLPHIN + "Dolphin$ItemGoal": "5766dda115a2"}},
    # (of the vehicles of a class: a boat, a nautilus - `of`)
    "FollowPlayerRiddenEntityGoal": {"flags": "", "declares": {"canUse", "canContinueToUse", "isInterruptable", "start", "stop", "tick"},
                                     "fields": {"of": "types"}, "digest": {"FollowPlayerRiddenEntityGoal": "d5ae9f8da036"}},
}
# HurtByTargetGoal(this, Guardian.class): "toIgnoreDamage" - whose hit it lets be.
SELECTORS = {"not a Guardian": "kSelectNoGuardian"}

CLASSES = {
    "Dolphin": {
        "class": DOLPHIN + "Dolphin", "hooks": True,
        # ("isInWater() ? DOLPHIN_AMBIENT_WATER : DOLPHIN_AMBIENT": its hook `ambient`)
        "ambient": "entity.dolphin.ambient",
        "ambient_lines": ["if (!this.isInWater()) goto L13;", "goto L16;  // carrying SoundEvents.DOLPHIN_AMBIENT_WATER"],
        "offspring": "dolphin", "baby": ("scale", 0.65, 0.09375), "saves": ["GotFish", "Moistness"],
        "nav": "water_bound", "smooth_swim": (85, 10, 0.02, 0.1, True), "smooth_look": 10, "max_head_x": 1, "max_head_y": 1,
        "goals": [
            ("goal", 0, "BreathAirGoal", "", {}),
            ("goal", 0, "TryFindLiquidGoal", "FluidTags.DOLPHIN_TRIES_TO_FIND", {}),
            ("goal", 1, "Dolphin$DolphinSwimToTreasureGoal", "", {}),
            ("goal", 2, "Dolphin$DolphinSwimWithPlayerGoal", "4.0d", {"speed": 4.0}),
            ("goal", 4, "RandomSwimmingGoal", "1, 10", {"speed": 1.0, "interval": 10}),
            ("goal", 4, "RandomLookAroundGoal", "", {}),
            ("goal", 5, "LookAtPlayerGoal", "Player.class, 6.0f", {"distance": 6.0}),
            ("goal", 5, "DolphinJumpGoal", "10", {"interval": 10}),
            ("goal", 6, "MeleeAttackGoal", "1.2000000476837158d, 1", {"speed": 1.2000000476837158, "follow_unseen": True}),
            ("goal", 7, "Dolphin$MoveToItemGoal", "", {}),
            ("goal", 8, "Dolphin$PlayWithItemsGoal", "", {}),
            ("goal", 8, "FollowPlayerRiddenEntityGoal", "AbstractBoat.class", {"of": "AbstractBoat"}),
            ("goal", 8, "FollowPlayerRiddenEntityGoal", "AbstractNautilus.class", {"of": "AbstractNautilus"}),
            ("goal", 9, "AvoidEntityGoal", "Guardian.class, 8.0f, 1, 1", {"avoid": "Guardian", "distance": 8.0, "walk": 1.0, "sprint": 1.0}),
            ("target", 1, "HurtByTargetGoal", "Guardian.class .setAlertOthers()", {"alert": True, "selector": "not a Guardian"}),
        ],
        "declares": {
            "finalizeSpawn": "ported", "getBreedOffspring": "engine", "getAgeScale": "engine",      # (of a grown one, one: a young one's size is its own)
            "handleAirSupply": "elsewhere", "gotFish": "ported", "setGotFish": "ported", "getMoistnessLevel": "ported",
            "setMoisntessLevel": "ported", "defineSynchedData": "ported", "addAdditionalSaveData": "ported",
            "readAdditionalSaveData": "ported", "registerGoals": "ported", "createAttributes": "engine", "createNavigation": "engine",
            "playAttackSound": "ported", "canAttack": "ported", "getMaxAirSupply": "elsewhere", "increaseAirSupply": "elsewhere",
            "getMaxHeadXRot": "engine", "getMaxHeadYRot": "engine", "canDispenserEquipIntoSlot": "ported", "pickUpItem": "ported",
            "tick": "ported", "handleEntityEvent": "client", "addParticlesAroundSelf": "client", "mobInteract": "ported",
            "getHurtSound": "elsewhere", "getDeathSound": "elsewhere", "getAmbientSound": "ported", "getSwimSplashSound": "elsewhere",
            "getSwimSound": "engine", "closeToNextPos": "ported", "getDefaultDimensions": "engine", "travelInWater": "elsewhere",
            "canBeLeashed": "elsewhere",
        },
    },
}


def emit(j) -> str:
    guardians = sorted(j.entity_ids[t["name"].split(":", 1)[1]] for t in j.game["entities"]["types"] if "Guardian" in t["class"])
    # BlockTags.BLOCKS_DOLPHIN_JUMP is everything that blocks motion: a bit a block.
    in_the_way = j.tag("block", "blocks_dolphin_jump")
    words = [0] * (max(in_the_way) // 64 + 1)
    for block in in_the_way:
        words[block // 64] |= 1 << block % 64
    return (j.ids("kFishes", j.tag("item", "fishes"), "ItemTags.FISHES: what a hand feeds it")
            + j.ids("kGuardians", guardians, "Guardian.class, and what is below it")
            + "// BlockTags.BLOCKS_DOLPHIN_JUMP, by the block's number: bit block % 64 of word block / 64. (Of a block past them, no.)\n"
            + "inline constexpr unsigned long long kBlocksJump[] = {" + ", ".join(f"{w:#x}ull" for w in words) + "};\n")
