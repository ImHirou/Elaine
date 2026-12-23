# Architecture

What exists today is the network stack, a world that can be built in - kept on disk, loaded and
unloaded around the players, or imported from vanilla - the entity layer that lets players see
each other, items - stacks, the player's inventory, what is held and worn, what lies on the
ground - the first blocks that do something: a chest, a furnace, a crafting table, TNT - and
what makes blocks act on each other and by themselves: neighbour updates, scheduled ticks,
random ticks. This document explains how the pieces fit and why; `AGENTS.md` has the rules in
short form, `docs/blocks-roadmap.md` the blocks that are still to come.

## Threads and the data between them

```
                 ┌──────────────────────── reactor thread "net-N" (one io_uring) ─────────────────────┐
  TCP ──recv──▶  │ decrypt ─▶ split frames ─▶ inflate ─┬─▶ pre-play: Prelogin (handshake…config)      │
                 │                                     └─▶ play: copy into its owner's `inbound` ─────┼──┐
  TCP ◀─send───  │ send queue per connection ◀── its owner's outbox (SpscRing<OutMsg>) ◀──────────────┼─┐│
                 │ sent buffers ──▶ their owner's `recycled` (SpscRing<ByteBuf*>) ────────────────────┼┐││
                 └──────────── a port for each owner: the hub's, each game's ─────────────────────────┘│││
                 ┌──── a game's thread: "tick-overworld", "tick-the_nether", "tick-the_end" (20 Hz) ──┐│││
                 │ 1. mail; drain every reactor: recycled buffers → pool; Routed / Leave / Packet ◀───┼┘│◀┘
                 │ 2. game logic writes packets into one ByteBuf per player                           │ │
                 │ 3. flush: encrypt all dirty streams in one batch, post Send per player, wake ──────┼─┘
                 └──────────────────────────────────────────────────────────▲─────────────────────────┘
                                                              mail (a ring each way)
                 ┌──────────────────────── hub "hub" (the main thread; no tick) ────────────────────────┐
                 │ sleeps on its bell: a Join from a reactor, a game's mail, the console, a signal      │
                 │ who is online and each one's seat; players' files, world.json, ops.json              │
                 │ what the server is set to; when a game that stands begins a loop; stopping           │
                 └──────────────────────────────────────────────────────────────────────────────────────┘
                   auth workers (2 threads, libcurl): session-server HTTPS, result → Reactor::run_on_loop
                   workers "work-N": files, deflate, the generator - a task out, its result back,
                   each through an SPSC ring of that worker's; one pool, and a pair of rings to every
                   worker for each owner - the hub and each game (see "The world's life cycle")
```

The tick thread is one **game**: a dimension and everything in it. There are three - the overworld's, the
nether's, the end's (`server::kDimensions`) - each on its thread, and that is what the **hub** is for: what
a server has one of belongs to no dimension. A game never reads another's memory; what one says to the
whole server reaches the others as mail, through the hub, a loop later. `docs/conventions/dimensions.md` is
the design, and says how far it is built (a player crosses from one dimension to another; nothing else does yet). Where this
document says "the tick thread", it is the thread of the game in question.

There is no shared mutable state on any hot path. Each arrow between threads is a single-producer /
single-consumer ring with cached indices (`base/spsc.hpp`), so an uncontended push or pop touches no
cache line owned by the other side. (The reactor looks at how far each game has read once in a pass of its
loop, `SpscBytes::look`: one line, which the game writes when it has drained.) Producers batch: the reactor
publishes the inbound ring once per completion batch, the tick thread wakes each reactor at most once per
tick (an `eventfd`, coalesced by `wake_pending_`). One thing is read across threads without a ring, and it is a
gauge that nothing is synchronized by: how many bytes wait to be sent to a player (`Reactor::unsent`, an atomic
for each connection), which its game reads before it begins a batch of chunks, for those that wait for one.

Why the reactor does not run game logic, and the tick thread does not touch sockets: both would need
locks around player state or around the send path. With this split a packet crosses a thread boundary
exactly once in each direction, as a `memcpy` into a ring.

### Reactor (src/net/reactor.*)

What follows is the io_uring backend (`reactor_uring.inl`), which is the one the server is built for. The
logic around it - connections, framing, the queues, closing - is `reactor.cpp` and is shared with the Windows
backend (`reactor_iocp.inl`: a completion port, one `AcceptEx`, one receive into a buffer of the connection's
own and one send in flight per connection, one reactor); a backend is compiled into `reactor.cpp`, so the
split is no call on the path of a packet. `docs/conventions/platforms.md`.

- Ring flags `SINGLE_ISSUER | DEFER_TASKRUN | SUBMIT_ALL`: completions are processed only when the
  thread enters `io_uring_submit_and_wait_timeout`, so there are no interrupts or task-work storms. The
  ring is created inside `run()` because `SINGLE_ISSUER` binds it to the creating thread.
- **Accept**: one multishot accept per reactor; every reactor has its own `SO_REUSEPORT` listener.
- **Recv**: one multishot recv per connection with a provided-buffer ring (2048 × 2 KiB). There is no
  recv syscall and no per-connection read buffer; a frame is parsed straight out of the kernel-filled
  buffer, and only a frame that straddles two buffers is copied into `Conn::in`.
- **Send**: one in-flight `send` (`MSG_WAITALL`, a mebibyte at the most) per connection, the rest queued as an
  intrusive list of `ByteBuf`. Short sends are resubmitted. `TCP_NODELAY` is on because the tick flush is
  already one write per player.
- **Close**: `shutdown(SHUT_RDWR)` forces the armed recv and any in-flight send to complete; the fd is
  closed only after both completions arrived (so no stale completion can hit a reused slot — and the
  24-bit generation in `user_data` guards anyway). A kick is `close_after_flush`: send what is queued (it has
  30 s to go, as in vanilla), `shutdown(SHUT_WR)`, wait for the peer's FIN or 5 s. A full close with unread
  input would become a RST and could discard the disconnect message before the client reads it.
- **Limits** of what may be sent to us: a frame, and what it inflates to, by phase (1 KiB handshake/status,
  64 KiB login, 256 KiB configuration; in play a frame of 2 MiB and a body of 8 MiB, as vanilla); a megabyte in
  all, and a deadline (`login-timeout`, default 30 s), to reach the play state. In play a body is held against
  the most its id's codec can read (`proto/body_limits.hpp`), and against 2 MiB, before it is copied: a longer
  one is cut to a byte more than that, so that whoever reads it finds it malformed and says so - or, of a stack
  that a creative player has, refuses that; what no handler reads is not copied at all.
- **Nobody pays for what another sends.** A reactor's ring to a game (8 MiB) is shared by all its connections
  there, and between two of the game's drains (an epoch) each may put 256 packets into it, and 64 KiB wherever
  there is room. What is heavier than that all of them share: 4 MiB an epoch, counted as inflated, whether it is
  copied or not - and never the last quarter of the ring. What is over it, or finds the ring full, waits in its
  own connection's buffer, in its order. When the game has drained, those that wait go first, in the order they
  began to; a loop with somebody waiting looks every 5 ms. Of one with 256 KiB waiting nothing more is received:
  the rest waits with the system and then with its sender, as on a slow line. So a game that stands closes
  nobody: the ring holds eight seconds of 500 players who run, each buffer five minutes of one.
- **An owner that has no player of a connection yet** - the hub, a game until it has said its first word - only
  keeps what it reads: 64 KiB and 256 packets of it, and no more until that word (`Conn::awaited`). What is read
  behind the packet that sends a player across is kept too, by the game it leaves (`server::Strays`).
- **Slots**: `max-players` + 256 for each reactor. With fewer than sixteen free a newcomer takes the place of one
  that was told to go, or else of the one, not yet in play, that has let us wait longest for what an honest
  client does soon (`Reactor::make_room`).
- **The last resort** (`ReactorConfig`): closed is who lets 16 MiB wait to be sent to it while it takes nothing
  for ten seconds, or 256 MiB whatever it takes - and who has the most, when all together have four gigabytes. An
  honest client comes to none of them. What could pile up for one that reads slowly is its chunks:
  `Game::send_chunks` begins no batch while more than a megabyte waits (`Reactor::unsent`), which slows no line
  down. Who reads nothing at all is put out by the keep-alive, as in vanilla: fifteen seconds after a question that it has
  not answered (`Game::keepalives`; the time that a game stands still is not counted against anybody).

### Connection lifecycle

```
accept ─▶ Handshake ─▶ Status ─▶ close
                  └──▶ Login ─▶ [encryption + session server] ─▶ [compression] ─▶ Config ─▶ Play
slot:   allocated on accept ─────────────────────────────────────────────────── promote_to_play ──▶
        freed by the reactor on close (pre-play)          Leave record ─▶ tick removes player ─▶ Release ─▶ freed
```

An online login waits for the session server, which four threads ask (`SessionAuth`); of a connection that has
closed meanwhile it is not asked, so no more requests wait than connections do.

A packet that does not decode - cut short, with bytes left over, of an id there is not - ends its connection, in
every state, and an answer to what nobody asked (a keep-alive, a cookie) does too: vanilla's words, one line in the
log (`Game::on_packet`, `Prelogin::config`).

Before `promote_to_play`, `Prelogin` (reactor thread) owns the protocol and writes to `Conn::out`. The
promotion emits a Join record `[InHeader][JoinTransport{cipher, threshold}][profile blob]` into the hub's
port; from then on the reactor only forwards, to the port of whoever owns the connection. A connection
closed while in play becomes a *zombie* slot until its owner acknowledges with `Release`, so a
`(slot, gen)` an owner still holds can never point at a new connection.

A connection in play has one owner at a time: the hub first, then the game it is handed to. The hub does
not hand a Join on at once: it sees that the profile is in the world once (whoever is here under it is put
out by its game, and the newcomer waits for that), asks its worker for what is kept of the player, gives
it a seat - and then gives the connection away (`OutKind::Route`): the reactor tells both the old owner
and the new (`InKind::Routed`), in the order of everything else it writes, and the hub mails the game the
player (`server::Traveller`: the seat, the cipher, what the login said, the file's bytes, and whatever
the connection sent meanwhile). The game makes it a player behind the loop's packets, a tick later as a
rule ("Players" under "The world's life cycle"). A connection that closes meanwhile never was a player;
its slot is released by whoever owns it then. `server/travel.hpp` has the order of a handover, and it is
the one a player will cross from one dimension to the next by.

### Tick thread (src/server/game.*)

One tick, in vanilla's order (`MinecraftServer.tickChildren`):

```
chunks in ─▶ drain packets ─▶ block ticks ──▶ block + light changes ─▶ chunks out ─▶ entity tracker ─▶ block events ─▶ entity ticks ─▶ block entities ─▶ per-player tick ─▶ send chunks ─▶ flush
(what the    (move, click…)   (the clock;     (ChunkHolder             (saved,        (ChunkMap.tick)   (a chest's      (items, TNT,     (furnaces)       (ack, equipment,     (PlayerChunk
 workers                       scheduled,      .broadcastChanges)       unloaded)                        lid)            falling blocks;                   head, pickup, pose)  Sender)
 finished)                     then random)                                                                              menus)
```

The order is observable, so it is copied: a block change reaches a client before the entity
movement of the same tick; the tracker runs before a player's own tick, which is why other players
see a head turn one tick after the body and a new pose one tick after the key that caused it; a
menu is brought up to date (`ServerPlayer.tick`) before the player's connection ticks, so a slot
changed by a pickup is sent with the pickup and one changed by a key (F) a tick later; block
entities tick after the entities, so what a furnace cooked in a tick reaches its menu in the next;
an explosion happens in the tick of its TNT, and the blocks it took go out with the next tick's
block changes - after the `explode` packet, as in vanilla. The entities themselves tick in the
order they were made (`Game::tick_entities`, one list for items, TNT and the living, as
`EntityTickList`): an explosion throws the item that ticks after it in the same tick and the
one before it in the next. What is made while the list is walked ticks from the next tick on.

A player is an entity: position, rotation and everything other players are shown live in the
entity table (below), where players are the first rows - a player's index here is its entity
index. What only a connection has stays in `Game`, split by access pattern: view centre, pending
ack and output buffer are parallel arrays at that index; everything else is a cold `Player` struct.
Removal swaps with the last element so bulk passes stay dense. `slot_to_player_[reactor][slot]`
maps inbound records to the index.

`Game::flush` is where outbound cost concentrates: all streams with output are encrypted by
`cfb8_encrypt_batch`, then each buffer is posted to its reactor and comes back through `recycled` after
the send completes. Buffers never cross threads any other way, so both pools are lock-free by
construction.

## Entities (src/entity/, src/server/players.cpp)

The heaviest path of a server like this is telling N players about M moving things, every tick.
Three decisions carry it: how entities are stored, how "who sees whom" is found, and how movement
is encoded once for everyone who sees it.

### One table for everything (`entity::Store`)

Players, mobs, items: one table of parallel arrays indexed by a dense entity index. Not "players
here, mobs there" - the passes that dominate a tick treat an entity as a point that moves and must
be shown to whoever is near; one table means one tracker pass, one id space, one handle type, one
set of columns for plugins. What differs between kinds lives *beside* the table:

- **Players are the rows `[0, players)`** - the player prefix. Viewers are therefore contiguous
  (the visibility scan over them is a straight SIMD loop), and the game's per-connection columns
  share the index. Creating a player moves the first non-player row to the end; removing one
  fills the hole with the last player, then that hole with the last row.
- **What only some kinds have** (AI state, an inventory, a path) belongs in side tables keyed by
  slot and iterated on their own, not in columns every row pays for.

A dense index is only valid until the next create/destroy. Everything that outlives that uses the
**slot**: a stable index, reused once its entity is gone, with a generation. `Handle` packs both
into 53 bits (it survives being a Lua number); the **network entity id is slot + 1**, so ids stay
one or two VarInt bytes for the whole uptime - they are in every movement packet - and "which
entity is id N" is an array lookup. A despawn tells its viewers at once, in order, before the slot can
be handed out again; but a client goes on hitting what is gone for as long as its line takes to say so,
and by then the number must not be an arrow's (vanilla never gives one twice, and puts out who hits an
arrow). So a freed slot rests: half a minute, the first freed the first given again, while the table
grows - and no more than 65,536 at a time (`Store::kRestMs`). The slots below max-players are seats: a player's
slot is the seat it was given (`entity::Seats`, the lowest free), what is not a player takes a slot
above them, and two bits of a handle's generation name the store's dimension
(`docs/conventions/dimensions.md`, "Ids and handles").

Columns are 64-byte aligned, their capacity a multiple of 64 rows with zeros past the end, so SIMD
loops read whole blocks. `entity::Columns` is the same data as a plain C struct: the view the
LuaJIT FFI will get.

### Who sees whom, and telling them (`entity::Tracker`)

A port of vanilla's `ChunkMap.TrackedEntity` + `ServerEntity` (26.3 - which differs from 1.21.x in
ways no one documents: movement deltas are "stepped paths" with a tick count, `move_entity_rot` has
its fields in another order, pairing is sent as a bundle, visibility is re-evaluated on every
movement packet). State: one bit per (player, entity) pair - a row of words per player, indexed by
dense entity index - and 64 bytes per entity of what its viewers were last told (`Sent`). One
pass per tick, in three steps:

**A. Visibility.** Vanilla looks at a pair again on two events: the entity changed section, or the
player sent a movement packet. So only those are looked at. A player that moved has its whole row
redone: the players by a SIMD scan over the position columns, 64 answers per word, XORed with the
row; everything else by re-testing what it sees plus what stands in the cells of `entity::Grid`
that its range touches. Players that stood still only test the entities that moved. The test is
vanilla's - horizontal distance against the smaller of the type's range and the player's view
distance, inclusive, computed without a fused multiply-add so that a pair on the boundary falls on
the same side as in Java.

Chunk-sized or section-sized cells are the wrong shape for this: a player's range is 160 blocks, so
a query would touch 21 x 21 chunk cells to find a few dozen entities. The grid's cells are 64 x 64
blocks (6 x 6 per query), holding only non-players; measured at 500 moving players + 20 000 mobs:

| "what could this player see" | tracker tick |
|---|---|
| one SIMD scan over all entities (11 us per player) | 6.5 ms |
| grid, 32-block cells | 2.4 ms |
| grid, **64-block cells** | **2.0 ms** |
| grid, 128-block cells | 2.1 ms |

With players only the grid is never asked: 500 players are 8 words.

**B. Encode once.** `ServerEntity.sendChanges` runs for every entity, once, into an arena: the
packets of entity e are the bytes `[off[e], off[e+1])`, in dense order. All viewers of an entity
are told the same thing - a delta against the position *they all* believe (the base), which is
also the position a newcomer is given in `add_entity`, so the next delta fits everyone.

**C. Fan out.** For each player, each *run* of consecutive set bits `[a, b)` in its row is one
`memcpy` of `arena[off[a], off[b])`. A player in a crowd sees everyone: two runs, two copies,
however many entities.

The same once-only rule holds for pairing: the bundle that introduces an entity is encoded the
first time someone needs it in a tick and copied after that (a player joining a crowd appears to
everyone at once).

### What a tag says of an entity (`entity::Cold`, `server/save/entity_tags.cpp`)

Most entities are what their type makes them. A few are told more by a tag - `/summon pig ~ ~ ~
{CustomName:"Bob",NoAI:1b}`: a name and whether it shows, tags
to find it by, whether it is heard, glows or thinks, its health, an armor stand's pose and what
it holds and wears. That is not a column of the table - nothing walks it - but a record by
slot (`Store::cold`), made when a tag says something and gone with the entity. It is read in
three places: when the entity is shown (`Tracker::non_default` / `put_data`: the custom name
as an optional text component, the flags of `Mob` and `ArmorStand`, six rotations - each only
where it is not the default, as `SynchedEntityData.getNonDefaultValues` has it), when it is
saved as a tag (`Game::save_entity`), and when its chunk is written: behind an entity's record
there is a tag of what was said of it (version 3 of the records), read back by the reader a
command's tag is read by.

The keys are those of `Entity.load` and of `readAdditionalSaveData` of `LivingEntity`, `Mob`,
`AgeableMob`, `ItemEntity`, `PrimedTnt`, `FallingBlockEntity` and `ArmorStand`. A tag is read
whole before an entity is made of it; what this server cannot make is refused in words of our own:
a young one of a type whose young have no size here (a panda: `Game::can_be_baby`), a small armor
stand, a marker - each another body to the physics, which has no recording of them - and a name
with a part of a text that is not read. What the classes below those save is read of a type that
has a mind (a pig's variant, a vindicator's `PatrolLeader`) and of a camel husk, and not of others
(a villager's trades); a `UUID` is taken where `EntityType.loadEntityRecursive` makes the entity
(`/summon`, a spawner: `Game::summon`'s `named`), whom its `Passengers` name is made with it (`Game::summon_with_riders`), and "Spawn eggs" below lists
the keys that are left. Its `attributes` are read ("Attributes", below). `NoGravity` reaches the body of
what moves here (a mob, a primed TNT, a falling block: `Entity.getGravity` is 0 for it), and stays
with its chunk.

### Who an entity is (`entity/identity.hpp`, `Store::find`)

A row moves, a slot is another's when its entity is gone, and a handle names nobody after a chunk has been away. What an
entity keeps of another beyond that - who shot it, who hurt it, whom a bullet is after - vanilla keeps as an
`EntityReference`: the object it was found to be, and its UUID, by which it is looked for again when the object is gone from
the level or was never found. Here that is `entity::Ref` (a UUID, a handle, whether it is anybody) and `Game::referred`:
the handle if it resolves, else whoever has the UUID now. So an arrow whose skeleton is in the next chunk to load is that
skeleton's as soon as it is there, and a player who left and came back is the one. Nobody is told when somebody comes:
whoever asks, asks again. `Game::entity_with` is `ServerLevel.getEntity(UUID)`; a player whose death is over
(`flag::kGone`) is nobody to either, as a removed entity is to vanilla, and what is in another dimension is nobody here
(`docs/conventions/dimensions.md`, "Ids and handles").

The way from a UUID to its entity is an index, and the question is who pays for it. Vanilla enters every entity in a hash map
as it is added and takes it out as it goes; and entities come and go by the thousand - items, orbs, arrows. Who asks is a
chunk that is read (of each entity it holds: is it here already?), a player that comes, an arrow whose shooter is not where it
was, a command: where players walk about somebody does in most ticks, where they stand at their farms nobody for minutes. So
`entity::UuidIndex` is made when somebody asks, of all there are, and kept while somebody does:

- Nobody asks: there is none, and an entity that is made costs one branch.
- Somebody asked: what is made is entered (a hash and a store into a flat table of 4-byte entries: the slot, eight bits of the
  hash). What goes is not taken out: an entry is believed if whoever is in its slot has the UUID that was asked for.
- Half full of those and of the gone, it is made anew with at least four buckets for every entity there is - or given up,
  if nobody has asked since the last time.

What was weighed against it, for ten thousand entities - by counting, not by a clock (`bench 'entity: '` times what was
built): a walk over the UUIDs is 160 KB for each who asks, and an arrow whose shooter is not here asks each tick it flies; an
index that every entity enters and leaves is a hash and a store or two, twice for each, for ever; one of what lives alone
leaves out what a selector, a camera and a tag's `Owner` may name; one made in every tick that somebody asks in is ten
thousand hashes a tick for as long as one arrow flies.

A UUID is in a level once (`PersistentEntitySectionManager.addEntityUuid`): `/summon` refuses a second, a spawner waits
again, a record in a chunk of one that is here already is passed over with a word in the log - and for a player who comes,
whatever has its UUID is put out (`Game::seat_player`: `ServerLevel.addPlayer`).

A chunk's entities are none of the level's until all of them are made (`EntityStorage.loadEntities`: a list, added afterwards):
what is looked for as it is read (`NeutralMob`'s `angry_at`) is not found in its own chunk (`Game::read_from_`), and what is
looked for when somebody asks is.

Who hurt an entity (`Vitals::by_mob`) it forgets after a hundred of its ticks, and when that one is dead - which vanilla looks
at in every tick of every entity, and `Game::last_hurt_by_mob` when it is asked: one that is dead then, or a player that has
come back from its death since the hit (`Player::back_pass`), is dropped; so whoever writes an entity down asks first.

### Wax and the axe (`server/items/transformers.cpp`)

Two ways an item makes the block it is used on another block. A honeycomb is a class
(`HoneycombItem.useOn`, `PORTED_ITEMS`): copper becomes the block `WAXABLES` names for it, with
the properties it had (`world::waxed_block`: a table by block, the state's offset stays). An axe
is none: since 26.x `Item.useOn` asks the stack for its `block_transformer` component, which
names an entry of the registry `data/minecraft/block_transformer/` - a list of transforms, each
a state provider, a sound, a particle, the faces it may not be used on. `gen_game.py`
(`block_transforms`) turns the axe's file into tables - every rule in it is "this block becomes
that one with its properties" - and stops at anything it has no table for; the hoe's and the
shovel's files ask about the block above and make farmland and paths, and are left out by name
(`UNPORTED_TRANSFORMERS`). `Game::transform_block` is `BlockTransformer.transformBlock`: the
shield in the other hand that takes the click instead, the first transform with a rule for the
block, the new state shaped by its neighbours where the transform says so, the sound and the
level event to everyone but the player, and - a copper chest - the particles on the other half
too, which becomes the same block by its own `updateShape`.

A stack's transformer is its item's: `block_transformer` is not a component a patch may set
here (it may take it away). A rule whose result is a block the server cannot simulate - copper
bulbs, lightning rods, golem statues - does nothing. A copper door's transforms are its own
(`update_from_neighbors: false`): the half that was clicked is set, and the other half takes
after it - asked of its neighbours first, the new half would be made the old block again. A honeycomb is used up
and the axe wears by what its transform says (`item_damage_per_use`, `Game::hurt_and_break`) -
but a creative player's. Compared with a vanilla 26.3 server by
`tools/vanilla/swing_probe.py`: the blocks, sounds and level events are the same; the one
difference is the second `swing_animation` vanilla sends for any successful `use_item_on`
(`handleUseItemOn` holds the branch twice), as for a block that is placed.

### Spawn eggs (`server/items/spawn_eggs.cpp`)

An egg is a `SpawnEggItem` (`ItemInfo::kind`, entered in `PORTED_ITEMS`), and what it makes is not
in the item but in its `entity_data`: every egg has one of its own (`{id:"minecraft:pig"}`, the
item's default component - no table of eggs is kept), and a stack may carry another type, more of
a tag, or none (`!entity_data`: it makes nothing). Used on a block (`use_item_on`, once the block
itself had its say - a chest opens, and nothing hatches in it), it makes that type where
`SpawnEggItem.useOn` puts it: in the clicked block if that has no collision shape (a plant, a
torch), else against the face that was clicked. `EntityType.getYOffset` lets it down from a block
up onto what that block holds - and, put on top of the clicked block, onto that one: a slab's top,
a fence's 1.5. Only the shapes of that column count (`Level.getCollisions` of its cells), however
wide the body: an iron golem beside a pillar it overlaps stands on the ground
(`world::spawn_offset`, held to `slow::spawn_offset` by the collision tests). It looks a way drawn
at random, its head the same way.

What it is, is vanilla's, in vanilla's order (`EntityType.create` with `createDefaultStackConfig`). A mob is made as a
new one and finished (`Game::finalize_spawn`); it takes what the stack's components give it
(`applyComponentsFromItemStack`: `Game::take_stack_components` - a name, custom data, and what the `applyImplicitComponents`
of Cow, Pig, Chicken, MushroomCow, Frog, Sheep and Shulker take: a variant, a sound variant, a colour); and the egg's own tag
is loaded over that (`TypedEntityData.loadInto`: `Game::load_over`): what the mob saves - every key, as `/data get` shows
them -, the tag merged over it (`nbt::merge`: two `data` compounds become one, `{id:"stick"}` over an enchanted sword is an
enchanted stick), read as `/summon` reads a tag, `Pos` included (held to the world's edges; with a number in it that is none
the mob is nowhere, where vanilla throws: nothing is made), and put onto the mob. So the tag has the last word on
every key this server reads, whatever was drawn, and none on what it does not name. Every egg has a tag, so a mob is saved
and loaded with nothing in it too, and what does not come back as it was is another then, as in vanilla: a camel says that
it is tame, and is shown so. (What a mob is made as and saves is kept: an enderman's anger ends at 0, where
`/summon`'s `{id}` reads as -1.)

What vanilla's loaders read of a tag and this server does not - an egg's, `/summon`'s, a spawner's: of any entity
`HasVisualFire` and `Team`; of what lives `HurtTime`, `DeathTime`, `FallFlying`, `sleeping_pos`,
`current_impulse_context_reset_grace_time`, `current_explosion_impact_pos` and `locator_bar_icon`; of a mob its
own loot table (`DeathLootTable`, `DeathLootTableSeed`); a mooshroom's `stew_effects`, a
camel's `Owner`, a raider's `RaidId`; and whatever a class keeps whose type has no mind here - of a camel husk what it is as
a horse, when its pose changed and `InLove` are read, `LoveCause` is not; and of the types a structure comes with (a villager,
a witch, a cat ...) it is not read and kept as it was said, for the day there is a mind to read it (`kUnread` in
`server/save/entity_tags.cpp`, `entity::Cold::unread`), but for what a client is shown by: a villager's kind, trade and level,
the coat of a cat, a zombie nautilus's variant.

It is loaded into the mob that is there, not into a second one, because vanilla's is one object: its id, its UUID (which
vanilla puts back, whatever the tag says), the tick it was made in, the attributes and modifiers the tag does not name
and what `finalizeSpawn` did to its navigation are kept by no save. `Game::apply_entity_tag` therefore takes a mob that
has been drawn over and dressed: what the tag's keys are the whole of is replaced - `Cold`, the effects, what its class keeps
behind its mind -, an age crosses nought as `setAge` does, and an attribute is put over what is there. Nobody has been shown
the mob, and the tracker is told to take it as it is then (`Tracker::created_as_it_is`: vanilla makes the
`ServerEntity` when the entity is added to its level).

What is no mob has no `finalizeSpawn`, and a new one saves what a tag without the key reads as: it is what `/summon`
makes of the egg's tag over the stack's name and custom data. A tag this server cannot make an entity of (a baby panda, a
small armor stand) makes nothing, as it makes `/summon` fail - a mob is taken away again before anybody has heard of
it -; on the three types `EntityType.onlyOpCanSetNbt` names - a falling block, the command block and spawner
minecarts - the tag counts for an operator only: whoever else gets a falling block of sand. The components are held as
their wire bytes (an id of a registry or of an enum, decoded and held to its range when the stack was made), so a value
is one varint. The same is done for a young one an egg makes of a mob of its kind (`egg_on_mob`), after what
`getBreedOffspring` gave it. The other direction - `Entity.get` of these components, which `copyFrom` asks when
an entity becomes a stack - is `Game::save_to_bucket` for who goes into one (`server/items/mob_buckets.cpp`, which asks
`take_stack_components` for who comes out); `Mob.getPickResult` gives a bare egg. An armor stand's item goes the egg's way
(`Game::hatch`), and a boat and a cart take them of their stack, out of a hand or a dispenser (`Game::make_boat`, `Game::put_cart`).
What calls `applyComponentsFromItemStack` too and makes no entity here yet: a
lingering potion its cloud (`AreaEffectCloud`: the potion's contents and duration scale). An arrow does
(`AbstractArrow`'s constructor, of the stack it is picked up as: `Game::name_after_stack` - a name, custom data; not
`Projectile`'s `can_break`), and what is thrown takes nothing of its stack.

The middle click on a mob (`pick_item_from_entity`, `Mob.getPickResult`) gives its egg -
`SpawnEggItem.byId`, which the generator turns round into `kSpawnEggOf` - and on an armor stand
its item, into the hand as a picked block goes (`tryPickItem`). `use_item`, the right click on no
block, is acknowledged and turns the player the way the packet says (`handleUseItem`); no item's
`use` is implemented yet.

Compared with a vanilla 26.3 server (`tools/vanilla/command_probe.py`, section eggs): where each
mob appears and how it looks, a name, the merge, `Pos`, another type, none, a monster's egg, the
middle click - the same bytes. What differs, and why:

- `Mob.finalizeSpawn` and its class's are run as far as they are ported (`Game::finalize_spawn`; what is
  drawn there is vanilla's, so not compared here: `tools/vanilla/mob_probe.py`, part `eggs`, asks what must hold
  whatever was drawn).
- A mob says what it says now and then as it appears (`EntityType.spawn`: `Mob.playAmbientSound`,
  `Game::play_ambient_sound`, the one the ambient sound of `Mob.baseTick` plays) - of a type that has
  a mind; one that has none is silent, its class's sound being unknown here. Vanilla's sound comes
  behind the add_entity, this one ahead of it: it is a sound at a place, which a client plays
  whether it knows the mob or not. Compared in `tools/vanilla/mob_probe.py`, part `eggs` (this
  section's mobs are compared without it).
- In peace a monster's egg makes nothing (`SpawnEggItem.useOn` and `use`: "!type.canSpawn(level)" is FAIL;
  `Game::can_spawn`), on a spawner neither.
- An egg used on no block (`use_item` -> `SpawnEggItem.use`) looks as a bucket does
  (`Game::pov_hit`: `getPlayerPOVHitResult`, a source of fluid stopping the look) and makes its mob only
  where that meets a liquid's own block - not a block that holds water - in that block, at its
  bottom (`EntityType.create` without `tryMoveDown`).
- On a trial spawner it sets both its configs to the egg's mob, and the trial begins anew
  (`Game::use_egg_on_trial_spawner`: docs/conventions/spawning.md).
- Not there: the pick of what this server
  does not simulate and,
  with ctrl, the profile of a player.

### Game modes (`server/game_mode.hpp`, `Game::set_game_mode`)

A player has a game mode and the one before it (`ServerPlayerGameMode`): two bytes of `Game::Player`.
Its abilities are not stored - they are what `GameType.updatePlayerAbilities` makes of the mode
(`abilities_of`), with the one bit that is the player's own, whether it is flying. Everything a
handler asks is one of four questions, named as vanilla names them: `instabuild()`
(`hasInfiniteMaterials`, `preventsBlockDrops`), `may_fly()`, `may_build()`, `spectator()`.

`Game::set_game_mode` is `ServerPlayer.setGameMode` with `changeGameModeForPlayer` in it, packet for
packet: the abilities (who flew comes down if the ground is within a block: `isInRangeOfGround`),
`player_info_update` with `UPDATE_GAME_MODE` alone to everyone, the game event, the camera back
to the player itself, the abilities once more. `/gamemode`, `/defaultgamemode` and the switcher
(`change_game_mode`, F3 + F4: the command, for who may use it) all end there. A newcomer's mode is
`calculateGameModeForNewPlayer`: the server's, if it is forced (`force-gamemode`), else the one in
its file, else the server's (`gamemode`, which `/defaultgamemode` changes until the server stops -
as on a dedicated vanilla server, whose properties win over the world's at every start).

What the handlers do with the answers:

- **Used up** (`ItemStack.consume`, `Game::consume`): a block that is placed, a spawn egg, a
  honeycomb, dye and ink on a sign, a fire charge on TNT - one less, but for a creative player. A
  bucket is `ItemUtils.createFilledResult` (`Game::filled_result`): the other bucket in the hand
  if that was the last of the stack, else into the inventory, else on the ground.
- **Made of nothing**: `set_creative_mode_slot` is passed over unless the player has no end of
  materials; pick block makes a stack only then, `/give` and a pickup destroy what does not fit
  only then - anyone else's rest stays on the ground.
- **May not build** (an adventurer, a spectator): `ItemStack.useOn` is not run, a bucket and an
  egg in the air do nothing (`Player.mayUseItemAt`), no block breaks (`blockActionRestricted`).
- **Breaks at once, or mines**: a creative player's block is gone with the packet and drops
  nothing; a survivor's is counted, drops and wears its tool ("Mining").
- **A spectator** is shown to spectators only, and to them nobody who looks through another's eyes
  (`ServerPlayer.broadcastToPlayer`: two flags of the entity, `kSpectator` and `kCameraAway`,
  which `entity::Tracker` asks wherever it asks whether a pair is in range - so a change shows when
  one of the two next moves, which is when vanilla asks, `ChunkMap.move`). It has the invisible
  flag, pushes and wakes nothing, picks nothing up, is in the way of no block and of no explosion.
  Its click opens what has a menu - without a key (`LockCode.canUnlock`), without the chest
  counting it among its openers - and does nothing else; a click in a menu sends the menu back.
- **The camera** (`Game::set_camera`, `tick_camera`: `ServerPlayer.setCamera` and the part of its
  `tick`): a spectator that clicks an entity (`spectator_action`: near enough, and one that can be
  picked - not an item, not another spectator) is taken there and told (`set_camera`), is where
  that entity is every tick after, and has its own eyes back when it sneaks, when the entity is
  gone, when it is teleported, and when it is a spectator no more. `teleport_to_entity` takes it
  to whom it names.

Compared with a vanilla 26.3 server: `command_probe.py` (section `gamemode`: every answer, the
order of the packets, who is shown a spectator when, the camera) and `swing_probe.py` (a survivor
and an adventurer using things). What differs:

- **`gamemode` is creative unless it is set**, where vanilla's default is survival: a survivor
  mines ("Mining", below), and has neither health nor hunger yet.
- **`can_place_on` and `can_break`** are not read (a stack with one is refused), so an adventurer
  places and breaks nothing at all.
- A spectator's click on a portal, and the line over the hotbar when a container gives it no menu
  (`container.spectatorCantOpen`): there are no portals, and every container here has one.
- `/give` leaves the rest of a stack at the player's feet with no delay, but not for that player
  alone (`ItemEntity.setTarget`).
- An entity that changes its data in the tick in which somebody comes to see it: vanilla shows it
  with the data of its last update (`ServerEntity.trackedDataValues`) and sends what changed
  behind it; here it is shown as it is. A client ends with the same data. (Seen where a spectator
  turns creative right after a teleport brought it into view: `flags 32`, then `flags 0`.)

### Mining (`server/blocks/mining.cpp`, `server/items/loot.cpp`, `item/tool.*`, `tools/mcgen/gen_mining.py`)

Who breaks blocks at once says so and the block is gone. Everybody else mines, and mining is a
conversation in which the client does the counting: it says where it began
(`player_action`, `START_DESTROY_BLOCK`), adds a tick's share of the block every tick by itself,
takes the block away on its own side when the sum reaches one and says so (`STOP_DESTROY_BLOCK`),
or gives up (`ABORT_DESTROY_BLOCK`). `ServerPlayerGameMode` counts ticks between the two and
takes the client's word if, by its own reckoning, 0.7 of the block is done. It is ported field for
field (`Game::Player::Mining`, `handle_block_break_action`, `tick_mining`, `destroy_block`):

- **The share of a block a tick** is `BlockBehaviour.getDestroyProgress`: `Player.getDestroySpeed`
  over the block's destroy time, over 30 with the right tool and 100 without - in float, as it
  is written, because the client computes the same number (`server/blocks/mining.hpp`, pure functions).
  The speed is the stack's (`Tool.getMiningSpeed`: the first rule of its TOOL component that has a
  speed and names the block), plus `mining_efficiency` if that is more than 1, times
  `block_break_speed`, times `submerged_mining_speed` with the eyes under water, a fifth off the
  ground. A block's destroy time and whether it drops only to the right tool
  (`requiresCorrectToolForDrops`) are columns of `gen::mining` by block - neither differs between
  the states of one block, which the generator checks. An item's TOOL component is its default
  one, as tables: rules in their order, each over a set of blocks (a tag or a list, as bits).
- **What the others see** are the cracks (`block_destruction`: the miner's entity id, the block,
  a stage - sent when the stage changes, to everyone within 32 blocks but the miner, whose client
  draws its own) and a level event a tick (2019, and 2020 every fourth: the dust and the sound),
  which goes to the miner too. **What the miner is told** is the ack of its predictions
  (`block_changed_ack`) and nothing else, unless the server does not agree: then the block as it
  is. Out of reach, not even that - the ack takes the client's guess back.
- **Vanilla's oddities are ported with it**, because a client can see them. A block that is let
  go of too early is "delayed": the server counts on by itself - but `tick()` hands
  `incrementDestroyProgress` the tick the block was *begun at* where the ticks *spent* are meant,
  so the block goes in the next tick, and the stage the others are shown is the low byte of a
  tick count. `lastSentState` is not reset by an abort. A block begun on air is "mined" at stage 10.
- **`destroyBlock`**: `Item.canDestroyBlock` (a weapon breaks nothing in a creative hand, the
  debug stick in nobody's), a game master block for an operator alone, `playerWillDestroy` (the
  break is seen and heard by the others; an unstable TNT goes off), the block goes, and - not for
  a creative player - the tool wears (`mineBlock`) and, with the right tool, `playerDestroy`
  drops what the block gives.

**What a block gives** is its loot table, all of it. `gen_mining.LootCompiler` turns the jar's
1201 tables of blocks into rows - pools, entries, conditions, functions, each a kind
`server/items/loot.cpp` has a case for, written from its class; a construct it has no word for stops
the generator - and `server::loot::block_loot` runs them for a context: the state, the tool,
whether an entity broke the block, the block above or below (the other half of a plant), the
draws. A table of a block is pools of one roll over one entry, so nothing is drawn by weight:
the pool's condition, the first of the entry's alternatives that holds, then the functions of
the entry, the pool and the table. So silk touch takes glass, shears take leaves, fortune moves
a chance along its table and multiplies an ore's count, a double slab is two and a crop gives by
its age - and the same evaluator, with no tool, is what an explosion, a fluid, a block that
breaks by itself and `/setblock destroy` drop by (it replaced a reduction of every table to
"no tool, an explosion", two candidates a block). There is no explosion radius in any context
here - TNT does not decay its drops - so `survives_explosion` holds and `explosion_decay` does
nothing. A chest, a barrel or a furnace drops with its name (`CopyComponentsFunction`), which is
asked while the block entity is still there. `IceBlock.playerDestroy` (water where it stood on
something, unless the tool keeps ice whole) and `InfestedBlock.spawnAfterBreak` (a silverfish)
are the two hooks of placeable classes that are ported; `gen_mining.MINING_HOOKS` names every
hook of a placeable class that a player's breaking runs, and a new one stops the generator.

**Wear** is `ItemStack.hurtAndBreak` (`Game::wear`, for the stack in any equipment slot of a
player or a mob; `Game::hurt_and_break` for a hand): a damageable stack is so many
points nearer its end - less what unbreaking lets off, a draw a point (`RemoveBinomial`, the
enchantments' ITEM_DAMAGE effects as rows) - and at its end it is gone, which whoever sees its
holder is told (entity event 47 or 48). A mined block wears a tool by its `damage_per_block`,
but not one that broke at once; shears wear on anything but fire; an axe by what its transform
says, flint and steel by one a TNT. Never in a creative hand.

**What enchantments give attributes** (`Game::equipment_changed`, in `server/entities/attributes.cpp`): a
stack's enchantments with an ATTRIBUTES effect - efficiency, aqua affinity, depth strider and
five more - put a transient modifier on whoever holds or wears the stack in a slot the
enchantment is for, named after the effect and the slot, and take it off again when the stack
goes (`LivingEntity.collectEquipmentChanges` against what the tracker showed last) - after the
stack's own ATTRIBUTE_MODIFIERS, the item's (a sword's damage and speed, a chestplate's armor:
`item::item_modifiers`), which is the first half of `ItemStack.forEachModifier`. Players, mobs and
armor stands. That is how efficiency reaches `mining_efficiency`, on the server and - told like
any attribute - in the client that counts.

Compared with a vanilla 26.3 server by `tools/vanilla/swing_probe.py`, section `mine`
(`compare.py swing_probe -k mine`): a block held until it gives, given up, let go of too early,
at once, with the right tool, the wrong one, silk touch, shears, a tool at its last point, an
unbreakable one, efficiency, a second block begun over the first, out of reach, by an
adventurer, by a creative player with a sword - the cracks stage by stage, the events, the
drops, the slots and the acks are the same. The bot counts the server's own ticks of mining
(its level events) and every case ends in the middle of a stage; in a step of mining what is
told of items is compared apart from the rest (a vanilla server shows a new entity the moment it
is made, ours when the tracker next looks: the same tick, another place in it). The modifiers of
enchantments are in `command_probe.py`, section `attribute`. What differs, or is not there:

- **Whether a player stands on the ground** is what its client last said. A vanilla server moves
  a player by itself as well, every tick (`Player.getMoveSimulationType`: the authoritative side
  *and* the server), and its `onGround` is what that found unless a packet of the same tick said
  otherwise: a client that says "in the air" and sends nothing more is on the ground a tick
  later there, and stays in the air here. A real client says where it is whenever it moves.
- The statistics (`BLOCK_MINED`, `ITEM_USED`, `ITEM_BROKEN`): there are none. (The experience of
  ores, sculk and spawners - `DropExperienceBlock.spawnAfterBreak` and its like - is in "Experience".)
- **A block whose class is not ported** - a beehive,
  a decorated pot; they are in imported and generated worlds - is mined by `Block`'s own rules: its
  class's `attack`, `playerWillDestroy` and `playerDestroy` are not run, and it drops what its
  table gives. What a block entity that is kept as a tag would add
  to its stack is not read (`gen_mining.UNREAD_COPIES`): a nest drops without its bees, a
  cracked pot nothing (its sherds are `DynamicLoot`). (A shulker box, a head and a banner are read:
  `READ_COPIES`, `Game::block_entity_component`.)
- **A TOOL component of a stack's own** is refused as before (`item/components.cpp`); one that a
  patch takes away (`!tool`) is gone.
- **`can_break`** is not read, so an adventurer mines nothing.
- The puff a silverfish comes out in (`Mob.spawnAnim`, an entity event) is not sent: nobody has
  been shown the silverfish when it would go.
- `EnchantmentHelper.onHitBlock` (channeling on a lightning rod, in a thunderstorm) and the
  piglins that guard a block: neither is there.
- A `player_action` with a negative sequence is passed over; vanilla acts on it first and then
  throws.

### Attributes (`entity::Attributes`, `server/entities/attributes.cpp`)

Every living entity has an `AttributeMap`: forty attributes in 26.3, of which its type's
supplier gives it some thirty with a base each (`DefaultAttributes`), and on each a base that may
be set and modifiers that come and go. Nearly every entity is exactly what its supplier makes
it, and that decides the layout:

- **The tables** are generated (`tools/mcgen/gen_attributes.py`, from what `mcgen.py gamedata`
  extracted: `attributes.hpp`): the registry in its order - an attribute's id on the wire - with
  default, range and whether clients are told; the 75 suppliers the 93 living types share, each
  a row of bases; the modifiers that are static fields of the game's classes. The generator
  stops at a supplier whose base lies outside its attribute's range: then the base is the value,
  and a table lookup answers `getAttributeValue` for an entity nobody changed.
- **`Head`, 16 bytes a slot**: which instances exist (40 bits), where the entity's own are (24),
  which of them clients are yet to be told (40), its supplier and one flag. Vanilla makes an
  instance when it is first asked for (`AttributeMap.getInstance`) and from then on tells
  clients of it and saves it, so "exists" is state of its own - a pig that has ticked once
  has a `movement_speed`, one that has not has none - and it is all the state most entities
  ever have.
- **`Own`**, for the few with an instance that is not its supplier's: a base that was set,
  modifiers. A player has one (a creative player reaches further by a modifier); a mob that
  nobody touched has none. The bonus `Mob.finalizeSpawn` puts on every mob's `follow_range`
  would give every mob one, so it is not kept as a modifier: a flag says it is there, its
  amount is made of the mob's UUID when it is asked for, and it becomes a modifier like any
  other when something writes to that instance. Spawning or loading a mob allocates nothing.
- **Nothing here is walked by a tick.** What every tick reads of every entity comes from its
  type - a `phys::Kind` made once a type - unless one bit beside the entity's `Mover` says its
  attributes are its own, and one bit of the entity's `flags` (which the tracker's pass has in
  a register anyway) says there is something to tell. An entity that is what its type is costs
  neither pass a byte it did not read before.

**A value, to the bit.** `AttributeInstance.calculateValue` is three sums - the base and what
`add_value` adds; that times each `add_multiplied_base`, added up; the whole times one plus
each `add_multiplied_total` - then clamped to the attribute's range (`sanitizeValue`: a NaN is
the least it may be; the base itself is kept as it was given). Each sum runs over
`modifiersByOperation.get(op).values()`, and that is an `Object2ObjectOpenHashMap<Identifier,
AttributeModifier>` of fastutil: the order is the map's - a table of 32 slots, a key at
`mix(hashCode) & mask` or in the next free slot, walked from the last slot down, grown to 64
when the 25th key goes in and shrunk again under a quarter full, refilled from the old table's
last slot down. In floating point the order shows, so `entity::OpMap` is that map, written
from its bytecode (`put`, `shiftKeys`, `rehash`). It is held to the real thing in two ways: a
unit test runs it against the map written out with arrays as fastutil has them, under puts and
removals drawn at random among keys that crowd a few slots; and `command_probe.py` has a script
(`attribute_sums`) that adds and removes modifiers on a player's luck so that the order is put
to the test - ids that want the same slot, a chain that wraps from the last slot to the first,
removals that move keys back, 56 of one operation, then few enough that the table is refilled
twice - and asks the value 21 times. What a vanilla server answered is
`tests/unit/data/attribute_sums.bin` (`command_probe.py vectors`); summed in the order the
modifiers came, 17 of the 21 would differ.

An instance has three maps in vanilla - by id (an array map: the order on the wire), the
permanent ones (the same: what is saved), and by operation (what is summed) - and they do not
always hold the same: loading a tag (`AttributeInstance.apply`) puts a modifier into the map of
its operation without taking one of that id out of another's, so an id that a tag names under
two operations is summed twice and can be named, and removed, once. They are three here too.

**What follows from a change** is one function's business (`Game::attribute_changed`, which
`change_attribute` wraps around every write): the flag for the tracker; for a mob, whether the
attributes its tick reads are still its type's, and that it is not at rest any more - a tick
that is passed by must be one that changes nothing; and what vanilla does about a changed
attribute only at the end of the entity's own tick (`LivingEntity.refreshDirtyAttributes` ->
`onAttributeUpdated`): a health that is more than `max_health` allows now is cut to it then
- a tick later than the command, and not at all while the game stands still - and raising the
most a mob may have heals nothing. A living entity nothing here ticks (a bat, a fish) is looked
at when the entities tick.

The writers vanilla has without anybody asking, each read from its class: `LivingEntity.aiStep`
asks for the speed in the entity's first tick (the frost of powder snow is taken off it:
`removeFrost`), which makes that instance; `ServerPlayer.updatePlayerAttributes` asks for a
player's two reaches and what it transmits to locator bars every tick, and keeps a modifier on
each for who is creative or crouches - here when the mode, the pose or one of the three changed;
`LivingEntity.setSprinting` takes `minecraft:sprinting` off the speed and puts it on, whatever
it was before; `Mob.finalizeSpawn` (a mob that no tag describes: `/summon` without one, an egg).

**A tag's `attributes`** are read by a codec (`AttributeInstance.Packed.LIST_CODEC`), which is
no layout: what it makes of a list with something wrong in it was asked of a vanilla server
(`command_probe.py`, section attribute). Of the list, what could be read: an element that is
no compound, has no id or names no attribute is passed over, and so is an attribute the
entity's type has not got. A base that is missing or no number is 0. Of the modifiers the ones
that are whole. An attribute named twice has the later base and the modifiers of both. Health
is read after the attributes and held to them; where the tag names none it is all the entity
may have. `/data get` shows what `AttributeMap.pack` would save: every instance that exists
with its base, its permanent modifiers behind it.

**On disk** an entity's attributes are a block of their own, not a tag (a chunk's entities,
version 4, behind the record of what can be alive; a player's file, version 3): a flag byte,
the instances that exist as a VarLong, and those that say more than their supplier - attribute,
base, permanent modifiers. A mob that is what its kind is costs three to six bytes. Read back,
every instance is dirty, as after `AttributeMap.apply`: whoever sees the entity is told again.
A player's `movement_speed` has the base of its abilities - 0.1f - again with every visit
(`Player.readAdditionalSaveData`): a speed that is to last is a modifier.

**Who is told** (`Tracker::sync_attributes`, `pair`; `cb::UpdateAttributes`). Vanilla sends
`update_attributes` from two places of `ServerEntity`: with the entity as it appears, in its
bundle behind its data, every instance that exists and is one clients are told of
(`getSyncableAttributes`); and, behind the data of an update, the ones that changed since
(`getAttributesToSync`) - to everybody who sees the entity and to its own client. An attribute
that changed waits for an update: the interval, a velocity, or data that changed. The packet
carries the base and all modifiers of each attribute it names, and the client puts them in the
place of what it had. All of that is so here, but for who gets what:

- the entity's **own client**: everything, as in vanilla (a client moves its own player by its
  speed, its gravity, its step, and reaches as far as it is told);
- who **merely sees** it: the attributes a client reads of what it sees, `entity::kShown` -
  `scale` (`LivingEntityRenderer.extractRenderState`, `refreshDimensions`),
  `name_tag_distance` and `below_name_distance` (`LivingEntityRenderer.extractNameTags`: the
  named entity's own), `max_health` (`Wolf.getTailAngle`, `IronGolem.getCrackiness`) and
  `block_interaction_range` (`BrushItem.onUseTick`, which a client runs for every player it
  sees using one);
- who **looks through** it (a spectator's camera): what its own client is told - at once when
  the camera is set, and from then on. A camera reads the speed of the player it is in for
  its field of view (`Camera.tickFov`) and how far behind it hangs (`camera_distance`).

That list was read off the 26.3 client: every class of it that names an attribute or one of
the getters that read one, and on whose entity each can run - the local player, the camera's
entity, what the local player rides, or anything it sees. A remote player's `aiStep` is
`RemotePlayer`'s own, which travels nowhere; a mob is moved by a client only while that client
rides it, and is told of that one as a camera is of its own (`Tracker::set_cameras`). What
vanilla's way costs is the reason: every time anybody starts or stops sprinting, 45 bytes to
everyone who sees it - 22 KiB a keypress in a crowd of 500 - and with every mob that appears
its speed, which no client that does not ride it reads. Here a mob that is what its kind is
puts no attribute on the wire at all, and a player that appears brings its block reach.
`entity_probe.py` and `command_probe.py` leave what a viewer is not told out of both
recordings, and put a packet's attributes in the order of their ids (vanilla's is that of a
set of objects, another every run); what is left is the same on both servers.

A mob's health is shown with it where it is not what its kind is made with, and again when it
changes (`DATA_HEALTH_ID`; vanilla sends it with everything that lives, and a client makes the
mob with the same health by itself).

**What it costs.** Numbers of 2026-11-30 (release build, i5-9300H), taken while the machine
was in use for other things: read them to ten per cent or worse, and as what to measure again
when all the benchmarks are. `bench attributes`: a value of an entity that is what its type
is, about 2.5 ns - of its own, about the same; a base that is set with four modifiers to sum
again, some 40 ns; a sprint switched on and off, some 120 ns; the `Kind` of a tick from an
entity's own attributes, 5 ns, where its type's is 3 ns; `update_attributes` of a sprinting
player written and framed, some 26 ns. Against the commit before attributes (`bench tracker`
and `bench physics`, three times each on either binary, turn by turn): the tracker's pass over
a crowd of 500 and over 20 000 mobs came out the same (0.16 ms, 1.6 ms), a tick of physics
within 5 % either way by row and in no direction - which is what two runs of one binary
differed by. The crowd of 500 over real sockets (`run.py -k crowd_500 --slow`) sent the same
bytes a tick; its tick times scattered by a fifth between runs of either binary, the tracker's
part between 0.33 and 0.43 ms before and 0.35 and 0.51 ms after: no difference that this
measurement can show, and none that it can rule out.

**Not as vanilla, or not there.**

- A `scale` other than 1 is refused - by `/attribute`, in a tag, of an egg. An entity is
  moved, pushed and hit at the size its type, its age, its pose and what it is at give it
  (`Game::size_of`), and nothing scales that; one of another size would be shown as what it
  is not here. (Its size is `EntityDimensions.scale`, and a mob that grows is moved clear of
  the blocks around it: `Entity.fudgePositionAfterSizeChange`, a search over voxel shapes.)
- More than 8 KiB of modifiers on one entity are refused (`Game::kMaxModifierBytes`: the ids
  and 24 bytes each). Vanilla has no end to them, and a packet that names them all has to fit
  a frame.
- What nobody writes: the modifiers of a stack's own `attribute_modifiers` component (an item's own
  are read: "Combat"), what the
  size of a slime, a magma cube or a sulfur cube sets (`AbstractCubeMob.setSize`: its `Size` is not
  kept, every one is of size one, and the table says what that is made with - one health, a sulfur
  cube four: `gen_attributes.SMALLEST_CUBE`). (The frost of powder snow on the speed is written:
  `Game::frost_speed`. And `oxygen_bonus` is asked for when something's eyes are under water and it
  cannot breathe there - `LivingEntity.decreaseAirSupply` - which makes the instance, here as there:
  "Health and damage".)
- What nobody reads yet is kept, shown and told all the same: the waypoint ranges (no locator bar),
  `flying_speed` (nothing that flies thinks) and `luck` (no table of the jar asks for it).
- `ServerPlayer.updatePlayerAttributes` runs when something it asks about changed, not every
  tick: the same modifiers at the same ticks, for everything a command or the game can do.
- The amount of a mob's spawn bonus is made of its UUID, not drawn.
- The order of attributes in a packet and in what `/data get` shows is that of their ids.

### What a tick of this costs

`bench tracker` (i5-9300H, `release`), every player walking and turning every tick:

| scenario | pairs | tracker | bytes per tick | + AES-CFB8 |
|---|---|---|---|---|
| 500 players, all within sight of each other | 249 500 | 0.2 - 0.3 ms | 2.5 MB | 8 - 9 ms |
| 500 players spread over 5 x 5 km | 800 | 0.13 ms | 8 KB | 0.16 ms |
| the same + 20 000 mobs, a third of them walking | 19 000 | 2.0 ms | 81 KB | 2.4 ms |

The crowd is the case the design is judged by: a quarter of a million pairs for a quarter of a
millisecond, because steps B and C are two copies per player. What is left is not ours to shrink: in online mode
every outbound byte is one AES block. **Bytes are the unit of cost**, and two choices here come
from that:

- Tiny packets get a one-byte frame length instead of the padded three (`frame_begin`): a
  `move_entity_pos` is 12 bytes instead of 14. In the crowd: 2.99 -> 2.50 MB per tick, 10.5 -> 8.6 ms.
- Entity ids are slots, not a counter that grows for the whole uptime.

`tests/integration/run.py -k crowd_500 --slow` is the same case end to end: 500 `mcproto` bots
over real sockets, three of them checking that what they decode is where everyone is. Same
machine, bots included:

| | tick, average | worst | of it: tracker | of it: flush | server CPU |
|---|---|---|---|---|---|
| offline mode | 1.0 ms | 3.2 - 3.5 ms | 0.6 ms | 0.07 ms | 11 % of a core |
| online mode (AES) | 17 - 26 ms | 34 - 69 ms | 0.4 - 0.5 ms | 17 - 25 ms | 50 - 60 % of a core |

(Three runs of each. The tracker's 0.6 ms against the benchmark's 0.3 is the output buffers: here
they come back from the reactor cold, there they are the same 500 every tick.)

The second row is the finding of this exercise. A crowd of 500 is 50 MB/s of ciphertext, CFB8
makes that one AES block per byte, and all of it happens on the tick thread: 8 ms when the core
is alone at full clock (the benchmark above), three times that with the bots competing for the
same four cores and their one AES port each. The entity system is 2 % of that tick. Encryption
has to leave the tick thread before a crowd like this is safe in online mode - the streams are
independent, so it parallelises cleanly: either the reactors encrypt what they send (it scales
with `net-threads` and needs the cipher state to stay where the socket is), or the flush is split
across workers.

### Where this differs from vanilla, on purpose

- A pair is evaluated once per tick, with the positions everyone ended up at, instead of at the
  moment each movement packet is handled. Same result; a pair that flickered inside one tick is
  not announced twice.
- (Until chunks were paced, a newcomer was shown everything around it at the end of its join
  tick. Now it is vanilla's rule: an entity is shown once the chunk it stands in has gone out -
  `ChunkMap.isChunkTracked` - and the pair is looked at again when the player next says where it
  is, which a client does every tick and at the least once a second.) On purpose, one thing more:
  the row of a player is also looked at again in the tick after chunks went out to it
  (`Game::send_chunks`), so that one who stands still - or says nothing, as a test's client - is
  shown what stands in them without waiting for its word. Where that falls among the player's own
  packets of that tick is therefore this server's, not a vanilla server's with a given client.
- (A player that comes into a level from another dimension is paired there and then, inside what
  its client is told of the change - `Tracker::appear`, which is `ChunkMap.addEntity` as
  `ServerLevel.addDuringTeleport` calls it. A join and a respawn are paired by the tick.)

### What is not there yet

Read off a diff against a vanilla 26.3 server (`tools/vanilla/entity_probe.py`: two bots, one
watching the other walk, turn, sneak, sprint, jump, swim, leave and return). Walking, turning, the head
lagging a tick, sneaking, sprinting flags, swimming (the flag and the pose), options, range, leaving: the same bytes. What differs:

- The locator bar (`waypoint`): not sent. (`update_attributes` is, and compared: "Attributes", above -
  with what a viewer is not told of another's left out of both recordings. So are a player's steps,
  strokes and splashes, to those who can hear them: `docs/conventions/physics.md`.)
- Vanilla 26.x simulates a player's movement on the server as well as on the client, and so do we as
  far as its velocity goes ("A player's body"): a jump is told to its viewers as `set_entity_motion`.
  What vanilla knows from that and we do not is the ground: there a player stands on it before its
  client says so, here the flag is that of the client's packets - visible in the stream as one
  `entity_position_sync` arriving with the client's first packet instead of right after the join.
- Movement checks: a 12-block step is refused as vanilla refuses it ("moved too quickly!", `Game::moved_too_quickly`; said in the
  log once a second of a player at the most, where vanilla says it of each packet). A step through a wall is not ("moved
  wrongly!", the check behind that one): that is passed on.

### Mobs and AI

The design, and by now the rules of what is built, are `docs/conventions/mob-ai.md`, `mob-brains.md` and
`pathfinding.md`, written from the jar; `docs/status.md` says which mobs think. What stands of the sketch that
was here before the jar was read: a mob is a row after the players, what it thinks with is beside the table by
slot, a type without an entry is inert, and everything a client can observe of a mob comes from the jar, per
type. What does not:

- **No pass over "all minds of a kind".** Vanilla ticks a mob whole - its goals, its move, its
  push - before the next one, and what one mob does to another within a tick depends on that
  order. A mind is ticked inside its entity's tick; what is saved is the body of a mob that
  stands (it is at rest, as now) and the work of asking who is near.
- **No search on a worker.** A goal asks for a path in the middle of its mob's tick and the
  answer moves the mob in that tick; a path that arrives a tick later, or was found in the
  world of a tick ago, is another path. The search is made cheap instead - a cell's type is a
  table - and keeps vanilla's order of nodes.
- **No prefix of awake mobs.** Which mobs tick is which chunks tick; how near a player is - what
  `checkDespawn` and most goals ask first - is a count a chunk.

## Items (src/item/, src/server/items/inventory.*, inventory_actions.cpp, item_entities.cpp)

### A stack is eight bytes; its components are somebody else's (`item::ItemStack`, `item::Patches`)

An item stack is an item id, a count and - rarely - a *component patch*: what this stack has that
its item does not have by default (damage, enchantments, a potion's contents). Vanilla keeps a map
of decoded objects per stack. Here every distinct patch is stored once, in the bytes
`DataComponentPatch.STREAM_CODEC` writes for it, and a stack holds a 32-bit id to it:

- a stack is 8 bytes whatever it carries; an inventory is a small dense array, and nearly every
  stack has id 0, for which copying and destroying are one test;
- "same item, same components" - the question behind every merge, in a slot or on the ground -
  is one integer compare, because equal patches are one patch (entries sorted by type, values
  re-encoded, then interned by hash);
- sending a stack to a client is a copy of bytes that are already in wire form.

Patches are reference-counted by the stacks that hold them (copy = retain, destroy = release; the
store checks at exit, in debug builds, that nothing is left). The few components the server itself
acts on - stack size, damage, enchanted or not, where it is worn - are read out of the patch when
asked, falling back to the item's generated defaults (`ItemInfo`).

### Nothing a client sends is stored unread

A patch only ever comes from a client (`set_creative_mode_slot`), and what a player holds is shown
to everyone around: as equipment, as a dropped item. One value another client's decoder throws on
disconnects everybody in sight. Vanilla is safe because it decodes every component into an object
and re-encodes it; so does this server, component by component, with decoders written from the
vanilla codecs - the `StreamCodec` for the layout, the `Codec` for the ranges that
`ItemStack.validatedStreamCodec` enforces - and what is stored is the re-encoding, never the
client's bytes (`item/components.cpp`). Three outcomes:

| | what it means | what happens |
|---|---|---|
| ok | every component was read | the stack is taken |
| malformed | vanilla's decoder throws on it | the sender is disconnected, as by vanilla |
| unsupported | well-formed envelope, but a component without a decoder here | the stack is refused and the slot sent back as the server holds it |

"Unsupported" is the same rule as for blocks that cannot be placed yet: the server never holds
what it cannot vouch for. Read today:

- the plain ones: stack size, damage, max damage, unbreakable, repair cost, rarity, enchantments
  and stored enchantments, glint override, potion contents and duration scale, suspicious stew
  effects, fireworks and firework explosions, instruments, painting variants, banner patterns,
  the song of a disc (all four by registry reference only), block state, tooltip display, dyed colour, map id, item
  model, tooltip style, note block sound, ominous bottle amplifier, glider, waxed, the dye and
  collar colours, what an item is worth to an enchanting table (`enchantable`);
- text: custom name, item name, lore, the pages and title of books, the lines of a sign - each
  a text component, read and written by `text::transcode` (below);
- tags: custom data, bucket entity data, entity data and block entity data - compounds, kept as
  vanilla would write the compound it loaded but with their entries in name order
  (`nbt::Doc::write`). What is *in* them is nobody's business on the wire: a client's decoder
  takes any well-formed compound, and the server will read them only where it acts on them;
- stacks in stacks: `container` (a shulker box as an item), `bundle_contents`,
  `charged_projectiles`, `sulfur_cube_content`, `pot_decorations` - each holds
  `ItemStackTemplate`s: an item, a count and a patch whose values follow their types *without*
  a length, so that a stack inside can only be read by reading every component in it. The same
  decoders do that, a level down (`t_patch`; eighteen levels at most, where vanilla goes on for as
  long as the packet lasts). A count is 1..99 at any depth: vanilla writes what a client sent
  with `ItemStack.CODEC` to see whether it can, and puts the sender out for a hundred. `bees`
  holds entities, as typed data;
- what a mob is, as an item remembers it (a bucket, a spawn egg): 22 components that are one
  entry of a registry or one constant of an enum - an id on the wire, a name in a tag. What an
  id outside an enum becomes is the enum's own choice (`ByIdMap`: the first value, the nearest,
  the remainder, a default), and the tables of names and ids are generated;
- the rest that is only data: custom model data, armour trim and what provides one, banner
  patterns an item provides (a holder set: a tag or a list), the lodestone a compass follows, a
  break sound, a player's profile (a head's: whole or in part, its properties, a skin);
- and the components that have a `Codec` and no `StreamCodec`, which therefore travel as the
  tag that Codec writes: `lock` (an item predicate: which items, how many, with which
  components exactly - a test of a component, `predicates`, is not read), `recipes`,
  `container_loot`, `map_decorations`, `debug_stick_state`, `intangible_projectile`. They are
  read by a port of their Codec and kept as that Codec and vanilla's tag writer put them out
  again (`item::tag_component`: every compound in the order of its HashMap).

That is 95 of the 122. Not read: the behaviour components - what an item *does* (food,
consumable, tool, weapon, equippable, attribute modifiers - an item's own of these, and of what a
spear and a shield are made of, are tables the server reads, a stack's own is refused; death
protection, what it may be placed on or break, what it is as fuel or compost...) - which wait for the behaviour; a registry
entry written out in place of its name (a trim material, an instrument); and in a text the
parts listed under "Text components".

### A heavy stack

A patch may be a megabyte (`kMaxPatchBytes`): a book of a hundred full pages is a hundred
kilobytes, and a shulker box may hold twenty-seven of them. Vanilla's only limit is the packet.
But a stack is copied to everyone who sees its holder, to its holder with every menu, into a
file every few minutes - and one client decides how large it is. So a patch of more than 4 KiB
is *heavy* (`kHeavyPatchBytes`; nothing the creative inventory offers is), and what heavy stacks
cost is bounded where it is paid - as is what else a player decides the size of: a mob's name, what
a block entity shows, what a client's packets have others told:

| where | the bound | what happens beyond it |
|---|---|---|
| reading what a client sends | 4 MiB of stacks with components, or of the pages it writes into a book, in a burst, 64 KiB forgiven a tick (`Game::admit_heavy`) | the stack is refused unread, its slot sent back - as for a component that is not read |
| copying it into what it is used for: a block entity, a mob, what is thrown and the cloud it leaves, what a grid, an anvil or a station makes of it, a bundle that is clicked, what a bow or a crossbow shoots (once for each arrow) and is loaded with | 16 MiB of components at once, 128 KiB forgiven a tick (`Game::admit_copy`; what a menu makes is counted where it does, and for an eighth: `Menu::works`). Every stack that is read of a bundle counts as 128 bytes more (`item::stacks_read`: a stone in one is four, and takes as long as a hundred that are copied) | the use does nothing, and its client is sent its menu |
| reading a bundle for a click, or for a hand that shakes it | 1 024 stacks, those that lie in them among them (`item::kMostStacksRead`; one that was filled by hand has 115 at the most) | it is shut: nothing goes in - as in vanilla, it is too heavy - and nothing comes out |
| telling a client of its own menus | 16 MiB at once, 128 KiB forgiven a tick (`Game::menu_in_time`) | what changed is told later, as it is then |
| what a player comes to carry | 8 MiB, by creative slots, `/give` and picking up (`Game::may_carry`) | refused; an item stays on the ground |
| copying to those who look: what is worn, the stack an entity is, its name, what a block entity shows, the long name of a sound | a purse for each player, two for each area of ground (`entity::Purses`, below) | what is heavy (names and tags: from a kilobyte on) is owed, and told when its turn comes; until then a stack is shown without its components, an entity without its name |
| a frame | 2 MiB - 1 as it travels, deflated or stored (three bytes of length), 8 MiB before it is deflated: vanilla's limits (`proto::frame_end`) | a menu that does not fit goes slot by slot under one state id; equipment a slot a packet; a chunk without its longest tags, which follow it one by one; a line of chat not at all. (Whatever else fits none is dropped, and stops a `dev` build: nothing should write one) |
| a tag a client reads | 2 MiB as `NbtAccounter` weighs it, 512 deep (`Dimension::set_block_entity_tag`) | the block entity is there and shows nothing; vanilla's client closes its connection |
| a line of chat | a heavy stack is named without its components, a name of more than 4 KiB is not said, nor is what is nested 256 deep (`fits_a_line`) | it is called what it is |
| what a client's packets have others told: sounds, level events, particles, cracks, the stack in a hand that is raised - and its clicks on signs that run a command, 16 each; not what a command does | 1 024 in hand, 32 more a tick (`Game::may_be_loud`) | the packets do what they do, unheard; the sign does not answer |
| the effects a stack lists - a potion's own, a stew's | the first 256 of them, for whoever drinks or eats it, is hit or splashed by it or stands in its cloud, and for its colour (`item::kMostGiven`) | the rest is kept, and does nothing |
| what potions that break and clouds give | 4 096 effects a tick over all they reach, whoever threw them (`Game::may_give`) | a splash reaches nobody more; a cloud comes to the others with its next fifth tick |
| a player's file | 64 MiB (`Files::kMaxSize`): 46 stacks of a megabyte | - |

None of this is vanilla's but the limits of a frame and of a tag - there the answer to too much is a disconnect, of the sender or of
whoever is sent it.

**Who waits** (`src/entity/purses.hpp`). Copies are paid for by whoever they are sent because of: the player whose packet made or
changed the thing (`Game::set_acting`; a player's own equipment is its own), while it is here, else the ground the
thing is on, which has two purses for 8 x 8 chunks: what is heavy there, and what players who have left still owed, is paid out of the
second, and the short name of a cat waits for none of it. A purse is given 256 KiB a tick and saves up to 32 MiB. What is
small goes at once while its purse is not empty. The rest is *owed*: each part of a thing once, in the order it came, to the
seats that have not been told - and is told as it is by then, to as many at a time as there is time for
(`Purses::settle`, twice a loop, which goes round the purses). So a purse that is empty makes its own things wait and nobody
else's. What a chunk's frame had no room for (`world::TagCut`) is owed to whoever was sent it. Whoever changes the name of an
entity that is there says whose doing it is (`Tracker::answers_for`).

**What is seen meanwhile.** An entity is always shown, and what it holds, wears or is: of a stack it is the components that are
owed, and the item and its number stand in for it (`item::plain_view`), in the bundle and with a change - unless only the components
have changed: then the old ones are seen until the new ones come. An item that lies on the ground may never go out without its stack:
a client takes one that is none away with its next tick (`ItemEntity.tick`: "if (getItem().isEmpty()) discard()", on either
side), and what comes for it later finds nothing.

**What a tick has room for.** The numbers are time, as bytes at the speed of eight buffers side by side (1 MiB: 3 ms). What one
player alone is sent goes through the cipher at a quarter of that, so a copy to fewer than four counts as four; and to
deflate a thing is taken to cost what three copies do. Over all purses there is room for 2 MiB at once and 2 MiB of what is
owed. What is over 64 KiB a copy costs more than that by itself - a stack of a megabyte 7 MiB, so counted: one is told in a tick that
has told nothing else of what is owed, and the next when the ticks have made up for it, at 1 MiB each. (A purse has a list of
those by itself, so they stand in no small thing's way, which waits for that one tick.) So a tick comes to 9 MiB at the most,
27 ms, and on the average to less than 5, where one purse that is empty comes to a quarter of one; and with a tag of two megabytes,
which takes an operator, to 16.

The numbers are first guesses, not measurements. What is not bounded: a
chest somebody else filled can be emptied into an inventory that then carries more than eight
megabytes (it is kept and written all the same: a stack is never lost to a limit). Nor is how many
block entities and mobs keep components they were made with - each a copy of its own, where a stack
only counts a reference -, nor what a tick does with those unasked: a dispenser, a crafter, a save.

Knowing differences from vanilla:

- a patch is held against the item's own components as vanilla holds it
  (`PatchedDataComponentMap`): an entry that says what the item says anyway, or takes away what
  it does not have, is dropped (`item::sanitized`; the items' defaults are a generated table of
  tags, read at first use by the code that reads a command's `stone[...]`) - but only for the
  components this server reads: a default it does not read cannot be compared with;
- a patch is capped at 1 MiB, and what comes of large ones is bounded ("A heavy stack");
- a patch inside a stack is kept with its entries by type, as a stack's own is - vanilla keeps
  them in the order they came (to a client, which reads them into a map, the same patch);
- the reason why a tag is no value of a component is said in words of our own;
- "equal" is "equal bytes". Vanilla holds a few things equal that it writes differently - a
  colour by name and the same colour by number, two NaNs - and such stacks merge there, not here;
- strings that are not well-formed UTF-8 (or, inside a tag, not what Java itself writes) are
  refused. Vanilla reads them with replacement characters and passes on what it made of them.

### A component has two forms (`item/codec.*`)

On the wire a component is the bytes of its `StreamCodec` - that is what a patch is stored as.
In a tag it is what its `Codec` makes of it: `damage` an int, `rarity` a name, `enchantments` a
map of names to levels, a book its pages as `{raw: ...}`. The second form is what a command
spells (`diamond_sword[damage=3,!lore]`), what `/data get` shows of a stack, what a world keeps
and what a text component carries of the item it shows.

- **Tag to wire** (`value_from_nbt`) reads a tag the way the Codec over `NbtOps` does - a
  number of any type where it wants one, a field left out for its default, a potion as its
  name or as a record - and writes the value's wire bytes. Whether the value is one the
  component may have is not decided twice: the result goes through the decoder a client's bytes
  go through (`check_value`: the Codec's ranges, vanilla's re-encoding). What that would read a
  second time - a text, a tag that a codec has just written - it only measures (`item::Known`): a
  value may hold values, and to read each twice is to read the innermost two to the power of its depth.
- **Wire to tag** (`value_to_nbt`) writes a stored value as the Codec encodes it: a default
  left out, a list of colours as a list of ints.
- Around them `ItemStack.CODEC` (`stack_from_nbt` / `stack_to_nbt`: id, count, components)
  and `DataComponentPatch.CODEC` (`"minecraft:damage": 3`, `"!minecraft:lore": {}`), and
  `PatchBuilder`, by which the server makes a patch of its own.
- **In a text component** a stack with components is a hover event (`show_item`). The text
  codec sits below the items, so the item layer hands it a function (`text::set_item_components`)
  that reads `components` and writes the compound vanilla writes - which a client compares
  byte for byte, so its entries, and those of every compound in it, go out in the order of
  vanilla's `HashMap` (`nbt::write_map_order`). The components hold text components of their
  own: the text codec and the tag reader of the component decoders each work a level at a time.
- **How deep** is counted for both forms in one place, so that what a client may send can be read
  again from a file: eighteen patches in one another (`kMaxPatchDepth`: more than bundles come to that a hand fills, each
  a sixteenth heavier than what it holds), eight values that are kept as a
  tag (a lock in a lock), four texts. Vanilla goes as deep as the packet lasts.

Compared with a vanilla 26.3 server by `tools/vanilla/component_probe.py`: with the server's
console it also asks `/data get entity <holder> SelectedItem.components` of every stack, and
goes on past text with a value or two of every component that is read, and with what vanilla
refuses of each - some 390 stacks. What
`/give item[...]` answers, hover event included, is compared by `command_probe.py`. Left:
names that share a bucket of the HashMap come out in the order they went in, which a tag kept
sorted (custom data) does not know; why a value is refused is said in words of our own, where
vanilla quotes DataFixerUpper; a registry entry written out in place of its name (an
instrument, a painting) is not read. The probe also showed what the wire decoder had wrong:
the hidden components of `tooltip_display` keep the order they came in, and an effect in an
item's potion contents does not keep the effect hidden beneath it - a vanilla server that is
sent one, on the wire or in a command's tag, holds the effect without it.

Both probes are recorded on both servers at once by `tools/vanilla/compare.py`, which starts
and stops the two; `-k` plays a part of a probe (a section of the command probe, the cases of
one component) while a change is worked on.

### The inventory and its menu (`server::Inventory`, `server::Menu`)

A port of `Inventory`, `InventoryMenu` and `AbstractContainerMenu.doClick` - every kind of click:
pick up, shift, number keys, clone, throw, drag, double click - as plain data and functions with
no game state, so that it runs in a unit test. What a click does to the world (an item thrown
out, the sound of armour going on, a `set_player_inventory`) comes back as a list of effects that
`Game` acts on in order.

The client predicts its own clicks, so the server keeps what the client *is known to hold* per
slot (`RemoteSlot`) and sends only differences. A click reports the client's prediction as item,
count and one hash per component (`HashedStack`), and the server compares each with the hash it
makes of its own value (`item::matches_hashed`): where all agree nothing is sent. The hash is what
`HashOps.CRC32C_INSTANCE` returns when the component's `Codec` encodes into it - a `DynamicOps` whose
values are CRC32Cs: a tag byte and the value for a number or a string (little-endian, UTF-16 units), the
hashes of its elements for a list, of its entries in the order of those hashes for a map. A component's
`Codec` form is what `item/codec.cpp` writes as a tag already (`to`), so the hash is made of that tag
(`hash_payload`) - with the three things a tag does not say and `to` adds while it writes for a hash: which
byte is a byte and no boolean (`ExtraCodecs.UNSIGNED_BYTE`), which tag is passed on as it is
(`Codec.PASSTHROUGH`: `custom_data`, the data of an entity - there every byte is one), and that the
elements of a list are of different kinds, where a tag would wrap them. A hash is kept with its patch
(`Patches::keep_hash`): a click on a shulker box of books hashes it once.

Not sending is not only the cheaper thing. `set_cursor_item` has no state id and a client takes it as
it comes: one that says again what the cursor held, and arrives after the client's next click, puts
back on the cursor what that click laid down. The server has the cursor empty, the next click says it
is empty, and nothing takes the stack off the screen again. (That was every enchanted sword moved by
a quick hand, while the hashes were not computed.) Where a hash cannot be made the same as vanilla's
the slot is sent again as before - what is left of that: a `lock` whose predicate names `custom_data`
or an effect's amplifier, a text component that shows an item with such a component, and whatever of
`tools/vanilla/inventory_probe.py`'s part `hashed` has no case.

Vanilla compares all 46 slots of every player every tick. Here a player whose inventory nothing
touched costs one byte test per tick (`Game::dirty_`); one whose inventory was touched costs
0.2 us for the comparison of its 46 slots and cursor (`bench menu`).

A creative player's inventory screen keeps its own copy and reports slots
(`set_creative_mode_slot`, taken from nobody else); `container_click` arrives from everyone
else's inventory and from the screens a block opens - a chest, a furnace, a crafting table
(below: "Blocks that do something"). The 2x2 grid of the inventory crafts like the table's 3x3.

### Held, worn, dropped

- **Equipment** is entity state the tracker shows: `Tracker::show_equipment` is
  `LivingEntity.detectEquipmentUpdates` - it keeps what viewers were told last, sends the slots
  that changed (`set_equipment`; a plain swap of the hands is entity event 55), and adds what an
  entity holds to the bundle a newcomer gets. Game calls it for players flagged as touched.
- **The arm.** A client swings its own arm and tells the server only why: `punch` (26.x: the
  left button, whatever it hit; it took the place of `swing` and carries nothing), a block placed
  with `use_item_on`, a drop. The server passes that on - `swing_animation` to everyone who sees
  the player, with the hand and the animation: the attack animation of what the main hand holds
  for a punch (`ItemInfo::attack_swing`: a whack of 6 ticks, a stab of 13 to 23 for the spears),
  the default for the rest - and decides whether it is a swing at all. `SwingState.startIfAble`
  refuses one that comes in the first half of the swing before; that state is two fields of the
  player here, the tick the swing began in and its length. Of anything else that lives (a mob's
  attack, `/swing`) it is kept by slot beside the table, for what ever swung: whose it is, the pass
  over the entities it began in - its counter is vanilla's baseTick's, so one begun by a command
  before the entity's tick has one tick behind it by that tick's end, one begun in its own tick
  none - and its length. `Game::swing` is the one place. A player's client may ask for any number
  of swings in a tick, and each would go to everybody who sees it: one that is begun again in the
  tick it began in, with the same hand and animation, is told once (it is the same to a client:
  `SwingState.start`); of different ones the first four are told as they come, and the last.
- **An item on the ground** is a row of the entity table whose stack is the `item` column (shown
  as synchronized data), plus three timers kept beside the table by slot: created, aged from,
  pick-up from. Items of one kind within half a block merge after 40 ticks, are picked up by a
  player whose box (grown by 1 / 0.5) touches them, and expire after 6000 ticks - `ItemEntity`'s
  rules. One that lies there for somebody (`Cold::taker`, `Owner` in its tag: what `/give` had no
  room for) nobody else picks up, and it merges with none that is not that one's too.
  "Which items can this player reach" is asked by every player every tick, so items have
  a grid of their own with cells the size of the question (`BasicGrid<1>`: 2 blocks; the
  tracker's cells are 64). With no items in the world the pass is skipped.
- **A dropped item is thrown**, as `LivingEntity.createItemStackToDrop` throws it: from 0.3
  below the eyes, three tenths of a block a tick the way the player looks (the sines are
  `Mth.sin`'s table, the sum a float), a little up, a little of anything. What a chest spills
  gets `Containers.dropItemStack`'s toss, what a block drops the hop of a new `ItemEntity`. From
  there it is physics (see "Physics"): a client simulates items as well, so the two have to
  agree tick by tick.

### What it costs

`bench item`, `bench menu`, `bench pickup` (i5-9300H, `release`):

| | |
|---|---|
| read a plain stack from a client | 15 - 18 ns |
| read a stack with two components (decode, re-encode, intern) | 0.3 - 0.4 us |
| write a stack with components | 6 - 7 ns |
| menu sync of a touched player, nothing to send | 0.2 us |
| 500 players spread out looking for items among 2000 | 8 - 10 us per tick |
| the same in one place (everything within 40 blocks) | 0.17 - 0.18 ms per tick |

The last row is the one that needed a decision - with the tracker's 64-block cells it was 1.7 ms,
eight times the tracker's own tick for that crowd:

| cell size | 2 blocks | 4 | 8 | 64 |
|---|---|---|---|---|
| crowd, per tick | **0.17 - 0.18 ms** | 0.25 - 0.27 ms | 0.47 - 0.53 ms | 1.7 - 2.0 ms |

The tracker itself is where it was (0.21 ms for the crowd, 2.0 ms with 20 000 mobs): the item
column and the equipment index add nothing to its loops.

### Compared with vanilla

`tools/vanilla/inventory_probe.py` runs one script against a vanilla 26.3 server and against this
one - creative slots, equipment, hand swaps, drops, pickups, every kind of click, closing the
menu - and diffs what the two bots were sent. The clicks, slot packets, equipment, sounds and
pickups come out the same, byte for byte (the vectors in `tests/unit/wire_test.cpp` are from that
recording). What differs:

- vanilla shows a new entity to its viewers the moment it is created, we at the end of the tick
  (the tracker's one deliberate difference): a swing and the item it threw swap places in the stream;
- which of two items that lie together goes into the other when both are as large, and which
  neighbour an item with several takes first, follows the order of our grid's cells, not of
  vanilla's entity sections.

`tools/vanilla/swing_probe.py` does the same for a player's hands: punches in one tick and two,
five and twelve ticks apart, a hit on the other bot, blocks placed with either hand and clicks
that place nothing, blocks broken, drops around a punch, a spear - and, a section each, what else is used in a hand (`-k book`,
`horn`, `spyglass`, `compass`, `stick`, `map`: no step differs). Which swings the watcher is
shown, with which hand and animation, comes out the same. What differs:

- vanilla sends a swing that is begun again in the tick it began in every time - two punches, a
  drop and a punch, a placed block (`handleUseItemOn` holds the same branch twice) -, which a
  client cannot tell from one: sent once here, and one row in the probe;
- (what a hit does besides the swing, and a spear's stab, are the probe's section `hit`: "Combat";)
- others do not hear a block being placed or see it break (`sound`, level event 2001).

`tools/vanilla/component_probe.py` does it for what a stack carries as text and as tags - the
names, lore, books, signs and custom data a client may spell in a hundred ways. Its results are
under "A text component is read by a codec" below.

## Blocks that do something (src/server/blocks/block_entities.cpp, block_entity.*, explosion.cpp, src/item/recipes.*, src/world/collide.*)

Until here a block was a state: stored, lit, sent. Four blocks are more now - a chest, a
furnace, a crafting table, TNT - and each is the first of a family; the chest's and the
furnace's have their first members (below: "The rest of two families"). `docs/blocks-roadmap.md`
lists every other block by the class that gives it its behaviour, in the order the missing
systems are meant to be built; it is generated, so it cannot say "done" about a block the
server would refuse to place.

The rule for all of them stays the one from the first block: the world never holds a block
whose reaction to being clicked, updated or blown up would have to be invented. `mcgen` decides
what can be placed: a block class that is ported is entered in `PORTED_BLOCKS`
(`tools/mcgen/gen_game.py`) together with every hook it overrides in the jar - a version that
adds a hook to `ChestBlock` stops the generator until someone has read it.

### A block entity is in three places

- **Where it is, and of which type** belongs to the world: 8 bytes in an array of its chunk
  (`world::BlockEntityRef`). That is all a chunk packet says about a chest - and it has to say
  it: a client draws a chest only if the packet lists a block entity there. Finding one by
  position is a scan of its chunk's array; chunks hold a handful. From two dozen on it is a table beside
  the array, kept in step as they come and go: a chunk has room for one in every block.
- **What it holds** belongs to the game: `server::Chest` (27 stacks, who has it open - of a
  chest of wood or copper, and of a barrel) and `server::Furnace` (three stacks, four timers,
  the speed of its fuel - of a furnace, a smoker, a blast furnace) are plain structs in two
  arrays that the chunk's entry points into. Entries are reused but never moved - a menu names its chest by
  index - and furnaces, the one kind that ticks, are walked in a row: one that neither burns
  nor could start costs the test at the top of the loop.
- **Who is looking** belongs to the player: the menu (below).
- **What else its tag says** - a `CustomName`, a `lock`, its `components`, the recipes a furnace
  has used - is kept beside it as a tag (`Chest::keep`, an entry of `Game::opaque_`), each entry
  as its vanilla codec writes it, and read where it is acted on: the name when a menu opens
  (its title; of a double chest the first half's, else the second's), the lock just before
  (`Game::unlocks`: an item predicate against what is in the hand - which items, how many, with
  which components exactly - or "<name> is locked!" over the hotbar and a rattle). Few chests
  have any of it; the ones that do pay a parse when they are opened.

A block entity comes out of a tag by `Game::load_block_entity`, a port of
`BlockEntity.loadWithComponents` for the three kinds there are: what is not in the tag is its
default, what is there and wrong is left out as vanilla's `ValueInput` leaves it out (a slot
that is none, an item that is none, a name that is no text). It is the one way in:

- `/setblock chest{...}` and `/fill` (`BlockInput.place`: the block, then the tag into the
  block entity that is there now; "nothing changed" is a failure only if the tag changed
  nothing either). A filter with a tag (`replace chest{Items:[...]}`) asks for a block entity
  that saves as at least that (`NbtUtils.compareNbt`);
- a block item that carries data (`BlockItem.place`, `Game::apply_item_to_block`): its
  `block_state`, its `block_entity_data` put over what the new block entity saves, then its
  components - the chest takes its name, its lock and its `container` for itself, and what is
  left of the stack's patch becomes the block entity's own `components`;
- a block entity of an imported world, when its chunk is read (below).

What a tag asks for that this server cannot do - a stack or a text it does not read - is refused
before a block is touched, in words of our own; an imported one stays the tag it is.

**A chest that names a loot table** (`RandomizableContainer`: `LootTable` and `LootTableSeed` in
its tag - which is what generation leaves in a dungeon, a mineshaft, a camp) has no field of its
own for it: the two entries stay in what the chest keeps beside its stacks (`Chest::keep`, the tag
that holds its name and its lock), so the chunk format did not change, a chest saves them back
as `trySaveLootTable` does - and no `Items` - and one that an earlier server kept whole as a tag
becomes a chest when its chunk is read (`adopt_kept_block_entity`). What a tag says the chest
holds beside a table is not read, as in vanilla. `Game::unpack_loot` is `unpackLootTable`: called
before a menu is made of the chest (each half of a pair, the first one first) and before it
spills, it takes the two entries out and fills the 27 slots by `loot::fill` (`LootTable.fill`:
"Mining and loot" in docs/conventions) - with a `LegacyRandomSource` of the seed, or, for a seed
of 0, the world's sequence of that table (`RandomSequences`: a Xoroshiro state per name, begun
from the world's seed and the name's MD5, kept in `world.json` and drawn on from chest to chest).
The place it is filled at is the block: the biome there (`Game::biome_at`, `BiomeManager.getBiome`
over the chunks that are loaded) is what a table's `location_check` is asked about. A spectator
is not shown such a chest (`RandomizableContainerBlockEntity.canOpen`) and is told so over the
hotbar. Known differences: a table that is not one of the jar's tables of containers - a data
pack's, or one of another kind that a command named - fills nothing, where vanilla would run the
second; and nothing else reads a chest's slots yet (no hopper, no comparator), so nothing else
fills one.

**A map out of a loot table** (`server/items/maps.*`). Five tables make maps (`exploration_map`): a
shipwreck's and an ocean ruin's lead to a buried treasure, an abandoned camp's to other camps, a
mansion, an ancient city. Vanilla looks for the structure while it fills the chest, on the
server's thread - `ChunkGenerator.findNearestMapStructure`, which for a rare structure is seconds
of a server that stands still. Here the search is the record `/locate` uses (`worldgen::Search`),
taken by a worker a few milliseconds at a time, so the filling has to wait for it: `unpack_loot`
runs the table *dry* first (the draws that decide which maps a table makes do not depend on where
the maps lead), queues one search a map behind the commands' searches, and answers "not yet";
`Game::MapWork` remembers the chest, who clicked and how. When the last answer is back the table
is run for good, with the answers at hand, and the screen opens for who asked - some ticks after
the click; a chest that was broken meanwhile spills what the table made where it stood. A map
that passes over known structures (`skip_existing_chunks`, the default) asks the search to leave
out every start a map was made to before and the start the chest itself stands in
(`claimStructureAt`): vanilla counts that in the start (`StructureStart.references`, saved with the
chunk), here it is a list of the world's (`world.json`, `map_starts`) - a start has no file of its
own here. The worker also asks the generator for the biome of each of the map's 128 x 128 points
(`renderBiomePreviewMap`: orange water, brown shores), which on the tick thread would be tens of
milliseconds. The map itself is `MapItemSavedData`: `MapData`, by its number in `Game::maps_`
(`MapIndex`: the count is the world's), a file a map. Who carries one is a `Holder` of it (by
uuid): `tick_maps` puts the player's mark on (and takes away who left or wears a carved pumpkin),
adds the stack's own marks once a patch (`Patches::first_look`: a stack is not read again), draws the
world on a map that is in a hand (`map_draw`, `MapItem.update`: a sixteenth of the columns a tick),
and sends each holder what changed for it - the dirty rectangle of colours, and the marks: with the
first packet, and every fifth tick they are due from there on. Everybody who carries a map is looked
at once a loop (`Game::carry_map`, `MapData::Look`), where vanilla looks at all of them for every
stack of it that ticks. A map of the nether shows dirt and stone by chance (`ceiling_color`) -
vanilla's answer to a sky that is stone - half as far around, and its marks spin (`map_spin`).
Vanilla bounds neither how many marks stacks bring to a map nor how fast maps are made, and both
stay - the marks until the server stops, a map for good. So a map takes 1024 marks of stacks
(`MapData::kMostBrought`: the longest command a client can type names 930), a player makes 370 maps
at once and one a second from there on (`MapThrottle`: the key held down for a minute and a half is
below it) - with empty maps, on tables, out of the loot tables of what it opens and breaks; crafters
and hoppers have a count of their own - and a map that nothing was drawn on has no colours to hold
(`MapColors`). What is not to be made yet costs nobody anything but the one whose count it is: an
empty map is not used, a chest stays shut and full, a crafter clicks and keeps what lies in it; a
table alone, which has taken its paper by then, hands out the map it was given.
Known differences: a point whose chunk is not loaded is not drawn (vanilla's `level.getChunk`
loads it - a map does not make this server generate terrain); ice that forms and snow that falls
are not this server's yet, so a map of a cold place shows water where vanilla's comes to show ice;
a chest whose chunk is unloaded while its search is out is filled at the next click by a new
search, which passes over what the first one found.
(One that hangs in a frame: `docs/conventions/placed-entities.md`.)
A map that is used on a banner is marked with it (`Game::use_map`, `MapData::toggle_banner`): a mark by the name of the banner's
place, with its colour and its name, taken off by the second use - and by whoever draws on the map and passes the place where that
banner is no more (`MapData::banners`, asked once a column of the map and not once a block: `map_draw`). What a banner is called is
compared by a hash of what its block entity keeps, and all the names of a map together are 48 KiB at the most, for every change of
its marks tells all of them to everybody who carries it. An empty map that is used makes a map of where its holder stands (`Game::use_empty_map`);
a cartography table makes one larger or locks it: its menu only marks the result (`map_post_processing`),
and the stack that is taken becomes the new map (`Game::map_crafted`, asked through `server::MenuWorld` -
the one thing a menu asks of the game).

`Game::set_block` is the one door every block change of the game goes through, and the port of
what `LevelChunk.setBlockState` and `Level.setBlock` do around a change: the old block's block
entity goes and spills what it held, the new block's comes, the block is told it was placed
(TNT beside a block of redstone goes off), and the six neighbours hear of it (a chest joins or
leaves its other half, TNT looks for a signal) - in the order and by the rules of "Block
updates", below.

### One player, two menus (`server::Menu`)

A player always has its own menu (container id 0) and the menu that is open - which is its own
unless it clicked a chest, a furnace or a crafting table. `Menu` holds both: the inventory they
share, and for each its cursor, its crafting grid and what the client is known to hold.
`AbstractContainerMenu.doClick` is written once; what differs between `InventoryMenu`,
`ChestMenu`, `FurnaceMenu` and `CraftingMenu` is a table from slot number to "which stack, which
kind of slot", `quickMoveStack`, and three hooks that vanilla hides in `Container` and `Slot`
subclasses:

- `Slot.set` on a crafting grid recomputes the result **and sends it at once**
  (`CraftingMenu.slotChangedCraftingGrid`), on a furnace's input restarts the cooking
  (`AbstractFurnaceBlockEntity.setItem`);
- `Slot.remove` on a result slot takes all of it, whatever was asked;
- `Slot.onTake` on a result slot uses the ingredients up, one `removeItem` at a time - each of
  which is a grid change, so crafting sticks from two planks sends the result slot twice.
  That is vanilla's stream, and the probe below compares it byte for byte.

A menu on a chest or a furnace is compared with what its client knows every tick while it is
open (somebody else may have a hand in the same chest; a furnace burns), and closes when its
block is gone or more than four blocks past reach. Two players in one chest need nothing more
than that: both menus point at the same 27 stacks.

A chest counts who has it open (`ContainerOpenersCounter`): the first opener is heard, every
change moves the lid (a block event to everyone within 64 blocks), and while it is open the
chest counts again every five ticks - which is how a player who comes into view later sees the
lid up. That recount is vanilla's scheduled block tick (`ChestBlock.tick`), and runs as one:
see "Block updates". A tick's block events are a set in vanilla (`ServerLevel.blockEvents`), so
a lid that is closed in the very tick of its recount is told to fall once; `Game::block_event`
drops the second likewise.

### Signs (`server/blocks/signs.cpp`)

Four classes - `StandingSignBlock`, `WallSignBlock`, `CeilingHangingSignBlock`,
`WallHangingSignBlock` - of every wood: 52 blocks, two items a wood. A standing sign and a wall
sign are one item's two blocks, as a torch's (`kPlaceSign`); a hanging sign's item hangs it from
what is above when the player looks up, else between two walls (`kPlaceHangingSign`: under a
block with a whole face down by both chains, else - or sneaking - by the middle; under another
hanging sign that runs the same way, in line with it). What holds one is a bit of the state
beside it (`isSolid`, the sturdy tables), and it breaks when that goes - but for the one
between walls, which `WallHangingSignBlock` lets hang on nothing.

A sign's two texts are kept as `SignText`'s StreamCodec writes them - the form the item
components `sign_text_front` / `sign_text_back` have, so that the codecs of those components
are the sign's too: four lines, each a text component as a tag, a dye, whether it glows.

- **How long** a line is: 384 characters, as Java counts them (`Reader::utf`, by which every string of
  a client's packet is read; bytes that are no UTF-8 are U+FFFD, as many as Java makes of them). A sign
  written full of three-byte letters is 9 KB, and a chunk may hold thousands of them ("A heavy stack": a frame).
- **What a client is shown** is the block entity's update tag (`SignBlockEntity.getUpdateTag`:
  both texts and the wax). It lies with the chunk - an array beside the chunk's block entities,
  for the ones that show something (`Dimension::set_block_entity_tag`) - so that the chunk's
  packet carries it without asking the game, and a change sends `block_entity_data` behind the
  block's update (`ChunkHolder.broadcastBlockEntityIfNeeded`).
- **Writing.** The block that is placed opens the editor of its front (`setPlacedBy`); a click
  with an empty hand that of the side the player stands on (`getSlotPlayerIsFacing`). Whoever
  was sent the editor is the one player whose `sign_update` is taken, once - until then nobody
  else gets an editor, and whoever walks more than four blocks out of reach loses it
  (`SignBlockEntity.tick`; only signs somebody may write on are looked at, `SignEditors`: each once). A line that comes in
  is plain text, without formatting codes, in the style the line had.
- **Dye, ink, wax** (`SignApplicator`): a dye colours the side one stands on, glow ink makes it
  glow, an ink sac takes that off - each only if something is written there and it changes
  something, else the click is an empty hand's - and honeycomb waxes the sign: no editor opens
  any more, and a click says so with a sound.
- **Click commands**: a line's click event runs only on a sign that allows it
  (`allow_op_features`, which only a tag can set) - as the player, at the sign, with a game
  master's permissions, unheard; otherwise the player is told that it does not.
- **Kept**: a record of its own in the chunk's bytes (version 3). A sign of an imported world is
  read when its chunk is, like a chest with a name.

Not vanilla's: `Mth.atan2` is a table there and the library's function here, so that a player
standing exactly beside a sign may be on its other side; a text with a selector or a score is
not read at all, so `allow_op_features` never resolves one.

### The rest of two families

**A smoker and a blast furnace** are the furnace: one class in vanilla
(`AbstractFurnaceBlockEntity`) with a `RecipeType`, one struct here with an `item::Cooker`. What
tells them apart is data. Their recipes are their own type's (`recipe::kCooking`, 107 rows of
three types, the first of a type in id order winning); their menu has another type and name
and the same slots. And they are fast - which in 26.x is not a property of the block but of
the fuel in it: `cooking_fuel` names two providers that ask whether the block is in
`#fast_cooking`, one for the burn time (halved there) and one for a speed multiplier (2 there).
The block entity remembers the multiplier of the fuel it lit last and divides every recipe's
time by it, rounding up in float - so a smoker that has never burnt takes 200 ticks for its
first steak on the clock of its menu until the coal catches, and 100 from then on, and a file
keeps the number (`speed_multiplier`). `mcgen` evaluates both providers for all three blocks:
two burn times an item (`ItemInfo::fuel_ticks`, `fuel_ticks_fast`) and one speed for every
fuel (`kFastCookingSpeed` - a fuel with another stops the generator).

**A barrel** is a chest's 27 stacks behind the same `ChestMenu`, and the same count of who has
it open. Where a chest moves its lid with a block event, a barrel changes its block
(`BarrelBlockEntity.updateBlockState`: `open`, through `Game::set_block` like any change) and is
heard from the middle of the face it opens at. Nothing on top of it keeps it shut.

**Copper chests** are `ChestBlock` with three rules more (`CopperChestBlock`), and eight
blocks: four ages, each with and without wax.

- *Any two of them join* (`chestCanConnectTo` asks `#copper_chests`; a chest of wood asks for
  its own block). A menu still needs both halves to be one block (`DoubleBlockCombiner`), so:
- *a pair is one block.* The one that is placed takes the block of the less weathered of the
  two - without wax, if only one of them has any (`getLeastOxidizedChestOfConnectedBlocks`) -
  and the one that stood takes its neighbour's block as it takes its place in the pair
  (`updateShape`). The same hook carries weathering across: the left half weathers
  (`WeatheringCopperChestBlock.randomTick`: not the right one, and not while anybody has it
  open), and the right one follows in the neighbour update of that change.
- *It stays the chest it was* (`shouldChangedStateKeepBlockEntity`): `Game::set_block` leaves
  the block entity where it is when one copper chest becomes another - nothing spills, no menu
  closes, the entry in `chests_` is the same.

None of this is a list of blocks: a chest's `BlockInfo::alt` carries the two sounds of its lid
(wood, copper, weathered copper, oxidized copper - `ChestBlock.openSound`) and, for a waxed
one, the first state of the chest it is without its wax (`HoneycombItem.WAX_OFF_BY_BLOCK`);
"copper" is "weathers, or has such a twin", which `mcgen` holds against the tag. One layout
(`props::chest`) serves all nine, each from its own first state, so `withPropertiesOf` is an
addition. Honeycomb and axes - which make and unmake the waxed ones - are items that do
something, and no item does yet.

### Recipes are tables (`src/item/recipes.*`)

`mcgen` reduces `data/minecraft/recipe` to what matching needs: an ingredient is a sorted list
of item ids (a tag is expanded), a recipe a few bytes. 1266 crafting recipes - shaped,
shapeless, transmute - and 107 for the furnace, the smoker and the blast furnace. 31 of the crafting recipes work their
result out of what lies in the grid (`CustomRecipe`, and `DyeRecipe` and `ImbueRecipe`): a row of the same table each,
of a kind of its own after `kTransmute`, whose ingredients are the fields its class reads (the dye recipe's target and
dye, a firework star's shapes by `FireworkExplosion.Shape` and its trail, twinkle, fuel and dye) and whose matching and
making is a function of `item/recipes.cpp` that does what the class's `matches` and `assemble` do; `mcgen` stops at a
`crafting_*` type, or a field of one, that it does not know. What the grid leaves when its result is taken is the
recipe's `getRemainingItems` (`item::remaining`): an item's crafting remainder, and of a banner or a book copied the one
copied - a crafting table and a crafter ask it alike. A map made larger is marked (`map_post_processing`) and made by
the game when the stack is taken (`MenuWorld::crafted`); whether there is a map to make larger is asked of the level
(`item::CraftWorld`).

The first recipe in id order that matches wins, as in `RecipeManager` - which is why `decorated_pot` and
`firework_rocket` are tried before their `_simple` twins, and make the same. Trying 1266 in a row on
every click would be the simple way; instead the recipes that name an item at all are listed
per item, in order, and only the shortest of the grid's lists is walked - any recipe that
matches is in every one of them (`repair_item`, which names none, is on every item's list). Cooking is one table load per item and kind of furnace: a
furnace asks for its recipe every tick it burns. Fuel is an item component in 26.x
(`cooking_fuel`, a provider that asks whether the block cooks fast); `mcgen` evaluates it for
the furnace and for the two fast ones (above).

### TNT (`src/server/entities/explosion.cpp`)

A primed TNT is a row of the entity table that `Game::tick_tnt` ticks the way `PrimedTnt.tick`
does: gravity, the move, drag, the hop off the ground (`phys::tnt_tick`, see "Physics"), then
the fuse, and `requiresPrecisePosition`, which makes the tracker send exact positions for a TNT
that touches a block. A client simulates primed TNT too, so the two have to agree tick by tick;
the probe below compares the height of the hop.

The explosion is `ServerExplosion`: 1352 rays that the blocks wear down, the entities within
twice the radius by how much of them the centre can see (`world::clip_hits`, the collision
shapes again) - each as large as it is now, a calf as a calf -, the blocks. What a block drops is
its loot table, run for no tool and with what set the explosion off as the entity that broke it
(stone: cobblestone; glass: nothing; glowstone: 2 to 4 dust; `server/items/loot.cpp`, "Mining").
TNT in the blast goes off on a short fuse instead of dropping. Whatever is in reach gets its push as
velocity (`Entity.push`) behind its hit - an item its damage first (five points of health) -, and players
in the `explode` packet too, which is where a client takes it from: what it is told next, for it was
hurt, has the push in it. An armor stand in reach is broken, what it wears left where it stood
(`Game::hurt_armor_stand`) - one that nobody sees is passed by (`ArmorStand.ignoreExplosion`).

### What it costs

`bench craft`, `bench smelting`, `bench furnace`, `bench collide`, `bench clip`, `bench blast`
(i5-9300H, `release`):

| | |
|---|---|
| what a grid makes: sticks / a chest (shaped) | 0.14 / 0.17 us |
| ...flint and steel (shapeless) | 0.06 us |
| ...nine planks, which make nothing: the longest walk there is | 0.7 us |
| a furnace's recipe for an item | 2.6 ns |
| 10 000 furnaces that neither burn nor could start | 13 us per tick |
| 10 000 furnaces, all burning | 0.15 ms per tick |
| one line of sight of an explosion, 7 blocks long | 0.15 us |
| the 1352 rays of one explosion | 0.18 ms |

The rays are what an explosion costs: 25 000 points, each a step of a ray. Asking the world
for the block at every one of them took 0.23 ms; each block's resistance is now looked up once
per explosion and kept in a cube around the centre, cut to the height of the world. (A tag may
ask for more than a few blocks: a charged creeper's `ExplosionRadius` of 127 is a radius of 254,
and its cube three hundred million blocks. Beyond two million nothing is kept of a block but the
bit that says it was reached: the world is asked at every point, and the bits are given back.)
On the running server one TNT then takes 0.4 to 1.8 ms of its tick (`--debug=true` logs each one) -
the rays on a core that was asleep between ticks, plus 0.05 to 0.15 ms for the hundred-odd blocks it
changes; the light of the crater is the next tick's block changes. A hundred TNT in one tick is a
tick lost: explosions are the first thing here that a player can make arbitrarily expensive, and
vanilla has no limit either.

The menus cost what the player's own did: a touched menu with nothing to send is compared in
0.2 us whichever menu it is (`bench menu`), and only players with a chest, a furnace or a
crafting table open are looked at every tick. The entity table's new column (a TNT's fuse)
and the tracker's new flag left `bench tracker` where it was: 0.3 ms for the crowd, 2.0 ms
with 20 000 mobs.

### Compared with vanilla

`tools/vanilla/container_probe.py` runs one script against a vanilla 26.3 server and against
this one: a chest placed, opened by two players at once, filled, made double, broken; the
inventory's grid and a crafting table; a furnace fed and broken; a smoker and a blast furnace
fed with what each cooks and what it does not; a barrel filled, opened by two, placed looking
down; copper chests paired old with new, waxed with unwaxed, both ways round, and beside a
chest of wood; a TNT lit beside another. It
diffs what the two bots are sent. Every menu packet - `open_screen` with its title, contents,
slot and cursor updates with their state ids, the furnace's four numbers, `container_close` -
comes out the same byte for byte, in the same order; so do the block states (which way a chest
faces, which half it is), the lid's block events and their five-tick rhythm, the chest sounds
and where they come from, the items a broken chest spills, the level event that shows the other
player a chest, a table or a furnace breaking. Of a primed TNT: the fuse counting
down in its entity data every tick, the height of its hop tick by tick, the switch to exact
positions when it lands, the `explode` packet (its tail of particles and sound byte for byte,
the push it gives a player four blocks away within a few percent - it depends on which blocks
the rays took), the second TNT going off from where it fell, dirt lying about in stacks of 16.
One thing that looks like a bug and is not: a chest that becomes half of a double one while a
player has it open keeps that player's screen as it is - 27 slots onto its own half, the lid of
the pair up - until it is closed; opened again it is the double chest. Vanilla does exactly
this (the probe's steps "A opens the single chest again" to "A puts it back and closes", and
again with the second chest placed sneaking against the first one's side), and so it stays.
Only the half that is open gets lid events, on both servers; a vanilla client raises both lids
all the same, because its renderer takes the wider of the two (`ChestBlock.opennessCombiner`).
A client whose mod draws chests itself may not: Better Block Entities (part of Fabulously
Optimized) shows one lid up and one down there - on a vanilla server as on this one. Of the newer blocks the same holds: the smoker's and the blast furnace's screens, their four
numbers tick by tick (800 for a coal, 100 to cook, and 100 again for what is put in while
the fuel burns), which of beef and ore a shift-click takes; the barrel's `open`
state, its two sounds and where they come from, no block event; every pair of copper chests -
which block both halves end up as, the screen of a player who had the old half open, the
sounds by age, the stone that is still in it.

Two things make two recordings of *one* server differ, and are not differences: a stack that
is spilled falls apart into pieces of ten to thirty, and a bot that stands near picks up what
slides its way - after which its inventory, and so every menu it is sent, is another. (That
is why the later steps are played ten blocks from the earlier ones; and how the probe found
that picking something up with a chest open synchronised the menu without its chest -
`picking_up_with_a_chest_open` in run.py.) Record each server twice, in a world of its own
each time (`--world`), and believe what differs in both pairs. What
differs:

- vanilla shows a new entity the moment it is created, so `add_entity` of a primed TNT comes
  before its sound and before the `explode` packet of the TNT that lit it; here it comes with
  the tick's other entity updates (the tracker's one deliberate difference, as for items);
- vanilla swings the arm twice for a click on a block (`handleUseItemOn`), we once - as for a
  placed block;
- `update_recipes` at join carries the same nine property sets (which items a furnace takes...)
  and the stonecutter's recipes, byte for byte (a client lists them itself: the server is sent
  the place of one among those of the input);
- ores blown up by a player's TNT give no experience (who lit a TNT is not kept: see below).
  What a furnace has cooked it pays ("Experience");
- an explosion hurts what lives ("Health and damage") as nothing's: who lit a TNT is not kept, so
  it is never a `player_explosion`.

## Block updates (src/server/blocks/block_updates.cpp, block_shapes.cpp, falling.cpp, src/world/ticks.*, dimension.*)

A block that is set is the beginning of something. The blocks around it hear of it, and some
change: a torch whose wall is gone breaks; sand with nothing under it asks to be looked at two
ticks from now; a lamp that lost its signal goes out four ticks later; and the dirt beside
grass is grass too, whenever chance has it. Those are the three mechanisms every block with a
behaviour is made of - neighbour updates, scheduled ticks, random ticks - and with them came
the first blocks that need them: torches, the redstone lamp, amethyst, grass and mycelium that
spread and die, nylium, copper that weathers, what falls - sand, gravel, concrete powder - and
the blocks whose whole behaviour is the shape they take beside their neighbours: slabs,
stairs, fences, panes, walls.

One thing holds for all three: **the order is the behaviour**. Which of two blocks hears of a
change first, which of two ticks that are due in the same game tick runs first - whatever
players build out of blocks that react to each other is built on the answer. So nothing here
is designed. It is vanilla's, read from the jar and kept in its order; what is ours is how it
is stored.

### A change, and who hears of it (`Game::set_block`)

`Game::set_block(pos, state, flags, limit)` is `Level.setBlock` with `LevelChunk.setBlockState`
inside it, step for step:

1. the state is stored (`world::Dimension::set_block`: heightmaps, light, the change for the
   clients, the counts of "Random ticks" below);
2. the block entity of the block that went goes, and spills what it held - unless the new
   block says it is the same thing still (`shouldChangedStateKeepBlockEntity`: one copper
   chest becoming another);
3. the new block is told it was placed (`onPlace`: TNT beside a signal goes off, sand asks for
   a tick), and gets its block entity;
4. if the block is still the one that was set - `onPlace` may have made it another - the six
   around it hear that a block changed beside them (`neighborChanged`: a lamp looks for its
   signal), and then each of the six takes the shape it has beside the new block
   (`updateShape`: a chest joins its other half, grass under snow is snowy, a torch looks for
   what holds it). A shape that is no shape at all is the end of the block:
   `Block.updateOrDestroy` breaks it, with the particles and the sound of a breaking block
   (level event 2001, to everyone within 64 blocks) and what its loot table drops.

`flags` are vanilla's bits and mean what they mean there: 1 tells the neighbours, 2 the clients,
16 says the shape is known and nobody need be asked, 32 that what breaks drops nothing, 256
that a container goes without spilling, 512 that `onPlace` is skipped. A player's hand passes
1 | 2 (vanilla's 11 has an 8 in it, which is a client's business), `/setblock` what
`SetBlockCommand` passes.

None of step 4 runs where it is made. `CollectingNeighborUpdater` is a stack: the first update
of a chain runs at once, and what an update makes while it runs is put on top of what was
waiting, the first of it uppermost - depth first, in the order made. Here an update is a
record of 40 bytes on a `std::vector` that keeps its capacity (`Game::NeighborUpdate`,
`add_update`, `run_updates`, `run_next`), of vanilla's four kinds: one block's shape, one
block told, one block told with the state it had, and "the six around this one", which hands
out its six one at a time so that what the first sets off is done before the second is told.
The two orders are not the same, and both are kept: neighbours are told west, east, down, up,
north, south (`NeighborUpdater.UPDATE_ORDER`), shapes are asked west, east, north, south, down,
up (`BlockBehaviour.UPDATE_SHAPE_ORDER`). A chain of shape updates ends 512 deep (`limit`,
vanilla's `updateLimit`), and all of a chain after `max-chained-neighbor-updates` (a setting,
1 000 000 as in vanilla) is dropped with vanilla's line in the log.

What a block does when it is told is a `switch` over its kind in five functions
(`neighbor_changed`, `update_shape`, `on_place`, `tick_block`, `random_tick`; `can_survive` for
what has to stand on something) - one per hook of `BlockBehaviour`, each case the method of the
class it names. Whether a state has a hook at all is one byte per state, generated
(`state::kHooks`, from the hooks its class chain overrides in the jar): of the twelve updates a
change makes, those that reach stone - nearly all - are a load and a branch. A block of a class
that is not ported has no bits there: an imported world's lever is told of a change and does
nothing, as it does nothing else.

### Scheduled ticks (`world::LevelTicks`, src/world/ticks.*)

"Tick the block at this position, so many game ticks from now." A port of `LevelTicks`,
`LevelChunkTicks` and `ScheduledTick`, and what it has to get right is again an order:

- a chunk holds its own ticks, by game time due, then priority, then the order they were
  scheduled in (a counter of the level, `subTickOrder`);
- one tick per position and block at a time: a second is dropped (`ticksPerPosition`) - which
  is what makes "schedule a tick" something a block may do on every update it hears of;
- each game tick the due ticks of the chunks that tick are merged, chunk against chunk, by
  priority and order of scheduling of what each has next. Ticks that are overdue - their chunk
  did not tick for a while - come out of that in an order no single sort gives, so
  `LevelTicks::collect` is `drainContainers` step for step, and the unit test holds it to a
  model of vanilla's queues written from the jar;
- at most 65 536 a game tick; a tick that is scheduled while the collected ones run waits for
  the next game tick, however soon it is due;
- a tick is run only if the block at its position is still the one that asked
  (`ServerLevel.tickBlock`).

What is ours is the storage. Vanilla keeps a `PriorityQueue` of objects and a hash set of
objects per chunk, and walks a hash map of every chunk that holds a tick once a game tick.
Here a tick is 24 bytes in a flat binary heap, with priority and order packed into one 64-bit
key so that vanilla's two comparators are `<` on integers; the one-per-position set is a flat
open-addressing table of 32-bit keys (block, y, z, x); and the chunks that hold ticks are two
parallel arrays - when each is next due, which chunk it is - so that the pass over them reads
eight bytes a chunk and touches a chunk only when something in it is due. A chunk without
ticks has none of this: its `ChunkTicks` is made with its first tick.

A level has two such lists, the blocks' and the fluids' (`ServerLevel.blockTicks`,
`fluidTicks`: the same class, the fluids' run second), and so a chunk has two containers
(`Chunk::block_ticks`, `fluid_ticks`); a `LevelTicks` is told which of them is its own. The
type of a fluid's tick is the fluid's id - a flowing fluid and its source are two types, a tick
is for the one it was asked for. Vanilla numbers the ticks of both lists from one counter; here
each list counts for itself, which orders a list's ticks the same way, because the number of a
tick is only ever held against another of its own list.

Ticks belong to their chunk and are saved with it (`world/chunk_io.*`: the blocks' are a fourth
part after block entities and entities - version 2 of a chunk's bytes - the fluids' a fifth,
version 3; a chunk written before there were either is still read) - as vanilla saves them: the
game ticks left until each is due, in the order they were scheduled in. A chunk that comes back counts them again from the moment it
first ticks blocks (`LevelChunk.unpackTicks`), before everything scheduled since. So a lamp
that was about to go out when its chunk was unloaded goes out when somebody returns, and sand
that hung over a hole falls. The game time itself (`Game::time_`, `Level.getGameTime`) is not
saved yet: it starts at zero with the server, which is all a delay needs - a tick that was long
overdue when its chunk was saved is due at a time before that zero (times are signed, as
vanilla's are) and runs at once.

The chest's lid, which had a queue of its own for `ChestBlock.tick`'s recount, is a scheduled
tick now like every other.

### Random ticks, and the sections that have none to run

`ServerLevel.tickChunk`: every game tick, in every section of every simulated chunk that holds
a block which ticks at random, `random-tick-speed` cells (3) are picked - by vanilla's
generator, `randValue * 3 + 1013904223` and its bits - and a picked cell whose block is one of
those gets its `randomTick`. Ported so far: grass and mycelium spread to dirt within reach
(one to each side, three down, one up) where there is light and room above, and turn to dirt
under what shuts the light out; nylium turns to netherrack; copper weathers, slower among
copper that is behind it; budding amethyst grows buds on its sides.

On a server of 500 players that is some hundreds of thousands of sections asked three times a
tick, and nearly every answer is "nothing": the cell is stone, or it is grass that is neither
smothered nor has any dirt to take. A world of grass ticks all day and nothing ever happens.
So the question is answered ahead of time, per section, by counting:

- `Section::ticking` - cells whose state ticks at random at all;
- `RandomCounts::always` - of those, cells that may act whatever is around them (copper,
  budding amethyst);
- `RandomCounts::dying` - grass, mycelium or nylium under a block that kills it;
- `RandomCounts::targets` - dirt with room above: what a spreader could take.

Each is kept by `Dimension::set_block` as the cell and the cell above or below it change (two
table lookups per changed block: `state::kRandom`, a byte per state that says what a state is
to a random tick and what it is to the block under it - generated from the jar's occlusion
shapes, light dampening and fluids, so that "does this kill grass" is not computed at
runtime), and counted in full when a chunk is loaded, on the worker. Per chunk the counts fold
into bit masks over its sections, and

    active = ticking & (always | dying | near)

where `near` is the targets of the chunk and of the eight around it, widened by a section up
and down - a spreader reaches one block sideways and from three below to one above, never
further than the sections next to its own. A section that is not active is **dormant**: no
random tick in it can change anything, so it is not ticked. Only chunks that tick, are
simulated and have an active section are in the list the tick walks
(`Dimension::random_chunks`), and it walks their active sections alone. A flat world of grass
has an empty list; a hole dug into it wakes the sections around the hole until the dirt is
grass, and they go dormant again.

This is a shortcut, and it is held to the long way like the others: in a build with DCHECKs
(`dev`) dormant sections are ticked all the same, and a random tick in one that changes a block
stops the server (`kCheckDormantSections`, `Game::expect_no_change_`) - the suite's
`random_ticks` scenario and `block_probe.py ours build/dev/elaine` run that way, at 4096 ticks
a section. The unit test counts every section of a chunk by brute force after each of some
thousand changes and compares.

Two things differ from vanilla, neither visible: the generator's values go to other cells (it
is seeded from the clock there too), and a section that a tick wakes is ticked from the next
game tick on, where vanilla - which walks its chunks in the order of a hash map - would get to
it in the same tick if its chunk happened to come later.

### Who is simulated

A player's simulation ticket is at the chunk it is in (`DistanceManager.addPlayer`). Chunks
within `simulation-distance` of a player - a square - have random ticks; those one chunk
further still run their scheduled ticks (vanilla's entity-ticking and block-ticking levels:
`ServerChunkCache.tickChunks` walks the first, `LevelTicks` asks for the second). A tick in a
chunk beyond that waits, saved and loaded with its chunk if need be, until a player comes.
Where `view-distance` is less than that it is the view that ends it (`Game::simulated_radius`):
mobs come by themselves that far, and the ticks of blocks, the random ones too
(`Dimension::ticks_at_random`), a chunk further.
`Chunk::sim_refs` and `block_refs` count the players that cover a chunk, and are changed when
a player crosses into another chunk, joins or leaves, and when a chunk is adopted
(`Game::move_simulation`, `simulate_adopted`) - nothing is worked out per tick. A ticket - where something came
through a portal, about a pearl in the air (`Game::place_ticket`) - covers chunks as a player does; its random
ticks end where its entities' do, whatever the views are (`Chunk::random_refs`). Entities do not
follow it yet: they tick wherever their chunk ticks (see "Physics"), where vanilla's stop a
chunk short of the scheduled ticks - `Chunk::sim_refs` is what its `inEntityTickingRange` would
read here.

### What falls (`server/blocks/falling.cpp`)

Sand, red sand, gravel and the sixteen concrete powders (`FallingBlock`, `ColoredFallingBlock`,
`ConcretePowderBlock`) ask, when they are placed or hear of a change, for a tick two game ticks
later, and if what is under them then gives way - air, fire, a liquid, anything replaceable
(`state::kFallThrough`) - the block becomes an entity in its place: a `FallingBlockEntity`,
which is a row of the entity table like an item or a primed TNT (`entity::Store::block_state`,
`start_pos`), moved by `phys::falling_move` and held to vanilla's bits by a recording of its
own (16 scenarios of `physics_probe.py`, `Physics.ReplaysTheFallingBlocksAVanillaServerRecorded`).
Where it comes down it is a block again if the block there gives way and it could stand; on a
torch or a slab it breaks and lies there as an item. Concrete powder that lands in water, or
beside it, is concrete, and so is powder that water comes to lie beside.

A client moves a falling block by itself and takes it away when told; the block it becomes is
sent twice, as in vanilla - at once to those who see the entity (`block_update`, and
`add_transient_block`: the client draws that block by itself for up to a second, a
`TransientBlock`, whatever its chunk shows meanwhile), and with the chunk's changes to everyone. A falling block is saved with its chunk (`server/save/persist.cpp`,
entity records version 2), and nothing can be built where one is.

### A state that is a shape (`server/blocks/block_shapes.cpp`)

A slab, stairs, a fence, a pane, a wall: nothing of theirs ticks, and everything about them is
which of their states they are in. That is asked twice - `Block.getStateForPlacement` when one
is placed (`Game::shaped_for_placement`) and `BlockBehaviour.updateShape` when a block beside
one changes (`Game::shaped_update`) - and both answers are computed from the same few
questions about the neighbours, so both live in one file, class by class:

- **slabs** are the half that was clicked - the face, or the height of the click on a side
  (`BlockPlaceContext.getClickLocation`, which is the clicked block's position plus the cursor
  the packet carries, as doubles, against the position the block goes to). Two halves of one
  kind are one block: `SlabBlock.canBeReplaced(state, context)` lets a slab be "replaced" by its
  own item - from the side its free half is on when the slab itself was clicked, always when
  it is merely where the new block would go (`BlockPlaceContext.canPlace`) - and the placement
  then answers `type=double`. A double slab drops two: its loot table says so by state
  (`MatchBlock`, like any other condition of a table: `server/items/loot.cpp`);
- **stairs** face the way their player looks, upside down under a block or on the upper half
  of a side, and `StairBlock.getStairsShape` turns the corner: outer where the stairs behind
  them stand across, inner where those in front do - unless the stairs beside them, on the side
  the corner would open to, run on straight as they do (`canTakeShape`);
- **fences, panes, bars and walls** have an arm towards what takes one. What that is differs
  by class and is three lines each (`connects`): a whole face - unless the block is one that
  takes no arms (`Block.isExceptionForConnection`: leaves, pumpkins, a barrier, shulker boxes) -
  then for a fence the fences that are wooden as it is or is not, and a gate in line; for a
  pane other panes, bars and walls; for a wall other walls, panes and gates;
- **a wall** also looks up: its sides are tall where the underside of the block on top covers
  them, and it has a post if a wall with a post stands on it, if it is alone, an end or a
  corner, or - running straight and low - if what is on it covers the post or is in
  `#wall_post_override` (`WallBlock.shouldRaisePost`);
- **lanterns** hang or stand by the first of the directions their player looks along that
  holds them (`BlockPlaceContext.getNearestLookingDirections` - against a face, into that face
  first), and break when it goes; **chains** lie along the axis of the clicked face; an **end
  rod** points out of it, and back at a rod that points at it; **glazed terracotta** faces its
  player; a **mushroom block** has skin on every side but those where more of it is, and does
  not grow it back.

None of this names a block. A family has one layout of properties - `props::slab`,
`props::stairs`, `props::cross`, `props::wall`... - which the generator holds every block of
the family to (`FAMILY_LAYOUTS`: 97 slabs are one line), so a state is its block's first state
plus what the properties add. And what a neighbour is to these blocks, beyond the sturdy faces
the torches already asked for, is one byte a state for the blocks beside it and one for the
block above:

- `state::kConnect`: takes no arms; is in `#fences`, in `#wooden_fences`, in `#walls`; is an
  `IronBarsBlock`; is a fence gate that joins north-south, or west-east
  (`FenceGateBlock.connectsToDirection`, by its `facing`); lets nothing hang from the middle of
  its underside (`#unstable_bottom_center`);
- `state::kWallAbove`: which of the wall's five parts - four arms and the post - the bottom
  face of its collision shape covers (`WallBlock.isCovered` against `TEST_SHAPES_WALL` and
  `TEST_SHAPE_POST`, which mcgen reads from the class and works out per state from the
  shape's boxes); `#wall_post_override`; a wall with a post.

So a fence beside a block of an unported class - a brewing stand of an imported world -
still joins it as vanilla does: the tables are made for every state there is.

A class whose `updateShape` does nothing but ask for the tick of the water in it (slabs,
chains, grates) has no shape hook for its dry states (`NO_SHAPE_HOOK`): the twelve updates of a
change in a house of slabs stay a load and a branch each. Its wet states have one - for that
tick.

**Water.** A block that can hold water (`SimpleWaterloggedBlock`) is placed `waterlogged` into
a source of it and dry anywhere else, flowing water included (`FluidState.is(Fluids.WATER)`);
it keeps the water while it stands, leaves the water's block behind when it goes
(`Level.removeBlock`), resists an explosion as water does while it holds some
(`ExplosionDamageCalculator`: the more of the block's resistance and the fluid's), and the
second half of a slab drives the water out. Whenever its shape is asked, a block that holds
water asks for the water's tick (`Game::update_shape`: every class of them does, the first
thing - but the signs, which ask only if they stay), and its water flows as a source's does:
see "Water and lava". `/setblock` and `/fill` set a block wet as they set any state.

**Plants.** What stands on something and is nothing else: `VegetationBlock` - flowers, short
grass and ferns, bushes, dead bushes and dry grass, azaleas, the nether's roots, sprouts and
fungi, the cactus flower. Two hooks: `canSurvive` asks `mayPlaceOn` of the block below, and
`updateShape` breaks the plant - seen, heard, dropped - when that says no. `mayPlaceOn` is a
block tag for most (`#supports_vegetation` and five others, one of them named by a field of
the block) and a face for two (a cactus flower stands on whatever holds a centre, leaf litter
on a whole top). `mcgen` makes each rule a column of bits over the states
(`state::kSupport`: seven rules today, of which two tags with the same members are one) and
gives a plant the bit of its rule (`BlockInfo::alt[0]`); `PLANT_SUPPORT` in `gen_game.py` says
which class has which, read from the class. The code is one line for all of them.

Petals, wildflowers and leaf litter lie up to four in a block (`SegmentableBlock`): the amount
is a property, and one more is placed *onto* the block - `canBeReplaced(state, context)`
answers yes to its own item while there is room and the player does not sneak, the same
question a slab answers for its other half, and `getStateForPlacement` counts one up. Their
loot tables say "one a segment" as a slab's says "two for a double": a state, not a draw - a
condition of the table like any other (`server/items/loot.cpp`), beside the ones that draw: short grass
gives seeds one time in eight (`random_chance`), a dead bush up to two sticks.

Nothing grows. Bone meal is an item's doing; saplings, crops and mushrooms have random ticks
that want trees and light rules; a pot is a click. Each
of those is a class that is not entered, so none of them can be placed. (Plants of two blocks
are there: "What opens, and what is two blocks".)

**Copper.** The copper stairs, slabs, bars, chains, lanterns and grates that are not waxed
weather as the full block does (`ChangeOverTimeBlock`, the same random tick), and
`WeatheringCopper.getNext(state)` is the next block `withPropertiesOf` this one: with one
layout a family, that is the next block's first state plus this state's offset
(`BlockInfo::next_stage`). Weathering stopped being a kind of block for that - it is whatever
has a next stage.

### What opens, and what is two blocks (`server/blocks/openables.cpp`, `server/blocks/double_plants.cpp`)

**Fence gates, trapdoors and doors** are three classes with one life: a state from how they
are placed, `open` flipped by a click (`useWithoutItem`), set by a signal (`neighborChanged`:
`hasNeighborSignal`, which today means a block of redstone beside them) and flipped by a burst
of wind (`onExplosionHit`). What differs between oak and iron is no code: a block's
`BlockSetType` (a gate's `WoodType`) is a field of the block in gamedata, and gen.py puts what
is asked of it into `BlockInfo::alt` - the sound of opening, the sound of closing, and two bits,
`canOpenByHand` and `canOpenByWindCharge`. Iron answers no to both; copper yes; a gate is not
asked. The details that a client can see are the classes': a gate turns round to open away
from who clicks it and sits low while a wall stands on a side it joins; a trapdoor on a side
hangs in the half that was clicked, on a floor it is hinged towards its player; a door's hinge
is away from the door beside it, towards the side with more of a wall (`isCollisionShapeFullBlock`
of the four blocks left and right), else on the side of the block that was clicked
(`DoorBlock.getHinge`, comparison for comparison). Whoever clicks hears nothing from the
server - its client made the sound - and a signal's opening is heard by all. The flags of each
`setBlock` are vanilla's: a click sets a door and a gate with 10 and a trapdoor with 2, which
here is "clients, no neighbours" for both, since the fourth flag is a client's.

A burst of wind is an explosion that breaks nothing (`Blast::breaks` false: the mace's wind
burst, what was wind charged). It used to stop at "nothing here is triggered"; now every block
it reaches is asked (`Game::explosion_hit`), and what it reaches is
`SimpleExplosionDamageCalculator`'s: no block resists it but the two of
`#blocks_wind_charge_explosions` (`block_flag::kWindProof`), so a ray passes walls
(`world::blast_positions`, `BlastRule::kWind`).

**Two blocks, one thing.** A door, tall grass, a large fern, the tall flowers, the pitcher
plant, the small dripleaf and tall seagrass have a `half` (`Game::two_halves`). Placing is
`BlockItem.place` with three additions, in its order: the block above must give way too
(`getStateForPlacement`, asked before the state is made); a `DoubleHighBlockItem` - every door
and most of the plants, not the pitcher plant - first sets the block above to air, or to water
where water is (`clear_for_upper_half`); and after the lower half is set the class sets the
upper one (`setPlacedBy`: `door_placed`, `double_plant_placed`). From then on the halves hold
each other through `updateShape`. A plant's half without its other half is air, and so is the
lower half without its ground. A door's half is *the other half's state with its own `half`* -
the block too: that one line is how a click on either half opens both, how a signal at one
powers both, and how wax, an axe and the weather, which change one block, change the door
(`WeatheringCopperDoorBlock` ticks its lower half alone). A command sets halves one by one and
may set what cannot stand - vanilla's does (`BlockInput.place`: a state its neighbours make air
is set as it was written, and the properties that were spelled out are put back on whatever
block its neighbours made of it - by name, since that may be another door's).

Breaking has two rules of its own. Whoever gets no drop - a creative player - and breaks the
upper half takes the lower one first, silently and without a drop
(`DoublePlantBlock.preventDropFromBottomPart`, which a door borrows), because the lower half is
the one whose table drops. And a plant drops *before* it goes, in `playerWillDestroy`, while
both halves stand - tall grass's table asks whether the other half is there - so `playerDestroy`
is `Block`'s for air: the exhaustion, and nothing more (`Game::destroy_block` knows the kind).
The half that then goes by itself drops what its table gives no tool: nothing, for the upper
half of a flower and for either half of grass; the flower itself, for the lower half of one
whose upper half was mined.

An open trapdoor over a ladder that hangs on the wall the trapdoor is hinged to is something to
climb (`LivingEntity.trapdoorUsableAsLadder`, in `Game::climbable`): a fall is over there.

### Beds, sleep and the night (`server/blocks/beds.cpp`, `server/blocks/sleep.hpp`)

In 26.x a bed is `AbstractBedBlock` with two subclasses - `BedBlock`, the sixteen coloured ones, and
`StrawBedBlock` - and neither has a block entity or an item class of its own. What a bed *does* is
no longer its class's or its dimension's: it asks an environment attribute where it stands
(`gameplay/bed_rule`, `gameplay/straw_bed_rule`) for a `BedRule` - when one may sleep in it
(`always`, `when_dark`, `never`), when it becomes the place its sleeper comes back to, whether a
click destroys it (the nether's and the end's: `BedBlock` explodes then) and whether it is gone
when its sleeper rises (straw). The generator reads each dimension type's two rules
(`dimension::Type::bed_rules`), looks that no biome and no timeline changes them, and stops at a
rule the code has no word for; the block says which of the two it asks and what its class does
where the rule destroys it (`BlockInfo::alt[0]`: `bed_rule::kStraw`, `kBlasts`). Beside it: how high one lies in the
bed, in sixteenths (`getSleepHeight`: the top of the shape, a bed of straw's of its foot), and
the level event its breaking is seen by.

**The block.** The foot is placed, the way its player looks, if the block beyond it gives way;
`setPlacedBy` sets the head. `updateShape` makes a half as occupied as its other half and takes
it away without one - through `Level.destroyBlock`, so it is the head's loot table that drops the
bed whichever half went first, and a creative player's breaking of the foot takes the head
first, without a drop (`playerWillDestroy`). `Level.destroyBlock` asks the block how it is seen
to break (`spawnDestroyParticles`: level event 2001, a bed of straw's 2014, to everybody);
`Block.playerWillDestroy` does not - a player's breaking is 2001 to the others whatever the class.

**Lying down** is `ServerPlayer.startSleepInBed`, and its order is odd enough to matter: too far
(three blocks, two up or down, of either half), something that suffocates over the bed, *then* the
place to come back to is set, then "you can sleep only at night", then a monster within eight
blocks (five up or down; not for a creative player; `Monster.isPreventingPlayerRest`, a flag of
the entity type). So a click by day makes a bed one's own. Who lies down is put on the bed
(`LivingEntity.startSleeping`: the middle of the head, an eighth of a block over what the bed is
high), the head becomes occupied and the foot with it, and pose and `SLEEPING_POS_ID` go to
everyone who sees it and to its own client, which shows the "leave bed" button by them. A
sleeper is a fifth of a block each way (`pose_size`), is not pushed about by its own packets -
a move of more than a block is answered with where it lies - and has no velocity.

**Rising** is `ServerPlayer.stopSleepInBed(forceful, updateList)`: `animate` WAKE_UP to everyone
and itself, the bed free, a bed of straw heard to go and gone (`onStopSleeping`), then
`AbstractBedBlock.findStandUpPosition` - ten places round the bed, the side its sleeper looked
to first, then the two on it; each asked of `DismountHelper.findSafeDismountLocation` (a floor
under it, room for a player, nothing that burns or pricks on the first round); over another bed
the places beside the lower one come before the ones on this - and it stands there, turned to
the bed. It is called where vanilla calls it: the client's `player_command`, a hit that gets
past invulnerability, a teleport, leaving, the tick that finds it day or the bed gone. One that
rose by itself may not sleep "deeply" again at once: its counter goes on from a hundred to a
hundred and ten.

**Where one comes back to** is `ServerPlayer.respawnConfig` - a block, the yaw and pitch it had
there, and whether a command forced it (`/spawnpoint`). `PlayerList.respawn` asks
`findRespawnAndUseSpawnBlock` first: beside the bed, if a bed is there and its rule makes it such
a place now; right in the block, if the place is forced and one can stand there
(`isPossibleToRespawnInThis`); else the world's spawn - and then the place is forgotten and the
client is sent game event 0, at which it says the bed was missing or obstructed. Vanilla asks
the blocks of that place wherever they are and loads the chunk on the spot; here a chunk that is
not in the world is asked of the workers, and the player comes back when it is there
(`Game::respawn_chunks_ready`, asked again by the player's own tick).

**The night** is `SleepStatus`, two counts: who is in the level and no spectator, and who of them
sleeps. They are counted again whenever one of them may have changed, and when one did while
anybody sleeps or slept, everyone reads over the hotbar how many sleep of how many it takes.
`ServerLevel.tick` asks, before its time passes and whether or not the game stands: do enough
sleep, and enough of them for a hundred ticks of their own? Then the overworld's clock goes to
its marker `wake_up_from_sleep` - the next multiple of a day - if time passes at all, and
everyone rises. How many is enough is `max(1, ceil(active * percentage / 100))`, in an int
that may wrap and a float; a rule over a hundred lets nobody sleep a night away, and says so.

Differences from vanilla: none that `block_probe.py` (section beds) or `command_probe.py`
(section sleep) show. Not there: the exploding bed, sleep's statistics (so no phantom), the
advancement, villagers and their beds, pistons, the weather that sleep would clear and the storm
one may sleep through by day.

### Water and lava (`world/fluid.*`, `server/blocks/fluids.cpp`)

A fluid is nothing of its own in the world. A cell of water is the block `water` at one of
sixteen levels, a waterlogged slab is a slab - and what either *holds*, which fluid and how
much of it and whether it is falling, is a `FluidState`, which vanilla works out from the block
state (`BlockState.getFluidState`) and this server reads from a table of that name
(`state::kFluid`: the id of the fluid state, of which there are 37; `fluid::kType`, `kAmount`,
`kFlags` and `kLegacy` say what each is, `kFlowingOf` and `kSourceOf` lead back - all mcgen's,
from the game as it runs). So a flow is block changes and nothing else: a tick works out what a
cell should hold and puts the block that is exactly that (`FluidState.createLegacyBlock`) with
`Game::set_block` - its neighbours hear of it, light follows, the section's fluid count and the
clients are told, as of any block.

What makes it move is the fluids' own tick list (above). A cell of fluid asks for its tick when
it is placed, when a block beside it changes, and when a neighbour takes another shape while
one of the two is a source (`LiquidBlock.onPlace`, `neighborChanged`, `updateShape`: hooks like
any block's, kind `kLiquid`). The tick is `FlowingFluid.tick` (`Game::tick_fluid`). A cell that
flows first becomes what stands around it - one level less than the most beside it; a falling
column, under the fluid; a source, between two sources and over solid ground or a third, if
`water-source-conversion` (a game rule in vanilla, a setting here) allows; or nothing - and if
that changed it, it is ticked again five game ticks on. Then the fluid goes on from the cell:
down, if the block below takes it; else to its sides - all four on flat ground, and only towards
the nearest way down when there is one within four blocks of the cell beside it
(`getSpread`, `getSlopeDistance`). That is all of it: five ticks a block, one level a block,
seven blocks from a source; and with the source gone each cell finds in its turn that nothing
feeds it - the middle last, into which the water beside it flows back until that is gone too.

Where a fluid may go is three questions, and each is a table load:

- *Does the block there give way to a fluid at all* (`FlowingFluid.canHoldAnyFluid`)? In 26.3
  that is a tag, `#washed_away_by_fluids`, and an interface, `LiquidBlockContainer` - here a bit
  a state (`state::kFluidFacts`).
- *Does anything stand between the two cells* (`canPassThroughWall`: of the two collision
  shapes, `Shapes.mergedFaceOccludes`)? Vanilla joins the two faces as voxel shapes when it is
  asked, and keeps the answers for the last two hundred pairs of states. mcgen joins them once:
  the 330 collision shapes have 224 different layers of cells at their six faces, which fall
  into 42 classes that answer alike against every other, and a state names the classes of its
  six faces with one byte (`state::kFlowFaces` into `kFlowFace`; `kFlowCovers` says which two
  classes shut a face between them - built as light's `kOccludes` is). A block whose shape
  depends on where it stands or on its block entity is asked as mcgen asked it: at no offset,
  shut. The unit test holds the table to the method written out over the shapes' grids - every
  pair of shapes, every direction.
- *Does the fluid that is there give way* (`canBeReplacedWith`)? Water does only to what comes
  from above and is not water; lava only to water, and only where it stands at least four
  ninths high in its cell.

The search for a way down remembers the cells it has looked at. Vanilla does so in two hash
maps keyed by a short, made for every spread (`FlowingFluid.SpreadContext`); here it is two
flat arrays on the stack - the search reaches five cells from where it starts, so a square of
eleven holds it. Everything that only reads is in `world/fluid.*`, as functions of the blocks
named after `FlowingFluid`'s methods, so that the test can hold the search to the same search
without its memory, on worlds thrown together at random; what a tick then does to the world is
`server/blocks/fluids.cpp`.

What gives way is washed away: it drops what its loot table gives an empty hand, with no sound
and no particles of a block breaking (`WaterFluid.beforeDestroyingBlock`), and the water's
block takes its place - a torch, a flower, three petals as a stack of three.

Lava is the same algorithm with other numbers (`world::FluidRules`: `LavaFluid`'s answers) -
thirty ticks a block, two levels a block, a way down within two blocks: three blocks from its
source and no further; no source between two sources unless `lava-source-conversion` says so;
in a dimension whose lava is fast (`EnvironmentAttributes.FAST_LAVA`: the nether's type, read
by mcgen into `dimension::Type`) water's numbers but for the ten ticks. What it reaches burns
with a hiss and leaves nothing (level event 1501, which a client turns into the sound and the
smoke). `LavaFluid.getSpreadDelay` - lava that rises in its cell waits four times as long,
three times in four - is ported and decides nothing, here as there: the block that the tick
sets asks for its own tick as it is placed (`LiquidBlock.onPlace`), with the plain delay, and
the tick's second request for the same cell is dropped. (The probe has lava rise and sink
again to see it: vanilla does the same every time, thirty ticks on.)

Where the two meet, it is the lava that answers. A block of lava looks at what is on it and
beside it whenever it is placed or a block beside it changes (`LiquidBlock.shouldSpreadLiquid`:
up, north, south, west, east), and with water there it is obsidian if it was a source and
cobblestone if it flowed - in the tick the water came, before any water has moved; over soul
soil and beside blue ice it is basalt. Lava that flows down onto water makes stone of the
water (`LavaFluid.spreadTo`). Each with the hiss.

A block that holds water by itself - a slab, a fence, a chest (`SimpleWaterloggedBlock`) - is
a source of it where it stands. Its water is ticked when the block's shape is asked (above),
and goes out through whatever the block's own shape leaves open: sideways out of a bottom
slab, downwards as well out of a top slab, nowhere out of a block that fills its cell (the
same table: the block's collision shape is one of the two that are asked). Into such a block a
fluid goes only as a source of water (`canPlaceLiquid`): water that flows stops at a slab, but
where a source would form - between two sources, over solid ground - a dry slab that stands
there is waterlogged instead (`placeLiquid`: `Game::place_liquid`). Which blocks take water at
all is a bit of `state::kFluidFacts` again: those of a ported class, but a double slab, and a
barrier only from a player in creative mode (the three classes that say otherwise than the
interface are known to mcgen by name, and a fourth would stop it); `BlockInfo::wet_stride` is
what `waterlogged` adds to a state. A block of an imported world whose class is not ported
takes no water and gives none.

The sponge (`SpongeBlock.tryAbsorbWater`, `Game::remove_water_around`) is the one block that
takes water away: placed, or with a block changed beside it, it looks through the cells that
hold water around it - breadth first, six steps far, sixty-four cells at most
(`BlockPos.breadthFirstTraversal`: here a queue of 385 and a bitmap of the 13 x 13 x 13 cells
it can reach, on the stack) - empties each as it comes to it (a source and a waterlogged block
by `pickupBlock`, flowing water by setting air), and is a wet sponge if it found any. The
first cell it empties tells the sponge that a block beside it changed, and when the sponge was
just placed nothing holds that back: it looks again before the first look is over, and where
it still has water beside it takes that, turns wet and sounds - and the first look, which goes
on with what is left, sounds once more. A sponge set into the middle of water is heard twice;
vanilla's is.

A fluid's tick waits with its chunk as a block's does, is saved with it, and counts again
from the moment the chunk next ticks blocks. Where the chunks that tick end, water ends a
block short of vanilla's: vanilla's water enters the chunk beyond and waits there, here a
block is set only in chunks that tick.

### Buckets, and the look that aims them (`server/items/buckets.cpp`, `world::clip`)

A bucket is used on no block (`use_item`: the hand, the sequence the client predicted with,
and the way it looks - which the server takes, as vanilla does). Where it goes is the server's
to work out, by a look: `Item.getPlayerPOVHitResult` is `BlockGetter.clip` from the eyes along
`Entity.calculateViewVector` (`Mth.sin`'s table again), as far as the hand reaches.
`world::clip` is that method: the cells of `traverseBlocks`, in each the block's shape and the
fluid's, the nearer of the two, the block of two as near. The shape is the *outline*
(`ClipContext.Block.OUTLINE`: 866 of them, a table by state from the game as it runs) - a
torch stops a look that no body is stopped by - moved where vanilla moves it by where the
block stands (`BlockState.getOffset`: a flower's; the generator holds its copy of that
function to the samples gamedata took of the real one), with the face of
`getInteractionShape` where that is met sooner (the hollow of a cauldron). A fluid stops the
look of an empty bucket if it is a source, and nothing else's.

Then `BucketItem.use` and `emptyContents`, branch for branch: into the block that was met if
that holds water by itself, else against the side that was met; into the place of what gives
way to a fluid (`BlockState.canBeReplaced(Fluid)`: replaceable, or not solid), which breaks
with its drops unless it is a liquid; against the side instead when the player sneaks at what
would take it. An empty bucket takes what the block gives (`BucketPickup.pickupBlock`: a
source whole, a block that holds water its water). What the hand holds afterwards is
`ItemUtils.createFilledResult`: a creative player's is as it was, with a full bucket put into the
inventory only if there is none; anyone else's bucket becomes the other one ("Game modes"). The sounds are vanilla's two: emptying at the block, filling
at the player, neither to the player itself.

Compared with a vanilla 26.3 server by `tools/vanilla/swing_probe.py` - water and lava poured
out beside the player, into a source, taken up again, into the air, with the off hand, a full
bucket appearing in the inventory: the same swings, block changes, sounds and slots, for the
one who does it and the one who watches.

The same look, with collision shapes, is what concrete powder asks on a fast fall
(`FallingBlockEntity.tick`: `ClipContext.Block.COLLIDER`, `Fluid.SOURCE_ONLY`).

The bucket of powder snow is a block's item (`SolidBucketItem`: `BlockItem.place` with the
bucket's own sound, and an empty bucket in the hand afterwards - `Game::place_block`), and an empty
bucket takes the snow up again (`PowderSnowBlock.pickupBlock`, seen to break).

Not there: the buckets of other classes (a mob's, milk); spawn protection
(`Level.mayInteract`); the smoke where water is poured out in a dimension that has none; and,
as everywhere, what a fluid state's shape was *first asked for with* (see "Physics").

### Compared with vanilla

`tools/vanilla/block_probe.py` runs both servers through the same 262 steps - two bots, one
building, one watching from three blocks off, and the console - and compares what each bot is
told: every block change, level event, falling block, primed TNT and dropped item, in the
order it came and by the tick it came in. It starts the servers itself; vanilla gets a new flat world every time.
In the last recordings nothing differs, in any step, for either bot. What that covers:

- **torches**: which form a torch takes by the face that is clicked and where its player looks
  (standing; on a wall; under a block, looking level and looking down), a torch on a torch
  refused; five torches of three kinds around one stone breaking in the order west, east,
  north, south, up when the stone goes, each with its level event and its item;
- **the lamp**: lit in the tick its signal comes, out four game ticks after it went, and not
  out if the signal is back by then - at once, or two ticks later;
- **amethyst**: a cluster and a bud go with the stone they are on; the cluster leaves two
  shards, the bud nothing;
- **commands**: `/setblock ... destroy` and `/fill ... destroy` break like a hand does and take
  the torch on top along; sand set into the air falls; a torch set into the air stays, and
  goes when the block under it is replaced by air; a lamp set beside a block of redstone stays
  dark - the command tells the neighbours, not the block - until something beside it changes;
- **what falls**: the tick the entity appears in and what it says of itself (where it began,
  twice), the tick it lands in - seven after the block under it went for one block's fall, ten
  for two - the block, the transient block, the entity's removal, the block once more a tick
  later; gravel that lands on a torch lying there as an item; two blocks of sand falling as
  two entities and standing as two blocks again; and of a fall of forty blocks what its
  viewers are told on the way: a step every twentieth tick, the velocity with it, a whole
  position once the step no longer fits a packet's sixteen bits;
- **random ticks** (4096 a section, to have them soon): a hole dug into grass is grass at its
  bottom; grass under a stone is dirt; dirt put on grass is grass, and the grass under it
  dirt; copper goes all the way to oxidized; budding amethyst has a full cluster on each of
  five sides, each facing away from it; nylium under a stone is netherrack; and where nothing
  was done nothing happens;
- **stairs**: facing by where their player looks; an outer corner when stairs are put behind
  them, across, and straight again when those go; an inner corner from stairs in front; none
  while stairs beside them run on straight; stairs placed into a corner taking it at once;
  upside down on the upper half of a side, and no corner between halves;
- **slabs**: the half by the face and by the height of the click; the same slab on a bottom
  slab, against the side a top slab hangs on, into a slab's own low side and from below, each
  making one block; a click high on a top slab's side putting another beside it; another kind
  of slab lying on top; a double slab destroyed leaving a stack of two, half a one one;
- **fences, panes, bars, walls**: an arm to a stone and to each other, none between a wooden
  fence and a nether brick one, none between fence and pane; a wall's end, corner and straight
  run with and without a post; tall under a stone and low again; a post under a torch and
  under a wall; a pane and a wall holding each other; all of them letting go of a stone that
  goes, nothing breaking; a block placed against a fence by a click on it;
- **the rest of the shapes**: a lantern hung under a block and stood on the ground, refused
  where nothing holds it, falling with its item when the block it hangs from goes; chains
  along three axes; an end rod on a rod turning round; glazed terracotta facing its player;
  two mushroom blocks losing the skin between them and one keeping it lost; a copper grate;
- **what opens** (section `doors`): a gate by where its player looks, opened, turned round to
  open the other way, low beside a wall, open under a block of redstone and clicked while it is,
  placed beside one; trapdoors on a floor, on both halves of a side, on a stone and under one,
  opened and shut, an iron one that a hand does not open and a signal does; doors hinged by
  the click, by the door beside them, by a wall, opened by either half, under a signal at the
  upper half, refused under a stone, an iron one; the ground dug from under a door, its upper
  half and its lower half broken by a creative player; an oxidized copper door waxed by one
  half and unwaxed by the other, scraped and oxidizing again, a copper door weathering all the
  way with both halves one block whenever a client is told; a door's halves set by the console
  one at a time, alone, in the air, and an upper half of another wood on a lower one; a wet
  trapdoor's water leaving it; and a burst of wind (a bat that was wind charged, killed) opening
  a gate, a trapdoor and a door and leaving an iron door and a gate under a signal as they are;
- **plants of two blocks** (section `tall`): a sunflower on grass and not on stone or under a
  block; tall grass, a large fern, a pitcher plant, tall grass into short grass; a small
  dripleaf on clay and not on grass, facing its player; either half broken by a creative
  player, the ground dug from under one; halves set by the console, upper first; a dripleaf in
  water over soil and the soil taken away; tall seagrass in two sources of water and its upper
  half destroyed;
- **shapes by command**: `/setblock` of a fence between two stones, of stairs beside stairs and
  into a corner, of a pane with arms nobody holds (the properties that were spelled out stay,
  the others are the neighbours' doing), of one set `strict`; `/fill` of a row of walls, and of
  air over it, destroying;
- **copper stairs**, upside down and facing east, weathering to oxidized stairs that are both;
- **a pair of copper chests** weathering: both halves the next block in the same tick;
- **plants**: a poppy on grass and none on stone, a dead bush on sand and none on stone, an
  azalea, a cactus flower on a stone; leaf litter and petals counted up to four by clicks on
  the block and on the ground under it, a fifth refused, a sneaking player's refused; petals
  and litter facing their player; short grass and litter giving way to a stone set into them,
  a poppy and petals not; the ground dug from under a poppy, four petals (one stack of four)
  and a cactus flower; `/setblock` of a poppy in the air and of full wildflowers, destroyed;
- **barrels** by where their player looks - level, up, down - and a smoker and a blast furnace
  facing theirs; `/setblock` of an open barrel and a lit smoker, which stay as they were set;
- **water**, set by the console on a floor of stone: the diamond a source makes, ring by ring
  every fifth tick and a level less each ring; the same water once the source is taken away -
  which cell sinks to which level in which tick, the middle filling again and going last; two
  sources at the ends of a trench making the cell between them a source, and that source
  filling an end that is emptied with water that flows; a hole three blocks off taking all of
  it, the water falling in as a column that does not spread, and spreading from where it
  stands when the hole is filled in; a torch, an end rod and petals washed away, with what
  they drop, while a slab and a fence stand dry; water set five blocks up falling a block
  every five ticks, a pool round where it lands, and the column going from the top;
- **lava**: the same, thirty ticks a ring and two levels less each, three rings and no more;
  lava at its edge rising beside a second source and sinking thirty ticks after that is gone;
  draining when its source goes; a source with water set beside it, and one with water set on
  it, obsidian in that tick; lava that has flowed, cobblestone; a pit of water under a source,
  stone thirty ticks on; lava on soul soil beside blue ice, basalt; each with its level event;
  a torch in its way gone with a hiss and no item;
- **water in blocks**: a wet slab set by the console leaking to its four sides and the water
  draining when a stone takes its place; a wet top slab leaking downwards; stairs between two
  sources waterlogged in the tick a source would have formed there; a wet lantern whose floor
  is taken - gone with its item, its water left and falling into the hole; two wet fences
  filled side by side;
- **the sponge**: set into a diamond of water - which sixty-four cells are gone in that tick,
  the sound of it twice, and how the rest drains; set dry, with water set beside it; set
  beside a wet slab, which is dry then; water set on a wet sponge, which stays and flows;
- **TNT** on five sides of a block of redstone is primed west, east, up, north, south.

What a recording cannot say is said by the unit tests: the tick queue's order against a model
of vanilla's queues, the falling block's path against a recording of vanilla's doubles.

Differences that remain, by decision:

- an entity that a tick makes - a falling block, a primed TNT - is shown by vanilla the moment
  it is made and here with the tick's other entities: after that tick's block changes instead
  of before them, in the same flush;
- level events and sounds leave vanilla when they happen - between two ticks if a packet was
  the cause - and this server at the end of the tick, with everything else;
- the entities of a tick are told about in the order they were made; vanilla walks a hash map
  of them;
- the chunks whose blocks changed in a tick are told in the order of their coordinates;
  vanilla walks a hash set of chunk holders, by identity. (It showed when a recording's spot
  lay across a chunk border: the probe compares each chunk's changes in their own order.)
- which cells the random ticks fall on (see above);
- entities - falling blocks too - tick wherever their chunk ticks, not within the simulation
  distance (see "Physics").

### What it costs

Not measured: no benchmark was written for any of this, by request, so no number is claimed
here. What the layouts are meant to avoid is said where they are described - a hook that is
absent costs a table byte, a chunk with no tick due costs eight bytes of a pass, a section
with nothing to do costs nothing - and `bench` cases for a chain of neighbour updates, the
tick queue under load and the random pass belong with the first claim that any of it is fast.

### What is not there

- **Of the fluids.** A block of an imported world that holds water and is of a class that is not ported (a
  ladder, leaves, a candle) neither takes water nor gives any. Fire: lava's random tick sets fire to what burns around it, and there is no fire - a
  gap with a name (`RANDOM_TICK_GAPS`), so lava lights no block (what falls into it burns: see "Physics"). A block of an imported world that is not placeable here and
  gives way to water (a lever, a rail) goes without a drop: what a block drops is known for
  the blocks that can be placed.
- **Of the plants**: everything that grows or spreads (saplings, crops, stems, mushrooms,
  bamboo, vines, bone meal on anything - so tall seagrass is set by a command and grown by
  nothing, and the pitcher crop is not there), the ones that act
  on who walks into them (the wither rose, sweet berries), eyeblossoms, flower pots; and
  candles, which lie four to a block as petals do but are lit and put out.
- **Of the shapes**: a fence takes no lead (`FenceBlock.useWithoutItem`: nothing is on one, and
  the click passes as it does in vanilla then); a wall under bamboo or pointed dripstone -
  blocks whose collision shape depends on where they stand - reads the shape they have in the
  middle of their cell; and what is not ported is not placed:
  the path, the light block, carved pumpkins, what grows on faces.
- **Of what opens**: no mob opens a door (`DoorBlock.setOpen` with an entity, `isPathfindable`);
  the signal is a block
  of redstone's and nothing else's; and in a packet that names several blocks of one section -
  both halves of a door - the order is this server's, where vanilla's is a hash set's.
- **Game rules.** `advance-time` is a setting of the server.
- **Comparators** (`updateNeighbourForOutputSignal`) and redstone wire's shape updates at a
  distance (`updateIndirectNeighbourShapes`): neither block exists. A signal is still "a block
  of redstone beside me".
- **The scheduled block ticks of an imported world.** A vanilla chunk's `block_ticks` are kept
  with the rest of its tags, unread: sand that vanilla had saved in the middle of its two ticks
  waits for the next change beside it. (Its `fluid_ticks` are read: the fluids are all here, so
  water that was saved in the middle of its flow flows on.)
- **The game time across a restart**: it starts at zero. Delays do not mind; the day will.
- Falling: a falling block's own tag from `/summon` (it is sand); what one that hurts - an anvil, a
  stalactite - is kept as on disk (it comes back as one that hurts nothing).

## Redstone (src/server/redstone/signals.cpp, wire.cpp, diodes.cpp, switches.cpp, detectors.cpp, pistons.cpp, hoppers.cpp, dispensers.cpp, rails.cpp, redstone.hpp)

The rules of the area are `docs/conventions/redstone.md`; this is why it is built so.

**A signal is read from tables.** `BlockState.getSignal(level, pos, direction)` is a virtual call into one of
twenty classes in vanilla; here it is `kSignalRows[kSignalRow[state]]` - a nibble weak and a nibble strong for each
direction - because every class but three answers from its state alone. The generator makes the rows from a rule a
class (`SIGNALS`, gen_game.py), and refuses a placeable block whose class has signal hooks and no rule: a new
version's new source cannot be forgotten. Dust, a comparator and a trapped chest ask the level (`dynamic_signal`).
`SignalGetter`'s methods are ported as they stand, sides in their order and early exits at 15, since "which side
answered" is behaviour wherever the question is "is there any".

**Dust is vanilla's, in vanilla's order.** The default evaluator recomputes a piece from what is around it and, when
its power changes, tells the neighbours of itself and of its six neighbours - 42 calls - in the iteration order of
a `HashSet<BlockPos>`. That order decides which of two pistons on one line extends first, so it is reproduced
(`redstone::wire_update_order`: the hash of `Vec3i`, `HashMap`'s `h ^ h >>> 16`, sixteen buckets, insertion order
inside a bucket) rather than replaced by something tidier; a line that goes dark steps down piece by piece exactly
as vanilla's does. Mods that make dust fast change that order, or the number of intermediate states; this server
does neither. What it leaves out is only the question whose answer cannot have changed: a piece of dust is asked
about ten times for each change on a line, and what it does is a function of the block states around it and of a
comparator's output. A counter moves with every change of either (`signal_serial_`: `Game::set_block`, a
comparator's new output, the start of a run of updates); a piece that was asked and had nothing to do is remembered
with the count (`wire_memo_`, 256 places), and asked again at the same count it is skipped. The update is still
queued and still runs in its place. `dev` builds evaluate anyway and stop on a different answer, so the whole test
suite and every probe check it.

**Pistons** are `PistonBaseBlock` and `PistonStructureResolver` line for line, including the block event that does
the moving (`run_block_events` loops as `ServerLevel.runBlockEvents`: an event added by an event runs in the same
tick) and the `HashMap` order blocks are taken away in. A block on its way is a `MovingPiston` entry; clients
animate it from the block event, and are sent every block again when it lands. `Game::supports_rigid` answers "does
this hold a rail" for a block on its way as `PistonMovingBlockEntity.getCollisionShape` would - found by the probe:
a rail pushed together with the stone under it stays.

**Hoppers, droppers, the crafter** keep their stacks in `Chest` entries, so everything a chest can do with a tag,
a name, a lock and a loot table they can. `Dimension::block_entity` was a scan of the chunk's list; a field of
hoppers asks it twice a hopper a tick, so a chunk with 24 or more block entities gets an open-addressing table of
indices (4096 idle hoppers in one chunk: 10.0 ms a tick by the scan, 0.66 by the table - and 0.5 once a hopper stopped
looking itself up before it knew there was something to take).

**What it costs**, against the vanilla server on the same machine (`tools/vanilla/redstone_perf.py`: the same
commands build the same contraptions on both, a bot stands by and is told every block change, `/tick sprint` times
the ticks; a case's number is its tick less the empty world's; i5-9300H, release build, vanilla 26.3 on
OpenJDK 25 with a warmed JIT; a laptop's numbers, good to about a tenth):

| case | what runs | vanilla, ms a tick | ours, ms a tick | |
|---|---|---|---|---|
| nothing | an empty flat world, one player | 0.129 | 0.0012 | |
| clocks | 115 pairs of observers that look at each other | 0.191 | 0.034 | 6x |
| dust | the same, each observer driving a line of 15 dust (3450 pieces, on and off every 2 ticks) | 35.6 | 6.45 | 6x |
| pistons | the same, each observer driving a sticky piston with a stone (230 pistons) | 2.20 | 0.45 | 5x |
| hoppers | 460 pairs of hoppers passing a stack back and forth | 0.168 | 0.071 | 2x |
| idle | 4096 empty hoppers in one chunk | 0.80 | 0.50 | 2x |

Both servers were told of the same number of block changes a tick in every case (1297 and 1253 for dust, the
difference being the ticks either ran at its own pace between two sprints). Dust without the memory of what was
asked: 8.0 ms where it is 4.9 with it (92 rows), the same blocks changing. The dust case is vanilla's worst - a line
going dark is quadratic in its length - and stays quadratic here: it is the same work, done faster. Where the time
goes now is the update engine itself (a third: 42 calls a change, most to blocks that have nothing to hear) and
`get_signal`.

**Not exact, and known**: block entities tick by kind (furnaces, then hoppers, crafters, moving blocks), not in
vanilla's one list by age - two different kinds that act on each other in the same tick may do so in the other
order; a block on a piston's way has no shape for entities.

## Physics (src/phys/, src/world/collide.*, src/server/entities/physics.cpp)

What moves by itself - an item, a primed TNT, a living thing nobody steers - moves as on a
vanilla server, and "as" is meant to the last bit of every coordinate. Not for its own sake: a
client simulates items and TNT too and is corrected by what the server says, a farm is built
around where things land, and a position that is one bit off is a different block two hundred
ticks later.

### A port, and a recording to hold it to

`src/phys` and `src/world/collide.*` are vanilla's code read from the jar and written down
again, method for method:

- `Entity.move`: the cobweb's multiplier, `Entity.collide`, the rule for when the position is
  taken (`movementLength > 1e-7 || delta^2 - movement^2 < 1e-7` - a move that is stopped within a
  hair of nothing is dropped whole), which sides it hit (`Mth.equal`: 1e-5), the ground and the
  block stood on (`checkSupportingBlock`, with its look back at where the entity came from),
  the fall, `restituteMovementAfterCollisions` (a slime block, `#suppresses_bounce`, four fifths
  for what is not alive), `getBlockSpeedFactor`;
- `Entity.collide` with the step up (`collectCandidateStepUpHeights`), over `BlockCollisions` in
  its cursor's order - the box grown by 1e-7 and one more cell, the cells on its faces only for
  shapes that reach out of their block, a whole block met by `AABB.intersects` and any other
  shape by `Shapes.joinIsNotEmpty` with its index mergers - and `Shapes.collide` /
  `VoxelShape.collideX` over a shape's grid of cells; `Shapes.create`, which turns an entity's
  box into a grid of eighths when its corners lie on them;
- `ItemEntity.tick` (it moves only every fourth tick once it lies), `PrimedTnt.tick`,
  `LivingEntity.aiStep` and `travelInAir` with no input, `Entity.push` and `pushEntities`;
- `applyEffectsFromBlocks`: the blocks a box passes through
  (`BlockGetter.forEachBlockIntersectedBetween`), and what three of them do - a cobweb, the side
  of a honey block, the top of a slime block - and the two fluids;
- in a fluid ("In water and lava" below): `Entity.updateFluidInteraction` over 26.x's
  `EntityFluidInteraction`, `FlowingFluid.getFlow`, `ItemEntity.setFluidMovement`,
  `LivingEntity.travelInWater` and `travelInLava`, the fire of `Entity.baseTick`.

Reading is not proof, so there is a recording. `tools/vanilla/physics_probe.py record` starts
the vanilla server, freezes it (`/tick freeze`), builds a small fixture per scenario, summons
entities with exact positions and velocities, steps the game a tick at a time and reads every
entity back with `/data get`: positions, velocities, the fall distance, on-ground, printed as
the shortest decimals that name those doubles. 341 scenarios, 18 741 states: drops and throws
onto every kind of ground, walls, seams between blocks, ties between two blocks as near, tiny
velocities around each threshold, some 36 collision shapes stood on and run into, slime, honey,
cobwebs, soul sand, ice, steps up, blocks that change under an entity, pigs pushing each
other, the void - and "courses" of random obstacles. `tests/unit/physics_test.cpp` builds the
same blocks at the same coordinates, runs the same ticks and compares bits. All of them match.
(What a recording cannot show is the sign of a zero - NBT stores `-0.0` as `0.0` - and what
happens inside a tick.)

Two more recordings were made beside the first, each when its subject was ported: 16 scenarios
of falling blocks, and 60 of what is in water and lava and on fire (`physics_fluids.bin`, 4 600
states, which carry `Fire` and an item's `Health` as well). A fixture of fluid has to be the
fluid as it stands when it has run out - sources in walls, or every level of a channel written
out - because the game ticks while it is recorded and the unit test builds the blocks once: so
`record` lets the game run a hundred ticks before it summons anything, and stops if the bot is
told of a block of such a plot changing (the first try at "water over soul sand" did: it was a
bubble column a moment later).

The tables it needs come from the jar too (`tools/mcgen/gen_physics.py`): a byte per block
state (what kind of collision shape, whether it reaches out of its block, which of 13
"materials" - friction, speed and jump factor, bounce, what it does to an entity), and 210
collision shapes as the grids of cells vanilla holds them as - each shape's own coordinates and
cells, written out by the extractor (`VoxelShape.getCoords`; of the 183 shapes of several boxes,
42 have lines no box ends on: a piston's head, a straw bed). The generator stops rather than guess: at a placeable
block whose shape depends on who asks, at a block hook that acts on entities and is not
ported, at a living entity class that declares a movement method the port was not written
against - in the air or in a fluid - at a new answer to `getMoveSimulationType`, at a block
that holds a fluid and is not the whole of its cell to what is inside it.

### Shortcuts are tested against the long way

Vanilla's way is general: every query walks every cell of a grown box and builds a shape for
each. `world::collide` keeps a literal port of that (`world::slow`) and a fast one beside it,
and a test throws 300 000 random boxes at a cluttered patch of world through both. The fast one

- asks the sections first (`Dimension::holds`: a mask per chunk of which sections hold
  anything, hold a shape that reaches out of its cell, a block that acts on entities, one that
  breaks a fall). Nothing but air around: nothing is read. No tall shape around: the cells
  beside the box are not read - at most 8 cells instead of 56 for an item. An entity's tick asks once,
  for all of its queries - but not for what the blocks do to it along a way of 64 blocks or more: a
  client may say that it stands at the other end of the world, and the chunks between are as many as
  it likes. The legs of such a way are walked unasked, and end after sixteen blocks
  (`Entity.checkInsideBlocks`);
- compares a shape of one box with the entity's box in closed form (`cells_meet`: the index
  mergers of `joinIsNotEmpty` for two lists of two, written out) and sweeps against it without
  the grid (`collide_cell`).

### At rest

Nearly everything in a world lies still. In vanilla that is not free: an item at rest checks
every tick whether it is inside a block and tries the ground every fourth, a mob that stands
runs `travel` every tick. But what lies still does the same thing every tick, exactly:

- a living entity at rest is a fixed point - a tick leaves every bit of it as it was;
- an item at rest goes round in four ticks: its fall grows by 0.04 three times, the fourth tick
  the ground stops it, and what is left of its sideways velocity (under 1e-7, which moves
  nothing) shrinks by the ground's friction.

So an entity found at rest is not ticked in full (`Game::sleep`): a living one is passed by -
the tick list carries a bit for it, nothing is looked up - and an item gets
`phys::item_rest_tick`, which is its velocity and nothing else. Whether an item is at rest is
not reasoned out from blocks: `phys::item_rests` takes its next four ticks on a copy and
compares each with what `item_rest_tick` would have done. For a living entity it is a
comparison of before and after.

Whatever a tick at rest would have read wakes the entity when it changes: a block set within
reach (`Game::set_block` -> `wake_near`; `phys::block_in_reach` is the cells such a tick reads,
and their neighbours), a push, a teleport, a living thing put where it stands, a player in its
box, its chunk that ticks no more. Then it is ticked in full again from the state it has - which is the state the full ticks
would have left, so nothing can be seen of the difference. Two tests hold that: the vanilla
recording replayed with rest, and 260 things thrown into a patch of world that changes every
third tick, each ticked both ways in lockstep for 900 ticks and compared to the bit.

One thing of vanilla's shows here: an item at rest loses 0.12 of velocity in the tick the
ground stops it, which is "more than a tenth" to `ItemEntity.tick`, so it sets `needsSync`
every fourth tick for as long as it lies - and three in four lying items (by where in that
round their 20-tick update falls) are sent as a velocity twice a second. That is kept; a
client would not notice it missing, but it is what a vanilla server sends
(`physics_probe.py wire`: of four items put down a tick apart, one is told a fall of 0.04 and
then none, over and over, the next two 0.08 and 0.12, the fourth nothing at all - and the
same four patterns come out of this server).

### In water and lava

Every tick an entity looks at the fluids around it (`phys::update_fluids`:
`Entity.updateFluidInteraction`). The cells its box is in - a thousandth less on every side -
are asked for their fluid; of water and of lava it keeps how high each stands over its feet,
and whether it is in water at all, which ends its fall. Then a current carries it: every cell
says which way its fluid runs (`world::fluid_flow`, `FlowingFluid.getFlow`: towards where there
is less of it, a block down past the edge of what does not hold it up, straight down beside a
wall when it falls), the answers are added up, and the entity gets a push of a fixed size
along the sum - 0.014 a tick in water, a sixth of that in lava, 0.0045 at the least for what
lies still. Two things about it are in vanilla's order because the order is the result: the
cells are walked x, then y, then z, and a current counts for less while the entity is less
than 0.4 deep *as far as the walk has found by then*.

Who looks when is the entity's class, and is copied: an item looks twice a tick, before it
moves and after (so a current pushes it twice, and it is told to its viewers every tick it is
in a fluid); what lives looks in its base tick and, if that did not find it in water, once more
inside its move; a primed TNT looks last, has no base tick, and so is never "in lava" (which
is "not its first tick, and lava about"); a falling block never looks. What follows from the
look: an item more than a tenth deep floats up instead of falling (`ItemEntity.setFluidMovement`),
what lives travels by `travelInWater` or `travelInLava` - sinks by a sixteenth of gravity,
keeps four fifths of its speed sideways, and is lifted out against a bank (`jumpOutOfFluid`).
Four classes have a say of their own, read from the jar into a table by type
(`gen_physics.py`): what a current does not carry, the axolotl's, frog's and nautilus's
`travelInWater`, the polar bear's and skeleton horse's `getWaterSlowDown`, a breeze's
threshold. And one thing that is no brain though it lives in one: a mob's `MoveControl` adds
to its velocity every tick whatever the mob wants - a frog and a nautilus float up by 0.005
in water, a drowned sinks by 0.008 off the ground, in the air too. The recording showed it
(five scenarios differed by exactly that), so it is a number of the type.

A section without fluid costs none of this: `Chunk::fluid_sections` is kept exact
(`Section::fluids`, vanilla's `hasFluid` - which is what vanilla asks first as well), it is
one more bit of `Dimension::holds`, and a tick that finds it clear reads no cell.

**Fire** is a number of the body (`Body::fire_ticks`, `Entity.remainingFireTicks`). The blocks
an entity passes are asked for their fluid as well as for themselves (`Entity.checkInsideBlocks`):
lava lights it for fifteen seconds and hurts it, water puts it out - collected step by step as
`InsideBlockEffectApplier` does, lava before water within a step. `phys` only says so: what
has health is the game's business, and only an item has any (`Game::tick_item`: five points,
four for each cell of lava, one for each second it burns - an item in lava is gone in its
second tick there, to the tick vanilla's is, unless its stack is of what does not burn).
Everything else burns and lives: the flag its viewers see is set as `Entity.baseTick` sets it,
`Fire` is saved with the rest of what a tag said, and nothing takes damage.

A **player** is moved by its client, but whether it swims is the server's to say
(`Game::update_swimming`: `Entity.updateSwimming`, `Player.updatePlayerPose`): one that sprints
with its eyes under water - as of its last tick's look - swims, the flag and the pose that
others are shown, for as long as it sprints in water; never while it flies.

What a client is told of all that was compared with a vanilla server: an item in a pool, in a
channel, in lava - every move, in order (`block_probe.py`, section `afloat`) - and a player
sprinting in a tank of water (`entity_probe.py`: the same `set_entity_data`, byte for byte).

### What clients are told

The entity tracker was already `ServerEntity`; physics gives it what it reads: `needsSync`
(a push, an item's change of velocity), `syncPosition` (a bounce brings the next update
forward), exact positions for a primed TNT that touches a block and for an item that lies
against one (`isFullPrecisionEncodingRequired`). A teleport of something a client moves by
itself goes out at once (`teleport_entity`, `Entity.sendTeleportTransitionToPlayers`).

### What it costs

`bench physics` (i5-9300H, `release`): 10 000 entities on a 128 x 128 block patch, nanoseconds
per entity per tick, by what the entity is doing. "Clutter" is a slab, a stair, a carpet, a
chest or a block on every fourth column; "fences" adds fences and walls to that, so that every
query has to look at the cells beside its box.

| | flat ground | clutter | clutter + fences |
|---|---|---|---|
| an item falling through open air | 61 | 62 | 67 |
| an item thrown: through the air, onto the ground, to a stop | 204 | 289 | 827 |
| an item lying still, ticked in full | 135 | 185 | 574 |
| ...at rest, as the server ticks it | 4.3 | 4.5 | 4.3 |
| a primed TNT on the ground | 321 | 461 | 1209 |
| a mob (a cow's size) falling | 78 | 83 | 72 |
| ...walking into whatever is there, stepping up | 433 | 969 | 2123 |
| ...standing, ticked in full | 375 | 505 | 1215 |
| ...at rest, as the server ticks it | 0 | 0 | 0 |

What the numbers say: the blocks decide. Open air costs a mask per chunk and no block read;
on the ground a tick reads a dozen cells and builds a box for each that is not air; a fence
within a section makes every query of that section read some fifty cells instead of eight,
and that is three to four times the tick. What lies still costs nothing to speak of, which is
what a world mostly holds.

**Against vanilla.** `tools/vanilla/physics_probe.py perf` puts 10 000 entities into a vanilla
26.3 server - far from its one player, in force-loaded chunks, 1.5 blocks apart - runs the
game flat out (`/tick sprint`) and takes the time of a tick without them (1.3 ms) off the
time with them. Same machine, nothing else running but for the last row (see the note):

| 10 000 of them | a vanilla tick | per entity | here, per entity | vanilla / here |
|---|---|---|---|---|
| items lying still | 60 ms | 5.9 us | 4.3 ns at rest (135 ns ticked in full) | 1361x |
| items falling through open air | 120 ms | 11.9 us | 61 ns | 196x |
| armor stands standing | 142 ms | 14.1 us | 0 at rest (319 ns ticked in full) | 44x even ticked in full |
| armor stands falling | 137 ms | 13.5 us | 77 ns | 176x |
| primed TNT on the ground | 117 ms | 11.6 us | 321 ns | 36x |

(A vanilla server cannot hold 20 ticks a second with ten thousand items lying about on this
machine: 60 ms a tick. During the TNT row a game client was started on the machine; its other
runs were 103 and 125 ms.)

The two columns do not measure the same thing, and both ways of reading them are worth
saying. Vanilla's is everything those entities add to its tick: the entity's own tick - which
is the physics, but also its checks for fluids, fire and portals and, for an item, a look for
neighbours to merge with - the tracker's `sendChanges`, and the bookkeeping of entity sections.
And a good part of it, going by where thread dumps found the server (two of four taken during
the TNT row), is one thing: every `move` of every
entity asks for the entities it could collide with (boats, shulkers), which walks every entity
of the sections around - 114 of them a section in this layout. Where entities are fewer to
the block, vanilla is that much faster; here nobody is asked until such entities
exist, and then the ones to ask about are those few, in a grid of their own
(`Game::wall_grid_`, docs/conventions/physics.md: "Who is a wall").

Ours is the physics alone. For the whole tick, `tests/integration/run.py -k ten_thousand
--slow` does on a running server what the probe does on vanilla - the same layout: 150 bots
each walk a row and drop a stone every block and a half, and leave; then 10 000 armor stands
are summoned among them:

| nobody online | a tick | of it: the entities' ticks | the entity tracker |
|---|---|---|---|
| 10 200 items lying still | 1.3 ms | 0.39 ms | 0.93 ms |
| ...and 10 000 armor stands | 2.2 ms | 0.46 ms | 1.76 ms |

That is where vanilla takes 60 ms, and it is the slow end of what this machine gives: a server
that sleeps 49 ms out of every 50 starts each tick on a core that has cooled down and clocked
down, and the same passes in a loop are several times faster (the first table's 4 ns an item
against 38 here; two earlier runs of the scenario, with the bots' Python still warm on the
other cores, took 0.7 and 0.8 ms a tick). Two things to know about what is left:

- With nobody watching, most of it is the entity tracker, which asks every entity every tick
  whether it has something to say (`ServerEntity.sendChanges` does, and an item at rest has,
  twice a second). That is the next thing to look at, and it is not physics.
- Items in a pile cost more than items apart: every 40th tick of its life an item looks for
  others to merge with, and the look is as long as the pile. With each bot dropping 68
  different items on one spot instead, the entities' ticks were 57 ns an item. Vanilla's look
  is as long.

The state a tick at rest reads is 32 bytes an item in an array of its own (`Game::ItemSleep`),
not the 200 of everything an entity keeps about how it moves: the first version read the
latter, and one cache miss an item was two thirds of the pass.


### Compared with vanilla, and what is not there

- In a fluid: a mob without a mind sinks. On a vanilla server most of them float - a `FloatGoal`, which is a
  jump as chance has it, so a mind - and here they walk on the bottom. The turtle, whose `MoveControl`
  gives it a speed of its own in water and out of it (it cannot be made to stand still
  on a vanilla server, so there is nothing to record), is among those that are not moved.
  What is heard: the splash of what goes into water,
  the hiss of a fire going out, an item burning up in lava - each compared with vanilla's
  (`block_probe.py`, `afloat`). A player's splash and strokes are as loud as the velocity of its own body here
  ("A player's body"). Particles: none anywhere.
- A fall that is faster than a block a tick looks ahead for what breaks it, and water does
  (`ClipContext.Fluid.WATER`). Vanilla keeps the shape of each fluid state as it was first
  asked for (`FlowingFluid.getShape`, a map by state): whether a cell under more water counts
  as full there depends on what an earlier fall happened to ask. Here it is what the cell is.
- A mind for most types (`docs/status.md`, Mobs). `living_tick` is `LivingEntity.travel` with no input: a mob without
  one falls, slides, steps where it is pushed, and stands. The classes that move in a way of their own - what flies,
  swims, hangs, climbs or flops (`gen_physics.OWN_MOVEMENT`) - are not moved at all.
- What a tick takes of what lives - a fall, a wall, its breath, fire, lava, the void - is the
  game's, by what `phys` says of the tick: "Health and damage".
- A player is moved by its client. It and the mobs it walks into push each other: what it gets is a
  velocity, which its viewers are told ("A player's body"). Players do not push each other here.
  Vanilla has them do so every tick, and tells whoever sees them each new velocity: a crowd that
  stands in itself would pay a look at the grid, a travel and a packet a viewer for each of them.
- With several neighbours at once, `pushEntities` adds their pushes in the order of our grid's
  cells, vanilla in the order of its entity sections: the sum may differ in its last bit.
- A living entity that bounces is sent as one step of its path, not two.
- The world border, climbing. (What a
  piston moves and a shulker box's lid are shapes that are asked for - `Dimension::moving_shape` - and
  what they push is pushed by `Game::move_entity`: "Redstone", docs/conventions/redstone.md.)
  Pointed dripstone, whose shape is offset by where it stands, has none.
- Powder snow is a block to who it is one to (`world::Who`, which every collision query of an
  entity is handed: `PowderSnowBlock.getCollisionShape` over `CollisionContext.of(entity)`): the
  lower nine tenths of it to what has fallen more than two and a half blocks - which lands on
  that, has not fallen any more, and sinks in from the next tick on - a whole block to a falling
  block, and to what walks on it (`#powder_snow_walkable_mobs`, leather boots) while its feet are
  above it. To everything else, nothing: it sinks in, held (19 scenarios recorded,
  `physics_snow.bin`). One that walks on it and is in it climbs out on a vanilla server - a goal,
  `ClimbOnTopOfPowderSnowGoal`: a brain - and stays in here. A player's client collides for it.

## Health and damage (src/entity/damage.hpp, src/server/entities/damage.cpp, tools/mcgen/gen_damage.py)

What lives has health, and everything that takes of it goes one way. This is vanilla 26.3's
`LivingEntity.hurtServer` with `Player`'s and `ServerPlayer`'s in front of it - with what a
shield takes and what armor and its enchantments keep off ("Combat", below), and with what an
effect keeps off, the hits it has in store and the totem in its hand ("Mob effects").

### One way down (`Game::hurt`)

`Game::hurt(row, source, amount)` is the only thing that lowers a health. A `DamageSource` is a
damage type (the jar's `damage_type/*.json`, as `gen::damage::kTypes`: message id, effects,
exhaustion, and a bit a tag for every damage type tag), who it is put down to and what hit - as
entity slots - and a place, where it came from one. In vanilla's order:

- what is not alive: an item has five points (`ItemEntity.hurtServer`), an armor stand breaks
  as `ArmorStand.hurtServer` has it, anything else takes nothing;
- `Entity.isInvulnerableToBase` (`Invulnerable` unless the type is `#bypasses_invulnerability`
  or a creative player did it; fire to what is fire immune; a fall to `#fall_damage_immune`),
  and of a player: abilities that say invulnerable, and a client that has not loaded its level
  (`hasClientLoaded`: sixty ticks after it appears or `player_loaded`, and never while dead);
- of a player, what the difficulty makes of the hit (`Player.hurtServer`: `hit::by_difficulty`, in float
  and in vanilla's order, of what `Game::scales_with_difficulty` says scales) - and a hit that is
  nothing then, as all of those are in a peaceful world, is none. Everything below - what is held up,
  the cooldown, the armor and its wear - sees what came of it. A cause that is gone is nobody, as a
  removed owner is null in vanilla; one that lies dying is still behind its hit;
- the cooldown, as pure arithmetic over what `LivingEntity` keeps about its hits
  (`entity::Vitals`, `entity::take_hit`): twenty ticks, in the first ten of which a hit no
  harder than the last is nothing and a harder one takes the difference, telling nobody;
- `actuallyHurt`: what armor and the enchantments of what is worn leave of it ("Combat"), off the
  health, and a player's `CombatTracker` (below);
- a full hit is told: `damage_event` to who sees it and to itself, its velocity unless the type
  is `#no_impact` (`Entity.markHurt`), the push away from where it came (`dealDefaultKnockback`,
  less its `knockback_resistance`; `hurt_animation` to a player), and the sound - a mob's
  `getHurtSound` or `getDeathSound` at the pitch its class draws, a player's by the damage type's
  `effects`, to everyone but the player itself;
- at no health: `die`.

What vanilla asks of a damage type's tags is asked of the tags. `gen_damage.py` reads the sounds
off the classes (`getHurtSound`: a `getstatic SoundEvents.X; areturn`, or by hand where a class
computes one) and stops at a class that answers a question of this section in a way it has no
word for.

### Dying, and coming back

A mob (`LivingEntity.die`, `tickDeath`): entity event 3, the pose, and twenty ticks of dying in
which no selector finds it (`isAlive`), nothing pushes it and nothing hurts it; then event 60 and
it is removed.

What it leaves lies where it died the moment it dies (`dropAllDeathLoot`, inside `die`). First what
its type's loot table gives (`dropFromLootTable`, `Game::drop_death_loot`): the jar's tables of
entities are compiled by the compiler of the tables of blocks (`gen_mining.LootCompiler`, "Mining")
and run by the same evaluator, which for them became `LootPool.addRandomItem` in full - every
entry expanded in order, each condition drawing where vanilla's draws, then one draw by weight if
more than one is left - with tables in tables (a sheep's wool, a guardian's fish), the items of a
tag as entries (a creeper's disc), and each stack through its entry's functions, its pool's and
its table's as it is made. A table asks about three entities - the one that died, who did it
(`DamageSource.getEntity`), what hit (`getDirectEntity`) - as `loot::Who`: a type, whether it
burns, what it holds; about the damage type's tags; and whether a player's hit is remembered
(`lastHurtByPlayerMemoryTime`: `killed_by_player`). Looting and fire aspect are read off the main
hand of who killed it. An `ItemStack` whose count is below one counts as none
(`ItemStack.getCount`), which is why looting can make a coal of a wither skeleton's "minus one".
Then what it holds and wears (`Mob.dropCustomDeathLoot`): each slot by the default chance, more
for a player's looting, worn down by two draws - if a player did it. `tests/unit/loot_test.cpp`
runs the tables with their draws written down.

A player (`ServerPlayer.die`): its death message - `CombatTracker.getDeathMessage` over the hits
it took since its fight began: the killing hit's type, who and what did it, a named item in a
hand, the kill credit (`getKillCredit`: the player whose hit it still remembers, in whichever
dimension that one is by now, or else what hurt it last), and for a fall where it fell from
(`FallLocation`: what it last climbed, water, or nowhere) and who knocked it off - goes to
its own client (`player_combat_kill`, the death screen) and to everyone; what it carried falls
(`Inventory.dropAll`; a spectator keeps its own); event 3; and after twenty ticks it is out of
the level (`flag::kGone`: `Tracker::vanish`, nobody sees it and it sees nobody, it is in no grid).
Nothing its client sends acts until `client_command` asks for it back. `Game::respawn` is
`PlayerList.respawn`: the same entity id, the attributes with their bases and no modifiers
(`AttributeMap.assignBaseValues`), full health, the world's spawn, and the packets in vanilla's
order - abilities before `respawn`, then the position, the spawn, the clocks, game event 13, the
tick state, the permission level, the inventory - after which the tracker and the chunk view
begin for it as for one that joins (`restart_view`). `set_health` follows with its next tick.

### What a tick takes (`Game::tick_health`)

`src/phys` hurts nothing. A tick of it says what happened to a body - `Body::hurts` (its head is
in a wall, its eyes are in water, it is below the world, it stands on magma, it is in a cactus or
moved in a berry bush), `landed` (on which block, from how far), `burned`, `lava_hurts`, `freezes`,
`melted` - and the game takes that in the order vanilla's tick deals it out, which is what decides
which hit the cooldown lets through: `Entity.baseTick` (the fire it is on, the void),
`LivingEntity.baseTick` (a wall, its breath, then the counters of its hits and its death), `aiStep`
(the fall, the floor, the blocks it is in, lava, frost), `pushEntities` (cramming). A recording
confirms it: a hit of the base tick reads `HurtTime` 9 in the same tick, one of `aiStep` 10.

What hurts is in the tables for every block, placeable or not - the generator puts a cactus where
no command can: `Material::fall` (`Block.fallOn`: hay and honey a fifth, slime none, a bed's
`fallDistanceReduction`, a stalagmite's tip), `kHotFloor`, `Material::inside`, and
`BlockState.isSuffocating` as a bit a state.

- A fall: `LivingEntity.calculateFallDamage` (`entity::fall_damage`), the thud of its kind, the
  sound of the block (`BlockInfo::fall_sound`), then the hit.
- Breath (`Game::breathe`): `Air` is kept with what a tag says of an entity (`Cold::air`, a
  sentinel for "all it can have": nearly every entity) and told to the entity's own client and to
  who looks through it, nobody else - the one reader a client has for it is the bubbles of the
  player it shows, and a mob under water would cost a packet a tick a viewer.
- Frost (`Game::tick_frost`): powder snow's effects are effects of a *step* of the entity's way
  (`InsideBlockEffectType`, in its order: FREEZE, LAVA_IGNITE, EXTINGUISH - with the block gone
  first if what is in it burns). Which block an entity's feet are "in" (`Entity.getInBlockState`)
  is kept from the tick's first asking only while the entity stays in that block (`setPosRaw`
  forgets it with the block position): it is the block its feet are in when the snow asks.
- An entity that something hurts, that holds its breath or has frost on it is not at rest: a
  tick that is skipped must be one that changes nothing.

`tests/unit/physics_test.cpp` replays a recording of its own (`physics_hurt.bin`: health, air and
flinch after every tick of 35 scenarios on a vanilla server) with a mirror of `tick_health` over
the same arithmetic. In a recording an entity is gone from the tick it dies in: no selector finds
the dying.

### A player's body

A player is moved by its client. Vanilla 26.x also lets every player's body travel by itself each
tick (`Player.getMoveSimulationType`, `LivingEntity.travel` with no input) and then puts it back
where the client had it (`ServerGamePacketListenerImpl.tickPlayer`); what stays of that is a
velocity of the server's own. So does this server (`phys::player_tick`), by the physics a mob
travels by - walls, ice, slime, fluids, ladders, cobwebs - and, for one that glides or flies, by
the formulas of those. The velocity is the entity table's, as anybody's is, and there is one:

- a hit, a push, a blast, a piston and a geyser change it, and it dies away from there: a second
  hit halves what is left of the first. A player is told what the tracker finds in the next tick
  (`Game::mark_hurt`), so what threw it among the entities has been through one travel by then - 0.4
  up is told as 0.3136, 2.475 along the grass as 1.351 -, and what did so between two ticks, in a
  packet or a command, has not;
- a packet that goes up from the ground is a jump (`phys::player_moved`): 0.42 up, told to whoever
  sees it. Whether it stood is a flag of the server's own body, so a second one before that is down
  again is none, and costs nothing;
- who stands or walks on the flat has a tick of gravity for all its velocity, which ends on the block
  under it: that travel is a handful of compares, and asks nothing of the world. Where its client says
  it stands and there is no block, it falls - as far as a shulker or a boat, if one is there
  (`World::walls_in`);
- who sneaks is thrown over no edge (`Player.maybeBackOffFromEdge`: a part of `phys::move`), and who
  glides goes on through a vine, and no further than a ladder, the ground, or the end of its wings;
- that it glides is a flag of the entity's (`shared_flag::kFallFlying`), and its own client goes by it like anybody else's: it
  begins a glide by itself and never ends one, not on the ground either. So the server says when it is over - to one that asked
  for it where it may not too, though nothing has changed here. The others see it lie in the air (`Game::update_pose`: it is
  0.6 high then, to a blow and to a ceiling as well) and are told its velocity with every update of it (`Tracker::send_changes`):
  by that a client draws where it leans to and how wide its wings are. The sound of it is its own client's;
- what it glides with wears by a point every twentieth tick (`OwnWay::glided`: `LivingEntity.fallFlyTicks`), and what stops that
  travel hurts by how much of its speed it took (`OwnWay::wall`: `handleFallFlyingCollisions`) - of the travel here and not of
  its client's way, as in vanilla: a rocket it holds on to adds to this very velocity (`server/entities/fireworks.cpp`);
- no axis of it goes faster than 63 blocks a tick, and what is no number is nought
  (`phys::kFastest`): a client can heap up jumps between two ticks, and a way is paid for by the block.

What else vanilla takes from that travel is taken by rule (`Game::on_move`, `Game::tick_player_body`,
`phys::player_moved`, `phys::player_tick`):

- a fall is its packets' (`handleMovePlayer` -> `doCheckFallDamage`: down is further, up is over,
  "on the ground" ends it - in a packet that names no place too), and is over on something to
  climb (`handleOnClimbable`), in water, in a cobweb, half as long in lava;
- its own tick, which is a loop of the server and goes on while the game is frozen, is the base
  ticks and `applyEffectsFromBlocks` over the legs its packets made;
- the ground is where the client says, to everything but that velocity and the steps that are heard;
- its pose is asked where its client has it (`Game::update_pose`). **Vanilla asks behind that travel**, where the body has fallen to,
  before it is put back (`Player.tick`): who is in a block with room under it - put there by a command, or off its mount - lies there
  or crouches some ticks later, to whoever sees it and to its own client, and here does not (`ride_probe.py`: "a stone over it");
- its tick ends with it where it began (`tickPlayer`: `absSnapTo(firstGoodX, ...)`; `Player::first_good`),
  or where a command, a portal or a pearl has put it since, which tell the connection so
  (`Game::reset_position`). A chorus fruit does not, nor does whoever rises from its bed in its own tick:
  that one's client is told where it is to be, and it is there when it has answered (`Player::awaited`,
  `Game::go_back`).

The connection asks one thing of that travel: what the last move of the body ended on
(`Entity.verticalCollisionBelow`, kept in its `phys::Body`). A client that says it stands where that was
nothing is told once more what is under the four corners of its box, and what the block entities there
show, every two hundred ticks at most (`Game::send_support_blocks`: `forceSendPlayerSupportBlocks`) - so
that a block which is there for it alone goes. (Whoever lands says so in a packet, and its body, which
falls by itself, need not have come down by then: now and then that is sent to a player who stands on the
ground it sees, as on a vanilla server.)

Left out: a teleport told again to a client that has not answered it for twenty ticks (`updateAwaitingTeleport`);
the sync of one that bounces (`Entity.syncPosition`); what it picks up from where that travel had taken it,
which is from where its client has it here.

### Compared with vanilla

`tools/vanilla/command_probe.py`, sections `damage` and `death`: every packet that a hit, a death
and a return bring to the one it happens to and to one who watches. They are the same, but for:

- which of a loot table's draws come up: vanilla draws them from a sequence by the world's seed and
  the table's name (`RandomSequences`), here they are the game's. And an item a death made is
  shown at once there, here with the tick's other entities - a row that moves a step, at times;
- in which step the blocks under a player are told again (`forceSendPlayerSupportBlocks`): it is two hundred
  loops at the least since they were told last, and each server has had loops of its own;
- the saturation a client is told, in these two sections: a peaceful world - the one the other
  sections are played in - adds a point of it every twentieth tick a player has had, which is as
  many as each server took. (Hunger has sections of its own: "Hunger and eating".) For both, the
  probe puts the difficulty up and the regeneration of health off, on either server;
- vanilla takes no move at all of a client that has not said its level is there (`player_loaded`), for
  sixty ticks at most; here only the dead do not move. (A client that says twice where it is in one
  tick of its own - between two `client_tick_end` - is cut off by both. How many of a client's ticks
  one loop of the server reads is another matter: each is a leg.)

A player's ticks are loops: the probe sends what belongs together in one write and waits for what
it expects, never for a number of ticks.

Two sections beside those: `quick`, how far a packet takes a player and what becomes of one that says more; and `glide`, who is
told that somebody glides, and when it is over.

### What is not there

The game rules (vanilla's defaults: an inventory drops, everything that can hurt does); a mob's own
`DeathLootTable`, and what nothing keeps of a mob that a table asks for - a slime's size, a rider, a
pillager that is a raid's captain - which is as the mob is made; who lit a TNT; the world
border, a wither's or a warden's own; statistics and advancements.

## Combat (src/server/entities/combat.cpp, combat.hpp, src/item/combat.*, tools/mcgen/gen_combat.py)

A player hits something. This is `Player.attack` of 26.3 with what stands around it - the
packet's checks before, the weapon's hooks and enchantments after, and on the victim's side what
it wears and holds up - read from the jar and held to a vanilla server step by step
(`tools/vanilla/swing_probe.py`, section `hit`).

### The tables

Nothing about a weapon is a list in code. `gen_combat.py` reads every item's own components off
the jar's report - ATTRIBUTE_MODIFIERS, WEAPON, DAMAGE_TYPE, ATTACK_RANGE, KINETIC_WEAPON,
PIERCING_WEAPON, BLOCKS_ATTACKS, and of EQUIPPABLE what a hit and a right click ask - into rows,
one for each different combination (65 of them for 1658 items), with the defaults of each
component's codec filled in where the report leaves a field out. And it reads the enchantments:
their effects are data, any JSON could stand there, and the jar's own are a handful of shapes -
a value added by level, for an entity of a type or damage of a tag; set alight; hurt and wear at
a chance; a burst of wind; the four things lunge does - each of which is a row of its own kind
and a few lines in `item/combat.cpp` or `server/entities/combat.cpp`. An effect, a requirement or a field
that is none of them stops the generator. Bane of arthropods' slowness is such a row too
(`apply_mob_effect`: one of some effects, for a time and of a strength drawn between two values
a level - `Game::add_effect`, "Mob effects"). What needs weather (channeling) is left out by name.

A stack's weapon is its item's, as its tool is: a patch may take one of these components away,
and one that sets another is refused where it arrives. ENCHANTMENTS and MINIMUM_ATTACK_CHARGE,
which a patch may say, are read from it.

### How hard an arm hits

`Player.attackStrengthTicker` counts the player's own ticks since its arm last began to rest - a
punch, a hit, another item in its hand. It is kept as the tick it was last nought in
(`Player::attack_reset`), so nothing counts per tick. The arithmetic (`server/entities/combat.hpp`: pure
functions, in float as vanilla has it) is a strength of `(ticks + 0.5) / (20 / attack_speed)`, a
hit of `0.2 + 0.8 strength^2` of the arm's damage, and what enchantments add by the strength
itself; from 0.9 on a hit is "full" and may be critical (coming down, off the ground: half as much
again), a sweep (a sword, on the ground, no faster than a walk), or a sprinter's (thrown further,
and the sprint is over). The attributes are the ones the stack gave (`equipment_changed`), which
is why a weapon counts from the tick after it came into the hand, as in vanilla.

`Game::hurt` is still the one way health goes down: an attack builds a `DamageSource` -
`player_attack`, the stack's DAMAGE_TYPE (a spear's), `mace_smash` - and what follows a hit that
landed is `Player.attack`'s order: the extra knockback, the sweep, the sounds and stars, the
weapon's hooks and the enchantments' POST_ATTACK effects (the victim's first: thorns), wear, the
hearts, exhaustion. `hurt` may drop things and so move rows: the target is its handle from there on.

### What stands between a hit and health

`LivingEntity.actuallyHurt`: armor keeps a share off (`CombatRules.getDamageAfterAbsorb`: a
twenty-fifth a point, less what the hit is hard for the armor's toughness, a fifth of the armor at
least; breach is asked of the weapon in the main hand of what hit), then the enchantments of what
is worn (DAMAGE_PROTECTION rows, by the tags of the damage: a twenty-fifth a point, of twenty at
most). A player's armor wears by a quarter of the hit (`Player.hurtArmor`), and so does what is on
the body of a horse and of a wolf (`Horse.hurtArmor`, `Wolf.hurtArmor`); any other mob's does not wear, as in vanilla. (A wolf's
armor takes the whole of most hits before that: `Wolf.actuallyHurt`.) Before any of that a shield takes what comes from before its holder
(`applyItemBlocking`: the angle on the ground between where the head looks and where the hit came
from; no `damage_event` then, but the sound of the block), and an axe puts it down for its seconds.

### The mace, the spear

`MaceItem` is a class with four hooks, entered in `PORTED_ITEMS`: by how far its holder has fallen
(`Body::fall_distance`, which a player's packets make) the hit is harder, stops the fall - and a
fall that goes on counts from there (`LivingEntity`'s impulse context: where, and forty ticks of
grace) - shakes the ground and throws what stands about. Wind burst is an explosion that hurts
nothing: `Game::explode` takes the kind of explosion (`Blast`), and TNT is one kind.

A spear is no class. Its stab is its own packet (`player_action` STAB): everything along the look
between the weapon's least and most reach is hit (`ProjectileUtil.getHitEntitiesAlong`: through a
box, or within the weapon's margin of one with no block between). Held out (`use_item`), it
touches every tick after its delay what its holder comes at, by the speed of that along its look
(`KineticWeapon.damageEntities`) - once in ten ticks of the game for each thing it touches. The
speed is the player's *known movement*: what its last packet moved it by, reset by the client's
own `client_tick_end` when a tick of the client's moved nothing (`handleClientTickEnd`) - not by
the server's tick, in which a packet may simply have been late.

### Compared with vanilla

`swing_probe.py -k hit` has a survivor hit a pig of four hundred points (with its wits: a mob
without them is not moved by a blow on a vanilla server), a pig in enchanted diamond, and the
other bot - bare, in iron, behind a shield: every weapon and every enchantment of this section,
rested and not, from the ground and from the air. Sounds, damage events, stars, particles, what
is thrown how hard, whose health is what, what wears: no step differs. What the diff is told of:

- of an entity it merely sees a client is told fewer attributes here ("Attributes"): a vanilla
  server tells everyone the attack speed of whoever changes weapon;
- in which step the blocks under one that hits from the air are told again ("A player's body");
- what the tracker tells in one tick comes entity by entity in an order that is each server's own;
- a pig on a vanilla server grunts and, now and then, hops: its own doing is left out, and a hop
  in the very tick of a hit shows as a difference - run it again.

### What differs, and what is not there

- **How fast somebody is, to a spear held out**, is how far it came in the tick before its last (`Entity.lastKnownSpeed`:
  `Game::note_known_speed`, noted only while a spear is held out somewhere) - of whatever lives; what does not live (primed TNT, a
  boat) has its velocity instead, none of it downward on the ground.
- **Whom a sweep, a smash or a stab finds** is asked of the grid of what can be pushed: players,
  mobs that tick, armor stands - and primed TNT, for a spear. What nothing ticks (a bat, a fish)
  is found by a hit that names it, and by none of these. Several of them are taken in the order
  of the grid's cells, vanilla's in that of its entity sections.
- **The order of a stack's enchantments** is by id here; vanilla walks a map of its own. Where two
  add to one value (sharpness and smite on one sword, by a command) the sum may differ in its last bit.
- Lunge's push is made of the look by sines of our own, where vanilla has JOML's quaternion in
  float: the same to what a velocity packet can say.
- Not there: a mob that attacks (`Mob.doHurtTarget`: there is no brain), and one that minds who
  hit it; `Player.deflectProjectile` (no fireball and no wind charge flies); teams; the dust a
  landing raises after a smash (`ServerPlayer.setSpawnExtraParticlesOnFall`) and of any hard
  landing; what a burst of wind triggers besides what opens (buttons, bells, candles: not ported);
  what an entity does when it is clicked (`interact` is
  read for the crouch it carries, no more); the impulse context is not kept in a player's file;
  statistics and advancements.

## Hunger and eating (src/server/items/food.hpp, eating.cpp, src/item/food.*, tools/mcgen/gen_food.py)

### Four numbers, and one tick

A player's hunger is `FoodData`'s four fields - food, saturation, exhaustion, a timer - and
`server/items/food.hpp` is the class as pure functions over them: `food_add` (clamped as vanilla clamps,
saturation never above the food), `food_exhaust` (no more than forty), `food_tick`, which says
what the tick asks of the player (a heal of so much, a hit of starvation) and leaves doing it to
the game. The expressions are vanilla's, in float; `tests/unit/food_test.cpp` walks every branch.

It is ticked where `ServerPlayer.doTick` ticks it - after the body's tick, before the client is
told its health (`Game::tick_player_health`). What the player is using comes in the middle of the
body's tick (`tick_use`, as `LivingEntity.tick` has it: behind the base tick and the effects, before
the body travels - a draught of harming throws who drinks it, a chorus fruit takes its eater away);
behind it what it may not use yet (`tick_cooldowns`), then a
peaceful world's regeneration (`ServerPlayer.tickRegeneration`: by the player's own `tickCount`),
then `FoodData.tick`. A player's ticks are the server's loops, frozen game or not. `set_health`
goes out when the health, the food, or *whether there is any saturation* is another than the
client was told - not when the saturation changes: a client that is full knows how much it has
left only at the moment it has none.

What tires a player comes through `Game::cause_exhaustion`, which is `Player.causeFoodExhaustion`
- nothing, for one nothing hurts:

- a way (`Game::moved_so_far`: `ServerPlayer.checkMovementStatistics`), by the centimetre and
  rounded as Java rounds: swimming, or with its eyes or body in water, a hundredth of a point a
  block; sprinting on the ground a tenth; walking nothing;
- a jump: a packet that says "in the air" and is higher than the one before, from a player that
  was on the ground (`handlePlayerPositionChange`) - a twentieth, a fifth when sprinting;
- a mined block (`Block.playerDestroy`), and a hit, by what its damage type says (most nothing,
  lava and an explosion a tenth: `gen::damage::kTypes`).

The difficulty is the world's (`Game::difficulty_`: the setting, `/difficulty`) and everyone is
told it (`change_difficulty`). A dedicated vanilla server sets its world's difficulty from
`server.properties` with every start; so it is a setting here and not kept in `world.json`.

### An item that is used over time

Eating was the first use of an item that lasts (`server/items/eating.cpp`). In 26.x no item class
has a part in it: `Item.use` asks the stack's `consumable` component, which starts
`LivingEntity`'s "using item" - a stack, a hand and a count of ticks - and when the count runs
out the component's listeners hear of it, `food` among them. Here that state is three fields of
the player (`Player::use`: the item, the hand, the ticks left) and one byte of the entity table
(`entity::Store::living_flags`, LivingEntity's flags: 1 using, 2 with the off hand), which the
tracker sends like any other synchronized value.

What an item is to eat is a row of a table (`gen::food::kEdibles`, made by
`tools/mcgen/gen_food.py` of the items' own components: how long, which sound, drink or bite,
what it feeds, what is left of it, how long before the next, whether it takes its eater
elsewhere). A patch can only take a component away - one that sets `food` or `consumable` is
refused where every behaviour component is (`item/components.cpp`) - so `item::edible_of` reads
the row and asks the patch what it removed.

The order of a use is vanilla's: `use_item` -> not a spectator's, not on its cooldown ->
`Consumable.canConsume` (`Player.canEat`: whom nothing hurts, what can always be eaten, who is
hungry) -> `startUsingItem`: whoever sees the player is sent what that hand holds once more
(`set_equipment`) and the flags. No arm swings (the result is CONSUME), and nothing of its menu is
sent while it eats. Every tick of the player's after that asks whether the hand still holds that
item - the item, whatever became of the stack - plays the munching to the others every fourth
tick once seven have passed (`shouldEmitParticlesAndSounds`), and counts down. At nothing:
entity event 9 to the eater alone, the bite once more to the others, then - the food's part -
the bite for everyone, what it feeds, the burp; the effects; one off the stack, unless its
holder has no end of them; what is left of it, in the hand if that was the last, else with the
rest or on the ground; the cooldown.

### What is left out

What an item gives of effects is given ("Mob effects": the order of `Consumable.onConsume`).
How loud and how high a bite sounds is drawn from the game's source,
not the entity's own sequence. A candle on a whole cake makes a candle cake in vanilla; that
block's class is not ported, and the click does nothing.

### Compared with vanilla

`command_probe.py`, section `food`: a bot sprints, jumps, is hit, heals, runs until it has
nothing and starves, on normal, easy and hard, and comes back; after every step its four numbers
are read (`/data get`), and every `set_health` is compared with its saturation. Section
`difficulty`: `/difficulty` and the game rule, every answer. They are the same, but for:

- in which step the blocks under a player are told again ("Health and damage");
- a peaceful world heals by the player's `tickCount` and FoodData by a timer of its own: how
  the two fall together is each run's chance, so of that step only "healed whole" is compared.

`swing_probe.py`, section `eat`: an apple by a creative player, what a full survivor may and may
not eat, a stew, honey, milk, every way a use ends, the off hand, an adventurer, a cake, chorus
fruit with its teleport, its cooldown and the tick in which that is over - and what gives effects (below). No step
differs. (Vanilla swings the arm twice for a slice of cake - the same branch stands twice in `handleUseItemOn` - which
the diff counts as once.)

## Mob effects (src/entity/effects.*, src/server/entities/effects.cpp, tools/mcgen/gen_effects.py)

`LivingEntity.activeEffects`, `MobEffectInstance` and the classes of `net.minecraft.world.effect`,
from the 26.3 jar.

### Where they are kept

Nearly no entity has an effect, so nothing of this is a column of the entity table. An entity's
effects are a record of its own (`entity::Effects`, by slot, like what a tag said of it): a word
with a bit an effect - what `hasEffect` asks, and all that a tick, a hit or a swing reads of an
entity that has none - and a short list in the order the effects came in. Vanilla's order is that
of a `HashMap` whose keys hash by where the JVM put them: its tick, its tag, its particles and its
packets walk the effects in an order that is another with every run, so there is none to copy;
the probes sort.

An effect is `entity::Effect` (eight bytes: ticks, which, amplifier, how it is shown) and what lies
under it (`Active::hidden`). `MobEffectInstance.update` is where that comes from: a stronger and
shorter effect given over a weaker one keeps the weaker as its `hiddenEffect`; a weaker and longer
one given under a stronger goes under it - and vanilla's answer to that is "nothing changed", so
`/effect give` says it failed. When the upper one ends, the one under it comes up
(`downgradeToHiddenEffect`), with whatever time it has left: its durations ran down beside the
upper one's.

### What follows from a write (`Game::add_effect`, `remove_effect`, `tick_effects`)

- **Attributes.** Twelve effects are attribute modifiers and nothing else (`gen::effect::kModifiers`:
  speed, strength, haste's and mining fatigue's `attack_speed`, jump boost's `safe_fall_distance`...).
  They are permanent modifiers of the effect's own id, their amount times the level, written through
  `Game::change_attribute` like every other - and so saved with the attributes, as in vanilla,
  which is why loading an entity's `active_effects` runs no hook: a mob summoned with the tag of
  an effect and without the tag of its modifier has the effect and not the speed, there as here.
  What rests on an attribute is looked at where vanilla looks - at once, when an effect is updated
  or removed (`refreshDirtyAttributes`): health over a `max_health` that went, hits in store over
  a `max_absorption` that went.
- **Who is told.** The entity's own client, of every effect as it is (`update_mob_effect` - with
  the "blend" flag when it is new - `remove_mob_effect`, all of them again as it joins); nobody
  else. `ServerEntity.sendPairingData` sends no effects, and the client of somebody who merely
  sees an entity computes nothing from them.
- **What the others see** is the entity's data, made of its effects when the tracker is about to
  send (`update_dirty_effects`: `LivingEntity.updateDirtyEffects`, which vanilla runs from
  `updateDataBeforeSync`) and not where they changed - an effect given and taken in one tick shows
  nothing. The particles are one a visible effect; whether they are all ambient is a flag of its own,
  which stays as it was when the last effect goes; the glow and the invisibility are bits of the
  shared flags, set by the effect or by what a tag said (`Glowing`; an armor stand's `Invisible`,
  which is that entity's whole say), kept apart from the effect so that an effect that ends does
  not take a tag's glow with it. One oddity is copied: a list with a coloured particle in it is
  told again whenever the effects were looked at, changed or not - `ColorParticleOption` has no
  `equals`, so to `SynchedEntityData` a new list is never the old one.
- **The tick.** `tickEffects` is the last thing of `LivingEntity.baseTick`, after the fire, the
  wall, the water and the counters of a hit, before `aiStep` - and that is where it stands among
  the tick's hurts (`Game::tick_health`): poison bites after the fire had its turn at the
  cooldown. A mob's effects are the game's ticks; a player's are its own, loops of its server,
  frozen game or not. What has effects is not put to sleep. The physics runs before the health
  here and after the effects in vanilla, so what an effect says of how an entity moves is asked
  ahead (`entity::moving_after_tick`: the effects as this tick's turn at them will leave them) -
  an effect in its last tick moves nothing, and what comes up from under it moves by its own
  strength. Held bit for bit to a recording (`physics_probe.py`, the lot `fx_`).
- **Java's shifts.** Poison bites every `25 >> amplifier` ticks, and an amplifier goes to 255: Java
  shifts an int by the low five bits of the count, so amplifier 32 is amplifier 0 again
  (`java_shr`, `java_shl`). In C++ the same expression is undefined.

### What gives them

`/effect` (`EffectCommands`, with `CommandResponseTracker`'s count: what does not live is not
counted, and a target nothing changed for is none). A tag (`active_effects`). What is consumed, in
the order of `Consumable.onConsume`: the components that hear of it first - `ItemStack.getAllOfType`
walks the stack's patch before the item's own components, so a potion's contents, a stew's effects
and an ominous bottle's strength, which a stack has by its patch, come before the food (the order
among an item's own is a hash map's by identity; nothing here hangs on it) - then the consumable's
own effects, as rows. A potion's instant effect is done at once and in full
(`applyInstantaneousEffect(level, player, player, ...)`: a player's own draught of harming is magic
it did itself, `indirect_magic`); any other is an effect it has, for its time by
`potion_duration_scale`. A chance is drawn where it is one too. A totem (`death_protection`, the
item's own): `checkTotemDeathProtection` stands where a hit would be the end. Bane of arthropods;
a turtle helmet, every tick its wearer's eyes are out of the water - and told every tick, as in
vanilla, for the effect it has is a tick shorter than the one it is given.

The stack is taken before the effects are given, where vanilla takes it after: a draught that
kills its drinker falls with what it carried there, and is shrunk to nothing where it lies; here
it is gone before, and no bottle is left to the dead either way.

### What is not there

An effect whose consequence needs what this server has not is kept, ticked, shown, told and
saved all the same - the precedent is an attribute nothing reads: raid omen (no raid; a bad omen
becomes one in a village, of which there is
none - and a trial omen where a trial spawner sees its holder: docs/conventions/spawning.md), hero of the village, luck
(no loot table here has bonus rolls: the generator stops at one), oozing (two slimes of a size; a
slime has no size here, so none is made), and night vision, nausea, darkness, which only a client
makes something of. Splash and lingering potions and tipped arrows want things that fly; the
beacon is a block entity that is not ported (the conduit is: `server/blocks/conduits.cpp`); what a mob gives its victim wants
a brain.

Where a player goes its client says (see "A player's body"): its levitation, its jump and its slow
fall are its client's, which has been told the effects and the attributes it computes them from.
The server's own travel of the body has them too, for the velocity it leaves; and no fall is counted
under the two that reset it.

### Compared with vanilla

`command_probe.py`, section `effect`: every way of writing `/effect` with every answer; the
packets and the data of each; an effect over and under another; a mob's health tick by tick under
poison, wither, regeneration and the instant ones, with a fire to share the cooldown with;
resistance, fire resistance, absorption; what is undead, what is immune; a tag's effects; a
player's - each waited for, and taken off in the step that gave it - its death and its return. No
step differs. Not compared, and told there: how long a player's effect lasts yet (loops of its
server), which of two effects comes first (the map's order: sorted), what a husk and a spider drop.

`swing_probe.py`: `eat` - a golden apple and an enchanted one, a potion with a custom effect in it,
a potion of harming, a stew, an ominous bottle, honey under poison, milk under three effects, a
totem; `mine` - stone under haste V, glass under mining fatigue II; `hit` - strength, weakness, a
blind fist from the air, bane of arthropods on a spider. They are the same - the footstep, too, of
whom a potion of harming throws: that of its own body's travel ("A player's body").

What the dead and the hurt leave - silverfish, cobwebs, a burst of wind - are draws of the
server's, and held by a scenario of ours alone (`effects_of_the_dead_and_the_hurt`).

## Experience (src/server/entities/experience.*, src/phys/physics.*, tools/mcgen/gen_experience.py)

`Player`'s three numbers, `ExperienceOrb`, and the three places experience comes from (26.3). The
rule of the port is the usual one: vanilla's expressions as they are written, the tables from the
jar, and the two things a client can check for itself - its bar and the orb it moves by itself -
held to a vanilla server.

### Three numbers

`server/entities/experience.hpp` is the arithmetic and nothing else: a level, how far into it (a float, 0
to 1) and all the points there ever were. `xp_give_points` is `Player.giveExperiencePoints` loop
for loop - the bar is a float, a level is filled by dividing and multiplying by what it takes
(`xp_needed`: 7 + 2 a level, 37 + 5 from the fifteenth, 112 + 9 from the thirtieth), and the
float's sums are vanilla's: two billion points given at once are level 21863 and 0.3686238 on
both servers, which the probe asks. `/experience set` writes the bar or the level and leaves the
total alone, as `ServerPlayer.setExperiencePoints` does - the total is what a client is *not*
shown, and is what decides whether it is told: `ServerPlayer.lastSentExp` is the total it was last
sent, a write sets it to -1, and the player's own tick sends `set_experience` when the two differ
(`Player::sent_xp`, `Game::send_experience`). So a player is told once as it joins, once after any
write, and twice as it comes back from a death (`PlayerList.respawn` sends it, and `restoreFrom`
has set the -1).

The packet's fields are written progress, level, total - not in the order of the class's fields
or of its constructor, which have the total before the level. The first cut of this had them the
other way round, from the declaration; the probe showed vanilla's levels where ours had totals.
`mcgen.py codec` prints the fields and, below, the *types* a `write` puts out: where two
neighbours are of one type, the order is in `pseudo`.

A player's score is all it was ever given, less what was taken (`Player.increaseScore`): entity
data, so whoever sees the player is told, and it is `entity::Cold`'s (a player always has one).
Every fifth level is heard, a hundred of the player's ticks after the last one that was.

### An orb

A row of the entity table. Its value - the one synchronized number it has - is in the column a
primed TNT keeps its fuse in (`Store::set_orb_value`): one kind's number a row is not worth a
column of its own. What else `ExperienceOrb` keeps is `Game::Orb`, by slot: how many orbs it is
(`count` - an award that finds an orb of its value takes it for one more, and a client never
learns), its age, its five points of health, whom it follows. A grid of 2-block cells
(`orb_grid_`, the kind the items have) answers the three questions asked about orbs: which lie
where an award falls, which lie beside this one, which touch this player.

`ExperienceOrb.award` makes orbs of eleven sizes, the largest first (`orb_value`): a hundred
points are 73, 17, 7 and 3. Each first looks for an orb to go into - of its value, within half a
block, and of a *group*: its id, modulo forty, a number that is drawn (`tryMergeToExisting`) - and
is a new entity otherwise, turned and thrown by chance. Orbs that lie together merge the same way
every twentieth tick of their own (`scanForMerges`: the ids the same modulo forty). Ids here are
slots plus one and come round again where vanilla's only grow; the groups are as arbitrary on
either server.

Its tick is `phys::orb_tick` - `Entity.baseTick`, then: under water (its eyes: 0.425 over its
feet, which is why a `Kind` can ask for eyes without being alive) it rises, else it falls at 0.03
unless it is *in* a block; a block of lava at its feet throws it about; whom it follows draws it,
by `(1 - distance / 8)^2 / 10` a tick along the line to the middle of that player; one that is in
a block with nobody to follow is shot out of it; the move, friction, and a bounce of two fifths
off the ground. Whom it follows is the game's to say (`Game::orb_follows`): the one it followed
while that one is within eight blocks, else the nearest player within eight blocks who is no
spectator - if that one is alive. The pull is strong near and next to nothing at seven blocks: on
grass an orb is drawn in from six blocks at a hundredth of a block a tick, which is vanilla's and
what a scenario has to wait for.

A player takes one orb a tick of those that touch its box (grown by a block sideways, half a block
up and down), any of them (`Player.aiStep`), and then none for a tick (`takeXpDelay`): whoever
sees the orb is shown it fly (`take_item_entity`, which is where a client makes the sound), what
the player holds or wears that mends by experience is mended first - one such thing, by chance,
by twice the orb's points, and what that left over goes on to the next (`repairPlayerItems`) -
and the rest is the player's. Its client is told in the same tick: `ServerPlayer.doTick` looks at
`lastSentExp` after `Player.tick`, which is where it touched.

### Held to a recording

An orb is one of the things a client moves by itself (`getMoveSimulationType` is
`SERVER_AND_CLIENT`), pull included: where the server has it a tick later than the client, or a
hair elsewhere, it twitches at the next update. So its tick is recorded like an item's
(`physics_probe.py`, the lot `orb_`: 38 scenarios in `tests/unit/data/physics_orbs.bin`) and
replayed bit for bit (`Physics.ReplaysTheOrbsAVanillaServerRecorded`). The probe's bot stands on
the world's ground, the plots hang fourteen blocks over it - out of an orb's reach - and eight
scenarios are put *beside* the bot: an orb on the ground five blocks off, in the air, thrown past
it, sliding into reach, thrown out of it. The file's sixth form says where the bot stood. A bot
takes what touches it in a tick of its own, which a frozen game does not count: a recording ends
two ticks before its orb is seen to be gone.

Two things are not recorded. Lava: an orb whose feet are in a block of it is given a velocity that
is drawn, every tick - and, as the recording of a pool showed, hops out before it is deep enough
to be hurt. And an orb stuck in a block, which is shot out at a speed that is drawn.

`command_probe.py`, section `experience`, is the other half: `/experience` in every spelling,
with the numbers a client is told; an orb as `/data get` prints it after so many ticks - at rest,
thrown, and four and a half blocks from a bot, where position and velocity are the same doubles
on both servers step by step; what the bot has when it has taken them; what a spectator is to an
orb (nobody: it goes to the other bot); what a bot that dies with thirty levels leaves, and what
it comes back with. No step differs. What is left out of the comparison is what an orb's first
hop decides: which orb is taken when, and whether the dead bot is still there to see it.

### Where it comes from

- **A block.** `BlockState.spawnAfterBreak` of the classes that drop experience
  (`DropExperienceBlock`, `RedStoneOreBlock`, the sculk blocks, `SpawnerBlock`): a number drawn
  from the block's range, through the enchantments of the tool that broke it - silk touch sets
  it to nothing (`block_experience`, a value effect: a table of `gen_mining.py`) - and out of the
  middle of the block. Which blocks, and their ranges, are `gen::experience::kBlocks`
  (`gen_experience.py`): the range is a field of the block where its class keeps one and the
  constant of the method where it does not, and there the generator holds the method's text to
  what it was read as. Not for a block an explosion took: vanilla gives it only when a player set
  the explosion off, and who lit a TNT is not kept.
- **A mob.** `LivingEntity.dropExperience`, behind its loot: if a player's hit is remembered, what
  its kind's `getBaseExperienceReward` answers. That is `Mob.xpReward` - a field every class sets
  in its constructor, or does not - with one to three points more for each thing the mob still
  wears, and a few classes have a method of their own (an animal's one to three; a hoglin's and a
  piglin's without the bonus). `gen_experience.py` reads the jar for the constructors that set the
  field and the classes that declare the method, and compares both with its tables: a mob class
  that is new, or sets another number, stops it.
- **A furnace.** It counts the recipes it has used (`setRecipeUsed`) - in the tag it keeps beside
  it, `RecipesUsed`, which is what it saves as and what an imported furnace brings along; the
  tick says which recipe cooked (`Furnace::Ticked::cooked`) and the game counts. Whatever is taken
  out of its result slot pays all of it at the taker's feet (`FurnaceResultSlot`: a menu effect,
  `Effect::kFurnaceTaken`), and a furnace that is broken pays out of the middle of its block:
  each recipe its experience times its count, a fraction of a point by chance
  (`createExperience`).

### What it costs, and what is not there

An orb is ticked in full every tick: there is no shorter tick for one that lies still, as an item
has. It could not be skipped whole in any case - it looks for somebody to follow every tick - and
it lives five minutes at most. Whom it follows is asked of every player while they are few
(sixteen), of the grid the living are in beyond that. Not measured.

Not there: the order vanilla's entity sections hand orbs out in (which of several an award goes
into, which a tick merges first); an orb whose player has left - vanilla's keeps a reference to an
entity that is gone, and flies on to where it was; the rule `keep_inventory`; a slime's by its size (it is the smallest); trading; statistics and advancements.

## Projectiles (src/server/entities/projectiles.cpp, ageable.cpp, src/phys/physics.*)

`Projectile`, `ThrowableItemProjectile` (a snowball, an egg, an ender pearl) and `AbstractArrow` (an
arrow, with a potion or without, and a spectral one), with the bow and the dispenser that shoot
them (26.3). The rules of the area are `docs/conventions/projectiles.md`; this is why it is built
the way it is.

### A tick in parts

Vanilla's tick of a projectile asks two things in its middle that have nothing to do with each
other: the blocks along its way (`level.clip`) and the entities in what is left of that way
(`ProjectileUtil.getEntityHitResult`). The first is `src/phys`'s kind of question - a pure function
of the world's blocks, which can be held to a recording; the second is the game's - who is where,
who may be hit, whose it is. So the tick is cut in parts: `throwable_begin` / `arrow_begin` apply
what comes before the move and look along the way, the game finds who is in it (`shot_meets`), and
`throwable_move` / `arrow_move` put the projectile where the way ends. What comes before and after
is in vanilla's order to the statement, because the order is in the numbers: a snowball falls and
is slowed *before* it moves and an arrow after, an arrow in water is slowed for the next tick's way
and not this one's, and `lerpRotation` turns it a fifth of the way a tick.

That part is held to a vanilla server like an item's and an orb's: 70 scenarios summoned with an
exact velocity (`physics_probe.py`, the lot `shot_`; air, water, lava, a bubble column, blocks of
every shape, an arrow whose block goes) and replayed bit for bit - where it is, how fast, how
turned, and of an arrow whether it is in the ground, how it shakes and how long it has to live.
What a server *draws* - where a throw goes within its spread - is no part of it: our generator is
not vanilla's, so a throw matches in distribution and its flight from there on to the bit.

### Who is in the way

`ProjectileUtil` grows the way by a margin that depends on the projectile's age (nothing for two
ticks, three tenths of a block from the eighth), and takes the nearest of what `canHitEntity`
lets through: alive, `isPickable` (a generated table: `Entity.isPickable` is overridden by a dozen
classes), and not its owner until it has left the owner's box once (`checkLeftOwner`). The
candidates come from the indexes there are - the living by cell, primed TNT, falling blocks - and
one that was missing: what no tick moves (what flies or swims in a way of its own: `OWN_MOVEMENT`) was in no index at
all, and is in `still_grid_` now, entered and left where such an entity is made, moved by a
command, and removed.

### Whose it is

Who shot it is a reference (`Shot::owner_uuid`, with the handle in the entity table, where the tracker takes the id a client
is told from): `Game::shot_owner` finds whoever has the UUID, a mob as well as a player, whenever it is asked ("Who an entity
is"). The hit is that one's - who is blamed, who is gone for, what the difficulty makes of it -, and of an arrow whose shooter
is nowhere the arrow's own. A bounce keeps the reference, not whom it finds ("`this.owner`"). A pearl asks for its owner
among the dead too (`findOwnerIncludingDeadPlayer`: one that died takes its pearls with it), and takes one that is no player
along as well, unhurt. Not as vanilla: who is in another dimension is nobody here but to a pearl (`Game::pull_owner`), and an
arrow that lies in the ground does not ask again, so that who comes to see it may be told of nobody.

### What it does

A hit is `Game::hurt` with the projectile as the direct cause, which is why knockback goes the way
the projectile flew, a shield sends an arrow back (`ProjectileDeflection.REVERSE`: what was not
hurt), and power is a row of the enchantment tables with `who = kDirect`. A block is told first
(`BlockState.onProjectileHit`) and the arrow stays in it after, remembering the state it hit: when
that is another, and nothing holds the arrow, it falls - so an arrow that set off TNT falls with
the next tick, and one in a target that lit up stays. The blocks a projectile was *in* are told
before the hit, as `applyEffectsFromBlocks` comes before `hitTargetOrDeflectSelf`: a wooden button
clicks, and then the arrow is heard.

An ender pearl takes its owner to where the pearl was at the *start* of the tick it landed in
(`oldPosition`), which is the side of the wall it came from. It is kept in its owner's file, not
in a chunk: it leaves the world with the player who leaves, and is in the air again when that one is
back. While its thrower is on the server it holds the chunk it is in and two about it
(`Game::hold_pearl`, `ThrownEnderpearl.tick`), so that it lands however far away that one is.

### A chick

An egg hatches a baby chicken, and a baby needed three things an entity did not have: an age that
runs, a smaller box, and a moment at which it is grown. The age is not counted down per entity per
tick - it is the tick at which the baby is grown (`Cold::grows_at`), in one heap for all of them
(`ageable.cpp`), read back as `Age` when a tag or a file asks. A chicken still has no brain: the
chick stands where it hatched.

## The world's life cycle (src/world/dimension.*, store.*, region.*, chunk_io.*, src/base/workers.*, src/server/chunks.cpp, persist.cpp, import.cpp)

A world is larger than memory and older than the process. Chunks come from somewhere when
somebody approaches - a file, or the generator - go somewhere when everybody has left, and are
on disk when the server stops; and none of that may hold up a tick.

```
 tick thread                                          a worker
 request(chunk) ── where is it? ──────────────────▶   read, check, inflate, decode - or generate;
                                                      heightmaps, sky sources, palette counts
 adopt: copy into the pools, tell the light  ◀──────  a chunk outside the world, in its own arena
 engine; lit, then ticking, as neighbours come
 a frame is wanted: write the packet's body ───────▶  deflate, frame
 cache it, send it  ◀──────────────────────────────   the frame
 idle, or changed long ago: the chunk as bytes ────▶  (with others of its region) deflate, write,
 the region's new table  ◀─────────────────────────   sync, switch the entries, sync
```

### Workers (`base::Workers`)

N threads, and for each of them one SPSC ring of tasks going out and one coming back - the same
rings the reactors use, and the same rule: nothing mutable is shared. A task is a small record
with two functions: `work` runs on a worker, `done` runs on the tick thread when it next polls,
with whatever `work` left in the record. What a task points at is the task's while it is out. A
task goes to the worker with the least outstanding work (the caller says how heavy each is): one
queue per worker means a short task can stand behind a long one, and this keeps that rare.

The threads are one pool (`base::WorkerPool`), and each owner - the hub, each game - has a port of
it (`base::Workers`: its own pair of rings to every worker, and its bell). A worker takes one task
from each port in turn, so a dimension that generates a view's worth of chunks does not hold up
another's file; the weight an owner picks a worker by counts what the other owners have out with
it too. One pool, not one a game: the threads that can crowd a tick are the machine's, however
many dimensions ask at once.

There are as many of them as there are processors for the server, two at least and sixteen at most (`worker-threads`
says otherwise). For the server: those it is let run on, and no more than a quota leaves it, of a container or a service
(`base::usable_processors`: `cpu.max`, a part of a processor as a whole one). More threads than that use up what there
is of every tenth of a second, and for the rest of it the kernel stops all of the server's, the ticks' as well: with a
quota of one processor and a player who waited for a view of eight in a new world, a server of eight workers was stopped in
35 of 40 such periods and its slowest ticks took 112 ms; with two it was none of 70, and 37 ms. (The view was there in 7 s, not
in 4.)

What they do is of two kinds, though. Reading a file or deflating a frame is half a millisecond and somebody waits
for it; the terrain of sixteen chunks is forty, there may be hundreds of those to do, and a region that is
written is up to 256 chunks to deflate and the disk to wait for. A task of the second kind is handed over as
such (`Workers::submit_long`) and goes to every worker but the last. That one is therefore free when something of the
first kind comes, or at something as short - the longest are the steps of a search (`/locate`), five
milliseconds and a ring's end each. (With `worker-threads=2` that leaves one to generate.) And the workers that take
long ones give way
(`base::set_thread_background`, a niceness of five): on a machine of four threads three of them make the world
while a tick runs on the fourth, and when more is asked of the machine than it has processors, it is they who
wait. (It was one worker there, half of the threads less one: with it the server used eight tenths of one of the four
while a player waited for the view. How far they give way is a trade: on a laptop whose eight threads were wanted by
thirty, a view of ten in a new world was there in 3 s when they did not, in 4 with a niceness of five and in 5 to 8 with
ten, and a tick took 13.5 ms meanwhile, 7.6 and 5.6. What it costs falls on whoever waits for a worker: a tick that
cannot go on without a chunk that is not here (`Dimension::load`) waits the longer, the busier the machine is with
other things.)

A worker is handed a whole thing - bytes, a file descriptor and an offset, a generator to run -
and hands a whole thing back. It never sees the world, the pools the world's sections and light
come from (`world::BlockPool` is the tick thread's), or the patch store of item stacks. A chunk it
builds lives in an arena of its own (`world::LoadedChunk`); adopting it copies its sections into
the pools - what is copied is the packed form, a few kilobytes a section - and the arena goes.

`Workers(0)` has no threads: the work runs inside `submit`, the answers come with `poll`. The unit
tests drive the whole pipeline that way, and the same tests run it with threads.

### The tick thread knows where everything is (`world::ChunkStore`)

Which regions exist, where each chunk lies in its file, what is waiting to be written: all of it
is the tick thread's, in memory - a copy of every open region's table (16 KiB). So "is there a
chunk here?" never touches the disk (a chunk without an entry goes straight to the generator),
a reader needs nothing but a descriptor and a copied entry (`pread`), and there is one writer per
region at a time, which owns that region's `RegionFile` - its table and its map of free sectors -
for as long as it runs. Loads are handed on in the order they were asked for, whichever worker
finished first: what the world makes of two neighbours depends on which came first (below), and
this way it is the same on every run.

A thousand loads are begun at a time (`ChunkStore::kLoadsAtOnce`), the others wait in the store for
their turn. A load that nobody wants any more - its player has gone on, `Dimension::forget` - is
struck out while it waits, thrown away when it comes back if a worker is reading it, and let in
only if its blocks are made already. And what is kept for a place goes when the place holds nothing:
the store knows of a region only if it has a file, and the regions of `ChunkMap` and of the
entities' grids are given back a few at a time, as new ones are made. What stays in memory of a
player's way across the world is a few words for each file it left.

A chunk that is saved is first only bytes held by the store. Its region is written when the first
of them has waited five seconds, or 256 have gathered, or the server stops. A chunk that is asked
for while its bytes wait, or are being written, is decoded from those bytes: they are newer than
the file.

### Region files (`world/region.hpp`)

One file per 32 x 32 chunks, as in Anvil, and little else as in Anvil: a table of 1024 entries
(first sector, stored bytes, raw bytes, CRC-32), then chunks in runs of 512-byte sectors,
deflated. A chunk of a flat world is some seventy bytes and takes one such sector, where Anvil's
smallest unit is 4 KiB; a chunk can be any size; bytes that are not what the table says are found
by their checksum instead of being parsed.

A chunk is never overwritten in place. Its new bytes go to free sectors; the file is synced; the
table is written (an entry is 16 bytes inside one disk sector); the file is synced again; only
then are the old sectors free. Whenever the process or the machine stops, every entry points at a
whole chunk - the new one or the one before. (`sync-chunk-writes=false` leaves the syncing to
the kernel: a crash of the process loses nothing, a crash of the machine may lose a batch.)

A chunk's bytes (`world/chunk_io.hpp`) are its sections in the layout they have in memory, its
biomes, its light layers as they are - a layer that stores nothing is saved as such - and three
parts nobody in `world` reads: the game's block entities, the game's entities
(`server/save/persist.cpp`), and whatever an import kept. Heightmaps, sky sources and counts are not
stored; the worker that reads a chunk derives them. Ids are this version's: `world.json` names
the data version a world was saved by, and another version refuses it until there is a converter.

### The stages of a chunk

A chunk's light depends on its neighbours' blocks, so a chunk has the stages vanilla's has:
*loaded* (its sections registered with the light engine), *lit* (its light and its neighbours' let
into one another - all eight must be loaded), *ticking* (all eight neighbours lit: its light is
final, it may be sent, edited, ticked). A chunk that arrives is promoted as far as its neighbours allow, and so
are they. For a view to tick, then, the chunks around it are lit and the chunks around those
loaded: the game asks for the view widened by two.

A chunk leaves through the same door. The chunks around it stop ticking - light can no longer
cross into it - until it is back.

### Views, and sending (`server/chunks.cpp`)

What a client is sent, and when, is vanilla's:

- **The view** is `ChunkTrackingView`: around the chunk the player is in, the chunks with
  `max(0, |dx| - 2)^2 + max(0, |dz| - 2)^2 < distance^2` - a square one chunk wider than the
  view distance, with its corners cut. When the player crosses into another chunk the client is
  told the new centre, then what left the view (`forget_level_chunk`, in the order
  `ChunkTrackingView.difference` walks: x, then z); what entered it is marked to be sent. A packet
  only says that a view is behind (`Game::view_behind`: a step into another chunk, another view
  distance); it is brought up to date once, when the loop's packets have been read
  (`Game::update_views`, for `ChunkMap.tick`), however many of them there were.
- **Sending** is `PlayerChunkSender`, the last thing in a tick: the nearest of what is marked, as
  many as the client's pace allows - nine a tick until its first `chunk_batch_received`, then
  what it asks for, at most ten batches unanswered - and 2 MiB in one. A chunk whose frame a worker
  has not made yet waits a tick; nothing goes out before the chunk the player stands in. What a worker
  makes of a chunk that changes with every tick is stale before it can go: after three of those the
  tick makes the frame itself, of the one whose turn it is (`Dimension::frame_if_ready`).
- **Tracked** (`ChunkMap.isChunkTracked`) is "in the view and sent". Block changes go to those
  who track the chunk, light to those who have it on the edge of what they track, and an entity
  is shown only in a tracked chunk.

There is still no list of viewers per chunk: three columns (centre x, centre z, distance) of all
players are scanned, eight players a step, for "who has this chunk in view" as for "does anybody
still need it".

### Leaving, and being saved

The chunks are walked a few a tick (`ChunkMap::scan`), all of them in half of
`chunk-unload-seconds`. One that the walk has found in nobody's widened view for that long
(10 s by default) is saved and leaves: its bytes go to the store, the block entities in it and
the entities standing on it are written into them and taken out of the game, the light engine is
told. One that stays is saved when the walk finds it changed (`Chunk::dirty`: a block, a light
value, a block entity, anything standing in it) and last written `autosave-seconds` ago or more -
vanilla's autosave period, 300 s, without the wave of writes every five minutes. At shutdown
everything that is loaded is written, and the server waits for it.

An entity is saved with the chunk it stands in, and comes back as vanilla's does: a new entity
with the state `Entity.saveWithoutId` keeps - where it is, how it moves, how far it has fallen,
an item's age and pickup delay, a fuse - and everything a tick works out again left to the next
tick. One that is thrown past everything that is loaded has the chunk under it brought in, so
that there is a chunk to keep it. A stack - in a chest, on the ground - is written in the form a
client sends one in, and read back by the reader that reads a client's: a file is trusted no
further.

`level-name` is the world's directory; `session.lock` in it is vanilla's file, held with
vanilla's kind of lock, so a world is run by one server of either kind. An empty `level-name` is
a world that is not kept: nothing is written, and no chunk ever leaves memory.

### Players (server/save/player_data.*, server/save/files.*)

What is kept of a player is one small file, `<level-name>/playerstate/<uuid>.bin`: where it
stood, how it looked about, whether it was on the ground or flying, its game mode and the one
before, the slot in hand and the inventory, its attributes, its health with what a fire and the
water left of it, its hunger, who hurt it a moment ago - a version byte (`record::kPlayerVersion`; the files of the
versions before, each of which has less to say, are read: a player has all the health and food a new one has where its file
says nothing of them), then the fields, the stacks in the form a client sends them in, the attributes as
`entity::Attributes` writes them (`server/save/player_data.hpp` has the layout). Vanilla keeps its own under `players/`, which an
imported world brings along; this directory is ours alone.

**Written** when the player leaves, whichever way (`Game::remove_player`: `PlayerList.remove`
saves, then takes the player out of the level), and every `autosave-seconds` while it stays -
one player a tick is looked at, so that the cold `Player` is touched for one of them and not for
all, and a file is written only when its bytes differ from the ones written before. What was on
a cursor or in a crafting grid is not in the file: `Player.remove` takes the menus away after
the save, from a player that has disconnected, so those stacks are dropped where it stood
(`Menu::leave`, `AbstractContainerMenu.dropOrPlaceInInventory`) and are the world's from then on.

**Read** before the player is one, by the hub, which owns the files (`Hub::on_join` refuses or has
whoever is here make way, then asks for the file and keeps the connection in `joining_`); its
worker reads it, and the bytes travel to the game with the player. At the game's `admit_arrivals` -
a fixed place, after the packets - `finish_join` makes the player: at the world's spawn with empty
hands, or where and as the file says. The join is a tick later than a join without a file would
be, and no file is ever read on the tick thread. A file that cannot be read (another version, a
place no player can be, bytes that are no stack) is not half taken: the log says so, the player
starts anew, and the file is replaced by its next save.

**Written** by the hub too: the game encodes what is kept of a player (`Game::save_player`) and
hands the bytes over - with the word that the player left (`MailKind::kLeft`), or by themselves
every autosave-seconds (`kSave`) - unless they are the bytes it handed over the last time.

`server::Files` is an owner's side of such files (the hub's, for players and `world.json`; the
game's, for its maps): a read and a write are tasks for the workers, a write goes beside its
file and is moved into place (whole or not there), one write of a file is out at a time and only
the latest of what came meanwhile follows it. Until its last write has come back a file is
answered from memory - a player who leaves and joins at once, or who logs in from a second
place and so puts its first self out, is given what that self had, not what the disk still
says: the hub reads the file for the newcomer only when the game has said that the first has
left. At shutdown everyone is put out, which saves them, and the hub waits for its files before
the reactors stop.

### The first light of a chunk (`world/light_alone.*`)

The light engine is vanilla's, block by block (`LightEngine`: a queue of blocks whose light went up, one of
those whose light went down), and for a block that is placed or broken there is nothing better. A chunk that is
lit for the first time is another matter: nobody sees the steps of it, only what it comes to - every block as
bright as its neighbours make it, which is one state whatever the order it is reached in. Following it from
block to block took the tick thread two thirds of a millisecond a chunk, most of what a new chunk costs a
tick - and a tick takes in what has arrived for a fifth of its time and no longer (`kAdoptBudgetNs`): two or three
hundred chunks a second for all who are in a dimension.

Nearly all of that light never leaves the chunk. What it is lit by its own sky and its own lamps is a function
of its blocks, so whoever makes the blocks makes that light with them - the worker that finishes a generated
chunk, or reads one that was saved before it was lit. There it is made in another way. A layer of a chunk is 256
blocks, a bit each; a block lets light through at the loss of a level or stops it (no block of the game does
anything between, and a test says so when one comes to), so the blocks of level 14 are the neighbours of those of level
15 that are open and have no light yet: a shift and an `and` for each of the six directions, a whole layer at a
time. Fifteen such rounds for the sky and fifteen for the lamps, over the layers where anything still spreads.
Where a face of a stair or a slab shuts the way between two blocks a plane a direction says so. It takes 25
microseconds.

What is left for the tick thread is what lies between chunks. When the eight around a chunk are there it is held
against the four beside it (`LightEngine::meet`): sixteen blocks of a border at a time, and where one side is
brighter than the other by more than the level a step costs, it shines into it, by the engine's own queue.

**What floats is left to the engine.** Under a section that stores no light vanilla takes it to be as light as at
the bottom of the section above, and passes that on as light first crosses into the next chunk
(`SkyLightEngine.propagateFromEmptySections`): what comes of it hangs on which chunk was lit first. Only a chunk with a
gap between its sections has such a thing - an island of the end - and one of those is lit as it always was
(`Chunk::lit_alone` is nought). To a chunk without gaps beside one of them the empty sections say nothing: both store
light in every section up to its highest block, for the sake of its blocks, and what it stores over that is open sky.

A chunk that has its own light and has not met the light around it - the edge of what is loaded - is saved
without any: it is made again with the chunk, and those beside it, lit when they were saved or never gone, meet it
when it is lit. Held to the engine's way in worlds of stairs, slabs, lamps and islands
drawn at random and in real terrain of all three dimensions, chunks arriving in any order; and to a world
that was never saved, where chunks went and came back unlit (`tests/unit/light_test.cpp`).

### Light, across leaving and coming back

The light engine is a port, and so is this half of it (`ThreadedLevelLightEngine.updateChunkStatus`,
`LayerLightSectionStorage.queueSectionData` / `markNewInconsistencies`): a chunk that leaves has
its sections count as empty - the sections around it that stored light only because of its
blocks stop storing it; a chunk that comes brings the layers it was saved with, which wait
(`Chunk::queued`) until their section stores light - the section beside it that makes it do so
may be in a chunk that has not arrived yet. A chunk that was saved lit is not lit again.

Two things are this server's own. Every layer is saved as it is, also one that was created and
never written (vanilla leaves those out, and creates them again by rules that depend on what is
around at that moment). And a layer that goes because *the chunk beside it left* is kept, queued,
for the day that chunk is back: vanilla drops it, and has it on disk by then because it unloads
a dozen chunks further out, where nothing is ticking or being built on; here the two chunks can
be neighbours at the edge of what is loaded. With both, a chunk comes back as it left. That is
tested, not argued: hills with glowstone in them and towers on chunk borders, built on, every
frame a client would get recorded; then all of it saved, unloaded and read back in another order
- and, twelve times over, random chunks unloaded and read back while their neighbours stay -
and every frame compared byte for byte (`tests/unit/store_test.cpp`, `Persistence.*`).

### A vanilla world, imported (`server/save/import.cpp`)

A directory with a `level.dat` and no `world.json` is a vanilla world, and is imported before
the server starts to listen: every chunk of its region files is written into ours, by the
workers, region by region. The vanilla files are read and never changed. Only a world of this
version's data version is taken - an older one is upgraded by vanilla first, and the error says so.

What nobody documents about 26.x was read from the jar: the world's layout
(`dimensions/minecraft/overworld/region`, `data/minecraft/world_gen_settings.dat`), and that a
block state is saved as its block's name alone when it is the default one and as
`{id, properties}` otherwise (it was `{Name, Properties}`).

- **Blocks and biomes** as they are, palette order included: a chunk that has just been loaded
  goes out with the palettes vanilla would send.
- **Light**: the saved layers, queued as vanilla queues them when it loads the chunk.
- **A chunk vanilla had not finished generating** (any `Status` but `minecraft:full`) holds
  nothing anyone made, and is left to the generator here.
- **Block entities**: a chest (of wood or copper), a barrel, a furnace, a smoker or a blast
  furnace becomes one of ours - at once, on the worker, if its tag is plain (stacks without
  components, no name, no lock); otherwise it travels as its tag and is loaded when its chunk
  is first read, on the tick thread, where the item codecs may be used
  (`Game::adopt_kept_block_entity`): its name, its lock, its components and the components of
  what it holds come with it (a loot table too: it is filled when somebody looks). One that holds
  a stack this server does not read stays its tag - as every other kind of block entity does: a client is told that
  it is there, and it does nothing, rather than open as if it were something else.
- **The scheduled ticks of its fluids** (`fluid_ticks`: `SavedTick`, the fluid by name): read, and
  due so many ticks after the chunk ticks again - unless the list holds anything that is not a
  fluid's tick in this world, in which case it is kept as the tag it is.
- **Entities**, and **the rest of a chunk's tag** (structures, the scheduled ticks of blocks, `InhabitedTime`...):
  kept as tags, with the chunk (`Chunk::keep`). No entity of an imported world is in the game yet - those a structure of our own
  generator comes with are a part of the chunk apart (`Chunk::made_entities`), and are made. Of the structures one thing is
  read besides: the boxes of those that say themselves what spawns in them (`server/save/import_structures.cpp`).
- **The generator**: a flat world goes on as it was made (its layers and biome are read from
  `world_gen_settings.dat`). For vanilla's terrain there is no generator here: beyond what was
  explored there, the world ends (`world::EmptyGenerator`). What a stand-in generates is marked as
  never changed (`Chunk::modified`), so a real generator can take those chunks over.

Nothing is dropped that a later export could not write back: what is not read is kept, and what
is neither - heightmaps - follows from the blocks.

### Compared with vanilla

`tools/vanilla/world_probe.py` has a vanilla 26.3 server build a world from its console - states
with properties, light sources at chunk borders and a roof across one, sections with two and with
nine biomes, chests plain, double, named and with a damaged sword in one, a furnace, a sign,
entities - save it and stop; then starts vanilla on it again, and this server on a copy, and
compares every `level_chunk_with_light` a bot is sent. Of the 42 chunks both bots were sent:

| | chunks |
|---|---|
| the same in every part: blocks, palettes, biomes, heightmaps, light masks and layers, block entities | 41 |
| ...of those, the same bytes | 0: the heightmaps are a map on the wire, and vanilla writes them in the order of a `HashMap` of enums - another one each time a JVM starts |
| one sky light layer, the one below the world, sent as 2048 zeros instead of "empty" | 1 |

The last is the bookkeeping mentioned above, and vanilla has it too - two chunks of the recording
carry such a layer on both servers: when a chunk is the first of its neighbourhood to be
registered with the light engine, the layer under its lowest section is made by copying the
bottom of the layer above (`SkyLightSectionStorage.createDataLayer`), which gives stored zeros;
when a neighbour was there first, it is made empty. Which chunk is first is the order of loading.
No light value differs.

What does differ, and is a gap rather than a difference of the import:

- **Update tags.** Vanilla sends a sign's text, a banner's patterns, a skull's owner with the
  chunk (`BlockEntity.getUpdateTag`); here every block entity goes out without a tag - right for
  the chests and furnaces, which have none, and a blank sign for a sign. It needs each kind's
  `getUpdateTag`, read from the jar.
- **Entities** of the imported world are not shown (the emeralds of the fixture): they are kept, unread - but for what stands
  where it was put, frames, paintings, cushions and armor stands, which are made when their chunk is read
  (`docs/conventions/placed-entities.md`).
- **Blocks the server does not simulate** stand as they were saved: water does not flow, a lamp
  does not react, a button does not click. (`AGENTS.md`, rule 9: a block whose class is not ported
  does nothing rather than something invented.)

### What is not there

- **Players of an imported world.** `players/` of a vanilla world is left alone: whoever played
  there starts anew here. Of our own players, what is not kept is what does not exist yet -
  an ender chest.
- **A whole terrain generator.** Flat ground, the overworld's bare rock ("World generation"), or
  nothing.
- **Export** back to Anvil; a converter for worlds saved by another data version.
- **lz4** region files (`region-file-compression=lz4`): the import says so and stops.
- **Other dimensions**: one dimension is all there is; the nether and the end of an imported world
  are not read.
- **`save-all`, `save-off`**: the server saves on its own schedule and at shutdown.

## World generation (src/worldgen/, tools/mcgen/gen_worldgen.py, tools/mcgen/extract/Worldgen*.java)

`level-type=minecraft:normal` - the default, as it is vanilla's - makes a world out of its seed the
way vanilla's `NoiseBasedChunkGenerator` does. The aim is not terrain that looks like vanilla's: it is, for the
same seed, vanilla's terrain - the same block at every place - made by code that is laid out for
speed. Everything here is a port, held to what the jar's own classes compute; nothing is "near
enough", because a float that is one unit in the last place off decides, somewhere, whether a
block is stone.

It is being built in the order vanilla makes a chunk: biomes, then the `terrain` status - the
shape of the ground and what fills its hollows, then the surface, then the caves - then features,
then structures. What is there is said at the end of this section.

### 26.3 is not the generator of 1.18

The terrain of 26.x was rewritten, and what is remembered of 1.18 - 1.21 is wrong for it:

- Density is a `float`, and a function is not evaluated block by block: it is *compiled* into a
  tree of samplers (`DensityFunction.compileSampler` -> `DensitySampler`) that fills a whole box of
  blocks at once (`sampleVolume`).
- Compiling changes the arithmetic. References are inlined, a `cache` becomes one cell shared by
  everything that names the same input, a function that does not depend on y is sampled on one
  layer (`DfRewriteRule.SLICE_UNIFORM_AXES`), a division by a constant is a multiplication by its
  reciprocal, a `min` whose two sides cannot overlap is one of the sides.
- Surface rules are "material rules" (`MaterialSystem`), ore veins are one kind of them, aquifers
  have a block of their own in the noise settings, and noise, surface and carvers are one chunk
  status, `terrain`.

So the program that is run here is not derived from the JSON of the data pack. The extractor
(`mcgen.py worldgen`, `WorldgenRef.java`) has vanilla compile the overworld's functions and dumps
the sampler objects field by field: 359 of them for the 30 functions something asks for (the
noise router, the aquifers', the spawn target's, the ore veins'). It compiles for two seeds and
stops if anything differs but what a seed draws - a noise's permutation and offsets. From that
dump `gen_worldgen.py` makes a flat table (`kNodes`: a node per sampler, a child before its
parents) and stops at a sampler class it has no word for. The JSON is still read - a noise's
octaves, the settings - and compared with the dump where both say the same thing.

### Two ways to ask, and they do not agree

A sampler answers one block (`sampleValue`) or a box (`sampleVolume`), and these are different
code in vanilla with, in places, different results:

- An interpolated function is its input at the corners of cells of 4 x 8 x 4 blocks. Over a
  volume the blocks between are filled along z, along x, and then up each column by *adding a
  step* (`value += valueStep`); at a point it is a three-way lerp with divisions. The last bits
  differ.
- A noise at a point is sampled at `(block * scale) * frequency`; over a volume the scale and the
  frequency are multiplied first. A corner's dot product is added up in another order.
- A product at a point is nothing when its left side is, and its right side is not asked; over a
  volume both sides are computed everywhere.

And a cache decides which of the two answers. `SamplerContext.CacheCell` holds the last volume a
cached function was sampled over and the last single value; a point is answered from the volume
when it lies on the volume's grid, else computed - by the value path. So what a caller is told
depends on what the context was asked before, and a chunk has to ask its questions in vanilla's
order: the aquifer's surface levels, then the chunk's density, then what the aquifer asks block
by block as the chunk is filled, column by column from the top.

`worldgen::Sampler` (density.cpp) is therefore a transliteration: every sampler class as vanilla
runs it, both ways, lazy where vanilla is lazy, with the cells of a context. It is a
volume-at-a-time evaluator because vanilla's is - loops over buffers of floats, a noise added to
a whole box layer by layer - and it takes its buffers from a stack of blocks its thread keeps
(`Scratch`), as vanilla takes them from a pool. A chunk's own density is not sampled by it any
more, but by cells ("A chunk by its cells", below), which is held to this one bit for bit.

**What does not hang on who asks.** All of the above says that a function's value may depend on how
it is asked. For most functions it does not, and the program says for which (`same_either_way`): a
scale that is a power of two may be multiplied in at any point; a gradient's dot product is a sum of
three of which one is nothing, so its order changes no more than the sign of a nought; what is not
interpolated has no steps to add up. The six functions of the overworld's climate and those of its
surface are of that kind. So the climate of a cell, the level of the surface over a column and the
fluid of an aquifer's cell are numbers of the *place* - whichever chunk asks, in whatever order - and
can be found once for all the chunks that need them. `WorldgenWays` holds the claim to the two ways of
`Sampler` at some thousand places.

### What a world has one of, and what a chunk has

- `worldgen::Noises`: every noise of the registry and the three stacks of `old_blended_noise`,
  made from the seed the way `RandomState` makes them - a source by the noise's name, two
  factories forked from it, a `PerlinNoise` an octave from each. What does not depend on the seed
  (which layers, their frequencies and amplitudes, the hashes of the names) is generated.
- `worldgen::Overworld`: the noises, and the random sources the parts of a chunk draw from
  (`RandomState.getOrCreateRandomFactory`).
- `worldgen::NoiseChunk`: one chunk's context and its aquifer.
- `worldgen::Terrain`: the chunk while it is made - blocks, the two heightmaps generation goes
  by, the marks of what is to be let flow. A `ProtoChunk`.

A chunk's terrain reads nothing of another chunk: it is a function of the seed and the chunk's
position. What it is *made from* it shares with its neighbours, so the sixteen chunks of an area
are one task of one worker (`NoiseGenerator::make_bases`): the corners of the cells of their
densities and the aquifers around them (`TerrainArea`), the climates of their cells and of the ring
around (`BiomeColumns`), the tunnels that come through any of them (`CarverArea`). A chunk that is
made by itself is an area of one, and the same chunk. What a thread works with - contexts, an area,
the terrain, and what it decorates with - is the thread's own and is kept between tasks: some seven
megabytes a worker (a view of ten in a new world: 113 MiB with one, 161 with eight).

### Biomes (`climate.*`)

A place has a climate - six of the density functions - and the overworld's biomes are 7594 boxes
in that space; the biome is the nearest box, found in an R-tree. The tree is not data: the boxes
come from `OverworldBiomeBuilder` and the tree is built when the game loads, so the extractor
dumps it and the generator lays it out, a node's children in the order the search visits them.

Where two boxes are equally near - they share their faces, so a climate exactly on one is in
both - vanilla keeps whichever it found *last time*: the search begins with the leaf the search
before ended at (a thread-local), and only a strictly nearer leaf replaces it. A chunk's cells
are therefore asked in vanilla's order (sections from the bottom, then x, y, z). Before a chunk's
first cell vanilla has whatever its thread asked last; here there is nothing, which is what a
thread that has made no chunk has.

The tree is not gone through any more, though: it was a fifth of a chunk. Along a column of cells
the climate changes in one number, the depth, and the boxes near the other five are few
(`ClimateIndex`: a grid between the faces the boxes have along those five, each cell of it one box's). A column
finds them once and each of its heights picks from them. Where one box is nearest that is the
answer, whatever was asked before; where several are exactly as near it is the leaf before, if that is
one of them, and else the first the tree would come by - so the order of the questions is still what
decides. (Held to the tree itself by 60 000 climates of each preset, many of them on the faces of boxes or
far beyond them, each search from the leaf of the one before.) And a column is found once for the
chunks that read it (`BiomeColumns`): with the ring around (next section) a chunk by itself reads
2.25 times its own cells, a square of sixteen chunks 1.27 times. The columns in which it ever mattered
what was asked before are marked, and the chunks of those are filled whole in vanilla's order.

### Aquifers (`aquifer.*`)

The hollows of the terrain are filled by cells of 16 x 12 x 16 blocks, each with a point drawn
from its position and a fluid level of its own - the sea's near the surface, a local one or none
below, lava in places. An open block takes the fluid of the nearest point; between points whose
levels differ there may be a wall of the terrain's block instead. Where water stands beside
something it would run into, the block is marked (`ProtoChunk.markPosForPostProcessing`), to be
let flow once when the chunk first ticks.

A cell's point and what it holds are functions of the place, and kept for the square of chunks
(`AquiferCells`), with the level of the surface over the columns around. The twelve cells a block
looks at are the same for 16 x 12 x 16 blocks: their points lie side by side, and a block is held
against all twelve in one go. Before that it is asked whether it has to be. Where all twelve hold
the same there is no wall and nothing flows; and five blocks over the highest of their levels
there is nothing but air: vanilla's wall between two cells is as strong as the middle of the block
lies under the higher of the two levels, and far enough over it even its noise is left out
(`Aquifer::looked_at`). Of the open blocks that are asked about at all that answers five in six, four in a
row at a time.

### The surface (`material.*`)

After `doFill` a chunk is stone, water, lava and air. `MaterialSystem.buildSurface` goes down
every column and asks one rule about each block of stone; the rule answers with a block or with
nothing. The overworld's rule is 42 files of the data pack (`worldgen/material_rule`,
`material_condition`): bedrock at the bottom, two ore veins, the surface of each biome - grass
over dirt, sand over sandstone, snow, the bands of the badlands - and deepslate below.
`gen_worldgen.py` makes flat tables of it (`kMaterialRules`: 316 rules, `kMaterialConditions`:
153), a named rule compiled anew wherever it is named, as vanilla compiles it; a rule or a
condition of a type it has no word for stops it. `material.cpp` says what each means and runs
the tables as vanilla runs its evaluators - the first rule of a sequence that answers, a
condition asked once a column or once a block where vanilla's class remembers it.

What the step reads besides the block:

- **The biome of the block**, which is not its cell's: `BiomeManager.getBiome` takes the nearest
  of the eight cell corners around, each moved by a hash of the seed and the corner. Near the
  edge of a chunk that is a neighbour's cell, so a chunk's surface needs the biomes of a ring of
  cells around it (`BiomeGrid`: quart columns -1 .. 4). They are the neighbour's cells as the
  neighbour's own filling makes them: a cell where no second biome is exactly as near is found by
  itself; where one is, the answer depends on the cell asked before it, and the neighbour is
  filled whole (`fill_biome_grid`; the unit test holds the grid to nine chunks filled the long
  way).
- **The column as it stands**: how much stone is above and below, where the water over it
  begins, and the slope - off the surface heightmap, which the columns before have changed.
  Hence vanilla's order of columns, x before z, the other way round from `doFill`.
- **The chunk's context**: an ore vein samples its density and its richness over the chunk
  before the first column, and how far down the surface goes is the terrain's level before its
  noise (`chunk_surface_level`), sampled when the first block asks. Both are questions to the
  context `doFill` asked its own of, and are asked where vanilla asks them.
- **Chance**, by position: a surface's depth, the gradients of bedrock and deepslate, the blocks
  of a vein - each from the factory vanilla names for it (`kRandomNames`).

The rule is not gone through as a tree. What is asked most - which biome the block is in, and
whether it lies over the level the surface is built down to - is the same for whole stretches of a
chunk, so there is a list of steps for each biome with those two answered (`Rules`): ten or so
conditions of a surface, two of the depths. A third list is the surface's with every condition of a
*floor* answered no: what is left of it for a block that lies further into the stone than the
surface goes. In most biomes that is the rule of the depths, and those are not asked at all but laid
(`Depths`): the gradients of bedrock and of deepslate sixteen blocks at a time, the ore veins in the
cells whose bounds say there may be one, the last step first and each over what the ones after it
have laid. Two thirds of what lies over the level, and all that lies under it, is made so. (The sulfur
caves have more to say down there: their blocks are asked, eight at a time for the noise it takes.)
The nether has no level its surface is built down to, so its rule goes all the way: but between the
bedrock below and the bedrock above, stone that lies further in than any floor or ceiling of the
biomes around counts is the netherrack it was, and is passed over a stretch at a time
(`Rules::still_from`) - half of what the terrain of a chunk of the nether cost was asking about it.

Two biomes add to the terrain itself on the way: the pillars of the eroded badlands and the
icebergs of the frozen oceans. Whether an iceberg is two blocks lower is the biome's
temperature, which varies by a noise of its own, the same in every world (`Biome`'s static
`SimplexNoise`s).

### Caves and canyons (`carver.*`)

The last step of `terrain`. A carver begins in a chunk, by chance, and digs from there for up to
seven chunks - a room, and tunnels that turn by a few draws a step and split once - so a chunk
asks each of the 289 chunks within eight of it what begins there. A random source seeded from
the world's seed, the carver's place in the list and that chunk's position says whether one
does and where it goes; the tunnel is followed step by step, wherever it leads, until it can no
longer reach the chunk (`canReach`). All a carver does to the chunk is mark blocks
(`CarvingMask`).

Where a tunnel goes is its own affair, whichever chunk asks: the chunk only says when it need not be
followed further. So the tunnels that can come to any chunk of a square are followed once and what
they dig is written down - ellipsoid by ellipsoid, with the step each is of (`CarverArea`) -, and a
chunk looks through those that come near it, up to the step vanilla would have stopped at for it.

Then the marks are applied (`applyCarvingMask`): every run of marked blocks, a column at a time
and each from its top down, is given to the chunk's aquifer as a block of no density, which
makes it air, water or lava - or leaves it, where a wall holds two waters apart. Bedrock is not
carved (a tag: a bit a state). Where a run went through grass, the dirt under a carved block is
given the top of its column by the material rule (`topMaterial`).

That rule wants the block's biome, and here vanilla does not read the cells the chunk was
filled with: it asks the climate again (`BiomeSource.createUncachedResolver`) - each function by
value, without caches. In the overworld those are the same numbers ("What does not hang on who
asks", above), so the cell the chunk has is the answer (`CarverBiomes::grid`) - but where two biomes
are exactly as near: the search begins, as every search does, with the leaf the one before ended
at, and that is whatever vanilla's worker thread searched last. Vanilla's own answer depends there on
which chunks its thread made before; here a chunk begins with none, and a search that needs to
know goes through those that were left out before it. The unit test, which is held to vanilla's
code run on a new thread, first asks what that thread had asked - the biome of each chunk around.

Which carvers run is a biome's in vanilla, asked for each of the chunks around. Every biome of
the overworld names the same three; `gen_worldgen.py` checks that and makes one list of them
(`kCarvers`), and no biome is asked.

### A chunk by its cells (`cells.*`, `noise.*`, `fill_from_noise`)

Vanilla fills a chunk by sampling its final density for all 98 304 blocks: every noise at every
corner of every cell, both branches of every choice, every interpolated function for every block,
and then the expression over those. Nearly all of it is thrown away. Of a block one thing is asked,
whether its density is above nothing - and of an open one near a wall between two waters, how far
below. So here a density is worked out where something hangs on it, by vanilla's operations in
vanilla's order (`sampleVolume`'s), and what is left out is what vanilla computes and does not look at.

The final density is taken apart where it is *interpolated*:

- **Under that**, functions sampled at the corners of cells of 4 x 8 x 4 blocks (`CornerGrid`), a
  column of 49 corners at a time, eight corners a vector. A choice (`range_choice`, a `min` whose left
  side cannot be beaten, a lerp whose weight is nothing or one) is made first, and each branch is
  computed for the corners that take it. (What a left side cannot be beaten by is worked out from what
  the noises on the right can come to, `CellPlans::least`. Vanilla has a figure of its own there, and it
  is no bound: six deviations of a noise, beyond which that of the caves' entrances can go by half as
  much again. Vanilla goes by it where it asks for one value, and never over a volume.) The corners are kept
  for the square of chunks: a chunk by itself has 25 columns, a square of sixteen chunks 18 for each.
- **Over it**, a dozen operations a block. What a cell can come to is bounded from its eight corners
  (`ChunkCells::bounds`: rounding keeps the order of numbers, so the operations on the bounds bound the
  operation) - and a cell that can only be above nothing is stone, one that can only be below is
  open. Of the 768 cells of a chunk some hundred are left to be gone through block by block.

**Before a noise is asked at all.** A layer of Perlin's noise is 1.0364 at the most (a smeared one 1.5353:
its point is moved after the mean was weighed), so what a function *can* be at a corner is known from
the rest of it (`CornerGrid::limits`). High over the ground the rest is far below nothing, and those
cells are open without a noise (`ChunkCells::sides`). Deep under it `sloped_cheese` is over the
threshold at which the density goes the way of the caves, whatever the forty octaves of the
terrain's own noise say there, and they are not asked. A quarter of all the noise of a chunk goes that way.

**The noise.** `Perlin::add_to_columns` is eight heights of a column at a time: mostly in one cell of the
noise, whose corners' gradients are then the same eight times; else each lane picks its own of
sixteen by a permutation. What a column's x and z say is worked out once for its heights, and what the
heights say once for all columns. The gradients of a cell's corners lie four bits each in a table
beside the permutation, so a cell is four loads. Points that lie anywhere go eight at a time as well
(`add_points`): the surface's functions, a geode.

**What bends the ground** for a structure (`Beard`) is added to the blocks of the cells it reaches,
piece by piece over the box of each: a chunk of a village is in reach of dozens, a block of a few. What
those cells are is not told by limits.

`fill_from_every_density` is the chunk filled as vanilla fills it, `build_surface_by_blocks` its
surface as vanilla builds it. `WorldgenWays` holds the quick ways to these - in all three dimensions,
with structures and without, in any square and alone, for every biome - and a preset whose final
density should be of another make falls back on the first (`CellPlans::whole`). A column that a
structure asks for (`base_height`) goes by the same cells, eight of them from the top down at a time, as
far as it is looked at.

**What a chunk costs** - of the overworld, in thousands of cycles of user space (`bench "gen stages"`, i5-9300H, 2026-12-22, both
builds in turn, the least of four runs): as vanilla goes about it, which is how it was done here until then, and now.

| Step | block by block | now |
|---|---|---|
| its share of what starts around | 740 | 100 |
| the climates and the biomes | 21 100 | 310 |
| densities and aquifers | 28 400 | 2 980 |
| the surface, the depths, the ore veins | 22 900 | 1 310 |
| tunnels: where they are, what they open | 3 100 | 900 |
| decoration, four passes | 9 200 | 4 590 |
| finished: packed, lit by itself | 380 | 450 |
| light where it meets its neighbours, on the tick thread | 2 000 | 180 |
| the packet, deflated | 1 320 | 1 330 |

All eight threads of the machine were wanted by something else meanwhile, and no counter leaves that out, for two of them share a
core: with the machine nearly idle the same code takes some two thirds as many, before and now. Its instructions are the same to a
thousandth. Of those the terrain of a chunk was 155 million, and is eight and a half.

A view is more than its chunks, though: for the 473 a player at a view of ten is sent, the terrain of 1216 is made and a
thousand are decorated - what decorating in one order takes (below) -, and the ring waits for the player to move on. With that
a chunk that is sent costs 9.8 ms of CPU for a player who joins a new world (it was 79), and 7.0 for eight who fly apart (161).

### Held to the jar

`mcgen.py worldgen golden --emit` runs vanilla's own classes - no world, no server - and writes
scripts into `tests/unit/data/worldgen_*.bin`: what was asked, and what vanilla answered, floats
as their bits. `tests/unit/worldgen_test.cpp` replays them:

| File | What it holds |
|---|---|
| `random` | sequences of calls on every kind of random source; the seeds positions and names hash to |
| `noise` | each noise's layers as the seed made them; its value at points and over volumes |
| `density` | every function at points and over volumes, each alone, then in sequences on one context with caches |
| `climate` | searches one after the other (some decided by the one before); the biomes of whole chunks |
| `terrain` | whole chunks after each step of the `terrain` status: blocks, heightmaps, marks; what the carvers marked |

For the last, the extractor builds a `ProtoChunk` - and the eight around it, for their biomes -
and calls `NoiseBasedChunkGenerator`'s own (private) steps on it. A few chunks are in the file
whole, so that a difference is told block by block; of the rest there is a hash. The chunks are
some anywhere, one for each of the overworld's 56 biomes, and more where the surface step builds
icebergs and pillars.

### Held to a vanilla server (`tools/vanilla/terrain_probe.py`)

The scripts above call vanilla's classes one by one, with what this port believes they are
handed. Whether a server hands them that - which neighbours' biomes, which status a chunk has
while it is made, what a worker thread did before - is a question for a server. A chunk a client
is sent does not answer it: its water has begun to run, in whatever order the chunks around it
began to tick. But a server makes more chunks than it shows. Around what a player sees lie rings
of chunks that got as far as some earlier status, and they are saved as they stand - `terrain`,
`initialize_light` - with the heightmaps generation goes by and the list of what is still to be
let flow.

So the probe writes a world by hand (the seed, the overworld's generator, no structures), puts a
data pack into it that is every biome of the jar without its features - a chunk's trees and ores
reach into the chunks beside it, also into one that is still bare - lets vanilla run it with a bot
at four places, and reads the region files. `terrain_dump` makes the same chunks with the
generator here. Biomes are compared of every chunk vanilla got to them in; blocks, heightmaps and
marks, in their order, of every chunk that was saved before anything ran in it.

### After generation: what is let flow (`Chunk::post_process`)

The aquifers and the carvers mark fluid that stands beside something it would run into
(`ProtoChunk.markPosForPostProcessing`). Vanilla ticks each marked block once when the chunk
first becomes one that runs its ticks (`ChunkMap.prepareTickingChunk`,
`LevelChunk.postProcessGeneration`) - not when it is made: a chunk in view and beyond the
simulation distance stands as generated. Here the marks go with the chunk (four bytes a block;
on disk a part of the chunk, since version 4 of its bytes), the dimension lists a chunk that has
marks when it runs its ticks and the four beside it take a block (`Dimension::finish_if_ready`:
vanilla's chunks take one from the moment they are full, ours when they tick, and what flowed
towards one that did not would be lost, for this is done once - a new world's borders stood still
where the farther chunk came a loop later), and the game does it (`Game::post_process_chunks`): the
fluid's own tick, at once, whether or not the game is frozen. Most marks find nothing to do -
water against the wall of another aquifer - and where one does, what it starts is ordinary
flowing water from then on.

### Where a world begins

`NoiseBasedChunkGenerator.getOrigin`: the noise settings name the climate a world should begin
in - land, and no river - and `NoiseSpawnFinder` looks for it on rings around 0, 0, two thousand
blocks out and then finer around the best, a place's distance from the middle counting against
it (`spawn_origin`; the block it picks is held to the jar for a handful of seeds). From that
chunk `MinecraftServer.setInitialSpawn` goes round in a spiral, five chunks out, for the first
column whose top is ground and no water's bed, with a block to stand on
(`PlayerSpawnFinder.getSpawnPosInChunk`: `Game::find_spawn`, `worldgen::spawn_in_chunk`). The
chunks it looks at are the world's own, loaded as any chunk is - with their trees, as vanilla's
are: a tree's leaves are a place to stand, and a world may well begin on top of one. That is
asked once, when the game first runs a world of terrain that has no spawn, and kept in
world.json. (The generator only says where to begin looking - `ChunkGenerator::spawn_origin`;
the search needs chunks that are finished, and those are the dimension's to make.)

From then on the spawn is what `/setworldspawn` makes it (`Game::set_world_spawn`:
`MinecraftServer.setRespawnData`): a block and the way one faces there (`LevelData.RespawnData`),
kept in world.json beside the rest, everyone told where it changed. Where a newcomer - or whoever
comes back with no place of its own - stands is `Game::place_spawn`: on the ground of the spawn's
column (`worldgen::spawn_in_column`), turned as the spawn says - and where there is no room for a
player there, in a liquid, a slab or a boat, on what is under the first place with room from the spawn
up (`PlayerSpawnFinder.noCollisionNoLiquid`, `fixupSpawnHeight`). It is looked for whenever somebody
appears, as the column is then. Vanilla's `PlayerSpawnFinder.findSpawn` draws one of the
columns within `respawn_radius` (ten blocks) instead, in an order of a random draw of its own, and
waits for their chunks; here the column is the spawn's alone, and nobody waits: its chunk is read when
the spawn is set, the way `/fill` reads its own, and looked at once more as it leaves the world - what
is not in the world does not change. (`command_probe.py`, section spawn, sets vanilla's radius to 0 to
compare where the dead come back.)

### Features: what a decoration is, before any is ported

The `features` status (`ChunkGenerator.applyBiomeDecoration`) is next, and what was found out
about it before a line of the generator was written decides how it is built.

**A decoration writes into nine chunks, and vanilla's world depends on the order.** A chunk is
decorated once the eight around it have their terrain; its features may write into all nine
(a write further off is refused), and read them. One chunk is decorated at a time, in an order
that is the server's - which ticket came first, which worker was done when - and where the
features of two chunks meet, the later one finds what the earlier one left. So a vanilla world
is not a function of its seed along the borders of chunks, and any order is a vanilla world.
This generator will take one order and keep it (four passes over areas of 4x4 chunks, the inner
four of an area decorated in each: the plan of stage 2).

**Nothing reads further than it writes.** `mcgen.py worldgen census` runs vanilla's own
features - the real `WorldGenRegion`, on a stand without a server
(`tools/mcgen/extract/WorldgenFeatures.java`) - over chunks of every biome: in 660 decorated
chunks, with each of the overworld's 171 placed features run, not one read went beyond the nine
chunks and not one write was refused. (Mojang's own region stops their debugger at such a read.)
The rule for one that did - it finds a chunk with nothing in it - is never asked for.

**Light is asked, and the answer is a thread's.** A mushroom stands only where it is dark
(`MushroomBlock.canSurvive`: raw brightness under 13, unless it stands on mycelium or podzol) -
the one thing a feature asks the light engine. A chunk that is being decorated is not lit, and
the engine says 15 of a column it knows nothing of. But once a chunk *beside* it has been handed
to the engine, the engine keeps layers for the sections around that chunk, empty until light is
let into them (`LayerLightSectionStorage.updateSectionStatus`,
`SkyLightSectionStorage.getLightValue`): then it says 0, and later whatever spills over from the
lit chunk. Which of these a feature gets depends on when the light thread ran. A chunk made
beside older chunks - every chunk a player walks towards - gets the dark answer: mushrooms are
put wherever they have ground, and those that stand too bright go when the chunk first ticks
(a mushroom marks itself for that, `BlockBehaviour.Properties.postProcess`). That is the rule
here: while a chunk is decorated it is dark, and the light decides when the chunk first ticks.

**The order can be had from the server.** Started with `--jfrProfile`, a vanilla server keeps a
flight recording with an event for every status of every chunk (`minecraft.ChunkGeneration`);
the `features` of two chunks never overlap in it. `tools/vanilla/feature_probe.py` takes the
order out, has the stand replay exactly that run, and compares every chunk the server saved
before it became a chunk of the world: 352 chunks - 160 with their own features, 192 with
their terrain and what a neighbour put into it - the same block for block, with their
heightmaps, the blocks marked for the first tick in order, the scheduled ticks in order, the
block entities. (A replay answers 15 where a mushroom asks, and names the blocks where the
server may have said otherwise; those are left out.) So the stand is the server, and whatever
is ported can be held to the server through the same replay.

**`Math.sin` is not `std::sin`.** HotSpot computes `Math.sin`, `cos`, `pow`, `log` with stubs
of its own, and they are not glibc's results: over the 2^24 angles an ore can have, sine
differs in 33106 and cosine in 33153 (the last bit); of four million other arguments `pow`
differs in 4078 and `log` in 288. `Math.pow(x, 2.0)` is `x * x` exactly. The features that call
them (ores, icebergs, the fancy oak, dripstone) need HotSpot's results - how they get them is
below ("Java's sine").

### Features: the engine (`region.*`, `feature.*`, `tools/mcgen/gen_features.py`)

What exists of the `features` status so far is everything around a feature, and the first
kind of feature: ores. How the chunks of a world come by them is the section after this one.

**A chunk between its terrain and the world** is a `world::GenChunk`: packed sections in an
arena of its own, the biome of every cell, vanilla's six heightmaps (the two the terrain was made
by, frozen from then on, and the four a chunk keeps, counted when the terrain is done as
`Heightmap.primeHeightmaps` counts them), the blocks marked for its first tick, its scheduled
ticks, its block entities. `finish_chunk` hands it on as the `LoadedChunk` a worker makes: the
arena changes hands and nothing is copied.

**`worldgen::Region` is `WorldGenRegion`**, with the `ProtoChunk` behind it. A feature reads and
writes nothing but through it: `block` (void air beyond the world; plain air for a section
that holds nothing but air of some kind, whatever kind - `ProtoChunk.getBlockState`), `set_block`
(the four heightmaps follow as `Heightmap.update` moves them, a block that has a block entity
leaves a placeholder, a mushroom or a magma block marks what is to be looked at when the chunk
first ticks; air into a section of nothing but air is not set at all), `put_raw` (the block
alone, as an ore sets it), the heightmaps, the biome of a block through `BiomeManager`'s zoom,
ticks (one a block and type, due at once), the region's own random source. A section is spread
out into 4096 states of the thread's own the first time it is touched and packed again at the
end if it was written to; a section's bytes follow from its states alone, so the same chunk is
the same bytes however it came about. The rules of the edge are about the nine chunks around the
one that is decorated - not about what else the region holds - so the stand that decorates one
chunk in a region of nine and the pipeline that decorates four in a region of sixteen cannot
disagree.

**Placements and features are tables.** `gen_features.py` compiles every placed feature the
biomes name, and everything those are made of, as vanilla's codecs resolve it (263 placed
features, 212 features, a thousand placements): numbers, heights with their anchors resolved,
predicates. A predicate that asks only which block state is at a place - a tag, a list of
blocks, a fluid, "solid", "replaceable", a sturdy face - becomes a set of block states, a bit a
state, and `not`, `any_of` and `all_of` over such sets at one place become one set: 22 sets do
for all of them, and a test is one bit. The order of the features comes from the game itself
(`features.json`: `FeatureSorter`'s). `Decorator::decorate` is `applyBiomeDecoration` - the steps
in order, in a step the features of every biome around by index, each from a source seeded with
that index - and `Decorator::place` is `FeaturePlacer`: a stack, a placement making all of its
positions before the first of them goes on.

**Held to the jar** (`WorldgenFeatures.golden`, `tests/unit/feature_test.cpp`): numbers drawn
through every kind of provider; every state set against vanilla's own predicate, over all 35723
block states; and the placements whole - around 33 chunks of real terrain that between them
have every feature of every biome, each placed feature is run with a feature in its place that
only writes down where it was asked to be, and the positions and the source's next number are
vanilla's for all 1838 of them. Fourteen placed features wait: their placements ask a block
whether it could stand there, which is the block's own code.

**Java's sine (`jmath.*`, `tools/mcgen/extract/WorldgenMath.java`).** An ore lies along a line
whose direction is a random float times pi, and the ends of the line are `Math.sin` and
`Math.cos` of it: HotSpot's, whose last bit is not the C library's for one angle in five hundred,
and a block at the rim of the blob goes by that bit. HotSpot's routines are not ours to copy
(GPL 2 only), so there are two parts. A sine and a cosine of our own - the argument less the
nearest multiple of pi / 2 and the series, in sums and products of pairs of doubles that carry
their rounding errors along: nothing but IEEE additions and multiplications in a fixed order
(the build fuses none: `-ffp-contract=off`), so the same bits on every machine, and the same
again in Java, where the extractor has the same functions operation for operation. And a table:
the extractor asks the JVM about every argument a feature can have when its angle comes from a
float - 2^24 of them a formula, so far the ore's - and about the 927 angles of the search for
where a world begins, which are the same in every world, and writes down where the JVM's
answer is not ours: 18594 sines and 18627 cosines, each the next double up or down
(`worldgen_math.bin`, 327 KB; a lookup is a binary search, twice an ore; the JVM is the one the
extractor ran on, HotSpot on x86-64, which `math.json` names). For those arguments
`jmath::sin` is `Math.sin`, all of them: the unit test goes through all 2^24 and compares one
number with the JVM's. An angle that comes from a double (an iceberg's) has too many values to
ask about; there the answer will be our own - the nearest double, held to exact arithmetic over
a sample of the angles - which is HotSpot's but for the last bit of one argument in nine
hundred: that much is not vanilla's, and stays so. The logarithm in a
Gaussian draw (`random.hpp`) is still the C library's, with the same reservation.

**Ores (`Decorator::place_ore`)** are `OreFeature`: up to 64 spheres strung along the line, the
ones in the middle larger, a sphere that lies within another dropped; then every block of every
sphere, once (a bit a block of the blob's box - `java.util.BitSet`, which grows when it is asked
beyond its size, and so does this one), set to the ore of the first target whose rule holds for
what is there. A rule (`RuleTest`) is a set of block states wherever it asks nothing else -
`not` and `all_of` over tags are one set - and a few rows of a table where it asks for the
block's height as well (26.3's ores: a block of the tag `height_specific_ore_replaceables` is
replaced by the ore of stone only from y 0 up, by the one of deepslate only from y 8 down). It reads and
writes the sections themselves, as `BulkSectionAccess` does: no heightmap moves, and where a
section holds nothing but cave air it sees cave air, not the plain air `ProtoChunk` answers
(`Region::raw`, `put_raw`). An ore that shuns the open draws a number for a block only once a
target's rule held for it - the order of the draws is the order of the blocks.

**The features that ask no block whether it can stay** (`feature.cpp`, a function a class):
disks (`DiskFeature`: a round patch of what a state provider says - sand with sandstone where
it would hang in the air, grass only where nothing lies on it), springs, the lava lake, magma in
the floor under flooded caves, the mossy rocks of old forests, ice spikes, icebergs, blue ice,
and the snow and ice a cold biome has on top (`SnowAndFreezeFeature`). What they need beside
themselves:

- *State providers* (`BlockStateProvider`) are rows like predicates: a state, or rules - the
  first whose predicate holds - with what else if none does. The kinds that draw (weighted,
  rotated, random ints) wait for the features that use them.
- *A biome's temperature at a block* (`warm_enough_to_rain`): the biome's own, 0.2 in patches
  for the frozen oceans, and above y 80 colder by height and by a noise - three simplex noises
  of fixed seeds (`Biome.TEMPERATURE_NOISE` and the two the surface already had). Snow falls
  where it is under 0.15 and the biome has precipitation.
- *What code asks of a state by itself* is a set of states with a name, like the predicates'
  sets and checked the same way: `liquid()`, whether a face occludes
  (`getFaceOcclusionShape`: asked of every state by the extractor - the light engine's table
  answers only for states that are lit by their shape), whether a layer of snow may lie on it
  (`SnowLayerBlock.canSurvive`, asked of every state too).
- *Light.* Snow and ice ask for block light under 10; while a chunk is decorated there is none.

26.3 again is not 1.21: a spring's fluid is written as a falling source and placed as a full
one (`FlowingFluid.getLegacyLevel`), the lake's hollow is cave air with a tick of its own, the
features are records with their predicates in the data (`can_place_on`, `can_replace`,
`can_replace_with_barrier`). An iceberg's angle comes from a double: its sine is our own
(above), and what it decides is which side of an ellipse a block lies on - all 48 icebergs of
the golden script come out the same.

**One block of a plant** (`SimpleBlockFeature`, the predicate `would_survive`) is where the
blocks themselves have a say: a flower is placed if `canSurvive` says it can stay. That is
forty classes of block code - and nearly all of them ask one thing, what the block below is
(26.3 has a tag for most: `supports_vegetation`, `supports_cactus`, ...). So they are not
ported. `mcgen.py worldgen survive` runs the method itself: in worlds of blocks drawn at
random it watches what a state asks about, and where that is one block and nothing else - not
the light, not a second block - it tries every one of the 35723 block states in that place.
What comes of it is a set of states (47 sets for 751 states of the blocks the data names;
1025 more stay or go whatever is around). What asks more is a rule written from its class
(`survive.hpp`): a cactus about its four sides and what is above it, sugar cane about the water
beside its ground, a lily pad about the water under it and the air it lies in, a mushroom about
the light, the dripleaves, the spore blossom, tall seagrass. Every rule - made or written - is
then held to the method in 400 worlds drawn at random a state, light and dark.

*State providers* that draw came with it: a weighted list, a state turned to a direction that
is drawn first, a property set to a number drawn after the state, a block of a tag (in the
order the game holds the tag, which the extractor writes down), and the three that go by a
noise - the flowers of a field are a function of the place. Those noises are made of a fixed
seed, so they are the same in every world: the extractor writes them out as they stand
(layers, offsets, permutations), and nothing of how they are made is ported. A plant of two
blocks is placed as both halves, each waterlogged or not by where it stands.

**Columns, corals, the big mushrooms.** `BlockColumnFeature` is layers of blocks one after the
other - a cactus and its flower, kelp and its tip, cave vines downwards - cut short where the
way is not free, from the end that does not hold the tip. Bamboo and vines are code of their
own (what a vine holds on to is a set a direction, asked of the jar). In 26.3 a coral is not
three features of coral but two shapes - a tree, a claw - that place *a placed feature* at every
block (`coral/tube_block`: the block, and over it a choice of fans, pickles or nothing, and
wall fans on the four sides by chance): `place_coral_tree` calls `Decorator::place` as any
selector does. The big mushrooms are a stem and a cap whose blocks show their skin outside;
which state that is, is a table of the cap's block by its five faces.

The game's own `can_survive` (`server/blocks/block_updates.cpp`) is not touched by this: it goes by
tables of its own for the blocks it has. Where the two come to meet - a cactus that grows -
the game should take the sets and rules from here.

**Decorations held to the jar.** A kind of feature is first placed again and again in one place
(`KINDS_TO_ATTEMPT`): nine chunks of terrain where the kind does something - the script looks
for them - and every placed feature of the kind tried with source after source, each attempt
on what the ones before left, until a dozen have written something. What a chunk rarely has
(an iceberg: one chunk in sixteen; a blue one: one in two hundred) happens here by the dozen,
and what was built is in the way of what follows. Every attempt writes what vanilla's writes -
or nothing where vanilla's writes nothing - and the nine chunks end the same: 166436 attempts
of twenty-eight kinds, 1956 of them writing. Beside the placements, the golden script has whole decorations:
with the features of one kind alone - so far ores: four areas of 4 x 4 chunks (windswept hills,
badlands, dripstone and lush caves) - and with every feature that is ported (nineteen areas; the
tables say which, `ported_features.txt`), the inner four chunks decorated one after the other
in the order of a task. Of each of the features that run (404 and 4322): everything it wrote, where and
what, folded into one number (on vanilla's side by sections that say what is set in them - an
ore's raw writes too), and the long its source gives afterwards; then the sixteen chunks -
blocks, heightmaps, marks, ticks, and the tag of every block entity as text (`Tag.toString`: a
placeholder's `{id:"DUMMY"}`, a chest's loot table and seed). A feature that goes wrong is named by the test, with its chunk.

**Held to a vanilla server** (`tools/vanilla/compare.py feature_probe`). The same replay as
the stand's, with src/worldgen in its place (`tools/vanilla/feature_dump.cpp`: chunks made and
decorated in the order it is given). A world is not the same without the features that are not
ported - an ore does not lie where a lake is - so vanilla's world has a data pack in which every
feature of a biome that is not ported places nothing, under its own name: `FeatureSorter` goes
by which features the biomes name, so the order, and with it each feature's random source,
stays. With all 171 placed features: 355 chunks the server saved before they
were chunks of the world, 163 with their own features and the rest with what the neighbours' put
into them - blobs of ore, lakes, icebergs and the crowns of trees lie across the borders of
chunks, so this is the order replayed, too - the same block for block, heightmaps, the marks in
order, the scheduled ticks of springs, lakes and leaves in order. (Some two hundred blocks are
left out: where a mushroom asked for the light beside a chunk the server was lighting - above.)
`--stops=X:Z,...` takes the player to other chunks, for what is rare: around a chunk of sulfur
caves the springs of fifteen chunks were the server's. A fossil (one chunk in sixty-four) and a
well (one in a thousand) were in none of the chunks compared: those two are held to the jar alone.
In a world of another seed (`--seed=7`) one chunk of 352 differs, by four blocks: a mushroom that
the server's light let stand - one of the blocks left out - was in the way of a sugar cane, whose
draws went on differently. The jar's own classes, replaying that order on the stand, differ from
the server in the same four blocks (`feature_probe.py jar`, `diff`): the light of a server is
not a function of the order, and what follows from it is not either.

**Trees** (`tree.cpp`, `tools/mcgen/gen_trees.py`). `TreeFeature` is the largest feature there
is, and nearly all of it is data: a trunk placer (ten types), a foliage placer (twelve), a size
that says how much room the tree needs, a root placer for the mangrove, and decorators (eleven:
bee nests, cocoa, vines on leaves and on logs, podzol round a big spruce, leaf litter, the
propagules of a mangrove, shelf mushrooms). Each type is a function written from its class, and
a tree is a row that names them with their numbers; `FallenTreeFeature` - a stump and the log
beside it - shares the decorators. Three things about a tree are not what they look like:

- *The order of a hash set is part of the tree.* `TreeFeature.place` keeps what it set in four
  `HashSet<BlockPos>`: roots, trunk, leaves, decorations. A decorator is handed the logs and the
  leaves as lists - the sets' order, then sorted by height, which keeps the order of blocks that
  are level - and draws for each: which leaf gets a vine, which log a cocoa pod, follows from
  the order a Java `HashSet` iterates in. That is no order one could name: by bucket of the
  position's hash, in a bucket by arrival, in a table that doubles - and a bucket that grows
  past eight becomes a red-black tree whose order is the tree's doing (a new node stands behind
  its parent, the root is moved to the front), which a crown of a few hundred leaves does reach.
  `worldgen::JavaHashSet` (`java_hash.*`) is that order, written from how OpenJDK's `HashMap`
  behaves - not from its source - and held to a JVM by scripts: 800 of them, positions put in,
  the first taken out, the order read, half of them crowding a few buckets so that buckets
  become trees, are split by a growing table and shrink again.
- *A leaf's distance is whatever `updateLeaves` leaves it at.* After the decorators the tree
  counts how far each leaf is from a log, outwards from the logs: seven sets, a leaf taken off
  the nearest set that has any, its neighbours put into the next. A leaf that is still waiting
  in its set when a neighbour of the same distance is taken is put into the next set *as
  well*, and when it comes off that one its distance is set again - to one more than it is.
  Which of two leaves that touch ends up the farther one is decided by which came off the set
  first: by the hash set's order, again, and by an element taken out through an iterator (which
  leaves a bucket's tree as it is, however small). So a generated tree has leaves whose
  distance is "wrong" - vanilla's are the same wrong, and a leaf at the tree's edge asks for a
  tick that will put it right.
- *The tree tells its neighbours.* The last thing a tree does is
  `StructureTemplate.updateShapeAtEdge`: every face between a block of the tree and a block
  that is not, each told of the other (`BlockState.updateShape`). A leaf asks for a tick, water
  beside a mangrove's root is asked to flow, the grass a trunk took the snow off stops being
  snowy, the upper half of a fern whose lower half became a leaf goes. A hundred classes have
  that method; which a block has is a table (gamedata's owner of the hook), and the classes
  that can stand beside a tree in a world of terrain have a rule in `shape.hpp` - twenty of
  them. Each rule is held to the method itself: 231 states, told of a neighbour in 300 worlds
  drawn at random each, become what vanilla's become and ask for the same ticks. A class
  without a rule is not guessed at: the call is counted (`Region::Counts::unported_shapes`),
  and the tests and the probe hold the count at nothing.

`Math.sin` comes in once more (the limbs of a big oak leave the trunk at an angle that is twice
a float, as a double, times pi): another domain of `WorldgenMath.java`, all 2^24 of its angles
the JVM's. A bee nest is the first block entity a feature fills in - two or three bees, each so
long in the hive; the tag is written as a chunk in the making saves it, and does not reach the
game yet (the nest stands empty there). Held to the jar: every placed feature of trees there
is, in 24 places - forests of every kind, the mangrove swamp, the cherry grove, the dappled
forest, the pale garden - placed again and again on what the attempts before left, 192
attempts that wrote; and whole decorations of nineteen areas, eleven of them wooded.

**Caves** (`cave.cpp`, `tools/mcgen/gen_caves.py`). Nine types of feature, each a function
written from its class, with what it is made of written from theirs:

- *Patches* (`VegetationPatchFeature`, and the waterlogged kind): ground laid over a floor or a
  ceiling, column by column, and a placed feature set on some of it - moss with its azaleas, clay
  with dripleaves in pools. The columns that got ground are kept in a `HashSet` and walked for the
  vegetation with a draw each: `JavaHashSet` again. A carpet of pale moss places itself
  (`MossyCarpetBlock.placeAt`: what it sends up the walls beside it, a side at a time by the
  *level's* random source, not the feature's).
- *The azalea's roots* (`RootSystemFeature`): up from a cave to where a tree may stand, the tree
  (a placed feature: the one tree with a trunk that bends), rooted dirt down the column, roots
  hanging from the ceiling below.
- *Dripstone* (`SpeleothemFeature`, `SpeleothemClusterFeature`, `LargeDripstoneFeature`, with
  `SpeleothemUtils` and `Column`): a single point, a field of them between a floor and a ceiling
  with pools, and the big ones - two cones leaning in a wind. The same classes make the spikes of
  the sulfur caves.
- *Geodes* (`GeodeFeature`): shells by a sum of inverse distances to a few points, bent by a
  noise that is the world's (made of the seed by the 48-bit source; its layers are a table).
- *Lichen and veins* (`MultifaceGrowthFeature`, `MultifaceSpreader`): a block that lies on its
  neighbours' faces and spreads to another face, the block beside, or round a corner - by one
  set of rules for lichen and another for a sculk vein.
- *Sculk* (`SculkPatchFeature`): `SculkSpreader` as a world is made - charges that wander from
  block to block as cursors, turning what a vein lies on into sculk, growing a sensor or a
  shrieker (the first blocks with block entities that many chunks have), leaving veins behind and
  taking them up again; `SculkBehaviour` of sculk, of a vein and of every other block.

A large dripstone's height is where `Math.pow` and `Math.log` come in
(`SpeleothemUtils.getSpeleothemHeight`). Their arguments are doubles - a bluntness that is any
float, over a radius - so there is no asking the JVM about all of them as for the sines, and
HotSpot's answers are within the last bit of the true value without always being the nearest
double. But the height is used as a whole number: it is computed with the C library's functions,
and where it lies within a millionth of a whole number - a thousand million times more than any
two logarithms differ by - with `jmath::log` and `jmath::pow`, which are worked out as sums of
two doubles and rounded once (the nearest double; 11997 of 12000 arguments of a dripstone give
HotSpot's very double, three the one beside it). So the result does not depend on which C
library it was built with, and it is the JVM's whole number unless HotSpot's last bit and ours
differ exactly where the height crosses a whole number: 400 000 heights drawn as the feature
draws them are the JVM's, all of them. Held to the jar besides: every one of the nine types
placed again and again (eight kinds, 2759 attempts, 237 that wrote), and the deep dark, the pale
garden and the sulfur caves among the whole decorations.

**Structure templates** (`template.cpp`, `tools/mcgen/gen_templates.py`). Four placed features
are made of templates: the desert's well (`TemplateFeature`, three of them laid over each other),
the two fossils (`FossilFeature`) and the sulfur spring under its roots of sulfur. A template is
not read from the jar's `.nbt` by a reader of ours: the extractor has the game load it
(`StructureTemplateManager`) and writes each one's blocks in the order `StructureTemplate` keeps
them - whole blocks, then the others, then the ones with a tag, each by height - which is the
order they are processed and set in; and `BlockState.rotate` of every state, of which the
templates need two rows (a bone block's axis). 28 templates, 12 000 blocks.

What is ported of `StructureTemplate.placeInWorld` is what these features use: one palette (and
the draw that picks it, though there is nothing to pick), a rotation about the origin, no mirror,
no entities. Every block goes through the processors before one is set - `block_rot` (a draw a
block), `protected_blocks` (what is in the world stays), `rule` (the first rule that holds says
what the block becomes; `append_loot` gives its block entity a loot table and a seed off a source
made of the block's place) - and a fossil's blocks only within the chunks around its own. Then
each is set: over a barrier where it carries a tag, so that whatever block entity was there is
gone; a block that brings a source of water keeps it, one that can hold water takes what was there
(`SimpleWaterloggedBlock.placeLiquid`), and what took none takes it from a source above or beside
it that the template did not bring. At the end the blocks at the template's edge and their
neighbours are told of each other (`updateShapeAtEdge`, the tree's), and every block that was set
of all six of its own (`Block.updateFromNeighbourShapes`) - which is where a spring's potent
sulfur becomes dry, wet or a geyser by what is above and below it, and a spike of sulfur a tip or
a base.

Two things of a chunk in the making that only these features reach: whether a tick is already
asked for where a block stands (`ProtoChunkTicks.hasScheduledTick`: a hanging spike that is
about to fall is left as it is - `Region::has_block_tick`), and a block entity that is *made*.
A proto chunk has a placeholder for most block entities; `WorldGenRegion.getBlockEntity` makes
the real one of it, and from then on the chunk saves what that one saves, even under a new
placeholder (`ProtoChunk` asks for the entity before the tag - so does `Region::put_placeholder`).
Potent sulfur that was no geyser and becomes one reaches for its block entity to have it count
anew (`Region::reset_countdown`): its tag is `countdown: -1` from then on.

Held to the jar: wells, fossils and springs placed again and again (three kinds, 49832 attempts,
96 that wrote - a well is one attempt in a thousand), with the tag of every block entity; the
rules of `updateShape` that came with them (slabs, brushable blocks, potent sulfur, speleothems:
663 states in all, 300 worlds each, with a tick asked for or not as a draw says); the sets
(`kSetTakesWater` by `placeLiquid` itself, in a level that says yes to everything).

### Features: one order, and the workers (`world/gen_pipeline.*`)

A feature of one chunk writes into the chunks around it, and finds there what the features of
other chunks wrote before. Vanilla decorates one chunk at a time, in whatever order its tickets
come up; its world along the borders of chunks is an accident of who walked where. Here a chunk is
a function of the seed and its place (AGENTS.md, rule 12), so the order has to be one that is the same for
everyone - and one that several workers can keep at once without waiting for each other.

**Four passes.** The plane of chunks is cut into areas of 4 x 4, four times over, each cut
shifted two chunks against the one before: pass 1 at (0, 0), pass 2 at (2, 0), pass 3 at (2, 2),
pass 4 at (0, 2). The task of an area decorates the four chunks in its middle, one after the
other; the nine chunks around each of the four - all a decoration may write to - lie in the area.
A chunk is in the middle of an area in exactly one of the four passes. So "all areas of pass 1,
then all of pass 2, of 3, of 4" decorates every chunk of the world once, each after some of its
neighbours and before the others: one of the orders a vanilla server could have taken. And two
areas of one pass share no chunk, so they can be made at the same time by two workers that know
nothing of each other. (The census of vanilla's own features says the nine chunks are enough:
none reads further. A feature that did would find an empty chunk here.)

**A chunk moves.** A `world::GenChunk` is in one place at a time. An area of pass 1 is where chunks
come from: its task makes the terrain of its sixteen - together, for what they share (above) -,
decorates them and hands them back at version 1; they go to the two areas of pass 2 they lie in, eight to each. And so on: what
an area of pass 4 hands back is finished. Nothing is copied, nothing is counted, nothing is
locked; a worker is handed sixteen chunks and hands sixteen back (`ChunkGenerator::decorate`: one
`worldgen::Region` over the area, the four decorations, the sections that were touched packed
again). What a chunk costs follows from the geometry alone: an area of pass 4 is made of two of
pass 3, those of four of pass 2, those of six of pass 1 - thirteen tasks and the terrain of 96
chunks for the first chunk of a world, where vanilla makes the terrain of 25; a view of 25 x 25
chunks takes the terrain of 1152 where vanilla's takes 841.

**Everything is a cache.** A chunk that is asked for (`GenPipeline::request`) makes its area of
pass 4 wanted, that the areas it is made of, down to the terrain; what is wanted and has all its
chunks is run, what the earliest request needs first, and no more tasks are out than the workers
will come to soon (twice their number) - a task that has been handed over cannot be taken back
when something more urgent turns up. What a task leaves that nobody asked for - the fifteen other
chunks of the area, finished; the halves of areas further out - stays where it is. It is what
the next request beside it starts from: a player who walks on finds half of every area ahead
made already. Until it has lain unasked for ten minutes, or what is kept is more than
`generation-cache-mb` (256 by default, chosen without a measurement; what is out with the workers is not
in it: up to twice as many tasks as there are workers that generate, of sixteen chunks each, which is
some 1.1 MiB as they begin); then the oldest goes, and
is made again if it is ever needed - the same to the bit, which a build with DCHECKs checks
whenever it makes something a second time while the first is still there. A request can be taken
back (`Dimension::forget`, when a view has moved on and nobody else is near): what is wanted is
then worked out anew from the requests that are left, and what was wanted for that chunk alone
is not made ahead of what the player needs where it is now. That goes through everything there is,
so it is done once for all the views of a loop (`GenPipeline::hold` around them).

**Into the world.** The store asks the pipeline where it used to call the generator: a chunk
with nothing on disk - or one of which an import kept only entities - waits with whatever was
read of it (`LoadedChunk::unmade`) until its blocks come, then a worker makes of the two what it
makes of any chunk: palettes of biomes, heightmaps, the marks for its first tick. Chunks still
enter the world in the order they were asked for (the light engine's bookkeeping goes by which
of two neighbours came first); a request that was taken back leaves a gap that is stepped over.
Between two ticks the tick thread no longer sleeps through what the workers finish
(`Workers::wait`): a task's `done` hands its chunks on and starts what they were waiting for at
once, or five stages would take five ticks with the workers idle in between. What is saved is
read, never made again; beyond the saved chunks a world goes on as the same world, their part
in the chunks beside them made from the seed like everything else.

**What starts around.** A generator of structures (`ChunkGenerator::has_starts`) has one thing
more to make, and before any terrain: what starts in a chunk reaches into the chunks around - a
village into the hundred around its meeting point - and each of those needs to know of it before
its ground is made (the ground gives way to a structure) and again when it is decorated. Vanilla
asks for the `structure_starts` of the chunks within eight before a chunk's terrain or features;
what starts in a chunk reads nothing of the world there, so it is a function of the seed and the
chunk. Here it is made a square of 16 x 16 chunks at a time (`world::GenStarts`,
`ChunkGenerator::make_starts`), by one task, and then only read: the terrain of a chunk and the
task of an area are handed the squares a structure could reach them from - nine at most, three a
side (`world::GenAround`) - and wait until all of them are there. A square is the first thing
here that several tasks read at once, which is why nothing changes it once it is made; who holds
it is counted on the tick thread (`Square::pins` for the tasks that are out, `wanters` for the
nodes that are wanted and have it around them), and a square nobody holds is kept, counted and
thrown away with the chunks. A per-thread cache inside the generator would have needed none of
this - and would have had every worker assemble the same village. (One reader has such a cache all
the same: an old chunk that is told its structures' boxes as it is read. "What comes by itself in a
structure", below, says why.)

**What a piece remembers.** In vanilla a piece of a structure is one object for all the chunks
it stands in, and placing it changes it: the first chunk a temple is placed in finds the height
it stands at, a corridor of a mineshaft remembers that it has its spider. The chunks of a piece
are decorated by tasks that share nothing, so what one leaves in the piece for the next is left
in the chunks (`world::GenNote`): with the chunk that was decorated and with those of the eight
around it that the piece stands in too (`put_note`). The next chunk the piece is placed in looks
for it in its own nine, among the chunks of the piece, and takes the one written last
(`latest_note`). For a piece that stands in no more than three chunks a side that is what
vanilla's one object would say, whatever the order chunks are decorated in one after the other:
any two chunks of such a piece have a chunk of the piece beside both, so the later of them sees
what the earlier left, or something newer. And in the order of the passes no two tasks that run
at once decorate chunks of one such piece - the middles of two areas of a pass lie two chunks
apart. (The census of vanilla's structures found no piece with such state wider than 28 blocks;
the tables' generator refuses one that would be.) What starts stays what it was made as.

**What decorating is made of.** Two hundred veins of ore a chunk were two fifths of it. What a vein becomes
hangs on nothing but its spheres, once those are drawn - unless it shuns the air by chance -, so most are
gathered as a bit a block and laid by rows of sixteen (`Region::replace_row`), whatever order vanilla
goes through them in; who keeps a log of what is set, as the golden tests do, has them laid block by
block in vanilla's order, and a test holds the one to the other. The box of a geode is 27 000 blocks of
which a few hundred are of it: by rows too. A place a modifier moves or drops goes on to the next
modifier at once (`Decorator::carry`). What is left is a long tail - trees, sculk and lichen that spread,
patches - of which nothing is more than a few parts in a hundred.

**Held to** the long way (`tests/unit/gen_pipeline_test.cpp`): a generator whose "features" mix
what they read in the nine chunks into what they write - any chunk decorated out of turn, twice,
or beside the wrong version of a neighbour comes out as other numbers, and so does everything
made of it - against the same world made by plain loops, pass by pass. With no worker thread, one
and four; asked in three orders; with nothing kept at all (every chunk from nothing, 96 terrains
each); with requests taken back and made again; and with four thousand requests, second thoughts,
polls and sweeps in an order drawn at random. All of it a second time for a generator with
structures: one starts in every fifth chunk or so and stands in one to three chunks a side, the
terrain of a chunk is made of what stands in it (a square that was not handed over, or the wrong
one, shows), and a piece learns as it is placed - a "height" from the first chunk, a "flag" from
whichever chunk's draw sets it - and puts what it knows into every chunk after; the long way
keeps a piece as vanilla does, one object, and the pipeline's notes must come to the same chunks.
That the notes say what one object would for *any* order of decoration is a test of its own
(`NotesAreWhatASharedPieceWouldKnow`: forty orders drawn at random). The same through a `Dimension` with a directory
(`store_test.cpp`: order of arrival, a chunk that is forgotten, a world that is read back and
goes on). And `a_world_is_the_same_whoever_makes_it`: two servers of one seed, one with three
workers and one with all there are, send their clients the same bytes. The task itself - the
generator's `decorate` over an area of real terrain - is held to the jar's classes with the
decorations above ("ported": nineteen areas, 4154 features).

### Structures: where they start (`structure.*`, `starts.*`, `tools/mcgen/gen_structures.py`)

No structure is made yet. What is there is everything that decides *where* one would be, which
is settled before any structure is asked a thing - and so could be held to a vanilla server
with nothing ported.

**The statuses.** A chunk of 26.3 goes `empty -> structure_starts -> structure_references ->
biomes -> terrain -> features`. What starts in a chunk reads no chunk at all: the seed, the
climate, and columns of terrain it has the generator compute for it. The terrain and the
features of a chunk then need the starts of the chunks within eight (which is what the squares
of the pipeline are for, above).

**The sets.** A structure belongs to a structure set, and the set says in which chunks one of
its structures may start (`data/minecraft/worldgen/structure_set/`, tables: `gen_structures.py`).
Seventeen of the overworld's eighteen sets are spread at random
(`RandomSpreadStructurePlacement`): the plane is cut into squares of `spacing` chunks, and in
each one chunk is drawn - from the seed, the square and the set's salt, with a 48-bit source -
`separation` chunks at least from the square's far edges; linear, or the mean of two draws
(monuments and mansions). A set with a `frequency` under 1 is then thinned out, in one of four
ways that are four accidents of history and are kept as they are: the default seeds its source
with the salt where the x goes; the outposts' takes the chunk in sixteens, as ints, against the
seed, throws a draw away and takes one in five; buried treasure has a salt of its own, 10387320;
mineshafts compare a double. And an outpost may not lie within ten chunks of a chunk the
villages' set picks (`ExclusionZone` - of where that set's starts *may* be, not of where a
village is). The eighteenth set is the strongholds, in rings
(`ConcentricRingsStructurePlacement`): 128 places drawn from the seed alone - the angle a
double, `Math.cos` and `Math.sin` of it `jmath`'s - and each then moved to a biome a stronghold
prefers, if one lies within 112 blocks: `BiomeSource.findBiomeHorizontal`, 3249 cells asked
through a context with caches of the search's own, the first that fits taken and every later
one instead with one chance in as many as were found. Vanilla finds all 128 when a world is
loaded. Here the rings are made with the world (`StructurePlacements`, which nothing changes
afterwards and every worker reads), and where a stronghold moved to is found when a chunk
within its reach is first asked - by the thread that asks, for itself (`RingSearch`): two
threads find the same place, and nothing is shared that changes. For whoever throws an eye of
ender all 128 are found once more as the overworld's game begins, a few milliseconds of a
worker at a time (`Game::find_strongholds`), and kept by that game.

**What a chunk tries** (`create_structures`: `ChunkGenerator.createStructures`). The sets of
the world, in the order of the registry; of a set that has the chunk, its one structure - or,
where it has several, the one a draw picks by weight (a source seeded with the seed and the
chunk), and when that does not start, a draw among the rest, until one starts or none is left.
Which structure starts where is therefore a matter of what *fails*, and a structure that is not
ported cannot simply be skipped. It is in the world as vanilla has a structure whose biomes a
data pack emptied: tried, never started - and a set none of whose structures can start anywhere
is none of the world's sets (`possibleStructureSets`). That is a world a vanilla server can be
given, which is what the probe holds a world of some structures to. One thing more follows: the
structures a chunk tries all ask the climate through one sampler, whose caches answer by what
they were asked before, so a structure left out of a set would leave its questions out and the
next would be told otherwise than in vanilla. A set is ported whole (the generator stops at one
ported in part); a set left out whole is not tried, there as here.

**What a start asks.** `StartClimate` is the chunk's one sampler as a start uses it: the biome
of a cell asked at a point (`createResolver`), and whether a column has one of the structure's
biomes anywhere (`couldStructureExistInColumn`, new in 26.x: the column's climate as one volume,
before any height is computed) - two ways to ask that do not give the same bits, through caches
that remember, in the order they come. `base_height` and `base_column` are
`NoiseBasedChunkGenerator.iterateNoiseColumn`: a context for the one column, its density as a
volume of 1 x 384 x 1, the aquifer from the top down. The terrain as `doFill` would leave it -
no surface, no cave, and no structure bending it.

**What starts, as bytes** (`starts.hpp`). A square of starts is made by one task and read by
many, so it is bytes without pointers: a count, the records of its starts - the chunk, the
structure, the box around its pieces (twelve blocks wider each way where the terrain gives way
to the structure, as `StructureStart.getBoundingBox` has it) - and what each start holds, named
by its distance from the beginning. A chunk's references are not kept anywhere: they follow from
the squares around it (`References::collect`: every start within eight chunks whose box reaches
into the chunk). Their order matters twice - two mineshafts that reach into one chunk are placed
from one random source, and the ground's bend for two structures is a sum of floats - and
vanilla's is two orders. Of one structure it is the order a fastutil `LongOpenHashSet` gives
the chunks, added x by x and z by z: a fact, ported (`java_hash.*`: the mix, the table that
doubles, the walk from its last place to its first, the chunk at 0, 0 as the set's "null key"
ahead of all) and held to the real set. Between structures it is the order of a `HashMap` keyed
by objects without a hash of their own - where the JVM put them, different in every run of a
server. Here it is the order of the registry.

**The ground gives way** (`beard.*`: `Beardifier`). Where a structure with a terrain adaptation
stands - villages, camps and outposts ("beard_thin"), the ancient city ("beard_box"), trail
ruins and strongholds ("bury"), trial chambers ("encapsulate") - the chunk's density gets one
term more, the last (`router/finalDensity` is `min(...) + bound("minecraft:beardifier")` in the
compiled program; `Sampler::bind_beard` is the binding, `NoiseChunk` makes it for a chunk and a
column never has one). It is a sum of floats: of each piece near the chunk, by how far the block
is from the piece's box and from its ground - ground under a floor and air over it, weighed by a
kernel of 24 x 24 x 24 and an inverse square root that is `Mth.fastInvSqrt`'s one Newton step,
or stone within six blocks of what is buried, twelve of what is enclosed - and then of each
joint between two pieces of a jigsaw. The kernel is `(float) Math.pow(e, -d^2 / 16)`, and
`Math.pow` is HotSpot's own: the 13824 floats are taken from the JVM (`beard.bin`), not
computed. As everywhere there are two ways to ask, and `Beardifier` has both written out: a
value is nothing outside the box of everything it holds, widened by 24; a volume fills the
range of its indices that box covers, which for a volume of cells four blocks apart begins up
to three blocks before the box. Held to the jar's class, made of pieces and joints drawn at
random: 2880 values and 120 volumes (a chunk's, as `doFill` asks, and a coarse one), and the
kernel itself. Nothing makes a `Beard` of a chunk's starts yet - no structure has pieces - so
the terrain is what it was: the golden chunks, and the 352 a vanilla server saved
(`compare.py terrain_probe`), do not differ.

**Structures made by code** (`pieces.*`). The first four are in the world: buried treasure, the
swamp hut, the jungle temple and the desert pyramid. A structure of this kind is two things. How it starts (`make_start`, which is
`Structure.generate`): a source of its own from the seed and the chunk, the class's
`findGenerationPoint` - is one of its biomes anywhere in the column at the chunk's middle, how
high is the sea's floor or the ground there - then the biome of the place it found, and only
then its pieces, so that what they draw (the way a hut is turned) is drawn last. And what
placing a piece in a chunk does (`StructurePiece.postProcess` of its class), written on
`Placing`, which is what `StructurePiece` gives its classes to build with: a box, a direction,
coordinates of the piece's own that the direction turns into the world's, `placeBlock` -
which sets nothing outside the chunk that is being decorated (`getWritableArea`: the chunk,
from one block over the world's floor), mirrors and turns the state (left for right when the
piece looks south or west, a quarter clockwise when it looks west or east: tables of every
state, taken from the JVM), lets a fluid that is there run and marks a fence or a torch to take
its shape later - `generateBox`, `fillColumnDown`, `createChest` with `reorient`. The treasure
looks down from the sea's floor for a block on stone or sandstone and packs the chest in sand;
the hut finds its height as the mean of the ground under it and stands on logs that go down to
it.

A piece here is what its structure made it, and never changes: what vanilla's piece learns when
it is placed - its height, that its chest is set - has to travel with the chunks as a note
(above). The treasure, the hut and the temple need none, for each stands in one chunk (a hut is
7 by 9 at its chunk's corner, a temple 12 by 15). Their pieces are saved by vanilla with what
placing left in them; the tag `write_start_tag` writes is the piece as it was made, which is
what a chunk that is not decorated yet has, and what the jar's classes are compared with.

**The temple and the pyramid** are `SinglePieceStructure`s: they start where no corner of
their footprint lies under the sea. The temple's walls are cobblestone, mossy or not by a draw
a block (`MossStoneSelector`) - a draw for every block of a box, whether the block lies in the
chunk or not, so the stones do not depend on the chunk; its two dispensers and two chests name
their loot with a seed from the decoration's source. The pyramid is 21 blocks square and stands
in four chunks, the first piece that does: it comes to stand on the lowest ground under any of
it as the *first* chunk it is placed in finds that ground (`updateHeightPositionToLowestGroundHeight`
reads the heights of all four chunks), lowered by up to two blocks - a draw every chunk makes
and only the first one's counts. That height, and where the box stands since, is the note the
four chunks pass on (`place_desert_pyramid`: `Region::latest_note`, `put_note`). Everything
else the piece seems to remember it does not need to: a chest is set where it lies in the chunk
and is not set twice; the places of the cellar's sand and the one place in its roof are worked
out again in every chunk, from the box alone. What is not the same in every chunk is the
cellar's roof and its blocked stairs - sand or sandstone by the *region's* source, which is the
chunk's own (26 draws a chunk) - and that is vanilla's: the roof is laid a chunk at a time.
When the piece stands, `DesertPyramidStructure.afterPlace` decides the sand: the cellar's
places in the order of `Vec3i.compareTo`, shuffled by a source made from the seed and the
middle of the pyramid, the first five to seven suspicious - each with the loot table of the
pyramid's archaeology and a seed that is its own position - the rest plain sand. (One thing is
not followed: a pyramid whose lowest ground lies under y 0 - over an open ravine to the deep -
finds its height anew in every chunk in vanilla, and gathers the sand of every height it had;
here it finds the height anew too, and takes the sand of the last.)

**Mobs.** A hut makes a witch and a cat. Each is put into its chunk as the tag it is to be made
of - what it is, where it stands, that it stays (`Region::add_entity`, `GenChunk::entities`) -, and
the game makes the two when the chunk first ticks ("Who lives in a structure", below). What
`Mob.finalizeSpawn` makes of them is in the tag: it draws from the *region's* source - how far the
mob follows, whether it is left-handed; a cat then its look, among the variants a cat in a hut
can be, and its voice - and that source is one for the whole decoration of a chunk. A patch of
sculk under the swamp asks it later. So it is drawn where vanilla draws it
(`worldgen/mobs.cpp`), and the script holds the source after every chunk to vanilla's.

**Where a tree meets a wall.** A tree tells the blocks at its edge that it is there
(`updateShapeAtEdge`), and so does a template. Until now nothing stood in a world that such a
block's class had more to say about than "leaves keep their distance"; a hut's roof is stairs
and its porch a fence. Stairs look at their corner again, a fence grows an arm to a log, a chest
joins a half that reaches for it: three rules more in `worldgen/shape.hpp`, the first two the
game's own (`world/shapes.hpp`: one port of `StairBlock.getStairsShape` and of
`FenceBlock.connectsTo` for both), all three held to the methods in worlds drawn at random with
the rest.

**Held to the jar** (`WorldgenStructures.sites`): of each ported structure the first two starts
around the origin of two worlds - sixteen sites - worlds that have the ported structures and no other, which is
what a stand of fewer structure sets is. Of every site, what starts in the squares of 16 x 16
chunks a task there is handed, each start as the text of its tag; then the area of 4 x 4 chunks
with the start's chunk at (1, 1): its terrain, its inner four decorated by the game's own
`applyBiomeDecoration`, structures and features - and of the sixteen chunks the blocks,
heightmaps, marks, ticks, the block entities with their tags, the entities with their places,
and after each chunk the next long of the region's source. The test makes the same twice: by a
decoration's own steps, and as one task of the generator's. **And to a vanilla server**
(`structure_probe.py ported`, `compare.py structure_probe`): a world whose data pack leaves the
structures that are not ported without a biome, the player five chunks east and south of each
start, the server's order replayed - 707 chunks saved before they were chunks of the world,
none different; seven starts (two treasures, two huts, two temples, a pyramid), the same but for
what placing left in their pieces; the witches and the cats where the server put them; and the
83 attempts of that world's chunks, the same.

**In the game.** Nothing new is needed for a chest - a block entity generation made is the
game's when its chunk arrives, as a monster room's chest is - and a chest that names its loot is
kept as its tag until loot is drawn (`a_structure_is_in_the_world`: the treasure four chunks
from where a world begins, at the block vanilla buries it).

**A world has the structures it was made with.** `generate-structures` (vanilla's
`WorldOptions.generateStructures`) says whether a world that is made new has structures: the ones
this server makes on that day, by name in `world.json`. The world has those ever after - a
structure that came to the server later would end at the edge of what was there before it - and
a world from before the key has none. A world that names a structure the server does not make
is not taken.

**Held to the jar** (`worldgen_structures.bin`, `tests/unit/structure_test.cpp`): every chunk of
three regions - around the origin, far out, and near the world's edge - that is a set's, for
each of the eighteen sets and three seeds (2066 chunks); the 128 strongholds of the three
worlds; 752 columns of terrain, two heightmaps and the hash of all 384 blocks of each; 1280
questions about biomes in sequences of eight through one sampler; eighty sets of chunks in the
order fastutil walks them. A chunk's references are held to the long way - every chunk within
eight asked for its starts - over squares drawn at random. **And to a vanilla server**
(`structure_probe.py attempts`): its flight recording has every attempt at a start
(`minecraft.StructureGeneration`) and every chunk that was given its starts; told how each
attempt ended, `create_structures` must try the same structures in the same order in each of
them, and none in the others - 1631 attempts at all 48 structures of the overworld in 31485
chunks of a world without a data pack, none different.

### Structures: the other forty-four

All forty-eight structures of the overworld are made. What each kind added to the four above:

**Pieces that draw their children** (`mineshaft.cpp`, `stronghold.cpp`). A mineshaft's room draws corridors, crossings and
stairs from its walls, each of which draws what follows it; a stronghold goes on from every door of every piece, with the piece
drawn by weight among the kinds that may still come - the weights and counts vanilla keeps in static fields are the start's own
here (`Building`), since two starts are made on two workers - and is thrown away and made again from the next seed until it has a
portal room. What a piece keeps besides its box is `Piece::own`; what does not fit - a room's entrances - lies behind the pieces in
the start's bytes. A piece that learns something in one chunk and needs it in the next (a corridor's one spawner) leaves a
`world::GenNote`; where the thing lies in one chunk (a stronghold's chests, its spawner) there is nothing to remember.

**Templates** (`template.*`, `template_pieces.cpp`). The jar's 1511 structure templates are in the tables as the game holds them:
blocks by palette, what each block entity saves once it has read its tag (asked of the game's own classes by the extractor),
markers, jigsaws as the game parses them, entities as tags. `TemplatePlacer::place` is `StructureTemplate.placeInWorld`: the
palette drawn, the processors (a row a processor: ignore, rot, rule with its tests and loot, age, capped, gravity, jigsaw
replacement), the barrier a tagged block takes the place of, the seed drawn for every container, water kept in what is put into
it, shapes updated or known. The igloo, the wrecks, the ocean ruins, the ruined portals and the woodland mansion are pieces of
this kind, each with what its class does around the template.

**Jigsaw** (`jigsaw.cpp`, `tools/mcgen/gen_jigsaw.py`). Twenty-seven structures are assembled of the elements of template pools:
`JigsawPlacement` statement for statement - the lists shuffled with the start's source in vanilla's order, room as a box less the
boxes taken out of it, the expansion hack, pieces that lie on the ground, junctions, placement priorities, the pools a start's
seed gives other names. A start saves each piece with its element's tag as the game wrote it. The mobs that stand in a village's
templates are put into the chunk as their tags, turned and moved with the template, and what `finalizeSpawn` of each kind draws from
the region's source is put over what the template saved - so whatever asks that source next goes on as it does in vanilla.

**The ocean monument** (`monument.cpp`) is one piece in a chunk's file; its rooms are made of the piece's source every time it
is read (`OceanMonumentStructure.regeneratePiecesAfterLoad`). Here they are made once, with the start, and kept behind the piece
as pieces of their own: a grid of rooms, walls closed at random while every room still reaches the entrance, and the rooms that
are left dealt to the kinds that fit.

**The woodland mansion** (`mansion.cpp`, `template_pieces.cpp`) is planned whole before a piece exists: a grid of cells in which
corridors are dug and what they touch becomes rooms, twice for two floors and once more, smaller, for a third; then a placer
walks the grids and names a template for every wall, roof, carpet and room. The plan is a list of templates; the pieces are
ordinary template pieces, with the mansion's markers (a chest that looks the way the marker says, an evoker, a vindicator,
allays) and the cobblestone `afterPlace` sets under it.

**The bodies of the monument and of the mansion's plan** were not typed in: `mcgen.py pseudo` of the classes was turned into
C++ statements by a script (loops and conditions put back from javac's patterns), then mended and named by hand. They read as
vanilla's do, call for call, on purpose - a difference from the jar is a difference from a line that can be found.

**Who lives in a structure** (`worldgen/mobs.*`, `server/mobs/structure_mobs.cpp`). A chunk in the making keeps the entities of its
structures as tags in vanilla too - saved once their `finalizeSpawn` (`STRUCTURE`) is done -, and has them loaded when it becomes a
chunk of the world (`ChunkStatusTasks.full`: `EntityType.loadEntitiesRecursive`, which finalizes nothing again). Here the generator
writes the same tags, they go with the chunk as a part of its own (`Chunk::made_entities`, on disk since version 5 of its bytes), and
the game makes them when the chunk first ticks, before its herds (`Game::make_generated_entities`): no worker sees the game, a chunk
is still a function of the seed and its place, and nobody is made twice - a chunk that leaves before it ticks keeps its tags. What
finalizeSpawn takes from a source that nothing seeds (`Zombie.handleAttributes`: the zombie's own) is taken from one made of the place.
Whatever lives is made. What has no mind here - a villager, a witch, a cat, an evoker, an elder guardian, a piglin - is a body that
stands there as `/summon` makes one: it is seen, hit and looted, and keeps what its class saves. An item frame and a cushion are made
too (`docs/conventions/placed-entities.md`): a frame is what holds the elytra in an end city's ship; and so is a mineshaft's minecart with
its chest - one of an old chunk too, whose tag waited for it. What does not live and has no
entity here stays a tag in the chunk, and is asked about again whenever
the chunk begins to tick, so the day it can be made it is. Who came riding is seated on its mount (`Passengers`).

**What comes by itself in a structure** (`worldgen/spawn_boxes.*`, `Chunk::structure_boxes`; `Game::spawns_at`). Vanilla keeps every
start in the chunk it begins in and a reference to it in each chunk it reaches, for as long as the world is there, and its
`NaturalSpawner` goes through their pieces at every attempt. Here a start is gone when the chunks about it are made. Six structures
have lists of mobs of their own, and what is asked of them is only where they are: so a chunk keeps the boxes of those six, cut to
itself, eight bytes each - nothing is looked up in another chunk, and a chunk that has none, as most, costs an attempt one test. They
are a function of the seed like the blocks, so a world that was made before chunks kept them is told them by its generator, chunk by
chunk as they are read; what a vanilla world says of its own is read when it is imported.

That reading asks for squares of starts outside the pipeline, and each worker keeps the last sixty-four it made for it
(`BoxedSquares`, generator.cpp), by seed, preset and set of structures. So a square is made once a worker, not once - which is what the
pipeline's own squares are there to avoid. Three things make it right here: a chunk asks once in its life, for the answer goes into its
file; that it has to ask is known only when its bytes have been read, so to wait for a square that another task makes it would have to
go to a worker twice, and every chunk of an old world with it; and such a square is cheap beside one of the pipeline's, for of its 256
chunks only the one or two are worked out in which one of the six structures may start. How many are kept matters more than who keeps
them: by calculation a flight at a view of thirty-two chunks over 9,384 old ones is over 68 squares, of which three workers that keep
eight each make 8,403, and with thirty-two 204. Sixty-four leaves room for more players, and for two dimensions at once.

**Held to a server.** `compare.py structure_probe` holds all of it to a vanilla server: every start as the tag a chunk saves,
every list of references, the entities by kind and place, and the blocks of every chunk the server saved before it was a chunk
of the world. Where a chunk differs, `structure_probe.py window` asks whether the generator is wrong or the replay (it replays
the server's steps around the chunk with the jar's own classes too): in the run that entered the villages eight chunks of 5545
differed, and around all of them the jar's classes gave what `src/worldgen` gave - what the server did there its flight
recording does not tell, and it is not known. `structure_probe.py people` sends a bot to a village, a hut, an igloo, a mansion, a ruin
and a monument on both servers: who stands there, where, and how each looks.

### What is there, and what is not

There: biomes, and all of the `terrain` status - the shape of the ground with its aquifers
(`doFill`); the surface, bedrock, deepslate and the ore veins (`buildSurface`); the caves and
canyons of the carvers (`generateCarvers`).

And of the `features` status: ores, disks, springs, lava lakes, magma, forest rocks, ice
spikes, icebergs, blue ice, snow and ice, the plants that are one block (or two), what grows
in a column, vines, corals, the big mushrooms, trees with what hangs on them and lies under
them, what grows in caves - moss, dripstone, geodes, lichen, sculk - monster rooms, and what
is made of structure templates - the desert's well, fossils, sulfur springs: all 171 placed
features of the biomes, in every chunk of a world.

**Block entities of generation.** A feature that sets a block with a block entity leaves a
record with the chunk it is making (`world::GenBlockEntity`): only that one is there - what
vanilla's `{id: "DUMMY"}` says - or, where the feature fills it in, its tag as a chunk in the
making saves it (`BlockEntity.saveWithFullMetadata`): a monster room's spawner with the mob drawn
for it, its chests with the loot table they name and the seed drawn for each, a tree's nest with
two or three bees and how long each has been in, the suspicious sand of a well with the loot
table a processor gave it and a seed drawn from where it lies. The tags are held to the jar's
(the golden test) and to a vanilla server's with the rest of a chunk (`feature_probe.py`). When the chunk arrives the game takes them over
(`ChunkParts::made_block_entities` -> `Game::read_made_block_entities`) as it takes an imported
world's: a chest, a furnace or a sign it can read becomes its own, anything else is kept as the
tag and written with the chunk - so a dungeon's chest is there, with its loot table unrolled,
until loot tables are (`a_world_of_terrain_comes_back` asks a spawner, a chest and a nest what
they hold, before a restart and after). One that generation only knew to be there, of a block the
game has no class for - the potent sulfur of a spring - is kept with no tag: its place and its
type, listed for clients and written with the chunk (a kept record of no bytes), and `/data get`
says that what it holds is not known here (`potent_sulfur_of_a_spring_is_kept`).

Not there yet: what of a structure is an entity, does not live and is not made here: tags the chunk
keeps -, and the mobs of its spawn list (`docs/conventions/spawning.md`, "Left out"). Beyond those: only the preset `normal`; an
imported vanilla world does not go on with this generator yet.

## NBT and text components (src/nbt/, src/text/)

### A tag stays the bytes it is (`nbt::Doc`, `nbt::Writer`)

NBT is the tag tree of vanilla's saves and of everything structured in its protocol: text
components, block entities, custom item data. Vanilla loads a tag into objects - a `HashMap` per
compound, an object per number. Here a tag is never anything but its bytes:

- **Reading** (`nbt::Doc::parse`) is one pass that checks the bytes the way `NbtIo` loads them
  and leaves a *tape*: a 20-byte record per tag - its type, where its payload starts and ends,
  which record follows its subtree. Numbers inside lists and arrays get none; their place is
  arithmetic. Any tag is then reached, and any subtree skipped, without reading bytes twice:
  finding a compound's entry is a walk over its entries' records, not over what they hold. A
  `nbt::Tag` is a 16-byte view (document, record) with vanilla's accessors on it: a number as
  `Number.intValue()` hands it out, a list's elements as `ListTag` holds them.
- **The loader's rules are vanilla's**, each read from the jar: 512 compounds and lists deep;
  strings in modified UTF-8 as `readUTF` takes it; a name read twice keeps its last value; a
  compound in a list that holds nothing but a tag named "" stands for that tag (how a list of
  mixed types travels); and `NbtAccounter` - every tag is charged what vanilla takes its Java
  object to weigh, and a tag from a client may weigh 2 MiB. The quota is also what bounds the
  tape: a megabyte of empty compounds is fifty in vanilla's books and refused, here as there.
- **Writing a tag back** (`Doc::write`) gives the bytes vanilla writes for the tag it loaded -
  repeats gone, list elements wrapped only where the list is mixed, an empty list without a type -
  with one deliberate difference: a compound's entries go out sorted by name. Vanilla writes
  them in the iteration order of its `HashMap`, which depends on the order they arrived in and
  tells a reader nothing. Sorted, equal compounds are equal bytes - which is how the patch store
  sees that two stacks carry the same data.
- **Building** (`nbt::Writer`) appends to a `ByteBuf`, one capacity check per tag.

Strings are compared and copied as bytes. That is exact for the bytes Java writes
(`Doc::plain_strings`); a document that spells a character another way - a raw NUL, a letter in
two bytes - only comes from a hand-made client, and callers refuse it rather than normalise it.

### A tag as text (`nbt/snbt.*`, `nbt/ops.*`, `text/nbt_text.*`)

SNBT is NBT written out: `{Items:[{Slot:0b,id:"minecraft:stone"}]}`. A command line carries
tags that way, and `/data get` shows them that way.

- **The reader** (`nbt::read_snbt`) is a port of `TagParser` and the grammar behind it
  (`SnbtGrammar`, 26.3) *rule by rule* - every alternative in vanilla's order, every place it
  gives up and goes back, every "cut" after which it does not try the next one. That is not
  for the tags that are right: a simpler parser reads those as well. It is for the ones that
  are wrong. Vanilla's parser keeps every reason it failed for at the furthest character it
  got to and throws the first of them (`ErrorCollector.LongestOnly`), and which reason is first
  is an accident of the order things were tried in: `{a:5` is answered "Expected literal ."
  (a float was tried before the closing brace), `[70000s]` "Expected literal b|B" (a signed
  type before the short it is too big for), `[2147483648]` "Expected literal ." where
  `[2147483648i]` is told the number does not fit. A client shows that message under the line
  being typed, so the order is the specification. Whitespace is skipped before every token,
  inside a number too (`- 5 b` is a byte); `0x`, `0b`, `_`, the `u`/`s` prefixes of a type,
  `bool(...)` and `uuid(...)`, lists of mixed types, the escapes of a string are 26.x's. A
  number Java's parsers refuse is refused in their words (`Value out of range. Value:"300"
  Radix:10`) - printed by the JDK and copied into the tests. The parser's cache of results is
  left out: it changes no result and not which error was stored first.
  A tag that was read becomes bytes in the network form, lists as `ListTag.write` writes them.
- **Not vanilla's**: `\N{...}`, a character by its Unicode name, is never a name here (it would
  take Java's table of them); a tag nests 512 deep at most (vanilla's parser has no limit but
  its stack); a string over 65535 bytes is refused when read, where vanilla fails writing it.
- **The printers**: `nbt::print_snbt` is `Tag.toString()` (entries sorted, strings quoted as
  `StringTag.quoteAndEscape` quotes them), `text::pretty_nbt` is `NbtUtils.toPrettyComponent` -
  the coloured tag of `/data get`, one component a token, folded after 128 elements and 64
  levels. Its compounds come in the order of vanilla's `HashMap` (`nbt::map_order`:
  `String.hashCode`, the table's size, bucket by bucket in the order of arrival), so the order
  our own writers put entries in is vanilla's order of `put` (server/save/saved_tags.cpp). Floats are
  `Float.toString` (`base/java_number.*`: the shortest digits that read back, two at least,
  the exponent form below a thousandth and from ten million).
- **Two tags** (`nbt/ops.*`): `equal` (`Tag.equals`), `matches` (`NbtUtils.compareNbt`: a
  compound may hold more than is asked, a list too, in any order - what `nbt=` and a path's
  `{...}` ask), `merge` (`CompoundTag.merge`). Nothing changes a tag where it lies; what makes
  a new one writes it out.
- **Paths** (`nbt::Path`, read by `cmd::parse_nbt_path` from `NbtPathArgument`): six kinds of
  node, evaluated over the tape - a list's elements, an array's numbers - into views of the
  tags they name. Only reading: `/data` has no `merge`, `modify` or `remove` here.

Compared with a vanilla 26.3 server by `tools/vanilla/command_probe.py`: some 130 lines of
`/data get`, `/tellraw` and `nbt=` - 50 of them tags that are wrong in a way of their own - with
every answer and every error and its place the same. What differs is under "Commands".

### A text component is read by a codec, not by a layout (`text::transcode`)

A component has no wire layout. It is a tag that `ComponentSerialization.CODEC` makes sense of -
`"hi"`, `{text:"hi"}`, `["hi"]` and `{type:"text",text:"hi",anything:1}` are one text - and a
vanilla server passes none of these on: it decodes the tag into a `Component` and encodes that.
For a server that stores wire bytes this is the whole problem: stacks named `"hi"` and
`{text:"hi"}` have to be one stack, and no client may be sent what another client spelled.

`text::transcode` is that round trip without the object. It reads the tag as the codec does -
the branches of an `Either` in their order, contents without a `type` matched as "the first
type that fits" (text, translatable, keybind...), optional fields strict or lenient as declared,
`Codec.BOOL` taking any number - into a flat description (contents, style, children, arguments;
the strings stay in the document), and writes the tag the codec writes: plain text collapsed to
a string, colours and identifiers in vanilla's form, lists wrapped as `ListTag` wraps them. And
in vanilla's order: a compound is a `HashMap` there, so its entries leave bucket by bucket -
`color` before `text` before `bold` - and move when a thirteenth entry makes the table grow.
`map_order` reproduces that from the names' hash codes, so the bytes are the ones a vanilla
server sends.

That claim is measured, not read off the jar: a codec's behaviour is the sum of many small rules
of DataFixerUpper, and one of them misread makes other bytes. `tools/vanilla/component_probe.py`
puts 221 stacks into a bot's hand on a vanilla 26.3 server and on this one - every spelling
above, each style field alone and all of them at once, the colours, the numbers a flag may be,
click and hover events, lore, books, signs, custom data, and for each what is wrong with it -
and compares what a second bot is then shown:

| | cases |
|---|---|
| the same bytes sent on, or the sender thrown out by both | 193 |
| vanilla takes it, this server does not read it and refuses the stack (the list below) | 20 |
| vanilla throws the sender out, this server only refuses the stack (URLs `java.net.URI` rejects, a shadow colour of three floats) | 6 |
| the same compound, entries by name instead of in HashMap order (custom data) | 1 |
| an empty lore: vanilla drops what the item says by default, a patch is not held against the defaults here | 1 |

Nothing is taken that vanilla throws out, and nothing thrown out that vanilla takes. (The probe
found one such case: an entity type that does not exist is a pig to vanilla, not an error - its
registry has a default.)

Not read, and answered "unsupported" (the stack is refused): the contents score, selector, nbt
and object (a selector is a parser of its own); the hover events `show_item` and `show_entity`;
the click events `show_dialog` and `custom`; a shadow colour given as four floats; a URL that is
not plainly one (`java.net.URI` decides those; `http(s)://host[:port]/path?query#fragment` in
RFC 2396's characters is taken).

### What it costs

`bench nbt`, `bench text`, `bench item` (i5-9300H, `release`):

| | |
|---|---|
| read a chest of 27 stacks: 2.5 KiB of tags, 160 records (3.2 KiB) of tape | 2.6 us (0.95 GB/s) |
| find one of its entries by name | 42 ns |
| write it back, names in order | 4.5 us |
| build the same chest with the `Writer` | 0.8 us |
| a styled name - colour, flags, a hover text, a child - through the codec | 0.6 us |
| read a stack with a plain name from a client | 0.3 us |
| read a stack with a styled name and two lines of lore | 2 us |

All of it is paid once, when a client hands the stack over (`set_creative_mode_slot`). From then
on the stack is the 8 bytes it always was, and its text is bytes to copy. A stack with a plain
name costs what one with two plain components costs: the patch store, not the tag.

## Commands (src/server/commands/command.*, command_args.cpp, commands.cpp, console.*)

### The tree is Brigadier's, because the client has a copy

A client is sent the command tree (`commands`) and reads every line against it while it is
typed: what it colours as valid, what it completes, which usage it shows. So the tree here is
not ours to design. `cmd::Registry` is `CommandDispatcher`: literal and argument nodes, children
in the order they were added, a node that redirects (`tp`), a command on the nodes a line may
end at - and `Registry::parse` is `parseNodes`, read from brigadier-1.3.11.jar: a literal child
spelled like the next word shuts out its argument siblings; argument siblings are all tried;
among the readings the one that used the whole line wins, then one without errors, otherwise
the first tried; what is reported is the one exception of the last node if there was exactly
one, else "Unknown or incomplete command" (nothing matched, or the line ended early) or
"Incorrect argument for command", at the cursor the reading stopped at. `error_context` is
`Commands.finishParsing`: the ten characters before that cursor, the rest underlined, `<--[HERE]`.
None of this is guessed at by a test client: `tools/vanilla/command_probe.py` types some 120
lines, right and wrong, at a vanilla server and at this one and diffs every answer.

### A command is a line and a function

    r.add("give <targets:players> <item:item> [<count:int(1)>]", cmd::kGamemasters, &give);
    r.add("teleport <targets:entities> <location:vec3> [<rotation:rotation>]", cmd::kGamemasters, &teleport);
    r.add("fill <from:block_pos> <to:block_pos> <block:block_state> [(outline|hollow|destroy|strict)]", ...);
    r.alias("tp", "teleport", cmd::kGamemasters);

A word is a literal, `<name:type>` an argument, `(a|b)` one literal of several, `[` makes what
follows optional. Lines that begin alike share their nodes, so a command is written out the
way its usage reads, one line per form, and the tree that results is the one vanilla's builder
chain makes - names and order included, which is the part a client shows. The types
(`cmd::Type`) are vanilla's argument types that have a parser here; each is the port of its
class (`command_args.cpp`), with its errors and the cursor it leaves them at.

A handler is `i32 (*)(cmd::Invocation&)` and a `void*` of its own. It reads what was typed by
name (`in.integer("count", 1)`, `in.has("hollow")`, `in.value("pos")`), asks the game what a
name stands for at that moment - a selector is kept as parsed and resolved when the command
runs, as `EntitySelector` is - and answers through `in.success(text, broadcast)` or
`return in.fail(text)`. No templates, no captures, no exceptions: this is the surface a plugin
gets. A Lua plugin's command is the same `add` with one C trampoline as the handler and the
script's function as `user`; adding or removing a command bumps `Registry::version()`, and the
tick that sees it sends everyone their tree again.

The server's own commands are written against exactly this (`Game::Commands`,
`server/commands/commands.cpp`), which is how the surface was found to be enough.

### Who may, and who hears

Permission levels are vanilla's five; a command's root node has one, a source has one, and a
node the source may not use does not exist for it - not in `parse`, not in the tree it is sent
(`Commands.sendCommands`; one encoding per level, cached until the tree changes). Operators
are `ops.json` in vanilla's format, read at start and written by `/op` and `/deop`; an operator
gets `op-permission-level`. A client is told its level by entity event 24 + level, then sent
its tree - at join, and whenever the level changes.

The console is the other source: a thread blocks on stdin and hands lines to the hub through an
SPSC ring (`Console`), which mails them to the overworld's game - the lines of one read
together, so that one loop runs them all. There they run after the players' packets, as in
vanilla, with level 4, from the world's spawn. It is how the first operator is made. The
operators are the hub's to keep: a game that runs `/op` changes its own list and tells the hub,
which writes `ops.json` (and will tell the other games).

`CommandSourceStack.sendSuccess` is `Game::command_success`: the source reads the message; if
the command says so, every other operator reads `[Steve: message]` in grey italics and the log
gets the same line. A failure is the message in red, to the source alone. A console's answers
are printed as text: `text::Text::plain()` fills translations in from en_us.json, generated
from the jar (`lang.hpp`: the 4000 keys a server prints - commands, arguments, the names of
blocks, items and entities - 215 KiB of text in the binary).

The tenth command in a row disconnects a player who is not an operator (`TickThrottler`: 20 a
command, 1 back a tick, `command-spam-threshold-seconds` x 20 at most). That, and the 32768
blocks a `/fill` may touch, is what bounds the cost of this path - which is why it allocates
freely: a line a person typed is parsed into vectors and strings, a `Text` owns its parts, and
none of it is ever per tick. What it costs when it is used is under "What it costs" below.

### What a command says (`text::Text`)

Vanilla's commands answer with `Component.translatable(key, args)`, and what the arguments are
is part of the wire: a number travels as an int tag, a player as a text with a click event
(`/tell name `), a hover event (`show_entity`: type, UUID, name) and an insertion; a stack as
`[Stone]` in the colour of its rarity with a `show_item` hover. `Text` builds such a component
call by call - `Text::translatable("commands.give.success.single").arg(3).arg(item).arg(who)` -
and `encode()` writes it through `text::transcode`, the one place that knows the form vanilla's
codec gives a component (and the order of its HashMap). That needed the two hover events
transcode did not read; they are read now for clients' components too.

### Selectors, blocks, coordinates

`Game::select` is `EntitySelector.findEntities` / `findPlayers` over the entity table: by name,
by UUID, or `@p @a @r @s @e @n` with the options `type` (and `#tags`, negated or not), `name`,
`distance`, `x y z`, `dx dy dz`, `x_rotation`, `y_rotation`, `limit`, `sort`, `gamemode`,
`level`, `tag`, `team` - `gamemode` against the player's own, the last three against what every
entity here has (level 0, no tags, no team). Entities are found by a scan of the table's columns, players by a scan of
the player rows: no index is kept for a question a person types.

A block argument is a block's name and properties (`chest[facing=east,type=left]`), resolved
against the block's property table (generated: every block's properties, values and strides),
or - where vanilla allows it - a `#tag`. What `/setblock` and `/fill` then do is
`BlockInput.place` and vanilla's flags for `Game::set_block` (`kUpdate*`): the state takes the
shape its neighbours give it, the block it replaces does not spill, the neighbours are told
afterwards - all at once for a `/fill`, so a TNT in the region is replaced before the redstone
beside it could light it - and `strict` leaves out both. Rule 9 holds here as for a hand: a
block whose class is not ported is refused, in words of this server's own.

Coordinates are `WorldCoordinates` and `LocalCoordinates`: `~` from where the source stands, `^`
along where it looks, a whole number in a `vec3` the middle of its block. `/tp` sends a player
`player_position` with vanilla's relative flags - a `~` is an offset the client adds to where
it is, velocity kept - and waits for the confirmation like the teleport at join does. The
confirmation says where the client now is and how it is turned, and that is taken as a movement
(`handleAcceptTeleportPacket`); one for a teleport that was confirmed already puts the client out.
`facing` turns what was teleported afterwards (`Game::look_at`: `Entity.lookAt`, its angles by
`Mth.atan2` - a table, `phys::mth_atan2`): a mob at once, a player by `player_look_at`, which its
client acts on - what the server made of the player's rotation lasts until the confirmation, which
carries the client's own. Only the command (`TeleportCommand.performTeleport`: `Game::perform_teleport`)
takes the fall out of whom it moves, puts it on the ground - not who glides - and ends the way a mob was
on. A chorus fruit, a pearl, a camera and a block that grows under somebody's feet do none of that
(`Game::teleport`), and what such a block pushes up that is no player is told to nobody at once
(`Entity.teleportRelative` is a `snapTo`).

### Compared with vanilla

`tools/vanilla/command_probe.py` joins two bots, makes one an operator from the console, and
has it run the commands above in their forms - and what is not one: unknown blocks, bad
properties, selectors that do not parse, too many items, places outside the world - while the
second watches, is given things, moved, opped, deopped and kicked. Every system message either
of them gets is compared as bytes (UUIDs of summoned entities aside), with the block changes,
teleports, sounds and the command tree.

Of the 186 steps (93 lines, each as two bots see it) 185 come out the same: every answer and
every error with its `<--[HERE]` line as the same bytes, what the other operator is told, the
order of `/help`, the blocks a `/fill hollow` or `replace #planks` changes, the offsets and
flags of a relative teleport and the second player's absolute one, the item that flies into a
player on `/give` with its sound, a sound played from two blocks away at its least volume, the
`stop_sound` variants, the level a player is told when opped and deopped, the reason a kicked
player reads. The command trees agree node for node as far as ours goes - names, order,
parsers and their properties, what runs, what redirects - with what differs listed here:

- `/op` and `/deop` name `minecraft:ask_server` for their argument's suggestions in vanilla
  (who is not an operator yet; who is one); here the client completes player names itself;
- vanilla shows a summoned entity the moment it is made, before the command's answer; here it
  appears with the tick's other entities, after it (the tracker's one deliberate difference);
- left out of the comparison because the things do not exist here: "has made the advancement"
  after a `/give`, "left the game" after a `/kick`, grass turning to dirt under a block a
  command put on it;
- a vanilla server asked to op a name it has not seen asks Mojang whose it is - even in
  offline mode - and ops that account. Here an unseen name in offline mode is its own profile.

The same recording run found what reading the classes had not: that `MutableComponent.append`
drops an empty string (no `""` child in front of an error at cursor 0), that an unknown
entity type leaves the cursor behind its name where every other parser puts it back, that
`/help` lists `deop` before `op`, and that a server treats the position a client confirms a
teleport with as a move - a bot that echoed a relative teleport's offsets was put right with
a second, absolute one. The hover events `show_entity` and `show_item`, which the answers
needed, went into `tools/vanilla/component_probe.py` with their spellings: the same bytes.

### What it costs

Reading a line is 1 - 3 us and building and encoding its answer another 3 us (`bench
command`: 0.6 M lines/s for a `setblock` with properties, 0.3 M for a `tp` with a six-option
selector or a `fill` with a tag filter, 1.0 M for a line that fails at its second argument;
0.3 M answers/s for "Gave 3 [Diamond] to Steve" with both hover events). Next to the tick a
command runs in that is nothing; what a command *does* is the cost. The largest `/fill` there
is, 32768 blocks, takes the tick it runs in: 50 - 57 ms for a 32 x 32 x 32 cube of stone and
for clearing it again (the block changes, their light, one `section_blocks_update` per
section), 33 ms for a hollow shell of 5768 glowstone, where the light is most of it. (Release
build; measured while two game clients were running on the same four cores, so on the high
side.) The limit is vanilla's (`maxBlockModifications`); it is the one command here that costs
a tick, and only an operator can type it.

The binary grew from 1.2 to 2.2 MiB: en_us (215 KiB of text and its index), the names of
1658 items with their translation keys, the property tables of 1286 blocks, and the parsers.
None of it is touched unless a command runs.


### Not there

- NBT in a block's `{...}`, an item's `[components]` and `/summon`'s tag: each needs what it
  describes to be read from a tag (a selector's `nbt=` is there).
- `/data` reads only: `get`, of an entity, a block entity or a storage - and no command writes
  a storage, so every one is the empty compound vanilla gives one nobody wrote to. What an
  entity saves as (`Game::save_entity`) is what `Entity`, `LivingEntity`, `Mob` and
  `AgeableMob` save, and in full an item's, a primed TNT's, a falling block's and an armor
  stand's; of what the server does not keep, the value a fresh one has. Not written: what the
  classes below those add where a type has no mind here (a slime's `Size`; a villager's `Offers` are, if a tag said them); of a player
  everything about what does not exist here (the recipe book, the ender chest; `XpSeed`, which
  is the enchanting table's). `attributes` are the entity's own (`AttributeMap.pack`), in the order of their ids
  where vanilla's is that of a map of objects; the bonus `Mob.finalizeSpawn` draws for a mob's
  follow range is made of its UUID here. A player's `Motion` is zero where vanilla's stands under one
  tick of gravity.
- `/tellraw`: a component this server does not read (see "A text component is read by a codec")
  is refused; why a tag is no component is said in words of our own, where vanilla quotes
  DataFixerUpper.
- `/tp ... facing` and `/rotate ... facing` look from the feet always: there is no `execute anchored`.
- `/setidletimeout` holds until the server stops: a dedicated server writes it into its server.properties, and this
  one writes no server.properties (nor does `/defaultgamemode` or `/difficulty` here).
- `/version` prints the jar's build time as `Date.toString` does, at the time of day where the server is and with
  its zone's short name - on Windows that name is the system's (unverified there).
- What is summoned has no brain: a mob falls to the ground, is pushed, and stands (see
  "Physics" for which kinds; what flies, swims or climbs is not moved at all). What no tick
  here moves and a client would let fall by itself - a falling block, an arrow - is flagged
  `NO_GRAVITY`. `/summon item` makes an item without a stack, which its first tick discards,
  as in vanilla.
- `/kill`: what lives dies of it as of any hit ("Health and damage") - with nothing dropped by a
  mob, yet.
- `/teammsg` answers what vanilla answers a player who is in no team: there are no teams.
- `/op` of someone who is not online works by name only in offline mode (the name is its own
  profile); in online mode Mojang would have to be asked.
- Suggestions the server computes (`ask_server`) are answered for `/time` (see "Time"); `/op`
  and `/deop` still leave their argument to the client's own completion of player names.
- Every command about something that does not exist: weather, scoreboards and teams, `execute`,
  `clear` (the inventory can do it; its item predicates are the work), bans and the whitelist.

## Chat (src/server/chat.cpp)

What a player types reaches the others as vanilla sends the message of a player **without a
chat session** - and that is every player here. A chat session is a key pair Mojang signed for
the player; a server takes one (`chat_session_update`) only if it can check that signature,
which needs Mojang's Services keys. This server has not got them yet. Vanilla knows that state -
offline mode, or a server that could not fetch the keys - and what it does then is what is done
here: `login` says `enforcesSecureChat = false`, `chat_session_update` is read and ignored
("Ignoring chat session ... due to missing Services public key"), and a message is
`PlayerChatMessage.unsigned`: `player_chat` with no signature, index 0, the server's own time,
salt 0 and an empty list of what its sender had seen - whatever signature, time and salt the
client sent along (`SignedMessageChain.Decoder.unsigned` does not look). A client shows such a
message with a "Not Secure" tag, and not at all if it is set to show secure chat only; one that
has the server in its list is told once that chat here cannot be verified. `enforce-secure-profile`
is read and, in online mode, answered in the log: it cannot be honoured.

**In** (`Game::on_chat`, in `handleChat`'s order): what the sender says it has seen
(`LastSeenMessages.Update`), the characters, whether the sender shows chat at all, the message,
the rate. A client acknowledges the *signed* messages it was sent; none ever is, so the
validator is the one of an empty window - offset 0, no bit, a checksum of 0 or 1 - and anything
else (also in `chat_command_signed`, and an offset in `chat_ack`) is a client out of step,
which is put out with vanilla's `chat_validation_failed`. A control character or a section
sign puts its sender out too; a sender with the chat hidden is told so in red and read by
nobody; ten messages at once (`chat-spam-threshold-seconds`, `TickThrottler`) are one too many
for anyone who is not an operator.

**Out**, to those whose `ChatVisiblity` is "full" (`client_information`; "system" still gets
system messages, "hidden" only what goes above the hotbar - `Game::system_message` asks, so a
command's answer does not reach them either). `player_chat` begins with a number the server
counts per recipient (`nextChatIndex`, from 0) and the client counts along - it leaves on the
first disagreement - so the packet cannot be one buffer for all. Everything behind that number
is: `PlayerChatTail` is encoded once per message and `proto::frame_stored` writes each
recipient's frame as its count and a copy of the tail. That frame is stored, never deflated,
whatever its size: deflating is per frame, which would be per recipient here, and a client
takes a stored frame of any length (`CompressionDecoder`: a length of 0 is "not compressed" and
is not held against the threshold). The two columns this reads for every recipient of every
message - the count and the visibility - are arrays beside the other per-player columns, not
fields of the cold `Player`.

**Commands that talk** (`say`, `me`, `msg` / `tell` / `w`, `teammsg` / `tm`) take a `message`
argument: `MessageArgument` - at most 256 characters, and for a source of permission level 2 or
more the selectors in it are read (an `@` that begins none is a character; any other mistake in
one is the line's) and become the names of whom they find when the command runs, with vanilla's
grey commas. `/kick`'s reason is one too. Whose words they are depends on how the line came,
as in vanilla: as `chat_command_signed` - how a client sends any line with a message argument,
with a signature per such argument if it has a key - they are the player's (`player_chat`, with
what the selectors became as its "unsigned content"); as a plain `chat_command`, or from the
console, they are nobody's (`disguised_chat`, the text as shown and no sender). The signatures
are not checked, their names are: they must be the line's message arguments, all of them and
no others, or the line is not run (`collectSignedArguments`).

"Steve joined the game" and "left the game" are system messages to everyone but Steve - vanilla
says the first before it counts him among its players. The log has what vanilla's has:
`[Not Secure] <Steve> hello`, `[Not Secure] [Server] ...`, `You whisper to Steve: ...` - a
client decorates a message by its chat type itself, the server does it for the log
(`Game::decorate_chat`, from the chat types' own data).

### Compared with vanilla

`tools/vanilla/command_probe.py` types into the chat and runs the talking commands on both
servers - signed and not, by an operator and by somebody who is none, from the console, with
selectors, too long, to nobody, with the chat shown, cut down and hidden, and with a third bot
that joins, says a word and leaves - and compares every `player_chat`, `disguised_chat` and
`system_chat` field by field (a message's time, the server's own, as "now"). The first
recording found that the count in `player_chat` starts at 0, not 1 (`nextChatIndex++`, which
the pseudo-code of the jar shows as a pre-increment); with that, nothing differs.

### Not there

- **Secure chat.** Fetching Mojang's Services keys, checking a session's key
  (`RemoteChatSession.Data.validate`) and every message's signature, the chain of a session's
  messages, telling everyone of a session (`player_info_update`: `INITIALIZE_CHAT`), and per
  recipient a `MessageSignatureCache` and the window of what it has been sent
  (`LastSeenMessagesValidator`, `chat_ack`). Until then `enforcesSecureChat` is false, honestly.
- Text filtering (`FilterMask`: everything passes), `/tellraw`, teams.
- A packet that is no chat packet - a message of more than 256 characters - is skipped; vanilla
  disconnects its sender.

## Time (src/server/clock.*, time.cpp)

26.x has no "day time". A server has **world clocks** (`minecraft:world_clock`: the overworld's,
the end's) - each a count of ticks, the part of a tick it is into, a rate and whether it stands
still - and **timelines** (`minecraft:timeline`) that read a clock: `day` makes the overworld's
clock a day of 24000 ticks and names moments of it (time markers: day, noon, night, midnight),
`moon` a month of eight, and each carries tracks that turn the time into something - where the
sun stands, how much light the sky gives. The clocks, the timelines, their markers and the one
track the server computes with are generated from the jar's data (`timelines.hpp`); the
generator stops if that track is no longer a linear one that multiplies.

`server/clock.*` is the port - `ServerClockInstance.tick` (a rate is a float added every tick,
its whole part the ticks that pass), `ClockTimeMarker` (a marker is moved *on* to: the next
time it is that time of day, never back), `KeyframeTrackSampler` - as pure functions over a
clock, in vanilla's own floats: a client runs every clock it knows by itself, and must agree.
`Game` has the clocks (`clocks_`) and ticks them where `MinecraftServer.tickChildren` does,
before the level's own count (`time_`, `Level.getGameTime`), unless `advance-time` (the game
rule `advance_time`, a setting here) says no clock runs.

**Who is told what** is little, because clients compute: on joining, every clock
(`PlayerList.sendLevelInfo`); when a command changes a clock, that clock, to everyone, at once
(`ServerClockManager.modifyClock`); and every twentieth tick the game time alone, by which a
client's clocks catch up. One packet, `set_time`: the game time and a map of clock to (ticks, a
VarLong; the part of a tick; the rate - 0 for a clock that stands still, whichever way).

**What it changes.** `Level.skyDarken` - how many levels the time of day takes from the sky's
light: none from 23970 to 12030 of the day, eleven from 13670 to 22330, a level every 164 ticks
in between (`sky_darken`: the attribute `gameplay/sky_light_level`, 15 times the day's track,
then `(int)(15.0f - level)`; no weather takes more). It is what a spreading block reads
(`Game::raw_brightness`): grass and mycelium under an open sky stop spreading at tick 13015 of
the day and start again at 22986 - unless something else lights them. Nothing else that is
ported reads the time (checked class by class in the jar).

**`/time`** is `TimeCommand`, node for node: `set <time>`, `set <timemarker>`, `add <time>`,
`pause`, `resume`, `rate <rate>`, `query time`, `query <timeline> [repetition]`, `query
gametime` - on the clock of the source's dimension, or on any after `of <clock>`. A time is
`TimeArgument` (a float, a unit - `d`, `s`, `t` - and `Math.round`); `set -5` is no time and is
read as a marker of that name, as Brigadier reads the second of two arguments. The answers are
vanilla's to the argument: two of its complaints name clock and marker in opposite orders, a
`set` answers with an Integer and an `add` with a Long, and a move to a marker tells everyone
the clock even when nothing moved.

**Suggestions.** A client completes most of a line by itself; for the arguments the tree marks
`minecraft:ask_server` - the time markers, the timelines - it asks (`command_suggestion`) and is
answered (`command_suggestions`) with what `CommandDispatcher.getCompletionSuggestions` gives for
the end of the line: the node the last word would be a child of, what each of its children
offers for that word - a literal itself, a time its units, an asked argument the identifiers
that fit (`SharedSuggestionProvider.suggestResource`) - as one sorted list over the range they
replace together. One answer a tick per player, to its latest question
(`ServerCommandSuggestionsProvider`). `Registry::suggest` offers what the three kinds of node
under `/time` offer; an argument type that suggests something else (coordinates, selectors)
stands under no node a client asks about, and would have to be taught first.

**`/tick`** is `TickCommand` over `ServerTickRateManager`, whose state is `server::TickRate`
(`server/tick_rate.hpp`) and whose loop is `Game::run`, written after `MinecraftServer.runServer`:

- *rate*: a tick lasts a second over the rate, as a long of nanoseconds. The `tick-rate` setting
  is what it is until a command says otherwise. What is counted in seconds - keep-alives,
  autosaves, a chunk's idle time - is counted in ticks of the rate as it is now.
- *freeze*: `TickRateManager.tick()` decides at the start of every tick whether the game's
  elements run (`runsNormally`). When they do not, the clocks, the game time, scheduled and
  random ticks, block events, every entity but the players and the block entities stand - the
  things `ServerLevel.tick` and `Level.tickBlockEntities` ask it for. Packets are read, players
  tick (their menus, their chat), the tracker shows what changed, chunks come and go: a command
  works in a frozen game, and its block changes are shown, but nothing it schedules runs.
  So there are two counts of ticks: `tick_` (MinecraftServer.tickCount: every loop) for what
  belongs to a connection or to the server - throttles, autosaves, the beat of `set_time` - and
  `entity_tick_` (the loops in which the game ran) for what an entity's age is counted in: an
  item's pickup delay does not run out while it hangs in a frozen game.
- *step*: so many ticks a frozen game takes all the same, at its rate. A client is told the
  number once (`ticking_step`) and counts down by itself.
- *sprint*: so many ticks without the wait between them. It ends at the top of the loop after
  its last tick - the server reports how fast it was (to its log and the operators) and the game
  is frozen again if it was. Two things a reader of the jar would not guess, both kept: a sprint
  asked of a frozen game is preceded by one tick at the usual pace (`checkShouldSprintThisTick`
  waits for `runGameElements`, which the tick before had computed while frozen) - 50 ticks
  asked, 51 taken; and a sprint that takes the place of another remembers that other as what
  was "before", so the game is left running even if it stood before the first.
- Everyone is told of a change as vanilla tells it: `ticking_state` (rate, frozen) whenever the
  rate or the freeze is set - set again to the same counts - and both packets on joining.
- The console's lines are run where `DedicatedServer.tickConnection` runs them: after the
  level and the connections have ticked, so what a line changes is shown by the next loop. A
  player's line is run here with its packets, at the start of a loop, and a `/tick freeze`
  holds that very tick; vanilla runs a line of chat between two loops, as a task of the server
  thread (and, while it sprints, not before the fourth tick after). Either way the first tick
  after the line is the first it holds - a step of three is three ticks and a sprint of fifty
  from a frozen game fifty-one on both, which `command_probe.py` counts.
- An entity's age is the passes over the entities there have been since it was made
  (`entity_tick_`, counted on as soon as a pass is done): a player picks an item up in the
  loop of the item's fortieth tick - behind that pass - and in no loop of a frozen game before.

What `/tick` suggests for a rate (`20`) and a time (`1t`, `1s`; `60s`, `1d`, `3d`) is the
command's own list (`.suggests`), which takes the place of what the argument's type would
offer: a registration says so with `<rate:float(1,10000)=20>`.

**A frozen game is what a test wants**: time that passes only when asked, as fast as the
machine goes. The probes of `tools/vanilla/` keep both servers that way (`pace.py`). What tells
a bot that the server has come to a point is a `ticking_state` packet - every player is sent
one whenever the rate or the freeze is set, changed or not - so the console sets the rate to
what it is but for a thousandth that names the mark, and each bot reads up to the packet with
that rate. A loop of the server reads the players' packets, ticks the level (the tracker shows
what moved), ticks the connections, reads the console and flushes; so one mark is "the console
was read once more", two are "a whole loop ran since" (what the bots sent has been read, acted
on and shown), a sprint asked from the console ends with a `ticking_state` that says frozen
again, and a single tick is `tick step 1` followed by marks. A frozen server still loops at
its rate - that is how soon it reads anything, and the only clock left in a recording - and a
tracker counts those loops, not the game's ticks: where an update interval falls is the one
thing two recordings of one server may still differ by. `compare.py --noise` shows it.

**Kept**: `world.json` has the game time and the clocks, written again with every autosave and
when the server stops - by a worker (`server::Files`), as a player's file is. A world saved
before there was time begins at 0. A vanilla world's time is imported: `Time` of `level.dat`,
the clocks of `data/minecraft/world_clocks.dat`.

### Compared with vanilla

`tools/vanilla/command_probe.py` runs `/time` on both servers with the overworld's clock stopped
(so that it is where each command puts it) - every branch, right and wrong - and asks for
suggestions at the end of some twenty lines, as an operator and as somebody who is none; it compares every answer, every `set_time` that names a
clock, and every list of suggestions. It runs `/tick` the same way - rate, freeze, step, sprint,
each stopped and each wrong - and compares every answer, every `ticking_state` and `ticking_step`
both bots are sent, and how far the game time has come after a step and after a sprint. `tools/vanilla/block_probe.py` puts the clock to either
side of the two ticks of the day at which grass begins and stops spreading, and compares what
becomes of a hole in the grass. What differs is listed here:

- the beat of every twentieth tick falls where each server's count of ticks has it; the game
  time itself is each world's own;
- what `/tick query` and a sprint's report say of how long a tick takes is each server's own;
- an autosave comes every `autosave-seconds` in ticks of the rate, also while sprinting (vanilla
  estimates a sprint's ticks a second from how long its ticks take).

### Not there

Weather (and what rain takes from the sky's light), everything else the timelines carry for a server - when monsters burn, when villagers work.
(The one thing in vanilla that moves a clock without a command, a night that is slept through,
is in "Beds, sleep and the night".)

## Wire format handling

- **VarInt** (`proto/varint.hpp`): one-byte values take a predicted branch; longer ones are branch-free
  with `pdep`/`pext`. Frame lengths are written as fixed 3-byte padded VarInts (vanilla's
  `Varint21FrameDecoder` accepts non-minimal encodings — checked in the jar), which lets a frame be
  written in place and its length patched afterwards with no `memmove`.
- **Encoding**: `write_packet` reserves `bound() + header` once, then the packet's `encode()` writes
  through a raw pointer. Bodies ≥ the threshold are deflated with libdeflate (level 4) into thread-local
  scratch and copied back; smaller ones cost one extra zero byte. A packet whose `bound()` is tiny
  (≤ 126 bytes with its id) gets the one-byte length vanilla writes instead of the padded three; the
  bound is a constant for most packets, so the choice costs nothing (framing went from 0.66 to over
  1 billion packets/s in `bench frame`).
- **Decoding**: `proto::Reader` is a pointer pair with a sticky `ok` flag; strings and byte arrays are
  views into the packet. Handlers check `ok` once.
- **AES-CFB8** (`crypto/cfb8.*`) costs one AES block per byte and encryption is serial per stream.
  Decryption runs 8 blocks in parallel (the feedback is ciphertext we already have). Encryption
  interleaves up to 8 *connections* so the AES unit's pipeline is full. Measured on an i5-9300H
  (one AES port): 83 MB/s single stream → 358 MB/s batched, i.e. the port's throughput limit.
- **Pre-baked packets**: the 32 `registry_data` packets and `update_tags` are serialized by `mcgen`
  at build time (`#embed`), framed/compressed once at startup, and sent to each client as one `memcpy`.

## Protocol versions

`src/proto/gen/v<protocol>/` is generated per version; `src/proto/gen/current.hpp` is the only file that
names a version directory. The server speaks exactly one version. Layouts in `packets.hpp` are written
against `proto::ids`/`proto::reg`, so a version bump is "generate, switch `current.hpp`, fix the layouts
that changed" (the `bump-mc-version` skill). Serving several client versions from one process would mean
per-version encoders for every broadcast packet (and per-version caches of every pre-serialized blob);
that is deliberately not designed in — a proxy-side translator is the cheaper answer if it is ever needed.

Registry entries are sent by name only (the `select_known_packs` handshake proves the client has the
vanilla `minecraft:core` pack of our version), in sorted order, which fixes the network ids that
`registries.hpp` exposes as constants.

## Lua plugins (design constraints, not built yet)

LuaJIT, one state, tick thread only. The intended shape:

- A C ABI (`extern "C"`, POD arguments, integer handles with generations) that LuaJIT FFI binds
  directly; the Lua C API stays off the hot path.
- Bulk data is exposed as columns (`double* x, y, z; u32 count`) so a script can loop over players or
  entities without a boundary crossing per element.
- Events: a bitmask of "has listeners" per event type is checked before anything is marshalled; packet
  hooks sit at the two choke points that already exist (`Game::on_packet` for inbound, `write_packet`
  callers for outbound).
- Lua errors never unwind through C++ frames (no exceptions here): all calls go through `lua_pcall`.
- An entity's attributes are read by value (`entity::Attributes::value(slot, attribute)`: plain numbers by
  integer ids) and written through the game's one way in (`Game::change_attribute`), which is what a
  binding has to call: a write past it tells no client and wakes nothing.
- Commands are the first piece of this that exists: `Game::commands()` takes a syntax line, a C
  function and a pointer (see "Commands"), and the handler reads typed values by name. A plugin's
  `register_command("heal <targets:players> [<amount:int(1,20)>]", fn)` is that call with a
  trampoline that pushes the `Invocation` and `lua_pcall`s the function kept under `user`.

## Known gaps and next steps

Roughly in dependency order:

1. **World**: chunks are stored, lit, cached as frames, loaded, saved and unloaded (see "The world's
   life cycle"), and generated as vanilla generates them ("World generation"). Next:
   the players of an imported world, the update tags of the block entities that are kept as tags,
   export to Anvil.
2. **Entities**: the table, the tracker, physics and attributes exist (see "Entities", "Physics"). Next:
   an entity of another size (`scale`: its box everywhere, and vanilla's search for room when it grows), what
   equipment adds to attributes, the inferred jump, then mobs - spawning, AI. Known headroom in the tracker at 20 000 mobs: a
   summary bitmap over each row (the fan-out and the "what do I see" walk scan 320 mostly-zero words
   per player: 17 % and part of 53 % of that tick).
3. (Chunk pacing is there: `PlayerChunkSender`.)
4. Network follow-ups, none needed for correctness: `SEND_ZC` for chunk bursts, VAES (4 streams per
   zmm) for `cfb8_encrypt_batch` on AVX-512 machines, per-connection rate limits, thread pinning, proxy
   forwarding (Velocity modern forwarding), IPv6 dual-stack by default.
5. **Encryption off the tick thread.** Needed, not optional, for crowds in online mode: 500 players
   in one place cost 8 - 25 ms of AES per tick there (see "What a tick of this costs"). Encrypt on
   the reactors, or split the flush across workers.
6. **Items**: the rest of the components (stacks in
   stacks, the behaviour components). Survival
   needs none of that first, only a game mode.
   Text: selectors and the other contents that are not read. (The server's own components are
   built with `text::Text`.)
7. **Blocks**: `docs/blocks-roadmap.md`. Neighbour updates, scheduled ticks and random ticks
   are there (see "Block updates"), so a block class is its own hooks now and no longer a
   missing system; slabs, stairs, fences, panes and walls are done ("A state that is a
   shape"); so are the blocks that open at a click - doors, trapdoors, fence gates - and the
   plants of two blocks ("What opens, and what is two blocks"). Next: what else needs something
   to stand on, and what grows. Fluid ticks are there, water and lava flow
   ("Water and lava"), the water of a waterlogged block with them, and the sponge takes it up;
   what is in them floats, sinks, is carried and burns ("In water and lava"); buckets pour them out and take them up ("Buckets"). Then redstone, the other block entities.
8. **Commands**: tags into the world - block entity data, `/summon`'s tag
   (the SNBT reader is there) - `facing`, then the commands that wait for their subject. **Chat**: signed (see "Chat").
   **Time**: the weather, game rules.
9. Lua plugin host.
