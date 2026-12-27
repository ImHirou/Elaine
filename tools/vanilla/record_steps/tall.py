# SPDX-License-Identifier: GPL-3.0-or-later
"""Dimensions of another height than the game's three (docs/conventions/dimensions.md, "How high one is"): what a client is sent of a chunk there - every
section, the three heightmaps, the light of each section and which have none - as it is made, and behind blocks that are put at the top, at the bottom, across
the sections where a mask has another word, over nothing and under a roof; what lines say of a place past the ends; who digs at both. The pack has to lie in the
world from its first start on:

    tools/vanilla/compare.py records_probe -k tall_ --pack tools/vanilla/packs/tall

(or one part at a time, `-k tall_whole`: on a busy machine vanilla does not get through all of them in the time a module has)

(In it: four dimensions of the same layers, of 4064 blocks from -2032 up, of 1008 without a sky, of 576 and of 128.)"""
import hashlib
import struct


import mcproto as mc
from .login import as_read

PARTS = {"tall_told", "tall_whole", "tall_middle", "tall_grown", "tall_low", "tall_digs"}
HEIGHTS = {"whole": (-2032, 4064), "middle": (-512, 1008), "grown": (-128, 576), "low": (0, 128)}


def _short(what) -> str:
    return hashlib.sha1(bytes(what)).hexdigest()[:12]


def _chunk(p, name: str, at: tuple) -> dict:
    """All a client was sent of a chunk, in short: by section from the lowest. What is the same in a row is said once."""
    c = mc.parse_chunk(mc.Reader(p.a.chunks.raw(at)), sections=HEIGHTS[name][1] // 16)
    out = {"heightmaps": {str(kind): _short(b"".join(struct.pack(">Q", v & (1 << 64) - 1) for v in longs)) + f" of {len(longs)}"
                          for kind, longs in sorted(c["heightmaps"].items())}}
    seen = None
    for i, s in enumerate(c["sections"]):
        states = [mc.paletted_get(s["blocks"], k) for k in range(4096)] if s["blocks"]["bits"] else [s["blocks"]["palette"][0]]
        now = (s["non_air"], s["fluids"], _short(b"".join(v.to_bytes(3, "big") for v in states)) if len(set(states)) > 1 else states[0])
        if now != seen:
            out[f"section {i}"] = list(now)
        seen = now
    light = c["light"]
    for kind in ("sky", "block"):
        out[f"no {kind} light"] = [i for i in range(258) if light[f"empty_{kind}"] >> i & 1]
        out[f"{kind} light"] = {str(i): "all 15" if set(a) == {0xFF} else "none" if set(a) == {0} else _short(a) for i, a in light[kind].items()}
    return out


def _stands(p, name: str, x: float, y: float, z: float) -> None:
    p.said(p.a, f"execute in probe_tall:{name} run tp @s {x} {y} {z}")
    p.run(2)
    for left in range(4, -1, -1):       # (vanilla takes its time to light a chunk of 4064 blocks: half a minute is not enough on a busy machine)
        try:
            p.lock.chunks(p.a)
            break
        except SystemExit:
            if left == 0:
                raise
    p.run(10)


def _anew(p, name: str, y: float, chunks: tuple = ((0, 0), (-1, 0), (0, -1))) -> dict:
    """She goes where these chunks are not in her view, and comes back."""
    _stands(p, name, 1000.5, y, 1000.5)
    _stands(p, name, 8.5, y, 8.5)
    return {f"chunk {at}": _chunk(p, name, at) for at in chunks}


def _built(low: int, high: int) -> list:
    """(What it is, the lines.) From the bottom up; each stays for those behind it."""
    middle = low + 64 * 16 if high - low > 1100 else low + 20 * 16      # (where a mask of four words has its second)
    return [("a lamp in the highest place there is", [f"setblock 8 {high} 8 glowstone"]),
            ("...with a floor beside it", [f"fill 0 {high} 0 6 {high} 15 stone"]),
            ("a lamp in the lowest", [f"fill 4 {low + 1} 4 4 {low + 21} 4 air", f"setblock 4 {low} 4 glowstone"]),
            ("the bottom is open", [f"setblock 5 {low} 5 air", f"fill 5 {low + 1} 5 5 {low + 21} 5 air"]),
            ("a roof half way up, over nothing", [f"fill -8 {middle} -8 12 {middle} 12 stone"]),
            ("a lamp under it", [f"setblock 3 {middle - 1} 3 sea_lantern"]),
            ("...and a hole in it", [f"setblock 9 {middle} 9 air"]),
            ("water, stairs and glass over it", [f"setblock 1 {middle + 1} 1 water", f"setblock 2 {middle + 17} 2 oak_stairs", f"fill 5 {middle + 40} 5 10 {middle + 40} 10 tinted_glass"]),
            ("the roof is gone", [f"fill -8 {middle + 1} -8 12 {middle + 2} 12 air replace water", f"fill -8 {middle} -8 12 {middle} 12 air"]),
            ("the floor at the top is gone", [f"fill 0 {high} 0 6 {high} 15 air"])]


def record(p) -> dict:
    out = {part: p.steps(part) for part in PARTS if not p.only or part in p.only}
    a = p.a
    if "tall_told" in out:
        told = p.b.told_of["minecraft:dimension_type"]
        for name in HEIGHTS:
            out["tall_told"].append((name, {"told": as_read(told[f"probe_tall:{name}"])}))
    p.console("gamerule minecraft:random_tick_speed 0")
    for name, (low, height) in HEIGHTS.items():
        if f"tall_{name}" not in out:
            continue
        steps, high = out[f"tall_{name}"], low + height - 1
        _stands(p, name, 8.5, low + 22, 8.5)
        # (They stay loaded, whoever is there. Vanilla forgets the light in a section of air that a block in the chunk beside it is the cause of, if that
        # chunk happens to be unloaded first: LayerLightSectionStorage.removeSection, before the chunk is written.)
        p.said(a, f"execute in probe_tall:{name} run forceload add -16 -16 31 31")
        steps.append(("as it is made", {f"chunk {at}": _chunk(p, name, at) for at in ((0, 0), (1, 1))}))
        if height > 200:
            for what, lines in _built(low, high):
                said = [p.said(a, line) for line in lines]
                p.run(60)
                steps.append((what, {"said": said, **_anew(p, name, low + 22)}))
        else:
            said = [p.said(a, line) for line in (f"setblock 8 {high} 8 glowstone", f"setblock 5 {low} 5 air", f"fill 0 60 0 15 60 15 stone")]
            p.run(20)
            steps.append(("a lamp at the top, a hole at the bottom, a floor", {"said": said, **_anew(p, name, low + 22)}))
        for line in (f"setblock 8 {high + 1} 8 stone", f"setblock 8 {low - 1} 8 stone", f"fill 0 {high} 0 1 {high + 1} 1 stone", f"execute if block 8 {high + 1} 8 air",
                     f"execute if block 8 {high + 1} 8 void_air", f"execute positioned over world_surface run tp @s ~ ~ ~", "data get entity @s Pos",
                     f"execute positioned 8 0 8 positioned over motion_blocking if block ~ ~-1 ~ glowstone", f"clone 8 {high} 8 8 {high} 8 9 {high} 9",
                     f"clone 8 {high} 8 8 {high} 8 9 {high + 1} 9", f"spreadplayers 0 0 0 5 under {low + 30} false @s", f"spreadplayers 0 0 0 5 under {low - 1} false @s"):
            steps.append((line.replace(str(high), "top").replace(str(low), "bottom"), {"said": p.said(a, line)}))
    if "tall_digs" in out:
        steps = out["tall_digs"]
        name, (low, height) = "whole", HEIGHTS["whole"]
        high = low + height - 1
        _stands(p, name, 24.5, high + 1, 24.5)
        p.said(a, f"setblock 26 {high} 26 stone")
        p.said(a, f"setblock 26 {high - 1} 28 stone")
        a.send("set_creative_mode_slot", struct.pack(">h", 36) + mc.item_stack(mc.ITEM["kStone"], 64))
        a.send("set_carried_item", struct.pack(">h", 0))
        p.run(2)

        def does(what: str, packet: str, body: bytes, about: tuple) -> None:
            mark = len(a.chat)
            a.send(packet, body)
            p.run(3)
            steps.append((what, {"there": [a.block_at(at) for at in about], "said": [m[1] for m in a.chat[mark:]]}))

        def click(pos: tuple, face: int, n: int) -> bytes:
            return mc.varint(0) + mc.pack_block_pos(*pos) + mc.varint(face) + struct.pack(">fff", 0.5, 1.0, 0.5) + b"\x00\x00" + mc.varint(n)

        def dig(pos: tuple, n: int) -> bytes:
            return mc.varint(0) + mc.pack_block_pos(*pos) + b"\x01" + mc.varint(n)
        a.heights["probe_tall:whole"] = (low, height // 16)
        does("a block on the highest", "use_item_on", click((26, high, 26), 1, 1), ((26, high, 26),))
        does("one into the highest place", "use_item_on", click((26, high - 1, 28), 1, 2), ((26, high, 28),))
        does("she digs it", "player_action", dig((26, high, 28), 3), ((26, high, 28),))
        _stands(p, name, 24.5, low + 1, 24.5)
        does("the lowest is dug", "player_action", dig((26, low, 26), 4), ((26, low, 26),))
        does("a block under the world", "use_item_on", click((25, low, 25), 0, 5), ((25, low, 25),))
    return out
