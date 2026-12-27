# SPDX-License-Identifier: GPL-3.0-or-later
"""The attributes of a place, clocks and timelines (docs/conventions/time.md, "The attributes of a place"). What the jar's files come to at any hour, in
the rain and in each dimension is asked without a pack:

    tools/vanilla/compare.py records_probe -k timelines_jar

and what a pack's say with the pack tools/vanilla/packs/timelines, which has to lie in the world from its first start on:

    tools/vanilla/compare.py records_probe -k timelines_told -k timelines_eases -k timelines_asked --pack tools/vanilla/packs/timelines

(In it: a clock, a timeline of 200 ticks for each dimension with a track for each ease there is, one with every modifier, one that does not repeat, a
dimension type, a biome.) A number is asked by `/compute`, all else by a condition for each value it might have."""
import json

from .login import as_read

PARTS = {"timelines_jar", "timelines_told", "timelines_eases", "timelines_asked"}

FLOATS = ("visual/fog_start_distance", "visual/fog_end_distance", "visual/sky_fog_end_distance", "visual/cloud_fog_end_distance",
          "visual/water_fog_start_distance", "visual/water_fog_end_distance", "visual/cloud_height", "visual/sun_angle", "visual/moon_angle", "visual/star_angle",
          "visual/star_brightness", "visual/sky_light_factor", "audio/music_volume", "gameplay/sky_light_level", "gameplay/turtle_egg_hatch_chance",
          "gameplay/surface_slime_spawn_chance", "gameplay/cat_waking_up_gift_chance", "gameplay/creature_world_gen_spawn_probability")
FLAGS = ("audio/firefly_bush_sounds", "gameplay/can_start_raid", "gameplay/water_evaporates", "gameplay/respawn_anchor_works",
         "gameplay/nether_portal_spawns_piglin", "gameplay/fast_lava", "gameplay/increased_fire_burnout", "gameplay/piglins_zombify",
         "gameplay/snow_golem_melts", "gameplay/creaking_active", "gameplay/bees_stay_in_hive", "gameplay/monsters_burn",
         "gameplay/can_pillager_patrol_spawn")
NO_SLEEP = '{translate:"block.minecraft.bed.no_sleep"}'
OTHERS = {
    "gameplay/eyeblossom_open": ("true", "false", "default"), "visual/moon_phase": ("full_moon", "waning_gibbous", "third_quarter", "new_moon", "first_quarter"),
    "gameplay/villager_activity": ("idle", "work", "meet", "rest", "play"), "gameplay/baby_villager_activity": ("idle", "play", "rest"),
    "gameplay/bed_rule": (f"{{can_sleep:when_dark,can_set_spawn:always,error_message:{NO_SLEEP}}}", "{can_sleep:never,can_set_spawn:never,destroy_on_use:1b}",
                          "{can_sleep:always,can_set_spawn:never}", '{can_sleep:never,can_set_spawn:when_dark,destroy_on_leave:1b,error_message:"Not now"}'),
    "visual/fog_color": ('"#c0d8ff"', '"#181318"', '"#000000"', '"#808080"'), "visual/sky_color": ('"#78a7ff"', '"#000000"'),
    "visual/default_dripstone_particle": ("{type:dripping_dripstone_water}", "{type:dripping_dripstone_lava}"),
    "visual/ambient_particles": ("[]",), "audio/background_music": ("{}", "{default:{sound:music.game,min_delay:12000,max_delay:24000}}"),
    "audio/ambient_sounds": ("{}", "{mood:{sound:ambient.cave,tick_delay:6000,block_search_extent:8,offset:2.0d}}")}
DIMENSIONS = ("overworld", "the_nether", "the_end")


def _asked(p, dimension: str, attribute: str):
    return p.said(p.a, f'execute in {dimension} run compute default float {{type:environment_attribute,attribute:"{attribute}"}} 1')


def _is(p, dimension: str, attribute: str, value: str):
    return p.said(p.a, f'execute in {dimension} if predicate {{type:environment_attribute_check,attribute:"{attribute}",value:{value}}}')


def _everything(p, dimension: str) -> dict:
    out = {name: _asked(p, dimension, name) for name in FLOATS}
    out |= {name: _is(p, dimension, name, "true") for name in FLAGS}
    return out | {f"{name} {value}": _is(p, dimension, name, value) for name, values in OTHERS.items() for value in values}


def record(p) -> dict:
    out = {part: p.steps(part) for part in PARTS if not p.only or part in p.only}
    a, b = p.a, p.b
    with_pack = '"file/timelines"' in json.dumps(p.said(a, "datapack list enabled")).replace("\\", "")

    if "timelines_jar" in out and not with_pack:
        steps = out["timelines_jar"]
        p.console("weather clear 1000000")
        for hour in (0, 6000, 12550, 13000, 18000, 23500, 30000, 109000):
            p.console(f"time set {hour}")
            for dimension in DIMENSIONS if hour in (6000, 18000) else DIMENSIONS[:1]:
                steps.append((f"{dimension} at {hour}", _everything(p, dimension)))
        p.console("time set 6000")
        p.console("weather rain 1000000")
        p.run(120)
        steps.append(("in the rain", _everything(p, "overworld")))
        p.console("weather thunder 1000000")
        p.run(120)
        steps.append(("in a thunderstorm", _everything(p, "overworld")))
        p.console("weather clear 1000000")
        p.run(120)
        for line in ('execute if predicate {type:environment_attribute_check,attribute:"gameplay/monsters_burn"}',
                     'compute default integer {type:environment_attribute,attribute:"visual/sun_angle"}'):
            steps.append((line, {"refused": p.said(a, line) != p.said(a, "execute if entity @s")}))

    if not with_pack:
        return out
    clock = "probe_timelines:mine"
    if "timelines_told" in out:
        for registry in ("minecraft:world_clock", "minecraft:timeline", "minecraft:dimension_type"):
            told = b.told_of[registry]
            out["timelines_told"].append((registry, {"names": sorted(b.registries[registry]), "told": {n: as_read(w) for n, w in sorted(told.items())}}))

    if "timelines_eases" in out:
        for ticks in (0, 1, 13, 25, 37, 50, 63, 77, 99, 100, 110, 150, 199, 1234):
            p.console(f"time of {clock} set {ticks}")
            for dimension in DIMENSIONS:
                names = [n for n in FLOATS if n.startswith("visual/") and "star_b" not in n and "factor" not in n]
                names += [f"gameplay/{n}_chance" for n in ("turtle_egg_hatch", "surface_slime_spawn", "cat_waking_up_gift")] if dimension == "the_end" else []
                out["timelines_eases"].append((f"{dimension} at {ticks}", {n: _asked(p, dimension, n) for n in names}))

    if "timelines_asked" in out:
        steps = out["timelines_asked"]

        def said(line: str) -> None:
            steps.append((line, {"said": p.said(a, line)}))
        p.console("weather clear 1000000")
        p.console("time set 6000")
        for ticks in (0, 19, 50, 60, 100, 125, 180, 299, 300):
            p.console(f"time of {clock} set {ticks}")
            steps.append((f"everything at {ticks}", _everything(p, "overworld")))
        for line in ("set noon", "set noon", "set probe_timelines:half", "set day", "set midnight", "query time", "query probe_timelines:pulse",
                     "query probe_timelines:pulse repetition", "query probe_timelines:once", "query probe_timelines:once repetition", "query minecraft:day", "add 150",
                     "query probe_timelines:pulse repetition", "rate 2.5", "pause", "pause", "resume"):
            said(f"time of {clock} {line}")
        said("time query probe_timelines:pulse")
        said("time of probe_timelines:none pause")
        p.run(3)
        said(f"time of {clock} query time")
        p.console(f"time of {clock} rate 1")
        box = f"{p.w(-4, -2, -4)} {p.w(8, 6, 8)}"
        p.console(f"fillbiome {box} probe_timelines:loud")
        at = p.w(1, 0, 1)
        for ticks in (0, 100):
            p.console(f"time of {clock} set {ticks}")
            for name in ("gameplay/monsters_burn", "gameplay/can_start_raid"):
                said(f'execute positioned {at} if predicate {{type:environment_attribute_check,attribute:"{name}",value:true}}')
            said(f'execute positioned {at} if predicate {{type:environment_attribute_check,attribute:"gameplay/villager_activity",value:rest}}')
            said(f'execute positioned {at} run compute default float {{type:environment_attribute,attribute:"visual/star_brightness"}} 1')
        p.console(f"fillbiome {box} minecraft:plains")
    return out
