# SPDX-License-Identifier: GPL-3.0-or-later
"""Tables that a data pack may change, as the generated headers have them (docs/conventions/data-packs.md, "Four ways to keep a table").

Every generator writes its tables as constants of the program: `inline constexpr T kX[N] = {...};`. A last pass over the text of each header
makes of those that are listed here what can be changed:

  BASES   tables by the number of an entry of a registry that packs add to. The array goes into a namespace `jar` where it stood, and
          `kX` is a base::Rows<T>: where the rows are and how many - the jar's, until somebody has made more of them (base::LiveRows).
          What a constant expression is made of asks `jar::kX`.
  LONGER  the same of a table that goes by no such number, but that rows of those point into: a list of sets, and what is in them. Packs
          append to it.
  IN_PLACE  tables by what no pack adds to - a block state, a block, an item, an entity type -, some of whose values say what a tag holds:
          `extern constinit T kX[N];`, the same array at one address, read by the same instructions. Nothing of it is a constant expression.

What the headers declare so is defined once, in live_tables.inc, for proto/live.cpp."""
import re

# By the table's name behind proto::gen: the registry by whose numbers its rows go, how many rows an entry has, and how many stand ahead of
# the first entry's. **Every table by such a number is entered here**, or it is read beyond its end as soon as a pack adds an entry; and the
# start looks that each has the rows it needs (proto/live.hpp: ByEntry).
#
# Not here, on purpose: the rows of what an enchantment does (combat.hpp: kDamage, kProtection...). They are walked, not indexed, at every
# hit, and say constants of the jar's: what a pack's enchantment does stands beside them. Nor what merchants sell and what trial
# spawners are (trades.hpp, trials.hpp): with a pack that says something of either all there is of it is read into another thing (server/items/trade_stock.hpp,
# TrialConfigs), and the rows are asked by numbers of the jar's alone. Nor what an animal is by its biome (mobs::kClimate, kFrogVariantOf,
# wolf::kVariantOf: the tags that they are made of name no biome of a pack's but in a pack, and then VariantChoice says it) and what a
# villager is (mobs::kVillagerOf: VillagerType.BY_BIOME is a list in the code): who asks them of a biome beyond their end says the default.
BASES: dict[str, tuple[str, int, int]] = {
    "block_sound::kSets": ("block_sound_set", 1, 0),
    "dispense::kLists": ("dispense_behavior", 1, 0),
    "chat_type::kChat": ("chat_type", 1, 0),
    "combat::kDoes": ("enchantment", 1, 0),
    "combat::kSlots": ("enchantment", 1, 0),
    "damage::kTypes": ("damage_type", 1, 0),
    "environment::kSays": ("worldgen/biome", 1, 0),
    "dimension::kTypes": ("dimension_type", 1, 0),
    "food::kInstruments": ("instrument", 1, 0),
    "food::kJukeboxSongs": ("jukebox_song", 1, 0),
    "loot::kEnchantments": ("enchantment", 1, 0),
    "mobs::cats::kSounds": ("cat_sound_variant", 1, 0),
    "mobs::kChickenSounds": ("chicken_sound_variant", 2, 0),
    "mobs::kCowSounds": ("cow_sound_variant", 1, 0),
    "mobs::kPigSounds": ("pig_sound_variant", 2, 0),
    "mobs::kWolfSounds": ("wolf_sound_variant", 2, 0),
    "mobs::ghasts::kClouds": ("dimension_type", 1, 0),
    "mobs::sulfur_cube::kArchetypes": ("sulfur_cube_archetype", 1, 1),
    "mobs::wolf::kVoices": ("wolf_sound_variant", 2, 0),
    "painting::kVariants": ("painting_variant", 1, 0),
    "raids::kCanStart": ("dimension_type", 1, 0),
    "recipe::kEnchantmentMinCost": ("enchantment", 1, 0),
    "spawning::kCostsOf": ("worldgen/biome", 1, 0),
    "spawning::kCreatureChance": ("worldgen/biome", 1, 0),
    "spawning::kMonsterLight": ("dimension_type", 1, 0),
    "spawning::kOverrideOf": ("worldgen/structure", 1, 0),
    "spawning::kSpawns": ("worldgen/biome", 1, 0),
    "timeline::kDefaultClock": ("dimension_type", 1, 0),
    "timeline::kTimelines": ("timeline", 1, 0),
    "worldgen::feature::kBiomeSteps": ("worldgen/biome", 1, 0),
    "worldgen::feature::kPlacedOf": ("worldgen/placed_feature", 1, 0),
    "worldgen::kBiomeCarvers": ("worldgen/biome", 1, 0),
    "worldgen::kBiomeTemperature": ("worldgen/biome", 1, 0),
    "worldgen::kCarvers": ("worldgen/carver", 1, 0),
    "worldgen::kNoises": ("worldgen/noise", 1, 0),
    "worldgen::structure::kSets": ("worldgen/structure_set", 1, 0),
    "worldgen::structure::kSpawnBoxes": ("worldgen/structure", 1, 0),
    "worldgen::structure::kStructures": ("worldgen/structure", 1, 0),
}

# What a world is made of (docs/conventions/world-generation.md, "What can grow"): all its rows but those by a block or a block state, and
# those that only the code names - the templates of a mansion, what a stone brick becomes with age, the growers of saplings.
WORLDGEN = {
    "worldgen": """kNoiseLayers kBlendedLayers kNodes kSelect kSelectThresholds kSplineCoordinates kSplines kSplinePoints kMaterialRules kRuleChildren
        kMaterialConditions kConditionBiomes kOreVeins kRandomNames kRandomNameText kBiomeCarverRows kPresetBiomes kSpawnPoints kSpawnParameters kPresets kBiomeSquares kClimate
        kCornerNodes""",
    "worldgen::feature": """kInts kIntEntries kHeights kHeightEntries kPredicates kPredicateLists kPredicateBiomes kSpikes kTemplateRotations kDoubles kFixedPositions kModifiers kFeatures kChances
        kPlacedLists kWeighted kRules kRuleLists kOreTargets kOres kProviders kProviderEntries kProviderStates kRotations kIntStates kProviderLayers
        kNoiseProviders kSurvive kSurvivePairs kColumnLayers kColumns kBamboos kMushrooms kFungi kSimpleBlocks kProviderRules kDisks kMagmas kSprings
        kLakes kDeltas kNeighborSpreads kPillars kPatchySquares kColumnClusters kTrunks kFoliages kTreeSizes kRoots kTreeDecorators kTrees kFallenTrees
        kFloats kPatches kRootSystems kSpeleothems kSpeleothemClusters kLargeSpeleothems kCrevasses kGeodes kMultifaces kSculkPatches kProcessors kPositionTests
        kProcessorRules kLootTables kTemplateEntries kTemplateFeatures kFossilTemplates kFossils kPlaced kMealFeatures kPlacedMeal kPlacedSame kPlacedNames kNamedFeatures
        kStepLists kStepRows""",
    "worldgen::jigsaw": "kElements kChildren kCornerChecks kPools kPoolElements kPoolOfName kStructures kAliases kAliasGroups kAliasEntries kTagBytes",
    "worldgen::structure": """kStepFirst kStepStructures kSetOrder kEntries kTags kTagStructures kOceanRuins kFossilHeights kPortalSetups kPortals
        kSetIce kSetFeaturesCannotReplace kMineshaftBlocking kMoreFrequentDrowned kCoralNautilus kMonumentSurrounding""",
    "worldgen::tpl": "kTemplates kPalettes kTags kJigsaws kEntities kNames kBlockBytes kBytes",
}
LONGER = {"dispense::kBehaviors", "timeline::kMarkers", "loot::kItemSets", "loot::kSetItems", "mobs::sulfur_cube::kGiven", "mobs::sulfur_cube::kPlaces", "mobs::sulfur_cube::kSwallowed", "mobs::sulfur_cube::kTouches",
          "spawning::kCosts", "spawning::kEntries", "spawning::kOverrides"}
LONGER |= {f"{space}::{name}" for space, names in WORLDGEN.items() for name in names.split()}

# A name for what lies within a table of the program's own - `inline constexpr const T* kX = kXFile + 1;` -, and how many rows that are: it is
# reached by a base as well, and packs append to it.
WITHIN = {"worldgen::feature::kStateSets": "kStateSetCount * kStateSetBytes"}

# By the table's name behind proto::gen: those of which some value is a tag's to say (the generators' tagged()). (A list of what a tag holds -
# `kHoglinRepellents`, asked with base::among - is none of these: it would have to become longer. Who has the packs' tags count for it makes
# it a set.)
IN_PLACE = {
    "fluid::kFlags",
    "state::kFlags", "state::kHooks", "state::kRandom", "state::kRedstone", "state::kConnect", "state::kWallAbove", "state::kSupportBytes",
    "state::kGrow", "state::kHolds", "state::kTree", "state::kStand", "state::kFluidFacts",
    "fire::kOdds", "mining::kBlockSets",
    "physics::kTagged", "physics::kSuffocating",
    "spawning::kState", "spawning::kEmptyIfDry",
    "path::kState", "path::kWalk",
    "combat::kTypeSets", "combat::kBurstImmune", "combat::kStruckBlocks", "combat::kQuickGround", "damage::kEntity", "effect::kImmune", "effect::kPotions", "riding::kRows", "game_event::kRows",
    "tag::block::kSets", "tag::item::kSets", "tag::entity_type::kSets", "tag::fluid::kSets", "tag::point_of_interest_type::kSets",
    "worldgen::kHeightmaps", "worldgen::kStateFacts", "worldgen::feature::kStateSetsFile",
}

ARRAY = re.compile(r"(?:alignas\(\d+\) )?inline constexpr ([\w:]+(?: [\w:]+)*) (k\w+)((?:\[[^\]]*\])+) = \{")
POINTER = re.compile(r"inline constexpr const ([\w:]+(?: [\w:]+)*)\* (k\w+) = (.+);")
NAMESPACE = re.compile(r"namespace ([\w:]+) \{")


def code(line: str) -> str:
    """A line without the comment behind it. (No generated string has two blanks and slashes in it.)"""
    return line.split("  //")[0].rstrip()


def elements(body: list[str], blob_len) -> int:
    """How many elements an array has whose length its initializer says: of a file the bytes, else what stands between its commas."""
    text = "\n".join(code(line) for line in body)
    if m := re.search(r'#embed "([^"]+)"', text):
        return blob_len(m.group(1))
    n, depth, some = 0, 0, False
    for c in text[text.index("{") + 1:text.rindex("}")]:
        depth += (c == "{") - (c == "}")
        if c == "," and depth == 0:
            n, some = n + 1, False
        elif not c.isspace():
            some = True
    return n + some


class Live:
    """The pass over all headers of a generation, and what it leaves for proto/live.cpp. `blob_len`: the length of a file that a header
    embeds."""

    def __init__(self, blob_len):
        self.found: dict[str, tuple[str, str]] = {}  # the table -> its header, and its definition
        self.blob_len = blob_len

    def header(self, name: str, text: str) -> str:
        out: list[str] = []
        open_: list[str | None] = []  # what is open around the line, of what begins at its left edge: a namespace by its name, anything else as None
        lines, i, bases = text.split("\n"), 0, False
        while i < len(lines):
            line = lines[i]
            i += 1
            space = "::".join(n for n in open_ if n)
            m = ARRAY.match(line)
            table = f"{space}::{m.group(2)}".removeprefix("proto::gen::") if m else ""
            if table in BASES or table in LONGER or table in IN_PLACE:
                body = [line]
                while not code(body[-1]).endswith("};"):
                    body.append(lines[i])
                    i += 1
            if table in IN_PLACE:
                shape = m.group(3) if not m.group(3).startswith("[]") else f"[{elements(body, self.blob_len)}]{m.group(3)[2:]}"
                out.append(f"extern constinit {m.group(1)} {m.group(2)}{shape};  // (a data pack may change it)")
                body[0] = body[0].replace(f"inline constexpr {m.group(1)} {m.group(2)}{m.group(3)}", f"LIVE_TABLE constinit {m.group(1)} {m.group(2)}{shape}", 1)
                self.found[table] = (name, "\n".join([f"namespace {space} {{", *body, "}\n"]))
                continue
            if table in BASES or table in LONGER:
                registry, each, ahead = BASES.get(table, ("", 1, 0))
                rows = f"base::Rows<{m.group(1)}{re.sub(r'^.[^]]*.', '', m.group(3))}>"  # (`short kX[43][2]`: rows of short[2])
                many = {1: "a row", 2: "two rows"}[each] + " an entry" + (f", behind {ahead} of none" if ahead else "")
                by = f"by minecraft:{registry}: {many}" if registry else "a data pack may append to it"
                out += ["namespace jar {", *body, "}  // namespace jar", f"extern constinit {rows} {m.group(2)};  // {by}"]
                self.found[table] = (name, f"namespace {space} {{\nLIVE_TABLE constinit {rows} {m.group(2)}{{jar::{m.group(2)}}};\n}}\n")
                bases = True
                continue
            if (m := POINTER.match(line)) and (table := f"{space}::{m.group(2)}".removeprefix("proto::gen::")) in WITHIN:
                rows = f"base::Rows<{m.group(1)}>"
                out.append(f"extern constinit {rows} {m.group(2)};  // a data pack may append to it")
                self.found[table] = (name, f"namespace {space} {{\nLIVE_TABLE constinit {rows} {m.group(2)}{{{m.group(3)}, {WITHIN[table]}}};\n}}\n")
                bases = True
                continue
            if m := NAMESPACE.match(line):
                if not code(line).endswith("}"):
                    open_.append(m.group(1))
            elif line.startswith("}"):
                open_.pop()
            elif line[:1].strip() and code(line).endswith("{") and not line.startswith(("//", "#")):
                open_.append(None)
            out.append(line)
        text = "\n".join(out)
        return text.replace("#pragma once\n", '#pragma once\n\n#include "base/rows.hpp"\n', 1) if bases else text

    def definitions(self, head: str, ns_ident, more: list[tuple[str, str]] = ()) -> dict[str, str]:
        """live_tables.inc, and live_by_entry.inc: how many rows each has to have. `more`: definitions of who makes his own (gen_tags.py)."""
        if missing := sorted((set(BASES) | LONGER | set(WITHIN) | IN_PLACE) - set(self.found)):
            raise SystemExit(f"mcgen: gen_live names tables that no header has: {', '.join(missing)}")
        head = head.replace("#pragma once\n", "")
        tables = [head, "// What the headers declare and a data pack may change (tools/mcgen/gen_live.py): for proto/live.cpp.\n"]
        tables += [f'#include "{header}"\n' for header in sorted({header for header, _ in self.found.values()})]
        tables += ["\n", *(self.found[t][1] for t in sorted(self.found)), *(text for _, text in more)]
        rows = [head, "// The tables by an entry's number (proto/live.hpp, ByEntry): the name, how many rows it has, the registry, how many rows an\n"
                      "// entry has, and how many stand ahead of the first.\n"]
        rows += [f'    {{"{t}", &{t}.count, reg::{ns_ident(BASES[t][0])}::kRegistry, {BASES[t][1]}, {BASES[t][2]}}},\n' for t in sorted(BASES)]
        return {"live_tables.inc": "".join(tables), "live_by_entry.inc": "".join(rows)}
