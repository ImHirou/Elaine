# SPDX-License-Identifier: GPL-3.0-or-later
"""The steps of records_probe.py, a file for each part of what is kept of what players did (docs/conventions/records.md, "The test
client and the probe").

A module has
  PARTS          the words -k knows it by: {"joining"}
  record(p)      plays its steps and returns {part: [(name of the step, {what: value}), ...]} - a name is there once in its part, and
                 what stands under it is compared key by key with the other server's. `p` is records_probe.Probe: two clients
                 (`p.a`, `p.b`), the console, the ticks (`p.run`), a place of the module's own (`p.at`), who joins later (`p.third`) ...
What is drawn or is a time of day is no step: say what it may be, not what it was.
"""
import importlib
import pkgutil


def modules() -> list:
    return [importlib.import_module(f"{__name__}.{m.name}") for m in sorted(pkgutil.iter_modules(__path__), key=lambda m: m.name)]
