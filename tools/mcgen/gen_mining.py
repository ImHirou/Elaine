# SPDX-License-Identifier: GPL-3.0-or-later
"""Mining: what a block asks of whoever breaks it, and what a tool answers.

Emitted files:
  mining.hpp          by block: its destroy time (BlockBehaviour.Properties.destroyTime) and whether it drops only
                      to the right tool (requiresCorrectToolForDrops); the hook of its class that a player's
                      breaking runs, where the server has a word for it. By item: its default TOOL component as
                      rows - the rules in their order, each over a set of blocks (a tag or a list, flattened into
                      bits by block id). Include through src/item/tool.hpp.
  loot.hpp            the loot table of every block, as rows: pools, entries, conditions, functions
                      (LootCompiler). server/loot.cpp only.

Inputs: gamedata/states.json and blocks.json, items.json (`mcgen.py gamedata`), reports/item_components
(`mcgen.py reports`), the jar's block, item and enchantment tags, its loot tables and predicates.
"""
from __future__ import annotations

import json

from mcgen import die

# The methods of a block's class that only a player's breaking runs (ServerPlayerGameMode: attack and
# getDestroyProgress as it starts, playerWillDestroy, destroy and playerDestroy as it ends, spawnAfterBreak with the
# drops). A block that can be in the world by the server's own doing - a placeable one - and whose class overrides
# one of them is either here, with what the server does for it, or stops the generator: a block is not mined by
# half of its class. The blocks an imported or a generated world holds of other classes are mined by Block's own
# rules (docs/architecture.md, "Mining").
MINED_HOOKS = ("attack", "getDestroyProgress", "playerWillDestroy", "destroy", "playerDestroy", "spawnAfterBreak")
BLOCK_BASES = ("Block", "BlockBehaviour")
HOOK_KINDS = ["kNone", "kIce", "kInfested", "kExperience"]
MINING_HOOKS = {
    # TntBlock.playerWillDestroy primes an unstable TNT: block_kind::kTnt, in Game::player_will_destroy.
    ("playerWillDestroy", "TntBlock"): "kNone",
    # IceBlock.playerDestroy: water where the ice was, unless the tool keeps ice from melting.
    ("playerDestroy", "IceBlock"): "kIce",
    # InfestedBlock.spawnAfterBreak: a silverfish, unless the tool keeps it in.
    ("spawnAfterBreak", "InfestedBlock"): "kInfested",
    # DropExperienceBlock.spawnAfterBreak: experience orbs. There are none here: a gap with a name.
    ("spawnAfterBreak", "DropExperienceBlock"): "kExperience",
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
         enchantments: list) -> dict:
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
                "the hook (gen_mining.MINING_HOOKS, server/mining.cpp) or say what it would take")
        hooks.append(kinds.pop() if kinds and not own - set(MINING_HOOKS) else "kNone")

    # ---- tools
    for name, it in game["items"].items():
        for h in ITEM_MINING_HOOKS:
            if it["hooks"].get(h, "Item") != "Item" and (h, it["hooks"][h]) not in ITEM_HOOKS:
                die(f"{name}: {it['hooks'][h]}.{h} answers for itself - server/mining.cpp goes by the TOOL component")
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
             f"inline constexpr unsigned short kPreventsInfestedSpawns[] = {{{enchantment_tag('prevents_infested_spawns')}}};\n\n"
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
             f"inline constexpr std::string_view kSlotNames[{len(EQUIPMENT_SLOTS)}] = {{" +
             ", ".join(f'"{s}"' for s in EQUIPMENT_SLOTS) + "};  // EquipmentSlot.getSerializedName, by ordinal\n\n"
             "}  // namespace proto::gen::mining\n")
    loot = LootCompiler(vanilla, game, block_ids, item_ids, flatten_tags(vanilla.tags("item"), item_ids, "minecraft:item"),
                        enchantments)
    tables = [loot.table(name, game["blocks"][name].get("loot_table")) for name in names]
    return {"mining.hpp": "".join(o), "loot.hpp": loot.emit(hdr, tables, cfloat32)}


# ----------------------------------------------------------------------------- loot

# LootItemFunctions that copy what a block entity holds onto the stack it drops as. The game's own block
# entities have a name to give (CopyComponentsFunction with minecraft:custom_name alone: every container that
# is ported); these are of block entities the game keeps as a tag it does not read - a shulker box with what
# is in it, a banner with its patterns - and a block of theirs drops as a plain stack (docs/architecture.md,
# "Mining"). A set that is not here stops the generator.
UNREAD_COPIES = [
    ["minecraft:custom_name", "minecraft:container", "minecraft:lock", "minecraft:container_loot"],   # shulker boxes
    ["minecraft:custom_name", "minecraft:item_name", "minecraft:tooltip_display", "minecraft:banner_patterns",
     "minecraft:rarity"],                                                                              # banners
    ["minecraft:bees"],                                                                                # bee nests, beehives
    ["minecraft:pot_decorations"],                                                                     # the decorated pot
    ["minecraft:profile", "minecraft:note_block_sound", "minecraft:custom_name"],                      # the player head
]
# ...and CopyBlockState, which writes properties of the block into the stack's BLOCK_STATE: of blocks whose
# class is not ported, by property.
UNREAD_STATES = {"honey_level", "copper_golem_pose"}
# LootPoolEntries that are made by the block entity (DynamicLoot): the sherds of a decorated pot.
UNREAD_DYNAMIC = {"minecraft:sherds"}

COND_KINDS = ["kAllOf", "kAnyOf", "kInverted", "kSurvivesExplosion", "kMatchBlock", "kMatchTool", "kTableBonus",
              "kRandomChance", "kLocationCheck", "kEntity"]
FUNC_KINDS = ["kSetCount", "kApplyBonus", "kLimitCount", "kExplosionDecay", "kCopyName", "kCopyUnread"]
NUMBER_KINDS = ["kConstant", "kUniform", "kBinomial"]
FORMULAS = {"minecraft:ore_drops": "kOreDrops", "minecraft:uniform_bonus_count": "kUniformBonus",
            "minecraft:binomial_with_bonus_count": "kBinomialBonus"}
ENTRY_KINDS = ["kItem", "kAlternatives", "kDynamic"]
NONE = 0xFFFF


class LootCompiler:
    """The jar's loot tables of blocks as rows a small evaluator runs (server/loot.cpp): pools, entries,
    conditions and functions keep their names and their order - which is the order the draws are made in -
    and every one of them is a kind the evaluator has a case for. Anything else stops the generator."""

    def __init__(self, vanilla, game: dict, block_ids: dict, item_ids: dict, item_tags: dict, enchantments: list):
        self.vanilla, self.game, self.block_ids, self.item_ids, self.item_tags = vanilla, game, block_ids, item_ids, item_tags
        self.enchantment_ids = {name: i for i, name in enumerate(enchantments)}
        self.conds, self.funcs, self.entries, self.pools, self.tables = [], [], [], [], [(0, 0, 0, 0)]
        self.refs, self.floats, self.item_sets, self.set_items, self.enchanted = [], [], [], [], []
        self.block = ""
        self.where = ""

    # ---- small things
    def read(self, kind: str, name: str):
        path = f"data/minecraft/{kind}/{name.split(':', 1)[1]}.json"
        if path not in self.vanilla.names:
            die(f"{self.where}: {path} is not in the jar")
        return json.loads(self.vanilla.zip.read(path))

    def keys(self, obj: dict, allowed: set, what: str) -> None:
        if set(obj) - allowed:
            die(f"{self.where}: {what} with {sorted(set(obj) - allowed)}, which server/loot.cpp has no word for")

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
            if c["blocks"] != self.block:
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
        if kind == "minecraft:entity_properties":
            # An EntityPredicate that asks nothing holds for any entity, and for none without one.
            if c != {"type": kind, "entity": "this", "predicate": {}}:
                die(f"{self.where}: an entity_properties that asks more than whether an entity broke the block: {c}")
            return self.intern(self.conds, ("kEntity", 0, 0, 0, 0))
        die(f"{self.where}: loot condition {kind} is not one server/loot.cpp knows")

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
            elif f["include"] in UNREAD_COPIES:
                row = ("kCopyUnread", "kConstant", False, cond, 0, 0, 0)
            else:
                die(f"{self.where}: copy_components of {f['include']}: has the game come to read that block entity? (UNREAD_COPIES)")
        elif kind == "minecraft:copy_state":
            self.keys(f, {"type", "block", "properties", "condition"}, kind)
            if f["block"] != self.block or set(f["properties"]) - UNREAD_STATES:
                die(f"{self.where}: copy_state of {f['properties']} (UNREAD_STATES)")
            row = ("kCopyUnread", "kConstant", False, cond, 0, 0, 0)
        else:
            die(f"{self.where}: loot function {kind} is not one server/loot.cpp knows")
        if not all(-32768 <= v <= 32767 for v in row[4:6]):
            die(f"{self.where}: {kind} with a number past 16 bits")
        return self.intern(self.funcs, row)

    def func_list(self, m) -> tuple[int, int]:
        if m is None:
            return 0, 0
        ids = [self.func(f) for f in (m if isinstance(m, list) else [m])]
        return self.run(self.refs, ids), len(ids)

    # ---- entries, pools, tables
    def entry(self, e: dict) -> int:
        kind = e["type"]
        if "conditions" in e or "functions" in e or e.get("weight", 1) != 1 or e.get("quality", 0) != 0:
            die(f"{self.where}: an entry with a weight, or the loot table format changed")
        cond = self.cond(e.get("condition"))
        if kind == "minecraft:item":
            self.keys(e, {"type", "name", "condition", "modifier"}, kind)
            first, n = self.func_list(e.get("modifier"))
            return self.intern(self.entries, ("kItem", n, cond, self.item_ids[e["name"]], first))
        if kind == "minecraft:alternatives":
            self.keys(e, {"type", "children", "condition"}, kind)
            children = [self.entry(c) for c in e["children"]]
            return self.intern(self.entries, ("kAlternatives", len(children), cond, 0, self.run(self.refs, children)))
        if kind == "minecraft:dynamic":
            self.keys(e, {"type", "name", "condition"}, kind)
            if e["name"] not in UNREAD_DYNAMIC:
                die(f"{self.where}: dynamic loot {e['name']} (UNREAD_DYNAMIC)")
            return self.intern(self.entries, ("kDynamic", 0, cond, 0, 0))
        die(f"{self.where}: loot entry type {kind}")

    def table(self, block: str, name: str | None) -> int:
        """The table of a block, 0 for one that drops nothing."""
        if not name:
            return 0
        self.block, self.where = block, f"loot table of {block}"
        t = self.read("loot_table", name)
        self.keys(t, {"type", "pools", "modifier", "random_sequence"}, "a table")
        if t.get("type") != "minecraft:block":
            die(f"{self.where}: a table of type {t.get('type')}")
        pools = []
        for p in t.get("pools", []):
            # One roll, one entry (which may be a choice of alternatives): no weights are drawn.
            self.keys(p, {"rolls", "entries", "condition", "modifier"}, "a pool")
            if p["rolls"] != 1 or len(p["entries"]) != 1:
                die(f"{self.where}: a pool of {p['rolls']} rolls over {len(p['entries'])} entries - LootPool.addRandomItem draws then")
            first, n = self.func_list(p.get("modifier"))
            pools.append((self.cond(p.get("condition")), self.entry(p["entries"][0]), first, n))
        if not pools:
            return 0
        first, n = self.func_list(t.get("modifier"))
        row = (self.run(self.pools, pools), first, len(pools), n)
        return self.intern(self.tables, row)

    def emit(self, hdr: str, tables: list[int], cfloat32) -> str:
        o = [hdr, """
// The loot tables of blocks (data/minecraft/loot_table/blocks), as rows for server/loot.cpp: a table is pools,
// a pool one entry behind a condition, an entry an item or the first of its alternatives that holds, and
// functions shape the stack - the entry's, then the pool's, then the table's. Source: the jar.
namespace proto::gen::loot {

inline constexpr unsigned short kNone = 0xFFFF;
inline constexpr unsigned kMaxPools = %d;  // of one table
""" % max(np for _, _, np, _ in self.tables)]
        for ns, kinds in (("cond", COND_KINDS), ("func", FUNC_KINDS), ("number", NUMBER_KINDS + list(FORMULAS.values())), ("entry", ENTRY_KINDS)):
            o.append(f"namespace {ns} {{\n")
            o.extend(f"inline constexpr unsigned char {k} = {i};\n" for i, k in enumerate(kinds))
            o.append(f"}}  // namespace {ns}\n")
        o.append("""
// A condition. kAllOf / kAnyOf: `n` of kRefs from `a`. kInverted: `a`. kMatchBlock: property (stride `a`, `b`
// values) of the state is its value `c`. kMatchTool: the tool is of item set `a` (kNone: any) and has the `n`
// of kEnchanted from `b`. kTableBonus: a draw below kFloats[`b` + the level of enchantment `a`, the last of `n`
// at most]. kRandomChance: a draw below kFloats[`a`]. kLocationCheck: the block (short)`a` up is block `b`, and
// condition `c` holds for it. kEntity: an entity broke the block.
struct Cond {
    unsigned char kind, n;
    unsigned short a, b, c;
};
// A function, behind condition `cond`. kSetCount: a number of kind `how` - `a`; from `a` to `b`; `a` draws
// below kFloats[`c`] - which is the count, or with `add` is added to it. kApplyBonus: by formula `how`, the
// level of enchantment `b`, parameter `a` and kFloats[`c`]. kLimitCount: between `a` and `b`.
struct Func {
    unsigned char kind, how;
    bool add;
    unsigned short cond;
    short a, b;
    unsigned short c;
};
// An entry. kItem: item `a`, with `n` functions of kRefs from `refs`. kAlternatives: the first of the `n`
// entries of kRefs from `refs` whose condition holds.
struct Entry {
    unsigned char kind, n;
    unsigned short cond, a, refs;
};
struct Pool {
    unsigned short cond, entry, funcs;  // `nfuncs` of kRefs from `funcs`
    unsigned char nfuncs;
};
struct Table {
    unsigned short pools, funcs;
    unsigned char npools, nfuncs;
};
struct ItemSet {
    unsigned short first, n;  // of kSetItems, sorted
};
struct Enchanted {
    unsigned short enchantment, min;
};
""")
        o.append(f"inline constexpr Cond kConds[{max(len(self.conds), 1)}] = {{\n")
        o.extend(f"    {{cond::{k}, {n}, {a}, {b}, {c}}},\n" for k, n, a, b, c in self.conds)
        o.append(f"}};\ninline constexpr Func kFuncs[{max(len(self.funcs), 1)}] = {{\n")
        o.extend(f"    {{func::{k}, number::{how}, {'true' if add else 'false'}, {cond}, {a}, {b}, {c}}},\n"
                 for k, how, add, cond, a, b, c in self.funcs)
        o.append(f"}};\ninline constexpr Entry kEntries[{max(len(self.entries), 1)}] = {{\n")
        o.extend(f"    {{entry::{k}, {n}, {cond}, {a}, {refs}}},\n" for k, n, cond, a, refs in self.entries)
        o.append(f"}};\ninline constexpr Pool kPools[{max(len(self.pools), 1)}] = {{\n")
        o.extend(f"    {{{cond}, {entry}, {funcs}, {n}}},\n" for cond, entry, funcs, n in self.pools)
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
        o.append(f"// The table of a block, by block id.\ninline constexpr unsigned short kTableOf[{len(tables)}] = {{\n")
        for k in range(0, len(tables), 24):
            o.append("    " + ", ".join(map(str, tables[k:k + 24])) + ",\n")
        o.append("};\n\n}  // namespace proto::gen::loot\n")
        return "".join(o)
