# The world border

How far the world goes: a square with a middle and a size, one a dimension, that is a wall to what moves, hurts a player
outside of it, stops what is outside from working and being touched - and moves, when it is told to. `WorldBorder`,
`WorldBorderCommand`, and every place that asks `Level.getWorldBorder()`.

## Where things are

| Where | What |
|---|---|
| `src/world/border.hpp`, `world::Border` | the border itself: its numbers (`BorderSettings`: the codec's), its sides, who is within it, how far it is, where something is held within it (`clamp_x`, `clamp_z`), its tick. Pure |
| `world::Dimension::border()` | the one a dimension has. Whoever has the world has it: physics, a path, a rule of a place |
| `src/world/collide.hpp` | what it is to a box and a look: `collide(..., source)`, `border_meets`, `clip_to_border`, `block_collision_boxes(..., within)` |
| `src/server/world_border.cpp` | a game's: the tick, who is told, who is hurt, whom it wakes, the world's spawn while it leaves that out, `/worldborder` |
| `world.json`, `world_border` | a dimension's settings by its name, where it is not as it is made (`save/world_setup.cpp`); of an import `world_border.dat` (`save/import.cpp`) |

## The rules

- **It is its game's**: no other thread sees it, and nobody asks for another dimension's. Two things cross. A portal's far
  side is held within *its* border, so the game that is come to does that (`find_place`), not the one that is left. And a
  world's spawn outside of the border is elsewhere for as long as that lasts (below): `Setting::kSpawnMoved`.
- **A change of it goes through `Game::border_moved(was)`**, behind it: what is at rest beside either line has its tick
  again, for no block says that it moved. `tick_border` does it for one that moves, each of `/worldborder`'s handlers for
  theirs. What damage it does and how near a client is warned wakes nobody.
- **The sides of one that moves are a tick behind its size** (`getMinX()` is of a partial tick of nought: `previousSize`),
  and `size()` is this tick's. Everything asks the sides; `get`, `add` and the packets say the size.
- **Three lines, not one.** *Within* is `[min, max)`, on the line itself, of a block by its corner (`within_block`), of a box
  by its corners, the far ones a hundred thousandth less (`within_box`), of a chunk by its first and last block. *The wall*
  is on the lines between blocks outside of that (`hole()`: floor and ceil), so there may be most of a block between them.
  And it is a wall *only near it*: `close_to` - within two blocks, or twice the width of the box that is asked, and no
  further outside than once that. Who is further out walks as he likes.
- **It is in the way of who asks for himself.** `Level.noCollision(entity, box)`, `Entity.collide`: pass who asks
  (`no_collision(box, slot)`, `collide(..., source)`, `border_meets(border, x, z, box)`), by where *it* is, not by where the
  box is. Where vanilla passes nobody (`noCollision(box)`, an experience orb's look about, what an enderman asks where it
  comes to) there is no border. A random teleport asks from where it would end
  (`Game::random_teleport`, and what is eaten: `noCollision(x, z, box)`): nobody ends one in the line.
- **`phys::World::edge`** says whether it may be anything to an entity in this tick (`look_around`, from the same numbers),
  and is all that a tick far from it pays. Whoever makes a `phys::World` by hand sets it, or leaves it true.
- **A look that begins within it and ends outside ends at it** (`clip_to_border`: `clipIncludingBorder`, of what flies, of a
  hand that throws, a spear, a brush, a shulker's bullet), if no block is before it - at the *end of the look* held within
  the border, not where the look crosses the line, and with a face that is the way it went. An arrow, a trident and a hook
  come back from it with a fifth of what they had (`shouldBounceOnWorldBorder`); anything else hits whatever is there, air
  too (`shot_hit_block`).
- **Who may do something where** is `may_interact(pos)` (`Level.mayInteract`, whose other half is spawn protection: there is
  none), of a player - and of a player's shot (`shot_may_interact`). Who one may hit or touch goes by the block it is in
  (`block_of_target`).
- **A client that says it is behind it is put back**, as from any wall (`physics.md`, "What a client says of its place") - where that is
  "wrongly": a quarter of a block and more beyond where it is stopped. A creative player goes through, and nobody is put back for being *in* it.
- **No block entity ticks outside of it** (`LevelChunk.isTicking`: `BoundTickingBlockEntity`): a list of those that tick here
  asks `in_border(pos)` where it asks whether the chunk ticks. A scheduled tick, a random one and a block event are not
  asked, nor is an entity.
- **A player is asked even when nothing else happens to it**: `tick_player_body` passes over the health of who stands still
  and whole, and `border_hurts` is among what it asks before it does. (It was not, and who stood still outside was not hurt.)
- **A player outside is hurt where its head is in no wall** (`tick_base_health`: `else if`), beyond the buffer: `max(1,
  floor(-(distance + buffer) * damage))`, once every ten ticks as the cooldown of hits has it. No mob is.
- **What a client is told**: `initialize_border` first of all that a level tells who comes into it (`send_level_info`: a
  join, a respawn, another dimension), and each change to who is in that dimension, before what the command says. A client
  moves one that moves by itself. Of the damage and the buffer it is told nothing.
- **The world's spawn** (`tend_world_spawn`, every loop, ahead of the level): is it outside, then whoever comes back - from
  death, out of the end - does so on the ground in the middle of the border (`spawn_now`), a natural spawner keeps clear of
  that place, and the console's lines are run there; `/setworldspawn` tells clients the place that was set, and a newcomer
  appears there (`PrepareSpawnTask` reads the level's data). Only the game the spawn is in has the border and the ground to
  say it by: it tells the others.

  How far about that place somebody appears is held to the border too (`SpawnSearch::begin`): no further than the wall is, and by one
  block where it is less than two away, whatever `respawn_radius` says.

## What differs from vanilla

- A spawn that a border has left out is elsewhere for the other dimensions' games a loop later than for its own (the fourth
  of the list in `dimensions.md`: a setting that changed).

## Comparing

`compare.py records_probe -k border` (`tools/vanilla/record_steps/border.py`): the command, line by line, with what a
bystander is sent; twenty kinds of things thrown at the wall, past its corner and from outside; what lies there as it comes
and goes; a player's health outside; blocks, hands and shots about the line; portals whose other side it holds; the dead and
the newcomers. It takes a minute and a half: `-k border_moves`, `-k border_hands`... play a part. The test client has it as
`border` and `border_log`. Unit tests: `tests/unit/border_test.cpp`; scenarios: `tests/integration/scenarios/border.py`.
