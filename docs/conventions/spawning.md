# Natural spawning

Mobs that come by themselves: `NaturalSpawner`, as `ServerChunkCache.tickChunks` runs it every tick, and as a chunk
is generated with it. What a mob does once it is there is `mob-ai.md`'s; that it goes again (`Mob.checkDespawn`) is
a mind's, and is there too.

## Where things are

| Where | What |
|---|---|
| `tools/mcgen/gen_spawning.py` -> `spawning.hpp`, `state_spawn.bin` | every table: the categories, a block state's bits, an entity type's row, a biome's lists - and the digests that hold the port to the jar |
| `src/server/spawn_rules.cpp` | where a mob may spawn: `SpawnPlacements` (`spawn_position_ok`, `top_spawn_pos`, `check_spawn_rules`) and what its classes say of a place (`spawn_box_free`, `mob_may_spawn`) |
| `src/server/spawning.cpp` | the cycle: who counts (`SpawnArea`, the players' grid), a tick (`tick_spawning`, `spawn_category_at`), a new chunk (`spawn_generation_mobs`) |
| `src/server/spawning.hpp` | `SpawnReason`, `SpawnGroup`, `SpawnArea` |
| `Game::finalize_spawn` (`attributes.cpp`), `finalize_animal`, `finalize_monster` | `Mob.finalizeSpawn` and its classes', with the group a mob spawns in |

## What spawns

**A type spawns when two things hold**, and nothing is entered for natural spawning itself:

1. **It has a mind** - every class of its chain is in `gen_mobs.PORTED_MOBS` (`mob-ai.md`, "Entering a mob"). A mob
   without one would stand where it spawned for ever: despawning is a mind's.
2. **Its rules are entered** (`spawning::kNatural`): the rule `SpawnPlacements` registers for it is in
   `gen_spawning.RULES`, and every method of its classes that says where or how many - `getWalkTargetValue`
   (`WALK`), `checkSpawnObstruction`, `checkSpawnRules`, `getMaxSpawnClusterSize`, `isMaxGroupSizeReached` - is one
   the generator knows. `spawning.hpp` ends with the types a biome lists that are short of it, and what each lacks.

So **porting a mob that spawns** is `mob-ai.md`'s work, and then: read the rule of its type (`mcgen.py pseudo
net.minecraft.world.entity.SpawnPlacements --method 'static'` names it), enter it in `RULES` with a kind
`spawn_rules.cpp` has - or a new kind, written there - and the same for a class's own answer; `mcgen.py generate`
gives the digest to enter and says what is left. A rule is a kind and a block tag, never a type's name in C++.

**What a biome lists and is not made is drawn all the same**, with its weight (an enderman, a witch, a slime): the
group that drew it makes nothing. A category is as full as in vanilla - the cap is the cap - and fills more slowly,
with the types there are. A category none of whose types is made (the bats, the fish) is not tried at all: it would
try in every chunk on every tick and never fill.

## A tick (`tick_spawning`, before the chunks' own ticks)

```
counts by category            NaturalSpawner.createState: every entity but a mob that is to stay (PersistenceRequired) -
                                a pass over the table, not a count that is kept: a tag makes a mob persistent anywhere
the categories that are open  getFilteredSpawningCategories: spawn_monsters; the animals (isPersistent) on one tick in 400;
                                count < max * chunks / 289 - checked once, so a tick may overshoot
(none open: nothing more - the state of a world that is full)
who is near whom              the players by squares of 256 blocks; LocalMobCapCalculator: a mob counts for every player
                                within 128 blocks of its chunk's middle
every chunk of the area       that ticks, has a player within 128 blocks and ticks its entities (sim_refs), in an order
                                that is another each tick (a stride over the table, where vanilla shuffles a list)
  a category at a time        canSpawnForCategoryLocal: a player near with fewer than a cap of it
    a place                   getRandomPosWithin: a column, a height from the bottom to one over the highest block
    three groups from it      spawnCategoryForPosition, step for step and draw for draw
```

- **The area** (`SpawnArea`) is `DistanceManager.naturalSpawnChunkCounter`: the chunks within eight of a player's,
  loaded or not - their number is what a cap is measured by. Counted when a player crosses into another chunk
  (`move_spawn_area`, called by `move_simulation`), never per tick.
- **A mob is made only where it stays**: vanilla creates it, asks it (`checkSpawnRules`, `checkSpawnObstruction`)
  and throws it away; here its type is asked (`mob_may_spawn`), with the draws in vanilla's order (the yaw before the
  question). Who stands in its way is asked of the world - and not at all where a chunk is generated: vanilla asks a
  `WorldGenRegion` there, which has no entities, and a herd may stand in itself.
- **The draws are the level's random** (`Game::random`), which is not vanilla's generator: the same number of draws
  in the same order, and no more can be compared than how often and how many.
- **Cost.** A world at its caps pays the pass over the entities and nothing else. Below a cap it is a few draws and
  one block read a chunk of the area a tick, and a group's work for the tenth of those that land in the open.
  Not measured against vanilla yet (the benchmark pass).

## A new chunk (`spawn_generation_mobs`)

`ChunkStatus.SPAWN`: `spawnMobsForChunkGeneration` puts animals where the light lets them be, and a chunk is lit in
the world - so a generated chunk is marked (`Chunk::spawn_pending`, kept in its file's flags) and the game makes its
animals when it first ticks (`Dimension::to_spawn`, also in a game that stands still). Which, how many and where is
drawn from the seed and the chunk's place (`WorldgenRandom.setDecorationSeed`): **they are vanilla's own herds**, as
long as every creature of the biome has its rules entered - a type that has not is drawn as one that found no place,
and what follows it in that chunk is another draw than vanilla's. A type whose rules are entered and that has no mind
(a horse) is drawn exactly and not made. A flat world has none (`FlatLevelSource.spawnOriginalMobs` is empty).

## What a mob is made as

`finalize_spawn(slot, group)`: `SpawnGroup` is `SpawnGroupData` - the first of a group decides for the rest (a herd's
young: one in twenty behind the first; a zombie pack is young or not, all of it; spiders on hard share an effect).
Null for a mob that is made alone (`/summon`, an egg).

## Left out

- **Structures' own lists** (`ChunkGenerator.getMobsAt`: a witch's hut, a monument, an outpost - and the ancient
  city and the trial chambers, where nothing spawns): the world keeps no structure starts, so the biome's list
  holds there too.
- **`spawn_costs`** (`PotentialCalculator`): only two biomes of the nether have them; the generator stops if a
  biome of another kind does.
- **The custom spawners** (`ServerLevel.tickCustomSpawners`: phantoms, patrols, cats, sieges, the trader).
- **Jockeys, and what a mob holds and wears** (`gen_mobs.PORTED_MOBS` says so class by class).
- **A chunk's inhabited time**, which the difficulty of a place grows with (`Game::effective_difficulty`).
- **The world's border** and the game rule `spectators_generate_chunks` (every player counts for the area).

## Tests and probes

- `Spawning.*` (`tests/unit/spawning_test.cpp`): the area's table against a map; the generated rows against what
  the jar says of a few types, blocks and biomes, read by hand.
- `mobs_spawn_by_themselves` (run.py, `@test(spawn_mobs="true")` - **scenarios and the probes' servers of ours run
  with the rule off**): the caps (seventy monsters and ten animals for one player, and the pack or two a tick may
  go over), the distance, day and night, the rules, peace.
- `a_new_chunk_has_its_animals`: seven cows recorded on a vanilla server, each where it is here - and a restart
  that makes none twice.
- `tools/vanilla/structure_probe.py herds <exe>`: the animals of new chunks on both servers, same seed, game frozen -
  type, place and the way each looks, compared at places that have herds. A bot with a view of two chunks is shown
  what is within 32 blocks, and a vanilla server shows a client that stands still nothing new: the bot stands on
  the herd and says where it is. (`--keep=FILE`, then `--theirs=FILE`: vanilla's half, which is ten minutes, once.)
  2026-12-14: 103 animals at 21 places, 19 places the same to the animal. Where a place differs, look at the blocks
  first: a tree that stands across a chunk's edge is there or not by the order the chunks were decorated in, which
  is another on every run of either server - a vanilla server differs from itself there (a sheep in a trunk's place).
