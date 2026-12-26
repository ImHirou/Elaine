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
  its templates are the jar's rows until the data packs' wave gives it others.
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
  `server/tests/registry.hpp` (`find_test`, `all_tests`), a row of the generator's each so far. A room larger than `walkable` allows is not
  touched: its size is any three numbers of a client's.

## The runner

Not there yet: `/test`, the environments, the batches, and what runs a test. A test instance block that is asked to run one says so.

## How it is tested

`Templates.*` (`tests/unit/commands/templates_test.cpp`): the files, there and back, strangers' files, where one is found, what is saved. `test_*`
(`tests/integration/scenarios/test.py`): the blocks as a client has them. `compare.py records_probe -k test_`
(`tools/vanilla/record_steps/test.py`): what vanilla says and does of the same.
