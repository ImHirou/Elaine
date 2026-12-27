# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen code generation: .cache/mc/<version>/ -> src/proto/gen/v<protocol>/.

Emitted files (all deterministic; none is in git - their lock is, see "the lock" below):
  meta.hpp            version constants
  packet_ids.hpp      packet ids per state/direction, name tables
  registries.hpp      the registries a pack may add to: the numbers of the jar's entries (our order = sorted), which are network ids
                      where the registry is synchronized; registries.inc: each as proto/registries.cpp begins with it
  live_tables.inc     the tables that a data pack may change, defined (gen_live.py); live_by_entry.inc: those by an entry's number
  registry_data.bin   pre-serialized configuration `registry_data` packet bodies (known-pack form)
  blobs.hpp           #embed wrappers for the packet .bin files
  tags.bin            pre-serialized `update_tags` packet body; tags_not_told.bin: the tags of the other registries, alike
  blocks.hpp          default block state id per block, by name
  items.hpp           item id per item, by name; data component type ids
  dimension_types.hpp height / skylight per dimension type, in network id order
  chat_types.hpp      the translation and its arguments for each chat type, in network id order
  timelines.hpp       world clocks, timelines and their time markers; the overworld's sky light by time
  entities.hpp        entity type ids + tracking parameters, entity-data serializer / accessor ids, poses, the paintings' sizes
  block_data.hpp      HOT per-state tables (#embed of state_*.bin) + the light occlusion matrix
  state_*.bin         one table per file, indexed by block state id
  block_info.hpp      layout + flag bits of the cold tables
  block_tables.hpp    COLD per-block / per-item / collision-shape tables (include from one .cpp)
  recipes.hpp         crafting and cooking recipes (gen_game.py; include from one .cpp)
  update_recipes.bin  pre-serialized play `update_recipes` packet body (recipe property sets)
  recipe_book.hpp     the recipes by their numbers, and what a recipe book shows of each: recipe_book.bin (gen_recipe_book.py)
  static_ids.hpp      menu, block entity type and debug subscription ids, the sounds and particles the server sends
  command_data.hpp    what commands look up by name: argument type ids, block properties, item
                      names, which entities can be summoned (gen_commands.py; one .cpp includes it)
  lang.hpp            en_us.json's messages, for the console (gen_commands.py; one .cpp includes it)
  physics.hpp         what entity physics reads off a block state (collision shape kind, material)
                      and an entity type; collision shapes as grids of cells (gen_physics.py)
  attributes.hpp      entity attributes: the registry, each entity type's supplier, the modifiers the
                      game's code adds (gen_attributes.py)
  damage.hpp          damage types with their tags, and what an entity type says of being hurt: its sounds,
                      its air, the tags the hurt path asks about (gen_damage.py)
  experience.hpp      where experience comes from: what a mob that dies leaves, what a block that breaks
                      gives (gen_experience.py)
  mobs.hpp            what a mob's pathfinder reads: path types and what each costs an entity type, and a block
                      state's (state_path.bin, state_floor.bin) (gen_mobs.py)
  spawning.hpp        what natural spawning reads: the categories, an entity type's rule and what its classes say
                      of a place, what a biome spawns, and a block state's part (state_spawn.bin) (gen_spawning.py)
  trials.hpp          the configs a trial spawner may name (gen_trials.py)
  trades.hpp          what merchants sell, by set (gen_trades.py, by way of gen_mining's LootCompiler)
  loot_data.hpp       which of the jar's loot tables a block's and an entity type's are (gen_loot_data.py)
  vanilla_pack.hpp    the jar's own data pack as files (vanilla_pack.deflate), for who lays a world's packs over it
                      (gen_vanilla_pack.py)
  raids.hpp           a raid's waves and who comes with them, who leads, where raids and patrols can be (gen_raids.py)
  upgrade.hpp         what the jar's data fixes have as tables: templates of older versions (gen_upgrade.py)
  steps.hpp           what is heard of an entity type as it walks and swims (gen_steps.py)
  game_events.hpp     the game events: how far each is told, its frequency, what muffles it (gen_events.py)
  leashes.hpp         who can be put on a lead, and how it is led (gen_leashes.py)
  poi.hpp             points of interest: their types, sets of them, which a block state is (state_poi.bin) (gen_poi.py)
  stats.hpp           the statistics there are; triggers.hpp: the triggers of advancements (gen_stats.py)
  advancements.hpp    how many advancements there are; advancement_tables.hpp: what each is; advancements.bin: each as
                      update_advancements carries it (gen_advancements.py)
  criteria.hpp        what each criterion of an advancement asks, and what it is found by (gen_criteria.py)
  riding.hpp          who can sit on whom, and where: attachments, room, who steers, where one gets off (gen_riding.py)
  state_physics.bin   its per-state byte

Inputs beyond the jar itself: `mcgen.py reports` (ids, tags, item components), `mcgen.py blockdata`
(per-state light, fluid and shape properties) and `mcgen.py gamedata` (block classes and their
hooks, loot table names, crafting remainders). All are required: a server without block ids cannot
hold a world, and vanilla clients cannot join without tags.

"Body" means packet id + payload, i.e. everything after the frame length; the
server only has to frame (and maybe compress) these once at startup.
"""
from __future__ import annotations

import datetime
import hashlib
import json
import re
import struct
import sys
import zipfile
import zlib
from pathlib import Path

import gamedata
import worldgen
import gen_advancements
import check_criteria
import gen_attributes
import gen_combat
import gen_damage
import gen_effects
import gen_events
import gen_experience
import gen_trials
import gen_mobs
import gen_food
import gen_commands
import gen_criteria
import gen_game
import gen_leashes
import gen_live
import gen_loot_data
import gen_poi
import gen_mining
import gen_physics
import gen_raids
import gen_upgrade
import gen_recipe_book
import gen_riding
import gen_spawning
import gen_stats
import gen_steps
import gen_vanilla_pack
import gen_worldgen
import mcgen
from mcgen import ROOT, die, javap, jar_for, vdir, version_info

# ----------------------------------------------------------------------------- wire helpers


def nbt_of_json(v) -> bytes:
    """A JSON value as a nameless NBT tag (type, payload), the way JsonOps' values convert: a
    whole number an int (a long if it has to be), another a double, true and false bytes, a list
    of values that differ as ListTag.write wraps them."""
    import struct

    def mutf8(s: str) -> bytes:
        out = bytearray()
        for unit in struct.unpack(f"<{len(s.encode('utf-16-le')) // 2}H", s.encode("utf-16-le")):
            if 0 < unit < 0x80:
                out.append(unit)
            elif unit < 0x800:
                out += bytes((0xC0 | unit >> 6, 0x80 | unit & 0x3F))
            else:
                out += bytes((0xE0 | unit >> 12, 0x80 | unit >> 6 & 0x3F, 0x80 | unit & 0x3F))
        return struct.pack(">H", len(out)) + bytes(out)

    if isinstance(v, bool):
        return bytes((1, int(v)))
    if isinstance(v, int):
        return b"\x03" + struct.pack(">i", v) if -2**31 <= v < 2**31 else b"\x04" + struct.pack(">q", v)
    if isinstance(v, float):
        return b"\x06" + struct.pack(">d", v)
    if isinstance(v, str):
        return b"\x08" + mutf8(v)
    if isinstance(v, list):
        tags = [nbt_of_json(x) for x in v]
        kinds = {t[0] for t in tags}
        if len(kinds) <= 1:
            return bytes((9, kinds.pop() if kinds else 0)) + struct.pack(">i", len(tags)) + b"".join(t[1:] for t in tags)
        wrapped = [t[1:] if t[0] == 10 else t[:1] + b"\x00\x00" + t[1:] + b"\x00" for t in tags]
        return bytes((9, 10)) + struct.pack(">i", len(tags)) + b"".join(wrapped)
    if isinstance(v, dict):
        return b"\x0a" + b"".join(t[:1] + mutf8(k) + t[1:] for k, x in v.items() for t in [nbt_of_json(x)]) + b"\x00"
    die(f"a JSON value that is no tag: {v!r}")


def varint(n: int) -> bytes:
    n &= 0xFFFFFFFF
    out = bytearray()
    while True:
        b = n & 0x7F
        n >>= 7
        if n:
            out.append(b | 0x80)
        else:
            out.append(b)
            return bytes(out)


def mc_str(s: str) -> bytes:
    raw = s.encode("utf-8")
    return varint(len(raw)) + raw


def ident(name: str) -> str:
    """'minecraft:debug/block_value' -> 'kDebugBlockValue'."""
    name = name.split(":", 1)[-1]
    parts = [p for p in re.split(r"[^0-9a-zA-Z]+", name) if p]
    return "k" + "".join(p[:1].upper() + p[1:] for p in parts)


def ns_ident(path: str) -> str:
    """'worldgen/biome' -> 'worldgen_biome' (namespace name)."""
    return re.sub(r"[^0-9a-z]+", "_", path.lower()).strip("_")


HEADER = "// GENERATED by tools/mcgen (Minecraft {id}, protocol {proto}). Do not edit; run `mcgen.py generate`.\n#pragma once\n"


# ----------------------------------------------------------------------------- inputs

def load_packets(version: str) -> tuple[dict, str]:
    d = vdir(version)
    official = d / "reports" / "packets.json"
    static = d / "static" / "packets.json"
    if official.exists():
        pk = json.loads(official.read_text())
        if static.exists() and json.loads(static.read_text()) != pk:
            die("static packets.json disagrees with Mojang's report - the static extractor needs fixing")
        return pk, "reports"
    if not static.exists():
        die("no packets.json - run: mcgen.py packets   (or: mcgen.py reports)")
    return json.loads(static.read_text()), "static"


def registry_lists(version: str) -> dict[str, list[str]]:
    """RegistryDataLoader's lists of registries by their paths ('worldgen/biome', ...), each in its order: WORLD_REGISTRIES and
    DIMENSION_REGISTRIES (what a pack adds to before a world is opened), SYNCHRONIZED_REGISTRIES (what a client is told of)."""
    text = javap(version, ["net.minecraft.resources.RegistryDataLoader"])
    groups: dict[str, list[str]] = {}
    cur: list[str] = []
    in_clinit = False
    for line in text.splitlines():
        if line.startswith("  static {}"):
            in_clinit = True
            continue
        if not in_clinit:
            continue
        m = re.search(r"getstatic .*Field net/minecraft/core/registries/Registries\.(\w+):", line)
        if m:
            cur.append(m.group(1))
            continue
        m = re.search(r"putstatic .*Field (\w+):", line)
        if m:
            groups[m.group(1)] = cur
            cur = []
    lists = {name: groups.get(name) for name in ("WORLD_REGISTRIES", "DIMENSION_REGISTRIES", "SYNCHRONIZED_REGISTRIES")}
    for name, fields in lists.items():
        if not fields:
            die(f"could not locate RegistryDataLoader.{name}")

    paths: dict[str, str] = {}
    pending = None
    for line in javap(version, ["net.minecraft.core.registries.Registries"]).splitlines():
        m = re.search(r"\d+: ldc(?:_w)?\s+#\d+\s+// String (\S+)", line)
        if m:
            pending = m.group(1)
            continue
        m = re.search(r"putstatic .*Field (\w+):Lnet/minecraft/resources/ResourceKey;", line)
        if m and pending:
            paths[m.group(1)] = pending
            pending = None
    missing = [f for fields in lists.values() for f in fields if f not in paths]
    if missing:
        die(f"unresolved registry keys: {missing}")
    return {name: [paths[f] for f in fields] for name, fields in lists.items()}


class VanillaData:
    """Read-only view of the vanilla datapack inside the server jar."""

    def __init__(self, version: str):
        self.zip = zipfile.ZipFile(jar_for(version, client=False))
        self.names = [n for n in self.zip.namelist() if n.startswith("data/minecraft/") and n.endswith(".json")]

    def entries(self, registry_path: str) -> list[str]:
        prefix = f"data/minecraft/{registry_path}/"
        return sorted(f"minecraft:{n[len(prefix):-5]}" for n in self.names if n.startswith(prefix))

    def tag_dirs(self) -> list[str]:
        """Registry paths that have tags, longest-first so 'worldgen/biome' wins over 'worldgen'."""
        return sorted({n[len("data/minecraft/tags/"):].rsplit("/", 1)[0] for n in self.names
                       if n.startswith("data/minecraft/tags/")}, key=lambda p: (-len(p), p))

    def tags(self, registry_path: str) -> dict[str, list]:
        prefix = f"data/minecraft/tags/{registry_path}/"
        return {f"minecraft:{n[len(prefix):-5]}": json.loads(self.zip.read(n))["values"]
                for n in self.names if n.startswith(prefix)}


def with_ns(name: str) -> str:
    return name if ":" in name else f"minecraft:{name}"


def flatten_tags(raw: dict[str, list], ids: dict[str, int], where: str) -> dict[str, list[int]]:
    """Resolve '#tag' references and names -> protocol ids (order-preserving, de-duplicated)."""
    done: dict[str, list[int]] = {}
    visiting: set[str] = set()

    def resolve(tag: str) -> list[int]:
        if tag in done:
            return done[tag]
        if tag in visiting:
            die(f"{where}: tag cycle through {tag}")
        visiting.add(tag)
        out: dict[int, None] = {}
        for v in raw[tag]:
            required = True
            if isinstance(v, dict):
                required = v.get("required", True)
                v = v["id"]
            if v.startswith("#"):
                ref = with_ns(v[1:])
                if ref not in raw:
                    if required:
                        die(f"{where}: {tag} references missing tag {ref}")
                    continue
                for i in resolve(ref):
                    out[i] = None
            else:
                name = with_ns(v)
                if name not in ids:
                    if required:
                        die(f"{where}: {tag} references unknown entry {name}")
                    continue
                out[ids[name]] = None
        visiting.discard(tag)
        done[tag] = list(out)
        return done[tag]

    for t in sorted(raw):
        resolve(t)
    return done


# ----------------------------------------------------------------------------- emitters

def _pack_format(major: int, minor: int) -> str:
    """PackFormat.toString: "major.minor", or "major.*" for a minor of Integer.MAX_VALUE."""
    return f"{major}.*" if minor == 2147483647 else f"{major}.{minor}"


def emit_meta(v: dict) -> str:
    # What DetectedVersion.createFromJson reads of version.json, for /version: the series is "main" when it is not
    # named, and the build time is a ZonedDateTime made an instant (Date.from), kept here as seconds since 1970.
    packs = v["pack_version"]
    built = datetime.datetime.fromisoformat(v["build_time"])
    if built.tzinfo is None:
        die(f"version.json: build_time {v['build_time']!r} names no zone (ZonedDateTime.parse would refuse it)")
    return HEADER.format(id=v["id"], proto=v["protocol_version"]) + f"""
#include <string_view>

namespace proto::gen {{

inline constexpr int kProtocolVersion = {v['protocol_version']};
inline constexpr int kWorldVersion = {v['world_version']};
inline constexpr std::string_view kVersionName = "{v['id']}";

// The rest of version.json, as WorldVersion holds it (VersionCommand prints it): the name, the data version's series,
// PackFormat.toString of the two pack versions, when it was built (seconds since 1970) and whether it is stable.
inline constexpr std::string_view kVersionDisplayName = "{v['name']}";
inline constexpr std::string_view kVersionSeries = "{v.get('series_id', 'main')}";
inline constexpr std::string_view kResourcePackVersion = "{_pack_format(packs['resource_major'], packs['resource_minor'])}";
inline constexpr std::string_view kDataPackVersion = "{_pack_format(packs['data_major'], packs['data_minor'])}";
inline constexpr long long kBuildTime = {int(built.timestamp())};
inline constexpr bool kVersionStable = {'true' if v['stable'] else 'false'};

}}  // namespace proto::gen
"""


def emit_packet_ids(v: dict, packets: dict) -> str:
    out = [HEADER.format(id=v["id"], proto=v["protocol_version"]), "\n#include <string_view>\n\n"
           "// ids::<state>::cb = clientbound (we send), ids::<state>::sb = serverbound (we receive).\n"
           "namespace proto::gen::ids {\n"]
    for state in ("handshake", "status", "login", "configuration", "play"):
        out.append(f"\nnamespace {state} {{\n")
        for direction, short in (("clientbound", "cb"), ("serverbound", "sb")):
            table = packets.get(state, {}).get(direction)
            if not table:
                continue
            ordered = sorted(table.items(), key=lambda kv: kv[1]["protocol_id"])
            if [e["protocol_id"] for _, e in ordered] != list(range(len(ordered))):
                die(f"{state}/{direction}: packet ids are not dense")
            out.append(f"namespace {short} {{\n")
            for name, e in ordered:
                out.append(f"inline constexpr unsigned {ident(name)} = 0x{e['protocol_id']:02X};\n")
            out.append(f"inline constexpr unsigned kCount = {len(ordered)};\n")
            out.append("inline constexpr std::string_view kNames[kCount] = {\n")
            out.extend(f'    "{name.split(":", 1)[1]}",\n' for name, _ in ordered)
            out.append(f"}};\n}}  // namespace {short}\n")
        out.append(f"}}  // namespace {state}\n")
    out.append("\n}  // namespace proto::gen::ids\n")
    return "".join(out)


DIMENSIONS = ["minecraft:overworld", "minecraft:the_nether", "minecraft:the_end"]  # server/dimensions.hpp


def emit_registries(v: dict, regs: list[tuple[str, list[str]]], added_to: list[tuple[str, int]]) -> dict[str, str]:
    """registries.hpp and registries.inc. `regs`: those that are synchronized, with their entries; `added_to`: every registry that a
    pack may add to and how many entries the jar has of it, in vanilla's order - a registry's place there is its kRegistry."""
    told = {path for path, _ in regs}
    # (No file of the jar's says a dimension: the three are the world's own - WorldPresets -, in the order this server has them in.)
    entries_of = dict(regs) | {"dimension": DIMENSIONS}
    if missing := [p for p in entries_of if p not in dict(added_to)]:
        die(f"synchronized registries that no pack adds to: {missing}")
    out = [HEADER.format(id=v["id"], proto=v["protocol_version"]), """
#include <span>
#include <string_view>

#include "proto/registries.hpp"

// The registries that a data pack may add to (RegistryDataLoader.WORLD_REGISTRIES, DIMENSION_REGISTRIES). The constants are the
// jar's entries, whose numbers never change; what packs added comes behind them, and how many there are in this run is count()
// (proto/registries.hpp). The numbers of a synchronized one are a client's: the server chooses the order by the order of entries in
// registry_data; ours is sorted by name and baked into registry_data.bin. Of the others the names are the jar's files'
// (server/packs/own.hpp), in the same order, and there is no constant here.
namespace proto::gen::reg {
"""]
    rows = []
    for index, (path, count) in enumerate(added_to):
        entries = entries_of.get(path)
        count = len(entries) if entries is not None else count
        ns = ns_ident(path)
        out.append(f'\nnamespace {ns} {{  // minecraft:{path}\n')
        out.append(f'inline constexpr std::string_view kKey = "minecraft:{path}";\n')
        out.append(f"inline constexpr unsigned kRegistry = {index};\n")
        seen: dict[str, str] = {}
        for i, e in enumerate(entries or []):
            name = ident(e)
            if name in seen or name in ("kKey", "kCount", "kNames", "kRegistry"):
                die(f"registry {path}: identifier clash {e} vs {seen.get(name)}")
            seen[name] = e
            out.append(f"inline constexpr unsigned {name} = {i};\n")
        out.append(f"inline constexpr unsigned kCount = {count};\n")
        if entries:
            out.append("inline constexpr std::string_view kNames[kCount] = {\n")
            out.extend(f'    "{e}",\n' for e in entries)
            out.append("};\n")
        out.append("inline unsigned count() { return registries[kRegistry].count; }\n"
                   "inline bool has(unsigned number) { return reg::has(registries[kRegistry], number); }\n"
                   "inline std::span<const std::string_view> names() { return registries[kRegistry].all(); }\n")
        out.append(f"}}  // namespace {ns}\n")
        rows.append(f"    {{{ns}::kKey, {'true' if path in told else 'false'}, {f'{ns}::kNames' if entries else 'nullptr'}, {count}, {count}, {count}, {count}}},\n")
    out.append(f"\ninline constexpr unsigned kRegistries = {len(added_to)};\n")
    out.append("\n}  // namespace proto::gen::reg\n")
    inc = HEADER.format(id=v["id"], proto=v["protocol_version"]).replace("#pragma once\n", "") + (
        "// The registries as the jar has them, by their kRegistry: key, names, count, and three times how many are the jar's (jar, sure,\n"
        "// kept: proto/registries.hpp). For proto/registries.cpp.\n") + "".join(rows)
    return {"registries.hpp": "".join(out), "registries.inc": inc}


def registry_data_blob(packets: dict, regs: list[tuple[str, list[str]]]) -> bytes:
    """[varint count] then per packet [varint body_len][body]; body = id + payload."""
    pid = packets["configuration"]["clientbound"]["minecraft:registry_data"]["protocol_id"]
    blob = bytearray(varint(len(regs)))
    for path, entries in regs:
        body = bytearray(varint(pid))
        body += mc_str(f"minecraft:{path}")
        body += varint(len(entries))
        for e in entries:
            body += mc_str(e)
            body += b"\x00"  # no inline NBT: the client takes the entry from known pack minecraft:core
        blob += varint(len(body)) + body
    return bytes(blob)


def tags_blob(packets: dict, tag_tables: list[tuple[str, dict[str, list[int]]]]) -> bytes:
    """One update_tags packet body (id + payload). Empty when there is nothing to send."""
    if not tag_tables:
        return b""
    pid = packets["configuration"]["clientbound"]["minecraft:update_tags"]["protocol_id"]
    return varint(pid) + tag_table(tag_tables)


def tag_table(tag_tables: list[tuple[str, dict[str, list[int]]]]) -> bytes:
    """Registries with their tags, as update_tags has them behind its id."""
    body = bytearray(varint(len(tag_tables)))
    for key, tags in tag_tables:
        body += mc_str(key)
        body += varint(len(tags))
        for name in sorted(tags):
            body += mc_str(name)
            body += varint(len(tags[name]))
            for i in tags[name]:
                body += varint(i)
    return bytes(body)


def emit_blobs(v: dict) -> str:
    return HEADER.format(id=v["id"], proto=v["protocol_version"]) + """
#include "meta.hpp"

// Pre-serialized packet bodies, embedded into the binary. Include from exactly one .cpp.
namespace proto::gen {

// [varint n] then n x ([varint body_len][body]); body = packet id + payload of one registry_data.
inline constexpr unsigned char kRegistryDataBlob[] = {
#embed "registry_data.bin"
};

// One update_tags packet body (packet id + payload).
inline constexpr unsigned char kTagsBlob[] = {
#embed "tags.bin"
};

// One play update_recipes packet body (packet id + payload): the recipe property sets.
inline constexpr unsigned char kUpdateRecipesBlob[] = {
#embed "update_recipes.bin"
};

// The tags of the registries that no client is told of (structures, trades...): as kTagsBlob, without the packet id.
inline constexpr unsigned char kTagsNotToldBlob[] = {
#embed "tags_not_told.bin"
};

// The default components of every item, as tags: per item [varint n], n x ([varint component]
// [varint length][a nameless tag]).
inline constexpr unsigned char kItemDefaultsBlob[] = {
#embed "item_defaults.bin"
};

}  // namespace proto::gen
"""


def emit_blocks(v: dict, blocks: dict) -> str:
    out = [HEADER.format(id=v["id"], proto=v["protocol_version"]),
           "\n// Default block state id per block (from Mojang's blocks.json).\n"
           "namespace proto::gen::block {\n\n"]
    rows = []
    total = 0
    for name, b in blocks.items():
        default = next((s["id"] for s in b["states"] if s.get("default")), b["states"][0]["id"])
        rows.append((default, name))
        total += len(b["states"])
    for default, name in sorted(rows):
        out.append(f"inline constexpr unsigned {ident(name)} = {default};\n")
    out.append(f"\ninline constexpr unsigned kStateCount = {total};\n")
    out.append("\n}  // namespace proto::gen::block\n")
    return "".join(out)


# ----------------------------------------------------------------------------- block / item tables

# proto::gen::state::kFlags bits. Everything a per-block scan (section counters, heightmaps) asks.
STATE_FLAGS = [
    ("kIsAir", "BlockState.isAir(): excluded from a section's non-empty count"),
    ("kHasFluid", "getFluidState() is not empty (water, lava, waterlogged states): the section's fluid count"),
    ("kMotionBlocking", "Heightmap MOTION_BLOCKING: #blocks_motion_in_heightmap or has a fluid"),
    ("kMotionBlockingNoLeaves", "Heightmap MOTION_BLOCKING_NO_LEAVES: #blocks_motion_in_heightmap_no_leaves or has a fluid"),
    ("kReplaceable", "BlockState.canBeReplaced(): placing a block here overwrites it"),
    ("kRandomTicks", "isRandomlyTicking()"),
    ("kBlockEntity", "hasBlockEntity()"),
    ("kRedstoneConductor", "isRedstoneConductor(): a chest with this on top does not open"),
]

# proto::gen::BlockInfo::flags. kPlace* is how BlockItem.place() picks the state; a block is given a
# placement kind only when every hook vanilla runs for it is one the server implements (see
# placement_kind below) - everything else stays kPlaceNone until its behaviour is written.
BLOCK_FLAGS = [
    ("kPlaceMask", 0x3F, "placement kind, one of:"),
    ("kPlaceNone", 0, "not placeable yet: the block or its item has behaviour that is not implemented"),
    ("kPlaceDefault", 1, "Block.getStateForPlacement(): the default state"),
    ("kPlaceAxis", 2, "RotatedPillarBlock: axis = clicked face's axis; alt = states for x, y, z"),
    ("kPlaceSnowy", 3, "SnowyBlock: snowy = block above is in #snow; alt = states for false, true"),
    ("kPlaceChest", 4, "ChestBlock: faces the player, joins a single chest beside it (props::chest); alt = the sounds of "
                       "its lid, open and close, and for a waxed copper chest the first state of the block it is without the wax"),
    ("kPlaceFacing", 5, "AbstractFurnaceBlock: `facing` = opposite of the player's horizontal direction (props::furnace)"),
    ("kPlaceTorch", 6, "StandingAndWallBlockItem: standing, or on the first wall the player looks at that holds it; "
                       "alt = the standing block's state, the wall block's first state (facing north, south, west, east)"),
    ("kPlaceCluster", 7, "AmethystClusterBlock: `facing` = the clicked face, waterlogged in water (props::amethyst_cluster)"),
    ("kPlaceLamp", 8, "RedstoneLampBlock: lit while a signal arrives (props::redstone_lamp)"),
    ("kPlaceConcretePowder", 9, "ConcretePowderBlock: its concrete (alt[0]) when it is placed in or against water"),
    ("kPlaceSlab", 10, "SlabBlock: the half that was clicked, or the other half of the slab that is there (props::slab)"),
    ("kPlaceStairs", 11, "StairBlock: away from the player, the clicked half, the corner its neighbours make (props::stairs)"),
    ("kPlaceCross", 12, "FenceBlock / IronBarsBlock: an arm to each side that takes one (props::cross)"),
    ("kPlaceWall", 13, "WallBlock: sides low or tall by what stands on it, a post where it needs one (props::wall)"),
    ("kPlaceHorizontal", 14, "GlazedTerracottaBlock: `facing` = opposite of the player's horizontal direction (props::horizontal)"),
    ("kPlaceChain", 15, "ChainBlock: axis = clicked face's axis, waterlogged in water (props::chain)"),
    ("kPlaceLantern", 16, "LanternBlock: hanging or standing by where the player looks and what holds it (props::lantern)"),
    ("kPlaceEndRod", 17, "EndRodBlock: `facing` = the clicked face, turned round on a rod that points the same way (props::end_rod)"),
    ("kPlaceWaterlogged", 18, "the default state, waterlogged in water (props::waterlogged)"),
    ("kPlaceMushroom", 19, "HugeMushroomBlock: a side is skin unless more of the same block is there (props::mushroom)"),
    ("kPlaceBarrel", 20, "BarrelBlock: `facing` = opposite of the direction the player looks along most (props::barrel)"),
    ("kPlaceSegment", 21, "SegmentableBlock (petals, leaf litter): one more onto the block of it that is there, else one "
                          "that faces the player (props::flower_bed)"),
    ("kPlaceSign", 22, "a sign's StandingAndWallBlockItem: standing, turned to the player, or on the first wall the player "
                       "looks at that holds it; alt = the standing block's default state, the wall block's first state"),
    ("kPlaceHangingSign", 23, "HangingSignItem: under what holds it when the player looks up, else between two walls; "
                              "alt = the ceiling block's default state, the wall block's first state"),
    ("kPlaceGate", 24, "FenceGateBlock: the way the player looks, low between walls, open under a signal (props::gate)"),
    ("kPlaceTrapdoor", 25, "TrapDoorBlock: on the face or the half that was clicked, open under a signal (props::trapdoor)"),
    ("kPlaceDoor", 26, "DoorBlock: the lower half, the way the player looks, hinged by what stands beside it "
                       "(props::door); the upper half follows (setPlacedBy)"),
    ("kPlaceDoublePlant", 27, "DoublePlantBlock: the lower half where the block above gives way; the upper half follows"),
    ("kPlaceDripleaf", 28, "SmallDripleafBlock: the same, turned to the player and wet in water (props::small_dripleaf)"),
    ("kPlaceBed", 29, "AbstractBedBlock: the foot, the way the player looks, where the block beyond it gives way "
                      "(props::bed); the head follows (setPlacedBy)"),
    ("kPlaceFarmland", 30, "FarmlandBlock: its base block (alt[0]: dirt) where farmland cannot stay"),
    ("kPlaceGrowing", 31, "GrowingPlantBlock: the body where more of the plant is ahead of it, else the head, of an age that "
                          "is drawn (kelp: in water that fills its place)"),
    ("kPlaceCocoa", 32, "CocoaBlock: on the first side the player looks at that holds it (props::cocoa)"),
    ("kPlaceVine", 33, "VineBlock: one more face onto the vine that is there, or the first the player looks at that holds one"),
    ("kPlaceBamboo", 34, "BambooStalkBlock: the shoot on the ground, a stalk on a shoot or a stalk, as thick as the one beside it"),
    ("kPlaceChorusPlant", 35, "ChorusPlantBlock: an arm to every side that takes one (props::chorus_plant)"),
    ("kPlaceLeaves", 36, "LeavesBlock: persistent, wet in water, as far from a log as what is around it says (props::leaves)"),
    ("kPlacePropagule", 37, "MangrovePropaguleBlock: standing, of the last age, wet in water (props::propagule)"),
    ("kPlaceCoralBlock", 38, "CoralBlock: the default state - and a tick to die at, where no water touches it"),
    ("kPlaceCoral", 39, "BaseCoralPlantTypeBlock, ConduitBlock: wet in water that fills its place (props::waterlogged)"),
    ("kPlaceCoralFan", 40, "a coral fan's StandingAndWallBlockItem: standing, or on the first wall the player looks at that "
                           "holds it, wet in water that fills its place; alt = the standing block's first state, the wall block's"),
    ("kPlaceSeagrass", 41, "SeagrassBlock: only in water that fills its place"),
    ("kPlaceSeaPickle", 42, "SeaPickleBlock: one more onto the pickles that are there, else one, wet in a source of water "
                            "(props::sea_pickle)"),
    ("kSnowTag", 0x40, "member of #minecraft:snow (makes the SnowyBlock below it snowy)"),
    ("kPlaceLadder", 43, "LadderBlock: on the first wall its placer looks at that holds it, wet in water (props::ladder)"),
    ("kPlaceSnowLayer", 44, "SnowLayerBlock: one more layer onto the ones that are there, else one (props::snow)"),
    ("kPlaceMultiface", 45, "MultifaceBlock: one more face onto the block of it that is there, the first its placer looks at "
                            "that holds one (props::multiface)"),
    ("kPlaceMossyCarpet", 46, "MossyCarpetBlock: the base, and a low side against every whole face (props::mossy_carpet)"),
    ("kPlaceScaffolding", 47, "ScaffoldingBlock: as far from what holds it as it is, wet in water (props::scaffolding)"),
    ("kPlaceEndPortalFrame", 48, "EndPortalFrameBlock: turned to who places it, no eye (props::end_portal_frame)"),
    ("kPlaceWet", 49, "the default state, and wet in a source of water (BlockInfo::wet_stride)"),
    ("kPlaceCandle", 50, "CandleBlock: one more onto the candles that are there, else one, wet in a source of water "
                         "(props::candle)"),
    ("kPlaceRedstone", 51, "a block of redstone whose class says how it is placed: dust by what is around it, a repeater turned "
                           "to its placer, a lever on the face it is put on... (Game::redstone_for_placement, by the block's kind)"),
    ("kPlaceRedstoneTorch", 52, "the redstone torch's StandingAndWallBlockItem: as kPlaceTorch, of blocks that are lit or not"),
    ("kPlaceHead", 53, "a head's StandingAndWallBlockItem: standing, turned as its placer looks, or against the first block its "
                       "placer looks at that is in the way; powered under a signal; alt = the standing block's first state, the "
                       "wall block's (props::skull, props::wall_skull)"),
    ("kPlaceBanner", 54, "BannerItem: standing, turned to its placer, or on the first wall its placer looks at that holds it; "
                         "alt = the standing block's first state, the wall block's"),
    ("kPlaceShelfMushroom", 55, "ShelfMushroomBlock: on the first wall its placer looks at that holds it (props::shelf_mushroom)"),
    ("kPlaceTurtleEgg", 56, "TurtleEggBlock: one more onto the eggs that are there, else one (props::turtle_egg)"),
    ("kInteractive", 0x80, "overrides useItemOn/useWithoutItem: a click may be consumed by the block"),
    ("kGameMaster", 0x100, "GameMasterBlock: only operators may break it"),
    ("kCustomReplace", 0x200, "overrides canBeReplaced(state, context): kReplaceable alone does not decide"),
    ("kCustomClone", 0x400, "overrides getCloneItemStack: \"pick block\" gives something other than a plain stack of its item"),
    ("kSettable", 0x800, "its class is ported and no item places it (a fluid's block): /setblock and /fill may set it"),
    ("kWindProof", 0x1000, "#blocks_wind_charge_explosions: a burst of wind does not get past it (SimpleExplosionDamageCalculator)"),
]

# proto::gen::state::kGrow: what farmland, what grows on it and a carved pumpkin ask of a state - tags of blocks.
GROW_FLAGS = [
    ("kGrowsCrops", "#grows_crops: as the ground around a crop, it makes it grow faster (CropBlock.getGrowthSpeed)"),
    ("kMaintainsFarmland", "#maintains_farmland: as the block on farmland, it keeps it from becoming dirt again"),
    ("kSupportsCrops", "#supports_crops: a crop stands on it (CropBlock.mayPlaceOn)"),
    ("kSupportsNetherWart", "#supports_nether_wart: nether wart stands on it (NetherWartBlock.mayPlaceOn)"),
    ("kSupportsStemFruit", "#supports_stem_fruit: a stem puts its fruit on it (StemBlock.randomTick)"),
    ("kCopperTag", "#copper: under a carved pumpkin it is a copper golem (CarvedPumpkinBlock)"),
    ("kSupportsChorus", "#supports_chorus_flower: a chorus flower and its plant stand on it (and #supports_chorus_plant: the same blocks)"),
    ("kMushroomGround", "#overrides_mushroom_light_requirement: a mushroom stands on it in any light (MushroomBlock.canSurvive)"),
]

# proto::gen::state::kHolds: what a state is to what grows on it, beside it or into it (server/blocks/growers.cpp) - a tag
# of blocks ("#name"), or a rule gen.py has a word for.
HOLD_FLAGS = [
    ("kSupportsSugarCane", "#supports_sugar_cane", "sugar cane stands on it (SugarCaneBlock.canSurvive)"),
    ("kWetsSugarCane", "wets_sugar_cane", "...where one of the four blocks beside that one is this: its fluid, or the block, "
                                          "is in #supports_sugar_cane_adjacently"),
    ("kSupportsCactus", "#supports_cactus", "a cactus stands on it (CactusBlock.canSurvive)"),
    ("kLiquid", "liquid", "BlockState.liquid(): no cactus stands under it"),
    ("kCannotSupportKelp", "#cannot_support_kelp", "kelp does not stand on it (KelpBlock.canAttachTo)"),
    ("kFullWater", "full_water", "its fluid is water that fills the block - a source, or falling: kelp is planted there"),
    ("kSupportsBamboo", "#supports_bamboo", "bamboo and its shoot stand on it"),
    ("kSupportsCocoa", "#supports_cocoa", "cocoa hangs on it (CocoaBlock.canSurvive)"),
]

# proto::gen::state::kTree: what a state is to a tree in the live world (server/blocks/trees.cpp) - rules as HOLD_FLAGS has them.
TREE_FLAGS = [
    ("kPreventsLeafDecay", "#prevents_nearby_leaf_decay", "leaves beside it are one away from a log (LeavesBlock.getOptionalDistanceAt)"),
    ("kHasDistance", "leaves", "...and it has leaves' `distance` itself: one more than it is further (props::leaves)"),
    ("kFlower", "#flowers", "near a sapling, the tree may come with a nest of bees (TreeGrower.hasFlowers)"),
    ("kHoldsPropagule", "#supports_hanging_mangrove_propagule", "a propagule hangs under it (MangrovePropaguleBlock.canSurvive)"),
    ("kLetsSkyDown", "sky_down", "BlockState.propagatesSkylightDown(): netherrack under it takes bone meal (NetherrackBlock)"),
]

# proto::gen::state::kHooks: which of the hooks a block change runs the state's block has - of a
# ported class; the others have none here, and a block of theirs that an imported world holds
# does nothing. One byte a state: what Level.setBlock asks of each of the twelve neighbours.
HOOK_FLAGS = [
    ("kHookShape", "updateShape", "BlockBehaviour.updateShape is its class's own"),
    ("kHookNeighbor", "neighborChanged", "...neighborChanged"),
    ("kHookPlace", "onPlace", "...onPlace"),
    ("kHookTick", "tick", "...tick: what a scheduled tick of it runs"),
    ("kFallThrough", None, "FallingBlock.isFree(): air, fire, a liquid, or replaceable - what stands on it falls"),
    ("kHookRemoved", "affectNeighborsAfterRemoval", "...affectNeighborsAfterRemoval: what the block that went tells"),
]
# proto::gen::state::kRedstone: what a state is to a signal (the rest is state::kSignalRow and kWireConnect).
REDSTONE_FLAGS = [
    ("kSignalSource", "BlockState.isSignalSource()"),
    ("kAnalogOutput", "hasAnalogOutputSignal(): a comparator reads it"),
    ("kDiode", "DiodeBlock.isDiode: a repeater or a comparator"),
    ("kRigidTop", "isFaceSturdy(UP, SupportType.RIGID) - Block.canSupportRigidBlock: a diode, a plate and a rail stand on it"),
    ("kBlocksHopper", "isCollisionShapeFullBlock and not in #does_not_block_hoppers: a hopper under it takes in no items"),
]
# proto::gen::state::kRandom: what a random tick does with the state, and what the state is to
# the random ticks of the blocks under it.
RANDOM_FLAGS = [
    ("kRandomTick", "isRandomlyTicking(), and the block's randomTick is ported"),
    ("kRandomAlways", "...and may act whatever stands around the block (copper weathers, amethyst buds)"),
    ("kSpreader", "SpreadingSnowyBlock (grass, mycelium): dies under what smothers it, spreads to soil"),
    ("kSoil", "the block a spreader spreads to and dies into (dirt)"),
    ("kSmothers", "as the block above a spreader: SpreadingSnowyBlock.canStayAlive is false"),
    ("kNoSpread", "as the block above soil: nothing spreads there (canPropagate: it smothers, or is water)"),
    ("kNylium", "NyliumBlock: turns into netherrack under what smothers it"),
    ("kSmothersNylium", "as the block above nylium: NyliumBlock.canBeNylium is false"),
]

# proto::gen::state::kConnect: what a state is to a fence, a pane or a wall beside it
# (FenceBlock.connectsTo, IronBarsBlock.attachsTo, WallBlock.connectsTo) - beyond its sturdy faces -
# and to what hangs under it.
CONNECT_FLAGS = [
    ("kConnectException", "Block.isExceptionForConnection: leaves, a barrier, a pumpkin, a melon, a shulker box - no arm for a whole face"),
    ("kConnectFence", "#fences"),
    ("kConnectWoodenFence", "#wooden_fences: a fence joins the fences that are wooden as it is, or not as it is not"),
    ("kConnectWall", "#walls"),
    ("kConnectBars", "an IronBarsBlock (bars, panes)"),
    ("kConnectGateNS", "a FenceGateBlock that joins what stands north or south of it (FenceGateBlock.connectsToDirection)"),
    ("kConnectGateWE", "...west or east of it"),
    ("kUnstableBottomCenter", "#unstable_bottom_center: nothing hangs from the middle of its underside (Block.canSupportCenter)"),
]
# proto::gen::state::kWallAbove: what a wall reads off the state on top of it (WallBlock.updateShape:
# the bottom face of its collision shape against WallBlock.TEST_SHAPES_WALL and TEST_SHAPE_POST).
WALL_ABOVE_FLAGS = [
    ("kCoversNorth", "the wall's north arm is covered: it is tall. This bit << (direction - kNorth) for south, west, east"),
    ("kCoversSouth", ""),
    ("kCoversWest", ""),
    ("kCoversEast", ""),
    ("kCoversPost", "...and its post: a straight wall raises one under it"),
    ("kPostOverride", "#wall_post_override: the same, whatever its shape (a torch, a sign)"),
    ("kWallPost", "a wall with a post of its own (`up`): the wall under it has one too"),
    ("kWallAboveMoves", "its shape lies elsewhere in its block from place to place: the bits are of kWallAboveMoved for where it is"),
]
# proto::gen::state::kFluidFacts: what a state is to a fluid that would flow into it (FlowingFluid).
FLUID_FACT_FLAGS = [
    ("kHoldsFluid", "FlowingFluid.canHoldAnyFluid: a LiquidBlockContainer, or in #washed_away_by_fluids - a fluid may flow here"),
    ("kFluidContainer", "a LiquidBlockContainer: a fluid that flows here is handed to the block (placeLiquid), which stays"),
    ("kTakesWater", "...and canPlaceLiquid says yes to a source of water, whoever asks: a SimpleWaterloggedBlock of a ported "
                    "class (a double slab says no; one of a class that is not ported is left as it is)"),
    ("kCreativeOnly", "BarrierBlock: it takes water, and gives it up, only at the hands of a player in creative mode"),
    ("kBlocksFlow", "#blocks_fluid_flow: a fluid beside it does not run off over its edge (FlowingFluid.getFlow)"),
    ("kIce", "an IceBlock: no side of it is a wall to a fluid that falls beside it (FlowingFluid.isSolidFace)"),
    ("kNeverReplaced", "its class says no to canBeReplaced(BlockState, Fluid) whatever it is (the end's portal and gateway); every "
                       "other state gives way to a bucket's fluid if it is replaceable or not solid"),
    ("kIsLiquid", "BlockBehaviour.Properties.liquid: the block of a fluid, a bubble column - what a bucket's fluid takes the place "
                "of without breaking it"),
]
# proto::gen::fluid::kFlags, by fluid state.
FLUID_STATE_FLAGS = [
    ("kIsSource", "FluidState.isSource()"),
    ("kIsFalling", "its FALLING property: the fluid came from above"),
    ("kInWater", "FluidState.is(FluidTags.WATER)"),
    ("kInLava", "FluidState.is(FluidTags.LAVA)"),
]
# Fluid.isSame: a fluid and its flowing kind are one family. proto::gen::fluid::kFamily, kFlowingOf, kSourceOf.
FLUID_FAMILIES = [("kWaterFamily", "minecraft:water", "minecraft:flowing_water"),
                  ("kLavaFamily", "minecraft:lava", "minecraft:flowing_lava")]

EXCEPTIONS_FOR_CONNECTION = ("minecraft:barrier", "minecraft:carved_pumpkin", "minecraft:jack_o_lantern", "minecraft:melon",
                             "minecraft:pumpkin")  # Block.isExceptionForConnection; and LeavesBlock, #shulker_boxes

ITEM_FLAGS = [
    ("kPlainBlockItem", 0x1, "the item class is exactly BlockItem (no place() override)"),
    ("kDoubleHigh", 0x2, "DoubleHighBlockItem: the block above is cleared - air, or water where water is - before its block is set"),
    ("kHasMaxDamage", 0x4, "default components hold MAX_DAMAGE"),
    ("kHasDamage", 0x8, "default components hold DAMAGE (always 0 there)"),
    ("kEquipRestricted", 0x10, "its EQUIPPABLE lists allowed_entities, and players are not among them"),
    ("kExplosionProof", 0x20, "its DAMAGE_RESISTANT covers explosions: as an item entity it survives them (the nether star)"),
    ("kStandingAndWall", 0x40, "StandingAndWallBlockItem: places its block standing, or the block's wall variant (a torch)"),
    ("kFireProof", 0x80, "its DAMAGE_RESISTANT covers fire and lava: as an item entity it does not burn (what is of netherite)"),
]

# net.minecraft.world.entity.EquipmentSlot, by serialized name -> ordinal. The ordinal is what
# set_equipment carries; emit_entities() reads the enum from the jar and checks this table.
EQUIPMENT_SLOTS = ["mainhand", "offhand", "feet", "legs", "chest", "head", "body", "saddle"]

# Hooks vanilla would run on placement / interaction / neighbour change that we do not simulate. A
# block overriding any of them is not placeable, so such a block can never be in the world and the
# server never has to guess what it would have done.
UNSIMULATED_HOOKS = ("onPlace", "neighborChanged", "affectNeighborsAfterRemoval", "tick", "useItemOn",
                     "useWithoutItem", "getFluidState", "canBeReplaced")
BASE_OF_HOOK = {"getStateForPlacement": "Block", "setPlacedBy": "Block", "playerWillDestroy": "Block"}


def hook_default(block: dict, hook: str) -> bool:
    return block["hooks"][hook] == BASE_OF_HOOK.get(hook, "BlockBehaviour")


def placement_kind(block: dict, item: dict | None, ported: tuple | None = None) -> int:
    """`ported`: (kind, placement, item class) from gen_game.PORTED_BLOCKS when the block's own class is one
    the server implements in full - then its hooks are simulated, whatever they are."""
    # (A block of a game master is placed only where its class is ported: GameMasterBlockItem asks the placer -
    # server/blocks/game_master.cpp.)
    if item is None or (block["game_master"] and not (ported and ported[1])):
        return 0
    if ported and ported[1]:
        if item["class"] not in ported[2]:
            die(f"{block['name']}: its item is a {item['class']}, the port of its class places it with a {' or a '.join(ported[2])}")
        return next(value for name, value, _ in BLOCK_FLAGS if name == ported[1])
    if item["class"] != "BlockItem" or block["entity_block"]:
        return 0
    if not all(hook_default(block, h) for h in UNSIMULATED_HOOKS + ("canSurvive", "setPlacedBy", "playerWillDestroy")):
        return 0
    how = block["hooks"]["getStateForPlacement"]
    shape = block["hooks"]["updateShape"]
    kind = 0
    if how == "Block" and shape == "BlockBehaviour":
        kind = 1
    elif how in ("RotatedPillarBlock", "InfestedRotatedPillarBlock") and shape == "BlockBehaviour" and "axis_states" in block:
        # (InfestedRotatedPillarBlock.getStateForPlacement is RotatedPillarBlock's, written again: the clicked face's axis.)
        kind = 2
    # A random tick nobody ported is a gap that has a name, never a silent one.
    if kind and not ported and not hook_default(block, "randomTick") and block["class"] not in gen_game.RANDOM_TICK_GAPS:
        die(f"{block['name']}: placeable by the general rule, but {block['hooks']['randomTick']}.randomTick is neither "
            "ported (gen_game.PORTED_BLOCKS) nor a known gap (RANDOM_TICK_GAPS)")
    return kind


def classes_declaring(version: str, classes: set[str], method: str) -> set[str]:
    """Which of `classes` declare `method` themselves (javap -p: static, nothing is executed)."""
    out: set[str] = set()
    current = None
    for line in mcgen.javap_text(version, ["-p"], sorted(classes)).splitlines():
        m = re.match(r"^(?:public |protected |private |abstract |final |static )*(?:class|interface|enum) ([\w.$]+)", line)
        if m:
            current = m.group(1)
        elif current and re.search(r"\b" + re.escape(method) + r"\(", line):
            out.add(current)
    return out


def blocks_with_custom_clone(version: str, block_classes: set[str]) -> set[str]:
    """The block classes (by the short name blockdata.json uses) that do not inherit
    BlockBehaviour.getCloneItemStack - `new ItemStack(asItem())` - unchanged."""
    base = "net.minecraft.world.level.block.state.BlockBehaviour"
    with zipfile.ZipFile(jar_for(version, client=False)) as z:
        names = [n[:-6].replace("/", ".") for n in z.namelist() if n.startswith("net/minecraft/world/level/block/") and n.endswith(".class")]
    full: dict[str, str] = {}
    for short in block_classes:
        found = [n for n in names if n.rsplit(".", 1)[1] == short]
        if len(found) != 1:
            die(f"block class {short}: {len(found)} classes of that name in the jar")
        full[short] = found[0]
    parents = class_parents(version, set(full.values()))
    declaring = classes_declaring(version, set(parents) | set(parents.values()) - {""}, "getCloneItemStack")
    if base not in declaring:
        die("BlockBehaviour.getCloneItemStack is gone: pick block works differently now, re-read handlePickItemFromBlock")
    out = set()
    for short, cls in full.items():
        while cls != base:
            if cls in declaring:
                out.add(short)
                break
            if cls not in parents or not parents[cls]:
                die(f"block class {short} does not descend from BlockBehaviour")
            cls = parents[cls]
    return out


def swing_animations(version: str) -> tuple[dict[str, int], str, int]:
    """SwingAnimationType by serialized name -> network id, and SwingAnimation.DEFAULT (type name,
    ticks): what an item's attack_animation component says when it says nothing."""
    types = {name: int(i) for i, name in re.findall(
        r"^\s+\w+ = new SwingAnimationType\(\"\w+\", \d+, (\d+), \"(\w+)\"\);$",
        pseudo_of(version, ["net.minecraft.world.item.SwingAnimationType"], r"static \{\}"), re.M)}
    m = re.search(r"^\s+DEFAULT = new SwingAnimation\(SwingAnimationType\.(\w+), (\d+)\);$",
                  pseudo_of(version, ["net.minecraft.world.item.component.SwingAnimation"], r"static \{\}"), re.M)
    if len(types) < 3 or not m or m.group(1).lower() not in types:
        die("SwingAnimationType / SwingAnimation.DEFAULT: could not read them from the jar")
    return types, m.group(1).lower(), int(m.group(2))


def u16s(values) -> bytes:
    out = bytearray()
    for x in values:
        if not 0 <= x <= 0xFFFF:
            die(f"value {x} does not fit the 16-bit state tables")
        out += x.to_bytes(2, "little")
    return bytes(out)


def cfloat(x: float) -> str:
    """Shortest literal that round-trips: 17 significant digits always do for a double."""
    r = repr(float(x))
    return r if ("." in r or "e" in r or "n" in r) else r + ".0"


def build_block_tables(v: dict, blocks: dict, data: dict, static_regs: dict, vanilla: "VanillaData", comp_dir: Path,
                       game: dict) -> dict:
    """Cross-check the three sources (blocks.json, registries.json, blockdata.json) and derive every
    table the C++ side embeds. Returns {file name: bytes | str}."""
    n = data["state_count"]
    st = data["states"]
    if data["version"] != v["id"]:
        die(f"blockdata.json is for {data['version']}, expected {v['id']} - run: mcgen.py blockdata")
    if data["directions"] != ["down", "up", "north", "south", "west", "east"]:
        die(f"unexpected Direction order {data['directions']}: the occlusion matrix is indexed by it")
    if n != sum(len(b["states"]) for b in blocks.values()) or n > 0x10000:
        die("state count mismatch between blocks.json and blockdata.json (or > 65536 states: widen the tables)")

    block_ids = {name: e["protocol_id"] for name, e in static_regs["minecraft:block"]["entries"].items()}
    item_ids = {name: e["protocol_id"] for name, e in static_regs["minecraft:item"]["entries"].items()}
    sound_ids = {name: e["protocol_id"] for name, e in static_regs["minecraft:sound_event"]["entries"].items()}
    fluid_ids = {name: e["protocol_id"] for name, e in static_regs["minecraft:fluid"]["entries"].items()}
    if data["fluids"] != sorted(fluid_ids, key=fluid_ids.get) or fluid_ids.get("minecraft:empty") != 0:
        die("fluid registry order differs between registries.json and blockdata.json")

    ext_blocks = sorted(data["blocks"], key=lambda b: b["id"])
    ext_items = {i["name"]: i for i in data["items"]}
    if [b["name"] for b in ext_blocks] != sorted(block_ids, key=block_ids.get):
        die("block registry differs between registries.json and blockdata.json")
    if {i["name"]: i["id"] for i in data["items"]} != item_ids:
        die("item registry differs between registries.json and blockdata.json")

    # State ids are handed out block by block in registry order; the tables rely on that.
    first: dict[str, int] = {}
    nxt = 0
    for b in ext_blocks:
        ids = sorted(s["id"] for s in blocks[b["name"]]["states"])
        if ids != list(range(nxt, nxt + len(ids))):
            die(f"{b['name']}: block state ids are not contiguous in registry order")
        default = next(s["id"] for s in blocks[b["name"]]["states"] if s.get("default"))
        if default != b["default_state"] or any(st["block"][i] != b["id"] for i in ids):
            die(f"{b['name']}: blocks.json and blockdata.json disagree")
        first[b["name"]] = nxt
        nxt += len(ids)

    block_tags = flatten_tags(vanilla.tags("block"), block_ids, "minecraft:block")

    def tagged(tag: str) -> set[int]:
        if f"minecraft:{tag}" not in block_tags:
            die(f"block tag #{tag} is missing: a heightmap/behaviour predicate moved, re-read it in the jar")
        return set(block_tags[f"minecraft:{tag}"])

    motion, motion_nl, snow = tagged("blocks_motion_in_heightmap"), tagged("blocks_motion_in_heightmap_no_leaves"), tagged("snow")

    # ---- per-state tables
    bit = {name: 1 << i for i, (name, _) in enumerate(STATE_FLAGS)}
    if len(STATE_FLAGS) > 8:
        die("more than 8 state flags: kFlags is one byte per state")
    conductor = game["states"]["columns"]["redstone_conductor"]
    if game["states"]["state_count"] != n or len(conductor) != n or game["states"]["columns"]["block"] != st["block"]:
        die("gamedata/states.json does not describe the same block states as blockdata.json - run: mcgen.py gamedata")
    flags = bytearray(n)
    light = bytearray(n)
    for i in range(n):
        blk = st["block"][i]
        fluid = st["fluid"][i] != 0
        f = 0
        f |= bit["kIsAir"] if st["air"][i] else 0
        f |= bit["kHasFluid"] if fluid else 0
        f |= bit["kMotionBlocking"] if (blk in motion or fluid) else 0
        f |= bit["kMotionBlockingNoLeaves"] if (blk in motion_nl or fluid) else 0
        f |= bit["kReplaceable"] if st["replaceable"][i] else 0
        f |= bit["kRandomTicks"] if st["randomly_ticking"][i] else 0
        f |= bit["kBlockEntity"] if st["has_block_entity"][i] else 0
        f |= bit["kRedstoneConductor"] if conductor[i] else 0
        flags[i] = f
        if not (0 <= st["emission"][i] <= 15 and 0 <= st["dampening"][i] <= 15):
            die(f"state {i}: light values out of nibble range")
        light[i] = st["emission"][i] << 4 | st["dampening"][i]
        if st["air"][i] and (st["dampening"][i] or st["emission"][i] or st["occlusion_tuple"][i] or fluid):
            die(f"state {i}: an air state with light properties breaks the uniform-air shortcuts")
        # world::light_differs() reads "uses its shape for light occlusion" off the tuple id. That is
        # only the same thing while every such state really has an occluding face.
        if bool(st["use_shape_for_light_occlusion"][i]) != (st["occlusion_tuple"][i] != 0):
            die(f"state {i}: useShapeForLightOcclusion without an occlusion shape - give it its own flag bit")

    tuples = data["occlusion_tuples"]
    occ = data["face_occludes"]
    if len(tuples) > 64 or tuples[0] != [0] * 6:
        die(f"{len(tuples)} occlusion tuples: kOccludes packs one row per u64, widen it")
    opposite = [1, 0, 3, 2, 5, 4]
    # kOccludes[a][d] bit b: light leaving a block of tuple a in direction d is stopped by the pair of
    # touching faces when it enters a block of tuple b (LightEngine.shapeOccludes).
    matrix = [[sum(1 << b for b in range(len(tuples)) if occ[tuples[a][d]][tuples[b][opposite[d]]] == "1")
               for d in range(6)] for a in range(len(tuples))]

    # ---- what a block change, a scheduled tick and a random tick ask of a state
    ported_of = {}
    for b in ext_blocks:
        gb = game["blocks"].get(b["name"])
        if gb is None or gb["id"] != b["id"]:
            die(f"{b['name']}: gamedata/blocks.json is from another version - run: mcgen.py gamedata")
        ported_of[b["name"]] = gen_game.ported_block(gb)
    hbit = {name: 1 << i for i, (name, _, _) in enumerate(HOOK_FLAGS)}
    rbit = {name: 1 << i for i, (name, _) in enumerate(RANDOM_FLAGS)}
    if len(HOOK_FLAGS) > 8 or len(RANDOM_FLAGS) > 8:
        die("kHooks and kRandom are one byte per state")
    cols = game["states"]["columns"]
    fire = tagged("fire")
    fluid_tags = flatten_tags(vanilla.tags("fluid"), fluid_ids, "minecraft:fluid")
    if "minecraft:water" not in fluid_tags:
        die("fluid tag #water is missing: SpreadingSnowyBlock.canPropagate asks it")
    water = set(fluid_tags["minecraft:water"])
    fluid_states = game["fluids"]["states"]
    if [f["id"] for f in fluid_states] != list(range(len(fluid_states))) or len(cols["fluid_state"]) != n:
        die("gamedata/fluids.json: fluid states are not listed by id")
    snow_one = next(s["id"] for s in blocks["minecraft:snow"]["states"] if s["properties"] == {"layers": "1"})
    soil: set[int] = set()
    for b in ext_blocks:
        gb = game["blocks"][b["name"]]
        if (ported_of[b["name"]] or (None,))[0] == "kSpreading":
            base = gb["fields"].get("baseBlock")
            if base != "minecraft:dirt":
                die(f"{b['name']}: spreads to {base}; the port and its tables take one soil for every spreader")
            soil.add(block_ids[base])
    up = 1  # Direction.UP
    hooks = bytearray(n)
    random_ticks = bytearray(n)
    for i in range(n):
        b = ext_blocks[st["block"][i]]
        ported = ported_of[b["name"]]
        kind = ported[0] if ported else "kPlain"
        gh = game["blocks"][b["name"]]["hooks"]
        h = 0
        if ported:
            for name, hook, _ in HOOK_FLAGS:
                if hook == "updateShape" and gh.get(hook) in gen_game.NO_SHAPE_HOOK and cols["fluid_state"][i] == 0:
                    continue   # (it asks for the water's tick and nothing else: nothing to do for a dry one)
                h |= hbit[name] if hook and hook in gh else 0
        # FallingBlock.isFree
        h |= hbit["kFallThrough"] if (st["air"][i] or b["id"] in fire or cols["liquid"][i] or st["replaceable"][i]) else 0
        hooks[i] = h
        r = 0
        weathers = bool(ported) and game["blocks"][b["name"]]["class"][0] in gen_game.WEATHERING_CLASSES
        if st["randomly_ticking"][i] and (kind in gen_game.RANDOM_TICK_KINDS or weathers):
            r |= rbit["kRandomTick"] | (rbit["kRandomAlways"] if kind in gen_game.RANDOM_TICK_ALWAYS or weathers else 0)
        elif st["randomly_ticking"][i] and ported and gh.get("randomTick") not in gen_game.RANDOM_TICK_GAPS:
            die(f"{b['name']}: its class is ported, {gh.get('randomTick')}.randomTick is not, and it is no known gap "
                "(gen_game.RANDOM_TICK_KINDS, RANDOM_TICK_GAPS)")
        if kind in ("kSpreading", "kNylium"):
            # LightEngine.getLightDampeningInto(this, above, UP, ...) is read below with an empty shape for `this`.
            if st["occlusion_tuple"][i] != 0 or not st["randomly_ticking"][i]:
                die(f"{b['name']}: a spreading block that uses its shape for light occlusion, or does not tick")
            r |= rbit["kSpreader"] if kind == "kSpreading" else rbit["kNylium"]
        r |= rbit["kSoil"] if b["id"] in soil else 0
        # As the block above: LightEngine.getLightDampeningInto(below, this, UP, this.getLightDampening()) -
        # 16 when the two faces together shut the light out, else its dampening - is 15 or more.
        dark = ((matrix[0][up] >> st["occlusion_tuple"][i]) & 1) or st["dampening"][i] >= 15
        fluid = fluid_states[cols["fluid_state"][i]]
        if fluid_ids[fluid["fluid"]] != st["fluid"][i]:
            die(f"state {i}: gamedata and blockdata disagree on its fluid")
        smothers = i != snow_one and (fluid["amount"] == 8 or dark)  # SpreadingSnowyBlock.canStayAlive, negated
        r |= rbit["kSmothers"] if smothers else 0
        r |= rbit["kNoSpread"] if (smothers or st["fluid"][i] in water) else 0  # canPropagate, negated
        r |= rbit["kSmothersNylium"] if dark else 0                              # NyliumBlock.canBeNylium, negated
        random_ticks[i] = r
    # ---- redstone: what a state gives of a signal, and what it is to dust beside it (gen_game.SIGNALS)
    for col in ("signal_source", "analog_output", "sturdy_rigid", "collision_full_block"):
        if len(cols.get(col, ())) != n:
            die(f"gamedata/states.json: no column {col} - run: mcgen.py gamedata")
    redbit = {name: 1 << i for i, (name, _) in enumerate(REDSTONE_FLAGS)}
    open_to_hoppers = tagged("does_not_block_hoppers")
    signal_rows: list[tuple[int, int]] = [(0, 0)]
    signal_row = bytearray(n)
    redstone = bytearray(n)
    wire_connect = bytearray(n)
    horizontal = ("north", "south", "west", "east")
    for b in ext_blocks:
        name = b["name"]
        gb = game["blocks"][name]
        gh = gb["hooks"]
        rule, dynamic = None, False
        if ported_of[name] and any(h in gh for h in ("isSignalSource", "ownSignal", "getSignal", "getDirectSignal")):
            key = (gh.get("ownSignal"), gh.get("getSignal"), gh.get("getDirectSignal"))
            if key not in gen_game.SIGNALS:
                die(f"{name}: its class is ported, and what it gives of a signal - ownSignal, getSignal, getDirectSignal of {key} - "
                    "is no row of gen_game.SIGNALS")
            rule = gen_game.SIGNALS[key]
            dynamic = rule is None or gb["class"][0] in gen_game.SIGNALS_DYNAMIC
        connects = gh.get("shouldRedstoneWireConnectTo")
        if connects and connects not in gen_game.WIRE_CONNECTS and ported_of[name]:
            die(f"{name}: {connects}.shouldRedstoneWireConnectTo is not read (gen_game.WIRE_CONNECTS)")
        for s in blocks[name]["states"]:
            i, props = s["id"], s.get("properties", {})
            f = (redbit["kSignalSource"] if cols["signal_source"][i] else 0) | (redbit["kAnalogOutput"] if cols["analog_output"][i] else 0)
            f |= redbit["kDiode"] if "DiodeBlock" in gb["class"] else 0
            f |= redbit["kRigidTop"] if cols["sturdy_rigid"][i] >> 1 & 1 else 0
            f |= redbit["kBlocksHopper"] if cols["collision_full_block"][i] and b["id"] not in open_to_hoppers else 0
            if dynamic:
                signal_row[i] = 0xFF
            elif rule:
                own, weak, strong = rule(props)
                if not 0 <= own <= 15 or (own and not cols["signal_source"][i]):
                    die(f"{name}: a signal of {own} from a state that is no signal source")
                row = (sum(own << 4 * k for k, d in enumerate(gen_game._DIRECTIONS) if weak(d)),
                       sum(own << 4 * k for k, d in enumerate(gen_game._DIRECTIONS) if strong(d)))
                if row not in signal_rows:
                    signal_rows.append(row)
                signal_row[i] = signal_rows.index(row)
            if connects in gen_game.WIRE_CONNECTS and ported_of[name]:
                yes = gen_game.WIRE_CONNECTS[connects](props)
            else:
                yes = set(horizontal) if cols["signal_source"][i] else set()
            wire_connect[i] = sum(1 << gen_game._DIRECTIONS.index(d) for d in yes if d != "none") | (0x40 if "none" in yes else 0)
            redstone[i] = f
    if len(signal_rows) >= 0xFF:
        die(f"{len(signal_rows)} rows of signals: kSignalRow is one byte a state")
    # BlockState.getPistonPushReaction, and whether nothing breaks it (getDestroySpeed is -1): what a piston asks.
    reactions = game["states"]["legend"]["push_reaction"]
    if reactions != ["PUSH_PULL", "PUSH", "POPPED", "IMMOVEABLE", "IGNORE_ENTITY"] or len(cols["push_reaction"]) != n or \
            len(cols["destroy_speed"]) != n:
        die(f"PushReaction is {reactions}: server/redstone/pistons.cpp knows it by other names")
    push = bytes(cols["push_reaction"][i] | (8 if cols["destroy_speed"][i] == -1.0 else 0) for i in range(n))
    # BlockState.instrument(): what a state is to a note block over or under it, and what each instrument sounds like.
    instruments = game["enums"]["net.minecraft.world.level.block.state.properties.NoteBlockInstrument"]
    if [c["serialized"] for c in instruments] != gen_game.NOTE_INSTRUMENTS or \
            [c["type"] == "BASE_BLOCK" for c in instruments] != [k < gen_game.NOTE_BASE_INSTRUMENTS for k in range(len(instruments))] or \
            game["states"]["legend"]["instrument"] != [c["name"] for c in instruments] or len(cols["instrument"]) != n:
        die("NoteBlockInstrument is not what gen_game.NOTE_INSTRUMENTS has: read NoteBlock and its instruments again")
    note_sounds = [sound_ids[c["soundEvent"]] for c in instruments]
    for col in ("sturdy_full", "sturdy_center"):
        if len(cols[col]) != n or any(not 0 <= v < 64 for v in cols[col]):
            die(f"gamedata/states.json: column {col} is not six bits a state")
    if game["states"]["legend"]["directions"] != ["DOWN", "UP", "NORTH", "SOUTH", "WEST", "EAST"]:
        die("gamedata/states.json: the sturdy columns are not in Direction order")

    shapes = data["collision_shapes"]
    # Scaffolding's collision shape is as who asks has it, so blockdata.json has none for it; the one it has
    # for nobody in particular - and for who is above it: the common case - is what the tables get (gamedata asked
    # each state with an empty context), as one more shape with the grid Shapes.or leaves of its boxes: every
    # coordinate of theirs a line. What it is to anybody else is world::block_collisions' to say (kAskedShape).
    asked = [i for i in range(n) if game["blocks"][ext_blocks[st["block"][i]]["name"]]["hooks"].get("getCollisionShape")
             in gen_physics.ASKED_COLLISION_SHAPE and cols["collision_shape"][i] >= 0 and game["states"]["shapes"][cols["collision_shape"][i]]]
    if asked:
        if any(st["collision_shape"][i] >= 0 for i in asked) or len({cols["collision_shape"][i] for i in asked}) != 1:
            die("gen_physics.ASKED_COLLISION_SHAPE: blockdata.json has a shape for one of them, or gamedata more than one")
        boxes = game["states"]["shapes"][cols["collision_shape"][asked[0]]]
        lines = [sorted({b[a] for b in boxes} | {b[a + 3] for b in boxes}) for a in range(3)]
        size = [len(c) - 1 for c in lines]
        full = {(x, y, z) for b in boxes for x in range(lines[0].index(b[0]), lines[0].index(b[3]))
                for y in range(lines[1].index(b[1]), lines[1].index(b[4])) for z in range(lines[2].index(b[2]), lines[2].index(b[5]))}
        cells = "".join("1" if (x, y, z) in full else "0" for x in range(size[0]) for y in range(size[1]) for z in range(size[2]))
        if len(data.get("collision_grids", [])) == len(shapes):   # (once: `data` is kept between the emitters)
            shapes.append(boxes)
            data["collision_grids"].append({"x": lines[0], "y": lines[1], "z": lines[2], "cells": cells})
        for i in asked:
            st["collision_shape"][i] = len(shapes) - 1
    # A shulker box's shape is its block entity's (ShulkerBoxBlock.getShape), so blockdata.json has none for it
    # either; the tables get the one it has shut - a whole block, as gamedata found it with no block entity there.
    # What it is while its lid is up is world::block_collisions' to ask (gen_physics.MOVING_SHAPE).
    stone_shape = st["collision_shape"][next(b["default_state"] for b in ext_blocks if b["name"] == "minecraft:stone")]
    for i in range(n):
        if game["blocks"][ext_blocks[st["block"][i]]["name"]]["class"][0] == "ShulkerBoxBlock" and st["collision_shape"][i] < 0:
            if game["states"]["shapes"][cols["collision_shape"][i]] != [[0.0, 0.0, 0.0, 1.0, 1.0, 1.0]] or shapes[stone_shape] != [[0.0, 0.0, 0.0, 1.0, 1.0, 1.0]]:
                die("a shulker box that is shut is no whole block to gamedata")
            st["collision_shape"][i] = stone_shape
    coll = [0xFFFF if c < 0 else c for c in st["collision_shape"]]
    # Block.isFaceFull(collision shape, DOWN): do the boxes that reach the bottom cover it? (A
    # shape is on a grid of sixteenths, a few on thirty-seconds: sampled at sixty-fourths.)
    def covers_bottom(boxes) -> bool:
        low = [b for b in boxes if b[1] <= 0.0]
        return bool(low) and all(any(b[0] <= (x + 0.5) / 64 <= b[3] and b[2] <= (z + 0.5) / 64 <= b[5] for b in low)
                                 for x in range(64) for z in range(64))
    full_below = {0xFFFF: False, **{i: covers_bottom(boxes) for i, boxes in enumerate(shapes)}}
    # ...and of any face (Block.isFaceFull(collision shape, direction)), a bit a direction - with the same of the
    # support shape (sturdy_full) what MultifaceBlock.canAttachTo asks: what a vine hangs on.
    def covers_faces(boxes) -> int:
        out = 0
        for d in range(6):      # DOWN, UP, NORTH, SOUTH, WEST, EAST
            axis, far = (1, 2, 0)[d // 2], d % 2
            u, w = [a for a in range(3) if a != axis]
            at = [b for b in boxes if (b[axis + 3] >= 1.0 if far else b[axis] <= 0.0)]
            if at and all(any(b[u] <= (p + 0.5) / 64 <= b[u + 3] and b[w] <= (q + 0.5) / 64 <= b[w + 3] for b in at)
                          for p in range(64) for q in range(64)):
                out |= 1 << d
        return out
    faces_full = {0xFFFF: 0, **{i: covers_faces(boxes) for i, boxes in enumerate(shapes)}}
    if any(bool(faces_full[c] & 1) != full_below[c] for c in faces_full):
        die("covers_faces and covers_bottom disagree about a bottom")

    # ExplosionDamageCalculator.getBlockExplosionResistance takes the more of the block's and its
    # fluid's; the server reads the fluid's off the fluid's block (world::blast_positions).
    for fluid_class, fluid_block in (("WaterFluid", "minecraft:water"), ("LavaFluid", "minecraft:lava")):
        own = re.search(r"getExplosionResistance\(\) \{\s*return ([0-9.]+)f?;", pseudo_of(
            v["id"], [f"net.minecraft.world.level.material.{fluid_class}"], "getExplosionResistance"))
        block = next(b for b in ext_blocks if b["name"] == fluid_block)
        if not own or float(own.group(1)) != block["explosion_resistance"]:
            die(f"{fluid_class}.getExplosionResistance is not {fluid_block}'s any more: give fluids a resistance of their own")

    # ---- what a fence, a pane and a wall ask of the states around them
    cbit = {name: 1 << i for i, (name, _) in enumerate(CONNECT_FLAGS)}
    wbit = {name: 1 << i for i, (name, _) in enumerate(WALL_ABOVE_FLAGS)}
    fences, wooden_fences, walls = tagged("fences"), tagged("wooden_fences"), tagged("walls")
    shulkers, post_override, unstable_bottom = tagged("shulker_boxes"), tagged("wall_post_override"), tagged("unstable_bottom_center")
    for name in EXCEPTIONS_FOR_CONNECTION:
        if name not in block_ids:
            die(f"{name} is no block any more: read Block.isExceptionForConnection again")
    exceptions = {block_ids[name] for name in EXCEPTIONS_FOR_CONNECTION} | shulkers
    wall_tests = game["statics"].get("net.minecraft.world.level.block.WallBlock", {})
    try:
        (post_test,) = wall_tests["TEST_SHAPE_POST"]
        side_tests = [wall_tests["TEST_SHAPES_WALL"][d][0] for d in ("NORTH", "SOUTH", "WEST", "EAST")]
        if any(len(wall_tests["TEST_SHAPES_WALL"][d]) != 1 for d in ("NORTH", "SOUTH", "WEST", "EAST")):
            raise ValueError
    except (KeyError, ValueError):
        die("gamedata/statics.json: WallBlock.TEST_SHAPE_POST / TEST_SHAPES_WALL are not one box each any more")
    game_shapes, game_coll = game["states"]["shapes"], cols["collision_shape"]

    def covers(rects: list, test: list) -> bool:
        """WallBlock.isCovered: no part of the test shape's column lies outside the rectangles
        (x0, z0, x1, z1) - Shapes.joinIsNotEmpty(test, face, ONLY_FIRST), which takes coordinates
        nearer than 1e-7 for one."""
        x0, z0, x1, z1 = test[0], test[2], test[3], test[5]
        xs = sorted({x0, x1} | {v for r in rects for v in (r[0], r[2]) if x0 < v < x1})
        zs = sorted({z0, z1} | {v for r in rects for v in (r[1], r[3]) if z0 < v < z1})
        for xa, xb in zip(xs, xs[1:]):
            for za, zb in zip(zs, zs[1:]):
                if xb - xa < 1e-7 or zb - za < 1e-7:
                    continue
                cx, cz = (xa + xb) / 2, (za + zb) / 2
                if not any(r[0] <= cx <= r[2] and r[1] <= cz <= r[3] for r in rects):
                    return False
        return True

    connect = bytearray(n)
    wall_above = bytearray(n)
    wall_moved: list[tuple[int, bytes]] = []   # (state, what a wall reads off it by where it is: 16 x 16 offsets)
    f32 = lambda v: struct.unpack("<f", struct.pack("<f", v))[0]
    cover_cache: dict[tuple, int] = {}
    for b in ext_blocks:
        gb = game["blocks"][b["name"]]
        chain = gb["class"]
        c = 0
        c |= cbit["kConnectException"] if (b["id"] in exceptions or "LeavesBlock" in chain) else 0
        c |= cbit["kConnectFence"] if b["id"] in fences else 0
        c |= cbit["kConnectWoodenFence"] if b["id"] in wooden_fences else 0
        c |= cbit["kConnectWall"] if b["id"] in walls else 0
        c |= cbit["kConnectBars"] if "IronBarsBlock" in chain else 0
        c |= cbit["kUnstableBottomCenter"] if b["id"] in unstable_bottom else 0
        if b["id"] in wooden_fences and b["id"] not in fences:
            die(f"{b['name']}: in #wooden_fences and not in #fences - FenceBlock.isSameFence asks #fences first")
        # What the server takes a block's kind for: the class, with its subclasses.
        for cls, kind in (("StairBlock", "kStairs"), ("WallBlock", "kWall")):
            if (cls in chain) != ((ported_of[b["name"]] or (None,))[0] == kind):
                die(f"{b['name']}: {cls} and block_kind::{kind} are not the same blocks - StairBlock.isStairs is read off the kind")
        for s in blocks[b["name"]]["states"]:
            i, props = s["id"], s.get("properties", {})
            f = c
            if "FenceGateBlock" in chain:
                if props.get("facing") not in ("north", "south", "west", "east"):
                    die(f"{b['name']}: a fence gate without a horizontal `facing`")
                # connectsToDirection(state, d): facing.getAxis() == d.getClockWise().getAxis()
                f |= cbit["kConnectGateNS"] if props["facing"] in ("west", "east") else cbit["kConnectGateWE"]
            connect[i] = f
            # BlockState.getCollisionShape(level, pos).getFaceShape(DOWN): the cells of the layer at
            # y = 1e-7 (VoxelShape.calculateFace), which is what its boxes are that reach across it.
            # A shape that depends on where the block is (bamboo, dripstone) or on its block
            # entity (a shulker box) is taken as gamedata asked for it: at no offset, shut.
            boxes = shapes[st["collision_shape"][i]] if st["collision_shape"][i] >= 0 else game_shapes[game_coll[i]]
            key = tuple(tuple(q) for q in boxes)
            if key not in cover_cache:
                rects = [(q[0], q[2], q[3], q[5]) for q in boxes if q[1] <= 1e-7 < q[4]]
                w = wbit["kCoversPost"] if covers(rects, post_test) else 0
                for d, test in enumerate(side_tests):
                    w |= wbit["kCoversNorth"] << d if covers(rects, test) else 0
                cover_cache[key] = w
            w = cover_cache[key]
            # A shape that is moved about in its block by where the block is (BlockBehaviour.Properties.offsetType:
            # two numbers of four bits off Mth.getSeed(x, 0, z)): what it covers at each of the 256 offsets.
            offset = gb.get("offset")
            if offset and boxes:
                if offset["type"] != "XZ":
                    die(f"{b['name']}: a collision shape that is moved up and down by where it is: a wall under it has no word for that")
                most = float(offset["max_horizontal"])
                moved = bytearray(256)
                for at in range(256):
                    dx = min(max((f32((at & 15) / 15.0) - 0.5) * 0.5, -most), most)
                    dz = min(max((f32((at >> 4) / 15.0) - 0.5) * 0.5, -most), most)
                    rects = [(q[0] + dx, q[2] + dz, q[3] + dx, q[5] + dz) for q in boxes if q[1] <= 1e-7 < q[4]]
                    m = wbit["kCoversPost"] if covers(rects, post_test) else 0
                    for d, test in enumerate(side_tests):
                        m |= wbit["kCoversNorth"] << d if covers(rects, test) else 0
                    moved[at] = m | (wbit["kPostOverride"] if b["id"] in post_override else 0)
                wall_moved.append((i, bytes(moved)))
                w |= wbit["kWallAboveMoves"]
            w |= wbit["kPostOverride"] if b["id"] in post_override else 0
            if "WallBlock" in chain:
                if props.get("up") not in ("true", "false"):
                    die(f"{b['name']}: a wall without `up`")
                w |= wbit["kWallPost"] if props["up"] == "true" else 0
            wall_above[i] = w
    # ---- what a plant asks of the state under it (gen_game.PLANT_SUPPORT): a bit a rule
    def support_rule(block_name: str) -> str | None:
        gb = game["blocks"][block_name]
        rule = gen_game.PLANT_SUPPORT.get(gb["class"][0])
        if rule is None:
            return None
        if isinstance(rule, str) and rule.startswith("field:"):
            rule = gb["fields"].get(rule[6:], "")
            if not rule.startswith("#minecraft:"):
                die(f"{block_name}: its {gb['class'][0]} names no tag of blocks it stands on")
            rule = "#" + rule[11:]
        return rule

    def supporting(rule: str) -> bytes:
        """One byte a state: may a plant of this rule stand on it?"""
        if rule.startswith("#"):
            members = block_id_set(tagged(rule[1:]))
            return bytes(1 if st["block"][i] in members else 0 for i in range(n))
        if rule == "cactus_flower":
            members = block_id_set(tagged("support_override_cactus_flower"))
            return bytes(1 if st["block"][i] in members or (cols["sturdy_center"][i] >> up) & 1 else 0 for i in range(n))
        if rule == "sturdy_top":
            return bytes((cols["sturdy_full"][i] >> up) & 1 for i in range(n))
        if rule == "seagrass":
            members = block_id_set(tagged("cannot_support_seagrass"))
            return bytes(1 if (cols["sturdy_full"][i] >> up) & 1 and st["block"][i] not in members else 0 for i in range(n))
        die(f"gen_game.PLANT_SUPPORT: {rule} is not a rule gen.py knows")

    def block_id_set(ids: set[int]) -> set[int]:
        index_of = {b["id"]: k for k, b in enumerate(ext_blocks)}  # st["block"] holds indices into ext_blocks
        return {index_of[i] for i in ids}

    support_bits: dict[bytes, int] = {}   # the states a rule accepts -> its bit (two tags with the same members are one)
    support_of: dict[str, int] = {}       # block -> the bit of its rule
    for b in ext_blocks:
        rule = support_rule(b["name"])
        if rule is None:
            if (ported_of[b["name"]] or (None,))[0] in gen_game.PLANT_KINDS:
                die(f"{b['name']}: a plant whose class has no entry in gen_game.PLANT_SUPPORT")
            continue
        if (ported_of[b["name"]] or (None,))[0] not in gen_game.PLANT_KINDS:
            die(f"{b['name']}: in gen_game.PLANT_SUPPORT, and not a ported plant")
        rules = (rule,) if isinstance(rule, str) else rule
        support_of[b["name"]] = [support_bits.setdefault(supporting(r), 1 << len(support_bits)) for r in rules]
    if len(support_bits) > 16:
        die("state::kSupport is two bytes a state: more than sixteen different rules of what a plant stands on")
    grow_sets = [block_id_set(tagged(why.split(":", 1)[0][1:])) for _, why in GROW_FLAGS]   # (each is a tag, named first)
    grow = bytes(sum(1 << k for k, members in enumerate(grow_sets) if st["block"][i] in members) for i in range(n))
    def holding(rule: str) -> list:
        if rule.startswith("#"):
            members = block_id_set(tagged(rule[1:]))
            return [st["block"][i] in members for i in range(n)]
        if rule == "wets_sugar_cane":
            members = block_id_set(tagged("supports_sugar_cane_adjacently"))
            wet = set(fluid_tags["minecraft:supports_sugar_cane_adjacently"])
            return [st["block"][i] in members or fluid_ids[fluid_states[cols["fluid_state"][i]]["fluid"]] in wet for i in range(n)]
        if rule == "liquid":
            return [bool(cols["liquid"][i]) for i in range(n)]
        if rule == "full_water":   # "fluidState.is(FluidTags.WATER) && fluidState.isFull()": getAmount() == 8
            return [fluid_ids[fluid_states[cols["fluid_state"][i]]["fluid"]] in water and fluid_states[cols["fluid_state"][i]]["amount"] == 8
                    for i in range(n)]
        if rule == "sky_down":
            return [bool(st["propagates_skylight_down"][i]) for i in range(n)]
        if rule == "leaves":   # "state.hasProperty(BlockStateProperties.DISTANCE)": the property leaves have, and nothing else
            has = {k for k, x in enumerate(ext_blocks)
                   if any(q["name"] == "distance" and q["values"] == [str(d) for d in range(1, 8)] for q in game["blocks"][x["name"]]["properties"])}
            leaves = {k for k, x in enumerate(ext_blocks) if "LeavesBlock" in game["blocks"][x["name"]]["class"]}
            if has != leaves:
                die("TREE_FLAGS: the blocks with a `distance` of 1..7 are not the LeavesBlocks - read LeavesBlock.getOptionalDistanceAt")
            return [st["block"][i] in has for i in range(n)]
        die(f"HOLD_FLAGS: {rule} is not a rule gen.py knows")

    if len(HOLD_FLAGS) > 8:
        die("state::kHolds is one byte a state")
    holds = bytearray(n)
    for k, (_, rule, _) in enumerate(HOLD_FLAGS):
        for i, yes in enumerate(holding(rule)):
            holds[i] |= (1 << k) if yes else 0
    tree = bytearray(n)
    for k, (_, rule, _) in enumerate(TREE_FLAGS):
        for i, yes in enumerate(holding(rule)):
            tree[i] |= (1 << k) if yes else 0
    support = bytearray(2 * n)
    for accepts, mask in support_bits.items():
        for i in range(n):
            if accepts[i]:
                support[2 * i] |= mask & 0xFF
                support[2 * i + 1] |= mask >> 8

    # ---- where one stands up (DismountHelper.findSafeDismountLocation, of a player: a bed, on rising and
    # on coming back). Three questions about one state each:
    #   EntityType.isBlockDangerous, of a type that is immune to no block and not to fire (the player's):
    #     NodeEvaluator.isBurningBlock - #fire, lava, magma, a lit campfire, a cauldron of lava - or a
    #     wither rose, a berry bush, a cactus, powder snow;
    #   DismountHelper.nonClimbableShape: #climbable and an open trapdoor are no floor;
    #   #invalid_spawn_inside.
    # ...and one about where a command said to come back to (ServerPlayer.findRespawnAndUseSpawnBlock, `forced`):
    #   Block.isPossibleToRespawnInThis: not solid and no liquid - or a class that says yes whatever it is.
    fire_tag, climbable_tag, no_spawn_inside = tagged("fire"), tagged("climbable"), tagged("invalid_spawn_inside")
    dangerous_blocks = {block_ids[b] for b in ("minecraft:lava", "minecraft:magma_block", "minecraft:lava_cauldron",
                                               "minecraft:wither_rose", "minecraft:sweet_berry_bush", "minecraft:cactus",
                                               "minecraft:powder_snow")}
    stand = bytearray(n)
    respawn_in_always = {"AbstractBannerBlock", "BasePressurePlateBlock", "SignBlock"}   # (each: `return true`)
    for b in ext_blocks:
        classes = game["blocks"][b["name"]]["class"]
        respawn_hook = game["blocks"][b["name"]]["hooks"].get("isPossibleToRespawnInThis")
        if respawn_hook is not None and respawn_hook not in respawn_in_always:
            die(f"{b['name']}: {respawn_hook}.isPossibleToRespawnInThis - read it, then gen.py's respawn_in_always")
        for s in blocks[b["name"]]["states"]:
            props_of = s.get("properties", {})
            f = 0
            if b["id"] in fire_tag or b["id"] in dangerous_blocks or ("CampfireBlock" in classes and props_of["lit"] == "true"):
                f |= 1
            if b["id"] in climbable_tag or ("TrapDoorBlock" in classes and props_of["open"] == "true"):
                f |= 2
            if b["id"] in no_spawn_inside:
                f |= 4
            if respawn_hook is not None or not (st["solid"][s["id"]] or cols["liquid"][s["id"]]):
                f |= 8
            stand[s["id"]] = f

    stone = next((b["default_state"] for b in ext_blocks if b["name"] == "minecraft:stone"), None)
    if stone is None or wall_above[stone] != 0x1F or wall_above[0] != 0:
        die("kWallAbove: a full block does not cover a wall's every test shape, or air covers one")

    # ---- fluids: the FluidState a block state holds, by its id (Fluid.FLUID_STATE_REGISTRY), and
    # what each of those is. A flowing fluid and its source are one family (Fluid.isSame) of two fluids.
    fluid_col = cols["fluid_state"]
    if {f["name"]: f["id"] for f in game["fluids"]["fluids"]} != fluid_ids:
        die("gamedata/fluids.json and registries.json disagree on the fluid registry")
    if len(fluid_states) > 255 or len(FLUID_STATE_FLAGS) > 8 or len(FLUID_FACT_FLAGS) > 8:
        die("state::kFluid, fluid::kFlags and state::kFluidFacts are one byte each")
    fsbit = {name: 1 << i for i, (name, _) in enumerate(FLUID_STATE_FLAGS)}
    family_of: dict[str, int] = {}
    for k, (_, source, flowing) in enumerate(FLUID_FAMILIES):
        family_of[source] = family_of[flowing] = k
        # FluidTags.WATER / LAVA are asked where Fluid.isSame is: they must name the same fluids.
        if set(fluid_tags.get(source, ())) != {fluid_ids[source], fluid_ids[flowing]}:
            die(f"fluid tag #{source.split(':', 1)[1]} is not {source} and {flowing}: the port takes the tag for the family")
        for f in game["fluids"]["fluids"]:
            if f["name"] in (source, flowing) and (f.get("source"), f.get("flowing")) != (source, flowing):
                die(f"{f['name']}: its source and its flowing fluid are not {source} and {flowing}")
    in_tag = {"kInWater": water, "kInLava": set(fluid_tags["minecraft:lava"])}
    fluid_type, fluid_amount, fluid_flags, fluid_legacy = [], [], [], []
    flowing_of = [[[0] * 9 for _ in range(2)] for _ in FLUID_FAMILIES]   # [family][falling][amount]
    source_of = [[0, 0] for _ in FLUID_FAMILIES]                          # [family][falling]
    for fs in fluid_states:
        fid, fam, falling = fluid_ids[fs["fluid"]], family_of.get(fs["fluid"]), int(bool(fs.get("falling", False)))
        if fs["empty"] != (fid == 0) or fs["empty"] != (fam is None):
            die(f"fluid state {fs['id']}: a fluid of no family that is not the empty one")
        if abs(fs["own_height"] - fs["amount"] / 9.0) > 1e-6:
            die(f"fluid state {fs['id']}: FlowingFluid.getOwnHeight is not amount / 9 any more")
        if fam is not None:
            _, source, flowing = FLUID_FAMILIES[fam]
            if fs["source"] and (fs["fluid"] != source or fs["amount"] != 8):
                die(f"fluid state {fs['id']}: a source that is not {source} with amount 8")
            if not fs["source"] and (fs["fluid"] != flowing or not 1 <= fs["amount"] <= 8):
                die(f"fluid state {fs['id']}: a flowing fluid that is not {flowing} with an amount of 1..8")
            if fs["source"]:
                source_of[fam][falling] = fs["id"]
            else:
                flowing_of[fam][falling][fs["amount"]] = fs["id"]
        fluid_type.append(fid)
        fluid_amount.append(fs["amount"])
        fluid_flags.append((fsbit["kIsSource"] if fs["source"] else 0) | (fsbit["kIsFalling"] if falling else 0) |
                           sum(fsbit[flag] for flag, members in in_tag.items() if fid in members))
        fluid_legacy.append(fs["legacy_block"])
    if any(0 in fam[f][1:] for fam in flowing_of for f in (0, 1)) or any(0 in fam for fam in source_of):
        die("gamedata/fluids.json: a family without a fluid state for some amount, falling or not")
    for i in range(n):
        if fluid_legacy[fluid_col[i]] != st["fluid_legacy_block"][i]:
            die(f"state {i}: its fluid state's legacy block is not what blockdata.json says removeBlock leaves")
    for k, (_, source, _) in enumerate(FLUID_FAMILIES):
        # LiquidBlock.getFluidState: level 0 the source, 1..7 flowing with 8 - level, 8 and more falling.
        liquid = game["blocks"].get(source)
        if not liquid or liquid["class"][0] != "LiquidBlock" or [(q["name"], q["stride"], len(q["values"])) for q in liquid[
                "properties"]] != [("level", 1, 16)]:
            die(f"{source}: the block of the fluid is no LiquidBlock with one property, level 0..15")
        for level in range(16):
            want = source_of[k][0] if level == 0 else flowing_of[k][0][8 - level] if level < 8 else flowing_of[k][1][8]
            if fluid_col[liquid["first_state"] + level] != want:
                die(f"{source}[level={level}]: LiquidBlock.getFluidState is not what the flow's port takes it for")
        # What the flow makes - a source, 1..7 of it flowing, a falling column - is a block state
        # that holds exactly that again (FlowingFluid.getLegacyLevel).
        for made in [source_of[k][0], flowing_of[k][1][8]] + flowing_of[k][0][1:8]:
            if fluid_col[fluid_legacy[made]] != made:
                die(f"fluid state {made}: its legacy block holds another fluid state")

    ffbit = {name: 1 << i for i, (name, _) in enumerate(FLUID_FACT_FLAGS)}
    washed = tagged("washed_away_by_fluids")
    fluid_facts = bytearray(n)
    wet_stride: dict[str, int] = {}     # a ported block that holds water by itself -> the stride of its `waterlogged`
    blocks_flow = tagged("blocks_fluid_flow")
    for b in ext_blocks:
        gb = game["blocks"][b["name"]]
        container = "LiquidBlockContainer" in gb["interfaces"]
        f = (ffbit["kHoldsFluid"] if container or b["id"] in washed else 0) | (ffbit["kFluidContainer"] if container else 0)
        f |= (ffbit["kBlocksFlow"] if b["id"] in blocks_flow else 0) | (ffbit["kIce"] if "IceBlock" in gb["class"] else 0)
        # BlockBehaviour.canBeReplaced(BlockState, Fluid) is "replaceable, or not solid" - but for who says otherwise.
        if "canBeReplaced(BlockState,Fluid)" in gb["hooks"]:
            if gb["hooks"]["canBeReplaced(BlockState,Fluid)"] not in ("EndPortalBlock", "EndGatewayBlock"):
                die(f"{b['name']}: {gb['hooks']['canBeReplaced(BlockState,Fluid)']} has a canBeReplaced(BlockState, Fluid) of its own: "
                    "read it (the two that are known say no)")
            f |= ffbit["kNeverReplaced"]
        f |= ffbit["kIsLiquid"] if gb["settings"]["liquid"] else 0
        simple = "SimpleWaterloggedBlock" in gb["interfaces"] and ported_of[b["name"]] is not None
        if simple:
            wet = [q for q in gb["properties"] if q["name"] == "waterlogged"]
            if len(wet) != 1 or wet[0]["values"] != ["true", "false"]:
                die(f"{b['name']}: a SimpleWaterloggedBlock whose `waterlogged` is not (true, false)")
            wet_stride[b["name"]] = wet[0]["stride"]
            f |= ffbit["kCreativeOnly"] if "BarrierBlock" in gb["class"] else 0
        for s in blocks[b["name"]]["states"]:
            g = f
            if simple:
                is_wet = s["properties"]["waterlogged"] == "true"
                if is_wet != (fluid_states[fluid_col[s["id"]]]["fluid"] == "minecraft:water"):
                    die(f"{b['name']}: `waterlogged` and holding a source of water are not the same states")
                if "BarrierBlock" not in gb["class"] and not ("SlabBlock" in gb["class"] and s["properties"]["type"] == "double"):
                    g |= ffbit["kTakesWater"]
            fluid_facts[s["id"]] = g
    # Who says otherwise than SimpleWaterloggedBlock: the classes of ported blocks that declare one
    # of its three methods themselves (javap: nothing is run).
    liquid_classes = {c for b in ext_blocks if ported_of[b["name"]] and "BucketPickup" in game["blocks"][b["name"]]["interfaces"]
                      for c in game["blocks"][b["name"]]["class"]} - {"Block", "BlockBehaviour"}
    with zipfile.ZipFile(jar_for(v["id"], client=False)) as z:
        block_classes = {n[:-6].replace("/", ".") for n in z.namelist()
                         if n.startswith("net/minecraft/world/level/block/") and n.endswith(".class")}
    full_names = {n for n in block_classes if n.rsplit(".", 1)[1] in liquid_classes}
    if {n.rsplit(".", 1)[1] for n in full_names} != liquid_classes:
        die(f"block classes that are not in the jar under their names: {sorted(liquid_classes - {n.rsplit('.', 1)[1] for n in full_names})}")
    says = {cls.rsplit(".", 1)[1] for method in ("canPlaceLiquid", "placeLiquid", "pickupBlock")
            for cls in classes_declaring(v["id"], full_names, method)}
    if says != gen_game.LIQUID_OVERRIDES & liquid_classes or not gen_game.LIQUID_OVERRIDES <= liquid_classes:
        die(f"canPlaceLiquid / placeLiquid / pickupBlock are declared by {sorted(says)} among the ported classes, the port knows "
            f"{sorted(gen_game.LIQUID_OVERRIDES)}: read the class, then gen_game.LIQUID_OVERRIDES")
    slab = next(b for b in ext_blocks if b["name"] == "minecraft:oak_slab")
    water_block = next(b for b in ext_blocks if b["name"] == "minecraft:water")
    if (fluid_facts[slab["default_state"]] != ffbit["kHoldsFluid"] | ffbit["kFluidContainer"] | ffbit["kTakesWater"] | ffbit["kBlocksFlow"] or
            fluid_facts[stone] != ffbit["kBlocksFlow"] or fluid_facts[0] != ffbit["kHoldsFluid"] or
            fluid_facts[water_block["default_state"]] != ffbit["kHoldsFluid"] | ffbit["kIsLiquid"]):
        die("kFluidFacts: a slab is no LiquidBlockContainer that takes water, stone holds a fluid, or air does not "
            "(#washed_away_by_fluids)")

    # ---- FlowingFluid.canPassThroughWall(direction, from, to) = !Shapes.mergedFaceOccludes(the
    # collision shape of `from`, that of `to`, direction): of each shape the layer of cells at the
    # face between the two - if the shape reaches that face at all - and the two layers together
    # must not cover the face. A layer is the footprints of the shape's boxes that reach the face;
    # layers that answer alike against every other are one class, the six classes of a state one
    # tuple (as light's kOccludes is made). The shape of a block whose shape depends on where it is
    # or on its block entity is taken as gamedata asked for it: at no offset, shut.
    axis_of = (1, 1, 2, 2, 0, 0)                      # Direction: down, up, north, south, west, east
    others = {0: (1, 2), 1: (0, 2), 2: (0, 1)}
    layer_ids: dict[tuple, int] = {(): 0}

    def face_layers(boxes) -> tuple:
        out = []
        for d in range(6):
            a = axis_of[d]
            u, w = others[a]
            rects: list = []
            if boxes and d & 1:                       # up, south, east: where the shape ends at 1
                edge = max(q[a + 3] for q in boxes)
                if abs(edge - 1.0) <= 1e-7:
                    rects = sorted((q[u], q[w], q[u + 3], q[w + 3]) for q in boxes if q[a + 3] >= edge - 1e-7)
            elif boxes:                               # down, north, west: where it begins at 0
                edge = min(q[a] for q in boxes)
                if abs(edge) <= 1e-7:
                    rects = sorted((q[u], q[w], q[u + 3], q[w + 3]) for q in boxes if q[a] <= edge + 1e-7)
            out.append(layer_ids.setdefault(tuple(rects), len(layer_ids)))
        return tuple(out)

    layers_cache: dict[tuple, tuple] = {}
    state_layers = []
    for i in range(n):
        boxes = shapes[st["collision_shape"][i]] if st["collision_shape"][i] >= 0 else game_shapes[game_coll[i]]
        key = tuple(tuple(q) for q in boxes)
        if key not in layers_cache:
            layers_cache[key] = face_layers(boxes)
        state_layers.append(layers_cache[key])
    layer_rects = sorted(layer_ids, key=layer_ids.get)
    unit = [0.0, 0.0, 0.0, 1.0, 1.0, 1.0]
    together = [[bool(ra or rb) and covers(list(ra) + list(rb), unit) for rb in layer_rects] for ra in layer_rects]
    class_ids: dict[tuple, int] = {}
    class_of = [class_ids.setdefault(tuple(row), len(class_ids)) for row in together]
    if len(class_ids) > 64:
        die(f"{len(class_ids)} classes of face layers: kFlowCovers packs one row per u64, widen it")
    flow_covers = [0] * len(class_ids)
    for a, row in enumerate(together):
        for b, hit in enumerate(row):
            flow_covers[class_of[a]] |= 1 << class_of[b] if hit else 0
    for a, row in enumerate(together):   # (two layers of one class answer alike to every class: the relation is symmetric)
        if any(hit != bool(flow_covers[class_of[a]] >> class_of[b] & 1) for b, hit in enumerate(row)):
            die("kFlowCovers: layers of one class that do not cover the same")
    tuple_ids: dict[tuple, int] = {}
    flow_faces = bytearray(n)
    for i in range(n):
        key = tuple(class_of[layer] for layer in state_layers[i])
        if key not in tuple_ids and len(tuple_ids) == 256:
            die("more than 256 tuples of face layer classes: state::kFlowFaces is one byte a state")
        flow_faces[i] = tuple_ids.setdefault(key, len(tuple_ids))
    flow_tuples = sorted(tuple_ids, key=tuple_ids.get)

    def fluid_passes(a: int, b: int, d: int) -> bool:
        return not flow_covers[flow_tuples[flow_faces[a]][d]] >> flow_tuples[flow_faces[b]][d ^ 1] & 1
    if (flow_tuples[0] != (0,) * 6 or not all(fluid_passes(0, 0, d) for d in range(6)) or
            any(fluid_passes(stone, 0, d) or fluid_passes(0, stone, d) for d in range(6))):
        die("kFlowCovers: a fluid does not pass from air to air, or passes a full block")
    if len(shapes) >= 0xFFFF:
        die("too many collision shapes for 16-bit ids")

    # ---- what a look is stopped by (BlockGetter.clip with ClipContext.Block.OUTLINE): a state's
    # outline shape - BlockState.getShape for nobody in particular - and the shape that says
    # which face was clicked where the outline is hollow (getInteractionShape: a cauldron, a
    # hopper). gamedata has both for every state; here each is an id into the boxes of its own
    # list, and the two share sixteen bits with one more: that vanilla moves the outline by
    # where the block stands (BlockState.getOffset: a flower) - which this server does not.
    outline_ids: dict[int, int] = {}
    interaction_ids: dict[int, int] = {0: 0}
    if game_shapes[0] != []:
        die("gamedata/states.json: shape 0 is not the empty one")
    outline_col = bytearray(2 * n)
    offset_legend = game["states"]["legend"]["offset_shapes"]
    if offset_legend[0] != "outline_shape":
        die("gamedata/states.json: the first bit of offset_shapes is not the outline's")
    for i in range(n):
        o = outline_ids.setdefault(cols["outline_shape"][i], len(outline_ids))
        k = interaction_ids.setdefault(cols["interaction_shape"][i], len(interaction_ids))
        if o >= 1 << 12 or k >= 1 << 3:
            die("state::kOutline has twelve bits for the outline and three for the interaction shape")
        struct.pack_into("<H", outline_col, 2 * i, o | k << 12 | (0x8000 if cols["offset_shapes"][i] & 1 else 0))
    # BlockState.getOffset (BlockBehaviour.Properties.offsetType's two functions): by how much such
    # an outline is moved, from where the block stands. Written out here as the server has it, and
    # held to the samples gamedata took of the real one - for every block that has an offset.
    def shape_offset(kind: str, max_h: float, max_v: float, x: int, z: int) -> tuple:
        def i32(v: int) -> int:
            return (v + 2 ** 31) % 2 ** 32 - 2 ** 31
        def i64(v: int) -> int:
            return (v + 2 ** 63) % 2 ** 64 - 2 ** 63
        def f32(v: float) -> float:
            return struct.unpack("<f", struct.pack("<f", v))[0]
        seed = i64(i32(x * 3129871) ^ i64(z * 116129781))                   # Mth.getSeed(x, 0, z)
        seed = i64(i64(i64(seed * seed) * 42317861) + i64(seed * 11)) >> 16
        def part(shift: int) -> float:
            return f32(f32(float(seed >> shift & 15)) / f32(15.0))
        clamp = lambda v: max(-f32(max_h), min(f32(max_h), v))      # (the two maxima are floats)
        y = (part(4) - 1.0) * f32(max_v) if kind == "XYZ" else 0.0
        return (clamp((part(0) - 0.5) * 0.5), y, clamp((part(8) - 0.5) * 0.5))
    offset_rows = []
    for b in ext_blocks:
        off = game["blocks"][b["name"]].get("offset")
        moves = any(cols["offset_shapes"][i] & 1 for i in range(first[b["name"]], first[b["name"]] + len(blocks[b["name"]]["states"])))
        if off is None:
            if moves:
                die(f"{b['name']}: its outline moves, and gamedata has no offset for it")
            continue
        if off["type"] not in ("XZ", "XYZ"):
            die(f"{b['name']}: an offset of type {off['type']}")
        for x, _, z, ox, oy, oz in off["samples"]:
            if shape_offset(off["type"], off["max_horizontal"], off["max_vertical"], x, z) != (ox, oy, oz):
                die(f"{b['name']}: BlockState.getOffset at ({x}, {z}) is {(ox, oy, oz)}, the port gives "
                    f"{shape_offset(off['type'], off['max_horizontal'], off['max_vertical'], x, z)}")
        if moves:
            offset_rows.append((b["id"], off["type"] == "XYZ", off["max_horizontal"], off["max_vertical"], b["name"]))
    # ...and for a look that wants to know whether one is seen (ClipContext.Block.VISUAL: BlockState.getVisualShape): a block's
    # collision shape, but for the classes that have one of their own - glass and its like, bars and powder snow have none,
    # and of a fence, mud, soul sand and snow it is the outline. Of every state of a block the one or the other.
    visual_rows = []
    for b in ext_blocks:
        states = range(first[b["name"]], first[b["name"]] + len(blocks[b["name"]]["states"]))
        if all(cols["visual_shape"][i] == cols["collision_shape"][i] for i in states):
            continue
        rule = next((k for k, shape in (("kNothing", None), ("kOutline", "outline_shape"))
                     if all(cols["visual_shape"][i] == (cols[shape][i] if shape else 0) for i in states)), None)
        if rule is None:
            die(f"{b['name']}: its visual shape is neither its collision shape nor its outline nor nothing - read its getVisualShape")
        visual_rows.append((b["id"], rule, b["name"]))
    outline_shapes = [game_shapes[sid] for sid in sorted(outline_ids, key=outline_ids.get)]
    interaction_shapes = [game_shapes[sid] for sid in sorted(interaction_ids, key=interaction_ids.get)]
    if struct.unpack_from("<H", outline_col, 2 * stone)[0] != outline_ids[cols["outline_shape"][stone]] or \
            game_shapes[cols["outline_shape"][stone]] != [[0.0, 0.0, 0.0, 1.0, 1.0, 1.0]] or game_shapes[cols["outline_shape"][0]] != []:
        die("gamedata/states.json: stone's outline is not the block, or air has one")

    files: dict = {
        "state_flags.bin": bytes(flags),
        "state_light.bin": bytes(light),
        "state_occlusion.bin": bytes(st["occlusion_tuple"]),
        "state_block.bin": u16s(st["block"]),
        "state_collision.bin": u16s(coll),
        "state_fluid.bin": bytes(fluid_col),
        "state_fluid_facts.bin": bytes(fluid_facts),
        "state_flow.bin": bytes(flow_faces),
        "state_hooks.bin": bytes(hooks),
        "state_redstone.bin": bytes(redstone),
        "state_instrument.bin": bytes(cols["instrument"]),
        "state_push.bin": push,
        "state_signal.bin": bytes(signal_row),
        "state_wire_connect.bin": bytes(wire_connect),
        "state_outline.bin": bytes(outline_col),
        "state_random.bin": bytes(random_ticks),
        "state_sturdy_full.bin": bytes(cols["sturdy_full"]),
        "state_map_color.bin": bytes(cols["map_color"]),
        "state_sturdy_center.bin": bytes(cols["sturdy_center"][i] | (0x40 if st["solid"][i] else 0) |
                                         (0x80 if full_below[coll[i]] else 0) for i in range(n)),
        "state_connect.bin": bytes(connect),
        "state_wall_above.bin": bytes(wall_above),
        "state_wall_moved.bin": b"".join(row for _, row in sorted(wall_moved)) or b"\0",
        "state_support.bin": bytes(support),
        "state_grow.bin": grow,
        "state_holds.bin": bytes(holds),
        "state_tree.bin": bytes(tree),
        "state_face_full.bin": bytes(cols["sturdy_full"][i] | faces_full[coll[i]] | (0x40 if st["solid_render"][i] else 0)
                                     for i in range(n)),
        "state_stand.bin": bytes(stand),
    }

    hdr = HEADER.format(id=v["id"], proto=v["protocol_version"])
    def carray(values, per_line: int = 24) -> str:
        return "".join("    " + ", ".join(str(x) for x in values[k:k + per_line]) + ",\n" for k in range(0, len(values), per_line))

    fl = ["""
// Fluids: BuiltInRegistries.FLUID, and the states of them (Fluid.FLUID_STATE_REGISTRY: what
// BlockState.getFluidState() answers, by id - 0 is the empty one). Source: mcgen gamedata.
namespace proto::gen::fluid {

"""]
    fl.append(f"inline constexpr unsigned kCount = {len(fluid_ids)};        // the fluids: the type of a scheduled fluid tick\n")
    for name in sorted(fluid_ids, key=fluid_ids.get):
        fl.append(f"inline constexpr unsigned char {ident(name)} = {fluid_ids[name]};\n")
    for f in game["fluids"]["fluids"]:
        if f["name"] != "minecraft:empty" and f.get("pickup_sound") != \
                ("minecraft:item.bucket.fill_lava" if "lava" in f["name"] else "minecraft:item.bucket.fill"):
            die(f"{f['name']}: its pickup sound is {f.get('pickup_sound')} - server/items/buckets.cpp takes item.bucket.fill(_lava)")
    fl.append("// Fluid.getBucket(): the item that holds it, 0 for the fluid that is none\n"
              "inline constexpr unsigned short kBucket[kCount] = {" +
              ", ".join(str(item_ids.get(f["bucket"], 0) if f["bucket"] != "minecraft:air" else 0)
                        for f in sorted(game["fluids"]["fluids"], key=lambda f: f["id"])) + "};\n")
    fl.append("// ...by name, as a saved tick names its fluid\ninline constexpr const char* kNames[kCount] = {" +
              ", ".join(f'"{name}"' for name in sorted(fluid_ids, key=fluid_ids.get)) + "};\n")
    fl.append(f"inline constexpr unsigned kStateCount = {len(fluid_states)};\n\n// kFlags[fluid state]\n")
    for name, why in FLUID_STATE_FLAGS:
        fl.append(f"inline constexpr unsigned char {name} = 0x{fsbit[name]:02X};  // {why}\n")
    fl.append("\n// Fluid.isSame: the family of a fluid, kNoFamily for the empty one.\n")
    for k, (name, source, flowing) in enumerate(FLUID_FAMILIES):
        fl.append(f"inline constexpr unsigned char {name} = {k};  // {source}, {flowing}\n")
    fl.append(f"inline constexpr unsigned char kNoFamily = 0xFF;\ninline constexpr unsigned kFamilies = {len(FLUID_FAMILIES)};\n")
    fl.append("inline constexpr unsigned char kFamily[kCount] = {" + ", ".join(
        str(family_of.get(name, "kNoFamily")) for name in sorted(fluid_ids, key=fluid_ids.get)) + "};\n\n")
    fl.append("// FluidState.getType(): the fluid, by fluid state.\ninline constexpr unsigned char kType[kStateCount] = {\n" +
              carray(fluid_type) + "};\n")
    fl.append("// FluidState.getAmount(): 1..8 of a flowing fluid, 8 of a source. Its own height is amount / 9.0f\n"
              "// (FlowingFluid.getOwnHeight).\ninline constexpr unsigned char kAmount[kStateCount] = {\n" + carray(fluid_amount) + "};\n")
    fl.append("inline constexpr unsigned char kFlags[kStateCount] = {\n" + carray(fluid_flags) + "};\n")
    fl.append("// FluidState.createLegacyBlock(): the block state that is this fluid and nothing else - what is\n"
              "// left of a block that held it (Level.removeBlock), what a flow puts where it arrives.\n"
              "inline constexpr unsigned short kLegacy[kStateCount] = {\n" + carray(fluid_legacy, 16) + "};\n")
    fl.append("// FlowingFluid.getFlowing(amount, falling) and getSource(falling), as fluid states:\n"
              "// kFlowingOf[family][falling][amount] (amount 1..8), kSourceOf[family][falling].\n"
              "inline constexpr unsigned char kFlowingOf[kFamilies][2][9] = {\n")
    for fam in flowing_of:
        fl.append("    {" + ", ".join("{" + ", ".join(str(x) for x in row) + "}" for row in fam) + "},\n")
    fl.append("};\ninline constexpr unsigned char kSourceOf[kFamilies][2] = {" + ", ".join(
        "{" + ", ".join(str(x) for x in fam) + "}" for fam in source_of) + "};\n\n}  // namespace proto::gen::fluid\n")

    o = [hdr, "".join(fl), """
// Per block state tables, indexed by state id. One byte (or two) per state and one table per
// question, so a scan over a section touches only the column it needs. Sources: Mojang's
// blocks.json for the ids, tools/mcgen/extract/Extract.java for the properties, the vanilla
// datapack for the tags.
namespace proto::gen::state {

"""]
    o.append(f"inline constexpr unsigned kCount = {n};\n")
    o.append(f"inline constexpr unsigned kBlockCount = {len(ext_blocks)};\n")
    o.append(f"inline constexpr unsigned kOcclusionTuples = {len(tuples)};\n")
    o.append(f"inline constexpr unsigned kCollisionShapes = {len(shapes)};\n")
    o.append("inline constexpr unsigned short kDynamicCollision = 0xFFFF;  // shape depends on position or entity\n")
    o.append(f"inline constexpr unsigned kFlowTuples = {len(flow_tuples)};\n")
    o.append(f"inline constexpr unsigned kFlowClasses = {len(class_ids)};\n\n")
    o.append("// kFlags[state]\n")
    for name, why in STATE_FLAGS:
        o.append(f"inline constexpr unsigned char {name} = 0x{bit[name]:02X};  // {why}\n")
    o.append("\n// kHooks[state]\n")
    for name, _, why in HOOK_FLAGS:
        o.append(f"inline constexpr unsigned char {name} = 0x{hbit[name]:02X};  // {why}\n")
    o.append("\n// kRedstone[state]\n")
    for name, why in REDSTONE_FLAGS:
        o.append(f"inline constexpr unsigned char {name} = 0x{redbit[name]:02X};  // {why}\n")
    o.append("\n// kRandom[state]\n")
    for name, why in RANDOM_FLAGS:
        o.append(f"inline constexpr unsigned char {name} = 0x{rbit[name]:02X};  // {why}\n")
    o.append("\n// kGrow[state]\n")
    for i, (name, why) in enumerate(GROW_FLAGS):
        o.append(f"inline constexpr unsigned char {name} = 0x{1 << i:02X};  // {why}\n")
    o.append("\n// kHolds[state]\n")
    for i, (name, _, why) in enumerate(HOLD_FLAGS):
        o.append(f"inline constexpr unsigned char {name} = 0x{1 << i:02X};  // {why}\n")
    o.append("\n// kTree[state]\n")
    for i, (name, _, why) in enumerate(TREE_FLAGS):
        o.append(f"inline constexpr unsigned char {name} = 0x{1 << i:02X};  // {why}\n")
    o.append("\n// kConnect[state]\n")
    for name, why in CONNECT_FLAGS:
        o.append(f"inline constexpr unsigned char {name} = 0x{cbit[name]:02X};  // {why}\n")
    o.append("\n// kWallAbove[state]\n")
    for name, why in WALL_ABOVE_FLAGS:
        o.append(f"inline constexpr unsigned char {name} = 0x{wbit[name]:02X};{'  // ' + why if why else ''}\n")
    o.append("\n// kFluidFacts[state]\n")
    for name, why in FLUID_FACT_FLAGS:
        o.append(f"inline constexpr unsigned char {name} = 0x{ffbit[name]:02X};  // {why}\n")
    o.append("""
inline constexpr unsigned char kFlags[] = {
#embed "state_flags.bin"
};
inline constexpr unsigned char kHooks[] = {
#embed "state_hooks.bin"
};
inline constexpr unsigned char kRandom[] = {
#embed "state_random.bin"
};
inline constexpr unsigned char kRedstone[] = {
#embed "state_redstone.bin"
};
// What a state gives of a signal: BlockState.getSignal(level, pos, direction) is the nibble `direction` of
// kSignalRows[kSignalRow[state]].weak, getDirectSignal the same of .strong - but for a state whose row is
// kSignalDynamic, which asks the level too (dust, a comparator, a trapped chest: server/redstone/signals.cpp). Row 0: nothing.
inline constexpr unsigned char kSignalDynamic = 0xFF;
inline constexpr unsigned char kSignalRow[] = {
#embed "state_signal.bin"
};
struct SignalRow {
    unsigned weak, strong;
};
inline constexpr SignalRow kSignalRows[] = {
SIGNAL_ROWS};
// BlockState.shouldRedstoneWireConnectTo(level, pos, direction): the bit of the direction, kWireConnectNone for none.
inline constexpr unsigned char kWireConnectNone = 0x40;
inline constexpr unsigned char kWireConnect[] = {
#embed "state_wire_connect.bin"
};
static_assert(sizeof kRedstone == kCount && sizeof kSignalRow == kCount && sizeof kWireConnect == kCount);
// BlockState.instrument(): the NoteBlockInstrument a note block over or under the state plays, by its ordinal - and
// the sound of each (sound_event ids).
inline constexpr unsigned char kInstrument[] = {
#embed "state_instrument.bin"
};
inline constexpr unsigned short kNoteSounds[] = {NOTE_SOUNDS};
// BlockState.getPistonPushReaction() (PushReaction's ordinals, the low three bits) - and kUnbreakable: its destroy
// speed is -1, no piston moves it.
inline constexpr unsigned char kPushPull = 0, kPushOnly = 1, kPopped = 2, kImmoveable = 3, kPushMask = 7, kUnbreakable = 8;
inline constexpr unsigned char kPush[] = {
#embed "state_push.bin"
};
// BlockState.isFaceSturdy(level, pos, direction, SupportType.FULL / CENTER): bit = direction. Asked
// of the state alone: a block whose support shape depends on where it is answers for nowhere.
// kSturdyCenter has two bits to spare, and they are: 0x40 BlockState.isSolid() (what a sign
// stands on or hangs against), 0x80 Block.isFaceFull(the collision shape, DOWN) (what a hanging
// sign hangs from with both chains).
inline constexpr unsigned char kSturdyFull[] = {
#embed "state_sturdy_full.bin"
};
inline constexpr unsigned char kSturdyCenter[] = {
#embed "state_sturdy_center.bin"
};
// BlockState.getMapColor: the MapColor a map draws the state with, by its id (0: none - a map looks
// through it at what is below).
inline constexpr unsigned char kMapColor[] = {
#embed "state_map_color.bin"
};
inline constexpr unsigned char kConnect[] = {
#embed "state_connect.bin"
};
inline constexpr unsigned char kWallAbove[] = {
#embed "state_wall_above.bin"
};
// ...and of a state with kWallAboveMoves, by where it is: kWallMovedStates names the states, in
// order; a state's row is 256 bytes, by (seed & 15) | (seed >> 8 & 15) << 4 of Mth.getSeed(x, 0, z).
inline constexpr unsigned short kWallMovedStates[] = {WALL_MOVED_STATES};
inline constexpr unsigned char kWallAboveMoved[] = {
#embed "state_wall_moved.bin"
};
// What a plant may stand on (VegetationBlock.mayPlaceOn): a bit a rule - a tag of blocks, mostly -
// and BlockInfo::alt[0] of a plant is the bit of its own. Nothing here names a rule: the plant does.
// (Two bytes a state, the low one first: sixteen rules.)
inline constexpr unsigned char kSupportBytes[] = {
#embed "state_support.bin"
};
struct SupportTable {
    constexpr unsigned operator[](unsigned long state) const {
        return kSupportBytes[2 * state] | static_cast<unsigned>(kSupportBytes[2 * state + 1]) << 8;
    }
};
inline constexpr SupportTable kSupport;
inline constexpr unsigned char kGrow[] = {
#embed "state_grow.bin"
};
inline constexpr unsigned char kHolds[] = {
#embed "state_holds.bin"
};
inline constexpr unsigned char kTree[] = {
#embed "state_tree.bin"
};
// MultifaceBlock.canAttachTo: Block.isFaceFull of the state's support shape or of its collision shape, bit =
// direction (the face) - what a vine hangs on. And 0x40: BlockState.isSolidRender() (what a mushroom stands on).
inline constexpr unsigned char kSolidRender = 0x40;
inline constexpr unsigned char kFaceFull[] = {
#embed "state_face_full.bin"
};
// What a state is to somebody who looks for a place to stand up (DismountHelper.findSafeDismountLocation,
// for a player): out of a bed, and where it comes back to one.
inline constexpr unsigned char kStandDangerous = 1;  // EntityType.isBlockDangerous: it burns or pricks
inline constexpr unsigned char kStandNoFloor = 2;    // DismountHelper.nonClimbableShape: a ladder, an open trapdoor - no floor
inline constexpr unsigned char kStandNoSpawn = 4;    // #invalid_spawn_inside
inline constexpr unsigned char kStandRespawnIn = 8;  // Block.isPossibleToRespawnInThis: one may come back standing in it
inline constexpr unsigned char kStand[] = {
#embed "state_stand.bin"
};
// emission << 4 | dampening  (BlockState.getLightEmission() / getLightDampening())
inline constexpr unsigned char kLight[] = {
#embed "state_light.bin"
};
// Occlusion tuple: which of the 6 faces carry a light-occluding shape. 0 = none, which is every
// state for which LightEngine.isEmptyShape() holds.
inline constexpr unsigned char kOcclusion[] = {
#embed "state_occlusion.bin"
};
inline constexpr unsigned char kBlockBytes[] = {
#embed "state_block.bin"
};
inline constexpr unsigned char kCollisionBytes[] = {
#embed "state_collision.bin"
};
// The fluid state a block state holds (BlockState.getFluidState()): an index into fluid::k*.
inline constexpr unsigned char kFluid[] = {
#embed "state_fluid.bin"
};
inline constexpr unsigned char kFluidFacts[] = {
#embed "state_fluid_facts.bin"
};
// Which tuple of face layers the state's collision shape has: kFlowFace[kFlowFaces[state]].
inline constexpr unsigned char kFlowFaces[] = {
#embed "state_flow.bin"
};
static_assert(sizeof kFlags == kCount && sizeof kLight == kCount && sizeof kOcclusion == kCount);
static_assert(sizeof kHooks == kCount && sizeof kRandom == kCount && sizeof kSturdyFull == kCount && sizeof kSturdyCenter == kCount);
static_assert(sizeof kConnect == kCount && sizeof kWallAbove == kCount && sizeof kSupportBytes == 2 * kCount && sizeof kStand == kCount);
static_assert(sizeof kBlockBytes == 2 * kCount && sizeof kCollisionBytes == 2 * kCount);
static_assert(sizeof kFluid == kCount && sizeof kFluidFacts == kCount && sizeof kFlowFaces == kCount);
// What a look is stopped by: the state's outline shape (kOutlineBoxes: BlockState.getShape for
// nobody in particular), and the shape that says which face of it was clicked where it is
// hollow (kInteractionBoxes: getInteractionShape). kOutlineMoves: vanilla moves the outline by
// where the block stands (BlockState.getOffset) - here it is as in the middle of its cell.
inline constexpr unsigned char kOutlineBytes[] = {
#embed "state_outline.bin"
};
static_assert(sizeof kOutlineBytes == 2 * kCount);
inline constexpr unsigned kOutlineMask = 0x0FFF, kInteractionShift = 12, kInteractionMask = 0x7, kOutlineMoves = 0x8000;

constexpr unsigned u16_at(const unsigned char* t, unsigned i) { return t[2 * i] | static_cast<unsigned>(t[2 * i + 1]) << 8; }
constexpr unsigned block_of(unsigned state) { return u16_at(kBlockBytes, state); }
constexpr unsigned collision_of(unsigned state) { return u16_at(kCollisionBytes, state); }
constexpr unsigned outline_of(unsigned state) { return u16_at(kOutlineBytes, state); }
// What Level.removeBlock() leaves: air, or the block of the fluid the state held (a waterlogged one's water).
constexpr unsigned fluid_legacy_of(unsigned state) { return fluid::kLegacy[kFluid[state]]; }

// Direction order of everything indexed by direction (net.minecraft.core.Direction ordinals).
enum Direction : unsigned char { kDown, kUp, kNorth, kSouth, kWest, kEast };

// LightEngine.shapeOccludes(from, to, direction) ==
//   kOccludes[kOcclusion[from]][direction] >> kOcclusion[to] & 1
// precomputed with Shapes.faceShapeOccludes() over every pair of face shapes.
inline constexpr unsigned long long kOccludes[kOcclusionTuples][6] = {
""".replace("{WALL_MOVED_STATES}", "{" + ", ".join(str(state) for state, _ in sorted(wall_moved)) + "}")
             .replace("SIGNAL_ROWS", "".join(f"    {{0x{w:06X}, 0x{g:06X}}},\n" for w, g in signal_rows))
             .replace("NOTE_SOUNDS", ", ".join(str(x) for x in note_sounds)))
    for row in matrix:
        o.append("    {" + ", ".join(f"0x{m:X}ull" for m in row) + "},\n")
    o.append("""};

// FlowingFluid.canPassThroughWall(direction, from, to) ==
//   !(kFlowCovers[kFlowFace[kFlowFaces[from]][direction]] >> kFlowFace[kFlowFaces[to]][direction ^ 1] & 1)
// precomputed with Shapes.mergedFaceOccludes() over every pair of collision shapes: the class of
// the layer of cells a shape has at each of its six faces, and which two classes cover a face
// between them.
inline constexpr unsigned char kFlowFace[kFlowTuples][6] = {
""")
    for row in flow_tuples:
        o.append("    {" + ", ".join(str(c) for c in row) + "},\n")
    o.append("};\ninline constexpr unsigned long long kFlowCovers[kFlowClasses] = {\n")
    for k in range(0, len(flow_covers), 4):
        o.append("    " + ", ".join(f"0x{m:X}ull" for m in flow_covers[k:k + 4]) + ",\n")
    o.append("};\n\n}  // namespace proto::gen::state\n")
    files["block_data.hpp"] = "".join(o)

    # ---- cold tables
    def item_default_components(name: str) -> dict:
        path = comp_dir / (name.split(":", 1)[1] + ".json")
        if not path.exists():
            die(f"no default components for {name} - run: mcgen.py reports")
        return json.loads(path.read_text())["components"]

    def sound(name: str) -> int:
        if name not in sound_ids:
            die(f"unknown sound event {name}")
        return sound_ids[name]

    overworld_attributes = json.loads(vanilla.zip.read("data/minecraft/dimension_type/overworld.json"))["attributes"]

    # What a bed is for where it stands is the BedRule of the environment attribute its class names - which is the
    # block's (bed_rule::kStraw), and what that rule says is its dimension's (dimension::Type::bed_rules).
    def bed_alt(name: str, gb: dict) -> list:
        attribute, height, destroyed = gen_game.BED_RULES[gb["class"][0]]
        bits = BED_RULE_ATTRIBUTES.index(attribute) | (2 if destroyed == "blast" else 0)
        # AbstractBedBlock.getSleepHeight: the top of the shape. One height a block, in sixteenths.
        shapes, outline = game["states"]["shapes"], game["states"]["columns"]["outline_shape"]
        tops = {"head": set(), "foot": set()}
        for s in blocks[name]["states"]:
            tops[s["properties"]["part"]].add(max(box[4] for box in shapes[outline[s["id"]]]))
        top = max(tops["foot"])
        if len(tops["foot"]) != 1 or (height == "own" and tops["head"] != tops["foot"]) or top * 16 != int(top * 16):
            die(f"{name}: a bed whose halves lie at two heights, or at one that is no sixteenth")
        # Block.spawnDestroyParticles is level event 2001; StrawBedBlock's own is 2014, and to everybody.
        event = {"Block": 2001, "StrawBedBlock": 2014}.get(gb["hooks"].get("spawnDestroyParticles", "Block"))
        if event is None:
            die(f"{name}: spawnDestroyParticles of {gb['hooks']['spawnDestroyParticles']} is not read")
        return [bits, int(top * 16), event]

    entity_tags = vanilla.tags("entity_type")

    def entity_tag(tag: str, depth: int = 0) -> set[str]:
        """Members of an entity type tag, nested tags resolved."""
        tag = with_ns(tag)
        if depth > 8 or tag not in entity_tags:
            die(f"entity type tag #{tag} is missing or recursive")
        out: set[str] = set()
        for value in entity_tags[tag]:
            value = value["id"] if isinstance(value, dict) else value
            out |= entity_tag(value[1:], depth + 1) if value.startswith("#") else {with_ns(value)}
        return out

    info = [hdr, """
// Layout of the cold per-block / per-item tables (the tables themselves are in block_tables.hpp).
namespace proto::gen {

struct BlockInfo {
    unsigned short first_state, state_count, default_state;
    unsigned short item;        // item that places it, 0 (minecraft:air) = none
    unsigned short flags;       // kPlace* kind in the low bits, then the k* bits below
    unsigned short alt[3];      // states its placement kind chooses between (see kPlace*) - and then, by kind:
                                // kSpreading: [2] the soil it dies into
                                // kPlant, kSegmented, kDoublePlant, kTallSeagrass: [0] the bit of state::kSupport the state
                                //   under it must have; kSmallDripleaf: [0] the same, [1] the bit it asks for in water
                                // kGate, kTrapdoor, kDoor: [0] the sound of its opening, [1] of its closing,
                                //   [2] kOpensByHand | kOpensByWind
                                // kCrop: (and 0x200 / 0x400 in [1]: what bone meal adds - a third of two to five, or one)
                                // kSpeleothem: [0] the block it grows under, [1] how long a column that hangs grows,
                                //   [2] the level event of one that broke where it fell
                                // kCrop: [1] the age it grows to, and 0x100 if its random
                                //   tick draws one in three first, [2] the state it is at that age where that is another block
                                // kStem: [0] its fruit, [1] the first state of the attached stem (facing north, south, west,
                                //   east); kAttachedStem: [0] its fruit, [1] the stem as it is when it has grown
                                // kFarmland: [0] the block it is again when it cannot stay (dirt)
                                // kBrushable: [0] the block it is once it is brushed out, [1] the sound of a brush on it,
                                //   [2] of the last stroke (which nothing plays: BrushableBlock.getBrushCompletedSound)
                                // kCampfire: [0] what a tick in it takes of what lives (fireDamage)
                                // kBed: [0] which BedRule of its dimension's is its, and what its class does where that
                                //   destroys it (bed_rule::kStraw, kBlasts), [1] how high one lies in it, in
                                //   sixteenths of a block (getSleepHeight), [2] the level event its breaking is seen by
    unsigned short next_stage;  // WeatheringCopper.getNext() of a block that weathers: the first state of the block it
                                // becomes, with the properties it has (+ state - first_state); 0: it does not
    unsigned short place_sound, break_sound, fall_sound;  // sound_event registry ids (SoundType: placed, broken, landed on)
    float sound_volume, sound_pitch;
    float explosion_resistance; // Block.getExplosionResistance()
    float speed_factor;         // Block.getSpeedFactor(): what an entity in or on it keeps of its horizontal speed
    float bounce;               // Block.getBounceRestitution(): what an entity landing on it keeps of its fall
    unsigned char kind;         // block_kind::*: the behaviour the server implements for its class
    unsigned char block_entity; // block_entity_type id of its block entity, kNoBlockEntity without one
    unsigned char weather;      // ChangeOverTimeBlock.getAge() of a WeatheringCopper block, ordinal + 1; 0: it is none
    unsigned short wet_stride;  // of a ported SimpleWaterloggedBlock: what its `waterlogged` adds to a state - a wet
                                // state plus this is the same block dry (the values are true, false); 0: it is none
    unsigned short step_sound;  // sound_event registry id: SoundType's of a step on it (not beside the others: these two
                                // bytes were padding)
};
static_assert(sizeof(BlockInfo) == 52);
struct ItemInfo {
    unsigned short block;       // block a BlockItem places, kNoBlock = not a block item
    unsigned short equip_sound; // sound_event id of the default EQUIPPABLE's equip sound (0 without one)
    unsigned char max_stack;    // default MAX_STACK_SIZE
    unsigned char flags;
    unsigned char equip_slot;   // EquipmentSlot ordinal of the default EQUIPPABLE, kNoEquipSlot without one
    unsigned char attack_swing; // default ATTACK_ANIMATION: SwingAnimationType id << kSwingTypeShift | ticks
    unsigned short fuel_ticks;  // default COOKING_FUEL burn time in a furnace, 0 = not a fuel
    unsigned short fuel_ticks_fast;  // ...and in a smoker or a blast furnace, where it also cooks kFastCookingSpeed times as fast
    unsigned short remainder;   // Item.getCraftingRemainder(): what crafting or burning it leaves, 0 = nothing
    unsigned char kind;         // item_kind::*: the class whose use the server implements
};
inline constexpr unsigned short kNoBlock = 0xFFFF;
inline constexpr unsigned short kOpensByHand = 1;  // BlockSetType.canOpenByHand
inline constexpr unsigned short kOpensByWind = 2;  // BlockSetType.canOpenByWindCharge
// BedRule, as dimension::Type::bed_rules has it (a dimension's): when one may sleep in it and when it
// becomes the place its sleeper comes back to (BedRule.Rule, two bits each), and what becomes of it.
namespace bed_rule {
inline constexpr unsigned short kAlways = 0, kWhenDark = 1, kNever = 2;  // BedRule.Rule
inline constexpr unsigned short kSleepMask = 3;        // can_sleep
inline constexpr unsigned short kSpawnShift = 2;       // can_set_spawn, above it
inline constexpr unsigned short kDestroyOnUse = 16;    // destroy_on_use: a click destroys it (BedBlock: and explodes)
inline constexpr unsigned short kDestroyOnLeave = 32;  // destroy_on_leave: gone when its sleeper rises
inline constexpr unsigned short kErrorMessage = 64;    // error_message: block.minecraft.bed.no_sleep
// BlockInfo::alt[0] of a bed: which of the two rules is its (getBedEnvironmentAttribute), and what its
// class does where that rule destroys it.
inline constexpr unsigned short kStraw = 1;   // gameplay/straw_bed_rule, bed_rules[1]; else gameplay/bed_rule, [0]
inline constexpr unsigned short kBlasts = 2;  // BedBlock: destroyOnUse blows up, destroyOnLeave is nothing; else
                                              // StrawBedBlock: both are destroyBed - heard, and gone
}  // namespace bed_rule
inline constexpr unsigned char kNoBlockEntity = 0xFF;
inline constexpr unsigned char kNoEquipSlot = 0xFF;
inline constexpr float kFastCookingSpeed = %sf;  // AbstractFurnaceBlockEntity.getSpeedMultiplier of a fuel in a smoker or a blast furnace
inline constexpr unsigned kSwingTypeShift = 6;
inline constexpr unsigned char kSwingTicksMask = 0x3F;
struct Box {
    double min[3], max[3];      // x, y, z in block units
};

namespace block_flag {
""".replace("%sf", cfloat(gen_game.FAST_COOKING_SPEED) + "f")]
    for name, value, why in BLOCK_FLAGS:
        info.append(f"inline constexpr unsigned short {name} = 0x{value:X};  // {why}\n")
    info.append("}  // namespace block_flag\nnamespace item_flag {\n")
    for name, value, why in ITEM_FLAGS:
        info.append(f"inline constexpr unsigned char {name} = 0x{value:X};  // {why}\n")
    info.append("}  // namespace item_flag\n\n// ItemInfo::kind: item classes whose use the server implements (gen_game.PORTED_ITEMS).\n"
                "namespace item_kind {\n")
    for i, kind in enumerate(gen_game.ITEM_KINDS):
        info.append(f"inline constexpr unsigned char {kind} = {i};\n")
    use = sum(1 << gen_game.ITEM_KINDS.index(kind) for kind in {kind for kind, hooks in gen_game.PORTED_ITEMS.values() if "use" in hooks})
    if use & 1 or len(gen_game.ITEM_KINDS) > 64:
        die("an item whose class has a `use` of its own and no kind of its own: item::uses_itself asks the kind")
    info.append("// A bit for each kind whose class has a `use` of its own: Item.use, which goes by the stack's components, is not asked of one.\n"
                f"inline constexpr unsigned long long kUseTheirOwn = 0x{use:X}ull;\n")
    info.append("}  // namespace item_kind\n\n// BlockInfo::kind: block classes the server has a port of.\nnamespace block_kind {\n")
    for i, kind in enumerate(gen_game.BLOCK_KINDS):
        info.append(f"inline constexpr unsigned char {kind} = {i};\n")
    info.append("}  // namespace block_kind\n\n"
                "// Block state layouts the server computes states from:\n"
                "//   state = kFirst + sum over properties of (value index * stride)\n"
                "// with the values of each property in the order of its comment.\nnamespace props {\n")
    for name, layout in gen_game.STATE_LAYOUTS.items():
        gb = game["blocks"][name]
        have = [(p["name"], p["values"]) for p in gb["properties"]]
        if have != layout or gb["first_state"] != first[name]:
            die(f"{name}: its block state properties are {have}, the server's port expects {layout}")
        info.append(f"namespace {name.split(':', 1)[1]} {{\ninline constexpr unsigned kFirst = {gb['first_state']};\n")
        for p in gb["properties"]:
            info.append(f"inline constexpr unsigned k{p['name'].capitalize()}Stride = {p['stride']};  // {', '.join(p['values'])}\n")
        info.append(f"}}  // namespace {name.split(':', 1)[1]}\n")
    for family, (classes, layout) in gen_game.FAMILY_LAYOUTS.items():
        members = [b["name"] for b in ext_blocks if game["blocks"][b["name"]]["class"][0] in classes]
        if not members or {game["blocks"][m]["class"][0] for m in members} != classes:
            die(f"props::{family}: no block of one of {sorted(classes)}")
        for name in members:
            have = [(p["name"], p["values"]) for p in game["blocks"][name]["properties"]]
            if have != [(k, list(vals)) for k, vals in layout] or not ported_of[name]:
                die(f"{name}: its block state properties are {have}, the server's port of its family expects {layout}")
        strides = {(p["name"], p["stride"]) for m in members for p in game["blocks"][m]["properties"]}
        if len(strides) != len(layout):
            die(f"props::{family}: its blocks do not share one layout")
        info.append(f"namespace {family} {{  // {', '.join(sorted(classes))}\n")
        for p in game["blocks"][members[0]]["properties"]:
            pname = "".join(part.capitalize() for part in p["name"].split("_"))
            info.append(f"inline constexpr unsigned k{pname}Stride = {p['stride']};  // {', '.join(p['values'])}\n")
        info.append(f"}}  // namespace {family}\n")
    info.append("}  // namespace props\n\n")
    # DispenserBlock.DISPENSER_REGISTRY: the items a dispenser does something of its own with (the rest it drops,
    # or - what is worn - puts on whoever stands before it).
    registry = game["statics"]["net.minecraft.world.level.block.DispenserBlock"]["DISPENSER_REGISTRY"]
    special = sorted(item_ids[name] for name in registry)
    if len(special) < 40 or "minecraft:tnt" not in registry or "minecraft:bucket" not in registry:
        die("DispenserBlock.DISPENSER_REGISTRY: not what server/redstone/dispensers.cpp takes it for")
    # ProjectileDispenseBehavior, of the items whose projectile the server has (gen_game.DISPENSER_SHOTS): how hard
    # and how wide (ProjectileItem.DispenseConfig). Where it leaves (positionFunction) and what is heard
    # (overrideDispenseEvent) are the default's, which server/redstone/dispensers.cpp is written to: an item that says
    # otherwise - or a class that makes a config of its own - stops the generator.
    shots = []
    for name in sorted(registry, key=item_ids.get):
        behaviour = registry[name]
        kind = gen_game.ported_item(game["items"][name])
        if behaviour.get("class") != "ProjectileDispenseBehavior":
            if kind in gen_game.DISPENSER_SHOTS:
                die(f"{name}: a dispenser does not shoot it any more ({behaviour.get('class')}) - read DispenseItemBehavior.bootStrap")
            continue
        if kind not in gen_game.DISPENSER_SHOTS:
            continue
        config = behaviour["dispenseConfig"]
        event = gen_game.DISPENSER_EVENTS.get(kind)
        if (config != {"uncertainty": config["uncertainty"], "power": config["power"]} | ({"overrideDispenseEvent": event} if event else {}) or
                behaviour["projectileItem"] != name):
            die(f"{name}: its DispenseConfig is {config} - server/redstone/dispensers.cpp knows the default's position and event, and those of DISPENSER_EVENTS")
        shots.append((item_ids[name], gen_game.DISPENSER_SHOTS[kind], config["power"], config["uncertainty"], name))
    if {k for _, k, _, _, _ in shots} != set(gen_game.DISPENSER_SHOTS.values()):
        die("gen_game.DISPENSER_SHOTS: a kind of item there is shot by no dispenser")
    info.append("// DispenserBlock.DISPENSER_REGISTRY: the items with a dispense behaviour of their own, in id order.\n"
                f"namespace dispenser {{\ninline constexpr unsigned short kSpecial[{len(special)}] = {{" +
                ", ".join(map(str, special)) + "};\n"
                "// ProjectileDispenseBehavior of what flies here: the item, what it is shot as (server/redstone/dispensers.cpp),\n"
                "// and its DispenseConfig - power and uncertainty; in id order.\n"
                "enum : unsigned char { kShootArrow, kShootSnowball, kShootEgg, kShootSplashPotion, kShootLingeringPotion,\n"
                "                       kShootExperienceBottle, kShootRocket, kShootWindCharge, kShootFireCharge };\n"
                "struct Shot {\n    unsigned short item;\n    unsigned char what;\n    float power, uncertainty;\n};\n"
                f"inline constexpr Shot kShots[{len(shots)}] = {{\n" +
                "".join(f"    {{{i}, {what}, {cfloat32(power)}, {cfloat32(unc)}}},  // {name.split(':', 1)[1]}\n"
                        for i, what, power, unc, name in shots) +
                "};\n}  // namespace dispenser\n\n")
    # What a sulfur cube swallows (SulfurCube.isSwallowableItem; DispenserBlock.getDefaultDispenseMethod), what shears take off a
    # copper golem (CopperGolem.readyForShearing).
    item_tags = flatten_tags(vanilla.tags("item"), item_ids, "minecraft:item")
    for const, tag, what in (("kSulfurCubeSwallowable", "sulfur_cube_swallowable", "SulfurCube.isSwallowableItem"),
                             ("kShearableFromCopperGolem", "shearable_from_copper_golem", "CopperGolem.readyForShearing")):
        if not item_tags.get(f"minecraft:{tag}"):
            die(f"the item tag #{tag} is gone, or empty: {what} asked it - read it again")
        ids = sorted(item_tags[f"minecraft:{tag}"])
        info.append(f"// ItemTags.{tag.upper()} ({what}): item ids, sorted.\n"
                    f"inline constexpr unsigned short {const}[{len(ids)}] = {{" + ", ".join(map(str, ids)) + "};\n")
    # MobBucketItem: who is in it, what is poured out with it - water, or nothing - and how that sounds.
    entity_type_ids = {n: e["protocol_id"] for n, e in static_regs["minecraft:entity_type"]["entries"].items()}
    buckets = []
    for name in sorted(item_ids, key=item_ids.get):
        if gen_game.ported_item(game["items"][name]) != "kMobBucket":
            continue
        fields = game["items"][name]["fields"]
        if set(fields) != {"content", "type", "emptySound"} or fields["content"] not in ("minecraft:water", "minecraft:empty"):
            die(f"{name}: a MobBucketItem of {fields} - server/items/mob_buckets.cpp knows a mob, a sound, and water or nothing")
        buckets.append(f"    {{{item_ids[name]}, {entity_type_ids[fields['type']]}, {sound_ids[fields['emptySound']]}, "
                       f"{str(fields['content'] == 'minecraft:water').lower()}}},  // {name.split(':', 1)[1]}\n")
    info.append("\nnamespace mob_bucket {  // MobBucketItem, in id order\nstruct Row {\n    unsigned short item, type, empty_sound;\n"
                f"    bool water;  // BucketItem.content: water - or nothing\n}};\ninline constexpr Row kRows[{len(buckets)}] = {{\n" +
                "".join(buckets) + "};\n}  // namespace mob_bucket\n\n}  // namespace proto::gen\n")
    files["block_info.hpp"] = "".join(info)

    t = [hdr, """
#include <string_view>

#include "block_info.hpp"

// Cold per-block / per-item tables. Large and rarely read: include from exactly one .cpp.
namespace proto::gen {

"""]

    bf = {name: value for name, value, _ in BLOCK_FLAGS}
    custom_clone = blocks_with_custom_clone(v["id"], {b["class"] for b in ext_blocks})
    kinds = [0] * (bf["kPlaceMask"] + 1)
    placeable_names: set[str] = set()
    be_ids = {n: e["protocol_id"] for n, e in static_regs["minecraft:block_entity_type"]["entries"].items()}
    signal_hooks = ("isSignalSource", "ownSignal", "getSignal", "getDirectSignal")
    drop_hooks = ("dropFromExplosion", "onExplosionHit", "getExplosionResistance", "getDrops", "getSpeedFactor",
                  "getBounceRestitution")
    default_states = {b["name"]: b["default_state"] for b in ext_blocks}
    meals: list = []    # (first state, meal::k*, a state, block)
    pots: list = []     # (item, the potted block's state, block)

    def default_of(block_name: str) -> int:
        if block_name not in default_states:
            die(f"a block's fields name {block_name}, which is no block")
        return default_states[block_name]

    # StandingAndWallBlockItem: the standing block and the wall block of one item, by either's name.
    torch_pairs: dict[str, tuple[str, str]] = {}
    for it in game["items"].values():
        if it["class"][0] in ("StandingAndWallBlockItem", "PlayerHeadItem", "BannerItem"):
            standing, wall = it["fields"]["block"], it["fields"]["wallBlock"]
            pair_kind = (ported_of.get(standing) or (None,))[0]
            if pair_kind not in ("kTorch", "kSign", "kCoral", "kRedstoneTorch", "kSkull", "kBanner"):
                continue
            want = {"kTorch": "kWallTorch", "kSign": "kWallSign", "kCoral": "kCoralWallFan",
                    "kRedstoneTorch": "kRedstoneWallTorch", "kSkull": "kWallSkull", "kBanner": "kWallBanner"}[pair_kind]
            if it["fields"]["attachmentDirection"] != "DOWN" or (ported_of.get(wall) or (None,))[0] != want:
                die(f"{it['name']}: a torch or sign item that hangs, or whose wall block is not the ported wall block")
            torch_pairs[standing] = torch_pairs[wall] = (standing, wall)
        elif it["class"][0] == "HangingSignItem":   # ...and the two blocks of a hanging sign: under a ceiling, between walls
            ceiling, wall = it["fields"]["block"], it["fields"]["wallBlock"]
            if (it["fields"]["attachmentDirection"] != "UP" or (ported_of.get(ceiling) or (None,))[0] != "kHangingSign" or
                    (ported_of.get(wall) or (None,))[0] != "kWallHangingSign"):
                die(f"{it['name']}: a hanging sign item whose blocks are not the two ported hanging sign blocks")
            torch_pairs[ceiling] = torch_pairs[wall] = (ceiling, wall)
    weather_states = [c["name"] for c in game["enums"]["net.minecraft.world.level.block.WeatheringCopper$WeatherState"]]
    weathering_next = game["statics"]["net.minecraft.world.level.block.WeatheringCopper"]["NEXT_BY_BLOCK"]
    wax_off = game["statics"]["net.minecraft.world.item.HoneycombItem"]["WAX_OFF_BY_BLOCK"]
    copper_chests = tagged("copper_chests")
    wind_proof = tagged("blocks_wind_charge_explosions")
    t.append(f"inline constexpr BlockInfo kBlocks[{len(ext_blocks)}] = {{\n")
    no_bone_meal: set[str] = set()
    for b in ext_blocks:
        name = b["name"]
        item = ext_items.get(b["item"])
        gb = game["blocks"][name]
        ported = ported_of[name]
        kind = placement_kind(b, item if b["item"] != "minecraft:air" else None, ported)
        kinds[kind] += 1
        if kind:
            placeable_names.add(name)
        # What the entity and explosion code reads off a block that can be in the world. A hook
        # that would answer otherwise than the tables below has to be ported first. (What a block
        # drops is its loot table's, every block's: gen_mining.LootCompiler.)
        if kind:
            cls = gb["class"][0]
            # (What it gives of a signal is a row of state::kSignalRows, or the code's: gen_game.SIGNALS, above.)
            if any(h in gb["hooks"] for h in signal_hooks) and not ported:
                die(f"{name}: a placeable block with a redstone signal of its own ({cls}), and its class is not ported")
            # (StairBlock.getExplosionResistance is its base block's: what blockdata.json has, and the
            # same as its own setting - checked below.)
            overridden = [h for h in drop_hooks if h in gb["hooks"] and (h, gb["hooks"][h]) != ("getExplosionResistance", "StairBlock")]
            overridden = [h for h in overridden if (h, gb["hooks"][h] in gen_game.EXPLOSION_HIT_PORTED) != ("onExplosionHit", True)]
            # (ShulkerBoxBlock.getDrops offers its stacks as the dynamic drop "contents", which no table of the jar
            # asks for: its tables copy the block entity's components - gen_mining.READ_COPIES, which stops at another.)
            overridden = [h for h in overridden if (h, gb["hooks"][h]) != ("getDrops", "ShulkerBoxBlock")]
            # (DecoratedPotBlock.getDrops offers its sherds as the dynamic drop "sherds", which its table asks for of a
            # cracked one: gen_mining.READ_DYNAMIC, loot::Drop::dynamic.)
            overridden = [h for h in overridden if (h, gb["hooks"][h]) != ("getDrops", "DecoratedPotBlock")]
            # (BeehiveBlock.getDrops lets the bees out when what blew it up was TNT, a creeper, a wither or its skull, a
            # minecart of TNT - Game::explode - and drops what its table says; its onExplosionHit is Block's, then the
            # bees about it are angered - Game::anger_bees_near.)
            overridden = [h for h in overridden if (h, gb["hooks"][h]) not in (("getDrops", "BeehiveBlock"),
                                                                                ("onExplosionHit", "BeehiveBlock"))]
            # (CreakingHeartBlock.onExplosionHit is Block's too, behind its own: the creaking it made is gone, and a player who
            # had it blown up is given its experience - Game::heart_blown_up.)
            overridden = [h for h in overridden if (h, gb["hooks"][h]) != ("onExplosionHit", "CreakingHeartBlock")]
            if overridden and cls != "TntBlock":
                die(f"{name}: a placeable block that overrides {overridden}")
            # (TntBlock.dropFromExplosion is false: it is primed instead - wasExploded, in Game::explode.)
            if ("SlabBlock" in gb["class"]) != ((ported or (None,))[0] == "kSlab"):
                die(f"{name}: SlabBlock and block_kind::kSlab are not the same blocks")
        be = gb.get("block_entity_type")
        if (be is not None) != bool(b["entity_block"]) or (be is not None and be_ids[be] >= 0xFF):
            die(f"{name}: block entity type {be} against entity_block={b['entity_block']}")
        settings = gb["settings"]
        if settings["explosionResistance"] != b["explosion_resistance"]:
            die(f"{name}: blockdata.json and gamedata disagree on its explosion resistance")
        alt = [0, 0, 0]
        own_kind = ported[0] if ported else "kPlain"
        if kind == 2:
            alt = list(b["axis_states"])
        elif kind == bf["kPlaceSnowy"]:
            snowy = {s["properties"]["snowy"]: s["id"] for s in blocks[name]["states"]}
            if set(blocks[name]["properties"]) != {"snowy"}:
                die(f"{name}: a SnowyBlock with more properties than `snowy`")
            alt = [snowy["false"], snowy["true"], default_of(gb["fields"]["baseBlock"]) if own_kind == "kSpreading" else 0]
        elif kind in (bf["kPlaceTorch"], bf["kPlaceSign"], bf["kPlaceHangingSign"], bf["kPlaceRedstoneTorch"]):
            pair = torch_pairs.get(name)
            if pair is None:
                die(f"{name}: a torch or a sign that no StandingAndWallBlockItem places")
            alt = [default_of(pair[0]), first[pair[1]], 0]
        elif kind in (bf["kPlaceHead"], bf["kPlaceBanner"]):
            pair = torch_pairs.get(name)
            if pair is None:
                die(f"{name}: a head or a banner that no StandingAndWallBlockItem places")
            alt = [first[pair[0]], first[pair[1]], 0]
        elif own_kind in ("kCoralBlock", "kCoral", "kCoralWallFan"):
            # A coral: alt = [the standing block's first state and the wall block's, of a fan (its item places either),
            # the first state of what it dies into - 0 for the dead]. A dead one has the properties of the living.
            dead = gb["fields"].get("deadBlock")
            if dead is not None and game["blocks"][dead]["properties"] != gb["properties"]:
                die(f"{name}: dies into {dead}, which has other properties")
            if (own_kind == "kCoralBlock") != (b["id"] in tagged("coral_blocks")):
                die(f"{name}: CoralBlock and #coral_blocks are not the same blocks - a sea pickle reads the tag off the kind")
            if kind == bf["kPlaceCoralFan"]:
                pair = torch_pairs.get(name)
                if pair is None or any(first[x] != default_of(x) for x in pair):
                    die(f"{name}: a coral fan that no StandingAndWallBlockItem places, or whose default state is not its first")
                alt = [first[pair[0]], first[pair[1]], 0]
            alt[2] = first[dead] if dead is not None else 0
        elif kind == bf["kPlaceConcretePowder"]:
            alt = [default_of(gb["fields"]["concrete"]), 0, 0]
        elif own_kind == "kBrushable":
            # BrushableBlock: what is left of it once it is brushed out, and what a brush sounds like on it.
            dusted = [p["values"] for p in gb["properties"]]
            if dusted != [["0", "1", "2", "3"]]:
                die(f"{name}: a BrushableBlock whose states are not `dusted` 0..3")
            alt = [default_of(gb["fields"]["turnsInto"]), sound(gb["fields"]["brushSound"]), sound(gb["fields"]["brushCompletedSound"])]
        elif own_kind == "kChest":
            # ChestBlock.getOpenChestSound / getCloseChestSound, and for a copper chest
            # HoneycombItem.WAX_OFF_BY_BLOCK: what it is without its wax - withPropertiesOf is
            # the same offset from the first state (props::chest is one layout for all of them).
            copper = "CopperChestBlock" in gb["class"]
            if copper != (b["id"] in copper_chests) or (not copper and gb["class"][0] not in ("ChestBlock", "TrappedChestBlock")):
                die(f"{name}: CopperChestBlock and #copper_chests are not the same blocks - chestCanConnectTo is read off the class")
            waxed = copper and "WeatheringCopper" not in gb["interfaces"]
            bare = wax_off.get(name)
            if waxed != (bare is not None) or (waxed and (
                    game["blocks"][bare]["class"][0] != "WeatheringCopperChestBlock" or
                    game["blocks"][bare]["fields"]["weatherState"] != gb["fields"]["weatherState"])):
                die(f"{name}: a waxed copper chest without an unwaxed one of its age, or the other way round")
            alt = [sound(gb["fields"]["openSound"]), sound(gb["fields"]["closeSound"]), first[bare] if waxed else 0]
        elif own_kind == "kCrop":
            # The state of an age is first_state + age: `age` is the one property, from 0.
            top, draws, grown, meal = gen_game.CROPS[gb["class"][0]]
            ages = [p["values"] for p in gb["properties"] if p["name"] == "age"]
            if len(gb["properties"]) != 1 or not ages or ages[0] != [str(a) for a in range(top + (0 if grown else 1))]:
                die(f"{name}: a crop whose states are not its ages 0..{top}")
            alt = [0, top | (0x100 if draws else 0) | meal, default_of(grown) if grown else 0]
        elif own_kind == "kSpeleothem":
            # isSpeleothemWithDirection asks #speleothems: the blocks of the class, which the port knows by their
            # layout (props::sulfur_spike, props::pointed_dripstone).
            classed = {x["id"] for x in ext_blocks if "SpeleothemBlock" in game["blocks"][x["name"]]["class"]}
            if tagged("speleothems") != classed or len(classed) != 2:
                die(f"{name}: #speleothems is not the sulfur spike and the pointed dripstone - server/blocks/speleothems.cpp names the two")
            length, event = gen_game.SPELEOTHEMS[gb["class"][0]]
            alt = [gb["fields"]["blockToGrowOn"]["state"], length, event]
        elif own_kind in ("kStem", "kAttachedStem"):
            # What a stem stands on and what its fruit lies on are tags its block names, one a fruit: they
            # are the tags of state::kGrow, whichever fruit it is.
            fields = gb["fields"]
            stands = fields["stemSupportBlocks" if own_kind == "kStem" else "supportBlocks"]
            if tagged(stands[11:]) != tagged("supports_crops") or (
                    own_kind == "kStem" and tagged(fields["fruitSupportBlocks"][11:]) != tagged("supports_stem_fruit")):
                die(f"{name}: a stem that stands on other blocks than a crop, or whose fruit lies on others than #supports_stem_fruit")
            other = fields["attachedStem" if own_kind == "kStem" else "stem"]
            ages = [p["values"] for p in game["blocks"][name if own_kind == "kStem" else other]["properties"]]
            if ages != [[str(a) for a in range(8)]]:
                die(f"{name}: a stem whose states are not its ages 0..7")
            alt = [default_of(fields["fruit"]), first[other] + (7 if own_kind == "kAttachedStem" else 0), 0]
        elif own_kind in ("kGrowHead", "kGrowBody"):
            # A GrowingPlantHeadBlock and its body: which way it grows, how likely at a random tick, into what and
            # on what (gen_game.GROWING) - and each names the other. alt = [the other's default state, 1 down | 2
            # kelp's rules | 4 with berries | the chance in hundredths << 8, of a head: what an age adds to a state].
            head_cls = gb["class"][0] if own_kind == "kGrowHead" else next(h for h, (bd, _) in gen_game.GROWING.items() if bd == gb["class"][0])
            body_cls, rule = gen_game.GROWING[head_cls]
            head = next(x for x in game["blocks"].values() if x["class"][0] == head_cls)
            body = next(x for x in game["blocks"].values() if x["class"][0] == body_cls)
            hf = head["fields"]
            berries = [("berries", ["true", "false"])]
            ages = [(q["name"], q["values"]) for q in head["properties"]]
            has_berries = ages[1:] == berries
            if ages[0] != ("age", [str(a) for a in range(26)]) or (ages[1:] and not has_berries) or \
                    [(q["name"], q["values"]) for q in body["properties"]] != (berries if has_berries else []):
                die(f"{name}: a growing plant whose head is not its ages 0..25, or whose berries are not where the port has them")
            chance = round(hf["growPerTickProbability"] * 100)
            if hf["growthDirection"] not in ("UP", "DOWN") or body["fields"]["growthDirection"] != hf["growthDirection"] or \
                    chance / 100.0 != hf["growPerTickProbability"] or hf["scheduleFluidTicks"] != (rule == "water") or \
                    body["fields"]["scheduleFluidTicks"] != hf["scheduleFluidTicks"] or body["settings"]["replaceable"]:
                die(f"{name}: a growing plant that grows sideways, by a chance that is no hundredth, or asks for the water's tick "
                    "without being kelp - or whose body gives way")
            bits = (1 if hf["growthDirection"] == "DOWN" else 0) | (2 if rule == "water" else 0) | (4 if has_berries else 0) | chance << 8
            if own_kind == "kGrowHead":
                alt = [body["default_state"], bits, head["properties"][0]["stride"]]
            else:
                alt = [head["default_state"], bits, 0]
        elif own_kind in ("kChorusFlower", "kChorusPlant"):
            if tagged("supports_chorus_flower") != tagged("supports_chorus_plant") or \
                    (own_kind == "kChorusFlower" and gb["fields"]["plant"] != "minecraft:chorus_plant"):
                die(f"{name}: the chorus flower and its plant stand on different blocks, or the flower names another plant")
        elif own_kind == "kFarmland":
            if [(p["name"], p["values"]) for p in gb["properties"]] != [("moisture", [str(m) for m in range(8)])]:
                die(f"{name}: farmland whose states are not its moisture 0..7")
            alt = [default_of(gb["fields"]["baseBlock"]), 0, 0]
        elif own_kind == "kPath":
            # PathBlock.getStateForPlacement names dirt, turnToBaseBlock its base block: one block.
            if gb["fields"]["baseBlock"] != "minecraft:dirt":
                die(f"{name}: a path whose base block is not dirt")
            alt = [default_of("minecraft:dirt"), 0, 0]
        elif own_kind == "kRespawnAnchor":
            # RespawnAnchorBlock.canSetSpawn: where anchors work a click sets a spawn point; in the overworld it
            # blows up, and that is all server/blocks/clicked.cpp has.
            if overworld_attributes.get("minecraft:gameplay/respawn_anchor_works") is not False:
                die(f"{name}: anchors work in the overworld - server/blocks/clicked.cpp has no such anchor")
        elif own_kind == "kCandle":
            # CandleCakeBlock.byCandle: alt = [the cake with this candle on it, as it is made - not lit].
            cakes = [x["name"] for x in game["blocks"].values() if x["class"][0] == "CandleCakeBlock" and x["fields"]["candleBlock"] == name]
            if len(cakes) != 1 or b["id"] not in tagged("candles"):
                die(f"{name}: a candle with {len(cakes)} cakes, or one that is not in #candles")
            alt = [default_of(cakes[0]), 0, 0]
        elif own_kind == "kCampfire":
            # CampfireBlock: alt = [fireDamage - what a tick in it takes of what lives]. isLitCampfire and canLight
            # ask #campfires of what has `lit` and `waterlogged`: the class.
            if b["id"] not in tagged("campfires") or not 0 < gb["fields"]["fireDamage"] < 0x10000:
                die(f"{name}: a campfire that is not in #campfires, or whose fireDamage is none")
            alt = [gb["fields"]["fireDamage"], 0, 0]
        elif own_kind == "kCandleCake":
            if b["id"] not in tagged("candle_cakes"):
                die(f"{name}: a candle cake that is not in #candle_cakes")
        elif own_kind == "kEyeblossom":
            # EyeblossomBlock.Type: alt = [what it stands on, the other one (transform()), 1 where this one is open].
            eye_kinds = {x["fields"]["type"]: x["name"] for x in game["blocks"].values() if x["class"][0] == "EyeblossomBlock"}
            if sorted(eye_kinds) != ["CLOSED", "OPEN"]:
                die(f"{name}: the eyeblossoms are not one that is open and one that is closed")
            is_open = gb["fields"]["type"] == "OPEN"
            alt = [support_of[name][0], default_of(eye_kinds["CLOSED" if is_open else "OPEN"]), 1 if is_open else 0]
        elif own_kind in gen_game.PLANT_KINDS:
            alt = (support_of[name] + [0, 0])[:3]
        elif own_kind == "kFlowerPot":
            # FlowerPotBlock.potted: alt = [the item of what is in it (0: the empty pot), of an eyeblossom's pot the
            # pot of the other one (FlowerPotBlock.opposite), 1 where the one in it is open].
            potted = gb["fields"]["potted"]
            if potted != "minecraft:air":
                content = next(x for x in ext_blocks if x["name"] == potted)
                if content["item"] == "minecraft:air":
                    die(f"{name}: what is in the pot has no item")
                other = {"minecraft:open_eyeblossom": "minecraft:potted_closed_eyeblossom",
                         "minecraft:closed_eyeblossom": "minecraft:potted_open_eyeblossom"}.get(potted)
                alt = [item_ids[content["item"]], default_of(other) if other else 0, 1 if potted == "minecraft:open_eyeblossom" else 0]
                pots.append((item_ids[content["item"]], b["default_state"], name))
            if any(st["randomly_ticking"][s["id"]] for s in blocks[name]["states"]) != ("eyeblossom" in potted):
                die(f"{name}: FlowerPotBlock.isRandomlyTicking is not 'an eyeblossom is in it'")
        elif own_kind == "kLeaves":
            # MangroveLeavesBlock takes bone meal: alt = [1, MangrovePropaguleBlock.createNewHangingPropagule() - the
            # propagule that hangs, of no age, dry: its first state but for `waterlogged` (props::propagule)].
            if "MangroveLeavesBlock" in gb["class"]:
                hanging = next(x for x in game["blocks"].values() if x["class"][0] == "MangrovePropaguleBlock")
                alt = [1, first[hanging["name"]] + 1, 0]
        elif own_kind in ("kGate", "kTrapdoor", "kDoor"):
            # What opens it and how it sounds: its BlockSetType's - a gate's sounds its WoodType's, and
            # FenceGateBlock asks its type nothing before a hand or a burst of wind opens it.
            kind_of_set = gb["fields"]["type"]
            if own_kind == "kGate":
                opens = [kind_of_set["fenceGateOpen"], kind_of_set["fenceGateClose"], True, True]
            else:
                which = "door" if own_kind == "kDoor" else "trapdoor"
                opens = [kind_of_set[which + "Open"], kind_of_set[which + "Close"], kind_of_set["canOpenByHand"],
                         kind_of_set["canOpenByWindCharge"]]
            alt = [sound(opens[0]), sound(opens[1]), (1 if opens[2] else 0) | (2 if opens[3] else 0)]
        elif own_kind == "kBed":
            alt = bed_alt(name, gb)
        elif own_kind in ("kPlate", "kWeightedPlate"):
            # BasePressurePlateBlock: the clicks of its BlockSetType - and what presses it: everything (0) or what
            # lives alone (1: PressurePlateSensitivity.MOBS); of a weighted one, how many make it fifteen.
            kind_of_set = gb["fields"]["type"]
            what = (gb["fields"]["maxWeight"] if own_kind == "kWeightedPlate"
                    else ["EVERYTHING", "MOBS"].index(kind_of_set["pressurePlateSensitivity"]))
            if own_kind == "kWeightedPlate" and kind_of_set["pressurePlateSensitivity"] != "EVERYTHING":
                die(f"{name}: a weighted plate counts every entity (WeightedPressurePlateBlock.getSignalStrength)")
            alt = [sound(kind_of_set["pressurePlateClickOn"]), sound(kind_of_set["pressurePlateClickOff"]), what]
        elif own_kind == "kButton":
            # ButtonBlock: the clicks of its BlockSetType, and how long it stays in - with 0x100 where an arrow
            # presses it (BlockSetType.canButtonBeActivatedByArrows: the wooden ones).
            if not 0 < gb["fields"]["ticksToStayPressed"] < 0x100:
                die(f"{name}: ticksToStayPressed does not fit beside the bit of the arrows")
            alt = [sound(gb["fields"]["type"]["buttonClickOn"]), sound(gb["fields"]["type"]["buttonClickOff"]),
                   gb["fields"]["ticksToStayPressed"] | (0x100 if gb["fields"]["type"]["canButtonBeActivatedByArrows"] else 0)]
        # ChangeOverTimeBlock: every block of the family counts when one of them weathers, ported or not.
        weather = 0
        if "WeatheringCopper" in gb["interfaces"]:
            age = gb["fields"].get("weatherState", gb["fields"].get("weatheringState"))  # (the golem statue's is its parent's)
            if age not in weather_states:
                die(f"{name}: a WeatheringCopper block without a weatherState of {weather_states}")
            weather = weather_states.index(age) + 1
        next_stage = 0
        if ported and gb["class"][0] in gen_game.WEATHERING_CLASSES:
            if not weather:
                die(f"{name}: a weathering block without an age")
            nxt = weathering_next.get(name)
            if any(st["randomly_ticking"][s["id"]] != (nxt is not None) for s in blocks[name]["states"]):
                die(f"{name}: isRandomlyTicking is not 'it has a next stage'")
            if nxt:
                # BlockState.withPropertiesOf: the same values of the same properties - the same offset.
                into = next(x for x in ext_blocks if x["name"] == nxt)
                if game["blocks"][nxt]["properties"] != gb["properties"] or not placement_kind(
                        into, ext_items.get(into["item"]), ported_of[nxt]):
                    die(f"{name}: weathers into {nxt}, which has other properties or cannot be in the world")
                next_stage = first[nxt]
        # ...and what its class does with bone meal, where the kind does not say (gen_game.MEALS). `to`: the state
        # the class names - what it grows into, puts beside or under itself, or must stand on.
        if (kind or ported) and "BonemealableBlock" in gb["interfaces"]:
            how = next((gen_game.MEALS[c] for c in gb["class"] if c in gen_game.MEALS), None)
            if how:
                to = {"kTallGrass": lambda: default_of("minecraft:large_fern" if name == "minecraft:fern" else "minecraft:tall_grass"),
                      "kShortDryGrass": lambda: default_of("minecraft:tall_dry_grass"),
                      "kTallDryGrass": lambda: default_of("minecraft:short_dry_grass"),
                      "kRootedDirt": lambda: default_of("minecraft:hanging_roots"),
                      "kSeagrass": lambda: default_of("minecraft:tall_seagrass"),
                      "kFungus": lambda: default_of(gb["fields"]["requiredBlock"]),
                      "kSmallDripleaf": lambda: default_of("minecraft:big_dripleaf"),
                      "kBigDripleaf": lambda: default_of("minecraft:big_dripleaf_stem"),
                      "kBigDripleafStem": lambda: default_of("minecraft:big_dripleaf"),
                      "kBush": lambda: b["default_state"]}.get(how, lambda: 0)()
                meals.append((first[name], how, to, name))
        # BoneMealItem.growCrop asks the block: one that can be in the world is either ported for it, or named.
        if (kind or ported) and "BonemealableBlock" in gb["interfaces"] and not any(
                c in gen_game.BONEMEAL or c in gen_game.UNPORTED_BONEMEAL for c in gb["class"]):
            no_bone_meal.add(gb["class"][0])
        # BlockItem.place plays getSoundType(state).getPlaceSound(): one sound a block here.
        if kind and "getSoundType" in gb["hooks"] and gb["hooks"]["getSoundType"] not in gen_game.SOUND_BY_STATE:
            die(f"{name}: placeable, and {gb['hooks']['getSoundType']}.getSoundType says which sound by more than the block")
        f = kind
        f |= bf["kSnowTag"] if b["id"] in snow else 0
        f |= bf["kInteractive"] if not (hook_default(b, "useItemOn") and hook_default(b, "useWithoutItem")) else 0
        f |= bf["kGameMaster"] if b["game_master"] else 0
        f |= bf["kCustomReplace"] if not hook_default(b, "canBeReplaced") else 0
        f |= bf["kCustomClone"] if b["class"] in custom_clone else 0
        f |= bf["kWindProof"] if b["id"] in wind_proof else 0
        # A ported class without an item - or one whose item places another block (a stem: its leaf) - is placed
        # by nothing; a command may set it.
        if ported and (b["item"] == "minecraft:air" or (not kind and gb["class"][0] in gen_game.ITEMLESS_PORTED)):
            if gb["class"][0] not in gen_game.ITEMLESS_PORTED or b["game_master"]:
                die(f"{name}: its class is ported and it has no item - is it to be set by commands? (gen_game.ITEMLESS_PORTED)")
            f |= bf["kSettable"]
        snd = b["sound"]
        t.append(f"    {{{first[name]}, {len(blocks[name]['states'])}, {b['default_state']}, {item_ids[b['item']]}, 0x{f:X}, "
                 f"{{{alt[0]}, {alt[1]}, {alt[2]}}}, {next_stage}, {sound(snd['place'])}, {sound(snd['break'])}, {sound(gb['sound']['fall'])}, "
                 f"{cfloat(snd['volume'])}f, {cfloat(snd['pitch'])}f, {cfloat(settings['explosionResistance'])}f, "
                 f"{cfloat(settings['speedFactor'])}f, {cfloat(settings['bounceRestitution'])}f, "
                 f"block_kind::{own_kind}, "
                 f"{be_ids[be] if be is not None else 'kNoBlockEntity'}, {weather}, {wet_stride.get(name, 0)}, "
                 f"{sound(gb['sound']['step'])}}},  "
                 f"// {name.split(':', 1)[1]}\n")
    kinds_of_meal = list(dict.fromkeys(gen_game.MEALS.values()))
    meal_table = ["// BoneMealItem.growCrop of the blocks whose kind does not say what bone meal does to them (gen_game.MEALS):\n"
                  "// the first state of the block, what its class does (server/blocks/bone_meal.cpp), and the state the class names.\n"
                  "namespace meal {\nenum : unsigned char { kNone, " + ", ".join(kinds_of_meal) + " };\n"
                  "struct Row {\n    unsigned short first_state;\n    unsigned char how;\n    unsigned short to;\n};\n"
                  f"inline constexpr Row kRows[{len(meals)}] = {{\n"]
    for state, how, to, name in sorted(meals):
        meal_table.append(f"    {{{state}, {how}, {to}}},  // {name.split(':', 1)[1]}\n")
    meal_table.append("};\n}  // namespace meal\n\n// FlowerPotBlock.POTTED_BY_CONTENT: the item of a plant, and the pot with it in.\n"
                      "namespace pot {\nstruct Row {\n    unsigned short item, state;\n};\n"
                      f"inline constexpr Row kRows[{len(pots)}] = {{\n")
    for item, state, name in sorted(pots):
        meal_table.append(f"    {{{item}, {state}}},  // {name.split(':', 1)[1]}\n")
    meal_table.append("};\n}  // namespace pot\n\n")
    # BoneMealItem.growWaterPlant: what it draws from - the blocks of two tags, in the tags' order (Registry.
    # getRandomElementOf), as their default states - and the biomes whose ground it puts corals on.
    by_id = {x["id"]: x for x in ext_blocks}
    meal_table.append("// BoneMealItem.growWaterPlant: #wall_corals and #underwater_bonemeals as default states, in the tags' order,\n"
                      "// and the biomes of #produces_corals_from_bonemeal.\nnamespace water_meal {\n")
    for cname, tag in (("kWallCorals", "wall_corals"), ("kUnderwater", "underwater_bonemeals")):
        members = [by_id[i] for i in block_tags[f"minecraft:{tag}"]]
        if not members or any(m["name"] not in placeable_names for m in members):
            die(f"#{tag}: empty, or a block of it cannot be in the world - BoneMealItem.growWaterPlant would put it there")
        if tag == "wall_corals" and any((ported_of[m["name"]] or (None,))[0] != "kCoralWallFan" for m in members):
            die("#wall_corals: a block that is no coral wall fan - growWaterPlant turns each to a wall")
        meal_table.append(f"inline constexpr unsigned short {cname}[{len(members)}] = {{" +
                          ", ".join(str(m["default_state"]) for m in members) + "};\n")
    biome_names = vanilla.entries("worldgen/biome")
    coral_biomes = flatten_tags(vanilla.tags("worldgen/biome"), {with_ns(x): i for i, x in enumerate(biome_names)},
                                "biome tags").get("minecraft:produces_corals_from_bonemeal")
    if not coral_biomes:
        die("biome tag #produces_corals_from_bonemeal is missing or empty: read BoneMealItem.growWaterPlant again")
    meal_table.append(f"inline constexpr unsigned short kCoralBiomes[{len(coral_biomes)}] = {{" +
                      ", ".join(str(i) for i in coral_biomes) + "};\n}  // namespace water_meal\n\n")
    # BubbleColumnBlock.getColumnState / canSurvive, LiquidBlock.tryScheduleBubbleBlockColumn: the blocks a column
    # of bubbles stands on - and which way it goes over each. What it takes the place of is a source of water
    # (#bubble_column_can_occupy, a fluid tag: server/blocks/fluids.cpp takes it for that).
    if fluid_tags.get("minecraft:bubble_column_can_occupy") != [fluid_ids["minecraft:water"]]:
        die("fluid tag #bubble_column_can_occupy is not minecraft:water alone: read BubbleColumnBlock.canOccupy again")
    meal_table.append("// What a column of bubbles stands on (block ids): #enables_bubble_column_push_up, #enables_bubble_column_drag_down.\n"
                      "namespace bubbles {\n")
    for cname, tag in (("kPushUp", "enables_bubble_column_push_up"), ("kDragDown", "enables_bubble_column_drag_down")):
        members = sorted(by_id[i]["name"] for i in tagged(tag))
        meal_table.append(f"inline constexpr unsigned short {cname}[{len(members)}] = {{" +
                          ", ".join(str(ext_blocks.index(next(x for x in ext_blocks if x['name'] == m))) for m in members) +
                          "};  // " + ", ".join(m.split(":", 1)[1] for m in members) + "\n")
    meal_table.append("}  // namespace bubbles\n\n")
    # LilyPadBlock.mayPlaceOn, SnowLayerBlock.canSurvive: the blocks of the tags they ask about, as block ids.
    if fluid_tags.get("minecraft:supports_lily_pad") != [fluid_ids["minecraft:water"]]:
        die("fluid tag #supports_lily_pad is not minecraft:water alone: read LilyPadBlock.mayPlaceOn again")
    meal_table.append("// What a lily pad lies on beside a source of water (#supports_lily_pad), what no layer of snow lies on\n"
                      "// (#cannot_support_snow_layer) and what one lies on whatever its shape (#support_override_snow_layer): block ids.\n"
                      "namespace attached {\n")
    # FrogspawnBlock.mayPlaceOn: the same question of its own tags - of which the one of blocks has nothing in it.
    if fluid_tags.get("minecraft:supports_frogspawn") != [fluid_ids["minecraft:water"]] or tagged("supports_frogspawn"):
        die("#supports_frogspawn is not minecraft:water alone, of the fluids, and no block: read FrogspawnBlock.mayPlaceOn again")
    for cname, tag in (("kLilyPadBlocks", "supports_lily_pad"), ("kNoSnowLayer", "cannot_support_snow_layer"),
                       ("kSnowLayerOverride", "support_override_snow_layer"),
                       # ...what a sniffer's egg hatches sooner on, what a turtle's egg hatches on, what a wither is built of, and
                       # what neither it nor a blue skull of its breaks
                       ("kSnifferEggBoost", "sniffer_egg_hatch_boost"), ("kSand", "sand"),
                       ("kWitherBase", "wither_summon_base_blocks"), ("kWitherImmune", "wither_immune")):
        members = sorted(by_id[i]["name"] for i in tagged(tag))
        meal_table.append(f"inline constexpr unsigned short {cname}[{len(members)}] = {{" +
                          ", ".join(str(ext_blocks.index(next(x for x in ext_blocks if x['name'] == m))) for m in members) +
                          "};  // " + ", ".join(m.split(":", 1)[1] for m in members) + "\n")
    meal_table.append("}  // namespace attached\n\n")
    # ConduitBlockEntity.updateShape: the blocks its frame is counted in (#conduit_effect_block), as block ids.
    frame = sorted(by_id[i]["name"] for i in tagged("conduit_effect_block"))
    meal_table.append("// What a conduit's frame is made of (block ids): #conduit_effect_block.\nnamespace conduit {\n"
                      f"inline constexpr unsigned short kFrame[{len(frame)}] = {{" +
                      ", ".join(str(ext_blocks.index(next(x for x in ext_blocks if x['name'] == m))) for m in frame) +
                      "};  // " + ", ".join(m.split(":", 1)[1] for m in frame) + "\n}  // namespace conduit\n\n")
    # PotentSulfurBlock.validBlockState: what under it makes a geyser of it - one that erupts without end, or now and
    # then (#causes_continuous_geyser_eruptions, #causes_periodic_geyser_eruptions), as block ids.
    meal_table.append("// What under potent sulfur makes a geyser of it (block ids).\nnamespace geyser {\n")
    for cname, tag in (("kContinuous", "causes_continuous_geyser_eruptions"), ("kPeriodic", "causes_periodic_geyser_eruptions")):
        members = sorted(by_id[i]["name"] for i in tagged(tag))
        meal_table.append(f"inline constexpr unsigned short {cname}[{len(members)}] = {{" +
                          ", ".join(str(ext_blocks.index(next(x for x in ext_blocks if x['name'] == m))) for m in members) +
                          "};  // " + ", ".join(m.split(":", 1)[1] for m in members) + "\n")
    meal_table.append("}  // namespace geyser\n\n")
    # BeaconBlockEntity.tick: what a beacon's beam passes through and takes the colour of (BeaconBeamBlock: stained glass,
    # its panes, a beacon), as block ids.
    beam = sorted(n for n, gb in game["blocks"].items() if "BeaconBeamBlock" in gb.get("interfaces", ()))
    if not beam:
        die("no block is a BeaconBeamBlock: read BeaconBlockEntity.tick again")
    base = sorted(by_id[i]["name"] for i in tagged("beacon_base_blocks"))
    meal_table.append("// What a beacon's beam passes through and takes the colour of: BeaconBeamBlock - and what its pyramid is made\n"
                      "// of: #beacon_base_blocks (block ids).\nnamespace beacon {\n"
                      f"inline constexpr unsigned short kBeam[{len(beam)}] = {{" +
                      ", ".join(str(ext_blocks.index(next(x for x in ext_blocks if x['name'] == m))) for m in beam) +
                      "};\n" + f"inline constexpr unsigned short kBase[{len(base)}] = {{" +
                      ", ".join(str(ext_blocks.index(next(x for x in ext_blocks if x['name'] == m))) for m in base) +
                      "};  // " + ", ".join(m.split(":", 1)[1] for m in base) + "\n}  // namespace beacon\n\n")
    # CreakingHeartBlock.hasRequiredLogs, CreakingHeartBlockEntity.spreadResin: the logs (#pale_oak_logs), each of which is a
    # RotatedPillarBlock - its state is its axis: x, y, z. And when gameplay/creaking_active says a heart is awake: from one
    # tick of the overworld's day to another.
    logs = sorted(by_id[i]["name"] for i in tagged("pale_oak_logs"))
    for m in logs:
        if [s["properties"] for s in blocks[m]["states"]] != [{"axis": a} for a in ("x", "y", "z")]:
            die(f"{m} of #pale_oak_logs is no block of an axis and no more: read CreakingHeartBlock.hasRequiredLogs again")
    if tagged("leaves") != {b["id"] for b in ext_blocks if (ported_of[b["name"]] or (None,))[0] == "kLeaves"}:
        die("#leaves is not every block of block_kind::kLeaves: SpawnUtil.Strategy.ON_TOP_OF_COLLIDER_NO_LEAVES is asked of the kind")
    day = json.loads(vanilla.zip.read("data/minecraft/timeline/day.json"))
    track = day["tracks"].get("minecraft:gameplay/creaking_active", {})
    frames = track.get("keyframes", [])
    if day.get("period_ticks") != 24000 or track.get("modifier") != "or" or [f["value"] for f in frames] != [True, False]:
        die(f"timeline/day.json: gameplay/creaking_active is {track} - Game::creaking_active knows a day of 24000 ticks that it "
            "holds from one tick to another of")
    meal_table.append("// The logs a creaking heart stands between and its resin grows on: #pale_oak_logs (block ids; the state of each is its\n"
                      "// axis: x, y, z) - and the ticks of a day of 24000 in which it is awake (gameplay/creaking_active).\n"
                      "namespace creaking {\n"
                      f"inline constexpr unsigned short kPaleOakLogs[{len(logs)}] = {{" +
                      ", ".join(str(ext_blocks.index(next(x for x in ext_blocks if x['name'] == m))) for m in logs) +
                      "};  // " + ", ".join(m.split(":", 1)[1] for m in logs) + "\n"
                      f"inline constexpr int kActiveFrom = {frames[0]['ticks']}, kActiveUntil = {frames[1]['ticks']};\n"
                      "}  // namespace creaking\n\n")
    # The test_instance registry (GameTestInstance): what TestData.CODEC has of each, its defaults filled in. Only tests of
    # functions: one of blocks has none, and another type would describe itself otherwise.
    turns = {"none": 0, "clockwise_90": 1, "180": 2, "counterclockwise_90": 3}   # Rotation, by its index
    tests = []
    for path in sorted(n for n in vanilla.names if n.startswith("data/minecraft/test_instance/") and n.endswith(".json")):
        test = json.loads(vanilla.zip.read(path))
        if test.get("type") != "minecraft:function" or not isinstance(test.get("environment"), str):
            die(f"{path}: a test instance of type {test.get('type')} - teach gen.py how it describes itself (GameTestInstance)")
        around = json.loads(vanilla.zip.read(f"data/minecraft/test_environment/{test['environment'].split(':')[-1]}.json"))
        if around != {"type": "minecraft:all_of", "definitions": []}:
            die(f"{path}: its environment is {around}: server/tests/registry.cpp knows of the jar's tests that they ask for nothing")
        known = {"type", "function", "environment", "dimension", "structure", "max_ticks", "setup_ticks", "required", "rotation", "manual_only",
                 "max_attempts", "required_successes", "sky_access", "padding"}
        if set(test) - known:
            die(f"{path}: a test instance says {sorted(set(test) - known)}: read TestData.CODEC again")
        names = ("minecraft:" + path[len("data/minecraft/test_instance/"):-5], with_ns(test["function"]), with_ns(test["structure"]),
                 with_ns(test["environment"]), with_ns(test.get("dimension", "minecraft:overworld")))
        flag = lambda key, fallback: "true" if test.get(key, fallback) else "false"
        tests.append(", ".join(f'"{n}"' for n in names) + f", {test['max_ticks']}, {test.get('setup_ticks', 0)}, {flag('required', True)}, "
                     f"{turns[test.get('rotation', 'none')]}, {flag('manual_only', False)}, {test.get('max_attempts', 1)}, "
                     f"{test.get('required_successes', 1)}, {flag('sky_access', False)}, {test.get('padding', 0)}")
    meal_table.append("// The tests of the test_instance registry, as their files have them (TestData): the rotation is Rotation's index.\n"
                      "namespace test_instance {\nstruct Test {\n    const char *name, *function, *structure, *environment, *dimension;\n"
                      "    int max_ticks, setup_ticks;\n    bool required;\n    unsigned rotation;\n    bool manual_only;\n"
                      "    int max_attempts, required_successes;\n    bool sky_access;\n    int padding;\n};\n"
                      f"inline constexpr Test kTests[{len(tests)}] = {{\n" +
                      "".join(f"    {{{t}}},\n" for t in tests) + "};\n}  // namespace test_instance\n\n")
    # FireBlock: the two maps its bootStrap fills (setFlammable puts a block into both), and what else a block is
    # to a fire - by block id. getIgniteOdds / getBurnOdds answer nothing for a state that is waterlogged: of the
    # blocks that burn that is "it holds a fluid", which server/blocks/fire.cpp asks (checked here).
    fire_block = game["blocks"]["minecraft:fire"]
    ignite, burn = fire_block["fields"]["igniteOdds"], fire_block["fields"]["burnOdds"]
    if set(ignite) != set(burn) or not ignite or any(not 0 < v <= 255 for v in list(ignite.values()) + list(burn.values())):
        die("FireBlock: igniteOdds and burnOdds are not two maps of the same blocks, each a byte - read FireBlock.bootStrap")
    if tagged("fire") != {block_ids["minecraft:fire"], block_ids["minecraft:soul_fire"]} or \
            game["blocks"]["minecraft:soul_fire"]["fields"]["fireDamage"] != 2.0 or fire_block["fields"]["fireDamage"] != 1.0:
        die("#fire is not fire and soul fire, or they hurt by other than one and two points: read BaseFireBlock")
    # PortalShape.FRAME is "state.is(BlockTags.NETHER_PORTAL_FRAME)": obsidian alone, which server/blocks/portal_blocks.cpp
    # names; its isEmpty asks #fire - the two fires - and the portal itself.
    if tagged("nether_portal_frame") != {block_ids["minecraft:obsidian"]}:
        die("#nether_portal_frame is not obsidian alone: server/blocks/portal_blocks.cpp names the block")
    for name in ignite:
        for s in blocks[name]["states"]:
            if (s.get("properties", {}).get("waterlogged") == "true") != (cols["fluid_state"][s["id"]] != 0):
                die(f"{name}: burns, and a state of it holds a fluid without being waterlogged (FireBlock.getBurnOdds)")
    burns_on, _ = infiniburn_of(vanilla)
    fire_tags = (("kIgnitedByLava", None, "BlockBehaviour.Properties.ignitedByLava: lava sets fire to it (LavaFluid.isFlammable)"),
                 ("kSoulBase", tagged("soul_fire_base_blocks"), "#soul_fire_base_blocks: a fire on it is soul fire"),
                 ("kStopsLavaFire", tagged("blocks_lava_fire_spread"), "#blocks_lava_fire_spread: lava under it sets fire to nothing above"),
                 *((ident(tags[0].split(":", 1)[1]), tagged(tags[0].split(":", 1)[1]), f"#{', #'.join(tags)}: a fire on it does not go out")
                   for tags in burns_on))
    if len(fire_tags) > 8:
        die("more is asked of a block about fire than gen::fire::Odds::flags has bits")
    meal_table.append("// What a block is to a fire (server/blocks/fire.cpp): FireBlock's igniteOdds and burnOdds - how readily fire takes to a\n"
                      "// place beside it, how readily it burns away - and the tags and settings a fire or lava asks, by block id.\n"
                      "namespace fire {\nstruct Odds {\n    unsigned char ignite, burn, flags;\n};\n")
    for i, (cname, _, why) in enumerate(fire_tags):
        meal_table.append(f"inline constexpr unsigned char {cname} = {1 << i};  // {why}\n")
    meal_table.append("// ...of which one is a dimension type's own (DimensionType.infiniburn): by dimension::Type::infiniburn.\n"
                      f"inline constexpr unsigned char kInfiniburn[{len(burns_on)}] = "
                      f"{{{', '.join(ident(tags[0].split(':', 1)[1]) for tags in burns_on)}}};\n")
    meal_table.append(f"inline constexpr Odds kOdds[{len(ext_blocks)}] = {{\n")
    for b in ext_blocks:
        f = sum(1 << i for i, (_, members, _) in enumerate(fire_tags)
                if (b["id"] in members if members is not None else game["blocks"][b["name"]]["settings"]["ignitedByLava"]))
        meal_table.append(f"    {{{ignite.get(b['name'], 0)}, {burn.get(b['name'], 0)}, {f}}},  // {b['name'].split(':', 1)[1]}\n")
    # EnvironmentAttributes.INCREASED_FIRE_BURNOUT: a biome's (asked of the cell of four blocks the fire is in).
    burnout = []
    for i, biome in enumerate(biome_names):
        attributes = json.loads(vanilla.zip.read(f"data/minecraft/worldgen/biome/{biome.split(':', 1)[-1]}.json")).get("attributes", {})
        value = attributes.get("minecraft:gameplay/increased_fire_burnout", False)
        if not isinstance(value, bool):
            die(f"biome {biome}: increased_fire_burnout is {value!r}, not a plain boolean")
        if value:
            burnout.append(i)
    if not burnout:
        die("no biome has gameplay/increased_fire_burnout: read FireBlock.tick again")
    meal_table.append("};\n// The biomes whose gameplay/increased_fire_burnout is true: a fire there burns out sooner and spreads less.\n"
                      f"inline constexpr unsigned short kBurnoutBiomes[{len(burnout)}] = {{" + ", ".join(map(str, burnout)) +
                      "};\n}  // namespace fire\n\n")
    # SculkSpreader, SculkBlock, SculkVeinBlock (server/blocks/sculk.cpp): the tags a charge asks, as block ids, and what
    # grows on sculk - a sensor, a shrieker that summons nothing - dry and in water.
    grown = {}
    for cname, name in (("kSensor", "minecraft:sculk_sensor"), ("kShrieker", "minecraft:sculk_shrieker")):
        default = next(s for s in blocks[name]["states"] if s["id"] == default_of(name))["properties"]
        if default.get("waterlogged") != "false" or default.get("can_summon", "false") != "false":
            die(f"{name}: its default state is waterlogged, or summons - read SculkBlock.getRandomGrowthState")
        wet = [s["id"] for s in blocks[name]["states"] if s["properties"] == {**default, "waterlogged": "true"}]
        if len(wet) != 1:
            die(f"{name}: no one state that is its default with water in it")
        grown[cname] = (default_of(name), wet[0])
    meal_table.append("// What a charge of sculk asks of the blocks around it (server/blocks/sculk.cpp), by block id: #sculk_replaceable -\n"
                      "// what a vein turns into sculk - and #sculk_growth_inhibitors, which keep sensors from growing near them.\n"
                      "// And what grows on sculk, as SculkBlock.getRandomGrowthState makes it: dry, and with water in it.\n"
                      "namespace sculk {\n")
    for cname, tag in (("kReplaceable", "sculk_replaceable"), ("kGrowthInhibitors", "sculk_growth_inhibitors")):
        members = sorted(tagged(tag))
        if not members:
            die(f"#{tag} is empty: read SculkVeinBlock.attemptPlaceSculk and SculkBlock.canPlaceGrowth again")
        meal_table.append(f"inline constexpr unsigned short {cname}[{len(members)}] = {{" + ", ".join(map(str, members)) + "};\n")
    for cname, (dry, wet) in grown.items():
        meal_table.append(f"inline constexpr unsigned short {cname} = {dry}, {cname}Wet = {wet};\n")
    meal_table.append("}  // namespace sculk\n\n")
    if sum(1 for x in ext_blocks if (ported_of[x["name"]] or (None,))[0] == "kCoralBlock") != len(tagged("coral_blocks")):
        die("#coral_blocks holds a block that is no CoralBlock: a sea pickle reads the tag off the kind")
    if no_bone_meal:
        die(f"BonemealableBlock classes of blocks that can be in the world, in neither gen_game.BONEMEAL nor "
            f"UNPORTED_BONEMEAL: {sorted(no_bone_meal)}")
    t.append("};\n\n")
    # (Small, and read by the game's own files: with the layouts, not with the cold tables.)
    closing = "\n}  // namespace proto::gen\n"
    if not files["block_info.hpp"].endswith(closing):
        die("gen.py: block_info.hpp does not end as the bone meal's table expects")
    files["block_info.hpp"] = files["block_info.hpp"][:-len(closing)] + "\n" + "".join(meal_table) + closing.lstrip("\n")

    itf = {name: value for name, value, _ in ITEM_FLAGS}
    damage_tags = vanilla.tags("damage_type")
    swing_types, swing_default_type, swing_default_ticks = swing_animations(v["id"])
    type_ids = {name: e["protocol_id"] for name, e in static_regs["minecraft:entity_type"]["entries"].items()}
    egg_of: dict[int, int] = {}  # entity type -> the spawn egg that names it
    t.append(f"inline constexpr ItemInfo kItems[{len(item_ids)}] = {{\n")
    for name in sorted(item_ids, key=item_ids.get):
        it = ext_items[name]
        comps = item_default_components(name)
        kind = gen_game.ported_item(game["items"][name])
        # BucketItem.content: the fluid whose bucket the item is (Fluid.getBucket) - nothing, of the
        # empty one. The server reads it off fluid::kBucket, so the two have to say the same.
        if kind == "kBucket":
            content = game["items"][name]["fields"].get("content")
            holds = {f["name"] for f in game["fluids"]["fluids"] if f.get("bucket") == name}
            if content == "minecraft:empty":
                if name != "minecraft:bucket" or holds:
                    die(f"{name}: a bucket of nothing that is not minecraft:bucket, or some fluid's")
            elif content not in holds or game["fluids"]["fluids"][fluid_ids[content]].get("source") != content:
                die(f"{name}: it holds {content}, which is not a source whose bucket it is")
        # SolidBucketItem: the server takes it for the bucket of powder snow - its block, its sound.
        if kind == "kSolidBucket" and game["items"][name]["fields"] != {
                "block": "minecraft:powder_snow", "placeSound": "minecraft:item.bucket.empty_powder_snow"}:
            die(f"{name}: a SolidBucketItem of {game['items'][name]['fields']} - server/blocks/block_actions.cpp knows the one of powder snow")
        # SpawnEggItem.getType: the type its ENTITY_DATA names - which the server reads from the
        # item's default components, a patch's where it has one. SpawnEggItem.byId is the other
        # way round: every egg whose default names a type, so one egg a type at most.
        spawns = comps.get("minecraft:entity_data")
        if (kind == "kSpawnEgg") != (spawns is not None):
            die(f"{name}: a {it['class']} {'without' if spawns is None else 'with'} a default entity_data - "
                "server/items/spawn_eggs.cpp takes an egg's type from there, and only an egg's")
        if spawns is not None:
            if set(spawns) != {"id"} or spawns["id"] not in type_ids:
                die(f"{name}: its default entity_data is {spawns}, not the id of an entity type alone")
            if type_ids[spawns["id"]] in egg_of:
                die(f"{name}: a second egg of {spawns['id']} - SpawnEggItem.byId would find either")
            egg_of[type_ids[spawns["id"]]] = item_ids[name]
        # (GameMasterBlockItem overrides getPlacementState alone - nobody's but a game master's: the placement asks.)
        f = itf["kPlainBlockItem"] if it["class"] in ("BlockItem", "GameMasterBlockItem") else 0
        f |= itf["kDoubleHigh"] if it["class"] == "DoubleHighBlockItem" else 0
        f |= itf["kStandingAndWall"] if it["class"] in ("StandingAndWallBlockItem", "HangingSignItem", "PlayerHeadItem", "BannerItem") else 0
        blk = block_ids[it["block"]] if "block" in it else 0xFFFF
        stack = comps.get("minecraft:max_stack_size", 1)
        if not 1 <= stack <= 99:
            die(f"{name}: max stack size {stack}")
        # What ItemStack.isDamageableItem() / isStackable() read. No vanilla item is unbreakable or
        # enchanted by default; the server's stack logic relies on that.
        f |= itf["kHasMaxDamage"] if "minecraft:max_damage" in comps else 0
        f |= itf["kHasDamage"] if "minecraft:damage" in comps else 0
        if "minecraft:unbreakable" in comps or comps.get("minecraft:damage", 0) != 0 or comps.get("minecraft:enchantments"):
            die(f"{name}: unbreakable, damaged or enchanted by default - item::ItemStack assumes no item is")
        if "minecraft:max_damage" in comps and stack != 1:
            die(f"{name}: damageable and stackable")
        equip_slot, equip_sound = 0xFF, 0
        eq = comps.get("minecraft:equippable")
        if eq is not None:
            equip_slot = EQUIPMENT_SLOTS.index(eq["slot"])
            equip_sound = sound(eq.get("equip_sound", "minecraft:item.armor.equip_generic"))  # Equippable.CODEC's default
            if "allowed_entities" in eq:
                allowed = eq["allowed_entities"]
                allowed = [allowed] if isinstance(allowed, str) else allowed
                if "minecraft:player" in allowed or any(a.startswith("#") and "minecraft:player" in entity_tag(a[1:]) for a in allowed):
                    die(f"{name}: players are among its allowed_entities - kEquipRestricted would be wrong")
                f |= itf["kEquipRestricted"]
        # ItemStack.canBeHurtBy(an explosion): DAMAGE_RESISTANT names a damage type tag.
        resistant = comps.get("minecraft:damage_resistant", {}).get("types")
        if resistant is not None:
            tag = damage_tags.get(with_ns(resistant.lstrip("#")))
            if not resistant.startswith("#") or tag is None:
                die(f"{name}: damage_resistant {resistant} is not a damage type tag of the jar")
            members = {v if isinstance(v, str) else v["id"] for v in tag}
            if any(m.startswith("#") for m in members):
                die(f"damage type tag {resistant} nests another tag: resolve it")
            hit = {"minecraft:explosion", "minecraft:player_explosion"} & members
            if len(hit) == 1:
                die(f"{name}: resists one kind of explosion and not the other")
            f |= itf["kExplosionProof"] if hit else 0
            # ...and canBeHurtBy(fire): ItemEntity.fireImmune asks about in_fire, Entity.baseTick
            # hurts with on_fire, Entity.lavaHurt with lava - one answer here, so one tag for all.
            fire = {"minecraft:in_fire", "minecraft:on_fire", "minecraft:lava"} & members
            if 0 < len(fire) < 3:
                die(f"{name}: resists {sorted(fire)} and not the rest of in_fire, on_fire and lava")
            f |= itf["kFireProof"] if fire else 0
        # ItemStack.getAttackAnimation(): the swing others see when the item's holder punches.
        # SwingAnimation.CODEC fills what the component leaves out from SwingAnimation.DEFAULT.
        anim = comps.get("minecraft:attack_animation", {})
        swing_type, swing_ticks = anim.get("type", swing_default_type), anim.get("duration", swing_default_ticks)
        if swing_type not in swing_types or swing_types[swing_type] > 3 or not 0 <= swing_ticks <= 0x3F:
            die(f"{name}: attack animation {anim} does not fit ItemInfo::attack_swing")
        # ItemStack.getInteractAnimation(): the swing of placing a block. The same for every item,
        # so the server keeps no table of it (Game::on_use_item_on).
        if comps.get("minecraft:interact_animation", {}) != {}:
            die(f"{name}: an interact animation of its own - the server swings with SwingAnimation.DEFAULT")
        remainder = game["items"][name].get("crafting_remainder")
        if remainder is not None and set(remainder) != {"id"}:
            die(f"{name}: a crafting remainder with a count or components: {remainder}")
        t.append(f"    {{{blk}, {equip_sound}, {stack}, 0x{f:X}, {equip_slot}, "
                 f"0x{swing_types[swing_type] << 6 | swing_ticks:02X}, {', '.join(map(str, gen_game.fuel_ticks(vanilla, comps, name)))}, "
                 f"{item_ids[remainder['id']] if remainder else 0}, item_kind::{kind}}},  // {name.split(':', 1)[1]}\n")
    t.append("};\n\n")
    if sorted(type_ids.values()) != list(range(len(type_ids))):
        die("entity_type ids are not dense")
    t.append("// SpawnEggItem.byId: the egg whose default ENTITY_DATA names each entity type, 0 = it has none\n"
             f"inline constexpr unsigned short kSpawnEggOf[{len(type_ids)}] = {{\n    ")
    t.append(", ".join(str(egg_of.get(i, 0)) for i in range(len(type_ids))))
    t.append("\n};\n\n")

    def in_world(name: str) -> bool:
        blk = next(x for x in ext_blocks if x["name"] == name)
        return bool(placement_kind(blk, ext_items.get(blk.get("item")), ported_of[name]))

    t.append(gen_game.block_transforms(vanilla, game, block_ids, first, in_world, sound,
                                       sorted(item_ids, key=item_ids.get), item_default_components,
                                       lambda tag: [n for n, i in sorted(block_ids.items(), key=lambda kv: kv[1])
                                                    if i in tagged(tag.split(":", 1)[1])]))

    # Collision boxes: kCollisionBoxes[kCollisionFirst[id] .. kCollisionFirst[id + 1])
    offsets = [0]
    for sh in shapes:
        offsets.append(offsets[-1] + len(sh))
    t.append(f"inline constexpr unsigned short kCollisionFirst[{len(offsets)}] = {{\n    ")
    t.append(", ".join(str(x) for x in offsets))
    t.append(f"\n}};\ninline constexpr Box kCollisionBoxes[{max(offsets[-1], 1)}] = {{\n")
    for sh in shapes:
        for b in sh:
            t.append("    {{" + ", ".join(cfloat(x) for x in b[:3]) + "}, {" + ", ".join(cfloat(x) for x in b[3:]) + "}},\n")
    t.append("};\n\n")
    t.append("// The blocks whose outline is moved by where they stand (state::kOutlineMoves), by block id:\n"
             "// BlockBehaviour.OffsetType - XZ, or XYZ - and Block.getMaxHorizontalOffset / getMaxVerticalOffset.\n"
             "struct ShapeOffset {\n    unsigned short block;\n    bool xyz;\n    float max_horizontal, max_vertical;\n};\n"
             f"inline constexpr ShapeOffset kShapeOffsets[{len(offset_rows)}] = {{\n")
    for block, xyz, max_h, max_v, name in sorted(offset_rows):
        t.append(f"    {{{block}, {'true' if xyz else 'false'}, {cfloat32(max_h)}, {cfloat32(max_v)}}},  // {name.split(':', 1)[1]}\n")
    t.append("};\n\n")
    t.append("// BlockState.getVisualShape (ClipContext.Block.VISUAL), of the blocks where it is not the collision shape: nothing, or the\n"
             "// outline. By block id.\n"
             "enum class Visual : unsigned char { kNothing, kOutline };\n"
             "struct VisualShape {\n    unsigned short block;\n    Visual shape;\n};\n"
             f"inline constexpr VisualShape kVisualShapes[{len(visual_rows)}] = {{\n")
    t.extend(f"    {{{block}, Visual::{rule}}},  // {name.split(':', 1)[1]}\n" for block, rule, name in sorted(visual_rows))
    t.append("};\n\n")
    for what, some in (("Outline", outline_shapes), ("Interaction", interaction_shapes)):
        firsts = [0]
        for sh in some:
            firsts.append(firsts[-1] + len(sh))
        t.append(f"inline constexpr unsigned short k{what}First[{len(firsts)}] = {{\n    ")
        t.append(", ".join(str(x) for x in firsts))
        t.append(f"\n}};\ninline constexpr Box k{what}Boxes[{max(firsts[-1], 1)}] = {{\n")
        for sh in some:
            for b in sh:
                t.append("    {{" + ", ".join(cfloat(x) for x in b[:3]) + "}, {" + ", ".join(cfloat(x) for x in b[3:]) + "}},\n")
        t.append("};\n\n")
    t.append(f"inline constexpr std::string_view kBlockNames[{len(ext_blocks)}] = {{\n")
    t.extend(f'    "{b["name"]}",\n' for b in ext_blocks)
    t.append("};\n\n}  // namespace proto::gen\n")
    files["block_tables.hpp"] = "".join(t)

    # ---- items.hpp: ids by name (the test client and future commands address items by name)
    comp_ids = {name: e["protocol_id"] for name, e in static_regs["minecraft:data_component_type"]["entries"].items()}
    it = [hdr, "\n#include <string_view>\n\n// Item registry ids.\nnamespace proto::gen::item {\n\n"]
    seen: dict[str, str] = {}
    for name in sorted(item_ids, key=item_ids.get):
        cid = ident(name)
        if cid in seen or cid == "kCount":
            die(f"item identifier clash: {name} vs {seen.get(cid)}")
        seen[cid] = name
        it.append(f"inline constexpr unsigned {cid} = {item_ids[name]};\n")
    it.append(f"\ninline constexpr unsigned kCount = {len(item_ids)};\n\n}}  // namespace proto::gen::item\n\n"
              "// Data component type ids (the keys of an item stack's component patch).\nnamespace proto::gen::component {\n\n")
    for name in sorted(comp_ids, key=comp_ids.get):
        it.append(f"inline constexpr unsigned {ident(name)} = {comp_ids[name]};\n")
    it.append(f"\ninline constexpr unsigned kCount = {len(comp_ids)};\n\n"
              "// Their names: the keys of a patch as a tag, what `stone[...]` spells out.\n"
              "inline constexpr std::string_view kNames[kCount] = {\n")
    it.extend(f'    "{name}",\n' for name in sorted(comp_ids, key=comp_ids.get))
    it.append("};\n\n}  // namespace proto::gen::component\n")
    # Sizes of the static registries a component value can point into: an id past the end makes a
    # client's decoder throw (Registry.byIdOrThrow), so the server has to check before passing one on.
    it.append("\n// Entry counts of static registries that component values refer to by id.\n"
              "namespace proto::gen::static_registry {\n\n")
    for key in ("potion", "mob_effect", "sound_event", "block_entity_type"):
        it.append(f"inline constexpr unsigned {ident(key)}Count = {len(static_regs['minecraft:' + key]['entries'])};\n")
    # ...and the names of those a component's Codec names its entries by.
    for key in ("potion", "mob_effect"):
        entries = static_regs["minecraft:" + key]["entries"]
        it.append(f"\ninline constexpr std::string_view {ident(key)}Names[{len(entries)}] = {{\n")
        it.extend(f'    "{name}",\n' for name in sorted(entries, key=lambda n: entries[n]["protocol_id"]))
        it.append("};\n")
    for key in ("villager_type", "map_decoration_type", "particle_type", "sound_event"):
        entries = static_regs["minecraft:" + key]["entries"]
        if key != "sound_event":
            it.append(f"inline constexpr unsigned {ident(key)}Count = {len(entries)};\n")
        it.append(f"\ninline constexpr std::string_view {ident(key)}Names[{len(entries)}] = {{\n")
        it.extend(f'    "{name}",\n' for name in sorted(entries, key=lambda n: entries[n]["protocol_id"]))
        it.append("};\n")
    it.append("\n}  // namespace proto::gen::static_registry\n")
    # The enums a component holds one of: a name in a tag (StringRepresentable), an id in a packet
    # (ByteBufCodecs.idMapper over the enum's own id, which is not always its ordinal).
    it.append("\n// Enums that are component values: the name a tag spells, the id a packet carries.\n"
              "namespace proto::gen::variant {\n\nstruct Named {\n    std::string_view name;\n    unsigned id;\n};\n")
    for cid, cls, id_field in (("kFox", "animal.fox.Fox$Variant", "id"), ("kSalmon", "animal.fish.Salmon$Variant", "id"),
                               ("kParrot", "animal.parrot.Parrot$Variant", "id"),
                               ("kTropicalFishPattern", "animal.fish.TropicalFish$Pattern", "packedId"),
                               ("kMooshroom", "animal.cow.MushroomCow$Variant", "id"),
                               ("kRabbit", "animal.rabbit.Rabbit$Variant", "id"), ("kHorse", "animal.equine.Variant", "id"),
                               ("kLlama", "animal.equine.Llama$Variant", "id"), ("kAxolotl", "animal.axolotl.Axolotl$Variant", "id")):
        constants = game["enums"].get("net.minecraft.world.entity." + cls)
        if not constants or any("serialized" not in c or not isinstance(c.get(id_field), int) for c in constants):
            die(f"gamedata/enums.json: {cls} is not an enum of names and ids any more")
        it.append(f"inline constexpr Named {cid}[{len(constants)}] = {{" +
                  ", ".join(f'{{"{c["serialized"]}", {c[id_field]}}}' for c in constants) + "};\n")
    it.append("\n}  // namespace proto::gen::variant\n")
    files["items.hpp"] = "".join(it)

    # ---- item_defaults.bin: the components every item has of its own (Item.components()), each
    # as the tag its Codec reads - the report is that Codec's JSON. Per item, in id order:
    # [varint n] then n x ([varint component][varint length][a nameless tag]). The server reads
    # them at startup through the same code that reads a command's `stone[...]` (item/codec.cpp).
    defaults = bytearray()
    for name in sorted(item_ids, key=item_ids.get):
        comps = {} if name == "minecraft:air" and not (comp_dir / "air.json").exists() else item_default_components(name)
        defaults += varint(len(comps))
        for comp in sorted(comps, key=comp_ids.get):
            if comp not in comp_ids:
                die(f"{name}: a default component {comp} that is no data component type")
            tag = nbt_of_json(comps[comp])
            defaults += varint(comp_ids[comp]) + varint(len(tag)) + tag
    files["item_defaults.bin"] = bytes(defaults)

    entity_ids = {n.split(":", 1)[1]: e["protocol_id"] for n, e in static_regs["minecraft:entity_type"]["entries"].items()}
    physics = gen_physics.emit(hdr, v["id"], ext_blocks, st, shapes, data.get("collision_grids", []), game, tagged, placeable_names, entity_ids,
                               cfloat32, blocks)
    physics_stats = physics.pop("_physics_stats")
    files.update(physics)
    files["_stats"] = {"placeable": sum(kinds[1:]), "blocks": len(ext_blocks), **physics_stats}
    files["_placeable"] = placeable_names
    return files


# EnvironmentAttributes.BED_RULE and STRAW_BED_RULE, in the order of dimension::Type::bed_rules (bed_rule::kStraw).
BED_RULE_ATTRIBUTES = ("minecraft:gameplay/bed_rule", "minecraft:gameplay/straw_bed_rule")


def bed_rule_bits(where: str, rule: dict) -> int:
    """A BedRule as its codec writes it, in the bits of bed_rule::*."""
    values = ["always", "when_dark", "never"]  # BedRule.Rule
    rule = dict(rule)
    sleep, spawn = values.index(rule.pop("can_sleep")), values.index(rule.pop("can_set_spawn"))
    bits = sleep | spawn << 2 | (16 if rule.pop("destroy_on_use", False) else 0) | (32 if rule.pop("destroy_on_leave", False) else 0)
    message = rule.pop("error_message", None)
    if rule or message not in (None, {"translate": "block.minecraft.bed.no_sleep"}):
        die(f"{where}: its bed rule has {sorted(rule)} or another error message than server/blocks/beds.cpp knows")
    return bits | (64 if message else 0)


# The attributes the server reads off a timeline, by that timeline. Nothing else sets one of them - but a dimension type says
# its own gameplay/sky_light_level -, so that in a dimension the timeline does not run in (dimension::Type::has_day, has_moon)
# each of them is its default. (EnvironmentAttributes: 15, false, 0.002, neither open nor shut, 0, false; 0, the full moon.)
SKY_LIGHT_LEVEL = "minecraft:gameplay/sky_light_level"
TIMELINE_ATTRIBUTES = {
    "minecraft:day": (SKY_LIGHT_LEVEL, "minecraft:gameplay/monsters_burn", "minecraft:gameplay/turtle_egg_hatch_chance",
                      "minecraft:gameplay/eyeblossom_open", "minecraft:visual/sun_angle", "minecraft:gameplay/creaking_active"),
    "minecraft:moon": ("minecraft:gameplay/surface_slime_spawn_chance", "minecraft:visual/moon_phase"),
}


def timelines_of(dimension: dict, vanilla: "VanillaData") -> list[str]:
    """The timelines that run in a dimension type (DimensionType.timelines: a name, a list of them, or a tag)."""
    def named(value: str) -> list[str]:
        if not value.startswith("#"):
            return [with_ns(value)]
        tag = vanilla.zip.read(f"data/minecraft/tags/timeline/{with_ns(value[1:]).split(':', 1)[1]}.json")
        return [name for entry in json.loads(tag)["values"] for name in named(entry)]

    which = dimension.get("timelines", [])
    return [name for value in ([which] if isinstance(which, str) else which) for name in named(value)]


def infiniburn_of(vanilla: "VanillaData") -> tuple[list[list[str]], dict[str, int]]:
    """DimensionType.infiniburn: the block tag that a fire asks about what is under it, in a dimension of that type. The
    tags there are, those that come to the same blocks together, and of each dimension type (its path) which of them is its
    own."""
    raw = vanilla.tags("block")
    names = {with_ns(b["id"] if isinstance(b, dict) else b) for blocks in raw.values() for b in blocks}
    flat = flatten_tags(raw, {name: name for name in names if not name.startswith("#")}, "minecraft:block")
    tags: list[list[str]] = []
    own = {}
    for path in sorted(n for n in vanilla.names if n.startswith("data/minecraft/dimension_type/") and n.endswith(".json")):
        kind, j = path.rsplit("/", 1)[1][:-5], json.loads(vanilla.zip.read(path))
        tag = j.get("infiniburn", "")
        if not tag.startswith("#") or tag[1:] not in flat or "minecraft:gameplay/increased_fire_burnout" in j.get("attributes", {}):
            die(f"{path}: its infiniburn is no block tag, or the dimension itself has increased_fire_burnout - read FireBlock.tick")
        own[kind] = next((i for i, same in enumerate(tags) if set(flat[same[0]]) == set(flat[tag[1:]])), len(tags))
        if own[kind] == len(tags):
            tags.append([tag[1:]])
        elif tag[1:] not in tags[own[kind]]:
            tags[own[kind]].append(tag[1:])
    return tags, own


def emit_dimension_types(v: dict, regs: list[tuple[str, list[str]]], vanilla: "VanillaData") -> str:
    entries = dict(regs)["dimension_type"]
    out = [HEADER.format(id=v["id"], proto=v["protocol_version"]), """
// The parts of each dimension type the world storage is shaped by, in network id order
// (reg::dimension_type). From data/minecraft/dimension_type/*.json in the vanilla datapack.
namespace proto::gen::dimension {

struct Type {
    int min_y;          // lowest block y; a multiple of 16
    int height;         // blocks; a multiple of 16
    bool has_skylight;
    bool has_ceiling;
    bool fast_lava;         // EnvironmentAttributes.FAST_LAVA: lava flows as fast and as far as it does in the nether
    bool water_evaporates;  // EnvironmentAttributes.WATER_EVAPORATES: water that is poured here is gone
    // DimensionType.coordinateScale: how many blocks of the overworld's a block here is across
    // (getTeleportationScale: the old dimension's over the new one's)
    double coordinate_scale;
    // DimensionType.logicalHeight: how far up a portal may be built and a chorus fruit may take one
    // (PortalForcer.createPortal: "level.getMinY() + level.getLogicalHeight() - 1")
    int logical_height;
    // EnvironmentAttributes.BED_RULE and STRAW_BED_RULE: what a bed is for here (bed_rule::*; which of the two a
    // bed's is, its BlockInfo::alt[0] says)
    unsigned short bed_rules[2];
    // EnvironmentAttributes.SNOW_GOLEM_MELTS of the dimension: a snow golem here melts (a biome that says yes says it
    // too: gen::mobs::kSnowGolemMeltsBiomes)
    bool snow_golem_melts;
    // DimensionType.hasFixedTime ("has_fixed_time", false where it is not said): Level.isBrightOutside is never true
    // here, nor isDarkOutside - whatever the overworld's sky does
    bool fixed_time;
    // EnvironmentAttributes.PIGLINS_ZOMBIFY of the dimension: a hoglin becomes a zoglin here (Hoglin.isConverting) - true
    // where a dimension type says nothing (the attribute's default), and no biome or timeline says anything
    bool piglins_zombify;
    // EnvironmentAttributes.NETHER_PORTAL_SPAWNS_PIGLINS of the dimension: a zombified piglin comes out of a nether portal
    // here now and then (NetherPortalBlock.randomTick) - of the overworld's types; false where one says nothing
    bool nether_portal_spawns_piglins;
    // DimensionType.ambientLight: how bright a place without any light is to who asks LevelReader
    // .getLightLevelDependentMagicValue ("Mth.lerp(dimensionType().ambientLight(), curvedV, 1)")
    float ambient_light;
    // EnvironmentAttributes.SKY_LIGHT_LEVEL as the dimension type has it, before the day's timeline and the weather: the
    // attribute's default where it says nothing (Level.updateSkyBrightness: server/clock.cpp)
    float sky_light_level;
    // Whether the timelines `day` and `moon` run here (DimensionType.timelines). Where one does not, every attribute it
    // says something of is its default, whatever the overworld's clock is at: gen.TIMELINE_ATTRIBUTES names those the server reads
    bool has_day, has_moon;
    // DimensionType.infiniburn: which of gen::fire::kInfiniburn a block has here that a fire on it does not go out on
    // (FireBlock.tick)
    unsigned char infiniburn;
};

"""]
    for path in vanilla.zip.namelist():
        if path.startswith("data/minecraft/worldgen/biome/") and path.endswith(".json") and any(
                key in vanilla.zip.read(path) for key in (b"gameplay/fast_lava", b"gameplay/water_evaporates")):
            die(f"{path}: a biome says how lava flows or whether water stays - Type's two flags are a dimension's")
        if path.startswith(("data/minecraft/worldgen/biome/", "data/minecraft/timeline/")) and b"piglins_zombify" in vanilla.zip.read(path):
            die(f"{path} says where piglins become zombified: that is the dimension's here (dimension::Type::piglins_zombify)")
        if path.startswith(("data/minecraft/worldgen/biome/", "data/minecraft/timeline/")) and b"nether_portal_spawns_piglin" in vanilla.zip.read(path):
            die(f"{path} says where portals let piglins out: that is the dimension's here (dimension::Type::nether_portal_spawns_piglins)")
        # (An attribute's value may come from the dimension, a biome or a timeline: a bed's is the dimension's here.)
        if path.startswith(("data/minecraft/worldgen/biome/", "data/minecraft/timeline/")) and b"bed_rule" in vanilla.zip.read(path):
            die(f"{path} changes a bed rule: a bed's rule is its dimension's here (dimension::Type::bed_rules)")
        if path.startswith(("data/minecraft/worldgen/biome/", "data/minecraft/timeline/", "data/minecraft/dimension_type/")):
            text = vanilla.zip.read(path).decode()
            for timeline, attributes in TIMELINE_ATTRIBUTES.items():
                for attribute in attributes:
                    if f'"{attribute}"' in text and path != f"data/minecraft/timeline/{timeline.split(':', 1)[1]}.json" and not (
                            attribute == SKY_LIGHT_LEVEL and path.startswith("data/minecraft/dimension_type/")):
                        die(f"{path} says something of {attribute}, which the server reads off the timeline {timeline} alone "
                            "(dimension::Type::has_day, has_moon)")
    out.append(f"inline constexpr Type kTypes[{len(entries)}] = {{\n")
    _, infiniburn = infiniburn_of(vanilla)
    for name in entries:
        j = json.loads(vanilla.zip.read(f"data/minecraft/dimension_type/{name.split(':', 1)[1]}.json"))
        if j["min_y"] % 16 or j["height"] % 16:
            die(f"{name}: min_y/height are not multiples of 16")
        # What a dimension type says of an environment attribute is its value there (no biome
        # says anything of these two); what it does not say is the attribute's default, false.
        gameplay = [j.get("attributes", {}).get(f"minecraft:gameplay/{key}", False) for key in ("fast_lava", "water_evaporates")]
        if any(not isinstance(value, bool) for value in gameplay):
            die(f"{name}: fast_lava / water_evaporates is no plain boolean any more - read EnvironmentAttributes again")
        scale = j["coordinate_scale"]
        if not isinstance(scale, (int, float)) or not 1.0e-5 <= scale <= 3.0e7:  # DimensionType.DIRECT_CODEC's range
            die(f"{name}: coordinate_scale is {scale!r}")
        logical = j["logical_height"]
        if not isinstance(logical, int) or not 0 <= logical <= j["height"]:  # ("logical_height cannot be higher than height")
            die(f"{name}: logical_height is {logical!r}")
        attributes = j.get("attributes", {})
        if any(key not in attributes for key in BED_RULE_ATTRIBUTES):
            die(f"{name}: says nothing of a bed rule - the attribute's default is not read here")
        beds = ", ".join(str(bed_rule_bits(f"{name} {key}", attributes[key])) for key in BED_RULE_ATTRIBUTES)
        melts = attributes.get("minecraft:gameplay/snow_golem_melts", False)
        if not isinstance(melts, bool):
            die(f"{name}: snow_golem_melts is {melts!r}, not a plain boolean - read EnvironmentAttributes again")
        zombify = attributes.get("minecraft:gameplay/piglins_zombify", True)
        if not isinstance(zombify, bool):
            die(f"{name}: piglins_zombify is {zombify!r}, not a plain boolean - read EnvironmentAttributes again")
        piglins = attributes.get("minecraft:gameplay/nether_portal_spawns_piglin", False)
        if not isinstance(piglins, bool):
            die(f"{name}: nether_portal_spawns_piglin is {piglins!r}, not a plain boolean - read EnvironmentAttributes again")
        fixed = j.get("has_fixed_time", False)
        if not isinstance(fixed, bool):
            die(f"{name}: has_fixed_time is {fixed!r}, not a plain boolean - read DimensionType.DIRECT_CODEC again")
        # (EnvironmentAttributes.SKY_LIGHT_LEVEL: 15 where nothing says otherwise, and never out of 0 to 15.)
        ambient, sky_light = j["ambient_light"], attributes.get(SKY_LIGHT_LEVEL, 15.0)
        if any(isinstance(value, bool) or not isinstance(value, (int, float)) for value in (ambient, sky_light)):
            die(f"{name}: ambient_light is {ambient!r} and {SKY_LIGHT_LEVEL} {sky_light!r}: no plain numbers - read DimensionType again")
        if not 0 <= ambient <= 1 or not 0 <= sky_light <= 15:
            die(f"{name}: ambient_light is {ambient!r} and {SKY_LIGHT_LEVEL} {sky_light!r}, out of what server/clock.cpp expects")
        runs = [str(timeline in timelines_of(j, vanilla)).lower() for timeline in TIMELINE_ATTRIBUTES]
        out.append(f"    {{{j['min_y']}, {j['height']}, {str(j['has_skylight']).lower()}, {str(j['has_ceiling']).lower()}, "
                   f"{str(gameplay[0]).lower()}, {str(gameplay[1]).lower()}, {float(scale)!r}, {logical}, {{{beds}}}, "
                   f"{str(melts).lower()}, {str(fixed).lower()}, {str(zombify).lower()}, {str(piglins).lower()}, "
                   f"{cfloat32(ambient)}, {cfloat32(sky_light)}, {', '.join(runs)}, {infiniburn[name.split(':', 1)[1]]}}},  // {name}\n")
    out.append("};\n\n}  // namespace proto::gen::dimension\n")
    return "".join(out)


def _chat_style(name: str, style: dict | None) -> str:
    """The Style of a ChatTypeDecoration as the tag of it (text::transcode_style), which is a string of C++ here."""
    if not style:
        return "{}"
    if style != {"color": "gray", "italic": True}:
        die(f"{name}: a style of {style} - this writes one that is grey and slanted alone")
    # (color: a string; italic: a byte. Style.Serializer's codec has them in this order, and so has the HashMap of a CompoundTag, which is
    # what is written: String.hashCode puts "color" into the fourth of its sixteen buckets and "italic" into the thirteenth.)
    tag = b"\x0a" + b"\x08\x00\x05color\x00\x04gray" + b"\x01\x00\x06italic\x01" + b"\x00"
    return f'{{"{"".join(f"{chr(92)}{b:03o}" for b in tag)}", {len(tag)}}}'


def emit_chat_types(v: dict, regs: list[tuple[str, list[str]]], vanilla: "VanillaData") -> str:
    """ChatType.chat of every chat type: the translation a message of that type is shown through,
    and what goes into it. A client decorates the messages it is sent by itself; a server needs
    this for what it prints (MinecraftServer.logChatMessage) and tells the console."""
    entries = dict(regs)["chat_type"]
    params = {"sender": "kSender", "target": "kTarget", "content": "kContent"}
    out = [HEADER.format(id=v["id"], proto=v["protocol_version"]), """
#include <string_view>

// How a chat message of each type reads, in network id order (reg::chat_type). From
// data/minecraft/chat_type/*.json in the vanilla datapack: ChatTypeDecoration.
namespace proto::gen::chat_type {

enum Param : unsigned char { kSender, kTarget, kContent };  // ChatTypeDecoration.Parameter

inline constexpr unsigned kMostParams = 16;  // (of the jar's none has more than three)
struct Decoration {
    std::string_view translation_key;
    unsigned char count;
    Param params[kMostParams];  // the translation's arguments, in order
    std::string_view style;     // Style, as a client is sent one: the bytes of a compound, its type first; none: Style.EMPTY
};

"""]
    out.append(f"inline constexpr Decoration kChat[{len(entries)}] = {{\n")
    for name in entries:
        chat = json.loads(vanilla.zip.read(f"data/minecraft/chat_type/{name.split(':', 1)[1]}.json"))["chat"]
        given = chat["parameters"]
        if len(given) > 3 or any(p not in params for p in given):
            die(f"{name}: chat parameters {given} - ChatTypeDecoration.Parameter has changed")
        row = ", ".join(params[p] for p in given)
        out.append(f'    {{"{chat["translation_key"]}", {len(given)}, {{{row}}}, {_chat_style(name, chat.get("style"))}}},  // {name}\n')
    out.append("};\n\n}  // namespace proto::gen::chat_type\n")
    return "".join(out)


def emit_paintings(regs: list[tuple[str, list[str]]], vanilla: "VanillaData") -> str:
    """Every painting variant's size in blocks, and whether one that is hung may come out as it (#placeable): what is
    appended to entities.hpp."""
    entries = dict(regs)["painting_variant"]
    placeable = set(flatten_tags(vanilla.tags("painting_variant"), {n: i for i, n in enumerate(entries)},
                                 "minecraft:painting_variant")["minecraft:placeable"])
    out = ["""
// The pictures (reg::painting_variant), in network id order: PaintingVariant.width and height, in blocks, and whether it is
// one of those a painting that is hung is drawn from (#placeable). From data/minecraft/painting_variant/*.json.
namespace proto::gen::painting {

struct Variant {
    unsigned char width, height;
    bool placeable;
};

"""]
    rows, widest = [], 0
    for i, name in enumerate(entries):
        one = json.loads(vanilla.zip.read(f"data/minecraft/painting_variant/{name.split(':', 1)[1]}.json"))
        if not (1 <= one["width"] <= 16 and 1 <= one["height"] <= 16):
            die(f"{name}: {one['width']} x {one['height']} blocks - PaintingVariant.DIRECT_CODEC has changed")
        widest = max(widest, one["width"])
        rows.append(f"    {{{one['width']}, {one['height']}, {str(i in placeable).lower()}}},  // {name}\n")
    out.append(f"inline constexpr unsigned kCount = {len(entries)}, kWidest = {widest};\n")
    out.append("inline constexpr Variant kVariants[kCount] = {\n" + "".join(rows) + "};\n\n}  // namespace proto::gen::painting\n")
    return "".join(out)


def emit_timelines(v: dict, regs: list[tuple[str, list[str]]], vanilla: "VanillaData") -> str:
    """World clocks and the timelines that run on them: what `/time` names, and how dark the
    overworld's sky is at a clock's time (Level.updateSkyBrightness)."""
    by_path = dict(regs)
    clocks, timelines, dims = by_path["world_clock"], by_path["timeline"], by_path["dimension_type"]

    def read(kind: str, name: str) -> dict:
        return json.loads(vanilla.zip.read(f"data/minecraft/{kind}/{name.split(':', 1)[1]}.json"))

    out = [HEADER.format(id=v["id"], proto=v["protocol_version"]), """
#include <string_view>

// World clocks (reg::world_clock) and timelines (reg::timeline), in network id order. From
// data/minecraft/timeline/*.json and dimension_type/*.json in the vanilla datapack.
namespace proto::gen::timeline {

inline constexpr int kNoClock = -1;

struct Timeline {
    unsigned clock;  // the world clock it runs on
    int period;      // period_ticks; 0: it does not repeat
};

// ClockTimeMarker: a named moment of a timeline - of its clock, that is.
struct Marker {
    std::string_view name;
    unsigned clock;
    int ticks;
    int period;             // its timeline's; 0: none
    bool show_in_commands;  // offered by `/time set`
};

struct Keyframe {
    int ticks;
    float value;
};

"""]
    rows, markers, seen = [], [], set()
    for name in timelines:
        j = read("timeline", name)
        if with_ns(j["clock"]) not in clocks:
            die(f"{name}: clock {j['clock']} is no world clock")
        clock, period = clocks.index(with_ns(j["clock"])), j.get("period_ticks", 0)
        rows.append(f"    {{{clock}, {period}}},  // {name}\n")
        for marker, info in j.get("time_markers", {}).items():
            ticks, shown = (info, False) if isinstance(info, int) else (info["ticks"], info.get("show_in_commands", False))
            if (clock, marker) in seen:      # Timeline.validateRegistry
                die(f"{name}: time marker {marker} is defined twice for one clock")
            seen.add((clock, marker))
            markers.append(f'    {{"{with_ns(marker)}", {clock}, {ticks}, {period}, {str(shown).lower()}}},\n')
    out.append(f"inline constexpr Timeline kTimelines[{len(rows)}] = {{\n" + "".join(rows) + "};\n\n")
    out.append(f"inline constexpr Marker kMarkers[{len(markers)}] = {{\n" + "".join(markers) + "};\n\n")

    # DimensionType.defaultClock: the clock `/time` means in a dimension.
    out.append(f"// DimensionType.defaultClock, by reg::dimension_type.\ninline constexpr int kDefaultClock[{len(dims)}] = {{\n")
    for name in dims:
        clock = read("dimension_type", name).get("default_clock")
        out.append(f"    {clocks.index(with_ns(clock)) if clock else 'kNoClock'},  // {name}\n")
    out.append("};\n\n")

    # gameplay/sky_light_level in the overworld: the attribute's own default, times what the
    # timelines of the dimension make of it. The server computes Level.skyDarken from it, so
    # everything about it that is data is checked to be what the C++ expects.
    attribute = "minecraft:gameplay/sky_light_level"
    overworld = read("dimension_type", "minecraft:overworld")
    if attribute in overworld.get("attributes", {}):
        die(f"the overworld sets {attribute} itself now: teach emit_timelines and server/clock.cpp")

    in_overworld = timelines_of(overworld, vanilla)
    having = [n for n in in_overworld if attribute in read("timeline", n).get("tracks", {})]
    if len(having) != 1:
        die(f"{attribute}: tracks in {having}, expected exactly one timeline of the overworld's")
    track = read("timeline", having[0])["tracks"][attribute]
    if track.get("modifier") != "multiply" or track.get("ease", "linear") != "linear" or len(track["keyframes"]) < 2:
        die(f"{attribute} in {having[0]}: {track} - no longer a linear track that multiplies")
    if not read("timeline", having[0]).get("period_ticks"):
        die(f"{having[0]} has no period")
    keys = track["keyframes"]
    out.append(f"// {attribute} of {having[0]}: a factor (modifier \"multiply\"), linear between keyframes.\n"
               f"inline constexpr unsigned kSkyLightTimeline = {timelines.index(having[0])};\n"
               f"inline constexpr Keyframe kSkyLight[{len(keys)}] = {{\n")
    out.extend(f"    {{{k['ticks']}, {k['value']!r}f}},\n" for k in keys)
    out.append("};\n\n")
    # visual/sun_angle in the overworld: what a daylight detector reads the time of day off. A track of the same
    # timeline that sets the value (no modifier: "override"), eased by a cubic bezier.
    attribute = "minecraft:visual/sun_angle"
    if attribute in overworld.get("attributes", {}):
        die(f"the overworld sets {attribute} itself now: teach emit_timelines and server/clock.cpp")
    if [n for n in in_overworld if attribute in read("timeline", n).get("tracks", {})] != having:
        die(f"{attribute}: not a track of {having[0]} alone")
    for path in vanilla.names:
        if path.startswith("data/minecraft/worldgen/biome/") and b"sun_angle" in vanilla.zip.read(path):
            die(f"{path} changes the sun's angle: it is one for the whole overworld here (server/clock.cpp)")
    track = read("timeline", having[0])["tracks"][attribute]
    bezier = track.get("ease", {}).get("cubic_bezier") if isinstance(track.get("ease"), dict) else None
    if "modifier" in track or not bezier or len(bezier) != 4 or len(track["keyframes"]) < 2:
        die(f"{attribute} in {having[0]}: {track} - no longer a track that overrides, eased by a cubic bezier")
    keys = track["keyframes"]
    out.append(f"// {attribute} of {having[0]}: the value itself, in degrees, eased between keyframes by a cubic bezier\n"
               f"// (EasingType.CubicBezier: x1, y1, x2, y2).\n"
               f"inline constexpr float kSunAngleBezier[4] = {{{', '.join(repr(float(b)) + 'f' for b in bezier)}}};\n"
               f"inline constexpr Keyframe kSunAngle[{len(keys)}] = {{\n")
    out.extend(f"    {{{k['ticks']}, {float(k['value'])!r}f}},\n" for k in keys)
    out.append("};\n\n")
    # gameplay/turtle_egg_hatch_chance in the overworld: what a turtle's egg asks at a random tick. A track of the
    # same timeline that holds a value from one keyframe to the next (ease "constant") and can only raise the
    # attribute's own default (modifier "maximum").
    attribute = "minecraft:gameplay/turtle_egg_hatch_chance"
    if attribute in overworld.get("attributes", {}):
        die(f"the overworld sets {attribute} itself now: teach emit_timelines and server/clock.cpp")
    if [n for n in in_overworld if attribute in read("timeline", n).get("tracks", {})] != having:
        die(f"{attribute}: not a track of {having[0]} alone")
    for path in vanilla.names:
        if path.startswith("data/minecraft/worldgen/biome/") and b"turtle_egg_hatch_chance" in vanilla.zip.read(path):
            die(f"{path} changes how a turtle's egg hatches: it is one chance for the whole overworld here (server/clock.cpp)")
    track = read("timeline", having[0])["tracks"][attribute]
    if track.get("modifier") != "maximum" or track.get("ease") != "constant" or len(track["keyframes"]) < 2:
        die(f"{attribute} in {having[0]}: {track} - no longer a track of constant stretches that raises the default")
    keys = track["keyframes"]
    out.append(f"// {attribute} of {having[0]}: from each keyframe to the next the value is the keyframe's (ease\n"
               f"// \"constant\"), and the attribute is that or its default, whichever is more (modifier \"maximum\").\n"
               f"inline constexpr Keyframe kTurtleEggHatchChance[{len(keys)}] = {{\n")
    out.extend(f"    {{{k['ticks']}, {float(k['value'])!r}f}},\n" for k in keys)
    out.append("};\n\n}  // namespace proto::gen::timeline\n")
    return "".join(out)


# ----------------------------------------------------------------------------- entities

def pseudo_of(version: str, classes: list[str], method_rx: str | None) -> str:
    """Pseudo-code of some methods (tools/mcgen/pseudo.py); static, like javap()."""
    import pseudo
    return pseudo.pseudo(mcgen.javap_text(version, mcgen.JAVAP_CODE, classes), method_rx)


def class_parents(version: str, classes: set[str]) -> dict[str, str]:
    """{class: superclass} for `classes` and everything above them, from javap class headers."""
    parents: dict[str, str] = {}
    todo = set(classes)
    while todo:
        text = mcgen.javap_text(version, ["-p"], sorted(todo))
        for m in re.finditer(r"^(?:public |abstract |final )*class ([\w.$]+)(?:<.*?>)?(?: extends ([\w.$]+))?", text, re.M):
            parents[m.group(1)] = m.group(2) or ""  # no extends clause: a root (java.lang.Object)
        missing = todo - set(parents)
        if missing:
            die(f"no class header found for {sorted(missing)[:3]}")
        todo = {p for p in parents.values() if p.startswith("net.minecraft.") and p not in parents}
    return parents


def f32(x: float) -> float:
    import struct
    return struct.unpack("<f", struct.pack("<f", x))[0]


def cfloat32(x: float) -> str:
    """Shortest float literal that round-trips to the same 32-bit value."""
    for digits in range(1, 10):
        r = f"{x:.{digits}g}"
        if f32(float(r)) == f32(x):
            return (r if ("." in r or "e" in r) else r + ".0") + "f"
    die(f"cannot print {x!r} as a float")


# Classes whose synchronized data the server writes itself, root first. Ids continue down the
# hierarchy (ClassTreeIdRegistry), so every class on the way to a leaf has to be listed.
ENTITY_DATA_CLASSES = [
    ("entity", "net.minecraft.world.entity.Entity", None),
    ("living_entity", "net.minecraft.world.entity.LivingEntity", "entity"),
    ("avatar", "net.minecraft.world.entity.Avatar", "living_entity"),
    ("player", "net.minecraft.world.entity.player.Player", "avatar"),
    ("item_entity", "net.minecraft.world.entity.item.ItemEntity", "entity"),
    ("primed_tnt", "net.minecraft.world.entity.item.PrimedTnt", "entity"),
    ("falling_block", "net.minecraft.world.entity.item.FallingBlockEntity", "entity"),
    ("experience_orb", "net.minecraft.world.entity.ExperienceOrb", "entity"),
    # A firework rocket: the stack it is shown as, whom it is attached to, whether it was shot at an angle.
    ("firework_rocket_entity", "net.minecraft.world.entity.projectile.FireworkRocketEntity", "entity"),
    ("mob", "net.minecraft.world.entity.Mob", "living_entity"),
    ("ageable_mob", "net.minecraft.world.entity.AgeableMob", "mob"),
    ("armor_stand", "net.minecraft.world.entity.decoration.ArmorStand", "living_entity"),
    # The farm animals: a variant of the model and of the sounds, a sheep's wool, a mooshroom's colour.
    # (PathfinderMob, between Mob and AgeableMob, Animal, between AgeableMob and them, and AbstractCow define
    # nothing: ENTITY_DATA_NONE.)
    ("chicken", "net.minecraft.world.entity.animal.chicken.Chicken", "ageable_mob"),
    ("cow", "net.minecraft.world.entity.animal.cow.Cow", "ageable_mob"),
    ("mushroom_cow", "net.minecraft.world.entity.animal.cow.MushroomCow", "ageable_mob"),
    ("pig", "net.minecraft.world.entity.animal.pig.Pig", "ageable_mob"),
    ("sheep", "net.minecraft.world.entity.animal.sheep.Sheep", "ageable_mob"),
    # A polar bear: whether it stands up (its client's stand animation).
    ("polar_bear", "net.minecraft.world.entity.animal.polarbear.PolarBear", "ageable_mob"),
    # The monsters that think (Monster and AbstractSkeleton define nothing: ENTITY_DATA_NONE).
    ("zombie", "net.minecraft.world.entity.monster.zombie.Zombie", "mob"),
    ("creeper", "net.minecraft.world.entity.monster.Creeper", "mob"),
    ("spider", "net.minecraft.world.entity.monster.spider.Spider", "mob"),
    ("skeleton", "net.minecraft.world.entity.monster.skeleton.Skeleton", "mob"),
    ("bogged", "net.minecraft.world.entity.monster.skeleton.Bogged", "mob"),
    ("enderman", "net.minecraft.world.entity.monster.Enderman", "mob"),
    ("shulker", "net.minecraft.world.entity.monster.Shulker", "mob"),
    ("blaze", "net.minecraft.world.entity.monster.Blaze", "mob"),
    # (AbstractGolem, between PathfinderMob and it, defines nothing.)
    ("snow_golem", "net.minecraft.world.entity.animal.golem.SnowGolem", "mob"),
    ("iron_golem", "net.minecraft.world.entity.animal.golem.IronGolem", "mob"),
    # The mobs that think with a Brain.
    ("armadillo", "net.minecraft.world.entity.animal.armadillo.Armadillo", "ageable_mob"),
    ("zoglin", "net.minecraft.world.entity.monster.Zoglin", "mob"),
    # A camel: what a horse shows of itself (tame, eating ...), whether it dashes, and since when it sits or stands.
    ("abstract_horse", "net.minecraft.world.entity.animal.equine.AbstractHorse", "ageable_mob"),
    ("camel", "net.minecraft.world.entity.animal.camel.Camel", "abstract_horse"),
    ("hoglin", "net.minecraft.world.entity.monster.hoglin.Hoglin", "ageable_mob"),
    ("sniffer", "net.minecraft.world.entity.animal.sniffer.Sniffer", "ageable_mob"),
    ("goat", "net.minecraft.world.entity.animal.goat.Goat", "ageable_mob"),
    # The dragon of the end: which phase it is in (its client plays the phases' sounds and breath by it).
    ("ender_dragon", "net.minecraft.world.entity.boss.enderdragon.EnderDragon", "mob"),
    ("frog", "net.minecraft.world.entity.animal.frog.Frog", "ageable_mob"),
    # What a structure comes with, for what it looks like: a villager's kind and trade, the coat of a cat and a horse, the
    # variant of a zombie nautilus. (Monster, between Mob and Zombie, defines nothing: ENTITY_DATA_NONE.)
    ("abstract_villager", "net.minecraft.world.entity.npc.villager.AbstractVillager", "ageable_mob"),
    ("villager", "net.minecraft.world.entity.npc.villager.Villager", "abstract_villager"),
    ("zombie_villager", "net.minecraft.world.entity.monster.zombie.ZombieVillager", "zombie"),
    ("tamable_animal", "net.minecraft.world.entity.TamableAnimal", "ageable_mob"),
    ("cat", "net.minecraft.world.entity.animal.feline.Cat", "tamable_animal"),
    ("abstract_nautilus", "net.minecraft.world.entity.animal.nautilus.AbstractNautilus", "tamable_animal"),
    ("zombie_nautilus", "net.minecraft.world.entity.animal.nautilus.ZombieNautilus", "abstract_nautilus"),
    ("horse", "net.minecraft.world.entity.animal.equine.Horse", "abstract_horse"),
    ("abstract_chested_horse", "net.minecraft.world.entity.animal.equine.AbstractChestedHorse", "abstract_horse"),
    ("llama", "net.minecraft.world.entity.animal.equine.Llama", "abstract_chested_horse"),
    # What is ridden and lives no more than that: how it shakes of a hit, a boat's paddles, what a cart carries. And a strider: how
    # long it runs for a fungus on a stick, whether it shivers.
    ("vehicle_entity", "net.minecraft.world.entity.vehicle.VehicleEntity", "entity"),
    ("abstract_boat", "net.minecraft.world.entity.vehicle.boat.AbstractBoat", "vehicle_entity"),
    ("abstract_minecart", "net.minecraft.world.entity.vehicle.minecart.AbstractMinecart", "vehicle_entity"),
    ("minecart_furnace", "net.minecraft.world.entity.vehicle.minecart.MinecartFurnace", "abstract_minecart"),
    ("minecart_command_block", "net.minecraft.world.entity.vehicle.minecart.MinecartCommandBlock", "abstract_minecart"),
    ("strider", "net.minecraft.world.entity.monster.Strider", "ageable_mob"),
    # What flies. Projectile and ThrowableProjectile stand between these and Entity and define nothing
    # (ENTITY_DATA_NONE: emit_entities looks).
    ("throwable_item_projectile", "net.minecraft.world.entity.projectile.throwableitemprojectile.ThrowableItemProjectile", "entity"),
    # (An eye that shows the way is no Projectile: the stack it is shown as is its own.)
    ("eye_of_ender", "net.minecraft.world.entity.projectile.EyeOfEnder", "entity"),
    ("abstract_arrow", "net.minecraft.world.entity.projectile.arrow.AbstractArrow", "entity"),
    ("arrow", "net.minecraft.world.entity.projectile.arrow.Arrow", "abstract_arrow"),
    # A trident: how hard it is drawn back to whoever threw it, and whether it shines.
    ("thrown_trident", "net.minecraft.world.entity.projectile.arrow.ThrownTrident", "abstract_arrow"),
    # (AbstractHurtingProjectile, between Projectile and it, defines nothing.)
    ("fireball", "net.minecraft.world.entity.projectile.hurtingprojectile.Fireball", "entity"),
    # A wither's skull: whether it is a blue one, which is slower and breaks what resists.
    ("wither_skull", "net.minecraft.world.entity.projectile.hurtingprojectile.WitherSkull", "entity"),
    # A fishing hook: whom it is in, and whether something bites.
    ("fishing_hook", "net.minecraft.world.entity.projectile.FishingHook", "entity"),
    # A crystal of the end: where its beam goes, and whether it stands on its slab.
    ("end_crystal", "net.minecraft.world.entity.boss.enderdragon.EndCrystal", "entity"),
    # A cloud of an effect: how wide it is, whether it waits, the particle it is made of.
    ("area_effect_cloud", "net.minecraft.world.entity.AreaEffectCloud", "entity"),
    # What hangs over a player before an ominous trial spawner: the stack it will let fall.
    ("ominous_item_spawner", "net.minecraft.world.entity.OminousItemSpawner", "entity"),
    # A creaking: whether it may move, whether it is after somebody, whether it falls to pieces, and where its heart is.
    ("creaking", "net.minecraft.world.entity.monster.creaking.Creaking", "mob"),
    # Who goes into a bucket (Bucketable: server/items/mob_buckets.cpp), for what it looks like and that it was in one. (WaterAnimal,
    # between Mob and a fish, and AbstractSchoolingFish define nothing: ENTITY_DATA_NONE.)
    ("abstract_fish", "net.minecraft.world.entity.animal.fish.AbstractFish", "mob"),
    ("pufferfish", "net.minecraft.world.entity.animal.fish.Pufferfish", "abstract_fish"),
    ("salmon", "net.minecraft.world.entity.animal.fish.Salmon", "abstract_fish"),
    ("tropical_fish", "net.minecraft.world.entity.animal.fish.TropicalFish", "abstract_fish"),
    ("tadpole", "net.minecraft.world.entity.animal.frog.Tadpole", "abstract_fish"),
    ("axolotl", "net.minecraft.world.entity.animal.axolotl.Axolotl", "ageable_mob"),
    ("abstract_cube_mob", "net.minecraft.world.entity.monster.cubemob.AbstractCubeMob", "ageable_mob"),
    ("sulfur_cube", "net.minecraft.world.entity.monster.cubemob.SulfurCube", "abstract_cube_mob"),
    # What hangs on a wall: the way it faces, what a frame holds and how that is turned, which picture a painting is. (A cushion
    # lies: its colour. BlockAttachedEntity, between Entity and them, defines nothing: ENTITY_DATA_NONE.)
    ("hanging_entity", "net.minecraft.world.entity.decoration.HangingEntity", "entity"),
    ("item_frame", "net.minecraft.world.entity.decoration.ItemFrame", "hanging_entity"),
    ("painting", "net.minecraft.world.entity.decoration.painting.Painting", "hanging_entity"),
    ("cushion", "net.minecraft.world.entity.decoration.Cushion", "entity"),
    # The rest of the mobs: what each shows of itself is kept and told the one way (gen::shown, entity::Store::set_shown).
    ("raider", "net.minecraft.world.entity.raid.Raider", "mob"),
    ("spellcaster_illager", "net.minecraft.world.entity.monster.illager.SpellcasterIllager", "raider"),
    ("pillager", "net.minecraft.world.entity.monster.illager.Pillager", "raider"),
    ("witch", "net.minecraft.world.entity.monster.Witch", "raider"),
    ("vex", "net.minecraft.world.entity.monster.Vex", "mob"),
    ("guardian", "net.minecraft.world.entity.monster.Guardian", "mob"),
    ("ghast", "net.minecraft.world.entity.monster.Ghast", "mob"),
    ("phantom", "net.minecraft.world.entity.monster.Phantom", "mob"),
    ("abstract_piglin", "net.minecraft.world.entity.monster.piglin.AbstractPiglin", "mob"),
    ("piglin", "net.minecraft.world.entity.monster.piglin.Piglin", "abstract_piglin"),
    ("warden", "net.minecraft.world.entity.monster.warden.Warden", "mob"),
    ("wither_boss", "net.minecraft.world.entity.boss.wither.WitherBoss", "mob"),
    ("allay", "net.minecraft.world.entity.animal.allay.Allay", "mob"),
    ("bat", "net.minecraft.world.entity.ambient.Bat", "mob"),
    ("copper_golem", "net.minecraft.world.entity.animal.golem.CopperGolem", "mob"),
    ("bee", "net.minecraft.world.entity.animal.bee.Bee", "ageable_mob"),
    ("fox", "net.minecraft.world.entity.animal.fox.Fox", "ageable_mob"),
    ("happy_ghast", "net.minecraft.world.entity.animal.happyghast.HappyGhast", "ageable_mob"),
    ("ocelot", "net.minecraft.world.entity.animal.feline.Ocelot", "ageable_mob"),
    ("panda", "net.minecraft.world.entity.animal.panda.Panda", "ageable_mob"),
    ("rabbit", "net.minecraft.world.entity.animal.rabbit.Rabbit", "ageable_mob"),
    ("turtle", "net.minecraft.world.entity.animal.turtle.Turtle", "ageable_mob"),
    ("dolphin", "net.minecraft.world.entity.animal.dolphin.Dolphin", "ageable_mob"),
    ("glow_squid", "net.minecraft.world.entity.animal.squid.GlowSquid", "ageable_mob"),
    ("parrot", "net.minecraft.world.entity.animal.parrot.Parrot", "tamable_animal"),
    ("wolf", "net.minecraft.world.entity.animal.wolf.Wolf", "tamable_animal"),
]
# Of the classes below Mob: whose values the tracker writes by a field of their own (entity/tracker.cpp) - all of a class's, or
# those named. Every other value is one of gen::shown: kept by its number, and told as its serializer has it.
SHOWN_BY_HAND = {
    **dict.fromkeys(["chicken", "cow", "mushroom_cow", "pig", "sheep", "polar_bear", "creeper", "spider", "skeleton", "bogged", "enderman", "shulker",
                     "blaze", "snow_golem", "iron_golem", "armadillo", "zoglin", "abstract_horse", "camel", "hoglin", "sniffer", "goat", "ender_dragon",
                     "frog", "tamable_animal", "zombie_nautilus", "horse", "abstract_chested_horse", "llama", "strider", "creaking", "abstract_fish", "pufferfish",
                     "salmon", "tropical_fish", "tadpole"], "all"),
    "zombie": ["kBaby", "kDrownedConversion"], "zombie_villager": ["kVillagerData"], "villager": ["kVillagerData"],
    "cat": ["kVariant", "kSoundVariant"], "wolf": ["kVariant", "kSoundVariant"], "axolotl": ["kVariant", "kFromBucket"], "sulfur_cube": ["kFromBucket"],
}
# How a serializer's value is written, of those a mob has; and what a default is that is no number in the text of defineSynchedData.
SHOWN_AS = {"BYTE": "kByte", "BOOLEAN": "kBool", "INT": "kVarint", "LONG": "kLong", "OPTIONAL_LIVING_ENTITY_REFERENCE": "kUuid",
            "COPPER_GOLEM_STATE": "kVarint", "WEATHERING_COPPER_STATE": "kVarint"}
SHOWN_DEFAULT = {
    # (constants of the enums, by id) Wolf's collar: DyeColor.RED; Cat's too
    "Integer.valueOf(DEFAULT_COLLAR_COLOR.getId())": 14,
    "Integer.valueOf(Fox$Variant.DEFAULT.getId())": 0, "Integer.valueOf(Parrot$Variant.DEFAULT.id)": 0, "Integer.valueOf(Rabbit$Variant.DEFAULT.id)": 0,
    "WeatheringCopper$WeatherState.UNAFFECTED": 0, "CopperGolemState.IDLE": 0, "Optional.empty()": 0,
}
ENTITY_DATA_NONE = ["net.minecraft.world.entity.animal.parrot.ShoulderRidingEntity", "net.minecraft.world.entity.animal.AgeableWaterCreature",
                    "net.minecraft.world.entity.animal.squid.Squid", "net.minecraft.world.entity.monster.PatrollingMonster",
                    "net.minecraft.world.entity.monster.illager.AbstractIllager", "net.minecraft.world.entity.ambient.AmbientCreature",
                    "net.minecraft.world.entity.animal.fish.WaterAnimal", "net.minecraft.world.entity.animal.fish.AbstractSchoolingFish",
                    "net.minecraft.world.entity.projectile.Projectile", "net.minecraft.world.entity.projectile.ThrowableProjectile",
                    "net.minecraft.world.entity.PathfinderMob", "net.minecraft.world.entity.animal.Animal",
                    "net.minecraft.world.entity.animal.cow.AbstractCow", "net.minecraft.world.entity.monster.Monster",
                    "net.minecraft.world.entity.monster.skeleton.AbstractSkeleton",
                    "net.minecraft.world.entity.projectile.hurtingprojectile.AbstractHurtingProjectile",
                    "net.minecraft.world.entity.animal.golem.AbstractGolem",
                    "net.minecraft.world.entity.decoration.BlockAttachedEntity"]
# Entity.isPickable - what a look, and what flies, can hit (Entity.canBeHitByProjectile): the classes that say,
# as of the version the port was written against, and what each says. A class that appears here or goes stops
# the generator: read it. (An armor stand that is a marker and a player that is a spectator are not: the game
# asks. What flies is where its type is in #redirectable_projectile - a fireball, a charge of wind.)
PICKABLE = {"Entity": False, "Interaction": True, "LivingEntity": True, "EndCrystal": True, "EnderDragon": False,
            "EnderDragonPart": True, "ArmorStand": True, "BlockAttachedEntity": True, "FallingBlockEntity": True,
            "PrimedTnt": True, "Player": True, "ShulkerBullet": True, "AbstractBoat": True, "AbstractMinecart": True,
            "Projectile": "#redirectable_projectile", "AbstractArrow": "#redirectable_projectile"}
# Entity.canBeCollidedWith - who is a wall to whatever else moves (EntityGetter.getEntityCollisions) -, likewise. (A shulker is
# one while it lives: the game asks. A happy ghast is one while it keeps still for somebody who stands on it, and to another
# one while it is ridden: Game::be_wall, which its class calls as that begins and ends - no type's.)
SOLID = {"Entity": False, "Shulker": True, "AbstractBoat": True, "HappyGhast": False}
# Entity.blocksBuilding - whom no block is placed into (EntityGetter.isUnobstructed) - is a field: the classes that name it, and
# whether each sets it for every one that is made. (A FallingBlockEntity's is set by the constructor of one that fell of itself
# alone: the game keeps it. An ArmorStand takes it off one that is a marker, which has no box to be in the way with.)
BLOCKS_BUILDING = {"Entity": False, "LivingEntity": True, "EndCrystal": True, "PrimedTnt": True, "AbstractBoat": True,
                   "AbstractMinecart": True, "Strider": True, "ArmorStand": True, "FallingBlockEntity": False}
# Entity.getDimensionChangingDelay - how long the portals let whoever has come through one be (Entity.setPortalCooldown):
# the classes that say, and what each says. (Entity's own is its first passenger's, where that is a player.) And the
# classes whose tick is their own from end to end: it never comes to Entity.handlePortal, which counts that down and
# has a portal take what is in it. Held to the jar as PICKABLE is.
PORTAL_DELAY = {"Entity": 300, "Player": 10, "Projectile": 2, "VehicleEntity": 10}
NO_PORTAL = {"Marker", "Interaction", "Display", "BlockAttachedEntity"}
# Entity.canUsePortal, which a portal asks of whoever is in it before anything else: the classes that say. LivingEntity's asks
# whether it sleeps besides, a ThrowableProjectile's nothing at all: Game::can_use_portal, which is all that anything here needs.
# An EnderDragon no portal ever takes ("return false"), nor a WitherBoss, nor a FishingHook. A Creaking's: "!isHeartBound() &&
# super.canUsePortal(ignorePassenger)" - can_use_portal asks for its heart.
CAN_USE_PORTAL = {"Entity", "LivingEntity", "ThrowableProjectile", "EnderDragon", "WitherBoss", "FishingHook", "Creaking"}
LIVING = "net.minecraft.world.entity.LivingEntity"


def portal_delays(version: str, naming: list[str], classes: list[str]) -> None:
    """Holds what PORTAL_DELAY and NO_PORTAL say to the bytecode. `naming`: the classes that name getDimensionChangingDelay;
    `classes`: every class an entity type has, and those above them."""
    text = pseudo_of(version, naming, r"getDimensionChangingDelay\(")
    says = {cls: int(n) for cls, n in re.findall(
        r"^(?:public |abstract )*class (\w+).*\n  public int getDimensionChangingDelay\(\) \{\n(?:    .*\n|  L\d+:\n)*?"
        r"    return (?:\{firstPassenger\.getDimensionChangingDelay\(\) \| )?(\d+)\}?;$", text, re.M)}
    if says != PORTAL_DELAY:
        die(f"Entity.getDimensionChangingDelay: {says}, and gen.PORTAL_DELAY says {PORTAL_DELAY} - read them")
    # A tick that calls none of the three, and Entity.baseTick is where the last of them is called.
    own = set()
    for part in re.split(r"^(?=(?:public |abstract |final )*class )", pseudo_of(version, classes, r"\b(?:tick|baseTick)\(\)"), flags=re.M):
        if re.search(r"^  .*\bvoid (?:tick|baseTick)\(\)", part, re.M) and not re.search(
                r"\bsuper\.tick\(\)|\b(?:super|this)\.baseTick\(\)|\bthis\.handlePortal\(\)", part):
            own.add(re.match(r"(?:public |abstract |final )*class (\w+)", part).group(1))
    if own != NO_PORTAL:
        die(f"other entity classes have a tick that comes to no Entity.handlePortal than gen.NO_PORTAL says: "
            f"{sorted(own ^ NO_PORTAL)} - read them")


def emit_entities(v: dict, version: str, static_regs: dict, d: Path) -> tuple[str, int]:
    ids = {n.split(":", 1)[1]: e["protocol_id"] for n, e in static_regs["minecraft:entity_type"]["entries"].items()}
    if sorted(ids.values()) != list(range(len(ids))):
        die("entity_type ids are not dense")

    # EntityTypeIds: FIELD = create("name")
    keys = dict(re.findall(r"^\s+(\w+) = create\(\"([^\"]+)\"\);$",
                           pseudo_of(version, ["net.minecraft.world.entity.EntityTypeIds"], r"static \{\}"), re.M))
    # EntityTypes: the entity class of each field (for "is it a LivingEntity"), then its builder chain.
    decl = dict((f, c) for c, f in re.findall(
        r"^\s+public static final net\.minecraft\.world\.entity\.EntityType<([\w.$]+)(?:<.*?>)?> (\w+);$",
        javap(version, ["net.minecraft.world.entity.EntityTypes"]), re.M))
    parents = class_parents(version, set(decl.values()))

    def is_living(cls: str) -> bool:
        while cls in parents:
            if cls == LIVING:
                return True
            cls = parents[cls]
        return cls == LIVING

    def num(s: str) -> float:
        return float(s.rstrip("fd"))

    rows: dict[int, tuple] = {}
    text = pseudo_of(version, ["net.minecraft.world.entity.EntityTypes"], r"static \{\}")
    for field, chain in re.findall(r"^\s+(\w+) = register\(EntityTypeIds\.\w+, EntityType\$Builder\.(.*)\);$", text, re.M):
        name = keys.get(field)
        if name not in ids or field not in decl:
            die(f"EntityTypes.{field}: no registry id / declaration")
        m = re.search(r"\.sized\(([-\d.e]+f?), ([-\d.e]+f?)\)", chain)
        if not m:
            die(f"EntityTypes.{field}: no sized()")
        width, height = f32(num(m.group(1))), f32(num(m.group(2)))
        m = re.search(r"\.eyeHeight\(([-\d.e]+f?)\)", chain)
        eye = f32(num(m.group(1))) if m else f32(height * f32(0.85))  # EntityDimensions.defaultEyeHeight
        m = re.search(r"\.clientTrackingRange\((\d+)\)", chain)
        tracking = int(m.group(1)) if m else 5                         # EntityType.Builder defaults
        m = re.search(r"\.updateInterval\((\d+)\)", chain)
        interval = 0 if ".noUpdateInterval()" in chain else int(m.group(1)) if m else 3
        if interval == 2147483647:  # EntityType.hasUpdateInterval(): Integer.MAX_VALUE means never
            interval = 0
        if not (0 <= tracking <= 255 and 0 <= interval <= 255):
            die(f"EntityTypes.{field}: tracking range / update interval out of range")
        rows[ids[name]] = (name, width, height, eye, tracking, interval, ".dontTrackDeltas()" not in chain, is_living(decl[field]),
                           decl[field])
    if sorted(rows) != list(range(len(ids))):
        die(f"EntityTypes: parsed {len(rows)} of {len(ids)} entity types - the static initializer changed shape")
    # EntityType.onlyOpCanSetNbt: the types whose tag only an operator's spawn egg puts on them.
    m = re.search(r"^\s+OP_ONLY_CUSTOM_DATA = Set\.of\(([\w, ]+)\);$", text, re.M)
    if not m:
        die("EntityTypes.OP_ONLY_CUSTOM_DATA: not a Set.of(...) of fields - read it again")
    op_only = {ids[keys[f.strip()]] for f in m.group(1).split(",") if keys.get(f.strip()) in ids}
    if len(op_only) != len(m.group(1).split(",")):
        die(f"EntityTypes.OP_ONLY_CUSTOM_DATA: {m.group(1)} - not every one is an entity type")

    # What a living entity saves beyond its own state (Entity.saveWithoutId and below): which of
    # Mob's and AgeableMob's entries it has, and the attributes a fresh one has touched.
    path = d / "gamedata" / "entities.json"
    if not path.exists():
        die("gamedata/entities.json is missing - run: mcgen.py gamedata")
    game = {e["name"]: e for e in json.loads(path.read_text())["types"]}
    MOB, AGEABLE = "net.minecraft.world.entity.Mob", "net.minecraft.world.entity.AgeableMob"

    def chain(cls: str) -> list[str]:
        up = [cls]
        while up[-1] in parents:
            up.append(parents[up[-1]])
        return up

    # AgeableMob.canBeABaby: true, but for the classes that say otherwise - they save no age.
    below_ageable = sorted({c for r in rows.values() if AGEABLE in chain(r[8]) for c in chain(r[8])[:chain(r[8]).index(AGEABLE)]})
    no_baby = set()
    for cls in below_ageable:
        body = pseudo_of(version, [cls], r"canBeABaby\(")
        if "canBeABaby" not in body:
            continue
        if not re.search(r"canBeABaby\(\) \{\s+return 0;\s+\}", body):
            die(f"{cls}.canBeABaby: not `return false` - read it, and teach emit_entities what it means")
        no_baby.add(cls)
    # Monster.isPreventingPlayerRest: true - nobody sleeps with one near (ServerPlayer.startSleepInBed) - but
    # for the classes that say otherwise: a zombified piglin only while it is angry at the player - which is
    # asked of its mind (beds.cpp: Game::angry_at), not of this table.
    MONSTER = "net.minecraft.world.entity.monster.Monster"
    below_monster = sorted({c for r in rows.values() if MONSTER in chain(r[8]) for c in chain(r[8])[:chain(r[8]).index(MONSTER)]})
    restful = set()
    for cls in below_monster:
        if "isPreventingPlayerRest" not in pseudo_of(version, [cls], r"isPreventingPlayerRest\("):
            continue
        if not cls.endswith(".ZombifiedPiglin"):
            die(f"{cls}.isPreventingPlayerRest: read it, and teach emit_entities what it means")
        restful.add(cls)
    # Entity.isPickable, canBeCollidedWith, blocksBuilding: of each type, what the first class up its chain that says
    # anything says.
    with zipfile.ZipFile(jar_for(version, client=False)) as z:
        naming: dict[str, list[str]] = {"isPickable": [], "canBeCollidedWith": [], "blocksBuilding": [], "getDimensionChangingDelay": [],
                                        "canUsePortal": []}
        for n in z.namelist():
            if n.startswith("net/minecraft/world/entity/") and n.endswith(".class"):
                code = z.read(n)
                for word, classes in naming.items():
                    if word.encode() in code:
                        classes.append(n[:-6].replace("/", "."))
        redirectable = json.loads(z.read("data/minecraft/tags/entity_type/redirectable_projectile.json"))["values"]
        # PotentSulfurBlockEntity's launch: what a geyser does not throw up.
        unmoved = json.loads(z.read("data/minecraft/tags/entity_type/not_affected_by_geysers.json"))["values"]
    if any(not isinstance(e, str) or e.startswith("#") for e in redirectable):
        die(f"#redirectable_projectile is {redirectable}: a tag in it - teach emit_entities to follow it")
    if any(not isinstance(e, str) or e.startswith("#") for e in unmoved):
        die(f"#not_affected_by_geysers is {unmoved}: a tag in it - teach emit_entities to follow it")

    def declaring(method: str) -> set[str]:
        """The classes that declare the method, of those that name it."""
        declares, current = set(), None
        for line in mcgen.javap_text(version, ["-p"], sorted(naming[method])).splitlines():
            m = re.match(r"^(?:public |protected |private |abstract |final |static )*(?:class|interface|enum) ([\w.$]+)", line)
            if m:
                current = m.group(1).rsplit(".", 1)[1]
            elif current and re.search(rf"\b{method}\(", line):
                declares.add(current)
        return declares

    def said(table: dict, i: int):
        return next(table[c.rsplit(".", 1)[1]] for c in chain(rows[i][8]) if c.rsplit(".", 1)[1] in table)

    for what, table, name, classes in (
            ("declare isPickable", PICKABLE, "PICKABLE", declaring("isPickable")),
            ("declare canBeCollidedWith", SOLID, "SOLID", declaring("canBeCollidedWith")),
            ("name blocksBuilding", BLOCKS_BUILDING, "BLOCKS_BUILDING", {c.rsplit(".", 1)[1] for c in naming["blocksBuilding"]}),
            ("declare getDimensionChangingDelay", PORTAL_DELAY, "PORTAL_DELAY", declaring("getDimensionChangingDelay")),
            ("declare canUsePortal", CAN_USE_PORTAL, "CAN_USE_PORTAL", declaring("canUsePortal"))):
        if classes != set(table):
            die(f"other entity classes {what} than gen.{name} says: {sorted(classes ^ set(table))} - read them")
    pickable = {}
    for i, r in rows.items():
        says = said(PICKABLE, i)
        pickable[i] = ("minecraft:" + r[0]) in redirectable if says == "#redirectable_projectile" else says
    portal_delays(version, sorted(naming["getDimensionChangingDelay"]), sorted(c for c in parents if c.startswith("net.minecraft.")))
    portals = {i: (said(PORTAL_DELAY, i), not NO_PORTAL & {c.rsplit(".", 1)[-1] for c in chain(r[8])}) for i, r in rows.items()}
    saved = {}
    for i, r in rows.items():
        up, attrs = chain(r[8]), game.get("minecraft:" + r[0], {}).get("attributes") or {}
        if r[7] and "minecraft:max_health" not in attrs:
            die(f"gamedata/entities.json: {r[0]} is a LivingEntity without attributes - run: mcgen.py gamedata")
        saved[i] = (MOB in up, AGEABLE in up and not (no_baby & set(up)), MONSTER in up and not (restful & set(up)))

    out = [HEADER.format(id=v["id"], proto=v["protocol_version"]), """
#include <string_view>

// Entity types: network ids (minecraft:entity_type, from Mojang's registries.json) and what the
// entity tracker needs to know about each, read from EntityTypes.<clinit> in the jar.
namespace proto::gen::entity_type {

"""]
    for i in range(len(rows)):
        out.append(f"inline constexpr unsigned {ident(rows[i][0])} = {i};\n")
    out.append(f"inline constexpr unsigned kCount = {len(rows)};\n")
    out.append("""
struct Info {
    float width, height, eye_height;  // EntityDimensions of the default pose
    unsigned char tracking_range;     // clientTrackingRange, in chunks
    unsigned char update_interval;    // ticks between movement updates; 0 = never (noUpdateInterval)
    bool track_deltas;                // velocity changes are sent with movement
    bool living;                      // extends LivingEntity: movement is sent as stepped paths
    bool mob;                         // extends Mob
    bool ageable;                     // extends AgeableMob and can be a baby (AgeableMob.canBeABaby): it saves an age
    bool op_only_data;                // EntityType.onlyOpCanSetNbt: a spawn egg's tag is put on it for an operator only
    bool prevents_rest;               // a Monster whose isPreventingPlayerRest is true: nobody sleeps with it near
    bool enemy;                       // implements Enemy: what a conduit hunts
    bool pickable;                    // Entity.isPickable: what flies can hit it (but a marker, a spectator: the game asks)
    bool geyser_immune;               // #not_affected_by_geysers: a geyser does not throw it up
    bool blocks_building;             // Entity.blocksBuilding, as each is made: no block is placed into it (but a block that fell: the game asks)
    bool solid;                       // Entity.canBeCollidedWith: nobody goes through it (a shulker while it lives: the game asks)
    unsigned short portal_delay;      // Entity.getDimensionChangingDelay: the ticks no portal takes it after one has
    bool handles_portal;              // its tick comes to Entity.handlePortal (a marker's, a display's, a picture's does not)
};

inline constexpr Info kInfo[kCount] = {
""")
    for i in range(len(rows)):
        name, width, height, eye, tracking, interval, deltas, living, _ = rows[i]
        mob, ageable, prevents_rest = saved[i]
        enemy = "Enemy" in game.get("minecraft:" + name, {}).get("interfaces", ())
        out.append(f"    {{{cfloat32(width)}, {cfloat32(height)}, {cfloat32(eye)}, {tracking}, {interval}, {str(deltas).lower()}, "
                   f"{str(living).lower()}, {str(mob).lower()}, {str(ageable).lower()}, {str(i in op_only).lower()}, "
                   f"{str(prevents_rest).lower()}, {str(enemy).lower()}, {str(pickable[i]).lower()}, "
                   f"{str(('minecraft:' + name) in unmoved).lower()}, {str(said(BLOCKS_BUILDING, i)).lower()}, "
                   f"{str(said(SOLID, i)).lower()}, {portals[i][0]}, {str(portals[i][1]).lower()}}},  // {name}\n")
    out.append("};\n\ninline constexpr std::string_view kNames[kCount] = {\n")
    out.extend(f'    "minecraft:{rows[i][0]}",\n' for i in range(len(rows)))
    out.append("};\n\n}  // namespace proto::gen::entity_type\n")

    # ---- synchronized entity data
    order = re.findall(r"^\s+registerSerializer\((\w+)\);$",
                       pseudo_of(version, ["net.minecraft.network.syncher.EntityDataSerializers"], r"static \{\}"), re.M)
    if len(order) < 20 or len(set(order)) != len(order):
        die("EntityDataSerializers: could not read the registration order")
    out.append("""
// SynchedEntityData as set_entity_data carries it: [u8 accessor id][VarInt serializer id][value]...
// then 0xFF. Serializer ids are the registration order in EntityDataSerializers.<clinit>; accessor
// ids are the order of SynchedEntityData.defineId calls, continuing down the class hierarchy.
namespace proto::gen::entity_data {

namespace serializer {
""")
    for i, name in enumerate(order):
        out.append(f"inline constexpr unsigned {ident(name.lower())} = {i};\n")
    out.append("}  // namespace serializer\n")
    counts: dict[str, int] = {}
    shown: dict[str, list[tuple]] = {}      # simple class name -> its values of gen::shown: (accessor, serializer, how, default, who)
    below_mob = {"mob"}
    for cls in ENTITY_DATA_NONE:
        if "SynchedEntityData.defineId" in pseudo_of(version, [cls], None):
            die(f"{cls} defines synchronized data now: enter it in ENTITY_DATA_CLASSES, above the classes below it")
    for ns, cls, parent in ENTITY_DATA_CLASSES:
        defs = re.findall(r"^\s+(\w+) = SynchedEntityData\.defineId\((\w+)\.class, EntityDataSerializers\.(\w+)\);$",
                          pseudo_of(version, [cls], r"static \{\}"), re.M)
        if not defs or any(owner != cls.rsplit(".", 1)[1] for _, owner, _ in defs):
            die(f"{cls}: could not read its SynchedEntityData.defineId calls")
        first = counts[parent] if parent else 0
        out.append(f"\nnamespace {ns} {{  // {cls.rsplit('.', 1)[1]}\n")
        for i, (field, _, ser) in enumerate(defs):
            short = re.sub(r"^DATA_|_ID$", "", field)
            out.append(f"inline constexpr unsigned {ident(short.lower())} = {first + i};  // {ser}\n")
        out.append(f"}}  // namespace {ns}\n")
        counts[ns] = first + len(defs)
        if parent not in below_mob:
            continue
        below_mob.add(ns)
        by_hand = SHOWN_BY_HAND.get(ns, [])
        named = {ident(re.sub(r"^DATA_|_ID$", "", field).lower()): (field, first + i, ser) for i, (field, _, ser) in enumerate(defs)}
        if by_hand != "all" and set(by_hand) - set(named):
            die(f"SHOWN_BY_HAND[{ns!r}]: {cls} defines no {sorted(set(by_hand) - set(named))}")
        text = pseudo_of(version, [cls], None)
        rest = []
        for const, (field, accessor, ser) in named.items():
            if ns == "ageable_mob" or by_hand == "all" or const in by_hand:
                continue
            said = re.search(rf"^\s+entityData\.define\({field}, (.+)\);$", text, re.M)
            if not said or ser not in SHOWN_AS:
                die(f"{cls}.{field}: a value of a serializer or a default nobody entered (SHOWN_AS): {ser}, {said and said.group(1)}")
            standard = re.fullmatch(r"(?:Boolean|Byte|Integer|Long)\.valueOf\((-?\d+)l?\)", said.group(1))
            if not standard and said.group(1) not in SHOWN_DEFAULT:
                die(f"{cls}.{field}: gen.SHOWN_DEFAULT has no {said.group(1)!r}")
            value = int(standard.group(1)) if standard else SHOWN_DEFAULT[said.group(1)]
            if isinstance(value, tuple):
                value = [n.split(":", 1)[-1] for n in VanillaData(version).entries(value[0])].index(value[1])
            rest.append((accessor, ident(ser.lower()), SHOWN_AS[ser], value, f"{ns}::{const}"))
        shown[cls.rsplit(".", 1)[1]] = rest
    out.append("\n}  // namespace proto::gen::entity_data\n")
    out.append("""
// What a mob's classes show of themselves and no field of entity::Cold is for: kept by number and told one way for all of
// them (entity::Store::shown, set_shown). By entity type: kValues[first .. first + count), a value's words from `at` on of the
// `words` it keeps (a UUID has three: whether there is one, and its halves).
namespace proto::gen::shown {
inline constexpr unsigned char kByte = 0, kBool = 1, kVarint = 2, kLong = 3, kUuid = 4;
struct Value {
    unsigned char accessor, serializer, how, at;
    long long standard;  // what it is made as: nobody is told
};
struct Of {
    unsigned short first;
    unsigned char count, words;
};
inline constexpr Value kValues[] = {
""")
    rows_of, at_row = [], 0
    for i in range(len(rows)):
        values = [v for cls in reversed(chain(rows[i][8])) for v in shown.get(cls.rsplit(".", 1)[-1], [])]
        word = 0
        for accessor, ser, how, standard, who in values:
            out.append(f"    {{{accessor}, entity_data::serializer::{ser}, {how}, {word}, {standard}}},  // {rows[i][0]}: {who}\n")
            word += 3 if how == "kUuid" else 1
        rows_of.append((at_row, len(values), word))
        at_row += len(values)
    out.append("};\ninline constexpr Of kOf[entity_type::kCount] = {\n" + "".join(
        "    " + " ".join(f"{{{a}, {b}, {c}}}," for a, b, c in rows_of[i:i + 12]) + "\n" for i in range(0, len(rows_of), 12)) + "};\n}  // namespace proto::gen::shown\n")

    # EquipmentSlot: NAME = new EquipmentSlot("NAME", ordinal, type, index, [count limit,] id, "name")
    slots = re.findall(r"^\s+\w+ = new EquipmentSlot\(\"\w+\", (\d+), EquipmentSlot\$Type\.(\w+), .*?(\d+), \"(\w+)\"\);$",
                       pseudo_of(version, ["net.minecraft.world.entity.EquipmentSlot"], r"static \{\}"), re.M)
    slot_ids = [int(i) for _, _, i, _ in slots]
    slots = [(o, kind, name) for o, kind, _, name in slots]
    if sorted(slot_ids) != list(range(len(slots))):
        die(f"the ids of EquipmentSlot are {slot_ids}: BY_ID is no table of them any more")
    if [name for _, _, name in slots] != EQUIPMENT_SLOTS or [int(o) for o, _, _ in slots] != list(range(len(slots))):
        die(f"EquipmentSlot changed: {slots} - update EQUIPMENT_SLOTS and everything that indexes by slot")
    out.append("\n// net.minecraft.world.entity.EquipmentSlot ordinals: the slot byte of set_equipment, and the\n"
               "// index of everything kept per equipment slot.\nnamespace proto::gen::equipment_slot {\n")
    for ordinal, kind, name in slots:
        out.append(f"inline constexpr unsigned {ident(name)} = {ordinal};  // {kind}\n")
    out.append(f"inline constexpr unsigned kCount = {len(slots)};\n"
               "// EquipmentSlot.getId(), by its ordinal, and BY_ID the other way: what a component names a slot by. And its name in a tag.\n"
               f"inline constexpr unsigned char kIds[kCount] = {{{', '.join(map(str, slot_ids))}}};\n"
               f"inline constexpr unsigned char kById[kCount] = {{{', '.join(str(slot_ids.index(i)) for i in range(len(slots)))}}};\n"
               f"inline constexpr std::string_view kNames[kCount] = {{{', '.join(f'{chr(34)}{name}{chr(34)}' for _, _, name in slots)}}};\n"
               "}  // namespace proto::gen::equipment_slot\n")

    swing_types, swing_default_type, swing_default_ticks = swing_animations(version)
    out.append("\n// How an arm swing is described (swing_animation, an item's attack_animation component):\n"
               "// net.minecraft.world.item.SwingAnimationType network ids, and SwingAnimation.DEFAULT.\n"
               "namespace proto::gen::swing_animation {\n")
    for name, sid in sorted(swing_types.items(), key=lambda kv: kv[1]):
        out.append(f"inline constexpr unsigned {ident(name)} = {sid};\n")
    out.append(f"inline constexpr unsigned kDefaultType = {ident(swing_default_type)};\n"
               f"inline constexpr unsigned kDefaultTicks = {swing_default_ticks};\n"
               "}  // namespace proto::gen::swing_animation\n")

    poses = re.findall(r"^\s+(\w+) = new Pose\(\"\w+\", \d+, (\d+), \"\w+\"\);$",
                       pseudo_of(version, ["net.minecraft.world.entity.Pose"], r"static \{\}"), re.M)
    if len(poses) < 8:
        die("Pose: could not read the enum")
    out.append("\n// net.minecraft.world.entity.Pose network ids (Pose.STREAM_CODEC).\nnamespace proto::gen::pose {\n")
    for name, pid in poses:
        out.append(f"inline constexpr unsigned {ident(name.lower())} = {pid};\n")
    out.append("}  // namespace proto::gen::pose\n")
    return "".join(out), len(rows)


# ----------------------------------------------------------------------------- driver

# The byte order marks Clang knows and has no decoder for (its SourceManager.cpp, "InvalidBOM").
CLANG_REFUSES = (b"\x00\x00\xfe\xff", b"\xff\xfe\x00\x00", b"\xfe\xff", b"\xff\xfe", b"\x2b\x2f\x76", b"\xf7\x64\x4c",
                 b"\xdd\x73\x66\x73", b"\x0e\xfe\xff", b"\xfb\xee\x28", b"\x84\x31\x95\x33")


def put(path: Path, content: str | bytes) -> bool:
    """Write a generated file unless it already holds exactly this; tells whether it wrote.

    A build goes by modification times, and what current.hpp includes reaches three objects in four: a file
    rewritten with what it already had recompiles nearly everything, once per preset.
    """
    data = content.encode("utf-8") if isinstance(content, str) else content
    # A table that is embedded (#embed) is read by Clang as a source file is: one that begins with the byte order
    # mark of an encoding other than UTF-8 stops the build there ("UTF-16 (BE) byte order mark detected").
    if isinstance(content, bytes) and data.startswith(CLANG_REFUSES):
        die(f"mcgen: {path.name} begins with {data[:4].hex()}, which Clang takes for a byte order mark and will not "
            f"embed: begin the table with a byte of nothing (worldgen_state_sets.bin does)")
    if path.is_file() and path.read_bytes() == data:
        return False
    path.write_bytes(data)
    return True


def generate_into(version: str, out: Path, reports: Path | None = None) -> dict:
    """`reports` overrides where registries.json / blocks.json are read from (tests only)."""
    v = version_info(version)
    d = vdir(version)
    packets, packets_src = load_packets(version)
    reports = reports or d / "reports"
    reg_report = reports / "registries.json"
    blk_report = reports / "blocks.json"
    comp_dir = reports / "item_components"
    ext_report = d / "extract" / "blockdata.json"
    if not (reg_report.exists() and blk_report.exists() and comp_dir.is_dir()):
        die("Mojang's reports are missing (registries.json, blocks.json, item_components/).\\n"
            "       They give the static registry ids: without them there are no tags and no blocks.\\n"
            "       Run `mcgen.py reports` - it executes Mojang's data generator, ask the user first.")
    if not ext_report.exists():
        die("extract/blockdata.json is missing (per-state light, fluid and shape properties).\\n"
            "       Run `mcgen.py blockdata` - it executes the jar like `reports` does, ask the user first.")

    data = VanillaData(version)
    lists = registry_lists(version)
    added_to = {p: len(data.entries(p)) for p in lists["WORLD_REGISTRIES"] + lists["DIMENSION_REGISTRIES"]}
    regs = [(p, data.entries(p)) for p in lists["SYNCHRONIZED_REGISTRIES"]]
    empty = [p for p, entries in regs if not entries]
    if empty:  # legal, but far more often a data directory that is not named after its registry key
        print(f"mcgen: WARNING: synchronized registries with no vanilla entries: {', '.join(empty)}", file=sys.stderr)

    out.mkdir(parents=True, exist_ok=True)
    saved: dict[str, bool] = {}  # file name -> did its content change
    tables: dict[str, str | bytes] = {}
    live = gen_live.Live(lambda name: len(tables[name]))  # (what a data pack may change of a header's tables is no constant)

    def save(name: str, content: str | bytes) -> None:
        saved[name] = put(out / name, live.header(name, content) if name.endswith(".hpp") else content)

    save("meta.hpp", emit_meta(v))
    save("packet_ids.hpp", emit_packet_ids(v, packets))
    for name, text in emit_registries(v, regs, list(added_to.items())).items():
        save(name, text)
    save("registry_data.bin", registry_data_blob(packets, regs))
    save("blobs.hpp", emit_blobs(v))
    save("dimension_types.hpp", emit_dimension_types(v, regs, data))
    save("chat_types.hpp", emit_chat_types(v, regs, data))
    save("timelines.hpp", emit_timelines(v, regs, data))

    tag_tables: list[tuple[str, dict[str, list[int]]]] = []
    not_told: list[tuple[str, dict[str, list[int]]]] = []
    stats = {"registries": len(regs), "entries": sum(len(e) for _, e in regs), "tags": 0, "packets": packets_src}
    static_regs = json.loads(reg_report.read_text())
    entities, stats["entity_types"] = emit_entities(v, version, static_regs, d)
    save("entities.hpp", entities + emit_paintings(regs, data))
    synced = {p: {e: i for i, e in enumerate(entries)} for p, entries in regs}
    # The registries that have tags. A tag may lie deeper than its registry's folder - minecraft:farmer/level_1 of villager_trade -, and of some registries
    # all of them do.
    tagged_registries: list[str] = []
    for path in data.tag_dirs():
        while path and f"minecraft:{path}" not in static_regs and path not in synced and path not in added_to:
            path = path.rpartition("/")[0]
        if path and path not in tagged_registries:
            tagged_registries.append(path)
    for path in tagged_registries:
        key = f"minecraft:{path}"
        if key in static_regs:
            ids = {n: e["protocol_id"] for n, e in static_regs[key]["entries"].items()}
        elif path in synced:
            ids = synced[path]
        else:  # not a network-visible registry (worldgen/structure, villager_trade, ...)
            not_told.append((key, flatten_tags(data.tags(path), {n: i for i, n in enumerate(data.entries(path))}, key)))
            continue
        flat = flatten_tags(data.tags(path), ids, key)
        if flat:
            tag_tables.append((key, flat))
            stats["tags"] += len(flat)
    tag_tables.sort()
    save("tags.bin", tags_blob(packets, tag_tables))
    save("tags_not_told.bin", tag_table(sorted(not_told)))

    blocks = json.loads(blk_report.read_text())
    save("blocks.hpp", emit_blocks(v, blocks))
    game = gen_game.load_gamedata(d)
    tables |= build_block_tables(v, blocks, json.loads(ext_report.read_text()), static_regs, data, comp_dir, game)
    stats.update(tables.pop("_stats"))
    placeable = tables.pop("_placeable")
    hdr = HEADER.format(id=v["id"], proto=v["protocol_version"])
    item_ids = {n: e["protocol_id"] for n, e in static_regs["minecraft:item"]["entries"].items()}
    comp_ids = {n: e["protocol_id"] for n, e in static_regs["minecraft:data_component_type"]["entries"].items()}
    recipes = gen_game.Recipes(v, data, static_regs, flatten_tags(data.tags("item"), item_ids, "minecraft:item"), comp_ids,
                              synced, flatten_tags, game)
    tables.update(recipes.emit(hdr, packets))
    stats.update(tables.pop("_stats"))
    tables.update(gen_recipe_book.emit(hdr, version, recipes, static_regs))
    tables["static_ids.hpp"] = gen_game.emit_static_ids(hdr, static_regs)
    tables["command_data.hpp"] = gen_commands.emit_command_data(hdr, d, static_regs, blocks)
    tables["lang.hpp"] = gen_commands.emit_lang(hdr, version)
    tables["attributes.hpp"] = gen_attributes.emit(hdr, version, d, static_regs, game)
    tables["damage.hpp"] = gen_damage.emit(hdr, version, data, static_regs, game, flatten_tags)
    tables["effects.hpp"] = gen_effects.emit(hdr, version, d, data, static_regs, game, flatten_tags)
    tables["experience.hpp"] = gen_experience.emit(hdr, version, static_regs, game)
    tables["trials.hpp"] = gen_trials.emit(hdr, version, data, static_regs)
    tables["raids.hpp"] = gen_raids.emit(hdr, version, game, data, static_regs)
    tables["upgrade.hpp"] = gen_upgrade.emit(hdr, version)
    fluid_ids = {n: e["protocol_id"] for n, e in static_regs["minecraft:fluid"]["entries"].items()}
    block_ids = {n: e["protocol_id"] for n, e in static_regs["minecraft:block"]["entries"].items()}
    tables.update(gen_mobs.emit(hdr, version, game, static_regs, flatten_tags(data.tags("fluid"), fluid_ids, "minecraft:fluid"),
                                flatten_tags(data.tags("block"), block_ids, "minecraft:block"),
                                flatten_tags(data.tags("item"), item_ids, "minecraft:item"), cfloat32, data,
                                flatten_tags(data.tags("worldgen/biome"), {n: i for i, n in enumerate(data.entries("worldgen/biome"))},
                                             "minecraft:worldgen/biome"),
                                lambda name: json.loads((comp_dir / (name.split(":", 1)[1] + ".json")).read_text())["components"]))
    tables.update(gen_spawning.emit(hdr, version, game, static_regs, flatten_tags(data.tags("block"), block_ids, "minecraft:block"),
                                    flatten_tags(data.tags("worldgen/biome"),
                                                 {n: i for i, n in enumerate(data.entries("worldgen/biome"))}, "minecraft:worldgen/biome"),
                                    cfloat32, data))
    stats.update(tables.pop("_stats"))
    tables["steps.hpp"] = gen_steps.emit(hdr, version, game, {n: e["protocol_id"] for n, e in static_regs["minecraft:sound_event"]["entries"].items()},
                                         flatten_tags(data.tags("block"), block_ids, "minecraft:block"), cfloat32, data)
    tables.update(gen_stats.emit(hdr, static_regs))
    tables.update(gen_advancements.emit(hdr, version, static_regs, item_ids, comp_ids, synced["banner_pattern"], varint, mc_str, nbt_of_json))
    damage_ids = {n: i for i, n in enumerate(data.entries("damage_type"))}
    tables["criteria.hpp"] = gen_criteria.emit(hdr, version, data, static_regs, synced, blocks,
                                               sorted(flatten_tags(data.tags("damage_type"), damage_ids, "minecraft:damage_type")),
                                               flatten_tags, nbt_of_json, gen_physics.cdouble)     # (the bits: gen_damage's kTag*)
    check_criteria.check(version, tables["criteria.hpp"], tables["damage.hpp"])
    tables["leashes.hpp"] = gen_leashes.emit(hdr, version, game, {n.split(":", 1)[1]: e["protocol_id"] for n, e in
                                                                  static_regs["minecraft:entity_type"]["entries"].items()},
                                             block_ids, flatten_tags(data.tags("block"), block_ids, "minecraft:block")["minecraft:fences"],
                                             gen_physics.cdouble)
    poi_ids = {n: e["protocol_id"] for n, e in static_regs["minecraft:point_of_interest_type"]["entries"].items()}
    tables.update(gen_poi.emit(hdr, version, d, game, static_regs,
                               flatten_tags(data.tags("point_of_interest_type"), poi_ids, "minecraft:point_of_interest_type")))
    event_ids = {n: e["protocol_id"] for n, e in static_regs["minecraft:game_event"]["entries"].items()}
    tables["game_events.hpp"] = gen_events.emit(hdr, version, static_regs,
                                                flatten_tags(data.tags("game_event"), event_ids, "minecraft:game_event"),
                                                flatten_tags(data.tags("block"), block_ids, "minecraft:block"),
                                                flatten_tags(data.tags("item"), item_ids, "minecraft:item"),
                                                lambda name: json.loads((comp_dir / (name.split(":", 1)[1] + ".json")).read_text())["components"])
    entity_ids = {n.split(":", 1)[1]: e["protocol_id"] for n, e in static_regs["minecraft:entity_type"]["entries"].items()}
    tables["riding.hpp"] = gen_riding.emit(hdr, version, game, entity_ids,
                                           flatten_tags(data.tags("entity_type"), {f"minecraft:{n}": i for n, i in entity_ids.items()},
                                                        "minecraft:entity_type"), gen_physics.cdouble)
    tables.update(gen_mining.emit(hdr, data, game, static_regs,
                                  lambda name: json.loads((comp_dir / (name.split(":", 1)[1] + ".json")).read_text())["components"],
                                  placeable, flatten_tags, cfloat32, dict(regs)["enchantment"], version))
    tables.update(gen_loot_data.emit(hdr, data, game, static_regs))
    tables["food.hpp"] = gen_food.emit(hdr, data, game, static_regs,
                                       lambda name: json.loads((comp_dir / (name.split(":", 1)[1] + ".json")).read_text())["components"],
                                       flatten_tags, cfloat32)
    tables["combat.hpp"] = gen_combat.emit(hdr, data, game, static_regs,
                                           lambda name: json.loads((comp_dir / (name.split(":", 1)[1] + ".json")).read_text())["components"],
                                           flatten_tags, cfloat32, dict(regs)["enchantment"])
    tables.update(gen_worldgen.emit(hdr, version, data))
    stats.update(tables.pop("_stats"))
    tables.update(gen_vanilla_pack.emit(hdr, data, varint, mc_str))
    for name, content in tables.items():
        save(name, content)
    for name, content in live.definitions(hdr, ns_ident).items():
        save(name, content)
    stats["files"] = len(saved)
    stats["names"] = sorted(saved)
    stats["changed"] = sorted(name for name, changed in saved.items() if changed)
    return stats


GEN_ROOT = ROOT / "src" / "proto" / "gen"


def out_dir(version: str) -> Path:
    return GEN_ROOT / f"v{version_info(version)['protocol_version']}"


def current_dir() -> Path:
    """The directory current.hpp names: what the build includes, known without the cache."""
    m = re.search(r'#define PROTO_GEN_DIR "proto/gen/([^"/]+)"', (GEN_ROOT / "current.hpp").read_text())
    if not m:
        die("src/proto/gen/current.hpp does not define PROTO_GEN_DIR")
    return GEN_ROOT / m.group(1)


# ----------------------------------------------------------------------------- the lock
#
# The generated directory is not in git: it is Mojang's data, and everybody makes it from the jar.
# What is in git is its lock - src/proto/gen/v<protocol>.sha256, in sha256sum's format - which
# says what the sources were written against. `generate` writes it, so a change of the generator
# shows as a diff; `setup` and the build compare with it, so nobody compiles against other tables.

def lock_path(out: Path) -> Path:
    return out.with_name(out.name + ".sha256")


def said(path: Path) -> bytes:
    """What the lock's hash of a file is made of: its bytes - of a `.deflate` those it unpacks to, for how something is deflated is
    the library's who did it (zlib, zlib-ng, another version of either), and the lock is one for every machine."""
    data = path.read_bytes()
    return gen_vanilla_pack.unpacked(data) if path.suffix == ".deflate" else data


def lock_of(out: Path, names: list[str]) -> str:
    return "".join(f"{hashlib.sha256(said(out / n)).hexdigest()}  {n}\n" for n in sorted(names))


def lock_problems(out: Path) -> list[str] | None:
    """What of `out` differs from its lock, by file name; None when there is no lock."""
    lock = lock_path(out)
    if not lock.is_file():
        return None
    bad = []
    for line in lock.read_text().splitlines():
        digest, name = line.split("  ", 1)
        path = out / name
        if not path.is_file():
            bad.append(f"{name} (missing)")
            continue
        try:
            same = hashlib.sha256(said(path)).hexdigest() == digest
        except (ValueError, IndexError, zlib.error):  # (a `.deflate` that does not unpack)
            same = False
        if not same:
            bad.append(name)
    return bad


def print_stats(out: Path, stats: dict) -> None:
    print(f"mcgen: generated {out.relative_to(ROOT)}: {stats['registries']} registries, {stats['entries']} entries, "
          f"{stats['tags']} tags, {stats['blocks']} blocks ({stats['placeable']} placeable), {stats['entity_types']} entity types, "
          f"{stats['crafting']} crafting, {stats['cooking']} cooking, {stats['stonecutting']} stonecutting and "
          f"{stats['smithing']} smithing recipes ({stats['recipes_skipped']} of other kinds left out), "
          f"{stats['materials']} block materials, {stats['shapes_grid']} collision grids, "
          f"{stats['movers']} entity types that move, packet ids from {stats['packets']}")
    print(f"mcgen: {stats['spawning']}")
    changed = stats["changed"]  # the rest was left as it was, so nothing that includes it is rebuilt
    print(f"mcgen: {len(changed)} of {stats['files']} files changed" + (f": {', '.join(changed)}" if changed else ""))


def cmd_generate(args) -> None:
    out = out_dir(args.version)
    stats = generate_into(args.version, out)
    print_stats(out, stats)
    lock = lock_path(out)
    if put(lock, lock_of(out, stats["names"])):
        print(f"mcgen: {lock.relative_to(ROOT)} changed: the tables are not what they were - commit it with what changed them")


def verify_lock(out: Path) -> None:
    """Stops unless `out` is what its lock says. Reads nothing but the two: no cache, no Java."""
    lock = lock_path(out)
    if not out.is_dir():
        die(f"{out.relative_to(ROOT)}/ is not there: it is generated from Mojang's jar, not kept in git.\n"
            "       Run ./install.sh (everything, once) or: python3 tools/mcgen/mcgen.py setup")
    bad = lock_problems(out)
    if bad is None:
        die(f"{lock.relative_to(ROOT)} is missing: `mcgen.py generate` writes it, and it belongs in git")
    if bad:
        die(f"{out.relative_to(ROOT)}/ is not what {lock.name} says ({', '.join(bad)}).\n"
            "       After a pull, or with nothing of tools/mcgen changed: python3 tools/mcgen/mcgen.py setup\n"
            "       After a change of the generator: python3 tools/mcgen/mcgen.py generate, and commit the lock.\n"
            "       If `setup` itself ends here, this machine generates other bytes than the lock's author:\n"
            "       please report it with your Java and Python versions (-DMC_GENERATED_CHECK=OFF builds anyway).")


def cmd_check(args) -> None:
    out = current_dir()
    verify_lock(out)
    if not args.quiet:
        print(f"mcgen: {out.relative_to(ROOT)}/ is what {lock_path(out).name} says")


def cmd_setup(args) -> None:
    """From nothing to the generated tables: every step that is not already done, then the lock."""
    args.client, args.sections = False, []
    mcgen.cmd_fetch(args)
    for step, run in (("reports", mcgen.cmd_reports), ("blockdata", mcgen.cmd_blockdata), ("gamedata", gamedata.cmd_gamedata),
                      ("worldgen", worldgen.cmd_worldgen)):
        if mcgen.stamp_is_current(args.version, step):
            print(f"mcgen: {step}: already there")
        else:
            run(args)
    out = out_dir(args.version)
    print_stats(out, generate_into(args.version, out))
    if out != current_dir():
        print(f"mcgen: note: the build includes {current_dir().relative_to(ROOT)}/ (src/proto/gen/current.hpp), not this")
    verify_lock(out)
    print(f"mcgen: {out.relative_to(ROOT)}/ is what {lock_path(out).name} says - ready to build")


_ = mcgen  # imported for its side-effect-free helpers; keeps linters quiet about the module import
