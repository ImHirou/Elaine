# SPDX-License-Identifier: GPL-3.0-or-later
"""Mining: what a block asks of whoever breaks it, and what a tool answers.

Emitted files:
  mining.hpp          by block: its destroy time (BlockBehaviour.Properties.destroyTime) and whether it drops only
                      to the right tool (requiresCorrectToolForDrops); the hook of its class that a player's
                      breaking runs, where the server has a word for it. By item: its default TOOL component as
                      rows - the rules in their order, each over a set of blocks (a tag or a list, flattened into
                      bits by block id). Include through src/item/tool.hpp.
  loot.hpp            the loot table of every block, as rows: pools, entries, conditions, functions
                      (LootCompiler). server/items/loot.cpp only.
  trades.hpp          what merchants sell (gen_trades.py), whose functions are among those

Inputs: gamedata/states.json and blocks.json, items.json (`mcgen.py gamedata`), reports/item_components
(`mcgen.py reports`), the jar's block, item and enchantment tags, its loot tables and predicates.
"""
from __future__ import annotations

import json
import struct

import gen_game
import gen_trades
from mcgen import die

# The methods of a block's class that only a player's breaking runs (ServerPlayerGameMode: attack and
# getDestroyProgress as it starts, playerWillDestroy, destroy and playerDestroy as it ends, spawnAfterBreak with the
# drops). A block that can be in the world by the server's own doing - a placeable one - and whose class overrides
# one of them is either here, with what the server does for it, or stops the generator: a block is not mined by
# half of its class. The blocks an imported or a generated world holds of other classes are mined by Block's own
# rules (docs/architecture.md, "Mining").
MINED_HOOKS = ("attack", "getDestroyProgress", "playerWillDestroy", "destroy", "playerDestroy", "spawnAfterBreak")
BLOCK_BASES = ("Block", "BlockBehaviour")
HOOK_KINDS = ["kNone", "kIce", "kInfested", "kExperience", "kTurtleEgg"]
MINING_HOOKS = {
    # TntBlock.playerWillDestroy primes an unstable TNT: block_kind::kTnt, in Game::player_will_destroy.
    ("playerWillDestroy", "TntBlock"): "kNone",
    # DoorBlock.playerWillDestroy: a creative player's breaking of the upper half takes the lower one without a
    # drop (DoublePlantBlock.preventDropFromBottomPart): block_kind::kDoor, in Game::player_will_destroy.
    ("playerWillDestroy", "DoorBlock"): "kNone",
    # DoublePlantBlock.playerWillDestroy: the same - and for anybody else the drop falls there, while both halves
    # stand; playerDestroy then is Block's for air, which drops nothing (Game::destroy_block, by the block's kind).
    ("playerWillDestroy", "DoublePlantBlock"): "kNone",
    ("playerDestroy", "DoublePlantBlock"): "kNone",
    # AbstractBedBlock.playerWillDestroy: a creative player's breaking of the foot takes the head without a drop:
    # block_kind::kBed, in Game::player_will_destroy.
    ("playerWillDestroy", "AbstractBedBlock"): "kNone",
    # IceBlock.playerDestroy: water where the ice was, unless the tool keeps ice from melting.
    ("playerDestroy", "IceBlock"): "kIce",
    # InfestedBlock.spawnAfterBreak: a silverfish, unless the tool keeps it in.
    ("spawnAfterBreak", "InfestedBlock"): "kInfested",
    # DropExperienceBlock.spawnAfterBreak and the others that drop experience: how much is gen_experience's
    # (XP_BLOCKS, which stops at a class it does not know), the orbs Game::spawn_after_break's.
    ("spawnAfterBreak", "DropExperienceBlock"): "kExperience",
    ("spawnAfterBreak", "RedStoneOreBlock"): "kExperience",
    ("spawnAfterBreak", "SculkCatalystBlock"): "kExperience",
    ("spawnAfterBreak", "SculkSensorBlock"): "kExperience",
    ("spawnAfterBreak", "SculkShriekerBlock"): "kExperience",
    ("spawnAfterBreak", "SpawnerBlock"): "kExperience",
    # RedStoneOreBlock.attack: it lights up; DragonEggBlock.attack: it is somewhere else - by the block's kind,
    # where a player begins to break it (Game::attack_block).
    ("attack", "RedStoneOreBlock"): "kNone",
    # NoteBlock.attack: it plays (Game::attack_block). TripWireBlock.playerWillDestroy: shears in the hand disarm
    # it first (Game::player_will_destroy).
    ("attack", "NoteBlock"): "kNone",
    ("playerWillDestroy", "TripWireBlock"): "kNone",
    # ShulkerBoxBlock.playerWillDestroy: who gets no drop is left the box as an item all the same, if it holds
    # anything - else it is filled from its loot table, for the drop to carry (Game::player_will_destroy).
    ("playerWillDestroy", "ShulkerBoxBlock"): "kNone",
    # DecoratedPotBlock.playerWillDestroy: what #breaks_decorated_pots has in the hand cracks it first - unless an
    # enchantment of #prevents_decorated_pot_shattering is on it - and it drops as a cracked one (Game::player_will_destroy).
    ("playerWillDestroy", "DecoratedPotBlock"): "kNone",
    # PistonHeadBlock.playerWillDestroy: who gets no drop takes the base with the head, without one; MovingPistonBlock.
    # destroy: the base behind a block on its way goes with it (Game::player_will_destroy, Game::destroy_block).
    ("playerWillDestroy", "PistonHeadBlock"): "kNone",
    ("destroy", "MovingPistonBlock"): "kNone",
    ("attack", "DragonEggBlock"): "kNone",
    # BaseFireBlock.playerWillDestroy: a fire that is put out is heard (level event 1009), then Block's
    # (Game::player_will_destroy, by the block's kind).
    ("playerWillDestroy", "BaseFireBlock"): "kNone",
    # TurtleEggBlock.playerDestroy: Block's, then one egg fewer where the eggs were (decreaseEggs).
    ("playerDestroy", "TurtleEggBlock"): "kTurtleEgg",
    # BeehiveBlock.playerWillDestroy: who gets no drop is left the hive as an item all the same, with its bees and its
    # honey, if it holds either; playerDestroy: Block's, then the bees out - unless the tool keeps them in
    # (#prevents_bee_spawns_when_mining) - and the neighbours told (Game::player_will_destroy, Game::player_destroy).
    ("playerWillDestroy", "BeehiveBlock"): "kNone",
    ("playerDestroy", "BeehiveBlock"): "kNone",
    # CreakingHeartBlock.playerWillDestroy: the creaking it made dies of its player's hand, and they are given its experience
    # (Game::player_will_destroy).
    ("playerWillDestroy", "CreakingHeartBlock"): "kNone",
}
# Item classes that answer for themselves what the TOOL component answers for the rest.
#   DebugStickItem.canDestroyBlock: false, whoever holds it.
#   ShearsItem.mineBlock: wears on every block but fire, where Item.mineBlock asks for a destroy time.
ITEM_HOOKS = {("canDestroyBlock", "DebugStickItem"), ("mineBlock", "ShearsItem")}
ITEM_MINING_HOOKS = ("canDestroyBlock", "mineBlock", "getDestroySpeed", "isCorrectToolForDrops")


def _bits(members, words: int) -> str:
    out = [0] * words
    for i in members:
        out[i >> 6] |= 1 << (i & 63)
    return "{" + ", ".join(f"0x{w:X}ull" for w in out) + "}"


LEVEL_VALUES = ["kLinear", "kLevelsSquared", "kFraction"]
# EquipmentSlot by ordinal (its serialized names), and which of them each EquipmentSlotGroup takes - its
# predicate, read off the class: `hand` is the slots of type HAND, `armor` EquipmentSlot.isArmor (HUMANOID_ARMOR
# and ANIMAL_ARMOR).
EQUIPMENT_SLOTS = ["mainhand", "offhand", "feet", "legs", "chest", "head", "body", "saddle"]
SLOT_GROUPS = {"any": EQUIPMENT_SLOTS, "mainhand": ["mainhand"], "offhand": ["offhand"], "hand": ["mainhand", "offhand"],
               "feet": ["feet"], "legs": ["legs"], "chest": ["chest"], "head": ["head"],
               "armor": ["feet", "legs", "chest", "head", "body"], "body": ["body"], "saddle": ["saddle"]}
OPERATIONS = ["add_value", "add_multiplied_base", "add_multiplied_total"]   # AttributeModifier.Operation, by id
# EnchantmentValueEffect, of the kinds the tables hold: type -> (the table's word, the field its LevelBasedValue is in).
VALUE_EFFECTS = {"minecraft:set": ("kSet", "value"), "minecraft:add": ("kAdd", "value"), "minecraft:multiply": ("kMultiply", "factor")}


def level_value(v, where: str) -> tuple:
    """A LevelBasedValue as a row: (kind, a, b, c, d). kLinear: a + b * (level - 1) - a plain number is that with
    nothing a level. kLevelsSquared: level * level + a. kFraction: of two that are linear, a and b over c and d."""
    def linear(x) -> tuple[float, float]:
        if isinstance(x, (int, float)):
            return float(x), 0.0
        if isinstance(x, dict) and x.get("type") == "minecraft:linear" and set(x) == {"type", "base", "per_level_above_first"}:
            return float(x["base"]), float(x["per_level_above_first"])
        die(f"{where}: a level-based value {x} where the tables hold a linear one")

    if isinstance(v, dict) and v.get("type") == "minecraft:levels_squared" and set(v) == {"type", "added"}:
        return ("kLevelsSquared", float(v["added"]), 0.0, 0.0, 0.0)
    if isinstance(v, dict) and v.get("type") == "minecraft:fraction" and set(v) == {"type", "numerator", "denominator"}:
        return ("kFraction", *linear(v["numerator"]), *linear(v["denominator"]))
    return ("kLinear", *linear(v), 0.0, 0.0)


# Float.MAX_VALUE as the reports print it (what a sword does to bamboo): the nearest double is above the largest
# float, and the nearest float to the literal is that float again.
FLOAT_MAX = "3.4028235e+38"


def emit(hdr: str, vanilla, game: dict, static_regs: dict, components_of, placeable: set, flatten_tags, cfloat32,
         enchantments: list, version: str) -> dict:
    """`enchantments`: minecraft:enchantment in the order of the registry - a synchronized one, so the order of its files."""
    block_ids = {n: e["protocol_id"] for n, e in static_regs["minecraft:block"]["entries"].items()}

    def lit(x: float) -> str:
        return FLOAT_MAX + "f" if repr(float(x)) == FLOAT_MAX else cfloat32(x)
    item_ids = {n: e["protocol_id"] for n, e in static_regs["minecraft:item"]["entries"].items()}
    names = sorted(block_ids, key=block_ids.get)
    words = (len(names) + 63) // 64
    cols = game["states"]["columns"]
    block_tags = flatten_tags(vanilla.tags("block"), block_ids, "minecraft:block")

    # ---- blocks
    times, tool_only, hooks = [], set(), []
    for name in names:
        gb = game["blocks"][name]
        states = range(gb["first_state"], gb["first_state"] + gb["state_count"])
        speeds = {cols["destroy_speed"][s] for s in states}
        needs = {cols["requires_correct_tool"][s] for s in states}
        if len(speeds) != 1 or len(needs) != 1 or speeds != {gb["settings"]["destroyTime"]}:
            die(f"{name}: its destroy time or its need of a tool is not one for the whole block: {speeds}, {needs}")
        times.append(speeds.pop())
        if needs.pop():
            tool_only.add(block_ids[name])
        own = {(h, gb["hooks"][h]) for h in MINED_HOOKS if gb["hooks"].get(h, "Block") not in BLOCK_BASES}
        kinds = {MINING_HOOKS[o] for o in own if o in MINING_HOOKS} - {"kNone"}
        if name in placeable and (own - set(MINING_HOOKS) or len(kinds) > 1):
            die(f"{name}: placeable, and a player's breaking it runs {sorted(own - set(MINING_HOOKS)) or sorted(own)} - port "
                "the hook (gen_mining.MINING_HOOKS, server/blocks/mining.cpp) or say what it would take")
        hooks.append(kinds.pop() if kinds and not own - set(MINING_HOOKS) else "kNone")

    # ---- tools
    for name, it in game["items"].items():
        for h in ITEM_MINING_HOOKS:
            if it["hooks"].get(h, "Item") != "Item" and (h, it["hooks"][h]) not in ITEM_HOOKS:
                die(f"{name}: {it['hooks'][h]}.{h} answers for itself - server/blocks/mining.cpp goes by the TOOL component")
    sets: list[tuple[int, ...]] = []
    set_names: list[str] = []

    def block_set(spec, where: str) -> int:
        """A HolderSet<Block> as the codec reads it: `#tag`, one name, or a list of names."""
        if isinstance(spec, str) and spec.startswith("#"):
            tag = spec[1:] if ":" in spec else "minecraft:" + spec[1:]
            if tag not in block_tags:
                die(f"{where}: #{tag} is no block tag of the jar")
            members, label = tuple(sorted(block_tags[tag])), spec
        else:
            listed = [spec] if isinstance(spec, str) else spec
            if any(n not in block_ids for n in listed):
                die(f"{where}: {listed} names a block that is none")
            members, label = tuple(sorted(block_ids[n] for n in listed)), ", ".join(n.split(":", 1)[1] for n in listed)
        if members not in sets:
            sets.append(members)
            set_names.append(label)
        return sets.index(members)

    fire = block_set("#minecraft:fire", "ShearsItem.mineBlock")
    # IceBlock.playerDestroy: what ice over it turns to water - a tag, or anything BlockState.liquid() says yes for.
    melts_over = block_set("#minecraft:ice_melts_when_destroyed_above", "IceBlock.playerDestroy")
    liquid = set()
    for name in names:
        gb = game["blocks"][name]
        of_states = {cols["liquid"][s] for s in range(gb["first_state"], gb["first_state"] + gb["state_count"])}
        if len(of_states) != 1:
            die(f"{name}: BlockState.liquid() is not one answer for the whole block")
        if of_states.pop():
            liquid.add(name)
    liquids = block_set(sorted(liquid), "BlockState.liquid")
    # EnchantmentHelper.hasTag(tool, ...): the enchantments that keep a block's own hook from running.
    enchantment_ids = {name: i for i, name in enumerate(enchantments)}
    enchantment_tags = flatten_tags(vanilla.tags("enchantment"), enchantment_ids, "minecraft:enchantment")

    def enchantment_tag(tag: str) -> str:
        if f"minecraft:{tag}" not in enchantment_tags:
            die(f"enchantment tag #{tag} is missing: re-read the class that asks for it")
        return ", ".join(map(str, sorted(enchantment_tags[f"minecraft:{tag}"])))
    tools: list[tuple] = [((), 1.0, 0, True, False, "no TOOL component")]
    tool_of = [0] * len(item_ids)
    for name in sorted(item_ids, key=item_ids.get):
        tool = components_of(name).get("minecraft:tool")
        if tool is None:
            continue
        if set(tool) - {"rules", "default_mining_speed", "damage_per_block", "can_destroy_blocks_in_creative"}:
            die(f"{name}: its TOOL component has fields the tables have no column for: {sorted(tool)}")
        own = []
        for rule in tool.get("rules", []):
            if set(rule) - {"blocks", "speed", "correct_for_drops"}:
                die(f"{name}: a tool rule with fields the tables have no column for: {sorted(rule)}")
            speed = rule.get("speed")
            if speed is not None and not speed > 0:
                die(f"{name}: a tool rule with a speed that is not positive")  # ExtraCodecs.POSITIVE_FLOAT
            correct = rule.get("correct_for_drops")
            own.append((block_set(rule["blocks"], name), -1 if correct is None else int(correct), speed))
        damage = tool.get("damage_per_block", 1)
        if not 0 <= damage <= 255:
            die(f"{name}: damage_per_block {damage}")
        wears_always = game["items"][name]["hooks"].get("mineBlock") == "ShearsItem"
        row = (tuple(own), tool.get("default_mining_speed", 1.0), damage, tool.get("can_destroy_blocks_in_creative", True),
               wears_always, name.split(":", 1)[1])
        same = next((i for i, t in enumerate(tools) if t[:5] == row[:5]), None)
        if same is None:
            tools.append(row)
            same = len(tools) - 1
        tool_of[item_ids[name]] = same
    if len(tools) > 255 or len(sets) > 255:
        die("more than 255 tools or sets of blocks: widen gen::mining")
    never = sorted(item_ids[n] for n, it in game["items"].items() if it["hooks"].get("canDestroyBlock") == "DebugStickItem")

    # ---- wear: the enchantments' ITEM_DAMAGE effects (EnchantmentHelper.processDurabilityChange). Each is a
    # RemoveBinomial - so many of the points of wear are let off, each at a chance by level - for the items its
    # requirement names, or for all but those.
    item_tags = flatten_tags(vanilla.tags("item"), item_ids, "minecraft:item")
    # ---- DecoratedPotBlock.playerWillDestroy: #breaks_decorated_pots in the hand, less #prevents_decorated_pot_shattering on it.
    if "minecraft:breaks_decorated_pots" not in item_tags or "minecraft:prevents_decorated_pot_shattering" not in enchantment_tags:
        die("gen_mining: #breaks_decorated_pots or #prevents_decorated_pot_shattering is gone: read DecoratedPotBlock.playerWillDestroy")
    pot_breakers = sorted(item_tags["minecraft:breaks_decorated_pots"])
    pot_keepers = sorted(enchantment_tags["minecraft:prevents_decorated_pot_shattering"])
    wear, wear_items = [], []
    for name in enchantments:
        e = json.loads(vanilla.zip.read(f"data/minecraft/enchantment/{name.split(':', 1)[1]}.json"))
        for effect in e.get("effects", {}).get("minecraft:item_damage", []):
            where = f"{name}, item_damage"
            if set(effect) - {"effect", "requirements"} or effect["effect"].get("type") != "minecraft:remove_binomial" or set(
                    effect["effect"]) != {"type", "chance"}:
                die(f"{where}: an effect that is not a RemoveBinomial: {effect}")
            req, inverted = effect.get("requirements"), False
            if req is not None and req.get("type") == "minecraft:inverted" and set(req) == {"type", "term"}:
                req, inverted = req["term"], True
            members: list[int] = []
            if req is not None:
                items = req.get("predicate", {}).get("items")
                if req.get("type") != "minecraft:match_tool" or set(req) != {"type", "predicate"} or set(req["predicate"]) != {
                        "items"} or not isinstance(items, str) or not items.startswith("#") or items[1:] not in item_tags:
                    die(f"{where}: a requirement that is not 'the item is in this tag', or not: {req}")
                members = sorted(item_tags[items[1:]])
            wear.append((enchantment_ids[name], len(wear_items), len(members), inverted or req is None,
                         level_value(effect["effect"]["chance"], where), name.split(":", 1)[1]))
            wear_items += members

    # ---- the enchantments' ATTRIBUTES effects (EnchantmentHelper.forEachModifier): a modifier on an attribute of
    # whoever holds or wears the stack, in the slots the enchantment is for.
    slots_enum = [c["name"].lower() for c in game["enums"]["net.minecraft.world.entity.EquipmentSlot"]]
    groups_enum = {c["name"].lower() for c in game["enums"]["net.minecraft.world.entity.EquipmentSlotGroup"]}
    if slots_enum != EQUIPMENT_SLOTS or groups_enum != set(SLOT_GROUPS):
        die(f"EquipmentSlot is {slots_enum} and EquipmentSlotGroup {sorted(groups_enum)}: gen_mining.SLOT_GROUPS is of others")
    attribute_ids = {n: e["protocol_id"] for n, e in static_regs["minecraft:attribute"]["entries"].items()}
    gives = []
    for name in enchantments:
        e = json.loads(vanilla.zip.read(f"data/minecraft/enchantment/{name.split(':', 1)[1]}.json"))
        mask = 0
        for group in e["slots"]:
            if group not in SLOT_GROUPS:
                die(f"{name}: a slot group {group}")
            mask |= sum(1 << EQUIPMENT_SLOTS.index(s) for s in SLOT_GROUPS[group])
        for effect in e.get("effects", {}).get("minecraft:attributes", []):
            if set(effect) != {"amount", "attribute", "id", "operation"} or effect["attribute"] not in attribute_ids or effect[
                    "operation"] not in OPERATIONS or ":" not in effect["id"]:
                die(f"{name}: an attribute effect the tables have no columns for: {effect}")
            gives.append((enchantment_ids[name], attribute_ids[effect["attribute"]], OPERATIONS.index(effect["operation"]), mask,
                          level_value(effect["amount"], f"{name}, attributes"), effect["id"]))

    # ---- the enchantments' BLOCK_EXPERIENCE and REPAIR_WITH_XP effects (EnchantmentHelper.processBlockExperience,
    # modifyDurabilityToRepairFromXp): an EnchantmentValueEffect each, with no requirement - what a broken
    # block's experience and an orb's points come to for the stack. MOB_EXPERIENCE: no enchantment has one.
    def value_effects(component: str) -> list[tuple]:
        out = []
        for name in enchantments:
            e = json.loads(vanilla.zip.read(f"data/minecraft/enchantment/{name.split(':', 1)[1]}.json"))
            mask = sum(1 << EQUIPMENT_SLOTS.index(s) for group in e["slots"] for s in SLOT_GROUPS[group])
            for effect in e.get("effects", {}).get(component, []):
                where = f"{name}, {component}"
                value = effect.get("effect", {})
                kind = value.get("type")
                if set(effect) != {"effect"} or kind not in VALUE_EFFECTS or set(value) != {"type", VALUE_EFFECTS[kind][1]}:
                    die(f"{where}: an effect the tables have no columns for (a requirement, or a value that is not "
                        f"set, add or multiply): {effect}")
                out.append((enchantment_ids[name], VALUE_EFFECTS[kind][0], mask, level_value(value[VALUE_EFFECTS[kind][1]], where),
                            name.split(":", 1)[1]))
        return out
    block_xp, repair_xp = value_effects("minecraft:block_experience"), value_effects("minecraft:repair_with_xp")
    if not block_xp or not repair_xp or value_effects("minecraft:mob_experience"):
        die("no enchantment changes a block's experience or repairs with it any more, or one changes a mob's: "
            "read EnchantmentHelper.processBlockExperience / processMobExperience / modifyDurabilityToRepairFromXp again")

    def value_row(v: tuple) -> str:
        return f"{{level_value::{v[0]}, {cfloat32(v[1])}, {cfloat32(v[2])}, {cfloat32(v[3])}, {cfloat32(v[4])}}}"

    o = [hdr, """
#include <string_view>

// What mining goes by: a block's destroy time and need of a tool, an item's default TOOL component.
// Source: gamedata (mcgen gamedata), reports/item_components, the jar's block tags.
namespace proto::gen::mining {

"""]
    o.append(f"inline constexpr unsigned kBlocks = {len(names)};\ninline constexpr unsigned kBlockWords = {words};\n\n"
             "// BlockBehaviour.Properties.destroyTime, by block id; -1: nobody breaks it.\n"
             f"inline constexpr float kDestroyTime[kBlocks] = {{\n")
    for k in range(0, len(times), 12):
        o.append("    " + ", ".join(cfloat32(x) for x in times[k:k + 12]) + ",\n")
    o.append("};\n// requiresCorrectToolForDrops, a bit a block.\n"
             f"inline constexpr unsigned long long kRequiresTool[kBlockWords] = {_bits(tool_only, words)};\n\n"
             "// The items of #breaks_decorated_pots: in the hand that breaks a decorated pot they crack it - but under an\n"
             "// enchantment of #prevents_decorated_pot_shattering.\n"
             f"inline constexpr unsigned short kPotBreakers[{len(pot_breakers)}] = {{{', '.join(map(str, pot_breakers))}}};\n"
             f"inline constexpr unsigned short kPotKeepers[{len(pot_keepers)}] = {{{', '.join(map(str, pot_keepers))}}};\n\n"
             "// What a player's breaking a block runs of its class (gen_mining.MINING_HOOKS).\nnamespace hook {\n")
    for i, kind in enumerate(HOOK_KINDS):
        o.append(f"inline constexpr unsigned char {kind} = {i};\n")
    o.append("}  // namespace hook\ninline constexpr unsigned char kHook[kBlocks] = {\n")
    for k in range(0, len(hooks), 16):
        o.append("    " + ", ".join(f"hook::{h}" for h in hooks[k:k + 16]) + ",\n")
    o.append("};\n\n// The sets of blocks the rules of tools name, a bit a block.\n"
             f"inline constexpr unsigned long long kBlockSets[{len(sets)}][kBlockWords] = {{\n")
    for members, label in zip(sets, set_names):
        o.append(f"    {_bits(members, words)},  // {label}\n")
    o.append(f"}};\ninline constexpr unsigned kFireSet = {fire};  // #minecraft:fire: what shears do not wear on\n"
             f"inline constexpr unsigned kIceMeltsOverSet = {melts_over};  // #minecraft:ice_melts_when_destroyed_above\n"
             f"inline constexpr unsigned kLiquidSet = {liquids};  // BlockState.liquid()\n"
             "// Enchantment tags a block's hook asks the tool for (EnchantmentHelper.hasTag), as enchantment ids.\n"
             f"inline constexpr unsigned short kPreventsIceMelting[] = {{{enchantment_tag('prevents_ice_melting')}}};\n"
             f"inline constexpr unsigned short kPreventsInfestedSpawns[] = {{{enchantment_tag('prevents_infested_spawns')}}};\n"
             f"inline constexpr unsigned short kPreventsBeeSpawns[] = {{{enchantment_tag('prevents_bee_spawns_when_mining')}}};\n\n"
             "// Tool.Rule: `speed` 0 and `correct` -1 are a rule that does not say.\n"
             "struct Rule {\n    unsigned char set;\n    signed char correct;\n    float speed;\n};\n"
             "// Tool, and what the item's class adds: ShearsItem.mineBlock wears on anything but fire.\n"
             "struct Tool {\n    unsigned short first_rule;\n    unsigned char rules, damage_per_block;\n"
             "    bool destroys_in_creative, wears_on_any;\n    float default_speed;\n};\n")
    o.append(f"inline constexpr Rule kRules[{max(sum(len(t[0]) for t in tools), 1)}] = {{\n")
    firsts = []
    at = 0
    for t in tools:
        firsts.append(at)
        for s, correct, speed in t[0]:
            o.append(f"    {{{s}, {correct}, {lit(speed) if speed is not None else '0.0f'}}},  // {t[5]}: {set_names[s]}\n")
            at += 1
    o.append(f"}};\n// [0]: an item without the component.\ninline constexpr Tool kTools[{len(tools)}] = {{\n")
    for t, f in zip(tools, firsts):
        o.append(f"    {{{f}, {len(t[0])}, {t[2]}, {'true' if t[3] else 'false'}, {'true' if t[4] else 'false'}, "
                 f"{cfloat32(t[1])}}},  // {t[5]}\n")
    o.append(f"}};\n// The tool of an item's default components, by item id.\ninline constexpr unsigned char kToolOf[{len(tool_of)}] = {{\n")
    for k in range(0, len(tool_of), 32):
        o.append("    " + ", ".join(map(str, tool_of[k:k + 32])) + ",\n")
    o.append("};\n// Items whose class says no to Item.canDestroyBlock, whoever holds them (DebugStickItem).\n"
             f"inline constexpr unsigned short kNeverDestroys[{len(never)}] = {{{', '.join(map(str, never))}}};\n\n"
             "// LevelBasedValue (gen_mining.level_value).\nnamespace level_value {\n")
    o.extend(f"inline constexpr unsigned char {k} = {i};\n" for i, k in enumerate(LEVEL_VALUES))
    o.append("}  // namespace level_value\nstruct LevelValue {\n    unsigned char kind;\n    float a, b, c, d;\n};\n"
             "// The enchantments' ITEM_DAMAGE effects, RemoveBinomial each: of the points a stack is to wear by, each is\n"
             "// let off at `chance` (by the enchantment's level) - if the item is one of kWearItems[first_item .. +items),\n"
             "// or, `inverted`, if it is none of them (no items, inverted: any).\n"
             "struct Wear {\n    unsigned short enchantment, first_item, items;\n    bool inverted;\n    LevelValue chance;\n};\n"
             f"inline constexpr Wear kWear[{max(len(wear), 1)}] = {{\n")
    for enchantment, first_item, n, inverted, chance, label in wear:
        o.append(f"    {{{enchantment}, {first_item}, {n}, {'true' if inverted else 'false'}, {value_row(chance)}}},  // {label}\n")
    o.append(f"}};\ninline constexpr unsigned kWearCount = {len(wear)};\n"
             f"inline constexpr unsigned short kWearItems[{max(len(wear_items), 1)}] = {{{', '.join(map(str, wear_items))}}};\n\n"
             "// The enchantments' ATTRIBUTES effects: who holds or wears a stack with `enchantment` in one of `slots` (a bit\n"
             "// an EquipmentSlot) has a modifier of `amount` (by level) on `attribute` - its id is `id`, a slash and the\n"
             "// slot's name (EnchantmentAttributeEffect.idForSlot).\n"
             "struct Gives {\n    unsigned short enchantment;\n    unsigned char attribute, operation;\n"
             "    unsigned short slots;\n    LevelValue amount;\n    std::string_view id;\n};\n"
             f"inline constexpr Gives kGives[{max(len(gives), 1)}] = {{\n")
    for enchantment, attribute, operation, mask, amount, ident in gives:
        o.append(f"    {{{enchantment}, {attribute}, {operation}, 0x{mask:02X}, {value_row(amount)}, \"{ident}\"}},\n")
    o.append(f"}};\ninline constexpr unsigned kGivesCount = {len(gives)};\n"
             "// EnchantmentValueEffect (SetValue, AddValue, MultiplyValue): what a number becomes for a stack with\n"
             "// `enchantment` - in one of `slots`, where a slot is asked about.\nnamespace value_effect {\n")
    o.extend(f"inline constexpr unsigned char {k} = {i};\n" for i, (k, _) in enumerate(VALUE_EFFECTS.values()))
    o.append("}  // namespace value_effect\nstruct Value {\n    unsigned short enchantment;\n    unsigned char op;\n"
             "    unsigned short slots;\n    LevelValue value;\n};\n")
    for table, label, what in ((block_xp, "kBlockExperience", "BLOCK_EXPERIENCE: the experience of a block the stack broke"),
                               (repair_xp, "kRepairWithXp", "REPAIR_WITH_XP: the durability an orb's points give the stack back")):
        o.append(f"// {what}\ninline constexpr Value {label}[{len(table)}] = {{\n")
        for enchantment, op, mask, value, name in table:
            o.append(f"    {{{enchantment}, value_effect::{op}, 0x{mask:02X}, {value_row(value)}}},  // {name}\n")
        o.append("};\n")
    o.append(f"inline constexpr std::string_view kSlotNames[{len(EQUIPMENT_SLOTS)}] = {{" +
             ", ".join(f'"{s}"' for s in EQUIPMENT_SLOTS) + "};  // EquipmentSlot.getSerializedName, by ordinal\n\n"
             "}  // namespace proto::gen::mining\n")
    entity_ids = {n: e["protocol_id"] for n, e in static_regs["minecraft:entity_type"]["entries"].items()}
    damage_ids = {n: i for i, n in enumerate(vanilla.entries("damage_type"))}
    loot = LootCompiler(vanilla, game, block_ids, item_ids, flatten_tags(vanilla.tags("item"), item_ids, "minecraft:item"),
                        enchantments, enchantment_tags, entity_ids,
                        flatten_tags(vanilla.tags("entity_type"), entity_ids, "minecraft:entity_type"),
                        sorted(flatten_tags(vanilla.tags("damage_type"), damage_ids, "minecraft:damage_type")),   # (gen_damage's kTag* bits)
                        {n: e["protocol_id"] for n, e in static_regs["minecraft:potion"]["entries"].items()}, components_of, static_regs)
    tables = [loot.table(name, game["blocks"][name].get("loot_table")) for name in names]
    block_most = max(loot.most.values())
    # EntityType.getDefaultLootTable, by entity type id
    types = {t["name"]: t for t in game["entities"]["types"]}
    entity_tables = [loot.entity_table(types[name].get("loot_table")) for name in sorted(entity_ids, key=entity_ids.get)]
    interact = {k: loot.interact_table(name) for k, name in gen_game.INTERACT_TABLES.items()}
    interact.update({k: loot.mob_table(name, kind) for k, (name, kind) in MOB_TABLES.items()})
    entity_most = max(loot.most.values())
    chests = loot.chest_tables()
    equipment = loot.equipment_tables()
    trades = gen_trades.emit(hdr, version, loot, static_regs, cfloat32)      # (first: its functions are rows of loot.hpp)
    return {"mining.hpp": "".join(o), "trades.hpp": trades,
            "loot.hpp": loot.emit(hdr, tables, entity_tables, block_most, entity_most, cfloat32, interact, chests, equipment, item_ids)}


# ----------------------------------------------------------------------------- loot

# LootItemFunctions that copy what a block entity holds onto the stack it drops as. The game's own block
# entities have a name to give (CopyComponentsFunction with minecraft:custom_name alone: every container that
# is ported); these are of block entities the game keeps as a tag it does not read - a nest with its bees -
# and a block of theirs drops as a plain stack (docs/architecture.md, "Mining"). A set that is not
# here stops the generator.
UNREAD_COPIES: list = []
# ...and the sets of block entities the game reads (Game::block_entity_component): the components named go onto
# the stack, each that the block entity has (kCopyComponents).
READ_COPIES = [
    ["minecraft:pot_decorations"],                                                                     # the decorated pot
    ["minecraft:custom_name", "minecraft:item_name", "minecraft:tooltip_display", "minecraft:banner_patterns",
     "minecraft:rarity"],                                                                              # banners
    ["minecraft:custom_name", "minecraft:container", "minecraft:lock", "minecraft:container_loot"],   # shulker boxes
    ["minecraft:profile", "minecraft:note_block_sound", "minecraft:custom_name"],                      # the player head
    ["minecraft:bees"],                                                                                # bee nests, beehives
]
# ...and CopyBlockState, which writes properties of the block into the stack's BLOCK_STATE: of blocks whose
# class is not ported, by property.
UNREAD_STATES: set = set()
# ...and of the ones that are: the property goes into the stack's BLOCK_STATE as the state has it (kCopyState).
READ_STATES = {"copper_golem_pose", "honey_level"}
# LootPoolEntries that are made by the block entity (DynamicLoot): the sherds of a decorated pot - a drop that is
# marked (loot::Drop::dynamic), which Game::block_drops makes of the pot (server/blocks/decorated_pots.cpp).
READ_DYNAMIC = {"minecraft:sherds"}

COND_KINDS = ["kAllOf", "kAnyOf", "kInverted", "kSurvivesExplosion", "kMatchBlock", "kMatchTool", "kTableBonus",
              "kRandomChance", "kLocationCheck", "kEntity",
              # ...and what the tables of entities ask: of the one that died, of who killed it and with what
              "kKilledByPlayer", "kChanceEnchanted", "kEntityType", "kEntityVehicle", "kEntityFlag", "kRaider", "kSlimeSize", "kSheep",
              "kFrogVariant", "kVariant", "kMainhandEnchanted", "kDamageTag",
              # ...and a container's: of the place it stands at
              "kBiome",
              # ...and what is fished: of the hook it bit
              "kOpenWater"]
FUNC_KINDS = ["kSetCount", "kApplyBonus", "kLimitCount", "kExplosionDecay", "kCopyName", "kCopyUnread",
              "kLootingBonus", "kSmelt", "kSetPotion", "kOminousAmplifier",
              # ...and what the tables of containers shape a stack with
              "kSetDamage", "kEnchantRandomly", "kEnchantWithLevels", "kSetEnchantment", "kSetStewEffect", "kSetInstrument",
              "kSetName", "kFiltered", "kDiscard", "kExplorationMap",
              "kCopyComponents", "kCopyState",
              # ...and those of what a mob is made wearing
              "kSetComponent",
              # ...and those of what a merchant sells (gen_trades.py)
              "kSetRandomPotion", "kSetRandomDyes"]
# What a FilteredFunction asks of a stack - besides whether it is of one item -, by the component predicate that says so: "{}" of
# a component that it has one, "[{}]" of enchantments that there are any (EnchantmentPredicate of any enchantment at any level).
FILTERS = {"minecraft:map_id": ("kMapId", {}), "minecraft:dyed_color": ("kDyedColor", {}),
           "minecraft:enchantments": ("kEnchantments", [{}]), "minecraft:stored_enchantments": ("kStoredEnchantments", [{}])}
# SetNameFunction.Target, by the name a table says it by: the component the name becomes.
NAME_TARGETS = {"item_name": "minecraft:item_name", "custom_name": "minecraft:custom_name"}
# The types a table that another names may be of, by the type of the table that names it.
NESTED_TYPES = {"minecraft:entity": ("minecraft:entity", "minecraft:fishing"),     # (a guardian gives what is fished: a table of fish)
                "minecraft:chest": ("minecraft:chest",),
                "minecraft:equipment": ("minecraft:equipment",)}
# The tables the game's code names for what a mob gives while it lives (BuiltInLootTables: LivingEntity.
# dropFromShearingLootTable, dropFromGiftLootTable) - and for what it gives to who killed it (Creeper.killedEntity:
# CHARGED_CREEPER, the head) - by the constant server/items/loot.hpp has them under: the table and its type - which is
# the type of a table it names, too.
MOB_TABLES = {"kShearSheep": ("minecraft:shearing/sheep", "minecraft:shearing"),
              "kShearMooshroom": ("minecraft:shearing/mooshroom", "minecraft:shearing"),
              "kShearBogged": ("minecraft:shearing/bogged", "minecraft:shearing"),
              "kShearSnowGolem": ("minecraft:shearing/snow_golem", "minecraft:shearing"),
              "kChickenLay": ("minecraft:gameplay/chicken_lay", "minecraft:gift"),
              "kArmadilloShed": ("minecraft:gameplay/armadillo_shed", "minecraft:gift"),
              "kArmadilloBrush": ("minecraft:brush/armadillo", "minecraft:entity_interact"),
              "kChargedCreeper": ("minecraft:charged_creeper/root", "minecraft:entity"),
              "kSnifferDigging": ("minecraft:gameplay/sniffer_digging", "minecraft:gift"),
              "kCatMorningGift": ("minecraft:gameplay/cat_morning_gift", "minecraft:gift"),
              "kPandaSneeze": ("minecraft:gameplay/panda_sneeze", "minecraft:gift"),
              "kTurtleGrow": ("minecraft:gameplay/turtle_grow", "minecraft:gift"),
              "kPiglinBartering": ("minecraft:gameplay/piglin_bartering", "minecraft:barter")}
# ...and what a fishing rod draws out of the water (FishingHook.retrieve: BuiltInLootTables.FISHING), whose three tables name no
# mob, and which has a quality by which luck weighs them.
MOB_TABLES["kFishing"] = ("minecraft:gameplay/fishing", "minecraft:fishing")
# ...and what a villager gives a hero of its village (GiveGiftToHero): by its trade, of one that has none, of a young one.
MOB_TABLES |= {f"kGift{who.capitalize()}": (f"minecraft:gameplay/hero_of_the_village/{who}_gift", "minecraft:gift") for who in (
    "armorer", "baby", "butcher", "cartographer", "cleric", "farmer", "fisherman", "fletcher", "leatherworker", "librarian", "mason",
    "shepherd", "toolsmith", "unemployed", "weaponsmith")}
# The tables a block entity names and is filled from: a container's, and what a brush brings out of a
# BrushableBlock (LootContextParamSets.ARCHAEOLOGY: one stack, of a table that asks nothing).
CONTAINER_TYPES = ("minecraft:chest", "minecraft:archaeology")
# ...and what a SpawnData names for what it makes to wear (EquipmentTable: LootContextParamSets.EQUIPMENT).
EQUIPMENT_TYPE = "minecraft:equipment"
# The components a table sets by itself (SetComponentsFunction), each as the tag its codec reads.
SET_COMPONENTS = {"minecraft:trim"}
# LootContext.EntityTarget, by the name a table says it by; DamageSourcePredicate's source_entity and direct_entity are
# the second and the third.
WHO = {"this": 0, "attacker": 1, "direct_attacker": 2}
ENTITY_FLAGS = ["is_on_fire", "is_baby"]                # EntityFlagsPredicate, of what a table asks
DYES = ["white", "orange", "magenta", "light_blue", "yellow", "lime", "pink", "gray", "light_gray", "cyan", "purple", "blue",
        "brown", "green", "red", "black"]               # DyeColor, by id
FROGS = ["minecraft:temperate", "minecraft:warm", "minecraft:cold"]   # FrogVariants; the first is what a frog is made as
ANY = 0xFFFF
NUMBER_KINDS = ["kConstant", "kUniform", "kBinomial"]
FORMULAS = {"minecraft:ore_drops": "kOreDrops", "minecraft:uniform_bonus_count": "kUniformBonus",
            "minecraft:binomial_with_bonus_count": "kBinomialBonus"}
ENTRY_KINDS = ["kItem", "kAlternatives", "kDynamic", "kEmpty", "kTable", "kTagItems"]
NONE = 0xFFFF


def flatten_ordered(raw: dict, ids: dict, spec: str, where: str) -> list:
    """What a HolderSet written as `#tag` holds, in its order: the tag's file, a tag it names in that tag's place,
    and nothing twice (TagLoader builds a tag of its entries in their order; a HolderSet.Named is that list)."""
    out: list = []

    def add(tag: str, trail: tuple) -> None:
        tag = tag if ":" in tag else "minecraft:" + tag
        if tag not in raw or tag in trail:
            die(f"{where}: #{tag} is no tag of the jar (or names itself)")
        for v in raw[tag]:
            if isinstance(v, dict):
                die(f"{where}: #{tag} has an entry that may be missing: {v}")
            if v.startswith("#"):
                add(v[1:], trail + (tag,))
            elif v not in ids:
                die(f"{where}: #{tag} names {v}, which the registry does not have")
            elif ids[v] not in out:
                out.append(ids[v])
    if not spec.startswith("#"):
        die(f"{where}: {spec} is no tag")
    add(spec[1:], ())
    return out


class LootCompiler:
    """The jar's loot tables of blocks as rows a small evaluator runs (server/items/loot.cpp): pools, entries,
    conditions and functions keep their names and their order - which is the order the draws are made in -
    and every one of them is a kind the evaluator has a case for. Anything else stops the generator."""

    def __init__(self, vanilla, game: dict, block_ids: dict, item_ids: dict, item_tags: dict, enchantments: list,
                 enchantment_tags: dict, entity_ids: dict, entity_tags: dict, damage_tags: list, potion_ids: dict,
                 components_of=None, static_regs: dict | None = None):
        self.vanilla, self.game, self.block_ids, self.item_ids, self.item_tags = vanilla, game, block_ids, item_ids, item_tags
        self.components_of, self.static_regs = components_of, static_regs or {}
        self.nested = NESTED_TYPES["minecraft:entity"]
        self.lists, self.stews, self.maps, self.names, self.name_bytes, self.instruments = [], [], [], [], bytearray(), []
        self.enchantment_ids = {name: i for i, name in enumerate(enchantments)}
        self.enchantment_tags, self.entity_ids, self.entity_tags = enchantment_tags, entity_ids, entity_tags
        self.damage_tags, self.potion_ids = damage_tags, potion_ids
        self.table_ids: dict[str, int] = {}     # the tables of entities, by name: one that names another is compiled once
        self.most: dict[int, int] = {0: 0}      # the most stacks a table can make, by its row
        self.conds, self.funcs, self.entries, self.pools, self.tables = [], [], [], [], [(0, 0, 0, 0)]
        self.refs, self.floats, self.item_sets, self.set_items, self.enchanted = [], [], [], [], []
        self.block = ""
        self.where = ""
        self.widest = 1

    # ---- small things
    def read(self, kind: str, name: str):
        path = f"data/minecraft/{kind}/{name.split(':', 1)[1]}.json"
        if path not in self.vanilla.names:
            die(f"{self.where}: {path} is not in the jar")
        return json.loads(self.vanilla.zip.read(path))

    def keys(self, obj: dict, allowed: set, what: str) -> None:
        if set(obj) - allowed:
            die(f"{self.where}: {what} with {sorted(set(obj) - allowed)}, which server/items/loot.cpp has no word for")

    def intern(self, rows: list, row: tuple) -> int:
        if row not in rows:
            rows.append(row)
        if len(rows) >= NONE:
            die("more loot rows than 16 bits name")
        return rows.index(row)

    def run(self, rows: list, items: list) -> int:
        """Where `items` stand in a row in `rows`: an earlier place if there is one."""
        n = len(items)
        for at in range(len(rows) - n + 1):
            if rows[at:at + n] == items:
                return at
        rows.extend(items)
        return len(rows) - n

    def number(self, x: float) -> int:
        return self.run(self.floats, [float(x)])

    def enchantment(self, name: str) -> int:
        if name not in self.enchantment_ids:
            die(f"{self.where}: {name} is no enchantment of the jar")
        return self.enchantment_ids[name]

    def state_test(self, block: str, state: dict) -> int:
        """BlockPredicate's StatePropertiesPredicate over one block: the cond that holds for a state of it."""
        tests = []
        for prop, value in state.items():
            p = next((p for p in self.game["blocks"][block]["properties"] if p["name"] == prop), None)
            if p is None or not isinstance(value, str) or value not in p["values"]:
                die(f"{self.where}: {block} has no property {prop} that can be {value!r}")
            tests.append(self.intern(self.conds, ("kMatchBlock", 0, p["stride"], len(p["values"]), p["values"].index(value))))
        if len(tests) == 1:
            return tests[0]
        return self.intern(self.conds, ("kAllOf", len(tests), self.run(self.refs, tests), 0, 0))

    # ---- conditions
    def cond(self, c) -> int:
        if c is None:
            return NONE
        if isinstance(c, list):  # a list is all of them (LootItemCondition's codec)
            terms = [self.cond(t) for t in c]
            return terms[0] if len(terms) == 1 else self.intern(self.conds, ("kAllOf", len(terms), self.run(self.refs, terms), 0, 0))
        if isinstance(c, str):   # a predicate file by name
            return self.cond(self.read("predicate", c))
        kind = c.get("type") or c.get("condition")
        if kind in ("minecraft:all_of", "minecraft:any_of"):
            self.keys(c, {"type", "terms"}, kind)
            terms = [self.cond(t) for t in c["terms"]]
            return self.intern(self.conds, ("kAllOf" if kind.endswith("all_of") else "kAnyOf", len(terms), self.run(self.refs, terms), 0, 0))
        if kind == "minecraft:inverted":
            self.keys(c, {"type", "term"}, kind)
            return self.intern(self.conds, ("kInverted", 0, self.cond(c["term"]), 0, 0))
        if kind == "minecraft:survives_explosion":
            self.keys(c, {"type"}, kind)
            return self.intern(self.conds, ("kSurvivesExplosion", 0, 0, 0, 0))
        if kind == "minecraft:match_block":
            # MatchBlock asks about the block that drops; every table asks about its own.
            self.keys(c, {"type", "blocks", "state"}, kind)
            if not self.block or c["blocks"] != self.block:
                die(f"{self.where}: match_block of {c['blocks']} - a table is compiled for the block it is of")
            return self.state_test(self.block, c["state"])
        if kind == "minecraft:match_tool":
            self.keys(c, {"type", "predicate"}, kind)
            p = c["predicate"]
            self.keys(p, {"items", "predicates"}, "an item predicate")
            self.keys(p.get("predicates", {}), {"minecraft:enchantments"}, "an item predicate")
            items = NONE
            if "items" in p:
                spec = p["items"]
                if isinstance(spec, str) and spec.startswith("#"):
                    tag = spec[1:] if ":" in spec else "minecraft:" + spec[1:]
                    if tag not in self.item_tags:
                        die(f"{self.where}: #{tag} is no item tag of the jar")
                    members = sorted(self.item_tags[tag])
                else:
                    members = sorted(self.item_ids[n] for n in ([spec] if isinstance(spec, str) else spec))
                items = self.intern(self.item_sets, (self.run(self.set_items, members), len(members)))
            wanted = []
            for e in p.get("predicates", {}).get("minecraft:enchantments", []):
                # EnchantmentPredicate: one enchantment, at a level from `min` up.
                self.keys(e, {"enchantments", "levels"}, "an enchantment predicate")
                levels = e.get("levels", {})
                if not isinstance(e.get("enchantments"), str) or e["enchantments"].startswith("#") or set(levels) != {"min"}:
                    die(f"{self.where}: an enchantment predicate that is not 'this one, from a level up': {e}")
                wanted.append((self.enchantment(e["enchantments"]), int(levels["min"])))
            return self.intern(self.conds, ("kMatchTool", len(wanted), items, self.run(self.enchanted, wanted) if wanted else 0, 0))
        if kind == "minecraft:table_bonus":
            self.keys(c, {"type", "enchantment", "chances"}, kind)
            chances = [float(x) for x in c["chances"]]
            return self.intern(self.conds, ("kTableBonus", len(chances), self.enchantment(c["enchantment"]), self.run(self.floats, chances), 0))
        if kind == "minecraft:random_chance":
            self.keys(c, {"type", "chance"}, kind)
            if not isinstance(c["chance"], (int, float)):
                die(f"{self.where}: a random_chance that is not a number")
            return self.intern(self.conds, ("kRandomChance", 0, self.number(c["chance"]), 0, 0))
        if kind == "minecraft:location_check" and set(c.get("predicate", {})) == {"biomes"}:
            # LocationCheck of a LocationPredicate that asks for the biome there: of where the container stands.
            self.keys(c, {"type", "predicate"}, kind)
            biomes = self.vanilla.entries("worldgen/biome")
            spec = c["predicate"]["biomes"]
            if isinstance(spec, list) and len(spec) > 1 and all(n in biomes for n in spec):     # (a HolderSet: any of them)
                terms = [self.intern(self.conds, ("kBiome", 0, biomes.index(n), 0, 0)) for n in spec]
                return self.intern(self.conds, ("kAnyOf", len(terms), self.run(self.refs, terms), 0, 0))
            if not isinstance(spec, str) or spec not in biomes:
                die(f"{self.where}: a location_check of the biomes {spec}: one biome by its name is what server/items/loot.cpp reads")
            return self.intern(self.conds, ("kBiome", 0, biomes.index(spec), 0, 0))
        if kind == "minecraft:location_check":
            # LocationCheck: of the block so far up or down from where the block was - the other half of a plant.
            self.keys(c, {"type", "offsetY", "predicate"}, kind)
            self.keys(c["predicate"], {"block"}, "a location predicate")
            block = c["predicate"]["block"]
            self.keys(block, {"blocks", "state"}, "a block predicate")
            if not isinstance(block["blocks"], str) or block["blocks"] not in self.block_ids or not -8 <= c["offsetY"] <= 8:
                die(f"{self.where}: a location_check that is not of one block above or below")
            test = self.state_test(block["blocks"], block["state"]) if block.get("state") else NONE
            return self.intern(self.conds, ("kLocationCheck", 0, c["offsetY"] & 0xFFFF, self.block_ids[block["blocks"]], test))
        if kind == "minecraft:entity_properties" and self.block:
            # An EntityPredicate that asks nothing holds for any entity, and for none without one.
            if c != {"type": kind, "entity": "this", "predicate": {}}:
                die(f"{self.where}: an entity_properties that asks more than whether an entity broke the block: {c}")
            return self.intern(self.conds, ("kEntity", 0, 0, 0, 0))
        if kind == "minecraft:killed_by_player":
            self.keys(c, {"type"}, kind)
            return self.intern(self.conds, ("kKilledByPlayer", 0, 0, 0, 0))
        if kind == "minecraft:random_chance_with_enchanted_bonus":
            # LootItemRandomChanceWithEnchantedBonusCondition: by the level the killer has of the enchantment - a
            # LevelBasedValue.Linear from the first level on, the plain chance without.
            self.keys(c, {"type", "enchantment", "enchanted_chance", "unenchanted_chance"}, kind)
            e = c["enchanted_chance"]
            if not isinstance(e, dict) or e.get("type") != "minecraft:linear" or set(e) != {"type", "base", "per_level_above_first"}:
                die(f"{self.where}: an enchanted chance that is not linear: {e}")
            floats = [float(c["unenchanted_chance"]), float(e["base"]), float(e["per_level_above_first"])]
            return self.intern(self.conds, ("kChanceEnchanted", 0, self.killers_enchantment(c["enchantment"]), self.run(self.floats, floats), 0))
        if kind == "minecraft:entity_properties":
            self.keys(c, {"type", "entity", "predicate"}, kind)
            if c["entity"] not in WHO:
                die(f"{self.where}: entity_properties of {c['entity']}")
            return self.entity_predicate(WHO[c["entity"]], c["predicate"])
        if kind == "minecraft:damage_source_properties":
            # DamageSourcePredicate: every tag as expected, and who did it and what hit as their predicates say.
            self.keys(c, {"type", "predicate"}, kind)
            p = c["predicate"]
            self.keys(p, {"tags", "source_entity", "direct_entity"}, "a damage source predicate")
            terms = []
            for t in p.get("tags", []):
                self.keys(t, {"id", "expected"}, "a tag predicate")
                tag = t["id"].lstrip("#")
                if not t["id"].startswith("#") or tag not in self.damage_tags:
                    die(f"{self.where}: {t['id']} is no damage type tag")
                terms.append(self.intern(self.conds, ("kDamageTag", 0, self.damage_tags.index(tag), int(bool(t["expected"])), 0)))
            for key, who in (("source_entity", 1), ("direct_entity", 2)):
                if key in p:
                    terms.append(self.entity_predicate(who, p[key]))
            if not terms:
                die(f"{self.where}: a damage source predicate that asks nothing")
            return terms[0] if len(terms) == 1 else self.intern(self.conds, ("kAllOf", len(terms), self.run(self.refs, terms), 0, 0))
        die(f"{self.where}: loot condition {kind} is not one server/items/loot.cpp knows")

    def killers_enchantment(self, name: str) -> int:
        """An enchantment a table asks the killer for (EnchantmentHelper.getEnchantmentLevel: the most of it in the slots
        the enchantment works in) - which the evaluator reads off the main hand."""
        e = self.read("enchantment", name)
        if e.get("slots") != ["mainhand"]:
            die(f"{self.where}: {name} works in {e.get('slots')}: server/items/loot.cpp asks the main hand")
        return self.enchantment(name)

    def set_of(self, members) -> int:
        members = sorted(members)
        return self.intern(self.item_sets, (self.run(self.set_items, members), len(members)))

    def entity_predicate(self, who: int, p: dict) -> int:
        """An EntityPredicate over the entity `who`, as the condition that holds for it: all of its parts. No entity,
        no match - which every part says by itself."""
        self.keys(p, {"minecraft:entity_type", "minecraft:flags", "minecraft:vehicle", "minecraft:equipment", "minecraft:components",
                      "minecraft:type_specific/cube_mob", "minecraft:type_specific/sheep", "minecraft:type_specific/raider",
                      "minecraft:type_specific/fishing_hook"},
                  "an entity predicate")
        terms = []

        def term(kind: str, a: int = 0, b: int = 0, c: int = 0) -> None:
            terms.append(self.intern(self.conds, (kind, who, a, b, c)))

        def types(spec) -> int:
            if isinstance(spec, str) and spec.startswith("#"):
                if spec[1:] not in self.entity_tags:
                    die(f"{self.where}: {spec} is no entity type tag")
                return self.set_of(self.entity_tags[spec[1:]])
            return self.set_of([self.entity_ids[n] for n in ([spec] if isinstance(spec, str) else spec)])
        if "minecraft:entity_type" in p:
            term("kEntityType", types(p["minecraft:entity_type"]))
        for flag, expected in p.get("minecraft:flags", {}).items():
            if flag not in ENTITY_FLAGS or not isinstance(expected, bool):
                die(f"{self.where}: the flag {flag} of an entity (ENTITY_FLAGS)")
            term("kEntityFlag", ENTITY_FLAGS.index(flag), int(expected))
        if "minecraft:vehicle" in p:      # what it sits on, by its type: a zombie's horse, a husk's camel
            self.keys(p["minecraft:vehicle"], {"minecraft:entity_type"}, "the predicate of a vehicle")
            term("kEntityVehicle", types(p["minecraft:vehicle"]["minecraft:entity_type"]))
        if "minecraft:type_specific/raider" in p:
            # RaiderPredicate: "raider.hasRaid() == hasRaid && raider.isCaptain() == isCaptain", each false where it is not said
            raider = p["minecraft:type_specific/raider"]
            self.keys(raider, {"has_raid", "is_captain"}, "a raider predicate")
            if not all(isinstance(v, bool) for v in raider.values()):
                die(f"{self.where}: a raider that is asked {raider}")
            term("kRaider", int(raider.get("has_raid", False)), int(raider.get("is_captain", False)))
        if "minecraft:type_specific/fishing_hook" in p:     # FishingHookPredicate: a hook, and whether it is in open water
            hook = p["minecraft:type_specific/fishing_hook"]
            if set(hook) != {"in_open_water"} or not isinstance(hook["in_open_water"], bool):
                die(f"{self.where}: a fishing hook that is asked {hook}")
            term("kOpenWater", int(hook["in_open_water"]))
        if "minecraft:type_specific/cube_mob" in p:
            size = p["minecraft:type_specific/cube_mob"]
            self.keys(size, {"size"}, "a cube mob predicate")
            size = size["size"]
            lo, hi = (size, size) if isinstance(size, int) else (size.get("min", 0), size.get("max", ANY))
            if not isinstance(size, int) and set(size) - {"min", "max"}:
                die(f"{self.where}: the size of a cube mob as {size}")
            term("kSlimeSize", lo, hi)
        components = dict(p.get("minecraft:components", {}))
        sheep = p.get("minecraft:type_specific/sheep")
        if sheep is not None or "minecraft:sheep/color" in components:
            self.keys(sheep or {}, {"sheared"}, "a sheep predicate")
            color = components.pop("minecraft:sheep/color", None)
            if color is not None and color not in DYES:
                die(f"{self.where}: a sheep that is {color}")
            term("kSheep", ANY if color is None else DYES.index(color), 2 if not sheep else int(sheep["sheared"]))
        if "minecraft:frog/variant" in components:
            variant = components.pop("minecraft:frog/variant")
            if variant not in FROGS:
                die(f"{self.where}: a frog that is {variant} (FROGS)")
            term("kFrogVariant", FROGS.index(variant))
        # A variant that is the entity's own (loot::Who::variant): a chicken's, by its registry's id; a mooshroom's.
        if "minecraft:chicken/variant" in components:
            variant = components.pop("minecraft:chicken/variant")
            if variant not in self.vanilla.entries("chicken_variant"):
                die(f"{self.where}: a chicken that is {variant}")
            term("kVariant", self.vanilla.entries("chicken_variant").index(variant))
        if "minecraft:mooshroom/variant" in components:
            variant = components.pop("minecraft:mooshroom/variant")
            kinds = {v["serialized"]: v["id"] for v in self.game["enums"]["net.minecraft.world.entity.animal.cow.MushroomCow$Variant"]}
            if variant not in kinds:
                die(f"{self.where}: a mooshroom that is {variant}")
            term("kVariant", kinds[variant])
        if components:
            die(f"{self.where}: an entity's components {sorted(components)}")
        if "minecraft:equipment" in p:
            want = p["minecraft:equipment"]
            ok = set(want) == {"mainhand"} and set(want["mainhand"]) == {"predicates"} and set(want["mainhand"]["predicates"]) == {
                "minecraft:enchantments"} and len(want["mainhand"]["predicates"]["minecraft:enchantments"]) == 1
            e = want["mainhand"]["predicates"]["minecraft:enchantments"][0] if ok else {}
            if not ok or set(e) != {"enchantments"} or not e["enchantments"].startswith("#") or e["enchantments"][1:] not in self.enchantment_tags:
                die(f"{self.where}: what an entity holds, asked as {want}")
            term("kMainhandEnchanted", self.set_of(self.enchantment_tags[e["enchantments"][1:]]))
        if not terms:     # an EntityPredicate that asks nothing: is there such an entity?
            if who != 0:
                die(f"{self.where}: an empty predicate of somebody else than the entity itself")
            return self.intern(self.conds, ("kEntity", 0, 0, 0, 0))
        return terms[0] if len(terms) == 1 else self.intern(self.conds, ("kAllOf", len(terms), self.run(self.refs, terms), 0, 0))

    # ---- functions
    def func(self, f: dict) -> int:
        kind = f["type"]
        cond = self.cond(f.get("condition"))
        if "conditions" in f:
            die(f"{self.where}: the loot table format changed (conditions)")
        if kind == "minecraft:set_count":
            self.keys(f, {"type", "count", "add", "condition"}, kind)
            c, add = f["count"], bool(f.get("add", False))
            if isinstance(c, (int, float)) and c == int(c):
                row = ("kSetCount", "kConstant", add, cond, int(c), 0, 0)
            elif isinstance(c, dict) and c.get("type") == "minecraft:uniform" and set(c) == {"type", "min", "max"} and all(
                    isinstance(c[k], (int, float)) and c[k] == int(c[k]) for k in ("min", "max")):
                row = ("kSetCount", "kUniform", add, cond, int(c["min"]), int(c["max"]), 0)
            elif isinstance(c, dict) and c.get("type") == "minecraft:binomial" and set(c) == {"type", "n", "p"} and isinstance(
                    c["n"], int) and isinstance(c["p"], (int, float)):
                row = ("kSetCount", "kBinomial", add, cond, c["n"], 0, self.number(c["p"]))
            else:
                die(f"{self.where}: set_count {c}")
        elif kind == "minecraft:apply_bonus":
            self.keys(f, {"type", "enchantment", "formula", "parameters", "condition"}, kind)
            formula, params = f["formula"], f.get("parameters", {})
            if formula == "minecraft:ore_drops" and not params:
                row = ("kApplyBonus", "kOreDrops", False, cond, 0, self.enchantment(f["enchantment"]), 0)
            elif formula == "minecraft:uniform_bonus_count" and set(params) == {"bonusMultiplier"}:
                row = ("kApplyBonus", "kUniformBonus", False, cond, params["bonusMultiplier"], self.enchantment(f["enchantment"]), 0)
            elif formula == "minecraft:binomial_with_bonus_count" and set(params) == {"extra", "probability"}:
                row = ("kApplyBonus", "kBinomialBonus", False, cond, params["extra"], self.enchantment(f["enchantment"]),
                       self.number(params["probability"]))
            else:
                die(f"{self.where}: apply_bonus {formula} {params}")
        elif kind == "minecraft:limit_count":
            self.keys(f, {"type", "limit", "condition"}, kind)
            limit = f["limit"]
            if set(limit) - {"min", "max"} or not all(isinstance(v, int) for v in limit.values()):
                die(f"{self.where}: limit_count {limit}")
            row = ("kLimitCount", "kConstant", False, cond, limit.get("min", -32768), limit.get("max", 32767), 0)
        elif kind == "minecraft:explosion_decay":
            self.keys(f, {"type", "condition"}, kind)
            row = ("kExplosionDecay", "kConstant", False, cond, 0, 0, 0)
        elif kind == "minecraft:copy_components":
            self.keys(f, {"type", "source", "include", "condition"}, kind)
            if f["source"] != "block_entity":
                die(f"{self.where}: copy_components from {f['source']}")
            if f["include"] == ["minecraft:custom_name"]:
                row = ("kCopyName", "kConstant", False, cond, 0, 0, 0)
            elif f["include"] in READ_COPIES:
                types = self.static_regs["minecraft:data_component_type"]["entries"]
                row = ("kCopyComponents", "kConstant", False, cond, len(f["include"]), 0,
                       self.run(self.refs, [types[n]["protocol_id"] for n in f["include"]]))
            elif f["include"] in UNREAD_COPIES:
                row = ("kCopyUnread", "kConstant", False, cond, 0, 0, 0)
            else:
                die(f"{self.where}: copy_components of {f['include']}: has the game come to read that block entity? (UNREAD_COPIES)")
        elif kind == "minecraft:copy_state":
            self.keys(f, {"type", "block", "properties", "condition"}, kind)
            if f["block"] == self.block and len(f["properties"]) == 1 and f["properties"][0] in READ_STATES:
                names = [p["name"] for p in self.game["blocks"][self.block]["properties"]]
                row = ("kCopyState", "kConstant", False, cond, names.index(f["properties"][0]), 0, 0)
            elif f["block"] != self.block or set(f["properties"]) - UNREAD_STATES:
                die(f"{self.where}: copy_state of {f['properties']} (UNREAD_STATES, READ_STATES)")
            else:
                row = ("kCopyUnread", "kConstant", False, cond, 0, 0, 0)
        elif kind == "minecraft:enchanted_count_increase":
            # EnchantedCountIncreaseFunction: the killer's level of the enchantment times a float drawn between two, rounded,
            # more - and no more than `limit` in all.
            self.keys(f, {"type", "enchantment", "count", "limit", "condition"}, kind)
            c = f["count"]
            if not isinstance(c, dict) or c.get("type") != "minecraft:uniform" or set(c) != {"type", "min", "max"}:
                die(f"{self.where}: enchanted_count_increase by {c}")
            row = ("kLootingBonus", "kUniform", False, cond, self.killers_enchantment(f["enchantment"]), int(f.get("limit", 0)),
                   self.run(self.floats, [float(c["min"]), float(c["max"])]))
        elif kind == "minecraft:furnace_smelt":
            self.keys(f, {"type", "condition"}, kind)       # (use_input_count: true unless it says otherwise)
            row = ("kSmelt", "kConstant", False, cond, 0, 0, 0)
        elif kind == "minecraft:set_potion":
            self.keys(f, {"type", "id", "condition"}, kind)
            if f["id"] not in self.potion_ids:
                die(f"{self.where}: {f['id']} is no potion")
            row = ("kSetPotion", "kConstant", False, cond, self.potion_ids[f["id"]], 0, 0)
        elif kind == "minecraft:set_ominous_bottle_amplifier":
            self.keys(f, {"type", "amplifier", "condition"}, kind)
            a = f["amplifier"]
            if not isinstance(a, dict) or a.get("type") != "minecraft:uniform" or set(a) != {"type", "min", "max"}:
                die(f"{self.where}: an ominous bottle's amplifier as {a}")
            row = ("kOminousAmplifier", "kUniform", False, cond, int(a["min"]), int(a["max"]), 0)
        elif kind == "minecraft:set_damage":
            # SetItemDamageFunction: a float (ContextFloatProvider) - how much of the item is left.
            self.keys(f, {"type", "damage", "add", "condition"}, kind)
            d = f["damage"]
            if isinstance(d, (int, float)):
                row = ("kSetDamage", "kConstant", bool(f.get("add", False)), cond, 0, 0, self.run(self.floats, [float(d), float(d)]))
            elif isinstance(d, dict) and d.get("type") == "minecraft:uniform" and set(d) == {"type", "min", "max"}:
                row = ("kSetDamage", "kUniform", bool(f.get("add", False)), cond, 0, 0, self.run(self.floats, [float(d["min"]), float(d["max"])]))
            else:
                die(f"{self.where}: set_damage {d}")
        elif kind == "minecraft:enchant_randomly":
            self.keys(f, {"type", "options", "only_compatible", "include_additional_cost_component", "condition"}, kind)
            row = ("kEnchantRandomly", "kConstant", bool(f.get("only_compatible", True)), cond, self.enchantment_list(f.get("options")),
                   int(bool(f.get("include_additional_cost_component", False))), 0)
        elif kind == "minecraft:enchant_with_levels":
            self.keys(f, {"type", "levels", "options", "include_additional_cost_component", "condition"}, kind)
            how, lo, hi = self.int_provider(f["levels"], kind)
            row = ("kEnchantWithLevels", how, bool(f.get("include_additional_cost_component", False)), cond, lo, hi,
                   self.enchantment_list(f.get("options")))
        elif kind == "minecraft:set_enchantments":
            # SetEnchantmentsFunction walks a Map.copyOf: of more than one enchantment, in an order that is the JVM's.
            self.keys(f, {"type", "enchantments", "add", "condition"}, kind)
            if len(f["enchantments"]) != 1 or not all(isinstance(v, int) for v in f["enchantments"].values()):
                die(f"{self.where}: set_enchantments of {f['enchantments']}: one enchantment at a level is what server/items/loot.cpp reads")
            (name, level), = f["enchantments"].items()
            row = ("kSetEnchantment", "kConstant", bool(f.get("add", False)), cond, self.enchantment(name), level, 0)
        elif kind == "minecraft:set_stew_effect":
            self.keys(f, {"type", "effects", "condition"}, kind)
            ids = {n: e["protocol_id"] for n, e in self.static_regs["minecraft:mob_effect"]["entries"].items()}
            rows = []
            for e in f["effects"]:
                self.keys(e, {"type", "duration"}, "a stew's effect")
                how, lo, hi = self.int_provider(e["duration"], kind)
                if e["type"] not in ids or not 0 <= lo <= hi <= 255:
                    die(f"{self.where}: a stew of {e}")
                rows.append((ids[e["type"]], lo, hi))
            row = ("kSetStewEffect", "kConstant", False, cond, len(rows), 0, self.run(self.stews, rows))
        elif kind == "minecraft:set_instrument":
            self.keys(f, {"type", "options", "condition"}, kind)
            # (an instrument by its name: the component is made of it as a tag's would be)
            names = flatten_ordered(self.vanilla.tags("instrument"), {n: n for n in self.vanilla.entries("instrument")}, f["options"], self.where)
            row = ("kSetInstrument", "kConstant", False, cond, len(names), 0, self.run(self.instruments, names))
        elif kind == "minecraft:set_name":
            # SetNameFunction without an entity to resolve the name by: the text as it stands.
            self.keys(f, {"type", "name", "target", "condition"}, kind)
            name = f["name"]
            if f["target"] not in NAME_TARGETS or set(name) != {"translate"} or not isinstance(name["translate"], str):
                die(f"{self.where}: set_name of {name} as {f['target']}: a translation key by itself is what server/items/loot.cpp reads")
            key = name["translate"].encode()
            # (the text as a tag - what ComponentSerialization.CODEC makes of it: a compound of its one string)
            tag = b"\x0a\x08" + struct.pack(">H", 9) + b"translate" + struct.pack(">H", len(key)) + key + b"\x00"
            blob = (self.component(NAME_TARGETS[f["target"]]), len(self.name_bytes), len(tag))
            self.names.append(blob)
            self.name_bytes += tag
            row = ("kSetName", "kConstant", False, cond, len(self.names) - 1, 0, 0)
        elif kind == "minecraft:filtered":
            # FilteredFunction: the functions of on_pass for a stack the predicate holds for, of on_fail for another.
            self.keys(f, {"type", "item_filter", "on_pass", "on_fail", "condition"}, kind)
            of = f["item_filter"]
            asked = list(of.get("predicates", {}).items())
            if set(of) - {"items", "predicates"} or len(asked) != 1 or asked[0][0] not in FILTERS or asked[0][1] != FILTERS[asked[0][0]][1] \
                    or of.get("items", "minecraft:air") not in self.item_ids:
                die(f"{self.where}: filtered by {of}: one of FILTERS, of one item, is what server/items/loot.cpp reads")
            lists = []
            for key in ("on_pass", "on_fail"):
                m = f.get(key)
                lists.append([] if m is None else [self.func(g) for g in (m if isinstance(m, list) else [m])])
            item = self.item_ids[of["items"]] if "items" in of else NONE
            row = ("kFiltered", FILTERS[asked[0][0]][0], False, cond, len(lists[0]), len(lists[1]), self.run(self.refs, [item] + lists[0] + lists[1]))
        elif kind == "minecraft:set_components":
            # SetComponentsFunction: a DataComponentPatch of one component, whose value is a compound of strings (a trim: its
            # material and its pattern by their names) - kept as that tag, which its codec reads.
            self.keys(f, {"type", "components", "condition"}, kind)
            if len(f["components"]) != 1:
                die(f"{self.where}: set_components of {sorted(f['components'])}: one is what server/items/loot.cpp reads")
            (name, value), = f["components"].items()
            if name not in SET_COMPONENTS or not isinstance(value, dict) or not all(isinstance(v, str) for v in value.values()):
                die(f"{self.where}: set_components of {name}: {value}")
            text = lambda s: struct.pack(">H", len(s.encode())) + s.encode()
            tag = b"\x0a" + b"".join(b"\x08" + text(k) + text(v) for k, v in value.items()) + b"\x00"
            blob = (self.component(name), len(self.name_bytes), len(tag))
            for i, (component, at, n) in enumerate(self.names):       # (every piece of a table has the same trim)
                if (component, bytes(self.name_bytes[at:at + n])) == (blob[0], tag):
                    row = ("kSetComponent", "kConstant", False, cond, i, 0, 0)
                    break
            else:
                self.names.append(blob)
                self.name_bytes += tag
                row = ("kSetComponent", "kConstant", False, cond, len(self.names) - 1, 0, 0)
        elif kind == "minecraft:set_random_potion":
            # SetRandomPotionFunction: one of a tag, in its order (HolderSet.getRandomElement).
            self.keys(f, {"type", "options", "condition"}, kind)
            ids = flatten_ordered(self.vanilla.tags("potion"), self.potion_ids, f["options"], self.where)
            row = ("kSetRandomPotion", "kConstant", False, cond, len(ids), 0, self.run(self.refs, ids))
        elif kind == "minecraft:set_random_dyes":
            # SetRandomDyesFunction: so many dyes - a number, and as many draws again as hold (Sum of a constant and a
            # BinomialDistributionGenerator, which draws in its turn).
            self.keys(f, {"type", "number_of_dyes", "condition"}, kind)
            c = f["number_of_dyes"]
            parts = c.get("inputs", []) if isinstance(c, dict) and c.get("type") == "minecraft:add" and set(c) == {"type", "inputs"} else []
            if len(parts) != 2 or not isinstance(parts[0], int) or not isinstance(parts[1], dict) or \
                    parts[1].get("type") != "minecraft:binomial" or set(parts[1]) != {"type", "n", "p"} or not 1 <= parts[0] + parts[1]["n"] <= 8:
                die(f"{self.where}: set_random_dyes of {c}")
            row = ("kSetRandomDyes", "kBinomial", False, cond, parts[0], parts[1]["n"], self.number(parts[1]["p"]))
        elif kind == "minecraft:discard":
            self.keys(f, {"type", "condition"}, kind)
            row = ("kDiscard", "kConstant", False, cond, 0, 0, 0)
        elif kind == "minecraft:exploration_map":
            # ExplorationMapFunction: DEFAULT_DECORATION, DEFAULT_ZOOM, DEFAULT_SEARCH_RADIUS, DEFAULT_SKIP_EXISTING.
            self.keys(f, {"type", "destination", "decoration", "zoom", "search_radius", "skip_existing_chunks", "condition"}, kind)
            decorations = self.static_regs["minecraft:map_decoration_type"]["entries"]
            decoration = f.get("decoration", "minecraft:mansion")
            if decoration not in decorations or not f["destination"].startswith("#"):
                die(f"{self.where}: a map to {f['destination']} marked {decoration}")
            m = (f["destination"][1:], decorations[decoration]["protocol_id"], int(f.get("zoom", 2)), int(f.get("search_radius", 50)),
                 bool(f.get("skip_existing_chunks", True)))
            row = ("kExplorationMap", "kConstant", False, cond, self.intern(self.maps, m), 0, 0)
        else:
            die(f"{self.where}: loot function {kind} is not one server/items/loot.cpp knows")
        if not all(-32768 <= v <= 32767 for v in row[4:6]):
            die(f"{self.where}: {kind} with a number past 16 bits")
        return self.intern(self.funcs, row)

    def func_list(self, m) -> tuple[int, int]:
        if m is None:
            return 0, 0
        ids = [self.func(g) for f in (m if isinstance(m, list) else [m]) for g in self.each_enchantment(f)]
        return self.run(self.refs, ids), len(ids)

    def each_enchantment(self, f: dict) -> list:
        """A set_enchantments of several, each at a level that is a number, as so many of one: no draw is made between them, and
        which of them a map has first is nothing that is seen (they are kept by their ids)."""
        all_of = f.get("enchantments")
        if f["type"] != "minecraft:set_enchantments" or len(all_of) < 2 or "condition" in f or not all(isinstance(v, int) for v in all_of.values()):
            return [f]
        return [{**f, "enchantments": {name: level}} for name, level in all_of.items()]


    def int_provider(self, v, what: str) -> tuple[str, int, int]:
        """A ContextIntProvider that is a number or a uniform draw between two: its kind, and the two."""
        if isinstance(v, (int, float)) and v == int(v):
            return "kConstant", int(v), int(v)
        if isinstance(v, dict) and v.get("type") == "minecraft:uniform" and set(v) == {"type", "min", "max"} and all(
                isinstance(v[k], (int, float)) and v[k] == int(v[k]) for k in ("min", "max")):
            return "kUniform", int(v["min"]), int(v["max"])
        die(f"{self.where}: {what} with the number {v}")

    def component(self, name: str) -> int:
        types = self.static_regs["minecraft:data_component_type"]["entries"]
        if name not in types:
            die(f"{self.where}: {name} is no component")
        return types[name]["protocol_id"]

    def enchantment_list(self, spec) -> int:
        """A HolderSet of enchantments in its order - a tag's is its file's, the tags it names in their places - as a
        row of kLists. A function draws from it by place."""
        if spec is None:
            die(f"{self.where}: an enchanting function without options: of every enchantment, in the registry's order - write it")
        if isinstance(spec, list):
            ids = [self.enchantment(n) for n in spec]
        elif spec.startswith("#"):
            ids = flatten_ordered(self.vanilla.tags("enchantment"), self.enchantment_ids, spec, self.where)
        else:
            ids = [self.enchantment(spec)]
        return self.intern(self.lists, (self.run(self.refs, ids), len(ids)))

    # ---- entries, pools, tables
    def entry(self, e: dict) -> int:
        kind = e["type"]
        quality = e.get("quality", 0)
        e = {k: v for k, v in e.items() if k != "quality"}
        if "conditions" in e or "functions" in e:
            die(f"{self.where}: the loot table format changed")
        weight = e.get("weight", 1)
        if not isinstance(weight, int) or not 1 <= weight <= 0xFFFF:     # (a panda's sneeze: nothing weighs 699)
            die(f"{self.where}: an entry that weighs {weight}")
        if not isinstance(quality, int) or not -128 <= quality <= 127:
            die(f"{self.where}: an entry of the quality {quality}")
        weight |= (quality & 0xFF) << 16     # (what an entry weighs, and by how much more for a point of luck: one number of its row)
        cond = self.cond(e.get("condition"))
        if kind == "minecraft:item":
            self.keys(e, {"type", "name", "condition", "modifier", "weight"}, kind)
            first, n = self.func_list(e.get("modifier"))
            return self.intern(self.entries, ("kItem", n, cond, self.item_ids[e["name"]], first, weight))
        if kind == "minecraft:alternatives":
            self.keys(e, {"type", "children", "condition"}, kind)
            children = [self.entry(c) for c in e["children"]]
            return self.intern(self.entries, ("kAlternatives", len(children), cond, 0, self.run(self.refs, children), weight))
        if kind == "minecraft:dynamic":
            self.keys(e, {"type", "name", "condition"}, kind)
            if e["name"] not in READ_DYNAMIC:
                die(f"{self.where}: dynamic loot {e['name']} (READ_DYNAMIC)")
            return self.intern(self.entries, ("kDynamic", 0, cond, 0, 0, weight))
        if kind == "minecraft:empty":
            self.keys(e, {"type", "weight", "condition"}, kind)
            return self.intern(self.entries, ("kEmpty", 0, cond, 0, 0, weight))
        if kind == "minecraft:loot_table":      # NestedLootTable: what another table makes, shaped by this entry's functions
            self.keys(e, {"type", "value", "condition", "modifier", "weight"}, kind)
            block, where = self.block, self.where
            if isinstance(e["value"], dict):    # (a table written into the table: its pools, by the same draws)
                self.keys(e["value"], {"pools", "modifier"}, "a table in a table")
                table = self.pools_of(e["value"])
            else:
                table = self.named_table(e["value"], self.nested)
            self.block, self.where = block, where
            first, n = self.func_list(e.get("modifier"))
            return self.intern(self.entries, ("kTable", n, cond, table, first, weight))
        if kind == "minecraft:tag":
            # TagEntry with `expand`: every item of the tag is an entry of its own, of this weight - a stack of one, which
            # no function of the entry shapes (TagEntry$1).
            self.keys(e, {"type", "items", "expand", "condition", "weight"}, kind)
            tag = e["items"].lstrip("#")
            if not e.get("expand") or not e["items"].startswith("#") or tag not in self.item_tags:
                die(f"{self.where}: a tag entry that is not an expanded tag of the jar: {e}")
            # (in the order of the tag: HolderSet.Named, as the registry bound it - the order of the tag's file)
            members = [self.item_ids[n] for n in self.tag_order(tag)]
            if sorted(members) != sorted(self.item_tags[tag]):
                die(f"{self.where}: #{tag} is not a plain list of items: its order is not known")
            return self.intern(self.entries, ("kTagItems", len(members), cond, 0, self.run(self.refs, members), weight))
        die(f"{self.where}: loot entry type {kind}")

    def tag_order(self, tag: str) -> list[str]:
        values = self.read("tags/item", tag)["values"]
        if not all(isinstance(v, str) and not v.startswith("#") for v in values):
            die(f"{self.where}: #{tag} names other tags")
        return values

    def entry_most(self, e: int) -> int:
        kind, n, _, a, refs, _ = self.entries[e]
        if kind == "kAlternatives":
            return max(self.entry_most(c) for c in self.refs[refs:refs + n])
        return {"kItem": 1, "kTagItems": 1, "kTable": self.most.get(a, 0)}.get(kind, 0)

    def pools_of(self, t: dict, named: bool = False) -> int:
        """A table's pools and functions as its row; 0 for one without pools. `named`: a row of its own, whatever other is the
        same - by its row it is known which table it is (NamedRow)."""
        pools = []
        most = 0
        for p in t.get("pools", []):
            self.keys(p, {"rolls", "entries", "condition", "modifier", "bonus_rolls"}, "a pool")
            rolls = p["rolls"]
            if isinstance(rolls, int):
                lo = hi = rolls
            elif isinstance(rolls, dict) and rolls.get("type") == "minecraft:uniform" and set(rolls) == {"type", "min", "max"} and all(
                    isinstance(rolls[k], int) for k in ("min", "max")):
                lo, hi = rolls["min"], rolls["max"]
            else:
                die(f"{self.where}: a pool of {rolls} rolls")
            if p.get("bonus_rolls", 0) != 0 or not 0 <= lo <= hi <= 255:
                die(f"{self.where}: a pool with bonus rolls (there is no luck here), or of {rolls} rolls")
            first, n = self.func_list(p.get("modifier"))
            cond = self.cond(p.get("condition"))
            entries = [self.entry(e) for e in p["entries"]]
            self.widest = max(self.widest, sum(n if kind == "kTagItems" else 1 for kind, n, *_ in (self.entries[e] for e in entries)))
            most += hi * max((self.entry_most(e) for e in entries), default=0)
            pools.append((cond, self.run(self.refs, entries), len(entries), lo, hi, first, n))
        if not pools:
            return 0
        first, n = self.func_list(t.get("modifier"))
        row = (self.run(self.pools, pools), first, len(pools), n)
        if named:
            self.tables.append(row)
        at = len(self.tables) - 1 if named else self.intern(self.tables, row)
        if at >= NONE:
            die("more loot tables than 16 bits name")
        self.most[at] = max(self.most.get(at, 0), most)
        return at

    def table(self, block: str, name: str | None) -> int:
        """The table of a block, 0 for one that drops nothing."""
        if not name:
            return 0
        self.block, self.where = block, f"loot table of {block}"
        t = self.read("loot_table", name)
        self.keys(t, {"type", "pools", "modifier", "random_sequence"}, "a table")
        if t.get("type") != "minecraft:block":
            die(f"{self.where}: a table of type {t.get('type')}")
        return self.pools_of(t)

    def named_table(self, name: str, types: tuple) -> int:
        """A table by its name - compiled once - of one of these types."""
        if name not in self.table_ids:
            self.table_ids[name] = 0        # (a table that came to name itself would give nothing: LootTable's breadcrumbs)
            self.block, self.where = "", f"loot table {name}"
            t = self.read("loot_table", name)
            self.keys(t, {"type", "pools", "modifier", "random_sequence"}, "a table")
            if t.get("type") not in types:
                die(f"{self.where}: a table of type {t.get('type')}")
            if ({"minecraft:chest", EQUIPMENT_TYPE} & set(types)) and t.get("random_sequence") != name:
                die(f"{self.where}: its random sequence is {t.get('random_sequence')}: server/items/loot.cpp takes it to be the table's name")
            self.table_ids[name] = self.pools_of(t, True)
        return self.table_ids[name]

    def entity_table(self, name: str | None) -> int:
        """The table of an entity type - or one such a table names - 0 for one that gives nothing."""
        if not name:
            return 0
        self.nested = NESTED_TYPES["minecraft:entity"]
        return self.named_table(name, self.nested)

    def chest_tables(self) -> list[tuple[str, int]]:
        """Every table of the jar that fills a container (LootContextParamSets.CHEST), by name: its row -
        and the tables of what is brushed out (CONTAINER_TYPES)."""
        self.nested = CONTAINER_TYPES
        out = []
        prefix = "data/minecraft/loot_table/"
        for path in sorted(self.vanilla.names):
            if not path.startswith(prefix) or not path.endswith(".json"):
                continue
            if json.loads(self.vanilla.zip.read(path)).get("type") not in CONTAINER_TYPES:
                continue
            name = "minecraft:" + path[len(prefix):-5]
            out.append((name, self.named_table(name, self.nested)))
        return sorted(out)

    def equipment_tables(self) -> list[tuple[str, int]]:
        """Every table of the jar a mob is dressed from as it is made (EquipmentTable), by name: its row."""
        self.nested = NESTED_TYPES[EQUIPMENT_TYPE]
        prefix = "data/minecraft/loot_table/"
        names = ["minecraft:" + path[len(prefix):-5] for path in self.vanilla.names if path.startswith(prefix) and path.endswith(".json") and
                 json.loads(self.vanilla.zip.read(path)).get("type") == EQUIPMENT_TYPE]
        if not names:
            die("no loot table is of the type equipment any more: read EquipmentTable again")
        return [(name, self.named_table(name, self.nested)) for name in sorted(names)]

    def interact_table(self, name: str) -> int:
        """A table the game's code names for what a click on a block gives (Block.dropFromBlockInteractLootTable)."""
        if name not in self.table_ids:
            self.block, self.where = gen_game.INTERACT_BLOCKS.get(name, ""), f"loot table {name}"
            t = self.read("loot_table", name)
            self.keys(t, {"type", "pools", "modifier", "random_sequence"}, "a table")
            if t.get("type") != "minecraft:block_interact":
                die(f"{self.where}: a table of type {t.get('type')}")
            self.table_ids[name] = self.pools_of(t, True)
        return self.table_ids[name]

    def mob_table(self, name: str, kind: str) -> int:
        """A table the game's code names for what a mob gives while it lives (MOB_TABLES): shears, a gift - and what is fished."""
        self.nested = (kind,)
        if kind == "minecraft:fishing" and self.read("loot_table", name).get("random_sequence") != name:
            die(f"{name}: its random sequence is not its name's, which server/entities/fishing.cpp takes it to be")
        return self.named_table(name, self.nested)

    def makes_maps(self, table: int, seen: tuple = ()) -> bool:
        """Whether a function of the table - or of a table it names - is an exploration_map."""
        if table in seen:
            return False
        maps = {i for i, f in enumerate(self.funcs) if f[0] == "kExplorationMap"}

        def any_in(first: int, n: int) -> bool:
            for ref in self.refs[first:first + n]:
                f = self.funcs[ref]
                if ref in maps or (f[0] == "kFiltered" and any_in(f[6] + 1, f[4] + f[5])):
                    return True
            return False

        def entry_has(e: int) -> bool:
            kind, n, _, a, refs, _ = self.entries[e]
            if kind == "kAlternatives":
                return any(entry_has(c) for c in self.refs[refs:refs + n])
            if kind == "kTable":
                return any_in(refs, n) or self.makes_maps(a, seen + (table,))
            return kind == "kItem" and any_in(refs, n)
        pools, funcs, npools, nfuncs = self.tables[table]
        if any_in(funcs, nfuncs):
            return True
        for cond, entries, ne, lo, hi, first, n in self.pools[pools:pools + npools]:
            if any_in(first, n) or any(entry_has(e) for e in self.refs[entries:entries + ne]):
                return True
        return False

    def emit_enchantments(self, item_ids: dict) -> str:
        """What EnchantmentHelper.selectEnchantment asks of an enchantment, and of an item (its ENCHANTABLE value)."""
        def items(spec) -> int:
            if spec is None:
                return NONE
            if isinstance(spec, str) and spec.startswith("#"):
                tag = spec[1:]
                if tag not in self.item_tags:
                    die(f"enchantments: #{tag} is no item tag of the jar")
                return self.set_of(self.item_tags[tag])
            return self.set_of(item_ids[n] for n in ([spec] if isinstance(spec, str) else spec))

        def exclusive(spec) -> int:
            if spec is None:
                return NONE
            if isinstance(spec, str) and spec.startswith("#"):
                if spec[1:] not in self.enchantment_tags:
                    die(f"enchantments: {spec} is no enchantment tag of the jar")
                return self.set_of(self.enchantment_tags[spec[1:]])
            return self.set_of(self.enchantment(n) for n in ([spec] if isinstance(spec, str) else spec))
        rows = []
        for name in self.enchantment_ids:
            e = self.read("enchantment", name)
            lo, hi = e["min_cost"], e["max_cost"]
            if set(lo) != {"base", "per_level_above_first"} or set(hi) != {"base", "per_level_above_first"} or not 1 <= e["weight"] <= 255:
                die(f"{name}: its costs or its weight are not what Enchantment.Cost was")
            if not 0 <= e["anvil_cost"] <= 255:
                die(f"{name}: an anvil cost of {e['anvil_cost']}")
            rows.append((e["weight"], e["max_level"], lo["base"], lo["per_level_above_first"], hi["base"], hi["per_level_above_first"],
                         items(e["supported_items"]), items(e.get("primary_items")), exclusive(e.get("exclusive_set")), e["anvil_cost"]))
        o = [f"// By enchantment.\ninline constexpr Enchantment kEnchantments[{len(rows)}] = {{\n"]
        o.extend("    {" + ", ".join(map(str, r)) + "},\n" for r in rows)
        # Enchantable.value of an item's ENCHANTABLE; 0: it has none.
        names = sorted(item_ids, key=item_ids.get)
        values = []
        for name in names:
            v = self.components_of(name).get("minecraft:enchantable")
            if v is not None and (set(v) != {"value"} or not 1 <= v["value"] <= 255):
                die(f"{name}: enchantable as {v}")
            values.append(v["value"] if v else 0)
        o.append(f"}};\n// Enchantable.value, by item; 0: an item that is not ENCHANTABLE.\ninline constexpr unsigned char kEnchantable[{len(values)}] = {{\n")
        for k in range(0, len(values), 32):
            o.append("    " + ", ".join(map(str, values[k:k + 32])) + ",\n")
        o.append("};\n")
        # Repairable.items of an item's REPAIRABLE: what an anvil mends it with.
        mends = []
        for name in names:
            v = self.components_of(name).get("minecraft:repairable")
            if v is not None and set(v) != {"items"}:
                die(f"{name}: repairable as {v}")
            mends.append(items(v["items"]) if v else NONE)
        o.append(f"// Repairable.items, by item (kItemSets); kNone: an item that is not REPAIRABLE.\ninline constexpr unsigned short kRepairable[{len(mends)}] = {{\n")
        for k in range(0, len(mends), 24):
            o.append("    " + ", ".join(map(str, mends[k:k + 24])) + ",\n")
        o.append("};\n")
        # EnchantmentMenu.getEnchantmentList: what an enchanting table offers out of - the tag
        # EnchantmentTags.IN_ENCHANTING_TABLE in its order (selectEnchantment walks it so).
        self.where = "the enchanting table"
        table = self.enchantment_list("#minecraft:in_enchanting_table")
        o.append(f"// EnchantmentTags.IN_ENCHANTING_TABLE in its order, as a row of kLists: what an enchanting table chooses from.\n"
                 f"inline constexpr unsigned short kInEnchantingTable = {table};\n")
        # VanillaEnchantmentProviders.MOB_SPAWN_EQUIPMENT (Mob.enchantSpawnedEquipment): the provider is data -
        # data/minecraft/enchantment_provider/mob_spawn_equipment.json -, and server/mobs/equipment.cpp evaluates one kind of it.
        self.where = "the enchantment provider mob_spawn_equipment"
        provider = self.read("enchantment_provider", "minecraft:mob_spawn_equipment")
        if provider.get("type") != "minecraft:by_cost_with_difficulty" or set(provider) != {"type", "enchantments", "min_cost", "max_cost_span"}:
            die(f"{self.where}: {provider} - read EnchantmentsByCostWithDifficulty, or the kind it is now, again")
        lo, span = provider["min_cost"], provider["max_cost_span"]
        if not 1 <= lo <= 10000 or not 0 <= span <= 10000:     # (its CODEC's ranges)
            die(f"{self.where}: a cost of {lo} and a span of {span}")
        spawn = self.enchantment_list(provider["enchantments"])
        o.append(f"// VanillaEnchantmentProviders.MOB_SPAWN_EQUIPMENT, an EnchantmentsByCostWithDifficulty: its enchantments as a\n"
                 f"// row of kLists, its min_cost and its max_cost_span (what a mob is made with is enchanted by: Mob.enchantSpawnedEquipment).\n"
                 f"inline constexpr unsigned short kMobSpawnEquipment = {spawn};\n"
                 f"inline constexpr int kMobSpawnMinCost = {lo}, kMobSpawnCostSpan = {span};\n")
        return "".join(o)

    def emit(self, hdr: str, tables: list[int], entity_tables: list[int], block_most: int, entity_most: int, cfloat32, interact: dict,
             chests: list, equipment: list, item_ids: dict) -> str:
        enchantments = self.emit_enchantments(item_ids)     # (first: it makes item sets, which are written out below)
        if "minecraft:map_invisibility_equipment" not in self.item_tags:
            die("the item tag #map_invisibility_equipment is gone: read MapItemSavedData.hasMapInvisibilityItemEquipped again")
        hides = self.set_of(self.item_tags["minecraft:map_invisibility_equipment"])
        o = [hdr, """
// The loot tables of blocks and of entities (data/minecraft/loot_table/blocks, entities), as rows for
// server/items/loot.cpp: a table is pools, a pool so many rolls over its entries behind a condition, an entry an
// item, another table, the items of a tag, nothing, or the first of its alternatives that holds, and functions
// shape each stack - the entry's, then the pool's, then the table's. Source: the jar.
namespace proto::gen::loot {

inline constexpr unsigned short kNone = 0xFFFF;
inline constexpr unsigned kMaxBlockDrops = %d;   // the most stacks one table of a block can make
inline constexpr unsigned kMaxEntityDrops = %d;  // ...and one of an entity
inline constexpr unsigned kMaxChestDrops = %d;   // ...and one of a container, before a stack is split
inline constexpr unsigned kMaxWornDrops = %d;    // ...and one of what a mob wears
inline constexpr unsigned kMaxPoolEntries = %d;  // the most entries one roll of a pool chooses among
""" % (block_most, entity_most, max(self.most[at] for _, at in chests), max(self.most[at] for _, at in equipment), self.widest)]
        for ns, kinds in (("cond", COND_KINDS), ("func", FUNC_KINDS), ("number", NUMBER_KINDS + list(FORMULAS.values())), ("entry", ENTRY_KINDS),
                          ("filter", [k for k, _ in FILTERS.values()])):
            o.append(f"namespace {ns} {{\n")
            o.extend(f"inline constexpr unsigned char {k} = {i};\n" for i, k in enumerate(kinds))
            o.append(f"}}  // namespace {ns}\n")
        o.append("""
// A condition. kAllOf / kAnyOf: `n` of kRefs from `a`. kInverted: `a`. kMatchBlock: property (stride `a`, `b`
// values) of the state is its value `c`. kMatchTool: the tool is of item set `a` (kNone: any) and has the `n`
// of kEnchanted from `b`. kTableBonus: a draw below kFloats[`b` + the level of enchantment `a`, the last of `n`
// at most]. kRandomChance: a draw below kFloats[`a`]. kLocationCheck: the block (short)`a` up is block `b`, and
// condition `c` holds for it. kEntity: an entity broke the block (of an entity's table: it is there).
// Of an entity's table - `n` says of whom: 0 the one that died, 1 who killed it (DamageSource.getEntity), 2 what
// hit (getDirectEntity); none of them holds of nobody. kKilledByPlayer: a player's hit is remembered.
// kChanceEnchanted: a draw below kFloats[`b`], or - with the killer's main hand at a level of enchantment `a` -
// kFloats[`b` + 1] + kFloats[`b` + 2] for each level past the first. kEntityType: its type is in set `a`
// (kItemSets, of entity types). kEntityVehicle: it sits on something whose type is. kEntityFlag: flag `a` (0 on fire, 1 a baby)
// is `b`. kRaider: a raider that has a raid (or not) as `a` says, and is a captain (or not) as `b` does. kSlimeSize: from `a` to `b` (0xFFFF: no end). kSheep: of colour `a`
// (DyeColor; 0xFFFF: any), sheared as `b` says (2: either). kFrogVariant: `a` (0 temperate, 1 warm, 2 cold). kVariant: its own variant is `a` (a chicken's registry id, a mooshroom's id).
// kMainhandEnchanted: what it holds has an enchantment of set `a`. kDamageTag: the damage type has tag bit `a`
// (damage.hpp: 1 << a) or, with `b` 0, has it not. kBiome: the container stands in biome `a` (worldgen/biome, by
// name) - and nowhere, never. kOpenWater: `n` is a fishing hook, and in open water as `a` says (FishingHookPredicate).
struct Cond {
    unsigned char kind, n;
    unsigned short a, b, c;
};
// A function, behind condition `cond`. kSetCount: a number of kind `how` - `a`; from `a` to `b`; `a` draws
// below kFloats[`c`] - which is the count, or with `add` is added to it. kApplyBonus: by formula `how`, the
// level of enchantment `b`, parameter `a` and kFloats[`c`]. kLimitCount: between `a` and `b`.
// kLootingBonus: the killer's level of enchantment `a` times a draw between kFloats[`c`] and [`c` + 1], rounded,
// more - `b` at most in all, if `b` is not 0. kSmelt: what a furnace makes of it. kSetPotion: potion `a` in it.
// kOminousAmplifier: a draw from `a` to `b`.
// Of a container's table. kSetDamage: what is left of it is a float between kFloats[`c`] and [`c` + 1] (`how`
// kConstant: the first, no draw), added to what is left with `add`. kEnchantRandomly: one of kLists[`a`], which
// must suit the item unless it is a book or `add` (only_compatible) is false; with `b` a merchant asks more for it.
// kEnchantWithLevels: as a table would for a cost of `a` (kUniform: from `a` to `b`), out of kLists[`c`]; with `add` a
// merchant asks as much more for it. kSetEnchantment: enchantment `a` at
// level `b`, more by that with `add`. kSetStewEffect: one of the `a` kStews from `c`. kSetInstrument: one of the
// `a` kInstruments from `c`. kSetName, kSetComponent: kNames[`a`]. kFiltered: for a stack of item kRefs[`c`] (kNone: of any)
// that has what filter `how` says the `a` functions of kRefs behind that, for another the `b` after them. kSetRandomPotion: one of
// the `a` potions of kRefs from `c`. kSetRandomDyes: `a` dyes and as many more as of `b` draws are below kFloats[`c`]. kDiscard: no stack. kExplorationMap: kMaps[`a`].
// kCopyComponents: the `a` components (their types) of kRefs from `c` go from the block entity onto the stack.
// kCopyState: the block's property `a` (world::block_property), as the state has it, goes into the stack's BLOCK_STATE.
struct Func {
    unsigned char kind, how;
    bool add;
    unsigned short cond;
    short a, b;
    unsigned short c;
};
// An entry, which is drawn by its `weight` where a pool has several. kItem: item `a`, with `n` functions of
// kRefs from `refs`. kAlternatives: the first of the `n` entries of kRefs from `refs` whose condition holds.
// kEmpty: nothing. kTable: what table `a` makes, with `n` functions. kTagItems: each of the `n` items of kRefs
// from `refs` an entry of its own. It weighs `quality` more for each point of luck (LootContext.getLuck), and what weighs
// nothing is not there.
struct Entry {
    unsigned char kind, n;
    unsigned short cond, a, refs, weight;
    signed char quality;
};
// A pool: from `rolls_min` to `rolls_max` rolls (one draw, unless they are the same) over the `nentries`
// entries of kRefs from `entries`.
struct Pool {
    unsigned short cond, entries, funcs;  // `nfuncs` of kRefs from `funcs`
    unsigned char nentries, nfuncs, rolls_min, rolls_max;
};
struct Table {
    unsigned short pools, funcs;
    unsigned char npools, nfuncs;
};
struct ItemSet {
    unsigned first;  // of kSetItems, sorted
    unsigned short n;
};
struct Enchanted {
    unsigned short enchantment, min;
};
// A HolderSet in its order: `n` of kRefs from `first`.
struct List {
    unsigned short first, n;
};
// SetStewEffectFunction.EffectEntry: the effect, for a number of seconds drawn from `lo` to `hi`.
struct Stew {
    unsigned short effect;
    unsigned char lo, hi;
};
// SetNameFunction: the component the name becomes, and the name - a text as a tag, `len` of kNameBytes from `at`. And
// SetComponentsFunction: a component, and its value as the tag its codec reads.
struct Name {
    unsigned short component, at, len;
};
// ExplorationMapFunction: a map to the nearest structure of the tag `destination`, no further than `radius`
// chunks, marked with the decoration (map_decoration_type), at `zoom`; `skip`: not to one a map was made to before.
struct Map {
    std::string_view destination;
    unsigned char decoration, zoom, radius;
    bool skip;
};
// Enchantment.definition, of what choosing an enchantment asks: its weight, levels from 1 to `max_level`, what
// a level costs at least and at most (Cost: `base` + `per` for each level past the first), the items it may be
// put on (kItemSets) and those a table offers it for (`primary`; kNone: the same), and the enchantments it does
// not go with (kItemSets, of enchantments; kNone: none).
struct Enchantment {
    unsigned short weight, max_level;
    int min_base, min_per, max_base, max_per;
    unsigned short supported, primary, exclusive;
    int anvil_cost;  // what a level of it costs on an anvil (AnvilMenu.createResult)
};
// A table that something names - that fills a container, that dresses a mob - by its name.
struct Chest {
    std::string_view name;
    unsigned short table;
    bool maps;  // one of its functions - or of a table it names - is a kExplorationMap
};
""")
        o.append(f"inline constexpr Cond kConds[{max(len(self.conds), 1)}] = {{\n")
        o.extend(f"    {{cond::{k}, {n}, {a}, {b}, {c}}},\n" for k, n, a, b, c in self.conds)
        o.append(f"}};\ninline constexpr Func kFuncs[{max(len(self.funcs), 1)}] = {{\n")
        o.extend(f"    {{func::{k}, {'filter' if k == 'kFiltered' else 'number'}::{how}, {'true' if add else 'false'}, {cond}, {a}, {b}, {c}}},\n"
                 for k, how, add, cond, a, b, c in self.funcs)
        o.append(f"}};\ninline constexpr Entry kEntries[{max(len(self.entries), 1)}] = {{\n")
        o.extend(f"    {{entry::{k}, {n}, {cond}, {a}, {refs}, {w & 0xFFFF}, {((w >> 16) ^ 0x80) - 0x80}}},\n"
                 for k, n, cond, a, refs, w in self.entries)
        o.append(f"}};\ninline constexpr Pool kPools[{max(len(self.pools), 1)}] = {{\n")
        o.extend(f"    {{{cond}, {entries}, {funcs}, {ne}, {n}, {lo}, {hi}}},\n" for cond, entries, ne, lo, hi, funcs, n in self.pools)
        o.append(f"}};\n// [0]: no table, or one without pools.\ninline constexpr Table kTables[{len(self.tables)}] = {{\n")
        o.extend(f"    {{{pools}, {funcs}, {np}, {nf}}},\n" for pools, funcs, np, nf in self.tables)
        o.append(f"}};\ninline constexpr unsigned short kRefs[{max(len(self.refs), 1)}] = {{\n")
        for k in range(0, len(self.refs), 24):
            o.append("    " + ", ".join(map(str, self.refs[k:k + 24])) + ",\n")
        o.append(f"}};\ninline constexpr float kFloats[{max(len(self.floats), 1)}] = {{" + ", ".join(cfloat32(x) for x in self.floats) + "};\n")
        o.append(f"inline constexpr ItemSet kItemSets[{max(len(self.item_sets), 1)}] = {{" +
                 ", ".join(f"{{{a}, {n}}}" for a, n in self.item_sets) + "};\n")
        o.append(f"inline constexpr unsigned short kSetItems[{max(len(self.set_items), 1)}] = {{" + ", ".join(map(str, self.set_items)) + "};\n")
        o.append(f"inline constexpr Enchanted kEnchanted[{max(len(self.enchanted), 1)}] = {{" +
                 ", ".join(f"{{{e}, {m}}}" for e, m in self.enchanted) + "};\n")
        o.append(f"inline constexpr List kLists[{max(len(self.lists), 1)}] = {{" + ", ".join(f"{{{a}, {n}}}" for a, n in self.lists) + "};\n")
        o.append(f"inline constexpr Stew kStews[{max(len(self.stews), 1)}] = {{" + ", ".join(f"{{{e}, {lo}, {hi}}}" for e, lo, hi in self.stews) + "};\n")
        o.append(f"inline constexpr std::string_view kInstruments[{max(len(self.instruments), 1)}] = {{" +
                 ", ".join(f'"{n}"' for n in self.instruments) + "};\n")
        o.append(f"inline constexpr Name kNames[{max(len(self.names), 1)}] = {{" + ", ".join(f"{{{c}, {a}, {n}}}" for c, a, n in self.names) + "};\n")
        o.append(f"inline constexpr unsigned char kNameBytes[{max(len(self.name_bytes), 1)}] = {{" + ", ".join(map(str, self.name_bytes)) + "};\n")
        o.append(f"inline constexpr Map kMaps[{max(len(self.maps), 1)}] = {{\n")
        o.extend(f'    {{"{dest}", {dec}, {zoom}, {radius}, {"true" if skip else "false"}}},\n' for dest, dec, zoom, radius, skip in self.maps)
        o.append("};\n")
        o.append(enchantments)
        o.append(f"// ItemTags.MAP_INVISIBILITY_EQUIPMENT (kItemSets): who wears one of these is on nobody's map.\n"
                 f"inline constexpr unsigned short kHidesFromMaps = {hides};\n")
        o.append(f"// The tables of containers, sorted by name.\ninline constexpr Chest kChests[{len(chests)}] = {{\n")
        o.extend(f'    {{"{name}", {at}, {"true" if self.makes_maps(at) else "false"}}},\n' for name, at in chests)
        o.append("};\n")
        o.append(f"// The tables of what a mob is made wearing (EquipmentTable), sorted by name.\ninline constexpr Chest kEquipment[{len(equipment)}] = {{\n")
        o.extend(f'    {{"{name}", {at}, false}},\n' for name, at in equipment)
        o.append("};\n")
        o.append(f"// The table of a block, by block id.\ninline constexpr unsigned short kTableOf[{len(tables)}] = {{\n")
        for k in range(0, len(tables), 24):
            o.append("    " + ", ".join(map(str, tables[k:k + 24])) + ",\n")
        o.append(f"}};\n// The table of an entity type (EntityType.getDefaultLootTable), by entity type id.\n"
                 f"inline constexpr unsigned short kEntityTable[{len(entity_tables)}] = {{\n")
        for k in range(0, len(entity_tables), 24):
            o.append("    " + ", ".join(map(str, entity_tables[k:k + 24])) + ",\n")
        o.append("};\n// The tables the game's code names for what a click on a block gives (BuiltInLootTables), as rows of kTables.\n")
        o.extend(f"inline constexpr unsigned short {k} = {at};\n" for k, at in interact.items())
        blocks = [at for k, at in interact.items() if k not in MOB_TABLES]
        o.append(f"// ...and by their place in gen_game.INTERACT_TABLES, from 1 (BlockTransform::loot).\n"
                 f"inline constexpr unsigned short kInteractTables[{len(blocks) + 1}] = {{0, {', '.join(map(str, blocks))}}};\n")
        rows = sorted((at, name) for name, at in self.table_ids.items() if at)
        o.append("// The tables that are named - all but the blocks' - by their row in kTables: which one a number stands for, where a data\n"
                 "// pack may have put another in its place.\nstruct NamedRow {\n    unsigned short table;\n    std::string_view name;\n};\n"
                 f"inline constexpr NamedRow kNamedRows[{len(rows)}] = {{\n")
        o.extend(f'    {{{at}, "{name}"}},\n' for at, name in rows)
        o.append("};\n")
        # Mob.dropCustomDeathLoot: what the enchantments say of the chance that something a mob wears drops - the two
        # effect components EnchantmentHelper asks for there, each of one enchantment in the jar.
        drops, keeps = [], []
        for name, eid in self.enchantment_ids.items():
            effects = self.read("enchantment", name).get("effects", {})
            if "minecraft:equipment_drops" in effects:
                e = effects["minecraft:equipment_drops"]
                want = {"enchanted": "attacker", "requirements": {"type": "minecraft:entity_properties", "entity": "attacker",
                                                                   "predicate": {"minecraft:entity_type": "minecraft:player"}}}
                value = e[0].get("effect", {}).get("value", {}) if len(e) == 1 else {}
                if len(e) != 1 or {k: v for k, v in e[0].items() if k != "effect"} != want or e[0]["effect"].get("type") != "minecraft:add" \
                        or value.get("type") != "minecraft:linear" or self.read("enchantment", name).get("slots") != ["mainhand"]:
                    die(f"{name}: its equipment_drops effect is not 'a player's main hand adds, by the level': {e}")
                drops.append((eid, value["base"], value["per_level_above_first"]))
            if "minecraft:prevent_equipment_drop" in effects:
                if effects["minecraft:prevent_equipment_drop"] != {}:
                    die(f"{name}: prevent_equipment_drop with conditions")
                keeps.append(eid)
        if len(drops) != 1 or not keeps:
            die(f"equipment_drops is the effect of {len(drops)} enchantments, prevent_equipment_drop of {len(keeps)}: server/items/loot.cpp has one and some")
        o.append("\n// Mob.dropCustomDeathLoot. The chance that something it wears drops (DropChances.DEFAULT_EQUIPMENT_DROP_CHANCE)\n"
                 "// is more by kDropsBase and kDropsPerLevel for each level past the first of enchantment kDropsEnchantment in a\n"
                 "// killing player's main hand (EQUIPMENT_DROPS); a stack with one of kNeverDrops stays (PREVENT_EQUIPMENT_DROP).\n"
                 f"inline constexpr unsigned kDropsEnchantment = {drops[0][0]};\n"
                 f"inline constexpr float kDropsBase = {cfloat32(drops[0][1])}, kDropsPerLevel = {cfloat32(drops[0][2])};\n"
                 f"inline constexpr unsigned short kNeverDrops[{len(keeps)}] = {{{', '.join(map(str, keeps))}}};\n")
        o.append("\n}  // namespace proto::gen::loot\n")
        return "".join(o)
