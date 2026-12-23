# SPDX-License-Identifier: GPL-3.0-or-later
"""What the website says about each area of the game: the Items page (its rows go into site/data.js), the pages of
the areas in progress and of the mobs (site/areas.js, drawn by site/area.js), and the roadmap - what is done, in
progress, next and later, and what was done lately (README.md's table and site/roadmap.html). Called by roadmap.py,
which writes all of them.

What can be read off the jar and the generator is read, not kept by hand:
  recipes         every recipe of the jar is made (Recipes is done, so it has no page): one of a kind the generator
                  does not emit (RECIPES_MADE) stops the script
  blocks          every block of the jar can be placed, or set by a command (Blocks is done, so it has no page either):
                  one that cannot stops the script; docs/blocks-roadmap.md lists them all
  items           every item that is not a block, by the creative inventory's tabs; done by what its class, its
                  components, its block and the block it is made for are here (ITEM_CLASSES, ITEM_COMPONENTS, MADE_FOR)
  block entities  every block entity type; done when every block that has it can be placed (roadmap.py's rule)
  enchantments    every enchantment of the jar has a row below (Enchantments is done, so it has no page): a new one, or
                  one that is not done, stops the script
  mobs            every entity type that is a Mob; done when entered in MOBS_DONE
What is not in the jar - which parts of an area in progress are done, what is missing - is AREAS below, written
from docs/status.md and docs/conventions/: when a row there changes, the area here changes with it. So are the lists
of the roadmap (DONE_AREAS, IN_PROGRESS, NEXT, LATER, RECENT); its counts are the pages' own.
"""
from __future__ import annotations

import json
import re

import gen
import gen_game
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


def title(name: str) -> str:
    """minecraft:bane_of_arthropods -> Bane of arthropods."""
    words = name.split(":", 1)[-1].replace("_", " ")
    return words[:1].upper() + words[1:]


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
        die(f"enchantments that are not done (Enchantments is, in site_areas.DONE_AREAS): {lacking}")


# ---------------------------------------------------------------------------------------------------- block entities

# What being placeable does not say of a block entity type: (state, or None for the computed one; what is missing).
BLOCK_ENTITY_NOTES = {
    "dispenser": ("part", "Uses everything as vanilla's does, but for one thing: a sulfur cube that holds TNT is not lit by flint and steel."),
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
# fights, spawns, breeds, answers a click - and then it is entered in MOBS_DONE: no method of its classes has the word
# "left out" (gen_mobs.PORTED_MOBS and mobs/; the comment under gen::mobs::kMobOf names those "in part"), or none that
# anybody could notice (a stack made of a mob: no path asks for one). One that thinks and is not done is in MOBS_PART,
# with what it does and what it does not (docs/conventions/mob-ai.md). One that is in neither does not think yet.
MOB_GROUPS = [("Monsters", {"monster"}), ("Animals", {"creature", "axolotls"}),
              ("Water", {"water_creature", "water_ambient", "underground_water_creature"}),
              ("Ambient", {"ambient"}), ("Golems and villagers", {"misc"})]
MOBS_DONE: set[str] = {
    "allay", "armadillo", "axolotl", "bat", "bee", "blaze", "bogged", "breeze", "cat", "cave_spider", "chicken", "cod",
    "copper_golem", "cow", "creaking", "creeper", "dolphin", "drowned", "elder_guardian", "enderman", "endermite",
    "fox", "frog", "ghast", "giant", "glow_squid", "goat", "guardian", "happy_ghast", "hoglin", "husk", "mooshroom",
    "nautilus", "ocelot", "panda", "parched", "phantom", "pig", "piglin_brute", "polar_bear", "pufferfish", "salmon",
    "sheep", "silverfish", "skeleton", "sniffer", "snow_golem", "spider", "squid", "stray", "strider", "tadpole",
    "tropical_fish", "turtle", "vex", "warden", "wither", "wither_skeleton", "wolf", "zoglin", "zombie",
    "zombie_nautilus", "zombie_villager", "zombified_piglin",
}
MOBS_PART = {
    "iron_golem": "Hunts monsters (never creepers), hits hard and throws what it hits into the air, turns on whoever "
                  "hurts it - unless a player built it -, cracks as it is hurt and is mended with iron ingots; goes "
                  "back to its village and strolls about in it, and gives a copper golem a poppy. Heeds no villager who"
                  " wants a golem until they think.",
    "shulker": "Sits on a block's face and never moves; opens to shoot bullets that home in and leave their target "
               "floating, hides in its shell, teleports when it is hurt or cannot stay, and becomes two when a bullet "
               "hits it open; solid to whatever moves, and its lid lifts whoever stands on it. End cities have them. It"
               " defends no team: there are none yet.",
    "vindicator": "Hunts players, villagers and iron golems with its iron axe - and everything that lives, once it is "
                  "called Johnny. Woodland mansions have them. There are no raids or patrols yet.",
    "evoker": "Casts spells: fangs out of the ground, in a line to whom it is after or in two rings about itself; three"
              " vexes, the likelier the fewer there are; and, with nobody to fight, a blue sheep is made a red one. "
              "Keeps away from players, lives in mansions, leaves a totem of undying. There are no raids yet.",
    "illusioner": "By a command alone (it has no egg): vanishes for a minute, blinds whom it is after where the game is"
                  " hard, and shoots a bow. There are no raids yet.",
    "witch": "Throws slowness, poison, weakness and harming at players; drinks what she needs - on fire, under water, "
             "hurt, after somebody far off. Magic hardly hurts her. There are no raids yet, whose raiders she heals.",
    "ravager": "Charges at players, grown villagers and iron golems, breaks leaves and crops on its way; a shield may "
               "stun it, and then it roars. There are no raids yet, in which it carries raiders.",
    "pillager": "Keeps its distance and shoots a crossbow at players, villagers and iron golems; lives about outposts. "
                "There are no raids or patrols yet.",
    "piglin": "Attacks who wears no gold, takes a gold ingot out of your hand or off the ground, admires it and gives "
              "something for it; is angry when you open a chest near it or break its gold. Hunts hoglins and sometimes "
              "dances when one is dead, flees when hoglins are more, from zombified piglins and from soul fire; picks "
              "up gold, eats pork, wears what is better; shoots a crossbow or runs at you with a spear. A young one "
              "steals gold, rides young hoglins and hurts nobody. Outside the nether it becomes a zombified piglin. "
              "There is no /item yet to reach what it carries.",
    "wandering_trader": "Comes now and then with two llamas, sells nine things for emeralds or gives some for yours, "
                        "stays about for two days; drinks itself invisible by night and flees zombies. There is no "
                        "/item yet to reach what it carries.",
    "camel": "Strolls, lies down and gets up by itself, follows a cactus and is bred with one; hurt or in water it is "
             "up at once; carries two and dashes. A desert village has one. There is no /item yet to reach what it "
             "wears.",
    "camel_husk": "Comes by itself under a husk with a spear, which steers it - at four times its pace when they "
                  "charge. Left alone it strolls, lies down and swims as a camel does, follows a rabbit's foot and is "
                  "mended by it; a hand gets on it, and it stays for good then. It has no young. There is no /item yet "
                  "to reach what it wears.",
    "horse": "Runs with whoever sits on it until it takes to them, eats, rears, breeds; wears a saddle and an armour, "
             "and jumps as high as its rider asks. There is no /item yet to reach what it wears.",
    "donkey": "As a horse, without the armour, and carries a chest; with a horse it has a mule. There is no /item yet "
              "to reach what it carries.",
    "mule": "What a horse and a donkey have; carries a chest. There is no /item yet to reach what it carries.",
    "skeleton_horse": "In a thunderstorm one that is a trap waits, and is four horsemen once you are near; a tame one "
                      "is ridden. There is no /item yet to reach what it wears.",
    "zombie_horse": "Comes by night with a zombie on it, which runs you down with its spear; a tame one is ridden. "
                    "There is no /item yet to reach what it wears.",
    "llama": "Carries as much as it is strong, wears a carpet and spits once at who hits it. Llamas walk in a row "
             "behind the one you lead. There is no /item yet to reach what it carries.",
    "trader_llama": "As a llama. Two come with a wandering trader, on its lead, leave with it, and spit at whoever "
                    "hurts it. There is no /item yet to reach what it carries.",
    "ender_dragon": "Circles the island, spits fireballs, lands to breathe and roar, charges, throws you with its wings; healed by "
                    "its crystals; its head takes a hit whole, the rest of it a quarter. Ten seconds of dying, and 12000 experience "
                    "the first time. A spectator cannot look through one of its parts.",
}


def mobs(game: dict) -> list:
    types = game["entities"]["types"]
    types = types.items() if isinstance(types, dict) else [(t["name"], t) for t in types]
    mob = sorted((n, t) for n, t in types if "Mob" in t["class"])
    unknown = sorted((MOBS_DONE | set(MOBS_PART)) - {n.split(":", 1)[1] for n, _ in mob})
    if unknown:
        die(f"site_areas.MOBS_DONE / MOBS_PART name what is no mob of the jar: {unknown}")
    lost = sorted(n for n, t in mob if not any(t["category"] in cats for _, cats in MOB_GROUPS))
    if lost:
        die(f"mobs of a category no group of site_areas.MOB_GROUPS takes: {lost}")
    groups = []
    for gtitle, cats in MOB_GROUPS:
        short = lambda n: n.split(":", 1)[1]    # noqa: E731
        rows = [[title(n), DONE if short(n) in MOBS_DONE else PART if short(n) in MOBS_PART else TODO, MOBS_PART.get(short(n), "")]
                for n, t in mob if t["category"] in cats]
        if rows:
            groups.append([gtitle, rows])
    return groups


# ---------------------------------------------------------------------------------------------------- items

# The Items page: every item that is no block (of its own name), each in the
# first tab of the creative inventory that shows it, in the order the tab shows them. An item is done when everything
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
    # spawnOffspringFromSpawnEgg makes the
    # young of a mob whose class is not ported (a rabbit's, a villager's); EntityType.spawn: "mob.playAmbientSound()",
    # of a mob that has no mind (its sound is not known).
    "SpawnEggItem": ("part", "Makes no baby of a mob that does not think yet, and what hatches of one that does not think makes no sound."),
    "MinecartItem": ("done", ""),
    "LeadItem": ("done", ""),
    "KnowledgeBookItem": ("todo", "No recipe book yet."),
}

# Components an item has of its own (reports/item_components) that only a client reads, or that another thing runs:
# a block's menu (fuel, compost, brewing, trims, enchanting, repairing), a mob (villager food, what a mob sees), or
# the class, which ITEM_CLASSES speaks for (a bundle's contents, an egg's mob, a map's marks...).
QUIET_COMPONENTS = {
    "attack_animation", "attribute_modifiers", "break_sound", "enchantments", "interact_animation", "item_model",
    "item_name", "lore", "max_stack_size", "rarity", "repair_cost", "tooltip_display", "use_effects",
    "enchantment_glint_override", "enchantable", "repairable", "cooking_fuel", "compostable", "brewing_fuel",
    "provides_trim_material", "villager_food", "mob_visibility", "potion_contents", "potion_duration_scale", "dye",
    "bundle_contents", "container", "map_decorations", "chicken/variant", "entity_data", "bucket_entity_data",
    "charged_projectiles", "debug_stick_state", "fireworks", "instrument", "recipes", "writable_book_content",
    "cushion/color", "banner_patterns",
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


def creative_tabs(version: str, lang: dict, items: set[str], colors: list[str]) -> list[tuple[str, list[str]]]:
    """The creative inventory's tabs, each with the items it shows in its order: CreativeModeTabs.bootstrap and what
    it hands each tab to fill it, read off the bytecode (static: nothing of the jar runs). A ColorCollection
    (Items.DYE, Items.HARNESS...) is its sixteen items, in the order the tab walks it."""
    bodies: dict[str, list[str]] = {}
    method = None
    for line in gen.pseudo_of(version, ["net.minecraft.world.item.CreativeModeTabs"], None).splitlines():
        head = re.match(r"  \S.*?([\w$]+)\(.*\) \{$", line)
        if head:
            method = head.group(1)
            bodies[method] = []
        elif line == "  }":
            method = None
        elif method:
            bodies[method].append(line)
    if "bootstrap" not in bodies:
        die("CreativeModeTabs has no bootstrap method any more: read the class again (site_areas.creative_tabs)")
    bootstrap = "\n".join(bodies["bootstrap"])
    gameplay = [c.lower() for c in re.findall(r"new DyeColor\[16\]\[\d+\] = DyeColor\.(\w+);", bootstrap)]
    if sorted(gameplay) != sorted(colors):
        die(f"CreativeModeTabs: the gameplay colour order is not the sixteen dye colours: {gameplay}")

    def of(field: str, ordered: list[str]) -> list[str]:
        name = "minecraft:" + field.lower()
        if name in items:
            return [name]
        base = field.lower().removeprefix("dyed_")
        group = [f"minecraft:{c}_{base}" for c in ordered]
        # (What is neither an item nor sixteen of them is a family of copper blocks: no item of this page.)
        return group if all(g in items for g in group) else []

    token = re.compile(r"Items\.([A-Z0-9_]+)|&CreativeModeTabs\.([\w$]+)|(?<![\w.$&])([a-z][\w$]*)\(|"
                       r"(EnchantmentHelper\.createBook)\(")

    def walk(name: str, out: list[str], seen: set[str]) -> None:
        if name in seen or name not in bodies:
            return
        seen.add(name)
        for line in bodies[name]:
            ordered = gameplay if "registerColoredItems(" in line else colors
            for m in token.finditer(line):
                if m.group(1):
                    out.extend(of(m.group(1), ordered))
                elif m.group(4):
                    out.append("minecraft:enchanted_book")  # the books of every enchantment
                else:
                    walk(m.group(2) or m.group(3), out, seen)  # a lambda, or a helper of the class's own

    tabs = []
    for line in bodies["bootstrap"]:
        title = re.search(r'\.title\(Component\.translatable\("([^"]+)"\)\)', line)
        fill = re.search(r"\.displayItems\(&CreativeModeTabs\.([\w$]+)", line)
        if not title or not fill or "CreativeModeTab$Type.SEARCH" in line:
            continue
        shown: list[str] = []
        walk(fill.group(1), shown, set())
        name = lang[title.group(1)]
        tabs.append((name[:1] + name[1:].lower(), list(dict.fromkeys(shown))))
    if len(tabs) < 8:
        die(f"CreativeModeTabs: {len(tabs)} tabs read, where there are eleven: read the class again")
    return tabs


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


def items(version: str, vanilla, game: dict, placeable: dict[str, bool],
          components) -> tuple[list[str], list[str], list]:
    """Group titles, notes (the first is none), and a row per item: [name, state, group, note, English name]."""
    lang = json.loads(vanilla.zip.read("assets/minecraft/lang/en_us.json"))
    colors = [c["serialized"] for c in game["enums"]["net.minecraft.world.item.DyeColor"]]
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
    tabs = creative_tabs(version, lang, set(game["items"]), colors)
    first: dict[str, tuple[int, int]] = {}
    for t, (_, names) in enumerate(tabs):
        for i, n in enumerate(names):
            first.setdefault(n, (t, i))
    titles = [title for title, _ in tabs] + ["Not in the creative inventory"]
    rows, notes = [], {"": 0}
    for n in shown:
        comps = own[n]
        state, note = item_state(n, game["items"][n], comps, placeable)
        group, at = first.get(n, (len(tabs), 0))
        name = lang.get(comps["minecraft:item_name"].get("translate", ""), "")
        note = notes.setdefault(note, len(notes))
        rows.append(((group, at, game["items"][n]["id"]), [n.split(":", 1)[1], state, group, note, name]))
    used = sorted({g for (g, _, _), _ in rows})
    renumber = {g: i for i, g in enumerate(used)}
    out = []
    for _, row in sorted(rows, key=lambda r: r[0]):
        row[2] = renumber[row[2]]
        out.append(row)
    return [titles[g] for g in used], list(notes), out


# ---------------------------------------------------------------------------------------------------- the areas

# The areas in progress whose parts no table says: (id, title, summary, groups); groups: [(title or "",
# [(name, "done" | "part" | "todo", note)])]. Written from docs/status.md and docs/conventions/ - keep them in step.
# (A Done area has no page: the roadmap says it is done.)
AREAS: list = [
    ("vehicles", "Vehicles",
     "What can be sat on: who gets on, who steers, and where one gets off are vanilla's. What a player rides comes back with the player, and goes along to another dimension.",
     [("", [
         ("Boats and rafts", "done", ""),
         ("Boats with a chest", "done", ""),
         ("Pigs and striders, steered by a stick", "done", ""),
         ("Camels, for two, that dash", "done", ""),
         ("Horses, donkeys and mules", "done", ""),
         ("Llamas, in a caravan too", "done", ""),
         ("Cushions", "done", ""),
         ("Minecarts", "done", ""),
         ("Minecarts with a chest, a hopper, a furnace, TNT, a command block, a spawner", "done", ""),
         ("Leads, for boats too", "done", ""),
         ("Mobs that ride mobs", "part", "Skeletons on spiders, young zombies on chickens, husks on camel husks, young piglins on young hoglins, drowned on zombie nautiluses, horsemen; no raider rides a ravager yet."),
         ("/ride, and stacks of anything on anything", "done", ""),
         ("Happy ghasts, for four", "done", ""),
         ("Nautiluses, under water", "done", ""),
     ])]),
]


def areas(version: str, vanilla, game: dict, blocks: list, placeable: dict[str, bool]) -> dict:
    out = []
    for aid, atitle, summary, groups in AREAS:
        out.append({"id": aid, "title": atitle, "summary": summary,
                    "groups": [[g, [[n, STATES[s], note] for n, s, note in rows]] for g, rows in groups]})
    unfinished_enchantments(vanilla)
    generated = {
        "blockentities": ("Block entities", "Blocks that keep data of their own - a chest's items, a sign's text. A "
                          "type is done when every block that has it can be placed, and a block can be placed only "
                          "when it does everything vanilla does.", block_entities(blocks, game, placeable)),
    }
    for aid, (atitle, summary, groups) in generated.items():
        out.append({"id": aid, "title": atitle, "summary": summary, "groups": groups})
    done = "none is yet" if not MOBS_DONE else "1 is" if len(MOBS_DONE) == 1 else f"{len(MOBS_DONE)} are"
    out.append({"id": "mobs", "title": "Mobs",
                "summary": f"Every mob of the game. A mob is done when it does everything vanilla's does: {done}. The "
                           f"{len(MOBS_PART)} marked in part think already - they find their way, hunt or breed as on a "
                           "vanilla server, node for node and step for step - and each says what it still lacks. A mob "
                           "that thinks spawns by itself as vanilla's do: monsters in the dark up to the cap, animals on "
                           "grass, and the herds a new chunk is made with.",
                "groups": mobs(game)})
    return {"version": version, "areas": out}


# ---------------------------------------------------------------------------------------------------- the roadmap

# README.md's Roadmap table and site/roadmap.html, both written by roadmap.py from the lists below (docs/status.md says
# the same for people who read the code). An area is done, in progress, next (decided, and up after what is being
# done) or later. When one starts or ends, it moves here, and what a player would notice gets a line in RECENT.
DONE_AREAS = [
    "Protocol 26.3", "Encryption", "Chunks & light", "World saving", "Anvil worldtype import", "Physics",
    "Entity tracking", "Inventory", "Fluids", "Game modes", "Combat", "Mob effects", "Attributes", "Day & night", "Chat",
    "Terrain generation", "Experience", "Redstone", "Health & hunger", "Enchanting", "Recipes", "Nether", "The End",
    "Blocks", "Item frames, paintings & armor stands", "Enchantments", "Weather", "Fishing",
    "Projectiles",
]
# (title, what counts it): one of the site's lists (LISTS) or the id of an area page (AREAS, or one of the pages
# areas() makes). How far each is, is never written by hand.
IN_PROGRESS = [
    ("Items", "items"), ("Commands", "commands"), ("Block entities", "blockentities"),
    ("Vehicles", "vehicles"), ("Mobs", "mobs"),
]
NEXT = ["Villagers & trading", "World border"]
LATER = [
    "Advancements & statistics", "Scoreboards & teams", "Movement checks", "Whitelist & bans", "RCON", "Proxy support",
    "Secure chat", "500 players in online mode", "Lua plugins",
]
# What a name of NEXT or LATER does not say by itself: shown under it on the site.
ROADMAP_NOTES = {
    "Movement checks": "Who moves too quickly is put back; who goes through a wall, or flies, is not yet.",
    "Villagers & trading": "Points of interest, the trading screen and the wandering trader are there; that villagers think, work and trade is what is left.",
    "500 players in online mode": "Encryption moves off the tick threads.",
}
# What was done lately, the newest first: (date, the area of the roadmap it is in, what, the page that tells of it -
# "" for an area that has none). The roadmap shows the first six.
RECENT = [
    ("2026-12-23", "Mobs", "Wolves are tamed with bones, wear armour and a dyed collar, and fight for you; cats are won"
     " with fish, sit on the chest you want to open and bring you something in the morning. Ocelots stalk chickens, "
     "foxes creep up and pounce and carry off what you drop, and every panda is one of a kind.", "area.html?a=mobs"),
    ("2026-12-23", "Mobs", "Piglins barter: give one a gold ingot, or drop it, and it looks at it for six seconds and "
     "throws you something for it. Wear a piece of gold, or they are after you - and leave their chests and their gold"
     " alone. Brutes are not to be bought.", "area.html?a=mobs"),
    ("2026-12-23", "Mobs", "The seas are full: fish in schools, squids that ink, dolphins that leap, race you and lead "
     "to a wreck for a fish, axolotls that fight beside you, turtles that go home to lay their eggs, guardians with "
     "their beam - and drowned that come ashore by night, some with a trident.", "area.html?a=mobs"),
    ("2026-12-23", "Vehicles", "Happy ghasts fly you about, four at a time: raise one from a dried ghast in water and "
     "put a harness on it. And nautiluses are tamed with a pufferfish and ridden under water, where they dash and let "
     "you breathe.", "area.html?a=vehicles"),
    ("2026-12-23", "Mobs", "Withers are built and fight: they gather their strength, blow up, and shoot black and blue "
     "skulls with three heads. And a shrieker that has warned you three times calls a warden: it is blind, listens, "
     "sniffs, and shrieks through walls.", "area.html?a=mobs"),
    ("2026-12-23", "Mobs", "A wandering trader comes by with two llamas on a lead - to the bell of a village, or to you"
     " - and sells nine things for emeralds. By night it drinks a potion and cannot be seen; after two days it is "
     "gone.", "area.html?a=mobs"),
    ("2026-12-23", "Mobs", "Bees gather nectar, fill their hive with honey and sting whoever robs them without a "
     "campfire. Allays bring you more of what you gave them, and copper golems sort what is in a copper chest into "
     "your others, until they are green and stand still.", "area.html?a=mobs"),
    ("2026-12-23", "Mobs", "Evokers call fangs and vexes, witches throw potions and drink their own, pillagers guard "
     "their outposts with crossbows and ravagers trample your crops. Breezes leap about you in trial chambers and send"
     " back every arrow, and ghasts shoot fireballs that you can hit back.", "area.html?a=mobs"),
    ("2026-12-23", "Mobs", "Stay awake for three nights and the phantoms come - but not where a cat is. Bats hang in "
     "the caves, a zombie that stays under water becomes a drowned, and zombies, husks and piglins run at you with "
     "spears, some of them riding.", "area.html?a=mobs"),
    ("2026-12-23", "Mobs", "Villages are places now: iron golems return to theirs, zombies walk through one from bed to"
     " bed at night, one night in ten twenty of them besiege it, and cats come to live there - all where somebody has "
     "a bed.", "area.html?a=mobs"),
    ("2026-12-23", "Commands", "/locate poi finds the nearest bed, bell, lodestone or any other point of interest. And "
     "/gamerule has the rules mobs go by - mob_griefing, universal_anger, mob_drops, max_entity_cramming and more -, "
     "which the world keeps.", "commands.html"),
    ("2026-12-23", "Blocks", "What a creeper, a bed or a respawn anchor blows up loses some of its drops, as in "
     "vanilla.", ""),
    ("2026-12-22", "The End", "The ender dragon: it circles its island, spits, lands to breathe at you, is healed by its crystals, "
     "and dies in ten seconds of light, for 12000 experience. Then the way home opens, with the egg on it, and a gateway to the "
     "outer islands - and four crystals call the dragon back. An eye of ender that is thrown shows the way to a stronghold.", ""),
    ("2026-12-22", "Vehicles", "Boats and rafts: row them on water or slide them over ice, two to a boat. Animals and villagers that "
     "touch one get in, and one with a chest keeps what it holds.", "area.html?a=vehicles"),
    ("2026-12-22", "Vehicles", "Minecarts run on rails, start and stop on powered ones, and take you and the animals in their way along - "
     "and those with chests, hoppers, furnaces and TNT work; detector rails feel them and hoppers fill them.", "area.html?a=vehicles"),
    ("2026-12-22", "Mobs", "Horses are tamed, saddled, armoured, bred and ridden, donkeys and mules carry chests, and llamas as much as "
     "they are strong enough for, in a row behind the one you lead - and spit at who hits them. In a thunderstorm a lone skeleton horse may be a trap.",
     "area.html?a=mobs"),
    ("2026-12-22", "Fishing", "Cast a rod into the water and wait: fish, junk and - in open water - treasure come out of it, with lure and "
     "luck of the sea. A hook that hits somebody pulls them along.", ""),
    ("2026-12-22", "Blocks", "The last blocks are in. Trial chambers can be fought through, alone or together, with a key for "
     "everybody at the end - or, for who brings a bad omen, an ominous one. Sculk sensors hear footsteps, doors, chests and "
     "arrows, wool muffles them, and comparators read what it was; shriekers warn and darken, though no warden comes yet.", ""),
    ("2026-12-22", "Terrain generation", "New land is there seven times sooner, and who flies over it no longer outruns it: a "
     "chunk takes an eighth of the work it took, and all of the machine's cores make the world - giving way to the game's own "
     "tick. Every block is where vanilla puts it, as before.", ""),
    ("2026-12-22", "Weather", "Thunderstorms strike: lightning seeks out rods, lights fires, cleans copper, charges creepers and turns "
     "pigs into zombified piglins. Snow settles where it is cold, and water freezes over from its edges.", ""),
    ("2026-12-22", "Projectiles", "Tridents: thrown and picked up again, coming back with loyalty, taking whoever holds one along "
     "through water and rain with riptide, and with channeling calling lightning down on whom they hit in a thunderstorm.",
     ""),
    ("2026-12-22", "Projectiles", "Crossbows, with multishot, piercing and quick charge, and fireworks: set off, shot by dispensers "
     "and crossbows, bursting with all their stars - and a boost for who glides. An elytra wears now, and a wall flown into "
     "hurts.", ""),
    ("2026-12-22", "Item frames, paintings & armor stands", "Item frames hang: put a thing in one, turn it, take it out. Maps hang wall "
     "after wall, and the elytra waits in its frame in the end ship, in worlds that are there already too. Paintings, armor stands "
     "that are dressed by hand, and cushions to sit on.", "items.html"),
    ("2026-12-22", "Items", "Bundles hold things, picked with the wheel and shaken out in the hand. Books are written, signed and "
     "read, goat horns are heard across the hills, a compass follows its lodestone, a map shows the banners it was used on, "
     "a spyglass is seen raised - and the debug stick works.", "items.html"),
    ("2026-12-22", "Mobs", "The creaking: it comes while nobody looks, and stands still while you do. Its heart wakes at night "
     "between two pale oak logs and grows resin when the creaking is hit; break it to be rid of both.", "area.html?a=mobs"),
    ("2026-12-22", "Projectiles", "Wind charges: throw one at your feet to leap, and the fall back costs nothing. They swing doors, "
     "ring bells, and can be hit back.", ""),
    ("2026-12-22", "Mobs", "Pigs are ridden, steered by a carrot on a stick, which makes them run. Striders walk the nether's lava, and "
     "carry you across with a warped fungus on a stick. Camels carry two and dash.", "area.html?a=mobs"),
    ("2026-12-22", "Mobs", "Leads: put a cow on one and it follows, is pulled along when you run, and comes off when you are too far away. "
     "A click on a fence ties up everything you lead, and shears cut it loose. Boats go on a lead too.", "area.html?a=mobs"),
    ("2026-12-22", "Mobs", "Jockeys: skeletons come riding on spiders, young zombies on chickens and husks on camel husks. A saddle goes "
     "on by hand, and shears take it off again. /ride puts anybody on anything.", "area.html?a=mobs"),
    ("2026-12-22", "Redstone", "Dispensers use what they hold: buckets, bone meal, shears, honeycomb, glowstone, spawn eggs, fire "
     "charges, boats, minecarts.", ""),
    ("2026-12-22", "Items", "Fish, axolotls, tadpoles and sulfur cubes go into a bucket and come out as they went in.", "items.html"),
    ("2026-12-22", "Enchantments", "Frost Walker freezes the water under your feet, and Soul Speed makes you fast on soul sand.", ""),
    ("2026-12-22", "Blocks", "Rain waters your fields, a torch melts ice, and shears stop kelp and vines from growing.", ""),
    ("2026-12-22", "Projectiles", "An ender pearl keeps its chunks loaded: it lands however far away you are. Pistons push arrows out of "
     "blocks.", ""),
    ("2026-12-22", "Projectiles", "Splash and lingering potions and bottles o' enchanting are thrown and dispensed: water puts out "
     "fires and sends endermen away. Glass bottles take water from a lake and the dragon's breath, and a bottle of water makes "
     "mud out of dirt.", ""),
    ("2026-12-22", "Commands", "/bossbar: bars at the top of the screen, with a name, a colour, notches and how full they are - "
     "for whom you say, in whichever dimension they are, and there again after a restart.", "commands.html"),
    ("2026-12-22", "Mobs", "Structures have who lives in them: villagers, cats, animals and an iron golem in a village - and a "
     "camel in a desert's -, vindicators and evokers in a mansion, shulkers in an end city, piglins and hoglins in a bastion, a "
     "witch and her cat in a hut, drowned in a ruin. Villagers, witches, evokers and piglins only stand there yet. And now and "
     "then a zombified piglin comes out of a nether portal.", "area.html?a=mobs"),
    ("2026-12-22", "Entity tracking", "Players hear one another walk - the step of the block they are on, a ladder, strokes and "
     "splashes in water, amethyst that rings; who sneaks is not heard - and see one another glide.", ""),
    ("2026-12-22", "Mobs", "Nothing comes up by itself in a trial chamber or an ancient city any more, and nether fortresses "
     "have their own: blazes, wither skeletons, skeletons and zombified piglins - in worlds that were made before, too.",
     "area.html?a=mobs"),
    ("2026-12-22", "Combat", "A hit, a blast or a goat throws you as hard as on a vanilla server: what is left of one throw is "
     "halved by the next, ice carries it further, and a jump is seen by the others as one.", ""),
    ("2026-12-22", "Blocks", "A block can no longer be put into a mob, a boat or a minecart; shulkers and boats are solid to mobs "
     "and items, and a shulker's lid lifts whoever stands on it. A dispenser gives a golem or a wither its head, and who builds "
     "past the height limit is told so.", ""),
    ("2026-12-22", "Mobs", "A villager that a zombie kills gets up as a zombie villager - always on hard, every other time on "
     "normal -, and weakness with a golden apple brings it back. A villager out of an egg is of its biome's kind.",
     "area.html?a=mobs"),
    ("2026-12-22", "Mobs", "A villager minds being hit, and an iron golem beside it goes for whoever has done it four times.",
     "area.html?a=mobs"),
    ("2026-12-22", "Mobs", "An arrow is still its shooter's when its chunk has been away: who is hit goes for the skeleton that "
     "shot it, and a mob that was hurt remembers by whom. A mob's arrow breaks no pot.", "area.html?a=mobs"),
    ("2026-12-22", "Items", "What /give drops at your feet nobody else can pick up, what has the curse of vanishing is gone when "
     "its player dies, and a chorus fruit no longer takes you onto the nether's roof.", "items.html"),
    ("2026-12-22", "Protocol 26.3", "One client can no longer slow the server down for everybody: how much it may send, make and be "
     "shown has an end that no honest player comes to - and who says it is further than it can have got is put back, as on a "
     "vanilla server.", ""),
    ("2026-12-22", "Mobs", "Goats, on snowy slopes and peaks, ram whoever stands about - a shield halves the throw -, break a "
     "horn off on a log or a stone, leap up to five blocks to where they cannot walk, and give milk; one in fifty screams. "
     "Frogs, in the swamps, croak, leap onto lily pads, lay frogspawn on the water and catch small slimes and magma cubes "
     "with their tongue - a magma cube leaves a froglight.", "area.html?a=mobs"),
    ("2026-12-22", "Mobs", "Camels, in the desert, stroll, lie down for a while and get up again, come for a cactus and have "
     "young ones - and are on their feet at once when something hurts them; riding is still to come. Sniffers sniff out a "
     "place and dig up torchflower seeds and pitcher pods, and two that are fed leave a sniffer egg.", "area.html?a=mobs"),
    ("2026-12-22", "Mobs", "Hoglins, in crimson forests, charge at players and toss what they hit, call each other when one is "
     "hurt, keep away from warped fungus and turn into zoglins outside the nether. Vindicators, out of their egg, are after "
     "players, villagers and iron golems with an axe - and after everything that lives, once you name one Johnny.",
     "area.html?a=mobs"),
    ("2026-12-22", "Mobs", "Mobs are heard as they walk and swim: each by its own step, or by the block it walks on.", "area.html?a=mobs"),
    ("2026-12-22", "Mobs", "On hard, some zombies break down doors of wood and copper, and a zombie that is hurt may "
     "call another out of the dark. Whatever the difficulty, zombies go for a turtle's eggs and trample them until "
     "they are gone.", "area.html?a=mobs"),
    ("2026-12-22", "Mobs", "Some zombies and skeletons pick up a better weapon or better armour that lies about, and "
     "drop it whole when they die. A dispenser puts armour and heads on whoever stands before it - a player, an "
     "armor stand, one of those mobs - and a saddle on a pig or a camel.", "area.html?a=mobs"),
    ("2026-12-22", "Health & hunger", "What a monster's blow, its arrow or an explosion takes of you goes by the "
     "difficulty: less on easy, half as much again on hard - and in a peaceful world nothing, though a blast still "
     "throws you.", ""),
    ("2026-12-22", "Mobs", "What a spawn egg says of its mob holds, whatever is drawn as it hatches: a zombie that is to be "
     "grown is never a baby, one that is to pick nothing up never does. One mob in twenty is left-handed. And a young mob "
     "is as small as it looks: a calf is hit, thrown, pushed and looked at as a calf and not as a cow, and a chick floats "
     "in water a hen stands in.", "area.html?a=mobs"),
    ("2026-12-22", "Mobs", "Monsters come by themselves in the nether and the end by the light there, whatever the "
     "hour in the overworld: hoglins and zombified piglins, and endermen in the end.", "area.html?a=mobs"),
    ("2026-12-21", "Mobs", "Zombies and skeletons are made dressed: as the world grows older and harder, now and then in a set of armour from leather "
     "to diamond, sometimes enchanted, a zombie with an iron sword, spear or shovel, a skeleton with an enchanted bow - "
     "and a pumpkin on the head on Halloween. What a mob wears drops by the chance its tag gives it.", "area.html?a=mobs"),
    ("2026-12-21", "Mobs", "A charged creeper's blast leaves the head of what it kills - a zombie's, a skeleton's, a "
     "wither skeleton's, a creeper's or a piglin's - one head a blast.", "area.html?a=mobs"),
    ("2026-12-21", "Mobs", "A zombie's spawn egg used on a zombie makes a baby zombie - so does a husk's on a husk and a "
     "zoglin's on a zoglin. And what hatches from an egg is heard as it appears - and is what the egg says it is: "
     "a warm cow, a brown mooshroom, a red sheep or a lime shulker from an egg given so. In peaceful nothing comes "
     "out of infested stone.", "area.html?a=mobs"),
    ("2026-12-21", "Mobs", "Polar bears: they leave you alone - unless you hit one or come near a cub, when it stands "
     "up, growls and swipes for six. A cub you hit runs off and calls the grown ones; they hunt foxes, and spawn on "
     "snow and ice with their cubs.", "area.html?a=mobs"),
    ("2026-12-21", "Mobs", "Zombified piglins: they leave you alone until you hit one - then it and every one of its "
     "kind about it come for you with their golden swords, angry for half a minute, and you cannot sleep while they "
     "are near.", "area.html?a=mobs"),
    ("2026-12-21", "Mobs", "Iron golems: they hunt monsters but leave creepers alone, hit hard enough to throw you "
     "into the air, turn on whoever hurts them - unless that player built them -, crack as they are hurt and are "
     "mended with iron ingots.", "area.html?a=mobs"),
    ("2026-12-21", "Mobs", "Snow golems: they throw snowballs at monsters, leave a trail of snow, melt in deserts, "
     "badlands, savannas and the nether, are hurt by water and rain, and shears take their pumpkin off.", "area.html?a=mobs"),
    ("2026-12-21", "Mobs", "Shulkers: they sit on a block's face, open to shoot bullets that home in and leave you "
     "floating, hide in their shell and teleport when hurt. Silverfish wake "
     "their friends out of infested stone, and go back into it. Blazes burn, shoot volleys of three fireballs that "
     "set you and the ground alight, and leave their rods.", "area.html?a=mobs"),
    ("2026-12-21", "Mobs", "Endermen: look one in the eyes and it comes for you, teleporting away from arrows, water "
     "and daylight - and they carry blocks about. Endermites bite, and live two minutes.", "area.html?a=mobs"),
    ("2026-12-20", "Nether", "The nether and the end are generated from the world's seed as vanilla makes them: the "
     "nether's five biomes with fortresses, bastion remnants, fossils and ruined portals, the end's islands with their "
     "obsidian spikes, chorus plants and end cities - ships and elytra included.", ""),
    ("2026-12-20", "Projectiles", "An ender pearl brings its thrower to where it lands from any dimension, spectators "
     "follow what they look through into the nether and the end, and a map shows its picture wherever it is "
     "carried.", ""),
    ("2026-12-20", "Commands", "Commands reach into every dimension: /give, /effect, /kill, /msg and the rest find "
     "players and entities in the nether and the end from anywhere, and /execute in <dimension> run works for every "
     "command.", "commands.html"),
    ("2026-12-20", "Blocks", "Portals work: light a frame of obsidian and walk through to the nether - a portal is found or "
     "built on the other side - fill an end portal's frame with eyes to reach the end and come home by the credits, and "
     "end gateways send what enters them to their exit. Mobs and items go through too.", ""),
    ("2026-12-20", "Commands", "/execute in <dimension> run tp: players can be sent to the nether and the end and back - "
     "each dimension ticks on a thread of its own - and who dies there comes back in the overworld.", "commands.html"),
    ("2026-12-19", "Mobs", "The first mobs that think with a Brain: armadillos roll up when scared, follow spider eyes and "
     "shed scutes; zoglins attack whatever lives.", "area.html?a=mobs"),
    ("2026-12-17", "Commands", "/version, /swing, /rotate, /spectate, /transfer and /setidletimeout - and players who do "
     "nothing for player-idle-timeout minutes are thrown out.", "commands.html"),
    ("2026-12-14", "Mobs", "Wither skeletons and the parched: a sword that withers, arrows that burn and that weaken.",
     "area.html?a=mobs"),
    ("2026-12-14", "Mobs", "Strays and boggeds: arrows that slow and that poison, shears for a bogged's mushrooms - and a "
     "skeleton in powder snow becomes a stray.", "area.html?a=mobs"),
    ("2026-12-14", "Mobs", "Cave spiders climb, leap and poison.", "area.html?a=mobs"),
    ("2026-12-14", "Mobs", "Husks: zombies of the desert that the sun does not burn - their hit makes hungry, and under "
     "water they become zombies.", "area.html?a=mobs"),
    ("2026-12-14", "Recipes", "Every recipe is made now: the 31 that work out what they make too - dyes, copies of "
     "banners and books, tipped arrows, shields, pots, repairs, fireworks, larger maps.", ""),
    ("2026-12-14", "Blocks", "The spawner, and the spawn rules of every mob.", ""),
    ("2026-12-14", "Mobs", "Mobs that think come by themselves: monsters in the dark up to the cap, animals on grass, and "
     "the herds a new chunk is made with.", "area.html?a=mobs"),
    ("2026-12-14", "Blocks", "The command blocks: impulse, chain and repeating.", ""),
    ("2026-12-14", "Blocks", "The bee nest and the beehive: honey, shears, bottles and a campfire's smoke.", ""),
    ("2026-12-13", "Enchanting", "The enchanting table: the same three offers as on a vanilla server, from the same seed.",
     ""),
    ("2026-12-13", "Blocks", "The bell, the beacon, the vault, potent sulfur and the blocks of a game master.",
     ""),
    ("2026-12-13", "Mobs", "Zombies, creepers, spiders and skeletons hunt, hit, shoot and blow up.", "area.html?a=mobs"),
    ("2026-12-13", "Mobs", "Cows, mooshrooms, pigs, sheep and chickens wander, follow food and breed.",
     "area.html?a=mobs"),
    ("2026-12-13", "Blocks", "The brewing stand, the lectern, the chiseled bookshelf, the ender chest, the jukebox and "
     "campfires.", ""),
    ("2026-12-13", "Blocks", "The stonecutter, the loom, the grindstone, the smithing and cartography tables; the anvils "
     "and the brush.", ""),
    ("2026-12-12", "Weather", "Rain and thunder come and go, every client sees the sky change, and rain puts out fire.",
     ""),
]
# The site's lists, each a page of its own (items.html...); every other count is an area page, area.html?a=<id>.
LISTS = ("items", "commands")


def page(key: str) -> str:
    return f"{key}.html" if key in LISTS else f"area.html?a={key}"


def roadmap(counts: dict[str, tuple[int, int, int]]) -> dict:
    """The roadmap's lists, checked, with how far each area in progress is: counts holds (done, in part, of) of every
    list and area page. Returns {"done": [title], "progress": [(title, page, done, part, of)], "next": [(title, note)],
    "later": [(title, note)], "recent": [(date, area, what, page)]}."""
    unknown = sorted(key for _, key in IN_PROGRESS if key not in counts)
    if unknown:
        die(f"site_areas.IN_PROGRESS counts by what is no list of the site and no area page: {unknown}")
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
