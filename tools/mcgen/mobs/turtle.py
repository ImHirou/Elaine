# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: the turtle (server/mobs/mob_turtle.cpp, server/mobs/own/turtle.hpp)."""
from gen_mobs import ENTITY

TURTLE = ENTITY + "animal.turtle.Turtle$"

GOALS = {
    # (Each of the first five is a vanilla goal with a method or two of its own; the last two hold no flag, and run beside anything.)
    "Turtle$TurtlePanicGoal": {"as": "PanicGoal", "flags": "MOVE", "declares": {"canUse", "start", "stop", "canContinueToUse"},
                               "digest": {TURTLE + "TurtlePanicGoal": "e9a7c291837d", "PanicGoal": "8038361f7b17"}},
    "Turtle$TurtleBreedGoal": {"as": "BreedGoal", "flags": "MOVE LOOK", "declares": {"canUse", "canContinueToUse", "stop", "tick"},
                               "digest": {TURTLE + "TurtleBreedGoal": "c2f4c6a055eb", "BreedGoal": "ca527ce24d5d"}},
    "Turtle$TurtleLayEggGoal": {"flags": "MOVE JUMP", "every_tick": True,
                                "declares": {"canUse", "canContinueToUse", "start", "requiresUpdateEveryTick", "tick"},
                                "digest": {TURTLE + "TurtleLayEggGoal": "133947295b40", "MoveToBlockGoal": "82c14b21f458"}},
    "Turtle$TurtleGoToWaterGoal": {"flags": "MOVE JUMP", "every_tick": True,
                                   "declares": {"canUse", "canContinueToUse", "start", "requiresUpdateEveryTick", "tick"},
                                   "digest": {TURTLE + "TurtleGoToWaterGoal": "ef269263ad25", "MoveToBlockGoal": "82c14b21f458"}},
    "Turtle$TurtleRandomStrollGoal": {"as": "RandomStrollGoal", "flags": "MOVE", "declares": {"canUse", "canContinueToUse", "start", "stop"},
                                      "digest": {TURTLE + "TurtleRandomStrollGoal": "dbf525390082", "RandomStrollGoal": "b004d4c2b2a8"}},
    "Turtle$TurtleGoHomeGoal": {"flags": "", "declares": {"canUse", "canContinueToUse", "start", "stop", "tick"},
                                "digest": {TURTLE + "TurtleGoHomeGoal": "4eb3d8859f55"}, "fields": {"speed": "speed"}},
    "Turtle$TurtleTravelGoal": {"flags": "", "declares": {"canUse", "canContinueToUse", "start", "stop", "tick"},
                                "digest": {TURTLE + "TurtleTravelGoal": "d7d6cddf74f6"}, "fields": {"speed": "speed"}},
}

HELD = {TURTLE + "TurtleMoveControl": "a4459a60ab23"}

CLASSES = {
    "Turtle": {
        "class": ENTITY + "animal.turtle.Turtle", "hooks": True,
        "nav": "turtle", "move_control": "Turtle$TurtleMoveControl",
        "food": "#turtle_food", "offspring": "turtle", "baby": ("scaled", 0.3), "interval": 200,
        # (in water, in the air, and of a young one: none - its hook `ambient`)
        "ambient": "entity.turtle.ambient_land",
        "ambient_lines": ["if (this.isInWater()) goto L25;", "if (!this.onGround()) goto L25;", "if (this.isBaby()) goto L25;",
                          "return SoundEvents.TURTLE_AMBIENT_LAND;"],
        "reads": {"getWalkTargetValue": ["if (this.goingHome) goto L27;", "if (!level.getFluidState(pos).is(FluidTags.WATER)) goto L27;",
                                         "return 10.0f;"]},
        # (`Pos`, for where its home is of a tag that says nothing of that: "orElse(this.blockPosition())")
        "saves": ["Pos", "home_pos", "has_egg"],
        "goals": [
            ("goal", 0, "Turtle$TurtlePanicGoal", "1.2d", {"speed": 1.2}),
            ("goal", 1, "Turtle$TurtleBreedGoal", "1", {"speed": 1.0}),
            # ("super(turtle, speedModifier, 16)": its ranges are mob_turtle.cpp's, and it looks a level up and down)
            ("goal", 1, "Turtle$TurtleLayEggGoal", "1", {"speed": 1.0, "levels": 1}),
            ("goal", 2, "TemptGoal", "1.1d, &Turtle.lambda$registerGoals$0, 0", {"speed": 1.1, "items": "#turtle_food"}),
            # ("super(turtle, turtle.isBaby() ? 2.0 : speedModifier, 24)", in the constructor of its mob, whose age is nought: 1.0 of any)
            ("goal", 3, "Turtle$TurtleGoToWaterGoal", "1", {"speed": 1.0, "levels": 1}),
            ("goal", 4, "Turtle$TurtleGoHomeGoal", "1", {"speed": 1.0}),
            ("goal", 7, "Turtle$TurtleTravelGoal", "1", {"speed": 1.0}),
            ("goal", 8, "LookAtPlayerGoal", "Player.class, 8.0f", {"distance": 8.0}),
            ("goal", 9, "Turtle$TurtleRandomStrollGoal", "1, 100", {"speed": 1.0, "interval": 100}),
        ],
        "lambdas": {"lambda$registerGoals$0": "return i.is(ItemTags.TURTLE_FOOD);"},
        "declares": {
            "setHomePos": "ported", "getHomePos": "ported", "hasEgg": "ported", "setHasEgg": "ported", "isLayingEgg": "ported",
            "setLayingEgg": "ported", "defineSynchedData": "ported", "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported",
            "finalizeSpawn": "ported", "checkTurtleSpawnRules": "elsewhere", "registerGoals": "ported", "createAttributes": "engine",
            "isPushedByFluid": "elsewhere", "getAmbientSoundInterval": "engine", "getAmbientSound": "ported", "playSwimSound": "engine",
            "getSwimSound": "engine", "getHurtSound": "ported", "getDeathSound": "ported", "playStepSound": "engine", "canFallInLove": "ported",
            "nextStep": "engine", "getAgeScale": "engine", "createNavigation": "engine", "getBreedOffspring": "engine", "isFood": "engine",
            "getWalkTargetValue": "ported", "aiStep": "ported", "ageBoundaryReached": "ported",
            "travelInWater": "ported",          # (gen_physics.WATER_TRAVEL, and what it asks: its hook `swims`)
            "canBeLeashed": "elsewhere", "thunderHit": "elsewhere", "getDefaultDimensions": "engine",
        },
    },
}
