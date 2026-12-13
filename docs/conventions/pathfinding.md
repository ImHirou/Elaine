# Pathfinding

**Designed 2026-12-13, not built.** The plan the port is written by: `net.minecraft.world.level.pathfinder` and
`net.minecraft.world.entity.ai.navigation` of 26.3, as the jar has them. A part that is built keeps its paragraph as
its rule; what building it shows to be otherwise is changed here in the same commit. Who asks for a path, and what
moves a mob along one, is `docs/conventions/mob-ai.md`.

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
  fewest nodes. Several targets are a `HashMap` of `Target`s by that same hash (`java_hash_bucket`): its order
  decides between equals. Nearly every search has one.

What is left out is work whose answer is known - how a cell is judged, below - never a node that vanilla would have
looked at, and never another order among those it looks at.

## Where things are

`src/ai/`, namespace `ai`: a layer of its own between `world` and `server` (AGENTS.md's list of layers and
`docs/layout.md` get it with its first file). It reads blocks and knows no game, no entity table, no packet, no
clock - so it runs in a unit test, as `src/phys` does.

| File | What |
|---|---|
| `path.hpp`, `path.cpp` | `Node`, the heap, `Path` and where paths are kept (`PathPool`), `find_path` |
| `path_type.hpp`, `path_type.cpp` | `PathType`; the type of a cell and of a mob's box at a cell |
| `walk_nodes.cpp` | `WalkNodeEvaluator`: the start, the neighbours, steps up and falls. `AmphibiousNodeEvaluator` is this one with a flag (it extends it) |
| `swim_nodes.cpp`, `fly_nodes.cpp` | `SwimNodeEvaluator`, `FlyNodeEvaluator` - with the first mob that needs one |
| `navigation.hpp`, `navigation.cpp` | `PathNavigation` and its kinds: asking for a path, following one, giving one up |

The tables are `tools/mcgen/gen_mobs.py`'s (`mob-ai.md`): `state_path.bin`, and a row a mob type.

## A search is a pure function

```cpp
Path* find_path(const world::Dimension& blocks, const Walker& who, std::span<const BlockPos> targets,
                float max_length, i32 reach, float visited_multiplier, PathScratch& scratch, PathDebug* debug = nullptr);
```

- **`Walker`** is what `NodeEvaluator` reads of its `mob`, as plain numbers made by whoever asks, for this one
  search: where it is, its box, whether it stands, whether it is in a fluid it floats in, its width and height
  (`entityWidth = floor(width + 1)`: a zombie is one cell by two, a spider two by one by two), `maxUpStep` (its
  attribute), `getMaxFallDistance()` (its health, its target and the difficulty are in that number), its malus for
  each path type, `canFloat` / `canOpenDoors` / `canPassDoors` / `canWalkOverFences`, `canStandOnFluid`, and who it
  is to a shape that asks (`world::Who`).
- **The blocks are the world as it is** when the search is asked for. A chunk that is not loaded is air to it, and
  so is what lies above and below the world (`PathNavigationRegion`: `EmptyLevelChunk`). No entity is in a path's
  way (`getEntityCollisions` answers nothing there).
- **`PathScratch`** is everything a search allocates - the node records, the table from key to node, the heap, the
  two caches of a search (the type of a mob's box at a position: `pathTypesByPosCacheByMob`; whether a box
  collides: `collisionCache`) - kept by the caller and reused: no allocation once it has grown, cleared by a
  generation count, not by a sweep.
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
  type below - `OPEN`, `WATER`, `LAVA`, `WALKABLE` leave it `OPEN`; `FIRE`, `DAMAGING`, `STICKY_HONEY`,
  `DAMAGE_CAUTIOUS` are passed up; `POWDER_SNOW` is `ON_TOP_OF_POWDER_SNOW`, `TRAPDOOR` `ON_TOP_OF_TRAPDOOR`;
  anything else makes it `WALKABLE`, and then `checkNeighbourBlocks` looks at the 24 cells around it (x, then y,
  then z, the column itself left out) and the **first** it meets of `DAMAGING` (-> `DAMAGING_IN_NEIGHBOR`), `FIRE`
  or `LAVA` (-> `FIRE_IN_NEIGHBOR`), `WATER` (-> `WATER_BORDER`), `DAMAGE_CAUTIOUS` decides. The order is kept: a
  cell beside both water and a cactus is what the walk meets first.
- **The 24 are not read where there is nothing to find**: a section knows whether it holds a state of one of those
  five types (one more bit of `Dimension::holds`, kept as `fluid_sections` is), and a cell whose neighbourhood lies
  in sections that hold none is `WALKABLE` at once. The long way is kept beside it (`ai::slow::cell_type`) and a
  test throws random worlds at both, as `world::slow::` holds the collision shortcuts.
- **`ai::box_type`** is `getPathTypeOfMob` over `getPathTypeWithinMobBB`: the types of the cells of the mob's box,
  as a set - a closed wooden door a `WALKABLE_DOOR` to who opens doors, an open door `BLOCKED` to who may not pass
  one, a rail `UNPASSABLE_RAIL` to who does not stand on one. Then the reduction, over that set in the enum's
  order (it is an `EnumSet`: not the order of the cells): one type is that type; else `FENCE`; else
  `UNPASSABLE_RAIL`; else the first with a malus below nought; else the highest malus, the later of two equals -
  which for what is more than a cell wide is `BIG_MOBS_CLOSE_TO_DANGER` where its own cell is cheaper, and for the
  rest is `OPEN` where its own cell is `OPEN` and the highest costs nothing.
- **The floor** (`getFloorLevel`) is the top of the collision shape below, as the tables have it for nobody in
  particular (`CollisionContext.empty()`); a shape that is its block entity's (`Dimension::moving_shape`) is asked
  for. `hasCollisions` is `world::no_collision`.
- **`PathType`** is vanilla's enum with its ids and default maluses; `gen_mobs.py` stops at a constant it does not
  know or a malus that has changed.

## A path, and whose it is

- A `Path` is its nodes (position and type - what following reads), its target, whether that was reached, how far
  off it ended (`distToTarget`), and how far along its mob is (`nextNodeIndex`). It lives in `PathPool` (by size:
  no allocation a search) and belongs to one navigation or one goal at a time; whoever drops it gives it back.
- **Which path a mob keeps is vanilla's rule and is seen**: `createPath` hands back the path it has while that is
  not done and leads to one of the targets asked for; `moveTo(path)` keeps the old one - and how far along it is -
  when the new one has the same nodes (`Path.sameAs`). A port that always takes the new path starts every mob over
  at each recalculation.
- `trimPath` (a cauldron in the way; with `avoidSun`, the first node under the sky), `truncateNodes`,
  `replaceNode` write a path in place, as vanilla's do.

## Following one (`ai::Nav`)

`PathNavigation` is state of the mob's mind and arithmetic over it - no object a kind, a kind is a byte:

- **Kinds**: ground (`GroundPathNavigation`, nearly every mob), wall climber (spiders), water bound (fish, dolphin,
  guardian), amphibious (drowned, axolotl, turtle, frog), flying (parrot, bee, allay, the wither). Ground is built
  first; each other with the first mob that has it. A class with a navigation of its own (the bee's, the warden's,
  the strider's, the frog's, the turtle's, the creaking's) overrides a method or two: an option of its kind, entered
  in `gen_mobs.NAVIGATIONS` - a navigation class nobody entered stops the generator.
- **`tick`** in vanilla's order: the delayed recomputation, `followThePath` when `canUpdatePath` (on the ground, in
  a liquid, riding), else the step past a node it is falling by; then the wanted position goes to the move control:
  the next node's `getEntityPosAtNode` (the node plus half of `(int)(width + 1)`), at `getGroundY`.
- **`followThePath`**: `maxDistanceToWaypoint` is `width / 2` for what is wider than 0.75 and `0.75 - width / 2`
  for the rest; a node is passed when the mob is that near it, and less than a block off in height, or when it may
  cut the corner (`canCutCorner`, `shouldTargetNextNodeInDirection`); then `doStuckDetection` - every 100 ticks of
  the navigation's own count it gives up a path that has moved it less than `speed * 100 * 0.25` blocks since the
  last look (the speed squared, when under 1), and a node that takes more than three times `distance / speed * 20`
  ticks ends the path too.
- **Asking**: `createPath(pos)` of the ground kind asks nothing where the target's chunk is not loaded, and first
  moves the target to the surface (`findSurfacePosition`); `maxPathLength` is the greater of `FOLLOW_RANGE` and
  `requiredPathLength` (16). The visited-node limit is the base `FOLLOW_RANGE` times 16 as the navigation is made,
  and `maxPathLength` times 16 from the first time `FOLLOW_RANGE` or `TEMPT_RANGE` changes
  (`Mob.onAttributeUpdated` -> `updatePathfinderMaxVisitedNodes`: `Game::refresh_attributes`).
- **A block that changes asks the paths near it** (`ServerLevel.sendBlockUpdated`): where the collision shape is
  another (`Shapes.joinIsNotEmpty(old, new, NOT_SAME)`), every navigation in progress whose
  `shouldRecomputePath(pos)` says so recomputes - then and there, at most once in 20 ticks, else at its next tick
  (`hasDelayedRecomputation`). That is `Game::set_block`'s to call, after the change, under the flags vanilla sends
  a block update with; the minds with a path in progress are a list of their own, so a block set where nobody
  walks costs one test.

## What an operator is shown

A vanilla server tells an operator who asks (`debug_subscription_request`) what its mobs think:
`debug_entity_value` with `entity_paths` - the path, its nodes with their types and maluses, the open set as the
heap holds it, the closed set, the targets (`Path.DEBUG_STREAM_CODEC`, kept only while somebody is subscribed:
`PathFinder.captureDebug`) - whenever it changes. This server sends the same (`PathDebug`), for two reasons: it is
what vanilla does on the wire, and it is how a path is compared.

## Tests, probes, speed

- **Recorded paths.** `tools/vanilla/mob_probe.py paths`: an operator bot subscribes, the game stands still, a
  fixture is built and a mob is summoned with a tag (so nothing of it is drawn: `SummonCommand` skips
  `finalizeSpawn`) where something leads it at once - a cow and a bot that holds wheat (`TemptGoal` draws nothing),
  an iron golem and a zombie with `NoAI`. What comes back is the path vanilla found, with its open and closed
  sets. `emit` writes fixtures and paths to `tests/unit/data/paths.bin`; `Path.FindsWhatAVanillaServerFound`
  builds the same blocks and compares nodes and open set in order, the closed set as a set (it is a `HashSet`'s
  order there). Mobs of every box that changes the search: under half a block wide, one cell, two cells, tall.
- **Fixtures**: flat, a step, a jump, a drop within and beyond the fall a mob takes, water to cross and to go
  round, a fence and a gate, doors, a trapdoor, rails, cactus and fire beside the way, honey, powder snow, a
  target that cannot be reached (the search runs out), two equal ways round a block.
- **Compared live** by `compare.py mob_probe -k paths` on both servers, the same script.
- **Speed**: `bench 'ai: paths'` - a search by length and by ground (open, cluttered, by water, no way) - and what
  following costs a tick. `tools/vanilla/mob_perf.py` puts the same herd on both servers under `/tick sprint`.
