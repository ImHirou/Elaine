# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: what eating reads - the items that are consumed, as tables of their own components.

Emitted file:
  food.hpp   kEdibles: one row for every different (consumable, food, use_remainder, use_cooldown) the
             items come with - how long it takes, what it sounds like, what it feeds, what is left of
             it, how long before the next - and kEdibleOf, the row of an item (0: it is not consumed);
             the blocks a random teleport lands on (TeleportRandomlyConsumeEffect); the items of #candles
             (CakeBlock.useItemOn).

An item is consumed by its `consumable` component (Item.use -> Consumable.startConsuming), and what that
does when it is done is the component's listeners - `food` - and its on_consume_effects. Effects there are
none of on this server: an effect that gives, takes or clears them is left out and the row says so
(kEffectsLeftOut); one that does something else needs a column and a case (server/eating.cpp), and the
generator stops at one it has none for. Milk, which takes every effect off who drinks it, is drunk for
nothing but its bucket. What is consumed for the effects it gives and nothing else - a potion, the
ominous bottle - is not used at all (UNPORTED_CONSUMABLES).
"""
from __future__ import annotations

import struct

from mcgen import die

# Consumables that are not used here, each with what it would take.
UNPORTED_CONSUMABLES = {
    "minecraft:potion": "PotionContents.onConsume: effects",
    "minecraft:ominous_bottle": "OminousBottleAmplifier.onConsume: the bad omen effect",
}
# Item's methods that the use of a consumable goes through: a class that has its own of one is read first.
USE_HOOKS = {"use", "finishUsingItem", "getUseDuration", "getUseAnimation", "onUseTick", "releaseUsing", "useOnRelease"}
# ConsumeEffect types that give or take effects, which there are none of.
EFFECT_TYPES = {"minecraft:apply_effects", "minecraft:remove_effects", "minecraft:clear_all_effects"}
# ItemUseAnimation, of what Consumable asks: "animation == DRINK".
ANIMATIONS = {"eat": 0, "drink": 1}


def f32(x: float) -> float:
    return struct.unpack(">f", struct.pack(">f", x))[0]


def emit(hdr: str, vanilla, game: dict, static_regs: dict, components_of, flatten_tags, cfloat32) -> str:
    item_ids = {n: e["protocol_id"] for n, e in static_regs["minecraft:item"]["entries"].items()}
    block_ids = {n: e["protocol_id"] for n, e in static_regs["minecraft:block"]["entries"].items()}
    sounds = {n: e["protocol_id"] for n, e in static_regs["minecraft:sound_event"]["entries"].items()}
    no_item = 0xFFFF
    rows: list[tuple] = [(0.0, 0.0, 0, 0, no_item, 0, 0, 0, "not consumed")]
    row_of = [0] * len(item_ids)
    seen_unported = set()
    for name in sorted(item_ids, key=item_ids.get):
        components = components_of(name)
        consumable = components.get("minecraft:consumable")
        if consumable is None:
            continue
        food = components.get("minecraft:food")
        if name in UNPORTED_CONSUMABLES:
            seen_unported.add(name)
            continue
        own = USE_HOOKS & set(game["items"][name]["hooks"])
        if own:
            die(f"{name}: its class has its own {sorted(own)} - read it, then give gen_food a word for it or enter the item "
                "in UNPORTED_CONSUMABLES")
        if food is None:
            # What takes effects away does all it would where there are none; what does more is read first.
            if any(e["type"] not in ("minecraft:clear_all_effects", "minecraft:remove_effects")
                   for e in consumable.get("on_consume_effects", [])) or not consumable.get("on_consume_effects"):
                die(f"{name}: consumed, and no food - what it does is its effects' alone: a case in server/eating.cpp, or "
                    "UNPORTED_CONSUMABLES")
            food = {}
        if set(consumable) - {"consume_seconds", "animation", "sound", "has_consume_particles", "on_consume_effects"}:
            die(f"{name}: its consumable has fields the table has no column for: {sorted(consumable)}")
        if set(food) - {"nutrition", "saturation", "can_always_eat"}:
            die(f"{name}: its food has fields the table has no column for: {sorted(food)}")
        listeners = [c for c in components if c in ("minecraft:potion_contents", "minecraft:ominous_bottle_amplifier")]
        if listeners:
            die(f"{name}: {listeners} hear of its being consumed (ConsumableListener): no word for that")
        # "(int) (consumeSeconds * 20.0f)"
        ticks = int(f32(f32(consumable.get("consume_seconds", 1.6)) * 20.0))
        if not 0 < ticks < 65536:
            die(f"{name}: consumed in {ticks} ticks - one that takes none is consumed where it is used: no case for it")
        animation = consumable.get("animation", "eat")
        if animation not in ANIMATIONS:
            die(f"{name}: the animation {animation}")
        sound = consumable.get("sound", "minecraft:entity.generic.eat")
        if not isinstance(sound, str) or sound not in sounds:
            die(f"{name}: a sound that is no registered event: {sound}")
        flags = ["kFood"] if food else []
        if food.get("can_always_eat", False):
            flags.append("kAlwaysEat")
        if ANIMATIONS[animation]:
            flags.append("kDrink")
        diameter = 0.0
        for effect in consumable.get("on_consume_effects", []):
            kind = effect["type"]
            if kind in EFFECT_TYPES:
                if "kEffectsLeftOut" not in flags:
                    flags.append("kEffectsLeftOut")
            elif kind == "minecraft:teleport_randomly":
                if set(effect) - {"type", "diameter"}:   # (directional_particles: true unless it says so)
                    die(f"{name}: teleport_randomly with {sorted(effect)}")
                diameter = float(effect.get("diameter", 16.0))
                flags.append("kTeleports")
            else:
                die(f"{name}: the consume effect {kind} - a column here and a case in server/eating.cpp")
        if "minecraft:suspicious_stew_effects" in components and "kEffectsLeftOut" not in flags:
            flags.append("kEffectsLeftOut")      # SuspiciousStewEffects.onConsume: addEffect, each
        remainder = no_item
        if (left := components.get("minecraft:use_remainder")) is not None:
            if set(left) - {"id"} or left["id"] not in item_ids:      # (a count of one, no components of its own)
                die(f"{name}: a use_remainder the table has no column for: {left}")
            remainder = item_ids[left["id"]]
        cooldown = 0
        if (wait := components.get("minecraft:use_cooldown")) is not None:
            if set(wait) - {"seconds"}:                                # (cooldown_group: the item's own id)
                die(f"{name}: a use_cooldown the table has no column for: {wait}")
            cooldown = int(f32(f32(wait["seconds"]) * 20.0))           # "(int) (seconds * 20.0f)"
        if set(components.get("minecraft:use_effects", {})) - set():
            die(f"{name}: use_effects that are not the default's: {components['minecraft:use_effects']}")
        nutrition = food.get("nutrition", 0)
        if not 0 <= nutrition <= 255:
            die(f"{name}: nutrition {nutrition}")
        row = (f32(food.get("saturation", 0.0)), diameter, ticks, sounds[sound], remainder, cooldown, nutrition, " | ".join(flags),
               name.split(":", 1)[1])
        same = next((i for i, r in enumerate(rows) if r[:8] == row[:8]), None)
        if same is None:
            rows.append(row)
            same = len(rows) - 1
        row_of[item_ids[name]] = same
    if seen_unported != set(UNPORTED_CONSUMABLES):
        die(f"UNPORTED_CONSUMABLES names what is no consumable: {sorted(set(UNPORTED_CONSUMABLES) - seen_unported)}")
    if len(rows) > 255:
        die("more than 255 kinds of edible: widen gen::food::kEdibleOf")

    # ---- where a random teleport may land (LivingEntity.randomTeleport): on a block of
    # #entities_can_teleport_to, and - for a consumable's - not in or on one of #consumable_does_not_teleport_to,
    # a tag the jar has no file of: nothing is in it.
    block_tags = flatten_tags(vanilla.tags("block"), block_ids, "minecraft:block")
    if "minecraft:entities_can_teleport_to" not in block_tags:
        die("gen_food: #entities_can_teleport_to is gone: read LivingEntity.randomTeleport again")
    if "minecraft:consumable_does_not_teleport_to" in block_tags:
        die("gen_food: #consumable_does_not_teleport_to has blocks now: give server/eating.cpp the set")
    words = (len(block_ids) + 63) // 64
    lands = [0] * words
    for block in block_tags["minecraft:entities_can_teleport_to"]:
        lands[block >> 6] |= 1 << (block & 63)

    # ---- #candles: what CakeBlock.useItemOn asks of the stack in the hand.
    item_tags = flatten_tags(vanilla.tags("item"), item_ids, "minecraft:item")
    if "minecraft:candles" not in item_tags:
        die("gen_food: the item tag #candles is gone: read CakeBlock.useItemOn again")
    candles = sorted(item_tags["minecraft:candles"])

    o = [hdr, f"""
namespace proto::gen::food {{

// Edible::flags
inline constexpr unsigned char kFood = 1;           // it has a food component: what it feeds, and who may eat it
inline constexpr unsigned char kAlwaysEat = 2;      // FoodProperties.canAlwaysEat
inline constexpr unsigned char kDrink = 4;          // Consumable.animation == DRINK: how it sounds
inline constexpr unsigned char kEffectsLeftOut = 8; // it gives, takes or clears effects - which there are none of here
inline constexpr unsigned char kTeleports = 16;     // TeleportRandomlyConsumeEffect, within teleport_diameter

inline constexpr unsigned short kNoItem = {no_item};

// An item's consumable component, with the components that come into its use: food, use_remainder, use_cooldown.
struct Edible {{
    float saturation;           // FoodProperties.saturation
    float teleport_diameter;    // TeleportRandomlyConsumeEffect.diameter
    unsigned short ticks;       // Consumable.consumeTicks(): (int) (consume_seconds * 20.0f)
    unsigned short sound;       // Consumable.sound: a sound_event id
    unsigned short remainder;   // UseRemainder.convertInto: an item, kNoItem for none
    unsigned short cooldown;    // UseCooldown.ticks(): (int) (seconds * 20.0f); 0: none
    unsigned char nutrition;    // FoodProperties.nutrition
    unsigned char flags;
}};
// [0]: an item that is not consumed.
inline constexpr Edible kEdibles[{len(rows)}] = {{
"""]
    for sat, diameter, ticks, sound, remainder, cooldown, nutrition, flags, name in rows:
        left = "kNoItem" if remainder == no_item else str(remainder)
        o.append(f"    {{{cfloat32(sat)}, {cfloat32(diameter)}, {ticks}, {sound}, {left}, {cooldown}, {nutrition}, "
                 f"{flags or 0}}},  // {name}\n")
    o.append(f"}};\n// The row of an item's own components, by item id.\ninline constexpr unsigned char kEdibleOf[{len(row_of)}] = {{\n")
    for i in range(0, len(row_of), 32):
        o.append("    " + ", ".join(map(str, row_of[i:i + 32])) + ",\n")
    o.append(f"}};\n\n// #entities_can_teleport_to, a bit a block: what a random teleport lands on.\n"
             f"inline constexpr unsigned kBlockWords = {words};\n"
             f"inline constexpr unsigned long long kTeleportsOnto[kBlockWords] = {{\n")
    for i in range(0, words, 4):
        o.append("    " + ", ".join(f"0x{w:016X}ull" for w in lands[i:i + 4]) + ",\n")
    o.append(f"}};\n\n// The items of #candles: what makes a candle cake of a whole cake.\n"
             f"inline constexpr unsigned short kCandles[{len(candles)}] = {{{', '.join(map(str, candles))}}};\n")
    o.append("\n}  // namespace proto::gen::food\n")
    return "".join(o)
