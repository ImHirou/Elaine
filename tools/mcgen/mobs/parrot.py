# SPDX-License-Identifier: GPL-3.0-or-later
"""The parrot (server/mobs/mob_parrot.cpp), which rides on a shoulder: ShoulderRidingEntity, Parrot, its three goals - and what a
player keeps and does of one (server/mobs/shoulders.cpp).

emit: `kImitates` - what a parrot is heard to say for each monster it can do (Parrot.MOB_SOUND_MAP) -, what tames it and what kills it
(the item tags parrot_food and parrot_poisonous_food), and the trunks it likes to sit on (the block tag logs: Parrot$ParrotWanderGoal).
"""
from __future__ import annotations

import re

import mcgen
import pseudo
from mcgen import die

ENTITY = "net.minecraft.world.entity."
PARROT = ENTITY + "animal.parrot."
GOAL = ENTITY + "ai.goal."

CLASSES = {
    "ShoulderRidingEntity": {
        "class": PARROT + "ShoulderRidingEntity",
        "declares": {
            # (rideCooldownCounter goes up with each of its ticks from nought, as its tickCount does: Game::tick_count is asked.)
            "setEntityOnShoulder": "ported", "tick": "ported", "canSitOnShoulder": "ported",
        },
    },
    "Parrot": {
        "class": PARROT + "Parrot",
        "hooks": True,
        "nav": "flying", "nav_says": {"float": True}, "fly_control": (10, False),
        "ambient": "entity.parrot.ambient", "ambient_lines": ["return getAmbient(this.level(), this.level().getRandom());"],
        # (It is never young, and there is never one of two: its food is what tames it, and is no food of an animal's.)
        "food": "nothing", "offspring": "parrot", "offspring_lines": ["return null;"],
        "saves": ["Variant"],
        "goals": [
            ("goal", 0, "TamableAnimal$TamableAnimalPanicGoal", "1.25d", {"speed": 1.25}),
            ("goal", 0, "FloatGoal", "", {}),
            ("goal", 1, "LookAtPlayerGoal", "Player.class, 8.0f", {"distance": 8.0}),
            ("goal", 2, "SitWhenOrderedToGoal", "", {}),
            ("goal", 2, "FollowOwnerGoal", "1, 5.0f, 1", {"speed": 1.0, "start": 5.0, "stop": 1.0}),
            ("goal", 2, "Parrot$ParrotWanderGoal", "1", {"speed": 1.0}),
            ("goal", 3, "LandOnOwnersShoulderGoal", "", {}),
            ("goal", 3, "FollowMobGoal", "1, 3.0f, 7.0f", {"speed": 1.0, "stop": 3.0, "area": 7.0}),
        ],
        "declares": {
            "finalizeSpawn": "ported", "canBeABaby": "ported", "registerGoals": "ported", "createAttributes": "engine",
            "createNavigation": "engine",
            # (aiStep: what it says of the monsters about it. Its jukebox and that it dances are its client's: setRecordPlayingNearby has no
            # caller on a server. calculateFlapping: gen_physics.FLIES, FALL_KEPT.)
            "aiStep": "ported", "setRecordPlayingNearby": "client", "isPartyParrot": "client", "calculateFlapping": "elsewhere",
            "imitateNearbyMobs": "ported", "mobInteract": "ported", "isFood": "engine", "checkParrotSpawnRules": "elsewhere",
            "checkFallDamage": "elsewhere", "canMate": "ported", "getBreedOffspring": "ported", "getAmbientSound": "ported",
            "getAmbient": "ported", "getHurtSound": "elsewhere", "getDeathSound": "elsewhere",
            "playStepSound": "engine", "isFlapping": "elsewhere", "onFlap": "elsewhere", "getVoicePitch": "ported", "getPitch": "ported",
            "getSoundSource": "elsewhere", "isPushable": "elsewhere", "doPush": "elsewhere", "hurtServer": "ported", "getVariant": "ported",
            "setVariant": "ported", "get": "left out: what a stack takes of the mob (DataComponentGetter.get, for copyFrom: no path here "
                                           "makes a stack of a mob)",
            "applyImplicitComponents": "ported", "applyImplicitComponent": "ported", "defineSynchedData": "elsewhere",
            "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported", "isFlying": "ported", "omnidirectionalAirMover": "elsewhere",
            "canFlyToOwner": "ported", "getLeashOffset": "client",
        },
    },
}

GOALS = {
    # A WaterAvoidingRandomFlyingGoal that would rather be in a tree.
    "Parrot$ParrotWanderGoal": {"flags": "MOVE", "declares": {"canUse", "canContinueToUse", "start", "stop"},
                                "digest": {PARROT + "Parrot$ParrotWanderGoal": "3063ef8fd4b3", "WaterAvoidingRandomFlyingGoal": "f1a9240d9ca8",
                                           "WaterAvoidingRandomStrollGoal": "06ecfd94d729", "RandomStrollGoal": "b004d4c2b2a8"},
                                "fields": {"speed": "speed"}},
    # (isInterruptable: not while it sits on a shoulder - and then it is no entity any more.)
    "LandOnOwnersShoulderGoal": {"flags": "", "declares": {"canUse", "isInterruptable", "start", "tick"},
                                 "digest": {"LandOnOwnersShoulderGoal": "213bd29bcfd0"}},
    # (mob, speedModifier, stopDistance, areaSize)
    "FollowMobGoal": {"flags": "MOVE LOOK", "declares": {"canUse", "canContinueToUse", "start", "stop", "tick"},
                      "digest": {"FollowMobGoal": "a9709ff30202"}, "fields": {"speed": "speed", "stop": "f0", "area": "f1"}},
}

# What it is written from. (ServerPlayer's part - setEntityOnShoulder and what is about it - is read, and not held.)
HELD = {
    PARROT + "ShoulderRidingEntity": "182cb59c75ff",
    PARROT + "Parrot": "a174404fb78c",
    PARROT + "Parrot$1": "ee1387d6a5d6",
    PARROT + "Parrot$Variant": "6cbc7b72a700",
}


def emit(j) -> str:
    text = pseudo.pseudo(mcgen.javap_text(j.version, mcgen.JAVAP_CODE, [PARROT + "Parrot"]), None, fields=True)
    made = re.search(r"^    MOB_SOUND_MAP = ImmutableMap\.builder\(\)((?:\.put\(EntityTypes\.\w+, SoundEvents\.\w+\))+)\.build\(\);$", text, re.M)
    if not made:
        die("Parrot.MOB_SOUND_MAP is not made the way the parrot's emit reads it")
    puts = re.findall(r"\.put\(EntityTypes\.(\w+), SoundEvents\.(\w+)\)", made.group(1))
    sounds = {name.split(":", 1)[1].replace(".", "_").upper(): i for name, i in j.sound_ids.items()}
    said: dict[int, int] = {}
    for who, what in puts:
        # (a sound's constant is its name but for "entity.": PARROT_IMITATE_BLAZE, entity.parrot.imitate.blaze)
        if "ENTITY_" + what not in sounds or who.lower() not in j.entity_ids:
            die(f"Parrot.MOB_SOUND_MAP: {who} says {what}, which is no type's or no sound")
        said[j.entity_ids[who.lower()]] = sounds["ENTITY_" + what]
    if len(said) < 40 or len(said) != len(puts):
        die(f"Parrot.MOB_SOUND_MAP has {len(said)} entries of {len(puts)}: read it again")
    table = [said.get(i, 0xFFFF) for i in range(len(j.entity_ids))]
    rows = "".join("    " + ", ".join(str(v) for v in table[i:i + 24]) + ",\n" for i in range(0, len(table), 24))
    return (f"""// Parrot.MOB_SOUND_MAP: what a parrot says for a monster, by its entity type; kNoImitation: it cannot do that one.
inline constexpr unsigned short kNoImitation = 0xFFFF;
inline constexpr unsigned short kImitates[{len(table)}] = {{
{rows}}};
"""
            + j.ids("kImitated", sorted(said), "...the types it can do: what it says for one of them, now and then, it says with nobody about (getAmbient)")
            + j.set("kFood", "item", "parrot_food", "ItemTags.PARROT_FOOD: what tames it")
            + j.set("kPoisonousFood", "item", "parrot_poisonous_food", "ItemTags.PARROT_POISONOUS_FOOD: what kills it")
            + j.set("kLogs", "block", "logs", "BlockTags.LOGS, by block id, sorted"))
