# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: the advancements of the vanilla data pack (docs/conventions/records.md, "Advancements").

Emitted files:
  advancements.hpp        how many there are: of advancements, of criteria, of trees; and what a row of the tables is - which
                          those have as well that are made of a data pack's (server/packs/read/advancements.cpp).
  advancement_tables.hpp  an advancement: its criteria, what is asked of them, its parent and its place in the tree, what it
                          rewards, its announcement; a criterion: its name, its trigger, the key a player's file knows it by.
                          Include from server/records/advancements.cpp only.
  advancements.bin        every advancement as update_advancements carries it, one behind the other: whoever is shown one is
                          sent these bytes.

Numbers are advancement_data.py's. Whatever an advancement of the pack has that is not turned into these tables stops the generator.
"""
from __future__ import annotations

import struct

import advancement_data
from mcgen import die

DISPLAY_KEYS = {"icon", "title", "description", "background", "frame", "show_toast", "announce_to_chat", "hidden"}
FRAMES = {"task": 0, "challenge": 1, "goal": 2}         # AdvancementType's ids
FRAME, HIDDEN, ANNOUNCED, WIDE = 3, 4, 8, 16            # advancements.hpp: Row::flags
BACKGROUND, SHOW_TOAST, HIDDEN_FLAG = 1, 2, 4           # DisplayInfo.serializeToNetwork
DYES = ["white", "orange", "magenta", "light_blue", "yellow", "lime", "pink", "gray", "light_gray", "cyan", "purple", "blue", "brown",
        "green", "red", "black"]                        # DyeColor's ids
RARITIES = ["common", "uncommon", "rare", "epic"]       # Rarity's ids
NONE = 0xFFFF


# ----------------------------------------------------------------------------- where an advancement is drawn

def _f32(v: float) -> float:
    return struct.unpack("<f", struct.pack("<f", v))[0]


class _Place:
    """net.minecraft.advancements.TreeNodePosition, field for field; every sum is a float's."""

    def __init__(self, node: int, parent: _Place | None, previous: _Place | None, index: int, depth: int, tree: _Tree):
        self.node, self.parent, self.previous, self.index = node, parent, previous, index
        self.children: list[_Place] = []
        self.ancestor, self.thread = self, None
        self.x, self.y, self.mod, self.change, self.shift = depth, -1.0, 0.0, 0.0, 0.0
        last = None
        for child in tree.children[node]:
            last = self.add_child(child, last, tree)

    def add_child(self, node: int, previous: _Place | None, tree: _Tree) -> _Place | None:
        if tree.shown(node):
            previous = _Place(node, self, previous, len(self.children) + 1, self.x + 1, tree)
            self.children.append(previous)
        else:
            for grandchild in tree.children[node]:
                previous = self.add_child(grandchild, previous, tree)
        return previous

    def first_walk(self) -> None:
        if not self.children:
            self.y = _f32(self.previous.y + 1) if self.previous else 0.0
            return
        default_ancestor = None
        for child in self.children:
            child.first_walk()
            default_ancestor = child.apportion(default_ancestor or child)
        self.execute_shifts()
        midpoint = _f32(_f32(self.children[0].y + self.children[-1].y) / 2)
        if self.previous:
            self.y = _f32(self.previous.y + 1)
            self.mod = _f32(self.y - midpoint)
        else:
            self.y = midpoint

    def second_walk(self, mod_sum: float, depth: int, least: float) -> float:
        self.y = _f32(self.y + mod_sum)
        self.x = depth
        least = min(least, self.y)
        for child in self.children:
            least = child.second_walk(_f32(mod_sum + self.mod), depth + 1, least)
        return least

    def third_walk(self, offset: float) -> None:
        self.y = _f32(self.y + offset)
        for child in self.children:
            child.third_walk(offset)

    def execute_shifts(self) -> None:
        shift = change = 0.0
        for child in reversed(self.children):
            child.y = _f32(child.y + shift)
            child.mod = _f32(child.mod + shift)
            change = _f32(change + child.change)
            shift = _f32(shift + _f32(child.shift + change))

    def previous_or_thread(self) -> _Place | None:
        return self.thread or (self.children[0] if self.children else None)

    def next_or_thread(self) -> _Place | None:
        return self.thread or (self.children[-1] if self.children else None)

    def apportion(self, default_ancestor: _Place) -> _Place:
        if self.previous is None:
            return default_ancestor
        vir = vor = self
        vil, vol = self.previous, self.parent.children[0]
        sir = sor = self.mod
        sil, sol = vil.mod, vol.mod
        while vil.next_or_thread() and vir.previous_or_thread():
            vil, vir = vil.next_or_thread(), vir.previous_or_thread()
            vol, vor = vol.previous_or_thread(), vor.next_or_thread()
            vor.ancestor = self
            shift = _f32(_f32(_f32(vil.y + sil) - _f32(vir.y + sir)) + 1)
            if shift > 0:
                vil.get_ancestor(self, default_ancestor).move_subtree(self, shift)
                sir, sor = _f32(sir + shift), _f32(sor + shift)
            sil, sir = _f32(sil + vil.mod), _f32(sir + vir.mod)
            sol, sor = _f32(sol + vol.mod), _f32(sor + vor.mod)
        if vil.next_or_thread() and not vor.next_or_thread():
            vor.thread = vil.next_or_thread()
            vor.mod = _f32(vor.mod + _f32(sil - sor))
        else:
            if vir.previous_or_thread() and not vol.previous_or_thread():
                vol.thread = vir.previous_or_thread()
                vol.mod = _f32(vol.mod + _f32(sir - sol))
            default_ancestor = self
        return default_ancestor

    def move_subtree(self, right: _Place, shift: float) -> None:
        subtrees = right.index - self.index
        if subtrees != 0:
            right.change = _f32(right.change - _f32(shift / subtrees))
            self.change = _f32(self.change + _f32(shift / subtrees))
        right.shift = _f32(right.shift + shift)
        right.y = _f32(right.y + shift)
        right.mod = _f32(right.mod + shift)

    def get_ancestor(self, other: _Place, default_ancestor: _Place) -> _Place:
        return self.ancestor if any(self.ancestor is c for c in other.parent.children) else default_ancestor

    def put(self, at: dict[int, tuple[float, float]]) -> None:
        at[self.node] = (float(self.x), self.y)
        for child in self.children:
            child.put(at)


class _Tree:
    """AdvancementTree. A node's children are in the order of their ids: vanilla has them in a set that goes by where in memory
    each object lies (ReferenceOpenHashSet), so there an advancement stands elsewhere among its siblings after every start."""

    def __init__(self, parents: list[int], shown):
        self.shown = shown
        self.children: list[list[int]] = [[] for _ in parents]
        for n, parent in enumerate(parents):
            if parent >= 0:
                self.children[parent].append(n)
        self.roots = [n for n, parent in enumerate(parents) if parent < 0]

    def places(self) -> dict[int, tuple[float, float]]:
        """repositionNodes: of every tree whose root is shown. Whoever is in none of those stays at (0, 0)."""
        at: dict[int, tuple[float, float]] = {}
        for root in self.roots:
            if not self.shown(root):
                continue
            top = _Place(root, None, None, 1, 0, self)          # TreeNodePosition.run
            top.first_walk()
            least = top.second_walk(0.0, 0, top.y)
            if least < 0:
                top.third_walk(-least)
            top.put(at)
        return at

    def preorder(self, root: int) -> list[int]:
        out, stack = [], [root]
        while stack:
            n = stack.pop()
            out.append(n)
            stack += reversed(self.children[n])
        return out


# ----------------------------------------------------------------------------- the bytes of update_advancements

def _java_hash(s: str) -> int:
    h = 0
    for c in s:
        h = (31 * h + ord(c)) & 0xFFFFFFFF
    return h


def _spread(id_: str) -> int:
    """HashMap.hash of an Identifier (its hashCode: 31 * namespace + path)."""
    namespace, path = id_.split(":", 1)
    h = (31 * _java_hash(namespace) + _java_hash(path)) & 0xFFFFFFFF
    return h ^ h >> 16


class _Wire:
    def __init__(self, item_ids: dict[str, int], comp_ids: dict[str, int], pattern_ids: dict[str, int], varint, mc_str, nbt_of_json):
        self.item_ids, self.comp_ids, self.pattern_ids = item_ids, comp_ids, pattern_ids
        self.varint, self.mc_str, self.nbt = varint, mc_str, nbt_of_json

    def optional(self, v, encode) -> bytes:
        return b"\0" if v is None else b"\1" + encode(v)

    def text(self, v, where: str) -> bytes:
        # A component is written as its Codec writes it, which of a translation without arguments is what the file has.
        if not isinstance(v, dict) or set(v) != {"translate"}:
            die(f"advancement {where}: a component that is no plain translation: {v!r}")
        return self.nbt(v)

    def component(self, name: str, v, where: str) -> bytes:
        """A component's value in its STREAM_CODEC: those the icons have."""
        if name == "minecraft:item_name":
            return self.text(v, where)
        if name == "minecraft:rarity":
            return self.varint(RARITIES.index(v))
        if name == "minecraft:tooltip_display" and v.keys() <= {"split_lines", "hide_tooltip", "hidden_components"}:
            hidden = v.get("hidden_components", [])
            return bytes([v.get("split_lines", True), v.get("hide_tooltip", False)]) + self.varint(len(hidden)) + b"".join(
                self.varint(self.comp_ids[c]) for c in hidden)
        if name == "minecraft:banner_patterns" and all(set(layer) == {"pattern", "color"} for layer in v):
            return self.varint(len(v)) + b"".join(        # (a Holder: its id and one; nought would be one written out)
                self.varint(self.pattern_ids[layer["pattern"]] + 1) + self.varint(DYES.index(layer["color"])) for layer in v)
        if name == "minecraft:pot_decorations" and v.keys() <= {"back", "left", "right", "front"}:
            return b"".join(self.optional(v.get(side), lambda s: self.stack(s, where)) for side in ("back", "left", "right", "front"))
        die(f"advancement {where}: an icon with {name} = {v!r}: gen_advancements.py does not write that")

    def stack(self, v: dict, where: str) -> bytes:
        """ItemStackTemplate.STREAM_CODEC: the item, the count, a DataComponentPatch - what it sets in the file's order, and nothing
        that it takes away."""
        if v.keys() - {"id", "count", "components"} or v["id"] not in self.item_ids:
            die(f"advancement {where}: an icon that is not read: {v!r}")
        components = v.get("components", {})
        out = self.varint(self.item_ids[v["id"]]) + self.varint(v.get("count", 1)) + self.varint(len(components)) + self.varint(0)
        for name, value in components.items():
            if name not in self.comp_ids:
                die(f"advancement {where}: an icon with a component {name}")
            out += self.varint(self.comp_ids[name]) + self.component(name, value, where)
        return out

    def display(self, d: dict, where: str) -> bytes:
        flags = (BACKGROUND if "background" in d else 0) | (SHOW_TOAST if d.get("show_toast", True) else 0) | (
            HIDDEN_FLAG if d.get("hidden", False) else 0)
        return (self.text(d["title"], where) + self.text(d["description"], where) + self.stack(d["icon"], where) +
                self.varint(FRAMES[d.get("frame", "task")]) + struct.pack(">i", flags) +
                (self.mc_str(d["background"]) if "background" in d else b""))

    def advancement(self, a: advancement_data.Advancement, parent: str | None, names: list[str], at: tuple[float, float]) -> bytes:
        """ClientboundUpdateAdvancementsPacket$PositionedAdvancement.STREAM_CODEC."""
        return (self.mc_str(a.id) + self.optional(parent, self.mc_str) + self.optional(a.display, lambda d: self.display(d, a.id)) +
                self.varint(len(a.requirements)) +
                b"".join(self.varint(len(r)) + b"".join(self.mc_str(names[c]) for c in r) for r in a.requirements) +
                bytes([a.json.get("sends_telemetry_event", False)]) + struct.pack(">ff", *at))


# ----------------------------------------------------------------------------- the tables

def _key(advancement: str, criterion: str) -> int:
    """What a player's file knows a criterion by (32 bits of FNV-1a over both names): it stays what it is when a later version of the
    game puts others in between, as its number does not.

    One that a later version RENAMES is another to it: whoever had met it has not, and the log counts what was left out (vanilla's own
    file goes through a data fixer, DataFixTypes.ADVANCEMENTS). If such a thing comes, the old names' keys are to be read as the new
    ones' (Advancements::load). And should two criteria ever have one key - of three hundred new ones that is one chance in three
    thousand -, emit() stops, and another function here is not all it takes: every file that is there has the keys of this one. That is
    version 2 of what Advancements::save writes, and a table of these keys beside the new ones, for load() to read version 1 by."""
    h = 0x811C9DC5
    for b in advancement.encode() + b"\0" + criterion.encode():
        h = (h ^ b) * 0x01000193 & 0xFFFFFFFF
    return h


def _rows(values, per_line: int = 16) -> str:
    values = [str(v) for v in values]
    return "".join("    " + ", ".join(values[i:i + per_line]) + ",\n" for i in range(0, len(values), per_line))


def emit(hdr: str, version: str, static_regs: dict, item_ids: dict[str, int], comp_ids: dict[str, int], pattern_ids: dict[str, int],
         varint, mc_str, nbt_of_json) -> dict[str, str | bytes]:
    data = advancement_data.load(version)
    recipes = advancement_data.recipe_numbers(version)
    triggers = {n: e["protocol_id"] for n, e in static_regs["minecraft:trigger_type"]["entries"].items()}
    ids = [a.id for a in data.all]
    names = [c.name for c in data.criteria]
    if len(ids) >= NONE or len(names) >= NONE:
        die(f"{len(ids)} advancements with {len(names)} criteria: a number of one is 16 bits (server/records/advancements.hpp)")
    if any('"' in s or "\\" in s or not s.isascii() for s in ids + names):
        die("an advancement or a criterion has a name that cannot stand between quotes")

    tree = _Tree([a.parent for a in data.all], lambda n: data.all[n].display is not None)
    at = tree.places()
    # rootsToUpdate is a HashSet: which tree is looked at first goes by the hashes of the roots' ids.
    roots = sorted(tree.roots, key=lambda n: (_spread(ids[n]) & 15, n))
    if len(roots) > 12:
        die(f"{len(roots)} trees: a HashSet of them is no longer one of sixteen buckets")
    preorder: list[int] = []
    place, below, root_of, spans = {}, {}, {}, []
    for r, root in enumerate(roots):
        begin = len(preorder)
        for n in tree.preorder(root):
            place[n], root_of[n] = len(preorder), r
            preorder.append(n)
        spans.append((root, begin, len(preorder)))
    for n in reversed(preorder):
        below[n] = sum(1 + below[c] for c in tree.children[n])
    if len(preorder) != len(ids):
        die(f"{len(ids) - len(preorder)} advancements are in no tree")

    wire = _Wire(item_ids, comp_ids, pattern_ids, varint, mc_str, nbt_of_json)
    blob, rows, requirements, displays = bytearray(), [], [], []
    for a in data.all:
        n, first = a.number, a.first
        if not a.criteria:
            die(f"advancement {a.id}: no criteria (PlayerAdvancements.checkForAutomaticTriggers)")
        if len(a.criteria) > 64 or len(a.requirements) > 255:
            die(f"advancement {a.id}: {len(a.criteria)} criteria: what is asked of them is a word of 64 bits")
        if {c for r in a.requirements for c in r} != {c.number for c in a.criteria} or not all(a.requirements):
            die(f"advancement {a.id}: its requirements are not of all its criteria (AdvancementRequirements.validate)")
        if a.rewards.keys() - {"experience", "recipes"} or len(a.rewards.get("recipes", [])) > 1:
            die(f"advancement {a.id}: rewards {a.rewards}: Game::reward_advancement gives experience and one recipe")
        experience = a.rewards.get("experience", 0)
        flags = 0
        if (d := a.display) is not None:
            if d.keys() - DISPLAY_KEYS:
                die(f"advancement {a.id}: {sorted(d.keys() - DISPLAY_KEYS)} of its display is not read")
            if ("background" in d) != (a.parent < 0):
                die(f"advancement {a.id}: a background is the roots' (Advancement.validate)")
            flags = FRAMES[d.get("frame", "task")] | (HIDDEN if d.get("hidden", False) else 0) | (
                ANNOUNCED if d.get("announce_to_chat", True) else 0)
            displays.append((d["title"]["translate"], d["description"]["translate"]))
        recipe = recipes[a.rewards["recipes"][0]] if a.rewards.get("recipes") else NONE
        rows.append(f"    {{{len(blob)}, 0x{_spread(a.id):08X}, {len(requirements)}, {experience}, {first}, "
                    f"{a.parent if a.parent >= 0 else 'kNone'}, {recipe if recipe != NONE else 'kNone'}, {place[n]}, {below[n]}, "
                    f"{len(a.criteria)}, {len(a.requirements)}, {root_of[n]}, {flags}}},  // {a.id}\n")
        requirements += [sum(1 << c - first for c in set(r)) for r in a.requirements]
        blob += wire.advancement(a, ids[a.parent] if a.parent >= 0 else None, names, at.get(n, (0.0, 0.0)))
    rows.append(f"    {{{len(blob)}, 0, {len(requirements)}, 0, {len(names)}, kNone, kNone, 0, 0, 0, 0, 0, 0}},  // (where the last one ends)\n")

    keys = [_key(ids[c.advancement], c.name) for c in data.criteria]
    if len(set(keys)) != len(keys):
        die("two criteria of one key: a player's file could not tell them apart (what it takes: gen_advancements._key)")
    distinct = sorted(set(names))
    name_at = {s: i for i, s in enumerate(distinct)}

    head = [hdr, "\n#include <string_view>\n\n"
                 "// How many advancements there are, and what a row of their tables is (tools/mcgen/gen_advancements.py;\n"
                 "// docs/conventions/records.md).\n"
                 "namespace proto::gen::advancements {\n\n"
                 f"inline constexpr unsigned kCount = {len(ids)};           // the advancements there are...\n"
                 f"inline constexpr unsigned kShown = {data.shown};            // ...of which the first so many have a display\n"
                 f"inline constexpr unsigned kCriteria = {len(names)};        // the criteria of all of them\n"
                 f"inline constexpr unsigned kRoots = {len(roots)};              // the trees they are in\n\n"
                 "inline constexpr unsigned short kNone = 0xFFFF;\n\n"
                 "// Row::flags: AdvancementType's id; display.hidden, announceToChat; and that it has more criteria than a word has bits.\n"
                 f"inline constexpr unsigned char kFrame = {FRAME}, kHidden = {HIDDEN}, kAnnounced = {ANNOUNCED}, kWide = {WIDE};\n\n"
                 "struct Row {\n"
                 "    unsigned bytes;               // where in kBytes it begins: it ends where the next one does\n"
                 "    unsigned hash;                // HashMap.hash of its id: where a set of them has it\n"
                 "    unsigned requirement;         // what is asked of its criteria: kRequirements[requirement] .. + requirements\n"
                 "    int experience;               // what it rewards: points...\n"
                 "    unsigned short first;         // its criteria: first .. first + criteria\n"
                 "    unsigned short parent;        // kNone: a root\n"
                 "    unsigned short gives;         // ...and a recipe, by advancement_data.recipe_numbers; kNone\n"
                 "    unsigned short place;         // where it is in kTree...\n"
                 "    unsigned short below;         // ...and how many stand below it: behind it there\n"
                 "    unsigned short criteria, requirements;\n"
                 "    unsigned short root;          // the tree it is in, by kTrees\n"
                 "    unsigned char flags;\n"
                 "};\n"
                 "struct Tree {\n    unsigned short root, begin, end;  // of kTree\n};\n"
                 "// What an announcement says of one that has a display: the keys of its title and of its description.\n"
                 "struct Display {\n    std::string_view title, description;\n};\n"
                 "\n}  // namespace proto::gen::advancements\n"]

    o = [hdr, "\n#include <string_view>\n\n"
              "// The advancements (tools/mcgen/gen_advancements.py; docs/conventions/records.md). Include from server/records/advancements.cpp\n"
              "// only, behind advancements.hpp.\n"
              "namespace proto::gen::advancements {\n\n"
              "// Every one as update_advancements carries it (ClientboundUpdateAdvancementsPacket$PositionedAdvancement): its id comes first.\n"
              'inline constexpr unsigned char kBytes[] = {\n#embed "advancements.bin"\n};\n\n'
              f"inline constexpr Row kRows[{len(rows)}] = {{\n"]
    o += rows
    o.append("};\n\n// One of each must be met: a bit a criterion, from the advancement's first.\n"
             f"inline constexpr unsigned long long kRequirements[{len(requirements)}] = {{\n")
    o.append(_rows((f"0x{r:X}ull" for r in requirements), 12))
    o.append("};\n\n// The trees one behind the other, each from its root down: whoever is behind a node and within its `below` is below it. (A node's\n"
             "// children are by id; vanilla's are in no order that would be the same after its next start.)\n"
             f"inline constexpr unsigned short kTree[{len(preorder)}] = {{\n")
    o.append(_rows(preorder))
    o.append("};\n"
             "// ...in the order in which a HashSet has the roots (PlayerAdvancements.rootsToUpdate).\n"
             f"inline constexpr Tree kTrees[{len(roots)}] = {{\n")
    o += [f"    {{{root}, {begin}, {end}}},  // {ids[root]}\n" for root, begin, end in spans]
    o.append("};\n\n// All of them by id: ServerAdvancementManager.getAllAdvancements.\n"
             f"inline constexpr unsigned short kById[{len(ids)}] = {{\n")
    o.append(_rows(sorted(range(len(ids)), key=lambda n: ids[n])))
    o.append("};\n\n// What an announcement says of one that has a display.\n"
             f"inline constexpr Display kDisplays[{len(displays)}] = {{\n")
    o += [f'    {{"{title}", "{description}"}},\n' for title, description in displays]
    o.append("};\n\n// ---- criteria\n\n"
             f"inline constexpr unsigned short kAdvancementOf[{len(names)}] = {{\n")
    o.append(_rows(c.advancement for c in data.criteria))
    o.append(f"}};\ninline constexpr unsigned char kTriggerOf[{len(names)}] = {{  // triggers::Trigger\n")
    o.append(_rows((triggers[c.trigger] for c in data.criteria), 32))
    o.append(f"}};\ninline constexpr std::string_view kNames[{len(distinct)}] = {{\n")
    o.append(_rows((f'"{s}"' for s in distinct), 4))
    o.append(f"}};\ninline constexpr unsigned short kNameOf[{len(names)}] = {{\n")
    o.append(_rows(name_at[s] for s in names))
    o.append("};\n// What a player's file knows each by (gen_advancements._key), and the criteria by that.\n"
             f"inline constexpr unsigned kKeyOf[{len(keys)}] = {{\n")
    o.append(_rows((f"0x{k:08X}" for k in keys), 12))
    o.append(f"}};\ninline constexpr unsigned short kByKey[{len(keys)}] = {{\n")
    o.append(_rows(sorted(range(len(keys)), key=lambda c: keys[c])))
    o.append("};\n\n}  // namespace proto::gen::advancements\n")
    return {"advancements.hpp": "".join(head), "advancement_tables.hpp": "".join(o), "advancements.bin": bytes(blob)}
