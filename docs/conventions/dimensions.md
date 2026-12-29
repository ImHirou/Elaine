# Dimensions (designed 2026-12-20; steps 1-8 of 9 built)

The server has three dimensions - the overworld, the nether, the end: three games, each on a thread of its own,
beside the hub. (Or fewer, where `elaine.json` leaves them out: "A server without some of them"; **or more, where data packs bring them**, thirty-one in
all: "How many dimensions". What this file says of all three is then said of those there are.) **A player crosses** (step 5) - sent by `execute in <dimension> run tp`, or coming back from death
to a place that is in another dimension - **and so does an entity, and both by a portal** (step 6: the nether's,
the end's, an end gateway). **A command reaches into every dimension** (step 7): whom it names may be anywhere,
and `execute in` makes any of them its level. A
player is in the dimension its file says, a newcomer in the one the world's spawn is in, and the nether and the end
have the terrain of their own generators (`generate-nether-and-end`; a world from before that, or an import, keeps
what it had, over nothing - but for one of layers, which an import goes on with: `data-packs.md`, "Dimensions"). This file is what the three are built to. Build it in the order of "The order to build it in", and
keep the file true as the work changes it - the names of things that do not exist yet (a `Traveller` that is an
entity, `Pull`...) are proposals, the rules are not. What is built is marked **(built)** where it is described, with
the file it is in; what was built otherwise than first written here says so, and why.

## What was decided

The user's decision: **every dimension ticks on a thread of its own.** Two things are bought with it:

- room - three tick threads where there was one (no number yet: "What is to be measured");
- a dimension that falls behind falls behind alone: the other two keep their twenty ticks a second.

The price was accepted with the decision: whatever crosses from one dimension to another - an entity, a player, a
command's reach, a line of chat, a changed game rule - is there **one loop later** than vanilla has it. That is
the one place where rule 7 (vanilla on the wire) gives way. "Where this differs from vanilla" lists every case;
nothing is added to that list without asking.

(A data pack's dimensions have a thread each as well: the user's word of 2026-12-27.) Not decided by this, and not designed
here: a dimension spread over several threads, a dimension in a process of its own. It is lag that is kept apart, not faults: a
crash in one game is still the crash of all.

Why not the other ways: *dimensions in turn on one thread* is vanilla's, and what there was - no room gained, one
slow dimension slows all. *Three threads that always tick together* gains the room and keeps every tick of vanilla's
but one, and a slow dimension still slows all: that is what a frozen game does here ("A frozen game ticks
together"), not a game that runs. *The overworld as the server* (no hub) makes the other two wait for the overworld
with everything that is the server's - a join, the roster - which is the thing the decision is against.

## The shape

```
 reactor "net-N" ─── a port for each owner: inbound, outbox, recycled ───┬───────────────────┬──────────────────┐
        │                                                                │                   │                  │
 hub "hub" (no tick: sleeps until told)              game "tick-overworld"   game "tick-the_nether"   game "tick-the_end"
   who is online and where (the roster), seats         one world::Dimension      the same                the same
   joins, players' files, world.json, ops.json         one entity::Store, one Tracker
   game rules, difficulty, the world's spawn           its block entities, its scheduled ticks
   the tick rate; conducts a game that is frozen       the players that are in it, their output
   the console                                         its rng, its patch store, (later) its plugins
        │   ▲                                                  │   ▲
        └───┴──── mail: one ring each way between any two of them ────────┘
 workers "work-N": one pool, a port for each owner
```

- **A `Game` is one dimension and its thread**: what `Game` is today, three times. Everything it holds - the
  `world::Dimension`, the entity table, the tracker, the block entities, the players that are in that dimension -
  is its thread's alone, and the rules of AGENTS.md hold inside it as they are. A game never reads another game's
  memory - but for one number, its count of loops ("Arriving"), which is read as `Reactor::sockets()` is read.
- **The hub** is what a server has one of (`MinecraftServer` and `PlayerList` without the levels). It does nothing
  per entity, per block or per tick: it has no tick. It sleeps until somebody rings (below) and answers at once,
  so what goes through it is not held up by any dimension.
- A dimension is known by its index everywhere a byte or a bit names one: 0 the overworld, 1 the nether, 2 the end -
  the order vanilla ticks its levels in -, and behind them a data pack's, by their numbers in the registry
  `minecraft:dimension`. An owner of a ring is 0 for the hub and index + 1 for a game. **In a file a data pack's has another
  number** ("On disk"). `kNoDimension` is none: a set (`DimensionSet::has`) and a handle know it for nobody's.

## Who owns what

One writer for everything; the others have a copy that mail keeps up, or nothing.

| What | Whose | The others |
|---|---|---|
| Chunks, light, scheduled and random ticks, entities, block entities, the tracker, the spawning caps, who sleeps (`sleep::Status` is a level's in vanilla too) | its game | never see it |
| A player: its body, its inventory, what is written to its connection | the game it is in | know it by the roster |
| A connection: its socket, both directions of its cipher, what waits to be sent (`net::Conn`) | the reactor it came to, for good | post it plain bytes, whichever of them has the player |
| The roster - who is online, each one's seat, name, profile, game mode, latency, permission level, dimension | the hub | a copy each of the rows of who is elsewhere (built: `server::Roster` in `everyone.hpp`, `Game::others_` - the name, the profile as the tab list sends it, the mode, the latency, the dimension; the permission level is `ops_`, a setting) |
| Players' files, `world.json`, `ops.json` | the hub (`server::Files` is its) | hand it bytes |
| The whitelist, the bans, whether the whitelist is asked (`access.md`) | the hub, which writes the files and puts out who is elsewhere | a copy each (`Game::access_`); the reactors read the `Door`, the lists whole as the hub had them last |
| Whose a name is (`usercache.json`, `server::Names`) | everybody's, behind a mutex of its own: asked by a command and a join | the hub writes the file |
| Game rules, difficulty, the default game mode, the idle timeout, the world's spawn (a dimension and a place: `RespawnData`) | the hub | a copy each - the plain fields a game reads today |
| The tick rate, frozen, stepping, sprinting (`TickRate`) | the hub's word is what holds (`Setting::kTickRate`, `kPace`) | a copy each, whole: a game counts its own steps - and its sprint, if it is the one that was asked - and is told when to loop while conducted |
| The game time (`time_`), the count of loops (`tick_`), the passes over the entities | each game its own | - |
| A world clock | the game of the first dimension whose default it is (built: `clock_owner` in `dimensions.hpp` - the overworld's clock the overworld's game, the end's the end's; the nether has none) | a copy that runs by itself, as a client's does, and is set right when the clock is changed (`Setting::kClock`) and every twentieth tick (`MailKind::kClockSync`: "What everyone hears") |
| The weather (`Weather`: one for the server, as `MinecraftServer.getWeatherData`) | the game of the first dimension that can have any (built: `weather_owner`; `can_have_weather`, `Game::has_weather_` - `Level.canHaveWeather`): the overworld's, and without a data pack no other can | one that can as well - the nether, where a pack gives it a sky and takes its roof - has a copy, is told when the weather turns (`Setting::kWeather`), and has its own two levels, which follow; the rest have none, tick none, and pass on what vanilla tells every player (it began, it stopped, and the two levels as they were then: `ServerLevel.advanceWeatherCycle`'s `broadcastAll` without a dimension) |
| The random sequences and what a new one begins from, the number of the last map, where maps have led (`WorldKept::sequences`, `last_map`, `map_starts`) | `server::Shared` (built: `shared.hpp`), behind its mutex ("At once, and one for the server"); the hub copies them out when it writes `world.json` | - |
| The stopwatches (`server/commands/stopwatches.hpp`), what Mojang said of somebody's profile (`server/profiles.hpp`) | `server::Shared`'s, each behind a mutex of its own, which only a command takes; the hub copies the stopwatches out for `world.json` | ask it there |
| The world border (`world_.border()`: a level's own in vanilla too), kept in `WorldKept::borders` | its game | never see it; where a world's spawn is that it leaves out, the game that spawn is in tells them (`Setting::kSpawnMoved`, `Game::spawn_moved_`: `world-border.md`) |
| The chunks that are forced (`/forceload`: `Game::forced_`, a level's own in vanilla too), kept in `WorldKept::forced` | its game | never see it |
| Whether chunks are written as their turns come (`/save-off`: `Setting::kAutosave`; nothing keeps it) | the hub's word is what holds | a copy each (`Game::autosave_`) |
| A `/save-all` that is on its way (`Hub::savings_`: which games are not done) | the hub | each what it was asked for (`Game::saves_`), and the game it was typed in who is told |
| The scoreboard: objectives, scores, teams (`server/records/scoreboard.hpp`) | `server::Shared`'s, behind a mutex of its own (`records.md`, "The scoreboard: one for the server") | read and write it there; how far its players were told, and what its loop has counted and not written yet, is each game's own |
| The command storages (`server/commands/storages.hpp`) | `server::Shared`'s, behind a mutex of their own: each is changed where it lies, and what is read of one is copied (`commands.md`, "/data") | read and write them there |
| The bars of `/bossbar` (`CustomBossEvents`: `server/custom_bars.hpp`) | the hub, in `WorldKept::bars` | a copy each (`Game::custom_bars_`), and of each bar a `BossBar` that its own players are shown |
| Which data packs there are and which are on (`packs::Repository`, `WorldKept::packs`), and what they hold (`packs::Library`) | the hub, which has a worker read them (`packs::Keeper`: `data-packs.md`) | every game the same two, whole and never written again; a new library is put in force by the overworld's game while every other stands, and each takes it over as it goes on |
| What `/schedule` has put off (`TimerQueue`) | `server::Shared`'s, behind a mutex of its own | any game writes it; the overworld's runs it, by its own game time |
| A map's picture | the game of the dimension it shows (built: a map's file names its dimension, and a game reads only its own) | a copy, kept up to date by the map's own game for as long as somebody there carries it (built, step 8: "A map held where it is not drawn") |
| The command tree | each game has the same one, made the same way | - |
| Generated tables, item defaults, the seed, the directories | nobody's: made before the threads start, never changed | read |

A new piece of state is entered in this table before it is written. "Server-wide and written from a game" has two
answers only: mail to the hub, or - when the game needs the answer in the tick it asks - `server::Shared`.

## Rings

Every pair of threads that talks has a ring each way (`base/spsc.hpp`), as now. What is new is that a tick thread is
no longer one.

**A reactor has a port for each owner** (built: `Reactor::Port` - `inbound`, `outbox`, `recycled`, the three rings
it had, once for the hub and once for each game). A connection has an owner (`Conn::owner`), and that is whose
`inbound` its records go to. `ByteBuf::tag` names the owner whose pool a sent buffer goes back to
(`net::buf_tag`), so `recycled` is the same road it was. The loop never waits for an owner: a packet that finds
`inbound` full, or its connection's share of it used up, stays in that connection's own buffer until the owner has
drained (`Reactor::hold`) - and goes to whoever owns the connection by then, behind its `Routed`. A record that is
not a packet (`Join`, `Leave`, `Routed`) waits on a list of the port's instead, and nothing is written past what
waits there, so a port's order is the order things happened in. An owner that has no player of a connection yet -
the hub, and a game from its `Routed` until the first word it says to it - only keeps what it reads: it is handed 64
KiB and 256 packets of it in all (`Conn::awaited`), and the rest waits with the reactor for that word.

**Mail** (built: `server/mail.hpp`): an `SpscBytes` each way between any two of the hub and the games. Those of the hub are there
from the start; **one between two games is made by the game that first says something into it** (`Mail::ring`: a pointer that is
written once, with release, and read with acquire - whoever finds none has nothing to read there), so that sixteen dimensions of
which nobody calls anything in another have thirty-two rings and not two hundred and seventy-two. An owner has a `Mail::Box`, which is what it sends and reads with. A record is a header (kind, the loop it
was sent in) and bytes, or those and one pointer to a thing on the heap that nobody else holds (a `Parcel`: a
`Traveller`, a file's `Bytes`, a `WorldState`). What may be mailed is a whole thing, as a worker is handed one:
bytes, or an object whose owner changes with the push. Never a pointer into a world, a buffer of a pool (pools are
a thread's), an `ItemStack` (below), or anything the sender goes on using. Nothing is seen before the sender's
`flush()`: what one loop mails becomes visible together, as what it sends its players does.
**Whatever is sent is taken, however long it is**: of more than `Mail::kMaxBytes` (4 KiB) the ring carries the address
alone (`Form::kWhole`: 24 bytes), which neither the sender nor the reader has to know. A record that never fits its ring
would hold back everything sent behind it for good, and an owner that stops waits until its last word is out
(`settled`). And a ring is read once a loop, so **what one loop sends has to fit it together**: long records cost it no
more than short ones, and a sender whose records a client can ask for with a packet each bounds how many those are
(a map that is carried: below). What a client can make long is bounded where it is made: a word to everybody by
`kMaxSaid` (`server/everyone.hpp`: the hub and the games keep the last of them), the marks of a map by
`MapData::kMostBrought`.

- A game reads its mail once a loop, first thing after the chunks the workers finished: the hub's.
  Nothing in a game waits for mail but a conducted game for its next loop.
- **A sender never waits for a reader.** A ring that is full keeps the record on a list of the sender's (cold) and
  the next flush tries again, in its place: the order of one owner's records to another never changes. Of what
  backs up there for a game that has stopped reading, what was addressed to everyone is dropped (built, and not at
  a bound of the list but at its source: the hub passes nothing of that kind on to a game that stands -
  "Stopping, and a game that stands"); a traveller never is.
- Every owner has a bell (built: `base::Bell` - a count to sleep on and "I sleep"): whoever fills one of its rings
  rings it if it sleeps. The hub always sleeps on its bell - rung by a reactor that has a join for it, a game's
  mail, the console, a signal, its worker. A game sleeps on its own between two loops - to its next tick (`Game::rest`), or
  until it is led -, and is rung by its workers (`Workers` has the bell it is given), by the hub, and by a game that needs it
  to stand still (`server/floor.hpp`); a reactor does not ring a game, which reads its ports at the top of every loop.
- **Two games talk directly in one way**: the one calls something in the other, which stands still and does it
  (`MailKind::kCall`, `kAnswered`: `command-execution.md`, "The floor"). Everything else between them goes through the hub.

**The workers are one pool with a port for each owner** (built: `base/workers.hpp`, `tests/unit/workers_test.cpp`).
The threads are `base::WorkerPool`'s; an owner's port - a task ring and an answer ring to every worker, and the
owner's bell - is a `base::Workers`, the class every user of the workers had already. (First written here as
`Workers::Port`. The port kept the name `Workers` instead, so that nothing that hands a task to a worker changed,
and a `Workers(threads, bell)` by itself - a pool of its own with one port - is what the tests and the tools
construct, as before.) A worker takes one task from each port in turn, so no owner's tasks stand behind all of
another's. An owner picks the worker by its own outstanding weight plus what the other owners have out with that
worker - a count each port keeps for any thread to read, as `Reactor::sockets()` is read. `Workers(0)` stays what
tests use. One pool, not one a game: the number of threads that can crowd a tick stays the machine's, however many
dimensions generate at once. The hub's port is what `server::Files` writes through; `hub-io` is gone.

## A connection has one owner at a time

Rule 2 becomes: *after `promote_to_play` only the connection's owner writes its outbound stream* - and the
ownership moves in one way only, through the reactor, because the reactor is the one place that sees both the
bytes going out and the records coming in.

- `promote_to_play` makes the hub the owner: the Join record goes to the hub's port.
- `OutKind::Route{slot, gen, to}`, posted by the owner **after the last `Send` it will ever post for that
  connection**: the reactor makes `to` the owner and writes `InKind::Routed{slot, gen}` twice - into the old
  owner's `inbound` (nothing more of this connection comes to you) and into the new owner's (what follows is
  yours). A connection that has closed is routed like any other: its slot is a zombie until `Release`, and
  `Release` is the last owner's to send.
- A connection's records - its packets, and at the end its `Leave` - are acted on in the order they came, by
  whoever owns the player then. So the old owner does not act on what it reads of the connection after it gave the
  player up: those records (**strays**) go along with the player, and the new owner runs them through `on_packet`
  first. They are what vanilla would have handled in the new level too, and the gates that are there do the
  rest: a move is ignored while a teleport is not confirmed, a click while the client has not said it loaded.
- The new owner sends nothing for the connection before it holds the player. It holds the player only after the
  old owner read its `Routed`, which the reactor wrote after queueing the old owner's last bytes: the stream's
  order needs nothing else.

One loop of a game, with what is new in it (the rest is `Game::run` as it is):

```
the chunks the workers finished
mail                      the hub's, then each game's: settings, the roster, what everyone is told, travellers
the reactors' records     first what the last loop's end read ahead (the carry), then the rings
admit                     where admit_joining() is: who arrived becomes a player or an entity of this world
 ... the tick ...
leave                     what was marked to travel is taken out of the world; a player's bytes of this loop are
                          posted by themselves, then its Route (kick() is the precedent)
flush
leave, the rest           read the reactors on - into the carry - until each Routed has come; mail the travellers
```

- A departure is **decided where it happens and carried out at one place**, as a join is admitted at one place:
  a portal's tick, a command, a respawn mark the player or the entity (`leaving`), and the loop's `leave` takes
  it out as it then is. One that died meanwhile does not go.
- Reading on at the end of the loop: the reactor is woken with the `Route` and answers it in microseconds, where it has
  nothing else to do. Where it is at what another game has just told a crowd it takes longer: while it enciphers it looks every
  fifty microseconds whether an owner has rung (`Reactor::encipher`) and answers there and then, but while the system carries out
  the sends of a pass - `kCipherSends` at the most, or all of a tick's where nothing is enciphered - it hears nobody. The records
  that are read on the way and are other players' are copied into the carry and handled by the next loop's drain, before the
  ring: nothing is acted on out of its place in the loop.
  A game that paces itself gives the wait a bound (a quarter of a millisecond) and takes a
  `Routed` that came later in the next loop: that player arrives a loop later still. How many it was is in the game's account
  of its ticks (`--debug`: "players sent on, ... a loop late"), and `crowd_500_online` prints it. A conducted game waits until it has come, so that a probe's
  recording does not depend on a reactor's hurry.
- The game that is arrived in may read `Routed` and the packets behind it before the traveller's mail, or after:
  the records of a connection it was routed and does not hold yet are kept (`Strays::kMaxBytes`; the reactor hands on
  less, above). Records of a slot it was never routed are dropped, as today.
- The hub is an owner like the others: a join is a handover from the hub.

**Built** (step 3: the hub to a game - since step 4 the one of the player's dimension; `server/travel.hpp` says the order, `server/hub.cpp` and
`Game::admit` are the two ends): the hub reads the Join, turns away whom it must (a full server; of two that wait
for one profile, the earlier), has whoever is online under the profile put out by its game and waits for that
game's word (`MailKind::kLeft`, with the bytes of its file), reads the file, gives the player its seat and a row
of the roster, posts `Route`, and mails the `Traveller` when it has read its own `Routed` - with the strays it
read on the way (`Strays`). The game keeps what its port brings of a connection whose player is
not here yet (`server::Routed`), makes the player where `admit_joining()` was - behind the loop's packets - and
runs the strays, then what it kept, through `on_packet`. A connection that closed on the way was never a player:
whoever owns it last gives the slot back.

**Built** (step 5: a game to a game; `server/travel.cpp` is all of it, and its head says the order): `mark_leaving`
where it is decided - and there and then the player is out of the level (`take_out`:
`ServerLevel.removePlayerImmediately` - who saw it sees it no more, it is told that all it saw is gone
(`Tracker::vanish`: one `remove_entities` an entity, as `ChunkMap.removeEntity` sends them), its menus are closed),
as in vanilla, where the rest of the command finds it in the other level already. What that wrote to it is taken
out of the loop's bytes and travels (`Departure::before`: it belongs between `commands` and the position of the
burst it is sent where it arrives); what the command says to it afterwards - its feedback, the line the operators
read - is written behind the burst (`Departure::after`). Its row stays until the loop ends, and the menus' sync and
what a player touches leave it alone (`kLeaving`, `flag::kGone`). What its connection sends behind the mark in
that loop is not read here: it is kept (`Game::take_packet`, `Departure::early`) and goes along in front of the
strays, to be read where the player arrives - two lines `execute in ... run tp` in one loop are two crossings, a
loop apart. (That may be a saved hotbar of the heaviest stacks: `Strays::kMaxCrossing`. Those who wait for a portal's far
side have 64 MiB for what they brought, together: `bound_strays`.) (But a keep-alive and a ping, which are the
connection's: a vanilla server answers those from its network's thread, and here whoever reads them does.) `leave_marked` before the loop's `send_chunks` - the player is written as a file is
(`pack_traveller`), its bytes of this loop are posted by themselves, then its `Route`; a departure
that cannot go after all (the other game stopped looping meanwhile) puts the player back into the level and gives
it both lists of bytes - and `finish_departures` behind the flush: the reactors' ports are read on (`read_ahead`; what is another
connection's goes into `carry_`, a list of records for each reactor that the next loop's `drain` runs before the
ring) until each `Routed` has come - a quarter of a millisecond at most for a game that paces itself, until it has
come for one that is conducted or stops (five seconds, then the log says that something is broken) - and the
traveller is mailed. `Game::on_record` is the one reader of a port's record, from the ring or from the carry;
`departed_record` is what it asks of a connection that is on its way out.

**The traveller goes through the hub** (`MailKind::kTravel` to the hub, `kArrival` from it; `Hub::on_travel`), not
from game to game as first written here, though the `Route` is the leaving game's own to post. The roster is the
hub's: it says from that record on that the other game has the player, so that a kick - and whatever else is for
one player - is addressed to the game that has it; the games that neither had it nor get it hear that it moved
(`RosterWord::kMoved`: no client is told); and the game it goes to has had the player's row since the player
joined the server, and has every word the hub passed on before the arrival, in the hub's order. What is for the
player and reaches a game that has sent it on is not passed on by that game: it is given back to the hub
(`kKick`, `kFor` from a game), behind the traveller if that is not mailed yet, and the hub says it to the game its
roster names by then.

## What crosses: a traveller

A `Traveller` is one thing that goes from one owner to another, whole: an entity, or a player with its connection.
There is one function that makes one and one that takes one (`Game::pack_traveller` / `unpack_traveller`,
`server/travel.cpp`), and nothing else moves anything between games.

**An entity crosses as the bytes a chunk keeps of it** - the writer and the reader of `server/save/persist.cpp`, the
only ones. That is vanilla's own way (`Entity.teleportCrossDimension`: a new entity, `restoreFrom` the old one's
saved tag, plus `portalCooldown` and the portal it is in), so what survives a save survives a portal, and what a
tick works out again is worked out again. **What rides it crosses in the same record** (`write_group`: the vehicle, then everybody
on it), and what it rides itself it gets off first, as in vanilla. **With a player on it it crosses as that player does**
(`cross_entity`, `riders_cross`): the bytes are in the player's file on the way (`PlayerData::vehicle`, which is what a file has it as anyway),
so that whatever becomes of the one - it waits for chunks, bounces, the server stops - becomes of the other. All who ride it are
sent to where *it* goes: their `Arrival` is the vehicle's (`rides`), and where they are is worked out behind that (`Seat`, `behind`:
`Entity.calculatePassengerTransition`). Of several players the first has it with it (`carries`); another that comes a loop ahead of
that one waits for it, twenty loops at the most (`mount_is_coming`). They get on when everybody of the loop is here
(`arrive_mounted`, between `arrive` and `settle`), in the order they sat (`Arrival::place`): who sits in front steers. A game time in those bytes - since when a camel lies, until when an enderman is angry - is of the
clock of the game that wrote them, and is moved to this game's as they are read (`Crossers::One::time`, `Game::rebase`
of an `EntityTag`): what it says is how long ago, or how long yet. A key of a tag that is a game time is entered there.

**A player crosses as its file's bytes and its session.**

- Its body - where it is, its health, food, experience, attributes, effects, inventory, ender chest, pearls - is
  `write_player`'s bytes (`server/save/player_data.*`). The same bytes are what the hub reads at a join, writes at a
  leave and at an autosave: a player in transit, on disk and on its way in are one form.
- Its session is the cold `Player` as it is, moved, and the few columns that are its connection's (the view it
  asked for, what it was sent of the chat (`chat::Carried`: the count, the signatures its client has by number, those it
  has not answered to) and what it shows of it, the chunk sender's pace, skin parts, main hand). What the client
  knows is the client's across the change: the keep-alive that is out, the teleport id, the chat
  index, the batches it has not acknowledged. Losing one of them is a disconnect some seconds later. (The cipher
  crosses nowhere: it is the connection's, and that stays with its reactor.)
- What is on its cursor and in its crafting grid is not in the file - and does not cross beside it, as was first
  written here: vanilla puts it back into the inventory as the player leaves the level (`Player.remove` with
  `CHANGED_DIMENSION`: `inventoryMenu.removed`, then `doCloseContainer` - `dropOrPlaceInInventory` places it,
  where a player that leaves the server drops it), slot by slot, each told to its client. So does the game it
  leaves (`Game::close_menus_to_leave`, `Menu::own_removed`), and those packets go along as bytes
  (`Traveller::before_position`): vanilla sends them behind the permission level and before the place.
- Its strays, and whether its connection closed on the way (then it is saved where it arrives and never shown).
- What it is to be told behind its arrival by the command that sent it - where it looks, the command's answer -
  as framed packets (`Traveller::after`; `Game::system_message` and `look_at` write there for one that is marked
  to leave). Every connection has one compression threshold, so a frame is the same bytes in either game.

**Built** (step 5, players): `Game::Crossing` (`server/game.hpp`) is the session - the `Player`, and beside it the
view, the chat count and visibility, the chunk sender's pace, the count of its own menu's states, its shared flags,
pose, skin parts and main hand, which of its entity data and attributes its client has not been told yet (so that
nothing is told that vanilla would not tell: a level that changes dirties nothing), its `Vitals`, the modifiers on
its attributes that no file keeps, its age, how it walks - `moveDist`, `nextStep`, the last chime of amethyst and
how loud it was, whether it was in water -, its velocity, which the arrival gives (`Game::put_down`), and the three
counts. `Game::rebase` moves the counts of ticks. Its pearls stay in the world they fly in, and one that lands
brings it back there (built, step 8: `Pull`).

What a traveller may not carry, and what is done about each in `pack_traveller`:

- **No stack as a stack.** The patch store is a thread's ("One for each thread"): a `PatchId` means nothing in
  another game, and a stack destroyed there would give back a reference it never took. Every stack is bytes on the
  way; the `Player` that is moved has an empty menu.
- **No index into its game** (`open_data`: a menu is closed before it leaves), no pointer.
- **No count of its game's ticks as it is.** The three games count for themselves. A traveller carries its game's
  three counts (`tick_`, `time_`, `entity_tick_`) as they were when it left, and every count of ticks in what it
  carries - a swing, a throttle, a combat entry, a cooldown that is not in the player's own ticks - is moved by the
  difference on arrival, in that one function; `kNever` stays never.
- A handle needs nothing: it stops resolving ("Ids and handles").

A field added to `Player` is one of four things and its comment says which: in the file, moved as it is, moved and
rebased, or left behind.

## Arriving

A traveller says **how it comes** (`Arrival`: a kind and some numbers) and never where it will stand unless that
needs no look at the world. The game that is arrived in finds the place: the other side of a portal is in its
chunks, and no game reads another's. Vanilla asks the destination level before the entity leaves
(`NetherPortalBlock.getPortalDestination` searches and builds there); here the entity has left when the question
is put.

| Kind | What it carries | What the game it arrives in does |
|---|---|---|
| exact | a place and a facing (`/execute in ... run tp`, a pearl that landed, a spectator's target) | puts it there |
| saved | nothing (a join: the file says where) | puts it where its file says |
| spawn | nothing (a new player; a respawn without a bed) | `find_spawn_place`: a column about the world's spawn, whose chunk it may have to wait for |
| respawn | its `respawn` (a bed, an anchor, a forced place - with the dimension it is in) | `find_respawn_place`; none: on to the game of the world's spawn, as *spawn*, with "your bed was missing" |
| nether portal | where it stood, scaled; the entry block's axis; where in the frame it was (`getRelativePortalPosition`) | finds the nearest portal or builds one (`PortalForcer`), then `createDimensionTransition` |
| end portal | nothing (into the end; out of it a player goes as *respawn* and anything else as *spawn*, to the dimension either names: `EndPortalBlock.getPortalDestination`) | builds the platform under `END_SPAWN_POINT` and puts it there |
| bounce | where it left | puts it back there |
| home, home missing | nothing (a player out of the end: its respawn place, in the dimension that names) | `find_respawn_place`; none: on to the game of the world's spawn, as *home missing* |
| world spawn | nothing (anything else out of the end) | the top of the spawn's column (`adjustSpawnLocation`) |
| gateway | the gateway's exit | `findExitPosition` about it, in this game's chunks |

- **An arrival that cannot be placed goes back the way it came** (*bounce*): no portal can be built there
  (vanilla: "Unable to create a portal", and the entity never left). An arrival may be sent on (*respawn*).
- What the place needs of the world - chunks for a portal's search, the blocks about a bed - is waited for as
  `respawn_waiting` waits today: the chunks are asked for (vanilla's `PORTAL` ticket, which also keeps the place
  loaded behind the arrival), and the admit of a later loop asks again. (So does somebody who joins and was never here - or whose file is no
  good -, while the chunks about the world's spawn are looked at: `Game::newcomer_waits`. It is nobody's player until then: a second login of its
  profile, a ban, a closed connection or a stop lets it go at once, with its seat, and nobody hears of it and no file is written.) A portal's search must not need 17 x 17
  chunks in the world: the places of portals are kept per region, as vanilla keeps them as points of interest (to
  be designed with the portal).
- **A player that arrives is a player at once and has no body yet** - `flag::kGone`, as one that died and waits
  to come back: its connection is answered, its keep-alives go, its strays are run. It is sent `respawn`,
  the difficulty and its permission level in the loop that takes it (`ServerPlayer.teleport`'s first three; a
  join: `login` and what `placeNewPlayer` sends before the position), and the rest - its position, its abilities,
  `sendLevelInfo`, its inventory, its effects - when its place is known. Nothing of the world is sent before its
  position: its view is applied then. (Built, `Game::arrive`: an *exact* arrival knows its place, so all of
  `ServerPlayer.teleport` is sent in the loop that takes it, in that method's order, and the player has its body
  at once. One that died and comes back - *respawn*, *spawn* - is the body-less player of this paragraph, told
  nothing: it asks `Game::respawn` where its `client_command` would have been read - among the loop's packets
  (`run_waiting_respawns`), so that what the tracker says of the new player comes before what its own tick does,
  as behind `PlayerList.respawn` - which waits for the chunks of its place as it does for one that died here, and
  sends what `PlayerList.respawn` sends.)
- **Who arrives in one loop arrives together** (built: `admit_arrivals` - `arrive` for each, then `settle` for
  each). `TeleportCommand` moves its targets one after the other in one tick, and `ChunkMap.addEntity` shows each
  to whoever is there already and is to see it, in the burst itself: `arrive` makes the player, tells its tab list
  what it missed first (`tell_tab`), and sends the burst with `Tracker::appear` where `addDuringTeleport` is -
  behind the position and the centre of its view. What stands in a chunk that waits to be sent to the one who
  looks is not shown yet, and a chunk that is not loaded is not one that waits (`PlayerChunkSender.isPending`): two
  who come together into chunks nobody had are shown to each other at once. `settle` then runs what belongs behind
  the burst: what the command said (`Traveller::after`), what was for the player alone, what everyone heard
  meanwhile, the strays.
- **One way in.** A join (`placeNewPlayer`), a respawn (`PlayerList.respawn`) and an arrival from another
  dimension (`ServerPlayer.teleport`) are made of the same parts, not three functions that drift apart (built:
  `seat_player` - the row and its columns; `take_saved` - what a file says; `send_level_info`; `fill_respawn`;
  `drop_player_row` on the way out - used by `finish_join`, `respawn` and `arrive`, each with the order of packets
  read from its method. Not one function, as first written: the three orders share less than their parts do).
- A traveller never arrives before its row: it comes through the hub, behind every word the hub passed on ("A
  connection has one owner at a time"). What it must be told is the other way about - who came, went or changed
  its game mode while it was between the two games ("What everyone hears": *who is on its way*).
- **What is done to it once it stands** travels with it as bits and numbers (`After`): the portal's sound, the
  portal ticket, a pearl's five points of damage and the fall that is forgotten, a spectator's camera on a UUID.
  Never a function.
- **`Pull`** (built, step 8: `Note::kPull`, `server/note.hpp`): a game may ask for a player who is in another,
  by UUID ("send me this one, to arrive so") - a pearl that lands where its owner is not
  (`ThrownEnderpearl.onHit`: an owner in another level comes if it lives, `Game::pull_owner`). The hub hands the
  note to the game the roster names; that game marks the player to leave (`Game::on_pull`: a `kExact` arrival
  with what the pearl does to it once it stands - no fall behind it, five points, the sound, and the endermite
  where it stood, which was drawn where the pearl landed), or - if it has gone on - hands the note back to the
  hub, which knows where to. (A `/tp` of somebody who is elsewhere is no pull: the line is run where its target
  is - "Commands".) A player's death is told the other games (`Note::kOwnerDied`): its pearls there are gone
  (while the game rule `ender_pearls_vanish_on_death` holds; as it is said to again, of whoever lies dead then), and whom it led is let go of - as where it sees
  the credits (`Note::kSeesCredits`), and is another player when it is back. A villager's bed and workplace may be in another
  dimension than where it dies: they are given back by a note to that one (`Note::kPlaceFree`: `Game::release_place`).
- **Who looks through what leaves goes with it** (built, step 8: `Game::take_spectators`, at the one place a
  player is marked to leave and the one an entity is - `Entity.teleportSpectators`, which both
  `ServerPlayer.teleport` and `Entity.teleportCrossDimension` end with): the same arrival, so a place the game
  it comes to has to find is found for each from the same numbers, and its own eyes again when it stands
  (`Arrival::own_eyes`: "setCamera(null)" is said behind the teleport). Through one that rides: as far from where its
  vehicle goes as that one is (`Arrival::beside`, `riders_cross`). `/spectate` of what is in another
  dimension sends the spectator there (`ServerPlayer.setCamera`: `Arrival::camera`, a UUID looked for when it
  stands), and so does a spectator's `teleport_to_entity` for a UUID that is not here ("for (ServerLevel level :
  server.getAllLevels())"): asked by mail (`Note::kSeeks`, `kSeen`), since any spectator may ask twice a tick and no dimension
  stands still for that.
- A game does not send a traveller to a game that stands: every game counts its loops in a number the others may
  read, and a portal into a dimension that has not looped for five seconds does nothing, as one whose destination
  is null does nothing in vanilla. (Built: `Game::watch_games`, `game_stands`; a command says so, one that died
  waits and asks again.)
- Built of the table: all of it. `After` is two bits of `Placed` (the portal's sound, the portal's ticket); what
  a command says behind an arrival travels as the packets themselves.

### By a portal (built, step 6: `server/portals.cpp`; the blocks: `server/blocks/portal_blocks.cpp`)

- **`Entity.setAsInsidePortal` and `handlePortal` are `Game::set_inside_portal` and `handle_portals`.** A portal's
  block tells whoever is in it (`portal_entity_inside`); the process - which portal, where, for how long - is a row
  of `in_portal_`, and the cooldown the entity's own (`portal_cooldown`: in its saved bytes, in a player's file,
  in `login` and `respawn`), set to what its type has (`entity_type::Info::portal_delay`: ten ticks of a player, two of
  what flies, three hundred of most). Players are run before `tick_players` in every loop - a frozen game too, as a
  player's tick is its connection's - and everything else before `tick_entities`, but for what flies and what falls, which
  a portal takes in the middle of its tick (`by_portal`: ahead of what it hit, ahead of its landing), and for what never
  comes to `handlePortal` (`handles_portal`: a marker, a display, a picture) and so is not in the list. (A falling block
  that goes into the end or out of it in the tick it lands in is a block on this side all the same, and falls on the other
  too: `forceTickAfterTeleportToDuplicate`, `tick_falling`.) Three game rules are
  asked by a portal: how long it lets a survival player be in the nether's (80 ticks as they are made), and a creative one (none);
  and `allow_entering_nether_using_portals` - which comes behind the search for the other side, so that without it nobody goes
  and the portal over there is made all the same (`Game::open_other_side`: an arrival of nobody). Of a player's way home out of the
  end it is asked where the place turns out to be (`find_place`: its own in the nether may be none any more, and then it is the
  world's spawn that counts), and who may not go there is a *bounce*: back in the end, where vanilla never let it leave. It is the count as it was that is held against them ("portalTime++ >= ..."): of
  80 the eighty-first tick in the portal takes a player, of none the first.
- **Who may go** is asked twice: `can_use_portal` before anything counts (it lives, does not sleep, and rides nothing: who does
  goes where that goes; the types that answer for themselves and have no tick here yet are named at `gen.CAN_USE_PORTAL`), and
  `can_teleport` once it is known where to: out of the end and into the overworld nothing goes that a player sits on who has not
  seen the credits, and a pearl only if who threw it has - which the end's roster knows of a player that is elsewhere (`Roster::Row::seen_credits`).
- **Which way, and how it comes, is `go_through_portal`**; the entity leaves marked as any traveller, with an
  `Arrival` of the portal's kind. An entity goes through the hub as a player does (`MailKind::kCross`,
  `kCrossed`: `Crossers`, each the bytes a chunk keeps of it and its `Arrival`).
- **The game it arrives in finds the place** (`Game::find_place`: placed, waits, bounces, goes on), and holds it within its
  own world border (`WorldBorder.clampToBounds` of the level that is gone to). What the
  place needs of the world is asked for, and the traveller waits *whole* - neither a player nor an entity yet: a
  player's stays in `arrivals_` (what everyone hears meanwhile is owed to it, a kick or a word of the hub for its
  connection is held in the `Traveller`), an entity's in `came_across_`. A place that needs blocks *changed* - a new
  portal, the end's platform - waits until its chunks tick (`chunks_here(..., open)`).
- **The portal index** is each game's own: `portal_blocks_`, the nether portal blocks of every chunk, kept in
  `portals.bin` beside the dimension's chunks. `Game::set_block` is its one writer (`portal_block_changed`); a
  chunk that enters the world is walked once and corrects it (`index_portals`: a server that fell between two
  writes), and an entry is looked at before it is believed (`find_portal`). It is vanilla's points of interest of
  one kind, so the search (`PortalForcer.findClosestPortalPosition`) reads no chunk but the one it finds. Of two
  portal blocks as near and as low, vanilla takes the one its hash sets come to first, this the one of the lower
  chunk and the older entry.
- **A new portal** is `PortalForcer.createPortal` read for read (`create_portal`), down to what a vanilla server
  does not know: a column's height is asked before a block of it is read, and a chunk nothing holds has none
  (`Level.getHeight`), so the first column of every such chunk is passed by - `Arrival::had` is which of the
  sixteen chunks were held (`chunk_held`: a player within the view distance and two chunks more, or a portal's ticket) when the
  traveller came, before any was asked for. `PortalShape.findCollisionFreePosition` is `collision_free_position`.
- **A portal's ticket** (`PLACE_PORTAL_TICKET`: 300 ticks, three chunks about) is a row of `tickets_`, which
  `tend_chunks` asks as it asks the players' views.
- **Out of the end** a player goes as *home*: for the first time by way of the credits (`show_end_credits`:
  taken out of the level, game event 4, `seen_credits` in its file; its client's `client_command` then is
  `PlayerList.respawn(player, true, ...)` - `Player::respawn_whole`: everything kept, `respawn` with data kept 1).
- **A gateway** takes what is in it to its exit, in its own dimension or - never in a vanilla world - another
  (`go_through_gateway`, `arrive_here` for the same game: `locals_`, placed by the loop as arrivals are). Until its exit is
  there what waits has no tick on this side (`InPortal::waits`, `waits_for_exit`; a player's own goes on), or a pearl would
  fly on and land here. The tick it was taken in it has to the end, but for what it hit: that is left out, where vanilla
  tells it at the exit - a snowball that comes to a gateway and to the wall behind it in one tick breaks there, and here
  flies on from there.
- **A gateway that cools down takes nobody**, and who stands in it meanwhile may be at rest by the end of that: it wakes what
  is in it then (`tick_gateways`: `wake_near`), as anything must that says no to an entity now and yes later without a
  block that changes. The event of its cooldown goes to where the walk over the blocks one is in ends
  (`phys::Scratch::walk_ends`), not to the gateway: `BlockPos` of that walk is one object, and vanilla's event keeps it. So
  an item is seen to go and shuts it for forty-one ticks, and an armor stand, a cow or a player on their feet - who are in
  the block above it too - is not, and it is forty (compared: `block_probe -k portal`).
- `ServerLevel.globalLevelEvent` (the end portal that opens) is told to the other games' players where each
  stands: `Tell::kLevelEvent`.
- **A gateway in the end that has no exit yet** finds one (`find_gateway_exit`, `server/end/gateways.cpp`; `end.md`): who
  goes in waits in `locals_` as a `kGatewayWithoutExit` until it is there, and is then a `kGateway` like any other. In
  any other dimension such a gateway takes nothing, as in vanilla.
- **Left out**: an import's portals, which the index
  learns as their chunks are first read (`index_portals`) - until then a portal that leads there builds a new
  one.
- **The list of who is online has one order for every game** (built: `Player::listed_ns`, `RosterWord::listed_ns`
  and `kListed`). `PlayerList.players` is in the order they joined; who dies and comes back is taken out and put
  at its end; a change of dimension does not touch it. `/list` and a selector that is not bound to one level
  (`@a`, `@p` without a distance: `EntitySelector.findPlayers`) read it in that order, so each player carries
  when it was put there - one clock for every thread - and the games' rosters carry it for those who are
  elsewhere. A selector that is bound to a level reads the level's own list, which is this game's rows.

## Ids and handles

- **A player's network id is the server's, not a dimension's.** A client is told its own id once, in `login`,
  and keeps it through every `respawn`. The hub gives each player a **seat** (`entity::Seats`, the lowest that is
  free; the game holds it until step 3) - a number below `Settings::seats()` (`max-players`, and
  those whom `ops.json` lets in past it: `access.md`), its own while it is online - and in every
  game's `entity::Store` the player's slot is its seat: slots below that are players' in every store, and
  other entities take slots from there up (`Store::room()` is how many are left of those). So the id is the same
  in whichever dimension, and no other entity a client is shown can have it. (Other ids are a dimension's own: a
  client forgets every entity at `respawn`. What it clicked before it read that comes behind it, and names nothing
  there: `Game::named_by`, until the client has answered where it was put.) The cost on the wire: the 127 ids of one
  byte are players' alone, so with `max-players` above 127 (it is 500 by default) nothing that is not a player has
  one - where today the first 127 slots are whoever came first. Two bytes reach to 16383, as before.
- **A handle names its dimension**: twenty-four bits are the slot, thirty-two the generation and the highest eight the dimension's
  index (`entity::handle_of`, `handle_dimension`, `Store::dimension()`). A store keeps the whole handle of each slot and compares
  it whole, so nobody asks for the dimension apart (`Store::resolve`: fifteen instructions, where it was sixteen with two
  bits of the generation). A handle that strays into
  another game - in a `Player` that was moved, in a plugin's message - resolves to nothing there, never to
  whatever has that slot. What must outlive a crossing refers by UUID, as what is saved does; a UUID that is not
  in this dimension has no entity here (a player's name is the roster's to give).

## One for each thread

What there was one of because there was one tick thread is one for each thread that needs it:

- `item::Patches` (`item/components.hpp`): one a game, reached through a `thread_local` pointer (`t_patches`)
  that the game's thread sets when it starts (`ThreadPatches`; `main.cpp` for each game's thread, a file of
  its own for the unit tests). A thread that has none - a reactor, a worker, the hub - holds no stack with a
  patch, and `patches()` there is a failed DCHECK. What a table of the program interns is the store's too: the
  recipes' results (`Patches::recipe_results`, filled the first time a thread crafts one), never a static's. The
  hub hands a player's bytes on unread but for the dimension, which is the file's first field after its version.
  The pointer costs one load more on the way to a patch than the one store of the process did: writing a stack
  with two components went from 5.5 ns to 6.4 ns (`bench "item: write"`, 2026-12-20), and nothing else of the
  inventory benchmarks moved. It stays a pointer, so that a test may hold two games' stores on one thread.
- The scratch that was `static`: `text/text.cpp` (`raw`, `doc`), `text/component.cpp` (`transcoders`, `level`),
  `item/components.cpp` (`scratch`, `depth`, `docs`), `item/codec.cpp` (`tag`, `hash_form`) become `thread_local`.
  A new function-local or file-scope variable that is written after start-up is `thread_local` or a member;
  `tools/ci/checks.sh` looks for the others, and lists the few that stay shared and why.
- A `Game` is constructed on its own thread (its pools, its first touch of its pages) and never touched by the
  thread that started it.

## Time: each at its own pace, a frozen game together

**A game that runs paces itself.** Each has its own deadline and its own count: a dimension that takes sixty
milliseconds a tick is behind by itself, and its game time, its scheduled ticks, its crops and its clock (if it owns
one) are slow together, which is what a slow vanilla server is. All three begin at the world's saved game time;
`world.json` keeps each (built: `time.game` the overworld's, `time.games` the others' by name - absent, in a world
from before, they begin at the overworld's).

**They begin together** (built: `MailKind::kReady`, `Game::await_start`, `Hub::start_games`). A game opens its world
on its own thread - which for a new world of terrain is seconds of finding where it begins, and for the others
nothing - says that it is ready, and waits; the hub begins the first loop of all when the last is. Not written here
at first: without it the nether would have been hundreds of ticks old when the overworld began, and a clock's two
copies apart from the first tick. (A server that is told to stop meanwhile begins them all the same: each reads
that it stops.)

**A game that is frozen, stepping or sprinting is conducted** (built: `Hub::conduct`, `Game::await_begin`). The hub
starts every loop of all three together, and the next begins when all three have said that theirs ended
(`MailKind::kLoopEnded`, with when the game's own next loop would be due: at its rate for one that stands or
steps, at once after a tick of a sprint) and the latest of them is due. To begin a loop is a count the hub writes
for each game and rings it for (`Mail::Box::begin` / `begun`), not a record: a game that waits looks at one number.
Every record of mail is stamped with the conducted loop it was sent in - a count of the hub's that is never
reset - and **a conducted game reads only what is older than its loop**. So what one loop sends, the next reads,
on every run: a frozen server is one sequence of loops again, and that is the state every probe records in
(`tools/vanilla/pace.py`: marks, steps and sprints count loops). What the hub passes on carries the loop it was
told it in.

- **Every game has the whole `TickRate`, and a `/tick` command acts where it is typed, in that loop** - not as
  first written here, where a step and a sprint were the hub's to hand out. A command that froze the game a loop
  late, or stepped it one, would have moved every recording there is (the proof of step 3 is that none moves), and
  nothing is gained by the round trip: the game that is asked writes its copy, tells the hub (`Setting::kPace`:
  the state whole, and what its players were told), and the others take it over a loop later and tell their own
  players the same. Each counts its own steps down. A sprint is counted by the game that was asked for it
  (`TickRate::sprint_by`): it says how fast it was - its own measure, to its own operators; ended by a line, to who
  wrote it, as that line's answer (26.4) - and that the sprint is over; the others sprint until they hear so.
- The hub leads while its last word of the pace says that the game stands or sprints. A game that waits while
  the hub leads nobody - it has not read yet that the game runs again - is begun by itself, when it is due.
- `/tick freeze` holds the game that typed it from that loop and the others from theirs - a loop later;
  conducted from there on. `/tick query` answers for the dimension it is typed in: there is no tick of the server.
- A conducted game is no faster than its slowest dimension, by design: it is the state for looking, not for
  playing.

**A server that nobody is on stands** (built: `Hub::watch_empty`, `MailKind::kPause`). With nobody on for `pause-when-empty-seconds` - and no sprint - every
game is told so: it saves its world in its next loop (`Game::save_all_`, `tend_chunks`) and is led from there on, as a frozen one is, its loops leaving
out what a frozen game's do and the count of a `/tick step` as well. But the hub begins no loop while there is nothing for one to do (`Hub::sleeps`):
everybody sleeps until they are rung, the hub too, and what was kept to be quick with the next chunk is given back (`world::Dimension::shrink`,
`base::give_memory_back`). A loop is begun for all of them when the hub has mailed anything to any - a line of the console or of RCON, another game's
errand - and again for as long as one says that it is not done (`LoopEnded::busy`, `Game::unsettled`: **what waits over a loop's end for a worker, an answer or a
place is entered there**, or it waits for somebody to join). What finds no room in a ring - a file of commands piped into the console - is tried again while its
sender sleeps (`Mail::Box::before_sleep`), and is something for a loop until it has been read. A player who joins, or a sprint, ends it. (Vanilla goes on with twenty loops a second in which it sees
to its connections and its console and to nothing else - `MinecraftServer.tickServer`, `emptyTicks` -: what a client and the console see is the same.)
That a game has not looped for an hour is then no game that stands (`watch_loops`, `watch_games`).

A probe step that crosses dimensions is therefore exact: sent in loop *n*, there in loop *n + 1*. Vanilla ticks
its levels in turn, so what goes "forward" (overworld to nether to end) ticks there in the same tick and what goes
back in the next; here it is always the next.

## What everyone hears, and what the server is set to

- **Everything addressed to the whole server goes through the hub**, in the order the hub was told: "Steve joined
  the game", a death, `/say`, what the operators read of another's command. The game where it happens tells its own
  players as it does today and hands the hub the same framed bytes (serialize once: the other games `memcpy` them to
  their players). One road, so one order for all who were not there. Built: `server/everyone.hpp`,
  `Game::tell_everyone` / `hear_tell`, `Hub::pass_on` - a `MailKind::kTell` is a `Tell` (who of a game's players is
  meant: everyone, who shows system messages, who shows all chat, the operators) and the frame. The one way to say
  something to the server is still the function that said it to the game (`broadcast_system`, `broadcast_chat`,
  the admins' broadcast, `broadcast_all` for a packet that is everyone's): each ends in `tell_everyone`, and nothing
  else calls it. The hub passes on, to every game but the one that said it; it reads none of it. (What is kept of
  it - for who is on the way - has a bound, `kMaxSaid`: a packet for everyone that is larger - none is, by far -
  stays in its game and the log says so.)
- A player's chat is not one packet for all - `player_chat` begins with a count per recipient, and says what its sender had seen
  in each recipient's own numbers - so it crosses as its parts (built: `MailKind::kChat`, `chat::Relay::record`;
  `Game::hear_chat`), and each game's `chat_one` counts for its own players. Nothing else sends `player_chat`, as now.
- **Something for one player** (`/tell`, a kick, a `Pull`) goes to the game the roster names. A game that gets
  mail for a player it has sent on gives it back to the hub - behind the traveller, if that is not mailed yet
  (`Game::Departed::held`) - and the hub says it again to the game its roster names by then (built for the two
  there are: the kick of a second login, `Hub::on_kick_returned`, and `kFor` below, `on_for_returned`. Not as
  first written, where the game was to remember where each went: the roster knows). So does what somebody without rights whispers
  to one who is elsewhere (`/msg`: `Game::mail_chat`, `Note::kSays`).
- **Who is on its way hears everything once** (built with step 5). A player is in no game for a loop, and what
  the server is told in that loop would reach it from neither. It hears it from the game it left as long as it
  was there, from the game it arrives in from then on, and what lies between is said to it alone:
  - *The hub counts* what everyone hears (`kTell`, `kChat`, `kSet`: `Hub::Counts`) - the records read from each
    game and sent to each - and keeps the last of them (`Hub::said_`, a `SaidLog`: a thousand, or a megabyte). A game counts the same two
    (`Game::heard_`, `said_`) and says both of a player it sends on as they were when the player left
    (`Travel`). The hub then says to the player alone, behind its arrival (`MailKind::kFor`), what it had sent
    the game the player left behind that count, and what that game said itself behind its own.
  - *The game it arrives in* is told with the traveller how many of its own records the hub had read
    (`Traveller::hub_read`): what it said behind those it said to its own players before this one was one, and
    says it to this one as it arrives (`Game::said_log_`, of the same kind) - as far as it had said by the time it read of the arrival.
    What it reads of the hub's mail from then on, and what it says itself, it owes it, in one list, until it has made
    the player (`Game::owed_`; `Traveller::owed_from`, `owed_until`): one that waits for a portal's far side may wait for
    seconds, and somebody else comes by a quicker way meanwhile and goes on talking. What the arrivals sent on the way
    is read when all of the loop have been told what they missed.
  - *The tab list* is not said again word by word: the traveller carries what its client has
    (`Traveller::tab`: the roster of the game it left - seat, UUID, game mode, chat session), and the game it arrives in tells
    it what differs from its own (`Game::tell_tab`).
  - Of a setting, a player is told by the level it arrives in (the difficulty, the clocks, the weather, how it
    ticks) and by that game's copy (who is an operator: its permission level is read there anew); what is left
    is a default game mode that is forced on everyone (`Game::say_to`).
  One game's words reach it in the order that game said them (`Game::arrive`: the hub's, then the game's own,
  then what it owes). `what_everyone_hears_is_heard_on_the_way` and `a_frozen_server_lets_a_player_cross` fail
  without any one of the four.
- **The roster** is written by the hub alone. A game reports (arrived, left - with the file's bytes -, mode,
  latency); the hub writes and tells the others. A UUID is in the world once: a join for one that is still in
  the roster has the old one kicked and waits for its `Left`, whose bytes are what the newcomer is given
  (`Files` answers from memory, as now). Built: `MailKind::kRoster`, a `RosterWord` - `Game::report_roster`,
  `Hub::on_roster`, `Game::hear_roster`. A game says "arrived" when the player's tab-list entry goes to its own
  players, with that entry's bytes behind the word; the hub believes a word only of a player that is that game's,
  writes the dimension itself, and says "gone" itself when the player has left. A game that hears a word tells its
  players what vanilla's `PlayerList` would (the entry added, the game mode, the latency, the entry removed) and
  keeps the row: a newcomer's tab list is the game's own players and the rows (`others_`), and so is `/list`, and
  whom `/op` may name. (`/list` says this game's players first, then the others' by seat - not `PlayerList`'s
  order of joining, which one game by itself did not keep either once somebody had left. A chat session is a word of the roster too (`RosterWord::kChatSession`, `chat.md`): a row has it for who joins later. The latency every 600
  ticks, `PlayerList.tick`, is not sent by anybody yet: a row's is what it was when the player arrived.)
- **A setting** (a game rule, the difficulty, the world's spawn, ops) is changed by asking the hub (built:
  `server/setting.hpp`, `Game::tell_hub` / `hear_setting`, `Hub::on_set`). The game that asks sets its own copy at
  once - the command answers as vanilla does, and what it runs next reads what it wrote - and the hub's word,
  which reaches every game in one order (the one that asked too: that is how it knows the hub has heard), is what
  holds. A game applies a word unless a change of its own to the same setting is still on its way to the hub or
  back (`server::Unheard`): what it has then is newer than the word, or will be overwritten by its own coming
  back - so two games that change one setting in one loop end with what the hub heard last, and a game with
  nobody to contradict it never sees its setting flicker. The copies are the plain fields of today: nothing on a
  hot path asks anybody. A setting a command can write is entered in `Setting`, and written through `tell_hub`.
- **A bar of `/bossbar` is a setting for each thing a command writes of it** (built: `Setting::kBossBar` to
  `kBossBarPlayers`; `server/custom_bars.hpp` is the copy and what a word does to it, `server/commands/bossbar.cpp` what a
  game shows of it). One word for a whole bar would lose what another dimension wrote of the same bar in the same loop - a
  command block here writes its value, one there its name, every tick. So there is one that says whether there is a bar of
  an id, and which (its key is made of the id), and one for each of its name, colour, style, value, max, whether it is
  visible and who its players are, whose key is the bar's UUID: a word about a bar that is gone, or was made anew
  meanwhile, is about nothing. Every copy - the hub's, which `world.json` is written from, too - applies them in the hub's
  order and ends the same (`tests/unit/bars_test.cpp`). Whom a bar is shown to is a list of UUIDs; each game shows
  it to those of them it has. **A player takes its bars along**: vanilla tells it nothing of them when it changes its
  dimension, so what its client had is in the traveller (`Traveller::bars`), and the game it arrives in says what is
  otherwise by then, as it says what is otherwise in the tab list (`Game::follow_bars`): once, not every step of it, and before
  anything else that is done in the loop it arrives in may change a bar - a change of a bar its client does not have yet
  makes that throw. The words have a mail kind of their own (`MailKind::kBar`) and are not among what is counted and kept for
  whoever is on the way (`Hub::Said`, `Game::said_log_`): command blocks may write a bar every tick, and would push what was
  said out of it. **Whom `players <selector>` names is read, not acted on**, so who is between two games just then - for the
  whole of a wait for a portal's other side - is named by the roster (`Game::name_listed`), as `PlayerList` has it in
  vanilla: where the selector asks for a name, a game mode, a type or a team. What asks for more (a tag, a level, who is
  nearest) finds only who is some game's.
- **What is one game's and is asked for from another** - `/weather` in the nether, `/time set` of a clock the
  dimension does not own - is a setting like the others (built: `Setting::kClock`, a `ClockWord` by the clock's
  index; `Setting::kWeather`, a `WeatherWord`), and `set_weather` / `clock_changed` stay the one way each is written
  (`time.md`): they end in `tell_hub`. Not as first written here, where the command was to be asked of the owner
  and answered a loop later: a `/time` that reads back what it wrote, or fails because the clock is there already,
  must answer in the tick it is typed, in vanilla's words - and every game has a copy of every clock for that. So
  the game that is asked writes its copy and says what vanilla says; the hub's word sets every other game's, the
  owner's among them, and each tells its own players the clock (`set_time`) or - the overworld's alone - begins the
  weather.
- **A clock's copies are brought together by its owner** (built: `Game::sync_clocks` every twentieth tick,
  `MailKind::kClockSync`, `Game::hear_clocks`). Two games count the same clock at their own pace, so the copies
  drift when one falls behind. The owner says where its clock is; a game takes that **silently** - no client is told
  twice: each game's players hear of the clock from their own game's `set_time` as before - and only when it is
  worth it (more than a second apart, or another rate, or paused otherwise) and not stale: a sync carries how many
  changes of that clock its sender had heard, and is dropped unless that is this game's count too and no change of
  its own is on the way (`Unheard::on_the_way`). A word that set the clock is never undone by a sync that was mailed
  before it.
- **At once, and one for the server** - `server::Shared` (built: `shared.hpp`, `tests/unit/dimensions_test.cpp`): a
  loot table that names no seed draws from the world's sequence in the tick its container is opened, a map takes the
  next number when it is made. Neither can wait for mail and both are cold, so they are behind a mutex, as
  rule 1 allows ("mutexes exist only on cold paths"; the scoreboard, the door and the names, which `Shared` has too, have
  one each: `records.md`, `access.md`). What is there is reached through `Shared::Held`, which holds
  the mutex while it lives (a sequence is drawn from by reference: the draw is inside). A table that is run as it is written
  may take long, and is run with nothing held: its sequence is taken out and put back (`take_out`, `put_back`), and who asks for
  the same one meanwhile draws from a fork (`mining-and-loot.md`). Nothing is added there that
  a tick could want twice. (How many maps there are is asked without it, by anybody at any time: `Shared::last_map()`
  is a count that is only read, as `Mail::Box::holds` is.)

## Commands

A command runs in the game of its source: a player's dimension, a command block's, and the overworld for the
console (the hub reads the console and hands the line on). `cmd::Source` has the dimension of its level (built:
`Source::dimension`, `CommandSourceStack.getLevel` - the game it is read in, until an `execute in` says another; the
console's is the one the world's spawn is in, that of the remote console always the overworld).

**Built** (step 7, and again on 2026-12-26: `docs/conventions/command-execution.md`; `server/commands/errand.hpp` says what
one game asks another, `server/commands/errands.cpp` is the game's side). A line is carried out by the game it began in, and
vanilla does it for the whole server. No game reads another's entities: the others **stand still for as long as the
line takes** (the floor), and the one that has it asks them, one after the other - every game has the same commands,
reads the same line and comes to the same handler. So a line is done everywhere when it is answered, as in vanilla: the
one behind it finds what it did, `run_command` returns what it came to, and a command block counts it. (Until then a
line that reached further was held, mailed, and answered a loop or two later.) **That is for who may run commands**; what anybody
may do goes by mail, as ever (`command-execution.md`, "Who may have a dimension stand still").

- **The level of a command** is its source's (`cmd::Source::dimension`), which `execute in <dimension>` makes
  another (`CommandSourceStack.withLevel`).
- **A selector reaches every dimension unless it is world-limited** (`EntitySelector.findEntities`: every level;
  `Selector::world_limited`, which a position, a distance or a volume sets - then it is the source's level alone).
  `Game::asks` says which games could have somebody a selector names: the one the roster has a named player in;
  those with players, for `@a`; those that hold anything at all, for `@e` (every game says once a loop, and behind what it
  did for another, how many entities it has - `Mail::Box::holds`, a number the others may read); the one its entity is
  in, for `@s`. None: the line is this game's alone and nobody stands for it - which is every line of a server
  whose players are in one dimension and whose other dimensions hold nothing.
- **Else those games are asked whom its selectors name there** (`NamesThere`: `cmd::Named` - who, where, how it is turned,
  what it is called), the lists of all are made one in the order vanilla walks them (the levels, the overworld first;
  players that are looked for anywhere in the order of the list of who is online), then sorted and cut as one
  (`Game::choose`: `sortAndLimit`).
- **The handler is run where those it is about are** - here, over there, or by every game that has some of them, each on its
  own (`DeedThere`) - `Commands::entities`, `players`, `entity` hand it the slots of those that are
  here -, and where the command's level is if it is about nobody by name. Whom a command is *about* and whom it only
  *reads* - a teleport's destination, what somebody is turned to face, who dealt a `/damage`, the names in a message - is
  its argument's name (`selectors_of`, `server/commands/kept_lines.cpp`); what is read is handed to whoever runs it (`Commands::entity_read`), so a
  destination in a third dimension is a place like any. A command that is about who runs it (`execute in the_nether run
  kill`) and finds them elsewhere says nothing and is run there (`Invocation::away`: a handler asks `Commands::self`
  before it does anything).
- **One sentence is said of what several did**: the game that has the line adds up what each counted, in the order of the
  dimensions (`cmd::Part`, `Game::say_parts`; the count is a hole in the text until then, `text::Text::kHole`).
  `Commands::feedback` is the one way a handler says "did it to N": of one by its name, of more by their number. What a
  handler says of each target by itself (`/gamemode`, `/msg`) is said for each; what every game says in the same words, and
  what is wrong with the line, once.
- **What a command answers goes to who is told** (`cmd::Source::told`, `ear`): `CommandSourceStack.sendSuccess`,
  `sendFailure` and `sendSystemMessage` are that game's to carry out - its player is told, its operators read it, the
  console logs it, its command block keeps it. While a handler runs it is collected (`Said`) and carried out behind it.
- A handler acts on targets that are here and reports through `Invocation` only; it must not look a target up in
  the entity table to say something about it, and what it writes of the command's level it reads from the source
  (`in.source.dimension`), never from the game it happens to run in (`/spawnpoint`).
- What needs no reach: `/list`, `/op` and `/deop` of one who is elsewhere (the roster has the
  profile; the permission is a setting), `/time` of any clock, `/weather`, `/setworldspawn` wherever it is typed
  (the world's spawn is a place in one dimension, any). What the server has one of and every game a copy (a game rule, a
  clock, a bar) is set in the copy of the game that runs the command, and is there in the others a loop later, as ever.
- A part of `/execute` is asked where what it is about is (`Game::Run`, `command-execution.md`, "A run"): of as many sources as stand in one
  dimension at once, so that a line that forks into hundreds costs a question a stage and not one for each.

## A map held where it is not drawn (built, step 8: `server/items/maps.cpp`)

Vanilla has one `MapItemSavedData` a map for the whole server: whoever carries the stack is told what is on it,
in any level (`MapItem.inventoryTick`: `tickCarriedBy` always), and it is drawn only by who holds it in the map's
own (`update`: "level.dimension() == data.dimension"). Here a map is the game's whose dimension it shows, and:

- The game a holder is in keeps a **copy** (`MapData::foreign`; `Game::hold_map`), which is no file of its own and
  which nobody draws on. It says who of its players carries the map (`Note::kMapWatch`, a `MapData::Said` for each:
  by which mark, as which `ServerPlayer`, and whether it hides; none - nobody any more; what there is to say is
  `MapData::has_word`, `take_word`) - to the game whose the map is, once something has come of it and that is
  known, and until then to all the others, again every hundredth tick. The hub drops what is said to all of them
  for a game that stands; to the one that is known nothing is said while it stands, and all of it when it ticks
  again. A game looks at what its players carry for maps of other dimensions only once it knows that there are any
  (`maps_elsewhere_`: a file it passed over at start, a word of another game).
- **A number names a map only if the server gave it out** (`Shared::last_map()`): a stack may name any, and there is a
  place in `Game::maps_` for every number up to the largest that is a map's. And a copy is there **only for as long as
  somebody carries it** (`Game::tend_copies`): of those that are there at a time there are never more than the players
  have among their stacks. What still comes for a copy that is gone, or for the one before this, is passed over
  (`Game::map_part`: and the map's game is told that nobody is here).
- **A player begins to carry so many maps a tick and no more** (`MapThrottle::kCarry`: 128 at once, then one a tick), its
  own dimension's or another's. With each it is told all of the map, and a copy that is asked for is mailed whole - 16
  KiB twice, through the hub - for a packet that says what is in a slot. A map that nothing was drawn on is mailed as
  one word (`MapPart::blank`).
- The game that owns the map has that game as a **holder** from then on (`MapData::hear_word`, `Holder::game`) -
  each of the two others by itself, for as long as somebody there carries it: the same marks of what changed as a
  player's, and what they say is mailed with the loop's end (`Note::kMapPart`, `Game::tend_watched`: the rectangle
  of colours, the marks - four bytes each, as a client is told them: nobody asks a copy what a mark is called) - at
  once all of it, then what changes. The copy is that (`Game::map_part`), and its holders are told as any holder is
  (`send_map`: every tick the colours, every fifth the marks, the first of them at once).
- **Who holds a map in another dimension is on one list of the map's own game** (`MapData::absent`), as vanilla has
  one list of who holds it, and what becomes of its mark is what `tickCarriedBy` would make of it. Nothing puts a
  mark on for who is not in the map's level: it stays where it was when its holder left. And the one place that
  takes it off is the look of somebody who carries the map - in whichever level: at who does not carry it any more,
  at who wears what hides it (off the map for everybody but itself), at who is another `ServerPlayer` by now (it
  died, saw the credits, or left the server: `Player::listed_ns`). So the look is what is kept
  (`MapData::look_at_absent`: with a player's look here, and with each word of another game) - **while a map lies
  on the ground, or is on a cursor, nobody looks**, and who takes it up again is on it as before.
- What the games say of one player comes in order from each, and in any order from two: for a loop or so of a
  player that goes from the one to the other both say that it carries the map, or neither does. An entry has a bit
  for each (`Absent::there`), and one for on its way: with this game's own leaving (`Game::leave_maps(pi, true)`),
  or the word that it has gone on with the map (`Said::kGoneOn`), it is waited for, five seconds, and is a carrier
  meanwhile.
- Who hides and had the last turn in the map's own dimension is on it, for itself: what is mailed at the loop's end
  leaves that mark out (`MapData::left_out`).
- **A map is marked with a banner of any dimension** (`toggleBanner` asks nothing of the level but what stands at the place): the game
  the banner is in reads it and says it to the map's own (`Note::kMapBanner`), which puts the mark on or takes it off - and to all the
  others while it does not know whose the map is. That the map has no room for another is known there alone: the arm swings.
  The names of its banners go to a game that watches once, and again when a banner comes or goes (`put_marks`, `MapData::banner_changes`):
  the marks alone go with every step of who is on the map.
- Later than vanilla (difference 4): what is drawn in the map's dimension is on a copy a loop or two later. And of
  two players who lay the same map down in two dimensions, within as many loops of each other, the second may not have
  seen that the first did.

## Plugins

**An instance of each plugin's module for each game, on that game's thread** (`docs/plugins.md`: they will be WebAssembly).
A module's memory is a dimension's; a handle it holds is a dimension's and says so. What a plugin wants to keep for the server it keeps through the hub's mail like everything else
(a call that takes a name and bytes and is answered in a later loop) - there is no memory two instances share, and no hook
ever leaves its game. Today's code must not assume one state, one command registry or one `Game`: `Game::commands()`
is a game's, and a command a plugin adds is added in each.

## On disk

- Chunks: `chunks/<namespace>/<path>/` of the dimension's name (`chunks/minecraft/the_nether/`), each game's `ChunkStore` its own, as
  the overworld's is (built: `WorldInfo::chunk_dir(dimension)`; a directory is made when its first chunk is written). What else is a dimension's
  alone lies beside them: `poi.bin`, `raids.bin`, `portals.bin`, `dragon_fight.bin`. **The folder of `x:a/b` lies in that of `x:a`**, so a part of
  a name that has a dot in it has a `~` behind it there (`x:a/r.0.0.rgn` is kept in `chunks/x/a/r.0.0.rgn~/`; `folder_of`, dimensions.cpp): a file that is
  written into a dimension's folder has a dot in its name and does not end with that - whoever adds one keeps to it. And a folder that is not empty says
  nothing of its dimension: whether a chunk was ever kept is `world::has_regions`.
- **A number of a dimension in a file is the world's, not the run's** (`DimensionRow::in_file`, `dimension_in_file`,
  `dimension_from_file`): nought, one, two for the three, and behind them every name that a data pack ever brought into this world, in the
  order they came (`world.json`: `registries`, `minecraft:dimension`, as of any registry whose numbers files have). So another pack more,
  or one less, moves nothing: a player's file, a place to come back to, a map say the same dimension as before. What `world.json` itself has by
  dimension - a border, forced chunks, a game time - it has by the name. Two hundred and fifty numbers are all there are (a byte, with
  `kNoDimension`), those of packs that are gone among them: with more the server does not start.
- A player's file gains its dimension (built: version 12 - the dimension is the byte behind the version, so that
  the hub reads no more than two bytes of a file it hands on; the older ones are read as the overworld), and so
  does its respawn place. (Where it last died is not in the file at all - it never was: it is told at the login
  after a death and forgotten when the player leaves.) The hub writes every player's file: one owner of a file, so
  a leave and a join that pass each other cannot read what is not written yet.
- **A join is the game's of the file's dimension**, and a newcomer's the game's the world's spawn is in (built:
  `Hub::game_of`, `player_dimension`; `PlayerList.placeNewPlayer`). A file that names a dimension and cannot be
  read by its game is a new player there, as an unreadable file is a new player anywhere.
- `world.json` is the hub's (built: `MailKind::kWorld`, a `WorldState`; `Hub::on_world`): each game hands it what
  it keeps there (its game time; the clocks it owns; the overworld the weather) with its autosave, and the hub
  writes the latest of each - with the spawn and its dimension (`spawn_dimension`), which are its own, and what
  `server::Shared` has at that moment.
- The bars of `/bossbar` are in `world.json` (`boss_bars`: by their ids, each the tag vanilla keeps of one -
  `CustomBossEvent.Packed` - as SNBT), written from the hub's copy.
- A map's file names its dimension (built: since version 2 of `maps/<id>.bin`; a file of before is the overworld's).
  The numbers are the server's (`Shared`), the files each game's own: a game reads the maps of its dimension and, of
  the others, the twelve bytes that say whose they are. A map that nothing was drawn on is those twelve bytes and no
  more (version 3: `write_map`, `read_map`).
- `portals.bin`, beside each dimension's chunks: where its nether portal blocks are ("By a portal"; version 1,
  written with the autosave when it changed, read at start; a file that cannot be read is an empty index, and
  the chunks correct it as they come).
- A player's file keeps whether it has seen the credits and its portal cooldown (version 13).
- An import reads the nether's and the end's regions too (built: `import_world` walks the table - each
  dimension's `region/` and `entities/` into its own directory, in its own height; the spawn's dimension from
  `level.dat`. `the_nether_and_the_end_of_a_vanilla_world_are_imported`).

## Stopping, and a game that stands

- **Built**: a signal rings the hub; `/stop` ends the loop of the game it is run in,
  which tells the hub (`kStopAsked`). The hub lets nobody in any more, turns away who was joining, hands over
  whoever was on its way to a game already, and tells every game to leave its loop (`kStop`). A game that has -
  and has mailed whoever it had sent on to another dimension - says so (`kQuiet`); when all have, nobody is
  between two games that the hub has not handed on, and it says its last word (`kLast`). A game reads its mail
  until then, turns away who arrived - one that came from another dimension with what is kept of it, as it left
  there: it never arrived - puts its players out, each `kLeft` with what is kept of it, saves its world, hands
  over what `world.json` keeps and says `kStopped`; the hub has written everything when its `run` returns, and
  only then do the reactors stop. (`leaving_and_stopping_on_the_way`.)
- Stop (a signal, `/stop`) is the hub's: every game is told. A game ends its loop, tells the others it will mail
  nothing more, reads its mail until all have said the same, places the arrivals that are still waiting (their
  chunks loaded on its own thread, as start-up loads), puts its players out - which saves them through the hub -
  saves its world and says it has stopped. The hub writes what it was handed, then `world.json`, and only then do
  the reactors stop. The server exits with 0, as the gate asks.
- Between a traveller's leaving and its arriving it is in memory only. A crash there loses an entity and sets a
  player back to its last save - what a crash between two autosaves does anywhere.
- A game that stops looping takes its own players with it (their clients time out) and nobody else: mail for it
  backs up at the senders, portals into it do nothing, joins into it wait and the others go on. The hub says so
  in the log when a game has not looped for ten seconds (built: `Mail::Box::looped` - a count any thread may read -
  and `Hub::watch_loops`), and from then on passes it nothing that was said to everyone or of a clock - what it
  would read, minutes late, to players who are gone - but every setting and every word of the roster, which are
  what it knows the server by if it ticks again (the log says that too). It cannot be started again by itself.

## Where this differs from vanilla

The whole list. Each is the decision's price, not a gap to be closed later.

1. A traveller is in the other dimension one loop after the tick that sent it; in vanilla it is there in that tick.
2. A portal's other side is found or built after the entity has left; where vanilla would not have let it leave,
   it comes back a loop or two later.
3. A game that runs keeps its own time: the dimensions' game times part when one falls behind, and a clock runs
   at the pace of the dimension that owns it.
4. What everyone is told and a setting that changed are there a loop later than where they were said or set, and so is what
   somebody without rights whispers to a player in another dimension; a spectator that asks for an entity of another one is on
   its way there a loop or two later. (What a command does in another dimension is done when it is answered since 2026-12-26: the
   dimensions it reaches stand still for it.)
5. Somebody that a command sends to another dimension is in neither until the loop after that (difference 1), and who goes through a portal until its
   other side is found or made (2): a line behind it finds them in none. **A line that is typed** - by a player, on the console, by RCON - **waits for them** where it looks in the dimensions for
   somebody by their name or UUID who is online and in none: for ten seconds at the most, with what the same one types behind it, and then all of it is done, once (`Packs::waits_for`, `Run::put_off`).
   Which wait: every command that does something to whom it names, or reads where they are or what they have - `advancement`, `attribute`, `clear`, `compute`, `damage`, `data`, `dialog`, `effect`,
   `enchant`, `experience`, `fetchprofile entity`, `function ... with entity`, `gamemode`, `give`, `item`, `kick`, `kill`, `loot`, `msg` of an operator, `particle`, `playsound`, `posteffect`, `recipe`,
   `ride`, `rotate`, `spawnpoint`, `spectate`, `spreadplayers`, `stopsound`, `swing`, `tag`, `teleport`, `tellraw`, `title`, `transfer`, `waypoint`, a text that shows somebody's data -, and `execute` with
   `as`, `at`, `positioned as`, `rotated as`, `facing entity`, `if`/`unless` `entity`, `data entity` and `items entity`, and `store ... entity`.
   Which do not, for something else than a dimension answers: the list of who is online (`bossbar ... players`, `list`, `ban`, `ban-ip`, `pardon`, `op`, `deop`, `whitelist`, a name in a text or a message), the
   scoreboard (`scoreboard`, `team`, `trigger`, `if score`, `store ... score`), mail (`msg` of who may run no commands). Nor does a line of a function or a command block, one that has summoned something in
   front of it, or one that says `@a`. And a run that waits for the floor may have another game's done between two of its lines, in its own dimension
   (`command-execution.md`, "Where this differs from vanilla").
6. Two containers of one loot table opened in two dimensions in the same tick draw in either order; so do two
   maps made in the same tick take their numbers.
7. `/tick query` speaks of one dimension; a frozen server's freeze reaches the other dimensions a loop later.

8. The dragon does not go on after a player who left the end alive (in vanilla: to where that player's coordinates are in the
   other dimension); it is after them again as after anybody, when they come back. (Agreed to on 2026-12-23, as are 9, 10, 12 and 13.)
9. A firework rocket that drives somebody's elytra lets go of them when they go to another dimension: it stays, and they are gone.
10. A trident with loyalty whose owner is in another dimension stays where it is until they are back. In vanilla it flies to their
   coordinates, in its own dimension, and hangs there. Through a portal it goes in neither: no block does anything to what flies
   through everything (`Entity.isAffectedByBlocks`: "!isRemoved() && !noPhysics"; on a vanilla server one flew right through one).
11. Who rides is on its seat in the tick it arrives in. In vanilla it is put as far from the vehicle as it was in the
   dimension it left, sits on it, and is moved to its seat with the vehicle's next tick. Nobody gets off, there or here. (The user was
   told so on 2026-12-23, and asked for no change.)
12. The bed or the workplace of a villager that dies in another dimension, or is turned into somebody else there, is free for the
   next one a loop after that; in vanilla in that tick (`Note::kPlaceFree`).
13. What is tame and swims or flies when its owner goes to another dimension stays about where it is. In vanilla it makes for the
   owner's coordinates, in its own dimension. One that stands on the ground sits down, there and here (`SitWhenOrderedToGoal`: "owner ==
   null || owner.level() != mob.level()"; `taming.md`, "An owner who is elsewhere").
14. An evoker's vexes and fangs that are left behind when it goes to another dimension are nobody's: the vexes copy no target of its
   and no illager takes them for friends, the fangs bite with six points of magic that is nobody's, whatever the difficulty. (Agreed to on
   2026-12-27, as is what 5 says of a line that is typed, and all below.)
15. A line of a player's chat that comes behind a later one of the same player - overtaken on its way between two dimensions - is shown
   without its proof (`chat.md`, "A line on its way"). Nothing of what was said is lost.
16. `/waypoint modify` of somebody in another dimension, and a team of theirs that changes, show nobody anything. In vanilla whoever is in the
   dimension it was typed in is then shown somebody who is not there (`waypoints.md`).
17. With `allow_entering_nether_using_portals` off, a player whose own place to come back to is in the nether and good is sent back into the
   end by its exit portal, for the place is another game's to look at; vanilla does not let them leave.
18. Two dimensions that draw from one random sequence in the same moment draw from two forks of it; one at a time is vanilla's sequence.
19. Of data packs' dimensions (`data-packs-design.md`, part 1; the user's word of 2026-12-27): there are twenty-eight at the most; the type
   of one is named and not written out in its file, which no client can be told; and who was in one whose pack is gone comes to the world's spawn - in vanilla to the spawn's level, at the numbers they had where they were.

What does not differ: everything inside one dimension, tick for tick; the packets a travelling client is sent and
their order; every id a client is told.

## What is to be measured, and how it is tested

- **No number is claimed.** Three threads are room for three times the work only where the work is spread over
  three dimensions and the machine has the cores and the memory bandwidth; a server with everybody in the
  overworld gains nothing but what the hub took off its tick. When it is built: the same crowd in one dimension
  and spread over three, a tick's time in each (the crowds of `run.py --slow`); the cost of a loop's empty mail;
  the inventory benchmarks before and after the patch store is a thread's (they must not move). (What is
  enciphered is no game's work: the reactors do it, however the players are spread - `net-threads`.)
- **A conducted loop costs a round trip to the hub** - the game ends its loop, mails, and sleeps on its bell; the
  hub wakes and begins it. Measured with one game: `tick sprint 20000` in an empty world takes 9-13 us a tick on
  the clock beside the ticks' own time, 15 us from a frozen game; 4-6 and 8-9 before there was a hub (release, a
  laptop, three runs each). A tick that does anything is hundreds of those, and a game that is neither frozen nor
  sprinting asks nobody: nothing is spun for it.
- The handover is tested in its parts (built: `tests/unit/mail_test.cpp`, `hub_test.cpp`). Without threads: mail
  and its stamps, and a new owner's bookkeeping (`server::Routed`) in every order the threads could take the
  steps - `Routed` before the mail and after, a `Leave` and too many packets on the way. With them: a reactor on
  its thread and a socket of the test's own (a port's records follow the owner; a connection that closed is routed
  all the same), and the hub on its thread with the test as its game (the seat, the strays, a second login that
  waits for the first to leave, a full server, a server that stops). The hub's conducting and its settings are
  played with two games by hand (`Hub::pass`) - and so are, since step 4, what everyone hears, the first loop, a
  game that stands and `world.json` out of several games' hands; a player handed to the game of its file's
  dimension and the roster's words are played on threads. With step 5: a traveller through the hub and the roster's word that it moved, a kick that
  finds its player gone on, a second route before the first is through, a traveller the roster does not know,
  what was said while a player was on its way (the counts, in every order of who read what), and the two steps
  of a stop; the roster's words that a player moved and was listed anew (`dimensions_test.cpp`), and the
  tracker's `appear` (`entity_test.cpp`, `Tracker.WhoComesIntoALevelIsShownThereAndThen`).
- A scenario for each road across (`tests/integration/run.py`; `mcproto.py` learns `respawn` into another
  dimension), counting ticks and waiting for the arrival, never for time. Built for what crosses so far:
  `three_dimensions` - a player whose file was put into the nether beside one in the overworld: the login, the tab
  list, chat, `/say`, `/list`, `/op`, a game mode, a clock set from the nether, the weather, the world's spawn set
  in the nether and a newcomer that appears there, what is kept. It waits for what crosses (`pass_ticks`): a word
  of another game is there a loop or two later, never in a counted tick. For who crosses (step 5):
  `a_player_crosses` (there and back and on to the end; every packet of the burst in `ServerPlayer.teleport`'s
  order; what is refused), `what_a_player_has_crosses_with_it` (the cursor, the crafting grid, an open chest, its
  health, effects, experience, the slot it holds, a spectator), `two_cross_at_once`,
  `who_dies_comes_back_in_another_dimension`, `a_frozen_server_lets_a_player_cross` (conducted: the arrival is in
  the loop after the leaving, and the tab list of one that was on its way), `what_everyone_hears_is_heard_on_the_way`
  (chat, joins and leaves while a player keeps crossing: each heard once, in order) and
  `leaving_and_stopping_on_the_way` (a connection that closes, a second login, a server that stops while a player
  is between two games).
- Compared with vanilla by `tools/vanilla/command_probe.py`, section `dimension` (built; `compare.py command_probe
  -k dimension`, half a minute): bots in two dimensions, the game frozen - `execute in ... run tp` there and back,
  facing, relative, of another player and of both at once (`@a`, into chunks nobody had), what a traveller has
  with it, `/list` from both sides, and the three respawns (no place of its own, a place in the other dimension,
  that place filled). Every packet of a crossing is a row, in its order. A step across is one loop late on our
  side by this file - the probe waits for the arrival, so no step differs for it. What the section records and
  does not compare, each said where the normaliser does it: the two lines this server refuses in words of its own
  (`OWN_WORDS`); an entity taken away and shown again within a step (a client's answer to the teleport read while
  the chunk it stands in waits to be sent - `ChunkMap.move` asks `isChunkTracked` - which is a matter of when
  that chunk is ready on either server); where among a respawned player's own packets its neighbours appear (a
  vanilla server shows them with the client's next movement packet, this one with the tracker's next look when
  the chunk has gone out); and the blocks under a player that are told again (`forceSendPlayerSupportBlocks`:
  every two hundred ticks of its connection, which each server counts for itself). A vanilla server unloads a level's
  chunks as its last player leaves and this one keeps them for `chunk-unload-seconds`: a step that sends two
  players into chunks "nobody had" goes to a place the probe has not been to.
- The gate gains a build with ThreadSanitizer for the scenarios that cross: ASan does not see a game reading
  another's memory, and that is the mistake this design makes possible. Until it has one, the build is made by
  hand, in a tree of its own (`cmake -S . -B build/tsan -G Ninja -DCMAKE_BUILD_TYPE=Debug -DMC_SANITIZE=thread
  -DMC_BENCH=OFF`, then `server_exe` and `unit_tests`), and run over what a step touched: for the hub, the
  scenarios that go through it (`run.py build/tsan/<exe> -k join -k duplicate_login -k server_full -k tick_command
  -k kick_stop -k setworldspawn -k is_kept -k three_dimensions -k the_nether_and_the_end -k chat -j 2`; for who
  crosses, `-k cross -k on_the_way -k another_dimension`) and the
  suites with threads (`unit_tests --gtest_filter='Workers*:Hub*:ReactorPorts*:Mail*:Shared*:Scoreboard*'`).
  **Run over all that crosses threads on 2026-12-27** (`server_exe` of fdb0a5f4a, 269 runs of scenarios: `-k engine_ -k packs_ -k portal
  -k dims_ -k another_dimension -k join_ -k save -k rcon_ -k stop -k crypt_ -k proxy_ -k chat_ -k access_ -k scoreboard_ -k teams_ -k a_map_ -k trace_
  -k locate`...; and `Standstill.*`, `Workers.*`, `Mail.*`, `Spsc.*`): no race of ours. What it does say is inside of `libcrypto` - two threads that
  ask `RAND_bytes` at once, in a library that is not built with it -; `called_from_lib:libcrypto.so` in a file that `TSAN_OPTIONS=suppressions=`
  names should leave that out (not tried). With `exitcode=0 log_path=<where>` beside it a server that has said something does not fail its scenario, and says it in a file. The
  last 310 of its files took two compilers forty minutes beside other builds, and the 269 runs nine minutes, two at a time. A server was given a minute to begin instead of five
  seconds (`start_timeout`).
  A report makes the server leave with 66, which a scenario takes for a failure.

## How many dimensions

Three without a data pack, thirty-one at the most, and nothing but one table says so. **The dimensions are rows of one table** (built:
`server::kDimensions` in `server/dimensions.hpp` - name, directory, thread name, dimension type, generator, the preset of its noise, the
biome and the sea level of one that has no terrain, its number in files; the index is the row's, the clock the type's) and
everything that is "one for each dimension" is made by walking it, or those of its rows the server runs (`server::DimensionSet`, next) - the games and
their threads (`main.cpp`), the reactors' and the workers' ports, the mail's rings (`owner_count()`), the directories on disk, what an import reads, what
`login` names. No code names the overworld, the nether or the end where it means "each of them"; where it means
that one (the overworld's weather, the end's platform), it names it through the table's index
(`kOverworldDimension`) or asks the table (`can_have_weather`, `clock_owner`). A fourth dimension is a row,
its generator and whatever is its own - not a search through the code.

**A data pack's** (built: `server/packs/read/dimensions.cpp`, `lay_dimensions`; `data-packs.md`, "Dimensions"). The table is laid once, as the packs
are read, before there is any thread that could read it, and is the same until the server stops - a `/reload` has no say in it. It has
the three first, then those that packs bring (`dimension_count()` of them all are *there*), **and behind those the names of all that packs have brought
into this world and that are gone** (`kDimensions.size()`): of these there is no game, `DimensionSet` never has one, no command knows them, and
what the world keeps of them - a border, forced chunks, the number in a player's file - stays under its name until the pack is back. So:

- `for (const u32 d : there_)` is who runs; `d < dimension_count()` is whose type and generator are known; `d < kDimensions.size()` is of whom
  the world keeps anything. A number out of a file goes through `dimension_from_file`, and what that says through `DimensionSet::has`.
- **What makes its chunks is its row's to say** (`DimensionRow::Generator`): `kWorld` and `kOwn` are the world's word of its overworld and of its nether
  and end, `kNoise`, `kFlat` and `kDebug` a pack's - of a new dimension, or in the place of one of the three, where it is ahead of the world's own
  (`WorldDimensions.bake`). `WorldInfo::has_terrain` and `structures_of` say what a game asks of it. Whether the world is a flat one, which `login` and
  `respawn` say of every level, is the overworld's generator's (`WorldInfo::is_flat`: `WorldData.isFlatWorld`).
- **One of a type with `has_ender_dragon_fight` has a fight of its own** (`ServerLevel`'s constructor asks nothing else), wherever it lies: the fight is its
  game's, and its file beside its chunks.
- **A pack's dimension is neither the nether nor the end** to whoever asks for these by name: a fire lights no portal there, a nether portal leads to the
  nether and an end portal to the end, and nobody sees the credits. That is vanilla's (`level.dimension() == Level.NETHER`...).
- **How high it is is its type's to say**, and may be another than it was as its chunks were kept: they are read to it (below), and the log says once what
  is left out (`note_heights`, from `KeptDimension::min_y`, `height`).

**How high one is** (built: `world/chunk_ways.hpp`): 16 to 4064 blocks, `DimensionType`'s own limits. A chunk is laid out in one of three ways, by how many
sections its dimension has: `Ordinary` up to 24 - `world::Chunk` and nothing else, masks of 32 bits -, `Tall<1>` up to 62 with masks of one word of 64, `Tall<4>` up to 254
with four. **The game's three, and whatever is no taller, pay nothing for the others**, and that is held by these:

- A chunk's sections are the last thing in it, and a tall one's go on behind it: `c->sections[si]` is right for every height. Who reads blocks does nothing else.
- **What there is by section** - masks, light, its states, counts of random ticks, biomes, the column maps - a tall chunk has behind its sections, under the same names. Code
  over them is a template over the way (`template <class S>`, `typename S::Chunk&`, `S::add(mask, si)`); which way it is, is asked once for a chunk's worth of work
  (`with_way`), or once a tick. In a file of the server's nobody names `world_surface`, `motion_blocking`, `biome` or a mask of a chunk: `Chunk::world_surface_at` and its
  kin, `biome_of`, `biome_row`, `highest_filled`, `filled` answer for any chunk. (Of a tall one the arrays in `Chunk` hold nothing.)
- **A question that is asked of every block or entity does not ask how tall the world is.** It falls through the test for what lies outside of the world:
  `Dimension::quick_last_`, `quick_max_y_`, `LightEngine::quick_` are an ordinary dimension's own ends, and of a tall one say that nothing is within
  (`holds_tall`, `set_block_beyond`, `light_beyond`). `ai::Cells::danger_near` needs no door: a tall chunk tells it of its sections folded into 32 bits.
- A chunk outside the world is made by `LoadedChunk::make(sections)`, one that is generated by `GenChunk::make(sections)`: a plain `new` has room for 24.
- A tick that is scheduled has twelve bits for its height in memory; in a file nine, as ever, up to 512 blocks.
- **A client** reads heights of `ceillog2(height + 1)` bits, and takes no more than two megabytes of sections. A chunk no packet holds is told from its highest section
  down, and what lies lower is air to the client (`chunk_codec.hpp`); vanilla closes the connection.
- **Terrain** is as high as its noise is and lies where that lies: a level may be higher than its noise (`Preset::level_height`, `height`), and over and under it is air. The
  generator's rooms go by the level (`Terrain`, `BiomeGrid`, `GenChunk::make`), and what a chunk of it costs goes by the noise.
- Tests: `TallWorld` holds each way to the ordinary one, the same blocks further up; the scenarios `tall_*`; `compare.py records_probe -k tall_ --pack tools/vanilla/packs/tall`;
  `compare.py terrain_probe --height=-2032:4064` (the game's own functions over a noise as high as that; with four numbers the level's and then the noise's), or `--pack`;
  `feature_probe.py pack <feature_dump> --height=-2032:4064` (the game's features in such a world).

**A server without some of them** (built: `dimensions.nether`, `dimensions.end` of `elaine.json`; `docs/config.md`). Which it runs is a
`server::DimensionSet`, made once (`dimensions_of`) and known to the mail, which every owner asks: `Game::there_`, `Hub::games_`. The table, the indices and the
owners' numbers stay what they are; what is not there has no thread, no game, no port of a reactor or the workers and no ring (`Mail`, `WorkerPool`,
`ReactorConfig::there`). It is no game that stands: `game_stands` says yes of it, so that whoever asks before sending somebody there is
answered as vanilla answers a level that is null, and nobody waits. So:

- "Each of them" walks the set (`for (const u32 d : there_)`); the table is walked for what a world keeps, whoever runs it (`world.json`, an import).
- **A dimension that is named by somebody** - a command's argument, a file - goes through `there_.named(name)` or `there_.has(d)`, never through
  `dimension_named` and `dimension_count()` alone: a command says "Unknown dimension", as of any other name.
- A dimension that something keeps - a player's place to come back to, a villager's workplace, a lodestone - stays what it is and is asked of nobody.
- What only leads there is not made: the strongholds are not looked for where there is no end.
- **So it is of one that the world was made without** (`WorldInfo::without`: a preset of worlds may have no nether or no end, `data-packs.md`, "Dimensions"), until a
  data pack brings it: `dimensions_of(options, without)` is the one place that knows both.

What it looks like from inside: a fire lights no nether portal, and a portal of either kind that is there takes nobody; an end portal opens still
(`EnderEyeItem.useOn` asks for no level). Whoever joins from there, the world's spawn, maps, the end's clock: `what-is-kept-on-disk.md`.

**What of a dimension is its type's** is read from the generated type (`type_of(kDimensions[dimension_])`,
`dimension::Type`): `min_y`, `height`, lava's speed, water that evaporates, a bed's rule, whether its time is fixed,
whether a snow golem melts there and a hoglin becomes a zoglin, how much light its sky gives and how bright a place
without any is (`sky_light_level`, `ambient_light`), what a fire does not go out on (`infiniburn`: bedrock too, in the
end) - and which timelines run in it. **The day and the moon run in the
overworld alone** (`has_day`, `has_moon`): in the nether and the end whatever they say something of is its attribute's
default, whatever the overworld's clock is at - eleven levels are missing of the sky's light in the nether and none in
the end, the sun stands at noon, no undead burns, a turtle's egg hatches rarely, an eyeblossom stays as it is, the moon
is full. Respawn anchors work in the nether alone (`anchors_work`). So who reads the overworld's clock for something that vanilla reads as an environment attribute asks the
type first, as `server/clock.cpp` does; `gen.TIMELINE_ATTRIBUTES` lists the attributes, and the generator stops when a
biome or another timeline sets one. (How dark a monster wants it is by the type too: `spawning::kMonsterLight`.)

**With a data pack** all of these may be otherwise, and by the biome and the hour: whoever asks for one asks `Game::places_`
first (`time.md`, "The attributes of a place").

**What a game still takes for the overworld's**: nothing that is known of.

What the count is bound by:

- **A bit for each in a word of thirty-two** (`DimensionSet`, `Mail::there`, who stands still, who has read what): thirty-one, and the hub
  (`kMostDimensions`, `kMostOwners`). With more the server does not start, and says so.
- **Eight bits of a handle**: two hundred and fifty-six ("Ids and handles").
- **The mail's rings** are one each way between the hub and each, and one between any two games that ever spoke. Each game looks at
  every other's in every loop, which is a load where there is none.
- **Seats**: slots below `Settings::seats()` are players' in every store, so each dimension holds that many slots of
  columns whether anyone is there.
- **A thread each**: more games than cores gain nothing. One that nobody is in ticks all the same, as vanilla's does.

**Whoever writes something with a place for each dimension** makes it by `dimension_count()`, `owner_count()` or `kDimensions.size()` as the thing asks,
or gives it `kMostOwners` places where it must not be allocated - never three.

So this is a design for a handful of dimensions, each with a core of its own, that bears thirty-one. **Tens of worlds with people in each** (an arena for
each match) are another shape, and it is not built here: a pool of tick threads that each run several games in
turn, mail between games carried by the hub and not by a ring for each pair, seats handed out per world. What stays as it is: the hub and what it owns, a
connection's owner and `Route`, the traveller, arriving. What must not be done until then, so that the road stays open: nothing outside
`server::Mail` knows that a ring joins two games directly (a sender names the game, never a ring), and nothing
outside the thread's entry knows that a `Game` has a thread to itself (what is `thread_local` is so because of who
ticks it, and a thread that ran several games would have to give each its own).

## The order to build it in

Each step leaves the server whole and the gate green. Steps 1 to 8 are built (2026-12-20); the rest is not.

1. **One for each thread**: the patch store and the scratch (`thread_local`), with the inventory benchmarks
   before and after. Nothing else changes.
2. **Seats, and the dimension in a handle** (`entity::Store`), still with one game.
3. **The hub, with one game**: the reactor's ports and `Route` (a join is the first handover), the roster, the
   players' files and `world.json`, settings and the tick rate through mail, the console, conducting. Every
   scenario and every probe passes unchanged - that is the proof that the split cannot be seen. (Built with what
   step 4 replaces: the hub's own worker for its files where the workers will have ports, and the one game's own
   count of the random sequences and the maps where `server::Shared` will be. What a game does with another
   game's word of a setting or of the pace is written and has nobody to say it yet.)
4. **Three games**: the table of dimensions ("How many dimensions") and everything made by walking it - three
   threads, the workers' ports, `server::Shared`; `login` names three dimensions; the nether
   and the end were what an import brought, over nothing (`EmptyGenerator`) - and are, since their terrain is ported
   (`world-generation.md`, "The nether and the end"), a generator each in a world that has them
   (`WorldInfo::nether_and_end`, `DimensionRow::kOwn`). What everyone hears crosses. Nobody can cross yet. (Built with what step 5 replaces:
   who dies comes back in the dimension it died in - at its own place if that is in this dimension, else at the
   column of the world's spawn - because there is no road to the overworld yet; a respawn place in another dimension is kept
   and not used. And a player reaches the nether only by its file or by the world's spawn, which is how the
   scenarios put one there.)
5. **A player crosses**: travellers, arriving - by `execute in` and `run` of `/execute` (the rest of it refused in
   our own words), and by a respawn whose place is in another dimension (who dies in the nether comes back in the
   overworld from the first day one can be there); the probe's section. (Built with what later steps replace:
   a target of `execute in ... run tp` that is no player is refused, step 6; every other command under `execute
   in` another dimension is, step 7; a pearl in the air stays where it flies and does nothing for an owner who
   has gone, and who watches a player through its eyes is not taken along, step 8 - all three built since. Who is dying - its twenty
   ticks of falling over not through - is sent by a command as anybody is, since `ServerPlayer.teleport` asks only
   "isRemoved()": `teleport_across` refuses one whose death is over, `take_out` takes the dying out as the
   living, and a death whose last tick falls in the loop of leaving ends where the player arrives - `end_death`,
   from `arrive`. `who_is_dying_is_sent_across`, and the probe's step "to be sent on while it dies".)
6. **Entities cross**: the portal blocks (`docs/blocks-roadmap.md`, section 12), the portal index, bounce.
   (Built: "By a portal". A target of `execute in ... run tp` that is no player crosses too -
   `what_is_no_player_crosses`. Compared with a vanilla server by the portal steps of `command_probe`'s section
   `dimension` - a new portal on ground nobody is near, back by the one that is there, what flies into one and
   the wall behind it, a golem that has no room in the middle of a portal, the end's platform, the credits and
   back - and the blocks by `block_probe -k portal`.)
7. **Commands reach across**: find, act, report. (Built: "Commands". `a_command_reaches_into_another_dimension`, `engine_*`,
   and the probe's steps.)
8. Pearls and `Pull`, a spectator that follows, a map held where it is not drawn. (Built: `server/note.hpp`,
   and where each is described. `a_pearl_brings_its_owner_from_another_dimension`,
   `a_spectator_follows_into_another_dimension`, `a_map_is_shown_in_another_dimension`; compared with a vanilla
   server: the pearl's and the spectator's steps of `command_probe -k dimension`, 0 differ - the map is read from
   the jar and not compared. Left out: the pearls of one who leaves the server from another dimension are not put
   into its file - they fly on, and land for nobody if it is not back; a cartography table makes nothing of a map
   of another dimension; a stack's own marks (`MAP_DECORATIONS`) are put on a map where it is the dimension's own.)
9. Measure, and write the numbers here.

## How AGENTS.md's rules read then

Changed with step 3 (the threads, rules 2, 3 and 6) and step 4 (the rest): done.

- "The **tick thread** owns all game state" - a **game's thread** owns its dimension's; the **hub** owns what the
  server has one of. Rule 1 stands as it is, and names its third cold mutex (`server::Shared`) with step 4.
- Rule 2: after `promote_to_play` only the connection's owner writes its stream, and the owner changes only by
  `Route`. Rule 3: into the ring of its owner. Rule 6: a slot is reused only after its owner sends `Release`.
- Rules 8 to 12 are a game's, word for word.
- Rule 7 gains its one exception: this file's list.
- Plugins: on a game's thread only, an instance a game.
