# SPDX-License-Identifier: GPL-3.0-or-later
"""Biomes that a data pack brings (docs/conventions/data-packs.md, "Biomes"): what a client is told of each as it is configured - every attribute
that a biome may speak of, as a value and by each modifier -, and what goes by one: lines that name it, a snow golem. The packs have to lie
in the world from its first start on:

    tools/vanilla/compare.py records_probe -k biomes_ --pack tools/vanilla/packs/once --pack tools/vanilla/packs/biomes_partial

(The second has biomes with elements that are none, which vanilla passes over; without it those are not asked.) What spawns in one is drawn, and
is compared by the unit tests of the rows (PackBiomes.*)."""
from .login import as_read

PARTS = {"biomes_told", "biomes_here"}
REGISTRY = "minecraft:worldgen/biome"
MINE = ("bare", "values", "modifiers", "only_the_servers")


def record(p) -> dict:
    out = {part: p.steps(part) for part in PARTS if not p.only or part in p.only}
    a, b = p.a, p.b

    if "biomes_told" in out:
        told = b.told_of[REGISTRY]
        out["biomes_told"].append(("names", {"names": sorted(b.registries[REGISTRY]), "told": sorted(told)}))
        for name, what in sorted(told.items()):
            out["biomes_told"].append((name, {"told": as_read(what)}))

    if "biomes_here" in out:
        steps = out["biomes_here"]
        box = f"{p.w(-4, -2, -4)} {p.w(8, 6, 8)}"
        here = p.w(1, 0, 1)

        def said(line: str) -> None:
            steps.append((line, {"said": p.said(a, line)}))
        for name in MINE:
            said(f"fillbiome {box} probe_biomes:{name}")
            said(f"execute if biome {here} probe_biomes:{name}")
            said(f"execute if biome {here} #probe_biomes:warm")
            p.console(f"summon snow_golem {here} {{NoAI:1b,Tags:[one]}}")
            p.run(25)
            steps.append((f"a golem in {name}", {"health": p.said(a, "data get entity @e[tag=one,limit=1] Health")}))
            for _ in range(2):
                p.console("kill @e[type=!player]")
                p.run(21)
        said(f"fillbiome {box} minecraft:plains replace #probe_biomes:warm")
        said(f"fillbiome {box} minecraft:plains replace probe_biomes:only_the_servers")
        said(f"fillbiome {box} probe_biomes:none")
        said("locate biome probe_biomes:values")
        said("locate biome #probe_biomes:warm")
        said("locate biome probe_biomes:none")
    return out
