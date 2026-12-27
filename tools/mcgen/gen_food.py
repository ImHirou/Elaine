# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: what eating reads - the items that are consumed, as tables of their own components.

Emitted file:
  food.hpp   kEdibles: one row for every different (consumable, food, use_remainder, use_cooldown) the
             items come with - how long it takes, what it sounds like, what it feeds, what is left of
             it, how long before the next - and kEdibleOf, the row of an item (0: it is not consumed);
             the blocks a random teleport lands on (TeleportRandomlyConsumeEffect); the items of #candles
             (CakeBlock.useItemOn).

             kUneaten: the items that are food and are not consumed - a fish in a bucket -, and what they feed: what
             is given one mends by that (TamableAnimal.feed).

             kConsumed: the ConsumeEffects of every item's consumable (on_consume_effects) and of its
             death_protection (death_effects), in their order - mob effects given with a probability, taken or
             all cleared, a leap to somewhere near, a sound - with the effect instances they give in
             kConsumeInstances; kDeathProtection: the items that keep their holder from dying.

A stack whose patch sets one of these components itself is not read here but where it is used (item/food.cpp):
these are the items' own.

An item is consumed by its `consumable` component (Item.use -> Consumable.startConsuming), and what that
does when it is done is the component's listeners - `food`, and the three that give effects by what the
STACK says: `potion_contents`, `suspicious_stew_effects`, `ominous_bottle_amplifier` (a flag each: the
effects are read off the stack, server/items/eating.cpp) - and then its on_consume_effects, as rows. A consume
effect of a type that is new needs a column and a case there, and the generator stops at it.
"""
from __future__ import annotations

import json
import math
import struct

from mcgen import die

# Consumables that are not used here, each with what it would take.
UNPORTED_CONSUMABLES: dict[str, str] = {}
# ConsumableListener components that give effects by what the stack holds: component -> (the flag of its
# row, what an item's own must be - the stack's patch is what is read, and where it has none, this).
LISTENERS = {
    "minecraft:potion_contents": ("kPotion", {}),
    "minecraft:suspicious_stew_effects": ("kStew", []),
    "minecraft:ominous_bottle_amplifier": ("kOminous", 0),
}
# ConsumeEffect.Type -> the constant of its id (consume_effect:: in src/item/components.hpp has the same: food.cpp holds the two together)
CONSUME_KINDS = {"minecraft:apply_effects": "kApplyEffects", "minecraft:remove_effects": "kRemoveEffects",
                 "minecraft:clear_all_effects": "kClearAllEffects", "minecraft:teleport_randomly": "kTeleportRandomly",
                 "minecraft:play_sound": "kPlaySound"}
# Item's methods that the use of a consumable goes through: a class that has its own of one is read first.
USE_HOOKS = {"use", "finishUsingItem", "getUseDuration", "getUseAnimation", "onUseTick", "releaseUsing", "useOnRelease"}
# ItemUseAnimation, of what Consumable asks: "animation == DRINK".
ANIMATIONS = {"eat": 0, "drink": 1}


def f32(x: float) -> float:
    return struct.unpack(">f", struct.pack(">f", x))[0]


class Consumed:
    """ConsumeEffects as rows: lists of them are runs of kConsumed, the instances they give runs of kConsumeInstances."""

    def __init__(self, static_regs: dict):
        self.effects = {n: e["protocol_id"] for n, e in static_regs["minecraft:mob_effect"]["entries"].items()}
        self.sounds = {n: e["protocol_id"] for n, e in static_regs["minecraft:sound_event"]["entries"].items()}
        self.kinds = {n: e["protocol_id"] for n, e in static_regs["minecraft:consume_effect_type"]["entries"].items()}
        if set(self.kinds) != set(CONSUME_KINDS):
            die(f"the consume effects are {sorted(self.kinds)}: a case for each in Game::consume_effects and both codecs")
        self.rows: list[tuple] = []          # (kind, first instance, count, probability or diameter, mask, sound, comment)
        self.instances: list[tuple] = []     # (effect, amplifier, flags, duration, comment)
        self.runs: dict[tuple, int] = {}

    def run(self, name: str, effects: list) -> tuple[int, int]:
        """(first row, count) of this list of ConsumeEffects; a list seen before is the run it was given then."""
        made = []
        for e in effects:
            kind = e["type"]
            if kind == "minecraft:apply_effects":
                if set(e) - {"type", "effects", "probability"}:
                    die(f"{name}: apply_effects with {sorted(e)}")
                given = []
                for x in e["effects"]:
                    if set(x) - {"id", "duration", "amplifier", "ambient", "show_particles", "show_icon"} or x["id"] not in self.effects:
                        die(f"{name}: an effect the table has no column for: {x}")      # (a hidden_effect: no word for it)
                    visible = x.get("show_particles", True)
                    flags = (1 if x.get("ambient", False) else 0) | (2 if visible else 0) | (4 if x.get("show_icon", visible) else 0)
                    given.append((self.effects[x["id"]], x.get("amplifier", 0), flags, x.get("duration", 0)))
                made.append(("kApplyEffects", tuple(given), f32(e.get("probability", 1.0)), 0, None))
            elif kind == "minecraft:remove_effects":
                which = e.get("effects")
                which = [which] if isinstance(which, str) else which
                if set(e) - {"type", "effects"} or not isinstance(which, list) or any(w not in self.effects for w in which):
                    die(f"{name}: remove_effects of {e.get('effects')!r} - a tag, or no effect: no word for it")
                made.append(("kRemoveEffects", (), 1.0, sum(1 << self.effects[w] for w in which), None))
            elif kind == "minecraft:clear_all_effects":
                if set(e) - {"type"}:
                    die(f"{name}: clear_all_effects with {sorted(e)}")
                made.append(("kClearAllEffects", (), 1.0, 0, None))
            elif kind == "minecraft:teleport_randomly":
                if set(e) - {"type", "diameter"}:                      # (directional_particles: true unless it says so)
                    die(f"{name}: teleport_randomly with {sorted(e)}")
                made.append(("kTeleportRandomly", (), f32(e.get("diameter", 16.0)), 0, None))
            elif kind == "minecraft:play_sound":
                if set(e) - {"type", "sound"} or e.get("sound") not in self.sounds:
                    die(f"{name}: play_sound of {e.get('sound')!r}")
                made.append(("kPlaySound", (), 1.0, 0, self.sounds[e["sound"]]))
            else:
                die(f"{name}: the consume effect {kind} - a column here and a case in Game::consume_effects")
        key = tuple(made)
        if not key:
            return 0, 0
        if key not in self.runs:
            self.runs[key] = len(self.rows)
            for kind, given, probability, mask, sound in made:
                first = len(self.instances)
                self.instances.extend(g + (name,) for g in given)
                self.rows.append((kind, first, len(given), probability, mask, sound, name))
        return self.runs[key], len(key)


def emit(hdr: str, vanilla, game: dict, static_regs: dict, components_of, flatten_tags, cfloat32) -> str:
    item_ids = {n: e["protocol_id"] for n, e in static_regs["minecraft:item"]["entries"].items()}
    consumed = Consumed(static_regs)
    protections: list[tuple] = []
    block_ids = {n: e["protocol_id"] for n, e in static_regs["minecraft:block"]["entries"].items()}
    sounds = {n: e["protocol_id"] for n, e in static_regs["minecraft:sound_event"]["entries"].items()}
    no_item = 0xFFFF
    rows: list[tuple] = [(0.0, 0, 0, no_item, 0, 0, 0, 0, 0, "not consumed")]
    row_of = [0] * len(item_ids)
    cooldowns: list[tuple] = []
    uneaten: list[tuple] = []
    seen_unported = set()
    for name in sorted(item_ids, key=item_ids.get):
        components = components_of(name)
        consumable = components.get("minecraft:consumable")
        # DeathProtection: what its holder is given in the place of dying.
        if (protection := components.get("minecraft:death_protection")) is not None:
            if set(protection) - {"death_effects"}:
                die(f"{name}: a death_protection with {sorted(protection)}")
            protections.append((item_ids[name],) + consumed.run(name, protection.get("death_effects", [])) + (name,))
        for listener, (_, own) in LISTENERS.items():
            if listener in components and consumable is not None and components[listener] != own:
                die(f"{name}: its own {listener} is {components[listener]!r} - what a stack without a patch gives is read as {own!r}")
        if consumable is None:
            if "minecraft:use_remainder" in components:
                die(f"{name}: a use_remainder of what is not consumed - no column for it: item::remainder_of reads kEdibles")
            # UseCooldown of what is not consumed - a pearl, a charge of wind: what Item.use leaves when it did
            # something (ItemStack.applyAfterUseComponentSideEffects).
            if (wait := components.get("minecraft:use_cooldown")) is not None:
                if set(wait) - {"seconds"} or f32(wait["seconds"]) * 20.0 < 1:   # (cooldown_group: the item's own id)
                    die(f"{name}: a use_cooldown the table has no column for: {wait}")
                cooldowns.append((item_ids[name], int(f32(f32(wait["seconds"]) * 20.0)), name))
            if (food := components.get("minecraft:food")) is not None:
                if not 0 <= food.get("nutrition", 0) <= 255:
                    die(f"{name}: nutrition {food.get('nutrition')}")
                uneaten.append((item_ids[name], food.get("nutrition", 0), name))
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
            food = {}
        if set(consumable) - {"consume_seconds", "animation", "sound", "has_consume_particles", "on_consume_effects"}:
            die(f"{name}: its consumable has fields the table has no column for: {sorted(consumable)}")
        if set(food) - {"nutrition", "saturation", "can_always_eat"}:
            die(f"{name}: its food has fields the table has no column for: {sorted(food)}")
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
        first_effect, effect_count = consumed.run(name, consumable.get("on_consume_effects", []))
        for listener, (flag, _) in LISTENERS.items():
            if listener in components:
                flags.append(flag)
        remainder = no_item
        if (left := components.get("minecraft:use_remainder")) is not None:
            if set(left) - {"id"} or left["id"] not in item_ids:      # (a count of one, no components of its own)
                die(f"{name}: a use_remainder the table has no column for: {left}")
            remainder = item_ids[left["id"]]
        cooldown = 0
        if (wait := components.get("minecraft:use_cooldown")) is not None:
            if set(wait) - {"seconds"} or f32(wait["seconds"]) * 20.0 < 1:       # (cooldown_group: the item's own id)
                die(f"{name}: a use_cooldown the table has no column for: {wait}")
            cooldown = int(f32(f32(wait["seconds"]) * 20.0))           # "(int) (seconds * 20.0f)"
        if set(components.get("minecraft:use_effects", {})) - set():
            die(f"{name}: use_effects that are not the default's: {components['minecraft:use_effects']}")
        nutrition = food.get("nutrition", 0)
        if not 0 <= nutrition <= 255:
            die(f"{name}: nutrition {nutrition}")
        row = (f32(food.get("saturation", 0.0)), ticks, sounds[sound], remainder, cooldown, nutrition, " | ".join(flags),
               first_effect, effect_count, name.split(":", 1)[1])
        same = next((i for i, r in enumerate(rows) if r[:9] == row[:9]), None)
        if same is None:
            rows.append(row)
            same = len(rows) - 1
        row_of[item_ids[name]] = same
    if not protections:
        die("gen_food: no item has a death_protection any more: read LivingEntity.checkTotemDeathProtection again")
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
        die("gen_food: #consumable_does_not_teleport_to has blocks now: give server/items/eating.cpp the set")
    words = (len(block_ids) + 63) // 64
    lands = [0] * words
    for block in block_tags["minecraft:entities_can_teleport_to"]:
        lands[block >> 6] |= 1 << (block & 63)

    # ---- #candles: what CakeBlock.useItemOn asks of the stack in the hand.
    item_tags = flatten_tags(vanilla.tags("item"), item_ids, "minecraft:item")
    if "minecraft:candles" not in item_tags:
        die("gen_food: the item tag #candles is gone: read CakeBlock.useItemOn again")
    candles = sorted(item_tags["minecraft:candles"])
    # ---- #noteblock_top_instruments: the heads NoteBlock.useItemOn leaves to their own click on its top.
    if "minecraft:noteblock_top_instruments" not in item_tags:
        die("gen_food: the item tag #noteblock_top_instruments is gone: read NoteBlock.useItemOn again")
    heads = sorted(item_tags["minecraft:noteblock_top_instruments"])
    # ---- #axes: what the copper golem's statue leaves to the axe (CopperGolemStatueBlock.useItemOn).
    if "minecraft:axes" not in item_tags:
        die("gen_food: the item tag #axes is gone: read CopperGolemStatueBlock.useItemOn again")
    axes = sorted(item_tags["minecraft:axes"])
    # ---- #cauldron_can_remove_dye: what a cauldron of water washes the dye off (CauldronInteractions.WATER).
    if "minecraft:cauldron_can_remove_dye" not in item_tags:
        die("gen_food: the item tag #cauldron_can_remove_dye is gone: read CauldronInteractions.bootStrap again")
    washed = sorted(item_tags["minecraft:cauldron_can_remove_dye"])
    # ---- #bookshelf_books: what a chiseled bookshelf takes (ChiseledBookShelfBlockEntity.acceptsItemType).
    if "minecraft:bookshelf_books" not in item_tags:
        die("gen_food: the item tag #bookshelf_books is gone: read ChiseledBookShelfBlock.useItemOn again")
    books = sorted(item_tags["minecraft:bookshelf_books"])
    # ---- #lectern_books: what a lectern holds (LecternBlock.useItemOn).
    if "minecraft:lectern_books" not in item_tags:
        die("gen_food: the item tag #lectern_books is gone: read LecternBlock.useItemOn again")
    lectern_books = sorted(item_tags["minecraft:lectern_books"])
    # ---- #beacon_payment_items: what a beacon's menu takes as its payment (BeaconMenu.PaymentSlot.mayPlace).
    if "minecraft:beacon_payment_items" not in item_tags:
        die("gen_food: the item tag #beacon_payment_items is gone: read BeaconMenu again")
    payments = sorted(item_tags["minecraft:beacon_payment_items"])
    # ---- #douses_campfires: what puts a campfire out at a click (CampfireBlock.useItemOn).
    if "minecraft:douses_campfires" not in item_tags:
        die("gen_food: the item tag #douses_campfires is gone: read CampfireBlock.useItemOn again")
    dousers = sorted(item_tags["minecraft:douses_campfires"])
    # ---- #furnace_minecart_fuel: what a cart with a furnace is stoked with (MinecartFurnace.addFuel).
    if "minecraft:furnace_minecart_fuel" not in item_tags:
        die("gen_food: the item tag #furnace_minecart_fuel is gone: read MinecartFurnace.addFuel again")
    cart_fuel = sorted(item_tags["minecraft:furnace_minecart_fuel"])
    # ---- BrewingFuel: the items that have the component, and how many brews one of them is good for. Its two
    # numbers name providers (context_int_provider, context_float_provider) that are plain numbers in the jar: the
    # uses, and a speed of one - server/blocks/brewing.cpp brews at no other.
    fuels = []
    for name in sorted(item_ids, key=item_ids.get):
        fuel = components_of(name).get("minecraft:brewing_fuel")
        if fuel is None:
            continue
        if set(fuel) != {"uses", "speed_multiplier"}:
            die(f"{name}: a brewing_fuel with {sorted(fuel)}")
        uses = json.loads(vanilla.zip.read("data/minecraft/context_int_provider/" + fuel["uses"].split(":", 1)[1] + ".json"))
        speed = json.loads(vanilla.zip.read("data/minecraft/context_float_provider/" + fuel["speed_multiplier"].split(":", 1)[1] + ".json"))
        if not isinstance(uses, int) or isinstance(uses, bool) or not 0 < uses < 0x10000 or speed != 1.0:
            die(f"{name}: brewing fuel of {uses!r} uses at a speed of {speed!r} - not the plain numbers server/blocks/brewing.cpp reads")
        fuels.append((item_ids[name], uses, name))
    if not fuels:
        die("gen_food: no item is brewing fuel: read BrewingStandBlockEntity.serverTick again")
    # ---- JukeboxSong, by its id in minecraft:jukebox_song (a synchronized registry: its entries sorted by name).
    prefix = "data/minecraft/jukebox_song/"
    songs = []
    for path in sorted(n for n in vanilla.names if n.startswith(prefix) and n.endswith(".json")):
        song = json.loads(vanilla.zip.read(path))
        if set(song) != {"comparator_output", "description", "length_in_seconds", "sound_event"}:
            die(f"{path}: a jukebox song with {sorted(song)}")
        # lengthInTicks(): "Mth.ceil(lengthInSeconds * 20.0F)", in floats.
        ticks = math.ceil(f32(f32(song["length_in_seconds"]) * 20.0))
        if not (0 < ticks < 0x10000 and 0 <= song["comparator_output"] <= 15):
            die(f"{path}: {ticks} ticks, a comparator output of {song['comparator_output']}")
        songs.append((ticks, song["comparator_output"], path[len(prefix):-5]))
    if not songs:
        die("gen_food: no jukebox songs in the jar: the directory moved")

    # ---- Instrument, by its id in minecraft:instrument (a synchronized registry: its entries sorted by name).
    prefix = "data/minecraft/instrument/"
    instruments = []
    for path in sorted(n for n in vanilla.names if n.startswith(prefix) and n.endswith(".json")):
        played = json.loads(vanilla.zip.read(path))
        # (InstrumentItem.use: "if (durabilityDamage > 0) itemStack.hurtAndBreak(...)" - none of the jar's has any)
        if set(played) != {"description", "range", "sound_event", "use_duration"}:
            die(f"{path}: an instrument with {sorted(played)} - read InstrumentItem.use again (server/items/held_up.cpp)")
        # "Mth.floor(useDuration * 20.0f)", in floats
        ticks = math.floor(f32(f32(played["use_duration"]) * 20.0))
        if not 0 < ticks < 0x10000 or played["sound_event"] not in sounds:
            die(f"{path}: {ticks} ticks of {played['sound_event']}")
        instruments.append((sounds[played["sound_event"]], ticks, f32(played["range"]), path[len(prefix):-5]))
    if not instruments:
        die("gen_food: no instruments in the jar: the directory moved")

    o = [hdr, f"""
#include "effects.hpp"

namespace proto::gen::food {{

// Edible::flags
inline constexpr unsigned char kFood = 1;           // it has a food component: what it feeds, and who may eat it
inline constexpr unsigned char kAlwaysEat = 2;      // FoodProperties.canAlwaysEat
inline constexpr unsigned char kDrink = 4;          // Consumable.animation == DRINK: how it sounds
// ConsumableListeners that give effects by what the stack holds (the item's own holds none):
inline constexpr unsigned char kPotion = 8;         // potion_contents: PotionContents.onConsume
inline constexpr unsigned char kStew = 32;          // suspicious_stew_effects: SuspiciousStewEffects.onConsume
inline constexpr unsigned char kOminous = 64;       // ominous_bottle_amplifier: OminousBottleAmplifier.onConsume

inline constexpr unsigned short kNoItem = {no_item};

// An item's consumable component, with the components that come into its use: food, use_remainder, use_cooldown.
struct Edible {{
    float saturation;           // FoodProperties.saturation
    unsigned short ticks;       // Consumable.consumeTicks(): (int) (consume_seconds * 20.0f)
    unsigned short sound;       // Consumable.sound: a sound_event id
    unsigned short remainder;   // UseRemainder.convertInto: an item, kNoItem for none
    unsigned short cooldown;    // UseCooldown.ticks(): (int) (seconds * 20.0f); 0: none
    unsigned char nutrition;    // FoodProperties.nutrition
    unsigned char flags;
    unsigned short first_effect;  // Consumable.onConsumeEffects: rows [first_effect, first_effect + effects) of kConsumed
    unsigned char effects;
}};
// [0]: an item that is not consumed.
inline constexpr Edible kEdibles[{len(rows)}] = {{
"""]
    for sat, ticks, sound, remainder, cooldown, nutrition, flags, first_effect, effect_count, name in rows:
        left = "kNoItem" if remainder == no_item else str(remainder)
        o.append(f"    {{{cfloat32(sat)}, {ticks}, {sound}, {left}, {cooldown}, {nutrition}, "
                 f"{flags or 0}, {first_effect}, {effect_count}}},  // {name}\n")
    o.append(f"}};\n// The row of an item's own components, by item id.\ninline constexpr unsigned char kEdibleOf[{len(row_of)}] = {{\n")
    for i in range(0, len(row_of), 32):
        o.append("    " + ", ".join(map(str, row_of[i:i + 32])) + ",\n")
    o.append(f"""}};
// UseCooldown of the items that are not consumed, by item: the ticks before the next use of one - of its group,
// which is the item itself - after a use that did something ("(int) (seconds * 20.0f)").
struct UseCooldown {{
    unsigned short item, ticks;
}};
inline constexpr UseCooldown kUseCooldowns[{max(len(cooldowns), 1)}] = {{
""")
    for item, ticks, name in cooldowns:
        o.append(f"    {{{item}, {ticks}}},  // {name.split(':', 1)[1]}\n")
    o.append(f"}};\ninline constexpr unsigned kUseCooldownCount = {len(cooldowns)};\n")
    o.append("// FoodProperties.nutrition of the items that are food and have no consumable: nobody eats one, and an animal is fed with it.\n"
             "struct Uneaten {\n    unsigned short item;\n    unsigned char nutrition;\n};\n"
             f"inline constexpr Uneaten kUneaten[{max(len(uneaten), 1)}] = {{\n")
    for item, nutrition, name in uneaten:
        o.append(f"    {{{item}, {nutrition}}},  // {name.split(':', 1)[1]}\n")
    o.append("};\n")
    o.append(f"\n// #entities_can_teleport_to, a bit a block: what a random teleport lands on.\n"
             f"inline constexpr unsigned kBlockWords = {words};\n"
             f"inline constexpr unsigned long long kTeleportsOnto[kBlockWords] = {{\n")
    for i in range(0, words, 4):
        o.append("    " + ", ".join(f"0x{w:016X}ull" for w in lands[i:i + 4]) + ",\n")
    o.append(f"}};\n\n// The items of #candles: what makes a candle cake of a whole cake.\n"
             f"inline constexpr unsigned short kCandles[{len(candles)}] = {{{', '.join(map(str, candles))}}};\n"
             f"// The items of #noteblock_top_instruments: heads, which a note block's top does not take the click of.\n"
             f"inline constexpr unsigned short kNoteTops[{len(heads)}] = {{{', '.join(map(str, heads))}}};\n"
             f"// The items of #axes: what a copper golem's statue takes no pose from.\n"
             f"inline constexpr unsigned short kAxes[{len(axes)}] = {{{', '.join(map(str, axes))}}};\n"
             f"// The items of #cauldron_can_remove_dye: what a cauldron of water washes the dye off.\n"
             f"inline constexpr unsigned short kWashed[{len(washed)}] = {{{', '.join(map(str, washed))}}};\n"
             f"// The items of #bookshelf_books: what a chiseled bookshelf takes.\n"
             f"inline constexpr unsigned short kBookshelfBooks[{len(books)}] = {{{', '.join(map(str, books))}}};\n"
             f"// The items of #lectern_books: what a lectern holds.\n"
             f"inline constexpr unsigned short kLecternBooks[{len(lectern_books)}] = {{{', '.join(map(str, lectern_books))}}};\n"
             f"// The items of #beacon_payment_items: what a beacon's menu takes as its payment.\n"
             f"inline constexpr unsigned short kBeaconPayments[{len(payments)}] = {{{', '.join(map(str, payments))}}};\n"
             f"// The items of #douses_campfires: what puts a campfire out at a click.\n"
             f"inline constexpr unsigned short kDousers[{len(dousers)}] = {{{', '.join(map(str, dousers))}}};\n"
             f"// The items of #furnace_minecart_fuel: what a cart with a furnace burns.\n"
             f"inline constexpr unsigned short kFurnaceMinecartFuel[{len(cart_fuel)}] = {{{', '.join(map(str, cart_fuel))}}};\n"
             f"// BrewingFuel: an item that is fuel to a brewing stand, and the brews one of it is good for (at a\n"
             f"// speed of one).\n"
             f"struct BrewingFuel {{\n    unsigned short item, uses;\n}};\n"
             f"inline constexpr BrewingFuel kBrewingFuels[{len(fuels)}] = {{"
             f"{', '.join(f'{{{item}, {uses}}}' for item, uses, _ in fuels)}}};\n"
             f"// JukeboxSong, by its id in minecraft:jukebox_song: lengthInTicks() and comparatorOutput.\n"
             f"struct JukeboxSong {{\n    unsigned ticks;\n    unsigned char comparator;\n}};\n"
             f"inline constexpr JukeboxSong kJukeboxSongs[{len(songs)}] = {{\n")
    for ticks, comparator, name in songs:
        o.append(f"    {{{ticks}, {comparator}}},  // {name}\n")
    o.append(f"}};\n// Instrument, by its id in minecraft:instrument: the sound it is, for how many ticks it is held up, how far it is heard, and what\n"
             f"// playing it takes of what it is played on (durabilityDamage: nothing, of each of the jar's).\n"
             f"struct Instrument {{\n    unsigned short sound;\n    int ticks;\n    float range;\n    int wear;\n}};\n"
             f"inline constexpr Instrument kInstruments[{len(instruments)}] = {{\n")
    for sound, ticks, reach, name in instruments:
        o.append(f"    {{{sound}, {ticks}, {cfloat32(reach)}, 0}},  // {name}\n")
    o.append("};\n")
    o.append("\n// ---- ConsumeEffect, as rows. Its kinds:\n")
    for kind, constant in CONSUME_KINDS.items():
        o.append(f"inline constexpr unsigned char {constant} = {consumed.kinds[kind]};\n")
    o.append(f"""// The effect instances that are given (ApplyStatusEffectsConsumeEffect.effects).
inline constexpr effect::Instance kConsumeInstances[{max(len(consumed.instances), 1)}] = {{
""")
    for effect, amplifier, flags, duration, name in consumed.instances:
        o.append(f"    {{{effect}, {amplifier}, {flags}, {duration}}},  // {name.split(':', 1)[1]}\n")
    o.append("""};
struct Consumed {
    unsigned char kind;
    unsigned short first, count;  // kApplyEffects: rows of kConsumeInstances
    float amount;                 // ...given if "random.nextFloat() < probability", this - a draw that is always made -;
                                  // kTeleportRandomly: how far (TeleportRandomlyConsumeEffect.diameter)
    unsigned long long removes;   // kRemoveEffects: a bit an effect
    unsigned short sound;         // kPlaySound: a sound event
};
""")
    o.append(f"inline constexpr Consumed kConsumed[{max(len(consumed.rows), 1)}] = {{\n")
    for kind, first, count, probability, mask, sound, name in consumed.rows:
        o.append(f"    {{{kind}, {first}, {count}, {cfloat32(probability)}, 0x{mask:X}ull, {0 if sound is None else sound}}},  "
                 f"// {name.split(':', 1)[1]}\n")
    o.append(f"""}};
// DeathProtection, by item: what keeps its holder from dying, and gives it rows [first, first + count) of kConsumed for it.
struct DeathProtection {{
    unsigned short item, first;
    unsigned char count;
}};
inline constexpr DeathProtection kDeathProtection[{len(protections)}] = {{
""")
    for item, first, count, name in protections:
        o.append(f"    {{{item}, {first}, {count}}},  // {name.split(':', 1)[1]}\n")
    o.append("};\n")
    # Compostable: `layers` names a context_int_provider - one layer into an empty composter, else one by a
    # chance in a hundred (a weighted list of 1 and 0), or always one. A byte an item: the chance, 0 for what is
    # not compostable.
    compost = [0] * len(item_ids)
    for name in item_ids:
        c = components_of(name).get("minecraft:compostable")
        if c is None:
            continue
        if set(c) != {"layers"} or not isinstance(c["layers"], str):
            die(f"{name}: a compostable that is not the name of its layers")
        how = json.loads(vanilla.zip.read("data/minecraft/context_int_provider/" + c["layers"].split(":", 1)[1] + ".json"))
        if how == 1:
            compost[item_ids[name]] = 100
            continue
        empty = {"condition": {"type": "minecraft:match_block", "blocks": "minecraft:composter", "state": {"level": "0"}}, "value": 1}
        default = how.get("default", {})
        weights = {e["data"]: e["weight"] for e in default.get("distribution", [])}
        if how.get("type") != "minecraft:number_dispatcher" or how.get("cases") != [empty] or default.get("type") != "minecraft:weighted_list" \
                or set(weights) != {0, 1} or sum(weights.values()) != 100 or [e["data"] for e in default["distribution"]] != [1, 0]:
            die(f"{name}: its compostable layers ({c['layers']}) are not 'one into an empty composter, else one by a chance in a hundred'")
        compost[item_ids[name]] = weights[1]
    o.append("\n// Compostable.layers of an item's own components: the chance in a hundred that it adds a layer to a composter\n"
             "// that is not empty (an empty one always takes it; 100: always one) - 0 for what is not compostable.\n"
             f"inline constexpr unsigned char kCompostChance[{len(compost)}] = {{\n")
    for i in range(0, len(compost), 32):
        o.append("    " + ", ".join(map(str, compost[i:i + 32])) + ",\n")
    o.append("};\n")
    o.append("\n}  // namespace proto::gen::food\n")
    return "".join(o)
