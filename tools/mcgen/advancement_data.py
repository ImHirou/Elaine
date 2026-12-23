# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: the advancements of the vanilla data pack, numbered - what every table about them goes by (docs/conventions/records.md).

  an advancement   its number is its place in load(): those that are shown (`display`) first, then the rest, each half by id.
                   The rest are the recipes'. A client draws nothing of those, but it is sent them all the same, once they are done
                   (AdvancementVisibilityEvaluator: whatever is done is visible, with a display or without) - and their root
                   with the first of them, whose one criterion nobody can meet.
  a criterion      its number is its place among the criteria of all advancements, taken in the order of their numbers and, of
                   one, in the order its file has them: so an advancement's criteria are a range, and the shown ones' come first.
  a recipe         its number is its place among the ids of all recipes, sorted (recipe_numbers): of every type, special or not.
"""
from __future__ import annotations

import json
import zipfile
from dataclasses import dataclass, field

from mcgen import die, jar_for

PREFIX = "data/minecraft/advancement/"
RECIPES = "data/minecraft/recipe/"
KEYS = {"parent", "criteria", "display", "requirements", "rewards", "sends_telemetry_event"}


@dataclass
class Criterion:
    number: int
    advancement: int
    name: str               # its key in `criteria`
    trigger: str            # "minecraft:inventory_changed"
    conditions: dict


@dataclass
class Advancement:
    number: int
    id: str                 # "minecraft:story/mine_stone"
    json: dict
    parent: int             # a number; -1: it is a root
    display: dict | None
    rewards: dict
    first: int              # its criteria are first .. first + len(criteria)
    criteria: list[Criterion] = field(default_factory=list)
    requirements: list[list[int]] = field(default_factory=list)     # criteria by their numbers: one of each list


@dataclass
class Advancements:
    all: list[Advancement]
    criteria: list[Criterion]
    shown: int              # the advancements below this number have a display...
    shown_criteria: int     # ...and the criteria below this one are theirs


_loaded: dict[str, Advancements] = {}


def load(version: str) -> Advancements:
    if version in _loaded:
        return _loaded[version]
    files = {}
    with zipfile.ZipFile(jar_for(version, client=False)) as z:
        for n in z.namelist():
            if n.startswith(PREFIX) and n.endswith(".json"):
                files["minecraft:" + n[len(PREFIX):-5]] = json.loads(z.read(n))
    if not files:
        die(f"{version}: no advancements in the jar")
    order = sorted(files, key=lambda i: ("display" not in files[i], i))
    number = {i: n for n, i in enumerate(order)}
    out: list[Advancement] = []
    criteria: list[Criterion] = []
    for n, i in enumerate(order):
        d = files[i]
        if d.keys() - KEYS:
            die(f"advancement {i}: {sorted(d.keys() - KEYS)} is not read (advancement_data.py)")
        if "parent" in d and d["parent"] not in number:
            die(f"advancement {i}: no advancement {d['parent']}")
        a = Advancement(n, i, d, number[d["parent"]] if "parent" in d else -1, d.get("display"), d.get("rewards", {}), len(criteria))
        own = {}
        for name, c in d["criteria"].items():
            if c.keys() - {"trigger", "conditions"}:
                die(f"advancement {i}, {name}: {sorted(c)}")
            own[name] = len(criteria)
            a.criteria.append(Criterion(len(criteria), n, name, c["trigger"], c.get("conditions", {})))
            criteria.append(a.criteria[-1])
        # AdvancementRequirements.allOf where the file says none
        a.requirements = [[own[k] for k in any_of] for any_of in d.get("requirements", [[k] for k in own])]
        out.append(a)
    shown = sum(a.display is not None for a in out)
    got = _loaded[version] = Advancements(out, criteria, shown, out[shown].first if shown < len(out) else len(criteria))
    return got


def recipe_ids(version: str) -> list[str]:
    """The ids of all recipes; a recipe's number is its place here."""
    with zipfile.ZipFile(jar_for(version, client=False)) as z:
        return sorted("minecraft:" + n[len(RECIPES):-5] for n in z.namelist() if n.startswith(RECIPES) and n.endswith(".json"))


def recipe_numbers(version: str) -> dict[str, int]:
    return {i: n for n, i in enumerate(recipe_ids(version))}
