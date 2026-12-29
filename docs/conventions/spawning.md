# Natural spawning

Mobs that come by themselves: `NaturalSpawner`, as `ServerChunkCache.tickChunks` runs it every tick, and as a chunk
is generated with it. What a mob does once it is there is `mob-ai.md`'s; that it goes again (`Mob.checkDespawn`) is
a mind's, and is there too.

## Where things are

| Where | What |
|---|---|
| `tools/mcgen/gen_spawning.py` -> `spawning.hpp`, `state_spawn.bin` | every table: the categories, a block state's bits, an entity type's row, a biome's lists, a structure's own - and the digests that hold the port to the jar |
| `src/server/mobs/spawn_rules.cpp` | where a mob may spawn: `SpawnPlacements` (`spawn_position_ok`, `top_spawn_pos`, `check_spawn_rules`) and what its classes say of a place (`spawn_box_free`, `mob_may_spawn`) |
| `src/server/mobs/spawning.cpp` | the cycle: who counts (`SpawnArea`, the players' grid), a tick (`tick_spawning`, `spawn_category_at`), which list holds at a place (`spawns_at`), a new chunk (`spawn_generation_mobs`) |
| `src/worldgen/spawn_boxes.cpp` | where a structure has a list of its own: the boxes a chunk keeps (`Chunk::structure_boxes`) |
| `src/server/mobs/structure_mobs.cpp` | who lives in a structure of a new chunk (`make_generated_entities`) |
| `src/server/mobs/spawning.hpp` | `SpawnReason`, `SpawnGroup`, `SpawnArea` |
| `Game::finalize_spawn` (`attributes.cpp`), `finalize_animal`, `finalize_monster` | `Mob.finalizeSpawn` and its classes', with the group a mob spawns in |
| `src/server/blocks/spawners.cpp` | the spawner (`BaseSpawner`), which asks the same rules of what it makes (`SpawnReason::kSpawner`) |
| `src/server/blocks/trial_spawners.cpp` | the trial spawner (`SpawnReason::kTrialSpawner`); its configs, its tag and its times are `trial_config.cpp`, what hangs over its players `src/server/entities/item_spawners.cpp` |
| `src/server/blocks/spawn_data.*` | `SpawnData` and `EquipmentTable`, read and written: what either spawner makes |
| `tools/mcgen/gen_trials.py` -> `trials.hpp` | the registry `minecraft:trial_spawner`, each config as its tag - and the digests of the trial spawner's classes |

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
gives the digest to enter and says what is left. A rule is a kind and a block tag, never a type's name in C++. (Of everything that
lives in the water the rules, the places and the obstruction are entered already: those types spawn from the day they think.)

**A school** (`mob_fish.cpp`) is what a group of cods, salmon or tropical fish is made as: `SpawnGroup::kSchool`, the first of it
its `leader`, whom each after it follows from its first tick. As many are made at a time as may follow one (`getMaxSchoolSize`, by
class in `gen_spawning.SCHOOLS`: a salmon's five, else a fish's eight). A tropical fish that is of no common kind is made alone:
`isMaxGroupSizeReached` (`gen_spawning.GROUPS`) is `SpawnGroup::full`, which the class's `finalize` sets and the tick of
`spawning.cpp` asks behind the cluster's size - the next of its three groups begins elsewhere.

**All that a biome or a structure lists is made.** (A type without a mind, or without its rule, is drawn all the same, with its
weight, and the group that drew it makes nothing: the cap stays the cap, and is filled more slowly. A warden, which no biome lists,
is a sculk shrieker's to call: `game-events.md`.) A category of which nothing can come where the dimension's chunks are is not tried
at all, for it would be tried in every chunk on every tick and never fill: `Game::spawn_categories_` has those that a biome or a
structure of some chunk lists that has been in this world (`natural_categories`, as each enters it), with a type that is made - so no
bat is looked for in the nether, whatever its chunks were made or imported with.

**Which list holds at a place** is asked in one function, `Game::spawns_at` (`NaturalSpawner.mobsAt`), by both looks of a tick -
what a group is to be, and whether the list where the walk has come to has that too (the type and how many at a time, whatever
it weighs there). Six structures say themselves what spawns in them (`Structure.spawnOverrides`: `spawning::kOverrides`, by
category), in the box of a piece or in the one around all of a start's: in an ancient city and in the rooms of a trial chamber
nothing at all, in a fortress its own monsters - on nether bricks anywhere in the box around it, too -, in a monument no
axolotls, and guardians for monsters, about an outpost pillagers, in a hut a witch and a cat. A list there is an answer, an empty
one also; only where no structure has one for the category does the biome's hold. So about an outpost come
pillagers, one at a time (`Pillager.getMaxSpawnClusterSize`), by day too: their rule asks for no dark (`checkPatrollingMonsterSpawnRules`: no
block's light over eight).

A chunk knows these boxes itself (`Chunk::structure_boxes`: eight bytes each, cut to the chunk, in the order of their
structures): vanilla asks the starts the chunk refers to, which here are gone once the chunks about them are made. The worker that decorates
a chunk leaves them there (`worldgen/spawn_boxes.cpp`: rule 12, a function of the seed and the place - a hut's with the height
its piece found), they are in its file, and most chunks have none: that is one test an attempt. Beside the six stand the pieces of
three more, which say nothing of what spawns: a bastion's, an end city's, a stronghold's - an advancement asks whether a player is in one (`records.md`, "Triggers";
which boxes of which structure are kept, and for whom: `kSpawnBoxes`, gen_structures.py). A chunk of a file that was written before
they were kept, or before there were as many, is told what it lacks as it is read, on the worker (`ChunkGenerator::find_structure_boxes`: its generator makes the starts about it
again, of these alone, and looks for a hut's floor), and has what was found in its file from then on; one that came from a vanilla world
has what that world says of its structures (`server/save/import_structures.cpp`), and keeps it. The herds of a new chunk ask the biome
alone, as vanilla's do (`spawnMobsForChunkGeneration`).

## A tick (`tick_spawning`, before the chunks' own ticks)

```
counts by category            NaturalSpawner.createState: every entity but a mob that is to stay (PersistenceRequired) -
                                a pass over the table, not a count that is kept: a tag makes a mob persistent anywhere
the categories that are open  getFilteredSpawningCategories: spawn_enemies_ (below); the animals (isPersistent) on one tick in 400;
                                count < max * chunks / 289 - checked once, so a tick may overshoot
(none open: nothing more - the state of a world that is full)
who is near whom              the players by squares of 256 blocks; LocalMobCapCalculator: a mob counts for every player
                                within 128 blocks of its chunk's middle
every chunk of the area       that ticks, has a player within 128 blocks and ticks its entities (sim_refs), in an order
                                that is another each tick (a stride over the table, where vanilla shuffles a list)
  a category at a time        canSpawnForCategoryLocal: a player near with fewer than a cap of it
    a place                   getRandomPosWithin: a column, a height from the bottom to one over the highest block
    three groups from it      spawnCategoryForPosition, step for step and draw for draw; what a group is of, by the list that
                                holds there (spawns_at): a structure's own, or the biome's
```

**The options** (`docs/config.md`): `mobs.caps` are `max` above, a category each; their defaults are the jar's, which a unit test holds them to
(`Features.TheCapsAreTheJars...`). `mobs.spawn_every`: only every so manieth tick has a round, and of the rounds of four hundred ticks the first is that
of the animals - as often as in vanilla, whatever the number. The time a chunk has been lived in is counted with every tick all the same.

**Whether monsters come is not asked in the tick**: `Game::spawn_enemies_` is `spawn_mobs && spawn_monsters` as they were when that was
settled last (`MinecraftServer.updateMobSpawningFlags`: as the server starts, by a new difficulty, by the rule `spawn_monsters`) - and not by
`spawn_mobs`. A world whose difficulty is set while `spawn_mobs` is off, and which has it turned on again, gets its animals and no monster
until one of the two others changes: vanilla's own, and a scenario or a probe that turns that rule on has to know it. A nether portal, a
pearl's mite and a zombie's call ask the two rules themselves (`spawning_monsters()`).

- **A dimension's own.** How dark a monster wants it is the dimension type's (`spawning::kMonsterLight`): in the nether up to
  seven of a block's light, in the end any light there is but none of a block's. The draw of thirty-two against the sky's
  light is no dimension's own and stays in all of them: under the end's open sky, which is fifteen, it refuses fifteen
  places in thirty-two. What a place is worth to a monster that would walk to it (`spawn_walk_value`: the darker, the
  better) has the dimension's ambient light in it: under that sky, as bright at the overworld's midnight as at its noon,
  an enderman is put, whose class asks nothing, and no zombie - not by a spawner either, unless it has rules of its own.
  The 24 blocks about the world's spawn are kept free in the dimension it is in, and in no other. A
  column with nothing in it is tried at the bottom of the world, which is no place: a nether of nothing (the tests') spawns
  nothing.
- **The area** (`SpawnArea`) is `DistanceManager.naturalSpawnChunkCounter`: the chunks within eight of a player's,
  loaded or not - their number is what a cap is measured by. Counted when a player crosses into another chunk
  (`move_spawn_area`, called by `move_simulation`), never per tick.
- **A mob is made only where it stays**: vanilla creates it, asks it (`checkSpawnRules`, `checkSpawnObstruction`)
  and throws it away; here its type is asked (`mob_may_spawn`), with the draws in vanilla's order (the yaw before the
  question). Who stands in its way is asked of the world - and not at all where a chunk is generated: vanilla asks a
  `WorldGenRegion` there, which has no entities, and a herd may stand in itself, or in a boat that lies over the chunk's
  border (`spawn_no_collision`: of a new chunk the blocks alone, or its herd would not be the seed's).
- **The draws are the level's random** (`Game::random`), which is not vanilla's generator: the same number of draws
  in the same order, and no more can be compared than how often and how many.
- **Cost.** A world at its caps pays the pass over the entities and nothing else - and one whose chunks list a category that finds no
  place in them (bats in a flat world, with nowhere dark under the ground) never is at them, as in vanilla. Below a cap it is a few draws and
  one block read a chunk of the area a tick, and a group's work for the tenth of those that land in the open.
  Not measured against vanilla yet (the benchmark pass).

## A new chunk (`make_generated_entities`, `spawn_generation_mobs`)

**First who lives in its structures** (`ChunkStatus.FEATURES` is before `SPAWN`): the tags generation left in the chunk
(`Chunk::made_entities`; `world-generation.md`, "A mob a piece makes") - and the crystals of the end's spikes, which do not live and are
made all the same (`end.md`) -, made as what was saved is (`Game::summon` with a tag) - nothing
is drawn, no rule of a place is asked, and neither is a game rule: `spawn_mobs` is about those who come by themselves. In peace a type that
is not allowed in it is gone for good - and with a drowned the nautilus it was to come riding, which is a drowned's to make. What the
natural caps make of them is vanilla's: a mob that is to stay is not counted, a villager and an iron golem are of no category that spawns,
a village's camel counts as a creature and an end city's shulkers as monsters. What no entity is made of stays in the chunk and is asked
about again when it next begins to tick; a chunk that has nothing left costs nothing.

**Who comes to stand in a block is left there**, as in vanilla. Some of a village's people come down in a room two blocks high on a log, a
door or a bed that they are over by a fiftieth, with their eyes in the ceiling. The first hurt has them panic, and they find no way: it
would begin in the block over the floor (`WalkNodeEvaluator.getStart`), which the ceiling is in, so it is that one node. They stand and
are dead in tick 191, there as here (`mob_probe -k villager_own`: a slab, a log) - but for about every second one on a bed, which throws
them up again, and from the air there is a way. A third of a snowy village's villagers have their box in a block as they are made, most by
a fiftieth of a side wall or under a ceiling that they fall out of, and stand where vanilla has them. Nobody is moved (there was a time
when those without a mind were, and that is over).

**Then its herds.** `ChunkStatus.SPAWN`: `spawnMobsForChunkGeneration` puts animals where the light lets them be, and a chunk is lit in
the world - so a generated chunk is marked (`Chunk::spawn_pending`, kept in its file's flags) and the game makes its
animals when it first ticks (`Dimension::to_spawn`, also in a game that stands still). Which, how many and where is
drawn from the seed and the chunk's place (`WorldgenRandom.setDecorationSeed`): **they are vanilla's own herds**, as
long as every creature of the biome has its rules entered - a type that has not is drawn as one that found no place,
and what follows it in that chunk is another draw than vanilla's. A type whose rules are entered and that has no mind
is drawn exactly and not made. What a herd has in common is its `SpawnGroup`: horses the first one's coat, each with
markings of its own, rabbits theirs - and every one of them behind the first is a young one (`baby_chance` 1) -, llamas theirs, each as strong as it is drawn. A zombie horse comes by night, as a monster does (its rule is a
monster's), and goes like one: `stays` is off for it alone of the horses. A flat world has none (`FlatLevelSource.spawnOriginalMobs` is empty). In a dimension with a
roof a place is looked for under it (`under_the_roof`): the first block below the first air, itself - lava, in which a strider spawns,
and ground, in which what spawns on the ground has no room.

## What a nether portal lets out (`Game::random_tick_portal`)

`NetherPortalBlock.randomTick`: where the dimension type says so (`dimension::Type::nether_portal_spawns_piglins`: the overworld's), on a draw of the
difficulty in two thousand, and with a player near enough for spawning (`player_near_to_spawn`), a zombified piglin at the foot of the
portal, on ground that is one's to spawn on. It is finalized as any mob is (`SpawnReason::kStructure`), and has a portal cooldown.

## The rules, all of them

Every rule `SpawnPlacements` registers (39 methods) is a kind of `gen_spawning.RULES`, every class's
`getWalkTargetValue` one of `WALK` and every `checkSpawnObstruction` one of `OBSTRUCTION` - each held to the digest of
its lines, and what one of them calls (`canSeeSkyFromBelowWater`, `getNearestPlayer`, `seedSlimeChunk`, ...) to
`METHODS`. A new class or a changed method stops `mcgen.py generate` with its lines printed: read them, port the
change in `spawn_rules.cpp` (`check_spawn_rules`, `spawn_walk_value`, `mob_may_spawn`), enter the digest. A kind
draws what its method draws, in its order - a coin and a draw of four for a bat, fifteen or forty for a drowned, ten and
the slime chunk's own `java.util.Random` for a slime. What a spawner does not ask is asked of `SpawnReason`: a spawner
skips the block below (`checkMobSpawnRules`), the sky of a surface monster and of a stray and a frostbite (which are asked for none in `#spawns_cold_variants_underground`), a drowned's and a
guardian's water at its feet, an endermite's and a silverfish's player near, and a skeleton horse's grass. A trial spawner is one
(`EntitySpawnReason.isSpawner`) and asks nothing of the light besides (`ignoresLightRequirements`): of a monster's rule, a drowned's
and `Animal.checkAnimalSpawnRules` - a rabbit's rule and its like, which look at the light themselves, ask it whoever makes one.

Some things a rule asks are of the game a mob is new in: a strider is in no lava on its first tick (`isInLava`), a
hoglin remembers no repellent, a turtle is not going home. A strider's `finalizeSpawn` makes another mob to sit on it
(`Game::finalize_strider`): whoever finalizes one asks for its row again, and a mob that is a jockey itself gets none
(`SpawnGroup::can_spawn_jockey`); in peace the piglin is not made, and the herd's group stays as it was. Natural spawning still makes only what has a mind - a rule
entered is not a type that spawns (`mob-ai.md`).

## The spawner (`server/blocks/spawners.cpp`)

`BaseSpawner.serverTick` with the same rules: its mob is put where its tag says or at a place drawn about it (two
`nextDouble`s, a `nextInt(3)`, two more), asked for room among the blocks, then `check_spawn_rules(type, kSpawner)` -
or its own light (`custom_spawn_rules`: block and sky light within their ranges, and no monster in peace) - then how
many of its exact class (`spawning::Type::klass`) are near, then a yaw (`nextFloat`), then `mob_may_spawn` (the walk
value only without rules of its own). A place its tag names outside the world (`Level.isInSpawnableBounds`, as
`/summon` asks; a NaN) is a mob that cannot be made, and it waits again: vanilla has no such test, and survives one
only because its floor saturates. Its tag is read once for all its tries, into buffers kept between ticks
(`spawner_bytes_`, `spawner_doc_`) - one that cannot place its mob tries every tick. What it makes next may be one object with an entry of its potentials, as in
vanilla (`SpawnerState::next`): an egg on it changes both. Its tag is written from its entry as vanilla's would be
(`write_spawner`), and its clients are sent it, less the potentials, whenever what it makes next is set
(`setNextSpawnData`: `sendBlockUpdated`) - built as it is set, which in vanilla's order of a tick is as it is sent.

What either kind of spawner does once the place is found is one function (`Game::make_spawned`): the mob is loaded from its tag, turned
some way, asked whether anything is in its way, finished as a new one if its tag is its id and no more, and dressed
(`equip_from_table`: `SpawnData.equipment` names a loot table of the type `equipment` - `loot::named_table` - and how likely each slot
drops what is in it).

## The trial spawner (`server/blocks/trial_spawners.cpp`)

`TrialSpawnerState.tickAndGetNext`, a case a state. **Its state and whether it is ominous are its block's**, read from there every
tick and kept nowhere else; everything else is a `TrialSpawner` (`trial_config.hpp`), whose tag is written from it when it is asked for.
What changed in a tick is said in its `TrialTick`: `changed` - what it saves, so its chunk is dirty -, `told` - what its clients are
shown (`getUpdateTag`: what it makes next and, while it is active, when), so that tag is written anew. A packet of it goes where vanilla
marks it updated (`world_.block_changed`) or changes its block.

- **A config is a name or a tag.** `TrialConfigRef` is an entry of the registry, by which it is saved again, or a config of its own; both
  are read by `read_trial_config`, the registry's once, as the server first asks. A number that its codec does not let through is that
  field's default (`docs/conventions/nbt.md`); a name of no entry is the default config.
  Where a data pack says something of `trial_spawner/` all of them are the files' (`packs/read/trial_spawners.cpp` -> `TrialConfigs`, `set_trial_configs`, once, ahead of any game's thread), and in a file a wrong number is a mistake: that entry is there and spawns nothing.
  Its loot tables are names, looked up when something is thrown out, so a `/reload` changes what they give.
- **Whom it finds** (`trial_detect_players`) is asked with every twentieth tick of the world's time and its place. `ClipBlock::kVisual` is
  what a look goes by (`BlockState.getVisualShape`): nothing of glass and bars, the outline of a fence, else what stops a body.
- **Ominous** (`trial_become_ominous`): a trial omen, or a bad one, which becomes a trial omen, of one of those who see it. This is the
  one place that reads either effect.
- **What an ominous one drops** is rolled once, from a seed of the world and of the thirty blocks it stands in (`dispensing_seed`), and is
  hung over somebody as an entity (`OminousItemSpawner`: a row, a tick, no move - as a cloud). When it lets go, `Game::shoot_stack` says
  what the stack is in flight, as for a dispenser: **what is made to fly is entered there** (`gen_dispense.SHOT_AS`), and falls from
  here too. What is no projectile comes down as an item.
- **A chamber's** are tags generation left: `adopt_kept_block_entity` makes a real one of each as its chunk is read, of an old world and of
  one imported from vanilla as well.

## The custom spawners (`server/mobs/custom_spawners.*`)

`ServerLevel.tickCustomSpawners`: the overworld's five, in vanilla's order - phantoms, patrols, cats, the siege of a village, the
wandering trader -, each tick as `tickChunks` ends (behind the random ticks), where the rule `spawn_mobs` is on; what they are handed
is `spawn_enemies_`. Each is a struct of `CustomSpawners` (its numbers, `Game::custom_spawners_`) and one function in a file of its own
(`spawner_phantoms.cpp`, `spawner_patrols.cpp`, `spawner_cats.cpp`, `village_siege.cpp`, `spawner_trader.cpp`): whoever writes one fills
these two. What a spawner saves goes where the world's other files are written (`Game::save_time`). (A patrol: `raids.md`, "A patrol".)
`Game::spawn_type(type, pos, reason)` is `EntityType.spawn(level, pos, reason)`: one at the foot of a block, turned any way, finished
and heard - and nothing asked of the place.

**The wandering trader** (`WanderingTraderSpawner`): every 1200 ticks a minute goes off `spawn_delay`, a day at first; when it is over
it begins anew, `spawn_chance` (of a hundred) is a quarter more for the next time - 75 at the most, and 25 again once one came - and is
drawn against. Then one time in ten it comes: to a player that is drawn of all who live, or rather to the bell of a village within 48
blocks of them (`poi_.find`), in one of ten columns drawn about that, where there is room for two by three by two, and not in
`#without_wandering_trader_spawns`. Its two numbers are the world's (`TraderVisits`: `wandering_trader` in `world.json`, and read of a
vanilla world's `data/minecraft/wandering_trader.dat`); the 1200 ticks are each run's own, as in vanilla. The rule is
`spawn_wandering_traders`. A column in a chunk that is not there is none, as in vanilla (`Level.getHeight`: the bottom of the world).

**The phantoms** (`PhantomSpawner`) come for a player, not for a chunk: once in one or two minutes, while the sky is dark enough
(`sky_darken_` from five on), over whoever stands under the open sky and has not slept for three days - and by the difficulty of the
place. How long that is, is the statistic `time_since_rest` (`Stats.TIME_SINCE_REST`; `records.md`, "Statistics"): every tick that the
player does not sleep counts it, lying down and dying set it to nought, a respawn and a change of dimension keep it.

`Game::try_spawn_mob` is `SpawnUtil.trySpawnMob`, for a village's golem: a column drawn about a place, the first ground in it by one of
the three strategies, the class's own rules, and the mob made, finished and heard. (A warden's and a creaking's are ports of their own,
`sculk_shriekers.cpp` and `creaking_hearts.cpp`: older than this.)

**Cats** (`CatSpawner`): once in 1200 ticks, by one of the players, in a village with over four beds held or in a witch's hut (whose pieces' boxes a
chunk has: `kSwampHut`). **A siege** (`VillageSiege`): rolled for at the clock's marker
`roll_village_siege` (`at_marker`), twenty zombies about a player who is in a village (`villages.md`).

## What a mob costs, and how long somebody lived there

- **`spawn_costs`** (`kCosts`, a biome's by `kCostsOf`: five rows of the jar's, two biomes of the nether): behind the other questions of a place, a type that costs something there comes only
  where the energy it brings is within its biome's budget (`potential_energy_change`: every such mob's charge over its distance). Who
  weighs is looked for as a tick first asks - in the overworld never -, and whoever the tick makes is added.
- **A chunk's inhabited time** (`Chunk::inhabited`): the ticks in which it ticked with a player near enough for mobs to spawn, whatever the rules let
  come. `Game::count_inhabited` does a sixty-fourth of the area a tick and adds sixty-four: up to 64 off each time somebody comes or goes, and right on the average. `effective_difficulty` asks it. As
  in vanilla it does not mark its chunk: it is written when something else does.

## What a hurt zombie calls (`server/mobs/reinforcements.cpp`)

`Zombie.hurtServer`, of whatever is a `Zombie` and thinks, on hard, where it is after somebody or somebody hurt it and its
chance (the attribute `spawn_reinforcements`) is drawn: fifty places about it, nought or seven to forty blocks off on each
axis, and one more of its type at the first that passes. A place is asked, in this order:

- whether its chunk ticks (vanilla asks no such thing: "Left out");
- `spawn_position_ok`, and `check_spawn_rules(type, kReinforcement)`, which is the type's own rule: a zombie's place is judged
  by a monster's light, a husk's by that and the open sky, a zombified piglin's by no light at all, a drowned's by that light and
  its water, and not by the draw and the depth a natural one is let by;
- for a player who lives and is no spectator within seven blocks (`alive_player_within`): there is none;
- for room: no block in the box it would have, no shulker and no boat (`spawn_box_free`), nobody and no liquid
  (`mob_may_spawn(..., rules = false)`). It is made at the block's corner, not in its middle: the box is in the three
  blocks west and north of it too.

It is after whom the caller is after, or else after who hurt it. The rules `spawn_mobs` and `spawn_monsters` stop it as they
stop a tick's. It is made **inside `Game::hurt`**: whoever hurts something holds no row, no record of a mover and no span
over that call.

## What a mob is made as

`finalize_spawn(slot, group)`: `SpawnGroup` is `SpawnGroupData` - the first of a group decides for the rest (a zombie pack
is young or not, all of it; spiders on hard share an effect). Of a herd each behind the first is young by its class's chance
(`SpawnGroup::baby_chance`: one in twenty, of camels one in five, of polar bears all); a hoglin draws one in five for itself
before that, the first too, and a frog is drawn like any other and never young for it. Axolotls draw nothing: all but the first two
of a group are young, and each is one of two variants that the first drew (`SpawnGroup::pair`). Null for a mob that is made alone
(`/summon`, an egg).

**What a villager and a zombie villager are** is settled ahead of the rest
(`finalize_villager_kind`, `VillagerDataHolder`): the kind of the biome they stand in (`gen::mobs::kVillagerOf`), once - unless an egg's component or a tag has
said it, or they were ever saved (`Cold::villager_settled`). Until then one is what its class makes it: of the plains, a zombie
villager with a trade of its own drawing, and nobody is told. Whoever changes what one is does it by `Cold::be_villager`, which knows
what a client is not told.

## Left out

- **A structure's own list in a chunk nobody can say it of**: one imported before the boxes were read (an import is made once), and
  one whose start stands in a vanilla chunk that is missing. The biome's list holds there. (The first keeps its vanilla `structures`
  tag, `Chunk::keep`, but that has the pieces only of what begins in the chunk; of all else that reaches into it, the name of the
  chunk where it begins, which whoever reads this one does not have.) Where two structures with lists for one
  category overlap, the first in the registry's order answers; vanilla's order is where the JVM put them, another each time it runs.
- **Of a trial spawner**: a loot table it names that is no container's gives nothing (`loot::named_table`: every one the jar's configs
  name is).
- **A reinforcement in a chunk that does not tick.** Vanilla asks a chunk that is loaded and does not tick as it is, and
  loads one that is not there, there and then (`Level.getBlockState`); here such a place is none, and the next is drawn.

## Tests and probes

- `Spawning.*` (`tests/unit/spawning_test.cpp`): the area's table against a map; the generated rows against what
  the jar says of a few types, blocks and biomes, read by hand.
- `mobs_spawn_by_themselves` (run.py, `@test(spawn_mobs="true")` - **scenarios and the probes' servers of ours run
  with the rule off**): the caps (seventy monsters and ten animals for one player, and the pack or two a tick may
  go over), the distance, day and night, the rules, peace; and by day the slimes, each in a slime chunk of the world's seed
  (`Spawning.ASlimeChunkIsTheSeedsAndItsPlaces`: the arithmetic). **Set the difficulty while the rule is on**: whether monsters
  come is asked of the rule then, and not again as it is turned back on.
- `slimes_come_in_a_swamp_by_the_moon`: a flat world whose chunks are given a swamp while the server is away, over nothing but
  four floors at the edges of the heights a slime may come in there; by a full moon and by a new one.
- `frostbites_and_strays_come_under_the_sky`: on frozen peaks and in ice caves (`/fillbiome`), on open ground, under a roof and in a drift
  of powder snow - where a stray may come and a frostbite may not (`EntityType.immuneTo`). On both servers, with a snowy plain:
  `compare.py mob_probe -k cold_spawns` - who comes at all is compared, how many of each is printed (`--keep`: `mob_probe.<server>.out`).
- `a_monster_spawns_by_the_light_of_its_dimension`: spawners in the nether and in the end, beside a torch and away from it -
  the light each dimension lets a monster stand in, and the one it does not. `mobs_spawn_in_the_nether`: nothing where there
  is nothing, and the wastes' own on a floor right about where the world's spawn is in the overworld.
- `a_hurt_zombie_calls_another`: who calls and who does not, where the other may stand (its light, its room, no player near),
  whom it is after and what both pay. A step about one kind of place builds the only ground there is, forty-five blocks
  over the rest, and says how often a hit draws it; all its hits are in one standing tick, each harder than the last. On
  both servers: `tools/vanilla/mob_probe.py`, part `fight`.
- `test_drowned_comes_by_itself_in_a_river`, `test_drowned_comes_riding`: a river in a floor of glass, and nobody but drowned in it; and
  the zombie nautilus under one with a trident, in a nether of nothing whose chunks are given the biome of dripstone caves while the
  server is away (`_in_biome`): there they come ten times as often as in an ocean, and need not be deep under the sea of a flat world.
  Who comes by itself is shown only to who sees that far: a scenario that waits for one *seen* has a view of four chunks or more.
- `nothing_spawns_in_a_trial_chamber`: an imported desert by night, a quarter of it in a room of one: nobody comes there, and in
  the other three they do. `a_fortress_has_its_own_monsters`: four floors in the nether - bricks and netherrack, in a piece, in the box
  around it, beside it. What a file says of a structure, and what a chunk answers: `Spawning.AStructureSpawnsWhatItsFileSays`,
  `Spawning.AChunkIsAskedWhatItsStructuresSpawn`; a chunk's boxes against the starts themselves, for each of the six: `SpawnBoxes*`;
  in a chunk's bytes `ChunkBytes.StructuresBoxesAreKeptAndAskedForOnce`, of a vanilla chunk `Import.AStructuresBoxesAreReadWhereItStarts`.
  On both servers: `tools/vanilla/structure_probe.py spawns <exe>` (`-k fortress`; `--keep=FILE`, then `--theirs=FILE`).
- `a_new_chunk_has_its_animals`: seven cows recorded on a vanilla server, each where it is here - and a restart
  that makes none twice. `a_herd_of_polar_bears_has_its_cubs`: a herd of two of the same seed (found by asking
  ours), the second a cub - what a herd's group makes of each after the first.
- `a_village_has_its_people`: eighteen of a village of the desert, each where the jar's own classes put it - and a restart that makes
  none twice. `a_ship_of_the_end_and_a_bastion_have_their_keepers`: shulkers and piglins in the other two dimensions, and brutes that a
  peaceful game does not make. `who_a_chunk_came_with_is_made_by_the_rules`: tags written into a chunk's file by hand - a player's, of
  which nobody is made, a rider's and its mount's, in peace and not. What `finalizeSpawn` makes of each kind: `StructureMobs.*` (`tests/unit/structure_mobs_test.cpp`). On both
  servers: `tools/vanilla/structure_probe.py people <exe>`.
- `a_villager_is_of_its_biomes_kind`, in a flat desert: a villager and a zombie villager of an egg, of a bare `/summon`, of a tag that
  says nothing of it, killed and cured. `a_zombie_villager_and_a_drowned_are_made_as_any_zombie`: two hundred and forty of each by eggs, on
  hard in an old world - what is drawn of them, and what the egg's tag says over it.
- `a_zombified_piglin_comes_out_of_a_nether_portal`: when one does, when none does, and that it does not go back in.
- `a_spawner_spawns` (run.py) and `tools/vanilla/block_probe.py`, section `spawners` (`compare.py block_probe -k
  spawners`): spawners whose mob is put where its tag says - the dark of a box, the light, peace, grass and stone, a
  spawner's own rules, how many are near, a player's range, an egg; no step differs (2026-12-14). The probe's servers
  start in peace on vanilla's side only: the section says `difficulty easy` on both.
- The trial spawner: `Trials` (unit: every config of the jar against a table by hand, its tag, wrong numbers, its times, what its mobs
  wear), `a_trial_is_beaten`, `a_trial_waits`, `an_omen_makes_a_trial_ominous`, `what_hangs_over_a_trial_falls`,
  `an_egg_on_a_trial_spawner`, `a_trial_is_kept_across_a_restart`, `the_trials_of_a_new_chamber_are_real`,
  `the_trials_of_an_old_world_are_real` (run.py), and `block_probe`, section `trial`: its steps count their ticks from one level event
  to the next (`events`). When it looks for players goes by each world's own time, so a step that waits for that is long enough for
  any and ends where nothing happens.
- `tools/vanilla/structure_probe.py herds <exe>`: the animals of new chunks on both servers, same seed, game frozen -
  type, place and the way each looks, compared at places that have herds. A bot with a view of two chunks is shown
  what is within 32 blocks, and a vanilla server shows a client that stands still nothing new: the bot stands on
  the herd and says where it is. (`--keep=FILE`, then `--theirs=FILE`: vanilla's half, which is ten minutes, once.)
  2026-12-14: 103 animals at 21 places, 19 places the same to the animal. Where a place differs, look at the blocks
  first: a tree that stands across a chunk's edge is there or not by the order the chunks were decorated in, which
  is another on every run of either server - a vanilla server differs from itself there (a sheep in a trunk's place).
