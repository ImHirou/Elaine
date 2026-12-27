# SPDX-License-Identifier: GPL-3.0-or-later
"""The tags of data packs (docs/conventions/data-packs.md, "Tags"): what a pack's files say of them together, as a client is told it and as a line
knows it - before a /reload, after another, and with the pack off.

The packs are written as packs.py writes them, one for each part: a pack that a part has switched off is off for the next one too."""
import json
import shutil
import time

from . import packs

PARTS = {"tags_names"}


def write(name: str, tags: dict, files: dict | None = None, filtered: list | None = None) -> None:
    """The pack is these tags - "x:block/mine" -> what it names, or the whole file - and `files`, and nothing else."""
    shutil.rmtree(packs.packs_folder() / name, ignore_errors=True)
    meta = {"pack": {"description": f"pack {name}", **packs.META}} | ({"filter": {"block": [{"path": path} for path in filtered]}} if filtered else {})
    packs.write(name, {f"data/{of.split(':')[0]}/tags/{of.split(':')[1]}.json": what if isinstance(what, (dict, str)) else {"values": what}
                       for of, what in tags.items()} | (files or {}), meta)


def anew(p, *names: str) -> None:
    """The packs are read, and what they hold is taken, those among them; and who is here has been told."""
    mark = len(p.a.chat)
    packs.anew(p)
    assert not [m for m in p.a.said(mark) if "commands.reload.failure" in json.dumps(m)], "the pack was not taken"
    on = json.dumps(packs.told(p, "datapack list enabled"))
    for name in names:
        assert f"file/{name}" in on, f"{name} is not on"
    for _ in range(4):      # (here a client is told a loop or two later)
        p.sync()


def names(p) -> list:
    out = p.steps("tags_names")
    own = p.a.tags

    def told() -> dict:
        """What a client was told that is another than what it had from the start: by registry and name; None: it is gone."""
        now = p.a.tags
        return {r: {t: now.get(r, {}).get(t) for t in sorted(now.get(r, {}).keys() | own.get(r, {}).keys()) if now.get(r, {}).get(t) != own.get(r, {}).get(t)}
                for r in sorted(now.keys() | own.keys())}

    def known(what: str) -> None:
        lines = ("execute if block ~ ~-1 ~ #x:mine", "clear @s #x:mine 0", "clear @s #x:nothing 0", "clear @s #x:bad 0", "clear @s #x:broken 0", "clear @s #minecraft:boats 0",
                 "execute if entity @e[type=#x:mine]", "execute if biome ~ ~ ~ #x:mine", "locate structure #x:mine", "locate biome #x:none", "give @s goat_horn[instrument=\"#x:mine\"]",
                 "execute if items entity @s container.* #x:mine", "execute if items entity @s container.* #x:none")
        out.append((f"lines, {what}", {line: packs.told(p, line) for line in lines}))
        out.append((f"suggested, {what}", {line: packs.suggested(p, line) for line in ("/clear @s #x", "/execute if block ~ ~ ~ #x", "/kill @e[type=#x", "/locate structure #x",
                                                                                   "/locate biome #x", "/locate poi #x")}))
        out.append((f"what a client was told, {what}", told()))

    known("without a pack")
    write("names", {
        "x:block/mine": ["stone", "#minecraft:logs", "grass_block", "stone"], "x:item/mine": ["stick", {"id": "x:none", "required": False}, {"id": "minecraft:stone"}],
        "x:item/nothing": [], "x:item/empty": "", "x:item/bad": ["stick", "x:none"], "x:item/broken": "{", "x:item/number": [1], "x:item/no_values": {},
        "x:item/needs_bad": ["#x:bad"], "x:item/may_need_bad": ["stone", {"id": "#x:bad", "required": False}], "x:item/deep/er": ["#x:mine", "dirt"],
        "x:item/round_a": ["stone", {"id": "#x:round_b", "required": False}], "x:item/round_b": ["dirt", "#x:round_a"], "x:entity_type/mine": ["pig", "player"],
        "x:worldgen/biome/mine": ["plains", "#is_ocean"], "x:worldgen/structure/mine": ["village_plains"], "x:fluid/mine": ["water"], "x:game_event/mine": ["step"],
        "x:point_of_interest_type/mine": ["home"], "x:enchantment/mine": ["sharpness"], "x:damage_type/mine": ["fall"], "x:instrument/mine": ["ponder_goat_horn"],
        "x:banner_pattern/mine": ["creeper"], "x:potion/mine": ["swiftness"], "x:mob_effect/mine": ["speed"], "x:sound_event/mine": ["entity.pig.ambient"],
        "x:blocks/old": ["stone"], "minecraft:item/planks": ["bedrock", "oak_planks"], "minecraft:item/boats": {"values": ["stick"], "replace": True},
        "minecraft:block/climbable": [{"id": "minecraft:iron_chain", "required": False}], "minecraft:enchantment/curse": ["mending"]})
    write("over", {"x:item/mine": ["dirt"], "x:block/mine": {"values": ["clay"], "replace": True}, "minecraft:item/planks": {"values": 5}},
          filtered=["^tags/item/(wool|dampeners)\\.json$", "^tags/fluid/water"])
    packs.told(p, "give @s stick 3")
    anew(p, "names", "over")
    known("with two packs")
    write("over", {})
    anew(p, "names", "over")
    known("with one")
    # A registry that is left without any tag keeps what it had.
    write("over", {}, filtered=["^tags/(fluid|game_event)/"])
    anew(p, "names", "over")
    out.append(("what a client was told, a filter over all of a registry's", told()))
    packs.off(p, "names", "over")
    for _ in range(4):
        p.sync()
    known("with both off")
    packs.told(p, "clear @s")
    return out


def record(p) -> dict:
    parts = {"tags_names": names}
    began = time.time()
    found = {}
    for name, play in parts.items():
        if not p.only or name in p.only:
            found[name] = play(p)
            print(f"{name}: {time.time() - began:.1f} s so far", flush=True)
    return found
