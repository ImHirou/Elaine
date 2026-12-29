# SPDX-License-Identifier: GPL-3.0-or-later
"""The sulfur cube (net.minecraft.world.entity.monster.cubemob.SulfurCube, 26.3): server/mobs/mob_sulfur_cube.cpp,
server/mobs/sulfur_cube.hpp. What it has of a cube is cubes.py's.

emit: what a block makes of the cube that has swallowed it - the registry `sulfur_cube_archetype`, which clients are sent -, and
which block is of which.
"""
from __future__ import annotations

import json

import gen_boots
from mcgen import die
from mobs.cubes import CUBEMOB, SHARED_GOALS

ENTITY = "net.minecraft.world.entity."
GOAL = "net.minecraft.world.entity.ai.goal."
CUBE = CUBEMOB + "SulfurCube"

CLASSES = {
    "SulfurCube": {
        "class": CUBE,
        "hooks": True,
        # It is fed, grows up and has young - of an egg, for nothing breeds it -, and is no Animal.
        "food": "#sulfur_cube_food", "offspring": "sulfur_cube", "baby": ("same",),
        "saves": ["pickup_timer", "fuse"],      # (`from_bucket`: server/items/mob_buckets.cpp)
        "goals": SHARED_GOALS + [
            ("goal", 2, "SulfurCube$SulfurCubeTemptGoal", "1, &SulfurCube.lambda$addBehaviourGoals$0[this], 0, 1", {}),
            ("goal", 3, "SulfurCube$SulfurCubeSearchForItemsGoal", "this", {}),
        ],
        "lambdas": {"lambda$addBehaviourGoals$0": ["if (!this.isBaby()) goto L17;",
                                                   "goto L21;  // carrying itemStack.is(ItemTags.SULFUR_CUBE_FOOD)"]},
        "declares": {
            # what it is told and tells
            "defineSynchedData": "ported", "onSyncedDataUpdated": "ported", "addAdditionalSaveData": "ported",
            "readAdditionalSaveData": "ported", "fromBucket": "elsewhere", "setFromBucket": "elsewhere",   # (mob_buckets.cpp)
            # how large it is, and its young
            "setSize": "ported", "setSpawnSize": "ported", "setCubeMobHealth": "ported", "getSplitCount": "ported",
            "setUpSplitCube": "ported", "getBreedOffspring": "ported", "isFood": "engine", "ageBoundaryReached": "ported",
            "createSulfurCubeAttributes": "engine", "checkSulfurCubeSpawnRules": "elsewhere",       # (gen_spawning.RULES)
            "getBaseExperienceReward": "elsewhere",     # (gen_experience: kCube)
            # the block in it
            "hasBodyItem": "ported", "isSwallowableItem": "ported", "equipItem": "ported", "shear": "ported",
            "readyForShearing": "elsewhere",            # (server/mobs/shearing.cpp: shears_ready)
            "canPickUpLoot": "ported", "canHoldItem": "ported", "pickUpItem": "ported", "canUseSlot": "ported",
            "canDispenserEquipIntoSlot": "ported",
            # (Who asks these two of a mob: a dispenser, of what is worn - and no block that a cube swallows is worn on a body -,
            # what finds an item, which is pickUpItem's of a cube, and `/item`, which is not here.)
            "getEquipmentSlotForItem": "elsewhere", "isEquippableInSlot": "elsewhere",
            "matchingArchetypes": "ported", "collectEquipmentChanges": "ported", "customServerAiStep": "ported",
            "get": "elsewhere", "applyImplicitComponents": "elsewhere", "applyImplicitComponent": "elsewhere",
            "getSulfurCubeContent": "elsewhere", "setSulfurCubeContent": "elsewhere",       # (mob_buckets.cpp: SULFUR_CUBE_CONTENT)
            # what that makes of it
            "canBreatheUnderwater": "ported", "canFreeze": "ported", "canBeLeashed": "elsewhere",       # (gen_leashes: kCanWithBody)
            "requiresCustomPersistence": "ported", "maxUpStep": "ported", "omnidirectionalAirMover": "ported",
            "travelInFluid": "ported", "getFluidJumpThreshold": "ported", "canBePickedFromInside": "client",
            "hurtServer": "ported", "knockback": "ported", "applyHorizontalHitAngleScale": "ported",
            "applyVerticalHitAnglePowerTransfer": "ported", "applyVerticalPositionAnglePowerRotation": "ported",
            "isInvulnerableToPiercingWeapon": "ported", "doPush": "ported", "playerTouch": "ported", "playerPush": "ported",
            "applyContactDamage": "ported", "canDealDamage": "ported",
            # its fuse
            "getFuse": "ported", "setFuse": "ported", "isPrimed": "ported", "canExplode": "ported", "tick": "ported",
            "tickFuse": "ported", "primeWhenOnPoweredPosition": "ported", "primeTime": "ported",
            # what its block's archetype does by where it is
            "onChangedBlock": "ported", "getContext": "ported",
            # a hand on it, and a bucket
            "mobInteract": "ported", "playEatingSound": "ported", "canBePickedUpWithBucket": "elsewhere", "getPickupSound": "elsewhere",
            "getBucketItemStack": "elsewhere", "saveToBucketTag": "elsewhere", "loadFromBucketTag": "elsewhere",
            # its mind
            "addBehaviourGoals": "ported", "addTargetingGoals": "ported",
            # what is heard and seen of it
            "getSoundSource": "elsewhere", "getHurtSound": "ported", "getDeathSound": "ported", "getSquishSound": "ported",
            "getJumpSound": "ported", "getAbsorbSound": "ported", "getEjectSound": "ported", "playStepSound": "elsewhere",  # (steps.cpp)
            "getParticleType": "client", "getLightLevelDependentMagicValue": "ported", "getLeashOffset": "client",
        },
    },
}

GOALS = {
    # (The range, whom it takes and how it is scared are TemptGoal's; it goes there as a cube goes - which goes on hopping by a goal
    # of its own, CubeMobKeepOnJumpingGoal: that this one says LOOK alone, where a TemptGoal says MOVE too, is what lets it.)
    "SulfurCube$SulfurCubeTemptGoal": {
        "flags": "LOOK", "declares": {"canUse", "canContinueToUse", "start", "stop", "tick"},
        "digest": {CUBE + "$SulfurCubeTemptGoal": "0aad388f3acb", "TemptGoal$ForNonPathfinders": "7c178ded4f53",
                   "TemptGoal": "8b2439438006"}},
    "SulfurCube$SulfurCubeSearchForItemsGoal": {
        "flags": "LOOK", "declares": {"canUse", "tick"},
        "digest": {CUBE + "$SulfurCubeSearchForItemsGoal": "bc6de904822c"}},
}

HELD = {
    CUBE: "8d14fafc19e2",
    CUBE + "$SulfurCubeLookControl": "a52e5c59a55f",
    CUBE + "$SulfurCubeMobMoveControl": "b28229c17730",
    ENTITY + "SulfurCubeArchetype": "14736578e717",
    ENTITY + "SulfurCubeArchetype$AttributeEntry": "494fae83ec0e",
    ENTITY + "SulfurCubeArchetype$ContactDamage": "57a803253b04",
    ENTITY + "SulfurCubeArchetype$ExplosionData": "46ac74ee3944",
    ENTITY + "SulfurCubeArchetype$KnockbackModifiers": "a3765bb4cc21",
    ENTITY + "SulfurCubeArchetype$SoundSettings": "cbf0f9c31836",
    "net.minecraft.world.entity.item.PrimedTnt$1": "a63de9cdc96e",      # (USED_PORTAL_DAMAGE_CALCULATOR: world::BlastRule::kSparesPortals)
    "net.minecraft.core.dispenser.IgniteDispenseBehavior": "b9f5a5a3ab1d",
    "net.minecraft.core.dispenser.EquipSulfurCubeDispenseBehavior": "c2519f78a362",
}

OPERATIONS = {"add_value": 0, "add_multiplied_base": 1, "add_multiplied_total": 2}      # AttributeModifier.Operation


def emit(j) -> str:
    """kArchetypes, kGiven, kTouches, kPlaces and kSwallowed. An item is of one archetype at the most in the jar; what several of them make
    of one cube (SulfurCube.matchingArchetypes gives all) is a row of its own, which a data pack's reader makes
    (server/packs/read/archetypes.cpp)."""
    names = j.data.entries("sulfur_cube_archetype")
    attributes = {n: e["protocol_id"] for n, e in j.static_regs["minecraft:attribute"]["entries"].items()}
    damage_types = j.data.entries("damage_type")
    events = {n: e["protocol_id"] for n, e in j.static_regs["minecraft:game_event"]["entries"].items()}
    where = "tools/mcgen/mobs/sulfur_cube.py: "

    def sound(name: str) -> int:
        if name not in j.sound_ids:
            die(where + f"{name} is no sound event")
        return j.sound_ids[name]

    given: list[str] = []
    touches: list[str] = []
    places: list[str] = []
    # (The first is of no block, and of one that is of none: DEFAULT_KNOCKBACK_MODIFIERS, DEFAULT_SOUND_SETTINGS.)
    rows = [f"    {{0, 0, 0, 0, 0, 0, false, false, 0, 0, {j.cfloat32(0.33)}, {j.cfloat32(0.06)}, "
            f"{sound('minecraft:entity.sulfur_cube.regular.hit')}, {sound('minecraft:entity.sulfur_cube.regular.push')}, "
            f"{j.cfloat32(0.2)}, {j.cfloat32(0.5)}}},  // nothing\n"]
    of_item: dict[int, int] = {}
    for i, name in enumerate(names, 1):
        short = name.split(":", 1)[1]
        it = json.loads(j.data.zip.read(f"data/minecraft/sulfur_cube_archetype/{short}.json"))
        if not {"items", "attribute_modifiers", "knockback_modifiers", "sound_settings"} <= set(it) or \
                set(it) - {"items", "attribute_modifiers", "knockback_modifiers", "sound_settings", "buoyant", "explosion", "contact_damage",
                          "location_based_effects"}:
            die(where + f"{name} says {sorted(it)}")
        first = len(given)
        for m in it["attribute_modifiers"]:
            given.append(f'    {{"{m["id"]}", {float(m["amount"])!r}, {OPERATIONS[m["operation"]]}, {attributes[m["attribute"]]}}},\n')
        blast, touch = it.get("explosion"), it.get("contact_damage")
        if touch and not isinstance(touch["amount"], (int, float)):
            die(where + f"{name}: its contact_damage is drawn ({touch['amount']}): this knows of one number alone, though a data pack may say more")
        burns = len(touches)
        if touch:
            touches.append(f"    {{{damage_types.index(touch['damage_type'])}, {str(touch['attribute_to_source']).lower()}, "
                           f"kAlways, {{{j.cfloat32(float(touch['amount']))}}}}},  // {short}\n")
        goes = len(places)
        for effect in it.get("location_based_effects", []):
            said = where + f"{name}, location_based_effects"
            if effect["effect"]["type"] != "minecraft:replace_disk" or not isinstance(effect["effect"]["radius"], (int, float)):
                die(f"{said}: {effect} - a disk of ice alone, as wide as a number says, has code here (server/mobs/mob_sulfur_cube.cpp)")
            offset, state, event = gen_boots.ice_disk(effect, said, j.game["blocks"], events)
            places.append(f"    {{{i - 1}, true, {j.cfloat32(float(effect['effect']['radius']))}, "
                          f"{{{', '.join(map(str, offset))}}}, {state}, {event}}},  // {short}\n")
        knock, heard = it["knockback_modifiers"], it["sound_settings"]
        rows.append(
            f"    {{{first if len(given) > first else 0}, {burns if touch else 0}, {goes if len(places) > goes else 0}, "
            f"{len(given) - first}, {int(bool(touch))}, {len(places) - goes}, "
            f"{str(it.get('buoyant', False)).lower()}, {str(bool(blast and blast['causes_fire'])).lower()}, "
            f"{blast['fuse'] if blast else 0}, {blast['power'] if blast else 0}, "
            f"{j.cfloat32(knock['horizontal_power'])}, {j.cfloat32(knock['vertical_power'])}, "
            f"{sound(heard['hit_sound'])}, {sound(heard['push_sound'])}, {j.cfloat32(heard['push_sound_impulse_threshold'])}, "
            f"{j.cfloat32(heard['push_sound_cooldown'])}}},  // {short}\n")
        if not isinstance(it["items"], str) or not it["items"].startswith("#minecraft:"):
            die(where + f"{name}: its items are no tag ({it['items']})")
        for item in j.tag("item", it["items"].removeprefix("#minecraft:")):
            if item in of_item:
                die(where + f"an item is of two archetypes, of {names[of_item[item] - 1]} and of {name}: SulfurCubeOwn has room for one")
            of_item[item] = i
    if sorted(of_item) != j.tag("item", "sulfur_cube_swallowable"):
        die(where + "#sulfur_cube_swallowable is not what the archetypes' tags are together: what is swallowed may be of none now")
    return f"""// SulfurCubeArchetype.attributeModifiers, of all of them: an AttributeModifier, and the attribute it is of.
struct Given {{
    const char* id;
    double amount;
    unsigned char operation, attribute;
}};
inline constexpr Given kGiven[] = {{
{''.join(given)}}};
// SulfurCubeArchetype.contactDamage, of all of them: what whoever touches the cube is hurt by, and how much - a FloatProvider
// (net.minecraft.util.valueproviders): `amount` has, by its kind, its value; its min_inclusive and max_exclusive; its mean,
// deviation, min and max; its min, max and plateau.
enum Amount : unsigned char {{ kAlways, kUniform, kClampedNormal, kTrapezoid }};
struct Touch {{
    unsigned short type;  // a damage_type
    bool by_the_cube;     // attribute_to_source: the cube is behind it, whomever it hurts (else of a player alone)
    Amount kind;
    float amount[4];
}};
inline constexpr Touch kTouches[] = {{
{''.join(touches)}}};
// SulfurCubeArchetype.locationBasedEffects, of all of them: which archetype has any, by the registry's number. Those of the jar's are
// disks of ice, under one that stands on the ground and rides nothing (gen_boots.ice_disk): how wide, where from its feet, of what,
// and the GameEvent. What a data pack's do is no row: it is run as what an enchantment does (packs::EnchantmentEffects::cubes).
struct Place {{
    unsigned short archetype;
    bool disk;
    float radius;
    signed char offset[3];
    unsigned short state;
    unsigned char event;
}};
inline constexpr Place kPlaces[] = {{
{''.join(places)}}};
// SulfurCubeArchetype: what a block makes of the cube that has swallowed it.
struct Archetype {{
    unsigned given, touch, place;  // of kGiven: attribute_modifiers; of kTouches: contact_damage; of kPlaces: location_based_effects
    unsigned short given_count, touch_count, place_count;
    bool buoyant;
    bool causes_fire;          // explosion: ExplosionData
    int fuse, power;           // ...fuse - 0: it does not go off
    float horizontal_power, vertical_power;  // knockback_modifiers
    unsigned short hit_sound, push_sound;    // sound_settings
    float push_sound_impulse_threshold, push_sound_cooldown;
}};
inline constexpr Archetype kArchetypes[] = {{
{''.join(rows)}}};
// The items that a cube swallows (#sulfur_cube_swallowable) or that an archetype has among its `items`, by id: which row of kArchetypes
// each is of - 0: of none -, and whether it is one of the first.
struct Swallowed {{
    unsigned short item, archetype;
    bool swallowed;
}};
inline constexpr Swallowed kSwallowed[] = {{
    {', '.join(f'{{{item}, {of}, true}}' for item, of in sorted(of_item.items()))},
}};"""
