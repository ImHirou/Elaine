# SPDX-License-Identifier: GPL-3.0-or-later
"""The steps of mob_probe.py that are a family of mobs' own, a file each (docs/conventions/mob-ai.md, "Tests and probes").

A module has
  PARTS          the words -k knows it by: {"wolf"}
  record(p)      plays its steps and returns {part: [(name of the step, {what: value}), ...]} - a name is there once, and what
                 stands under it is compared key by key. `p` is all that mob_probe.record() has in its hands, by name: `p.lock`
                 (console, sync, run(ticks)), `p.a` and `p.b` (the watcher and whoever acts), `p.w(place)` and `p.at(place)` (the plot),
                 `p.asked(tag)` (a mob's tag as an operator is shown it), `p.only` (what -k asked for) ...
What is drawn is no step: say what the draw may give, not what it gave.
"""
import importlib
import pkgutil


def modules() -> list:
    return [importlib.import_module(f"{__name__}.{m.name}") for m in sorted(pkgutil.iter_modules(__path__), key=lambda m: m.name)]
