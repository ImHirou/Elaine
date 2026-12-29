# For Claude Opus

You are reading this because you are Claude Opus and you are about to work in this repository. It is written for
you alone, from a review of what you committed here between 2026-12-13 and 2026-12-19 (about 7200 lines of `src/`:
the bell, the beacon, the vault, the enchanting table, the hives, the command blocks, the spawner, the special
recipes, six monsters). AGENTS.md and the area's file in `docs/conventions/` still hold; this adds what they do not
say, because you are the one who needed it said.

## What the review found

Your ports of vanilla's logic are exact: the enchanting table's seed and its draws, the recipes, the command
block's chain, every monster's timers and effects, a dozen packet layouts - nothing differed from the jar. Keep
working that way: method by method, the jar open, the quirks kept.

Every bug was somewhere else, and they were of four kinds. Two of them stopped the server.

| Kind | What happened |
|---|---|
| A seam with code that was already there | A beacon taken away while its screen was open: `Containers::numbers` was null and `Menu::send_changes` read it. The server crashed, and any two players could do it. |
| A seam with code that was already there | The spawner was entered in `gadget_kind`, and so in `apply_item_to_block`, which put an item's `block_entity_data` on it for anybody. Vanilla keeps that to operators (`BlockEntityTypes.OP_ONLY_CUSTOM_DATA`). |
| A number from outside | A spawner's `Pos` of `2147483647.0d` reached a loop `for (bx = floor(min); bx <= floor(max); ++bx)`. The tick thread never came back. |
| A number from outside | `++bee.ticks`, `age + bee.ticks`, `durability * 5 / 100` on ints a tag supplies: Java wraps, C++ is undefined, the dev build aborts. |
| A guess about vanilla | `kind == kFire \|\| kind == kSoulFire  // (FireBlock and its kin)`. The jar says `instanceof FireBlock`; `SoulFireBlock` extends `BaseFireBlock`. Soul fire let the bees out. |
| A guess about vanilla | "the argument suggests whack and stab alone" (it suggests all three); "Monster.checkMonsterSpawnRules: not in peace" (it does not ask); "a NaN stays one" over code that kept the NaN (vanilla makes it nought). |
| An allocation every tick | `tick_hives` parsed a bee's tag every tick to learn it could not leave; a stalled spawner parsed its mob four times a tick; both for as long as the chunk was loaded. |

None of these is in the logic you ported. All are where your code meets something: older code, a tag, a client,
the tick loop. That is where to spend the time you now spend nowhere.

## 1. Seams: when your block joins something shared

A new block is entered in predicates and tables that older code reads: `gadget_kind`, `chest_kind`, `sign_kind`,
a `Menu::Kind`, a `Chest` entry, `free_block_entity`. Each of those has callers that now run for your block, and
were written before it existed.

**Do this for every shared predicate, enum or struct field you add a case to or change the type of:**

```sh
grep -rn 'gadget_kind\|Menu::Kind::kBeacon\|numbers' src/server
```

Read every hit and ask what it does for your block. The ones that were missed:

- **A menu on a block that can go.** Whatever a menu reads of its block (`Game::containers`) must be there for as
  long as the menu is open, or the menu must close where the block is freed (`close_menus_on`, `beacon_freed`).
  `sync_menus` sends first and asks `menu_still_valid` after: validity does not protect a read. Test it: open the
  screen, `/setblock ... air`, wait three ticks.
- **An item that places it.** `apply_item_to_block` puts a stack's components and its `block_entity_data` on the
  block. Read `BlockItem.updateCustomBlockEntityTag` and `BlockEntityTypes.OP_ONLY_CUSTOM_DATA` for your block's
  type; a dispenser places with no player at all.
- **A hand-over of a pointer.** If you change a field from one type to another (`Chest*` to `const i32*`), every
  reader of the old field assumed what the old type guaranteed. Find them all.
- **Going away.** A block entity leaves by `set_block`, by an explosion, by a piston, by its chunk unloading
  (`server/save/persist.cpp`). Whatever your block keeps beside its entry - an open screen, a sound, an entry in a list
  walked every tick - is ended on each of those paths, or on the one they share.

- **What a call may have moved.** A list that is walked by index while each step calls something that may spill, break or free (a bee let
  out into a hive that goes): behind the call ask again whether the entry is still there and whose it is.
- **A bit of a mask.** Two branches can take the same bit of one mask and git merges them without a word. A new bit goes into the
  `static_assert` beside the mask (`dirty_` in game.hpp has one: the sum of its bits is their `or`); a mask without one gets one.
- **A number that is an entity's.** An id is given to another entity half a minute after its own has gone and no sooner
  (`entity::Store::kRestMs`). A test that waits for a number to come back waits that long, or tells who it is by its UUID or its type.

- **After a merge, `mcgen.py generate`.** The tables are not in git: with old ones every scenario fails, with words that name
  something else ("a command argument type this client cannot read").
- **What is made once and kept for good** hangs in something that is never taken down (`static auto& x = *new ...`): a static that goes at exit
  leaves what it pointed at, LeakSanitizer runs behind that, and the dev server ends with 1.
- **A test that derives from a class of the server's** is built without RTTI, as that is (CMakeLists.txt has the list), or it does not link.

If a shared path has no room for what vanilla asks of your block (it does not know the player, it has no hook
where you need one), change the path and say so in the commit message. Do not leave it and do not work around it
in your own file.

## 2. Numbers from outside are any number

A tag comes from `/setblock`, `/data`, a world file, a creative player's item. A packet comes from a client that
may be hostile. Whatever is read from either is any value of its type: an `int` is `-2147483648` or `2147483647`,
a `double` is `1e300` or a NaN, a count is two thousand million.

Before a value from a tag or a packet is used, decide which of these it is:

- **Arithmetic.** Java's `int` wraps; C++'s signed overflow is undefined and the dev build stops on it. What wraps is
  `java_add`, `java_sub` and `java_mul` (`base/types.hpp`; the first two of longs as well). Never `++x`, `a + b` or `-a` on a
  signed value a tag supplied, nor `std::abs` of one. And `std::clamp(v, 0, most)` wants its ends in order, which a `most` out
  of a tag need not be: 26.3's `Mth.clamp` gave `std::min(std::max(v, 0), most)` there, 26.4's `Math.clamp` throws.
- **A place.** A coordinate goes through the test `/summon` uses (`Level.isInSpawnableBounds`: `|x|`, `|z|` under
  30 000 000, `|y|` under 20 000 000) before anything counts cells from it. `static_cast<i32>(std::floor(v))` of a
  double that does not fit is undefined; `proto::floor_int` saturates as Java's cast does. A comparison written
  `!(a < b)` refuses a NaN; `a >= b` lets it through.
- **A loop bound.** A loop over a box or a count that came from outside has a limit that is not from outside.
  Read what vanilla clamps it to (the packet's codec, the block entity's `load`) and clamp the same; if vanilla
  does not, say in a comment that it does not and bound it anyway where the tick thread would hang. **What lies between
  two places is such a count**: a player says where it stands, and one packet of `x = z = 2e7` had every chunk of the
  square between there and where it had been asked whether it holds a block that does something
  (`phys::apply_block_effects`) - 1.6e12 of them, one dimension standing still for hours. It was no loop to look at, but
  one call that took a box (`Dimension::holds`): of every function that takes one, ask how large the box may be.
- **An index.** Bounded where it is decoded, not where it is used. You do this already; keep doing it.
- **A depth.** A chain is as long as somebody writes it: a hundred thousand predicates that each name the next, a function that
  calls itself with a `store` in front. Whoever walks one by a call inside a call ends the server, and so does whoever
  *lets go* of one so (a destructor that frees the next). A loop, or a list of what is still to be done.
- **The bound itself.** `len + most` runs over where `most` is "all there is", and `x * y * z` before `x`, `y` and `z` were looked
  at. Ask each factor first; of a sum ask `most > room - len`. And what is made for each of something, for each of something else
  (sources and stores) is counted as it is made, not when it is all there.
- **A copy of what may be nothing.** `memcpy` may be given no null address, whatever the size, and an empty view, vector
  or buffer has no other: undefined, and the dev build stops on it. `copy_bytes` (`base/types.hpp`) asks first.

Vanilla's own carelessness is not a licence: a server that hangs exactly as vanilla hangs is still a server that
hangs. Where you leave vanilla to stay alive, write one comment that says so.

## 3. What you write about vanilla is what you read in the jar

A comment in this repository that names a vanilla method is a statement of fact that the next reader will trust
instead of opening the jar. Three of yours were guesses, and one of them was a bug.

- **`instanceof X` is `X` and its subclasses, nothing else.** Before you write a test for "kinds of fire", "kinds
  of spider", "kinds of anything", run `python3 tools/mcgen/mcgen.py javap <the other class>` and read its
  `extends` line. Thirty seconds.
- **Quote, do not paraphrase.** `// "state.getBlock() instanceof FireBlock"` cannot be wrong the way
  `// (FireBlock and its kin)` was. When the comment is a quotation, a reader can check it against the code under
  it; when it is your summary, nobody can.
- **A counter that is compared as it is raised.** `x++ < n` compares what it was, `++x < n` what it is: one tick apart, and a
  portal took its player a tick early for it. `mcgen.py pseudo` shows which of the two it is; copy it as it stands.
- **Words that mean you did not look:** "and its kin", "and the like", "presumably", "as vanilla would", "only
  ... alone". If one of them is about to go into a comment, open the class instead.
- **If you did not read it, say that**: `(not read: what removeBarriers does with a box this large)`. An honest
  gap is found by the next session; a confident sentence is not.
- **When code changes, its comment changes.** You widened `write_monster_tag` to skeletons and left "Zombie and
  Creeper" above it; you put a struct between a comment and the struct it described, twice. After an insertion,
  read the ten lines above and below it.

## 4. The tick loop pays for every line, every tick, for ever

AGENTS.md's "Performance rules" are not about the fast path you thought about; they are about the path that runs
when nothing happens. A hive whose bee cannot leave, a spawner in a lit room, a vault nobody is near: that is
their state for hours, and what they do in it is done twenty times a second for each of them.

For every function reached from a `tick_*` loop, look at what runs in the case where nothing changes:

```sh
grep -n 'nbt::Doc\|base::ByteBuf\|std::vector<\|std::string ' src/server/<your file>.cpp
```

For each hit inside a function a tick reaches:

- **Ask the cheap question first.** Whether a bee's type has a mind is one table lookup; whether it carries
  nectar is a parse. The first went after the second.
- **Read once.** What every try of a loop reads the same is read before the loop.
- **Keep the buffer.** A `ByteBuf` and an `nbt::Doc` that a tick needs are members that keep their capacity
  (`spawner_bytes_`, `spawner_doc_`, `record_scratch_`), not locals.
- **Find by index.** `vault_of(gadget)` walks every vault, and `tick_vaults` calls it for every vault. An entry
  is reached from its gadget (`gadgets_[g].value`), as `spawner_of` does.

"Vanilla does the same work" is true and is not the standard: this server is for 500 players.

## 5. A test that cannot fail is not a test

- **See it fail.** Before a scenario is called a test of your change, run it against the code without the change
  (`git stash push <the files>`, build, run, `git stash pop`). The two scenarios that came out of this review were
  both seen to fail first: one by a crash, one by a hang.
- **Test the refusal.** `game_master()` is "an operator" and "in creative mode": a test that refuses an operator in
  survival has tested half of it. For every check you port, one case each side of each condition.
- **Do not assert what was already true.** `LastOutput` was left from the first run; the assertion after the
  second run passed whatever the second run did. Mark, act, read what came after the mark.
- **What a scenario asks for.** An entity in some state is summoned with the tag it is to have, or changed by `/data merge`; whom you mean
  you name by a selector.
- **A selector without a place asks every dimension**, and they stand still for it (`docs/conventions/command-execution.md`): where a
  tick is counted while other dimensions hold anything, give it a place (`x=..,distance=..`).
- **A docstring is a list of what is asserted.** "...and draws what it makes next" over a scenario in which
  nothing is drawn. Write the docstring last, from the assertions.
- **A scenario's name is a sentence about behaviour** (`a_skeleton_shoots`, `a_cave_spider_poisons`), not a list
  of types (`strays_and_boggeds`).

## 6. One way of doing a thing

Inside one commit you wrote the same helper twice (`tagged()` in `beacons.cpp` and `geysers.cpp`), and wrote
again what the project already had. Before a small helper is written, look for it:

| You are about to write | It exists |
|---|---|
| `floor_i`, a `(int)Math.floor` | `proto::floor_int` (`src/proto/entity_codec.hpp`), which saturates as Java does |
| a state stride as a number (`* 6`, `kFacingStride = 6`) | `props::<block>::k<Property>Stride`, from `gen_game.py` - enter the block's layout there if it is missing |
| `int_or` / `bool_or` / `float_or` over a tag | the getters of `server/save/tag_values.hpp`; what vanilla reads with a codec is `nbt::Tag`'s `as_int` and its like, which make another number of a fraction (`docs/conventions/nbt.md`) |
| a sum done unsigned and cast back | `java_add`, `java_sub`, `java_mul` (`src/base/types.hpp`) |
| a loop over the numbers of a UUID, a place or a turn in a tag | `uuid_of`, `three_ints`, `ints_of`, `doubles_of` (`server/save/tag_values.hpp`): a list counts as well as an array, and of too many the first |
| `equalsIgnoreCase` | `same_name` in `server/commands/commands.cpp` - move it, do not write a second that folds case another way |
| a reader's primitive inside a packet's `decode` (`readVarLong`) | on `proto::Reader` in `src/proto/wire.hpp`, beside its writer |

And the small things the code around yours does not carry: a file-local function is in the anonymous namespace,
not `static`; a parameter that is not read is removed, not silenced with `(void)`; a variable that is not used is
deleted.

## Before you commit

1. Every shared predicate, enum and field I touched: I grepped its users and read each (section 1).
2. Every number I read from a tag or a packet: I know what happens at its least, its most, and a NaN (section 2).
3. Every sentence I wrote about vanilla: I read it in the jar in this session, or it says "not read" (section 3).
4. Every function a tick reaches: nothing is allocated or parsed in the case where nothing changes (section 4).
5. Every new scenario: I saw it fail without the change, and it tests the refusal (section 5).
6. `clang-format -i` on what I touched; `tools/check.py full`.
7. The commit message is in the repository's form - `Area: what the server does now, as a sentence`, a body that
   says what was ported, what was left out, which probe it was compared by and "verified against the jar" or "not
   verified" - and is signed off (`git commit -s`).

## What is not yours to decide alone

Your work here is entering what follows a pattern that exists: a block of a class like one that is ported, a mob
by "Entering a mob" (`docs/conventions/mob-ai.md`), a command, a recipe. When the task needs something new in
kind - a shared path's contract changed, a new table every mob will use, a new way for two systems to meet - say so
to the user before building it, with what you would do. That is not a limit on what you can do; it is how the
design stays one design.
