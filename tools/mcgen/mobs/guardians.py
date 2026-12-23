# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: the guardian and the elder guardian (server/mobs/mob_guardians.cpp).

How their bodies go in water is gen_physics.WATER_TRAVEL's, where they spawn gen_spawning's, what is heard of a hit gen_damage's.
"""

ENTITY = "net.minecraft.world.entity."
GUARDIAN = ENTITY + "monster.Guardian"

CLASSES = {
    "Guardian": {
        "class": GUARDIAN, "hooks": True,
        "nav": "water_bound", "move_control": "Guardian$GuardianMoveControl", "max_head_x": 180, "interval": 160,
        # (The sound of one out of the water; the other is its `ambient` hook's.)
        "ambient": "entity.guardian.ambient_land",
        "ambient_lines": ["if (!this.isInWater()) goto L13;", "goto L16;  // carrying SoundEvents.GUARDIAN_AMBIENT"],
        "reads": {
            "getWalkTargetValue": ["if (!level.getFluidState(pos).is(FluidTags.WATER)) goto L28;",
                                   "return 10.0f + level.getPathfindingCostFromLightLevels(pos);"],
            "getMaxHeadXRot": "return 180;", "getAmbientSoundInterval": "return 160;",
        },
        "registers": [
            "goal = new MoveTowardsRestrictionGoal(this, 1);",
            "this.randomStrollGoal = new RandomStrollGoal(this, 1, 80);",
            "this.goalSelector.addGoal(4, new Guardian$GuardianAttackGoal(this));",
            "this.goalSelector.addGoal(5, goal);",
            "this.goalSelector.addGoal(7, this.randomStrollGoal);",
            "this.goalSelector.addGoal(8, new LookAtPlayerGoal(this, Player.class, 8.0f));",
            "this.goalSelector.addGoal(8, new LookAtPlayerGoal(this, Guardian.class, 12.0f, 0.01f));",
            "this.goalSelector.addGoal(9, new RandomLookAroundGoal(this));",
            "this.randomStrollGoal.setFlags(EnumSet.of(Goal$Flag.MOVE, Goal$Flag.LOOK));",
            "goal.setFlags(EnumSet.of(Goal$Flag.MOVE, Goal$Flag.LOOK));",
            "this.targetSelector.addGoal(1, new NearestAttackableTargetGoal(this, LivingEntity.class, 10, 1, 0, "
            "new Guardian$GuardianAttackSelector(this)));",
        ],
        "goals": [
            ("goal", 4, "Guardian$GuardianAttackGoal", "", {}),
            ("goal", 5, "MoveTowardsRestrictionGoal", "1", {"speed": 1.0, "flags": "MOVE LOOK"}),
            ("goal", 7, "RandomStrollGoal", "1, 80", {"speed": 1.0, "interval": 80, "flags": "MOVE LOOK"}),
            ("goal", 8, "LookAtPlayerGoal", "Player.class, 8.0f", {"distance": 8.0}),
            ("goal", 8, "LookAtPlayerGoal", "Guardian.class, 12.0f, 0.01f", {"distance": 12.0, "probability": 0.01, "of": "Guardian"}),
            ("goal", 9, "RandomLookAroundGoal", "", {}),
            # (GuardianAttackSelector.test: "target instanceof Player || target instanceof Squid || target instanceof Axolotl" -
            # and further off than three blocks, which is the selector's word.)
            ("target", 1, "NearestAttackableTargetGoal", "LivingEntity.class, 10, 1, 0, new Guardian$GuardianAttackSelector(this)",
             {"target": "LivingEntity", "kinds": ["Player", "Squid", "Axolotl"], "interval": 10, "must_see": True,
              "selector": "Guardian$GuardianAttackSelector"}),
        ],
        "declares": {
            "registerGoals": "ported", "createAttributes": "engine", "createNavigation": "engine", "defineSynchedData": "ported",
            "isMoving": "ported", "setMoving": "ported", "getAttackDuration": "ported", "setActiveAttackTarget": "ported",
            "hasActiveAttackTarget": "ported", "getActiveAttackTarget": "client", "onSyncedDataUpdated": "client",
            "getAmbientSoundInterval": "engine", "getAmbientSound": "ported", "getHurtSound": "elsewhere",
            "getDeathSound": "elsewhere", "getMovementEmission": "engine", "getWalkTargetValue": "ported",
            "aiStep": "ported",             # (its tail, its spikes, its bubbles and the sound of its flop are its client's)
            "getFlopSound": "client", "getTailAnimation": "client", "getSpikesAnimation": "client",
            "getAttackAnimationScale": "client", "getClientSideAttackTime": "client",
            "checkSpawnObstruction": "elsewhere", "checkGuardianSpawnRules": "elsewhere", "hurtServer": "ported",
            "getMaxHeadXRot": "engine", "travelInWater": "elsewhere",       # (gen_physics.WATER_TRAVEL; isMoving: the `swims` hook)
        },
    },
    "ElderGuardian": {
        "class": ENTITY + "monster.ElderGuardian", "hooks": True,
        "ambient": "entity.elder_guardian.ambient_land",
        "ambient_lines": ["if (!this.isInWater()) goto L13;", "goto L16;  // carrying SoundEvents.ELDER_GUARDIAN_AMBIENT"],
        "stroll_interval": 400,
        "declares": {
            "createAttributes": "engine", "getAttackDuration": "ported", "getAmbientSound": "ported", "getHurtSound": "elsewhere",
            "getDeathSound": "elsewhere", "getFlopSound": "client", "customServerAiStep": "ported",
        },
    },
}

GOALS = {
    "Guardian$GuardianAttackGoal": {
        "flags": "MOVE LOOK", "every_tick": True,
        "declares": {"canUse", "canContinueToUse", "start", "stop", "requiresUpdateEveryTick", "tick"},
        "digest": {GUARDIAN + "$GuardianAttackGoal": "80cf009029b8"}},
}

SELECTORS = {"Guardian$GuardianAttackSelector": "kSelectGuardianPrey"}

# (The two classes whole: aiStep, hurtServer and customServerAiStep are held by nothing else.)
HELD = {
    GUARDIAN: "37d6d70ed2a7", ENTITY + "monster.ElderGuardian": "8dda5352edac",
    GUARDIAN + "$GuardianAttackSelector": "fb83ea29f635", GUARDIAN + "$GuardianMoveControl": "c0f959945945",
    "net.minecraft.world.effect.MobEffectUtil": "143a5f0a281e",
}
