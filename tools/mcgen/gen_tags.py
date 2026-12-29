# SPDX-License-Identifier: GPL-3.0-or-later
"""What the program asks of tags, by number (docs/conventions/data-packs.md, "Tags"). A data pack may say of a tag what it likes, so whatever a
generator makes of one is made again as the server starts and with a /reload (server/packs/tag_tables.cpp). There are two forms of it, and a third for what was there:

  a set       `tag::item::kPiglinLoved`: which entries of a registry the tag holds, a bit each, in the program's own memory. A generator that has a
              question of its own to put over it says `inline constexpr tag::Item kLoved = tag::item::kPiglinLoved;` (named()), and the C++ asks
              `base::among(kLoved, item)`: two shifts and a load, whatever the tag holds.
  a column    a bit, or a few, of a table that is read more often than anything - of a block state, an entity type -, of which a tag has only a part
              to say (column()): "in #blocks_motion_in_heightmap, or it holds a fluid". Such a part is a list of steps, the first that holds says
              the value:
                  ("block", "blocks_motion_in_heightmap", bit)      in that tag: this
                  (None, None, [bit if fluid else 0 for ...])       else: this
              The generator fills its table by it, and the same steps go into tag_columns.bin, by which the server fills it again when packs
              have changed the tag.

And where a table of a generator's own has the members of a tag as bits in the middle of its rows, copy() writes down where those stand.

A tag that a generator asks for in neither way fails the generation (accounted()), unless ELSEWHERE says who else sees to it: what a table was
made of would else be the jar's word for ever, and nobody would know."""
from __future__ import annotations

import re
import sys

from mcgen import die

# A registry's folder -> the C++ name of a set of it, and whether packs may add to it (then its sets are reached by a base, for they may be longer).
KINDS = {
    "block": ("Block", False), "item": ("Item", False), "entity_type": ("EntityType", False), "fluid": ("Fluid", False), "potion": ("Potion", False),
    "game_event": ("GameEvent", False), "point_of_interest_type": ("PoiType", False),
    "worldgen/biome": ("Biome", True), "worldgen/structure": ("Structure", True), "enchantment": ("Enchantment", True),
    "block_sound_set": ("BlockSoundSet", True),
}

# What the C++ asks by itself (`tag::has(tag::block::kBanners, block)`), where no generator has a table that it would stand with.
CODE = {
    "block": ("all_hanging_signs", "anvil", "banners", "beehives", "blocks_wind_charge_explosions", "candle_cakes", "campfires", "candles", "convertible_to_mud", "copper_chests", "copper_golem_statues", "coral_blocks", "cushion_uses_collision_shape",
              "enchantment_power_provider", "enchantment_power_transmitter", "fences", "fire", "jukebox_containers", "leaves", "lightning_rods", "melts_icicle_above", "nether_portal_frame", "nylium", "portals", "rails", "snow", "speleothems",
              "supports_chorus_plant", "supports_frogspawn", "supports_melon_stem", "supports_melon_stem_fruit", "supports_pumpkin_stem", "supports_pumpkin_stem_fruit",
              "wall_corals", "wall_hanging_signs", "wooden_shelves"),
    "item": ("arrows", "candles"),
    "entity_type": ("beehive_inhabitors", "deflects_projectiles", "does_not_break_brittle_ice", "impact_projectiles", "not_affected_by_geysers", "redirectable_projectile"),
    "fluid": ("axolotl_tries_to_find", "bubble_column_can_occupy", "dolphin_tries_to_find", "frog_tries_to_find_land_near", "supports_frogspawn", "supports_lily_pad", "water"),
    "worldgen/biome": ("produces_corals_from_bonemeal", "water_on_map_outlines"),
    "enchantment": ("curse",),
    "block_sound_set": ("sounds_wooden",),
}

# Who else sees to a tag that a generator asks for: by the generator's function, for it is what makes a table of it.
ELSEWHERE: dict[str, str] = {
    r"^gen_damage\.py:\d+ emit$": "damage::kTypes has every tag of damage types as a bit, and damage::kTagNames which is which: tag_tables.cpp",
    # The jar's files of a kind are read again where a tag that they name holds something else (packs::Reading::wants).
    r"^gen_criteria\.py:\d+ holders$": "server/packs/read/advancements.cpp",
    r"^gen_mining\.py:\d+ (cond|types|entity_predicate|entry)$": "server/packs/read/loot.cpp",
    r"^(gen_game\.py:\d+ ingredient_items|gen_recipe_book\.py:\d+ of)$": "server/packs/read/recipes.cpp",
    # What is read once, as the server starts, and goes by the tags of the last reload.
    r"^gen_mining\.py:\d+ add$": "server/packs/of_the_start.cpp: what merchants sell, and by what a mob's things are enchanted",
    r"^gen_game\.py:\d+ block_transforms$": "server/packs/of_the_start.cpp",
    r"^(gen\.py:\d+ emit_paintings|gen_mobs\.py:\d+ _climates|mobs/(cats\.py:\d+ _spawns_as|wolf\.py:\d+ emit|sulfur_cube\.py:\d+ emit))$":
        "server/packs/followed.cpp",
    r"^gen_game\.py:\d+ (item_tag|stations|emit)$": "server/packs/followed.cpp: what a loom and a map's table take, what is brewed",
    r"^gen_mining\.py:\d+ (items|exclusive|emit)$": "server/packs/followed.cpp: which enchantments an item takes, by what it is mended",
    # Made of the tags as the server started with them, for as long as it runs: what is generated is a function of the seed (AGENTS.md, rule 12).
    r"^(gen_features|gen_structures|gen_worldgen)\.py:": "worldgen",
    # (What a data pack says of `block_sound_set` is not read: which blocks sound of wood is the jar's.)
    r"^gen_steps\.py:\d+ emit$": "gen::steps::kHorseWood",
}

# Tags that a class asks for and that the jar has no file of: nothing is in them until a data pack says so.
NO_FILE = {("block", "consumable_does_not_teleport_to")}

PASS = None  # of a step: it says nothing of this cell, the next one does


def camel(name: str) -> str:
    return "".join(p[:1].upper() + p[1:] for p in re.split(r"[^a-z0-9]+", name) if p)


class Tags:
    """The tags of a generation, and what was asked of them."""

    def __init__(self) -> None:
        self.flat: dict[str, dict[str, list[int]]] = {}      # a registry's folder -> its tags, each by the numbers of what it holds
        self.sizes: dict[str, int] = {}                      # ...-> how many entries it has
        self.sets: dict[str, set[str]] = {k: set() for k in KINDS}
        self.columns: list[dict] = []
        self.copies: list[tuple[str, str, str]] = []         # (where the first word stands, the registry, the tag)
        self.tables: dict[str, dict] = {}                    # a table of columns: what one of its cells is in C++
        self.needed: set[tuple[str, str]] = set()
        self.asked: dict[tuple[str, str], set[str]] = {}     # (registry, tag) -> by whom

    # ---- what there is
    def know(self, registry: str, tags: dict[str, list[int]], size: int) -> None:
        self.flat[registry], self.sizes[registry] = tags, size

    def members(self, registry: str, tag: str) -> list[int]:
        """What a tag holds, in its order: for who makes a table of it that is in neither form."""
        self.note(registry, tag)
        return self._members(registry, tag)

    def _members(self, registry: str, tag: str) -> list[int]:
        found = self.flat[registry].get("minecraft:" + tag)
        if (found is None) != ((registry, tag) in NO_FILE):
            die(f"the tag #{tag} of {registry} is gone, or is there though NO_FILE has it: read again what asks it, then what asks it here ({_who()})")
        return found or []

    # ---- what is asked
    def ref(self, registry: str, tag: str) -> str:
        """The set of a tag, as C++ names it."""
        self._members(registry, tag)
        self.sets[registry].add(tag)
        return f"tag::{_space(registry)}::k{camel(tag)}"

    def named(self, name: str, registry: str, tag: str, comment: str = "") -> str:
        """...under a name of its own: a line of a header."""
        return ((f"// {comment}\n" if comment else "") +
                f"inline constexpr tag::{KINDS[registry][0]} {name} = {self.ref(registry, tag)};  // #{tag}\n")

    def copy(self, first: str, registry: str, tag: str) -> list[int]:
        """What a tag holds, for a table that has it as words of bits, the first of them `first` ("combat::kTypeSets[2][0]")."""
        self.copies.append((first, registry, tag))
        return self._members(registry, tag)

    def table(self, name: str, cells: int, *, of: str, first: str = "", stride: str = "", width: int = 1) -> str:
        """A table that has columns: "state::kFlags", how many cells it has and what each is of - "state", or a registry's folder. Where a cell is
        a field of a row, `first` is the first row's and `stride` a row. `width`: the bytes of a cell; 0: a bit, sixty-four a word."""
        self.tables[name] = {"cells": cells, "of": of, "first": first or f"{name}[0]", "stride": stride or f"sizeof {name}[0]", "width": width}
        return name

    def column(self, table: str, mask: int, steps: list[tuple], keys: dict[str, list[int]] | None = None) -> list[int]:
        """The part `mask` of every cell of a table, by its steps. A step: (what of the cell is asked, a tag, a value), or (None, None, a value). The
        first is the registry whose tag it is; `keys`: of each registry but that which the table is of, which entry of it a cell has. A
        value: a number, or a list of one a cell, PASS where it says nothing."""
        t = self.tables[table]
        n, keys, out, read = t["cells"], keys or {}, [PASS] * t["cells"], []
        for registry, tag, value in steps:
            members = None if registry is None else set(self._members(registry, tag))
            key = None if registry is None or registry == t["of"] else keys[registry]
            if not isinstance(value, int) and len(value) != n:
                die(f"{table}: a step of {len(value)} values for {n} cells")
            for i in range(n):
                if out[i] is PASS and (members is None or (i if key is None else key[i]) in members):
                    v = value if isinstance(value, int) else value[i]
                    if v is not PASS:
                        if v & ~mask:
                            die(f"{table}: {v:#x} is no part of {mask:#x}")
                        out[i] = v
            read.append((registry, tag, value))
        if any(v is PASS for v in out):
            die(f"{table}, {mask:#x}: the steps say nothing of cell {out.index(PASS)}")
        for c in self.columns:
            if c["table"] == table and c["mask"] & mask:
                die(f"{table}: two columns have a part of {mask:#x}")
        self.columns.append({"table": table, "mask": mask, "steps": read, "keys": keys})
        return out

    def need(self, components: dict[str, dict]) -> None:
        """Notes the tags that the items' own components are made anew of with every reload (Items: "context.getOrThrow(DamageTypeTags.IS_FIRE)"),
        which fails without one. (Since 26.4 the rules of a tool, what mends an item and whom gear is made for are among them: a "delayedComponent".)"""
        for own in components.values():
            sets = [("damage_type", own.get("minecraft:damage_resistant", {}).get("types")),
                    ("damage_type", own.get("minecraft:blocks_attacks", {}).get("bypassed_by")),
                    ("banner_pattern", own.get("minecraft:provides_banner_patterns")),
                    ("item", own.get("minecraft:repairable", {}).get("items")),
                    ("entity_type", own.get("minecraft:equippable", {}).get("allowed_entities")),
                    *(("block", rule["blocks"]) for rule in own.get("minecraft:tool", {}).get("rules", []))]
            named = {(registry, tag) for registry, spec in sets for tag in ([spec[1:]] if isinstance(spec, str) and spec.startswith("#") else [])}
            if missed := _tags_named(own) - {tag for _, tag in named}:
                die(f"an item's own component names #{min(missed)}, and nobody says of which registry: gen_tags.need")
            self.needed |= named

    # ---- that nothing is forgotten
    def note(self, registry: str, tag: str) -> None:
        self.asked.setdefault((registry, tag), set()).add(_who())

    def accounted(self) -> None:
        for registry, names in CODE.items():
            for tag in names:
                self.ref(registry, tag)
        have = {(r, t) for r, tags in self.sets.items() for t in tags}
        have |= {(r, t) for c in self.columns for r, t, _ in c["steps"] if r} | {(r, t) for _, r, t in self.copies}
        lost = {}
        for (registry, tag), who in self.asked.items():
            if (registry, tag) not in have and (left := {w for w in who if not any(re.search(p, w) for p in ELSEWHERE)}):
                lost[f"#{tag} of {registry}"] = left
        if lost:
            die("tags that a table is made of, and that a data pack could not change (gen_tags.py: a set, a column, or ELSEWHERE):\n" +
                "\n".join(f"       {what}: {', '.join(sorted(who))}" for what, who in sorted(lost.items())))

    # ---- what is written
    def emit(self, hdr: str, varint, mc_str, header_of: dict[str, str]) -> dict[str, str | bytes]:
        """`header_of`: of each table that a data pack may change the header it is declared in (gen_live.Live.found)."""
        return {"tag_sets.hpp": self._sets(hdr), "tag_columns.bin": self._columns(varint, mc_str), "tag_tables.hpp": self._tables(hdr, header_of)}

    def _sets(self, hdr: str) -> str:
        o = [hdr, """
#include <bit>
#include <string_view>

// What a tag holds, for whoever asks it of a number: a set of a registry's entries, a bit each (tools/mcgen/gen_tags.py). Of the jar's tags those
// that the game asks for; a data pack may change what is in one (server/packs/tag_tables.hpp). By a name any tag is proto::Tags' to say.
namespace proto::gen::tag {

"""]
        kinds = [(k, *KINDS[k]) for k in KINDS if self.sets[k]]
        o.append("// Where the sets of a registry that packs may add to lie: `words` a set, for so many entries.\n"
                 "struct Rows {\n    const unsigned long long* rows;\n    unsigned words, entries;\n};\n")
        for kind, name, _ in kinds:
            o.append(f"struct {name} {{  // a set of minecraft:{kind}\n    unsigned short row;\n}};\n")
        for kind, name, longer in kinds:
            tags = sorted(self.sets[kind])
            words = (self.sizes[kind] + 63) // 64
            o.append(f"\nnamespace {_space(kind)} {{\ninline constexpr unsigned kCount = {len(tags)}, kWords = {words}, kEntries = {self.sizes[kind]};\n")
            seen: dict[str, str] = {}
            for i, tag in enumerate(tags):
                if (const := camel(tag)) in seen:
                    die(f"gen_tags: #{tag} and #{seen[const]} have one name in C++")
                seen[const] = tag
                o.append(f"inline constexpr {name} k{const}{{{i}}};\n")
            o.append("// Their names, by row.\ninline constexpr std::string_view kNames[kCount] = {\n" + "".join(f'    "minecraft:{t}",\n' for t in tags) + "};\n")
            rows = []
            for tag in tags:
                bits = sum(1 << m for m in set(self._members(kind, tag)))
                rows.append("    {" + ", ".join(f"0x{bits >> 64 * w & 0xFFFFFFFFFFFFFFFF:X}ull" for w in range(words)) + f"}},  // {tag}\n")
            o.append(f"inline constexpr unsigned long long kSets[kCount][kWords] = {{\n{''.join(rows)}}};\n")
            if longer:
                # (Longer where packs have added to the registry: then `words` and the rows are others.)
                o.append("extern constinit Rows kRows;  // (a data pack may change it)\n")
            o.append(f"}}  // namespace {_space(kind)}\n")
        o.append("\n// Is it in there? What is no entry of the registry is in none: whoever asks may have nothing in its hand, and nobody before it (0xFFFFFFFF).\n")
        for kind, name, longer in kinds:
            space = _space(kind)
            if longer:
                o.append(f"inline bool has({name} set, unsigned id) {{\n    const Rows& all = {space}::kRows;\n"
                         "    return id < all.entries && (all.rows[set.row * all.words + (id >> 6)] >> (id & 63) & 1);\n}\n")
            else:
                o.append(f"inline bool has({name} set, unsigned id) {{ return id < {space}::kEntries && ({space}::kSets[set.row][id >> 6] >> (id & 63) & 1); }}\n")
        o.append("// f(number) of each that is in it, from the least up.\n")
        for kind, name, longer in kinds:
            space = _space(kind)
            row, words = (f"{space}::kRows.rows + set.row * {space}::kRows.words", f"{space}::kRows.words") if longer else (f"{space}::kSets[set.row]", f"{space}::kWords")
            o.append(f"template <class F>\nvoid each({name} set, F&& f) {{\n    const unsigned long long* const words = {row};\n"
                     f"    for (unsigned i = 0; i < {words}; ++i)\n"
                     "        for (unsigned long long left = words[i]; left; left &= left - 1) f(i * 64 + static_cast<unsigned>(std::countr_zero(left)));\n}\n")
        o.append("\n}  // namespace proto::gen::tag\n\n// ...as whoever goes through a sorted list asks (base/among.hpp).\nnamespace base {\n")
        o += [f"inline bool among(proto::gen::tag::{name} set, unsigned id) {{ return proto::gen::tag::has(set, id); }}\n" for _, name, _ in kinds]
        o.append("}  // namespace base\n")
        return "".join(o)

    def longer(self) -> list[tuple[str, str]]:
        """The bases of the sets that may become longer, for live_tables.inc: (the table, its definition)."""
        out = []
        for kind in KINDS:
            if KINDS[kind][1] and self.sets[kind]:
                space = f"tag::{_space(kind)}"
                out.append((f"{space}::kRows", f"namespace proto::gen::{space} {{\nLIVE_TABLE constinit Rows kRows{{&kSets[0][0], kWords, {self.sizes[kind]}}};\n}}\n"))
        return out

    def _columns(self, varint, mc_str) -> bytes:
        """[varint n] and n x a column: [varint table][be64 mask][varint values] and as many [be64], then [varint steps] and as many
             [varint 0], or [varint 1 + kKeys' place][string: the tag]
             [varint runs] and as many [varint how many cells][varint 0: it says nothing, else 1 + the value's place]"""
        names = list(self.tables)
        out = bytearray(varint(len(self.columns)))
        for c in self.columns:
            of, cells = self.tables[c["table"]]["of"], self.tables[c["table"]]["cells"]
            each = [[value] * cells if isinstance(value, int) else value for _, _, value in c["steps"]]
            values = sorted({v for step in each for v in step if v is not PASS})
            out += varint(names.index(c["table"])) + c["mask"].to_bytes(8, "big") + varint(len(values)) + b"".join(v.to_bytes(8, "big") for v in values)
            out += varint(len(each))
            for (registry, tag, _), value in zip(c["steps"], each):
                if registry is None:
                    out += varint(0)
                else:
                    out += varint(1 + KEYS.index((of, registry))) + mc_str("minecraft:" + tag)
                runs: list[list] = []
                for v in value:
                    if runs and runs[-1][1] == v:
                        runs[-1][0] += 1
                    else:
                        runs.append([1, v])
                out += varint(len(runs))
                for many, v in runs:
                    out += varint(many) + varint(0 if v is PASS else 1 + values.index(v))
        return bytes(out)

    def _tables(self, hdr: str, header_of: dict[str, str]) -> str:
        tables = {re.sub(r"\[.*", "", first) for first, _, _ in self.copies} | set(self.tables)
        if missing := sorted(tables - set(header_of)):
            die(f"gen_tags: tables that a tag has a part in, and that gen_live.py does not have as such that may change (IN_PLACE): {', '.join(missing)}")
        o = [hdr, "\n" + "".join(f'#include "{h}"\n' for h in sorted({header_of[t] for t in tables} | {"tag_sets.hpp"})), """
// What of the program's tables is a tag's to say, for whoever makes it again out of a data pack's tags (server/packs/tag_tables.cpp;
// tools/mcgen/gen_tags.py). Include from exactly one .cpp.
namespace proto::gen::tag_tables {

// What the cells of a table are of: a block state, a fluid state, or the entries of a registry.
enum class Of : unsigned char { """ + ", ".join(f"k{camel(of)}" for of in dict.fromkeys(of for of, _ in KEYS)) + """ };
struct Table {
    std::string_view name;
    void* first;             // the first cell
    unsigned stride, width;  // how far the next is, and how many bytes one has; width 0: a bit each, in words of sixty-four
    unsigned cells;
    Of of;
};
inline constexpr Table kTables[] = {
"""]
        for name, t in self.tables.items():
            if t["width"] not in (0, 1, 2, 4, 8):
                die(f"{name}: a cell of {t['width']} bytes")
            o.append(f'    {{"{name}", &{t["first"]}, {t["stride"]}, {t["width"]}, {t["cells"]}, Of::k{camel(t["of"])}}},\n')
        o.append("""};
// Which entry of which registry a step of a column asks of a cell.
struct Key {
    Of of;
    std::string_view registry;
};
inline constexpr Key kKeys[] = {""" + ", ".join(f'{{Of::k{camel(of)}, "minecraft:{registry}"}}' for of, registry in KEYS) + """};
// The columns: gen_tags.py, _columns, has the layout.
inline constexpr unsigned char kColumns[] = {
#embed "tag_columns.bin"
};

// The sets, a table a registry; and where the words of a tag's members stand in some other table.
struct Sets {
    std::string_view registry;
    const std::string_view* names;
    unsigned count, words;
    unsigned long long* sets;  // null: packs may add to the registry, and `rows` leads to them
    tag::Rows* rows;
};
inline constexpr Sets kSets[] = {
""")
        for kind in KINDS:
            if self.sets[kind]:
                space = f"tag::{_space(kind)}"
                where = f"nullptr, &{space}::kRows" if KINDS[kind][1] else f"&{space}::kSets[0][0], nullptr"
                o.append(f'    {{"minecraft:{kind}", {space}::kNames, {space}::kCount, {space}::kWords, {where}}},\n')
        o.append("""};
struct Copy {
    unsigned long long* first;
    std::string_view registry, tag;
    unsigned words;
};
inline constexpr Copy kCopies[] = {
""")
        o += [f'    {{&{first}, "minecraft:{registry}", "minecraft:{tag}", {(self.sizes[registry] + 63) // 64}}},\n' for first, registry, tag in self.copies]
        o.append("};\n// The tags that the items' own components are made of with every reload: without one it fails.\nstruct Needed {\n    std::string_view registry, tag;\n};\n"
                 "inline constexpr Needed kNeeded[] = {\n" + "".join(f'    {{"minecraft:{r}", "{t}"}},\n' for r, t in sorted(self.needed)) +
                 "};\n\n}  // namespace proto::gen::tag_tables\n")
        return "".join(o)


# What of a cell a step may ask, by what the table is of: which entry of which registry (server/packs/tag_tables.cpp has them in this order).
KEYS = [("state", "block"), ("state", "fluid"), ("block", "block"), ("item", "item"), ("entity_type", "entity_type"), ("fluid_state", "fluid"), ("game_event", "game_event"),
        ("potion", "potion")]


def has_value(block: dict, state: int, name: str, value: str) -> bool:
    """Whether a state of a block (gamedata's row of it) has this value of a property; False where the block has no such property."""
    for p in block["properties"]:
        if p["name"] == name:
            return p["values"][(state - block["first_state"]) // p["stride"] % len(p["values"])] == value
    return False


def _space(registry: str) -> str:
    return registry.rsplit("/", 1)[-1]


def _tags_named(of) -> set[str]:
    """Every tag that a component names, wherever in it."""
    if isinstance(of, str):
        return {of[1:]} if of.startswith("#") else set()
    return {tag for part in (of.values() if isinstance(of, dict) else of if isinstance(of, list) else ()) for tag in _tags_named(part)}


def _who() -> str:
    """The function of a generator that asks."""
    frame = sys._getframe(1)
    while frame and (frame.f_code.co_filename.endswith("gen_tags.py") or frame.f_code.co_name in ("tagged", "tag", "<genexpr>", "<lambda>", "<listcomp>", "get", "__getitem__")):
        frame = frame.f_back
    return f"{frame.f_code.co_filename.rsplit('/mcgen/', 1)[-1]}:{frame.f_lineno} {frame.f_code.co_name}" if frame else "?"


class Asked(dict):
    """The tags of a registry as a generator is given them, flat or as their files have them: whichever it asks for by its name is noted down."""

    def __init__(self, registry: str, flat: dict[str, list]):
        super().__init__(flat)
        self.registry = registry

    def __getitem__(self, name: str) -> list:
        tags.note(self.registry, name.removeprefix("minecraft:"))
        return super().__getitem__(name)

    def get(self, name: str, default=None):
        if name in self:
            tags.note(self.registry, name.removeprefix("minecraft:"))
        return super().get(name, default)


tags = Tags()        # of the generation that runs


def begin() -> Tags:
    global tags
    tags = Tags()
    return tags
