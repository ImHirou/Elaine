# Points of interest, and what a village is

`src/world/poi.*` (the index: `world::poi::Index`, `Game::poi_`), `tools/mcgen/gen_poi.py` (its tables: `poi.hpp`, `state_poi.bin`),
`src/server/mobs/villages.cpp` (its file), and who lives by it ("Who asks", below). A port of `PoiManager`, `PoiSection`, `PoiRecord`, `PoiTypes` and `SectionStorage` (26.3).

A **point of interest** is a block somebody looks for: a bed's head, a workplace, a bell, a hive, a nether portal, a lodestone, a
lightning rod (`PoiTypes`: 21 types, by block state). One has as many **tickets** as may hold it (a bed and a workplace 1, a bell 32, the
rest none). A section where something of `#village` is **held** is the middle of a village, and a place is *in* a village within one section
of such a one, on every axis: an empty house is no village, and a village begins with the first villager that takes a bed.

## Asking

All of it is on the game's thread, costs a look into a table a chunk, allocates nothing, and knows the whole dimension: a chunk need
not be there.

| Vanilla | Here (`g.poi_`, `namespace poi = world::poi`) |
|---|---|
| `Predicate<Holder<PoiType>>` | `poi::Types`, a bit a type: `poi::only(poi::kHome)`, what a tag has now: `poi::village_types()`, `job_site_types()`, `hive_types()`; by a villager's profession `poi::kHeldJobSite[p]`, `poi::kAcquirableJobSite[p]` (`kAnyJob`: `job_site_types()`); `poi::kAllTypes` |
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
| `level.isVillage(pos)`, `isCloseToVillage(pos, n)`, `sectionsToVillage` | `g.is_village(pos)`, `g.close_to_village(pos, n)`, `g.sections_to_village(pos)`; of a section `poi_.sections_to_village(poi::section_of(pos))`: up to 5; 6 is where one was, 7 none ("Villages", below) |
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
  section, which it has in the order of their addresses, another each run (here: by id) - and a set that was larger once and shrank. Nor of two
  that share a place in the set, once vanilla has saved the section and read it again, nor of nine of a type that do (`HashMap.treeifyBin` widens
  a table for them): both decide between two beds in a diagonal of one section.
- **Villages** are kept as a list of their middles by squares of 256 blocks, and a question reads four of them at most; vanilla spreads a
  number to the sections about each (`SectionTracker`, seven levels), and the answer is that number, oddities and all: **five sections
  is as far as a village is told** - `isCloseToVillage(pos, 6)` is not a section more than 5 -, and where one was, within five of what was its middle,
  it is **6 until the server stops** (`poi::kWasVillage`): no village, but nearer to one than 7 is, for `closest_to_village` and for who asks for six. Hence
  `Square::were` (`Poi.AVillageIsToldFiveSectionsFar`, `Poi.AVillageIsWhereSomethingIsHeld`).
- **The file** (`poi.bin`, beside the dimension's chunks; `what-is-kept-on-disk.md`) holds the whole index, tickets too, says whose numbers its types are (version 3: the data version), and is written with the
  world's other files when it changed - encoded by so many chunks a tick (`Index::write_some`, `Game::tend_poi_file`: at once it would be 2 ms
  of 20 000 chunks), and all of it as the server stops. An import writes the first one of vanilla's `poi/*.mca`: where each is, and that **nobody holds any** - the villagers who did stay kept as tags
  (`made_of_import`), and what is held for one who never comes nobody else can take. Whoever makes them of an import takes for each what its `Brain` remembers. It is no part of a chunk's bytes: a ticket is given back by a villager that dies far from its bed,
  and the bed's chunk may be gone from the world by then - vanilla keeps its own files for the same reason.

## Who asks

- **An iron golem** (`goals_idle.cpp`): `MoveBackToVillageGoal`, to the section within two that is nearest to a village; `GolemRandomStrollInVillageGoal`,
  towards a villager that wants a golem (`Villagers::wants_to_spawn_golem`: it has slept within a day, and seen no golem of late) or a place of a village
  section that is held.
- **A zombie** (`goals_village.cpp`): `MoveThroughVillageGoal`, by night from one held place to the next; it remembers fifteen. From its first look in
  a village on its ways lead through shut wooden doors, whether it may break them or not (vanilla's `setCanOpenDoors(true)`, never taken back).
- **The cats' spawner and a siege** (`spawner_cats.cpp`, `village_siege.cpp`): two of the custom spawners (`spawning.md`). Vanilla finishes either's mob
  before it is put where it goes: what `finalizeSpawn` asks of a place it asks of (0, 0, 0) (`SpawnGroup::unplaced`: a class that asks a place
  there asks `group.asks_at(at)`).
- **`/locate poi`** (`Game::locate_poi`, `commands/locate.cpp`): 256 blocks, held or not.
- A raid (`raids.md`), an omen - and a villager, more than all of them: "A villager's places", below.

## Where this differs from vanilla

- Vanilla knows of a village once its chunk was read in this run, or somebody searched near it; here all that is in the file is known
  from the start.
- Another dimension's index is another thread's: a bed of the overworld whose villager dies in the nether is free a loop later
  (`Game::release_place`: `Note::kPlaceFree`, `server/note.hpp`) - as a server stops too, before the file is written (`run_notes(true)`).
- A bed whose chunk is not in the world is not brought in to be looked at (`validateBedPoi` of a villager that looks for one): it is taken
  for a bed that no way leads to.
- ...and what *is* there is not asked over there: a villager that comes through a portal with a workplace in mind, and stands within two
  blocks of where that would be, has the place for its own as vanilla has it, and no trade by it (`AssignProfessionFromJobSite`).
- **A siege's young zombie and its chicken.** Vanilla finishes the zombie at (0, 0, 0), so both halves of it happen there: one in twenty of the young looks for
  a chicken within five blocks (three up and down) *of (0, 0, 0)*, and one in twenty of the rest has one made *there*, which stays behind, its rider being put
  into the village. Here both are of the place the zombie comes to: it may take a chicken of the village, and it comes riding on the one that is made for it.
- A vanilla village that is imported is none until somebody here takes a bed in it ("The file"; how that is to be mended: "The mobs of an
  import", below).
- What a client's debug view is told of them (`LevelDebugSynchronizers.registerPoi`, `updatePoi`, `dropPoi`) is not sent.

## A villager's places, and how often it asks

Its brain's (`server/mobs/villager_places.cpp`, `villager_sleep.cpp`; `mob-brains.md`). A tick in which nothing is due costs it none of these:

- **A bed, a workplace, a bell it has not** (`AcquirePoi`): once in twenty to forty ticks the five nearest with room within 48 blocks, one path
  search over all of them (`ai::nav_create_path_to_any`) - and those no way led to rest for forty to eighty ticks, forty to eighty more
  each time, four hundred at the most. A nitwit has no workplace to look for: its types are none.
- **What it has** (`ValidateNearbyPoi`): one `exists` a tick within sixteen blocks.
- **Somebody else at its workplace** (`PoiCompetitorScan`): vanilla walks the list of everybody about it every tick, a crowd's square. Here the
  list is walked once: again when it is another (`EntityList::stamp`) or somebody was given a workplace since (`Game::jobs_given_`, raised
  by whoever gives one: `assign`, `remake_brain`).
- **A bed to lie by, and one to jump on** (`SetClosestHomeAsWalkTarget`, once in one to two seconds; `NearestBedSensor`, once a second): four of
  them at a time.
- **A bed for a child** (`VillagerMakeLove`): a way to every bed with room within 48 blocks, the nearest first, until one is reached - all in the
  tick the child is born in, as vanilla has it.

## The mobs of an import (NOT BUILT: how it is to be done)

The user, 2026-12-23: write it down, not now. An import leaves every mob of a vanilla world as the tag it was saved as (`Chunk::keep`) - its
villagers, and its cows, dogs, horses and golems as well: when that was written there was no class for most of them. By now there is one
for each of the ninety, so what is missing is little:

1. **Which tags are made.** `made_of_import` (`world/chunk_io.cpp`) lets frames, paintings, stands and cushions through and nothing else. It is to
   let through whatever `Game::make_generated_entity` (`server/mobs/structure_mobs.cpp`) makes: that one makes anything that lives, as it was
   saved - its UUID, brain, trade, offers, gossip -, once, when its chunk first ticks, and leaves what it makes nothing of a tag. *To ask the
   user first: every mob, or the villagers alone? It is this one line.* Frames with a map stay out.
2. **Who rides.** A tag with `Passengers` is passed by today, since the rider would have been lost. `make_generated_entity` seats riders by now,
   so it may go through if everybody in it, all the way up, can be made. A villager in a boat or a cart comes if both functions take those too
   (`entity::is_hull`); if not, the whole tag stays kept, as now.
3. **Worlds that were imported before.** The first byte of `Chunk::keep` is 1 as the import wrote it and 2 (`kKeptAndParted`) once it was looked
   through, and what has a 2 is never looked at again: their mobs would stay tags for good. Make it the number of the rule it was looked
   through by - 3 for the new one - and have `part_kept_entities` look through whatever has a lower number. Nobody comes twice: what is
   made is taken out of there in the same breath, and a UUID that is in the world already is passed over.
4. **Their beds and workplaces.** `poi.bin` says of an import that nobody holds anything, and that stays right for whoever never comes. So
   whoever is made takes what is its own: behind `make_generated_entity`, for a villager whose tag had a `UUID` (a structure's has none), each of
   the four memories it gives back when it dies (`Villager.POI_MEMORIES`; `Villagers::release_poi` has which place goes with which: HOME a bed,
   JOB_SITE its profession's block, POTENTIAL_JOB_SITE any trade's, MEETING_POINT a bell). If the place is in this dimension, is of that kind and has
   room: `poi_.take_at`. Else the memory is erased, and it looks for another as it does when one was broken; so with one that names
   another dimension. (Two that load in the same second may take each other's bed. Vanilla's file knows better, but
   to believe its `free_tickets` is to hold beds for those whose tags cannot be made.)
5. **What comes by itself then**: with the first bed that is held there is a village (`poi::Index`), so its golems, cats, raids, sieges and zombies
   need nothing more. A raid that goes on in the vanilla world is not taken (`raids.md`).
6. **What says otherwise today**: "The file" and "Where this differs" above, `what-is-kept-on-disk.md`, `raids.md`, the head of
   `server/save/import.hpp`, what the log calls "kept as tags" (`ImportStats::entities`), status.md, and `test_village_of_an_import_is_nobodys`,
   which asserts today's behaviour.
7. **How it is held.** A scenario with a world as vanilla saves one, its tags written by hand: a farmer with a bed, a composter, an offer and
   gossip; one who rides a boat; a dog. After the import each is there once, with its UUID and all of that; its bed has no room left and
   its neighbour does not get it; `/locate poi`, and a zombie that goes from bed to bed, say that there is a village; a restart makes nobody
   twice. The same world once more by way of a chunk whose `keep` has a 2. And a true one: a village that a vanilla server made and lived a day
   in, stopped, imported, and compared tag by tag with what its files say (`structure_probe.py` has such a server make a village).

## Tests

`Poi.*` (`tests/unit/poi_test.cpp`): the tables, tickets, the walk against a Java set written out there, villages against every section
about, a chunk that comes back otherwise, the file - whole, by and by - and what it refuses. `Villages.*` (`tests/unit/mobs/villages_test.cpp`): names
and tags, vanilla's file, the midnight of a siege, what mobs cost, inhabited time as bytes. Scenarios: `test_village_*`
(`tests/integration/scenarios/villages.py`), in worlds written by hand whose `poi.bin` says that a bed is held - **which is how a test has a village
without a villager**. Against vanilla: `compare.py mob_probe -k village`.

What a villager does with them: `VillagerBrain.*`, the scenarios `villager_brain_*`, and against vanilla `mob_probe -k villager_brain` - a quarter of
an hour, so what changed is asked for by its part: `villager_days` (its day, its trade), `villager_beds`, `villager_fears` (monsters, the bell),
`villager_works` (composter, field), `villager_meets` (what it throws whom, a child), `villager_shows` (goods, a hero's gift). A test that wants
one to stay where it is gives it no speed, or a fence of two: off a bed it gets over a single one, as vanilla's does. And it
may find a place later than its looks come: a first look that falls into the tick before it stands finds no way, and the next is up to 120
ticks later; and one that was on a walk as it found its bed, and lost it, finds it again only when that walk is over, up to 250 ticks -
`createPath` hands the walk's own path to whoever asks for the place that was asked for last, in vanilla too.
