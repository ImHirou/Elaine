# World generation

`src/worldgen` is a port of 26.4's generator, and it is right when a chunk is vanilla's for the
same seed, block for block. Never from memory, and not from what is known of 1.18 - 1.21: 26.x rewrote it. The density
functions are run from what vanilla *compiled* (`mcgen.py worldgen` dumps the samplers; `gen_worldgen.py` makes the
program of them), not from the jar's JSON; what a data pack says is compiled here, and held to that (`data-packs.md`, "Worlds of noise"). A sampler class that is new in the dump is ported in `density.cpp` -
both `value` and `volume`, which are two methods in vanilla and not the same bits -, entered in `SAMPLERS`, and has a case in `bounds.cpp` (what it can come to; whether the two
ways say the same), `cost.cpp`, and `compile.cpp` with `interval.cpp` for packs. (In `cells.cpp` it needs none: what
`CellPlans::at_corners` and the steps of a plan have no way for is sampled as vanilla does it, of the cells that are looked at closely. It gets one - `unary`, `span_of` - when `bench "gen stages"` over a world that has it says so.) Keep
vanilla's expressions, in float where it has float, and its *order of questions*: a context's caches answer by what
they were asked before - but for the functions `same_either_way` names -, a biome search by the search before it. A random
draw is of the source vanilla has at that place (`random.hpp`: separate types, no virtual call). The material rule
is run from tables of the jar's rule files (`MaterialTables` in gen_worldgen.py: a named rule compiled wherever it is
named, a type that is new stops the generator); what a rule or a condition means is a case in `material.cpp`, written
from its class - with what the class remembers for a column or a block, and nothing more. A draw is a statement of
its own wherever two stand in one expression (`carver.cpp`): Java evaluates left to right, C++ as it likes. New behaviour gets
a script in `WorldgenGolden.java` - the jar's own classes asked, their answers written down, floats as bits; a whole
chunk step by step through `ChunkMaker` - `mcgen.py worldgen golden --emit`, and a test in
`tests/unit/worldgen_test.cpp` that replays it, and is then held to a vanilla server
(`tools/vanilla/compare.py terrain_probe`: what vanilla saved of chunks nothing has run in), before it is called done. A generator is called by several workers
at once: what a call works with is its thread's (`generator.cpp`), and a chunk's terrain reads nothing of another chunk.
**Quick, and the same** (`docs/architecture.md`, "A chunk by its cells"): the terrain of a chunk is not made by `Sampler` any more
but by a quicker way for each of its steps - densities by cells (`cells.*`), climates by an index, a column of cells at a time, and once for a square of chunks
(`BiomeColumns`), aquifers, tunnels and corners likewise (`TerrainArea`, `CarverArea`: what is taken once for a square has to be the same whichever of its chunks asks - a random that vanilla makes anew for each chunk is not, once a number is left in it), the surface by a list a biome and the depths in
bulk (`material.cpp`), ores by rows - and each of these has the plain way it stands in for beside it. **Which way a world goes is said by `NoiseWorld::quick()`**, once and for all of its steps, and `not_quick()` says why not (of a world that may go either way it can be that the plain one is the quicker, which is tried: `NoiseGenerator::take_the_quicker_way`): the quick
ways ask in an order of their own and leave out what cannot matter, which is right of functions that say the same whoever asks them (`Bounds::steady`), of terrain that is stone, sea and air, and of numbers that are not beyond
all measure - as the jar's worlds are, and nearly all that packs make. Any other is made as vanilla makes it, question by question: `NoiseColumns`, `build_terrain_by_blocks`, an aquifer a chunk. **A `NoiseWorld(seed, preset, true)` is a world's plain
twin**, and `tests/unit/worldgen_twins.hpp` holds a chunk of the one to that of the other, step by step: of the jar's worlds, of our pack's, and of worlds that nobody wrote (`tests/unit/packs/generation_random_test.cpp`, functions and rules drawn at
random: `GENERATION_WORLDS=2000` whenever a quick way is changed), and of those in which a quick way was wrong once (`generation_edges_test.cpp`).
**The ground is one pass over its columns in vanilla, and three here** (`ChunkTerrainBuilder.fillColumn`; `material.cpp`, `ChunkSurface`): what a block comes to - how deep in the ground it lies, how much is under it, where the fluid over it begins - goes by the column as the *noise* has it,
never by what was carved or laid over it, so the quick way may lay the surface first, then the depths, then carve run by run from the top of each column, and set the icebergs last. What binds it: whatever the rule makes a fluid or air of was ground (`Terrain::given`), a fluid of the noise's is never carved, ground that reaches
the bottom of the noise goes on for ever, and what is marked to flow is written at the end in vanilla's order (`BlockMarks`: x, then z, from the top). What a rule makes of ground whatever its conditions say is the preset's `default_block`, which no file says any more; of a rule that may say nothing it is air, and such a world goes the plain way.
**A volume lies here as it always did** (y, then x, then z: `Volume::index`); vanilla's of 26.4 has z before x, and what is compared with it is turned (`worldgen_test.cpp`). The order of *questions* is vanilla's all the same. An upscaled function (`upscale.hpp`) is mixed by weights along x, then z, and goes up in steps from its foot; one layer of it by itself may be another number than that layer among others (`Bounds::layered`).
What holds there: a value is computed by vanilla's operations in vanilla's order or not at all; what is left out is left out by a
bound that is proved in the comment above it (a noise's most, an interval through operations that keep the order of numbers), never by
"it is always so", nor by a figure of vanilla's own (the `f0` of a min or a max is six deviations of a noise, and a noise can go beyond it);
and what several chunks share is a function of the place alone, which is for `Bounds` to say (`steady`: over any volume, whatever was asked before; `same_either_way`: by value, too), not for
the eye. A change to one of them, or to what it stands in for, runs `WorldgenWays.*` (`tests/unit/worldgen_ways_test.cpp`) - once also with the
sanitizers, which the dev build leaves off these files (`MC_SANITIZE_WORLDGEN`, `docs/testing.md`) -, the goldens, and the
hashes: `bench "gen hash"` before the change and after it, the same lines - finished chunks of ten places and two seeds a dimension, by
the whole pipeline. What a new way brings is said by `bench "gen stages"`, the old build and the new one in turn: instructions are the
same from run to run, user cycles up to 1.8 times as many where somebody else has the core's other thread.
What reaches from one chunk into another - features - is done in `ChunkGenerator::decorate`, an area of sixteen chunks a
task, in the order of `world/gen_pipeline.hpp`; a change there is held to `tests/unit/gen_pipeline_test.cpp` (the same
chunks the long way, by any order of requests, with what is kept thrown away at random).
**A biome is a block's** (`LevelChunkSection.biomes`, 16 x 16 x 16; before 26.4 it was a cell's of four blocks). The climate is asked for cells, a
chunk's and a ring around it (`BiomeGrid`), and what they make of the chunk's blocks is worked out once (`upscale_biomes`: each block has the biome
of the nearest of the eight corners around it, which the seed moves - `CachedChunkBiomeResolver`). From then on **nobody asks for a cell**: a feature
reads `Region::biome`, a generator `GenChunk::biome_at`, the game `Game::biome_at`. A section of one biome is one number (`Chunk::biome_of`), one of
several a palette and packed places in it (`world::BiomeSection`, made by `pack_biomes` and by nothing else; `Dimension::put_biomes` where a chunk
that is there gets others). Who has the climate and no blocks asks for the cell of one: `zoom_cell_of_chunk` in generation (a structure's
mobs, a carver's top), `zoom_cell` of a place whose chunk is not there (`getUncachedBiome`: a map's shores, `Game::biome_at`). The two are not one: the
former adds the squares as x, y, z, the latter as z, y, x, and the last bit of a distance decides which of two corners is nearer.

**What can grow**: a data pack brings rows of nearly every table (`docs/data-packs-design.md`, 4), so these are reached by a base (`base::Rows`, `docs/conventions/data-packs.md`, "By a base"): read as an array is,
with `std::size` for how many there are - the constants beside them (`kStructureCount`, `noise::kCount`, `preset::kCount`) are the jar's own, for a `static_assert` and for what is a constant of the program, as `jar::kPresets` is. What stays a constant is what
goes by a block or a state, and what only the code names (`WORLDGEN` in `tools/mcgen/gen_live.py`). **A new table is entered there with the change that brings it**, or no pack can have a row of it. A loop that writes blocks takes the base ahead of it (`const auto rows = wg::kX;`): the compiler cannot
know that a store does not move it. **What is worked out of rows is worked out for a world** and never `static`, for a world is made when the rows
are what they stay: `Generation` (`generation.hpp`: the climate's index, the surface's rule by biome, the flowers' noises), which a `NoiseWorld` has of its preset, and what the world itself holds (`CellPlans`, its noises). What a thread keeps of a world from one call to the next it keeps by
`NoiseWorld::number()`, never by its address. **A set** - of biomes, of structures, of a step's features - says how many words it has: `base::BitView` in a row, `base::Bits` where it is held (`base/bits.hpp`); nothing is two words, or sixty-four, and a number beyond a set's words is not in it. `tests/unit/worldgen_rows_test.cpp`
has rows of a pack's kind made by hand - biomes from 140 on, structure 200 among forty of its set - and holds the chunks to what they were. Names - of structures, their tags, pools, templates, features - are identifiers in full (`worldgen::is_named` takes one without a namespace for vanilla's).
**Structures of data packs** (`server/packs/read/{structures,pools,world_rows}.cpp`: `worldgen/structure/`, `structure_set/`, `template_pool/`, `processor_list/`, one reader for the four, for they name one another).
- **A row that says what one says that is there is that one** (`append_rows`, `says`): so of the jar's own files the reader makes nothing new, which is its oracle, and a file that is in two packs costs one. A new table of such rows has its `says`.
- **The order is the registry's, and a pack's stand between the jar's**, by their names: a structure draws by its place among those of its step (`Structure::index`, `kStepStructures`), a chunk tries the sets one after the other (`kSetOrder`). So with a pack some of the jar's draw otherwise than without it, as in vanilla. Who goes through the sets goes by `kSetOrder`, never by their numbers.
- **A template is a view** (`worldgen::TemplateView`, `template_view.hpp`): what places, turns and searches one reads that alone, whether it lies in the jar's tables or came out of a file (`server/loaded_template.cpp`, which makes the same rows: of the jar's own files the jar's, `STRUCTURE_FILES=<folder> unit_tests --gtest_filter='LoadedTemplates*'`). Its tags and names count within it.
  Two templates of packs know nothing of each other's words, so jigsaws are compared by their letters, with a hash ahead (`TemplateJigsaw::name`, `target`); a pool, or what stands for one, has a word of the tables (`tpl::kNames`).
- **A template of a pack lies in a slot** (`worldgen::PackTemplates`; a row of `tpl::kTemplates` without a palette says which): packs have thousands, and most stand nowhere for hours, so one is read when a chunk first needs it. It is the one thing that two tasks may both write, and that is all of the rule: *a slot is empty or holds what never changes again; what it holds is a function of the file's bytes alone; it is filled by one compare-and-swap, and who comes second throws its own away*.
  No waiting, no lock, no half of one to be seen. Nothing else is shared that way without asking. (`WorldTemplatesOfAPack.AreFilledOnceWhoeverAsks`, to be run under the thread sanitizer where it is touched.)
- **A chunk made in an hour is what it would have been now**: the files that world generation can come to are read as the server starts, on up to four threads, and kept as they are, gzipped (`read_templates_of`, `WorldTemplates`; the largest pack looked at: 34 MB, 0.05 to 0.3 s). Nothing is asked of a disk later, whatever is laid there. Their numbers are in the word that a world keeps
  (`Once::made_of`, `fingerprint.hpp`). So is what lies in the world's own `generated/`, ahead of every pack, as `StructureTemplateManager` asks: what a structure block saves is what `/place template` has at once, and what new chunks have when the server has started anew. In vanilla they have it at once.
- **What is too much is decided there as well, by the files' order** (`TemplateLimits`: 256 MiB of files, 4 GiB unpacked), and of one by its own length (`WorldTemplates::kMostRows`): never by what is loaded so far, for that goes by who asked first. A template says no side longer than `template_limits::kSide`, whatever its blocks are: who goes over the ground beneath one goes by that.
- **The jar's templates may be a pack's**: a row of `tpl::kTemplates` whose name a pack has a file of leads to a slot, whoever has its number written down (an igloo, a mansion). `find_template`, `has_template`, `take_template` are about the jar's alone; who wants what a name is at this moment asks `server::Templates`.
- A start has 65 535 pieces at the most and so many steps of about a nanosecond (`kMostPieces`, `kMostSteps`; vanilla has no end of either, and one pack has starts of 20 000 pieces): beyond that it ends where it is, and the log says so. What is new in a start counts its steps. Of a `size` of nought there is no start (`addPieces` hands over nothing), though a jigsaw structure says so without a mistake.
- **A structure is asked for by its type** (`st::Type::kSwampHut`), not by the number of the jar's one, wherever vanilla goes by the class: a pack has huts of its own. (By the number where vanilla has the key: the fortress whose bricks spawn.)
- Sets may stand in rings, several of them (`StructurePlacements::ring_sets`; the places are counted through), or in the one chunk where a player of the seed begins (`Placed::kOrigin`, which `/locate` does not look at, as in vanilla). A set may keep away from one that keeps away from another, as far as
  that is no more than 200 000 questions for a chunk (`kMostAsked`); where it leads back to itself vanilla goes round for ever. Either file is refused.
- **A pool may ask functions of the density program** (`corner_constraint`, `CornerConstraint`: whether so many corners of a piece's box lie where a function says; none of the jar's does). What is asked is compiled for every preset beside its own (`Generators::corner`, `kCornerNodes`), for a vertical anchor in it is another height in another world, and what it costs at a place is counted among the steps of a start.
- A height may be any `HeightProvider` (`worldgen/samples.hpp` draws one from any source), a cap's number any `IntProvider`, a rule one made of rules that draw. An alias may stand in a group within a group.
- **What a piece's own code asks of a tag** (a mineshaft of `#mineshaft_blocking`, a ruin of `#ice`: `PIECE_BIOMES`, `PIECE_SETS` in gen_structures.py) it asks of the tag the server started with (`kAskedBiomes`, `kAskedBlocks` in `read/structures.cpp`): a new one is entered in both, and its table in `gen_live.py`.
- `world.json` says which of **the game's own** a world was made with (`own_structures`, whatever packs are on); a pack's are added as the generator is made (`with_those_of_packs`), for as long as the pack is there: one that is taken out is forgotten, as in vanilla. Nothing of a pack's is ever a reason for a world not to start. A world without structures has none of either.

**Features** (`feature.*`, `region.*`): what a biome puts into a chunk is tables (`tools/mcgen/gen_features.py`, from the jar's
`placed_feature/`, `feature/` and `biome/`), and the one order of what all its biomes put there, which seeds each feature's random
source, is a generator's own and made with its world (`FeatureOrder`, `biomes.hpp`: vanilla's `FeatureSorter`, held to what vanilla made of
the jar's - `features.json`, `kSortedPlaced`); what a kind of placement or a type of feature *does* is a function written from its class.
A type is ported by its function in `feature.cpp`, its name in `PORTED_FEATURES` (gen_features.py; a type in neither that
list nor `UNPORTED_FEATURES` stops the generator) and its table; what is made of an unported type is left out of a
decoration (`Placed::ported`), and nothing else moves by that. A predicate that asks only which block state is at a place - a
tag, blocks, a fluid, "solid", a sturdy face - is a set of block states made by the generator, never a list in code; the
sets are held to vanilla's own predicates over every state (`WorldgenFeature.StateSetsAreVanillasPredicates`). Keep
`FeaturePlacer`'s order - a placement makes all its positions, with all their draws, before the first goes on - and every
draw a statement of its own. Code reads and writes the world through `worldgen::Region` only: its rules of the edge are about
the nine chunks around the one decorated, so a chunk comes out the same in any rectangle. `Math.sin` and `Math.cos` are
`jmath::sin` and `jmath::cos`, never the C library's (HotSpot's last bit is its own): they are the JVM's for the arguments
it was asked about, so a new formula that makes an angle of a float is a domain in `WorldgenMath.java` first (its sine in
C++ and in Java are one algorithm: change both or neither). What the code asks of a block state by itself - is it a
liquid, may snow lie on it, does its face occlude - is a set too, with a name (`kSet...`: made by gen_features.py from
what the extractors say, never worked out from memory of what a block is). Whether a block can stay where a feature puts
it (`canSurvive`: `survive.hpp`) is a set the jar made wherever the block asks about one block only; a class that asks
more is a rule written from it (`_survive_row` in gen_features.py, a case in `survives`), of sets with names that the
golden script has too - and every rule is held to the method itself in worlds drawn at random
(`WorldgenFeature.BlocksStayWhereVanillasWould`). Of any other state - a data pack may place any - the block's own rule is asked, `world::can_stay`
(`src/world/stay.hpp`), which is the game's (`Game::can_survive`): a class' `canSurvive` is written there and nowhere else. A state provider is a row; what one can come to give (`outcomes`) is
known to the generator, which makes the tables a feature looks the state up in. New behaviour gets its records in
`WorldgenFeatures.golden` (`mcgen.py worldgen golden --emit`, `tests/unit/feature_test.cpp`): a kind of feature is entered in
`KINDS_TO_ATTEMPT` with biomes that have it - it is placed there again and again, on what the attempts before left, and
every attempt compared - and whole decorations follow by themselves ("ported"). **Trees** (`tree.cpp`, tables: `gen_trees.py`): a trunk
placer, a foliage placer, a root placer, a decorator is a function named after its class, and a row of numbers; a type that is new
stops the generator. The blocks a tree set are kept in `JavaHashSet`s and nothing else - a decorator walks them with a draw a block, and
what grows on it is hung in their order - because the order of a Java `HashSet` is part of the outcome (`java_hash.*`: written from how
OpenJDK's HashMap behaves, buckets that become trees included, and held to a JVM's sets by `AHashSetOfPositionsHasTheJvmsOrder`; never
a `std::unordered_set`, never sorted). A property of a state is read and set through `worldgen/props.hpp` (`ft::Prop`: a name and its
values, entered in `PROPS` of gen_trees.py), never by a table of states written out. What `BlockState.updateShape` does at a tree's
edge is a rule a class in `worldgen/shape.hpp`, entered in `SHAPES` (gen_trees.py) and held to the method itself in worlds drawn at
random (`BlocksTakeTheShapeVanillasWould`); the classes that nothing of the jar's puts there have theirs in `worldgen/shape_rules.hpp`, by the block's kind,
for what data packs place (`BlockRules.*`, every block). What else of a template the code has no word for is counted when it is met
(`Region::Counts::unported_shapes`), and tests and probes hold that at nothing - port it then, do not guess. `Math.pow` and `Math.log` have no table of the JVM's
answers (their arguments are doubles): `jmath::pow` and `jmath::log` are the nearest double to the true value, which HotSpot's mostly
is - so nothing may hang on their last bit. What uses them rounds to a whole number (`speleothem_height`: the C library's functions
where that number is plain, our own where it is within a millionth of the next), and is held to the JVM's whole numbers by the
hundred thousand; a new use is written the same way and gets its own numbers in `WorldgenMath.java`. **Structure templates** (`template.*`, tables: `gen_templates.py`): a template is the jar's `.nbt` as the game holds it once it is loaded - the extractor writes every
template of the game down (`templates.bin`: each palette's blocks in the order `StructureTemplate` keeps them, the entities, and of a block that carries a tag what its
block entity *saves* once it has read the tag - the game's own classes asked, never a reader or a writer of ours), and the ones that are asked for by name go into the
tables (`TemplateBlob`: a feature's, a structure's - `PIECE_TEMPLATES` in gen_structures.py, the names read off the classes' own fields). One function places them for
everybody (`TemplatePlacer::place`, with `TemplateSettings` for `StructurePlaceSettings`); a processor is a row and a
case, a type that is new stops the generator, and so does a block of a template that takes a fluid in a way the code has no word for
(`check_liquids`, `OWN_LIQUID_WAYS`). The processors a class builds in code are written as the game's files write processors (`piece_processors` in gen_structures.py) and
become rows like a file's; the sets of states they name are held to the jar like every other (`piece_processors.json`, which `generate` writes for the golden script). A
source of numbers is the one vanilla has at that place: the settings' (a feature sets one), or one made of the block's place (`StructurePlaceSettings.getRandom`); a
rule's is always the block's own. Keep `placeInWorld`'s order: the draw for the palette though there is one, every block through the processors before one is
set, then the water, then the edge, then every block told of its six neighbours (`update_from_neighbour_shapes`). A block entity a feature fills in is written as the tag
the chunk in the making saves (`end_block_entity`), and the golden test holds every such tag to the jar's as text. Where two part, `WORLDGEN_TRACE` and
`FEATURE_TRACE` (`<kind>:<chunk x>:<chunk z>:<attempt>`) have both sides say every block that attempt sets. `mcgen.py
pseudo` writes a value that is assigned twice (`x = y = f()`, a `dup`) as two calls: where two draws stand in a row with
the same arguments, look at `javap -c`. Then it is held to a vanilla server by `tools/vanilla/compare.py feature_probe`
before it is called done.
**A whole pack is held to a vanilla server** the same way: `feature_probe.py packs <feature_dump> --pack=<folder or .zip> [--stops=x:z,...] [--keep=<dir>]`
runs the server with the packs and replays its order of decoration here (2026-12-28: terralith, clifftree and better-trees, some 1060 chunks of each, none differs). Chunks of two worlds that were decorated in different orders say
nothing about features: what is compared outside of this probe is terrain, biomes and starts. Where the server's world has a small mushroom, the replay is told it was dark there (`--dark`): how far
the light engine's thread had come is in no order, and what is placed after a mushroom follows from it.
**A sum of the jar's may be one of longs** (`ladd`, `i2l`: `javap -c`; `pseudo` does not say it), and then it does not wrap: a bound that no file writes is an int's smallest or greatest.
**Features of data packs** (`src/server/packs/read/feature_rows.*`, `features.cpp`, `tree_features.cpp`): `worldgen/feature/`, `worldgen/placed_feature/` and `worldgen/block_state_provider/` make rows of the same tables, behind
the jar's; one of the jar's that a pack says anew keeps its row, so that whoever points there - a biome, a sapling, the code - has the new one. Whoever reads a kind that names a feature or a predicate asks `features_of(r, out)` for its row; what structures are made of as well - sets of states, numbers and heights that are drawn, rule tests, lists of processors - is `world_rows_of(r, out)`'s (`read/world_rows.*`), one for both.
**A new type, or a new field of one, is written in both**: `gen_features.py` makes the jar's row, the reader a pack's, and `PlacedOracle.*` holds the second to the first - in its words (`placed_said.hpp`: say the new field there) and in the world, where each of the jar's is placed as the jar's and as a pack's.
A row of a pack's has none of the tables that the generator makes of the states which the jar's name (`kSimpleBlocks`, `kMushroomCaps`): the code then works it out (`simple_block_of`, `with_faces`), the same.
**A number of a pack's is a stranger's.** What its codec bounds is bounded where it is read; what it does not bound - a radius, a height, a count of counts of counts, a draw out of a range that is none - is paid for before it is walked: `Region::pay(n)`, in units of a block looked at, and nothing more is made
where it says no (`Region::kFeatureWork` a feature, `kChunkWork` a chunk, `kLiveWork` what grows in a level that ticks, and `/place feature`; a pool's feature has a share as a biome's has). It is counted and never timed, so a chunk is the same whoever makes it. What vanilla ends in an exception for is `Region::stop()`: that feature is over, and has cost what it did.
**The count stands for time, so every type pays what it costs**: a unit is some six nanoseconds. A new type, and a new loop in an old one, pays for what it goes through at that rate, whether a file says its size or not - an iceberg is no loop of a file's, and 4096 x 4096 of them are; what `Region::set_block`, `mark_post_process` and `add_entity` do is charged there, and a block entity as an entity.
Measure it: a clock in `Decorator::place_feature` against `Region::left()`, over `gen hash` (each type's mean, less what is placed within it; 2026-12-27: 2 to 12 ns a unit), and `FEATURE_COST=1 unit_tests --gtest_filter='PackPlaced.WhatIsDearIsPaidFor'` says what a whole share of the dearest comes to. The room is set by what people play: the jar's dearest is a thirtieth of a share, the corpus' a quarter.
A template pays for its blocks, once for each processor and each of its rules (`pay_for`, template.cpp); which one a name is, `TemplateRows::row` says - the jar's, a pack's, or nobody's, which places nothing. How deep features lie within one another is asked as they are read (`FeatureRows::kDeepest`), and one that is made of itself is a mistake, by whichever way it comes back to itself - a name, a tag, what the code of a decorator names.
**A feature may be placed within another** (a patch on a patch, a tree at the foot of a tree), and the lists of `FeatureWork` are the thread's: whoever places one while it still needs a list takes that out for as long (`place_vegetation_patch`), or gives the other lists of its own (`Decorator::place_within`).
**Tags**: generation goes by those the server started with. What a file names by a tag is read again where a pack has changed that tag; what the *code* names is a row of `ft::kTagSets` (gen_features.py, `of_tags`: enter a new `kSet...` that a tag has a say in there), and with the heightmaps and `canSurvive` it is made anew by `FeatureRows::go_by_tags`.
**Structures** (`structure.*`, `starts.*`, tables: `gen_structures.py`): what starts in a chunk is a function of the seed and the chunk
(`ChunkGenerator::make_starts`, a square of 16 x 16 chunks a task), and what a start may ask is what vanilla's `structure_starts` asks:
the climate through the chunk's one sampler (`StartClimate` - in vanilla's order of questions, like everything that goes through a
context with caches) and a column of terrain (`base_height`, `base_column`: no chunk, no structure's bend in it) - never a chunk. A
structure is made when it is entered in `PORTED_STRUCTURES`, and a structure set is ported whole or not at all: the generator stops at
one ported in part, because the structures of a set that is tried share the sampler, and one left out would leave its questions out.
One that is not ported is in the tables all the same - its place in the registry is another's seed - and in a world as vanilla has a
structure whose biomes a data pack emptied, which is the world `structure_probe.py` holds a server of some structures to. A world has
the structures it was made with (`world.json`), not the ones the server has come to make since. A square of starts is bytes without
pointers (`starts.hpp`) that nothing changes once it is made; what a thread finds out late - where a stronghold moved to - is the
thread's own (`RingSearch`), never the world's. What a chunk's terrain adds for the structures in it is `Beard` (`beard.*`), bound
to the chunk's context (`NoiseChunk`'s, never a column's): `value` and `volume` are vanilla's two methods and stay two, the sum is
of floats in the order the pieces and then the joints come, and the kernel is the JVM's table (`beard.bin`), not a `pow` of ours. A chunk's references to the starts of one structure are in the order of fastutil's
`LongOpenHashSet` (`java_hash.*`, held to the real one), those of different structures in the order of the registry - vanilla's
order there is where the JVM put its objects. **A structure made by code** (`pieces.*`; `placing.hpp` is what one is written with, and a structure of many pieces has a file of its own: `mineshaft.cpp`) is two functions written from its classes:
how it starts (`make_start`: `findGenerationPoint`, then the biome of the place, then the pieces - what the pieces draw is drawn
last, as in `Structure.generate`) and what placing a piece does (`postProcess`, on `Placing`: `StructurePiece`'s helpers by their
names, in the piece's own coordinates). The states a piece sets are named in `PIECE_STATES` (gen_structures.py) and nowhere else;
a set of blocks it asks about is a `PIECE_SETS` row; mirroring and turning a state is the JVM's table (`worldgen_turns.bin`), never
a rule of ours. A piece is what its structure made it: what placing teaches it and the next chunk needs goes into the chunks
(`Region::latest_note` / `put_note`), and a piece that fits into one chunk needs none - but a hut, whose height is asked for once more
when it stands. **What a chunk keeps of its structures** is the boxes of the six that say themselves what spawns in them, and of the
pieces of those an advancement is for being in (`spawn_boxes.*`, `GenChunk::structure_boxes`; `spawning.md`), left there as the chunk is decorated. Everything else of a start is gone
with its square: whoever needs more of one later has the generator make it again (`find_structure_boxes`, `locate`) or keeps it in the
chunks the same way. **A mob a piece makes** is the tag it is to be
made of (`worldgen/mobs.hpp`: `add_mob`, and `add_spawned` for one that has a tag of its own), with what its class's
`finalizeSpawn` makes of it, drawn from the region's source where vanilla draws it - the next thing in the chunk that asks that
source (the pyramid's cellar, a patch of sculk) goes on from there, and the golden holds the source after every chunk. A kind is a
case of `Finalizing::run`, written from its class draw for draw - as where the game is easy: how hard it is, and since when, a chunk
does not know (`worldgen/mobs.hpp` says what that costs) -, and `tests/unit/structure_mobs_test.cpp` draws each once more by hand, in the jar's order. The tag is a function of the seed
and the place: what a mob draws from a source of its own is drawn from one made of the place, and nothing here asks the game - whether it
is peace is asked when the chunk first ticks, where the game makes what lives of these tags (`server/mobs/structure_mobs.cpp`;
`docs/conventions/spawning.md`, "A new chunk"). A block of a structure that a tree or a
template comes to stand against is told (`updateShape`), and a template tells every block it sets: its class needs a rule in
`worldgen/shape.hpp` (stairs, fences, bars, walls and chests have theirs, shared with the game in `world/shapes.hpp`), or the tests'
`unported_shapes` will say so - `WORLDGEN_UNPORTED=<file>` in the environment has every such thing written down, by block. A rule that
draws (coral that dies, kelp that grows a head) draws from the level's source. **A structure made of templates** (`template_pieces.cpp`)
keeps in its piece which template, where and how turned; what its class does around `super.postProcess` - a height asked of the chunk,
a marker's chest or mob, netherrack - is written where the class has it. **A jigsaw structure** (`jigsaw.cpp`, tables: `gen_jigsaw.py`) is entered in
`PORTED_STRUCTURES` and nowhere else: its pools - the start pool, and every pool a jigsaw of a template of those names, and the
fallbacks - their elements, the templates and the processors of those come into the tables by themselves, and an element's saved tag is
the game's own (`pools.bin`). The assembly is `JigsawPlacement`'s, statement for statement: every list it shuffles is shuffled with the
start's source in vanilla's order (templates of a pool, the four rotations, an element's jigsaws), room is a box less the boxes taken
out of it (`Room`: what vanilla's `VoxelShape` is for boxes of whole blocks), and a piece that lies on the ground asks the column of
terrain. The pools a structure gives other names (`pool_aliases`: trial chambers) are resolved once a start, by a source of the seed
and the start's place (`Placer::resolve_aliases`). **A mob of a template** is its tag there, moved and turned with the template, and what
its `finalizeSpawn` makes of it is put over that (`add_spawned`: Mob's own bonus unless the template saved the mob with it); a
kind that is not written is counted, and goes in as its template has it - out of a pack's template with a word for the game in its
tag (`kYetToSpawn`): the game finalizes that mob when it makes it (`make_generated_entity`), and the word is gone. What a family brings that is new - a mob, a processor, a rule test, a feature a pool places, a
block that takes water its own way - stops the generator or is counted (`WORLDGEN_UNPORTED`) until it is written. The terrain gives way to
a structure that asks for it in `make_base` (`collect_beard`: pieces and junctions in the order the chunk refers to the starts).
**A structure built by code** keeps vanilla's statics as its start's state (a stronghold's weights: `Building`), its rooms as
pieces behind the pieces where vanilla does not save them (the monument: `Piece::own[kChildren]`), and its plan as a list where
vanilla has one (the mansion: `generate_mansion` gives templates, `template_pieces.cpp` makes the pieces). A start's box is the
one its references are made by: widened by twelve where the terrain gives way to the structure (`Structure.adjustBoundingBox`).
`x++` in vanilla's source reads as `x += 1` before the use in `mcgen.py pseudo`: the value used is the one before.
**A chunk the probe says differs** is asked about once more before anything is mended: `structure_probe.py window <exe>
<vanilla.json> <x,z>` replays the server's steps around it by `src/worldgen` and by the jar's own classes - the two the same, and
the generator is the game's there; what the server has otherwise is something its flight recording does not tell (the eight chunks of
the run that entered the villages were of this kind). A place can be held to the jar by itself too: `WORLDGEN_WIDE_AT=<seed>:<structure>:<x>:<z>`
adds a wide site of one's own choosing to the golden script (with `WORLDGEN_SITES=0`, nothing else).
**Where the nearest structure is** (`/locate structure`, `locate.hpp`, `NoiseGenerator::locate`) is
`ChunkGenerator.findNearestMapStructure` as it is written: the sets of the wanted structures in the order the structures name them, the
rings of the strongholds first (each place nearer than the last that had a start), then the spread sets square ring by square ring -
of a set the first start in the order a ring is walked, of the sets' the nearest, and the ring in which any set had one is the last. A
chunk is asked as vanilla's `StructureCheck` asks it - the set's frequency and exclusion zone, then whether one of the wanted structures
has a place to start at there (`StartContext::point_only`: `findValidGenerationPoint`, no pieces; a structure whose pieces cost, a jigsaw's,
answers before it makes them, and a new one of that kind should) - and then the chunk's starts are made as a world's are, all its sets
through the one sampler, and looked at: the search finds what the chunk will have, by the code that will make it. A search is a record
taken a step at a time, any step by any worker, and never reads the world; `server/commands/locate.cpp` hands it out and answers. What vanilla
answers out of a chunk it has saved - an imported world's starts - is not asked: what goes on in such a world, its dimensions of layers, has the starts that the seed says, and vanilla's were made of the same.
Compared with a vanilla server by `structure_probe.py locate <exe>` (`-k village`): an operator on each server, taken to a few places
far apart, asks for every structure and every tag, and what it is told is compared as the tag it is sent as. Who lives in the
structures is compared by `structure_probe.py people <exe>` (`--places=X:Y:Z`), the game frozen on both: who a bot is shown, where, which
way each looks, and what a client is told of what was drawn for it.
**Where the nearest biome is** (`/locate biome`: `worldgen::BiomeSearch`, `NoiseGenerator::locate_biome`) is `BiomeSource.findClosestBiome3d`: columns in a
spiral 32 blocks apart (`BlockPos.spiralAround`), of each a cell every 64 blocks outwards from the height it is asked at, the first that has one of
the wanted. It asks the climate and no chunk - what `/fillbiome` made of a place it does not know, as vanilla does not. A dimension of one biome answers there and then.
**In a world that is there** (`/place`: `worldgen/place.hpp`, `Game::live_run_whole` in `server/blocks/trees.cpp`): the nine chunks about a chunk are lent to
a `Region` as copies, the generator's own code places in them, and every block it set is then set in the world, in its order and with its flags - so a
feature, a piece, a processor is written once. What `whole` lends beyond what a tree asks for: the heightmaps of a chunk in the making, primed of the blocks as they are; the light; the
sea; the notes of the pieces (`LiveNotes`, from one chunk to the next); and what it takes back: ticks, block entities, entities. What is the game's own hooks' to do is written down
for it: the edge of every tree (`FeatureWork::edges`), and the blocks whose neighbours are to hear of them (`Region::told`). What a feature asks of the level it asks of the `Region` - the
light, the sea -, never of a constant that is true while a chunk is made. A structure begins with
`start_anywhere` ("_ -> true": any biome) and is placed a chunk at a time by `place_start`; where no noise makes the dimension, `Ground` says what it stands on. A new
type of feature, or a piece that reads something new of the world, is looked at with this in mind: is it in the copy? `gen_features.py`,
`gen_jigsaw.py` and `gen_templates.py` enter every feature, pool and template of the jar behind those that a biome or a structure names, so
that no number of these moves; one whose type is not written stops the generator.
**Who asks for the nearest stronghold again and again** - whoever throws an eye of ender - asks no search: `NoiseGenerator::find_ring`
finds the 128 places of the rings once, a place a step, and whether each has its start; `RingStarts::nearest` is then vanilla's walk
over them, and says what `locate` would (`EnderEye.FindsTheStrongholdThatLocateFinds`).
**A server's order** is not all one order: a chunk a server read
back from its file walks its references to one structure's starts in the order of a set made of the saved list
(`References::collect(..., read_back)`), which no chunk of ours ever is - `structure_probe.py` finds out which chunks a recording
has of that kind, and replays them so. A class that has a say in what its blocks replace (`canBeReplaced`) says it with a set (`Placing::keep`). What a
structure's file says beyond what every structure's does is one number (`PARAMS` in gen_structures.py, `Structure::param`): a
mineshaft's wood. New behaviour gets its script
in `WorldgenStructures.golden` - a ported structure gets its sites there by itself: what starts around each as tags (a start of
many pieces as a number made of its tag: `WORLDGEN_TEXTS` and `STRUCTURE_TEXTS` name a directory both sides write the text to), and
the area about it decorated, chunk for chunk; one whose pieces reach further is entered in `WIDE` there too, and is decorated over a
square of nine areas in the pipeline's own order - and its test in `tests/unit/structure_test.cpp`, then `compare.py structure_probe` before it
is called done.
**The nether and the end** are the same generator with other settings: a `NoiseWorld` is made of a seed and a preset
(`settings::kPresets`, gen_worldgen.py: `preset::kOverworld`, `kNether`, `kEnd` - the noise settings of
`noise_settings/{overworld,nether,end}.json` and the dimension's biome source), and everything that is a table - the density
program, the climate boxes, the material rule, the carvers, its biomes in their order (`possible_biomes`) - is
one for each. Nothing in `src/worldgen` asks which dimension it is in: what differs is a number of the preset (its heights, its
sea, `legacy_random_source`, `mob_generation`) or a row of its tables; the end's islands are a sampler as any other. Two heights
are two things there: the generator's (`NoiseWorld::min_y`, `height` - the nether's 128 blocks) and the dimension's
(`Region::min_y`, `world_height`, `Preset::level_min_y` - its 256): a feature's anchors, a structure's box and a piece's "inside the
chunk" go by the dimension's, the terrain's cells by the generator's. A feature type that only they place is in
`nether_feature.cpp` or `end_feature.cpp`; the end's spikes are the level's (`EndSpikeFeature.getSpikesForLevel`: ten, from the seed),
and the dragon's fight is not generation and is not here. A golden of a dimension is a file of its own
(`WORLDGEN_GOLDEN=features_nether`, `features_end`, `structures_nether`, `structures_end`; `dimensions` for the terrain), emitted and
tested alone - seconds - so the overworld's long files are written again only for what they hold themselves: a new set of block
states, a survive or a shape rule is `worldgen_features.bin`'s whichever dimension wanted it (`golden --emit` copies every golden of
`.cache` into `tests/unit/data`: in a tree whose `.cache` is older than its sources, look at `git status` afterwards).
**Structures of a dimension**: the tables hold every set, in the registry's order, and a world has those with a structure that has a
biome of it (`StructurePlacements`, by the preset's biomes), in that order - which is the order a chunk tries them in. A set is
ported whole (gen_structures.py refuses one in part: the fortress and the bastion share `nether_complexes`). A fortress is written
by hand as the stronghold is (`fortress.cpp`: the two lists of weights, the bridge that breaks off - which draws its seed even
where it is thrown away); the end city's plan (`end_city.cpp`) keeps vanilla's lists of *shared* pieces - a genDepth set through
one list is set in all - as indices into one pool. A mob of a jigsaw's template draws as it spawns (`template.cpp`, `finalize`: a
kind that is not written there is counted as unported); what those draws go by in the mob's saved tag - a piglin's weapon and
armour - is looked at by the generator (`gen_templates.py`), not assumed. The extractor's level (`WorldgenFeatures.FakeLevel`) says
which dimension it is to a stand of the nether or the end (a piglin brute's home is saved with it), and to the overworld's what it
always did: nothing, as its goldens were written. Two aids for a site that differs: `WORLDGEN_BLOCKS=<chunk x>:<chunk z>:<file>`, set
for the emit and for the test, makes both append that chunk's blocks ("x y z state") to the file, to be diffed (`*:<file>` in a
test: every chunk it compares - what a golden covers); `WORLDGEN_UNPORTED=<file>` names the shapes and spawns that were counted.
**The server** gives the nether and the end a generator each where the world has them (`WorldInfo::nether_and_end`,
`server/dimensions.hpp`: `generate-nether-and-end`, on as in vanilla under any `level-type`; the tests' worlds are made without). Each game has a pipeline of its own, and `generation-cache-mb` is what each may keep - as many times the number as there are dimensions that are walked at once, and three times it at the most: where data packs bring more that are generated, they share that.
**A world that no noise makes** - of layers (`FlatLevelSource`), of every state there is (`DebugLevelSource`), both a data pack's - goes the same way: `NoiseGenerator` with
a `Plain`, whose base is the same column everywhere and whose features, structures, searches and boxes are what they are in any world. What differs is vanilla's own, and stands where it is asked: a column is the layers'
(`StartContext::ground`), heights are counted from nought and not from the bottom (`FlatLevelSource.getMinY`: the preset's `min_y`, `generator_min_y`), a column in which nothing counts is as high as the world is deep, or nought where every state stands (`Ground::none`), the features are the biome's less some and with the lakes
(`make_flat_order`), a layer that stops nobody - grass, a carpet - is no ground and is laid behind the last feature (`Decorator::set_fills`; what is left out of a chunk whose work is spent is said once a minute), a layer of chests has no block entity until somebody asks for it (`block-updates.md`), rings of strongholds go by no seed, and only the sets that are named have structures, in the order they are named
(`StructurePlacements`: `createForFlat`). Where nothing grows or stands on the layers (`only_layers`) the game takes `world::FlatGenerator`, which makes a chunk in one go; the flat world of `level-type=flat` is that, without the villages and the strongholds vanilla's has.
Held to a vanilla server by `structure_probe.py ported --pack=tools/vanilla/packs/layers_plains --stops=... <exe>` (`layers_sea`, `layers_void`, `layers_air`): a pack that says the overworld anew. (2026-12-28, plains, a sea, the void, and a plain without a layer, where all stands on nothing: 1388 chunks, 99 starts of ten
structures, 2301 lists of references, 0 differ. The places are `structure_dump sites 20261123 1 village_plains ... --pack <pack>`, five chunks east and south of each.)
**Held to a running vanilla server**: their terrain and biomes, by `terrain_probe.py ... --dimension=the_nether` (`the_end`) - the
three steps by hand, each with the option: the world's spawn is put in that dimension and its region files are read (2026-12-20:
0 cells and 0 chunks differ in either). **Not yet**: their features and structures - `feature_probe` and `structure_probe` write an
overworld and read its files; a dimension there is what to build before a change to what the nether's or the end's biomes place
is called done by more than its goldens.
