# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: the drowned and the zombie villager (docs/conventions/mob-ai.md, "A class's hooks"): two zombies whose classes have more to say
than a husk's. What they do of their own is server/mobs/mob_drowned.cpp and mob_zombie_villager.cpp; what every zombie does - its
young, its armour, the doors it breaks, whom it calls, its tracker's tag - server/mobs/mob_monsters.cpp and the files that names."""

ENTITY = "net.minecraft.world.entity."
ZOMBIE = ENTITY + "monster.zombie."
TO_STACK = "left out: what a stack takes of the mob (DataComponentGetter.get, for copyFrom: no path here makes a stack of a mob)"

SELECTORS = {"Drowned.okTarget": "kSelectDrownedOkTarget"}

GOALS = {
    # By day, out of the water: a place in the water within ten blocks of it.
    "Drowned$DrownedGoToWaterGoal": {"flags": "MOVE", "declares": {"canUse", "canContinueToUse", "start"}, "fields": {"speed": "speed"},
                                     "digest": {ZOMBIE + "Drowned$DrownedGoToWaterGoal": "f1a562aeb126"}},
    # A RangedAttackGoal while there is a trident in its hand, which it holds up meanwhile.
    "Drowned$DrownedTridentAttackGoal": {"flags": "MOVE LOOK", "every_tick": True, "as": "RangedAttackGoal",
                                         "declares": {"canUse", "canContinueToUse", "start", "stop", "requiresUpdateEveryTick", "tick"},
                                         "digest": {ZOMBIE + "Drowned$DrownedTridentAttackGoal": "293ab6ad48a8",
                                                    "RangedAttackGoal": "a24dab9292dd"}},
    # A ZombieAttackGoal of whom okTarget takes: by day nobody who is on land.
    "Drowned$DrownedAttackGoal": {"flags": "MOVE LOOK", "every_tick": True,
                                  "declares": {"canUse", "canContinueToUse", "start", "stop", "requiresUpdateEveryTick", "tick"},
                                  "digest": {ZOMBIE + "Drowned$DrownedAttackGoal": "727ddcd9eaf8", "ZombieAttackGoal": "067b40fc48a6",
                                             "MeleeAttackGoal": "b3851bf9a679"}},
    # By night, in the water near its top: a block on land within eight.
    "Drowned$DrownedGoToBeachGoal": {"flags": "MOVE JUMP", "every_tick": True,
                                     "declares": {"canUse", "canContinueToUse", "start", "stop", "requiresUpdateEveryTick", "tick"},
                                     "digest": {ZOMBIE + "Drowned$DrownedGoToBeachGoal": "ea9c45a1789c", "MoveToBlockGoal": "82c14b21f458"}},
    # ...and deep in it: up. (It sets no flag, so it runs beside whatever else does.)
    "Drowned$DrownedSwimUpGoal": {"flags": "", "declares": {"canUse", "canContinueToUse", "start", "stop", "tick"},
                                  "fields": {"speed": "speed"}, "digest": {ZOMBIE + "Drowned$DrownedSwimUpGoal": "e8ffeb5881b3"}},
}

# What else mob_drowned.cpp is a port of.
HELD = {
    ZOMBIE + "Drowned$DrownedMoveControl": "f348befae92b",
    ENTITY + "monster.RangedAttackMob": "73ca749f2269",
    # ...and of the tracker by which a zombie becomes a drowned, a husk a zombie, a skeleton a stray (mob_monsters.cpp)
    ENTITY + "ConversionTracker": "267f30e86f17",
}

CLASSES = {
    # A zombie that has died in the water, and lives there: it swims (kWaterSwims: docs/conventions/physics.md, "What swims"), comes up
    # and ashore by night, goes back by day, and one in sixteen throws a trident. Its rows are Zombie.registerGoals with its own
    # addBehaviourGoals: no spear, no village, no fear of water.
    "Drowned": {
        "class": ZOMBIE + "Drowned", "hooks": True,
        "nav": "amphibious", "move_control": "Drowned$DrownedMoveControl",
        "ambient": "entity.drowned.ambient", "baby": (0.49, 0.98, 0.775),
        "ambient_lines": ["if (!this.isInWater()) goto L11;", "return SoundEvents.DROWNED_AMBIENT_WATER;"],
        "goals": [
            ("goal", 4, "Zombie$ZombieAttackTurtleEggGoal", "this, 1, 3", {"speed": 1.0, "levels": 3}),
            ("goal", 8, "LookAtPlayerGoal", "Player.class, 8.0f", {"distance": 8.0}),
            ("goal", 8, "RandomLookAroundGoal", "", {}),
            # (addBehaviourGoals)
            ("goal", 1, "Drowned$DrownedGoToWaterGoal", "1", {"speed": 1.0}),
            ("goal", 2, "Drowned$DrownedTridentAttackGoal", "1, 40, 10.0f", {"speed": 1.0, "interval": 40, "radius": 10.0}),
            ("goal", 2, "Drowned$DrownedAttackGoal", "1, 0", {"speed": 1.0, "follow_unseen": False}),
            ("goal", 5, "Drowned$DrownedGoToBeachGoal", "1", {"speed": 1.0, "levels": 2}),
            ("goal", 6, "Drowned$DrownedSwimUpGoal", "1, this.level().getSeaLevel()", {"speed": 1.0}),
            ("goal", 7, "RandomStrollGoal", "1", {"speed": 1.0}),
            # (whose hits it lets be is its own class, and nothing is below that)
            ("target", 1, "HurtByTargetGoal", "Drowned.class .setAlertOthers(ZombifiedPiglin)",
             {"alert": True, "but": ["ZombifiedPiglin"], "ignores_own": True}),
            ("target", 2, "NearestAttackableTargetGoal", "Player.class, 10, 1, 0, &Drowned.lambda$addBehaviourGoals$0[this]",
             {"target": "Player", "must_see": True, "selector": "Drowned.okTarget"}),
            ("target", 3, "NearestAttackableTargetGoal", "AbstractVillager.class, 0", {"target": "AbstractVillager", "must_see": False}),
            ("target", 3, "NearestAttackableTargetGoal", "IronGolem.class, 1", {"target": "IronGolem", "must_see": True}),
            ("target", 3, "NearestAttackableTargetGoal", "Axolotl.class, 1, 0", {"target": "Axolotl", "must_see": True}),
            ("target", 5, "NearestAttackableTargetGoal", "Turtle.class, 10, 1, 0, Turtle.BABY_ON_LAND_SELECTOR",
             {"target": "Turtle", "must_see": True, "selector": "Turtle.BABY_ON_LAND_SELECTOR"}),
        ],
        "lambdas": {"lambda$addBehaviourGoals$0": "return this.okTarget(target);"},
        "declares": {
            "createAttributes": "engine", "createNavigation": "engine", "addBehaviourGoals": "ported", "finalizeSpawn": "ported",
            "checkDrownedSpawnRules": "elsewhere", "isDeepEnoughToSpawn": "elsewhere", "checkSpawnObstruction": "elsewhere",
            "canSpawnInLiquids": "elsewhere", "getDefaultDimensions": "engine", "getAmbientSound": "ported", "getHurtSound": "elsewhere",
            "getDeathSound": "elsewhere", "getStepSound": "engine", "getSwimSound": "engine", "populateDefaultEquipmentSlots": "ported",
            "canReplaceCurrentItem": "ported", "convertsInWater": "ported", "convertsToWhenFreezing": "ported",
            "getFreezingConversionSound": "ported", "okTarget": "ported", "isPushedByFluid": "engine",
            "wantsToSwim": "ported", "travelInWater": "engine", "updateSwimming": "engine",
            "isVisuallySwimming": "client",  # (LivingEntity.updateSwimAmount, and Entity.isVisuallyCrawling: a renderer's, both)
            "closeToNextPos": "ported", "performRangedAttack": "ported",
            "rangedAttackUncertainty": "ported", "setRangedAttackUncertainty": "ported",  # (whom nothing in the server's jar calls)
            "getPreferredWeaponType": "ported", "setSearchingForLand": "ported", "isSearchingForLand": "ported", "rideTick": "elsewhere",
            "wantsToPickUp": "ported",
        },
    },
    # A villager that a zombie killed. Its goals are a zombie's, and so are its armour, its doors and whom it calls; what it was - kind,
    # trade, offers, gossip, experience - it keeps, and is again once it is cured.
    "ZombieVillager": {
        "class": ZOMBIE + "ZombieVillager", "hooks": True,
        "ambient": "entity.zombie_villager.ambient", "baby": (0.49, 0.98, 0.67),
        # (DueTrades is this server's own: merchants.hpp.)
        "saves": ["Offers", "DueTrades", "Gossips", "Xp", "ConversionTime", "ConversionPlayer"],
        "declares": {
            "defineSynchedData": "ported", "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported", "finalizeSpawn": "ported",
            "initializeZombieVillagerData": "ported", "tick": "ported", "mobInteract": "ported", "convertsInWater": "ported",
            "convertsWhenFreezing": "ported",
            "removeWhenFarAway": "ported", "isConverting": "ported", "startConverting": "ported", "getDefaultDimensions": "engine",
            "handleEntityEvent": "client", "finishConversion": "ported", "getConversionProgress": "ported",
            "setVillagerConversionTime": "ported",  # (likewise: called by nothing in the server's jar)
            "getVoicePitch": "elsewhere", "getAmbientSound": "engine", "getHurtSound": "elsewhere", "getDeathSound": "elsewhere",
            "getStepSound": "engine", "setTradeOffers": "ported", "setGossips": "ported", "setVillagerData": "ported",
            "getVillagerDataFinalized": "ported", "setVillagerDataFinalized": "ported", "getVillagerData": "ported",
            "getVillagerXp": "ported", "setVillagerXp": "ported",
            "get": TO_STACK,
            "applyImplicitComponents": "ported", "applyImplicitComponent": "ported",
        },
    },
}


def emit(j) -> str:
    return j.set("kPreferredWeapons", "item", "drowned_preferred_weapons",
                 "Drowned.getPreferredWeaponType: ItemTags.DROWNED_PREFERRED_WEAPONS (server/mobs/pickup.cpp)")
