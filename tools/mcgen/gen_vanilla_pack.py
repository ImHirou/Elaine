# SPDX-License-Identifier: GPL-3.0-or-later
"""The jar's own data pack, as files: the pack `vanilla`, which lies among a world's packs like any other (server/packs/own.hpp).

What the server knows of these files is in its tables, and as long as no pack touches a kind nobody looks here. A kind that one
does touch - a recipe more, a filter that takes some away, another `#planks` for the jar's recipes to name - is read whole, the
jar's files and the packs', by one reader (docs/conventions/data-packs.md, "The jar's own").

    vanilla_pack.deflate   MAGIC, [varint n] and n x a kind: [folder][ending][varint files][varint unpacked][varint packed];
                           [varint unpacked][varint packed] of the names; the names; then the texts of each kind.
        the names          deflated: for each kind the identifiers of its files, "minecraft:blocks/stone", sorted, and then
                           [varint n] and n x the tags it names, each as its own file is called: "tags/item/planks"
        the texts          deflated, a kind by itself: a file's JSON after the other, as short as it can be written.
                           (Every string and every file: [varint length][UTF-8].) Of a kind that is no JSON nothing: 0 and 0

The structures are there by their names alone: what they hold is rows of the program (gen_templates.py), and a pack's template
never needs one of the jar's. The three packs of features (data/minecraft/datapacks/) are not in it; of the one that is nothing but data
there is

    trade_rebalance.deflate   MAGIC_OF_A_FEATURE, [varint unpacked][varint packed], and deflated: a file after the other, [path][JSON], the
                              path from the pack's root on ("data/minecraft/villager_trade/..."), sorted.

How something is deflated is the library's who did it: zlib and zlib-ng differ, and two versions of one may. So what the lock has
of this file is a hash of what it unpacks to (`unpacked`; gen.said), or no two machines would agree on it.
"""

from __future__ import annotations

import json
import zlib

from mcgen import die

FILE = "vanilla_pack.deflate"
MAGIC = b"the jar's data pack\n"  # (and no byte order mark: gen.CLANG_REFUSES)
ROOT = "data/minecraft/"
APART = ROOT + "datapacks/"
OF_A_FEATURE = "trade_rebalance.deflate"
MAGIC_OF_A_FEATURE = b"a pack that lies in the jar's\n"


def _deflated(data: bytes) -> bytes:
    made = zlib.compressobj(9, zlib.DEFLATED, -15, 9)
    return made.compress(data) + made.flush()


def folder_of(path: str) -> str:
    """The kind of a file, "worldgen/biome/plains.json" -> "worldgen/biome": a registry's folder is one word, or two behind "worldgen"."""
    parts = path.split("/")
    deep = 1 + (parts[0] == "tags")
    return "/".join(parts[:deep + (parts[deep - 1] == "worldgen")])


def tags_named(value, tags: dict[str, set[str]], where: str) -> set[str]:
    """The tags that a file's JSON names: "#x" anywhere, `tag`, and the `name` of loot's `minecraft:tag`. The registry a name is of is
    not said there: of two tags of one name both are meant (`tags`: a name -> their files)."""
    found: set[str] = set()

    def one(name: str) -> None:
        found.update(tags.get(name if ":" in name else "minecraft:" + name, ()))

    def walk(v) -> None:
        if isinstance(v, dict):
            for key, x in v.items():
                if isinstance(x, str) and (key == "tag" or (key == "name" and v.get("type") == "minecraft:tag")):
                    if (x if ":" in x else "minecraft:" + x) not in tags:
                        die(f"{where}: {key} {x!r} is no tag of the jar: read again what names one")
                    one(x)
                walk(x)
        elif isinstance(v, list):
            for x in v:
                walk(x)
        elif isinstance(v, str) and v.startswith("#"):  # (a colour is one too, and a row of a recipe's pattern)
            if ":" in v and v[1:] not in tags:
                die(f"{where}: {v!r} is no tag of the jar")
            one(v[1:])

    walk(value)
    return found


def of_a_feature(vanilla, varint, mc_str) -> bytes:
    """trade_rebalance.deflate"""
    root = APART + "trade_rebalance/"
    text = bytearray()
    said = json.loads(vanilla.zip.read(root + "pack.mcmeta"))
    if set(said) != {"features", "pack"} or said["features"] != {"enabled": ["minecraft:trade_rebalance"]}:
        die(f"{root}pack.mcmeta says more than which feature it holds: {said}")
    for name in sorted(n for n in vanilla.zip.namelist() if n.startswith(root + "data/") and not n.endswith("/")):
        if not name.endswith(".json"):
            die(f"{name}: a file of a feature's pack that is no JSON")
        text += mc_str(name[len(root):]) + mc_str(json.dumps(json.loads(vanilla.zip.read(name)), separators=(",", ":"), ensure_ascii=False))
    if not text:
        die("the jar has no pack trade_rebalance any more: read ServerPacksSource again")
    packed = _deflated(bytes(text))
    return MAGIC_OF_A_FEATURE + varint(len(text)) + varint(len(packed)) + packed


def emit(hdr: str, vanilla, varint, mc_str) -> dict:
    kinds: dict[tuple[str, str], list[str]] = {}
    for name in vanilla.zip.namelist():
        if not name.startswith(ROOT) or name.startswith(APART) or name.endswith("/"):
            continue
        path = name[len(ROOT):]
        ending = "." + path.rsplit(".", 1)[-1]
        if ending not in (".json", ".nbt") or "/" not in path:
            die(f"{name}: a file of the jar's data pack that is neither JSON nor a structure")
        folder = folder_of(path)
        kinds.setdefault((folder, ending), []).append(path[len(folder) + 1:-len(ending)])
    if len({folder for folder, _ in kinds}) != len(kinds):
        die("a folder of the jar's data pack has files of two kinds")

    tags: dict[str, set[str]] = {}
    for (folder, _), names in kinds.items():
        if folder.startswith("tags/"):
            for name in names:
                tags.setdefault("minecraft:" + name, set()).add(f"{folder}/{name}")

    texts: dict[str, bytes] = {}
    named: dict[str, set[str]] = {}
    for (folder, ending), names in kinds.items():
        names.sort()
        if names != sorted(names, key=lambda n: n + ending):
            die(f"{folder}: its names and its files are not in one order any more (a name with '-' or '.'): own.hpp counts on it")
        named[folder] = set()
        if ending != ".json":
            continue
        text = bytearray()
        for name in names:
            where = f"{folder}/{name}"
            value = json.loads(vanilla.zip.read(f"{ROOT}{where}{ending}"))
            text += mc_str(json.dumps(value, separators=(",", ":"), ensure_ascii=False))
            of = tags_named(value, tags, where)
            # (A tag that names another is of one registry with it.)
            named[where] = {t for t in of if t.startswith(folder + "/")} if folder.startswith("tags/") else set()
            named[folder] |= named[where] or of
        texts[folder] = bytes(text)

    def closed(of: set[str]) -> list[str]:
        """...and those that these are made of."""
        out, new = set(), set(of)
        while new:
            out |= new
            new = {t for tag in new for t in named[tag]} - out
        return sorted(out)

    # In the order of the paths: a folder with what stands behind it.
    order = sorted(kinds, key=lambda k: k[0] + "/")
    head, names_, pieces = bytearray(MAGIC) + varint(len(order)), bytearray(), bytearray()
    for folder, ending in order:
        text = texts.get(folder, b"")
        packed = _deflated(text) if text else b""
        head += mc_str(folder) + mc_str(ending) + varint(len(kinds[folder, ending])) + varint(len(text)) + varint(len(packed))
        pieces += packed
        for name in kinds[folder, ending]:
            names_ += mc_str("minecraft:" + name)
        of = closed(named[folder]) if not folder.startswith("tags/") else []  # (a tag's own kind is asked for by its files)
        names_ += varint(len(of)) + b"".join(map(mc_str, of))
    packed = _deflated(bytes(names_))
    head += varint(len(names_)) + varint(len(packed))
    return {FILE: bytes(head + packed + pieces), OF_A_FEATURE: of_a_feature(vanilla, varint, mc_str), "vanilla_pack.hpp": hdr + f"""
// The jar's own data pack, as files (tools/mcgen/gen_vanilla_pack.py has the layout). Include from exactly one .cpp.
namespace proto::gen {{

inline constexpr unsigned char kVanillaPack[] = {{
#embed "{FILE}"
}};
// ...and the pack in it that holds the feature trade_rebalance.
inline constexpr unsigned char kTradeRebalance[] = {{
#embed "{OF_A_FEATURE}"
}};

}}  // namespace proto::gen
"""}


def unpacked(data: bytes) -> bytes:
    """What the file says, however it was deflated: the same without a length of anything packed."""
    feature = data.startswith(MAGIC_OF_A_FEATURE)
    if not feature and not data.startswith(MAGIC):
        raise ValueError("it does not begin as it should")
    at = len(MAGIC_OF_A_FEATURE if feature else MAGIC)

    def number() -> int:
        nonlocal at
        n = shift = 0
        while True:
            b = data[at]
            at += 1
            n |= (b & 0x7F) << shift
            shift += 7
            if b < 0x80:
                return n

    def string() -> bytes:
        nonlocal at
        n = number()
        at += n
        return data[at - n:at]

    kinds = [(string(), string(), number(), number(), number()) for _ in range(number())] if not feature else []
    lengths = [(number(), number())] + [(whole, packed) for _, _, _, whole, packed in kinds]
    out = b"".join(b"%s %s %d %d\n" % (folder, ending, files, whole) for folder, ending, files, whole, _ in kinds)
    for whole, packed in lengths:
        piece = zlib.decompress(data[at:at + packed], -15) if packed else b""
        at += packed
        if len(piece) != whole:
            raise ValueError("a piece of it is of another length than it says")
        out += piece
    if at != len(data):
        raise ValueError("there is something behind its end")
    return out
