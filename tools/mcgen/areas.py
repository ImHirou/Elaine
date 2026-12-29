# SPDX-License-Identifier: GPL-3.0-or-later
"""How far each area of the game is: whether what is said to be done is, and the lists of README.md's Roadmap -
in progress, next and later. Called by roadmap.py, which writes them there.

What can be read off the jar and the generator is read, not kept by hand:
  recipes         every recipe of the jar is made (Recipes is done): one of a kind the generator
                  does not emit (RECIPES_MADE) stops the script
  blocks          every block of the jar can be placed, or set by a command (Blocks is done):
                  one that cannot stops the script; docs/blocks-roadmap.md lists them all
  items           every item that is not a block is done by what its class, its components, its block and the block it is
                  made for are here (ITEM_CLASSES, ITEM_COMPONENTS, MADE_FOR; Items is done): one that
                  is not stops the script
  enchantments    every enchantment of the jar has a row below (Enchanting is done): a new one, or
                  one that is not done, stops the script
  commands        every command that a dedicated server has is registered (Commands is done): one that is
                  not stops the script, but for those of roadmap.NOT_A_SERVERS
  mobs            every entity type that is a Mob is ported whole (Mobs is done), but for what
                  MOBS_MAY_LACK names: one that is not stops the script
(A block entity is done with its block: Blocks is, and stops the script for one that cannot be placed.)
What is not in the jar - which parts of an area in progress are done, what is missing - is IN_PROGRESS below, written
from docs/status.md and docs/conventions/: when a row there changes, the area here changes with it. So are the plans
(NEXT, LATER). What is done is docs/status.md's to say.
"""
from __future__ import annotations

import json
import re

import gen_brains
import gen_game
import gen_mobs
from mcgen import die

DONE, PART, TODO = 2, 1, 0
STATES = {"done": DONE, "part": PART, "todo": TODO}

# ---------------------------------------------------------------------------------------------------- recipes

# What the generator turns into tables the server crafts and cooks with (gen_game.Recipes.build).
RECIPES_MADE = {"minecraft:crafting_shaped", "minecraft:crafting_shapeless", "minecraft:crafting_transmute", *gen_game.COOKING,
                *gen_game.SPECIAL_CRAFTING, "minecraft:stonecutting", "minecraft:smithing_transform", "minecraft:smithing_trim",
                "minecraft:brewing"}


def unmade_recipes(vanilla) -> dict[str, int]:
    """The kinds of recipe of the jar that the server does not make, each with how many recipes are of it."""
    out: dict[str, int] = {}
    prefix = "data/minecraft/recipe/"
    for n in sorted(vanilla.names):
        if n.startswith(prefix):
            kind = json.loads(vanilla.zip.read(n))["type"]
            if kind not in RECIPES_MADE:
                out[kind] = out.get(kind, 0) + 1
    return out


# ---------------------------------------------------------------------------------------------------- enchantments

# Every enchantment of the jar: (state, what is missing). What an enchantment does is the effects in its file;
# which of those the server runs is gen_combat's and gen_mining's (and NOT_SHOT, LEFT_OUT there).
ENCHANTMENTS = {
    "aqua_affinity": ("done", ""), "bane_of_arthropods": ("done", ""), "binding_curse": ("done", ""),
    "blast_protection": ("done", ""), "breach": ("done", ""),
    "channeling": ("done", ""),
    "density": ("done", ""), "depth_strider": ("done", ""), "efficiency": ("done", ""), "feather_falling": ("done", ""),
    "fire_aspect": ("done", ""), "fire_protection": ("done", ""), "flame": ("done", ""), "fortune": ("done", ""),
    "frost_walker": ("done", ""),
    "impaling": ("done", ""),
    "infinity": ("done", ""), "knockback": ("done", ""), "looting": ("done", ""),
    "loyalty": ("done", ""),
    "luck_of_the_sea": ("done", ""),
    "lunge": ("done", ""),
    "lure": ("done", ""),
    "mending": ("done", ""),
    "multishot": ("done", ""),
    "piercing": ("done", ""),
    "power": ("done", ""), "projectile_protection": ("done", ""), "protection": ("done", ""), "punch": ("done", ""),
    "quick_charge": ("done", ""),
    "respiration": ("done", ""),
    "riptide": ("done", ""),
    "sharpness": ("done", ""), "silk_touch": ("done", ""), "smite": ("done", ""),
    "soul_speed": ("done", ""),
    "sweeping_edge": ("done", ""), "swift_sneak": ("done", ""), "thorns": ("done", ""), "unbreaking": ("done", ""),
    "vanishing_curse": ("done", ""), "wind_burst": ("done", ""),
}


def unfinished_enchantments(vanilla) -> None:
    """Stops the script at an enchantment of the jar that has no row, or whose row is not done."""
    names = [e.split(":", 1)[1] for e in vanilla.entries("enchantment")]
    unknown = sorted(set(names) - set(ENCHANTMENTS))
    if unknown:
        die(f"enchantments of the jar with no row in areas.ENCHANTMENTS: {unknown}")
    gone = sorted(set(ENCHANTMENTS) - set(names))
    if gone:
        die(f"areas.ENCHANTMENTS names what is no enchantment of the jar: {gone}")
    lacking = [n for n in names if ENCHANTMENTS[n][0] != "done"]
    if lacking:
        die(f"enchantments that are not done (Enchanting is): {lacking}")


# ---------------------------------------------------------------------------------------------------- mobs

# What the port of a mob may leave out (gen_mobs.PORTED_MOBS and mobs/<family>.py: a method whose word is "left out: ...", a goal
# that is "left_out") and be done all the same: nobody could notice it, or it is an area's that is not here at all.
MOBS_MAY_LACK = {
    "get": "what a stack takes of a mob: no path makes a stack of one",
    "followMommy": "a horse's and a llama's way to its mother: nobody follows it, and only a tag has one make it",
    "wantsItem": "a pillager's white banner: never asked",
}


def unfinished_mobs(game: dict) -> list[str]:
    """What keeps a mob of the jar from being done: a class of its chain that is not ported, or more left out of one than
    MOBS_MAY_LACK. (The ender dragon has no classes there: it is server/end/dragon.cpp's.)"""
    lacking = [f"the goal {name}" for name, kind in gen_mobs.GOALS.items() if "left_out" in kind and name not in MOBS_MAY_LACK]
    for t in game["entities"]["types"]:
        chain = t["class"]
        if "Mob" not in chain or t["name"] == "minecraft:ender_dragon":
            continue
        for cls in chain[:chain.index("Mob")]:
            if cls not in gen_mobs.PORTED_MOBS or "left_out" in gen_brains.BRAINS.get(cls, {}):
                lacking.append(f"{t['name']}: {cls} is not ported")
                continue
            lacking += [f"{t['name']}: {cls}.{method} is {word}" for method, word in gen_mobs.PORTED_MOBS[cls]["declares"].items()
                        if word.startswith("left out") and method not in MOBS_MAY_LACK]
    return lacking


# ---------------------------------------------------------------------------------------------------- items

# Every item that is no block (of its own name). An item is done when everything
# vanilla does with it is done here: what its class does (the hooks of Item it overrides: use, useOn,
# interactLivingEntity...), what its own components do (food, tool, weapon, equippable...), the block it places, and
# the block it is made for. What is crafted of it is the recipes'; what a mob or a dispenser makes of it, the
# mob's and the dispenser's.

# Hooks of Item that only a client runs: what a stack is called, its glint, its tooltip, its bar.
QUIET_HOOKS = {"appendHoverText", "getBarColor", "getBarWidth", "getDefaultInstance", "getName", "getTooltipImage",
               "isBarVisible", "isFoil", "shouldPrintOpWarning", "toString"}

# Item classes the server does not run whole: (state, what is missing). One that is ported (gen_game.PORTED_ITEMS) is
# here for what its port leaves out. A class that overrides a hook not quiet, in neither table, stops the script.
ITEM_CLASSES = {
    "SpawnEggItem": ("done", ""),
    "MinecartItem": ("done", ""),
    "LeadItem": ("done", ""),
    "KnowledgeBookItem": ("done", ""),
}

# Components an item has of its own (reports/item_components) that only a client reads, or that another thing runs:
# a block's menu (fuel, compost, brewing, trims, enchanting, repairing), a dispenser (dispense_behavior), a mob (villager food, what a mob sees), or
# the class, which ITEM_CLASSES speaks for (a bundle's contents, an egg's mob, a map's marks...).
QUIET_COMPONENTS = {
    "attack_animation", "attribute_modifiers", "break_sound", "enchantments", "interact_animation", "item_model",
    "item_name", "lore", "max_stack_size", "rarity", "repair_cost", "tooltip_display", "use_effects",
    "enchantment_glint_override", "enchantable", "repairable", "cooking_fuel", "compostable", "brewing_fuel",
    "provides_trim_material", "villager_food", "mob_visibility", "potion_contents", "potion_duration_scale", "dye",
    "bundle_contents", "container", "map_decorations", "chicken/variant", "entity_data", "bucket_entity_data",
    "charged_projectiles", "debug_stick_state", "fireworks", "instrument", "recipes", "writable_book_content",
    "cushion/color", "banner_patterns", "dispense_behavior",
}
# ...and the components that are the item's to run: what each leaves it at. (equippable and block_transformer are
# decided in item_state; what is made for a block, by MADE_FOR.)
ITEM_COMPONENTS = {
    # eaten and drunk (server/items/eating.cpp, gen_food.py)
    "food": ("done", ""), "consumable": ("done", ""), "use_remainder": ("done", ""), "use_cooldown": ("done", ""),
    "suspicious_stew_effects": ("done", ""), "ominous_bottle_amplifier": ("done", ""),
    # mining, and what wears (server/blocks/mining.cpp)
    "tool": ("done", ""), "damage": ("done", ""), "max_damage": ("done", ""),
    # a hit and what keeps it off (server/entities/combat.cpp, gen_combat.py)
    "weapon": ("done", ""), "damage_type": ("done", ""), "attack_range": ("done", ""), "kinetic_weapon": ("done", ""),
    "piercing_weapon": ("done", ""), "minimum_attack_charge": ("done", ""), "blocks_attacks": ("done", ""),
    "death_protection": ("done", ""),   # a totem (server/entities/effects.cpp)
    "damage_resistant": ("done", ""),   # what does not burn, or survives an explosion, as an item on the ground
    "glider": ("done", ""),             # it wears, a wall flown into hurts, a rocket pushes (server/entities/fireworks.cpp)
}
# What an animal wears and an animal here can be given, by how the item's name ends.
WORN_BY_ANIMALS = [
    ("_horse_armor", ("done", "")),
    ("_nautilus_armor", ("done", "")),
    ("wolf_armor", ("done", "")),
    ("saddle", ("done", "")),
    ("_harness", ("done", "")),
]
# What an item is made for and nothing else: the block, and what is missing while it cannot be placed. By component,
# by class or by item.
MADE_FOR = {
    "jukebox_playable": ("minecraft:jukebox", "Needs a jukebox."),
    "provides_banner_patterns": ("minecraft:loom", "Needs a loom."),
    "provides_pottery_pattern": ("minecraft:decorated_pot", "Needs a decorated pot."),
    "stored_enchantments": ("minecraft:anvil", "Needs an anvil."),
    "SmithingTemplateItem": ("minecraft:smithing_table", "Needs a smithing table."),
    "trial_key": ("minecraft:vault", "Needs a vault."),
    "ominous_trial_key": ("minecraft:vault", "Needs a vault."),
}


def item_state(name: str, item: dict, comps: dict, placeable: dict[str, bool]) -> tuple[int, str]:
    """What an item is here, and what it is missing: the least of what its class, components and blocks leave it."""
    parts: list[tuple[int, str]] = []
    cls = item["class"][0]
    if "block" in item:
        # BlockItem and its kin: placed as roadmap.py has its block, the item's class checked with it (gen.py).
        if not placeable[item["block"]]:
            parts.append((TODO, f"Needs {item['block'].split(':', 1)[1]}."))
    else:
        if cls in gen_game.PORTED_ITEMS:
            gen_game.ported_item(item)  # (stops where the class overrides other hooks than its port was written for)
        if cls in ITEM_CLASSES:
            state, note = ITEM_CLASSES[cls]
            parts.append((STATES[state], note))
        elif cls not in gen_game.PORTED_ITEMS and set(item["hooks"]) - QUIET_HOOKS:
            die(f"{name}: its class {cls} overrides {sorted(set(item['hooks']) - QUIET_HOOKS)}, and neither "
                "gen_game.PORTED_ITEMS nor areas.ITEM_CLASSES says what of it the server does")
        if cls == "BoneMealItem" and gen_game.UNPORTED_BONEMEAL:
            what = [re.sub(r"(?<!^)(?=[A-Z])", " ", c.removesuffix("Block")).lower() for c in gen_game.UNPORTED_BONEMEAL]
            parts.append((PART, f"Grows no {', '.join(what)} yet."))  # (SmallDripleafBlock: "small dripleaf")
    for key, value in comps.items():
        c = key.split(":", 1)[1]
        if c in QUIET_COMPONENTS or c in MADE_FOR:
            continue
        if c == "equippable":
            # What lists who may wear it lists no player (gen.py checks: kEquipRestricted); a body and a saddle are
            # an animal's: WORN_BY_ANIMALS says which are. A player's goes on by a click.
            if value.get("allowed_entities") or value["slot"] in ("body", "saddle"):
                state, note = next((said for end, said in WORN_BY_ANIMALS if name.endswith(end)), ("todo", "No mob wears it yet."))
                parts.append((STATES[state], note))
        elif c == "block_transformer":
            if value not in gen_game.PORTED_TRANSFORMERS:
                parts.append((TODO, "Transforms no block yet."))
        elif c in ITEM_COMPONENTS:
            state, note = ITEM_COMPONENTS[c]
            if note:
                parts.append((STATES[state], note))
        else:
            die(f"{name}: its component {c} is in neither areas.QUIET_COMPONENTS nor ITEM_COMPONENTS")
    for key in [k.split(":", 1)[1] for k in comps] + [cls, name.split(":", 1)[1]]:
        if key in MADE_FOR and not placeable[MADE_FOR[key][0]]:
            parts.append((TODO, MADE_FOR[key][1]))
    if not parts:
        return DONE, ""
    return min(s for s, _ in parts), " ".join(dict.fromkeys(n for _, n in parts))


def unfinished_items(game: dict, placeable: dict[str, bool], components) -> list[str]:
    """The items of the jar that are no block and that the server does not run whole, each with what is missing."""
    shown = [n for n in game["items"] if n not in game["blocks"]]  # (air is a block)
    own = {}
    for n in shown:
        path = components / (n.split(":", 1)[1] + ".json")
        if not path.exists():
            die(f"no default components for {n} - run: mcgen.py reports")
        own[n] = json.loads(path.read_text())["components"]
    classes = {c for i in game["items"].values() for c in i["class"]}
    gone = sorted(set(ITEM_CLASSES) - classes)
    if gone:
        die(f"areas.ITEM_CLASSES names what is no item class of the jar: {gone}")
    known = classes | {k.split(":", 1)[1] for c in own.values() for k in c} | {n.split(":", 1)[1] for n in shown}
    gone = sorted(k for k, (block, _) in MADE_FOR.items() if k not in known or block not in placeable)
    if gone:
        die(f"areas.MADE_FOR names what is no component, item class or item of the jar, or no block: {gone}")
    lacking = []
    for n in shown:
        state, note = item_state(n, game["items"][n], own[n], placeable)
        if state != DONE:
            lacking.append(f"{n}: {note}")
    return lacking


# ---------------------------------------------------------------------------------------------------- the roadmap

# README.md's Roadmap (In progress, and Plans: next and later), written by roadmap.py from the lists below (docs/status.md
# says the same for people who read the code). An area is in progress, next (decided, and up after what is being done) or
# later; one that is done leaves the lists. Names are broad: what belongs to an area that is listed has no entry of its own.

# (title, its parts: [(name, "done" | "part" | "todo", what is missing)]). How far each is, is counted, never written by hand.
IN_PROGRESS: list = [
    ("Data packs", [
        # with every /reload
        ("Folders and .zips, their order, overlays and filters", "done", ""),
        ("/datapack, /reload and /schedule", "done", ""),
        ("Functions, on load and with every tick too", "done", ""),
        ("Loot tables, predicates, item modifiers", "done", ""),
        ("Recipes", "done", ""),
        ("Advancements", "part", "One that asks whether you are in a structure is told no, but for some ten of the game's own."),
        ("Structures for structure blocks and /place", "done", ""),
        ("Tags", "done", ""),
        # as the server starts
        ("What villagers and the wandering trader sell", "done", ""),
        ("Trial spawners", "done", ""),
        ("What an axe, a hoe and a shovel make of a block", "done", ""),
        ("What a dispenser does with an item", "done", ""),
        ("How blocks sound", "done", ""),
        ("What mobs' equipment is enchanted with", "done", ""),
        ("Animals of other looks and voices", "done", ""),
        ("What sulfur cubes make of a block", "done", ""),
        ("Paintings, music discs and goat horns", "done", ""),
        ("Armor trims, banner and pot patterns", "done", ""),
        ("Dialogs and chat types", "done", ""),
        ("Tests for /test", "done", ""),
        ("Enchantments", "done", ""),
        ("Damage types", "done", ""),
        ("Clocks and timelines", "done", ""),
        # the world
        ("Biomes", "done", ""),
        ("Trees, ores and plants", "done", ""),
        ("Structures in new land", "done", ""),
        ("Terrain", "done", ""),
        ("Dimensions", "done", ""),
        ("Presets for a new world", "done", ""),
        ("The three experimental packs of the game", "part", "A world can be made with trade_rebalance; the other two change what the game itself does, and are not here."),
    ]),
]
NEXT: list = []
LATER = [
    "500 players in online mode", "Plugins (WASM)",
]


def all_done(vanilla, game: dict) -> None:
    """Enchanting and Mobs are done: an enchantment or a mob of the jar that is not stops the script."""
    unfinished_enchantments(vanilla)
    if lacking := unfinished_mobs(game):
        die(f"mobs that are not done (Mobs is): {lacking}")


def roadmap() -> tuple[list[tuple[str, int, int, int]], list[str]]:
    """The areas in progress, each (title, parts done, in part, of), and the plans, next before later."""
    titles = [t for t, _ in IN_PROGRESS] + NEXT + LATER
    twice = sorted({t for t in titles if titles.count(t) > 1})
    if twice:
        die(f"in two places of the roadmap (areas.py): {twice}")
    progress = []
    for title, parts in IN_PROGRESS:
        states = [STATES[state] for _, state, _ in parts]
        progress.append((title, states.count(DONE), states.count(PART), len(states)))
    return progress, NEXT + LATER
