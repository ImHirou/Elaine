# The plugin border: how a call and its data cross (proposed 2026-12-29; nothing of it is built)

What passes between a game and an instance of a plugin's module, byte for byte. `docs/plugins.md` says what was decided before; this file decides:

- **The server enters a module by one function**, `plugin_call(handler, at) -> i32`, from the moment it has started. What it has to say lies in a
  piece of the module's memory that the module has lent it once (**the inbox**); an allocator of the module's is never called.
- **A module calls imported functions of plain numbers**, named by an area and a word (`block.set`). What is longer lies in its memory, at an offset
  it passes. An answer of unknown length is written as far as there is room, with its length: one crossing, two if it was too long.
- **Names once, numbers after.** A module names its blocks, items and packets when it starts and is given this run's numbers; hot calls take
  numbers.
- **Asks and tells.** What a plugin may forbid or change is *asked*, one at a time, where vanilla's own code decides. What it only hears is *told*,
  in rows, at two places of a loop. What is always answered the same is a *standing answer* on the server's side, and crosses nothing: its filter
  knows areas, and who has a right.
- **Every ask says who did it, why, and which player answers for it**: 40 bytes at its head (`Because`).
- **What is still to come has a ticket**, whichever of the two waits for it: a module for chunks or a file, the server for an answer to a login.
- **Many in one call** where there are many: entities by columns, blocks as a list of states and a byte a block, a packet for many encoded once.
- **Stacks are values, tags are binary NBT or SNBT, texts are words or components.** The numbers everybody asks for have typed calls.
- **What the world can do to anybody is an answer; what only a mistake can do is said in the log**; an address outside of its memory ends the
  module.
- **A released row never changes**, and records grow at their end. One table of ours makes the server's side, the header, the bindings and the docs.

The names here are proposals, the rules are not. The *catalogue* of calls and events is `plugin-surface.md`'s, the runtime `plugin-runtime.md`'s,
starting, stopping and keeping `plugin-life.md`'s; `plugins.md` has the whole in one place. What is written out in full here is one of each kind, so
that the others can be entered like it.

Words: **an ask** is an event with an answer, **a tell** one without. **A delivery** is one call of `plugin_call`. **A thing** is what the server
keeps for an instance under a number: a subscription, a command, a text, an area; one that stands for what is still to come is **a ticket**. A
**seat** is a player's slot (`entity::Seats`), the same in every dimension for as long as they are online.

## What a crossing costs, and what follows

Nothing here was measured on this server or its machines. What others published in the last six weeks (github.com: contour-terminal/isoline,
wasmerio/wasmer):

| What | ns | Of what, by whom |
|---|---|---|
| a module calls the host, and it returns | 3.8 - 4.0 | Wasmtime 50.0.3 by its C API (`wasmtime_func_new_unchecked`, epochs on), Apple M1 Max: isoline issue 416, 18 and 19 Dec 2026 |
| ...from Rust, typed | 2.9 | Wasmtime 50.0.1, Apple M5 Max: Wasmer PR 7198, Nov 2026 |
| the host calls a module, and it returns | 16.0 | Wasmtime 50.0.3, C API, *unchecked*, M1 Max: isoline PR 394, 16 Dec 2026. (7.2 on a Ryzen 9 9950X3D: `plugin-runtime.md`, "What a call costs") |
| ...from Rust, typed | 10.5 - 11.1 | Wasmtime 50.0.1, M5 Max: Wasmer PR 7198 |
| ...**C API, checked** | **115** | the same PR 394: seven times as much, for the same call |
| host, module, host: a handler that makes one call | 21 | Wasmtime 50.0.3, Ryzen 9 9950X3D: isoline issue 416, 24 Dec 2026 |
| a C++ call through a pointer, to compare | 0.9 - 1.0 | isoline issue 416 |

And what this server's own work costs, from its own docs (the developer's laptop, an i5-9300H, `release`, some of it beside other work): a block
that changes in a large `/fill`, with its light and what is told of it, 1500 to 1700 (`architecture.md`, "Commands": 32 768 in 50 - 57 ms); a
command line read 1000 to 3000, its answer put into words and encoded 3000; a styled name through the text codec 600; a chest's tag of 2.5 KiB read
2600 ("NBT and text components"); a line that was read before, `tp @s ~ ~ ~`, 709 (`command-execution.md`).

What follows, and shapes the rest of this file:

1. **A crossing is no longer what has to be saved.** It is a hundredth of a block that changes. One call for one fact about one entity is fine, and
   so is one ask for one thing that somebody did. What a call is *for* is what costs: a text that is encoded, a tag that is made, a search.
2. **Nothing is made for a module that it has not asked for.** An ask carries numbers the server has in hand; whatever has to be worked out - a
   name, a stack's tag, what an ore's experience would be - is a call, or a field that says "as ever" until somebody writes to it.
3. **Rows are for hundreds**: 500 single deliveries are 8 us, 500 rows in one are 2 or 3. That is worth having and decides nothing - so whether
   something comes singly or in rows goes by what it *means* ("Why asks do not come in rows"), and not by the few microseconds.
4. **What multiplies kills**: once for each viewer of each packet is 249 500 times a tick in a crowd of 500 (`architecture.md`, "What a tick of this
   costs"). No crossing is cheap enough for that; the forms that are affordable are under "Packets on their way out".

To plan with, until there are numbers of our own (these are guesses, a slower machine and our own part counted in): **a call 6 ns** with its checks,
**a delivery 35 ns** with the record's copy and the module's way to its handler, **a row 5 ns**. (`plugin-runtime.md` counts 8 and 20 for the two
crossings by themselves, on a machine slower still. Nothing here hangs on which of them is right.)

What the usual things then come to, by the rest of this file:

| What a plugin does all day | Crossings |
|---|---|
| what time it is; who did it, where, to which block, with what in hand; whether somebody has said no already | 0: it lies in the delivery |
| say no; double the damage; send the player somewhere else | 0: a bit, and a field written where it lies |
| is it a log, an ore, one of my own blocks | 0: a bit in its own memory |
| what it knows of a player | 0: an array of its own, by the player's seat, which is in every row |
| nobody breaks anything here but who has the right to; nobody is hungry | 0 for each time it comes up: a standing answer |
| one fact, or ten, of somebody; a word to somebody or to all; a line of a command | 1 |
| everybody about, with where they are; four thousand blocks; a house set down | 1 |

## The shape

```
 a game, on its thread                                        an instance: a memory of its own
 ─────────────────────                                        ────────────────────────────────
 where something is decided
   does anybody hear this ask? one bit - no: nothing made
   the record, on our stack ─────── copied ───────▶  the inbox: [header][row]...[what the rows point to]
                             plugin_call(handler, at) ─────▶  the handler reads the row, writes into it, answers
   ◀── the verdict ── the fields that may change: each checked, and taken over
                                                               │  its calls, meanwhile:
   Game::set_block, the entity table, a player's out(pi) ◀─────┘  block.set, entity.read, text.send ... (numbers; at, len)
 where something has happened
   a row in this loop's log ─── at two places of the loop ──▶  the same door, many rows at once
```

**What a module exports**; nothing else is ever looked for:

| Export | Needed | What |
|---|---|---|
| `memory` | yes | its one memory |
| `_initialize()` | no | what a toolchain wants run first (constructors, a runtime's start: clang's reactors, Go). Called once, ahead of everything, where it is there |
| `plugin_start() -> i32` | yes | the start, once: `server.hello`, then its names, then what it wants to hear. When that is, how long it may take and what a number that is not 0 does: `plugin-life.md` |
| `plugin_call(handler: i32, at: i32) -> i32` | yes | **everything from then on**: asks, tells, a command, its timers' hour, an answer, a message, its end |
| `plugin_main()` | no | of a plugin that has a thread to itself, if its manifest says so (`plugin-life.md`, "What takes long"): an instance that is no game's stays in there for as long as it likes. (Not `main`, which toolchains export for reasons of their own: there, "The start") |

One function and a number, not a function an event. `handler` is a number that the module chose when it subscribed, and the server only gives it
back: to C, C++, Rust and Zig it is a function's own number (its place in the module's table), so that `plugin_call` is one indirect call; to a
language whose closures are objects it is a place in a list. So one plugin may have several handlers for one ask, each with its order and its
filter; the server keeps one function an instance at hand and not eighty; and nothing depends on how a toolchain spells an export (Go and C#
each have their own way, and need it once).

**What a module imports** is nothing but the calls of the table. An import of ours that this server has not is bound all the same, and ends the
instance that calls it, with words ("Versions"); one that is nobody's stops the load and is named. (What there is for a language's own library
beside the table, of WASI and of AssemblyScript's `env`: `plugin-runtime.md`, "What a module may import".)

## Calls

**A name is two words**: `(import "block" "set" (func (param i32 i32 i32 i32 i32) (result i32)))`. The import's module is the area - `server`,
`name`, `event`, `block`, `entity`, `item`, `text`, `data`, `command`, `packet` here -, its name the call: an import is looked for by both. Neither
carries the project's name or a version. The areas are what the docs are ordered by. (Areas of *blocks*, which a filter goes by, are something else:
"Filters".)

**What is passed**

| In the table | Crosses as | Its "none" |
|---|---|---|
| a number, a flag, a set of bits, a word of ours (`kChat`) | `i32` | - |
| a number of this run's: a block, a state, an item, a packet | `i32` | -1 |
| the place of a block | three `i32` | - |
| the place of a body, an amount; a turn | `f64`; `f32` | NaN, where one may be left out |
| an entity, a player | `i64`: the handle (`entity::Handle`), good in its dimension alone, and opaque: what its bits say is the server's to change, and a seat is a field beside it. (What a player keeps from one dimension to the next is the seat and the UUID) | 0 |
| a UUID | two `i64`: its high half, its low one | both 0 |
| a string | `i32` at, `i32` len: UTF-8, with nothing behind it | at 0 |
| a list | `i32` at, `i32` n: rows as the table lays them out | at 0 |
| a record | `i32` at; its first word is its size, but of those that never grow (a box, a stack) | at 0 |
| room for an answer | `i32` out, `i32` cap | at 0: only the length is wanted |
| a thing the server keeps, a ticket | `i32` | 0 |
| (behind all others, of a call whose answer comes later) a word of the module's own | `i32`: "Tickets" | - |

- **One result at the most.** C's convention for wasm "may return at most one WebAssembly value" (tool-conventions, `BasicCABI.md`, read
  2026-12-29), and LLVM "doesn't yet support multivalue at the C ABI level" (Bytecode Alliance, 8 June 2026). What has more to say writes a record.
- **At 0 is nothing**: "a null object or function pointer has the value zero" (the same convention). An empty string is any other address, and a
  length of 0.
- **Little-endian, and no alignment is asked of an address**: the server loads and stores with `load_le` / `store_le` (`base/types.hpp`). Records
  are laid out so that each field stands at a multiple of its own size, with no hole that is not named, and each is a multiple of eight bytes long.
  A named hole is nought, both ways: nothing of the server's memory leaves in one.
- **All of what a call reads is read before anything is written into the module's memory**, so an answer may be laid over the question; and **what a
  module passes is looked at during that call and never after** - but for the inbox. So a collector that moves things has to hold an array still for
  one call.

### Whose memory it is

What the server says unasked - a record of 72 bytes and a name of twelve letters:

| Way | Crossings | Copies | The module's allocator |
|---|---|---|---|
| as parameters of the call | 1 in | 0 | not asked; but eight numbers or so, no string, and a field more is another function for ever |
| the server asks the module for room, writes, calls; the module frees | 2 in | 1 | twice, on the path of a tick (the component model's `cabi_realloc` is this) |
| a number is passed, and the module fetches what it wants | 1 in, 1 or more out | 1 | not asked. Right for what is large and seldom wanted |
| on the module's own stack, by its `__stack_pointer` | 1 in | 1 | not asked; but every toolchain has its own stack, and C's convention keeps a red zone of 128 bytes under it |
| **memory that was lent once: the inbox** | **1 in** | **1** | **never** |

The first is the cheapest, and what the last costs beside it is a copy: two or three nanoseconds for these bytes. For that it carries a string, a
list, and next year's field. What is lent is an array of the module's own. **The server never makes a module's memory larger to have a place in
it**: Go's runtime counts for itself where its memory ends, and it is not the only one (`plugin-runtime.md`, "The memory
of a module").

What the module asks for, of a length that nobody knows - the name of a player, a tag:

| Way | Crossings | |
|---|---|---|
| the server allocates in the module | 1 out, 1 in | an entry in the middle of a call, for a buffer that is free a moment later |
| ask how long, then ask for it | 2 out, every time | and what it is was made twice, or kept |
| **as much as there is room for, and how long it is** | **1 out; 2 where it did not fit** | a binding has a buffer that grows once and is used again |

So a call with an `out` returns **the length of the whole answer**, writes it if it is no longer than `cap`, and writes *nothing* if it is (half a
string is worse than none). What did not fit is kept, not made again: `server.rest(out: i32, cap: i32) -> i32` hands it over, until the instance's
next call that has an answer to keep. Rows are the one exception: as many whole rows as fit are written, and the number that there are is returned.
(SpacetimeDB's modules read their tables by the same rule - the module's buffer, and "the size of the next item" where that does not fit:
`row_iter_bsatn_advance`, docs.rs, read 2026-12-29.)

### What comes back

A call that does something returns how much it did, nought for nothing - and below nought why not. A call that is asked for a fact returns it, or
the none of its type, and `server.why` knows the reason.

| | Code | When |
|---|---|---|
| -1 | `kGone` | whom the handle names is here no more. The ordinary fate of a handle that was kept: `Store::resolve` finds nobody |
| -2 | `kElsewhere` | the handle is another dimension's (`entity::handle_dimension`) |
| -3 | `kNotThere` | the place is outside of the world, or its chunk is not loaded |
| -4 | `kRefused` | somebody said no: a plugin that was asked, or a rule of the game |
| -5 | `kNotNow` | it cannot be done in the middle of this ("What a handler may do, and where") |
| -6 | `kLater` | it is put off: it is done when this deed is over |
| -7 | `kNoSuch` | the number is -1: a name that was not found. Or a thing that is no more |
| -8 | `kWrong` | a value that is none of its kind: a word of ours that there is not, a bit nobody knows, a NaN for a place |
| -9 | `kTooMuch` | more than one call may carry, or there is no room for another |
| -10 | `kUnreadable` | a tag, a text or a line that cannot be read: `server.why` says where |
| -11 | `kNotAllowed` | it wants a grant that this plugin has not (`plugin-life.md`, "What a plugin may do, and how much") |
| -12 | `kMissing` | the call is there, and what it was for is not: it is retired, or a raw packet's body is another version's ("Versions") |

- **A stale handle is no mistake**, so it never ends anything: `entity.health` of somebody who is gone is NaN, `entity.look` is `kGone`. It can
  happen between any two lines of a handler, and code that asks first is no safer than code that reads the answer.
- **`kWrong` is a mistake, and is said**: one line in the log for each call and parameter a minute -
  "`plugin X: block.set: state is 99999, there are 37840 (in its handler of block_break)`" - and the call does nothing. It does not end the module:
  a NaN once a week should cost a line of the log and not the plugin's memory. For whoever writes a plugin, a server started for it
  (`plugins.strict`; the options are `plugin-life.md`'s) makes a trap of it, with the module's own backtrace.
- **An address that is not the module's ends the instance**: a trap, as wasm itself has for a load beyond its memory.
- `server.why(out: i32, cap: i32) -> i32` puts the last failure of the instance into words. The trampoline keeps a code and three numbers; words are
  made here alone.

### What is checked, and when

Any number a module passes is any number (`docs/for-opus.md`, 2). The table says of each parameter what it is, and from that comes its check;
whoever writes the function behind a call gets values that were looked at, and writes no check of these again.

| What | Held against | Instructions, about |
|---|---|---|
| at, len; at, n x width | the memory's length *now*, in 64 bits; and a most of the parameter's own (a name 256 bytes, a text 256 KiB, a tag 2 MiB and 512 deep) | 4 |
| a word of ours, bits | the largest there is; the bits that are known | 2 |
| a state, a block, an item | `world::state::kCount`, `world::item_count()`; of a registry that packs add to `reg::has` | 2 |
| a handle | `Store::resolve` | 15 (`dimensions.md`, "Ids and handles") |
| a block's place | nothing: any `i32` is one (`Dimension::block`, `set_block` answer air and false beyond the world) | 0 |
| a body's place | `Level.isInSpawnableBounds`, as `/summon` asks, and no NaN | 6 |
| a string | that it is UTF-8: the high bits of 32 bytes at a time, the slow way only where one is set. Once, as it comes in | 1 a 32 bytes |
| a tag, a text | `nbt::Doc::parse` with `nbt::kUntrusted`; `text::transcode`: what a client's goes through | (what it costs is the reader) |
| a count of rows, of cells | a most that is not from outside ("Limits") | 2 |

**What was checked is what is used**: a value is loaded from the module's memory once, into a local. **An address stays good for as long as the
instance is there** - its memory grows in its place, never moves and never shrinks (`plugin-runtime.md`, "The memory of a module"), so what was
within it once is within it always -, **but what lies there is the module's**, and may be another after anything that entered it. A call that sets a
thousand blocks out of a list may raise an ask at each; so it takes one row into locals, looks at those, does it, and only then goes to the next.

What the generator makes of one row (`RawValue` and `host<>` are `plugin-runtime.md`'s, "A call, both ways"; `api::` is written by hand):

```cpp
// block.set, since 1. An import is bound to it by its row: "block", "set", "iiiii:i", wasm::host<&t_block_set>
static void t_block_set(Plugin& in, wasm::RawValue* io) {          // its arguments from io[0] on, its result in io[0]
    ++in.calls[kCall_block_set];                                   // always, and no more than this: "What a busy tick pays"
    const proto::BlockPos at{io[0].i32, io[1].i32, io[2].i32};
    const u32 state = io[3].u32, how = io[4].u32;
    i32 came;
    if (UNLIKELY(state >= world::state::kCount)) came = in.no_number(kCall_block_set, 3, state);     // -1: kNoSuch; else kWrong, and said
    else if (UNLIKELY(how & ~kSetHow)) came = in.wrong(kCall_block_set, 4, how);
    else if (UNLIKELY(in.place() < Place::kDeed)) came = in.cannot_now(kCall_block_set);
    else came = api::block_set(in.game(), at, static_cast<world::BlockState>(state), how);
    io[0].i32 = came;                                              // (if an ask that this raised has ended this very instance, host<> sees to it)
}
```

## The inbox, and a delivery

`server.hello(interface: i32, data_version: i32, at: i32, len: i32) -> i32` is the first call of every start; any other ahead of it ends the start
with words. It says with which number of the interface the code was compiled and of which Minecraft its names are (5141 is 26.4.1), and lends `len`
bytes from `at` for good: static memory, a multiple of 8, 4 KiB to 1 MiB; 64 KiB is what a binding takes. What it returns is where the start's own
row lies ("What is said to one instance alone"). It is said once: another one is `kNotNow`.

**The manifest has a number of the interface too** (a section of the module: `plugin-life.md`, "The manifest"), and the two do not say the same: the
manifest's is what the plugin *needs*, `hello`'s what its code was *compiled with*, and that is how its rows lie. So the first may be the lower of
the two - of a plugin that asks `server.has` before it uses what came later -, and never the higher: then the start ends, and the log has both.
Whether a module is loaded at all goes by the manifest's, which is read before anything of the module has run; all that comes after goes by
`hello`'s. A binding writes one constant into both, unless the author says less.

A delivery is written there - header, rows, and behind them what the rows point to - and is the module's until it returns. One that comes inside of
another lies behind that one, and the place is given back as it ends: the inbox is a stack. So there is one place for whatever the server says
unasked, also while the instance is in the middle of a call of its own. A module may read all of it and write into it; what it wants to keep it
copies.

| Offset | Type | Header, 24 bytes | |
|---|---|---|---|
| 0 | u32 | `stride` | from one row to the next, a multiple of 8: as much of the row as **this server** has. A module goes by it and never by the size it was compiled with ("Versions") |
| 4 | u32 | `count` | how many rows |
| 8 | u16 | `kind` | what it is: below 16 384 an ask or a tell of the table, below 32 768 one of a plugin's own, from there on what is said to this instance alone |
| 10 | u16 | `flags` | 1: somebody ahead of this one has said no. 2: more rows of the same follow in another delivery. 4: rows were lost: there were too many, or nobody to tell. 8: of a filter that goes by an area's edge, that the step goes *into* it; without this, out of it |
| 12 | u32 | `loop` | how many loops this game has made, the low half (`Game::tick_`: `MinecraftServer.tickCount`). It goes on in a game that stands |
| 16 | i64 | `time` | **what time it is, and to know it crosses nothing**: the game's own time in ticks, which `/time query gametime` says (`Game::time_`: `Level.getGameTime`). It stands while the game stands |

**Of the two counts `time` is the one to reckon by.** Timers go by it (`plugin-life.md`, "Time"), so a cooldown does: over at `time + 100`.
`/tick freeze` stops it, and so does a server that nobody is on (`runs`, in `Game::run`); `loop` goes on, and people walk, click and type in a game
that stands, and a plugin hears them. What `loop` answers is another question - is this still the same loop? -, for what somebody looked up for this
loop alone, or who was told already. The time is each dimension's own, is kept with its world, and goes on behind a restart. It moves in the middle
of a loop, ahead of the blocks' ticks: so what comes of a packet still has the tick before, as in vanilla, and what is said where a plugin's life
has its turn has the one that begins. On a plugin's own thread, which is no game's, both are nought.

A string or a list in a row is `at`, `len` - whole addresses, so to C they are pointers. Many rows that do not fit are cut into several deliveries.
A string that does not fit what is left (a book of three hundred kilobytes) has `at` 0 and its length, and
`event.rest(field: i32, out: i32, cap: i32) -> i32` hands it over while the delivery lasts (`field`: the address where that `at` stands).

### What is said to one instance alone

An event is heard by any number of plugins, each in its order, and `event.on` says by whom. That goes for what `plugin-surface.md` lists, and of a
plugin's life for what everybody hears of: `online`, `enters`, `login`, `tick`, `packs_changed`, `stop` and their like. **From 32 768 on it is one
instance's and nobody else's**, and has no order, no filter and one handler for each kind, which `event.on` is told all the same, with the kind in
an event's place. When each comes is `plugin-life.md`'s; how it lies:

| | Its row |
|---|---|
| `start` | no call is made for it: it lies there as `hello` returns, until the start is over. `why` (the server starts; it was loaded; it stands in for one that fell over, or for an older version; it is the one on the plugin's own thread), `me` (this plugin's number in this run), the server's own number of the interface; its options, and what an older version left it: `at`, `len` each |
| `unload` | `why` |
| `wakes` | the clock in milliseconds; the game's time is in the header |
| `message`, `lost` | from where, its `tag`; `at`, `len` |
| `done` | "Tickets" |
| `called` | another plugin's call of a service: which, what method, by whom; `at`, `len` |
| `task` | for an instance on the plugin's own thread: which task; `at`, `len` |
| `command` | "A command of a plugin's" (its handler is said with the command) |

They are said in the open ("What a handler may do, and where"), but for `called`, which stands where its caller does.

### Tickets

**What is still to come is a thing like any other, and its number is a ticket** - whichever of the two it is that waits.

- **The module waits**: for chunks, for a file, for somebody's data who is not here, for a task of its own thread. The row of such a call says
  *later*, and by that it returns the ticket and has one parameter more behind all others, which the catalogue need not write: `mine: i32`, a word
  of the module's own. The answer is a delivery of the kind `done`, in a later loop and never inside of the call that asked. It has that word in it,
  so nobody has to look anything up by a ticket: to C it is the address of what was to be done then, to an `async` function which one to wake.
- **The server waits**, for the answer to an ask that can wait ("Who is asked, in which order"): the ticket stands in the ask's row, and
  `event.answer` ends it.

A ticket ends with its answer. `server.drop(ticket)` ahead of that says that nobody wants to know any more: what was begun is not called back, and
an ask goes on as if nothing had been said. How many an instance may hold is `plugin-life.md`'s number.

| Offset | Type | `done`, 32 bytes | |
|---|---|---|---|
| 0 | i32 | `ticket` | nobody's from here on |
| 4 | i32 | `mine` | the word that the call was given |
| 8 | i32 | `status` | 0: it is done. Below nought: why not, a code as every call has them |
| 12 | u32 | | nought |
| 16 | i64 | `value` | where the answer is a number, or a thing: a copied chunk |
| 24 | u32 | `at` | where it is bytes |
| 28 | u32 | `len` | |

## Names and numbers

A block state is a number of Minecraft's version - 37 840 of them in 26.4.1, and the next version puts its own in between -, and what a data pack
adds to a registry has the number this world gave it (`data-packs.md`, "Numbers"). **While the server runs none of them changes**, not even with a
`/reload`. So:

`name.find(rows: i32, n: i32) -> i32` takes all names of a module at once and writes their numbers beside them; it returns how many that had to be
there are not.

| Offset | Type | A name, 16 bytes | |
|---|---|---|---|
| 0 | u16 | `kind` | what it is a name of, a word of ours: `kBlock`, `kState`, `kItem`, `kEntityType`, `kSound`, `kAttribute`, `kEffect`, `kEnchantment`, `kDamage`, `kDimension`, `kComponent`, `kPacketOut`, `kPacketIn`, `kProperty`, `kValue`; and of what has its numbers from the plugins there are: `kRight`, `kPlugin` ... |
| 2 | u16 | `flags` | 1: it may be missing |
| 4 | u32 | `at` | the name, `minecraft:` left out or not; of a state with what is not as usual, `oak_stairs[facing=east]` (`cmd::parse_block`) |
| 8 | u32 | `len` | |
| 12 | i32 | `number` | written: this run's number, -1 for none |

A binding gathers a plugin's names while it is compiled - a list in static memory - and passes it once when the module starts: a crossing for all,
some 50 to 100 ns each. After that a name is a load from the module's own memory: `if (e.block == names[ORE].number)`.

- **Convenience is the binding's**: `Block::DIAMOND_ORE == e.block` over that load; and for a `match`, a table from numbers back to its own list,
  made once behind `name.find` (1311 blocks: 2.6 KB).
- **A name that is gone** is -1. Whether a plugin starts without one that it did not mark is `plugin-life.md`'s to say; the log names it with its
  version. Every call takes a -1 and answers `kNoSuch`, so code that goes on does nothing there, and nothing else.
- **A name that is another now is found**: it is looked up as of the version the module said (`hello`), by the renames since then - those that a
  structure of that version goes through (`nbt/upgrade`, `old-versions.md`). So `grass` of an old plugin is `short_grass`, as in an old structure.
- **Back**: `name.of(kind: i32, number: i32, out: i32, cap: i32) -> i32`; how many there are, `name.count(kind: i32) -> i32`. **Numbers never go
  into a file, a database or to another server; names do.** A binding's type for one has no way to be saved.
- **A property** is asked by numbers as well: `block.value(state, property) -> i32`, `block.with(state, property, value) -> i32`, with `kProperty`
  "facing" and `kValue` "east" found at the start (`world::property_value`, `with_property` do it by the name now, and would by a number). Nothing
  on a hot path has a string.
- **Is it one of those?** is a question of sets, and the answer is bits in the module's own memory:
  `name.set(kind: i32, at: i32, len: i32, out: i32, cap: i32) -> i32` writes a bit for each number that a tag holds (`#logs`: 164 bytes for all
  blocks). An ask names the block beside its state, so the test is a load and a shift. A `/reload` may change what a tag holds: `packs_changed` is
  said ahead of everything else in the loop in which the game took the new packs over (`Packs::take_over`), and a binding reads its sets anew.

**Why not numbers of our own that stay for ever** (`STONE = 1`, compiled into the module)? They would be the most convenient. But then every state
that crosses is turned round by a table, in each direction; the list of all names, in the order they ever came, would have to be kept in the
repository, which keeps nothing of the jar's; and a pack's entries have no place in it. **Why not a hash of the name?** It needs no list and holds
packs too - and a look into a hash table for every value that crosses, and no answer for a state with properties. One call at the start buys what
both would, and the hot path is then the server's own numbers, as they are.

What is ours - an order, an audience, a game mode, the bits of `how` - is a word of the interface with a number that is never another's, and is no
name.

## Reading many

### Entities

`entity.read(query: i32, columns: i32, out: i32, cap: i32) -> i32`: of whom, what of each, where to, how many rows there is room for. It returns how
many there are; the first `cap` of them are written. Nothing moves while a handler runs unless it moves it itself, so asking again with more room
gives the same.

| Offset | Type | Query, 80 bytes | |
|---|---|---|---|
| 0 | u32 | `size` | 80 |
| 4 | u32 | `whom` | 1 players, 2 all others (0: both), 4 spectators as well |
| 8 | u32 | `shape` | 0 everywhere; 1 whose box meets the box `a`..`b` (`Game::entities_in`); 2 who stands within `b[0]` of `a` (as `distance=..r` of a selector); 3 those of the list |
| 12 | u32 | `order` | 0 as they come; 1 the nearest to `a` first |
| 16 | f64[3] | `a` | |
| 40 | f64[3] | `b` | |
| 64 | u32 | `types_at` | a set of entity types, a bit each; 0: any |
| 68, 72 | u32 | `list_at`, `list_n` | handles, for shape 3: "how are those I know?" |
| 76 | u32 | `skip` | so many that match are passed over |

`columns` is a bit for each column wanted, and they are written in the order of the bits, **a column at a time** - what has three numbers is three
columns: each begins at `out` plus the rounded lengths of those ahead of it, `cap` x width rounded up to 8. `cap` and the bits are constants in a
binding, so every offset is one.

| Bit | Column | Each | From, and what it costs a row |
|---|---|---|---|
| 0 | handle | i64 | `Store::handle`: two loads |
| 1 | seat, -1 for who is no player | i32 | `Store::slot` |
| 2 | type | u32 | `Store::type`, widened |
| 3 | place: x, y, z, each a column | f64 x 3 | copied |
| 4 | velocity: x, y, z | f64 x 3 | copied |
| 5 | yaw, pitch | f32 x 2 | copied |
| 6 | the head's yaw | f32 | copied |
| 7 | how it is: on the ground, burns, sneaks, sprints, swims, glides, unseen, glows, rides ... | u32 of bits of ours | `Store::flags` and `shared_flags`, put into our order: three operations |
| 8 | wide, high | f32 x 2 | its box |
| 9 | health | f32 | `Store::health`: a look into `Cold` for who has one; the dearest here |
| 10 | UUID: hi, lo | u64 x 2 | copied |

These are what `entity::Columns` was made for, but the layout is the interface's: a column of ours may become another width, or two, without a
module noticing. A straight copy where the rows are all of a kind in one stretch (players are the rows `[0, players)`), a gather where they are
picked. 500 players with handle, place and turn are 20 KB: something over a microsecond, against 500 calls of 6 ns. For everybody of 20 000 mobs it
is 800 KB, and then memory is what one waits for, not the crossing.

`entity.look(who: i64, columns: i32, out: i32) -> i32` is the same for one, with room for one: five facts, one crossing. The single facts asked most
have a call of their own (`entity.health(who) -> f32`), because a line of code with one of them reads better.

### Blocks

One: `block.get(x, y, z) -> i32`, its state; `kNotThere` where no chunk is (the server's own `Dimension::block` says air). Many:
`block.read(box: i32, what: i32, out: i32, cap: i32) -> i32`, of a box of six `i32` (the least corner, the greatest, both in it). `what`: 0 states,
1 biomes, 2 light; what else is asked by the block is another number. The answer:

| Offset | Type | Cells | |
|---|---|---|---|
| 0 | u32 | `size` | of all of it |
| 4 | u32 | `states` | how many are in the list |
| 8 | u32 | `width` | 0: one state everywhere, no cells follow; 1: a byte a cell; 2: two |
| 12 | u32 | `cells` | how many: x runs fastest, then z, then y - a section's own order (`world/section.hpp`) |
| 16 | u32[states] | the list | each state once; -1: that chunk is not loaded. One may be there that no cell has |
| 16 + 4 x states, rounded up to 8 | u8 or u16 [cells] | the cells | each a place in the list |

**A list of states and an index a block, not a state a block.** It is a quarter of the bytes, and it is quicker to use: what a module asks of a
block ("is it an ore?") it asks of the list, a dozen times, and then goes over bytes. A state is a u32 in the list, so that the day there are more
than 65 535 of them changes nothing (37 840 now; the server's own two bytes end there: `world::BlockState`). A box is at most 65 536 cells, so that
two bytes always name a place in its list, and `width` 2 is the last there is.

A box that is a whole section is the case that is made fast: `world::unpack_indices` (512 `pdep`s for 4096 cells), the palette widened, done - some
5 KB and a fraction of a microsecond. Any other box is that section by section, with the lists put together. A million blocks are 16 boxes: a
quarter of a millisecond or so, where one by one they would be eight.

**Whoever else hands over many blocks hands over cells**: a chunk that was copied is a thing, and is read a section at a time (`chunk.copy`,
`chunk.cells`: `plugin-surface.md`), now, some ticks later, or on the plugin's own thread, which is given it with a task (`plugin-life.md`).

### What else is read by the thousand

A player's slots (`item.slots(kind, whose: i64, first, n, out) -> i32`: stacks of 16 bytes, `Game::Slots`), the names of a registry, the scores of
an objective, who is online: each is rows of a fixed layout into the module's memory, by the rule of `entity.read`. A list of strings is rows of
`at`, `len` with the letters behind them.

## Writing many

**Every block goes through `Game::set_block`** (AGENTS.md, rule 8), one or a million; what a call for many saves is the crossings: 6 ns of some
1600.

| Call | What |
|---|---|
| `block.set(x, y, z, state, how) -> i32` | 1: it changed, 0: it was that already |
| `block.set_many(rows: i32, n: i32, how: i32) -> i32` | rows of x, y, z, state: 16 bytes each. How many changed |
| `block.fill(box: i32, state: i32, how: i32, only: i32, only_len: i32) -> i32` | `only`: a set of blocks, a bit each: only where one of those stands |
| `block.write(box: i32, cells: i32, len: i32, how: i32) -> i32` | Cells, as `block.read` gave them; a -1 in the list leaves what is there |

`how` is 0 for the usual, and its bits take something away: 1 *still* - no neighbour hears of it, and it takes no shape beside them: it stands as it
was drawn (`kUpdateKnownShape`, `kUpdateSkipOnPlace`); 2 what a container held is not spilled (`kUpdateSkipContainer`); 4 what breaks of it drops
nothing (`kUpdateSuppressDrops`); 8 no client is told (`kUpdateUnseen`). They are words of ours: vanilla's bits are vanilla's to change. The usual
of `block.set` is a hand's (`kUpdateAll`). **The usual of the three for many is what `/fill` does** (`Commands::fill`): all are set first, and the
neighbours hear of them when the last is there (`Game::update_neighbours_on_block_set`), so that a TNT in the box is gone before the redstone beside
it could light it.

A call sets 32 768 blocks at the most: `/fill`'s own number, some 50 ms. Nobody can stop a call in its middle, so whoever has a million to set does
it in slices over ticks, by a timer.

**Entities**: `entity.push(rows, n)` for velocities, `entity.put(rows, n)` for places, rows of a handle and three `f64`: each row is what one call
of that writer does (`Game::teleport` for a player, whose client has to be told and to answer). There is no way to write a column: a position has a
grid, a flag and a tracker behind it.

**One packet to many is encoded once** (rule 5), whatever it is: every call that shows somebody something takes *to whom* as two parameters,
`whom: i32, arg: i64`:

| `whom` | `arg` | |
|---|---|---|
| 1 `kOne` | a player's handle | |
| 2 `kHere` | - | all in this dimension |
| 3 `kEverybody` | - | all of the server: the same framed bytes go to the other games by the hub, and are there a loop later (`Game::tell_everyone`) |
| 4 `kWhoSees` | an entity's handle | whoever is shown it (`Tracker::broadcast`), and itself |
| 5 `kNear` | at of x, y, z, how far: four `f64` | |
| 6 `kThose` | at in the low half, n in the high | a list of handles; who is gone is passed over |
| 7 `kWherever` | at of a UUID, 16 bytes | whoever that is, in whichever dimension: who is not here is told by way of the hub, a loop later (`Hub::say_to`, `MailKind::kFor`) |

It is framed into a buffer once and copied to each `out(pi)`, as `Game::broadcast` does. The call returns how many were told, or are to be.

## Large values

### A stack is three numbers

| Offset | Type | Stack, 16 bytes | |
|---|---|---|---|
| 0 | u32 | `item` | its number; 0 is air: no stack |
| 4 | u32 | `count` | |
| 8 | i64 | `parts` | its components, as a token; 0: it has none of its own - nearly every stack |

`item::ItemStack` is these three already: the components of every distinct stack are stored once in the game's `item::Patches`, under a number. The
token is that number with a generation above it, as an entity's handle is a slot with one. So a stack is copied, compared and put into a map in the
module like any value: **two stacks have the same components exactly when their tokens are equal** - and no bytes cross for a sword that goes from a
chest into a hand.

- **How long a token is good**: until the delivery in which it was handed out is over, and for as long after as any stack in the world has these
  components. The first half needs one thing of the store: while something is asked or a module of this game is entered, a set of components that
  nobody holds any more is not thrown away but put on a list, and goes when the outermost of these ends (`Patches::hold`, a branch in
  `Patches::drop`, which is out of line already). So handing out a token costs two loads and no count, and a module may take a stack out of a slot
  and put it into another a line later. (A row of the log that has a stack in it holds a reference until it has been told.)
- `item.keep(parts: i64) -> i32` keeps one for longer, `item.let_go(parts: i64)` ends that; what an instance has kept is let go of when it ends. An
  old token is `kGone`, never another stack's.
- **What comes back is looked at** as a stack that a line has named: `item::sanitized` (a patch says only what differs from its item) and
  `item::valid_stack`. Without a token that is two comparisons.
- **The common parts have typed calls** - a name, the damage, the level of an enchantment, the lore; `plugin-surface.md` -; every part there is goes
  through one pair: `item.part(item, parts, component, out, cap) -> i32`, its value as the tag that vanilla's codec writes (`item::value_to_nbt`),
  and `item.with(item, parts, component, at, len) -> i64`, the token with that value in it (`value_from_nbt`, `PatchBuilder`): a new token, and
  nothing that anybody holds has changed.
- **To keep a stack in a file or to send it to another dimension** it becomes a tag, `{id, count, components}`, with names in it (`item.to_tag`,
  `item.from_tag`: `item::stack_to_nbt`, `stack_from_nbt`); the data version stands beside it, and an old one is lifted (`nbt::upgrade::item`).

**Why not a handle to a stack that lies on the server's side?** Because it is an object with a life: somebody has to end it, forty-one of them for a
look into an inventory, and a plugin that forgets leaks. JNI has the same trouble and the same half of the cure - what was handed out in a call is
good until that returns. **Why not the bytes?** Most stacks have none, and those that do are compared and moved ten times for each time that they
are read.

### A tag is its bytes, or its text

Where a call takes a tag it takes either: **binary NBT in the network form** - a type, a payload, no name -, which is what `nbt::Doc` reads and what
every packet and file of the game has in it, or **SNBT**, what somebody types in a command. The first byte tells them apart: a type is 0 to 12, and
no text begins so. So `item.make(SWORD, 1, "{damage:3}")` reads as one would wish, and a program that has bytes hands on bytes. What a call
*answers* is always binary; a binding has a reader, and `data.text` prints one. The strings in it are Java's modified UTF-8, as in every NBT: NUL
and what lies beyond 65 535 are spelled otherwise, and that is the binding's to know.

### A text is words, or a component

Every call with a text has `form: i32, at: i32, len: i32`. **Form 0 is words**: UTF-8 as it is. They become a string tag and are framed - some tens
of nanoseconds, no codec -, and a client draws the old colour codes in them (`§a`: `net.minecraft.util.StringDecomposer.iterateFormatted`, read in
the jar). That is what an action bar of 500 players with every tick is made of. **Form 1 is a component**, a tag as above -
`{text:"Shop",color:"gold",click_event:{...}}` -, which goes through `text::transcode` as a client's does: half a microsecond to three. **Form 2 is
a text that is kept** (`text.keep(form, at, len) -> thing`, encoded once; `at` is then that thing), for what is said again and again. What the
server says to a module of a text - a name, a line of chat - is words, or the component where it is asked for one.

### What has no row is a tag

What the table has a row for - a place, a stack, a query, a filter - crosses as that row. **Everything else that has a shape is a tag**: the state
of a block entity or of an entity, a plugin's options, what it keeps, what a ticket brings of somebody who is not here. So a binding has one reader
and one writer for all of it. Nobody wants the whole of an entity often, and everybody something else of it: what is asked often has a column or a
call, and the rest is a path into the tag ("Somebody's data", below). What only plugins read - a message, what a service is asked - the server
carries without looking: a tag as well, or rows, of which the generator makes both sides if it is given a table for them ("One table").

### Things

What the server keeps for an instance has a number of the instance's own, an `i32` above nought: twenty bits its place, eleven a generation, so that
one that was let go of is nobody's. Subscriptions, commands, texts and lines that are kept, areas, screens, bars, a hold on a chunk and a copy of
one, tickets: all of them are numbers of this one kind. **One call ends any of them**, `server.drop(thing: i32) -> i32`, and none outlives the
plugin; what becomes of them as an instance ends is said under "Between one instance and the next". 65 536 at the most. A stack is none of them, for
it is a value.

## The wide doors

What has no call of its own is reached by one of these. They are slower than a call, and not slow.

### A command line

| Call | |
|---|---|
| `command.run(source: i32, at: i32, len: i32) -> i64` | the line, without its slash, as that source |
| `command.line(at: i32, len: i32, level: i32) -> i32` | a line that is read once: a thing |
| `command.go(line: i32, source: i32) -> i64` | ...and run |
| `command.said(out: i32, cap: i32) -> i32` | what the last line of this instance had to say, as words |

Each lands on `Game::run_command`. What comes back is what the line came to - the int that `store result` would write, any `i32` -, `INT64_MIN` if
it failed or was not run (`server.why` says which), and `INT64_MIN + 1` if that is not known yet: inside of a command's handler a line comes behind
that command, as in vanilla (`Game::Run::line`), and one that waits for Mojang or a chunk is done when it can be. A kept line is what a command
block has: its words with what was read of them beside them (`ReadLine`), looked at each time whether it is still of this tree and these packs
(`KeptLines::read`). It saves the reading, a microsecond to three; the last 256 lines are kept by their words anyway. **Behind a line that reached
into another dimension anything may have changed**: while this game waited it did what others asked of it.

| Offset | Type | Source, 64 bytes | |
|---|---|---|---|
| 0 | u32 | `size` | 64 |
| 4 | u32 | `level` | what it may, 0 to 4. **Up to 2 a plugin needs nobody's leave**, for its calls do whatever those commands do. 3 and 4 - who may come in, who is an operator, that the server stops - want the grant `console` (`plugin-life.md`); without it the line is not read, and `why` is `kNotAllowed` |
| 8 | i64 | `who` | who runs it (`@s`); 0: nobody, the server |
| 16 | f64[3] | `at` | where, if bit 0 of `flags` says so; else where `who` is, or the world's spawn |
| 40 | f32[2] | `turn` | likewise, bit 1 |
| 48 | u32 | `flags` | 4: nobody is told anything (`Source::silent`); 8: it is kept for `command.said` (a `cmd::Listener`, as RCON has one) |
| 52 | u32 | | nought |
| 56 | i64 | `rights` | whose rights are asked beside the level (`plugin-surface.md`, "Rights"): a player's handle - with their level it is as if they had typed the line -, or 0: nobody's. Without the grant they open nothing that begins at level 3 |

**A plugin's commands stand in its manifest** (`plugin-life.md`, "The manifest"), each a line as `Registry::add` takes it
(`"kit <name:word> [<who:players>]"`) with the right it asks for: a data pack's functions are read against the tree of commands before there is any
instance, and one with a word in it that nobody knows is no function. They are in every game's registry ahead of that, and as an instance starts it
says who hears one: `command.on(at: i32, len: i32, handler: i32) -> i32`, by the line as it stands there.

`command.add(at: i32, len: i32, level: i32, right: i32, handler: i32) -> i32`, a thing, is for what is known only as it runs - what an operator made
up for a menu. It is put off while a run is under way ("What a handler may do, and where"), and no function finds such a command before the next
`/reload`. Whoever adds one adds it in each game, for each has a tree of its own. `right` is a number of `kRight`, or -1: may somebody run it, then
their bit for it says so, and where nobody has set one, everybody may from `level` on.

The function that is registered is one for all of them (`cmd::Handler`), and its `user` says whose command it is and which: the plugin's, and not an
instance's, so whoever types one between two instances is told to try again, and nobody's tree of commands is sent anew. What it delivers is under
"Worked examples".

### Somebody's data

`data.read(of: i32, arg: i64, path: i32, path_len: i32, out: i32, cap: i32) -> i32` is `/data get` without the text: of an entity (its handle), a
block (its place, packed as vanilla packs one), a storage (its name: at and length in the two halves), what the path names, as a tag
(`Game::DataAccess::read`). `data.number(of, arg, path, path_len) -> f64` is the same where that is a number: no tag crosses. `data.merge`,
`data.set`, `data.remove` are `/data merge`, `modify ... set value`, `remove` (`DataAccess::change`, `nbt::Edit`), and refuse a player, as those do.
An entity is written out as a tag for each such question (some microseconds), so what is read of many with every tick wants a column.

### Raw packets, out and in

`packet.send(whom: i32, arg: i64, id: i32, at: i32, len: i32) -> i32`: a body as that version of the game has it, framed once (`proto::frame_raw`)
and copied to each. The number comes from its name (`kPacketOut`, "set_entity_data"). Nothing in it is looked at: a client that cannot read it
throws its player out, and that is the plugin's doing. A client is told of an entity that is nobody's by a number that is nobody's:
`packet.ids(n: i32) -> i32` gives a stretch of those, far above any slot's.

`packet_in` is an ask for each packet of a player that comes, ahead of `Game::on_packet` (in `Game::take_packet`), for the packets named in its
filter: the body as it came, inflated. The answer may be no - it is as if it had never come -, or another body; but of what the server keeps an
account of, a keep-alive or the answer to a teleport, neither is taken (the catalogue says of which). What is not named costs a bit test.

**Raw packets are outside of what this interface promises**, and want the grant `packets`. Their names mostly stay and their bodies do not: a plugin
that sends or reads one says in its manifest for which protocols it was written (`protocols`; the server's own is `server.protocol() -> i32`, 779),
and a server of another refuses it that door and not the rest.

### Packets on their way out

"Let me see what is sent to whom, and change it" is asked for by plugins that disguise, hide or colour somebody for one player and not for another.
As an event for each packet and viewer - a crowd of 500 is 249 500 of those a tick - it would be 9 ms a tick for each plugin that hears it: a sixth
of all there is. And it would undo rule 5, by which all those are two copies a player. So **there is no such event**, and three forms that can be
paid for (the second and the third hand over raw packets, and want their grant):

1. **What a player is shown is said, not caught**: that this entity is not shown to that player, or is shown there with another name, is a fact the
   tracker goes by (`Tracker::shown_to` is where it would stand). A call, once; `plugin-surface.md` has the list. A disguise, a name in another
   colour, a player who is hidden from some are this.
2. **`packet_made`: an ask for each packet as it is made, once for all who will be sent it**, of the kinds that the filter names; the body may be
   another or none, for everybody alike. It stands in `proto/frame.hpp`, between a packet's encoding and the end of its frame - `try_write_packet`,
   `frame_raw`, `frame_stored`: every packet of a game but a chunk's and its light's (`world/chunk_codec.cpp`) -, behind one word of the thread's
   own that is null where nobody asked. In the crowd that is 500 a tick and not a quarter of a million. The place is shut (below): the handler
   answers, and does nothing else.
3. **A tap on one player's line**, who is *watched* then: `packet.tap(who: i64, ids: i32, handler: i32) -> i32`. Wherever a player's bytes of a loop
   are posted - `Game::flush`, and where somebody leaves - those of a player who has one are gone through first, frame by frame: a length, a number,
   a bit test. Those of the kinds that were named come to the module in rows of 32 bytes - `who`, `seat`, `id`, `at`, `len`, and a word that the
   handler writes: 0 it goes, 1 it does not, 2 it goes as `at` and `len` say now. What nobody taps is not looked at. Of 500 players in a crowd, all
   tapped, it is 249 500 frames to step over, 2 ns each: half a millisecond, a hundredth of the tick, and only for who wants it. (A frame that was
   deflated does not say what it is: `frame_compress` notes it, while somebody taps.)

## Events

**An ask** is raised where a decision is made and before anything is done: the answer may be no, and the fields that the table marks may be written
to. One ask, one delivery, on the spot. Not every one can be refused: that somebody leaves, that a chunk goes is asked as well, because a handler
has to act while it is still there, and the table says that a no is not taken. (The catalogue writes the two `block_break?` and `leaves!`, and a
tell `block_changed=`. Which of the three a thing is, is said there.)

**A tell** is a row: what has happened, with what it was at that moment, for a module that only wants to know. Rows are written into one log of the
game in the order things happened, and handed over at two places of a loop. A module is told what it subscribed to, in that order; neighbours in it
that are of one kind come as one delivery.

**A standing answer** is an ask's answer given in advance:
`event.say(event: i32, order: i32, verdict: i32, filter: i32, field: i32, value: i64) -> i32`, a thing. "Nobody breaks anything in these claims but
who has the right to", "nobody is hungry": `verdict` 1 is no, 2 is yes. 4 is a field instead: what lies at `field` in the ask's row is `value` from
there on (its bits), as if a handler had written it - of a chunk that goes, that it is not written. It stands in the same list as the handlers, in
its order, and is a few comparisons where it applies. A lobby is a dozen of these and no handler.

**What is asked on a thread that enters no module** - a login, the server list: the reactors' - has the same two forms. It is *said ahead as data*,
which a reactor reads as it reads its `Door`: the status, and a standing answer to `login` with the words that are read (`door.say`: "the match has
begun"). Or it is an ask that can wait, and goes to the one instance that hears what no dimension does: the plugin's home, or the one on its own
thread (`plugin-life.md`, "Home" and "Who comes in"). How one lies is under "Worked examples", 9.

| | An ask | A tell | A standing answer |
|---|---|---|---|
| Bukkit's | a `Cancellable` event | a handler at MONITOR; an event that cannot be cancelled | a handler of one line, `event.setCancelled(true)` |
| When | before, on the spot | after, at two places of the loop | before |
| May say no, may change it | yes | no | says no, or yes |
| How many at once | one | all there are | - |
| Costs | a delivery each | a row each, a delivery for each stretch | 4 ns; over an area 5 to 20 |

**Why asks do not come in rows.** A row is handed over later than the thing it tells of, and what lies between has been done: a move that is undone
at the end of the packets has already cost its fall, its step was heard, and the player's next packet was read at a place that is none. So what may
be refused is asked before it is done. A tap is the one exception, and shows the rule: the bytes lie there until the flush, and nothing hangs on
them.

### Who did it, and why: `Because`

**The row of every ask of the table begins with this, and that of every tell that is marked so**, which is each that tells of a deed. What it means,
and where it is set, is `plugin-surface.md`'s ("Why: `Because`"): one register in each game, written where the game takes up something new and put
back behind it. How it lies:

| Offset | Type | The head of a row, 40 bytes | |
|---|---|---|---|
| 0 | i64 | `who` | at whose turn it happens: the player whose packet it was, the mob, what flies; 0: nobody's |
| 8 | i64 | `behind` | who stands behind that one: who shot, who lit it, whose wolf it is; 0: nobody |
| 16 | i64 | `from` | the block it came out of - the piston, the fire that spreads -, packed as vanilla packs one (`proto::pack_block_pos`); the least `i64`, which is no place of any world: none |
| 24 | u16 | `what` | what the game was at, a word of ours: a packet, a command, a fluid, an explosion, a spawn ... |
| 26 | u16 | `plugin` | by whose call: the number of that plugin (its own it has from `start`); 0: no plugin's |
| 28 | u32 | `detail` | which of that `what`: which packet, which kind of blast, which reason of a spawn |
| 32 | i32 | `seat` | **of the player who answers for it**: of `who`, if that is one, else of `behind`; -1: no player does |
| 36 | u32 | `type` | what `who` is: an entity type; -1: nobody |

- The first 32 bytes are the register as it stands, one load and one store. The two behind them are worked out as the row is made, for nobody can
  ask that later: when a tell is read the creeper is gone, and what it was with it.
- **`seat` is whose right counts** ("Whose right it is", there), worked out once: a handler that looks its owner up in an array and a filter that
  goes by a right cannot come to different answers. It is also the seat of who did it, wherever a player did.
- **What it costs**, guessed like the rest: 3 ns for an ask that somebody hears and for a row that is told, 1 more for each who is handed it,
  nothing where nobody listens. A row of `block_changed` - the head, the place, what was there, what is there now - is 64 bytes, a line of cache.
- Rows without it begin with `who` too, where there is one: a step that is told, a command.

### Who is asked, in which order

`event.on(event: i32, order: i32, flags: i32, handler: i32, filter: i32) -> i32`, a thing; `event.refine(thing, filter)` puts another filter in its
place; `server.drop` ends it. What only home hears is subscribed to in every instance, for the same code runs in each, and comes to that one.

- **Six orders, 0 to 5**, which every author of a Bukkit plugin knows: 0 is asked first and 4 last, so 4 has the last word; 5 looks at what came of
  it, and what it answers is not taken. ("Event call is critical and must have the final say", HIGHEST; "purely for monitoring the outcome",
  MONITOR: the Javadoc of `EventPriority`, Paper 26.1.2.) Within one order: the plugins as they were loaded, and of one plugin its subscriptions as
  they were made. The list of an event is kept sorted; the order costs nothing when it is walked, and one crossing for each subscription that is
  come to.
- **Flags**: 1 *not if it was refused* (`ignoreCancelled`): then it is not entered at all. 2 *nested*, and 4 *guards*: below. 8 *in full*: the table
  marks what is dear to make - what stood in a box before it was filled (`blocks_changed`) -, and only who says this is given it.
- **`hears(ask)` is a bit of the game**, in a line of cache with those of all others: `if (UNLIKELY(hears(ask::kBlockBreak)))` is what an ask costs
  a server where nobody listens. Nothing is put together ahead of it - `Listeners::any` (`server/game_events.hpp`) is the pattern -, and a tell that
  nobody hears is not written.

What an ask does, whole (`Plugins`, `Sub` and the rest are proposals; `passes` and `take` are generated):

```cpp
template <class E> bool Plugins::asks(E& e, bool no) {            // `no`: vanilla would refuse. False: it is refused
    const item::Patches::Hold held(item::patches());
    Around around(*this, e);                                      // the areas its place lies in: looked for once, when a filter first asks
    for (const Sub& s : subs_[E::kKind]) {                        // by order, then as they came; who subscribes meanwhile comes in behind this
        if (no && (s.flags & kNotIfRefused)) continue;
        if (s.filter && !passes(*s.filter, e, around)) continue;
        const bool own = e.plugin == s.plugin;                    // it is this very plugin's doing
        if (!s.in) {                                              // a standing answer - a no, a yes, a field -, or the no that a guard left behind
            if (!own) no = s.standing(e, no);
            continue;
        }
        if (s.in->entered() && !(s.flags & kNested)) { ++s.in->passed_by; continue; }
        if (!s.in->ready()) { no |= !own && (s.flags & kGuards) != 0; continue; }
        if (deep_ == kMostDeep) { no |= (s.flags & kGuards) != 0; continue; }
        const u32 said = s.in->hand(s.handler, E::kKind, e, no);  // the row into the inbox, plugin_call, the inbox given back
        if (said & kFailed) { no |= (s.flags & kGuards) != 0; continue; }
        if (s.order == kLooks) continue;                          // 5: what it answers is not taken
        if (said & kChanged) e.take(*s.in);                       // the fields that may change, each through its check
        if (said & (kNo | kYes)) no = (said & kNo) != 0;
    }
    return !no;
}
```

The record is a struct on the stack of whoever asks, laid out as it will lie in the inbox: what is copied is the struct, and nothing is turned into
anything. (Its strings are views beside it, copied behind the row.)

**Where vanilla would refuse and a plugin may allow, the ask begins with a no** (`asks(e, true)`), and a yes takes it back - of a login, reason by
reason ("Worked examples", 9) -; the header's flag says so to each.

**A call raises no ask of the deed that it is itself, and every ask of what follows from it.** `block.set` breaks nothing and places nothing in
anybody's name, and is asked about by nobody; the sand that falls of it is. What does something *as* somebody or *to* somebody raises what that
raises: `player.break` is a `block_break`, `entity.put` of a player a `teleport`. The reference says it with each call. (Its own handlers are not
asked: "One inside another".)

**Some asks can wait**: a login, the configuration, a ping, a line of chat, what to suggest behind a half-typed command - the table says which, and
for how long. To one of those a handler may answer 16, *later*: its row has a `ticket` ("Tickets"), and
`event.answer(ticket: i32, verdict: i32, row: i32) -> i32` ends that out of whatever delivery comes when the database has spoken. `row` is the ask's
row again, which the handler copied, with the fields that the answer changes; what in it still points into the inbox counts as unchanged, for other
things lie there by now; 0: nothing is changed. Who stands behind it in the order is asked then, and not before: so what one has said the next one
sees, as ever, and the last word is the last. When its time is over it is as if nothing had been said, or no by one that *guards*. Nothing stands
still meanwhile: who logs in waits as for the player's file. What is in the middle of a deed cannot wait.

**A plugin's own asks**, which other plugins hear, are the same machine: `event.own(name) -> i32` gives a number for a name (`shop:sold`) in this
run, `event.raise(event, at, len) -> i32` asks whoever subscribed and returns the verdict. The row is bytes that the two have agreed on; the server
carries them, one copy each way, and they have no head and no filter. (Of one who is asked by name and answers with a value, a *service*,
`plugin-life.md` has the rest.)

### Filters

A filter is copied from the module once, and asked of the record ahead of the copy: a border that is not crossed for what a plugin would only throw
away. **It says what keeps something hot from crossing for many plugins, and what a standing answer cannot do without**, which has no code to look
twice. Everything else is a handler's: every so many ticks, once for this pair, once for this place are a bit in its own memory.

| Offset | Type | Filter, 64 bytes | |
|---|---|---|---|
| 0 | u32 | `size` | 64 |
| 4 | u32 | `goes_by` | which of these count, and all that count have to hold: 1 the box, 2 the area, 4 `of`, 8 `by`, 16 the seats, 32 `who`; 64 *another block*: of a step, one that ends in another block than it began in; 128 *over the edge*: of a step, one that goes into the area (or box) or out of it; 256 `unless` |
| 8, 20 | i32[3] | `lo`, `hi` | where it happens; both corners are in it |
| 32 | i64 | `who` | whose doing it is, or to whom it is done |
| 40 | u32 | `of_at` | a bit for each number of what the event is named for: a block, an item, an entity type, a packet, a kind of damage (the table says which) |
| 44 | u32 | `by_at` | a bit for each entity type: of who does it, or of who stands behind that one. A ghast's fireball is a ghast's |
| 48 | u32 | `seats_at` | a bit for each seat there is (`server.seats() -> i32`, the same for as long as the server runs): "those in my arena" |
| 52 | i32 | `area` | where it happens, as any number of boxes: a thing (`area.new`, `area.add`: `plugin-surface.md`). 0: any area of this plugin's; *over the edge* is then a step that ends in other ones than it began in, as from one claim into the next |
| 56 | i32 | `unless` | a number of `kRight`: it does not concern who has that right - whoever `seat` in the row's head is. What nobody answers for it does concern |
| 60 | u32 | `flags` | 1: the seats are those it is *not* about. 2: the area, or the box, is where it is *not* about |

A set has no length: it is as long as what it is a set of has numbers (`name.count`), and that many bytes have to be the module's. Every condition
is a comparison or two.

**An area is not a list that is walked.** A place's boxes are found by the chunk it lies in: one look into a flat table, in which nearly every chunk
has nothing; else the few boxes that touch that chunk, six comparisons each. That is done once for an ask, however many subscriptions go by an area,
and gives those it lies in. So ten thousand claims are ten thousand boxes and one subscription, and what happens outside of them all costs one load.
Which claim it is a handler asks `area.at`. An area counts as it is at that moment, not as it was when somebody subscribed.

**A deed with several places** - a blast, a tree, what a piston moves, the halves of a door - is held against box, area and `of` by each of them, or
a protection has holes. Which places a deed has, and which of the two it is, `plugin-surface.md` lists for each ask ("Standing answers, over areas
and rights"):

- **In part: as if each place were an ask of its own, all put into one delivery.** Each passes the filter or does not. The row has a list of those
  that do, each with a word `stays`: 0 if somebody ahead has said no to it, and who subscribed *not if it was refused* is handed only the others. A
  no or a yes, standing or a handler's, is for all that it was handed; for one alone a handler writes that one's `stays`. What stays in the end is
  done, in the order it had, and be it nothing. So a list never grows here, and nothing has to be looked for in it: a place comes back where it lay.
- **Whole**: one place that passes is enough for the subscription to be asked, its row lists them all, and a no refuses the deed.

By whom it is, whose right counts, the seats are asked of the deed, once.

### The answer, and a changed field

What the handler returns is bits: **1 no. 2 yes** - it takes back the no of one ahead of it, as `setCancelled(false)` does. **4 changed**: look at
the fields again. 0 is "nothing to say". **8 failed**: the binding caught what the handler threw, and `server.fault(at, len)` has said it. 16
*later*, of an ask that can wait. What a handler of a tell returns nobody reads.

**A field is changed where it lies**: `e->damage *= 2; return CHANGED;`. The server takes back those fields alone that the table marks, holds each
against its type as it would a parameter, and has the next handler read them so; one that is `kWrong` stays as it was and is said. A string that may
be changed may point anywhere in the module's memory when it comes back, and so may **a list of what comes of a deed** - the stacks that fall, who
reads a line -: its `at` and `n` are fields like any, and what lies there is the list from then on. (A list of what the deed is made *of* is the one
above.) Setters would be a crossing for each field, and getters another; and what nobody changed is not looked at.

### What a handler may do, and where

A handler is a piece of the server's own code for as long as it runs: it may change the world, and what it changes is changed. That is only safe
where the server holds nothing over it. So each ask has a **place**, each call says what it needs, and the trampoline compares two small numbers:

| Place | Where | What may be called |
|---|---|---|
| open | the two places of tells; what is said to one instance alone; `tick` and its like; an ask that came by mail, as a login does; a command's handler | everything. But in a command's handler a line comes behind that command, and the tree of commands stays as it is until the run is over: a line that was read views the names of the tree's nodes (`Registry::node_name`), so `command.add` and the end of one are put off |
| in a deed | nearly every ask: a hit, a block, a click, a step | what reads; what changes blocks, entities, stacks and texts by their writers. What wants the open - a command line, a deed in a player's name (`Game::destroy_block`), another dimension - answers `kLater` and is done when nothing is under way any more: behind the packet that is being read, or at the next of the two places. What comes of it is told nobody |
| shut | where a packet is made; where a menu works its result out; where a chunk or an entity is written out (its own data may be written there): the catalogue names each | what reads. Anything else is `kNotNow` |
| no game's | the plugin's own thread | what the table marks for it, none of which knows a world: `plugin-life.md`, "What takes long". Anything else is not there ("Versions") |

Whoever puts an ask into the server keeps four rules, and `docs/for-opus.md` ("What a call may have moved") says why:

1. It stands behind vanilla's own refusals and ahead of the first thing that is done; and a no goes the way that vanilla's refusal goes there.
   (`Game::destroy_block` answers false, and `destroy_and_ack` tells the client the block again, which it had taken away on its side.)
2. **Nothing is held across it.** No row but by its handle, no reference into `chests_` or `gadgets_`, no span of `scratch_`, `text_scratch_` or
   `mined_`, no loop over a list that a handler may change. What was read is read again. (A player's row alone stays where it is: who is put out
   leaves as the loop ends, `Game::let_go`.)
3. `hears` is asked first, and the record is made of what is in hand.
4. The table's row names the function and the method of vanilla's it stands in.

What a plugin does is nobody's packet: `Game::acting_` and who pays are put aside for as long, as they are for a command (`Game::run_command`,
`Game::ForAnother`), so that a plugin's hundred sounds are not counted against the player whose click it heard.

### One inside another

A handler sets a block; that raises an ask; another plugin hears it, and does something that raises another.

- **An instance that is in the middle of a call is not asked.** It is what somebody else does inside of its own doing, or its own doing itself: a
  plugin that sends a player away need not be asked whether it may. (Paper has the same for one case: the way back of a move that was cancelled
  raises no event.) It hears of it afterwards all the same, for the tells of a loop come when nobody is entered, and say whose doing each was. This
  is what keeps a handler that hurts whom it hears being hurt from calling itself without end, and what lets a Rust binding give a handler `&mut` of
  the plugin's state. To be passed by is no failure: *guards* does not count here.
- **Its standing answers do not hold against its own calls**, and hold against everybody else's: the head of a row says by whose call it is. Who
  keeps everybody from digging in the arena may dig there.
- **`nested` says: ask me even then** (flag 2) - of a plugin that guards something and would rather be entered twice than passed by. How often one
  was passed by is counted and shown.
- **Eight deep** in one game - asks, plugins' own asks and calls of a service counted together -, or sooner if the thread's stack is running out
  (`plugin-runtime.md`, "The stack"), and then nobody is asked any more: one that *guards* counts as a no, a service that is called is `kTooMuch`,
  and the log says so once. That is no failure, and ends nothing.
- **The order of what a block sets off stays vanilla's.** `block.set` in a handler stores its block at once and puts what follows from it where
  `Game::set_block` puts it: if no chain is under way it runs, whole, before the call returns; if one is - the ask came out of the middle of it - it
  goes into `update_added_` and has its turn behind the step that is being done, depth first, as if the block that was asked about had done it
  itself (`Game::add_update`). A handler is a hook of a block for that moment, and no other order comes of it. An ask about a change that waits in
  that queue is raised where the queue comes to it (`Game::run_next`), for what stands there then.

### Tells: when, and how many

The two places are **behind the packets** of a loop, where the views have followed and commands may run (`Game::run`, by its `listen()`), and
**behind the block entities**, ahead of `tracker_.tell` - so what a plugin does about what it hears there is shown to everybody in the same tick.
What happens later in a loop is told at the first place of the next. (Between the two, behind the packs' own functions, is the place of what a
plugin's life brings: messages, answers, its timers, `tick`: `plugin-life.md`, "Where in a loop".)

The log is one buffer of the game that keeps its capacity: of each row its kind, its length, the row as it will lie in an inbox, its strings. An
instance goes through it once at each place, passes over what it does not hear, and is handed each stretch of one kind by a copy. A row is written
only if somebody hears its kind; 65 536 a loop, and then the flag "rows were lost".

**What is many in one deed is one row**: a `/fill`, a `block.write`, a blast tell of themselves with a box and a number (`blocks_changed`), and not
of each block. What stood there goes along for who subscribed *in full*, as cells of that box, with a -1 for each block that this deed did not
change: some 33 KB of a `/fill` of 32 768 blocks, where a row a block would be two megabytes. So a log that wants the world back as it was hands
those cells to `block.write`, as they are. What the inbox has no room for, `event.rest` hands over.

### A module that falls over

A trap in a handler - a panic, a load beyond its memory, no end in sight - ends that instance and nothing else. What it is to the engine is
`plugin-runtime.md`'s ("What goes wrong in a module"), what comes in its place `plugin-life.md`'s ("When something goes wrong"). On the border:

- What was asked goes on as if this one had said nothing - or as if it had said no, if the subscription says that it *guards* something (flag 4).
  The table says for which asks a binding says so unless it is told otherwise: `login`, for who listens at the door is there to keep somebody out.
- What the handler had done by its calls stays done, each of them whole. There is no way back, as there is none in Bukkit.
- **It is not entered again.** ("It is straight up UB to re-enter after a trap if the module was compiled by LLVM": bjorn3, Wasmtime issue 10995, 10
  June 2025.) If it stood in the middle of another call further out, that one ends as well when control comes back to it: no line of it runs in
  between.
- **Its standing answers, and what it guards, hold until the next instance is ready**: the next section.

A binding for a language with exceptions catches them at `plugin_call` and answers 8: the instance lives on. Rust, as it is installed, has none in
wasm32, so there a panic is this trap.

### Between one instance and the next

Behind one that trapped comes another, a loop later as a rule (`plugin-life.md`, "When something goes wrong"); behind an old version comes a new
one; and a start that answered *later* takes its time. In that time nothing may be open that was guarded. So **what a plugin has in a game hangs on
the plugin, and its instance only fills it**:

1. **A game has an entry for each plugin in it**, for as long as the plugin is there: its number, its module, its instance or none, and what the
   last instance left. A standing answer, a command's `user` and a row's `plugin` name the entry and never the instance. Beside every thing stands
   which instance made it, a number that goes up with each.
2. **As an instance ends**, there and then and ahead of whoever is asked next, its things are gone through once. What is nothing without it goes:
   its handlers (they are passed by, and leave the list when no ask is under way), its tickets, a tap, a screen of its own. **A subscription that
   *guards* becomes a standing no where it stands**, with its filter and its place in the order: a field of it is written and nothing is moved, for
   an ask may be in the middle of that very list. All else stays as it is and is the entry's from then on: standing answers, the areas they go by,
   what is shown.
3. **The next one starts beside that.** What it says and makes in its start counts at once. What it subscribes to does not reach it until it is
   ready: an ask passes it by, as a no where it guards. So for that time a thing may be said twice, which does no harm: a no, a yes, a field are the
   same said twice, and where the two differ the new one stands behind the old in the same order and has the last word. Neither holds against the
   plugin's own calls, so a start may clear the arena that is guarded.
4. **As it is ready** - its start answered 0, or it called `plugin.ready` -, all that has an older number goes, in one step and in the open, where
   no ask is under way. Ahead of that step there are both, behind it there is the new one alone, and at no moment neither.
5. **One that never got ready leaves nothing.** If it traps in its start its own things go, and those of the last that was ready hold on: so there
   are never more than two instances' things, whatever falls over how often.

They go when the plugin goes. Of one that has given up, what it said ahead and what it guarded holds until somebody reloads it or takes it out.
(What becomes of each kind of thing: `plugin-surface.md`, "What goes when the plugin goes", and `plugin-life.md`, "While it runs". The list of who
hears a login is the hub's, and goes by entries of the same kind.)

**An ask that can wait waits for the next instance**, while its time lasts: nobody is turned away at the door for the one loop in which nobody stood
there. The ask in which the instance fell over has been answered, and is not asked again. What is told in between is told to nobody, and the first
rows that the next one is handed have the flag "rows were lost".

## Versions

**The interface has one number**, which goes up when anything is added to it. A row of the table says since when it is there. Until the first is
released it is no number but a hash of all rows with the highest bit set, and a module that was built of other rows is refused.

- **Never changes, once it is released**: a call's name, its parameters, its result, what it does; the number of an event, a code, a word, a bit, a
  column; the offset, type and meaning of a field. What has to be otherwise gets a new name, and the old one stays beside it.
- **Grows**: records, at their end alone. Going in, a record says its size: the server takes as many bytes as it knows, a field that is not there is
  nought, and nought means "as before"; bytes beyond what it knows have to be nought as well, or it is `kWrong` - the module wants something that
  this server has not. (Linux grows its calls so: `Documentation/process/adding-syscalls`.) Coming out, `stride` says the size: an old module steps
  over what it does not know, a new one on an old server sees that the row ends before its field, and has the default. Lists of words grow too: **a
  module has to take a number it does not know** as "something else".
- **What a module was built with** it says in `hello`, **what it needs** in its manifest ("The inbox, and a delivery"). The second says whether it
  is loaded; the first is used for the names, and for what is said when something is missing. The server does not behave otherwise for an old
  module: that would be two servers to test.
- **Is it there?** `server.has(area, area_len, name, name_len) -> i32`: since when, or 0. A module may import what the server has not: that is bound
  all the same, to one function that ends the instance which calls it -
  "`plugin X calls light.at, which this server has not: its interface is 12, and the plugin was built with 14`" -, and `has` says whether to go near
  it. (`event.on` answers `kNoSuch` for an event of that kind.) So one build runs on an older server too, and does there what can be done there. A
  call that is good in a game alone is likewise not there on the plugin's own thread.
- **Retired** is a call that nothing can be done behind any more, because the game has no such thing now: it stays, answers its none, and the docs
  say since when and what to use. A name, a number and a bit that are retired are never given again.

What this does *not* promise is in three places: the numbers of a run (names are for that), what is in a raw packet, and what is in a tag - which is
Minecraft's.

## One table

**Rows of our own, in Python**, in `sdk/interface/` - `calls_<area>.py`, `events.py`, `records.py`, `words.py` -, beside the SDKs that are made with
them, so that one commit changes the interface and every binding of it. The generator is `tools/plugin/gen.py`, which needs nothing but Python, as
`mcgen` does. Nothing in the rows is of the jar's, so they are in git, and what is made of them is made by the build. **The rows are 0BSD, like
everything that is written out of them; the generator is the server's, and GPL** (`plugin-life.md`, "Licences"): nobody's binding is to be in doubt,
whether our tool made it from the rows or somebody else's. (The user's to confirm: question 5.)

```python
call("block.set", since=1, needs=DEED, where=GAME, long=False,
     takes=[place("at"), state("state"), bits("how", "SetHow")],
     gives=count("1: it changed. 0: it was that already."), may_say=[NOT_THERE, NO_SUCH, REFUSED],
     lands="Game::set_block", costs="a block that changes, and what it sets off: from 1.5 us",
     says="Sets one block, as a hand would.")

ask("block_break", since=1, place=DEED, stands="Game::destroy_block, behind action_restricted (ServerPlayerGameMode.destroyBlock)",
    fields=[because("the player"), word("mode", "GameMode"), place("at"), state("state"), block("block"), parts("parts"), item("item"),
            changes(word("drops", "Drops")),
            changes(i32("experience", "what it gives; -1: as ever")),
            changes(stacks("stacks", "what falls, if `drops` says that these do"))],
    filter=dict(of="block", places=ONE),
    says="A player is about to break a block.")
```

A parameter's type (`state`, `place`) is a row as well: its wasm type, its check, its none, how each language names it. Of a call `where` says
whether it is good in a game, on a plugin's own thread, or on both; `later`, that its answer comes by a ticket ("Tickets"); `long`, that it may take
a millisecond or more, as `block.fill` does: then its trampoline looks at the clock, and that time is not counted against the module
(`plugin-runtime.md`, "One that does not return"). From the rows `gen.py` makes:

| | |
|---|---|
| the server's side | the trampolines with every check, the list that imports are bound by, the records as C++ structs with their offsets asserted, `passes(filter, record)` for each event, and the declarations of what is left to write: `api::block_set(Game&, proto::BlockPos, world::BlockState, u32)`. One that nobody wrote does not link |
| `plugin.h` | the C header: every call with its `import_module` and `import_name`, every record, every word. No library; the other languages can begin here |
| the bindings' lower half | Rust, Zig, AssemblyScript, Go, C#: which of them, and what stands on it, is `plugin-life.md`'s |
| names and thunks, for scripts | every call and event by its name, with its parameters and a function that fills them from a script's values: below |
| what a manifest has of it | the rows for commands and rights, with the names and types that the calls have: the server's reader, and what an SDK writes there |
| the reference | a page an area: what `says`, `may_say`, `costs`, since when. **This page and the header are the documented Plugin Interface of `PLUGIN-EXCEPTION`** |
| a test | for every parameter of every call the numbers that hurt it ("The order to build it in", 1) |
| a trace | every crossing by its name with its values, for whoever writes a plugin (`plugins.trace`: `plugin-life.md` has the options) |

A table of another's - a service that several plugins offer, what two of them send each other - has the same form, and `gen.py` makes both its
sides.

**No call hands a module this table as it runs.** A module calls what it imported when it was built, so a name that it learned from the server would
be the name of something it cannot call. A plugin that runs scripts is built with all of it: the names and thunks above are compiled into that one
plugin, which looks a script's `block.set(...)` up among them once and calls it from then on, checked by the same rows as everybody's.

**The lock** is `sdk/interface.lock`, in git: a line for every released row with its shape. A build whose rows do not agree with it stops. That is
what makes "never changes" more than a sentence; `src/proto/gen/v779.sha256` does the same for the tables.

```
call block.set 1 (i32 i32 i32 i32 i32) i32 deed game
ask  block_break=1 1 deed 96: 0 because, 40 u32 mode, 44 i32x3 at, 56 u32 state, 60 u32 block, 64 i64 parts, 72 u32 item,
     76 u32 drops*, 80 i32 experience*, 88 list(stack) stacks*
```

**Why not WIT and the component model.** They would bring bindings for several languages that we do not have to write. But strings and lists are
handed over by an allocator that every component has to export (`cabi_realloc`); what async has brought into the present implementation "adds
roughly 3.5x overhead even on purely synchronous call paths" between components, and is to be mended later; and the convention is about to change -
a lazy one comes as an option in a 0.3.x and is to be the default with 1.0, which is not there (all three: Bytecode Alliance, "The Road to Component
Model 1.0", 8 June 2026). The one thing we promise is that the bytes stay. And half of what a row says here - which field may be written to, what a
filter goes by, in which place it stands, what it costs - has no word there. If the component model has settled one day, a WIT file is one more
thing that `gen.py` can write. (What a component costs from C, where there is no unchecked way: `plugin-runtime.md`, "Shortcuts that were looked
at".)

**Why not a schema language for the records** (FlatBuffers, Cap'n Proto): they are for data whose shape the reader does not know. These are some
dozens of structs that grow at the end.

## Worked examples

Costs are crossings, bytes copied, allocations, and what is looked at; the nanoseconds are the guesses of the beginning.

### 1. One fact: `entity.health(who: i64) -> f32`

- Checked: the handle, by `Store::resolve`. Gone, elsewhere, or a thing that does not live: NaN.
- Lands on `Store::health(row)`: what was kept of it (`Cold`), or what its type is made with.
- 1 out, 0 bytes, 0 allocations; three or four cache lines. 6 ns when they are near.

### 2. Everybody about: 16 blocks round a place, players, with where they are

```c
mc_query q = { sizeof q, MC_PLAYERS, MC_BALL, MC_NEAREST_FIRST, { x, y, z }, { 16 } };
int n = mc_entity_read(&q, MC_COL_HANDLE | MC_COL_SEAT | MC_COL_PLACE, buf, 64);     // buf: 64 x (8 + 4 + 24) = 2304 bytes
```

- Written: `i64 handle[64]` at 0, `i32 seat[64]` at 512, `f64 x[64]` at 768, `y` at 1280, `z` at 1792; the first `min(n, 64)` rows of each.
- Checked: the query's size, its words, no NaN in `a` and `b`; `out` for the whole 2304 bytes; `cap` at most 65 536. `types_at` for as many bytes as
  there are types.
- Lands on: for players a pass over `x`, `y`, `z` of the rows `[0, players)`, four at a time; for others the grids that `Game::entities_in` looks
  into.
- 1 out; 80 bytes read, 36 a row written; 0 allocations (the rows found are a member that keeps its capacity). About half a microsecond with 500
  players online.

### 3. A box of blocks: `block.fill`

```c
mc_block_fill(&(mc_box){ { 0, 64, 0 }, { 31, 95, 31 } }, air, MC_STILL, stones, sizeof stones);
```

- Checked: the box - each edge at least 1 long, the product in 64 bits and at most 32 768, asked of the factors first -, the state, the bits, the
  set for as many bytes as there are blocks. A place whose chunk is not loaded is passed over; none that is: `kNotThere`.
- Lands on `Game::set_block` for each, then `Game::update_neighbours_on_block_set` for each unless it is *still*. Who hears of blocks that change is
  told of one deed with a box (`blocks_changed`), and of each block that this sets off around it (`block_changed`).
- 1 out; 24 bytes and the set (164) read; what remembers the changed places is a member. The crossing is 6 ns of 50 ms.

### 4. A word to somebody: `text.send(whom: i32, arg: i64, form: i32, at: i32, len: i32, where: i32) -> i32`

- `where`: 0 the chat, 1 over the hotbar.
- Checked: the words, UTF-8, at most 256 KiB; the audience.
- Lands on what `Game::system_message` and `broadcast_system` do: one string tag into a buffer of the plugins' own (never `text_scratch_`: a handler
  may stand in the middle of something that uses it), one frame, a copy to each who has not hidden the chat.
- To one, 40 letters: 1 out, 40 bytes read, some 100 written, 0 allocations: 50 ns or so. To 500: 25 KB copied, a microsecond or two. As a component
  it is `nbt::Doc` and `text::transcode` once more: 0.6 to 3 us, once, for however many.

### 5. A command of a plugin's: `"pay <who:player> <amount:int(1)>"`

The one trampoline has the `cmd::Invocation`, and lays everything the line says into the inbox - the module declared the line, so it knows the
order:

| Offset | Type | A command's row, 80 bytes, then its arguments | |
|---|---|---|---|
| 0 | i64 | `who` | who runs it; 0: nobody - the console, a function without one |
| 8 | u32 | `seat` | -1 if it is no player |
| 12 | u32 | `level` | what it may |
| 16 | f64[3] | `at` | where "here" is |
| 40 | f32[2] | `turn` | |
| 48 | u32 | `line_at` | the line as it was typed |
| 52 | u32 | `line_len` | |
| 56 | u32 | `flags` | 1: somebody hears what it says (`Invocation::heard`): no need to put it into words otherwise |
| 60 | u32 | `args` | how many follow, in the order of the line that was registered |
| 64 | u32 | `args_at` | where they lie |
| 68 | u32 | | nought |
| 72 | i64 | `rights` | whose rights stand beside the level: those of who typed the line, whatever `/execute as` has made of `who` since; 0: nobody's - of the console, a command block, a function the level is all there is |

| Offset | Type | An argument, 24 bytes | |
|---|---|---|---|
| 0 | u16 | `type` | a word of ours for its `cmd::Type` |
| 2 | u16 | `flags` | 1: it was given. 2: it is a tag of them (`#logs`) |
| 4 | u32 | `len` | |
| 8 | u32 | `at` | words, a tag; a place as three `i32` or three `f64`, worked out from where the source stands; a stack |
| 12 | u32 | | nought |
| 16 | i64 | `value` | a number, a flag, which of `(a\|b\|c)`, a state, a number of a registry, a handle; a `double` by its bits |

- **One player or entity is a handle already**: whom a selector means is asked before the handler is (`Commands::one_player`, with vanilla's words
  where that is nobody or too many). Of `players` and `entities` it is asked by the handler: `command.whom(argument, out, cap) -> i32`, handles.
  What is dear is not worked out for a handler that refuses at once.
- What it answers is the int that vanilla's `.executes` returns. `command.say(form, at, len, to_operators)` is `Invocation::success`,
  `command.fail(form, at, len)` is `fail`.
- The right that the line itself asks for has been looked at: whoever may not run it was told so, and does not see it in the tree of commands. For a
  finer one inside (`pay.others`) the handler asks with `rights` (`right.may`: `plugin-surface.md`).
- A line about people in several dimensions is run in each of them, by the instance there and for those who are there, as every command is
  (`commands.md`): `whom` names those alone.
- 1 in; 80 bytes, 24 an argument, and the words copied; 0 allocations of ours. A line that somebody typed was read for a microsecond or two before
  this.

### 6. An ask: `block_break`

| Offset | Type | Row, 96 bytes | |
|---|---|---|---|
| 0 | 40 bytes | the head | `who` is the player and `seat` theirs, `what` a packet; `plugin`, if one has a player break it |
| 40 | u32 | `mode` | the player's game mode: 0 survival, 1 creative ... |
| 44 | i32[3] | `at` | |
| 56 | u32 | `state` | |
| 60 | u32 | `block` | whose state that is: for sets and names |
| 64 | i64 | `parts` | the components of what is in the hand... |
| 72 | u32 | `item` | ...and what it is |
| 76 | u32 | `drops` | **may be changed**: 0 nothing falls out, 1 what does as ever, 2 those of the list |
| 80 | i32 | `experience` | **may be changed**: -1 is "as ever", and what that is nobody has worked out |
| 84 | u32 | | nought |
| 88 | u32 | `stacks_at` | **may be changed**: a list of stacks, wherever the handler has them |
| 92 | u32 | `stacks_n` | **may be changed** |

In the server (`src/server/blocks/mining.cpp`), where `ServerPlayerGameMode.destroyBlock` has said all it has against it:

```cpp
    if (action_restricted(pi, pos)) return false;
    Falls falls;                                           // what falls out of it, and what it gives: as ever, until somebody says otherwise
    if (UNLIKELY(hears(ask::kBlockBreak))) {
        ask::BlockBreak e{.head = head_of(pi), .mode = ..., .at = pos, .state = state, ...};
        if (!asks(e, false)) return false;                 // the way of every refusal here: its client is told the block again
        if (ents_.flags[pi] & flag::kGone) return false;   // dead, or sent to another dimension meanwhile (a player's row stays where it is)
        if (state_for_client(pos) != state) return false;  // somebody has made it another block meanwhile
        falls = Falls{e};
    }
```

- Checked of what comes back: `drops` as the word it is, `experience` -1 to 32 767 (more is `kWrong`), a list by its length, its range and each
  stack in it (copied out at once, for the next handler may be handed another); nothing else is looked at.
- For each subscription that its filter lets through: 1 in; 120 bytes written, 16 read; 0 allocations. 35 ns, and 4 for a standing answer. A handler
  that would ask has mostly been told already: who, where, what, with what in hand, whose doing it is.

### 7. Steps: `player_move`, asked and told

As an ask it stands in `Game::on_move` behind `moved_too_quickly` and ahead of the body's own move, for each packet that names a place or a turn:
nothing has been done of it there but the turn, and a no goes the way of who was too quick - turned back, `resend_position`, and what the client
says of its place is stale until it has answered. With `another block` in the filter it is one packet in four of a player who sprints (5.6 blocks a
second, 20 packets), and none of one who stands and looks about; *over the edge* of an area it is one in thousands, and the header says which way.
Players who are to stand still are one standing no, with their seats in the filter.

As a tell (`player_moved`) it is one row for each player who moved in this loop, however many packets that were, written when the last packet was
read. It has no head, for five hundred times it would say the same:

| Told, 72 bytes | Asked, 112 bytes | Type | | |
|---|---|---|---|---|
| 0 | 0: the head | i64 | `who` | |
| 8 | | i32 | `seat` | |
| 12 | 40 | u32 | `flags` | 1 the place, 2 the turn is another; 4 on the ground; 8 another block; 16 another chunk |
| 16 | 48 | f64[3] | `from` | where the loop began; of the ask, where the player is |
| 40 | 72 | f64[3] | `to` | of the ask: **may be changed** |
| 64 | 96 | f32[2] | `turn` | of the ask: from there |
| | 104 | f32[2] | `turn_to` | of the ask alone: **may be changed** |

- 500 who all move: 1 in, 36 KB written once into the log and once into each inbox that hears it, 0 allocations: 4 or 5 us for the first plugin and
  2 for each more. As asks without a filter: 500 in, 18 us each plugin; with `another block`, 125 in, 5 us.

### 8. A raw packet that comes: `packet_in`

| Offset | Type | Row, 56 bytes, then the body | |
|---|---|---|---|
| 0 | 40 bytes | the head | |
| 40 | u32 | `id` | a number of `kPacketIn` |
| 44 | u32 | `at` | **may be changed**: the body behind the number |
| 48 | u32 | `len` | **may be changed** |
| 52 | u32 | | nought |

- A bit for each of the 69 kinds: whoever names `use_item_on` is not entered for the ten thousand steps a second of 500 players.
- 1 in; 80 bytes and the body copied (30 of a step); a body that came back is copied into a buffer of ours, for the record lies in the reactor's
  ring until `drain` pops it.

### 9. An ask that can wait: `login`

It has all that an ask can have. It begins with a no where the server's own door says one; its answer may come later; its subscription *guards*
unless it says otherwise; and it is heard at home, or on the plugin's own thread if the manifest says so (`plugin-life.md`, "Who comes in", where
its way there and back is). It stands in `Prelogin::finish_login`, where `may_come_in` judges and refuses in one today
(`PlayerList.canPlayerLogin`), and for this is cut in two.

| Offset | Type | Row, 128 bytes, then what it points to | |
|---|---|---|---|
| 0 | 40 bytes | the head | nobody's yet: no `who`, `seat` -1; `what` is the hub |
| 40 | i32 | `ticket` | for an answer that comes later |
| 44 | u32 | `refused` | what the door has against them, a bit each, all that there is: 1 banned, 2 not on the whitelist, 4 from an address that is banned, 8 the server is full; 0: nothing. **May be changed**: who answers yes takes away the bits that the yes is for |
| 48 | i64[2] | `uuid` | **may be changed**, where nobody vouches for it |
| 64 | u32 | `name_at` | what they are called: the name stays the one that they came with |
| 68 | u32 | `name_len` | |
| 72 | u32 | `host_at` | the address that was typed to come here |
| 76 | u32 | `host_len` | |
| 80 | u32 | `address_at` | from where they come: at 0 without the grant `addresses` |
| 84 | u32 | `address_len` | |
| 88 | u32 | `vouched` | who says that it is them: 0 nobody, 1 Mojang, 2 the proxy |
| 92 | i32 | `dimension` | **may be changed**: where they begin, a number of `kDimension`; -1, as it comes: where their file says |
| 96 | i32 | `form` | **may be changed**, with the next two: the words that they read if it is a no, as every call takes a text |
| 100 | u32 | `words_at` | at 0, as it comes: the door's own, or the game's |
| 104 | u32 | `words_len` | |
| 108 | u32 | | nought |
| 112 | u32 | `props_at` | **may be changed**: what their profile has, the skin among it (`textures`). Rows of 24 bytes: `at`, `len` of a name, of its value, of its signature |
| 116 | u32 | `props_n` | **may be changed** |
| 120 | u32 | `with_at` | **may be changed**: first values of what this plugin keeps of them, theirs from the first tick on. Rows of 16 bytes: the key (`player.key`), `at`, `len`, nought |
| 124 | u32 | `with_n` | 0, as it comes to each plugin: a key is nobody's but its own. **May be changed** |

What is looked at of an answer; a field that does not hold stays as it was, and is said:

- **`refused`**: only bits that were there may go, and to take one away wants the grant `console`. While one is left the door's no stands, whatever
  the verdict was: so a friend whom a plugin lets in past a full server is not let in past a ban with the same word. *Full* goes only while one of
  the seats is free that a manifest asked for (`seats`). What was taken away goes along with the join, for the lists are asked again behind it
  (`Hub::on_join`, `Hub::route`, `Hub::keep_access`).
- **`uuid`**: another one only where `vouched` is 0. Who they are then is whom the lists are asked about from there on.
- **`dimension`**: one that this server has.
- **The words**: a text like any other, and only looked at if it is a no.
- **`props`**: sixteen at the most, a name of 64 letters, a value of 32 767, a signature of 1024: a client reads no others, and one too many would
  close the connection of everybody who is shown this player (`ByteBufCodecs.GAME_PROFILE_PROPERTIES`: the bounds stand in `forwarding.cpp`, for
  what a proxy brings).
- **`with`**: keys of this plugin's own, each once; 64 KiB for all, as for whatever a plugin keeps of a player. The bytes are copied there and then,
  and what several plugins wrote is put together.

A handler that answers at once writes into the row, as any. One that has to ask first copies the row and answers 16; when it knows it hands the copy
to `event.answer`, with the fields that it means changed. To C that is a struct on a heap; to a binding `async fn login(who: Login) -> Verdict`.

- 1 in for each plugin that hears it, one after the other. 152 bytes written, and some sixty of name and addresses; with a skin one or two
  kilobytes.
- At home it waits for the overworld's next loop, 25 ms in the middle, for each game that it goes to; on the plugin's own thread for nothing but the
  task that is being done. All together have ten seconds.

### And a module, whole, without a binding

```c
#include "plugin.h"
enum { ORE, DEEP_ORE, MAY_BUILD, NAMES };
static mc_name names[NAMES] = { { MC_BLOCK, 0, MC_STR("diamond_ore"), -1 }, { MC_BLOCK, 0, MC_STR("deepslate_diamond_ore"), -1 },
                                { MC_RIGHT, 0, MC_STR("spawn.build"), -1 } };                        // (declared in the manifest)
static _Alignas(8) unsigned char inbox[64 << 10];

static int on_break(void *row) {
    mc_block_break *e = row;
    if (e->block == names[ORE].number || e->block == names[DEEP_ORE].number)
        mc_text_send(MC_ONE, e->who, MC_WORDS, MC_STR("\u00a7bDiamonds!"), MC_OVER_HOTBAR);
    return 0;
}
MC_EXPORT int plugin_call(int handler, mc_delivery *d) { return ((int (*)(void *))handler)(d + 1); }
MC_EXPORT int plugin_start(void) {
    mc_server_hello(MC_INTERFACE, MC_DATA_VERSION, inbox, sizeof inbox);
    if (mc_name_find(names, NAMES)) return 1;
    mc_event_on(MC_ASK_BLOCK_BREAK, 2, MC_NOT_IF_REFUSED, (int)on_break, 0);
    mc_filter spawn = { sizeof spawn, MC_BY_BOX | MC_UNLESS, { -16, -64, -16 }, { 15, 319, 15 }, .unless = names[MAY_BUILD].number };
    mc_event_say(MC_ASK_BLOCK_BREAK, 0, MC_NO, &spawn, 0, 0);               // nobody digs at the spawn but who may
    return 0;
}
```

That is all of it, C with nothing underneath. What a binding makes of it is `plugin-life.md`'s to say; nothing here keeps it from being as short as
this:

```rust
#[ask(block_break, not_if_refused)]
fn on_break(&mut self, e: &mut BlockBreak) {
    if self.ores.contains(e.block) { e.who.hotbar("§bDiamonds!"); }
}
```

## The functions behind the calls

What `gen.py` declares and somebody writes: static functions of a struct in `Game`, as the server's own commands are (`Game::Commands`), a file an
area in `src/server/plugins/`. For all of them:

- What comes in was looked at: a state is a state, a place is a number, an entity is a row that is good until something is made or taken away. The
  function does the deed by the **one writer** that the area's file in this directory names, or reads.
- It has buffers of the plugins' own. `scratch_`, `text_scratch_`, `mined_` and whatever else a game uses in passing belong to whoever is in the
  middle of something - who may be the one that asked.
- What it puts into the module's memory it puts there last, behind anything that may have entered a module.
- It allocates nothing where nothing is kept: what a call needs in passing is a member that keeps its capacity. It writes no log but for what is
  wrong.
- A deed is whole or not at all. What cannot be done is refused ahead of its first step.

## What a busy tick pays

500 players in one dimension, all of them on their feet, and plugins as a server has them. With 6 ns a call, 35 a delivery, 5 a row:

| Plugin | In a tick | us |
|---|---|---|
| regions that somebody guards, looked up by the module itself: with an area in the filter it hears only what happens in one | asks: 25 blocks broken or placed, 50 uses, 25 hits, 140 steps into another block; two calls in each | 11 |
| one that looks for cheats | `packet_in` of the four `move_player_*` and what hits and uses: 560 | 21 |
| a log of who did what | 150 rows in 30 stretches | 2 |
| a line over the hotbar, another one for each player with every tick | 500 texts of 40 letters | 28 |
| 50 figures that turn to who is near, every other tick | 25 balls to look into, 100 packets of a few bytes | 15 |
| a lobby where nothing may be done | 200 standing answers | 1 |
| ten timers of one plugin that are due | one `wakes`: the timers are the plugin's own, and the server keeps the hour of the next (`plugin-life.md`, "Time") | 0.04 |
| **all of it** | **0.16 % of 50 ms** | **78** |

That is the border alone: what the plugins do with what they are told is theirs, and will be more. What would make it dear, for the same tick: an
event for each packet and viewer, 8700 us; an entity's whole tag read for each player, 2500; a million blocks read one by one, 8000 (by cells: 250);
a runtime entered by its checked call, 80 more. 24 players in a process of their own, with the same plugins, are some 5 us a tick, and an instance
is an inbox of 64 KiB, of which the pages that were ever written to are there, and some hundred bytes a subscription. **A server without plugins**
pays a bit test at each ask, each tell, each packet that comes and each that is made, and one at each player's flush.

**What a plugin really costs is said in three layers**, each dearer than the one before: every call and every delivery is *counted*, always
(`++in.calls`, an addition); in one loop of sixteen its deliveries are *timed*, for `/plugin list` (`plugin-life.md`, "For who runs the server");
and while `/perf` records, *every crossing* is timed in both directions, so that a plugin's own time and the server's in its name stand apart
(`plugin-runtime.md`, "What a plugin took").

## Limits

| What | At the most | Why there |
|---|---|---|
| cells read by a call; blocks set by one | 65 536; 32 768 | a place in the list is two bytes; what `/fill` may hold a tick for |
| rows of entities, names, handles in a list | 65 536 | |
| a string that is a name; a text; a tag | 256 bytes; 256 KiB; 2 MiB and 512 deep (`nbt::kUntrusted`) | what a client may send |
| the body of a raw packet | what a frame holds (`proto::kMaxFrame`, `kMaxBody`) | |
| things of an instance; deliveries inside one another, a service's with them; rows of a loop | 65 536; 8; 65 536 | |

Each is a constant of the server's and may become larger; a module reads `kTooMuch`. How long a call may take, how large a memory may become, how
many tickets and messages one may have out are settings, and `plugin-life.md`'s ("What a plugin may do, and how much").

## The calls this file names

So that the catalogue can take them over as they are; `whom` is always followed by `arg: i64`, a string or a list by its length.

| Area | Calls |
|---|---|
| `server` | `hello(interface, data_version, at, len)`, `has(area, name)`, `protocol()`, `seats()`, `why(out, cap)`, `rest(out, cap)`, `drop(thing)`, `fault(text)`, `log(level, text)` |
| `name` | `find(rows, n)`, `of(kind, number, out, cap)`, `count(kind)`, `set(kind, tag, out, cap)` |
| `event` | `on(event, order, flags, handler, filter)`, `say(event, order, verdict, filter, field, value)`, `refine(thing, filter)`, `rest(field, out, cap)`, `answer(ticket, verdict, row)`, `own(name)`, `raise(event, at, len)` |
| `block` | `get(x, y, z)`, `set(x, y, z, state, how)`, `set_many(rows, n, how)`, `fill(box, state, how, only)`, `read(box, what, out, cap)`, `write(box, cells, how)`, `value(state, property)`, `with(state, property, value)` |
| `entity` | `health(who)`, `look(who, columns, out)`, `read(query, columns, out, cap)`, `push(rows, n)`, `put(rows, n)` |
| `item` | `slots(kind, whose, first, n, out)`, `make(item, count, tag, out)`, `part(item, parts, component, out, cap)`, `with(item, parts, component, tag)`, `keep(parts)`, `let_go(parts)`, `to_tag(stack, out, cap)`, `from_tag(tag, data_version, out)` |
| `text` | `send(whom, form, text, where)`, `keep(form, text)` |
| `data` | `read(of, arg, path, out, cap)`, `number(of, arg, path)`, `merge(of, arg, tag)`, `set(of, arg, path, tag)`, `remove(of, arg, path)`, `text(tag, out, cap)` |
| `command` | `on(line, handler)`, `add(syntax, level, right, handler)`, `run(source, line)`, `line(line, level)`, `go(thing, source)`, `said(out, cap)`; in a handler `whom(argument, out, cap)`, `say(form, text, to_operators)`, `fail(form, text)` |
| `packet` | `send(whom, id, body)`, `tap(who, ids, handler)`, `ids(n)` |

Asks: `block_break`, `player_move`, `packet_in`, `packet_made`, `login`; one that takes no "no": `packs_changed`. Tells: `player_moved`,
`block_changed`, `blocks_changed`. To one instance alone: `start`, `unload`, `wakes`, `message`, `lost`, `done`, `called`, `task`, `command`.

## What has to change in the server for it

| Where | What |
|---|---|
| `Game` | a pointer to its plugins - an entry each, which outlives their instances -, null without any, and the bits of `hears`: four words of asks and tells, two of packets that come. (The register behind `Because`, the table of areas by chunk and a player's rights are `plugin-surface.md`'s) |
| `Game::run` | the two places where tells are handed over; between them the one of `plugin-life.md` |
| `Game::take_packet`; wherever `out(pi)` is posted | `packet_in`, ahead of `on_packet`; the tap, a bit a player |
| `proto/frame.hpp`: `try_write_packet`, `frame_raw`, `frame_stored` | `packet_made`: a thread's pointer that is null where nobody asks (`bench frame` says what the test costs: framing is under a nanosecond now) |
| `item::Patches` | `hold` and `let_go`, a generation for each number |
| `cmd::Registry` | one form of a command is taken out by itself (`remove` takes all of that name), and only while no run is under way, for kept lines have views of its nodes and the `user` of its handler; a line that is added again as it was finds its node, so that after a restart nobody is sent the tree anew and `nodes_` does not grow |
| `nbt/upgrade` | one name by itself, of a block, an item, an entity, from a version to now: the tables are there |
| `world::property_value`, `with_property` | by a number as well as by the name |
| `/fill`, a blast, `block.write`: whatever changes many blocks in one deed | what stood there is written down as it goes, where somebody subscribed *in full* |
| `Prelogin::may_come_in` | judges, and says all that there is against somebody; who refuses is `finish_login`, behind the ask. (The rest of a login's way: `plugin-life.md`) |
| every place of an ask | the four rules above; `plugin-surface.md` names the places |

Nothing of `Game::DataAccess`, `KeptLines` or the tracker's tick has to be otherwise, and `Game::set_block` gets one line, which tells of the block.

**And the rules of AGENTS.md, as they read here**

| Rule | How it is kept |
|---|---|
| 1, threads | an instance is entered by one thread, its game's or the plugin's own; nothing of the border is shared or locked. (The scoreboard, a storage, a plugin's store and the names of rights each have a mutex, and a call of a game's instance finds it there; a plugin's own thread takes none of them, and asks the hub: `plugin-life.md`, "If there are not enough threads") |
| 2, 4: one writer, one send | what a call sends goes into `out(pi)`, as everything of the game's does; the tap is done with it before it is posted |
| 5: serialize once | by the audience; `packet_made` is once a packet; the tap costs those alone who have one |
| 7: vanilla on the wire | an ask changes nothing by being asked: the silent module, below, is the proof |
| 8: `Game::set_block` | every call for blocks ends there |
| 10 to 12: workers, chunks | no module is entered there, and no call hands one a part of the world: a chunk that was copied is a copy, whole |
| the hot path: no allocation, no lock, no virtual call | records on the stack, buffers that keep their capacity, a function pointer an instance; a sorted array for each event |

## Why not the other ways

- **An export for each event** (`on_block_break`): the server would look for every name in every module, and a second handler, an order and a filter
  need a call all the same.
- **Memory that both see** - our columns mapped into a module's memory: no copy at all. It was decided that a module sees none of ours
  (`docs/plugins.md`), rightly: it nails our layout to the interface, and saves the one microsecond that 500 players' places take.
- **A list of commands instead of calls**: the module writes a hundred things to do into its memory and calls once. It saves 4 of the 6 ns of each,
  costs a reader on each side, and no line of it can use what the one before it answered.
- **Strings at every call** (`set_block("stone")`): 50 to 100 ns each time, for what is known when the module starts.
- **Objects on the server's side for everything** (a player, a block, a stack as a resource, as WIT would have it): a table of them to keep, and a
  crossing to end each. A handle, a place and a token are values.
- **A trap for every mistake**: it is the strictest, and right while a plugin is written; on a server at night it turns one NaN into a plugin that
  has lost what it knew.

## Where the parts met

Four wrote at once, and this is what this file said otherwise in the first round. (R is `plugin-runtime.md`, S `plugin-surface.md`, L
`plugin-life.md`: who the change came from.)

| The matter | It said | It says |
|---|---|---|
| A module's memory | may move, so an address is kept over nothing that may enter a module | never moves (R): an address stays good, and what lies there is looked at anew |
| The ways into a module | exports of its life, which L would name | `plugin_start` once, then one door; what is said to one instance alone has the kinds from 32 768 on |
| What is still to come | an ask that waits has a `ticket` | a ticket is a thing, whichever of the two waits (L); `done` brings a word of the module's own along |
| What a filter goes by | one box, one set, the seats | who does it, areas, `unless` a right, over an area's edge; deeds of several places, in part and whole (S). Every so many ticks, once for this pair, once for this place are the module's own |
| A standing answer | a no or a yes | a field too (S) |
| Why something happened | "a row says by whom it was done" | `Because` at the head of a row (S): its 32 bytes, and 8 more that say what `who` was and which player answers for it |
| Rights | a level | a right beside it (S): for a command, in a command's row, in a `Source`; `kRight` among the names |
| A line of level 3 or 4 | like any other | wants the grant `console` (L) |
| A plugin's commands | `command.add` | they stand in the manifest, and `command.on` says who hears one (R, L); `command.add` for what is known only as it runs |
| What is asked where no module is entered | standing answers, or mail | said ahead as data, or an ask that can wait, at home (S, L) |
| A plugin's own doing | raises the asks that its row names, and no others | raises none of the deed that it is, and every one of what follows from it (S); its own standing answers do not hold against it |
| A deed of many blocks | one row: a box and a number | and what stood there, for who subscribed *in full* (S): cells that `block.write` puts back as they are |
| To whom | six audiences | a seventh: somebody by UUID, in whichever dimension (S) |
| What a tag is for | where a call takes one | whatever has a shape and no row in the table (L) |
| `hello` and the manifest | `hello` alone | what the code was built with, and what the plugin needs: the second may be the lower (L) |
| Where the table lies | `tools/plugin/`, GPL | `sdk/interface/`, 0BSD, with the SDKs (L); the generator where it was, GPL |
| The table, as a module runs | - | no call hands it over; names and thunks for a plugin that runs scripts (S) |
| Eight deep | asks | asks, services and plugins' own asks together (L); sooner where the stack ends (R) |
| A function that takes long | our time was not to be counted as the module's, somehow | a mark in its row, `long`, and another for where a call is good (R) |
| A module that falls over | the whole of it | what the border does; the engine's half is R's, what comes in its place L's |
| Between one instance and the next | all things of the one that trapped went at once | what a plugin says ahead and what it guards holds until the next is ready, by an entry that is the plugin's (L, S) |
| What time a delivery says it is | the count of loops | two counts: `loop`, and `time`, the game's own, which timers go by (L) |
| A login | one of the asks that can wait | its row, laid out; all that the door has against somebody, taken back bit by bit |
| A thread's own export | `main` | `plugin_main` (L) |
| For which protocols a raw packet is meant | said by the module | said in its manifest (L) |
| Ten timers | ten deliveries | one `wakes` (L) |

No ruling was left out. Two have more to them than was ruled: the head of a row has eight bytes beside `Because`, for what nobody can ask any more
when a tell is read; and the numbers of `hello` and of the manifest may differ, in one direction, or `server.has` would be of use to nobody.

## The order to build it in

Each step ends in something that is run, and nothing of a runtime is needed for the first.

1. **The table (`sdk/interface/`), `gen.py`, the lock, and the trampolines of a dozen calls.** A unit test stands in for the runtime: an `Instance`
   whose memory is a `std::vector<u8>`. The generated test goes through every parameter of every call with what hurts it - 0, -1, both ends of an
   `i32`, a NaN, infinity, an address at the last byte, one that wraps, a length of four thousand million, a handle that is gone and one of another
   dimension - under ASan and UBSan.
2. **A runtime under it** (`plugin-runtime.md`): `hello`, `plugin_start`, `plugin_call`, `server.has`, an unknown import. The module above, in C,
   prints a line. A second one with a call that does not exist is told so; a third whose manifest needs more than its `hello` says does not start.
3. **Names, `block.get`, `set`, `fill`, `read`, `write`; `entity.look`, `read`, `health`.** A module copies a house from one place to another, and
   `Cells` of a section are held against `Section::unpack` in a unit test for every width.
4. **Asks**: the list, orders, filters, standing answers, changed fields, one inside another, a module that falls over; with them `block_break`, a
   hit, a use, a step. (Areas and `unless` join the filter with `plugin-surface.md`'s third step, and with them deeds of several places: a blast
   over the edge of an area, a piston across it.) One that guards falls over while others ask, and again in its next start: no ask is answered as if
   it had never been there. **The restless module**: it subscribes to every ask there is, and in each does the worst it is allowed to - makes
   entities and removes them, so that rows move and tables grow, sets blocks far off, opens and closes a screen of a bot of its own. The whole
   integration suite is run with it under the `dev` preset, and every scenario has to pass: it finds whoever holds something across an ask, which no
   test of that ask would. (It need not be wasm: an `Instance` whose `plugin_call` is a C++ function will do, and no runtime stands between the
   sanitizers and the server.) **The silent module** hears everything and says nothing: with it on our side the probes find no difference to vanilla
   that they did not find before.
5. **Tells**: the head of a row, the log, the two places, stretches, rows that are lost.
6. **Commands**: `on`, the row, `whom`, `run`, `go`, `said`, then `add`; the test client completes a plugin's line as any other, and a data pack's
   function has one in it.
7. **Stacks, tags, texts**: `hold`, tokens that have become old, `with`, `part`; `data.*`.
8. **Packets**: `send`, `packet_in`, `packet_made`, the tap; a plugin that shows one player another name for somebody.
9. **A second number of the interface**: one call more, a field more in `block_break`, a word more. A module of each number on a server of each:
   four runs. From here on the lock is closed.
10. **The measurements** below, and the guesses of this file put right.

## What is to be measured

On the user's machine, `bench` and the scenarios `crowd_500` and `many_players`; what this file expects stands beside it.

| | Expected |
|---|---|
| a call out that does nothing, and with a handle and an address checked | 4, 6 ns |
| a delivery with a row of 96 bytes, to a handler that returns 0; the same with one call in it | 25 - 35, 30 - 40 ns |
| an ask that nobody hears; that a filter keeps back; that a standing answer meets | 0.3, 3, 4 ns |
| ...with an area in the filter: a chunk with none, with five boxes; with ten thousand boxes elsewhere | 5, 15 ns; the same |
| a blast of 500 blocks against ten areas and a right | 5 us, beside the 180 that its rays take (`architecture.md`) |
| a row of `block_changed`, written and handed to one | 7 ns, of 1500 that the block costs |
| 500 `player_moved` to one plugin and to ten | 5, 25 us |
| `entity.read`: all 500 players; a ball among them; 20 000 mobs with their places | 1.2, 0.5, 100 us and more: memory |
| `block.read`: a section of 2, 20, 200 states; a box over eight sections; `block.write` against `/fill` of the same | 0.3 us; -; no difference |
| words over the hotbar for 500; the same as components | 25, 500 us |
| the tap in a crowd of 500 online, all tapped | 0.5 ms a tick |
| `bench frame` with the test of `packet_made` in it; the tracker's tick with 20 000 mobs | under 2 % of the tick, or it stands somewhere else |
| the server without plugins: `crowd_500` before and after the asks went in | nothing that can be told from noise |
| `name.find` of a thousand names, with three instances | 0.3 ms at the start |

## What this needs of the other parts

Nothing any more: what was asked of the runtime (part 1), of the surface (part 3) and of a plugin's life (part 4) has been answered there.

## Questions for the user

1. **From when on does nothing change?** I would give the interface no number at first - rows may still change, and a module built for one build is
   refused by another - until ten plugins of the kinds that `plugin-surface.md` lists have been written against it; then it is 1, and the lock
   closes. Closing it with the first release instead means living with the first guesses; never closing it means that no plugin outlives a server.
2. **Raw packets: in, though they break with every version?** I recommend yes, as the door for what nobody has thought of, with the versions said
   and refused by the server where they do not fit. Without it the interface has to have a call for everything a client can be shown.
3. **No event for each packet and viewer.** A plugin of the kind that ProtocolLib serves is written here by the three other forms, and one that
   wants to see everything for everybody cannot be. The other way costs a sixth of a tick for each such plugin with 500 in sight of each other. I
   recommend to leave it out by name.
4. **When a plugin that was asked falls over, does the thing happen?** I recommend: yes, as with Bukkit - unless the plugin has said that it
   *guards* when it subscribed, which our own examples of such a plugin would. The other way, a chat plugin that crashes keeps everybody from
   talking.
5. **The licence of the interface.** The header and the bindings are compiled into every plugin. `PLUGIN-EXCEPTION` allows that already ("what the
   Plugin Interface itself gives to a plugin"); saying it in the files would leave no author wondering. I recommend 0BSD, a licence of one paragraph
   that asks for nothing, for the table's rows, for all that is written out of them and for the SDKs, in one directory (`sdk/`), and GPL for the
   generator. If the rows stayed GPL as well, whoever makes a binding of their own from them would have to ask what that binding is.
6. **A second writer for blocks, later?** Rule 8 is kept here: a million blocks by a plugin are a million `Game::set_block`, a second and a half in
   slices. A writer of whole sections - what stood there is gone, nobody is told, the light is made once - might be ten times as fast (a guess), and
   would be an exception to the rule. I recommend to build without it, and to decide when somebody has measured a plugin that needs it. (It is
   `plugin-surface.md`'s question too, and asked here once for both.)

## Not looked at

- Nothing was measured, and none of the runtimes was tried: the numbers are other people's, on other machines - and those of Wasmtime are from two
  projects that measure themselves against it.
- How a plugin asks something of another dimension in the same tick (the floor: `command-execution.md`): here a handle of another one is
  `kElsewhere`.
- A mob's goal, a generator of chunks, what a line suggests while it is typed, the configuration: each is a handler by `plugin_call` like the
  others, and none of their rows was laid out.
- Languages whose objects lie in no linear memory (Kotlin; Java by way of TeaVM): they are not carried - the engine's collector is off, by the
  user's word of 2026-12-29 -, and how one of them would lend an inbox and read a row is kept in `plugin-runtime.md` for whoever asks again.
- How the table of areas holds a box over a hundred thousand chunks ("everywhere but at the spawn"): by its chunks it would be large. A flag of the
  filter turns such a one round, and so there may be no need.
- What a client does with a string beyond 65 535 bytes in form 0; how vanilla's own `Component.literal` with `§` is shown in places that are not the
  chat. (Read: `StringDecomposer` alone.)
- Windows: nothing here is Linux's, and nothing was looked at.
