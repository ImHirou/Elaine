# Points of interest, and what a village is

`src/world/poi.*` (the index: `world::poi::Index`, `Game::poi_`), `tools/mcgen/gen_poi.py` (its tables: `poi.hpp`, `state_poi.bin`),
`src/server/mobs/villages.cpp` (its file). A port of `PoiManager`, `PoiSection`, `PoiRecord`, `PoiTypes` and `SectionStorage` (26.3).

A **point of interest** is a block somebody looks for: a bed's head, a workplace, a bell, a hive, a nether portal, a lodestone, a
lightning rod (`PoiTypes`: 21 types, by block state). One has as many **tickets** as may hold it (a bed and a workplace 1, a bell 32, the
rest none). A section where something of `#village` is **held** is the middle of a village, and a place is *in* a village within one section
of such a one, on every axis: an empty house is no village, and a village begins with the first villager that takes a bed.

## Asking

All of it is on the game's thread, costs a look into a table a chunk, allocates nothing, and knows the whole dimension: a chunk need
not be there.

| Vanilla | Here (`g.poi_`, `namespace poi = world::poi`) |
|---|---|
| `Predicate<Holder<PoiType>>` | `poi::Types`, a bit a type: `poi::only(poi::kHome)`, `poi::tag::kVillage`, `kAcquirableJobSite`, `kBeeHome`; by a villager's profession `poi::kHeldJobSite[p]`, `poi::kAcquirableJobSite[p]`; `poi::kAllTypes` |
| `Occupancy.HAS_SPACE`, `IS_OCCUPIED`, `ANY` | `poi::Occupancy::kHasSpace`, `kOccupied`, `kAny` |
| `getInRange`, `getInSquare`, `getCountInRange` | `in_range`, `in_square` (a visitor: true ends it), `count_in_range` |
| `find(types, filter, center, r, how)`, `findClosest`, `findClosestWithType` | `find(types, center, r, how, filter)`, `find_closest(...)`: a `poi::Record` (`pos`, `type`, `free`) |
| `findAllWithType`, `findAllClosestFirstWithType` | `find_all`, `find_all_closest_first`: into a buffer the caller keeps between ticks; `limit` is the caller's |
| `getRandom(types, filter, how, center, r, random)` | `random(types, center, r, how, filter, next_int)`: draws one less than there are in range |
| `take(types, filter, center, r)` | `take(types, center, r, filter)`; of one that is chosen already (`take(types, (t, p) -> p.equals(target), target, 1)`) `take_at(target, types)` |
| `release(pos)` | `release(pos)`: false where nobody holds it. Vanilla throws where there is none: ask `exists` or `type_at` first, as its callers do |
| `server.getLevel(memory.dimension()).getPoiManager()`, `getType(pos)`, `release(pos)` | `g.release_place(place, types)`: of a place in whichever dimension, if one of `types` is there still |
| `getType`, `exists`, `existsAtPosition`, `getFreeTickets` | `type_at` (`poi::kNoType`), `exists(pos, types)`, `free_tickets` |
| `PoiType.validRange` | `poi::kValidRange[type]` |
| `level.isVillage(pos)`, `isCloseToVillage(pos, n)`, `sectionsToVillage` | `g.is_village(pos)`, `g.close_to_village(pos, n)`, `g.sections_to_village(pos)`; of a section `poi_.sections_to_village(poi::section_of(pos))`: 7 is none within six |
| `BehaviorUtils.findSectionClosestToVillage(level, section, r)` | `poi_.closest_to_village(section, r)`: the section itself where none is nearer |
| `SectionPos.cube(section, r).filter(sectionsToVillage == 0)` | `poi_.villages_in(section, r, out)`, in the cube's order |

A filter may ask the index, look for a way, read blocks; it changes nothing in the index (`take` holds what it found when the walk is
over). The middle of a section is `poi::center_of`.

**What is held is given back by whoever holds it**: nothing here knows who that is. Vanilla's rule: when the memory of it goes - its
holder dies, is another mob, changes its trade - `release`; and a place whose block went has no tickets to give back. A villager's
four are `Villagers::release_poi(g, row, memory)` and `release_all_pois` (`server/mobs/villager.hpp`), which know what each memory holds.

## Rules

- **Blocks are told by `Game::set_block`**, and by a chunk as it enters the world (`Index::adopt`): what the chunk holds is what is
  known from there on, and a ticket stays with a place of the same type. `Chunk::poi_sections` says which sections to look at (a trait of a
  block state: `section_traits`, bit 4), so a chunk without any costs a test; one that comes back as it left is asked block by block of
  what is known and its palettes, and not walked.
- **Orders.** `find` and `take` give the first of a walk, `random` draws from it, and of two that are as near the first is the nearest:
  so the walk is vanilla's. Chunks of the square by z, then x (`ChunkPos.rangeClosed`); of a chunk the sections from the lowest; of a
  section type by type; of a type as Java's `HashSet` walks positions (`Index::order_in`). Two things are not vanilla's: the types of one
  section, which it has in the order of their addresses, another each run (here: by id) - and a set that was larger once and shrank.
- **Villages** are kept as a list of their middles by squares of 256 blocks, and a question reads four of them at most; vanilla spreads a
  number to the 2197 sections about each. The two are the same number (`Poi.AVillageIsWhereSomethingIsHeld`).
- **The file** (`poi.bin`, beside the dimension's chunks; `what-is-kept-on-disk.md`) holds the whole index, tickets too, and is written with the
  world's other files when it changed. It is no part of a chunk's bytes: a ticket is given back by a villager that dies far from its bed,
  and the bed's chunk may be gone from the world by then - vanilla keeps its own files for the same reason.

## Where this differs from vanilla

- Vanilla knows of a village once its chunk was read in this run, or somebody searched near it; here all that is in the file is known
  from the start.
- Another dimension's index is another thread's: a bed of the overworld whose villager dies in the nether is free a loop later
  (`Game::release_place`: `Note::kPlaceFree`, `server/note.hpp`).
- ...and what *is* there is not asked over there: a villager that comes through a portal with a workplace in mind, and stands within two
  blocks of where that would be, has the place for its own as vanilla has it, and no trade by it (`AssignProfessionFromJobSite`).
- What a client's debug view is told of them (`LevelDebugSynchronizers.registerPoi`, `updatePoi`, `dropPoi`) is not sent.

## Who asks, and how often

A villager's brain (`server/mobs/villager_places.cpp`, `villager_sleep.cpp`), and a tick in which nothing is due costs it none of these:

- **A bed, a workplace, a bell it has not** (`AcquirePoi`): once in twenty to forty ticks the five nearest with room within 48 blocks, one path
  search over all of them (`ai::nav_create_path_to_any`) - and those no way led to rest for forty to eighty ticks, forty to eighty more
  each time, four hundred at the most. A nitwit has no workplace to look for: its types are none.
- **What it has** (`ValidateNearbyPoi`): one `exists` a tick within sixteen blocks.
- **Somebody else at its workplace** (`PoiCompetitorScan`): vanilla walks the list of everybody about it every tick, a crowd's square. Here the
  list is walked once: again when it is another (`EntityList::stamp`) or somebody was given a workplace since (`Game::jobs_given_`, raised
  by whoever gives one: `assign`, `remake_brain`).
- **A bed to lie by, and one to jump on** (`SetClosestHomeAsWalkTarget`, `NearestBedSensor`): four of them at a time, once in one to two seconds.

## Tests

`Poi.*` (`tests/unit/poi_test.cpp`): the tables, tickets, the walk against a Java set written out there, villages against every section
about, a chunk that comes back otherwise, the file and what it refuses.
