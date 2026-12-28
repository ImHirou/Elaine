# Structures that are read and written while the server runs, and tests

What a structure block, a jigsaw block, a test block and a test instance block do; where a template comes from and goes to; and - to
come - `/test` with its runner. World generation's templates are `world-generation.md`'s; `/place` is `commands.md`'s.

## Templates

**One type, one reader, one writer.** A template is a `worldgen::LooseTemplate` (`worldgen/template.hpp`), whatever it came from:
`read_template` makes one of a file's tag - a data pack's, the world's `generated/` -, `worldgen::take_template` of a row of the jar's,
`Game::Structures::make` (`fill`) of the world. `write_template` makes a file's tag of it, byte for byte what vanilla writes (all 1511 of the jar's
were read and written again, 2026-12-26: 1499 the same, twelve with the entries of one compound in another order). Nothing in it is a
thread's own, and none is changed once somebody else has it: `Templates::Ptr` is shared by every game. A worker may read and write one.

- **By name**: `Shared::templates()` (`server/templates.hpp`), which is `StructureTemplateManager`: what is in memory, then the world's
  `generated/<namespace>/structure/<path>.nbt`, then the packs' (`Templates::Packs`, which is `packs::Library::templates`; the overworld's game, the last to take a library
  over, hands it to `set_packs` - that is `onResourceManagerReload` too, and forgets what was in memory), then the jar's. That there is none is remembered as well, so a
  file that is laid into the folder by hand is found after a reload or not before the name is asked for. World generation does not ask here:
  it has them as they were when the server started (`world-generation.md`, "Structures of data packs").
- **A file is a stranger's**: `template_limits` says how large one may be - bytes, blocks, how far from its corner - and `read_template`
  refuses the rest in words for the log. Vanilla has no end of any of it. What it says wrongly is taken as vanilla takes it: no number is
  nought, a state there is not is air.
- **An older file** is brought up to this version ahead of `read_template` (`Templates::read`, `old-versions.md`), whether it is the world's or a
  pack's. What of it is not understood is in the log once a pack and kind, and is placed as it stands. (`read_template` itself knows of an
  older version the two names of a block state's entries: a template goes on calling itself what it was, as `StructureTemplate.load` reads it.)
- **What is kept in memory has an end** (vanilla's has none): what would be found again goes when there is more than 64 MiB of it; what is in no
  file - saved by a signal (`Structures::remember`) - stays, up to 256 MiB, and then nothing more is saved so. What a screen saves does not ask for
  that room: it is in memory because it is on its way to the disk, then because its file is there.
- **What was forgotten is not kept by who was looking for it** (`forgets_`): a reload may come between.
- **To the disk** goes one by a worker (`Structures::to_disk`; 48 x 48 x 48 mixed blocks take one 0.12 to 0.14 s, -O2, 2026-12-26): the screen of a
  structure block is told that it is saved when it is, some ticks later. Of two of one name the later stays (`begin_save` numbers them). A world that is only read writes none, and says so - and so does
  one that is more than `template_limits` would let be read again: nothing is said to be saved that is not there after a restart.
- **Read is one where it is asked for, once a name**, which is in a tick: what a signal, a function or a screen wants is to be there for what comes
  next. That is 2 to 3 ms for a file of 4 KiB as it lies there of 1.20.1 (1000 blocks, five full chests), 3 ms for 5000 blocks
  of it without a chest and 19 with fifty full ones (22 KiB), 100 ms for 48 x 48 x 48 blocks with a hundred; 50 ms for as many blocks as this version
  writes them (no release build, a laptop with other work on it, 2026-12-26). **Who types `/place template` waits for
  a worker to read it**, where the file is of more than 4 KiB (`Templates::takes_long`, `Packs::reads_first`): the line, and what the same source
  types behind it, is done when it is in memory, after two seconds in any case. Behind `execute`, in a function and in a block it is read in the tick.

**Into the world**: `Game::Structures::place`, which is `StructureTemplate.placeInWorld` block by block; there is no second one. Every chunk it
reaches into is brought and made to tick first - but not where a signal asks (`Settings::bring`): a structure that holds the block that loads
the next would walk to the world's end in one tick, as it does in vanilla. Nor do signals load more than sixty-four in a tick of a dimension
(`may_load_by_signal`): one that lies over the block that loads it powers it anew each time. What hangs on a wall is turned by the way it faces
(`turn_hung`) and is put in the block that holds the middle of its box: paintings of an even width wander, as vanilla's do.

Who rode on somebody is not made: vanilla's `EntityType.create` reads one entity, and `Passengers` stays unread.

**Out of the world**: `Structures::fill`, which brings its chunks whoever asks: what is not there would be written down as air. A block entity is what `DataAccess::whole` says without its place, an entity what `write_saved`
says; who rides is in its vehicle's tag, and stands in the list with an empty one of its own.

## The blocks

`server/blocks/game_master.cpp` has the four, each a `Gadget` whose kept tag is what it saves (`block-updates.md`). What only a game master may do
is asked once, at the head of each packet's handler (`Game::game_master`: an operator in creative mode).

- **Structure block**: `StructureBlockData` is all it has; `Structures::block_at` and `set_block` read and write it. By its screen it saves to the
  disk and loads in two steps - one of another size than its client thinks is only shown -, by a signal it saves in memory, loads whatever size
  it is, and forgets (corner mode).
- **Jigsaw block**: `Structures::jigsaw`, which `/place jigsaw` goes by too. More than the twenty levels its screen has are not made.
  Its jigsaws stay where that is asked for: `TemplateSettings::keep_jigsaws`.
- **Test block**: its signal and its message (`test_block_trigger`, `tick_test_block`); that it was triggered is bit 1 of its Gadget's value, for a
  test that runs by blocks to read.
- **Test instance block**: `Game::TestBlocks` (`server/tests/instance.hpp`): where its room lies, what is in it, its errors. The tests there are:
  `server/tests/registry.hpp` (`find_test`, `all_tests`). A room larger than `walkable` allows is not
  touched: its size is any three numbers of a client's.

## The runner

| Where | What |
|---|---|
| `server/tests/registry.*` | the tests there are and what an environment is (`TestInstance`, `TestEnvironment`); which names a pattern takes |
| `server/packs/read/tests.cpp` | those of the packs, read once, as the server starts: a `/reload` changes none |
| `server/tests/plan.*` | which tests run, how often each, which together: what a line hands over. It knows of no game |
| `server/tests/runner.*` | `TestRun` and `Game::TestRunner`: `GameTestRunner`, its ticker, its grid, its trackers, its reporter, the environments |
| `server/tests/word.hpp` | `TestsWord`, `Shared`'s: where the run is, which tests failed |
| `server/commands/test.*` | `/test`, but for `export` and what is like it: vanilla has those in an IDE alone |

**What a pattern means is asked when the line runs**: one that means no test is `argument.resource_selector.not_found`, without a place. A test that is `manual_only` runs where only such are meant, and is
left out where any that is not is meant beside it (`server/commands/test.cpp`). `rotationSteps` is 0 to 3.

**There is one run in the server** (`GameTestTicker.SINGLETON`), and it is one object, in one game at a time: `Game::tests_` of the dimension whose batch is under way. Whoever begins one
stops the one there is, wherever it is. When the next batch is another dimension's the run goes there, by a call where lines of commands are run (`command-execution.md`, "The floor"): `TestRunner::tick`
stands there, behind the players and ahead of the chunks, which is where vanilla has it. A game without one asks a pointer a loop.

**Whatever may run a function or ask another game may come back to a run that somebody has stopped**: hold the `shared_ptr`, and look at `TestRun::stopped` behind it.

**A tick has an end.** The rooms of a batch are opened by and by - their places follow from the sizes of the structures -: 2^17 blocks are emptied in a loop (`kBlocksATick`: 50 to 70 ms; a block is 0.32 us
over air and 0.54 over stone, a quick build on a laptop with other work on it, 2026-12-27), and what is not there of the world is asked for and waited for (`chunks_open`). **Then all its structures are set
down in one tick**, as vanilla has them: what stands lives, and none is to have lived longer than another, or without its environment. That tick is as long as they are large. Fifty ordinary tests over chunks
that are loaded stand in the tick they were asked for in. A screen or a line that empties rooms itself - `reset*`, `clear*`, a test instance block's Reset - does it at once, and so 2^21 blocks at the most
(`TestBlocks::kAtOnce`: 0.8 to 1.6 s, measured with a load of 22 beside it), of all it means together. One line runs 65 536 tests at the most and verifies 250, which is asked before a structure is read; a run that goes on until somebody stops
it (`run x 0`) keeps nothing of what is over. An environment is made of 4096 at the most, and none of itself.

**What there was before is read in the game's own copy**, and the server has one of a rule, the difficulty, a clock: what the batch before put back in another dimension is here when the hub has passed it on.
So a batch waits, ahead of its structures, until this game has heard all that the run said there (`TestsWord::changed`, `Game::sets_said_`, `sets_heard_`): a loop or two. **A run has a number** (`TestsWord::stop`
raises it): one that is on its way between two games when somebody stops it finds where it comes that it goes on no more.

**A test of blocks** (`BlockBasedTestInstance`) asks its test blocks with every tick, which are found among the block entities of its chunks and not by going through its structure. Of the functions a test
may name there is one, `minecraft:always_pass`; a pack cannot bring another.

**What an environment changes** is changed the way the command for it changes it - a rule, the difficulty, the weather, a clock: the other dimensions hear of it a loop later -, and put back when
the batch ends, when the run is stopped, and when it leaves for another dimension. `timeline_attributes`: `Game::run_timelines` - for as long as they run the attributes of the
dimension are asked in the general way (`time.md`, "The attributes of a place").

**What differs from vanilla**
- What a batch of another dimension changes is put back before the next one's structures are set down, not behind that; between two dimensions a run is a loop or two on its way. A test whose block stands in another dimension than the test names
  runs in the world of the block, its environment as well.
- A batch of whose tests none has a place - above the world - is passed over; vanilla waits for ever.
- Over land that is not loaded, or with rooms larger than a loop empties, a batch stands some ticks later than in vanilla, where the server waits for all of it.
- Where a line means more than 256 structures, whether each is there is asked by its name: one that cannot be read fails its test, and is not said to be missing.
- `verify` drops the others of a batch when one fails, where vanilla has them tick once more.
- A timeline that runs in a dimension already does not run there twice.
- A server that stops in the middle of a run puts nothing back, as in vanilla: rules, time and forced chunks stay as they are.

## How it is tested

`Templates.*` (`tests/unit/commands/templates_test.cpp`): the files, there and back, strangers' files, where one is found, what is saved. `test_*`
(`tests/integration/scenarios/test.py`): the blocks as a client has them, and `/test`, with a pack of the scenario's own. `GameTests.*`
(`tests/unit/commands/game_tests_test.cpp`): names, which run together; `PackTests.*` (`tests/unit/packs/tests_test.cpp`): what a pack says of a test. `compare.py records_probe -k test_`
(`tools/vanilla/record_steps/test.py`): what vanilla says and does of the same; its part `test_pack` needs a pack on both servers as they start, which its head says how to give them.
