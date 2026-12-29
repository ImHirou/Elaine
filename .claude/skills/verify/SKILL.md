---
name: verify
description: Build and test a change in this server at the least cost in time and output - which targets to build, which tests to run while iterating, what to rerun after a failure, and the full gate before work is called done. Use before the first build or test run of any task, when a test fails, and before saying "done".
---

# Building and testing a change

A full check is minutes of wall time and, read line by line, most of a session's output. The work is to run the
smallest thing that can prove the edit wrong, read only what failed, and run everything once.

`tools/check.py` is the way in: it builds what the tests it was asked for need, runs them, and prints a line a step -
of a step that failed, only the compiler's errors or the scenarios that failed with their tracebacks and server logs.
Run it in the background and wait for it; do not start a second build or test run beside it (they share the cores:
timings go wrong, scenarios fail that would not have).

## The ladder

1. **While iterating: only what the edit can reach.**
   ```sh
   tools/check.py --unit 'Light*:Collide*'     # builds unit_tests, runs these suites (a gtest filter)
   tools/check.py -k chest -k furnace          # builds server_exe, runs the scenarios with these in their names
   tools/check.py -k chest --unit 'Container*' # both
   ```
   Pick by what was touched: a codec or a pure function has a unit suite (`tests/unit/<area>_test.cpp`); behaviour
   a client sees has scenarios (`grep -n '^def ' tests/integration/run.py` lists them - their names say what they
   cover). An edit to a comment, a doc or a skill needs no run at all.
2. **After a failure: only what failed.** `tools/check.py --failed` rebuilds and runs the scenarios that failed the
   last time (kept in `build/<preset>/integration-failed.txt`; a scenario leaves the list when it passes). Not the
   suite again - that is step 3, once.
3. **Before "done": everything, once.** `tools/check.py full` - the release and the dev build (ASan/UBSan/LSan), then
   the unit tests and every scenario on both builds, side by side. That is the gate of AGENTS.md ("Testing rules");
   `ctest --preset release` is its release half. If it fails: fix, `tools/check.py --failed` (add `--dev` if it was the dev half), then
   `full` once more only if the fix went beyond the test that failed.
   Add `--slow` when the change touches what the slow scenarios wait for (keep-alive, items expiring, smelting,
   the crowds).

## What costs what

- A release link of one binary is an LTO link of the whole program: with nothing kept from the last one 100 s for the server and
  224 for the unit tests (2026-12-26), less after an edit that reached little of it. `check.py` names its targets, and takes as
  many compilers as there is memory for; when building by hand, do too (`-j 4` on a laptop). `bench` is built only when a
  benchmark is about to be run.
- The dev preset is a second build tree: an edit is compiled twice. It links in a second or two (`ld.lld`), which makes it the
  quicker one to try a scenario on: `tools/check.py --dev -k <scenario>`, sanitizers and all.
- All scenarios, 24 at a time and the longest first (as long as they took the last time:
  `build/<preset>/integration-times.json`), forks of one process that has read them all. Their servers tick when a scenario asks
  them to (docs/testing.md), so nobody waits for the clock and everybody works: 630 s of a core on release and 1700 on dev
  (some 1740 scenarios each, 2026-12-27) - nothing else belongs on the machine while `full` runs. `run.py --costs` says what it went
  to. What every one of them pays is a server that starts, somebody who joins, and the stop: 0.06 s of a core on release, a
  quarter of a second on dev. The ones marked `heavy=True` - the worlds of terrain, `many_players` - count for three; the ones
  marked `alone=True` (the crowds of `--slow`) measure ticks and run last, by themselves.
- A client gives a silent server thirty seconds (`Client`'s timeout). It was five, and a `full` run failed two times
  in three on the dev build: the first stack with components cost the tick thread up to a second there (the table
  of every item's own components, which a server makes as it starts now), and beside thirty servers that was more
  than five. A scenario that times out now has a server that hangs.
- Comparing with vanilla: `compare.py` leaves the next run's vanilla server starting behind it, so a run of a
  part of a probe (`-k`) is 5 s where it was 25. It stops by itself after twenty idle minutes; `compare.py --stop`
  before a `full` run frees its half gigabyte.
- A scenario that fails now and then waits a number of ticks for something that is not counted in ticks (a worker, the clock, a
  slow client): make it wait for the thing. Its server's last line says what each tick began for; `run.py --clock` gives it a
  server that ticks by the clock, a hundred times a second: what fails there too is not about the ticks.
- A file of the game (one that includes `server/game.hpp`) compiles with a precompiled header (`MC_PCH`, on by default), which
  saves it five seconds; an edit of a header under `game.hpp` rebuilds that first, then every such file, some three hundred.
- Files of the game are compiled up to six at a time (`MC_UNITY`, `cmake/unity_groups.py`: those whose own names do not meet), which took
  the server's compile from nothing from 413 s to 267 (2026-12-29, four cores). An edit recompiles its group. The groups are made when
  a build directory is configured: if a file fails with a name "redefined" or "ambiguous" that is another file's, run
  `cmake --preset <preset>` again; `-DMC_UNITY=OFF` compiles each by itself.
- What LTO keeps between links (`build/<preset>/lto-cache`) is held to `MC_LTO_CACHE_ENTRIES` a binary; the directory may be deleted.
- `mcgen.py generate` rewrites only tables whose content changed; what includes them is recompiled. It takes
  7 s (it was 86: every `javap` answer is kept under `.cache/mc/<version>/javap/`, and so is what `pseudo` and
  `javap` are asked by hand - the second reading of a class costs nothing).

## Reading a failure

- **Build**: the first error is the one to read; the rest usually follow from it.
- **Scenario**: the traceback names the assertion, the server log's tail is under it. For more, run that one
  scenario in sight: `python3 tests/integration/run.py build/release/<exe> -k <name> --keep-log`.
- **A scenario that fails only beside others** (passes with `-k`, fails in the whole run) depends on timing:
  it waits a fixed time where it should wait for an event (`settle()`, `wait_log()`), or it measures ticks and
  wants `@test(alone=True)`. Fix the scenario; do not rerun until it passes.
- **Unit**: `build/release/unit_tests --gtest_filter='Suite.Name'` prints the whole of one test.

## Not this skill's

Benchmarks and anything about speed: the `perf` skill. Comparing with the vanilla server: the probes in
`tools/vanilla/` (docs/vanilla-reference.md, "The vanilla server as a reference").
