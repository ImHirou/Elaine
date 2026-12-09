# SPDX-License-Identifier: GPL-3.0-or-later
"""What the website says about each area of the game: the Recipes page (its rows go into site/data.js) and
the area pages (site/areas.js, drawn by site/area.js). Called by roadmap.py, which writes both files.

What can be read off the jar and the generator is read, not kept by hand:
  recipes         every recipe of the jar, by where it is made; done when the generator emits its kind
                  (gen_game: crafting_shaped / shapeless / transmute, COOKING)
  block entities  every block entity type; done when every block that has it can be placed (roadmap.py's rule)
  enchantments    every enchantment of the jar, each with a row below (a new one stops the script)
  mobs            every entity type that is a Mob, with the parts a mob is made of: which apply to it is the
                  jar's (its class chain, its egg, its loot table, the biomes and structures that spawn it,
                  the classes that declare mobInteract), which are done is said once, below, for all of them
What is not in the jar - which parts of a system are done, what is missing - is AREAS below, written from
docs/status.md and docs/conventions/: when a row there changes, the area here changes with it.
"""
from __future__ import annotations

import json
import re
import zipfile

import gen_game
import gen_physics
import mcgen
from mcgen import die, jar_for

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

# The parts of a mob, in the order a tile shows them. Each is (key, label, who it applies to, state, note);
# who: "all", or a function of the facts below. A part that is done for some mobs only is MOB_SPECIAL's.
MOB_GROUPS = [("Monsters", {"monster"}), ("Animals", {"creature", "axolotls"}),
              ("Water", {"water_creature", "water_ambient", "underground_water_creature"}),
              ("Ambient", {"ambient"}), ("Golems and villagers", {"misc"})]
# Classes whose mobInteract is only AgeableMob's (a spawn egg on it makes a baby) or Animal's (feeding):
# that is breeding, a part of its own.
GENERIC_INTERACT = {"AgeableMob", "Animal"}
# How some mobs come into the world besides spawning: (what, state, what is missing).
MOB_SPECIAL = {
    "iron_golem": ("Built from blocks", "done", ""),
    "snow_golem": ("Built from blocks", "done", ""),
    "copper_golem": ("Built from blocks", "part", "Always new copper, and its block does not become a chest."),
    "wither": ("Built from blocks", "done", ""),
    "chicken": ("Hatches from a thrown egg", "done", ""),
    "turtle": ("Hatches from turtle eggs", "done", ""),
    "sniffer": ("Hatches from a sniffer egg", "done", ""),
    "tadpole": ("Hatches from frogspawn", "done", "It never grows into a frog."),
    "happy_ghast": ("Grows from a dried ghast", "todo", ""),
}


def mob_interactions(version: str, classes: set[str]) -> set[str]:
    """The entity classes, by short name, that declare mobInteract themselves (javap -p)."""
    with zipfile.ZipFile(jar_for(version, client=False)) as z:
        names = [n[:-6].replace("/", ".") for n in z.namelist() if n.startswith("net/minecraft/world/entity/") and n.endswith(".class")]
    full = {}
    for short in classes:
        found = [n for n in names if n.rsplit(".", 1)[1] == short]
        if len(found) == 1:
            full[found[0]] = short
    out, current = set(), None
    for line in mcgen.javap_text(version, ["-p"], sorted(full)).splitlines():
        m = re.match(r"^(?:public |protected |private |abstract |final |static )*(?:class|interface|enum) ([\w.$]+)", line)
        if m:
            current = full.get(m.group(1))
        elif current and re.search(r"\bmobInteract\(", line):
            out.add(current)
    return out


def natural_spawns(vanilla) -> set[str]:
    """Entity types a biome spawns (26.3: the attribute gameplay/natural_mob_spawns) or a structure does (spawn_overrides)."""
    out: set[str] = set()

    def walk(x) -> None:
        if isinstance(x, dict):
            if "weight" in x and isinstance(x.get("type"), str) and "count" in x:
                out.add(x["type"])
            for y in x.values():
                walk(y)
        elif isinstance(x, list):
            for y in x:
                walk(y)
    for n in vanilla.names:
        if n.startswith("data/minecraft/worldgen/biome/"):
            walk(json.loads(vanilla.zip.read(n)).get("attributes", {}).get("minecraft:gameplay/natural_mob_spawns"))
        elif n.startswith("data/minecraft/worldgen/structure/"):
            walk(json.loads(vanilla.zip.read(n)).get("spawn_overrides"))
    if "minecraft:zombie" not in out or "minecraft:guardian" not in out:
        die("site_areas: the biomes' and structures' spawns were not found where 26.3 keeps them")
    return out


def mobs(version: str, vanilla, game: dict, item_names: set[str]) -> list:
    types = game["entities"]["types"]
    types = types.items() if isinstance(types, dict) else [(t["name"], t) for t in types]
    mob = sorted((n, t) for n, t in types if "Mob" in t["class"])
    declares = mob_interactions(version, {c for _, t in mob for c in t["class"]} - {"Entity", "LivingEntity", "Mob"})
    spawned = natural_spawns(vanilla)
    loot = {n[len("data/minecraft/loot_table/entities/"):-5] for n in vanilla.names
            if n.startswith("data/minecraft/loot_table/entities/") and n.count("/") == 4}
    unknown = sorted(set(MOB_SPECIAL) - {n.split(":", 1)[1] for n, _ in mob})
    if unknown:
        die(f"site_areas.MOB_SPECIAL names what is no mob of the jar: {unknown}")
    groups = []
    for gtitle, cats in MOB_GROUPS:
        tiles = []
        for name, t in mob:
            if t["category"] not in cats:
                continue
            short = name.split(":", 1)[1]
            own = sorted(set(t["class"]) & gen_physics.OWN_MOVEMENT)
            parts = [["Health and damage", DONE, ""],
                     ["Moves", TODO if own else DONE, "Stays where it is put." if own else ""]]
            if short in loot:
                parts.append(["Loot", DONE, ""])
            if f"minecraft:{short}_spawn_egg" in item_names:
                parts.append(["Spawn egg", DONE, ""])
            if short in MOB_SPECIAL:
                what, state, note = MOB_SPECIAL[short]
                parts.append([what, STATES[state], note])
            parts.append(["AI", TODO, ""])
            if name in spawned:
                parts.append(["Spawns by itself", TODO, ""])
            if "Animal" in t["class"]:
                parts.append(["Breeds", TODO, ""])
            if set(t["class"]) & (declares - GENERIC_INTERACT):
                parts.append(["Right-click", TODO, ""])
            tiles.append([title(name), parts])
        if tiles:
            groups.append([gtitle, tiles])
    return groups


# ---------------------------------------------------------------------------------------------------- the areas

# (id, title, summary, groups); groups: [(title or "", [(name, "done" | "part" | "todo", note)])].
# Written from docs/status.md and docs/conventions/ - keep them in step.
AREAS: list = [
    ("protocol", "Protocol 26.3",
     "The server speaks exactly one version, Minecraft 26.3 (protocol 777), with registries and game data generated from Mojang's official server jar.",
     [("", [
         ("Minecraft 26.3, protocol 777", "done", ""),
         ("Game data generated from the jar", "done", ""),
         ("Online and offline login", "done", ""),
         ("Configuration phase", "done", ""),
         ("Packet compression", "done", ""),
         ("Keep-alive", "done", ""),
         ("Asynchronous network loop on Linux", "done", ""),
         ("Proxy forwarding (Velocity)", "todo", "Velocity's modern forwarding is not supported yet."),
         ("Per-connection rate limits", "todo", "Not built yet; listed as a network follow-up."),
         ("IPv6 dual-stack by default", "todo", "Not the default yet; listed as a network follow-up."),
     ])]),
    ("encryption", "Encryption",
     "Online-mode connections are encrypted with AES-CFB8 and checked against Mojang's session server, with all players' output encrypted in one batch.",
     [("", [
         ("AES-CFB8 encryption", "done", ""),
         ("Account check with Mojang's session server", "done", ""),
         ("Offline mode", "done", ""),
         ("Batched encryption across players", "done", ""),
         ("Parallel decryption", "done", ""),
         ("Encryption off the game thread", "todo", "Runs on the game thread: 500 players in one place cost 8-25 ms a tick."),
     ])]),
    ("chunks", "Chunks & light",
     "Chunks are read or generated on worker threads, lit by a port of vanilla's light engine, sent at the client's pace, and unloaded when idle.",
     [("", [
         ("Paletted sections and chunk packets", "done", ""),
         ("Biomes per 4x4x4 cell", "done", ""),
         ("Sky and block light, vanilla's engine", "done", ""),
         ("Light kept when chunks unload and return", "done", ""),
         ("Chunks loaded and generated on worker threads", "done", ""),
         ("Sent in batches at the client's pace", "done", ""),
         ("Compressed chunk packets cached until changed", "done", ""),
         ("Idle chunks saved and unloaded", "done", ""),
         ("First lighting off the game thread", "todo", "A new chunk is still first lit on the game thread."),
         ("Display data of unread block entities", "todo", "Block entities kept unread from an import go out without their display data."),
         ("Nether and End", "todo", "Only one dimension, the overworld, exists."),
     ])]),
    ("saving", "World saving",
     "Chunks and players are saved in the server's own crash-safe format when they leave, on a timer and at shutdown, never on the game thread.",
     [("", [
         ("Own region format with checksums", "done", ""),
         ("Crash-safe: chunks never overwritten in place", "done", ""),
         ("Blocks, biomes and light", "done", ""),
         ("Block entities, entities and scheduled ticks", "done", ""),
         ("Saved on unload, autosave and shutdown", "done", ""),
         ("Chunks return exactly as saved", "done", ""),
         ("Player files", "done", ""),
         ("Seed, clocks and loot sequences kept", "done", ""),
         ("Drawn maps kept", "done", ""),
         ("No disk access on the game thread", "done", ""),
         ("World locked against a second server", "done", ""),
         ("Export back to Anvil", "todo", "Worlds cannot be written back in vanilla's format."),
         ("save-all and save-off commands", "todo", "Missing; the server saves on its own schedule and at shutdown."),
         ("Worlds of other data versions", "todo", "Only this version's worlds are read; there is no converter."),
     ])]),
    ("import", "Anvil world import",
     "A vanilla 26.3 world put in the world folder is imported once at startup; what the server cannot use yet is kept, unread.",
     [("", [
         ("One-time import at startup", "done", ""),
         ("Blocks, biomes and saved light", "done", ""),
         ("Scheduled fluid ticks", "done", ""),
         ("Chests, barrels and furnaces with contents", "done", ""),
         ("Unopened loot chests filled on first look", "done", ""),
         ("Seed and world clocks", "done", ""),
         ("Flat worlds keep their layers", "done", ""),
         ("Entities and other block entities", "todo", "Kept with the chunk as data, but not shown or run."),
         ("Scheduled block ticks", "todo", "Kept as data, unread; only fluid ticks are read."),
         ("Terrain beyond the imported area", "todo", "Past the imported chunks there is flat ground or nothing, not generated terrain."),
         ("Players of the imported world", "todo", "Players start anew; vanilla player files are not read."),
         ("Older world versions", "todo", "Only the current data version; older worlds must be upgraded by vanilla first."),
         ("Nether and End of imported worlds", "todo", "Only the overworld is read."),
         ("lz4-compressed region files", "todo", "The import stops on worlds saved with lz4."),
     ])]),
    ("terrain", "Terrain generation",
     "The default world type generates the overworld block for block as vanilla does for the same seed, structures and their loot included.",
     [("", [
         ("World seed and vanilla spawn point", "done", ""),
         ("Biomes", "done", ""),
         ("Terrain shape, aquifers and surface", "done", ""),
         ("Caves and canyons", "done", ""),
         ("Ores, plants, trees: all 171 features", "done", ""),
         ("All 48 overworld structures", "done", ""),
         ("Loot in structure chests", "done", ""),
         ("Treasure and explorer maps", "done", ""),
         ("Finding structures with /locate", "done", ""),
         ("Flat worlds", "done", ""),
         ("Mobs placed by structures", "todo", "Kept with the chunk as data: they are not made into mobs yet."),
         ("Loot of dispensers, pots, vaults, suspicious sand", "todo", "Their loot tables are named but never rolled."),
         ("/locate biome and points of interest", "todo", "Recognised but refused."),
         ("Nether, End and other world presets", "todo", "Only the overworld with the default preset is generated."),
     ])]),
    ("physics", "Physics",
     "Items, TNT, falling blocks, orbs, projectiles and 59 kinds of mob move bit for bit as on vanilla; mobs do not walk by themselves.",
     [("", [
         ("Collision with every block shape", "done", ""),
         ("Items, primed TNT and falling blocks", "done", ""),
         ("59 kinds of mob fall and get pushed", "done", ""),
         ("Water, lava and currents", "done", ""),
         ("Slime, honey, cobwebs and bouncing", "done", ""),
         ("Movement attributes and effects", "done", ""),
         ("Burning in fire and lava", "done", ""),
         ("Matched to vanilla in 566 recorded cases", "done", ""),
         ("Resting items skip full ticks", "done", ""),
         ("Mobs that fly, swim or climb", "todo", "No mob brain: these stay where they are put."),
         ("Landing on pointed dripstone", "todo", "Not there yet."),
         ("Player splash and swimming sounds", "todo", "Not played; other splashes and fire hisses are."),
         ("Server-side player movement", "todo", "The server does not compute a player's own velocity; the client moves it."),
         ("Boats, shulkers and moving piston blocks", "todo", "Nothing collides with boats or shulkers, or stands on blocks a piston moves."),
     ])]),
    ("tracking", "Entity tracking",
     "Who sees which entity, and what each viewer is told, follows vanilla's tracker; each update is encoded once and copied to every viewer.",
     [("", [
         ("Who sees whom", "done", ""),
         ("Movement, rotation, head turn and velocity", "done", ""),
         ("Each update encoded once for all viewers", "done", ""),
         ("Names, glowing, armor stand poses and equipment", "done", ""),
         ("Packets match vanilla byte for byte", "done", ""),
         ("Players' pose, swimming, held items, swings", "done", ""),
         ("Spectators hidden from non-spectators", "done", ""),
         ("Attributes sent only where clients read them", "done", ""),
         ("Effect particles, glowing and invisibility shown", "done", ""),
         ("Locator bar", "todo", "Waypoints are not sent."),
         ("Footsteps and jump motion of players", "todo", "Others do not hear footsteps or get a player's jump velocity."),
         ("Movement checks", "todo", "Moves are not checked; vanilla refuses a 12-block step, this server passes it on."),
     ])]),
    ("inventory", "Inventory",
     "Item stacks and their components, the player's inventory, container menus, creative mode, dropping and picking up behave as vanilla's, packet for packet.",
     [("", [
         ("Item stacks with their components", "part", "93 of 122 components read; a stack a client sends with its own food, tool, weapon or equippable data is refused."),
         ("Shulker box and bundle contents", "done", ""),
         ("Creative inventory", "done", ""),
         ("Every kind of inventory click", "done", ""),
         ("Dropping and throwing items", "done", ""),
         ("Offhand swap and pick block", "done", ""),
         ("/clear", "part", "An item predicate with components, such as stone[damage=1], is refused."),
         ("Dropped items: fall, merge, pick up, despawn", "done", ""),
         ("Held and worn items shown to others", "done", ""),
         ("Container menus match vanilla", "done", ""),
         ("Recipe book", "todo", "The recipe book is not there."),
         ("Bundle clicks", "todo", "What a bundle does when clicked is not there."),
         ("Item checksums sent with clicks", "todo", "The item checksums a client sends with a click are not checked."),
         ("Inventory saved with the player", "done", ""),
     ])]),
    ("fluids", "Fluids",
     "Water and lava flow, mix and drain as in vanilla, with waterlogged blocks, sponges, buckets and bubble columns.",
     [("", [
         ("Water and lava flow", "done", ""),
         ("Obsidian, cobblestone, stone and basalt from mixing", "done", ""),
         ("Infinite water sources, as a setting", "done", ""),
         ("Waterlogged blocks", "done", ""),
         ("Sponge", "done", ""),
         ("Water and lava buckets", "done", ""),
         ("Powder snow and its bucket", "done", ""),
         ("Bubble columns", "done", ""),
         ("Frosted ice", "done", ""),
         ("Floating, sinking and currents", "done", ""),
         ("Lava setting things on fire", "todo", "There is no fire block, so lava lights nothing."),
         ("Ice melting", "todo", "Ordinary ice does not melt; frosted ice does."),
         ("Cauldrons", "todo", "Not placeable yet."),
         ("Water in unported blocks of imported worlds", "todo", "Such blocks neither take nor give water."),
     ])]),
    ("gamemodes", "Game modes",
     "Survival, creative, adventure and spectator behave as in vanilla; a new player is creative unless the server's game mode setting says otherwise.",
     [("", [
         ("Survival, creative, adventure and spectator", "done", ""),
         ("/gamemode, /defaultgamemode and F3+F4 switcher", "done", ""),
         ("Default and forced game mode settings", "done", ""),
         ("Survival players use up items", "done", ""),
         ("Survival mining and tool wear", "done", ""),
         ("Survival health, hunger, combat and experience", "done", ""),
         ("Adventure and spectator cannot build", "done", ""),
         ("Spectators hidden from other players", "done", ""),
         ("Spectators look into containers", "done", ""),
         ("Spectator camera through an entity", "done", ""),
         ("Game mode saved per player", "done", ""),
         ("Adventure mode place and break permissions", "todo", "Not read, so adventure players place and break nothing at all."),
     ])]),
    ("combat", "Combat",
     "Player attacks, critical hits, sweeps, enchantments, armor, shields, the mace and spears work as in vanilla; mobs do not fight back yet.",
     [("", [
         ("Player attacks and attack cooldown", "done", ""),
         ("Critical hits, sweeps and sprint knockback", "done", ""),
         ("Weapon stats from item data", "done", ""),
         ("Combat enchantments", "done", ""),
         ("Armor and armor wear", "done", ""),
         ("Shields", "done", ""),
         ("Mace and wind burst", "done", ""),
         ("Spears and lunge", "done", ""),
         ("PvP on or off", "done", ""),
         ("Mobs that attack or fight back", "todo", "No mob brain: mobs neither attack nor react to being hit."),
         ("Knockback of a moving player", "todo", "A hit player is knocked back from rest; the server does not know its own speed."),
         ("Hitting back fireballs and wind charges", "todo", "These projectiles do not exist yet."),
         ("Teams", "todo", "There are no teams."),
         ("Wind burst on buttons and bells", "todo", "A burst of wind does not press buttons or ring bells."),
     ])]),
    ("effects", "Mob effects",
     "All 40 effects can be given, ticked, shown and saved; /effect, potions, food and totems give them, and the results match vanilla's.",
     [("", [
         ("/effect command", "done", ""),
         ("Stronger effects override weaker ones", "done", ""),
         ("Speed, strength, haste and other modifier effects", "done", ""),
         ("Poison, wither, regeneration, instant health and damage", "done", ""),
         ("Resistance, fire resistance, absorption, water breathing", "done", ""),
         ("Levitation, slow falling and dolphin's grace", "done", ""),
         ("Effects from potions and food", "done", ""),
         ("Totem of undying", "done", ""),
         ("Effect particles and glowing seen by others", "done", ""),
         ("Effects saved with mobs and players", "done", ""),
         ("Omens, hero of the village, luck, oozing", "part", "Kept and shown but do nothing: no raids, trial spawners, villages or slime sizes."),
         ("Splash and lingering potions", "todo", "They cannot be thrown yet."),
         ("Beacon", "todo", "Beacons are not there yet."),
         ("Effects given by mobs", "todo", "No mob brain, so mobs give no effects to each other or their victims."),
     ])]),
    ("attributes", "Attributes",
     "Every entity's attributes are computed exactly as vanilla computes them and changed by commands, equipment, enchantments, effects and sprinting.",
     [("", [
         ("Values computed exactly as vanilla", "done", ""),
         ("/attribute command", "done", ""),
         ("Armor and weapon modifiers", "done", ""),
         ("Enchantment modifiers", "done", ""),
         ("Effect modifiers", "done", ""),
         ("Sprinting and freezing slowdown", "done", ""),
         ("Used by movement, mining, combat and health", "done", ""),
         ("Sent only where clients read them", "done", ""),
         ("Saved with entities and players", "done", ""),
         ("Entity scale", "todo", "Any scale other than 1 is refused."),
         ("Modifiers set on a single item", "todo", "Item stacks with their own attribute modifiers are refused."),
         ("Random attributes of zombies, horses, slimes", "todo", "Mobs do not draw or set their own attributes yet."),
         ("Locator bar range and follow range", "part", "Kept, shown and sent, but nothing uses them yet."),
     ])]),
    ("time", "Day & night",
     "The day runs on 26.x world clocks as in vanilla, with /time, /tick and sleeping through the night; weather is not there yet.",
     [("", [
         ("World clocks and time of day", "done", ""),
         ("Time sent to clients as vanilla does", "done", ""),
         ("Time saved and imported", "done", ""),
         ("Sky darkens at night", "done", ""),
         ("/time command", "done", ""),
         ("/tick: rate, freeze, step, sprint", "done", ""),
         ("Sleeping through the night", "done", ""),
         ("Sleeping percentage setting and game rule", "done", ""),
         ("Setting to stop time", "done", ""),
         ("Weather", "todo", "There is no weather yet."),
         ("Other game rules", "todo", "Most game rules are missing; /gamerule knows only a few."),
         ("Time-driven mob behaviour", "todo", "Monsters burning by day and villagers' work hours are missing."),
         ("Phantoms and sleep statistics", "todo", "No sleep statistics, so no phantoms come for players who do not sleep."),
     ])]),
    ("chat", "Chat",
     "Player chat, system messages and the talking commands reach clients as vanilla sends them, but unsigned: secure chat is not there yet.",
     [("", [
         ("Player chat", "done", ""),
         ("One encoding for all recipients", "done", ""),
         ("Join and leave messages", "done", ""),
         ("Chat visibility settings", "done", ""),
         ("Limit on messages in a row", "done", ""),
         ("Console and command messages", "done", ""),
         ("/say, /me, /msg, /teammsg and /tellraw", "done", ""),
         ("Death messages", "done", ""),
         ("Signed (secure) chat", "todo", "Messages are not signed or checked; secure chat is off."),
         ("Text filtering", "todo", "No text filtering."),
         ("Teams", "todo", "There are no teams; /teammsg answers as for a player in no team."),
     ])]),
    ("experience", "Experience",
     "Players earn and lose experience as in vanilla; orbs drop from ores, mobs and furnaces and move exactly like vanilla's.",
     [("", [
         ("Levels and points", "done", ""),
         ("/experience and /xp", "done", ""),
         ("Experience orbs", "done", ""),
         ("Orbs merge and fly to players", "done", ""),
         ("Mending", "done", ""),
         ("From ores, sculk and spawners", "done", ""),
         ("From mobs killed by players", "done", ""),
         ("From furnaces", "done", ""),
         ("Lost on death", "done", ""),
         ("Enchanting table, anvil and grindstone", "todo", "Nothing spends levels yet."),
         ("Bottles o' enchanting, fishing, breeding, trading", "todo", "None of these exist yet."),
         ("From blocks blown up by TNT", "todo", "Blocks taken by an explosion give no experience."),
         ("Keep-inventory and drop game rules", "todo", "These game rules stay at their defaults."),
     ])]),
    ("redstone", "Redstone",
     "Redstone updates in vanilla's exact order, so the same builds behave the same.",
     [("", [
         ("Redstone dust in vanilla's update order", "done", ""),
         ("Torches, repeaters and comparators", "done", ""),
         ("Levers, buttons and pressure plates", "done", ""),
         ("Observers, tripwires, daylight detectors and targets", "done", ""),
         ("Note blocks, copper bulbs and trapped chests", "done", ""),
         ("Pistons, slime and honey", "done", ""),
         ("Hoppers", "done", ""),
         ("Droppers and dispensers", "part", "Dispensers shoot arrows, snowballs and eggs, prime TNT and fill buckets; other items fail."),
         ("Crafter", "done", ""),
         ("Rails: powered, detector and activator", "done", ""),
         ("Lamps, doors and TNT on a signal", "done", ""),
         ("Minecarts on rails", "todo", "No vehicles yet, so no minecarts on rails or by hoppers."),
         ("Sculk sensors, bells, jukeboxes, lecterns, command blocks", "todo", "Not there, nor the chiseled bookshelf: their block entities and game events are missing."),
         ("Lightning rods struck by lightning", "todo", "No weather, so no lightning."),
     ])]),
    ("health", "Health & hunger",
     "Players and mobs take damage, die, drop loot and respawn as in vanilla; players get hungry, eat, heal and starve.",
     [("", [
         ("Damage, hit cooldown and knockback", "done", ""),
         ("Falls, fire, lava, drowning and other hazards", "done", ""),
         ("Mob death and loot drops", "done", ""),
         ("Player death, death screen and dropped items", "done", ""),
         ("Respawn at bed or spawn point", "done", ""),
         ("World spawn and /setworldspawn", "part", "Newcomers and the dead appear on the spawn's own column; vanilla picks one within ten blocks of it."),
         ("/damage and /kill", "done", ""),
         ("Hunger, saturation and exhaustion", "done", ""),
         ("Healing when fed, starving when empty", "done", ""),
         ("Eating food and cake", "done", ""),
         ("Difficulty and /difficulty", "done", ""),
         ("Health and hunger saved", "done", ""),
         ("Damage scaled by difficulty", "todo", "Damage counts as on normal whatever the difficulty."),
         ("Fire blocks, lightning, anvils, stalactites, world border", "todo", "These damage sources do not exist yet."),
         ("Game rules, statistics and advancements", "todo", "Game rules stay at vanilla's defaults; no damage statistics or advancements."),
     ])]),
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


def areas(version: str, vanilla, game: dict, blocks: list, placeable: dict[str, bool], item_names: set[str]) -> dict:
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
    out.append({"id": "mobs", "title": "Mobs", "kind": "mobs",
                "summary": "Every mob of the game and the parts it is made of. None has a brain yet: a mob stands, "
                           "falls and is pushed, takes damage and drops its loot, but does not walk, look or fight.",
                "groups": mobs(version, vanilla, game, item_names)})
    return {"version": version, "areas": out}
