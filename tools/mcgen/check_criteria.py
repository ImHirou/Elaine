# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: criteria.hpp held to the advancements of the jar, by a second reader.

gen_criteria.py makes the table, and the unit tests ask server/records/conditions.hpp about rows of it: what the generator read wrongly
they would find right. So `generate` has the finished text read back here (Table), row by row, into words that say what is asked - an item
of these, a block in one of these states - and the pack's JSON read into the same words once more (Pack), and stops where they differ.
**Nothing of gen_criteria.py, nor of what it is handed, is used here**: tags, states, ids and tags of NBT are worked out again, from the jar
and its own reports. A predicate that is new is entered in both.

By itself: `python3 tools/mcgen/check_criteria.py`, for what is generated.
"""
from __future__ import annotations

import json
import re
import struct
import zipfile
from collections import Counter

from mcgen import DEFAULT_VERSION, die, jar_for, vdir

INF = float("inf")
SLOTS = ["mainhand", "offhand", "feet", "legs", "chest", "head", "body", "saddle"]         # EquipmentSlot
DIMENSIONS = {"minecraft:overworld": 0, "minecraft:the_nether": 1, "minecraft:the_end": 2}
OF_ENTITY = {"entity": "Entity", "projectile": "Entity", "bystander": "Entity", "child": "Child", "parent": "Parent", "partner": "Partner",
             "source": "Source", "lightning": "Lightning", "cause": "Cause"}


def plain(name: str) -> str:
    return name.removeprefix("minecraft:")


def both(terms: list) -> tuple:
    """Several that all have to hold; one is itself."""
    return terms[0] if len(terms) == 1 else ("All", frozenset(terms))


class Table:
    """What criteria.hpp says, in words."""

    def __init__(self, text: str):
        def body(name: str) -> tuple[int, str]:
            found = re.search(rf"inline constexpr [\w: ]+ {name}\[(\d+)\] = \{{\n(.*?)\n\}};", text, re.S)
            if not found:
                die(f"check_criteria: no {name} in criteria.hpp")
            return int(found[1]), found[2]

        def rows(name: str) -> list[list[str]]:
            n, inside = body(name)
            out = [[x.strip() for x in row.split(",")] for row in re.findall(r"\{([^{}]*)\}", inside)]
            if len(out) != n:
                die(f"check_criteria: {name} has {len(out)} rows of {n}")
            return out

        def numbers(name: str) -> list[int]:
            n, inside = body(name)
            out = [int(x) for x in inside.replace("\n", " ").split(",") if x.strip()]
            if len(out) != n:
                die(f"check_criteria: {name} has {len(out)} numbers of {n}")
            return out

        def real(x: str) -> float:
            return float(x.replace("__builtin_inf()", "inf"))
        self.conds = [(kind.split("::k")[1], int(n), int(a), int(b)) for kind, n, a, b in rows("kConds")]
        self.refs = numbers("kRefs")
        self.sets = [(int(first), int(n)) for first, n in rows("kSets")]
        self.spans = [(int(lo), int(hi)) for lo, hi in rows("kSpans")]
        self.ranges = [(real(lo), real(hi)) for lo, hi in rows("kRanges")]
        self.components = [tuple(map(int, row)) for row in rows("kComponents")]
        self.bytes = bytes(numbers("kTagBytes"))
        self.tables = re.findall(r'"([^"]+)"', body("kTables")[1])
        self.terms = [(of.split("::k")[1], int(cond)) for of, cond in rows("kTerms")]
        self.criteria = [tuple(map(int, row)) for row in rows("kCriteria")]
        self.by_trigger = self.lists(numbers("kTriggerFirst"), numbers("kOfTrigger"))
        self.by_item = self.lists(numbers("kItemFirst"), numbers("kOfItem"))
        self.by_biome = self.lists(numbers("kBiomeFirst"), numbers("kOfBiome"))
        self.by_recipe = {c: {recipe} for recipe, c in enumerate(numbers("kOfRecipe")) if c != 0xFFFF}

    @staticmethod
    def lists(first: list[int], of: list[int]) -> dict[int, set[int]]:
        """Which lists each criterion is in."""
        out: dict[int, set[int]] = {}
        for key in range(len(first) - 1):
            for c in of[first[key]:first[key + 1]]:
                if key in out.setdefault(c, set()):
                    die(f"check_criteria: criterion {c} is twice in list {key}")
                out[c].add(key)
        return out

    def of_set(self, i: int) -> frozenset:
        first, n = self.sets[i]
        out, last = [], -1
        for lo, hi in self.spans[first:first + n]:
            if not last < lo <= hi:
                die(f"check_criteria: the spans of set {i} are not in order")
            out += range(lo, hi + 1)
            last = hi
        return frozenset(out)

    def condition(self, i: int) -> tuple:
        kind, n, a, b = self.conds[i]
        if kind in ("All", "Any"):
            return kind, frozenset(self.condition(x) for x in self.refs[a:a + n])
        if kind in ("Not", "Tool", "Direct", "Vehicle", "Passenger"):
            return kind, self.condition(a)
        if kind in ("Item", "Type", "State", "Biome", "BiomeAt", "Structure", "StandsOn", "LooksAt"):
            return kind, self.of_set(a)
        if kind in ("Number", "Dealt", "Height", "Fires"):
            return kind, self.ranges[a]
        if kind in ("Recipe", "Has"):
            return kind, a
        if kind in ("Dimension", "Blocked", "SmokeAt", "Baby"):
            return kind, n
        if kind == "DamageTag":
            return kind, a, n
        if kind == "Variant":
            return kind, a, b
        if kind == "Far":
            return kind, n, self.ranges[a]
        if kind == "Wears":
            return kind, n, self.condition(a)
        if kind == "Enchanted":
            return kind, a, self.ranges[b]
        if kind == "Table":
            return kind, self.tables[a]
        if kind == "Effects":
            effects = self.of_set(a)
            return kind, effects if n == len(effects) else n
        if kind == "Is":
            component, at, length = self.components[a]
            return kind, component, self.bytes[at:at + length]
        if kind == "BlockAt":
            return kind, tuple((b >> 4 * axis & 15) - 8 for axis in range(3)), self.of_set(a)
        die(f"check_criteria: a condition of kind {kind} is not read here")

    def criterion(self, c: int) -> tuple[int, Counter]:
        first, _, n, trigger = self.criteria[c]
        return trigger, Counter((of, self.condition(cond)) for of, cond in self.terms[first:first + n])


class Pack:
    """What the jar's advancements say, in the same words."""

    def __init__(self, version: str, damage: str):
        self.jar = zipfile.ZipFile(jar_for(version, client=False))
        self.names = set(self.jar.namelist())
        reports = vdir(version) / "reports"
        self.ids = {plain(name): {entry: e["protocol_id"] for entry, e in registry["entries"].items()}
                    for name, registry in json.loads((reports / "registries.json").read_text()).items()}
        # (What a server sends its clients of its data pack is numbered in the order of the names.)
        for name in ("worldgen/biome", "enchantment", "cat_variant", "wolf_variant", "frog_variant", "recipe"):
            self.ids[name] = {entry: n for n, entry in enumerate(self.files(name))}
        structures = json.loads((vdir(version) / "worldgen" / "structures.json").read_text())["structures"]
        self.ids["worldgen/structure"] = {"minecraft:" + s["name"]: n for n, s in enumerate(structures)}
        self.blocks = json.loads((reports / "blocks.json").read_text())
        self.block_names = {n: name for name, n in self.ids["block"].items()}
        # (A damage type's tags are bits of a word: damage.hpp says which.)
        self.damage_tags = {re.sub(r"(?<!^)([A-Z])", r"_\1", name).lower(): int(bit)
                            for name, bit in re.findall(r"kTag(\w+) = 1ull << (\d+)", damage)}

    def files(self, kind: str) -> list[str]:
        prefix = f"data/minecraft/{kind}/"
        return sorted("minecraft:" + n[len(prefix):-5] for n in self.names if n.startswith(prefix) and n.endswith(".json"))

    def criteria(self) -> list[tuple[str, str, dict]]:
        """In the order of their numbers: of the advancements that are shown first (advancement_data.py)."""
        read = {i: json.loads(self.jar.read(f"data/minecraft/advancement/{plain(i)}.json")) for i in self.files("advancement")}
        return [(i, name, c) for i in sorted(read, key=lambda i: ("display" not in read[i], i)) for name, c in read[i]["criteria"].items()]

    def tag(self, registry: str, name: str) -> set[int]:
        out = set()
        for v in json.loads(self.jar.read(f"data/minecraft/tags/{registry}/{plain(name)}.json"))["values"]:
            v = v["id"] if isinstance(v, dict) else v
            out |= self.tag(registry, v[1:]) if v.startswith("#") else {self.ids[registry][v]}
        return out

    def holders(self, registry: str, v) -> frozenset:
        out = set()
        for x in [v] if isinstance(v, str) else v:
            out |= self.tag(registry, x[1:]) if x.startswith("#") else {self.ids[registry][x]}
        return frozenset(out)

    @staticmethod
    def range(v, squared: bool = False) -> tuple[float, float]:
        v = v if isinstance(v, dict) else {"min": v, "max": v}
        lo, hi = float(v.get("min", -INF)), float(v.get("max", INF))
        return (lo * lo if squared and "min" in v else lo, hi * hi if squared and "max" in v else hi)

    @staticmethod
    def only(what: dict, *keys: str) -> dict:
        """...and nothing but what is read here."""
        what = {plain(k): v for k, v in what.items()}
        if more := what.keys() - set(keys):
            die(f"check_criteria: {sorted(more)} is not read here (of {what})")
        return what

    def block(self, p: dict) -> frozenset:
        p = self.only(p, "blocks", "state")
        return frozenset(s["id"] for b in self.holders("block", p["blocks"]) for s in self.blocks[self.block_names[b]]["states"]
                         if all(s.get("properties", {}).get(k) == v for k, v in p.get("state", {}).items()))

    def nbt(self, v) -> bytes:
        """A tag without a name: its type and its payload."""
        def payload(v) -> tuple[int, bytes]:
            if isinstance(v, bool):
                return 1, struct.pack(">b", v)
            if isinstance(v, int):
                return 3, struct.pack(">i", v)
            if isinstance(v, str):
                return 8, struct.pack(">H", len(v.encode())) + v.encode()
            if isinstance(v, list):
                of = [payload(x) for x in v]
                return 9, bytes([of[0][0]]) + struct.pack(">i", len(of)) + b"".join(x for _, x in of)
            if isinstance(v, dict):
                return 10, b"".join(bytes([payload(x)[0]]) + struct.pack(">H", len(k)) + k.encode() + payload(x)[1] for k, x in v.items()) + b"\0"
            die(f"check_criteria: no tag is made of {v!r} here")
        kind, rest = payload(v)
        return bytes([kind]) + rest

    # ---- the predicates
    def item(self, p: dict) -> tuple:
        p, out = self.only(p, "items", "components", "predicates"), []
        if "items" in p:
            out.append(("Item", self.holders("item", p["items"])))
        for name, v in p.get("components", {}).items():
            out.append(("Is", self.ids["data_component_type"][name], self.nbt(v)))
        for name, v in p.get("predicates", {}).items():
            if name == "minecraft:enchantments":
                for one in v:
                    (which,) = self.holders("enchantment", self.only(one, "enchantments", "levels")["enchantments"])
                    out.append(("Enchanted", which, self.range(one["levels"])))
            elif name == "minecraft:jukebox_playable" and v == {}:
                out.append(("Has", self.ids["data_component_type"][name]))
            else:
                die(f"check_criteria: the predicate {name} of a stack is not read here")
        return both(out)

    def far(self, v: dict) -> tuple:
        ((axis, how),) = v.items()
        n = ("y", "horizontal", "absolute").index(axis)
        return "Far", n, self.range(how, squared=n > 0)         # DistancePredicate: "matchesSqr"

    def entity(self, p: dict) -> tuple:
        out = []
        for name, v in p.items():
            name = plain(name)
            if name == "entity_type":
                out.append(("Type", self.holders("entity_type", v)))
            elif name == "location":
                v = self.only(v, "position", "dimension", "biomes", "structures")
                if "position" in v:
                    out.append(("Height", self.range(self.only(v["position"], "y")["y"])))
                if "dimension" in v:
                    out.append(("Dimension", DIMENSIONS[v["dimension"]]))
                if "biomes" in v:
                    out.append(("Biome", self.holders("worldgen/biome", v["biomes"])))
                if "structures" in v:
                    out.append(("Structure", self.holders("worldgen/structure", v["structures"])))
            elif name == "stepping_on":
                out.append(("StandsOn", self.block(self.only(v, "block")["block"])))
            elif name == "distance":
                out.append(self.far(v))
            elif name == "flags":
                out.append(("Baby", int(self.only(v, "is_baby")["is_baby"])))
            elif name == "equipment":
                out += [("Wears", SLOTS.index(slot), self.item(worn)) for slot, worn in v.items()]
            elif name in ("vehicle", "passenger"):
                out.append((name.capitalize(), self.entity(v)))
            elif name == "components":
                for component, variant in v.items():            # "minecraft:cat/variant"
                    kind = plain(component).split("/")[0]
                    out.append(("Variant", self.ids["entity_type"]["minecraft:" + kind], self.ids[kind + "_variant"][variant]))
            elif name == "type_specific/player":
                seen = self.only(self.only(v, "looking_at")["looking_at"], "entity_type")
                out.append(("LooksAt", self.holders("entity_type", seen["entity_type"])))
            elif name == "type_specific/lightning":
                out.append(("Fires", self.range(self.only(v, "blocks_set_on_fire")["blocks_set_on_fire"])))
            else:
                die(f"check_criteria: the predicate {name} of an entity is not read here")
        return both(out)

    def source(self, p: dict) -> tuple:
        p = self.only(p, "tags", "direct_entity")
        out = [("DamageTag", self.damage_tags[plain(t["id"][1:])], int(t["expected"])) for t in p.get("tags", [])]
        return both(out + ([("Direct", self.entity(p["direct_entity"]))] if "direct_entity" in p else []))

    def damage(self, p: dict) -> tuple:
        p, out = self.only(p, "type", "blocked", "dealt"), []
        if "type" in p:
            out.append(self.source(p["type"]))
        if "blocked" in p:
            out.append(("Blocked", int(p["blocked"])))
        if "dealt" in p:
            out.append(("Dealt", self.range(p["dealt"])))
        return both(out)

    def loot(self, c: dict, leaf) -> tuple:
        """A LootItemCondition: of one that is none of several, `leaf` says what it asks."""
        kind = plain(c["type"])
        if kind in ("all_of", "any_of"):
            of = [self.loot(x, leaf) for x in self.only(c, "type", "terms")["terms"]]
            return of[0] if len(of) == 1 else ("All" if kind == "all_of" else "Any", frozenset(of))
        if kind == "inverted":
            return "Not", self.loot(self.only(c, "type", "term")["term"], leaf)
        return leaf(kind, c)

    def of_entity(self, kind: str, c: dict) -> tuple:
        if kind != "entity_properties" or self.only(c, "type", "entity", "predicate")["entity"] != "this":
            die(f"check_criteria: {c} is not read here")
        return self.entity(c["predicate"])

    def of_place(self, kind: str, c: dict) -> tuple:
        if kind == "match_block":
            return "BlockAt", (0, 0, 0), self.block({k: v for k, v in c.items() if k != "type"})
        if kind == "match_tool":
            return "Tool", self.item(self.only(c, "type", "predicate")["predicate"])
        if kind != "location_check":
            die(f"check_criteria: {c} is not read here")
        self.only(c, "type", "predicate", "offsetX", "offsetY", "offsetZ")
        off, out = tuple(c.get(k, 0) for k in ("offsetX", "offsetY", "offsetZ")), []
        p = self.only(c["predicate"], "block", "biomes", "smokey")
        if off != (0, 0, 0) and p.keys() != {"block"}:
            die(f"check_criteria: {c} is not read here")
        if "block" in p:
            out.append(("BlockAt", off, self.block(p["block"])))
        if "biomes" in p:
            out.append(("BiomeAt", self.holders("worldgen/biome", p["biomes"])))
        if "smokey" in p:
            out.append(("SmokeAt", int(p["smokey"])))
        return both(out)

    def criterion(self, c: dict) -> Counter:
        """Its terms: what of the trigger each is asked of, and what is asked."""
        asks, out = dict(c.get("conditions", {})), []
        if "blocks" in asks:
            out.append(("State", ("State", self.block({k: asks.pop(k) for k in ("blocks", "state") if k in asks}))))
        for key, v in asks.items():
            if key == "player":
                out.append(("Player", self.loot(v, self.of_entity)))
            elif key in OF_ENTITY:
                out.append((OF_ENTITY[key], self.loot(v, self.of_entity)))
            elif key == "victims":
                out += [("Victim", self.loot(x, self.of_entity)) for x in v]
            elif key == "location":
                out.append(("Place", self.loot(v, self.of_place)))
            elif key == "item":
                out.append(("Item", self.item(v)))
            elif key == "fired_from_weapon":
                out.append(("Weapon", self.item(v)))
            elif key == "items":        # InventoryChangeTrigger: of one, the stack that has changed; of several, any that is there
                out += [("Item" if len(v) == 1 else "Held", self.item(x)) for x in v]
            elif key == "ingredients":
                out += [("Ingredient", self.item(x)) for x in v]
            elif key == "slots":
                out.append(("Occupied", ("Number", self.range(self.only(v, "occupied")["occupied"]))))
            elif key == "killing_blow":
                out.append(("Blow", self.source(v)))
            elif key == "damage":
                out.append(("Damage", self.damage(v)))
            elif key in ("level", "signal_strength", "num_bees_inside", "unique_entity_types"):
                out.append(("Number", ("Number", self.range(v))))
            elif key == "count":        # SpearMobsTrigger: "matches(int count) { return count >= this.count }"
                out.append(("Number", ("Number", (float(v), INF))))
            elif key == "to":
                out.append(("To", ("Dimension", DIMENSIONS[v])))
            elif key == "distance":
                out.append(("Distance", self.far(v)))
            elif key == "start_position":
                out.append(("Start", ("Height", self.range(self.only(self.only(v, "position")["position"], "y")["y"]))))
            elif key == "effects":
                if any(v.values()):
                    die(f"check_criteria: {v} is not read here")
                out.append(("Effects", ("Effects", frozenset(self.ids["mob_effect"][x] for x in v))))
            elif key == "recipes":
                out.append(("Recipe", ("Recipe", self.ids["recipe"][v])))
            elif key == "loot_tables":
                if f"data/minecraft/loot_table/{plain(v)}.json" not in self.names:
                    die(f"check_criteria: the jar has no loot table {v}")
                out.append(("Table", ("Table", v)))
            else:
                die(f"check_criteria: {key} of {c['trigger']} is not read here")
        return Counter(out)


def check(version: str, criteria: str, damage: str) -> None:
    """`criteria`, `damage`: the texts of criteria.hpp and damage.hpp."""
    table, pack = Table(criteria), Pack(version, damage)
    said = pack.criteria()
    if len(said) != len(table.criteria):
        die(f"check_criteria: criteria.hpp has {len(table.criteria)} criteria, the jar {len(said)}")
    wrong = []
    for n, (advancement, name, c) in enumerate(said):
        want, trigger = pack.criterion(c), pack.ids["trigger_type"][c["trigger"]]
        got_trigger, got = table.criterion(n)
        if got_trigger != trigger or got != want:
            wrong.append(f"{n}, {name} of {advancement}, asks\n    {dict(want)}\n  of trigger {trigger}, and in the table\n    {dict(got)}\n  of {got_trigger}")
        # ...and it is found, by one way of the four: its trigger's list, or that of what is all it asks for.
        ways = [way for way, of in (("trigger", table.by_trigger), ("Item", table.by_item), ("Biome", table.by_biome), ("Recipe", table.by_recipe))
                if n in of]
        if c["trigger"] == "minecraft:impossible":
            fits = not ways
        elif ways == ["trigger"]:
            fits = table.by_trigger[n] == {trigger}
        else:
            fits = len(ways) == 1 and list(want) == [
                {"Item": ("Item", ("Item", frozenset(table.by_item.get(n, ())))), "Biome": ("Player", ("Biome", frozenset(table.by_biome.get(n, ())))),
                 "Recipe": ("Recipe", ("Recipe", min(table.by_recipe.get(n, {-1}))))}[ways[0]]] and c["trigger"] == {
                "Item": "minecraft:inventory_changed", "Biome": "minecraft:location", "Recipe": "minecraft:recipe_unlocked"}[ways[0]]
        if not fits:
            wrong.append(f"{n}, {name} of {advancement}, is found by {ways or 'nothing'}")
    if wrong:
        die(f"check_criteria: {len(wrong)} of the table's criteria are not what the jar says:\n  " + "\n  ".join(wrong[:8]))


if __name__ == "__main__":
    import sys
    from pathlib import Path
    lock = max((Path(__file__).resolve().parents[2] / "src/proto/gen").glob("v*.sha256"), key=lambda p: int(p.stem[1:]))
    made, of = lock.with_suffix(""), sys.argv[1] if len(sys.argv) > 1 else DEFAULT_VERSION
    check(of, (made / "criteria.hpp").read_text(), (made / "damage.hpp").read_text())
    print("criteria.hpp says what the jar's advancements say")
