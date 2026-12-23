# SPDX-License-Identifier: GPL-3.0-or-later
"""The copper golem (server/mobs/mob_copper_golem.cpp): CopperGolem, its brain (CopperGolemAi), and what it carries from chest to
chest by (TransportItemsBetweenContainers).

emit: what it sounds like by how far it has weathered (CopperGolemOxidationLevels), which copper chest the block it is built on
becomes (CopperChestBlock.COPPER_TO_COPPER_CHEST_MAPPING; server/blocks/golems.cpp), what the golem takes out of and puts into
(CopperGolemAi's two predicates), and who is given an iron golem's poppy (#accepts_iron_golem_gift).
"""
from __future__ import annotations

import re

from gen_brains import A, P, R, b, run_one
from mcgen import die

ENTITY = "net.minecraft.world.entity."
GOLEM = ENTITY + "animal.golem."
TRANSPORT = "TransportItemsBetweenContainers"

CLASSES = {
    "CopperGolem": {
        "class": GOLEM + "CopperGolem", "hooks": True,
        # (next_weather_age is a time of the world's where it is over nought, and a word of its own below: "times" moves no other.)
        "saves": ["next_weather_age", "weather_state"], "times": ["next_weather_age"],
        "declares": {
            "createAttributes": "engine", "getState": "ported", "setState": "ported", "getWeatherState": "ported",
            "setWeatherState": "ported", "setOpenedChestPos": "ported", "clearOpenedChestPos": "ported",
            "getIdleAnimationState": "client", "getInteractionGetItemAnimationState": "client",
            "getInteractionGetNoItemAnimationState": "client", "getInteractionDropItemAnimationState": "client",
            "getInteractionDropNoItemAnimationState": "client", "makeBrain": "ported", "getBrain": "engine",
            "defineSynchedData": "ported", "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported",
            "customServerAiStep": "ported", "tick": "ported", "mobInteract": "ported", "updateWeathering": "ported",
            "canTurnToStatue": "ported", "turnToStatue": "ported", "setupAnimationStates": "client", "spawn": "ported",
            "finalizeSpawn": "ported", "playSpawnSound": "ported", "playHeadSpinSound": "client", "getHurtSound": "ported",
            "getDeathSound": "ported", "playStepSound": "engine", "getSpinHeadSound": "client", "getLeashOffset": "client",
            "hasContainerOpen": "ported", "getContainerInteractionRange": "ported",
            "shear": "ported", "readyForShearing": "ported",    # (by a dispenser too: server/mobs/shearing.cpp)
            "dropEquipment": "ported", "actuallyHurt": "ported", "thunderHit": "ported",
        },
    },
}

BEHAVIORS = {
    # (timedOut: never. Its own state - whom it is on its way to, how long it has stood there - is mob_copper_golem.cpp's.)
    TRANSPORT: {"shape": "behavior", "duration": (60, 60), "no_timeout": True,
                "requires": [("visited_block_positions", R), ("unreachable_transport_block_positions", R),
                             ("transport_items_cooldown_ticks", A), ("is_panicking", A)],
                "digest": {TRANSPORT: "688af252c624", TRANSPORT + "$TransportItemTarget": "3cefa32190da"}},
}

BRAINS = {
    "CopperGolem": {
        "class": GOLEM + "CopperGolem",
        "sensors": ["NEAREST_LIVING_ENTITIES", "HURT_BY"],
        "ai": GOLEM + "CopperGolemAi", "ai_digest": "78ce97bb9157",
        "activities": [
            {"method": "initCoreActivity", "activity": "core", "first": 0, "rows": [
                b("new AnimalPanic(1.5f)", "AnimalPanic", f=[1.5]),
                b("new LookAtTargetSink(45, 90)", "LookAtTargetSink", duration=(45, 90)),
                b("new MoveToTargetSink()", "MoveToTargetSink"),
                b("InteractWithDoor.create()", "InteractWithDoor"),
                b("new CountDownCooldownTicks(MemoryModuleType.GAZE_COOLDOWN_TICKS)", "CountDownCooldownTicks",
                  memory="gaze_cooldown_ticks"),
                b("new CountDownCooldownTicks(MemoryModuleType.TRANSPORT_ITEMS_COOLDOWN_TICKS)", "CountDownCooldownTicks",
                  memory="transport_items_cooldown_ticks"),
            ]},
            {"method": "initIdleActivity", "activity": "idle", "pairs": True, "rows": [
                (0, b(f"new {TRANSPORT}(1, TRANSPORT_ITEM_SOURCE_BLOCK, TRANSPORT_ITEM_DESTINATION_BLOCK, 32, 8, "
                      "getTargetReachedInteractions(), onTravelling(), shouldQueueForTarget())", TRANSPORT, f=[1.0], n=[32, 8])),
                (1, b("SetEntityLookTargetSometimes.create(EntityTypes.PLAYER, 6.0f, UniformInt.of(40, 80))",
                      "SetEntityLookTargetSometimes", type="player", f=[6.0], n=[40, 80])),
                (2, run_one([(b("RandomStroll.stroll(1, 2, 2)", "RandomStroll", f=[1.0], n=[2, 2]), 1),
                             (b("new DoNothing(30, 60)", "DoNothing", duration=(30, 60)), 1)],
                            requires=[("walk_target", A), ("transport_items_cooldown_ticks", P)])),
            ]},
        ],
        "update": ["idle"],
        "constants": {"TRANSPORT_ITEM_SOURCE_BLOCK": "&CopperGolemAi.lambda$static$0",
                      "TRANSPORT_ITEM_DESTINATION_BLOCK": "&CopperGolemAi.lambda$static$1"},
    },
}

# ...how one is built, what counts who has a chest open, and what a statue does with who becomes one.
HELD = {
    "net.minecraft.world.level.block.CarvedPumpkinBlock": "8d8e4760e4cc",
    "net.minecraft.world.level.block.entity.ContainerOpenersCounter": "09f954572d19",
    "net.minecraft.world.level.block.entity.CopperGolemStatueBlockEntity": "0972279ecfa8",
    GOLEM + "CopperGolemState": "b9de0660444f",
}

STATES = ["unaffected", "exposed", "weathered", "oxidized"]     # WeatheringCopper.WeatherState, by its ordinal


def emit(j) -> str:
    text = j.fields_of(GOLEM + "CopperGolemOxidationLevels")
    hurt, death = [], []        # (its step sounds: gen_steps.py; how its head sounds as it turns is its client's)
    for state in STATES:
        m = re.search(rf"^    {state.upper()} = new CopperGolemOxidationLevel\(SoundEvents\.\w+_SPIN, SoundEvents\.COPPER_GOLEM_(\w*)HURT, "
                      rf"SoundEvents\.COPPER_GOLEM_(\w*)DEATH, ", text, re.M)
        if not m or m.group(1) != m.group(2):
            die(f"CopperGolemOxidationLevels.{state.upper()} is made another way")
        of = "copper_golem" + (f"_{m.group(1)[:-1].lower()}" if m.group(1) else "")
        hurt.append(j.sound_ids[f"minecraft:entity.{of}.hurt"])
        death.append(j.sound_ids[f"minecraft:entity.{of}.death"])
    # COPPER_TO_COPPER_CHEST_MAPPING: "zipApply(Blocks.COPPER_BLOCK, Blocks.COPPER_CHEST, ..)" - each state of the one, waxed
    # and not, with that of the other -; and how weathered the golem is (getWeatherStateFromPattern: without its wax).
    rows = []
    for waxed in ("", "waxed_"):
        for age, state in enumerate(STATES):
            older = "" if age == 0 else state + "_"
            block = "copper_block" if age == 0 else f"{state}_copper"
            rows.append((f"{waxed}{block}", f"{waxed}{older}copper_chest", age))
    states = {name.split(":", 1)[1]: blk for name, blk in j.game["blocks"].items()}
    if sorted(states[name]["id"] for name, _, _ in rows) != j.tag("block", "copper"):
        die("#copper is another set of blocks: what a golem is built on becomes a chest by server/blocks/golems.cpp")
    for _, chest, _ in rows:
        if states[chest]["id"] not in j.tag("block", "copper_chests"):
            die(f"{chest} is none of #copper_chests")
    o = ["// CopperGolemOxidationLevels: what it sounds like, by how far it has weathered\n"]
    for name, ids in (("kHurtSound", hurt), ("kDeathSound", death)):
        o.append(f"inline constexpr unsigned short {name}[4] = {{{', '.join(map(str, ids))}}};\n")
    o.append("""
// #copper: the block a golem is built on, the block of the chest it becomes, and how far the golem has weathered (block ids)
struct Built {
    unsigned short copper, chest;
    unsigned char weather;
};
inline constexpr Built kBuilt[] = {
""")
    o += [f"    {{{states[block]['id']}, {states[chest]['id']}, {age}}},  // {block} -> {chest}\n" for block, chest, age in rows]
    o.append("};\n")
    o.append(j.ids("kSource", j.tag("block", "copper_chests"), "TRANSPORT_ITEM_SOURCE_BLOCK: #copper_chests (block ids, sorted)"))
    o.append(j.ids("kDestination", sorted(states[n]["id"] for n in ("chest", "trapped_chest")), "TRANSPORT_ITEM_DESTINATION_BLOCK"))
    o.append(j.ids("kTakesPoppy", j.tag("entity_type", "accepts_iron_golem_gift"), "#accepts_iron_golem_gift (entity types, sorted)"))
    return "".join(o)
