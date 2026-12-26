# Options: what the server can leave out

`elaine.json` (`docs/config.md` is its manual, for who runs a server): `server/options.hpp` has the options as fields of `Options`, a row each
in `kRows` (`options.cpp`) - by which the file is read and written and the command line understood -, and `Settings::options` is where
everything reads them: `s_.options.players.statistics`.

**What is an option.** Something that vanilla has no word for. What a game rule can do is no option (the user's rule, 2026-12-26: one place for
each setting), nor is what `server.properties` has a key for: such a key is entered in `settings.cpp`, with vanilla's name, default and meaning.

**Entering one**: a field with its default, which is vanilla's behaviour; a row in `kRows`, beside those of its group; its line in the
table of `docs/config.md` (`tools/ci/checks.sh` looks); and, in the same change, what it does. One that is read and does nothing is worse than
none. The type of the field says what it may be: a flag, a number with its ends, a text, a list of texts, one of some words.

**Off costs nothing.** Who switches something off wants the memory and the time back:

- What there is one of for it - a thread, a table, a ring, a file - is not made. Not made and then left alone: not made. (A dimension: `dimensions.md`,
  "A server without some of them".)
- What each player or each entity has for it is not there either, where that is more than some bytes.
- On a path that runs by the tick, by the packet or by the entity there is one test, of a flag that lies with what the path reads anyway
  (a `bool` of `Game`, set in its constructor), and it stands before everything else: what is only made to be handed over is not made.
- What a client would be told is said once, in the form that leaves it with nothing (an empty screen, not a broken one). Every packet that
  asks for it is still read, and answered as an unmodified client needs it answered.

Where a mechanic is in many places, look for the one all of them come through, and put the test there: `award_stat`, `Listeners::any`, `run_fluid_ticks`,
`push_entities`. Where there is none, an option would leave the thing half done, and there is none of it: **redstone has no switch.** A signal is
asked for by every block that minds one, each in hooks of its own, and what "no signal" does is no rest but another state: lamps go out and pistons draw in as
soon as something beside them changes, hoppers that a signal holds shut run empty, and nothing of that comes back when it is on again.

**Off loses nothing.** What was kept of it - a dimension's chunks, a player's statistics - stays on the disk as it was, through any number of
saves, and is there when it is switched on again. A player's file is written with the bytes it was read with.

A world that is not written (`saving.world`) and players that are not kept (`saving.players`) are the two of the whole that lose something, and say so
in the log as the server starts: `what-is-kept-on-disk.md`, "A world that is not written".

**Nothing changes while the server runs.** The options are set before the first thread is made: any thread reads them, and nobody writes.

**Tested** in both states: a scenario with `@test(options={"players.statistics": "false"})` - what is off is off, what stands beside it works,
and a world goes from on to off and on again without losing what it had -, and a unit test for what is pure.
