# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: points of interest (docs/conventions/villages.md) -> poi.hpp, state_poi.bin.

  a type           its id in minecraft:point_of_interest_type, its name, how many may hold it (maxTickets) and how near one has
                   to come to it (validRange), both off `gamedata`
  a set of types   a bit a type: the registry's tags (#village, #acquirable_job_site, #bee_home), and what a villager of each
                   profession holds and may take (VillagerProfession.heldJobSite, acquirableJobSite: off its bootstrap)
  a block state    poi::kOfState: the type it is, and one more; 0: none (PoiTypes.forState)

The classes src/world/poi.* is a port of are PORTED: a digest a class, as the other generators have it.
"""
from __future__ import annotations

import json
import re

import gen_mobs
import gen_tags
import mcgen
import pseudo
from mcgen import die

POI = "net.minecraft.world.entity.ai.village.poi."
PORTED = {
    POI + "PoiManager": "7a2f579ea39f",
    POI + "PoiManager$DistanceTracker": "ff16a827a047",
    POI + "PoiManager$Occupancy": "ba1df89e6bd2",
    POI + "PoiSection": "f5d4e2a3881b",
    POI + "PoiRecord": "4b051e20271f",
    POI + "PoiTypes": "de65de37ebb9",
    "net.minecraft.world.level.chunk.storage.SectionStorage": "0a9446e43865",
}
PROFESSION = "net.minecraft.world.entity.npc.villager.VillagerProfession"
TAGS = {"village": "village_types", "acquirable_job_site": "job_site_types", "bee_home": "hive_types"}


def _camel(name: str) -> str:
    return "k" + "".join(part.capitalize() for part in name.split("_"))


ANY_JOB = 1 << 31       # VillagerProfession.ALL_ACQUIRABLE_JOBS: whatever the tag holds


def emit(hdr: str, version: str, d, game: dict, static_regs: dict, data_tags: dict) -> dict[str, str | bytes]:
    problems = [f'PORTED["{cls}"]: the class reads {got}' for cls, want in PORTED.items()
                if (got := gen_mobs._digest(version, cls)) != want]
    ids = {n: e["protocol_id"] for n, e in static_regs["minecraft:point_of_interest_type"]["entries"].items()}
    names = sorted(ids, key=ids.get)
    if [ids[n] for n in names] != list(range(len(names))) or len(names) > 31:
        problems.append("the types are not numbered from nought, or are more than the five bits a record has for one")
    path = d / "gamedata" / "registries.json"
    if not path.exists():
        die("gamedata/registries.json is missing - run: mcgen.py gamedata")
    rows = {t["name"]: t["fields"] for t in json.loads(path.read_text())["minecraft:point_of_interest_type"]}
    if set(rows) != set(ids):
        problems.append("gamedata's point_of_interest_type is not the registry's")
    if any(not 0 <= r["maxTickets"] < 64 for r in rows.values()):
        problems.append("a type has more tickets than the six bits a record has for them")
    if set(data_tags) != {f"minecraft:{t}" for t in TAGS}:
        problems.append(f"the tags of the registry are {sorted(data_tags)}: enter what is new in TAGS")
    # VillagerProfession.bootstrap: "register(registry, ARMORER, PoiTypeIds.ARMORER, ...)" - it holds and takes the one -, and the
    # two that name predicates: NONE ("PoiType.NONE, ALL_ACQUIRABLE_JOBS") and NITWIT ("PoiType.NONE, PoiType.NONE").
    professions = {n.split(":", 1)[1]: e["protocol_id"] for n, e in static_regs["minecraft:villager_profession"]["entries"].items()}
    words = {"PoiType.NONE": 0, "ALL_ACQUIRABLE_JOBS": ANY_JOB}
    held: dict[str, tuple[int, int]] = {}
    for line in pseudo.pseudo(mcgen.javap_text(version, mcgen.JAVAP_CODE, [PROFESSION]), "bootstrap", fields=False).splitlines():
        m = re.search(r"\bregister\(registry, (\w+), ([\w.]+), ([\w.]+)", line)
        if not m:
            continue
        name, first, second = m.group(1).lower(), m.group(2), m.group(3)
        if first in words and second in words:
            held[name] = words[first], words[second]
        elif first.startswith("PoiTypeIds.") and (site := "minecraft:" + first.removeprefix("PoiTypeIds.").lower()) in ids:
            held[name] = (1 << ids[site],) * 2
        else:
            problems.append(f"VillagerProfession.{m.group(1)}: job sites not read: {line.strip()[:120]}")
    if set(held) != set(professions):
        problems.append(f"VillagerProfession.bootstrap registers {sorted(held)}, the registry has {sorted(professions)}")
    if problems:
        die("gen_poi: points of interest are not what was ported (mcgen.py pseudo; then src/world/poi.*, and here):\n       " +
            "\n       ".join(problems))
    of_state = game["states"]["columns"]["poi_type"]

    o = [hdr, "\n#include \"tag_sets.hpp\"\n\n// Points of interest (tools/mcgen/gen_poi.py; docs/conventions/villages.md): read through world/poi.hpp.\n"
         "namespace proto::gen::poi {\n\n"
         "// A type: its id in minecraft:point_of_interest_type.\n"]
    o += [f"inline constexpr unsigned char {_camel(n.split(':', 1)[1])} = {ids[n]};\n" for n in names]
    o.append(f"inline constexpr unsigned kCount = {len(names)};\n"
             "inline constexpr const char* kNames[] = {" + ", ".join(f'"{n}"' for n in names) + "};\n"
             "// PoiType.maxTickets: how many may hold one. PoiType.validRange: how near a way to it has to end.\n"
             "inline constexpr unsigned char kMaxTickets[] = {" + ", ".join(str(rows[n]["maxTickets"]) for n in names) + "};\n"
             "inline constexpr unsigned char kValidRange[] = {" + ", ".join(str(rows[n]["validRange"]) for n in names) + "};\n\n"
             "// A set of types is a bit a type. The registry's tags:\n")
    for tag, name in TAGS.items():
        o.append(f"inline unsigned {name}() {{ return static_cast<unsigned>(gen::tag::point_of_interest_type::kSets[gen::{gen_tags.tags.ref('point_of_interest_type', tag)}.row][0]); }}"
                 f"  // #minecraft:{tag}\n")
    order = sorted(professions, key=professions.get)
    o.append("// VillagerProfession.heldJobSite and acquirableJobSite, by minecraft:villager_profession: of what a villager of it may hold\n"
             "// one, and of what it may take one. kAnyJob: job_site_types().\n"
             f"inline constexpr unsigned kAnyJob = {ANY_JOB:#x};\n"
             "inline constexpr unsigned kHeldJobSite[] = {" + ", ".join(f"{held[p][0]:#x}" for p in order) + "};\n"
             "inline constexpr unsigned kAcquirableJobSite[] = {" + ", ".join(f"{held[p][1]:#x}" for p in order) + "};\n\n"
             "// PoiTypes.forState: the type a block state is, and one more; 0: it is none.\n"
             "inline constexpr unsigned char kOfState[] = {\n#embed \"state_poi.bin\"\n};\n"
             "}  // namespace proto::gen::poi\n")
    return {"poi.hpp": "".join(o), "state_poi.bin": bytes(t + 1 for t in of_state)}
