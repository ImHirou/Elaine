# SPDX-License-Identifier: GPL-3.0-or-later
"""What the website says about each area of the game: the pages of
the areas in progress (site/areas.js, drawn by site/area.js), and the roadmap - what is done, in
progress, next and later, and what was done lately (site/roadmap.html; README.md has what is not done). Called by roadmap.py,
which writes all of them.

What can be read off the jar and the generator is read, not kept by hand:
  recipes         every recipe of the jar is made (Recipes is done, so it has no page): one of a kind the generator
                  does not emit (RECIPES_MADE) stops the script
  blocks          every block of the jar can be placed, or set by a command (Blocks is done, so it has no page either):
                  one that cannot stops the script; docs/blocks-roadmap.md lists them all
  items           every item that is not a block is done by what its class, its components, its block and the block it is
                  made for are here (ITEM_CLASSES, ITEM_COMPONENTS, MADE_FOR; Items is done, so it has no page): one that
                  is not stops the script
  enchantments    every enchantment of the jar has a row below (Enchanting is done, so it has no page): a new one, or
                  one that is not done, stops the script
  commands        every command that a dedicated server has is registered (Commands is done, so it has no page): one that is
                  not stops the script, but for those of roadmap.NOT_A_SERVERS
  mobs            every entity type that is a Mob is ported whole (Mobs is done, so it has no page), but for what
                  MOBS_MAY_LACK names: one that is not stops the script
(A block entity is done with its block: Blocks is, and stops the script for one that cannot be placed.)
What is not in the jar - which parts of an area in progress are done, what is missing - is AREAS below, written
from docs/status.md and docs/conventions/: when a row there changes, the area here changes with it. So are the lists
of the roadmap (DONE_AREAS, IN_PROGRESS, NEXT, LATER, RECENT); its counts are the pages' own.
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
        die(f"enchantments of the jar with no row in site_areas.ENCHANTMENTS: {unknown}")
    gone = sorted(set(ENCHANTMENTS) - set(names))
    if gone:
        die(f"site_areas.ENCHANTMENTS names what is no enchantment of the jar: {gone}")
    lacking = [n for n in names if ENCHANTMENTS[n][0] != "done"]
    if lacking:
        die(f"enchantments that are not done (Enchanting is, in site_areas.DONE_AREAS): {lacking}")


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
                "gen_game.PORTED_ITEMS nor site_areas.ITEM_CLASSES says what of it the server does")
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
            die(f"{name}: its component {c} is in neither site_areas.QUIET_COMPONENTS nor ITEM_COMPONENTS")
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
        die(f"site_areas.ITEM_CLASSES names what is no item class of the jar: {gone}")
    known = classes | {k.split(":", 1)[1] for c in own.values() for k in c} | {n.split(":", 1)[1] for n in shown}
    gone = sorted(k for k, (block, _) in MADE_FOR.items() if k not in known or block not in placeable)
    if gone:
        die(f"site_areas.MADE_FOR names what is no component, item class or item of the jar, or no block: {gone}")
    lacking = []
    for n in shown:
        state, note = item_state(n, game["items"][n], own[n], placeable)
        if state != DONE:
            lacking.append(f"{n}: {note}")
    return lacking


# ---------------------------------------------------------------------------------------------------- the areas

# The areas in progress whose parts no table says: (id, title, summary, groups); groups: [(title or "",
# [(name, "done" | "part" | "todo", note)])]. Written from docs/status.md and docs/conventions/ - keep them in step.
# (A Done area has no page: the roadmap says it is done.)
AREAS: list = [
    ("datapacks", "Data packs",
     "Put a folder or a .zip into the world's datapacks/: what it says takes the place of the game's own, as on a vanilla server. Every kind of "
     "file that a pack may hold is read. What is left is making the worlds of large packs faster.",
     [("With every /reload", [
         ("Folders and .zips, their order, overlays and filters", "done", ""),
         ("/datapack, /reload and /schedule", "done", ""),
         ("Functions, on load and with every tick too", "done", ""),
         ("Loot tables, predicates, item modifiers", "done", ""),
         ("Recipes", "done", ""),
         ("Advancements", "part", "One that asks whether you are in a structure is told no, but for some ten of the game's own."),
         ("Structures for structure blocks and /place", "done", ""),
         ("Tags", "done", ""),
     ]), ("As the server starts", [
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
     ]), ("The world", [
         ("Biomes", "done", ""),
         ("Trees, ores and plants", "done", ""),
         ("Structures in new land", "done", ""),
         ("Terrain", "done", ""),
         ("Dimensions", "done", ""),
         ("Presets for a new world", "done", ""),
         ("The three experimental packs of the game", "part", "A world can be made with trade_rebalance; the other two change what the game itself does, and are not here."),
     ])]),
]


def areas(version: str, vanilla, game: dict) -> dict:
    out = []
    for aid, atitle, summary, groups in AREAS:
        out.append({"id": aid, "title": atitle, "summary": summary,
                    "groups": [[g, [[n, STATES[s], note] for n, s, note in rows]] for g, rows in groups]})
    unfinished_enchantments(vanilla)
    if lacking := unfinished_mobs(game):
        die(f"mobs that are not done (Mobs is, in site_areas.DONE_AREAS): {lacking}")
    return {"version": version, "areas": out}


# ---------------------------------------------------------------------------------------------------- the roadmap

# README.md's Roadmap (In progress, and Plans: next and later) and site/roadmap.html, both written by roadmap.py from the lists below (docs/status.md says
# the same for people who read the code). An area is done, in progress, next (decided, and up after what is being
# done) or later. When one starts or ends, it moves here, and what a player would notice gets a line in RECENT.
# Names are broad: what belongs to an area that is listed (item frames to Items, block entities to Blocks) has no entry
# of its own.
DONE_AREAS = [
    "Protocol 26.4.1", "Chunks & light", "World saving & Anvil import", "Terrain generation", "Nether", "The End", "Blocks",
    "Redstone", "Physics", "Items", "Recipes", "Enchanting", "Mobs", "Villagers & trading", "Vehicles", "Combat",
    "Health & hunger", "Experience", "Effects & attributes", "Game modes", "Day, night & weather", "Chat",
    "Advancements & statistics", "Scoreboards & teams", "Whitelist & bans", "World border", "Movement checks", "Secure chat",
    "RCON", "Proxy support", "Server options", "Commands",
]
# (title, what counts it): the id of an area page (AREAS, or one of the pages areas() makes). How far each is, is never
# written by hand.
IN_PROGRESS = [("Data packs", "datapacks")]
NEXT = []
LATER = [
    "500 players in online mode", "Plugins (WASM)",
]
# What a name of NEXT or LATER does not say by itself: shown under it on the site.
ROADMAP_NOTES = {
    "500 players in online mode": "Encryption has left the tick threads. A crowd of 500 is still to be measured with it.",
}
# What was done lately, the newest first: (date, the area of the roadmap it is in, what, the page that tells of it -
# "" for an area that has none). The roadmap shows the first six.
RECENT = [
    ("2026-12-29", "Protocol 26.4.1", "The server is of Minecraft 26.4.1 now, and a world that it saved on 26.3 or 26.4 is opened as it is.", ""),
    ("2026-12-29", "Terrain generation", "Ice caves are there, with icicles, ice crystals and brittle ice, and in them frostbites, which throw balls of ice "
     "and freeze whom they hit.", ""),
    ("2026-12-28", "World saving & Anvil import", "A vanilla world that was made with more dimensions than three keeps them all, and its redstone clocks, its weather and its "
     "scheduled ticks go on where they stopped.", ""),
    ("2026-12-28", "Data packs", "Data packs bring dimensions of their own, and say the overworld, the nether and the end anew - of terrain, of flat layers with villages on "
     "them, or empty -, up to 4064 blocks high. Each runs on a thread of its own.", "area.html?a=datapacks"),
    ("2026-12-28", "Terrain generation", "A new world may be of large biomes or amplified, as level-type says it - or of whatever a data pack calls a world.", ""),
    ("2026-12-27", "Data packs", "Data packs that change the terrain work: their mountains, caves, biomes, trees and structures are where vanilla has them, block for "
     "block. The worlds of the largest take their time to be made.", "area.html?a=datapacks"),
    ("2026-12-27", "Data packs", "Data packs change what a block, an item or a mob is counted among (tags), and say how time runs and what a dimension is like: when "
     "monsters burn, where one may sleep, how bright a night is.", "area.html?a=datapacks"),
    ("2026-12-27", "Nether", "Respawn anchors work in the nether: charge one with glowstone, click it, and you come back there.", ""),
    ("2026-12-27", "Items", "A recovery compass still points to where you died after you have been away.", ""),
    ("2026-12-27", "Data packs", "Enchantments of data packs do what they say: what a hit is worth and what comes of it, what happens where their wearer "
     "goes, explosions, functions - and damage types of a pack's own.", "area.html?a=datapacks"),
    ("2026-12-27", "Data packs", "Data packs bring advancements of their own: new tabs, toasts and rewards - and all the packs that use one to run a "
     "function when something happens.", "area.html?a=datapacks"),
    ("2026-12-27", "Data packs", "Data packs add, change and take away recipes - crafting, smelting, stonecutting, smithing and brewing -, and after a "
     "/reload they are in the recipe book.", "area.html?a=datapacks"),
    ("2026-12-27", "Data packs", "Data packs bring animals of other looks and voices, paintings, music discs, goat horns, armor trims, banner patterns "
     "and dialogs.", "area.html?a=datapacks"),
    ("2026-12-27", "Data packs", "Data packs say what villagers and the wandering trader sell, what a trial spawner makes and what an axe makes of a "
     "block.", "area.html?a=datapacks"),
    ("2026-12-27", "Items", "A stack does what it says of itself, whatever its item is: a stick mines, stabs or keeps off blows, a stone is eaten, "
     "worn, burnt in a furnace or saves your life. And in adventure mode can_break and can_place_on count.", ""),
    ("2026-12-27", "Data packs", "A data pack can be taken out of a world again: an item, an animal or a painting that was of it loses that, and "
     "nothing else is lost. And a /reload is in force in every dimension at one moment.", "area.html?a=datapacks"),
    ("2026-12-27", "Redstone", "Hoppers and droppers fill a composter from above, and a hopper under it takes the bone meal.", ""),
    ("2026-12-27", "Commands", "Every command of a vanilla server is here. The last of them: /test, which runs a data pack's tests; /debug function, "
     "which writes down what a function did, line by line; and /perf, which says in ten seconds what a slow server is slow at.", ""),
    ("2026-12-26", "Commands", "Vanilla's commands are here but for three: /execute, /function and /return, /data, /loot, /clone, /place, "
     "/title, /particle and some thirty more - and all of its game rules.", ""),
    ("2026-12-26", "Data packs", "Put a folder or a .zip into the world's datapacks/ and /reload: its functions run - on load, with every "
     "tick, or later with /schedule -, its loot tables take the place of the game's, and its structures can be placed.", ""),
    ("2026-12-26", "Movement checks", "Who walks through a wall is put back, and who hangs in the air is put out - unless allow-flight in "
     "server.properties lets them.", ""),
    ("2026-12-26", "Secure chat", "Chat is signed in online mode: clients check who said what. Where enforce-secure-profile is on, who has no "
     "chat key cannot speak, as on a vanilla server.", ""),
    ("2026-12-26", "Proxy support", "The server runs behind Velocity, BungeeCord and HAProxy: skins, UUIDs and addresses come through.", ""),
    ("2026-12-26", "Server options", "elaine.json: leave out what a server does not need - the nether, the end, statistics, advancements, "
     "hunger, mobs' minds and more - and pay nothing for it. And a server that nobody is on sleeps.", ""),
    ("2026-12-26", "RCON", "The remote console: RCON clients and panels run commands and see what came of them; the query answers too.", ""),
    ("2026-12-26", "Scoreboards & teams", "The locator bar: other players show on it, by their place or the way there, in the colour of their "
     "team - and /waypoint paints them.", ""),
    ("2026-12-26", "World border", "/worldborder works, in each dimension by itself: the border grows and shrinks, throws arrows back, hurts "
     "whoever is outside, and stops hoppers, pistons and hands there. The world keeps it, and one from a vanilla world comes along.", ""),
    ("2026-12-23", "Advancements & statistics", "Advancements are made: pick up cobblestone and it is Stone Age, build a beacon, breed the "
     "animals, find a stronghold, win a raid. They slide in at the corner, are told to everybody and fill their screen; /advancement gives and "
     "takes them.", ""),
    ("2026-12-23", "Advancements & statistics", "The statistics screen is filled: how far you walked, swam, rode and fell, what you mined, "
     "crafted, used and dropped, whom you killed and what killed you.", ""),
    ("2026-12-23", "Recipes", "The recipe book works: what you pick up and make teaches you recipes, and a click lays one into the grid. With "
     "it come the knowledge book, /recipe and the rule limited_crafting.", ""),
    ("2026-12-23", "Scoreboards & teams", "/scoreboard and /trigger count whatever can be counted, in the sidebar, the player list and under "
     "the name; /team makes teams, of mobs too - names, chat, friendly fire, pushing and death messages go by them. All three dimensions "
     "share them, and the world keeps them.", ""),
    ("2026-12-23", "Whitelist & bans", "A server can be closed: /whitelist, /ban, /ban-ip and their kin, in vanilla's files. Who is banned is "
     "told why, and until when - and a player who has never been here can be named too.", ""),
    ("2026-12-23", "Items", "Every item does what it does in vanilla: the knowledge book was the last.", ""),
    ("2026-12-23", "Commands", "/item is here: put stacks into any slot of a player, a mob, a chest or a minecart, copy them "
     "from one to another, and change what lies there with a loot modifier.", ""),
    ("2026-12-23", "Villagers & trading", "Villagers live: they take up a trade where a workplace is free, work, meet "
     "at the bell, sleep in their beds - a click throws one out -, farm, have children and play. They fear zombies, "
     "call iron golems, and hide when a bell rings.", ""),
    ("2026-12-23", "Villagers & trading", "And they trade: an offer or two of their trade a level, more of them as you "
     "buy, sold out until they have been at work again. What they ask goes by what they think of you - a hit, a "
     "killing they saw, a cure - and what they tell each other.", ""),
    ("2026-12-23", "Villagers & trading", "Raids: drink an ominous bottle, walk into a village, and they come for it - "
     "waves with a captain, a horn and a bar at the top. Beat them and you are a hero of the village: it pays less and"
     " gives presents. Ring a bell, and the raiders about it glow. Patrols cross the land by day, and their captain "
     "leaves the bottle.", ""),
    ("2026-12-23", "Mobs", "Slimes hop in the swamps and deep underground, magma cubes in the nether: strike a large "
     "one and it falls apart into small ones. Give a sulfur cube a block and it is a ball: planks bounce, packed ice "
     "slides, wool floats, magma burns, and TNT goes off when you light it.", ""),
    ("2026-12-23", "Mobs", "Parrots are tamed with seeds, ride on your shoulder and tell you what is creeping up in the"
     " dark. Rabbits hop about and eat your carrots - and there is a killer rabbit, for who asks for it by /summon. "
     "With them every mob of the game is in.", ""),
    ("2026-12-23", "Mobs", "Wolves are tamed with bones, wear armour and a dyed collar, and fight for you; cats are won"
     " with fish, sit on the chest you want to open and bring you something in the morning. Ocelots stalk chickens, "
     "foxes creep up and pounce and carry off what you drop, and every panda is one of a kind.", ""),
    ("2026-12-23", "Mobs", "Piglins barter: give one a gold ingot, or drop it, and it looks at it for six seconds and "
     "throws you something for it. Wear a piece of gold, or they are after you - and leave their chests and their gold"
     " alone. Brutes are not to be bought.", ""),
    ("2026-12-23", "Mobs", "The seas are full: fish in schools, squids that ink, dolphins that leap, race you and lead "
     "to a wreck for a fish, axolotls that fight beside you, turtles that go home to lay their eggs, guardians with "
     "their beam - and drowned that come ashore by night, some with a trident.", ""),
    ("2026-12-23", "Vehicles", "Happy ghasts fly you about, four at a time: raise one from a dried ghast in water and "
     "put a harness on it. And nautiluses are tamed with a pufferfish and ridden under water, where they dash and let "
     "you breathe.", ""),
    ("2026-12-23", "Mobs", "Withers are built and fight: they gather their strength, blow up, and shoot black and blue "
     "skulls with three heads. And a shrieker that has warned you three times calls a warden: it is blind, listens, "
     "sniffs, and shrieks through walls.", ""),
    ("2026-12-23", "Mobs", "A wandering trader comes by with two llamas on a lead - to the bell of a village, or to you"
     " - and sells nine things for emeralds. By night it drinks a potion and cannot be seen; after two days it is "
     "gone.", ""),
    ("2026-12-23", "Mobs", "Bees gather nectar, fill their hive with honey and sting whoever robs them without a "
     "campfire. Allays bring you more of what you gave them, and copper golems sort what is in a copper chest into "
     "your others, until they are green and stand still.", ""),
    ("2026-12-23", "Mobs", "Evokers call fangs and vexes, witches throw potions and drink their own, pillagers guard "
     "their outposts with crossbows and ravagers trample your crops. Breezes leap about you in trial chambers and send"
     " back every arrow, and ghasts shoot fireballs that you can hit back.", ""),
    ("2026-12-23", "Mobs", "Stay awake for three nights and the phantoms come - but not where a cat is. Bats hang in "
     "the caves, a zombie that stays under water becomes a drowned, and zombies, husks and piglins run at you with "
     "spears, some of them riding.", ""),
    ("2026-12-23", "Mobs", "Villages are places now: iron golems return to theirs, zombies walk through one from bed to"
     " bed at night, one night in ten twenty of them besiege it, and cats come to live there - all where somebody has "
     "a bed.", ""),
    ("2026-12-23", "Commands", "/locate poi finds the nearest bed, bell, lodestone or any other point of interest. And "
     "/gamerule has the rules mobs go by - mob_griefing, universal_anger, mob_drops, max_entity_cramming and more -, "
     "which the world keeps.", ""),
    ("2026-12-23", "Blocks", "What a creeper, a bed or a respawn anchor blows up loses some of its drops, as in "
     "vanilla.", ""),
    ("2026-12-22", "The End", "The ender dragon: it circles its island, spits, lands to breathe at you, is healed by its crystals, "
     "and dies in ten seconds of light, for 12000 experience. Then the way home opens, with the egg on it, and a gateway to the "
     "outer islands - and four crystals call the dragon back. An eye of ender that is thrown shows the way to a stronghold.", ""),
    ("2026-12-22", "Vehicles", "Boats and rafts: row them on water or slide them over ice, two to a boat. Animals and villagers that "
     "touch one get in, and one with a chest keeps what it holds.", ""),
    ("2026-12-22", "Vehicles", "Minecarts run on rails, start and stop on powered ones, and take you and the animals in their way along - "
     "and those with chests, hoppers, furnaces and TNT work; detector rails feel them and hoppers fill them.", ""),
    ("2026-12-22", "Mobs", "Horses are tamed, saddled, armoured, bred and ridden, donkeys and mules carry chests, and llamas as much as "
     "they are strong enough for, in a row behind the one you lead - and spit at who hits them. In a thunderstorm a lone skeleton horse may be a trap.",
     ""),
    ("2026-12-22", "Items", "Cast a rod into the water and wait: fish, junk and - in open water - treasure come out of it, with lure and "
     "luck of the sea. A hook that hits somebody pulls them along.", ""),
    ("2026-12-22", "Blocks", "The last blocks are in. Trial chambers can be fought through, alone or together, with a key for "
     "everybody at the end - or, for who brings a bad omen, an ominous one. Sculk sensors hear footsteps, doors, chests and "
     "arrows, wool muffles them, and comparators read what it was; shriekers warn and darken, though no warden comes yet.", ""),
    ("2026-12-22", "Terrain generation", "New land is there seven times sooner, and who flies over it no longer outruns it: a "
     "chunk takes an eighth of the work it took, and all of the machine's cores make the world - giving way to the game's own "
     "tick. Every block is where vanilla puts it, as before.", ""),
    ("2026-12-22", "Day, night & weather", "Thunderstorms strike: lightning seeks out rods, lights fires, cleans copper, charges creepers and turns "
     "pigs into zombified piglins. Snow settles where it is cold, and water freezes over from its edges.", ""),
    ("2026-12-22", "Combat", "Tridents: thrown and picked up again, coming back with loyalty, taking whoever holds one along "
     "through water and rain with riptide, and with channeling calling lightning down on whom they hit in a thunderstorm.",
     ""),
    ("2026-12-22", "Combat", "Crossbows, with multishot, piercing and quick charge, and fireworks: set off, shot by dispensers "
     "and crossbows, bursting with all their stars - and a boost for who glides. An elytra wears now, and a wall flown into "
     "hurts.", ""),
    ("2026-12-22", "Items", "Item frames hang: put a thing in one, turn it, take it out. Maps hang wall "
     "after wall, and the elytra waits in its frame in the end ship, in worlds that are there already too. Paintings, armor stands "
     "that are dressed by hand, and cushions to sit on.", ""),
    ("2026-12-22", "Items", "Bundles hold things, picked with the wheel and shaken out in the hand. Books are written, signed and "
     "read, goat horns are heard across the hills, a compass follows its lodestone, a map shows the banners it was used on, "
     "a spyglass is seen raised - and the debug stick works.", ""),
    ("2026-12-22", "Mobs", "The creaking: it comes while nobody looks, and stands still while you do. Its heart wakes at night "
     "between two pale oak logs and grows resin when the creaking is hit; break it to be rid of both.", ""),
    ("2026-12-22", "Combat", "Wind charges: throw one at your feet to leap, and the fall back costs nothing. They swing doors, "
     "ring bells, and can be hit back.", ""),
    ("2026-12-22", "Mobs", "Pigs are ridden, steered by a carrot on a stick, which makes them run. Striders walk the nether's lava, and "
     "carry you across with a warped fungus on a stick. Camels carry two and dash.", ""),
    ("2026-12-22", "Mobs", "Leads: put a cow on one and it follows, is pulled along when you run, and comes off when you are too far away. "
     "A click on a fence ties up everything you lead, and shears cut it loose. Boats go on a lead too.", ""),
    ("2026-12-22", "Mobs", "Jockeys: skeletons come riding on spiders, young zombies on chickens and husks on camel husks. A saddle goes "
     "on by hand, and shears take it off again. /ride puts anybody on anything.", ""),
    ("2026-12-22", "Redstone", "Dispensers use what they hold: buckets, bone meal, shears, honeycomb, glowstone, spawn eggs, fire "
     "charges, boats, minecarts.", ""),
    ("2026-12-22", "Items", "Fish, axolotls, tadpoles and sulfur cubes go into a bucket and come out as they went in.", ""),
    ("2026-12-22", "Enchanting", "Frost Walker freezes the water under your feet, and Soul Speed makes you fast on soul sand.", ""),
    ("2026-12-22", "Blocks", "Rain waters your fields, a torch melts ice, and shears stop kelp and vines from growing.", ""),
    ("2026-12-22", "Combat", "An ender pearl keeps its chunks loaded: it lands however far away you are. Pistons push arrows out of "
     "blocks.", ""),
    ("2026-12-22", "Combat", "Splash and lingering potions and bottles o' enchanting are thrown and dispensed: water puts out "
     "fires and sends endermen away. Glass bottles take water from a lake and the dragon's breath, and a bottle of water makes "
     "mud out of dirt.", ""),
    ("2026-12-22", "Commands", "/bossbar: bars at the top of the screen, with a name, a colour, notches and how full they are - "
     "for whom you say, in whichever dimension they are, and there again after a restart.", ""),
    ("2026-12-22", "Mobs", "Structures have who lives in them: villagers, cats, animals and an iron golem in a village - and a "
     "camel in a desert's -, vindicators and evokers in a mansion, shulkers in an end city, piglins and hoglins in a bastion, a "
     "witch and her cat in a hut, drowned in a ruin. Villagers, witches, evokers and piglins only stand there yet. And now and "
     "then a zombified piglin comes out of a nether portal.", ""),
    ("2026-12-22", "Mobs", "Players hear one another walk - the step of the block they are on, a ladder, strokes and "
     "splashes in water, amethyst that rings; who sneaks is not heard - and see one another glide.", ""),
    ("2026-12-22", "Mobs", "Nothing comes up by itself in a trial chamber or an ancient city any more, and nether fortresses "
     "have their own: blazes, wither skeletons, skeletons and zombified piglins - in worlds that were made before, too.",
     ""),
    ("2026-12-22", "Combat", "A hit, a blast or a goat throws you as hard as on a vanilla server: what is left of one throw is "
     "halved by the next, ice carries it further, and a jump is seen by the others as one.", ""),
    ("2026-12-22", "Blocks", "A block can no longer be put into a mob, a boat or a minecart; shulkers and boats are solid to mobs "
     "and items, and a shulker's lid lifts whoever stands on it. A dispenser gives a golem or a wither its head, and who builds "
     "past the height limit is told so.", ""),
    ("2026-12-22", "Mobs", "A villager that a zombie kills gets up as a zombie villager - always on hard, every other time on "
     "normal -, and weakness with a golden apple brings it back. A villager out of an egg is of its biome's kind.",
     ""),
    ("2026-12-22", "Mobs", "A villager minds being hit, and an iron golem beside it goes for whoever has done it four times.",
     ""),
    ("2026-12-22", "Mobs", "An arrow is still its shooter's when its chunk has been away: who is hit goes for the skeleton that "
     "shot it, and a mob that was hurt remembers by whom. A mob's arrow breaks no pot.", ""),
    ("2026-12-22", "Items", "What /give drops at your feet nobody else can pick up, what has the curse of vanishing is gone when "
     "its player dies, and a chorus fruit no longer takes you onto the nether's roof.", ""),
    ("2026-12-22", "Protocol 26.4.1", "One client can no longer slow the server down for everybody: how much it may send, make and be "
     "shown has an end that no honest player comes to - and who says it is further than it can have got is put back, as on a "
     "vanilla server.", ""),
    ("2026-12-22", "Mobs", "Goats, on snowy slopes and peaks, ram whoever stands about - a shield halves the throw -, break a "
     "horn off on a log or a stone, leap up to five blocks to where they cannot walk, and give milk; one in fifty screams. "
     "Frogs, in the swamps, croak, leap onto lily pads, lay frogspawn on the water and catch small slimes and magma cubes "
     "with their tongue - a magma cube leaves a froglight.", ""),
    ("2026-12-22", "Mobs", "Camels, in the desert, stroll, lie down for a while and get up again, come for a cactus and have "
     "young ones - and are on their feet at once when something hurts them; riding is still to come. Sniffers sniff out a "
     "place and dig up torchflower seeds and pitcher pods, and two that are fed leave a sniffer egg.", ""),
    ("2026-12-22", "Mobs", "Hoglins, in crimson forests, charge at players and toss what they hit, call each other when one is "
     "hurt, keep away from warped fungus and turn into zoglins outside the nether. Vindicators, out of their egg, are after "
     "players, villagers and iron golems with an axe - and after everything that lives, once you name one Johnny.",
     ""),
    ("2026-12-22", "Mobs", "Mobs are heard as they walk and swim: each by its own step, or by the block it walks on.", ""),
    ("2026-12-22", "Mobs", "On hard, some zombies break down doors of wood and copper, and a zombie that is hurt may "
     "call another out of the dark. Whatever the difficulty, zombies go for a turtle's eggs and trample them until "
     "they are gone.", ""),
    ("2026-12-22", "Mobs", "Some zombies and skeletons pick up a better weapon or better armour that lies about, and "
     "drop it whole when they die. A dispenser puts armour and heads on whoever stands before it - a player, an "
     "armor stand, one of those mobs - and a saddle on a pig or a camel.", ""),
    ("2026-12-22", "Health & hunger", "What a monster's blow, its arrow or an explosion takes of you goes by the "
     "difficulty: less on easy, half as much again on hard - and in a peaceful world nothing, though a blast still "
     "throws you.", ""),
    ("2026-12-22", "Mobs", "What a spawn egg says of its mob holds, whatever is drawn as it hatches: a zombie that is to be "
     "grown is never a baby, one that is to pick nothing up never does. One mob in twenty is left-handed. And a young mob "
     "is as small as it looks: a calf is hit, thrown, pushed and looked at as a calf and not as a cow, and a chick floats "
     "in water a hen stands in.", ""),
    ("2026-12-22", "Mobs", "Monsters come by themselves in the nether and the end by the light there, whatever the "
     "hour in the overworld: hoglins and zombified piglins, and endermen in the end.", ""),
    ("2026-12-21", "Mobs", "Zombies and skeletons are made dressed: as the world grows older and harder, now and then in a set of armour from leather "
     "to diamond, sometimes enchanted, a zombie with an iron sword, spear or shovel, a skeleton with an enchanted bow - "
     "and a pumpkin on the head on Halloween. What a mob wears drops by the chance its tag gives it.", ""),
    ("2026-12-21", "Mobs", "A charged creeper's blast leaves the head of what it kills - a zombie's, a skeleton's, a "
     "wither skeleton's, a creeper's or a piglin's - one head a blast.", ""),
    ("2026-12-21", "Mobs", "A zombie's spawn egg used on a zombie makes a baby zombie - so does a husk's on a husk and a "
     "zoglin's on a zoglin. And what hatches from an egg is heard as it appears - and is what the egg says it is: "
     "a warm cow, a brown mooshroom, a red sheep or a lime shulker from an egg given so. In peaceful nothing comes "
     "out of infested stone.", ""),
    ("2026-12-21", "Mobs", "Polar bears: they leave you alone - unless you hit one or come near a cub, when it stands "
     "up, growls and swipes for six. A cub you hit runs off and calls the grown ones; they hunt foxes, and spawn on "
     "snow and ice with their cubs.", ""),
    ("2026-12-21", "Mobs", "Zombified piglins: they leave you alone until you hit one - then it and every one of its "
     "kind about it come for you with their golden swords, angry for half a minute, and you cannot sleep while they "
     "are near.", ""),
    ("2026-12-21", "Mobs", "Iron golems: they hunt monsters but leave creepers alone, hit hard enough to throw you "
     "into the air, turn on whoever hurts them - unless that player built them -, crack as they are hurt and are "
     "mended with iron ingots.", ""),
    ("2026-12-21", "Mobs", "Snow golems: they throw snowballs at monsters, leave a trail of snow, melt in deserts, "
     "badlands, savannas and the nether, are hurt by water and rain, and shears take their pumpkin off.", ""),
    ("2026-12-21", "Mobs", "Shulkers: they sit on a block's face, open to shoot bullets that home in and leave you "
     "floating, hide in their shell and teleport when hurt. Silverfish wake "
     "their friends out of infested stone, and go back into it. Blazes burn, shoot volleys of three fireballs that "
     "set you and the ground alight, and leave their rods.", ""),
    ("2026-12-21", "Mobs", "Endermen: look one in the eyes and it comes for you, teleporting away from arrows, water "
     "and daylight - and they carry blocks about. Endermites bite, and live two minutes.", ""),
    ("2026-12-20", "Nether", "The nether and the end are generated from the world's seed as vanilla makes them: the "
     "nether's five biomes with fortresses, bastion remnants, fossils and ruined portals, the end's islands with their "
     "obsidian spikes, chorus plants and end cities - ships and elytra included.", ""),
    ("2026-12-20", "Combat", "An ender pearl brings its thrower to where it lands from any dimension, spectators "
     "follow what they look through into the nether and the end, and a map shows its picture wherever it is "
     "carried.", ""),
    ("2026-12-20", "Commands", "Commands reach into every dimension: /give, /effect, /kill, /msg and the rest find "
     "players and entities in the nether and the end from anywhere, and /execute in <dimension> run works for every "
     "command.", ""),
    ("2026-12-20", "Blocks", "Portals work: light a frame of obsidian and walk through to the nether - a portal is found or "
     "built on the other side - fill an end portal's frame with eyes to reach the end and come home by the credits, and "
     "end gateways send what enters them to their exit. Mobs and items go through too.", ""),
    ("2026-12-20", "Commands", "/execute in <dimension> run tp: players can be sent to the nether and the end and back - "
     "each dimension ticks on a thread of its own - and who dies there comes back in the overworld.", ""),
    ("2026-12-19", "Mobs", "The first mobs that think with a Brain: armadillos roll up when scared, follow spider eyes and "
     "shed scutes; zoglins attack whatever lives.", ""),
    ("2026-12-17", "Commands", "/version, /swing, /rotate, /spectate, /transfer and /setidletimeout - and players who do "
     "nothing for player-idle-timeout minutes are thrown out.", ""),
    ("2026-12-14", "Mobs", "Wither skeletons and the parched: a sword that withers, arrows that burn and that weaken.",
     ""),
    ("2026-12-14", "Mobs", "Strays and boggeds: arrows that slow and that poison, shears for a bogged's mushrooms - and a "
     "skeleton in powder snow becomes a stray.", ""),
    ("2026-12-14", "Mobs", "Cave spiders climb, leap and poison.", ""),
    ("2026-12-14", "Mobs", "Husks: zombies of the desert that the sun does not burn - their hit makes hungry, and under "
     "water they become zombies.", ""),
    ("2026-12-14", "Recipes", "Every recipe is made now: the 31 that work out what they make too - dyes, copies of "
     "banners and books, tipped arrows, shields, pots, repairs, fireworks, larger maps.", ""),
    ("2026-12-14", "Blocks", "The spawner, and the spawn rules of every mob.", ""),
    ("2026-12-14", "Mobs", "Mobs that think come by themselves: monsters in the dark up to the cap, animals on grass, and "
     "the herds a new chunk is made with.", ""),
    ("2026-12-14", "Blocks", "The command blocks: impulse, chain and repeating.", ""),
    ("2026-12-14", "Blocks", "The bee nest and the beehive: honey, shears, bottles and a campfire's smoke.", ""),
    ("2026-12-13", "Enchanting", "The enchanting table: the same three offers as on a vanilla server, from the same seed.",
     ""),
    ("2026-12-13", "Blocks", "The bell, the beacon, the vault, potent sulfur and the blocks of a game master.",
     ""),
    ("2026-12-13", "Mobs", "Zombies, creepers, spiders and skeletons hunt, hit, shoot and blow up.", ""),
    ("2026-12-13", "Mobs", "Cows, mooshrooms, pigs, sheep and chickens wander, follow food and breed.",
     ""),
    ("2026-12-13", "Blocks", "The brewing stand, the lectern, the chiseled bookshelf, the ender chest, the jukebox and "
     "campfires.", ""),
    ("2026-12-13", "Blocks", "The stonecutter, the loom, the grindstone, the smithing and cartography tables; the anvils "
     "and the brush.", ""),
    ("2026-12-12", "Day, night & weather", "Rain and thunder come and go, every client sees the sky change, and rain puts out fire.",
     ""),
]
def page(key: str) -> str:
    return f"area.html?a={key}"


def roadmap(counts: dict[str, tuple[int, int, int]]) -> dict:
    """The roadmap's lists, checked, with how far each area in progress is: counts holds (done, in part, of) of every
    area page. Returns {"done": [title], "progress": [(title, page, done, part, of)], "next": [(title, note)],
    "later": [(title, note)], "recent": [(date, area, what, page)]}."""
    unknown = sorted(key for _, key in IN_PROGRESS if key not in counts)
    if unknown:
        die(f"site_areas.IN_PROGRESS counts by what is no area page: {unknown}")
    unlisted = sorted(set(counts) - {key for _, key in IN_PROGRESS})
    if unlisted:
        die(f"pages of the site that site_areas.IN_PROGRESS does not list: {unlisted} - an area with a page is in "
            "progress (a done one has none)")
    titles = DONE_AREAS + [t for t, _ in IN_PROGRESS] + NEXT + LATER
    twice = sorted({t for t in titles if titles.count(t) > 1})
    if twice:
        die(f"in two places of the roadmap (site_areas): {twice}")
    lost = sorted(set(ROADMAP_NOTES) - set(NEXT + LATER))
    if lost:
        die(f"site_areas.ROADMAP_NOTES speaks of what is neither next nor later: {lost}")
    pages = {page(key) for key in counts} | {""}
    for i, (date, area, what, where) in enumerate(RECENT):
        if not re.fullmatch(r"\d{4}-\d{2}-\d{2}", date) or (i and date > RECENT[i - 1][0]):
            die(f"site_areas.RECENT: {date} is no date, or not the newest first: {what}")
        if area not in titles:
            die(f"site_areas.RECENT names an area that is not on the roadmap: {area}")
        if where not in pages:
            die(f"site_areas.RECENT points at no page of the site: {where!r}")
    return {"done": list(DONE_AREAS),
            "progress": [(t, page(key), *counts[key]) for t, key in IN_PROGRESS],
            "next": [(t, ROADMAP_NOTES.get(t, "")) for t in NEXT],
            "later": [(t, ROADMAP_NOTES.get(t, "")) for t in LATER],
            "recent": list(RECENT)}
