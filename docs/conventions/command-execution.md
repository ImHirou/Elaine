# How a line is carried out: runs, `/execute`, functions, and other dimensions (designed 2026-12-26)

`commands.md` says how a command is entered and what a handler may do. This file says what happens around the handler: a line that forks, a
function that runs lines, what a command came to and who is told that, and how all of it stays one thing where it reaches into dimensions
that tick on threads of their own. What is built is marked **(built)**, with its file; what was built otherwise says so, and why.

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

### The floor (built: `server/floor.hpp`, whose head has the proof that nobody waits for ever)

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

### Who may have a dimension stand still

**Whoever may run commands** (`source.level`, a gamemaster's and more: an operator, the console, a command block, a sign, a function) - and nobody else.
"A dimension that falls behind falls behind alone" is what was decided for the players (`dimensions.md`), and a line that takes the floor waits for a part
of another one's tick: with that in everybody's hand a whisper would do. So what anybody may do that reaches further goes by mail and is there a loop later:
`/msg` to a name (`Game::carry_out`: whom the name means is what the list of who is online says; `Commands::msg` and `mail_chat` do the rest), a spectator's
`teleport_to_entity` (`Note::kSeeks`). **A new command of level 0 that names somebody is entered there**; a new packet that asks another dimension for something
asks by a note.

`/tick freeze` and the hub know nothing of it. Stopping: a game that leaves its loop says it is gone before it does anything else.

### A line, with the floor (built: `server/commands/errands.cpp`; what is asked: `server/commands/errand.hpp`)

`Game::carry_out` is one command with one source. What it has another game do is **asked and answered on the spot**, a call: whom the line's selectors
name there (`NamesThere`), its part of the command (`DeedThere`: the handler on those that are there, or on the level), what the line takes from
there for everybody it is given to (`StacksThere`), what a player who is there is told (`Said`), what somebody who is there is called. So
`run_command` returns what the command came to; a command block counts it. What stays held is a line that waits for Mojang (`access.md`, "Lines
that wait"): that is seconds, and nobody may stand still for it.

- **Where the handler runs**: in every game that has somebody the command is about, in the order of the dimensions; where its level is, if that is
  nobody; and if it is about its source's own entity (`Commands::self`), where that is. A line of the eight about who may come in is about what the
  server has one of: the game that has the run does it, whatever its level.
- A command that is about targets in several dimensions is run by each game on its own ones; the game that has the run adds up, and says
  the one sentence (`Commands::feedback`, `cmd::Part`, `Game::say_parts`), in the order of the dimensions. What the line came to is the sum of
  what their handlers returned, and a success if any was one.
- **A handler waits for nobody.** What it says to who is elsewhere is put on a list (`Game::tell_elsewhere`) and said behind it.
- Every game reads the line by itself (a value may hold a stack, whose components are a thread's: `item::Patches`), and keeps the last few it
  read for others: the same line comes twice, for whom it names and for what it does to them.
- What a worker's answer has to say to somebody elsewhere (a `/locate` that was asked for from another dimension) is said where the loop comes
  to where commands are run (`Game::say_owed`): no command runs then, and the thread may be standing for another game.

### A run

`ExecutionContext`, method by method (`server/commands/run.*`): the queue, the frames, the two limits, the callbacks. A run belongs to one game, the one it began in; a
source in it may be anywhere:

- **A source** (built: `cmd::Source`) has who is told (`CommandSource`: `told`, `ear`, `listener`) apart from who it is (`getEntity`: `entity`, a handle, which names
  its dimension): `execute as` changes the second alone. It has its level, its place, its turn, its anchor, its permission level, whether it is silent,
  its callbacks. It holds nothing that is dear to copy: what its entity is called is asked where that is, when somebody is to read it
  (`Game::shown_name`) - of one that this command took away, from a list that lasts as long as the run (`gone_names_`).
- **A stage is carried out where what it asks about is**: a condition on blocks in the game of the source's level, one on an entity's data in the game that
  has the entity, a selector in every game that may have somebody. The rest - `align`, `anchored`, `positioned <pos>`, scores, storages, boss bars - needs nobody.
- **The command itself** runs in the game of its source's level. A function's lines are the run's own to queue: only what they do goes anywhere.
- **A callback** is a value, not a closure: what it writes and where, so that it can be carried out in the game that has the target.

**Read once.** A line of a function is read when a game first runs it and kept as that game's (a value may hold a stack, whose components are a
thread's: `item::Patches`). A macro's line is read again when its arguments are others than the last times (vanilla keeps eight).

### What a command came to

The int a handler returns is the command's result in vanilla: what `store result` writes, what `return run` returns. "How many it did it to" is right for
most and wrong for some - `time query`, `random value`, `data get`, `scoreboard players get` -: each is what the lambda behind `.executes` returns.
A handler that called `Invocation::fail` failed, whatever it returns.

## What the parts ask of each other

| What | Where | Whose |
|---|---|---|
| Runs, `/execute`, `/function`, `/return`, the floor | `server/commands/run.*`, `execute.cpp`, `functions.cpp`, `server/floor.*` | this file |
| What the data packs hold: functions, their tags, predicates, modifiers, loot tables | `server/packs/library.hpp` | `data-packs.md` |
| An entity's, a block's, a storage's data, read and written | `server/commands/data_access.hpp` | `commands.md`, "/data" |
| Loot tables, conditions and modifiers that are read while the server runs | `server/items/loot_table.hpp` | `mining-and-loot.md` |
| Stopwatches | `server/commands/stopwatches.hpp` | - |

## What it has to cost

A pack that ticks runs thousands of lines a tick, twenty times a second: this is a hot path, not a person typing. So: a line that was read once is run
without reading a character again and without making a string; a source that forks is copied, not built; what nobody is told is not put into words (a
silent source, a forked error); a queue keeps its memory. Vanilla on this machine is the measure (a bench of ours beside a sprint of vanilla's), by the line:
`scoreboard players add`, `execute as @e[tag=x] at @s if block ~ ~-1 ~ stone run ...`, a function of a hundred lines.

## Where this differs from vanilla

- A line that waits for Mojang is held, and what stands behind it in a function goes on (`access.md`).
- A game that hangs is left out of a run.
- Between two runs of two games there is an order, but nobody can say which: each takes the floor when it needs it, and a run that needs no floor waits for
  nobody. What both write that is the server's one - scores, storages - each write whole. A run that waits for the floor in its middle may have the
  other's done in its own dimension between two of its commands: two that want each other could not both be first.
- What the server has one of and every game a copy (a game rule, a clock) is another in the other dimensions a loop after a run set it, also for the rest
  of that run (`dimensions.md`, 4). Somebody a command sent to another dimension is in neither until then (1).
- Who runs a line and is gone (`kill @s`, then more of the same function) is nobody to a selector; vanilla has the entity in its hand still.
