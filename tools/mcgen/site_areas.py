# SPDX-License-Identifier: GPL-3.0-or-later
"""What the website says about each area of the game: the Recipes page (its rows go into site/data.js) and
the pages of the areas in progress and of the mobs (site/areas.js, drawn by site/area.js). Called by roadmap.py, which writes both files.

What can be read off the jar and the generator is read, not kept by hand:
  recipes         every recipe of the jar, by where it is made; done when the generator emits its kind
                  (gen_game: crafting_shaped / shapeless / transmute, COOKING)
  block entities  every block entity type; done when every block that has it can be placed (roadmap.py's rule)
  enchantments    every enchantment of the jar, each with a row below (a new one stops the script)
  mobs            every entity type that is a Mob; done when entered in MOBS_DONE
What is not in the jar - which parts of an area in progress are done, what is missing - is AREAS below, written
from docs/status.md and docs/conventions/: when a row there changes, the area here changes with it.
"""
from __future__ import annotations

import json
import re

import gen_game
from mcgen import die

DONE, PART, TODO = 2, 1, 0
STATES = {"done": DONE, "part": PART, "todo": TODO}

# ---------------------------------------------------------------------------------------------------- recipes

# Where a recipe is made, by its type: (group, types). A type no group claims stops the script.
RECIPE_GROUPS = [
    ("Crafting", r"^crafting_(shaped|shapeless|transmute)$"),
    ("Special crafting: dyeing, copies, fireworks, repairs", r"^crafting_(special_.*|dye|decorated_pot|imbue)$"),
    ("Furnace", r"^smelting$"),
    ("Blast furnace", r"^blasting$"),
    ("Smoker", r"^smoking$"),
    ("Campfire", r"^campfire_cooking$"),
    ("Stonecutter", r"^stonecutting$"),
    ("Smithing table", r"^smithing_.*$"),
    ("Brewing stand", r"^brewing$"),
]
# What the generator turns into tables the server crafts and cooks with (gen_game.Recipes.build).
RECIPES_MADE = {"minecraft:crafting_shaped", "minecraft:crafting_shapeless", "minecraft:crafting_transmute", *gen_game.COOKING}


def recipes(vanilla) -> tuple[list[str], list[list]]:
    """Group titles, and a row per recipe: [name, done, group]."""
    rows = []
    prefix = "data/minecraft/recipe/"
    for n in sorted(vanilla.names):
        if not n.startswith(prefix):
            continue
        kind = json.loads(vanilla.zip.read(n))["type"]
        group = next((i for i, (_, rx) in enumerate(RECIPE_GROUPS) if re.match(rx, kind.split(":", 1)[1])), None)
        if group is None:
            die(f"recipe type {kind} ({n}): no group of site_areas.RECIPE_GROUPS claims it")
        rows.append([n[len(prefix):-5], int(kind in RECIPES_MADE), group])
    return [title for title, _ in RECIPE_GROUPS], rows


# ---------------------------------------------------------------------------------------------------- enchantments

# Every enchantment of the jar: (state, what is missing). What an enchantment does is the effects in its file;
# which of those the server runs is gen_combat's and gen_mining's (and NOT_SHOT, LEFT_OUT there).
ENCHANTMENTS = {
    "aqua_affinity": ("done", ""), "bane_of_arthropods": ("done", ""), "binding_curse": ("done", ""),
    "blast_protection": ("done", ""), "breach": ("done", ""),
    "channeling": ("todo", "Needs a thrown trident and thunderstorms."),
    "density": ("done", ""), "depth_strider": ("done", ""), "efficiency": ("done", ""), "feather_falling": ("done", ""),
    "fire_aspect": ("done", ""), "fire_protection": ("done", ""), "flame": ("done", ""), "fortune": ("done", ""),
    "frost_walker": ("part", "Keeps magma blocks from hurting, but freezes no water under the feet."),
    "impaling": ("part", "A trident's melee hit only: tridents are not thrown yet."),
    "infinity": ("done", ""), "knockback": ("done", ""), "looting": ("done", ""),
    "loyalty": ("todo", "Needs a thrown trident."),
    "luck_of_the_sea": ("todo", "Needs fishing."),
    "lunge": ("done", ""),
    "lure": ("todo", "Needs fishing."),
    "mending": ("done", ""),
    "multishot": ("todo", "Needs the crossbow."),
    "piercing": ("todo", "Needs the crossbow."),
    "power": ("done", ""), "projectile_protection": ("done", ""), "protection": ("done", ""), "punch": ("done", ""),
    "quick_charge": ("todo", "Needs the crossbow."),
    "respiration": ("done", ""),
    "riptide": ("todo", "Needs a thrown trident."),
    "sharpness": ("done", ""), "silk_touch": ("done", ""), "smite": ("done", ""),
    "soul_speed": ("todo", "Does not make its wearer faster on soul sand and soul soil yet."),
    "sweeping_edge": ("done", ""), "swift_sneak": ("done", ""), "thorns": ("done", ""), "unbreaking": ("done", ""),
    "vanishing_curse": ("done", ""), "wind_burst": ("done", ""),
}


def title(name: str) -> str:
    """minecraft:bane_of_arthropods -> Bane of arthropods."""
    words = name.split(":", 1)[-1].replace("_", " ")
    return words[:1].upper() + words[1:]


def enchantments(vanilla) -> list:
    names = [e.split(":", 1)[1] for e in vanilla.entries("enchantment")]
    unknown = sorted(set(names) - set(ENCHANTMENTS))
    if unknown:
        die(f"enchantments of the jar with no row in site_areas.ENCHANTMENTS: {unknown}")
    gone = sorted(set(ENCHANTMENTS) - set(names))
    if gone:
        die(f"site_areas.ENCHANTMENTS names what is no enchantment of the jar: {gone}")
    return [["", [[title(n), STATES[ENCHANTMENTS[n][0]], ENCHANTMENTS[n][1]] for n in names]]]


# ---------------------------------------------------------------------------------------------------- block entities

# What being placeable does not say of a block entity type: (state, or None for the computed one; what is missing).
BLOCK_ENTITY_NOTES = {
    "dispenser": ("part", "Shoots arrows, snowballs and eggs, primes TNT, fills an empty bucket; other special items fail with a click."),
    "shulker_box": (None, "Cannot be placed yet; one from an imported world drops empty."),
}


def block_entities(blocks: list, game: dict, placeable: dict[str, bool]) -> list:
    of: dict[str, list[bool]] = {}
    for b in blocks:
        t = game["blocks"][b["name"]].get("block_entity_type")
        if t:
            of.setdefault(t, []).append(placeable[b["name"]])
    rows = []
    for t, done in sorted(of.items()):
        n, m = sum(done), len(done)
        state = DONE if n == m else PART if n else TODO
        note = "" if state == DONE else f"{n} of {m} blocks can be placed." if state == PART else ""
        if t.split(":", 1)[1] in BLOCK_ENTITY_NOTES:
            forced, note = BLOCK_ENTITY_NOTES[t.split(":", 1)[1]]
            state = STATES[forced] if forced else state
        rows.append([title(t), state, note])
    unknown = sorted(set(BLOCK_ENTITY_NOTES) - {t.split(":", 1)[1] for t in of})
    if unknown:
        die(f"site_areas.BLOCK_ENTITY_NOTES names what is no block entity type of the jar: {unknown}")
    return [["", rows]]


# ---------------------------------------------------------------------------------------------------- mobs

# Every entity type that is a Mob, by its category. A mob is done when it does everything vanilla's does - walks,
# fights, spawns, breeds, answers a click - and then it is entered here. None is yet: no mob has a brain.
MOB_GROUPS = [("Monsters", {"monster"}), ("Animals", {"creature", "axolotls"}),
              ("Water", {"water_creature", "water_ambient", "underground_water_creature"}),
              ("Ambient", {"ambient"}), ("Golems and villagers", {"misc"})]
MOBS_DONE: set[str] = set()


def mobs(game: dict) -> list:
    types = game["entities"]["types"]
    types = types.items() if isinstance(types, dict) else [(t["name"], t) for t in types]
    mob = sorted((n, t) for n, t in types if "Mob" in t["class"])
    unknown = sorted(MOBS_DONE - {n.split(":", 1)[1] for n, _ in mob})
    if unknown:
        die(f"site_areas.MOBS_DONE names what is no mob of the jar: {unknown}")
    lost = sorted(n for n, t in mob if not any(t["category"] in cats for _, cats in MOB_GROUPS))
    if lost:
        die(f"mobs of a category no group of site_areas.MOB_GROUPS takes: {lost}")
    groups = []
    for gtitle, cats in MOB_GROUPS:
        rows = [[title(n), DONE if n.split(":", 1)[1] in MOBS_DONE else TODO, ""] for n, t in mob if t["category"] in cats]
        if rows:
            groups.append([gtitle, rows])
    return groups


# ---------------------------------------------------------------------------------------------------- the areas

# The areas in progress whose parts no table says: (id, title, summary, groups); groups: [(title or "",
# [(name, "done" | "part" | "todo", note)])]. Written from docs/status.md and docs/conventions/ - keep them in step.
# (A Done area has no page: the roadmap says it is done.)
AREAS: list = [
    ("projectiles", "Projectiles",
     "Arrows, snowballs, eggs and ender pearls fly bit for bit as on a vanilla server; bows and dispensers shoot them, and blocks react to hits.",
     [("", [
         ("Arrows", "part", "Mobs do not shoot them yet, and pistons do not move them."),
         ("Tipped and spectral arrows", "done", ""),
         ("Bow with power, punch, flame, infinity", "done", ""),
         ("Snowballs", "done", ""),
         ("Eggs that hatch chicks", "done", ""),
         ("Ender pearls", "part", "A flying pearl does not keep its chunk loaded, as vanilla's does."),
         ("Dispensers shooting projectiles", "part", "Shoot arrows, snowballs and eggs; potions, fire charges and fireworks are not there."),
         ("Blocks that react to hits", "done", ""),
         ("Crossbow", "todo", "The crossbow is not there yet."),
         ("Trident", "todo", "The trident is not there yet."),
         ("Splash and lingering potions", "todo", "Potions cannot be thrown yet."),
         ("Fireballs and wind charges", "todo", "Neither flies yet."),
         ("Fireworks", "todo", "Fireworks are not there yet."),
         ("Bottle o' enchanting and fishing rod", "todo", "Neither is there yet."),
     ])]),
]


def areas(version: str, vanilla, game: dict, blocks: list, placeable: dict[str, bool]) -> dict:
    out = []
    for aid, atitle, summary, groups in AREAS:
        out.append({"id": aid, "title": atitle, "summary": summary,
                    "groups": [[g, [[n, STATES[s], note] for n, s, note in rows]] for g, rows in groups]})
    generated = {
        "enchantments": ("Enchantments", "What each enchantment of the game does here: an enchantment is done when "
                         "every effect it has in vanilla works.", enchantments(vanilla)),
        "blockentities": ("Block entities", "Blocks that keep data of their own - a chest's items, a sign's text. A "
                          "type is done when every block that has it can be placed, and a block can be placed only "
                          "when it does everything vanilla does.", block_entities(blocks, game, placeable)),
    }
    for aid, (atitle, summary, groups) in generated.items():
        out.append({"id": aid, "title": atitle, "summary": summary, "groups": groups})
    out.append({"id": "mobs", "title": "Mobs",
                "summary": "Every mob of the game. A mob is done when it does everything vanilla's does; none has a "
                           "brain yet.",
                "groups": mobs(game)})
    return {"version": version, "areas": out}
