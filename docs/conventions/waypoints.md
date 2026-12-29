# Waypoints: the locator bar

Who is on whose locator bar, and what `/waypoint` does about it. `net.minecraft.server.waypoints.ServerWaypointManager`, `net.minecraft.world.waypoints.*`, the
places in `ServerLevel`, `Entity`, `LivingEntity`, `ServerPlayer`, `ServerChunkCache`, `ServerScoreboard` and `MinecraftServer` that call them, `WaypointCommand` (26.x).

| What | Where |
|---|---|
| The table: who receives, who is transmitted, what each pair knows, and what is news once a tick. Knows nothing of the game | `server/waypoints.*` (`Waypoints`) |
| The game's side: who is in the level, the two ranges, the rule, teams, the icon and its tag | `server/locator.*` (`Game::Locator`) |
| `/waypoint` | `server/commands/waypoint.cpp` |
| An entity's icon: `locator_bar_icon`, by slot | `entity/waypoint_icon.hpp` (`Store::icons`) |
| The packet | `proto::cb::TrackedWaypoint` |

## What vanilla does

**Transmitted** is whatever lives and has a `waypoint_transmit_range` above nought - every player as it is made (6.0E7), no mob before `/attribute` or a tag says so -, and whoever `/waypoint
modify` names, whatever its range. **Receiving** is a player with a `waypoint_receive_range` above nought. Both are asked where the attribute became another, at the end of its owner's tick
(`onAttributeUpdated`), and as it comes into the level. A crouch, a pumpkin or a head that is worn, and invisibility are modifiers of the first, of minus one: nothing here asks for them.

A receiver knows somebody (`WaypointTransmitter.Connection`) as one of three:

| Kind | Made where | Told again | Gives way (is made anew, or gone) |
|---|---|---|---|
| Azimuth | farther than 332 blocks | the angle is more than 0.008726646 (half a degree) from the one it was told | not farther any more; in view; ignored |
| Chunk | else, out of the receiver's view | it is in another chunk | two chunks at once; **the chunk it was told last** is in view; ignored |
| Block | else | it is in another block | two blocks at once (`distManhattan`: round a corner is two); ignored |

So what a pair is hangs on how it came to be so: a block that walks away step by step stays one at any distance, and a chunk stays one beyond 332. And who stands still is the block it was to whoever goes away from it, however far: only its own two blocks at once, or its range, end that. **Ignored** (`doesSourceIgnoreReceiver`), but
by a spectator, who ignores nobody: who is a spectator, who carries the receiver, and who is as far as the smaller of the two ranges or farther. Nobody hears of one that has had no tick yet, nor of itself.

`track` is told where a connection is made, `update` where it is told again, `untrack` where it ends. A client takes the place of an `update` and not its icon.

A pair is asked where one of the two moves (`Entity.setPosRaw`), and where a player's packet said that it does, moved or not (`ServerChunkCache.move`) - so what changes of somebody without a step (it
is a spectator now) is seen with the next one. It is made anew, whatever it was, where the one receives anew (`addPlayer`), is transmitted anew (`trackWaypoint`), or its team is another (`remakeConnections`).

## What it is here

**Once a tick**, behind everything that moves anybody and before the players' streams are sent (`Locator::tick`): everybody is said to be where they are (`place`, `hear`), and `Waypoints::pass` tells
each receiver what is news to it. Nothing is asked in the middle of a move. What a client is told at once is what ends: `untrack` of who leaves, dies, hides, is painted, or of everybody where the rule goes off.

- **One pair is decided in one place**, `Waypoints::step`, which is vanilla's `updateConnection`, `createConnection` and `makeWaypointConnectionWith`. All else in `pass` only spares it the pairs of which it would
  say nothing, and may be wrong in one direction alone: to ask for nothing. The unit test holds it against a double loop that asks every pair; a change there is followed by its walks with a hundred seeds.
- **What a pair keeps**: which kind it is (three rows of bits a receiver), and of an azimuth the angle and the way it was told, eight bytes. What block and chunk it knows is the same for all who know it:
  where the one who is transmitted was at the last pass.
- **Who moved a block** is told of in one packet, written once, copied to everybody who knows its block: by the word of sixty-four, and packets that lie side by side as one.
- **The angles** are asked eight at a time, and not before the receiver and one of the eight can have gone far enough, together, for half a degree (`due`, `slack`). Whatever changes what is close or how a
  way is told has to make them due (`point`, `hear`).
- **A packet about a way** is the same to everybody but for its last four bytes, the angle: it is written once for each who is transmitted and copied (`tell_way`, `ways_`; `dress` has it written anew).
- **The colour** is asked for where a connection is made, as vanilla does. A player's is made anew where its team is another; what is tame is of its owner's team, and who tames it, comes or leaves tells nobody: while
  there are teams, a tame one that is transmitted is asked each tick (`Locator::tick`).
- **Columns** are made as they are needed, twice as many each time, and given back when three in four are not (`resize`): five hundred players alone take 2.5 MB, ten thousand mobs with a range up to 80 MB (worked
  out, not measured) while they are there. A row that stops receiving gives its angles back.
- **Nobody moves**: what is left is to say where everybody is (some microseconds for five hundred). **The rule is off**: one test. A mob that is not transmitted has no row anywhere.

**Bytes** are what it costs. A packet is some fifty bytes, and each is a block of AES to each who is told. Five hundred who walk in one crowd are 3 MiB a tick, 123 KiB a second to each player; the same over
5000 blocks are 120 KiB a tick. That is vanilla's, to the packet; `bench waypoints` has the numbers, `locator_bar` is what switches it off.

**A wide view is the dearest.** Vanilla makes an azimuth of whoever is farther than 332 blocks and ends it for whoever is in view: where a view reaches past that - a view distance of nineteen and more; the one it comes with
is ten - whoever is in both is `track`ed anew, whole, with each step of either. Five hundred who walk over 1000 x 1000 blocks are 583 KiB a tick at a view distance of ten and **3966 KiB a tick at thirty-two**
(`bench waypoints`, "view 32"), three quarters of it these. The packets are left as vanilla's are; saying them costs half of what it did before they were copied (8 to 10 ms a tick after 13 to 20, on a machine that had
other work). **The game rule `locator_bar` is what switches it off.**

## Rules

- Who comes into the level or leaves it says so: `Locator::enters`, `leaves` (beside `Tracker::vanish`), `gone` (`remove_entity`). A new way in or out of one calls them.
- A range is written by `change_attribute` alone: `attribute_changed` tells the table at once (`range_written`), the end of the entity's tick what follows (`changed`, by `Attributes::take_ranges`: to write what it is already is news too).
- An icon is written by `/waypoint` and by a tag (`Locator::take_icon`); its style is of 256 bytes at the most, a longer one is none (`WaypointIcon::kMostStyle`). It is kept with a mob's tag and in a player's file.
  `/data modify` of a mob writes its attributes again with it: one that has a range is made known anew, in the icon it has by then.
- Whoever changes what a player's view is needs do nothing: `hear` is told of it each tick.

## Where this differs from vanilla

- **What only passes within a tick is not told.** Vanilla asks at each step of a tick, and twice for one that crosses into another chunk - with the view it had, then with the one it has: who is teleported is told
  of somebody as a chunk and then as a block. Here it is told the last of it. Two steps of a tick are one way: a corner turned in two packets is a `track` and not two `update`s - **and what it is made as may be another
  kind, and stays so**: a block that is known 300 blocks away, out of view, and goes round a corner in two packets of one tick is a block yet in vanilla, a chunk here. (In vanilla too, where it does so in one packet.)
  So it is with **a player in the air**, too: vanilla lets its body fall in each of its ticks and puts it back where its client said it was (`ServerGamePacketListenerImpl.tickPlayer`: `doTick`, `absSnapTo`), and where that
  crosses the edge of a block it tells of both, there and back. Here that way is worked out too (`phys::player_tick`, `physics.md`), but where it leads nobody is told: `Locator::tick` asks where its client said it is. Who flies does
  not fall: a probe has its player fly where it is to hang in the air.
- **An `update` has the icon that a `track` would have by then.** Vanilla's has the one its connection was made with, which is another where the team of a mob has changed since. (A client does not read it.)
- **`/waypoint modify` of somebody in another dimension** changes the one that is there, for those who are there. Vanilla goes by the dimension the line is typed in: everybody in that is shown somebody who is not
  in it, for good, and those who are with that one are told nothing.
- **A team that is another** makes its players known anew in the dimension each is in. Vanilla does so in every dimension there is: whoever is in the nether is shown a player of the overworld from then on.
- **A chunk some fifty thousand chunks away** is not in view. (Vanilla's ints wrap, and such a pair is told anew with each step. It comes to the same on the bar.)
- **A waypoint without a range** - made one by `/waypoint` - is asked where it moves, and not only where a spectator who sees it does.
- A mob whose tag gives it a range is one from its first tick on, where vanilla lists it from when it is there. (Nobody is told of one before its first tick, there or here.)
- The names of `/waypoint list` stand in the order of their columns: vanilla's is that of a hash set.

## How it is tested

`tests/unit/commands/waypoints_test.cpp` (the packet, each kind and its limits, the table against the double loop), `waypoint_command_test.cpp` (the colour in hex), `tests/integration/scenarios/waypoints.py` (who is told of whom:
`Client.waypoints` is what a client has on its bar, `waypoint_log` each packet; `Client.order` leaves them out, for they come as a tick ends), `compare.py records_probe -k waypoints`
(`record_steps/waypoints.py`: every step beside a vanilla server, an angle to its last bit).
