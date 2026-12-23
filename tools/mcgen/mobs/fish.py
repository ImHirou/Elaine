# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: the fish - a cod, a salmon, a tropical fish, a pufferfish (server/mobs/mob_fish.cpp; docs/conventions/physics.md, "What
swims"). What they show and save of themselves is entered with the buckets they go into (entity/bucketed.hpp,
server/items/mob_buckets.cpp), and so is how large one is."""

ENTITY = "net.minecraft.world.entity."
FISH = ENTITY + "animal.fish."
# What a stack takes of its mob, and gives it (DataComponentGetter.get, applyImplicitComponents), its accessors and its tag.
BUCKET = "elsewhere"

HELD = {
    ENTITY + "Bucketable": "7c9ff318e62d",
    FISH + "AbstractFish": "e9ad6edb6373",
    FISH + "AbstractSchoolingFish": "add950a3869a",
    FISH + "AbstractSchoolingFish$SchoolSpawnGroupData": "4df57e98621d",
    FISH + "Salmon": "5f7cd0d45ffa",
    FISH + "TropicalFish": "11078744ed5f",
    FISH + "TropicalFish$TropicalFishGroupData": "ec59f8e56dd0",
    FISH + "Pufferfish": "ca014b9be082",
}

GOALS = {
    # RandomSwimmingGoal(fish, 1, 40), of one that swims behind nobody ("fish.canRandomSwim() && super.canUse()")
    "AbstractFish$FishSwimGoal": {"flags": "MOVE", "declares": {"canUse", "canContinueToUse", "start", "stop"},
                                  "fields": {"speed": "speed", "interval": "n"},
                                  "digest": {FISH + "AbstractFish$FishSwimGoal": "e54b1df304d7", "RandomSwimmingGoal": "4b02ba0c17e8",
                                             "RandomStrollGoal": "b004d4c2b2a8"}},
    "FollowFlockLeaderGoal": {"flags": "", "declares": {"canUse", "canContinueToUse", "start", "stop", "tick"},
                              "digest": {"FollowFlockLeaderGoal": "0b89c9f38b19"}},
    "Pufferfish$PufferfishPuffGoal": {"flags": "", "declares": {"canUse", "start", "stop"},
                                      "digest": {FISH + "Pufferfish$PufferfishPuffGoal": "f76798f43009"}},
}

# AbstractFish.registerGoals, with which each class's below begins ("super.registerGoals()").
FISH_GOALS = [
    ("goal", 0, "PanicGoal", "1.25d", {"speed": 1.25}),
    ("goal", 2, "AvoidEntityGoal", "Player.class, 8.0f, 1.6d, 1.4d, EntitySelector.NO_SPECTATORS",
     {"avoid": "Player", "distance": 8.0, "walk": 1.6, "sprint": 1.4}),
    ("goal", 4, "AbstractFish$FishSwimGoal", "", {"speed": 1.0, "interval": 40}),
]
SCHOOL_GOALS = FISH_GOALS + [("goal", 5, "FollowFlockLeaderGoal", "", {})]


def _voice(name: str) -> dict:
    """The sounds of one: what it says and what it flops with - getHurtSound and getDeathSound are gen_damage's."""
    return {"getFlopSound": f"return SoundEvents.{name}_FLOP;"}


CLASSES = {
    "AbstractFish": {
        "class": FISH + "AbstractFish", "hooks": True,
        "nav": "water_bound", "move_control": "AbstractFish$FishMoveControl", "goals": FISH_GOALS,
        # (its hook answers: whoever was in a bucket, or has a name, stays)
        "reads": {"removeWhenFarAway": ["if (this.fromBucket()) goto L18;", "if (this.hasCustomName()) goto L18;", "goto L19;  // carrying 1"]},
        "declares": {
            "createAttributes": "engine", "requiresCustomPersistence": "ported", "removeWhenFarAway": "ported",
            "getMaxSpawnClusterSize": "elsewhere", "defineSynchedData": BUCKET, "fromBucket": BUCKET, "setFromBucket": BUCKET,
            "addAdditionalSaveData": BUCKET, "readAdditionalSaveData": BUCKET, "registerGoals": "ported", "createNavigation": "engine",
            "travelInWater": "elsewhere", "aiStep": "ported", "mobInteract": "ported", "saveToBucketTag": BUCKET,
            "loadFromBucketTag": BUCKET, "getPickupSound": BUCKET, "canRandomSwim": "ported", "getFlopSound": "ported",
            "getSwimSound": "engine", "playStepSound": "engine",
        },
    },
    "AbstractSchoolingFish": {
        "class": FISH + "AbstractSchoolingFish", "hooks": True, "goals": SCHOOL_GOALS,
        "declares": {
            "registerGoals": "ported", "getMaxSpawnClusterSize": "elsewhere", "getMaxSchoolSize": "ported", "canRandomSwim": "ported",
            "isFollower": "ported", "startFollowing": "ported", "stopFollowing": "ported", "addFollower": "ported",
            "removeFollower": "ported", "canBeFollowed": "ported", "tick": "ported", "hasFollowers": "ported",
            "inRangeOfLeader": "ported", "pathToLeader": "ported", "addFollowers": "ported", "finalizeSpawn": "ported",
        },
    },
    "Cod": {
        "class": FISH + "Cod", "ambient": "entity.cod.ambient", "reads": _voice("COD"),
        "declares": {
            "getBucketItemStack": BUCKET, "getAmbientSound": "engine", "getDeathSound": "elsewhere", "getHurtSound": "elsewhere",
            "getFlopSound": "ported",
        },
    },
    "Salmon": {
        "class": FISH + "Salmon", "hooks": True, "ambient": "entity.salmon.ambient",
        "reads": {**_voice("SALMON"), "getMaxSchoolSize": "return 5;"},
        "declares": {
            "getMaxSchoolSize": "ported", "getBucketItemStack": BUCKET, "getAmbientSound": "engine", "getDeathSound": "elsewhere",
            "getHurtSound": "elsewhere", "getFlopSound": "ported", "defineSynchedData": BUCKET, "onSyncedDataUpdated": BUCKET,
            "addAdditionalSaveData": BUCKET, "readAdditionalSaveData": BUCKET, "saveToBucketTag": BUCKET, "setVariant": BUCKET,
            "getVariant": BUCKET, "get": BUCKET, "applyImplicitComponents": BUCKET, "applyImplicitComponent": BUCKET,
            "finalizeSpawn": "ported", "getSalmonScale": BUCKET, "getDefaultDimensions": BUCKET,
        },
    },
    "TropicalFish": {
        "class": FISH + "TropicalFish", "hooks": True, "ambient": "entity.tropical_fish.ambient",
        "reads": _voice("TROPICAL_FISH"),
        "declares": {
            "getPredefinedName": "client", "packVariant": BUCKET, "getBaseColor": BUCKET, "getPatternColor": BUCKET,
            "getPattern": BUCKET, "defineSynchedData": BUCKET, "addAdditionalSaveData": BUCKET, "readAdditionalSaveData": BUCKET,
            "setPackedVariant": BUCKET, "isMaxGroupSizeReached": "elsewhere", "getPackedVariant": BUCKET, "setPattern": BUCKET,
            "setBaseColor": BUCKET, "setPatternColor": BUCKET, "get": BUCKET, "applyImplicitComponents": BUCKET,
            "applyImplicitComponent": BUCKET, "saveToBucketTag": BUCKET, "getBucketItemStack": BUCKET, "getAmbientSound": "engine",
            "getDeathSound": "elsewhere", "getHurtSound": "elsewhere", "getFlopSound": "ported", "finalizeSpawn": "ported",
            "checkTropicalFishSpawnRules": "elsewhere",     # (gen_spawning.RULES)
        },
    },
    "Pufferfish": {
        "class": FISH + "Pufferfish", "hooks": True,
        "goals": FISH_GOALS + [("goal", 1, "Pufferfish$PufferfishPuffGoal", "", {})],
        "reads": _voice("PUFFER_FISH"),
        "declares": {
            "defineSynchedData": BUCKET, "getPuffState": BUCKET, "setPuffState": "ported", "onSyncedDataUpdated": "ported",
            "addAdditionalSaveData": BUCKET, "readAdditionalSaveData": BUCKET, "getBucketItemStack": BUCKET, "registerGoals": "ported",
            "tick": "ported", "aiStep": "ported", "touch": "ported", "playerTouch": "ported", "getDeathSound": "elsewhere",
            "getHurtSound": "elsewhere", "getFlopSound": "ported", "getDefaultDimensions": BUCKET, "getScale": BUCKET,
        },
    },
}


def emit(j) -> str:
    return j.ids("kNotScaryForPufferfish", j.tag("entity_type", "not_scary_for_pufferfish"),
                 "#not_scary_for_pufferfish: whom a pufferfish does not blow itself up for, nor stings (Pufferfish.SCARY_MOB)")
