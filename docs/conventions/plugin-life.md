# A plugin's life (proposed 2026-12-29; nothing of it is built)

How a plugin lives in this server: what its author has in mind, what it keeps, how it does what takes long, how it comes and goes, how plugins find
one another, and what holds one in bounds. It stands on what is decided (`docs/plugins.md`; `dimensions.md`, "Plugins"): an instance of a module is
a game's, on that game's thread. `plugins.md` has the whole of the design in one place; the other parts are `plugin-runtime.md` (1),
`plugin-border.md` (2) and `plugin-surface.md` (3). Calls are written as part 2 writes them - an area and a word, each parameter by its kind -,
events as part 3 marks them: `?` is an ask that takes a no, `!` one that takes none, `=` a tell. Every name of a call, an event, a file or an option
is a proposal. On a server with one dimension all of it comes down to what Bukkit's authors know: one object, on one thread, with every player
before it. What the file decides:

1. **An author asks one question of whatever they keep: whose is it?** A dimension's, a player's, a thing's, the server's. An instance's own memory
   is its dimension's. The other three the server holds, so that each is right with one dimension and with three.
2. **A player's state is bytes that the server keeps beside the player.** They cross with them, and outlive a trap and a reload.
3. **What the server has one of - balances, parties - is in the plugin's store**, behind a mutex of its own as the scoreboard is: asked and answered
   in the tick, from any dimension.
4. **What blocks, and what is heavy, runs on a thread of the plugin's own**, in an instance that is no game's and may wait as long as it likes: a
   database, a web service, a map's tiles - and a login, if the plugin would rather hear it there. No plugin's code runs on the hub, on a reactor,
   or on the workers.
5. **What happens to the server and to no dimension** - a login, a question of the server list, a line on the console - is said ahead as data where
   that will do, and is else heard by one instance, the plugin's *home*: the overworld's.
6. **For timers the server keeps two numbers an instance.** A thousand of them cost a tick a comparison, until one is due.
7. **An exception costs the call, a trap the instance**: another is made in its place, and finds the players' state and the store as they were.
8. **A plugin is one file, a `.wasm`** with its manifest in it - or a `.zip`, where it brings more than its code. What it wants beyond the game it
   says there, and whoever runs the server allows it with a line, once.
9. **The C header, then Rust, then scripts in JavaScript** that need no toolchain; under a licence that asks nothing of a plugin (0BSD). No Kotlin
   and no Java, nor what else needs the engine's own collector.

3 and 4 went beyond what had been decided; the user confirmed both on 2026-12-29. So they did of 9 the licence, and that there is no Kotlin. What
comes behind Rust is still to be said ("Questions for the user", 7).

## Whose is it?

Bukkit has one object, one thread, every world and every player before it, so nobody there asks. Here a plugin is as many objects as the server has
dimensions, none of which sees another's memory, and the question says where a thing is kept:

| Whose | For instance | Where it is | Read and written | When a player crosses | After a trap, a reload | After a restart |
|---|---|---|---|---|---|---|
| **a dimension's** | the match that goes on here, its countdown | the instance's memory: a field of the plugin's object | as any variable: one thread | stays here | gone (a reload may hand it on) | gone |
| **a player's** | the kit they chose, a combo, a rank | beside the `Player`, in the server | a call; the SDK has it at hand in the instance | goes with them | there | there, if it was declared `kept`: in the player's file |
| **a thing's** (a stack, an entity, a block entity, a chunk) | whose a chest is | in vanilla's own place for it | a call | as the thing does | there | there, with the thing |
| **the server's** | balances, parties, who is muted | the plugin's store, in the server | a call, in the tick it is asked, from every dimension and from the plugin's own thread | - | there | there, if it was declared `kept` |

The rule for an author, on the first page of the manual: *if it should be the same wherever that player goes, it is the player's; if it should be
the same whoever asks and wherever, it is the server's; else it is the dimension's.*

**With one dimension** the first row and the last look the same, and a plugin that is only ever run so may keep all it has in its own memory.
Nothing of the rest is in its way: no call asks for a dimension. What it loses is point 7 - a trap forgets its memory.

**With three**, five things are otherwise, and they are the whole of it:

- a field is one dimension's ("what the server has one of" goes into the store);
- a player who is elsewhere is a name, a UUID and a dimension, and has no body here: no health, no inventory, no place;
- what is done to somebody elsewhere is done a loop later ("Between dimensions");
- `load`, `every`, `tick` run in each: what is to be done once for the server is home's ("Home");
- a tick's number, a handle, a place are one dimension's, and mean nothing in a message to another.

**The mistake this makes possible** is a balance kept in a field: right in every test with one dimension, and three balances on a server with three.
Nothing finds that by looking at a module. So the SDK's words lead the other way (`playerData` and `store` stand in every example, a
`Map<UUID, ...>` in none), and the author's own server has three dimensions unless they say otherwise: the first portal shows it.

**What a plugin is in** is its manifest's `dimensions`: `"all"`, which is the default, or a list of names. A match that is played in the overworld
says `["minecraft:overworld"]`; it is then one object on a server with three dimensions too, and the others have neither its commands nor its events
nor its memory. A name of a dimension that is not there is passed over; if none of them is, the log says that the plugin is nowhere.

**Folia is the precedent** for what authors take on (its README and docs.papermc.io, read 2026-12-29). There too a plugin has to be marked by its
author, or it is not loaded ("folia-supported: true"); code that touches a place or an entity runs where that is ticked (region and entity
schedulers); console commands, game rules and the weather have a region of their own (the global one). Two things are harder there. A plugin's own
fields are read by several threads at once ("Normal multithreading rules apply to data that plugins store"), where here no two threads ever share
one, and what an author knows of one thread stays true. And the scoreboard "is considered broken ... global state that I've not figured out how to
properly implement yet": here that is one store behind a mutex, and so is what a plugin has one of.

### Two plugins, in two languages

Imagined, to see how the model reads in two languages that have little in common. **A match in one dimension** - who comes in is counted, a
countdown runs, each player's kills are kept. As a script, in JavaScript, with no types and nothing to build ("Scripts"):

```js
const { size, seconds } = options({ size: 8, seconds: 30 })
let left = null                                                    // this dimension's: the countdown
const kills = playerData('kills', 0)                               // a player's

on('enters', () => { if (left === null && players.length >= size) left = seconds })
on('died', e => { if (e.killer) kills.add(e.killer, 1) })

every(20, () => {
    if (left === null) return
    players.hotbar(left)
    if (left > 0) left--
    else { left = null; start() }
})

command('kills [<who:player>]', (me, who = me) => `${who.name} has ${kills.get(who)} kills`)
```

In Rust, which has types and no collector, and whose attributes write the manifest:

```rust
#[derive(Default)] struct Arena { left: Option<u32> }              // this dimension's
#[derive(PlayerData, Default)] struct Kills(u32);                  // a player's

#[plugin(id = "arena", version = "1.0.0")]
impl Arena {
    #[ask(enters)] fn enters(&mut self, _: &Enters, o: &Options) {
        if self.left.is_none() && players().len() >= o.players { self.left = Some(o.seconds) }
    }
    #[every(20)] fn count(&mut self) {
        let Some(n) = self.left else { return };
        players().hotbar(text!("{n}"));
        self.left = if n > 0 { Some(n - 1) } else { start(); None };
    }
    #[tell(died)] fn died(&mut self, e: &Died) { if let Some(k) = e.killer() { k.data::<Kills>().0 += 1 } }

    #[command("kills [<who:player>]")]
    fn kills(&self, who: Option<Player>, me: Sender) -> Reply {
        let who = who.or(me.player())?;
        reply!("{} has {} kills", who.name(), who.data::<Kills>().0)
    }
}
```

There is not a word of dimensions in either. **Money, on a server of three** - `/pay` to anybody who is online or ever was, who is told wherever
they are:

```js
const coins = store.numbers('coins', { kept: true })               // the server's: one, whoever asks

command('pay <who:profile> <amount:int(1)>', (me, who, amount) => {
    if (!coins.move(me, who, amount)) return fail('You have not so much')      // all of it or none, now
    tell(who, `${me.name} gave you ${amount}`)                     // in whichever dimension they are: a loop later
    return `You gave ${who.name} ${amount}`
})
```

**A login that asks a database**, in Rust. On Bukkit this is an asynchronous event, a map that carries the answer to the join, and somebody who
clears the map. Here it is a function that waits, for it runs where waiting holds nobody up:

```rust
#[background(login)]                                               // heard on the plugin's own thread
fn login(who: &Login) -> Verdict {
    match DB.with(|db| db.query_one("select ... where id = $1", &[&who.uuid])) {
        Ok(row) if row.get("banned") => refuse("You are banned"),
        Ok(row) => allow().with(Profile::from(row)),               // theirs from the first tick on, in whichever dimension that is
        Err(_) => refuse("Try again in a minute"),
    }
}
```

### For who comes from Bukkit

| There | Here |
|---|---|
| `onEnable`, `onDisable` | `load`, `stop` |
| a field of the plugin's class | the same: this dimension's |
| `Map<UUID, X>`, cleared in `PlayerQuitEvent` | `playerData`: nobody clears it |
| `scheduler.runTaskTimer`, `runTaskLater` | `every(n)`, `after(n)`, `delay(n)` in an `async` function |
| `runTaskAsynchronously`, and `runTask` inside it for what comes back | a `background` function, and `await` |
| `getOnlinePlayers()` | `players` (who is here, with a body), `online` (everybody: a name, a UUID, where they are) |
| `getConfig()`, `saveDefaultConfig()` | the options: declared once, checked by the server, handed over as an object |
| `PersistentDataContainer` | the same places, by the plugin's id ("What is kept") |
| `hasPermission("arena.start")` | a right of the player's: a bit, declared in the manifest (`plugin-surface.md`, "Rights") |
| `AsyncPlayerPreLoginEvent` | `login?`, which may take its time |
| `ServicesManager`, Vault, PlaceholderAPI | "Between plugins" |
| `plugin.yml`; `depend`, `softdepend`, `loadbefore` | the manifest in the module; `needs`, `likes`, `before` |
| PlugMan, `/reload confirm` | `/plugin reload arena` |

## What an instance hears of its life

### The start

What the server says to a module that has started comes by one function, `plugin_call` (`plugin-border.md`, "The shape"). The start has one of its
own. A module exports `memory`; `_initialize`, where its toolchain has one; **`plugin_start() -> i32`**; `plugin_call`; and `plugin_main`, if its
thread has one ("What takes long"). (Not `main`: a toolchain that exports a program's own entry does so under that name, with arguments or without -
tool-conventions, `BasicCABI.md`, read 2026-12-29.)

`plugin_start` is called once, behind `_initialize` and ahead of everything else. Its first call is `server.hello`, and as that returns the start's
own row lies there (`plugin-border.md`, "What is said to one instance alone"): why it is started - the server starts, it is loaded while the server
runs, it stands in for one that has trapped or for an older version, it is on the plugin's own thread -, the plugin's number, all its options as one
tag, and what an older version handed on. Then it finds its names, says what it hears (`event.on`) and who hears the commands of its manifest
(`command.on`). Beside that it may ask:

```
plugin.here() -> i32                              // the dimension it is in, by its number; -1: the plugin's own thread; -2: its plugin_main's
plugin.home() -> i32                              // 1: this one is the plugin's home
plugin.resource(name: i32, len: i32, out: i32, cap: i32) -> i32     // a file that it brought along: in a start alone
```

What it answers: 0, it is through. 16, *later*, as of an ask that can wait: `plugin.ready()` says when, out of whatever delivery comes once the
database has spoken. Anything else, it cannot start, and has said why (`server.fault`). Until it is ready nothing is said to it but what it waits
for, and an ask passes it by - as a no, where it subscribed as one that *guards*. An SDK makes one function of all this, the author's `load`, which
may be `async`.

### What is said to it

All of it is subscribed to with `event.on`, and what nobody subscribed to is not said. **What any plugin may hear** is an event like those of the
game, with an order and whatever else those have:

| Event | Which instance hears it | When |
|---|---|---|
| `enters!`, `leaves!`; `online=`, `offline=` | that of the game that has them; each | `plugin-surface.md`, "Who comes, crosses and goes". `enters!` has one `how` more than are there: *was here*, for everybody who is there as an instance becomes ready |
| `tick`, `tick_ends` | each | the first thing of a tick, and the last ahead of what leaves and what is sent |
| `saves` | each | the world is saved (the autosave, `/save-all`): who holds back what it would keep hands it over now |
| `stopping`, `stop` | each | the server stops: the players are still there; they have left |
| `login?`, `configures?`, `ping?` | home, or the plugin's own thread | below; what is known there and may be answered is `plugin-surface.md`'s |

**What is one instance's and nobody else's** has the kinds from 32 768 on, and one handler for each kind. How a row of each lies is
`plugin-border.md`'s ("What is said to one instance alone"):

| Kind | To whom | When |
|---|---|---|
| `message` | whoever it is for | another instance of the plugin has something to say: "Between dimensions" |
| `lost` | who sent a message that had a `tag` | nobody was there to hear it |
| `task` | one on the plugin's own thread | "What takes long" |
| `done` | who holds the ticket | what was begun is answered - a task, a file, a chunk -, or will not be: `status` is `kRefused` where the one that was to do it says that it failed, and `kGone` where nobody is left to answer. It brings back `mine`, a word that every call takes whose answer comes later, behind its other parameters: the listings here leave it out |
| `wakes` | whose time has come | "Time" |
| `called` | who offers a service | "Between plugins". It stands where its caller does, and all others in the open |
| `unload` | each | it is taken out, or another version takes its place, while the server runs: what it hands on (`plugin.hand_on(at, len)`) that one's start finds in its row |

**An answer never comes inside the call that asked for it**, however quick it was. So nothing that an author has half done is met there by its own
answer.

**Where in a loop.** What is no part of something else that happens - messages, answers, timers, `tick`, in this order - is said at one place:
behind the data packs' `tick` functions (`Packs::tick`, `Phase::kFunctions` in `Game::run`), which are the first thing of a tick in vanilla
(`MinecraftServer.tickChildren`: "this.getFunctions().tick()"). It lies between the border's two places for tells, and is a phase of its own in
`/perf` (`Phase::kPlugins`). `tick_ends` stands ahead of `leave_marked`: whom it sends to another dimension goes in this loop. Everything else is
heard in the middle of what brings it about. In a game that stands (`/tick freeze`) messages, answers and the timers that go by the clock are handed
over all the same; `tick`, and what counts ticks, is not. (The level's own time moves a little later in the loop - `++time_` -, so the `time` that
is said here is that of the tick that begins.)

### Home

A plugin's instance in the lowest dimension it is in; nearly always the overworld's, which every server has. It hears what is nobody's else to hear,
and it is where something is done once for the server: `every(6000, home)` writes one report and not three.

That is how this server has it already: the console's lines and those of RCON run in the overworld's game (`Hub::read_console`), where they are
`command?` like anybody's, and so do the packs' `load` and `tick` and what `/schedule` put off. **With one dimension home is the only instance**, so
the plugin that says in the server list how many are alive in the match reads a field of its own. The other ways were weighed:

- *every instance hears*: three answers to one login, and an author who has to say which counts;
- *an instance on the hub's thread*: a plugin's slow line would hold up every join and every word between two dimensions, which is what the hub is
  not to be (`hub.hpp`: "held up by no dimension"); and it is decided against;
- *an instance of the server's own, on a thread of its own*, for every plugin: one more object in the plain case, that shares nothing with the match
  it is to tell of. Whoever wants just that has it: the next section.

### Who comes in

**Said ahead**, where it is the same for everybody: `door.say(verdict: i32, form: i32, at: i32, len: i32) -> i32`, a no with the words that are
read, or nothing any more. It lies beside what the server's own door says (`Door`: a `shared_ptr` to what is never written again, behind a mutex
that is taken once a login), and a reactor reads both. So it answers at once, whatever the dimensions do: *the match has begun*, and nobody waits to
be told so. It is said at home or on the plugin's own thread, as the status is, and is `kElsewhere` anywhere else. (It is the border's standing
answer, with words to it.)

**Asked**, where it goes by who it is: `login?`, an ask that can wait. It stands ahead of `setup_compression` and `login_finished`, where vanilla
refuses too - who is refused costs no registries, and reads the plugin's words where a ban is read -, and **has the answer of the server's own door
in its hand** (`Prelogin::may_come_in`: bans, whitelist, full; it judges and refuses in one today, and is cut in two): where that refuses the ask
begins with a no, and with which. What is known there and what may be answered is `plugin-surface.md`'s, "What happens to the server and to no
dimension".

- **Whoever only wants to refuse** subscribes *not if it was refused*, and is not asked about anybody whom the door keeps out: a crowd of the banned
  costs nobody a way.
- **A yes takes back what it means to, and no more.** The row has every reason that the door has, a bit each (`refused`: a ban, a banned address,
  the whitelist, a full server), and the handler clears those that its yes is for; while one is left the door's no stands. So a friend let in past a
  full server is not let in past a ban with the same word (`plugin-border.md`, "An ask that can wait: `login`", has the row). It goes over the
  operator's head and needs the grant `console`; Bukkit's `PlayerLoginEvent` can do it as well. And it has to travel, for the lists are asked again
  behind the login: by the hub as the join comes to it (`Hub::on_join`), once more as the player is given a seat (`Hub::route`: "a ban may have come
  between"), and over all who are here whenever the whitelist changes, where it is enforced (`Hub::keep_access`). So the bits that were cleared go
  along in the `JoinInfo`, into the `Joining` and into the roster's `Online`; for any other reason somebody is turned away as ever.
- **Past a full server there has to be a seat.** Those are counted once, as the server starts - `max-players`, and one for each operator whom
  `ops.json` lets in beyond (`Settings::spare_seats`) -, and every table of players is as long as that. So how many a plugin may let in beyond is a
  number in its manifest (`"seats"`), which is read at just that moment and added. Behind the last of them the server is full for everybody.
- **Its way**: the reactor writes a record (a new `InKind::Ask`) into the hub's port and rings it. The hub keeps the list of who hears it - there is
  no game that could -, by their orders and then as they were loaded, and goes through it: a plugin that hears it at home is asked by mail, those
  that stand behind one another in one game in the same loop; one that hears it on its own thread over that thread's ring. What came of it goes back
  by `Reactor::run_on_loop` to the connection, if it is still there: a stage `Judged` in `Prelogin::Pre` beside `Wait`, which holds a login for
  Mojang's keys in just this way (`ServicesKeys::when_answered`). No reactor waits, and none runs a plugin's code.
- **How long**: ten seconds for all of it, and never past `login-timeout`, which counts from when the connection came: whatever is not in play by
  then is closed (`Reactor::housekeeping`), and one that waits for a plugin is no exception. Then the plugin that was being asked has said nothing -
  or no, if it *guards*, and every SDK subscribes to `login?` with that flag unless it is told not to: whoever listens at the door is there to keep
  somebody out. The log names it.
- **It may send something along** (`with(p)`: a list in the row, of keys with their bytes): first values of that player's data. The hub keeps them
  by the connection, puts them into the `Joining` and then into the `Traveller`, so the game has them as it makes the player. What nobody came for
  is dropped after a minute.
- **What stands between the login and the world** goes the same way: `configures?` - a pack to be taken before anything is seen, a dialog to be
  answered (rules, a password), a cookie to be asked for. It is heard where the plugin hears its logins, and each thing it wants is a task in the
  row of `Prelogin::config`, one behind the other as vanilla has them. The plugin has ten seconds to say what it wants, and the player as long as
  `login-timeout` for each answer: a time that counts from the question, so the connection's end is put off with each (`Conn::deadline_ns`, which
  nothing puts off today: `Reactor::is_ours` only has a connection make way later than others).
- **Whoever comes while a plugin is not ready waits for it**, within those ten seconds, and is not turned away: behind a start that answered *later*
  - one that reads claims from a database before anybody may dig -, and between an instance that has trapped and the next, a loop as a rule
  (`plugin-border.md`, "Between one instance and the next"). The log says for whom. The one login in which the instance fell over has had its
  answer, by *guards*; and of a plugin that has given up there is no next one, so what it guards is a no.

**At home, or on the plugin's own thread?** The author's to say, in the manifest (`"background": { "hears": ["login"] }`):

| | At home | On its own thread |
|---|---|---|
| It has before it | the match: its fields; the store | the store, and whatever a call that waits can reach |
| It answers | in the overworld's next loop, however late that comes | at once, while the overworld lags, and while everything stands for a `/reload` - as soon as a processor is free ("If there are not enough threads") |
| It is written as | a function; one that asks a database is `async` | a function that waits |

*Yes, it may be heard there*, then, and not for the delay alone: what is asked of a login is mostly a database's to say, a plain function that waits
is the simplest there is for it, and it needs no mechanism. To the thread it is a task that the hub gave, to the hub one more row of the list it
goes through. Home stays what is meant if nothing is said, for most want to know what the match knows, and who has no thread need not have one for
this. A login goes ahead of the tasks that wait and behind the one that is being done: a plugin with tasks of minutes has two threads. And what the
thread cannot know - whether there is room - `join?` is asked in the game they come to, whose no turns them away with words as well.

### The server list

Vanilla answers a ping out of a status that it makes every five seconds (`MinecraftServer.tickServer`: `STATUS_EXPIRE_TIME_NANOS`,
`buildServerStatus`), so what a plugin wants there is a thing that lies ready, and no event: `status.set(row: i32) -> i32` - the text, the picture,
how many, which names; for every host or for one -, as often as it changes, from home or from the plugin's own thread. The reactor looks at it as it
looks at the `Door`, and sends it, whoever asks ten thousand times.

Who has to know who asks hears `ping?`, an ask that can wait, by the way of a login: 64 at a time. Who finds no room, or no answer within a second,
is given the status that lies there.

## Time

**The server keeps two numbers an instance**: the tick and the millisecond at which it wants to be woken.

```
timer.at_tick(tick: i64) -> i64     // when this game's time is that. It takes the place of the last; -1: not any more
timer.at_ms(ms: i64) -> i64         // the same by the clock
```

Both return what time it is now; the first of the two also stands in the head of every delivery (`time`: `plugin-border.md`, "The inbox, and a
delivery"). Once a loop the game compares them, one array after the other. The timers themselves are the SDK's: a heap in the instance's memory, out
of which `wakes` takes all that are due, and then says the next.

- **What it costs**: a hundred plugins with a thousand timers each are two hundred comparisons a loop where none is due, and one delivery an
  instance where some are. Timers of the server's would be one each. (What the heap takes in a module: to be measured.)
- **Ticks are those of a game that runs**: `Game::time_`, the dimension's own count, which stands while the game is frozen, steps with `/tick step`,
  races in a sprint and is slow in a dimension that is slow. `every(20)` is a second at twenty ticks a second and two at ten, like a furnace;
  `seconds(3)` asks the rate (`Game::ticks_of`). Vanilla's own timers, `/schedule`'s, go by the same.
- **Milliseconds are the clock's**, looked at in every loop, also of a frozen game: for what a person waits for and not the game - a menu that
  blinks, a line that is taken away. They come with the loop behind them, never between two.
- **A player's timer goes with the player.** `who.after(100, burn, 3)` lies in the player's data, as an entry of the SDK's own: which function, its
  arguments in bytes, how many ticks are left. The heap of the instance that has the player holds it; as `leaves!` is heard what is left is written
  there, and `enters!` arms it again, in whichever dimension that is. So a potion of a plugin's wears off behind a portal, and nobody has to have
  thought of one. Who quits has none any more, unless it was declared `kept`: then it goes on with the next visit. What crosses is a function with a
  name, and what can be written down, as with `background` and `there`; a lambda is the dimension's, and is dropped as its player leaves. (Folia's
  tasks of an entity do follow it, for there the memory is one; and for an entity that is gone they have a second callback, "retired":
  `EntityScheduler`, jd.papermc.io, read 2026-12-29. The SDK has the same.)
- **An entity's ends with it.** It holds the handle, and when it is due and the handle is nobody's it is dropped. One that goes through a portal is
  another entity over there, for a plugin as for the game: what is to go with it lies in its data.
- **A server that nobody is on makes no loops** (`Hub::watch_empty`), and no timer changes that: a hundred idle servers on one machine are the case
  it was made for. What has to go on - a heartbeat to the network's lobby - belongs on the plugin's own thread, which has its own sleep.
- **What needs the world and is too long for a tick** - filling an arena - is spread over ticks by the SDK:
  `for (const cell of region) { fill(cell); await breathe(5) }` goes on in the next tick when its five milliseconds are used up. That is an `async`
  function over `timer.at_tick`, and nothing of the server's.

## What is kept

### A player's

```
player.key(name: i32, len: i32, kept: i32) -> i32              // in the start: a number for "kills", the same in every instance of the plugin
player.keep(who: i64, key: i32, at: i32, len: i32) -> i32      // len 0: they have none any more
player.kept(who: i64, key: i32, out: i32, cap: i32) -> i32     // how long it is; 0: there is none
```

**The server holds the bytes, and the instance has a copy.** The SDK reads a player's when somebody first asks, and puts a change back as it is made
(the end of the borrow in Rust, `set` and `add` in a script). Its copies are an array by the player's **seat**, which stands in every row about one
(`server.seats` says how many there are), with the handle beside it, so that whoever has the seat next is not taken for the last. Four things
follow, for which there would otherwise be four mechanisms:

- *They cross by themselves.* They are a member of `Game::Player` (a pointer, null for who has none), and `Game::leave` moves the `Player` into its
  `Crossing` as it is: a field of the second of the four kinds in `dimensions.md`, "moved as it is". No plugin is asked to pack anything as somebody
  steps into a portal, and none can hold them up. In a dimension that the plugin is not in they lie there and wait.
- *A trap leaves them whole*: what was put before it stands, in the order of all else that the call did - what was paid before the sword was handed
  over is paid -, and half a change was never put.
- *A reload finds them*, by their names.
- *With `kept` they are saved*: with the player, in the player's file, so **what a player paid and what they got for it are on the disk together or
  not at all**. Coins that are swapped for items belong here - unless somebody must be able to give some to who is offline: then they are the
  store's, and a crash can part the two.

In the file, `kept` data is one compound, `data`, by the plugin's id, as vanilla writes an entity's (`Entity.saveWithoutId`: "output.store("data",
CustomData.CODEC, this.customData)"): `/data get entity Steve data.arena` shows it. So what is kept is a tag, in which whoever looks finds words;
what is not may be any bytes. It is a version more of the player's file (24, `server/save/player_data.hpp`), with a length ahead. One thing is not
as in the jar: vanilla's `ServerPlayer.restoreFrom` does not hand `customData` on, so there a death takes it. A plugin's is the person's and not the
body's, and stays. Nothing but a plugin ever puts any there (`/data modify` refuses a player), so without one nothing differs.

(Of who crosses, what the `Player` has counts, and not the file that goes beside it. Where `saving.players` is off nothing of a player is kept, and
this no more.) A player has 64 KiB of a plugin's, all keys together. Of somebody who is offline nothing is in memory: `player.file` reads the file
(`plugin-surface.md`, "Players"), and what the plugin kept lies there where `/data` would show it.

### A thing's

What the jar has (26.4.1, read for this) and what this server has of it already. The calls are the border's: `item.part` and `item.with` for a
stack, `data.*` for the rest, to which a chunk comes new:

| Of | Vanilla's place | Here |
|---|---|---|
| a stack | the component `minecraft:custom_data` (`DataComponents.CUSTOM_DATA`) | kept and sent like any component (`item/components.cpp`, `component::kCustomData`) |
| an entity | the tag `data` (`Entity.saveWithoutId`, `load`), which is its component `custom_data` too (`Entity.applyImplicitComponent`) | kept: `entity::Cold::data`, read and written in `server/save/entity_tags.cpp`; goes through portals with it |
| a block entity | `minecraft:custom_data` in its `components` (`BlockEntity.saveWithoutMetadata`: `DataComponentMap.CODEC`) | kept in the tag behind it, of the kinds that `read_components` is called for (`server/save/saved_tags.cpp`) |
| a chunk | none: `SerializableChunkData.write` names nothing of the kind | new: a part of a chunk's bytes. The flags are one byte and all eight are taken (`world/chunk_io.cpp`: `kLit` to `kPlaced`), so a version 8 with two bytes of them |
| the world | a command storage (`/data ... storage arena:maps`) | there: `Shared::storages()`, 16 MiB each and 48 for all, `storages.bin` |

**A plugin writes under its id, one compound of its own**: `data.arena.owner`. That is the custom of data packs, a path without quotes, and one
thing to take away when all of a plugin's is to go; so a pack and a plugin read each other's without a word of ours:
`@e[nbt={data:{arena:{team:"red"}}}]`. An SDK does it by itself; whoever means another's says so.

- **What stands on a stack goes to every client that is shown it**, byte for byte, and comes back from a creative player as they like it. An id
  belongs there and what it stands for in the store; nothing on a stack is proof of anything.
- **A block without a block entity** has no place of its own, there or here. The chunk's has a list by position, which the SDK keeps. The block may
  go without the plugin having been asked (a piston, a data pack), so who reads an entry looks at the block.
- An entity's state that need not be kept is a map by handle in the instance. A handle is not given twice (`entity::Store`: a slot and its
  generation), so an entry whose entity has gone means nobody, and the SDK sweeps those out now and then; no event is needed for it.

### The store: what the server has one of

Keys and values for each plugin, in the server's memory, asked and changed by every instance of it **in the tick it asks** - and by its own thread,
for which the hub does it ("If there are not enough threads"). There are two tables: 1, what is `kept`; 0, what is there for as long as the server
runs (parties, cooldowns, who asked whom).

```
store.get(table: i32, key: i32, key_len: i32, out: i32, cap: i32) -> i32     // how long the value is; 0: there is none
store.put(table: i32, key: i32, key_len: i32, at: i32, len: i32) -> i32      // len 0: gone
store.add(table: i32, key: i32, key_len: i32, by: i64, least: i64, most: i64, out: i32) -> i32
        // a number (eight bytes) becomes what it was and `by`, if that is within the two: 1. Else nothing is done: 0. `out`: what it is now
store.apply(rows: i32, n: i32) -> i32
        // several of these, and of "it is still ...", as one, 48 bytes each. 0: all are done; else none is, and which one said no, from 1 on
store.each(table: i32, start: i32, start_len: i32, from: i64, out: i32, cap: i32) -> i64
        // a page of the keys that begin so, with their values, in no order; where the next page begins, 0: that was all
store.moved(table: i32) -> i64                                               // another number whenever anything of it is another
```

`/pay` is one `store.apply` of two additions, the first with a `least` of nought: money is neither made nor lost by two dimensions that pay at once,
and no author writes a lock. `store.moved` is an atomic load: an instance that shows five hundred balances asks that, and the values only when it
moved. (A page and the next are two looks: what is changed between them may be in both or in neither. Who wants a ranking reads all of it once and
keeps its own.)

**Why a mutex and not mail.** `dimensions.md` ("Plugins") has a plugin's server-wide things go by the hub's mail and be answered in a later loop.
For a word to somebody that is right ("Between dimensions"). For a value it is not: "has this player the money" is asked in the middle of a click,
whose answer is the item or none, and a plugin that others call - an economy - has to answer them at once. The scoreboard came to the same place for
the same reason: "what the server has one of and a game needs in the tick it asks" (`records.md`, "The scoreboard: one for the server"), and the
command storages after it. So:

- one mutex **a plugin**, so nobody waits for another plugin's; taken by games and the hub and by nobody else; held for a look at a flat table and a
  copy, never while anything of a module runs, and a leaf like the scoreboard's;
- the cost of the nearest thing there is: a number in a command storage is changed in 0.4 to 0.6 us (`commands.md`, "/data", 2026-12-26), a path and
  a tree of tags included;
- bounds: a key 128 bytes, a value 64 KiB, a plugin's store 64 MiB (`plugins.store_mb`).

**On the disk**, of the table that is kept: `<world>/plugins/<id>/store.log`. It lies with the world and not with the module, because what it says
is about this world's players and places, and a copy of the world has it. `<world>/plugins/` has a `session.lock` of its own, as `playerstate/` has
(`WorldInfo::players_lock_fd`): a world that is only read may have many servers, and what plugins keep in it one. It is a log, for a file that is
written whole would have the mutex held for all of it (of a storage of 4 MB: 10 ms).

- **A record is one moment of the store**: `u32` its length, `u32` its CRC-32C, then every key that has changed since the record before, as it is
  now. It is there whole or not at all - a torn end is cut off -, so after a crash the store is what it was at one moment, all of it.
- One is made every five seconds if there is anything to say, at a save, and at the stop: the hub takes the changed keys under the mutex, and has a
  worker append and sync them. A counter that moves with every tick is one entry in five seconds.
- It is read whole as the server starts, and written anew then - beside its place, and moved (`temporary_name`) - if more than half of it is out of
  date; and while the server runs when it has grown to four times what is alive in it.
- One that cannot be read is set aside (`set_aside`), and the log says so.

**What a server that is killed has lost**: of the stores five seconds; of a player's data and of what is on things what the player and the chunk
have lost, back to their last save.

### Files

- **`plugin.resource`**: what the plugin brings along to be read, or what the operator has put into `plugins/<id>/`, whose copy stands over the
  plugin's own. In a start only: it is read ahead of that, off the tick, and let go of behind it.
- **`file.write(name, len, at, n)`, `file.read(name, len)`**, each a ticket: small whole files in `<world>/plugins/<id>/files/`, by way of the hub's
  `server::Files`: written beside their place and moved, the last of two writes wins, a read finds what was just written. For an arena somebody
  drew, a book of rules.
- Everything else about files - a log that grows, a database, a thousand tiles of a map - is its own thread's, with the language's own library
  ("What takes long").

A name is a path below that folder: no `..`, no link that leads out.

### Options

What whoever runs the server may set. **A plugin declares them in its manifest, a row each like `OptionRow`** (`server/options.hpp`): the path, what
it may be (a flag, a whole number and a real one with their ends, a text, a list of texts, one of some words, an address, a path, a secret,
anything), the default, a sentence. From those rows

- the server writes `plugins/<id>.json` as it first sees the plugin, each option at its default with its sentence as a comment. One that is there is
  never changed;
- a value that cannot be stops the start, in the words `elaine.json` has for it: "players is to be a whole number from 2 to 24, and not 'many'";
- it can be said on the command line, `--plugin.arena.map=castle` (kept as text by `apply_args` until the manifests are read). **That is what a
  fleet needs**: a hundred matches are started from one folder that nobody writes, each with its own map and its own number. (A secret cannot be
  said there, where every user of the machine reads it; it may be given as a file, as `proxy.secret_file`);
- the instance is handed all of them with its start, as one tag with every option in it. The SDK makes the author's own type of that, and no module
  has a parser in it.

**JSON**, with comments and a last comma, because `elaine.json` is that and yyjson reads it. Bukkit's is YAML; that is a parser more in the server
or in every module, for files whose look is all it changes ("Questions for the user", 6).

### Where it all lies

```
plugins/arena.wasm            the plugin, its manifest in it        (or arena.zip: "What a plugin is on the disk")
plugins/arena.json            what the operator sets of it          written once, then theirs
plugins/arena/                what it reads: what the operator lays over its own
plugins/allowed.json          what each may do beyond the game      written by /plugin allow, like ops.json
plugins/.compiled/            machine code, a file a module         made again whenever it is not there (plugin-runtime.md)
<world>/plugins/arena/        what it keeps: store.log, files/
```

All but the last are read as the server starts, and a server that finds them there writes none of them but at the operator's word; so any number of
servers may share them ("The small server"). `plugins.compiled` names another folder for the machine code. The last is one world's. `saving.plugins`
(an option, `true`) is a third switch beside `saving.world` and `saving.players`: without it the store is in memory only, and `file.write` says that
it cannot. **A plugin that is taken out leaves what it kept**, wherever that is, and finds it when it is back: `options.md`, "Off loses nothing".

## What takes long

Two kinds of work must not be done in a tick: what waits (a database, a web service, a socket, a disk), and what computes (a map's tiles, a ranking
of a hundred thousand players). Bukkit has one answer for both, a thread, and so has this design: **a function that is marked `background` runs on a
thread of the plugin's own** (`plug-<id>`), in an instance of the same module that belongs to no game.

```
a game's instance:   task.begin(what: i32, at: i32, len: i32, things: i32, n: i32) -> i32
                             // a ticket. `what`: which of the module's functions, a number of its own. The bytes are taken now, and so are the
                             // `n` things of the list: they are the task's from here on
the thread's:        task.thing(i: i32) -> i32                    // what went along, one after another, as things of this instance
                     task.answer(at: i32, len: i32) -> i32        // what the giver's `done` will say: ahead of the handler's return
...and it exports:   plugin_start(), plugin_call(handler, at)     // the same two as in a game: a task is a delivery like any other
                     plugin_main()                                // if the manifest has it: a thread and an instance to itself, for as long
                                                                  // as it likes
```

It is a whole thing in and a whole thing out, as rule 10 has it. In an author's code none of this is seen. The attribute makes two functions of one:
what is called in a game puts its arguments into bytes and gives back something to `await`, and what runs over there is the body as it was written.
(It is the same module, so `what` means the same function over there.)

- **It may wait**: `http(...)`, a socket's `read`, `sleep`, a file are plain calls there that come back when they are done. One mechanism knows of
  "later" - the ticket (`plugin-border.md`, "Tickets") -, and there is none for each service.
- **It keeps its instance** between tasks: a connection to a database is opened once and lies in a variable. One thread and one instance, tasks one
  after another in the order they were given, a login ahead of those that wait; more of each if the manifest says so (`"threads": 4`), and then no
  task may lean on which of them it gets.
- **What goes along** may be a thing the server keeps: a chunk that was copied (`chunk.copy`, `chunk.peek`: `plugin-surface.md`). Its blocks go from
  the world into the copy and from there into the thread's instance, by the same `chunk.cells` as in a game, a section at a time in the border's one
  layout - and never through the instance that gave the task. When the task is over the copy goes back over the ring, and the game that made it lets
  go of it - the hub, if that game has stopped -: the thread frees nothing that it did not allocate.
- **It has no world.** What is good there is the list below; anything else ends the instance with words: "arena calls block.get on its own thread,
  which has no world" (`plugin-runtime.md`, "A thread that is no game's"). None of it reads a table that a data pack may change, for this thread
  does not stand while they are changed (`data-packs.md`, "Who may read what"): its files are entered where `tools/ci/checks.sh` looks for that.
- **It is made with the first task** - at the start, if there is a `plugin_main` or it is to hear logins -, makes its instance as a thread like any
  other, and only then goes down to the kind that gives way. It stays until the plugin goes, or until its instance traps: the two end together.
  While it sleeps it takes no processor, and some memory: its instance, and the few pages of its stack that were ever used. It gives way to
  everything else on the machine ("If there are not enough threads"). A plugin that never waits has none.
- **It has no limit of time**, and is ended in two steps when it has to be: first what it waits for comes back with an error, then, if it goes on
  all the same, the engine ends it (`plugin-runtime.md`, the same section).

**What may be called there** - the mark `where` of the interface's table is made of this list:

| Area | On the plugin's own thread |
|---|---|
| `server`, `plugin`, `store`, `file`, `door`, `status` | all of it. What lies behind a mutex - the store, the door, the status, the log - the hub does for it ("If there are not enough threads") |
| `task` | `thing`, `answer`, and there alone; `begin` is a game's |
| `net` | all of it, and nowhere else |
| `mail` | `send`; `take` in `plugin_main` alone |
| `event` | `on` for what is said to it - `task`, `done`, `unload`, `stop`, and `login?`, `configures?`, `ping?` if the manifest says that they are heard there -; `answer`, `rest` |
| `name` | `find`, `of`, `count`, of what no data pack adds to: blocks, states, items, kinds of entities, sounds, packets. (Biomes and enchantments are asked in a game, and go along as bytes; so is `name.set`, for a `/reload` changes tags) |
| `block` | `value`, `with`: what a state says of itself |
| `chunk` | `cells`, of a copy that came along |
| `player`, `data` | `player.key`; `data.text` |
| WASI, preview 1 | clocks, chance, the log; files; a sleep |
| everything else | not there: entities, stacks (their components are a game's), texts to somebody, command lines, services, timers. Whoever wants one of those sends a message to an instance that can |

**`plugin_main`** is for what never ends: a map's little web server, or what a network of servers is held together by. It has an instance beside the
one that does the tasks, and sleeps in `net.next` until a message is there (`mail.take(out, cap)`: nobody calls into an instance that is busy being
a server), one of its sockets has something, or the time has come:

```rust
#[background(main)] fn network() -> Result<()> {
    let mut redis = Redis::connect(options().redis)?;              // the operator wrote the address, so it may
    redis.subscribe("chat")?;
    loop {
        match next(&[&redis])? {                                   // sleeps. As the server stops it is an error, and out
            Woken::Message(line) => redis.publish("chat", line)?,   // an instance said it: `network.tell(line)`
            Woken::Socket(_) => say.everywhere(redis.read()?),      // `say` is a `there` function: it runs in every dimension
        }
    }
}
```

A message to a game is something for it to do, and so wakes a server that sleeps because nobody is on (`Hub::sleeps`): a main that hands on what an
empty server has no use for costs what the pause was to save.

**Its way to a game** is the remote console's (`remote-console.md`, "A thread of its own"): a ring to the hub and one back, and the hub hands on
what a game mailed. It is no owner of mail - the thirty-two there can be are thirty-one dimensions and the hub (`kMostOwners`) - and touches nothing
of a game's. A task is begun when the loop that gave it ends, and its answer is heard in the next loop behind its end; the answer is mail, so it
wakes a server that sleeps, and nothing has to be entered in `Game::unsettled`.

**Why not on the workers**, where rule 10 would put it (`base::Task`):

- A `/reload` that changes a table has *every worker* come to the end of its task (`Standstill`, `WorkerPool::stand`), and fails after ten seconds
  without. With one plugin's report of a minute nobody could reload.
- `config.md` tells whoever has many small servers to give each `worker-threads=2`; one of those is for what is short. A plugin's work of seconds
  would stand ahead of every chunk.
- The pool ends by running what is queued (`~WorkerPool`): the stop would wait. And nothing there may block at all, so the half that waits would
  need threads anyway.

### If there are not enough threads

The user's question (2026-12-29), and what holds:

- **Two tasks of one plugin share its thread.** They stand in a line, and one is done after the other: a plugin with a hundred tasks has one thread
  and not a hundred. More (`"threads": 4`) are worth it where tasks *wait* for long and have nothing to do with one another - a web request of
  seconds for each of many players -, or where one of minutes would stand in front of the logins. Each is an instance more, with memory and a
  connection to the database of its own. For tasks that compute, more than the machine has processors to spare bring nothing.
- **Two plugins never share one, and there is no option for how many there may be in all.** To cap them would mean to share them, and a thread that
  waits for its database is not free while it waits: the login of the plugin with the bans would stand behind the upload of the one with the map.
  What a cap would save is little, for what sleeps costs next to nothing; what it would cost is that one plugin's dead database is everybody's. Who
  wants fewer for one plugin says so in its `plugins/<id>.json` (`"threads": 1`); how many each has, `/plugin info` tells.
- **More threads than processors is the ordinary case.** A hundred plugins with work in the background are a hundred threads, and as a rule a
  hundred that sleep. If all of them compute at once on four cores, four run and the others have their turn; it takes as long as four cores take for
  it, and nothing fails.
- **The ticks do not stand in that line, nor do the workers.** What this server calls background today would not do for that:
  `base::set_thread_background`, which the workers have, is a niceness of five and weighs a third of a tick's thread, so twenty-five such threads on
  a core leave a tick that needs all of it a ninth. So a plugin's thread is of the lowest kind that the system has, `SCHED_IDLE`, "lower even than a
  +19 nice value" (sched(7)): it weighs 3 where a tick weighs 1024 and a worker 335 (Linux, `kernel/sched/`), and against the same twenty-five a
  tick keeps more than nine tenths of the core, and a worker more than eight. (New in `base/platform.hpp`. On Windows `THREAD_PRIORITY_IDLE`. The
  shares are reckoned from the weights and not measured.)
- **It takes no mutex that a tick takes.** A thread that gives way to all others may be stopped anywhere, with the mutex in its hand too, and then a
  tick that wants the store waits until that thread is let run again. So what it asks of the store, the door, the status and the log goes over its
  ring to the hub, which does it and answers: some tens of microseconds each instead of half a one (a guess), which nobody feels there, and
  `store.apply` and a page of `store.each` take many at once. The engine and the heap have locks as well: that is why it has its instance before it
  goes down, hands it to a worker at its end, and frees nothing that is not its own (`plugin-runtime.md`, "A thread that is no game's").
- **Forty small servers on one machine**, a dozen plugins each and three of those with work in the background, are a hundred and twenty threads that
  sleep: some tens of megabytes together, if an instance is what `plugin-runtime.md` guesses, and none of it before the first task. When they do
  compute at once, one thing is to be known: the kinds of threads count within a group, and servers that are services, containers or terminals of
  their own are a group each, between which the system shares out first (sched(7), "The nice value and group scheduling"). A match that computes
  hard in the background can so take time from the tick of another server - as its workers can today. What helps is a bound for each server
  (`CPUQuota=`, `--cpus`), and not fewer threads.
- **If the system gives no more** - a container's most processes, `ulimit -u` -, the server goes on: the thread is made by `pthread_create`, which
  says so, and not as a `std::thread`, which would end the program. The ticket's `done` says `kTooMuch`, the log names the limit, and the next task
  tries again. A plugin whose thread has to be there at the start cannot be loaded then.

### What it can reach

```
net.http(row: i32) -> i32                          // asks, and waits: a thing. In the record: method, address, headers, body, for how long
net.head(answer: i32, out: i32, cap: i32) -> i32   // status and headers
net.connect(host: i32, len: i32, port: i32, how: i32) -> i32      // TCP, TLS from the first byte, or UDP: a thing
net.secure(socket: i32, name: i32, len: i32) -> i32               // ...TLS from now on, of one that began without
net.listen(port: i32, how: i32) -> i32             net.accept(socket: i32) -> i32
net.read(from: i32, out: i32, cap: i32) -> i32     // what has come, as much as there is room for; 0: that was all
net.write(socket: i32, at: i32, len: i32) -> i32
net.next(things: i32, n: i32, ms: i32) -> i32      // sleeps until a message is there (0), one of these has something (1 to n), or so long (n + 1)
```

(A stream has no whole, so `net.read` is the one `out, cap` that is not the border's "as much as fits, or nothing". `server.drop` closes any of
them. **All that waits here waits on the thread's own bell** and on nothing else, or the stop could not end it: `plugin-runtime.md`, "A thread that
is no game's".)

| | By | On Windows |
|---|---|---|
| HTTP and HTTPS, as a client | libcurl, which is there: `http::get` (`server/login/session_auth_curl.cpp`) with a method, headers and a body; it gives up within a fifth of a second when it is told to stop, a name that is being looked up too | WinHTTP, likewise - which cannot be given up |
| TCP, UDP | `base/platform_sockets.hpp`: listening, accepting, reading, writing, sleeping on several with a `Waker` are there; connecting, and looking up a name in a way that a stop does not wait for, are to be added | there, and never run |
| TLS over such a socket, from its first byte or begun later, as PostgreSQL's and MySQL's protocols do (which rules libcurl's out) | OpenSSL's `libssl`; the server links `libcrypto` alone, the other half of the same package ("Questions for the user", 8) | the same |
| a WebSocket, Redis, MySQL, PostgreSQL | the language's own library, over a socket of the SDK's that reads and writes like one of its own | the same |
| SQLite | compiled into the module, over WASI's files: it is built for WASI since 3.41 (2023), without its write-ahead log | the same |

**No SQL in the server**, then: each of the large clients is a dependency with a licence and a version, and all that they do is a protocol that a
library in the module speaks as well. What that costs is a megabyte of module, and SQLite at the speed of WebAssembly. If a measurement says that
this is not enough, SQLite in the server is a question for the user then, and would be calls of this thread like the others.

**What a language's own library finds there** is WASI's preview 1, in both places written by us and not the engine's (`plugin-runtime.md`, "What a
module may import", has the table and the reasons): in a game's instance the log, clocks and chance; on this thread files and a sleep as well, so
`std::fs`, SQLite and a language's `sleep` work without a word of ours. (WASI 0.2 and 0.3 are for components, and there are none here.) **The
folders are two**: `/plugin` to read (`plugins/<id>/`), `/data` to read and write (`<world>/plugins/<id>/files/`); and what a grant has added, by
its own path. Of sockets it has none worth the name: ours stand beside it.

## Between dimensions

Three things are wanted of another dimension, each by a way of its own.

**What is asked of everybody** needs no road: the roster is every game's (`Game::others_`, and its own rows), so `player.online` - who is on the
server, called what, in which dimension, in what mode, at what latency - is read on the spot. What the server has one of is in the store, and
answers on the spot too.

**What only shows somebody something**, wherever they are, and being kicked or fetched, goes by their UUID, and the server finds them:
`plugin-surface.md`, "Who comes, crosses and goes". It is there a loop later.

**What changes them**, and all else, is a message to the instance that has them:

```
mail.send(to: i32, hi: i64, lo: i64, at: i32, len: i32, tag: i32) -> i32
```

`to` is a word: a dimension (`hi` is its number), every other one, whoever has the player whose UUID that is, home, the plugin's `plugin_main`. It
is a `Note` of a new kind (`server/note.hpp`). The hub reads its header and hands the bytes to the game it names - or to the one the roster has the
player in, and once more if they have gone on (`Note::hops`) -, and the instance there hears it in its next loop, as a `message`. What one instance
sends another arrives in the order it was sent. A dimension that hangs (`Game::game_stands`), or that the plugin is not in, has nobody to hear it:
then, if there was a `tag`, whoever sent it hears `lost` with that, and nothing is kept for later. In the SDK this is `there`, a function that runs
where somebody is, and an answer is a message back:

```rust
#[there] fn heal(p: Player, points: f32) { p.set_health(p.health() + points) }

heal.at(uuid, 4.0);                                   // in whichever dimension they are
let place = place_of.at(uuid).await?;                 // ...and one that answers: a loop there, a loop back
```

**Whatever a call does to a player it does to one who is elsewhere, by the same word.** For each call of the table that begins with a player
`gen.py` writes a second one into the binding, that begins with a UUID: it puts the parameters into bytes and sends them to whoever has the player,
where a handler of the SDK's makes the call. So `/heal somebody` is `online(name)?.heal(20.0)` in every language, for stacks, modes and rights as
for hearts; the server knows nothing of it, and who wants to know what came of it can `await` it. (Where the plugin is not in that dimension nobody
is there to do it: `lost`.)

**It is a loop later where they are here, too.** A call that ran at once with one dimension and later with three would be a plugin that works for
its author and for nobody else. (Paper has Folia's schedulers as well, "internally handled to provide the same functionality as if you were running
Folia": one plugin for both.)

**No plugin has another dimension stand still.** The floor (`floor.hpp`) could answer in the same tick, and is for who may run commands
(`command-execution.md`, "Who may have a dimension stand still"): a plugin's timer that took it would tie every dimension to the slowest. A command
line that a plugin runs may take it, as anybody's of that level does.

## Between plugins

Two instances in one game are on one thread, and share nothing: a call between them goes through the server, which copies. There are two ways, and
which it is goes by who is spoken to. **To one, for an answer**: a service. **To whoever listens** - "a match is to begin: may it?" -: an ask of the
plugin's own, which is the border's `event.own` and `event.raise` as they are: a name, a number for it in this run, bytes that both sides know the
layout of, the same orders, flags and verdicts as for the server's own asks.

### Services

A plugin **offers** an interface by a name and a version; another **calls** it. Vault's lesson is that the interface outlives whoever fills it, so
it is a thing of its own: written down in the same kind of table as the server's (part 2), of which the same tool makes both sides' bindings and the
page that explains it. `economy` is one file, which any number of plugins offer and call.

```
who offers it:    service.offer(name: i32, len: i32, version: i32, flags: i32) -> i32       // a thing. It hears `called`,
                  service.answer(at: i32, len: i32) -> i32                           // ...and answers ahead of its return
the caller:       service.find(name: i32, len: i32, version: i32) -> i32             // a thing; kNoSuch: nobody offers that (yet)
                  service.call(service: i32, method: i32, at: i32, len: i32, out: i32, cap: i32) -> i32      // how long the answer is
```

(An answer is given there and then. What takes longer is two things: a method that begins it, and an ask of the plugin's own that says it is done.)

- **What it costs**: two crossings of the border and two copies, of a few dozen bytes as a rule. (To be measured: it is what a line of a sidebar
  pays for each placeholder in it.)
- **Versions**: a name with a major number is one interface for good; a minor number says how many methods it has, and only grows. A caller names
  the pair it was built with, and is satisfied by the same major and at least that minor. A method that is not there is `kMissing`, and the SDK
  turns that into the caller's own "not supported".
- **Of several who offer one** the first in the order of loading is asked; the operator may say another (`plugins.offers`: `["economy=coins"]`). One
  that has gone is `kGone`, and is found again when somebody offers it.
- **Only in the same dimension.** What offers something is in all of them, or the log says at the start which dimension's callers will find nobody.
  What its answers go by is the server's, and so in its store.
- **Whoever offers it may be in the middle of a call of its own** - its own ask, which a third plugin hears and answers with a question to it. By
  the border's rule it is not entered then, and the caller reads `kNotNow`; with the flag *nested* it is, and an economy says that.
- Calls lie on one another **eight deep** with the asks among them, one count for all (`plugin-border.md`, "One inside another"), and then a service
  is `kTooMuch`.

### Four that everybody needs

Written down with the server's interface and filled by nobody here: `economy`, `placeholders` (a name and a player in, a text out), `chat` (what
stands before a name and behind it), and `permissions`: which groups there are and who is in which, and what somebody who is not here would be
allowed.

**Whether a player may do something is no service, and nobody is called for it**: a right is a name with a number, and a player has a bit for it,
which a permissions plugin writes (`plugin-surface.md`, "Rights"). What of that is this file's: a plugin declares its rights in its manifest, with a
default; the bits lie in `Game::Player` and cross as they are. And how a permissions plugin lives with several dimensions: its groups are in its
store; at `rights?` the instance that has the player writes the bits; `/group add` changes the store and sends every other instance word, and each
writes the bits of the players it has - a loop later there, at once here.

## Coming and going

### What a plugin is on the disk

**`arena.wasm`: a module, whose manifest is a custom section named `plugin`**, as JSON. That is what is laid into `plugins/`, and what most plugins
are: one file to copy, and a manifest that cannot part from what it speaks of. A custom section is a nought, a length, a name and bytes, and may
stand behind everything else, so a tool that knows nothing of a language can append it. In Rust and C the source has it
(`#[link_section = "plugin"]`; `section(".custom_section.plugin")`), and what several places of the source say of it the linker lays one behind
another - so the section is one or more JSON objects in any order, which are one manifest together: lists are joined, and a key that is said twice
is a mistake. (Read in `rustc_codegen_llvm/src/consts.rs`, LLVM's `WasmObjectWriter.cpp` and lld's `wasm/Writer.cpp`, 2026-12-29.) `wasm-strip` and
`wasm-tools strip` take such sections away unless they are told not to, and what is left is no plugin: the server says so.

**`arena.zip` where there is more to bring**: `plugin.wasm`, the same module with the same section; `pack.mcmeta` and `data/`, which are a data
pack; everything else is what `plugin.resource` finds. Any tool makes one, and it is read by the reader there is (`packs::PackFiles`), with its
bounds: 16 MiB a file. A plugin brings its dimensions, enchantments, recipes, structures and advancements this way, for all of them are files in
vanilla: **what a data pack can say is said by a data pack**. The manifest is the module's here too. There is no second one that could say something
else.

- That pack is `plugin/arena` in `/datapack list`, above `vanilla` and below the world's own, so the operator's packs stand over it. It is on while
  the plugin is, and what it leaves behind when it goes is what any pack leaves (`data-packs.md`, "What a pack leaves behind").
- It has to be known before the packs are read (`packs::find_packs`), which is before there is a world: so the plugins' files are looked for ahead
  of that, and only their manifests read. For that nothing is compiled: a section says how long it is, and one steps from each to the next.

### The manifest

```json
{
  "id": "arena", "version": "1.2.0", "interface": 14,
  "about": "Matches of up to 24", "authors": ["..."], "site": "https://...", "licence": "MIT",
  "dimensions": ["minecraft:overworld"],
  "needs": { "maps": "2.1" }, "likes": { "coins": "1.0" }, "before": ["chat"],
  "offers": { "arena:matches": "1.0" }, "calls": { "economy": "2.0" },
  "background": { "threads": 1, "main": false, "hears": ["login"] },
  "wants": { "connect discord.com:443": "tells a channel who has won" },
  "options": [ { "path": "players", "whole": [2, 24], "is": 8, "about": "How many have to be here before the count begins" } ],
  "rights": [ { "name": "arena.start", "default": 2, "about": "Begin a match by hand" } ],
  "commands": [ { "line": "arena start <map:word>", "right": "arena.start" } ],
  "seats": 0, "memory_mb": 32
}
```

- **`id`** is `[a-z0-9_-]`, 48 letters at most, and is the namespace of all that is the plugin's: its data on things, its folder, its options, its
  pack. Two files with one id stop the start; what the files are called says nothing.
- **`interface`** is a number, the border's: the least that the plugin can do with. A server that has less cannot load it, and says which one could.
  (What the code was compiled with it says in `server.hello`: that may be the higher number, and never the lower - `plugin-border.md`, "The inbox,
  and a delivery".)
- **`protocols`**, `[779]`, where the plugin wants raw packets: those that it was written for. A server of another refuses it that door and not the
  rest (`plugin-border.md`, "Raw packets, out and in").
- **`needs`**: another plugin, of the same major version and at least that minor; without it this one cannot be loaded. **`likes`**: it goes ahead
  of this one if it is there. `before`: this one goes ahead of that. The order of loading is made of these, and of two that do not care the ids
  decide. A circle is a mistake, and is said with everybody in it.
- **`rights`**: a name, and who has it if nobody has said anything: `"everybody"`, `"nobody"`, or from which level on (`plugin-surface.md`,
  "Rights").
- **The commands stand in the manifest**, because a data pack's functions are read before there is an instance (`packs::read_packs`, with
  `Game::fill_commands`), and a function that says `arena start` would be none. Each is entered in every game's registry with one handler for all
  plugins (`cmd::Handler`), and `user` says whose it is and which. **The manifest declares a command, and `command.on` in the start says who hears
  it**, by the line as it stands there: the tree is not touched, whoever does it - C, an SDK, an instance that is made anew. An author writes the
  attribute and sees neither. One that nobody hears says so to whoever types it, and the log at the start. What is only known as it runs - commands
  an operator makes up - is added by `command.add`, and no function finds it before the next `/reload` (`plugin-border.md`, "A command line"). A
  first word belongs to who had it first: vanilla's, then in the order of loading; the other's is there as `arena:start`, and the log says so. A
  line that reaches into a dimension the plugin is not in (`execute in ...`) finds no such command there, and is told so.
- **A command may answer later**: it holds on to who asked by a number, for which the server keeps the `cmd::Source`, and lets go of it. An admin on
  RCON reads the answer when the last copy of that source has gone (`remote-console.md`, "How a line's answer comes back"), so one that is not let
  go of is an admin who waits: the SDK lets go as the function ends, and the server after a minute.
- **`seats`**: how many it may let in past a full server ("Who comes in"). They are there from the start, as rows of every table of players, whether
  anybody ever takes one.
- A key the server does not know is a warning.

### What it names and this server has not

- **A call.** The imports are looked through before the start. A word of an area of ours that this server has not is bound to a function that ends
  the instance which calls it (`plugin-border.md`, "Versions"): a plugin that could use one if it were there says the lower number in its manifest
  and asks `server.has`. An import that is nobody's: it cannot be loaded, and the log names it.
- **A name** - a block that a later Minecraft has not, a biome whose pack is not there. The log names each one once, with who names it and the
  version that has it not; the constant is "none" (-1) from then on, and the plugin goes on: every call takes a none and does nothing, and what was
  to be done with such a block has nothing left to be done to. To refuse a start for one of three hundred names would leave a server without its
  plugin on the day of every new version. An author who cannot do without a name says so (`required`), and then the start fails; and on a server for
  writing plugins (`plugins.strict`) it fails for every one that is not marked as *may be missing*, so a misspelt one is seen at once.

### As the server starts

1. `plugins/` is looked through - every `.zip` and `.wasm` in the folder itself is a plugin, and what is neither is passed over - and each manifest
   read, on the main thread, behind the options and ahead of the packs. **No folder, or nothing in it: nothing of all this exists** - no engine
   opened, no thread, no command, one null pointer in each game - and the server does not make the folder.
2. The options are read and checked, the order is worked out, what is not allowed is said. Rights go into the server's table of names, commands into
   every registry, ahead of the packs' functions.
3. The engine's library is opened, ahead of the workers, and each module's machine code mapped or made by the workers, while the world is opened
   (`plugin-runtime.md`, "From start to stop"): there is no game yet that would want them.
4. Each game makes its instances on its own thread behind `Game`'s constructor, in the order of loading - the imports, `_initialize`, `plugin_start`
   -, and then says `kReady`: so all of them are there before the first loop of any game.
5. Whoever logs in waits for a start that answered *later* ("Who comes in").

**A plugin that cannot be loaded stops the start**, with everything that is wrong in one list: a manifest or an option that is wrong, another plugin
or a number of the interface that is not there, an import of nobody's, a start that said no, trapped or took too long - and an engine that cannot be
opened, where there are plugins that want it, with what is missing and where it comes from. A server whose protection is missing is an open door,
and `access.md` has a list of bans that cannot be read end the same way; `"on": false` in `plugins/<id>.json` is how to go without, and
`--plugins.folder=` without any. (Bukkit logs an error and goes on: "Questions for the user", 4.)

### The small server

A match of 24 in a process of its own is what the rest is measured by. With one dimension and one plugin such a server has more than today: at the
start two files read and one mapped (the module, compiled before), a hook here and there; in memory one instance; in a loop two comparisons and what
the plugin asked to hear; a thread, if it has a background function, and then a second instance. **Asleep it has nothing more**: no timer wakes it,
and its thread sleeps too. What outlives the match goes to a database by the plugin's thread, and the stop waits for that ("The stop").

**A fleet shares one folder**: the map by `saving.world=false`, the plugin by `saving.plugins=false`, what differs on the command line - and the
machine code, which every server of the machine then has in the same memory (`plugin-runtime.md`, "Compiling, and what is kept of it"). Where the
servers may write that folder there is nothing to do: the first compiles, the others wait and map. **Where nobody may write it** - an image, a
folder that is mounted to be read, one of another user's - whoever makes it says `elaine --compile-plugins=true` as the last step, with the very
server that will run there, and again for each new plugin and each new server. Where that was forgotten each start compiles for itself: it works, it
costs every match the compiler's time and memory of its own, and the log says so with the line to type.

### While it runs: the loop of edit and try

`/plugin load`, `reload`, `unload <id>`, from the console or with level 4; and with `plugins.watch` (an option, off) the hub looks at the files once
a second, those in the plugins' own folders among them, and reloads what is another: save, build, and the server has it.

A reload, with who needs this plugin along with it:

1. The hub has a thread compile the new file: its own, as `packs::Keeper` makes one where there is but one worker for what is long. (Not a worker:
   one that compiles for seconds is one that a `/reload` waits for, with every dimension, and which fails after ten.) Wrong: the log says what, and
   the old one stays.
2. Every game is handed the module by mail, and changes over **at the top of a loop, behind its mail** (where `Packs::see_to_news` stands), when no
   call of any plugin is under way. The old one hears `unload` and may hand on bytes of its own - a match that goes on -, which the new one's start
   finds in its row.
3. What one game has done and another not yet is told apart by a number, how often it was loaded: a message of another number than the instance's is
   lost, an answer dropped, for the number of a function means another one over there. So nobody has to stand still.
4. For everybody who is there: `rights?`, then `enters!(was here)`.

Its data pack is read again with `/reload`; what packs say only as the server starts, with the next start.

**What makes that safe** is that whatever an instance has in the server is a *thing* of its own (`plugin-border.md`, "Things"), on one list
(`Owned`), and is let go of there, whether the instance was taken out or has trapped. What the surface gives it - boxes, bars, what one player alone
sees, holds on chunks, mob kinds, channels, rights - is in the table of `plugin-surface.md`, "What goes when the plugin goes", with how each goes
and what stays. Of a plugin's life there are these - and behind a trap, or while a start has answered *later*, there is a time in which one instance
is no more and the next not ready yet. (How that is done, so that at no moment there is neither: `plugin-border.md`, "Between one instance and the
next".)

| What | Until the next is ready | Then, and at an unload |
|---|---|---|
| what it hears | nobody is asked; what it *guards* answers no by itself; an ask that can wait waits for the next, while its time lasts | the bits of its events |
| what it said ahead: standing answers, with the areas they go by; `door.say`, `status.set` | holds: it is data, and wants no module | goes. The door and the status are the server's own again |
| its commands | the lines stay, and whoever types one is told to try again: so nobody is sent the tree anew (`Registry::version`) | the next one says who hears those of the manifest, and a line that it adds again as it was finds its node. What it has not taken up, and all of them at an unload, goes out of the registry, one form at a time and at the top of a loop where no run is under way (`plugin-border.md`, "What has to change in the server for it"): the version rises, and every kept line (`KeptLines::look`) and every client's tree follow |
| timers; tickets of its own; who asked by a command and waits | dropped, and let go of: what comes of them finds nobody | the same |
| services it offers | the caller reads `kNotNow` | `kGone`, until somebody offers it again |
| its thread | is not touched by what a game's instance does | does what was given to it - a balance on its way to a database is not lost by a reload -, ten seconds at the most, and hears `unload`; its answers find nobody. The next version's begins when it has ended, or when it was left behind ("The stop"): then what it still asks for is thrown away, and as it has its turn it hands its instance to a worker and is gone |
| a player's data, the store, what is on things | *stay* | *stay* |

And nothing else in the server knows an offset or a function of a module. Whoever adds something that a plugin can leave behind enters it in one of
the two tables.

### The stop

The server ends with 0, whatever a plugin does (AGENTS.md, "Testing rules"). In `Game::stop_with_the_hub`, and in what `Game::run` does behind it:

1. The loop is over. `stopping`: the players are there, and can be told something, sent to another server, given back their things.
2. They are put out as ever; `leaves!` for each, whose data goes into their file.
3. `stop`: the last word. What it writes to the world is still saved (`save_world` comes behind), what it gives its own thread is still done.
4. When all games have said `kStopped`, the plugins' threads do what was given to them, hear `stop` as well - to close what they have open -, and
   end. Then the hub writes the last of the stores.

**Each has a time.** A call has what a call has; all plugins of a game together have three seconds for 1 to 3, and who is not reached is named in
the log. The threads have until seven seconds behind the signal (`plugins.stop_seconds`): `docker stop` waits ten before it kills, if nobody says
otherwise, and the last files are written behind them. A `plugin_main` is told at once: whatever it waits for comes back with `kNotNow`. A task goes
on, and may wait for its database, for what is to be saved comes just now; when the time is over it is told in the same way. Who computes on is
ended by the engine a quarter of a second behind the word (`plugin-runtime.md`, "A thread that is no game's"). The log says how many tasks of whom
were not done.

**One that does not end is left behind**, and the exit code is 0. That is a request of WinHTTP's, which nobody can wake, and on a machine that is
full any thread of the lowest kind: it comes to its end only when it has its turn, and cannot be raised for it without privileges. It is waited for
until a second behind its time, and then named and left, as `ServicesKeys::stop` leaves one. So **it owns or shares all that it touches**: its
instance, the module and the engine; its tasks, both rings and the bells at their ends; the count that `store.moved` reads; its options; its
folders, sockets and requests. And then the program ends by `_exit`, behind its last file, for nothing may be taken apart under a thread that may be
anywhere: neither what `main` has, nor what is static, nor what a library undoes as a program ends (OpenSSL did before 4.0).

## When something goes wrong

| What | What it costs | What is left |
|---|---|---|
| **an error of a call** (a handle of nobody, a place that is not loaded, something not allowed) | nothing: it is what the call returns | everything |
| **an exception**, in a language that has them: a script's, and C++'s | the call: it is caught where the server called, what and where is said (`server.fault`), and the answer is *failed* | everything |
| **a trap** - Rust's `panic`, an index out of the memory, a division by nought, a stack that ran over, a call that took too long | the call, **and the instance**: it is entered no more, and what stands below on the stack in it is not returned into. At the next place of the loop where nothing is under way another is made, whose start reads that one has trapped | a player's data, the store, what is on things; its rights; its commands, which nobody is sent anew |
| **three traps within ten minutes** in one game | the plugin gives up there: it has no instance until somebody reloads it. The log and the operators are told, by name | the same; the other games' instances go on |

**What was being asked** when a handler broke goes on as if this plugin had said nothing - or as if it had said no, where its subscription *guards*
(`plugin-border.md`, "A module that falls over"). And **what it guarded stays guarded, what it said ahead goes on holding** (the table under "While
it runs"): until another instance is ready, a loop as a rule - and of a plugin that has given up for as long as nobody reloads it or takes it out,
which is said with the line to type. A protection that fell over in the middle of a tick is still one.

A match whose memory is gone cannot go on; a start after a trap is where its plugin sends everybody home.

**Why not go on with the instance.** What Bukkit's authors are used to - the listener failed, the plugin lives - is an exception, which unwinds. A
trap does not: what was half written stays half written, a lock stays taken, the stack in the module's memory is where it was. Every later call
stands on that, and fails in a place that has nothing to do with the mistake; of what LLVM compiled it is not even defined (`plugin-border.md`). Who
runs very many Rust modules came to the same: after an abort "there is no possibility of state recovery at all", and the instance is made anew
(Cloudflare, "Making Rust Workers reliable", 2026-04-22). It counts for the first SDK above all. Rust as it is installed compiles for WebAssembly
with `panic=abort`, and to unwind takes a nightly compiler and a standard library built for it (rustc's book on `wasm32-unknown-unknown`, read
2026-12-29; the engine has switched on what that would need: `plugin-runtime.md`, "Which features are on"): so there **every panic is a trap**, and
costs what the dimension's row of the first table says, and no more.

A script is better off: its engine catches what it throws inside of the module, so there it is as on Bukkit ("Scripts"). TinyGo can recover a
`panic` since 0.43, by what its goroutines are made with (its changelog; its manual still says that it cannot, 2026-12-29). In every other language
here a mistake is a trap.

**On its own thread** an instance that has trapped takes the thread along: the ticket's `done` says `kGone`, a worker lets go of the instance, and
the next task has both made anew - a new thread, for the old one could not make an instance any more without holding what a tick may want. A
`plugin_main` that trapped is begun again in the same way, at once. Three times in ten minutes is the end here too.

**A plugin that is `needed`** (`"needed": true` in `plugins/<id>.json`) and gives up stops the server, in order, and with an exit code that is not
0: whatever watches over a fleet starts another. The default is that the server goes on.

## What a plugin may do, and how much

A module can reach nothing but what it is handed. That is more than Bukkit ever had - there a plugin is a program with the server's rights - and the
point is to keep it without having whoever runs the server sign forms.

**Every plugin may**: everything of the game in the dimensions it is in - blocks, entities, players, inventories, chat, commands of its own, and any
command line up to level 2, for whatever those do it could do by calls; its options, its store, its files, its thread; other plugins.

**A grant** is for what reaches out of the game, or over the operator's head:

| `wants` | What for |
|---|---|
| `connect <host>:<port>` (`*.example.com`, `*`) | HTTP, a socket. A name that stands for this machine or for a private net has to be allowed as that, or a plugin's web request could reach the router behind it |
| `listen <port>` | a socket that waits for others |
| `console` | a line of level 3 or 4 - operators, bans, the whitelist, stopping, the server's files -; to let somebody in whom the server's own door keeps out. (Also for a line that is run as a player who might: an operator's rights are no plugin's to borrow) |
| `packets` | raw packets, read and sent |
| `addresses` | from where a player is connected: otherwise the field is empty |
| `read <path>`, `write <path>` | a folder outside of its own |

**`kNotAllowed` goes by these and by nothing else.** The row of a call says which it wants - `packet.*` one, `net.*` one by its host, `command.run`
by the line's level -, the trampoline looks at a bit of the plugin's, and a denial on the console is there with the next call.

How this stays no chore:

- **Most plugins want nothing.** One that does is loaded all the same, and those calls say "not allowed"; the log has, once:
  `arena wants: connect discord.com:443 - tells a channel who has won. Allow it: plugin allow arena`. That line, typed once, is the whole of it: it
  goes into `plugins/allowed.json` and counts from then on, there and then. A new version that wants more is asked about that alone.
- **What the operator writes, the operator has allowed**: what stands in an option of the kind `address` or `path` may be connected to, or read.
  Nobody writes the database's address twice.
- **Who wants it as on Bukkit** says so once: `"plugins": {"allow": ["*"]}` in `elaine.json`.
- Zed, an editor whose extensions are WebAssembly, has the same two halves: what an extension may do is a list in the user's settings, and a call
  that needs more fails (zed.dev, "Extension Capabilities", read 2026-12-29).

**How much**, whoever it is:

| What | How much | Then |
|---|---|---|
| one call into a module | a second of its own (`plugins.call_ms`). A start ten, while the server starts; one that is made while it runs is a call like any other, for a tick waits for it: what takes longer answers *later*, or is a task | a trap, at most a quarter of a second behind (`plugin-runtime.md`, "One that does not return"); the other dimensions have gone on meanwhile. (Vanilla gives a whole tick a minute, `max-tick-time`, and then ends the server) |
| the same call with what the server does in it, which is not counted as the module's: fills, lines that wait for another dimension (`long` in the table) | ten times that, or a loop around `block.fill` would have no end | the same |
| calls inside one another | eight: asks, plugins' own asks and services together (`plugin-border.md`, "One inside another") | nobody is asked any more; a service is `kTooMuch` |
| all calls of a plugin in one tick | no end. Over ten milliseconds (`plugins.slow_ms`) the log names it, once a minute, with the event that took longest | nothing: a hook that is passed over because somebody was slow is a block that was not protected |
| an instance's memory | 64 MiB (`plugins.memory_mb`), or what the manifest says if that is less. A language that has a collector of its own has its heap in there | it cannot grow; most languages then trap |
| a player's data; a store; a file it writes whole | 64 KiB; 64 MiB (`plugins.store_mb`); 16 MiB | `kTooMuch` |
| messages of one instance in a loop; tickets it holds; tasks that wait; its own threads | 1 MiB, for joins go through the hub too; 4096; 1024; 4 and a `plugin_main` | the same |
| lines in the log | 100 a second, after the first thousand | "...and 3412 more of arena" |
| traps | three in ten minutes in a game | it gives up there |

These are bounds against a mistake, set so that nobody who works meets them; each can be raised for one plugin in its `plugins/<id>.json`. What a
single call may carry - cells, rows, letters - is `plugin-border.md`'s ("Limits").

## For who runs the server

**`elaine.json`** has a group `plugins`, of what is said for all; what is one plugin's is in `plugins/<id>.json`: `on`, `needed`, `options`, its own
bounds. (A hundred plugins' settings in one file would be nobody's.)

| `plugins.` | Default | |
|---|---|---|
| `folder` | `"plugins"` | where they lie; empty: there are none |
| `off` | `[]` | ids that are left out |
| `allow` | `[]` | grants for all: `["*"]` is as on Bukkit |
| `offers` | `[]` | which plugin is asked for a service, where several offer it |
| `compiled` | `.compiled` in that folder | where machine code is kept (`plugin-runtime.md`) |
| `call_ms`, `slow_ms`, `stop_seconds` | 1000, 10, 7 | the times above |
| `memory_mb`, `store_mb` | 64, 64 | the sizes above |
| `watch` | `false` | a plugin whose file is another is reloaded, or a file in its folder `plugins/<id>/` |
| `strict` | `false` | for whoever writes one: a value that is none of its kind is a trap and no line in the log (`plugin-border.md`, "What comes back"), and a name that is not there ends the start |
| `trace` | `[]` | ids whose every crossing is written down, with its values (`plugin-border.md`, "One table") |
| `debug` | `false` | for a debugger that steps: other machine code, and no limit on a call (`plugin-runtime.md`, "What a plugin took") |

With them `saving.plugins`; and two that are no options but ways to start: `--compile-plugins=true` and `--plugin-test=<id>`.

**`/plugin`**, for level 4, and there only where there are plugins - without them it is no command, as in vanilla:

| | |
|---|---|
| `list` | `3 plugins: arena 1.2.0 (0.21 ms a tick), coins 2.0 (0.02), chat 0.9 (gave up in the_nether)` |
| `info <id>` | what it is, by whom, where it is loaded, its memory in each dimension, its threads, its store, what it wants and may, what it offers, how often it was passed by, which options are not at their default |
| `allow <id> [<what>]`, `deny` | above |
| `load`, `reload`, `unload <id>` | "While it runs" |
| `log <id> (debug\|info\|warn)` | which of its lines are written |

**What each costs** is said in three layers, each for what it is worth. *How often* is counted for every call and every delivery, always
(`plugin-border.md`, "What is checked, and when"). *How long*, for `list`: one loop of sixteen is timed, two looks at the clock a delivery. *Where
exactly*: while `/perf` records, every crossing is timed, both ways (`plugin-runtime.md`, "What a plugin took"), and `server/profiling.txt` has a
table with a line for each plugin, dimension and event. The time is part of the phase it was spent in, so a slow phase says who made it slow.

**The log**: `[12:00:01.123 INFO] arena: ...`, with `arena (the_nether):` where there is more than one dimension.

## For who writes one

### Languages, in order

What each language is worth here - size, speed, what it asks of the engine - is `plugin-runtime.md`'s, "The languages". These get something of ours,
in this order:

| | For whom, and why |
|---|---|
| 1. **The C header**, generated | the interface at its plainest, what the tests are written with, and the way in for any language that nobody here thought of; C++ and Zig begin with it. clang, and no library |
| 2. **Rust**, the first SDK | who writes something large, or something that is heard with every step of every player: small modules, no collector, attributes that write the manifest, `async` without a runtime of its own. Stable Rust; a panic is a trap (above) |
| 3. **Scripts**, in JavaScript | who comes from Bukkit, who has a server and no toolchain, who wants to see something today: save, and it runs |
| 4. **TinyGo**, when somebody asks for it | who wants a compiled language with a collector and without Rust's rules. It needs nothing of the engine: its collector lies in the module, and stops the tick for as long as it takes, which grows with what the plugin keeps. Its goroutines would sleep in the tick, so an SDK does without them |

**Kotlin and Java are not on it**, and what else needs the engine's own collector: that is switched off, and a module that asks for it is not loaded
(the user, 2026-12-29; `plugin-runtime.md`). Nor are AssemblyScript - it looks like TypeScript, and has no closures, no exceptions and no `async`
(its own page on that, read 2026-12-29), which is what one writes a plugin with; a script has all three - and C#, whose every instance takes 23 ms
and 50 MB to start (`plugin-runtime.md`).

**What the manual tells who writes Java or Kotlin.** First, and in as many words: there is no road of their own here, and none of the JVM's
libraries comes along. Then what does come along, which is most of what they know: events with an order and a no, commands, a scheduler, data on
things - "For who comes from Bukkit" is written for them, a line for each. Then where to begin: **with a script**. It reads at first sight to who
writes Kotlin, nothing has to be installed, and a change is there when the file is saved. Rust is for what a script is too slow for, and is learned
and not picked up. And a plugin may be both: a script that asks a service which a module in Rust offers.

**A binding** - the lower half, records and calls, that `gen.py` writes - is made for C and Rust; for scripts it is a table of names and thunks.
Another language gets one from us when somebody brings `arena` in it and CI builds it, for one that nobody runs is a promise that nobody keeps.

### Scripts

**`scripts.wasm` is a plugin of ours like any other**, written with the Rust SDK, with QuickJS in it (MIT; 0.19.0 of 2026-12-23 can be built as a
module that is no program). Whoever wants scripts lays it into `plugins/`, and the scripts into its folder, `plugins/scripts/`: each `.js` there is
one. It knows every call and every event by its name (`plugin-border.md`, "One table": names and thunks), and has the Rust SDK's words above them.

- **Save, and it runs**: with `plugins.watch` a file in that folder that is another has the plugin reloaded, as any ("While it runs"). Players' data
  and the store are there afterwards.
- **A mistake costs the call**, and the log has the script, the line and the stack. One that does not come to its end is stopped by QuickJS too
  (`JS_SetInterruptHandler`), after half a second and so ahead of the watch: the other scripts lose nothing by it.
- **A script's own** are its name, which is the file's; what it keeps, below `scripts.<name>`; its options, in a `.json` beside it. **All scripts
  share** one instance a dimension, its memory, one thread for what waits, and the grants: the manifest is one and cannot know which address a
  script will want, so the operator names it: `plugin allow scripts connect discord.com:443`.
- Its commands are added as it runs, so a data pack's function finds none of them before the next `/reload`.
- **How fast**: some forty times as long as C where it computes (`plugin-runtime.md`), and no longer than anybody where it calls, for that work is
  the server's. A handler is some microseconds, by a guess: nothing for a command, a click, a death, a line of chat, and too much for each step of
  500 players. But what most plugins want of steps and blocks is said ahead - standing answers, areas, filters -, and that costs a script what it
  costs Rust.
- An editor knows the words: `gen.py` writes them as a `.d.ts`, by which plain JavaScript is completed and checked. Who writes TypeScript has its
  own compiler make the `.js`.

### What an SDK has above the bindings

Bindings are generated (part 2). An SDK is what makes them pleasant, and is written by hand, once a language:

- handles as types; names of blocks and items as constants that find their numbers at `load`; texts;
- **the plugin's state in every handler**, as `&mut self` in Rust: that holds because the border enters no instance that is in the middle of a call.
  Where a plugin marks anything *nested*, every handler of it has its state shared instead (`&self`, and what changes lies in `Cell`s): the macro
  sees them all, and does not compile the other. In a script nothing looks different, and the manual says what *nested* means;
- **a player's data, the store, `there`, `background`**, as above; tickets as the language's own `async`; the heap of timers;
- options and kept data as the author's own types, by the names of their fields: one that is new is at its default and one that is gone is passed
  over, so a plugin's own old data needs no conversion;
- the manifest, out of the source; a stack in the log where something breaks.

**An SDK has no secret with the server**: whatever it does is done with documented calls, or the next language cannot.

**The documentation** is of two kinds. What there is to call and to hear is generated from the interface's table, as `mcgen` writes the site's
lists: a page for each, with what it returns when it cannot, where it may be called, and the same three lines in every language. How to think is
written by hand and is short: "Whose is it?" is its first page, the two plugins above its second, and the table for who comes from Bukkit its third.

### Edit and try

`plugin new arena` - the SDK's own little tool - makes a project that builds: an event, a command, a test; and a folder `run/`, in whose `plugins/`
the module is a link to what the toolchain writes. A server that is started there has each build as it is made, with nothing to copy or to pack:
`elaine --plugins.watch=true --plugins.strict=true --online-mode=false`. With an empty flat world that listens after some forty milliseconds (42,
the fastest 23: `data-packs.md`, "What it costs"), so **the real server is the test bench**, and no SDK needs a pretended one:
`elaine --plugin-test=arena` starts it without a port and with no world on the disk, runs the module's functions that are marked as tests, tick
after tick, once with one dimension and once with three, says what failed and where, and ends with 0 or 1. What a test needs beyond that - a player
who is none - is not designed here (`game-tests.md` is the neighbour).

**A trap is a line in the author's file**: a module that has its line tables (DWARF; Rust's `debug = "line-tables-only"`) is logged with file and
line for each frame (`plugin-runtime.md`, "What goes wrong in a module"); one without, with the functions' names and offsets, which the author's own
build turns into lines (`plugin trace arena.wasm 0x1a2b ...`). A debugger that steps: `plugins.debug`.

### The promise across Minecraft versions

| What a plugin uses | What is promised |
|---|---|
| the interface: typed calls and events, names of things | a module built today runs on the next Minecraft version as it is, and on every server whose interface has at least its number (`plugin-border.md`, "Versions": what is released never changes, and what the game no longer has stays and answers its none) |
| a name that Mojang changed or took away | one that is another now is found (`name.find` knows from which version the module's names are); one that is gone is said at the start and is "none" ("What it names and this server has not") |
| its own kept data | is the plugin's; a stack in it is brought up to this version as any is (`old-versions.md`) |
| the wide doors: raw packets, tags as `/data` has them, command lines, a data pack | nothing: they are Mojang's. A plugin that wants `packets` says for which protocols it was made, and another server refuses it that door and not the rest |

Held by the tests: a module built with each number of the interface that was released stays in the suite, as text.

### Being published

A plugin is a file that its author puts wherever they like: as a rule a release on a page of their own. **The form is not bent to any site** (the
user, 2026-12-29). Modrinth was looked at that day - its API, its backend as it is published (`github.com/modrinth/code` at `40db6f53`), its rules
(last modified 2026-08-13), the requests by their numbers -, and this is for whoever asks again. It takes `.jar`, `.zip`, `.litemod`, `.mrpack` and
signatures, 500 MiB each, and no `.wasm` (`util/ext.rs`). Every version names one of twenty-nine loaders, by which its archive is searched for a
manifest of a fixed name (`plugin.yml`, `velocity-plugin.json`, `pack.mcmeta`: `validate/`); none of them is ours, and to name another's is against
rule 5.1. A new one is entered by the team and asked for by an issue: of one platform a member wanted "5 examples of plugins created for this loader
by different creators" first (4286, 2025-08-29); for the plugins of Pumpkin, a server in Rust, there is a request since October 2026 (8019) and no
answer of the team's; and a contributor doubts that a review which knows vanilla's files and Java could read such plugins at all (7798, 2026-12-27).
Rule 6 keeps out projects that are "primarily or entirely a product of AI output": it is about what is published there, a plugin, and not about the
server that runs it. What could be there today is an `arena.zip` whose data pack is of use by itself, as the data pack that it is.

**If a site is ever to have them, a tool wraps the module** in an archive with whatever manifest that site looks for. Nothing that the server reads
would change for it.

### Licences

`PLUGIN-EXCEPTION` lets a plugin have any licence if it contains no part of the server "other than what the Plugin Interface itself gives to a
plugin". **An SDK is inside every plugin that uses it**, so it must neither be GPL nor leave a doubt:

- the table of the interface, what is generated from it, every SDK, the templates and the examples are **0BSD**: no copyright line has to go along
  with a `.wasm`, which MIT and Apache-2.0 would ask and hardly anybody would do. The table too, so that a binding which somebody else makes from it
  is in no doubt either;
- they lie in one directory, `sdk/` - the table in `sdk/interface/`, its lock beside it (`sdk/interface.lock`) -, with a licence file of their own,
  and each file says it (`SPDX-License-Identifier: 0BSD`); `tools/ci/checks.sh`, which wants GPL-3.0-or-later of every source file, learns that one
  exception. So one commit changes the interface and everything that is made of it;
- the generator, `tools/plugin/gen.py`, is the server's, and GPL. That what it writes for plugins is not, is said in it and in each file it writes.
  (What it writes for the server's own side - trampolines, checks - is the server's.)
- `docs/plugins.md` says in one sentence which files *are* the Plugin Interface, for that is what the exception goes by ("documents as its plugin
  interface"). Its text needs no change.

(A programmer's reading of a licence, and no lawyer's.)

## Where it would lie

| Where | What | Pattern |
|---|---|---|
| `src/server/plugins/manifest.*` | the section read, the rows of options, the order; pure, and tested without an engine | `server/options.*` |
| `src/server/plugins/keeper.*` | `plugins::Keeper`, the hub's: which there are, compiling, reloading, what is allowed, the threads, who hears a login | `packs::Keeper` |
| `src/server/plugins/plugins.*` | `Game::Plugins`: a game's instances, their phase, their things, tickets, timers | `Game::Packs` |
| `src/server/plugins/stores.*` | the stores, in `server::Shared` | `server/commands/storages.*` |
| `src/server/plugins/thread.*` | a plugin's own thread: its rings, tasks, what it may call | `server/remote_console.*` |
| `src/server/plugins/net.*` | HTTP and sockets for that thread | `server/login/session_auth_curl.cpp` |
| `src/base/platform.hpp` | the lowest kind of thread there is, and one that cannot be had without ending the server | `set_thread_background`; `server/console.cpp` |
| `src/server/commands/plugin.cpp` | `/plugin` | `server/commands/datapack.cpp` |
| `sdk/` | the interface's table and its lock, the header, the SDKs, templates | - |

The functions behind the calls lie beside them, a file an area (`plugin-border.md`, "The functions behind the calls"); the engine is `src/wasm/`
(`plugin-runtime.md`).

`AGENTS.md` changes in two places. Rule 1's list of mutexes gains two: **the stores, one a plugin, and the table of rights' names**
(`plugin-surface.md`), which only a start and a name that is new ever write. "Plugins" says "an instance a game, and one on a thread of its own for
what takes long", which is a thread more in the list of threads. `dimensions.md` gets four rows in "Who owns what", where a new piece of state is
entered before it is written, beside the two of `plugin-runtime.md`:

| What | Whose | The others |
|---|---|---|
| Which plugins there are, their manifests, options; what each may; who hears a login | the hub (`plugins::Keeper`), which writes `allowed.json` | every game the same, whole and never written again; another comes by mail |
| What an instance has in the server: its things | its game; of a plugin's own thread that thread | never see it |
| A plugin's store | `server::Shared`'s, behind a mutex for each plugin | every game reads and writes it there; the hub too, for the plugin's own thread, and writes its log |
| A plugin's data of a player, their rights | the game that has the player (`Game::Player`) | - |

## How it is tested

| What | With what |
|---|---|
| **the border**: every call with every number | `plugin-border.md`'s, generated from the table: a function that is added is attacked from that day on |
| what is read of a file before anything runs | Unit tests of the manifest alone, which knows no engine: a section of any bytes, one that is a hundred megabytes, two of them, options out of their range, a circle of `needs`; a manifest in pieces; an archive without a module |
| the machinery: load, trap, hang, memory, timers, tickets, the stop | Unit tests with modules as **text**, in the test (`(module (func (export "plugin_start") (result i32) ...))`), assembled as it runs by the engine's own reader of the text format. Nothing binary is kept, and what is tested stands beside the test |
| scenarios, with a client | Small plugins in C (`tests/integration/plugins/*.c`), with the generated header and no library, built by CMake with `clang --target=wasm32` and `wasm-ld`: both are on this machine (23.1.7), and have to be in CI's image. Without them the scenarios say that they were not run |
| **that a hook changes nothing** | **`run.py --plugin silent`: all scenarios there are**, with the module that hears everything and says nothing; and the *restless* one, which does the worst it may in every ask (both `plugin-border.md`'s, "The order to build it in"). An event in the wrong place, a tag that is put together too early, a row that moved under a call show there, without a test of their own |
| threads: the store, the plugin's own, messages | The ThreadSanitizer build (`dimensions.md`, "What is to be measured, and how it is tested") over the unit tests and the scenarios `plugins_*` |
| that nothing is there without plugins | `tools/idle_cost.py` before and after; a scenario that counts the server's threads and asks for `/plugin` |
| the SDKs | each has the same plugin, `arena`, built by its own toolchain in a job of CI's own, and not by the gate |

Scenarios of this part, each seen to fail first:

- who joins is greeted, once, with one dimension and with three; a player's data crosses, dies, comes back, and is in the file;
- `/pay` from two dimensions at once a thousand times, and the sum is what it was; a store after a restart, and after the server was killed;
- a login refused, let in with something along, held until a start is through, given up; heard at home and on the plugin's own thread, there while
  the overworld is in a tick of a second; one whose client hangs up while it is asked;
- a timer over `/tick freeze`, `step`, `sprint`, and on a server that sleeps; a player's over a portal, and an entity's;
- a trap in a hook, and the match is gone and the kills are not; that nobody is sent the tree of commands behind it; a guarded ask in the loop
  between the two instances; three of them; a call that never ends, in a start, in an event, in `stop`;
- a task that is out as the server stops, and one that does not come back: exit code 0; two tasks on one thread, in their order; a task that traps,
  and the next one; a thread that the system will not give, and one that computes past its end and is left behind: 0 as well;
- a reload with a menu open, with a task out, with a player between two dimensions, of a plugin that another needs; a row of "What makes that safe"
  each;
- not allowed, allowed, denied again; an address out of an option; a line of level 2 and one of level 3.

**A scenario's server ticks when it is asked to** (`tick-on-ping`), and only when nothing is under way: `Hub::when_asked` asks the workers and the
console for that, and has to ask the plugins' threads as well, or a test that waits for a task counts ticks that nobody meant.

## Why not the other ways

- **One instance for all dimensions**, entered by whichever game has something to say, behind a lock: Bukkit's object again, and WebAssembly allows
  it. It ties the dimensions together where they were taken apart: while the overworld is in a handler for ten milliseconds, the nether waits ten
  milliseconds to break a block; and a game that holds the lock and takes the floor waits for one that waits for the lock. What it would buy is a
  field that is the server's. But the players and blocks behind it would still be out of reach but for one dimension's, so code that walks all
  players would work or not by who called.
- **The plugin on a thread of its own, told everything by mail**: no event could be answered, and refusing one is what most plugins are for.
- **Files, HTTP, sockets as calls with an answer later, in a game's instance**: each needs its own buffers, its own way to be given up, its own way
  to say how far it is; protocols would be read in the tick; and every library an author knows is written to wait. One thread that may wait makes
  plain calls of all of them.
- **WebAssembly's own threads** (shared memory): most languages have none there, and it would bring back the one mistake that this model has no room
  for.
- **Asking the plugin for a player's state as they leave**: a call of every plugin in the middle of a portal, state that is lost with a trap, and
  nothing for a reload. Bytes that already lie in the server cost none of that.
- **Server-wide state with one owner, by mail**: "The store".
- **An archive always**, with a `plugin.json` in it: a second file that can say something else than the module, for plugins that have nothing to
  bring - and one more step each time that an author tries something.
- **Commands from everywhere for a plugin that is in one dimension**: they would be answered a loop later, and could not touch who typed them.

## Where the parts met

Four wrote at once, and this is what this file said otherwise in the first round. (R is `plugin-runtime.md`, B `plugin-border.md`, S
`plugin-surface.md`: with whom it was brought together.)

| The matter | It said | It says |
|---|---|---|
| What a plugin is on the disk | a module, or an archive where there is more to bring | the same. For some hours it was an archive for all, with a manifest of its own, since Modrinth takes no bare module; the user dropped that wish and the archive with it: a `.wasm` is more convenient to lay in, and if a site does not take it, it does not (2026-12-29) |
| How an instance is entered | an export for each thing it hears: `load`, `wakes`, `message`, `done`, `called`, `task`, `unload` | `plugin_start`, then the border's one door; what is one instance's alone has kinds of its own there (B) |
| Its calls | `store_get`, `wake_at`, `task`, `connect` and their like, each with its own way to answer | an area and a word, the border's kinds of parameter, `out, cap`, and its codes (B) |
| A login: where it stands | behind the server's own door, so nobody could be let in | with the door's answer in its hand, and what a yes needs to travel (S; seats and the two later looks at the lists are found here) |
| ...who is asked | all at once | one after another, in their order, each seeing what was said before it (B) |
| ...where it is heard | home | home, or the plugin's own thread, if the plugin says so |
| ...if the plugin says nothing, or breaks | refused | the subscription's *guards*, which every SDK sets there (B) |
| Between an instance that trapped and the next | everything it had was gone | what guards goes on guarding, and what was said ahead goes on holding |
| To act on somebody who is elsewhere | a function of the author's own (`there`) | that, and every call that begins with a player once more for one who is elsewhere, written by `gen.py` (S asked) |
| What stands between the login and the world | not said | `configures?`, heard where the logins are, each task with its own time (S asked) |
| Rights | two bits a player, asked of a service `permissions` where they were not known | bits that a permissions plugin writes, and nobody is called (S). The service is what other plugins ask of it: groups, who is offline |
| Lines that a plugin runs | the grant `console` for any that is not the player's own | none up to level 2; from 3 on the grant |
| Where `leaves!` stands | as somebody is marked to go, and an `enters` again if they could not | where the departure is carried out, so one that is taken back is heard by nobody (S) |
| A player's seat | the low 24 bits of a handle | a field beside it; a handle is opaque (B) |
| A chunk for the plugin's thread | `task_chunk`, a chunk as it lies | a copy that goes along like any thing, read by `chunk.cells` (S, B) |
| How deep calls lie in one another | sixteen services | eight, whatever they are (B, R) |
| Limits | a second; ten for a start | the same, and what the server does in a call counted apart, up to ten times as much (R). A start in a server that runs is a call like any other |
| Compiled code; WASI; what a language is worth | sketched here | R's; here is where the code lies, and what a fleet does |
| The interface's number | `"1.4"`, and what has to go goes with a major number | one number; the manifest says the least the plugin can do with; nothing goes (B) |
| A command's handler | one for all, found by the manifest | `command.on`, as the instance starts (B) |
| Kotlin, Java | promised, behind Rust | given up, with whatever needs the engine's own collector (the user, 2026-12-29); scripts are what comes behind Rust |
| A plugin's thread that computes | in the background, as the workers are | behind the workers as well; and it holds no mutex, for the hub asks the store for it (found over the user's question: "If there are not enough threads"). So it ends with its instance, and may be left behind at the stop (R) |
| A timer of a player's, of an entity's | not said | the first goes with the player, the second ends with the entity (S asked) |
| The modules of the tests | `ears` | *silent* and *restless* (B) |
| The licence of the table | with the SDKs | the same, and now B's too; the generator stays GPL |

No ruling is left unfollowed. In two things this file goes further than was ruled: what holds between two instances, and `plugin_main` for `main`
(its reason stands under "The start").

## The order to build it in

Each step ends in something that can be tested, and the server without plugins stays what it is. (`plugins.md` has the order of all four together.)

1. **One plugin that says hello.** The folder, the manifest, the start, `stop`, the log; a call that never ends, in each of the two. The C header.
   (With part 1's and part 2's first steps.) *Tested: it is loaded; the start stops where it cannot be; exit code 0; no folder, no thread.*
2. **Its hours**: `wakes`, `tick`, `tick_ends`, the phase in `/perf`; tickets; a trap and the instance behind it, with what guards between the two;
   commands out of the manifest; `/plugin list`, `info`. Rust's binding, and an SDK that begins.
3. **Every dimension**: an instance a game; home; `online`, `offline`, `enters`, `leaves`; a player's data, which cross; messages, `there`, and a
   call for one who is elsewhere. *With this step a match can be written, but for its database.*
4. **Options**: `plugins/<id>.json`, the command line. `plugin.resource`.
5. **What is kept**: a player's file 24; a stack's, an entity's, a block entity's; the store in memory, then its log; `file.write`. A chunk's
   (version 8) last.
6. **Its own thread**: tasks, `plugin_main`, WASI's files, sleep, HTTP; the stop with its times. `allowed.json`. Then sockets and TLS.
7. **What no dimension hears**: `door.say` and the status; `login?`, at home and on the thread, with what it sends along; the leave to come in, and
   its seats; then `configures?`, `ping?`.
8. **Between plugins**: services, plugins' own asks, the four interfaces written down.
9. **While it runs**: `load`, `reload`, `unload`, `watch`; the two tables of what is let go of, a scenario a row.
10. **`arena.zip`**, with a data pack. `--plugin-test`.
11. **Scripts**: `scripts.wasm`. It can begin behind step 3, and has each area as that is there. Then TinyGo, if somebody asks.

The *silent* run stands in the gate from the first event on, the *restless* one from the first ask.

## What is to be measured

No number of a plugin's own is claimed here. On the user's machine, release build:

- a start with 0, 1, 10 and 100 plugins, with one and three dimensions, compiled already and not; the memory of each (`tools/idle_cost.py`, with
  `--plugins N`), asleep too; what a plugin's thread takes that sleeps. (If instances in dimensions that nobody is in come to count, they could be
  made with the first who comes; their start would then run in a tick.)
- a loop with a hundred instances that want nothing; with a thousand timers of which fifty are due;
- `store.add` from one dimension, and from three at once on one key; `store.get` of 100 bytes; how long the mutex is held as a record is made;
- `player.kept`, `player.keep` of 200 bytes; a crossing with and without data;
- a service called with 32 bytes, there and back;
- from `task.begin` to `done`, for a task that does nothing: how much more than a loop it is;
- a login that a plugin answers at once, at home and on its own thread, as against none that hears it; ten thousand pings of a status that a plugin
  has set;
- what counting the calls takes, and timing one loop of sixteen;
- the ticks of a full server while its plugins' threads compute, twenty-five for each processor: with a niceness of five, and as `SCHED_IDLE`; and
  of one server while another in a group of its own does;
- a `store.add` that a plugin's thread asks the hub for;
- a script's handler that does nothing, and one that makes ten calls.

## What this needs of the other parts

Nothing any more. What was asked of them in the first round and the second - the runtime's watch over a thread that is no game's, a login's row with
what is sent along, the game's own time in the head of a delivery, what holds between two instances - they have. What none of the four has is a
player who is none, for a plugin's tests ("Not looked at").

## Questions for the user

Answered on 2026-12-29: 1, a thread of a plugin's own - *yes*; 2, the store behind a mutex - *yes*; and of 7 the licence and the place of the SDKs -
*yes* - and Kotlin - *no*. What is left keeps its number:

3. **Does it stay one instance a dimension?** I looked for a reason to ask you to change it, and found none. What it costs an author is the five
   lines under "Whose is it?", and what they would miss most - a field that is the server's - the store and `playerData` give them in as many words.
   The other way, one instance for all behind a lock, has every dimension wait for a slow handler in any, which is what your decision of 2026-12-20
   was to end, and still shows it only one dimension's players and blocks at a time. *Stay.*
4. **A plugin that cannot be loaded: does the server stop, or go on without it?** *Stop*, at the start alone; `"on": false` goes without, and one
   that breaks later gives up by itself. The other way is Bukkit's, is kinder to who updates in the night, and leaves a world unprotected that
   nobody looks at.
5. **Is what reaches out of the game asked for, and allowed by a line?** *Yes, and off until then.* It is what WebAssembly gives over Bukkit, for
   one line a plugin that needs it. If you would have plugins free as on Bukkit, `plugins.allow` begins as `["*"]`, and the manifest only tells.
6. **Options in JSON** (with comments), as `elaine.json`? *Yes.* YAML is what Bukkit's operators know; it is a dependency more (libyaml, MIT) or a
   parser of ours, and could be read beside JSON later without changing a plugin.
7. **What comes behind Rust, now that it is not Kotlin?** *Scripts in JavaScript*, I would say, *and then TinyGo if somebody asks*. A script is what
   Bukkit's authors can begin with on the first day; it needs no toolchain and nothing of the engine, and a mistake in one costs what it costs
   there. It is slow where it computes, and most plugins do not. The other way round, TinyGo first, makes faster plugins for fewer people: who comes
   from Java or Kotlin would have a language to learn either way, and could then learn Rust. And **the SDKs need a public name**, for crates.io, npm
   and the pages that explain them, since the project's own stays out of the interface: that is yours to give.
8. **OpenSSL's `libssl`** beside `libcrypto`, for TLS over a plugin's socket: no new package on either system, but a library more that is linked.
   *Yes*, when sockets are built.

## Not looked at

- Worlds that a plugin makes and unmakes while the server runs (an arena for each match in one process): `plugin-surface.md`, "Worlds that come and
  go", says what that would take. An instance a game would hold there too.
- Resource packs of a plugin's, which a client fetches over HTTP: a `plugin_main` can serve them, which nobody has laid out.
- Signatures on plugins, updates, and other places to publish them than Modrinth.
- Moving a Bukkit plugin's data over.
- Players who are none, for a plugin's tests.
- How much of an SDK C#, Swift or Zig would need. Which of the two QuickJS there are - Bellard's or the one that others carry on - is the better to
  build in.
- A player's client in a configuration that takes long: what vanilla's does while a dialog is open there and nothing else is said to it.
- Nothing was built or run. What is said of the server's code was read at `872923e0b`; of Windows nothing was tried.
