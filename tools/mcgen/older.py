#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""How the numbers of an older version lie among those of the next: src/world/older_rows.hpp, which src/world/older.cpp reads a world
of that version by (docs/conventions/what-is-kept-on-disk.md, "Files of an older version").

    python3 tools/mcgen/older.py            # is what is written there what the reports of the versions say?
    python3 tools/mcgen/older.py --write    # write it

Needs the reports of every version of RELEASES in the cache (`mcgen.py --version <v> reports`); the build, the tests and a clone that
has one version need nothing of it: what is written holds itself to its word by a number of all the names (world::older, `names`).

What is written is no list of anything: for a registry whose numbers moved the runs of the next version's that make this one's, the few
entries that are there no more, and what a block's states became. A registry of the program's own that a file of ours has numbers of, and
that src/world/older.hpp has no Kind for, stops this when it moves.
"""
from __future__ import annotations

import json
import re
import sys
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import mcgen  # noqa: E402
from mcgen import ROOT, die, vdir, version_info  # noqa: E402

OUT = ROOT / "src" / "world" / "older_rows.hpp"
RELEASES = ["26.3", "26.4", "26.4.1"]  # every version that a world of ours may be of, in their order; the last is the newest

# The registries of the program's own that files have numbers of: older.hpp's Kind, in this order...
OWN = ["block", "item", "data_component_type", "entity_type", "block_entity_type", "mob_effect", "potion", "sound_event", "attribute",
       "point_of_interest_type", "fluid", "villager_type", "custom_stat"]
# ...and those that files have numbers of and that never moved: no Kind, and the readers take them as they stand.
STAYS = ["stat_type", "consume_effect_type", "map_decoration_type", "data_component_predicate_type"]
# The registries of which something may go: whoever reads a file goes on without it. Of an item, a block, an entity's type, a component
# nobody does yet - a stack of no item is not a file to be read -: teach the readers first.
MAY_GO = {"sound_event", "fluid", "mob_effect", "potion", "point_of_interest_type", "custom_stat"}
# What became of what is there no more ("" nothing: whoever reads it goes on without), read in the jar.
BECOMES = {
    "minecraft:flowing_water": "minecraft:water", "minecraft:flowing_lava": "minecraft:lava",  # FluidRenameFix
    "minecraft:intentionally_empty": "",  # a sound that is none is not there (Optional<Holder<SoundEvent>>)
}


def reports(version: str) -> tuple[dict, dict]:
    out = []
    for name in ("registries.json", "blocks.json"):
        path = vdir(version) / "reports" / name
        if not path.is_file():
            die(f"{path} is missing: `mcgen.py --version {version} reports` (which runs Mojang's code: ask first)")
        out.append(json.loads(path.read_text()))
    return out[0], out[1]


def of_data(version: str) -> dict[str, list[str]]:
    """The registries that are files of the jar's data pack, each entry by its number: they are sorted by their names (gen.py)."""
    out: dict[str, list[str]] = {}
    with zipfile.ZipFile(mcgen.jar_for(version, client=False)) as z:
        for n in z.namelist():
            if (m := re.fullmatch(r"data/minecraft/((?:worldgen/)?[a-z_]+)/(.+)\.json", n)) and not n.startswith("data/minecraft/tags/"):
                out.setdefault(m.group(1), []).append("minecraft:" + m.group(2))
    return {k: sorted(v) for k, v in out.items()}


def told() -> list[str]:
    """The registries of src/proto/registries.hpp whose names the program has (Registry::names), and the structures."""
    current = (ROOT / "src/proto/gen/current.hpp").read_text()
    inc = ROOT / "src" / re.search(r'PROTO_GEN_REGISTRIES_INC \\?\s*"([^"]+)"', current).group(1)
    header = inc.with_name("registries.hpp").read_text()
    keys = dict(re.findall(r'namespace (\w+) \{  // minecraft:(\S+)\n', header))
    rows = re.findall(r"\{(\w+)::kKey, (?:true|false), (nullptr|\w+::kNames)", inc.read_text())
    return sorted({keys[n] for n, names in rows if names != "nullptr"} | {"worldgen/structure"})


def fnv(data: bytes) -> int:
    h = 0xCBF29CE484222325
    for b in data:
        h = (h ^ b) * 0x100000001B3 & (1 << 64) - 1
    return h


class Version:
    def __init__(self, version: str, data_registries: list[str]):
        self.name = version
        self.number = json.loads((vdir(version) / "version.json").read_text())["world_version"]
        registries, self.blocks = reports(version)
        self.own = {}
        for key in OWN + STAYS:
            entries = registries["minecraft:" + key]["entries"]
            self.own[key] = sorted(entries, key=lambda n: entries[n]["protocol_id"])
        data = of_data(version)
        self.data = {k: data[k] for k in data_registries if k in data}
        self.lists = {k: self.own[k] for k in OWN} | self.data

    def states(self, block: str) -> int:
        return len(self.blocks[block]["states"])

    def names(self) -> int:
        """All the names and how many states each block has, in one number: the sum over the registries, so in whatever order."""
        total = 0
        for key, names in self.lists.items():
            data = key.encode() + b"\0"
            for n in names:
                data += n.removeprefix("minecraft:").encode() + b"\0"
                if key == "block":
                    data += self.states(n).to_bytes(2, "little")
            total += fnv(data)
        return total & (1 << 64) - 1


def moved(key: str, was: list[str], now: list[str]) -> tuple[list[tuple[int, int]], list[str]]:
    """`was` as runs of `now`, each (where it begins there, how many); (-1, how many) of what is not there, whose names are handed back."""
    place = {n: i for i, n in enumerate(now)}
    runs: list[list[int]] = []
    gone = []
    for n in was:
        at = place.get(n, -1)
        if at < 0:
            if n not in BECOMES:
                die(f"{key}: {n} is gone in the next version - what becomes of it? Read the data fixes, and enter it in BECOMES")
            if key in OWN and key not in MAY_GO:
                die(f"{key}: {n} is gone in the next version, and no reader of a file goes on without one of these (MAY_GO)")
            gone.append(n)
        if runs and (runs[-1][0] == at == -1 or (at >= 0 and runs[-1][0] >= 0 and sum(runs[-1]) == at)):
            runs[-1][1] += 1
        else:
            runs.append([at, 1])
    return [(a, b) for a, b in runs], gone


def shapes(was: Version, now: Version) -> list[tuple[str, int, int, int, str]]:
    """Blocks whose states are others: a property that came. (block, stride, values, which it has, its name)"""
    out = []
    for b in was.own["block"]:
        if b not in now.blocks:
            continue
        old, new = was.blocks[b].get("properties", {}), now.blocks[b].get("properties", {})
        if list(old.items()) == list(new.items()):
            continue
        came = [p for p in new if p not in old]
        if len(came) != 1 or {p: v for p, v in new.items() if p != came[0]} != old or [p for p in new if p != came[0]] != list(old):
            die(f"{b}: {old} became {new} - src/world/older.hpp knows only of a block that got one property more: teach it that")
        default = next(s for s in now.blocks[b]["states"] if s.get("default"))["properties"]
        stride = 1
        for p in list(new)[list(new).index(came[0]) + 1:]:
            stride *= len(new[p])
        out.append((b, stride, len(new[came[0]]), new[came[0]].index(default[came[0]]), came[0]))
    return out


def recipes(version: str) -> list[str]:
    """The jar's recipes as the server numbers them (gen_game.py): by their names."""
    with zipfile.ZipFile(mcgen.jar_for(version, client=False)) as z:
        return sorted("minecraft:" + m.group(1) for n in z.namelist() if (m := re.fullmatch(r"data/minecraft/recipe/(.+)\.json", n)))


def of_bits() -> str:
    """What a recipe book was that had a bit a recipe: of the first of the versions alone (src/server/records/recipe_book.cpp)."""
    was, now = recipes(RELEASES[0]), recipes(RELEASES[-1])
    runs, _ = moved("recipe", was, now)
    keys = 0
    for n in was:
        keys = (keys ^ fnv(n.encode())) * 0x100000001B3 & (1 << 64) - 1
    body = ", ".join(f"{{{'kGoneRun' if a < 0 else a}, {n}}}" for a, n in runs)
    return f"""
// The recipes of {RELEASES[0]} among those of now: a player's file of its first days had a bit for each. All their keys in one number.
inline constexpr Run kRecipes{ident(RELEASES[0])}[] = {{{body}}};  // {len(was)} of {len(now)}
inline constexpr u32 kRecipeCount{ident(RELEASES[0])} = {len(was)};
inline constexpr u64 kRecipeKeys{ident(RELEASES[0])} = 0x{keys:016x};"""


def ident(version: str) -> str:
    return version.replace(".", "_")


def text() -> str:
    data_registries = told()
    versions = [Version(v, data_registries) for v in RELEASES]
    out = ["""// SPDX-License-Identifier: GPL-3.0-or-later
// WRITTEN by tools/mcgen/older.py out of the reports of the versions: change that, not this. How the numbers of an older version lie
// among those of the version behind it (world/older.hpp).
#pragma once

#include "world/older.hpp"

namespace world::older::rows {
"""]
    steps = []
    for was, now in zip(versions, versions[1:]):
        for key in STAYS:
            if was.own[key] != now.own[key][:len(was.own[key])]:
                die(f"{key} moved in {now.name}: a file has numbers of it, and src/world/older.hpp has no Kind for it")
        v = ident(was.name)
        moves, gone_rows = [], []
        for key, names in was.lists.items():
            if key not in now.lists:
                die(f"the registry {key} is gone in {now.name}")
            if names == now.lists[key]:
                continue
            runs, gone = moved(key, names, now.lists[key])
            name = "k" + "".join(p.capitalize() for p in re.split(r"[_/]", key)) + v
            if sum(n for _, n in runs) == len(now.lists[key]) and not gone:
                note = "in another order"
            else:
                note = f"{len(names)} of {len(now.lists[key])}"
            body = ", ".join(f"{{{'kGoneRun' if a < 0 else a}, {n}}}" for a, n in runs)
            out.append(f"inline constexpr Run {name}[] = {{{body}}};  // {note}")
            moves.append(f'{{"{key}", {name}}}')
            gone_rows += [f'{{"{key}", "{g}", "{BECOMES[g]}"}}' for g in gone]
        came = [k for k in now.lists if k not in was.lists]
        changed = shapes(was, now)
        rows = lambda name, type_, items: (out.append(f"inline constexpr {type_} {name}{v}[] = {{{', '.join(items)}}};") or f"{name}{v}") if items else "{}"
        steps.append(f'    {{{was.number}, "{was.name}", 0x{was.names():016x}, ' + ", ".join([
            rows("kMoved", "Moved", moves), rows("kGone", "Gone", gone_rows),
            rows("kShapes", "Shape", [f'{{"{b}", {s}, {n}, {d}}} /* {p} */' for b, s, n, d, p in changed]),
            rows("kCame", "std::string_view", [f'"{k}"' for k in came])]) + "},")
    out.append("\n// The oldest first; what a step says is how its version's numbers lie among those of the one behind it.")
    out.append("inline constexpr Step kSteps[] = {\n" + "\n".join(steps) + "\n};")
    out.append(f"inline constexpr i32 kNewest = {versions[-1].number};  // {versions[-1].name}")
    out.append(of_bits())
    out.append("\n}  // namespace world::older::rows\n")
    return "\n".join(out)


def main() -> None:
    import shutil
    import subprocess
    made = text()
    if tool := shutil.which("clang-format"):
        made = subprocess.run([tool, f"--assume-filename={OUT}"], input=made, capture_output=True, text=True, check=True, cwd=ROOT).stdout
    if "--write" in sys.argv[1:]:
        OUT.write_text(made)
        print(f"older: {OUT.relative_to(ROOT)} is written")
    elif not OUT.is_file() or OUT.read_text() != made:
        die(f"{OUT.relative_to(ROOT)} is not what the reports of {', '.join(RELEASES)} say: `older.py --write`")
    else:
        print("older: what is written is what the reports say")


if __name__ == "__main__":
    main()
