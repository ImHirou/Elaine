#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Writes docs/blocks-roadmap.md: every block of the game, by the class that gives it its
behaviour, as a checklist of what the server simulates and what is still to be ported. And
site/data.js: the same blocks, vanilla's commands with which of them the server has, and every item
that is not a block with how far it is done, for the website's Blocks, Commands and Items pages; and
site/areas.js, the website's pages of the areas in progress and of the mobs (tools/mcgen/site_areas.py). And the roadmap: README.md's table and the
lists of site/roadmap.html, each between two markers in a file otherwise written by hand, from the
lists of site_areas.py, with how far each area in progress is counted off the pages above.

    python3 tools/mcgen/roadmap.py            # rewrite what is stale
    python3 tools/mcgen/roadmap.py --check    # fail if any is stale

The ticks are not kept by hand. A block is done when the generator makes it placeable
(gen.py placement_kind, gen_game.py PORTED_BLOCKS) - which it only does when every hook vanilla
runs for the block is one the server implements. So porting a block class is: write it, enter it
in PORTED_BLOCKS, `mcgen.py generate`, and run this. What is curated here is the order: the
milestones below group the block classes by the system they wait for.

Reads the caches of `mcgen.py blockdata`, `gamedata` and `reports`, and for the commands the lines
src/server/commands/commands.cpp registers; runs nothing.
"""
from __future__ import annotations

import html
import json
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import gen  # noqa: E402
import gen_game  # noqa: E402
import mcgen  # noqa: E402
import site_areas  # noqa: E402
from mcgen import ROOT, die, vdir, version_info  # noqa: E402

OUT = ROOT / "docs" / "blocks-roadmap.md"
SITE = ROOT / "site" / "data.js"
SITE_AREAS = ROOT / "site" / "areas.js"
README = ROOT / "README.md"
ROADMAP_HTML = ROOT / "site" / "roadmap.html"
COMMANDS_CPP = ROOT / "src" / "server" / "commands" / "commands.cpp"
# What this script writes into a file that is otherwise written by hand lies between these two lines.
BEGIN = "<!-- Written by tools/mcgen/roadmap.py from tools/mcgen/site_areas.py: change those, not this. -->"
END = "<!-- End of what roadmap.py writes. -->"
MONTHS = "Jan Feb Mar Apr May Jun Jul Aug Sep Oct Nov Dec".split()

# Milestones in dependency order: (title, what has to exist first, block classes by regex).
# A class goes to the first milestone that claims it; one that nobody claims stops the script.
MILESTONES = [
    ("Plain blocks", "Nothing: a state that is stored, lit and sent. Done since the first world.",
     r"^(Block|RotatedPillarBlock|DropExperienceBlock|StainedGlassBlock|TransparentBlock|HalfTransparentBlock|TintedGlassBlock|"
     r"InfestedBlock|InfestedRotatedPillarBlock|NetherrackBlock|"
     r"BonemealableFeaturePlacerBlock|IceBlock|SoulSandBlock|SlimeBlock|HoneyBlock|HayBlock|MagmaBlock|"
     r"WebBlock|StructureVoidBlock|MudBlock|RootedDirtBlock|AmethystBlock|CryingObsidianBlock|PoweredBlock|"
     r"AirBlock)$"),
    ("Block entities and menus: the first four", "Menus over containers, recipes, a furnace's tick, primed TNT and explosions.",
     r"^(ChestBlock|FurnaceBlock|CraftingTableBlock|TntBlock)$"),
    ("Shapes: a state from how the block is placed and what stands beside it",
     "BlockPlaceContext - the clicked face and where on it, the player's look, a block replaced by more of itself - and "
     "`updateShape` for every neighbour change are there (`server/blocks/block_shapes.cpp`: slabs, stairs, fences, panes, walls, "
     "lanterns, chains). What is left has a rule of its own: a path that turns to dirt, a pumpkin that makes a golem, "
     "what grows on the faces of other blocks.",
     r"^(SnowyBlock|SlabBlock|StairBlock|WallBlock|FenceBlock|IronBarsBlock|StainedGlassPaneBlock|GlazedTerracottaBlock|ChainBlock|"
     r"LanternBlock|EndRodBlock|HugeMushroomBlock|CarvedPumpkinBlock|EquipableCarvedPumpkinBlock|BarrierBlock|LightBlock|PathBlock|"
     r"MangroveRootsBlock|WaterloggedTransparentBlock|HeavyCoreBlock|PointedDripstoneBlock|RodBlock|DirectionalBlock|"
     r"MultifaceBlock|GlowLichenBlock|SculkVeinBlock|MossyCarpetBlock|HangingMossBlock|CopperGrateBlock)$"),
    ("Support: blocks that need something to stand on or hang from",
     "`canSurvive` and the break-and-drop when the support goes are there (`Game::can_survive`, `break_block`: torches, amethyst); "
     "each class is its own rule of placement and its own drops. Survival drops need loot tables with a tool.",
     r"^(TorchBlock|WallTorchBlock|LadderBlock|.*CarpetBlock|FlowerBlock|TallFlowerBlock|DoublePlantBlock|TallGrassBlock|BushBlock|"
     r"DryVegetationBlock|ShortDryGrassBlock|TallDryGrassBlock|MushroomBlock|ShelfMushroomBlock|WitherRoseBlock|EyeblossomBlock|"
     r"FlowerBedBlock|LeafLitterBlock|FireflyBushBlock|NetherRootsBlock|NetherSproutsBlock|RootsBlock|AzaleaBlock|"
     r"AmethystClusterBlock|SnowLayerBlock|LilyPadBlock|SporeBlossomBlock|HangingRootsBlock|PinkPetalsBlock|CactusFlowerBlock|"
     r"SmallDripleafBlock|BigDripleafBlock|BigDripleafStemBlock|FrogspawnBlock|DecoratedPotBlock)$"),
    ("Scheduled ticks and falling blocks", "The tick queue (`world::LevelTicks`) and `FallingBlockEntity` are there: sand, gravel, "
     "concrete powder. What is left hurts what it lands on (anvils: damage), teleports (the dragon egg) or has a block entity.",
     r"^(SandBlock|ColoredFallingBlock|ConcretePowderBlock|AnvilBlock|DragonEggBlock|ScaffoldingBlock|FallingBlock|"
     r"BrushableBlock)$"),
    ("Fluids", "Water and lava: flowing (`FlowingFluid.tick`), waterlogging (`getFluidState`, `SimpleWaterloggedBlock`), buckets.",
     r"^(LiquidBlock|SpongeBlock|WetSpongeBlock|KelpBlock|KelpPlantBlock|SeagrassBlock|TallSeagrassBlock|SeaPickleBlock|.*Coral.*|"
     r"BubbleColumnBlock|FrostedIceBlock|ConduitBlock|.*CauldronBlock|PowderSnowBlock|MangrovePropaguleBlock)$"),
    ("Random ticks: growth, spread and decay", "Random block ticks are there, and sections whose ticks could do nothing are passed by: "
     "a class that is ported says in `state::kRandom` when its tick can act (`RANDOM_TICK_KINDS` in gen_game.py; docs/architecture.md, "
     "\"Block updates\"). Still needed: bone meal, tree and mushroom features for what grows into a structure, fire's spread.",
     r"^(GrassBlock|MyceliumBlock|NyliumBlock|BuddingAmethystBlock|CropBlock|CarrotBlock|PotatoBlock|BeetrootBlock|TorchflowerCropBlock|PitcherCropBlock|StemBlock|AttachedStemBlock|"
     r"PumpkinBlock|FarmlandBlock|SaplingBlock|.*LeavesBlock|VineBlock|CactusBlock|SugarCaneBlock|BambooSaplingBlock|"
     r"BambooStalkBlock|CocoaBlock|NetherWartBlock|SweetBerryBushBlock|.*VinesBlock|.*VinesPlantBlock|CaveVines.*|"
     r"ChorusPlantBlock|ChorusFlowerBlock|NetherFungusBlock|FireBlock|SoulFireBlock|Weathering.*|TurtleEggBlock|SnifferEggBlock|"
     r"SulfurSpikeBlock|"
     r"DriedGhastBlock|MossBlock|SculkBlock|SculkCatalystBlock|RedStoneOreBlock)$"),
    ("Blocks that answer a click without a menu", "`useItemOn` / `useWithoutItem` beyond opening a screen: the item in hand changes, "
     "the block changes state, a sound plays.",
     r"^(DoorBlock|TrapDoorBlock|FenceGateBlock|CakeBlock|CandleBlock|CandleCakeBlock|FlowerPotBlock|ComposterBlock|"
     r"RespawnAnchorBlock|EndPortalFrameBlock|CopperBulbBlock|LightningRodBlock|StrawBedBlock)$"),
    ("Menus without a block entity", "The menu classes and their recipes: `AnvilMenu`, `GrindstoneMenu`, `LoomMenu`, "
     "`CartographyTableMenu`, `SmithingMenu`, `StonecutterMenu` (and the stonecutter recipes in `update_recipes`).",
     r"^(LoomBlock|CartographyTableBlock|GrindstoneBlock|SmithingTableBlock|StonecutterBlock|FletchingTableBlock)$"),
    ("Block entities: containers", "The chest's machinery again - a block entity with stacks, a menu, what the client is told - plus "
     "each one's own tick or rule: hoppers move items, shulker boxes keep theirs when broken (stacks inside stacks).",
     r"^(BarrelBlock|TrappedChestBlock|EnderChestBlock|ShulkerBoxBlock|HopperBlock|DropperBlock|DispenserBlock|BlastFurnaceBlock|"
     r"SmokerBlock|BrewingStandBlock|CampfireBlock|ChiseledBookShelfBlock|ShelfBlock|CrafterBlock|.*CopperChestBlock|"
     r"LecternBlock|JukeboxBlock)$"),
    ("Block entities: what a client is shown", "Block entities whose data travels to the client: `getUpdateTag` in the chunk packet, "
     "`block_entity_data` on change (`nbt::Writer` is there), text through `text::transcode`.",
     r"^(StandingSignBlock|WallSignBlock|CeilingHangingSignBlock|WallHangingSignBlock|BannerBlock|WallBannerBlock|BedBlock|"
     r".*SkullBlock|.*HeadBlock|BeaconBlock|BellBlock|EnchantingTableBlock|BeehiveBlock|.*CopperGolemStatueBlock|"
     r"CreakingHeartBlock|SculkSensorBlock|CalibratedSculkSensorBlock|SculkShriekerBlock|VaultBlock|TrialSpawnerBlock|SpawnerBlock|"
     r"PotentSulfurBlock)$"),
    ("Redstone", "Signals are `SignalGetter`'s, from tables by state (docs/conventions/redstone.md). Left for the systems that are "
     "not there: what rides (a detector rail feels nothing), lightning on a rod, and what a dispenser does with an item besides "
     "shooting an arrow, a snowball or an egg, putting on what is worn, and dropping the rest.",
     r"^(RedstoneWireBlock|RedstoneTorchBlock|RedstoneWallTorchBlock|RepeaterBlock|ComparatorBlock|LeverBlock|ButtonBlock|"
     r"PressurePlateBlock|WeightedPressurePlateBlock|ObserverBlock|PistonBaseBlock|PistonHeadBlock|MovingPistonBlock|NoteBlock|"
     r"TargetBlock|RedstoneLampBlock|TripWireHookBlock|TripWireBlock|DaylightDetectorBlock|RailBlock|PoweredRailBlock|"
     r"DetectorRailBlock)$"),
    ("Portals and technical blocks", "Other dimensions; operators and commands; structures.",
     r"^(NetherPortalBlock|EndPortalBlock|EndGatewayBlock|CommandBlock|StructureBlock|JigsawBlock|TestBlock|TestInstanceBlock)$"),
]

# Systems every family leans on, beyond its own class: the part of the roadmap that is not a block.
SYSTEMS = [
    ("x", "Block entities: stored per chunk, listed in the chunk packet, created and removed with their block"),
    ("x", "Menus on blocks: `open_screen`, any number of slots, data slots, closing when out of reach"),
    ("x", "Crafting: shaped, shapeless and transmute recipes; smelting, smoking and blasting; fuel, and how fast it cooks"),
    ("x", "Entity physics for one kind (primed TNT): gravity, collision with blocks, bounce, speed factor"),
    ("x", "Explosions: rays, exposure, block drops, chain reactions"),
    ("x", "Mining: a block broken over time, the tool's speed and wear, block drops through loot tables with a tool and "
          "enchantments"),
    (" ", "Survival: health, damage, hunger, experience"),
    ("x", "Neighbour updates: `neighborChanged` and `updateShape` in vanilla's order (`CollectingNeighborUpdater`), blocks that "
          "break when what holds them goes"),
    ("x", "Scheduled block ticks (`LevelTicks`), saved with their chunk"),
    ("x", "Random block ticks, at the simulation distance"),
    ("x", "Falling blocks (`FallingBlockEntity`)"),
    ("x", "The particles and the sound of a block breaking, for the others (level event 2001)"),
    ("x", "The sound of a block being placed, for the others (`sound`)"),
    (" ", "Fluids: water and lava that flow, fluid ticks, waterlogged blocks that ask for them"),
    ("x", "Redstone signals (`SignalGetter`), dust in vanilla's order, block events, pistons"),
    (" ", "The time of day and the weather: light that changes with them, rain and snow on blocks (`tickPrecipitation`)"),
    (" ", "Experience orbs: a furnace's stored experience, ores blown up by a player's TNT"),
    ("x", "Item physics: dropped and spilled items fall and are pushed by explosions"),
    (" ", "What blocks do to entities inside them (`entityInside`): cobweb, honey, bubble columns, portals, pressure plates"),
    (" ", "The recipe book (`recipe_book_add`, `place_recipe`) and recipe unlocking"),
    ("x", "Special crafting recipes: dyed armour, banner and book copies, fireworks, map extending, repairing, shield "
          "decoration, tipped arrows, decorated pots"),
    (" ", "Block entity names and locks (a chest named on an anvil), saved block entity data on placed items (ctrl + pick block)"),
    (" ", "Comparator output of containers (`getAnalogOutputSignal`)"),
    ("x", "Persistence of block entities with their chunk"),
]


def our_commands() -> dict[str, list[str]]:
    """The commands the server registers, each with its other names: the first word of every
    `r.add(...)` and every `r.alias(...)` of commands.cpp. A line that begins with a variable
    (`attribute + "get ..."`, `at + " set ..."`) is followed to the first word that variable is given."""
    src = COMMANDS_CPP.read_text()
    names: dict[str, list[str]] = {}
    for m in re.finditer(r'\br\.add\(\s*(?:"([\w-]+)|(\w+)\s*\+)', src):
        word = m.group(1)
        if word is None:
            var = re.search(r'\b%s\b\s*[=:]\s*\{?\s*(?:std::string\()?"([\w-]+)' % m.group(2), src)
            if not var:
                die(f"commands.cpp: what `{m.group(2)}` begins with is not a string this script can read")
            word = var.group(1)
        names.setdefault(word, [])
    if not names:
        die("commands.cpp: no r.add(...) found - has registering commands changed its shape?")
    for m in re.finditer(r'\br\.alias\(\s*"([\w-]+)",\s*"([\w-]+)"', src):
        if m.group(2) not in names:
            die(f"commands.cpp: alias {m.group(1)} of a command that is not registered: {m.group(2)}")
        names[m.group(2)].append(m.group(1))
    return names


def site_data(v: dict, d: Path, classes: dict[str, list], claimed: dict[str, int], jar, game: dict,
              placeable: dict[str, bool]) -> dict:
    """site/data.js. Blocks: [name, done, milestone, class]; commands: [name, done, level, other names];
    items: [name, state (0 not yet, 1 in part, 2 done), group, note, English name]. Recipes is done and has no list:
    a recipe of the jar that the server does not make stops the script."""
    report = d / "reports" / "commands.json"
    if not report.exists():
        die("reports/commands.json is missing - run: mcgen.py reports")
    vanilla = json.loads(report.read_text())["children"]
    ours = our_commands()
    unknown = sorted(n for n, alias in ours.items() for n in [n, *alias] if n not in vanilla)
    if unknown:
        die(f"commands of ours that vanilla does not have: {unknown}")
    other: dict[str, list[str]] = {}
    for name, node in vanilla.items():
        if "redirect" in node and len(node["redirect"]) == 1 and not node.get("children"):
            other.setdefault(node["redirect"][0], []).append(name)
    aliases = {a for names in other.values() for a in names}
    commands = []
    for name in sorted(vanilla):
        if name in aliases:
            continue
        level = vanilla[name].get("permissions", {}).get("permission", {}).get("level", "all")
        commands.append([name, int(name in ours), level, sorted(other.get(name, []))])
    names = sorted(classes)
    blocks = sorted([name, int(done), claimed[cls], names.index(cls)]
                    for cls, members in classes.items() for name, done, _ in members)
    unmade = site_areas.unmade_recipes(jar)
    if unmade:
        die("recipes of the jar whose kind the server does not make (Recipes is done in site_areas.DONE_AREAS): "
            + ", ".join(f"{kind} ({n})" for kind, n in sorted(unmade.items())))
    item_groups, item_notes, items = site_areas.items(v["id"], jar, game, placeable, d / "reports" / "item_components")
    return {"version": v["id"], "milestones": [title for title, _, _ in MILESTONES], "classes": names,
            "blocks": blocks, "commands": commands, "item_groups": item_groups, "item_notes": item_notes, "items": items}


def script(name: str, data: dict, source: str) -> str:
    return ("// SPDX-License-Identifier: GPL-3.0-or-later\n"
            f"// Generated by tools/mcgen/roadmap.py{source}. Do not edit.\n"
            f"const {name} = {json.dumps(data, separators=(',', ':'))};\n")


def counts(site: dict, areas: dict) -> dict[str, tuple[int, int, int]]:
    """(done, in part, of) of every list of the site and of every area page: what the roadmap says of each."""
    def tally(states: list[int]) -> tuple[int, int, int]:
        return states.count(2), states.count(1), len(states)
    out = {"blocks": tally([2 * r[1] for r in site["blocks"]]), "items": tally([r[1] for r in site["items"]]),
           "commands": tally([2 * r[1] for r in site["commands"]])}
    if set(out) != set(site_areas.LISTS):
        die(f"site_areas.LISTS is not the lists roadmap.py counts: {sorted(out)}")
    for area in areas["areas"]:
        out[area["id"]] = tally([row[1] for _, rows in area["groups"] for row in rows])
    return out


def splice(path: Path, text: str) -> str:
    """The file at path with what lies between its two markers (BEGIN, END: each on a line of its own) made text."""
    old = path.read_text(encoding="utf-8")
    if old.count(BEGIN) != 1 or old.count(END) != 1 or old.index(END) < old.index(BEGIN):
        die(f"{path.relative_to(ROOT)}: the lines that mark what roadmap.py writes are missing or out of order:\n"
            f"  {BEGIN}\n  {END}")
    start = old.index("\n", old.index(BEGIN)) + 1
    stop = old.rindex("\n", 0, old.index(END)) + 1
    return old[:start] + text + old[stop:]


def roadmap_table(road: dict) -> str:
    """README.md's Roadmap table: a column a list, each area in progress with how far it is. (Blank lines around it:
    a table that touches an HTML comment may take it for a row.)"""
    def far(done: int, part: int, of: int) -> str:
        return f"{done}/{of}" + (f", {part} in part" if part else "")
    cols = [["✅ Done", *road["done"]],
            ["🚧 In progress", *(f"{title} ({far(d, p, n)})" for title, _, d, p, n in road["progress"])],
            ["🔜 Next", *(title for title, _ in road["next"])],
            ["⬜ Later", *(title for title, _ in road["later"])]]
    width = [max(map(len, col)) for col in cols]
    rows = [[col[i] if i < len(col) else "" for col in cols] for i in range(max(map(len, cols)))]

    def line(cells: list[str]) -> str:
        return "| " + " | ".join(cell.ljust(w) for cell, w in zip(cells, width)) + " |\n"
    return "\n" + line(rows[0]) + line(["-" * w for w in width]) + "".join(map(line, rows[1:])) + "\n"


def roadmap_html(road: dict) -> str:
    """The lists of site/roadmap.html: the areas in progress, each a row with a bar of how far it is (what is done in
    part hatched after what is done), then what is done, next and later, then what was done lately."""
    def esc(text: str) -> str:  # what stands between tags: no quote there needs escaping (an href's value is a page())
        return html.escape(text, quote=False)

    out: list[str] = []

    def put(depth: int, text: str) -> None:
        out.append("    " * depth + text + "\n")

    def width(n: int, of: int) -> str:
        return f"{100 * n / of:.1f}".removesuffix(".0")

    put(2, '<div class="card c2 wide">')
    put(3, f'<h3>In progress <small>{len(road["progress"])}</small></h3>')
    put(3, '<p class="legend bars"><span class="on">done</span><span class="part">in part</span>'
           '<span class="off">not yet</span></p>')
    put(3, '<ul class="progress">')
    for title, href, done, part, of in road["progress"]:
        bar = f'<i style="width:{width(done, of)}%"></i>' + (f'<b style="width:{width(part, of)}%"></b>' if part else "")
        more = f'<span class="p">{part} in part</span>' if part else ""
        put(4, f'<li><a href="{esc(href)}">{esc(title)}</a><span class="bar">{bar}</span><span class="n">{done}/{of}</span>'
               f"{more}</li>")
    put(3, "</ul>")
    put(2, "</div>")
    put(2, '<div class="grid">')
    for cls, head, note, rows in (("c1", "Done", "Each was compared with a vanilla server before it was called done.",
                                   [(title, "") for title in road["done"]]),
                                  ("c3", "Next", "Decided, and up after what is being done.", road["next"]),
                                  ("c3", "Later", "", road["later"])):
        put(3, f'<div class="card {cls}">')
        put(4, f"<h3>{head} <small>{len(rows)}</small></h3>")
        if note:
            put(4, f"<p>{esc(note)}</p>")
        put(4, "<ul>")
        for title, why in rows:
            put(5, f"<li>{esc(title)}" + (f' <span class="why">{esc(why)}</span>' if why else "") + "</li>")
        put(4, "</ul>")
        put(3, "</div>")
    put(2, "</div>")
    put(2, "<h2>Recently done</h2>")
    put(2, '<ul class="recent">')
    for date, area, what, href in road["recent"][:6]:
        year, month, day = map(int, date.split("-"))
        label = f'<a href="{esc(href)}">{esc(area)}</a>' if href else esc(area)
        put(3, f'<li><time datetime="{date}">{day} {MONTHS[month - 1]} {year}</time><span>{label}</span>'
               f"<span>{esc(what)}</span></li>")
    put(2, "</ul>")
    return "".join(out)


def build() -> dict[Path, str]:
    version = mcgen.DEFAULT_VERSION
    v = version_info(version)
    d = vdir(version)
    ext = d / "extract" / "blockdata.json"
    if not ext.exists():
        die("extract/blockdata.json is missing - run: mcgen.py blockdata")
    data = json.loads(ext.read_text())
    game = gen_game.load_gamedata(d)
    items = {i["name"]: i for i in data["items"]}

    classes: dict[str, list] = {}
    placeable: dict[str, bool] = {}
    for b in sorted(data["blocks"], key=lambda b: b["id"]):
        gb = game["blocks"][b["name"]]
        item = items.get(b["item"]) if b["item"] != "minecraft:air" else None
        # Air is what is there when no block is: nothing to place, nothing to port. A ported class
        # without an item (a fluid's block) is done though nothing places it: a command sets it.
        ported = gen_game.ported_block(gb)
        done = (gen.placement_kind(b, item, ported) != 0 or gb["class"][0] == "AirBlock" or
                (ported is not None and gb["class"][0] in gen_game.ITEMLESS_PORTED))
        classes.setdefault(gb["class"][0], []).append((b["name"].split(":", 1)[1], done, gb))
        placeable[b["name"]] = done

    claimed: dict[str, int] = {}
    for cls in classes:
        for i, (_, _, rx) in enumerate(MILESTONES):
            if re.match(rx, cls):
                claimed[cls] = i
                break
    lost = sorted(set(classes) - set(claimed))
    if lost:
        die(f"block classes no milestone of tools/mcgen/roadmap.py claims: {lost}")

    total = sum(len(v) for v in classes.values())
    done_total = sum(1 for v in classes.values() for _, done, _ in v if done)
    out = [f"""# Blocks: what is simulated, and what is next

Minecraft {v['id']} has {total} blocks in {len(classes)} block classes. The server holds a block only if it
simulates everything vanilla would do with it - so the list of what can be **placed** is the list
of what is **done**: {done_total} blocks today. This file is that list, block class by block class,
in the order the missing systems are meant to be built.

**Generated** by `tools/mcgen/roadmap.py` from the jar's block classes (`mcgen.py gamedata`) and the
generator's own rule for "placeable" (`tools/mcgen/gen.py`: `placement_kind`). Do not tick boxes
by hand: port the class, enter it in `PORTED_BLOCKS` (`tools/mcgen/gen_game.py`) or teach
`placement_kind` its rule, run `mcgen.py generate`, then `roadmap.py`.

How to read an entry: `- [ ] **Class** (blocks) - the BlockBehaviour hooks its class chain
overrides`, then the blocks. The hooks are the work: each is a method to read in the jar
(`mcgen.py pseudo net.minecraft.world.level.block.<Class> --method <hook>`) and to port or to
prove irrelevant. A class marked *block entity* also needs its `BlockEntity` class ported.
A box is ticked when every block of the class can be placed; `(n of m)` says how far it is.

Some blocks that are ticked still do less than in vanilla, because a system around them is
missing; those gaps are listed under "Systems" below and in docs/architecture.md, never
silently: ice does not melt (it would leave water), concrete powder meets no water that
flows, the water in a waterlogged slab or fence stays where it is, a fence takes no lead, ores
give no experience, an amethyst block does not chime.

## Systems

What the block classes lean on. A milestone below is workable once the systems it names are.

"""]
    for mark, text in SYSTEMS:
        out.append(f"- [{mark}] {text}\n")

    # Hooks that say nothing about behaviour on a server: looks, sounds, shapes that are data.
    quiet = {"createBlockStateDefinition", "getShape", "getCollisionShape", "getVisualShape", "getOcclusionShape",
             "getBlockSupportShape", "getInteractionShape", "getRenderShape", "getShadeBrightness", "skipRendering",
             "propagatesSkylightDown", "animateTick", "getSeed", "mirror", "rotate", "isPathfindable", "codec",
             "getShapeForEachState(Function)", "getShapeForEachState(Function,Property;)", "getLightDampening",
             "useShapeForLightOcclusion", "getSoundType", "getMaxHorizontalOffset", "getMaxVerticalOffset", "hasDynamicShape",
             "isCollisionShapeFullBlock", "spawnDestroyParticles", "getName", "asItem", "properties", "getEntityInsideCollisionShape"}
    for i, (title, needs, _) in enumerate(MILESTONES):
        mine = sorted((c for c in classes if claimed[c] == i), key=lambda c: (-len(classes[c]), c))
        n = sum(len(classes[c]) for c in mine)
        done = sum(1 for c in mine for _, ok, _ in classes[c] if ok)
        out.append(f"\n## {i}. {title} ({done} of {n} blocks)\n\nNeeds: {needs}\n\n")
        for cls in mine:
            blocks = classes[cls]
            ok = sum(1 for _, okay, _ in blocks if okay)
            gb = blocks[0][2]
            hooks = sorted(h for b in blocks for h in b[2]["hooks"] if h not in quiet)
            hooks = sorted(set(hooks))
            part = "" if ok in (0, len(blocks)) else f", {ok} of {len(blocks)} done"
            entity = ", *block entity*" if gb.get("block_entity_type") else ""
            out.append(f"- [{'x' if ok == len(blocks) else ' '}] **{cls}** ({len(blocks)}{part}{entity})"
                       f"{' - ' + ', '.join(f'`{h}`' for h in hooks) if hooks else ''}  \n"
                       f"  {', '.join(name for name, _, _ in blocks)}\n")
    vanilla = gen.VanillaData(version)
    site = site_data(v, d, classes, claimed, vanilla, game, placeable)
    areas = site_areas.areas(v["id"], vanilla, game, data["blocks"], placeable)
    road = site_areas.roadmap(counts(site, areas))
    for title, _, done, part, of in road["progress"]:
        if done == of:
            print(f"roadmap: {title} is {done}/{of} - done? Then it moves to site_areas.DONE_AREAS")
    return {OUT: "".join(out), SITE: script("DATA", site, ""),
            SITE_AREAS: script("AREAS", areas, " from tools/mcgen/site_areas.py"),
            README: splice(README, roadmap_table(road)), ROADMAP_HTML: splice(ROADMAP_HTML, roadmap_html(road))}


def main() -> int:
    mcgen.utf8_mode()
    files = build()
    stale = [path for path, text in files.items() if not path.exists() or path.read_text(encoding="utf-8") != text]
    if "--check" in sys.argv:
        if stale:
            die(f"stale: {', '.join(str(p.relative_to(ROOT)) for p in stale)} - run: python3 tools/mcgen/roadmap.py")
        print("roadmap: up to date")
        return 0
    for path in stale:
        path.write_text(files[path], encoding="utf-8", newline="\n")  # (the files are in git: no \r\n on any system)
        print(f"roadmap: wrote {path.relative_to(ROOT)}")
    if not stale:
        print("roadmap: up to date")
    return 0


if __name__ == "__main__":
    sys.exit(main())
