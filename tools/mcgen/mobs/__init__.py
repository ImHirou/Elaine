# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: the mobs that are entered by family, a file each (docs/conventions/mob-ai.md, "A class's hooks").

What gen_mobs.py and gen_brains.py keep of the mobs that were ported first - PORTED_MOBS, GOALS, SELECTORS, BRAINS ... -
a family keeps in a module of this package, under these names; every one of them may be missing:

  CLASSES        gen_mobs.PORTED_MOBS: a mob class, with every method it declares and what it says of itself. "hooks": True -
                 its own code is behind `kHooks<Class>` (server/mobs/class_hooks.hpp)
  GOALS          gen_mobs.GOALS: a kind of goal. Its functions are `const GoalOps kGoalOps<id>` in the family's .cpp
  SELECTORS      gen_mobs.SELECTORS        NAVIGATIONS, INNER_NAVIGATIONS   gen_mobs's        WALK_VALUES  gen_mobs's
  HELD           {class of the jar: digest}: what else the family's C++ is a port of - a control, a navigation, an ItemUtils:
                 a class that reads otherwise stops `generate`
  MEMORIES, SENSORS, BEHAVIORS, BRAINS, PREDICATES, FINDERS, STOPS, FORGETS, LOOKS    gen_brains's. The functions of a sensor and
                 of a behaviour are `kSensorFn<id>` and `const BehaviorOps kBehaviorOps<id>`; what a word of the last five asks is
                 `kPreFn<word>`, `kFinderFn<word>`, `kStopFn<word>`, `kForgetFn<word>`, `kLookFn<word>` (server/mobs/behaviors.hpp)
  emit(j)        returns the family's own tables as C++ text: they stand in `namespace proto::gen::mobs::<module>` of mobs.hpp.
                 `j` (class Jar below) has what gen_mobs.emit is given

The order of FAMILIES is the order everything is entered in, behind the tables of gen_mobs.py and gen_brains.py: the ids of kinds
and the bits of classes follow from it, and nothing that is saved or sent does.
"""
from __future__ import annotations

import importlib
from dataclasses import dataclass
from typing import Any, Callable

import gen_tags
from mcgen import die

FAMILIES = [
    # what others are made of first
    "shared", "tamable", "fish", "squids", "dolphin", "axolotl", "tadpole", "turtle", "guardians", "drowned", "nautiluses",
    "cubes", "sulfur_cube", "phantom", "bat", "ghasts", "illagers", "vex", "raiders", "wither", "piglins", "warden", "breeze",
    "wolf", "cats", "parrot", "allay", "bee", "fox", "panda", "rabbit", "copper_golem", "merchant", "villager", "villager_brain", "trader",
    "camel_husk", "giant", "spears", "frostbite",
]


@dataclass
class Jar:
    """What a family's emit() may ask: the jar's data and the registries, as gen_mobs.emit has them."""
    version: str
    game: dict                      # gamedata: blocks, items, entities, enums, states ...
    data: Any                       # gen.VanillaData: the files of data/minecraft (zip, names, tags(), entries())
    static_regs: dict               # reports/registries.json
    block_tags: dict                # flattened to block ids      item_tags: ... to item ids       biome_tags: ... to the biome's id
    item_tags: dict
    fluid_tags: dict
    biome_tags: dict
    biome_names: list               # by worldgen/biome's id
    entity_ids: dict                # "wolf" -> its id            item_ids, sound_ids: "minecraft:bone" -> its id
    item_ids: dict
    sound_ids: dict
    components_of: Callable         # an item's default components, by its name
    tagged_types: Callable          # (tag of entity types, who asks) -> their names, flattened
    methods_of: Callable            # (class of the jar) -> {method: its lines as `pseudo` prints them}
    fields_of: Callable             # (class of the jar) -> its text with its fields' initialisers
    cfloat32: Callable              # a float as C++ has it

    def tag(self, kind: str, name: str) -> list[int]:
        """The ids of a tag, sorted: kind "block", "item", "fluid", "biome" or "entity_type"."""
        if kind == "entity_type":
            return sorted(self.entity_ids[n] for n in self.tagged_types(name, "a family's emit"))
        found = {"block": self.block_tags, "item": self.item_tags, "fluid": self.fluid_tags, "biome": self.biome_tags}[kind].get("minecraft:" + name)
        if not found:
            die(f"the {kind} tag #{name} is gone, or empty: read again what asked it")
        return sorted(found)

    def set(self, name: str, kind: str, tag: str, comment: str = "") -> str:
        """The set of a tag, under a name of the family's own (gen_tags.py); the C++ asks base::among(name, id)."""
        return gen_tags.tags.named(name, "worldgen/biome" if kind == "biome" else kind, tag, comment)

    @staticmethod
    def ids(name: str, ids, comment: str = "") -> str:
        """A list of ids as a constexpr array."""
        return (f"// {comment}\n" if comment else "") + f"inline constexpr unsigned short {name}[] = {{{', '.join(str(i) for i in ids)}}};\n"


def modules() -> list:
    """The families that are there, in their order. (One that nobody has written yet is no file.)"""
    out = []
    for name in FAMILIES:
        try:
            out.append((name, importlib.import_module(f"{__name__}.{name}")))
        except ModuleNotFoundError as e:
            if e.name != f"{__name__}.{name}":
                raise
    return out


def _put(into: dict, more: dict, what: str, same_twice: bool = False) -> None:
    for key, value in more.items():
        if key in into and not (isinstance(into[key], dict) and "left_out" in into[key]) and not (same_twice and into[key] == value):
            die(f"{what}[{key!r}] is entered twice")
        into[key] = value       # (one that was left out keeps its place - its id - and is here from now on)


def enter(gen_mobs, gen_brains) -> None:
    """Puts the families' tables behind those of gen_mobs and gen_brains."""
    for name, m in modules():
        where = f"tools/mcgen/mobs/{name}.py: "
        for table, of in (("SELECTORS", gen_mobs), ("NAVIGATIONS", gen_mobs), ("PREDICATES", gen_brains), ("FINDERS", gen_brains), ("STOPS", gen_brains),
                          ("FORGETS", gen_brains), ("LOOKS", gen_brains), ("MEMORIES", gen_brains)):
            _put(getattr(of, table), getattr(m, table, {}), where + table, same_twice=True)
        for table, of, theirs in (("CLASSES", gen_mobs, "PORTED_MOBS"), ("GOALS", gen_mobs, "GOALS"), ("SENSORS", gen_brains, "SENSORS"),
                                  ("BEHAVIORS", gen_brains, "BEHAVIORS"), ("BRAINS", gen_brains, "BRAINS")):
            _put(getattr(of, theirs), getattr(m, table, {}), where + table)
        _put(gen_mobs.PORTED_MIND, getattr(m, "HELD", {}), where + "HELD", same_twice=True)
        gen_mobs.INNER_NAVIGATIONS |= set(getattr(m, "INNER_NAVIGATIONS", ()))
        gen_mobs.WALK_VALUES += [v for v in getattr(m, "WALK_VALUES", []) if v not in gen_mobs.WALK_VALUES]


def emit(jar: Jar) -> str:
    """The families' own tables."""
    out = []
    for name, m in modules():
        if hasattr(m, "emit"):
            out.append(f"\nnamespace {name} {{  // tools/mcgen/mobs/{name}.py\n\n{m.emit(jar)}\n}}  // namespace {name}\n")
    return "".join(out)
