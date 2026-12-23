# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: the nautilus and the zombie nautilus (server/mobs/mob_nautilus.cpp; docs/conventions/riding.md, "A nautilus").

Both think with a Brain: they swim about, come to who holds a fish, and charge at whoever hurt them - and now and then at a
pufferfish. What is a class's own is in AbstractNautilus, and that is ridden: a saddle, an armour, a dash, a breath for its rider.
"""
from gen_brains import A, P, b, gate

NAUTILUS = "net.minecraft.world.entity.animal.nautilus."
MENU = "net.minecraft.world.inventory."

# Of their classes the hooks are written from the whole: a class that reads otherwise stops `generate`.
HELD = {
    NAUTILUS + "AbstractNautilus": "234fc0a32c07",
    NAUTILUS + "Nautilus": "2dcc507c7fac",
    NAUTILUS + "ZombieNautilus": "ca015b2e5503",
    # its screen, which is a horse's (server/items/inventory.cpp, Menu::Kind::kMount): two slots, and no chest
    MENU + "AbstractMountInventoryMenu": "ea9c6558ea4e",
    MENU + "NautilusInventoryMenu": "94f4b62f0873",
    MENU + "NautilusInventoryMenu$1": "9a071206f3f7",
    MENU + "NautilusInventoryMenu$2": "0e5e3688f10c",
}

CLASSES = {
    "AbstractNautilus": {
        "class": NAUTILUS + "AbstractNautilus", "hooks": True,
        # (What one eats that is wild and grown is what tames it, #nautilus_taming_items: its hand asks before Animal's does.)
        "food": "#nautilus_food", "food_lines": ["if (this.isTame()) goto L14;", "if (!this.isBaby()) goto L24;"],
        "stays": False, "walk_value": "none", "nav": "water_bound",
        "smooth_swim": (85, 10, 0.011, 0.0, True), "smooth_look": 10,
        "declares": {
            "isFood": "ported", "usePlayerItem": "ported", "createAttributes": "engine",
            "isPushedByFluid": "elsewhere", "travelInWater": "elsewhere",       # (gen_physics: Kind::pushed_by_fluid, water_travel)
            "createNavigation": "engine", "getWalkTargetValue": "engine",
            "checkNautilusSpawnRules": "elsewhere", "checkSpawnObstruction": "elsewhere",      # (gen_spawning)
            "canUseSlot": "ported", "canDispenserEquipIntoSlot": "ported", "getEquipSound": "ported",
            "canAddPassenger": "elsewhere", "getControllingPassenger": "elsewhere",            # (gen_riding: room, driver)
            # What moves one that a player steers is that player's client.
            "getRiddenInput": "client", "getRiddenSpeed": "client", "onPlayerJump": "client", "executeRidersJump": "client",
            "getJumpCooldown": "client",
            "getRiddenRotation": "ported", "tickRidden": "ported", "doPlayerRide": "ported",
            "getNautilusRestrictionRadius": "ported", "checkRestriction": "ported", "customServerAiStep": "ported",
            "applyEffects": "ported", "spawnBubbles": "client", "tick": "ported",
            "canJump": "ported", "handleStartJump": "ported", "handleStopJump": "ported",      # (the last: nothing)
            "defineSynchedData": "ported", "isDashing": "ported", "setDashing": "ported", "onSyncedDataUpdated": "ported",
            "playStepSound": "engine", "getDashSound": "ported", "getDashReadySound": "ported",
            "interact": "ported", "mobInteract": "ported", "tryToTame": "ported",
            "removeWhenFarAway": "engine", "requiresCustomPersistence": "ported",
            "hurtServer": "ported", "canBeAffected": "elsewhere",                              # (gen_effects)
            "finalizeSpawn": "ported", "openCustomInventoryScreen": "ported",
            # (It has no chest: "getInventoryColumns() { return 0; }", so an inventory of no places, and of `/item` no slot there.)
            "getInventorySize": "ported", "createInventory": "ported", "hasInventoryChanged": "ported", "getInventoryColumns": "ported",
            "getSlot": "ported",
            "isMobControlled": "ported", "isAggravated": "ported",
        },
    },
    "Nautilus": {
        "class": NAUTILUS + "Nautilus", "hooks": True,
        "offspring": "nautilus", "baby": ("scaled", 0.5),
        "reads": {"getAmbientSound": ["if (!this.isBaby()) goto L24;", "if (!this.isUnderWater()) goto L20;",
                                      "goto L23;  // carrying SoundEvents.BABY_NAUTILUS_AMBIENT"]},
        "declares": {
            "makeBrain": "ported", "getBrain": "engine", "customServerAiStep": "ported", "getBreedOffspring": "ported",
            "getDefaultDimensions": "engine", "getAmbientSound": "ported", "getHurtSound": "ported", "getDeathSound": "ported",
            "getDashSound": "ported", "getDashReadySound": "ported", "playEatingSound": "ported",
            "getSwimSound": "engine",                                                           # (gen_steps)
            "getMaxAirSupply": "elsewhere", "handleAirSupply": "elsewhere", "baseTick": "elsewhere",    # (gen_damage.GILLS)
            "canBeLeashed": "ported",
        },
    },
    "ZombieNautilus": {
        "class": NAUTILUS + "ZombieNautilus", "hooks": True,
        "offspring": "nothing",
        "reads": {"getAmbientSound": ["if (!this.isUnderWater()) goto L13;",
                                      "goto L16;  // carrying SoundEvents.ZOMBIE_NAUTILUS_AMBIENT"]},
        "declares": {
            "createAttributes": "engine", "getBreedOffspring": "engine", "canBeABaby": "engine",
            "sunProtectionSlot": "elsewhere",                                                   # (Game::burn_undead)
            "makeBrain": "ported", "getBrain": "engine", "customServerAiStep": "ported",
            "getAmbientSound": "ported", "getHurtSound": "ported", "getDeathSound": "ported",
            "getDashSound": "ported", "getDashReadySound": "ported", "playEatingSound": "ported", "getSwimSound": "engine",
            # its variant (entity/variants.hpp), shown and kept
            "defineSynchedData": "elsewhere", "readAdditionalSaveData": "elsewhere", "addAdditionalSaveData": "elsewhere",
            "setVariant": "elsewhere", "getVariant": "elsewhere",
            "get": "elsewhere",         # (who asks one for its variant is a predicate: no loot table does, and there are no advancements)
            "applyImplicitComponents": "ported", "applyImplicitComponent": "ported",            # (Game::take_stack_components)
            "finalizeSpawn": "ported", "canBeLeashed": "ported",
        },
    },
}

SENSORS = {
    # (new TemptingSensor(NautilusAi.getTemptations()): #nautilus_food, wild ones too - which its type's table has as its food.)
    "NAUTILUS_TEMPTATIONS": {"class": "TemptingSensor", "rate": 20, "digest": "9d2c4f0042f9", "requires": ["tempting_player"]},
}
FINDERS = {"NautilusAi.findNearestValidAttackTarget": "kFinderNautilus"}
BEHAVIORS = {
    # `f`: speed, knockbackForce; `n`: timeBetweenAttacks, maxChargeDistance, maxTargetDetectionDistance. (Its sound: the type's.)
    # ("super(ImmutableMap.of(...))": Behavior's own sixty ticks.)
    "ChargeAttack": {"shape": "behavior", "requires": [("charge_cooldown_ticks", A), ("attack_target", P)], "duration": (60, 60),
                     "digest": {"ChargeAttack": "2e525aef6b1d"}},
}


def _sinks() -> list:
    """What the core of both ends in: it looks, it goes, and three cooldowns run."""
    return [b("new LookAtTargetSink(45, 90)", "LookAtTargetSink", duration=(45, 90)), b("new MoveToTargetSink()", "MoveToTargetSink")] + [
        b(f"new CountDownCooldownTicks(MemoryModuleType.{memory.upper()})", "CountDownCooldownTicks", memory=memory)
        for memory in ("temptation_cooldown_ticks", "charge_cooldown_ticks", "attack_target_cooldown")]


def _swims_about() -> dict:
    return gate([(b("RandomStroll.swim(1)", "RandomStroll.swim", f=[1.0]), 2),
                 (b("SetWalkTargetFromLookTarget.create(1, 3)", "SetWalkTargetFromLookTarget", f=[1.0], n=[3]), 3)],
                requires=[("walk_target", A)])


def _brain(name: str, digest: str, activities: list, **more) -> dict:
    return {"class": NAUTILUS + name, "memories": ["angry_at", "attack_target_cooldown"],
            "sensors": ["NEAREST_LIVING_ENTITIES", "NEAREST_ADULT", "NEAREST_PLAYERS", "HURT_BY", "NAUTILUS_TEMPTATIONS"],
            "ai": NAUTILUS + name + "Ai", "ai_digest": digest, "activities": activities, "update": ["fight", "idle"], **more}


def _fights(charge: dict) -> dict:
    return {"method": "initFightActivity", "activity": "fight", "pairs": True, "set": "ImmutableSet",
            "requires": [("attack_target", P), ("tempting_player", A), ("breed_target", A), ("charge_cooldown_ticks", A)],
            "rows": [(0, charge)]}


ATTACKS = b("StartAttacking.create(&NautilusAi.findNearestValidAttackTarget)", "StartAttacking",
            finder="NautilusAi.findNearestValidAttackTarget")
# (The two lambdas of each FollowTemptation: "return Float.valueOf(1.3f);" - 0.9 - and "isBaby() ? 2.5d : 3.5d".)
BRAINS = {
    "Nautilus": _brain("Nautilus", "7590d56c5fbe", [
        {"method": "initCoreActivity", "activity": "core", "first": 0,
         "rows": [b("new AnimalPanic(1.6f)", "AnimalPanic", f=[1.6])] + _sinks()},
        {"method": "initIdleActivity", "activity": "idle", "pairs": True, "rows": [
            (1, b("new AnimalMakeLove(EntityTypes.NAUTILUS, 0.4f, 2)", "AnimalMakeLove", type="nautilus", f=[0.4], n=[2])),
            (2, b("new FollowTemptation(&NautilusAi.lambda$initIdleActivity$0, &NautilusAi.lambda$initIdleActivity$1)",
                  "FollowTemptation", f=[1.3, 2.5, 3.5])),
            (3, ATTACKS),
            (4, _swims_about()),
        ]},
        _fights(b("new ChargeAttack(80, ATTACK_TARGET_CONDITIONS, 0.6f, 2, 12.0d, 11.0d, SoundEvents.NAUTILUS_DASH)", "ChargeAttack",
                  f=[0.6, 2.0], n=[80, 12, 11])),
    ], constants={"TIME_BETWEEN_NON_PLAYER_ATTACKS": "UniformInt.of(2400, 3600)",
                  "ATTACK_TARGET_CONDITIONS": "TargetingConditions.forCombat().selector(&NautilusAi.lambda$static$0)"}),
    "ZombieNautilus": _brain("ZombieNautilus", "662ac836a184", [
        {"method": "initCoreActivity", "activity": "core", "first": 0, "rows": _sinks()},
        {"method": "initIdleActivity", "activity": "idle", "pairs": True, "rows": [
            (1, b("new FollowTemptation(&ZombieNautilusAi.lambda$initIdleActivity$0, &ZombieNautilusAi.lambda$initIdleActivity$1)",
                  "FollowTemptation", f=[0.9, 2.5, 3.5])),
            (2, ATTACKS),
            (3, _swims_about()),
        ]},
        _fights(b("new ChargeAttack(80, NautilusAi.ATTACK_TARGET_CONDITIONS, 0.5f, 2, 12.0d, 11.0d, SoundEvents.ZOMBIE_NAUTILUS_DASH)",
                  "ChargeAttack", f=[0.5, 2.0], n=[80, 12, 11])),
    ]),
}


def emit(j) -> str:
    # (That a zombie nautilus is of one of two variants, by one tag of biomes: gen_structures.nautilus_draws holds the jar to it.)
    return (j.ids("kTames", j.tag("item", "nautilus_taming_items"), "#nautilus_taming_items: what a wild one takes from a hand")
            + j.ids("kBucketFood", j.tag("item", "nautilus_bucket_food"), "#nautilus_bucket_food: what leaves a bucket of water")
            + j.ids("kHostiles", j.tag("entity_type", "nautilus_hostiles"), "#nautilus_hostiles: whom one goes after unprovoked")
            + j.ids("kCoralBiomes", j.tag("biome", "spawns_coral_variant_zombie_nautilus"),
                    "#spawns_coral_variant_zombie_nautilus: where a zombie nautilus is the warm one"))
