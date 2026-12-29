# How a line is carried out: runs, `/execute`, functions, and other dimensions (built 2026-12-26)

`commands.md` says how a command is entered and what a handler may do. This file says what happens around the handler: a line that forks, a
function that runs lines, what a command came to and who is told that, and how all of it stays one thing where it reaches into dimensions
that tick on threads of their own.

## What vanilla does

`Commands.performCommand` reads the line and queues it into an `ExecutionContext`, which runs until its queue is empty (`runCommandQueue`):

- An entry is an action and the `Frame` it belongs to: how deep it is, who is told what the frame returned (`returnValueConsumer`), and how the
  rest of the frame is thrown away (`discard`). What an action queues goes in front of what waits, in its order.
- `BuildContexts` takes a line's stages (`ContextChain`): a stage that redirects or forks (`execute as`, `if`, `store`, `in`...) makes a new
  list of sources out of the old one; the last is the command, which runs once for each source that is left (`ExecuteCommand`). A stage may take
  the rest into its own hands (`CustomModifierExecutor`: `return run`, `execute if function`), a command too (`CustomCommandExecutor`: `function`,
  `return`, `debug function`).
- **An error in a line that has forked is said to nobody** (`handleError`), and the other sources go on.
- **What a command came to** - an int, or a failure - goes to its source's callback (`CommandResultCallback`), which is where `store` writes, a
  function's caller adds up, `return run` returns.
- Two limits: so many commands in one context (`max_command_sequence_length`, `incrementCost`), so many sources of one line
  (`max_command_forks`). A context that is begun inside another - a command that runs a command - is the same context (`CURRENT_EXECUTION_CONTEXT`).

One thread does all of it, at once: when `performCommand` returns, everything is done, in every level.

## What it is here

**A run is that context, and it is carried out whole, in the tick and at the place where it began** - also where it reaches into another
dimension. (Until this was built a line that did so was held, and answered a loop or two later: difference 5 of `dimensions.md`, and most of 4.
For one line that was bearable. A function of ten such lines would take half a second, a pack's tick function never end, and what stands
behind it would run in between.)

### The floor (`server/floor.hpp`, whose head has the proof that nobody waits for ever)

A game whose run needs another dimension **takes the floor**: one game at a time has it. It asks the games it needs to listen. Each does so at its
next safe place: it stops where it is, on its own thread, and does what it is told by the one that has the floor, and nothing else, until it is
let go. So nobody reads another game's memory, as ever: what is asked and answered goes through the rings between the two games, whole.

- **Taking it**: a word both sides may write, of who has the floor (nobody: 0). One that finds it taken waits, and **listens while it waits**: whoever
  has the floor may be about to ask for it. That is why two games that want each other never stand still. It goes round: the next in turn that waits
  is handed it.
- **Safe places** are those where a command may run anyway: behind a loop's packets - who came in this loop is there by then, and what this game's own
  players typed is done -, where the console's lines are run (`Game::listen`), between two loops (`Game::rest`: the wait for the next tick is a sleep on
  the game's bell, no longer on the clock alone, and as punctual: `Bell::sleep_until`), while it waits to be led (`await_begin`) or for the first loop
  of all, while it waits for the floor. Never inside a phase of a tick. A game that has the floor is itself at such a place: in the middle of its own
  command. **Whoever makes a game wait for something new waits by `FloorEnd::wait`**, or the others wait for it.
  A game that is *led* - frozen, stepping or sprinting - listens between two loops alone: what another game does there in loop *n* is then behind that
  loop, and goes out with *n + 1*, on every run (this file first had it at every safe place: a probe's recording would have hung on which of the two
  threads was faster).
- **Only who is needed is asked**, at the line that needs it, and keeps listening until the run is over: a run asks each game once - all it needs at
  the same moment together (`FloorEnd::reach_all`), so that it waits for the slowest and not for one after the other. A run that stays in
  its own dimension - every line of a server with one dimension, nearly all of any other - asks for nothing and costs what it costs today.
- **What belongs together waits once** (`Game::InOneGo`): the lines of a loop's packets, those of the console, a chain of command blocks. Whom the first of
  them needed stands until the last is done.
- **A call** is a function and what it is about - a struct on the caller's stack, plain things and bytes, which lies still while the caller waits
  (`FloorEnd::call`; `MailKind::kCall`, `kAnswered`: the only mail that goes from game to game directly). The one that is called may call back, or a
  third: calls lie on one another as those of one thread do, and whoever waits for an answer carries out what it is asked. It costs half a
  microsecond there and back where both have a processor (each looks for the next word for 20 us before it sleeps), five where they have not
  (measured by themselves, 2026-12-26).
- **Who does not answer**: a game that has left its loop says so in the same word that says "I listen" and is not waited for; one that hangs - it has
  not come to a safe place for ten seconds - is given up, and not asked again until it loops. What such a line would have done there is not done,
  and is said as today.
- **A dimension the server is made without** is as one that has left: `Floor::has`, `FloorEnd::is_there`. Whoever walks the dimensions to ask them asks that first.
- A game that listens has its bytes of that loop still to send: what a command writes to its players goes out with its next flush, as in any loop. So does its
  mail, and what it asked its workers for is taken in its next loop: **a run that had the floor needs one more loop of every game** (`FloorEnd::had`), where they
  do not loop by themselves - a server that sleeps because nobody is on.
- **While it stands** it takes what its workers finish, wherever it stands (`Game::take_finished`): a worker waits where a game's ring of answers is
  full, and the game it is needed for next may be the one that has the floor.
- **No mutex is held by who asks for another game**: not `Shared::Held`, not the scoreboard's. The one that is asked may want it before it comes to a safe
  place, and neither would go on.
- **Behind the wait for the floor a game's own world may be another** - somebody else's run was done in it. So a run waits between two commands and never
  within one: who writes a handler that asks another game itself (`Game::have`) looks up again what it had found.
- What it costs: the game that runs the line waits until the slowest of those it needs has come to a safe place - a part of a tick - and those stand for
  as long as the run takes. That is the price of a line that reaches further; vanilla pays it for every line. What does not reach further
  pays nothing.


**All of them at once.** What every game reads and nobody locks - the data packs, and the program's tables that these change - is changed while every game stands *in the middle of nothing*: where no line of any dimension is under way, not even one that waits for the floor (`data-packs.md`, "The switch"). That is another way to stand than the one above
(`FloorEnd::have_all_stand_by`): whoever asks for it has not the floor. Each of the others is bid to stand by, does what its loop still has to do, its lines among it, and stands at its next safe place that is no line's. It answers whoever asks for it there, and so does the one that waits: so every line comes to its end, and with it whoever began it to such a
place. When all stand by, the one that asked has the floor for the asking, and tells them what there is to tell. **What it is left to do then a game does first as it goes on** (`FloorEnd::Behind`), before it answers anybody. One game asks for this, the overworld's, and for a time that it names: then all go on, whoever has not come.

### Who may have a dimension stand still

**Whoever may run commands** (`source.level`, a gamemaster's and more: an operator, the console, a command block, a sign, a function) - and nobody else.
"A dimension that falls behind falls behind alone" is what was decided for the players (`dimensions.md`), and a line that takes the floor waits for a part
of another one's tick: with that in everybody's hand a whisper would do. So what anybody may do that reaches further goes by mail and is there a loop later:
`/msg` to a name (`Game::carry_out`: whom the name means is what the list of who is online says; `Commands::msg` and `mail_chat` do the rest), a spectator's
`teleport_to_entity` (`Note::kSeeks`). **A new command of level 0 that names somebody is entered there**; a new packet that asks another dimension for something
asks by a note.

`/tick freeze` and the hub know nothing of it. Stopping: a game that leaves its loop says it is gone before it does anything else.

### A line, with the floor (`server/commands/errands.cpp`; what is asked: `server/commands/errand.hpp`)

`Game::carry_out` is one command with one source. What it has another game do is **asked and answered on the spot**, a call: whom the line's selectors
name there (`NamesThere`), its part of the command (`DeedThere`: the handler on those that are there, or on the level), what the line takes from
there for everybody it is given to (`StacksThere`), what a player who is there is told (`Said`), what somebody who is there is called. So
`run_command` returns what the command came to; a command block counts it. What stays held is what nobody may stand still for: a line that waits for
Mojang (`access.md`, "Lines that wait"), for chunks (`/spreadplayers`), for the packs to be read (`data-packs.md`), for the places that a table's maps
lead to (`Tables::wait_for_maps`). It has answered by then - with nought, or with what it knew -, and its run goes on. **What is done of it later is its
command alone, for the source it had** (`Game::do_command`): what stood in front of it is done, it is a part of no run, and it is done where lines are
run (`Game::run`), never where a worker's answer is taken. That it was one of several goes along (`Invocation::forked`): of what is wrong with it nobody
hears later either.

- **Where the handler runs**: in every game that has somebody the command is about, in the order of the dimensions; where its level is, if that is
  nobody; and if it is about its source's own entity (`Commands::self`), where that is. A line of the eight about who may come in is about what the
  server has one of: the game that has the run does it, whatever its level.
- A command that is about targets in several dimensions is run by each game on its own ones; the game that has the run adds up, and says
  the one sentence (`Commands::feedback`, `cmd::Part`, `Game::say_parts`), in the order of the dimensions. What the line came to is the sum of
  what their handlers returned, and a success if any was one.
- **A handler waits for nobody.** What it says to who is elsewhere is put on a list (`Game::tell_elsewhere`) and said behind it.
- Every game reads the line by itself (a value may hold a stack, whose components are a thread's: `item::Patches`) and keeps it
  ("Read once"): one calls it by its name to another (`LineName`).
- What a worker's answer has to say to somebody elsewhere (a `/locate` that was asked for from another dimension) is said where the loop comes
  to where commands are run (`Game::say_owed`): no command runs then, and the thread may be standing for another game.

### A run

| File | Has |
|---|---|
| `server/commands/run_queue.hpp` | **the order**: `ExecutionContext` and everything it queues, as a template over a host - nothing of the server is in it, and the unit tests have a host of their own (`RunQueue.*`); `RunVanilla.*` holds it to vanilla's classes, written out as they stand, over lines that chance puts together |
| `server/commands/run.hpp`, `run.cpp` | the host: `Game::Run`. Who begins a run, the command at the end of a line, what a callback writes |
| `server/commands/execute.cpp`, `conditions.cpp` | the stages; what `if` and `unless` ask |
| `server/commands/whom.cpp`, `gone.hpp` | whom a selector in one of them names, in every dimension, and whose scores; who was taken out of the world while the run is under way |
| `server/commands/functions.cpp` | which functions, with what arguments, and what is said of them; `Game::run_functions`, for whoever has one run that nobody typed: the packs' `load` and `tick`, what `/schedule` put off (by their places in the library); by its name an advancement's reward, once packs bring advancements |
| `server/commands/quick.cpp` | the lines a pack has most of, where nobody hears them |
| `server/commands/kept_lines.hpp`, `macros.hpp`, `read_line.hpp` | the lines a game has read, those that are filled in, and what a command block keeps beside its command |
| `server/commands/execute_tree.cpp` | the nodes of `execute`, `function`, `return` |

**The order is vanilla's, entry for entry** - what comes behind what, what a `return` throws away, who is told, when the two limits end it - with
one thing done otherwise, which nobody can tell: a line of a function is carried out where it is come to, not queued first, as long as nothing has
to lie on what waits.

**A run has an end whatever it is told to do.** Bounds of ours: a million entries, calls, sources and callbacks at once (vanilla's ten million entries are a
gigabyte), counted as they are made and not when all are there - so a line never has more sources than that whatever `max_command_forks` says; a line has at
most 1024 stages; the names that wait to be written to (`store ... score @e`) are 64 MiB together. What a run took beyond a moment's need it gives back behind
itself (`Pool::trim`, `run::empty`). **A chain of callbacks is as long as functions have called one another** (`return run execute store ... run function
<itself>`), so nothing walks one, or lets go of one, by a call inside of a call. And **a run looks whether it is to stop**, ahead of each command and stage
(`Run::stops`, `Shared::stopping`): with `max_command_sequence_length` as high as a pack sets it a game may not come to its mail for as long as it takes, and
a server that is told to stop must: what is under way has a second from then. The log says what was not carried out to its end, and so does who typed it read; and
whoever has held a tick for ten seconds is named in the log, once. Whoever writes a loop over sources or entities inside of a stage asks `Run::enough` in it - in
a game that does something for another's run with what that one says of itself (`goes_on`), for the lines a game still has to do when it stops are carried out all
the same (`Run::last`).

**What a line asks of the packs' tables, conditions and numbers has an end too**: one purse for all of its stages and sources (`Queue::purse`,
`Run::Purse`; `mining-and-loot.md`, "What it may cost"). Whoever asks for one source after the other stops when `Run::enough` says so.

**What is wrong with a command is said behind its callback** (`ContextChain.runExecutable`: "onCommandComplete(context, false, 0)", then the throw, which
`handleError` says): `Invocation::fail` puts it by (`Fault`), the queue tells the callback, and `say_wrong` says it - unless the callback has thrown itself.

A run belongs to one game, the one it began in. A source in it may be anywhere:

- **A source** (`cmd::Source`) has who is told (`CommandSource`: `told`, `ear`, `listener`) apart from who it is (`getEntity`: `entity`, a handle, which names
  its dimension): `execute as` changes the second alone. It has its level, its place, its turn, its anchor, its permission level, whether it is silent.
  It holds nothing that is dear to copy: what its entity is called is asked where that is, when somebody is to read it
  (`Game::shown_name`). Its callback is beside it, in the run (`run::Runner`): no other game sees it.
- **Who is gone is still who runs it.** Vanilla's source has the entity in its hand, and `@s` does not ask whether that is still in a level: a marker's function
  goes on behind `kill @s`, from where it stood. Here a row that is given back is another's, so whoever leaves the world while a run is under way is
  remembered for as long as that lasts (`GoneList`: its place, turn, name, tags, team, type), and `@s` answers with it wherever it is only read: in every
  stage, in `if entity`, in what a handler reads (`Commands::entity_read`), as the holder of a score, in a text and in what is said. Whoever calls `Game::select` for
  what it only reads asks `Game::gone_self` where that found nobody. A new thing that a selector may ask is asked of one that is gone there, or it is none that is asked
  for so.
- **A stage is done for all sources of the line at once** (`Run::modify`), and what it asks is asked where it is: a condition on blocks in the game of
  the source's level (`ask_levels`), one on somebody's data or slots in the game that has them (`ask_them`), a selector in every game that may have
  somebody (`whom`), `on` where its entity is (`related`) - **one question for as many sources as stand in one dimension behind one another**. `as @e at @e` is so
  many times so many: another game is asked in lots that keep its answer to some megabytes, and for no more than the line may have; a selector that says the same
  whoever asks (`@e[tag=boss]`) is asked once for all of them; and where one is enough (`if entity`) each game stops at the first. Whose score is meant by `@a` is on the list of
  who is online, which every game has: nobody stands still for it, and who is between two games is counted (`Run::score_names`). The rest -
  `align`, `anchored`, `positioned <pos>`, scores, storages, boss bars, stopwatches - needs nobody. What is asked lies on the asker's stack or in its
  run, sources and all; the one that is asked reads and writes it there. **What a run keeps between two questions is its own game's to touch**: a game may be
  asked while its own run waits, so a function that is called for another (`..._there`) has all it needs on its stack.
- **The command** runs where its level is, or its targets are, for each source by itself, as any line does (`Game::carry_out`). One about scores is the
  run's own game's, wherever its source is (`KeptLine::of_server`).
- **A callback** (`run::Told`, `Run::Write`) is a value, not a closure: what it writes and where, carried out in the game that has the target. It is counted by
  the run's thread and used again, its strings with it: **`Write::clear` lets go of what is dear and keeps the memory**.
- **What a command begins** - a line, a function - comes behind it, in the same run (`Commands.executeCommandInContext`). Begun by another game that did
  something for this one's run, it comes back with the answer, whatever was asked (`Game::have`, `Begun`): that game may be waiting in the middle of a run of its own, and it is no part of
  that. (`/test stop` from another dimension: the function that a test's environment has for its end.)
- **What vanilla's own code throws** where nobody expects it - `store` into a score that is read-only - ends all of the run, and who began it is told
  `command.failed` (`Run::broke`).

**Read once** (`KeptLines`). A game keeps every line it has read: a function's for as long as that version of the packs is what there is - a reload makes
another, and a run that has begun goes on with its own -, a command block's and a cart's beside its command (`ReadLine`: a map has a thousand of them), any other by its
words, 256 of them; one that is more than 64 KiB once it is read is read each time. What is kept is small: names, pointers, and the values, which all
lines of the packs share that have the same words in the same kind of place (a `cmd::Value` is seven hundred bytes). What can be worked out of the words is
worked out here and not when the line runs: whom it names and what of them is read (`selectors_of`), which biomes a tag has, whether it is one of those of
`quick.cpp`. A macro's lines are read when they are filled in - and held against their contexts then, all of them behind one another
(`commands.md`, "What a line names of loot"): a line that is no command is said before one whose loot is not valid. One that
grows over two million characters is an error of the function as well (26.4: `commands.function.error.validation`), and the run goes on; eight fillings of a function are kept, as in vanilla. Of what it is called with only what it
asks for by name is brought over (`DataAccess::members`): a storage may be megabytes.

**A line that is typed waits for somebody who is on the way between two dimensions** (`dimensions.md`, "Where this differs from vanilla", 5): where the dimensions are searched - `Run::whom`, `Run::anybody`, and
`Game::carry_out` for the command at the end - and one by their name is found in none though they are online, `Packs::waits_for` puts the whole line back among those that wait, and the run goes on without a word
(`Run::put_off`). That holds only while nothing of it is done: **whatever does something before the command is run says so** (`Run::something_is_done`: `summon` does, or each try would summon again). **An argument the
list of who is online answers for is `LineSelector::listed`** (`selectors_of`): nobody is asked for it, and nobody waits for it - and whoever takes the argument adds whom the list has (`name_here`, `name_listed`,
`choose`) where the line has named nobody: a bar's players, a profile, whose scores, what a text and a message name (`records_probe -k engine_names`, with one of the two players in the nether).

**A new part of `/execute`**: a `cmd::Stage`, its node in `execute_tree.cpp`, a case of `Run::modify` - or, of a condition, of `consider` and `here` - and its steps in
`tools/vanilla/record_steps/engine.py`. A condition says three things, yes, no and wrong: neither `if` nor `unless` lets a source go on of which it is wrong.
**A command that takes the rest of its line into its own hands** (`CustomCommandExecutor`): `Registry::end` and a `run::End`. Who follows a run line by line
(`/debug function`: `commands.md`, "/debug and /perf") is a `run::Tracer`, which `Queue::trace` takes.

### What a command came to

The int a handler returns is the command's result in vanilla: what `store result` writes, what `return run` returns. "How many it did it to" is right for
most and wrong for some - `time query`, `random value`, `data get`, `scoreboard players get` -: each is what the lambda behind `.executes` returns.
A handler that called `Invocation::fail` failed, whatever it returns.

## What the parts ask of each other

| What | Where | Whose |
|---|---|---|
| Runs, `/execute`, `/function`, `/return`, the floor | "A run", above; `server/floor.*` | this file |
| What the data packs hold: functions, their tags, predicates, modifiers, loot tables | `server/packs/library.hpp` | `data-packs.md` |
| An entity's, a block's, a storage's data, read and written | `server/commands/data_access.hpp` | `commands.md`, "/data" |
| Loot tables, conditions and modifiers that are read while the server runs | `server/items/loot_table.hpp` | `mining-and-loot.md` |
| Stopwatches | `server/commands/stopwatches.hpp` | - |

## What it has to cost

A pack that ticks runs thousands of lines a tick, twenty times a second: this is a hot path, not a person typing. So: a line that was read once is run
without reading a character again and without making a string; a source that forks is copied, not built; what nobody is told is not put into words (a
silent source, a forked error); a queue keeps its memory. Vanilla on the same machine is the measure: `compare.py records_probe -k engine_speed -v` has a function run a
hundred thousand lines of a kind on either server, and reads the time of the thread that ran them. What the queue and the reader cost by themselves is `bench "run: "`,
`"macro: "`, `"kept lines"`.

Nanoseconds a line, 2026-12-27, a laptop that built two other things beside it (so the two of a row are to be compared, and not the rows with another day's):

| A line | Vanilla | Here |
|---|---|---|
| `scoreboard players add #n a 1` | 785 | 319 |
| ...`@s` | 516 | 476 |
| `execute if score ... run scoreboard players add ...` | 908 | 601 |
| `execute store result score ... run scoreboard players get ...` | 858 | 670 |
| `execute as @e[tag=many] at @s if block ~ ~-1 ~ stone run scoreboard players add ...`, for each of a hundred | 949 | 515 |
| `execute at @s if entity @e[tag=many,distance=..2] run ...` | 3,786 | 1,753 |
| `execute as @e[tag=one] run ...`, among a hundred | 6,319 | 4,626 |
| `tp @s ~ ~ ~` | 3,706 | 709 |
| `tag @s add x`, `tag @s remove x` (an hour later) | 437 | 362 |
| `function` of one line | 816 | 837 |
| ...a macro with the words it had before | 1,154 | 1,183 |
| ...a macro with others each time | 4,816 | 5,891 |

**Where vanilla is ahead is work that is left.** By `perf`: a macro that is filled in with new words is read as a line that somebody types, whose values are seven hundred bytes each and are moved about; and what any macro is
given is read anew with each call (`Run::arguments_of`). (`tag` was behind as well, 560 to 481: it made three texts that stayed empty, three hundred bytes each. **A handler makes no `Text` before it has asked `heard()`**, `Assorted::Tally`.)

## Where this differs from vanilla

- A line that waits for Mojang is held, and what stands behind it in a function goes on (`access.md`).
- A game that hangs is left out of a run.
- What is told of a score that a line writes where nobody hears it goes out as the loop ends, once, and not with every write (`records.md`, "What clients are
  told is a log").
- Between two runs of two games there is an order, but nobody can say which: each takes the floor when it needs it, and a run that needs no floor waits for
  nobody. What both write that is the server's one - scores, storages - each write whole. A run that waits for the floor in its middle may have the
  other's done in its own dimension between two of its commands: two that want each other could not both be first.
- What the server has one of and every game a copy (a game rule, a clock) is another in the other dimensions a loop after a run set it, also for the rest
  of that run (`dimensions.md`, 4). Somebody a command sent to another dimension is in neither until then (1).
- What a command does *to* who is gone - `kill @s`, then `tag @s add x` - finds nobody, and is a failure; vanilla does it to an entity that nobody will see again, and
  counts it. So does what asks of one more than is remembered: its data, whom it belongs to, what a predicate says of it.
- A name in a macro that holds a sign beyond ASCII which is no letter (`$(a–b)`) is a name here; in vanilla the function is not there (`macros.cpp`).
- What a pack's loot tables, predicates and modifiers cost one line has an end (`mining-and-loot.md`), and so has what a run may hold (above).
- A line that is held for chunks or for Mojang has come to nought where somebody asks (`execute store`), and what stands behind it goes on without it. (One whose maps lead
  somewhere is not held then: `mining-and-loot.md`, "Maps".)
