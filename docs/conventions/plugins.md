# Plugins: the whole of the design (proposed 2026-12-29; nothing of it is built)

How a plugin runs in this server, what it can do, and in which order that is built - in one place. The design has four parts, each a file of its
own beside this one, and this file is what holds them together:

| Part | File | Decides |
|---|---|---|
| 1 | `plugin-runtime.md` | the engine that carries a module, and how it is put into the server |
| 2 | `plugin-border.md` | how a call and its data cross, byte for byte; asks, tells and standing answers as a mechanism; the one table |
| 3 | `plugin-surface.md` | what a plugin can ask, do and hear, measured against Bukkit, and the function of this server each lands on |
| 4 | `plugin-life.md` | how an author thinks, what is kept, work that takes long, loading and stopping, grants, limits, SDKs |

**What of it is decided** is what the user answered on the day it was written ("What the user decided"); the rest is a proposal, and "Questions
for the user" is what still waits. A name of a call, an event, a file or an option is a proposal everywhere; a rule is meant as one. Where this
file and a part disagree, the part is right about its matter and this file is to be mended.

Nothing was built, run or measured for it. Every time and every size in the four files is somebody else's, with its source, or is marked as a
guess; "What is to be measured first" says which of them the design stands on.

## What was asked, and what stood before

The user, 2026-12-29: the architecture of WebAssembly plugins and of their interface; speed and convenience first; and whatever plugin can be
built on Bukkit can be built on it. Not that such a plugin loads here - Java plugins stay out of scope (README.md) - but that it can be *written*.
(The same day the user asked that the form of a plugin be one that Modrinth supports, and took that back when it was known what it would take:
"Being published".)

What stood already (`docs/plugins.md`), and stands: plugins are WebAssembly modules; an instance of a module is a game's, on that game's thread; a
module has a memory of its own and sees none of the server's; entities and players are handles of 64 bits; a hook that nobody uses costs one bit
test; what goes wrong in a module ends its call and not the server; a plugin's command is registered like the server's own; the interface is a
legal boundary as well (`PLUGIN-EXCEPTION`).

## What the user decided

On 2026-12-29, to the questions this design put first; the words in quotes are theirs.

| | |
|---|---|
| A plugin has a thread of its own, with an instance that is no game's | **yes** ("in general yes" - with the question of what happens when threads run short: `plugin-life.md`, "If there are not enough threads") |
| A plugin's store stands behind a mutex, and does not go by mail | **yes** |
| The engine comes as its makers' binary, pinned by its hash | **yes** |
| A module may make land, on a worker - last of all | **yes** |
| The interface's table, what is generated from it and the SDKs are 0BSD, in `sdk/` of this repository; the generator is GPL | **yes** |
| Kotlin, and whatever else needs the engine's garbage collection (Java with it) | **no**: "too high a price in stability for one language" |
| What a plugin is on the disk | "the main way is `.wasm`, and `.zip` if the plugin has something more"; no site's rules bend that ("Being published") |

What followed from the sixth, and was not asked: the engine's long-term release from the start, which changes nothing until August 2028 but what
has to be mended (only Kotlin spoke for the newest one); the collector switched off; and a second look at the smaller engine, which found that its
compiled code cannot end a module that loops (`plugin-runtime.md`, "WAMR, looked at again") - so the engine stays.

## The design on one page

1. **The engine is Wasmtime**, by its C interface and its unchecked calls; nothing of ours is written in Rust. It is its makers' binary of the
   long-term release, pinned by its hash, and a library that is opened when there is a plugin and not before. A module is compiled once, by a
   worker, and kept as machine code in a file that every later start and every other server of the machine maps. Its garbage collection is off:
   what runs is Rust, C, C++, Zig, TinyGo and their like, and JavaScript by an engine of its own inside a module. (`plugin-runtime.md`)
2. **One door each way.** The server enters a module by one function, `plugin_call(handler, at)`, and what it has to say lies in a piece of the
   module's memory that the module lent it once (the inbox): no allocator of a module's is ever called. A module calls imported functions of plain
   numbers, named by an area and a word (`block.set`). (`plugin-border.md`)
3. **Three ways to hear.** What a plugin may forbid or change is *asked*, one at a time, at the place where vanilla's own code decides. What it
   only watches is *told*, in rows, at two places of a loop. What is always answered the same - nobody builds in the lobby, no creeper breaks
   blocks - is a *standing answer* that the server tests itself and that crosses nothing. With areas and rights in the filter, the plugins that
   are installed most hardly ever enter their module. (`plugin-border.md`, "Events"; `plugin-surface.md`, "The shape")
4. **Names once, numbers after.** A module names its blocks, items and packets as it starts and is given this run's numbers; a hot call takes
   numbers. Old names follow vanilla's renames, so a module outlives a Minecraft version. (`plugin-border.md`, "Names and numbers")
5. **One register says why a thing happens** (`Because`: what the game is at, who, who stands behind them, from where): set at some thirty places
   where the game takes up something new, carried by every event. No log, no protection and no anti-grief can be written without it.
   (`plugin-surface.md`, "Why: `Because`")
6. **Rights are data.** A named right is a bit of its player; a permissions plugin writes the bits, and the server's own commands ask the same
   ones. Nobody is called when a right is asked. (`plugin-surface.md`, "Rights")
7. **An author asks one question of whatever they keep: whose is it?** A dimension's (the instance's own memory), a player's (bytes the server
   keeps beside the player: they cross with them and outlive a trap and a reload), a thing's (vanilla's own place for custom data), the server's
   (the plugin's store, asked and answered in the tick). With one dimension all of it comes down to what Bukkit's authors know.
   (`plugin-life.md`, "Whose is it?")
8. **What takes long runs on a thread of the plugin's own**, in an instance that is no game's and may wait: a database, HTTP, a socket, heavy
   work. A plugin's tasks stand in a line on its one thread; two plugins never share one; and such a thread is of the lowest kind the system
   has, takes no mutex that a tick takes, and asks the hub for what is the store's. No plugin's code runs on the hub, a reactor or the workers.
   (`plugin-life.md`, "What takes long", "If there are not enough threads")
9. **What happens to the server and to no dimension** - a login, the server list, the console - is said ahead as data where that will do, and is
   else heard by one instance, the plugin's *home*; a login, which may wait for a database, on the plugin's own thread if the plugin says so.
   (`plugin-life.md`, "Home", "Who comes in")
10. **A plugin is one file, a `.wasm`**, its manifest in a custom section of the module: that is what is laid into `plugins/` (the user's word,
    2026-12-29). One that brings more than its code - a data pack with recipes, enchantments, dimensions or structures, files to read - is a
    `.zip` with the module and those in it: what a pack can say is said by a pack. The manifest is read from the module in both, so nothing can
    disagree with it. What reaches out of the game is asked for there and allowed once, by a line. (`plugin-life.md`, "Coming and going")
11. **Four wide doors and a fifth** take what is rare: a command line, tags as `/data` reads and writes them, a raw packet, a data pack, a fact
    of the jar by its name. The catalogue is for what is not rare. (`plugin-surface.md`, "Five wide doors")
12. **The interface is one table**, from which the server's side with every check, the C header, the bindings, the reference and a hostile test
    for every parameter are generated; a released row never changes. (`plugin-border.md`, "One table")

## The shape

```
 reactors (net-N)             the hub (main thread)               a game (tick-<dimension>): one a dimension
 ────────────────             ─────────────────────               ──────────────────────────────────────────
 sockets, ciphers             who is online, seats, joins         the world of its dimension, its entities, its players
 read what was said           which plugins there are, their      an instance of each plugin that is in this dimension
 ahead: the status,           modules and grants                    asks   on the spot, one at a time   ─▶ plugin_call
 who may come in              looks four times a second             tells  rows, at two places a loop   ─▶ plugin_call
        │                     whether a game hangs in a module      calls  block.set, entity.read ...   ◀─ the module
        │ a login that waits          │ mail                      beside each player: the bytes plugins keep of them
        └──────────────────────────▶ home: the instance of the lowest dimension a plugin is in

 workers (work-N)             a plugin's own thread (plug-<id>)   server::Shared
 ────────────────             ─────────────────────────────────   ──────────────
 compile a module, once       an instance that is no game's       the engine and the compiled modules: read by all
 write the stores' logs       may wait: files, HTTP, sockets      a store a plugin, behind a mutex of its own
 let go of an instance       has no world; answers by mail       the names of rights
 never enter a module         lowest kind of thread; no mutex:
                              the hub asks the store for it
```

A thing with a place is heard in the game it happens in, on its thread, in the tick it happens. Two instances never share memory; what one says
to another is mail, a loop later. That is `dimensions.md` as it stands, and the four places where this design went beyond what had been decided are
the next section.

## Where it went beyond what had been decided

Four things, each of which the user has confirmed since ("What the user decided"). What stood before, and what it would have cost to stay there:

| What | Was | Is | Without it |
|---|---|---|---|
| A thread and an instance that are no game's | "an instance is a game's ... called from no other" | a plugin's own thread, for what blocks and what is heavy; it has no world and touches nothing of a game's | files, HTTP, sockets and databases become calls of ours that answer later, each with buffers and an end of its own; protocols are read in the tick; no library that waits can be used |
| A store behind a mutex | "what a plugin wants to keep for the server it keeps through the hub's mail" | one store a plugin in `server::Shared`, a mutex each, asked and answered in the tick - the scoreboard's and the command storages' case | a balance is read from a copy a loop old, to spend is something to wait for, and an economy cannot be asked by a shop in the middle of a click |
| The engine as its makers' binary | "dependencies are system packages found by CMake" | Wasmtime's own archive of its C library, pinned by a hash in git, fetched as the jar's tables are | no system that `install.sh` knows packages the library: Rust becomes a requirement of the build, or plugins exist only where a package does |
| A module that makes land, on a worker | "never from a worker" | an instance of another kind that imports nothing but noise and numbers of a seed (rule 12 kept by what it is not handed); last of all | land is a data pack's; what has to be *computed* - mazes, planets - is not written |

AGENTS.md's rule 1 will name two kinds of mutex more (the stores, one a plugin; the table of rights' names), and its layers one more (`wasm`).

## What it costs

Measured by others, on other machines (`plugin-runtime.md`, "What a call costs"; `plugin-border.md`, "What a crossing costs"):

| | |
|---|---|
| a module calls the server | about 4 ns |
| the server enters a module | 7 to 16 ns unchecked; 115 by the checked call of the same interface, which is why it is never used |
| the check that ends a loop | 10 to 14 % of a module's own time |
| compiling | 0.05 s for 39 KB of Rust, 1.9 s for 2.4 MB of Go; once, then mapped |
| the library | 24.7 MB of code and constants that all servers of a machine share, 0.44 MB of data a process |

So **a crossing is not what has to be saved**: it is a hundredth of a block that changes (1.5 us with its light and what is told of it). What
costs is what a call is *for* - a text that is encoded, a tag that is made, a search - and whatever is done once for each viewer. To plan with:
a call 6 ns, a delivery 35, a row 5 (guesses). By those, 500 players under the plugins a server has - regions, an anti-cheat, a log, a line over
every hotbar, fifty figures, a lobby - are some 80 us of the border a tick, 0.16 % of it (`plugin-border.md`, "What a busy tick pays"). What would
make it dear is named there too: an event for each packet and viewer (9 ms a tick for each plugin, in a crowd), which is the one thing of
ProtocolLib's that is left out by name.

**A server without plugins** has no engine, no thread and no folder: a null pointer in each game, and a bit test at each ask, each tell, each
packet that comes and each that is made. **The small server** - a match of 24 in a process of its own, one dimension, a dozen plugins - has more
than today: two files read and one mapped at the start, an instance a plugin, two comparisons a loop for all timers; asleep it has nothing more.
A fleet shares one folder of plugins and one of compiled code.

## Against Bukkit

By `plugin-surface.md`, which went through the javadoc of Paper 26.4.1 and Spigot class by class, and through what people install:

- **Events**: 476 classes. 51 need nothing here (bases, second names, a plugin's own life, thirteen left out with their reason). The other 425
  are 166 events of ours - a filter by kind and `Because` say what a class of its own says there -, and there are 21 more for which Bukkit has
  none. 389 of the 425 have their place in today's code (a line ahead of a decision that is one line already), 28 want a function cut in two or
  a helper that several writers share, 8 want something the server does not have.
- **Plugins**: forty-five kinds of what is installed most. Twelve can be written in full, two in full but for worlds and land that come about
  while the server runs, twenty-eight with a gap that is named, three not (another version of the game or Bedrock: a proxy's work; a profiler
  from inside: the server's own `/perf`; backups: a script beside the server).
- **Left out by name**: Java plugins themselves; reaching into the server's memory; a player nobody plays (a figure is a mannequin, a bot is a
  client); events heard on another thread (a login and a line of chat *wait* instead); an answer to what is told in rows; an event for each
  packet and viewer.

**What the server itself lacks**, in the order `plugin-surface.md` would have it built - the first eight close sixteen of the twenty-eight gaps:
`Because` and rows of changes; areas, standing answers, rights; the login as a place to ask; boards and the tab list; channels, pings, raw
packets, resource packs in play; display entities, `interaction`, a mannequin's data, a `scale` other than 1 (vanilla's own, owed anyway);
what one player alone sees; screens that no block backs.

## Being published

Not designed for, by the user's word (2026-12-29): "the main way is `.wasm`, and `.zip` if the plugin has something more"; if a site does not
take that, it does not. What was found that day about Modrinth, so that nobody has to read it again (`plugin-life.md`, "Being published"; its
API, its rules and its published backend, none of it ours to promise): it takes `.jar`, `.zip`, `.litemod` and `.mrpack` and no bare `.wasm`;
it files every version under one of twenty-nine loaders that its team keeps, none of which fits, and a new one is asked for in public (another
platform was asked for five plugins by five authors first; a server in Rust that asked in October 2026 has had no answer); and its rules keep
out projects that are "entirely or primarily" generative AI's output, and want it disclosed where "a substantial portion" of the code is. Those
rules are about what is published *there* - a plugin, not the server it is for. A tool that wraps a module for a site that wants an archive
could be written any day, and nothing the server reads would change.

## The order to build it in

The four files each have an order for their matter; this is the one they make together. Each step leaves the server whole and the gate green,
ends in something that is tested, and a server without plugins stays what it is. The part and its step stand behind each.

0. **The prototype**, a program beside the server and no part of it: the engine's library, a module written as text, one of Rust, one of C++
   that throws and catches, and the nine numbers of `plugin-runtime.md`, "What is to be measured". On the user's machine. It decides whether the
   engine is this one. *(1: step 1)*
1. **The table and the border, without an engine**: `gen.py`, the lock (a hash until the first release), the trampolines of a dozen calls; an
   `Instance` whose memory is a `std::vector<u8>` stands in for a module, and the generated test goes through every parameter of every call with
   what hurts it, under ASan and UBSan. Beside it **`src/wasm`**: the library opened, engine, module, instance, a call each way, every kind of
   trap, compiled code kept and refused. *(2: 1; 1: 2, 3)*
2. **One plugin that says hello**: the folder, the module and its manifest, `plugin_start`, `server.hello`, the log, the stop; a module that never
   returns, in each of them, and exit code 0; no folder, no thread, the library not opened. The C header. *(4: 1; 2: 2; 1: 4, 5)*
3. **The register, and the first of everything**: `Because`; the tells `block_changed`, `spawned`, `gone`; names; `block.get`, `set`, `fill`,
   `read`, `write`; `entity.look`, `read`; `text.send`; timers, `tick`, the plugins' phase in `/perf`, `/plugin list`. *Tested: a log in a module
   names, for each of fourteen ways a block can change, who and why.* *(3: 1; 2: 3, 5; 4: 2; 1: 6)*
4. **Asks**: the list and its orders, filters, standing answers, changed fields, one inside another, a module that falls over; `block_break`, a
   hit, a use, a step; then every ask of blocks, stacks and entities whose place is there today. **From here on two modules stand in the gate**:
   the *silent* one, which hears everything and says nothing (no scenario and no probe may differ), and the *restless* one, which does the worst
   it may in every ask (it finds whoever holds something across an ask). *(2: 4; 3: 2)*
5. **Commands**: those of a manifest in every registry ahead of the packs' functions, the row a handler is given, `command.run` and kept lines.
   *(2: 6; 4: 2)*
6. **Every dimension**: an instance a game, home, `online`, `offline`, `enters`, `leaves`, a player's data that cross, messages. *With this a
   match can be written, but for its database.* *(4: 3)*
7. **Areas and rights**: the index of boxes by chunk, `unless` a right, a command's right beside its level, the tree of commands by group.
   *Tested: a protection of a hundred lines against a hand, a piston, water from outside, a hopper, TNT, an arrow.* *(3: 3)*
8. **What is kept, and options**: `plugins/<id>.json` and the command line; a player's file, a stack's, an entity's and a block entity's custom
   data, a chunk's bytes; the store in memory, then its log; stacks, tags and texts across the border. *(4: 4, 5; 2: 7; 3: 9)*
9. **The plugin's own thread**: tasks, `plugin_main`, files, sleep, HTTP, then sockets and TLS; the stop with its times; grants. *(4: 6; 1: 8)*
10. **The login, and what no dimension hears**: the status and what is said ahead of who may come in; `login` as an ask that waits, at home and
    on the plugin's thread, with the leave to come in that travels with a join; the configuration's tasks; the console. *(3: 4; 4: 7)*
11. **What players are shown**: boards, the tab list, bars, titles; channels, pings, resource packs; raw packets in, to one and to many,
    `packet_made`, the tap. *(3: 5; 2: 8)*
12. **Screens that no block backs; what one player alone sees.** *(3: 7, 8)*
13. **Between plugins**: services, a plugin's own asks; the four interfaces everybody needs, written down. *(4: 8)*
14. **While it runs**: load, reload, unload, watching the folder; the table of what an instance may leave behind, a scenario a row. The data
    pack of an archive; `--plugin-test`. *(4: 9, 10)*
15. **SkyWars, written whole as a plugin** - the match, kits, chests by a table, a border that closes in, a board, who is out watches, back to
    the lobby. What it had to do by a door is what the catalogue lacks. Then nine plugins more of other kinds; **then the interface gets its
    number 1 and the lock closes**. *(3; 2: 9, and its first question)*
16. What one kind of plugin waits for, as it is wanted: mob kinds, the helpers of the rows that want a function cut in two, bulk reads off the
    tick, hidden ores, disguises; Windows on somebody's machine. *(3: 10; 1: 7)*

Beside all of it, and waiting for none of it: **vanilla's own gaps** (display entities, `interaction`, a mannequin's data, small stands and
markers, `scale`, `server-icon.png`, `resource-pack`, `accepts-transfers`) are ordinary ports with a probe each, and eight kinds of plugin hang
on them. **The Rust SDK** grows with every step from 3 on - it is how the steps' own test plugins are pleasant to write -; scripts in JavaScript come
behind it, and TinyGo if somebody asks (`plugin-life.md`, "Languages, in order").

## What is to be measured first

All of it on the user's machine, a release build; the lists are in the four files. The design *stands* on these, and each has the result that
would change it:

| What | If it comes out otherwise |
|---|---|
| a call each way, unchecked: about 4 and 16 ns | more than 15 and 40: something is done wrong, or it is another engine - WAMR without the assumption that keeps it from ending a loop is what is tried next (`plugin-runtime.md`, 1) |
| the check for a loop: 10 to 14 % of a module's own time | more than 15 %: the watch is thought again |
| the library opened and the engine made: time, and memory that is the process's own | more than 10 ms or 5 MB: the library without a compiler, and modules compiled ahead |
| forty processes with twelve plugins each: memory by its share, time until ready | this is the user's own case; it decides what a fleet is told to do |
| exceptions thrown and caught a million times by a module of C++: what one takes, and what memory is left | if it grows: exceptions are off until the next long-term release |
| a tick beside twenty-five plugins' threads that compute on its one processor: its longest loop | if a tick waits for one of them: something it held is a lock that was overlooked |
| all of it under AddressSanitizer, with threads that enter a module and end | if the two do not live together: traps by comparisons in the `dev` build |
| the server without plugins, a crowd of 500, before and after the asks went in | anything that can be told from noise is a place where a test stands wrong |

## Questions for the user

Seven are answered ("What the user decided"). These wait; each part has them with what follows from either answer, and the recommendation stands
unless the user says otherwise.

1. **What comes behind Rust, now that it is not Kotlin - and what are the SDKs called?** *Scripts in JavaScript, then TinyGo if somebody asks*:
   a script is what Bukkit's authors can begin with on the first day, and needs no toolchain; it is slow where it computes, and most plugins do
   not. The SDKs need a public name of their own - for crates.io, npm and the pages that explain them -, since the project's stays out of the
   interface: that is the user's to give. (`plugin-life.md`, 7)
2. **Does it stay one instance a dimension?** *Yes.* Part 4 looked for a reason to ask for a change and found none: what an author would miss -
   a field that is the server's - the store and a player's data give in as many words, and one instance for all behind a lock ties the
   dimensions together where they were taken apart. (`plugin-life.md`, 3)
3. **Is a plugin a friend who errs, or an enemy?** *A friend*: the walls are real, and nobody is promised that strangers' modules may run on a
   machine that matters. (`plugin-runtime.md`, 4)
4. **Is what reaches out of the game - a network address, lines with the console's rights, raw packets, a path - off until it is allowed by a
   line?** *Yes.* (`plugin-life.md`, 5)
5. **A plugin that cannot be loaded: does the server stop, or start without it?** *Stop*: a server whose protection is missing is an open
   door. (`plugin-life.md`, 4)
6. **When a plugin that was asked falls over, does the thing happen?** *Yes, unless its subscription says that it guards.*
   (`plugin-border.md`, 4)
7. **From when on does nothing change in the interface?** *After ten real plugins have been written against it.* (`plugin-border.md`, 1)
8. **Raw packets in, though they break with each version - and no event for each packet and viewer?** *Yes to both.* (`plugin-border.md`, 2, 3)
9. **Vanilla's own gaps first?** *Yes: they can be begun today.* (`plugin-surface.md`, 3)
10. **Arenas that come and go in one server, or a process a match?** *Stay with the process.* (`plugin-surface.md`, 4)
11. Smaller ones: options in JSON as `elaine.json` is; OpenSSL's `libssl` for TLS over a plugin's socket, when sockets are built; a library of
    some 30 MB beside the server for those who use plugins; no built-in groups file yet; other versions of the game and Bedrock stay at the
    proxy; no second writer of blocks beside `Game::set_block` yet.

## What changes elsewhere

None of this is done yet: the session that wrote these files was given `docs/conventions/` to write in and nothing else, and the documents that
bind today's code are as they were. They say less than was decided, and in three places the opposite:

- `docs/plugins.md`: an instance is a game's "and called from no other" thread (a plugin's own thread has an instance too, which is no
  game's); what a plugin keeps for the whole server "goes through the server's mail" (its store, behind a mutex); which runtime carries a module
  and how a plugin is packed "is not decided" (both are). It grows by "What the user decided" above, and names the files that *are* the Plugin
  Interface when they exist (`sdk/interface/`).
- `docs/conventions/dimensions.md`, "Plugins": the same two sentences, and the rows of "Who owns what" that parts 1 and 4 write out.
- `AGENTS.md`: the threads (a plugin's own), rule 1 (the mutexes), the layers (`wasm`), "Plugins", the dependency that is no system package, a
  row for these files under "Conventions".
- `docs/status.md`, `docs/layout.md`, `tools/mcgen/site_areas.py`: as the steps are built.

Until then: where one of them and "What the user decided" disagree about plugins, the decision is the later word.

## How this was made

By five: four agents, each with a part, and a lead who set the parts, ruled where two of them met, and wrote this file. In a first round each part
was written without sight of the others; in a second each read the other three and was brought to agree with them ("Where the parts met" in each
file says what changed), and a third, short one closed what the second had left between them. Then the user's answers of the same day were worked
in: the form of a plugin, the engine's release, and everything that had been written for Kotlin. The facts of the engines, the toolchains and of
Bukkit's interface were read on 2026-12-29 where they are said to be; the server's own code was read at `872923e0b`.

What nobody looked at is listed at the end of each file. The heaviest of it: nothing was tried, on Linux or on Windows; worlds that come and
go while the server runs; signatures on plugins and how they are updated.
