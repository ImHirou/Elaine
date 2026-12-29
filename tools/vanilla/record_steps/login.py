# SPDX-License-Identifier: GPL-3.0-or-later
"""What a data pack brings that a client is told of as it is configured (docs/conventions/data-packs.md, "What a client is told"): an entry of each
kind, told and used. The pack is tools/vanilla/packs/once, which has to lie in the world from its first start on:

    tools/vanilla/compare.py records_probe -k login_ --pack tools/vanilla/packs/once

A registry's entries stand in another order here (the jar's first), so nothing is compared by its number: what an entity is shown to be is
said by the name this client was told of. What is drawn is compared as all that was seen of it."""
import struct
import time

import mcproto as mc

PARTS = {"login_told", "login_animals", "login_voices", "login_cube", "login_played", "login_shown"}
MINE = "probe_login:"
KINDS = ("chat_type", "trim_pattern", "trim_material", "wolf_variant", "wolf_sound_variant", "pig_variant", "pig_sound_variant", "frog_variant", "cat_variant",
         "cat_sound_variant", "cow_variant", "cow_sound_variant", "chicken_variant", "chicken_sound_variant", "zombie_nautilus_variant", "painting_variant",
         "sulfur_cube_archetype", "banner_pattern", "jukebox_song", "instrument", "decorated_pot_pattern", "dialog",
         "dispense_behavior", "block_sound_set")
ANIMALS = {"cow": mc.COW_DATA, "pig": mc.PIG_DATA, "chicken": mc._constants("entities.hpp", "chicken"), "frog": mc.FROG_DATA, "cat": mc.CAT_DATA,
           "wolf": mc._constants("entities.hpp", "wolf"), "zombie_nautilus": mc.ZOMBIE_NAUTILUS_DATA}

SOUNDS = {number: name for name, number in mc.SOUND.items()}


def as_read(v):
    """What a client's codec makes of a value, whatever kind of number the tag has it as: vanilla writes a float where our tag has what stands in the
    file (1.5 as a double, 3 as a byte)."""
    if isinstance(v, dict):
        return {k: as_read(x) for k, x in v.items()}
    if isinstance(v, (list, tuple)):
        return [as_read(x) for x in v]
    if isinstance(v, (bool, int, float)):
        return struct.unpack(">f", struct.pack(">f", float(v)))[0]
    return v


def record(p) -> dict:
    out = {part: p.steps(part) for part in PARTS if not p.only or part in p.only}
    a, b = p.a, p.b
    here = p.w(0, 0, 0)

    def clean() -> None:
        for _ in range(2):
            p.console("kill @e[type=!player]")
            p.run(21)

    def of_kind(kind: str) -> list:
        number = mc.ENTITY_TYPE["k" + "".join(w.capitalize() for w in kind.split("_"))]
        return [e for e in b.entities.values() if e.type == number]

    def named(e, kind: str, what: str = "variant") -> str | None:
        """By its name; nothing where it was not said: it is what a client makes one as."""
        data = ANIMALS[kind].get("kVariant" if what == "variant" else "kSoundVariant")
        return b.registries[f"minecraft:{kind}_{what}"][e.data[data][1]] if data in e.data else None

    def heard(mark: int, near: int) -> list:
        return sorted({(SOUNDS[s[0]] if isinstance(s[0], int) else str(s[0]), s[1], s[3]) for s in b.heard[mark:] + b.entity_sounds[near:]
                       if not (SOUNDS[s[0]] if isinstance(s[0], int) else str(s[0])).lower().endswith(("ambient", "purr", "purreow", "pant"))})

    if "login_told" in out:
        for kind in KINDS:
            told = b.told_of["minecraft:" + kind]
            out["login_told"].append((kind, {"names": sorted(b.registries["minecraft:" + kind]), "told": {name: as_read(v) for name, v in told.items()}}))

    if "login_animals" in out:
        # One of a kind that is drawn is summoned until all there may be have been seen (of the cats, eleven or twelve by a draw).
        for day, moon in ((0, "full"), (2, "half"), (4, "new")):
            p.console(f"time set {day * 24000 + 1000}")
            for kind, many in (("cow", 40), ("pig", 3), ("chicken", 3), ("frog", 3), ("wolf", 3), ("zombie_nautilus", 3), ("cat", 160)):
                if kind in ("cow", "cat", "frog") and moon == "half":
                    continue
                seen, voices = set(), set()
                for _ in range(0, many, 20):
                    for _ in range(min(many, 20)):
                        p.console(f"summon {kind} {here}")
                    p.run(1)
                    p.sync()
                    seen |= {named(e, kind) for e in of_kind(kind)}
                    voices |= {named(e, kind, "sound_variant") for e in of_kind(kind)} if many >= 40 else set()
                    clean()
                out["login_animals"].append((f"{kind}, {moon} moon", {"variants": sorted(seen, key=str), "voices": sorted(voices, key=str)}))
        p.console("time set 1000")
        for kind in ANIMALS:        # one that is said to be one of the pack's, what is kept of it, and what a filter or a name makes of another
            for variant in ("here", "first", "any", "plain", "full_moon", "nothing"):
                p.console(f'summon {kind} {here} {{variant:"{MINE}{variant}",sound_variant:"{MINE}own",NoAI:1b,Tags:[one]}}')
                kept = [p.said(a, f"data get entity @e[tag=one,limit=1] {path}") for path in ("variant", "sound_variant")]
                p.sync()
                out["login_animals"].append((f"{kind} that is {variant}", {"kept": kept, "shown": [named(e, kind) for e in of_kind(kind)]}))
                clean()

    if "login_voices" in out:
        for kind in ("cow", "pig", "chicken", "wolf", "cat"):
            for age in (0, -24000):
                p.console(f'summon {kind} {here} {{sound_variant:"{MINE}own",NoAI:1b,Age:{age},Tags:[one]}}')
                p.run(2)
                for line in ("damage @e[tag=one,limit=1] 1 generic", "kill @e[tag=one]"):
                    mark, near = len(b.heard), len(b.entity_sounds)
                    p.console(line)
                    p.run(1)
                    p.sync()
                    out["login_voices"].append((f"{kind}, {'grown' if age == 0 else 'young'}: {line.split()[0]}", {"heard": heard(mark, near)}))
                clean()
        # A range that a sound says itself: forty blocks for a hurt cow, whatever its volume; and what says none is heard sixteen off.
        p.console(f"summon cow {p.w(30, 0, 0)} {{sound_variant:\"{MINE}own\",NoAI:1b,Tags:[one]}}")
        p.run(2)
        for line in ("damage @e[tag=one,limit=1] 1 generic", "kill @e[tag=one]"):
            mark = len(b.heard)
            p.console(line)
            p.run(1)
            p.sync()
            out["login_voices"].append((f"thirty blocks off: {line.split()[0]}", {"heard": heard(mark, len(b.entity_sounds))}))
        clean()

    if "login_cube" in out:
        for block in ("stone", "diamond_block", "dirt", "stick", "tnt"):
            p.console(f'summon sulfur_cube {p.w(4, 0, 0)} {{Size:1,Tags:[ball],equipment:{{body:{{id:"minecraft:{block}"}}}}}}')
            p.run(3)
            facts = {what: p.said(a, f"attribute @e[tag=ball,limit=1] {what} get") for what in ("scale", "bounciness", "knockback_resistance", "friction_modifier")}
            x, y, z = p.at(4, 0, 0)
            p.console(f"summon cow {x + 1.1} {y} {z + 0.5} {{NoAI:1b,Tags:[by]}}")
            mark = len(b.damage_events)
            p.run(3)
            p.sync()
            types = b.told_names("minecraft:damage_type")      # (by the numbers it was told: vanilla has a pack's among the jar's, by their names)
            facts["hurt"] = sorted({types[hit[1]] for hit in b.damage_events[mark:]})
            health = p.said(a, "data get entity @e[tag=by,limit=1] Health")
            facts["health"] = health if block != "diamond_block" else "drawn"
            near, at = len(b.entity_sounds), len(b.heard)
            p.console("damage @e[tag=ball,limit=1] 1 player_attack by @e[tag=by,limit=1]")
            p.run(1)
            p.sync()
            facts["heard"] = heard(at, near)
            p.console("setblock %d %d %d redstone_block" % p.at(4, -1, 0))
            for ticks in (1, 9, 5):
                p.run(ticks)
                facts[f"there {ticks} on"] = p.said(a, "execute if entity @e[tag=ball]")
            p.sync()
            p.console("fill %d %d %d %d %d %d grass_block" % (*p.at(-3, -1, -7), *p.at(11, -1, 7)))
            p.console("fill %d %d %d %d %d %d air" % (*p.at(-3, 0, -7), *p.at(11, 3, 7)))
            out["login_cube"].append((block, facts))
            clean()

    if "login_played" in out:
        steps = out["login_played"]
        p.console(f"setblock {p.w(1, 0, 0)} jukebox")
        p.console(f'item replace block {p.w(1, 0, 0)} container.0 with music_disc_13[jukebox_playable="{MINE}short"]')
        for ticks in (1, 19, 11, 19, 1, 1):
            p.run(ticks)
            steps.append((f"the disc, {ticks} on ({len(steps)})", {
                "plays": p.said(a, f"data get block {p.w(1, 0, 0)} ticks_since_song_started"),
                "signal": p.said(a, f"execute if block {p.w(1, 0, 0)} jukebox[has_record=true]")}))
        p.console(f"setblock {p.w(1, 0, 0)} air")
        # The horn: who else hears it, what it takes of what it is played on, and until when it is not to be played again.
        p.console(f"gamemode survival {a.name}")
        p.console(f'item replace entity {a.name} weapon.mainhand with goat_horn[instrument="{MINE}horn",damage=0,max_damage=9,max_stack_size=1]')
        p.sync()
        for again in range(2):
            near, mark = len(b.entity_sounds), len(b.heard)
            a.send("use_item", mc.varint(0) + mc.varint(100 + again) + struct.pack(">ff", 0.0, 0.0))
            p.run(1)
            p.sync()
            steps.append((f"the horn, {again + 1}", {"heard": heard(mark, near), "worn": p.said(a, "data get entity @s SelectedItem.components")}))
        # Two that break as they are played: what is not to be used again is what is left of the first, and the other one is heard at once.
        p.console(f"clear {a.name}")
        p.run(30)
        for slot in ("mainhand", "offhand"):
            p.console(f'item replace entity {a.name} weapon.{slot} with goat_horn[instrument="{MINE}horn",damage=0,max_damage=1,max_stack_size=1]')
        p.sync()
        for hand in range(2):
            near, mark, waits = len(b.entity_sounds), len(b.heard), len(a.cooldowns)
            a.send("use_item", mc.varint(hand) + mc.varint(110 + hand) + struct.pack(">ff", 0.0, 0.0))
            p.run(1)
            p.sync()
            steps.append((f"a horn that breaks, hand {hand}", {"heard": heard(mark, near), "waits": a.cooldowns[waits:],
                          "left": p.said(a, "execute if items entity @s weapon.* goat_horn")}))
        p.console(f"gamemode creative {a.name}")
        p.console(f"clear {a.name}")

    if "login_shown" in out:
        steps = out["login_shown"]
        for line in (f"dialog show @s {MINE}hello", f"dialog show @s {MINE}none", f"give @s iron_chestplate[trim={{pattern:\"{MINE}dots\",material:\"{MINE}glass\"}}]",
                     f'give @s white_banner[banner_patterns=[{{pattern:"{MINE}moon",color:"red"}}]]', f'give @s brick[provides_pottery_pattern="{MINE}moon"]',
                     f'give @s painting[painting/variant="{MINE}wide"]', f'summon painting {p.w(0, 1, 0)} {{variant:"{MINE}wide",facing:3b}}',
                     "data get entity @e[type=painting,limit=1] variant", 'data get entity @s Inventory'):
            mark = len(a.dialog_log)
            said = p.said(a, line)
            p.sync()
            steps.append((line, {"said": said, "dialogs": a.dialog_log[mark:]}))
        p.console(f"clear {a.name}")
        clean()
    return out
