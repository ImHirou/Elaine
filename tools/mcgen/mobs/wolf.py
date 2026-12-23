# SPDX-License-Identifier: GPL-3.0-or-later
"""The wolf (server/mobs/mob_wolf.cpp): Wolf, its goal of keeping away from a llama, and the one that begs.

emit: `kVariantOf` - which wolf a biome has (the `spawn_conditions` of data/minecraft/wolf_variant/) -, `kVoices` - its growl, its
pant and its whine by sound variant, which no other animal has -, what the cracks of its armor are told apart by
(Crackiness.WOLF_ARMOR), and the item tag wolf_collar_dyes.
"""
from __future__ import annotations

import json
import re

from mcgen import die

ENTITY = "net.minecraft.world.entity."
WOLF = ENTITY + "animal.wolf."

CLASSES = {
    "Wolf": {
        "class": WOLF + "Wolf",
        "hooks": True,
        "sounds": "wolf_sound_variant", "sound_variants": True, "own_sounds": ["growl_sound", "pant_sound", "whine_sound"],
        "volume": 0.4, "food": "#wolf_food", "offspring": "wolf", "baby": (0.3, 0.425, 0.34375),
        "saves": ["CollarColor", "anger_end_time", "AngerTime", "angry_at"], "times": ["anger_end_time"],
        # (_methods has a body down to its first label.)
        "reads": {
            "getAmbientSound": ["if (!this.isAngry()) goto L23;", "return this.getSoundSet().growlSound().value();"],
            "getHurtSound": ["if (!this.canArmorAbsorb(source)) goto L12;", "return SoundEvents.WOLF_ARMOR_DAMAGE;"],
        },
        "goals": [
            ("goal", 1, "FloatGoal", "", {}),
            ("goal", 1, "TamableAnimal$TamableAnimalPanicGoal", "1.5d, DamageTypeTags.PANIC_ENVIRONMENTAL_CAUSES",
             {"speed": 1.5, "causes": "PANIC_ENVIRONMENTAL_CAUSES"}),
            ("goal", 2, "SitWhenOrderedToGoal", "", {}),
            ("goal", 3, "Wolf$WolfAvoidEntityGoal", "this, Llama.class, 24.0f, 1.5d, 1.5d",
             {"avoid": "Llama", "distance": 24.0, "walk": 1.5, "sprint": 1.5}),
            ("goal", 4, "LeapAtTargetGoal", "0.4f", {"yd": 0.4}),
            ("goal", 5, "MeleeAttackGoal", "1, 1", {"speed": 1.0, "follow_unseen": True}),
            ("goal", 6, "FollowOwnerGoal", "1, 10.0f, 2", {"speed": 1.0, "start": 10.0, "stop": 2.0}),
            ("goal", 7, "BreedGoal", "1", {"speed": 1.0}),
            ("goal", 8, "WaterAvoidingRandomStrollGoal", "1", {"speed": 1.0}),
            ("goal", 9, "BegGoal", "8.0f", {"distance": 8.0}),
            ("goal", 10, "LookAtPlayerGoal", "Player.class, 8.0f", {"distance": 8.0}),
            ("goal", 10, "RandomLookAroundGoal", "", {}),
            ("target", 1, "OwnerHurtByTargetGoal", "", {}),
            ("target", 2, "OwnerHurtTargetGoal", "", {}),
            ("target", 3, "HurtByTargetGoal", "new Class[0] .setAlertOthers()", {"alert": True}),
            ("target", 4, "NearestAttackableTargetGoal", "Player.class, 10, 1, 0, &NeutralMob.isAngryAt[this]",
             {"target": "Player", "interval": 10, "must_see": True, "selector": "NeutralMob.isAngryAt"}),
            # (PREY_SELECTOR asks for three types and nothing else: the lambda below)
            ("target", 5, "NonTameRandomTargetGoal", "Animal.class, 0, PREY_SELECTOR",
             {"target": "Animal", "must_see": False, "only": ["sheep", "rabbit", "fox"]}),
            ("target", 6, "NonTameRandomTargetGoal", "Turtle.class, 0, Turtle.BABY_ON_LAND_SELECTOR",
             {"target": "Turtle", "must_see": False, "selector": "Turtle.BABY_ON_LAND_SELECTOR"}),
            ("target", 7, "NearestAttackableTargetGoal", "AbstractSkeleton.class, 0", {"target": "AbstractSkeleton", "must_see": False}),
            ("target", 8, "ResetUniversalAngerTargetGoal", "1", {}),
        ],
        "lambdas": {"lambda$static$0": ["if (target.is(EntityTypes.SHEEP)) goto L30;", "if (target.is(EntityTypes.RABBIT)) goto L30;",
                                        "if (!target.is(EntityTypes.FOX)) goto L34;"]},
        "declares": {
            "registerGoals": "ported", "getTexture": "client", "getVariant": "ported", "setVariant": "ported",
            "getSoundVariant": "ported", "setSoundVariant": "ported", "getSoundSet": "engine",
            "get": "left out: what a stack takes of the mob (DataComponentGetter.get, for copyFrom: no path here makes a stack of a mob)",
            "applyImplicitComponents": "ported", "applyImplicitComponent": "ported", "createAttributes": "engine",
            "defineSynchedData": "ported", "playStepSound": "engine", "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported",
            "finalizeSpawn": "ported", "getAmbientSound": "ported", "getHurtSound": "ported", "getDeathSound": "engine",
            "getSoundVolume": "engine", "aiStep": "ported",
            # (tick: the angle its head is held at while it begs, and the drops it shakes off, are its client's)
            "tick": "ported", "cancelShake": "ported", "die": "ported", "getWetShade": "client", "getShakeAnim": "client",
            "getHeadRollAngle": "client", "getMaxHeadXRot": "ported", "hurtServer": "ported", "actuallyHurt": "ported",
            "canArmorAbsorb": "ported", "applyTamingSideEffects": "ported", "hurtArmor": "ported", "canShearEquipment": "ported",
            "mobInteract": "ported", "tryToTame": "ported", "handleEntityEvent": "client", "getTailAngle": "client", "isFood": "engine",
            "getMaxSpawnClusterSize": "elsewhere", "getPersistentAngerEndTime": "ported", "setPersistentAngerEndTime": "ported",
            "startPersistentAngerTimer": "ported", "getPersistentAngerTarget": "ported", "setPersistentAngerTarget": "ported",
            "getCollarColor": "ported", "setCollarColor": "ported", "getDefaultDimensions": "engine", "getBreedOffspring": "ported",
            "setIsInterested": "ported", "canMate": "ported", "isInterested": "client", "wantsToAttack": "ported",
            "canBeLeashed": "elsewhere", "getLeashOffset": "elsewhere", "checkWolfSpawnRules": "elsewhere",
        },
    },
}

GOALS = {
    # An AvoidEntityGoal of a llama that is strong enough for it, by a draw, and of one that is nobody's.
    "Wolf$WolfAvoidEntityGoal": {"flags": "MOVE", "as": "AvoidEntityGoal", "declares": {"canUse", "canContinueToUse", "start", "stop", "tick"},
                                 "digest": {WOLF + "Wolf$WolfAvoidEntityGoal": "bf96ff6bc44b", "AvoidEntityGoal": "39c6aadad431"}},
    "BegGoal": {"flags": "LOOK", "declares": {"canUse", "canContinueToUse", "start", "stop", "tick"},
                "digest": {"BegGoal": "f16056525cec"}, "fields": {"distance": "f0"}},
}

# Llama$LlamaAttackWolfGoal's: "!((Wolf) target).isTame()".
SELECTORS = {"wild wolf": "kSelectWildWolf"}

HELD = {
    WOLF + "Wolf$WolfPackData": "195aa73c3641",
    ENTITY + "Crackiness": "e6bc8bf8d8e9",
}


def emit(j) -> str:
    # VariantUtils.selectVariantToSpawn: of the variants whose conditions hold, one of those of the highest priority - which is one:
    # each is of biomes no other has, and the pale one is for the rest.
    names = j.data.entries("wolf_variant")
    ids = {name.split(":", 1)[1]: i for i, name in enumerate(names)}
    of = [ids["pale"]] * len(j.biome_names)
    taken: dict[int, str] = {}
    for name, i in ids.items():
        said = json.loads(j.data.zip.read(f"data/minecraft/wolf_variant/{name}.json")).get("spawn_conditions")
        if name == "pale":
            if said != [{"priority": 0}]:
                die(f"wolf_variant/pale: spawns where {said} - it is what is left for a biome that has no wolf of its own")
            continue
        if (not isinstance(said, list) or len(said) != 1 or said[0].get("priority") != 1 or
                said[0].get("condition", {}).get("type") != "minecraft:biome" or not isinstance(said[0]["condition"].get("biomes"), str)):
            die(f"wolf_variant/{name}: spawns where {said} - Wolf.finalizeSpawn is ported for variants of a biome, or of a tag of them")
        where = said[0]["condition"]["biomes"]
        for biome in j.tag("biome", where[1:].split(":", 1)[1]) if where.startswith("#") else [j.biome_names.index(where)]:
            if biome in taken:
                die(f"wolf_variant: {name} and {taken[biome]} are both of {j.biome_names[biome]}: which one spawns there is a draw nobody ported")
            of[biome], taken[biome] = i, name
    sounds = j.data.entries("wolf_sound_variant")
    voices = []
    for name in sounds:
        v = json.loads(j.data.zip.read(f"data/minecraft/wolf_sound_variant/{name.split(':', 1)[1]}.json"))
        for who in ("adult_sounds", "baby_sounds"):
            voices.append(tuple(j.sound_ids[v[who][k]] for k in ("growl_sound", "pant_sound", "whine_sound")))
    crack = re.search(r"WOLF_ARMOR = new Crackiness\(([\d.]+)f, ([\d.]+)f, ([\d.]+)f\);", j.fields_of(ENTITY + "Crackiness"))
    if not crack:
        die("Crackiness.WOLF_ARMOR is made some other way: read it again")
    low, medium, high = (float(v) for v in crack.groups())
    rows = "".join("    " + ", ".join(str(v) for v in of[i:i + 32]) + ",\n" for i in range(0, len(of), 32))
    return (f"""// Which wolf spawns in a biome - an id of minecraft:wolf_variant, by worldgen/biome's.
inline constexpr unsigned char kVariantOf[{len(of)}] = {{
{rows}}};
// WolfSoundVariant.WolfSoundSet, what of it SoundSet has no place for: by sound variant, a grown one's and a young one's.
struct Voice {{
    unsigned short growl, pant, whine;
}};
inline constexpr Voice kVoices[] = {{
""" + "".join(f"    {{{g}, {p}, {w}}},\n" for g, p, w in voices) + f"""}};
// Crackiness.WOLF_ARMOR: how much of it is left where it is cracked a little, more, and nearly through - less than each of these.
inline constexpr float kCracksLow = {j.cfloat32(low)}, kCracksMedium = {j.cfloat32(medium)}, kCracksHigh = {j.cfloat32(high)};
""" + j.ids("kCollarDyes", j.tag("item", "wolf_collar_dyes"), "ItemTags.WOLF_COLLAR_DYES"))
