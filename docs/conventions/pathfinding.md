# Pathfinding

**Built (2026-12-13): the search, and following a path on the ground.** `net.minecraft.world.level.pathfinder` of
26.3 is ported - the search, the type of a cell, the walking evaluator - and of
`net.minecraft.world.entity.ai.navigation` `PathNavigation`, `GroundPathNavigation` and a spider's
`WallClimberNavigation`; each is held to a vanilla server by recordings (the paths it found, the walks its cows
took) and by the probe's `fight` part. What walks and swims (2026-12-22: `AmphibiousNodeEvaluator`,
`AmphibiousPathNavigation`, a frog's classes of both) is held by a frog's paths, seventeen of the recorded ones. What only
swims (2026-12-23: `SwimNodeEvaluator`, `WaterBoundPathNavigation`, a turtle's class of the amphibious one) is read from the jar and
held by `tests/unit/swim_test.cpp`; what flies (the same day) by `tests/unit/fly_test.cpp`: no path of a vanilla server's fish or
bird is recorded yet. A part that is built
keeps its paragraph as its rule; what building it shows to be otherwise is changed here in the same commit. Who asks
for a path, and what moves a mob along one, is `docs/conventions/mob-ai.md`.

**A path is vanilla's, node for node.** Which way a zombie takes round a fence is seen, and farms are built on it.
`ai::find_path` gives the nodes `PathFinder.findPath` gives for the same blocks, the same mob and the same targets -
the same nodes, in the same order, of the same types - and is held to paths a vanilla server found itself (below).
What is ours is what a search costs.

## The order is vanilla's, and is not improved

It is the answer, as the order of dust is (`redstone.md`). Each of these decides between two ways of one length:

- **The open set is `BinaryHeap`**, method for method: `insert` at the end and `upHeap` while `cost < parent.f`,
  `downHeap` to the left child when `leftCost < rightCost`, `changeCost` up or down by the new cost. Which of two
  nodes of one `f` comes out first is the heap's history: no `std::priority_queue`, no bucket queue.
- **Neighbours** are `WalkNodeEvaluator.getNeighbors`': north, east, south, west, then the diagonals north-east,
  south-east, south-west, north-west (`Direction.Plane.HORIZONTAL`, each with its `getClockWise`), every one asked
  of `findAcceptedNode` with all it does - `tryJumpOn`, `tryFindFirstGroundNodeBelow`,
  `tryFindFirstNonWaterBelow`, `canReachWithoutCollision`, `isDiagonalValid`.
- **Float where vanilla has float**: `g`, `h`, `f`, `walkedDistance`, `costMalus`, and `Node.distanceTo` as the
  `Mth.sqrt` of float squares. `h` is the distance to the nearest target times 1.5 (`FUDGING`) - but the start's,
  which is not multiplied.
- **The loop, in its order**: `++count >= maxVisitedNodes * multiplier` ends it before the pop; the popped node is
  closed; every target within `reachRange` of it by `distanceManhattan` is reached, and one reached ends the loop;
  a node `maxPathLength` or more from the start (`distanceTo`) is not expanded; a neighbour is taken when its
  `walkedDistance < maxPathLength` and it is not in the open set or `g + distance + costMalus` is less than its `g`.
- **A node is one record a key for the length of a search**, and the key is `Node.createHash` - vanilla's
  `Int2ObjectOpenHashMap` has no other, so two positions 256 apart in height or along z are one node there, and
  here (no search of a usual follow range reaches that far; one with the attribute raised does).
  `getNodeAndUpdateCostToMax` keeps the higher malus; `getBlockedNode` and `getClosedNode` write over a node
  whoever holds it, in the open set or not.
- **The end**: of the targets reached, the path of fewest nodes; with none reached, to each target its best node
  (`Target.updateBest`: the least distance, not multiplied) and of those paths the least `distToTarget`, then the
  fewest nodes. Several targets are a `HashMap` of `Target`s by that same hash, and the ones reached a `HashSet` of
  another size: their orders decide between equals (`map_order` in path.cpp). Nearly every search has one - and no
  search of several is recorded: that part is the jar's, read and not compared.
- **What a search leaves in a node is told**: `walkedDistance` is written to a neighbour whether it is taken or
  not, and the evaluator writes a type and a malus over a node that is closed. An operator is shown the nodes as
  they are when the search ends, so the closed set is listed then, not as nodes are taken off the heap.

What is left out is work whose answer is known - how a cell is judged, below - never a node that vanilla would have
looked at, and never another order among those it looks at.

## Where things are

`src/ai/`, namespace `ai`: a layer of its own between `world` and `server` (AGENTS.md's list of layers and
`docs/layout.md` get it with its first file). It reads blocks and knows no game, no entity table, no packet, no
clock - so it runs in a unit test, as `src/phys` does.

| File | What |
|---|---|
| `path.hpp`, `path.cpp` | `Walker`, `PathAsk`, `Node`, the heap and the tables of a search (`PathScratch`), `Path` and where paths are kept (`PathPool`), `PathDebug`, `find_path` |
| `path_type.hpp`, `path_type.cpp` | `PathType`; the type of a cell (`cell_type`, `slow::cell_type`), the blocks a search reads (`Cells`) |
| `walk_nodes.cpp` | `WalkNodeEvaluator`: the start, the neighbours, steps up and falls, the type of a mob's box at a cell. `AmphibiousNodeEvaluator` is this one with a flag (`Walker::amphibious`: it extends it), and a frog's class of it two lines more |
| `swim_nodes.cpp` | `SwimNodeEvaluator`: the start, the neighbours, the type of a mob's box at a cell, to what only swims (`Walker::swims`) |
| `fly_nodes.cpp` | `FlyNodeEvaluator`: the start, the twenty-six neighbours, the type of a cell in the air (`Walker::flies`; it extends the walker's, whose type of a box it asks: `detail::type_of_box`) |
| `random_pos.hpp`, `random_pos.cpp` | the places a mob draws to go to: `DefaultRandomPos`, `LandRandomPos`, and of what flies `AirAndWaterRandomPos`, `AirRandomPos`, `HoverRandomPos` |
| `navigation.hpp`, `navigation.cpp` | `PathNavigation`, `GroundPathNavigation`, `WallClimberNavigation`, `AmphibiousPathNavigation` (a frog's and a turtle's too), `WaterBoundPathNavigation` and `FlyingPathNavigation` over `ai::Nav` (a mind's: `mind.hpp`): asking for a path, taking one, following it, giving it up |

The tables are `tools/mcgen/gen_mobs.py`'s (`mobs.hpp`): `path::kState` (`state_path.bin`), `path::kFloor`
(`state_floor.bin`), `PathType`'s constants and maluses, and `mobs::kMalus` - what a path type costs each entity type.
The generator holds the port to the jar it was read from: `PORTED` has the digest of the bytecode of every class
src/ai is a port of (`PathFinder`, `BinaryHeap`, `Node`, `Target`, `Path`, `NodeEvaluator`, `WalkNodeEvaluator`,
`PathfindingContext`; `PathNavigation`, `GroundPathNavigation`, `WallClimberNavigation` and the four controls), and a class that reads
otherwise stops `generate` with the word to read it again. `path::kWalk` (`state_walk.bin`) is what following a
path asks of a state: is its block a door, a fence, a cauldron.

## What walks and swims

`AmphibiousNodeEvaluator` (a drowned's, an axolotl's, a turtle's, a frog's) is `WalkNodeEvaluator` with these
differences, each of which is a test of `Walker::amphibious` in `walk_nodes.cpp`:

- **What a type costs, for the length of a search**: `WATER` nothing, `WALKABLE` six, `WATER_BORDER` four
  (`prepare`), whatever the mob's own malus is (`ai::swimming_malus`, a copy of its row made for the search).
  `done` gives back the last two **and not the first**: from its first search on water costs such a mob nothing
  outside a search too (`Nav::water_free`, asked by `random_pos.cpp`'s `has_malus`) - a frog, which is made with a
  malus of four, draws no place in water to swim to before it has once looked for a way.
- **The start** in water is the cell of the box's lower north-west corner, half a block over its feet; out of water
  it is the walker's.
- **A cell of `WATER` is taken as it is** (`findAcceptedNode`), as a walkable one is - no looking for the ground
  below - and its floor is its middle. A block of water is `WATER` whatever is under it, but `WATER_BORDER` where the
  state of one of the six blocks beside it is `BLOCKED`.
- **Two neighbours more**, behind the eight: the cell right over and the cell right below, both looked at before
  either is taken (a node may be written over by the second), each only where it is `WATER` - never a `WATER_BORDER`:
  something at the bottom rises through the cell over it, but does not go down into the last cell over a floor.
- **`prefersShallowSwimming`** (`Walker::shallow`): a neighbour that is `WATER` more than ten blocks below the level of
  the sea costs one more - one more with every node it is a neighbour of: the malus of a node grows.
- **A frog's class of it** (`Walker::frog`): what lies over a block of `#frog_prefer_jump_to` (a lily pad, a big
  dripleaf) is `OPEN` - so a way down from there ends on the pad, which is `DROP_DOWN` and no way to a frog - and it
  begins at its feet, not half a block over them.

## What only swims

`SwimNodeEvaluator` (a fish's, a dolphin's, a guardian's, a tadpole's, a nautilus's) shares nothing with the walking one: no floor,
no step, no fall. `Walker::swims` picks it in `find_path`; `swim_nodes.cpp` is the whole of it.

- **The start** is the cell of the box's lower north-west corner, half a block over its feet, whatever is there.
- **A cell is `WATER`** where every block of the mob's box is water and the last one looked at can be swum through
  (`isPathfindable(WATER)`), else `BLOCKED`. **`BREACH`** is a cell of air over what can be swum through - to who may leap
  (`Walker::breaches`: a dolphin, `allowBreaching`), and nothing to anybody else.
- **The neighbours** are the six beside it in `Direction`'s order, then the four diagonals of its level, each where both cells it
  passes between were found.
- **A cell that holds no fluid costs eight more, each time it is looked at**: the malus of a node grows with every node it is
  beside, as that of deep water does to what prefers the shallows.

## What flies

A class whose `createNavigation` makes a `FlyingPathNavigation` says so in its `gen_mobs` entry, and that is all the engine wants:

| In the entry | Of the class | Then |
|---|---|---|
| `"nav": "flying"`, `"bee"` | `new FlyingPathNavigation(this, level)`, `Bee$1` | `Nav::kind` (`kNavFlying`, `kNavBee`), a search by `fly_nodes.cpp` |
| `"nav_says": {"float": True, "path_length": 48.0}` | `setCanFloat(true)`, `setRequiredPathLength(48.0f)` of its `createNavigation` | `Game::make_mind` tells the navigation |
| `"fly_control": (20, True)` | `this.moveControl = new FlyingMoveControl(this, 20, true)` | `Game::think` calls `Game::fly` in `move_control`'s place |

The generator holds each to the bytecode, both ways: a class that says what its entry does not stops it. A ghastling's
(`kNavGhastling`) is no entry's: a happy ghast makes that navigation, and a `FlyingMoveControl(this, 180, true)`, as it comes to be
a baby, and drops them as it grows up. Its own code sets `Nav::kind` and calls `Game::fly` with those two numbers
(`server/mobs/mob_happy_ghast.cpp`). A grown one, and a ghast, look for no way at all: they are pushed straight to where they want to be
(`server/mobs/ghasts.hpp`, `physics.md`).

- **The search.** Every one of the twenty-six cells about a node is asked for, whatever became of those before: a `WALKABLE` one
  costs one more **each time** (`findAcceptedNode`), so what flies keeps off the ground by how often a cell was looked at, and none of
  the asking may be saved. A cell between two others is a neighbour where both are open to the mob; a corner, where all six are.
- **The start** of a small mob (under a block on average) that is where it cannot be is one of ten cells it *draws*
  (`Walker::draws`, from `NavEnv::random`): the one search that takes from the generator. A search in a test draws nothing, unless it
  is handed something to draw from.
- **The navigation** (`ai::flying(nav)`) can ask anywhere but on somebody's back (`canUpdatePath`; there too, in a liquid, if it
  floats), of the very block it is given; it measures from the mob's feet, hands on the node's own height, and goes for the next node
  as soon as it is within two blocks of one and a line to it is clear - of fluids as well, but for a ghastling. It stops at a block
  whose top is whole (`entityCanStandOn`), a bee over whatever is no air: `nav_stable_destination` wants to know how high the mob is,
  for scaffolding.
- **`ai::nav_on_ground(nav)`** is `canNavigateGround()`, and `GoalUtils.hasGroundPathNavigation`: a goal that opens doors asks it. A
  goal that asks `instanceof FlyingPathNavigation` (`FollowMobGoal`, `FollowOwnerGoal`) asks `ai::flying`.
- **`Nav::held`**: it does not tick at all - a bee's, for as long as it pollinates (`Bee$1.tick`); its path is kept, and it goes where
  its goal tells its move control.
- **`FlyingMoveControl`** (`ai::fly_control`, by `Game::fly`) steers up and down (`Steer::yya`) at the speed it goes ahead with, by
  `FLYING_SPEED` off the ground, and **takes the mob's gravity off it**: `NoGravity` is on from its first tick on the way, everybody is
  shown it, and it is saved. One that does not hover has it back where it wants nothing. `Game::set_no_gravity(row, on)` is the
  one way to write it of what moves: the flag and the body's own are two. One that rises looks straight down until its look
  control has its turn (`rotlerp` answers 340 for -20, and `setXRot` holds that to 90); that is vanilla's, and is seen.
- **Wandering** is `WaterAvoidingRandomFlyingGoal` (`server/mobs/flying.cpp`, a row with a `speed`): over the ground by one to three
  blocks, else anywhere, ahead of where it looks (`Goals::looks_along`: `getViewVector(0)`). An allay's and a happy ghast's
  `RandomStroll.fly` and `AnimalPanic` draw by `AirAndWaterRandomPos` as well: `ai::air_and_water_random_pos`.

Held by `tests/unit/fly_test.cpp`, worked by hand from the jar. **No path of a flyer is recorded yet**: the first mob that thinks with
one gets scenarios in `mob_probe.py`'s part `paths`.

## A search is a pure function

```cpp
Path* find_path(const world::Dimension& blocks, const Walker& who, std::span<const proto::BlockPos> targets,
                const PathAsk& ask, PathScratch& scratch, PathPool& pool, PathDebug* debug = nullptr);
```

`PathAsk` is what `findPath` is asked and what its `PathFinder` was made with: `max_length`, `reach`, `max_visited`
(the navigation's count of nodes), `visited_multiplier`. The answer is never null for a target or more: a mob
that cannot move a step gets the node it stands in.

- **`Walker`** is what `NodeEvaluator` reads of its `mob`, as plain numbers made by whoever asks, for this one
  search: where it is, its box, whether it stands, whether it is in a fluid it floats in, its width and height
  (`entityWidth = floor(width + 1)`: a zombie is one cell by two, a spider two by one by two), `maxUpStep` (its
  attribute), `getMaxFallDistance()` (its health, its target and the difficulty are in that number, as they are when the path
  is made: the search asks the game for it - `NavEnv::max_fall`, `Game::max_fall_of` -, so a target that a goal or a
  behaviour took in this very tick is in the paths this tick asks for), its malus for
  each path type (a row of `gen::mobs::kMalus` - what its classes' constructors set - or the mind's own, once a
  goal has changed one, or what this search alone goes by: `Self::search_malus`, `Mob.onPathfindingStart`), `canFloat` /
  `canOpenDoors` (a zombie that breaks doors: `Nav::can_open_doors`) / `canPassDoors` / `canWalkOverFences`, `canStandOnFluid`
  (a strider's, of lava), and who it is to a shape that asks (`world::Who`).
- **The blocks are the world as it is** when the search is asked for. A chunk that is not loaded is air to it, and
  so is what lies above and below the world (`PathNavigationRegion`: `EmptyLevelChunk`). No entity is in a path's
  way (`getEntityCollisions` answers nothing there).
- **`PathScratch`** is everything a search allocates - the node records, the table from key to node, the heap, the
  type of the mob's box by position (`pathTypesByPosCacheByMob`) - kept by the caller and reused: no allocation
  once it has grown, cleared by a generation count, not by a sweep. A node is referred to by its index: making
  another may move the records. Vanilla's other cache, whether a box collides (`collisionCache`), is not kept: a
  box is asked once or twice a search, and here asking costs less than remembering.
- **It runs where it is asked for, on the tick thread.** A goal asks in the middle of its mob's tick and the answer
  moves that mob in that same tick; the blocks may be other blocks a mob later. A path that comes back a tick late,
  or one searched in a world of a tick ago, is another path. (docs/architecture.md once sketched searches on
  workers: that was before the jar was read.) What would come first if a number asks for more: a search remembered
  for as long as nothing it read has changed - its mob, its targets and the blocks of the chunks it looked at - as
  dust is not asked twice. Not built until `bench` asks.

## The type of a cell is a table and a rule

- **`gen::path::kState[state]`** is a byte a block state: `WalkNodeEvaluator.getPathTypeFromState` (gamedata
  `states.path_type` - the extractor asks that very method) and the three bits of `BlockBehaviour.isPathfindable`
  (`states.pathfindable`: LAND, WATER, AIR). Vanilla keeps 4096 answers a level (`PathTypeCache`) and drops one when
  its block changes; a table has nothing to drop.
- **`ai::cell_type(x, y, z)`** is `getPathTypeStatic`: the state's own type unless that is `OPEN`; then by the
  type below - `OPEN`, `WATER`, `LAVA`, `WALKABLE` leave it `OPEN`; `FIRE`, `DAMAGING`, `STICKY`,
  `DAMAGE_CAUTIOUS` are passed up; `POWDER_SNOW` is `ON_TOP_OF_POWDER_SNOW`, `DROP_DOWN` `ON_TOP_OF_DROP_DOWN`;
  anything else makes it `WALKABLE`, and then `checkNeighbourBlocks` looks at the 24 cells around it (x, then y,
  then z, the column itself left out) and the **first** it meets of `DAMAGING` (-> `DAMAGING_IN_NEIGHBOR`), `FIRE`
  or `LAVA` (-> `FIRE_IN_NEIGHBOR`), `WATER` (-> `WATER_BORDER`), `DAMAGE_CAUTIOUS` decides. The order is kept: a
  cell beside both water and a cactus is what the walk meets first.
- **The 24 are not read where there is nothing to find**: a section knows whether it holds a fluid - water and lava
  are two of those five types, and the generator stops if a state of either holds none - and whether it has held
  anything else of them (`Chunk::danger_sections`: set with such a block and never cleared, as `fall_sections`;
  `Dimension::kDanger`, `Cells::danger_near`), and a cell whose neighbourhood lies in sections that say no is
  `WALKABLE` at once. The long way is kept beside it (`ai::slow::cell_type`) and a test throws random worlds at
  both (`Path.ACellIsTheTypeTheLongWayGives`), as `world::slow::` holds the collision shortcuts.
- **`ai::box_type`** is `getPathTypeOfMob` over `getPathTypeWithinMobBB`: the types of the cells of the mob's box,
  as a set - a closed wooden door a `WALKABLE_DOOR` to who opens doors, an open door `BLOCKED` to who may not pass
  one, a rail `UNPASSABLE_RAIL` to who does not stand on one. Then the reduction, over that set in the enum's
  order (it is an `EnumSet`: not the order of the cells): one type is that type; else `FENCE`; else
  `UNPASSABLE_RAIL`; else the first with a malus below nought; else the highest malus, the later of two equals -
  which for what is more than a cell wide is `BIG_MOBS_CLOSE_TO_DANGER` where its own cell is cheaper, and for the
  rest is `OPEN` where its own cell is `OPEN` and the highest costs nothing.
- **The floor** (`getFloorLevel`) is the top of the collision shape below, as the tables have it for nobody in
  particular (`CollisionContext.empty()`: `path::kFloor`, a byte a state); a shape that is its block entity's
  (`Dimension::moving_shape`) is asked for. `hasCollisions` is `world::no_collision` with the walker's `Who`. Where
  vanilla asks `FluidTags.ENTITY_FLOATABLE` so does the port (`world::floats_things`). Half of what makes a state its type are tags:
  `gen_mobs._path_states` is the method line for line, for a data pack may change them (`data-packs.md`, "Tags").
- **`PathType`** is vanilla's enum with its ids and default maluses; `gen_mobs.py` stops at a constant it does not
  know or a malus that has changed.

## A path, and whose it is

- A `Path` is its nodes (position and type - what following reads), its target, whether that was reached, how far
  off it ended (`distToTarget`), and how far along its mob is (`nextNodeIndex`). It lives in `PathPool` (by size:
  no allocation a search) and belongs to one navigation or one goal at a time; whoever drops it gives it back
  (`PathPool::drop`). `Path::same_as` is `Path.sameAs`.
- **Who asks for a way in every tick asks by `nav_move_to_again`** (`Leashable.closeRangeLeashBehaviour`: a mob on a lead; a cat that
  wants to its owner's bed), or by `nav_move_to_entity_again` of an entity (`OcelotAttackGoal`, `RangedAttackGoal`):
  `nav_move_to(x, y, z)` to the bit, but that a search which would find what the last one found is not made - the same
  walker (`Walker`, `PathAsk`: compared whole), the same block, and no chunk about what it looked at changed since
  (`Chunk::frame_version` against `Dimension::changes()`; none is remembered where a shape was a block entity's). A field
  that a search comes to depend on goes into `Walker` or `PathAsk`, or this one no longer sees it change. Held to the plain one by
  `Leash.AWayThatIsRememberedIsTheOneThatWouldBeFound`; its cost: `bench 'ai: led'`.
- **Which path a mob keeps is vanilla's rule and is seen**: `nav_create_path` hands back the path it has while that
  is not done and leads to the target asked for; `nav_move_to(path)` keeps the old one - and how far along it is -
  when the new one has the same nodes (`Path.sameAs`), and gives the new one back. A port that always takes the
  new path starts every mob over at each recalculation. "Leads to" is `targetPos`, and that is the place the last path was
  found to, whether anybody took it: a goat that is off for a stroll and tries where it could ram from
  (`PrepareRamNearestTarget`) is handed its stroll when it is then sent there, and takes that to its end first.
- **A path a goal keeps from its `canUse` to its `start`** (`MeleeAttackGoal.path`, `AvoidEntityGoal.path`) may be
  the navigation's own - `createPath` hands back the one it has - and between the two the selector stops the
  goals this one takes a flag from, which stop the navigation. In vanilla the object outlives that; here
  `ai::nav_lend(nav, path)` in `canUse` says that a goal holds it (`Nav::lent`: `nav_stop` then lets go of it
  without giving it back), and `ai::nav_take(nav)` in `start`, before `nav_move_to(path)`, that it is handed
  over. A path that is not the navigation's is the goal's until then, and `nav_move_to` takes or drops it.
- `trimPath` writes a path in place, as vanilla's does: a node in a cauldron is the cell over it. With `avoidSun`
  (`Nav::avoid_sun`, a `RestrictSunGoal`'s), unless the mob stands under the sky itself, the first node under the
  sky ends it (`truncateNodes`): the game answers `NavEnv::sees_sky`.
- **What a search looked at** (`PathDebug`) is its path's own (`Path::debug`), kept only while an operator is told
  of paths (`NavEnv::capture`: `PathFinder.captureDebug`), and gone with the path.

## Following one (`ai::Nav`)

`PathNavigation` is state of the mob's mind and arithmetic over it (`nav_*` in `navigation.hpp`, over a `Mind`, a
`Self` - what it reads of its mob - and a `NavEnv`: the blocks, the scratch, the pool, the game time) - no object a
kind, a kind is a byte:

- **Kinds**: ground (`GroundPathNavigation`, nearly every mob), wall climber (spiders), water bound (fish, dolphin,
  guardian), amphibious (drowned, axolotl, turtle, frog), flying (parrot, bee, allay, the wither). All are built (`Nav::kind`, from
  the type's `createNavigation`: `gen_mobs` `nav`, by `NAVIGATIONS`). What goes in the water has the kinds from
  `kNavFirstOfWater` on (`ai::in_the_water`); a new one of anything else takes a number below it.
- **The amphibious one** (`ai::amphibious(nav)`) is `PathNavigation`'s own, not the ground's: it can always ask
  (`canUpdatePath`), of the very block it is given - no surface is looked for, no chunk asked about -, measures from
  the middle of the mob (`getTempMobPos`), hands the move control the node's own height (`getGroundY`), and calls a
  place stable that has anything but air below it. In a liquid it goes for the next node but one as soon as it is
  within two blocks of the next and a line to that is clear (`canMoveDirectly`): it does not touch every node, it
  passes one a tick. A frog's (`kNavFrog`) cuts no corner at a `WATER_BORDER`. What moves a mob along it in water is a
  move control of its own, `SmoothSwimmingMoveControl` (`ai::smooth_swim_control`, by `gen::mobs::Mob::smooth`).
- **The water bound one** (`ai::water_bound(nav)`; `"nav": "water_bound"`) is that in all but this: it can ask only in a liquid - a
  dolphin (`kNavBreaching`, which the generator gives that type alone, as `createPathFinder` asks) anywhere -, tries the line to
  the next node wherever it is, is at a node only within half a block of its height, and may stop in anything that is not solid
  all through. **`setCanFloat` does nothing to what goes in the water**: making a `FloatGoal` or a `Swim` says so through
  `ai::nav_set_can_float`, never by the field - what cannot float is pushed up by 0.3 where it jumps in water.
- **A turtle's** (`kNavTurtle`; `"nav": "turtle"`) is the amphibious one and a question: while it travels (`Nav::only_water`, which its
  class sets with `travelPos` and clears with it) it stops nowhere but in a block of water.
- **The wall climber** is the ground's and three lines: every `createPath` remembers where it was asked to
  (`pathToPosition`: `Nav::path_to` - whatever becomes of the search); and with no path left its `tick` is only
  this - the move control is handed that place (the block's corner, as vanilla's is) until the mob is within its
  own width of the block's middle, or over it and within that of its column. So a spider whose path ends at a
  wall walks on into it, and the physics takes it up (`phys::Body::climbs`). That tick counts nothing: a
  navigation with no path has no stuck check and no delayed recomputation. Its `moveTo(entity, speed)` has a
  reach of nought and goes for an entity it has no path to: `nav_move_to_entity` without a reach, which is what every goal asks that
  says none (a skeleton on a spider: `riding.md`).
- **The strider's** (`kNavStrider`) is the ground's and one method: a cell of lava is a place to stop at (`isStableDestination`). That
  it stands on lava (`Walker::stands_on_lava`: a search begins at the top of the lava it is in) goes with the navigation, for no
  other class has either. A class with a navigation of its own (the bee's)
  overrides a method or two: an option of its kind, entered
  in `gen_mobs.NAVIGATIONS` - a navigation class nobody entered stops the generator.
- **The warden's** (`kNavWarden`) is the ground's with a `PathFinder` of its own, to which a step up or down is as long as one on the
  level (`Walker::level_steps`; what is left to the target is as far as for anybody). So it goes over what others go about.
- **A creaking's** (`kNavCreaking`) is the ground's with a node evaluator of its own, `HomeNodeEvaluator`: to one that is bound to a
  heart a cell more than thirty-two blocks from that is `BLOCKED`, unless it is nearer than the mob is itself (`Walker::bound`,
  `ai::bind_to_home`; asked before anything else of a cell, `own_type`). That it does not tick while the mob may not move is
  `Game::think`'s.
- **`tick`** in vanilla's order: the delayed recomputation, `followThePath` when `canUpdatePath` (on the ground, in
  a liquid, riding), else the step past a node it is falling by; then the wanted position goes to the move control:
  the next node's `getEntityPosAtNode` (the node plus half of `(int)(width + 1)`), at `getGroundY`.
- **`followThePath`**: `maxDistanceToWaypoint` is `width / 2` for what is wider than 0.75 and `0.75 - width / 2`
  for the rest; a node is passed when the mob is that near it, and less than a block off in height, or when it may
  cut the corner (`canCutCorner`, `shouldTargetNextNodeInDirection`); then `doStuckDetection` - every 100 ticks of
  the navigation's own count it gives up a path that has moved it less than `speed * 100 * 0.25` blocks since the
  last look (the speed squared, when under 1), and a node that takes more than three times `distance / speed * 20`
  ticks ends the path too. Both looks begin anew with every node that is passed (`advance_path`: `PathNavigation.advancePath` ->
  `resetStuckCheck`) and with a path that is another than the one it had - being told to go where it is going already starts neither
  over (`nav_move_to`). Only a flying navigation whose mob sits on somebody passes a node without that (`FlyingPathNavigation.tick`: "this.path.advance()").
- **Asking**: `createPath(pos)` of the ground kind asks nothing where the target's chunk is not loaded, and first
  moves the target to the surface (`findSurfacePosition`: a player may say it is twenty million blocks up, so this
  loop, as any other down or up a column from where an entity is, begins inside the world); `maxPathLength` is the
  greater of `FOLLOW_RANGE` and `requiredPathLength` (16). The visited-node limit is the base `FOLLOW_RANGE` times
  16 as the navigation is made, and `maxPathLength` times 16 from the first time `FOLLOW_RANGE` or `TEMPT_RANGE` changes
  (`Mob.onAttributeUpdated` -> `updatePathfinderMaxVisitedNodes`: `Game::refresh_attributes`).
- **A block that changes asks the paths near it** (`ServerLevel.sendBlockUpdated`): where the collision shape is
  another (`Shapes.joinIsNotEmpty(old, new, NOT_SAME)`: another shape of the tables, or one that is its block
  entity's), every navigation in progress whose `shouldRecomputePath(pos)` says so recomputes - then and there,
  at most once in 20 ticks, else at its next tick (`hasDelayedRecomputation`). `Game::set_block` calls it
  (`paths_near`), after the change, under the flag vanilla sends a block update with; the minds with a path in
  progress are a list of their own (`walkers_`), so a block set where nobody walks costs one test.

## What an operator is shown

A vanilla server tells an operator who asks (`debug_subscription_request`) what its mobs think:
`debug_entity_value` with `entity_paths` - the path, its nodes with their types and maluses, the open set as the
heap holds it, the closed set, the targets (`Path.DEBUG_STREAM_CODEC`, kept only while somebody is subscribed:
`PathFinder.captureDebug`) - whenever it changes. This server sends the same (`PathDebug`, `Game::tell_minds`),
for two reasons: it is what vanilla does on the wire, and it is how a path is compared. "Changes" is
`Path.equals`: another search, or the same one further along (`nextNodeIndex`) - and
`getMaxDistanceToWaypoint`, which its first tick of following sets: a path is told twice as it begins. A path
that is over is told as no value.

## Tests, probes, speed

- **Recorded paths.** `tools/vanilla/mob_probe.py`, part `paths`: an operator bot subscribes to `entity_paths` and
  `goal_selectors`, the game stands still, a fixture is built on a plot beside it and a mob is summoned with a tag
  (so nothing of it is drawn: `SummonCommand` skips `finalizeSpawn`) where something leads it at once - a second
  bot with the mob's food in its hand (`TemptGoal` draws nothing), or a husk with `NoAI` for an iron golem. The game
  takes ticks until the operator is told a path: the first search of a mob that stands where it was summoned, with
  its open and closed sets. Who asked is read off the goals that run then, and decides the reach and whether the
  mob had a target (`ASKERS` in the probe); a path of any other goal is no recording and the scenario is played
  again. A golem's attack asks in the tick it finds its target, one time in three, and only of a golem that stands
  (it is summoned `OnGround`): played until it does.
  `compare.py mob_probe -k paths --keep <dir>`, then `mob_probe.py emit <dir>/mob_probe.vanilla.json`, writes
  fixtures and paths to `tests/unit/data/paths.bin`; `Path.FindsWhatAVanillaServerFound` builds the same blocks at
  the same coordinates and compares the nodes and the open set in order - every float by its bits - and the closed
  set as a set (it is a `HashSet`'s order there). 86 scenarios, all the same. What the probe says of a mob by hand,
  until its goals are generated rows (`mob-ai.md`, step 4): what it follows, and that a `FloatGoal` made it float.
- **Mobs** of every box that changes the search: a chicken (under half a block wide, and water costs it nothing),
  a cow and a pig (one cell; a pig one cell tall), a horse (two cells wide, a step of one), an iron golem (two
  wide, three tall, does not float, has a target: it takes a fall of 62 where a cow takes 3).
- **Fixtures**: flat, a slab, a block to jump, walls with gaps near and far, stairs, drops of three and four,
  ditches, water to wade and to go round, a lake too wide, deep water, fences, a gate open and shut, a wall of
  cobblestone, doors of wood and iron, trapdoors, rails, a cactus, a berry bush, magma, fire, lava, honey, powder
  snow in the floor and in the way, leaves, a wither rose, grass, a carpet and snow, a low ceiling, a maze, blocks
  to cut the corners of, a hill, a target on a pillar and one in the air, two posts a chicken gets between; a mob
  that begins in water, at the bottom of it, and with its middle over an edge; a follow range of 24, whose search
  is stopped at the 384 nodes it may look at. `-k <word>` records the scenarios whose names hold the word.
- **Compared live** by `compare.py mob_probe -k paths` on both servers, the same script: the same for every mob
  that thinks here, and no path for one that does not (the six scenarios of a horse).
- **A frog's paths** (`-k paths -k 'a frog'`; `frog` alone is the part about what one does) are asked for by its
  Brain: B's slimeball leads it once its sensor has seen it, up to twenty ticks in, and a frog that set off for
  somewhere else before is played again. (It leapt just now, says its tag: it would be about a leap, and led by
  nobody.) It drifts meanwhile, so where
  it was as the tick began is what is recorded (`asked`), not where it was summoned. A flat world's sea is at -63: no
  cell of it is deep, and the cost of the deep is held by `tests/unit/amphibious_test.cpp` alone.
- **Following one** is held by the walks (`mob-ai.md`, "Tests and probes"): `tests/unit/walk_test.cpp` replays
  them - a slab, a block to jump, stairs, a drop, a fence, ice, soul sand, honey, slime, corners to cut, a maze -
  and `compare.py mob_probe -k walk` walks them on both servers.
- **Speed**: `bench 'ai: paths'` - 256 searches of a cow over a flat world, by length and by ground. On a laptop
  that was busy (2026-12-13, i5-9300H; read ten per cent either way): 4 us for six blocks in the open, 9 for
  fourteen; fourteen blocks through clutter 70 us (178 nodes), among ponds 140 (223 nodes: every cell beside
  water reads the 24 around it), among cactus 80, with a wall right across 40. What following costs a tick:
  `bench 'ai: walk'` (`mob-ai.md`). `tools/vanilla/mob_perf.py` - the same herd on both servers under `/tick
  sprint` - is not built.
