# SPDX-License-Identifier: GPL-3.0-or-later
"""Tables that a data pack may change, as the generated headers have them (docs/conventions/data-packs.md, "Four ways to keep a table").

Every generator writes its tables as constants of the program: `inline constexpr T kX[N] = {...};`. A last pass over the text of each header
makes of those that are listed here what can be changed:

  BASES   tables by the number of an entry of a registry that packs add to. The array goes into a namespace `jar` where it stood, and
          `kX` is a base::Rows<T>: where the rows are and how many - the jar's, until somebody has made more of them (base::LiveRows).
          What a constant expression is made of asks `jar::kX`.
  LONGER  the same of a table that goes by no such number, but that rows of those point into: a list of sets, and what is in them. Packs
          append to it.

What the headers declare so is defined once, in live_tables.inc, for proto/live.cpp."""
import re

# By the table's name behind proto::gen: the registry by whose numbers its rows go, how many rows an entry has, and how many stand ahead of
# the first entry's. **Every table by such a number is entered here**, or it is read beyond its end as soon as a pack adds an entry; and the
# start looks that each has the rows it needs (proto/live.hpp: ByEntry).
#
# Not here, on purpose: the rows of what an enchantment does (combat.hpp: kDamage, kProtection...). They are walked, not indexed, at every
# hit, and say constants of the jar's: what a pack's enchantment does stands beside them. And tables by a biome or a structure, which are
# entered when a pack's are read.
BASES: dict[str, tuple[str, int, int]] = {
    "chat_type::kChat": ("chat_type", 1, 0),
    "combat::kSlots": ("enchantment", 1, 0),
    "damage::kTypes": ("damage_type", 1, 0),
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
    "spawning::kMonsterLight": ("dimension_type", 1, 0),
    "timeline::kDefaultClock": ("dimension_type", 1, 0),
    "timeline::kTimelines": ("timeline", 1, 0),
    "trades::kSets": ("trade_set", 1, 0),
    "trades::kTrades": ("villager_trade", 1, 0),
    "trials::kConfigs": ("trial_spawner", 1, 0),
}

LONGER = {"loot::kItemSets", "loot::kSetItems", "mobs::sulfur_cube::kGiven", "mobs::sulfur_cube::kSwallowed", "mobs::sulfur_cube::kTouches"}

ARRAY = re.compile(r"inline constexpr ([\w:]+(?: [\w:]+)*) (k\w+)((?:\[[^\]]*\])+) = \{")
NAMESPACE = re.compile(r"namespace ([\w:]+) \{")


def code(line: str) -> str:
    """A line without the comment behind it. (No generated string has two blanks and slashes in it.)"""
    return line.split("  //")[0].rstrip()


class Live:
    """The pass over all headers of a generation, and what it leaves for proto/live.cpp."""

    def __init__(self):
        self.found: dict[str, tuple[str, str]] = {}  # the table -> its header, and its definition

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
            if table in BASES or table in LONGER:
                body = [line]
                while not code(body[-1]).endswith("};"):
                    body.append(lines[i])
                    i += 1
                registry, each, ahead = BASES.get(table, ("", 1, 0))
                rows = f"base::Rows<{m.group(1)}{re.sub(r'^.[^]]*.', '', m.group(3))}>"  # (`short kX[43][2]`: rows of short[2])
                many = {1: "a row", 2: "two rows"}[each] + " an entry" + (f", behind {ahead} of none" if ahead else "")
                by = f"by minecraft:{registry}: {many}" if registry else "a data pack may append to it"
                out += ["namespace jar {", *body, "}  // namespace jar", f"extern constinit {rows} {m.group(2)};  // {by}"]
                self.found[table] = (name, f"namespace {space} {{\nLIVE_TABLE constinit {rows} {m.group(2)}{{jar::{m.group(2)}}};\n}}\n")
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

    def definitions(self, head: str, ns_ident) -> dict[str, str]:
        """live_tables.inc, and live_by_entry.inc: how many rows each has to have."""
        if missing := sorted((set(BASES) | LONGER) - set(self.found)):
            raise SystemExit(f"mcgen: gen_live names tables that no header has: {', '.join(missing)}")
        head = head.replace("#pragma once\n", "")
        tables = [head, "// What the headers declare and a data pack may change (tools/mcgen/gen_live.py): for proto/live.cpp.\n"]
        tables += [f'#include "{header}"\n' for header in sorted({header for header, _ in self.found.values()})]
        tables += ["\n", *(self.found[t][1] for t in sorted(self.found))]
        rows = [head, "// The tables by an entry's number (proto/live.hpp, ByEntry): the name, how many rows it has, the registry, how many rows an\n"
                      "// entry has, and how many stand ahead of the first.\n"]
        rows += [f'    {{"{t}", &{t}.count, reg::{ns_ident(BASES[t][0])}::kRegistry, {BASES[t][1]}, {BASES[t][2]}}},\n' for t in sorted(BASES)]
        return {"live_tables.inc": "".join(tables), "live_by_entry.inc": "".join(rows)}
