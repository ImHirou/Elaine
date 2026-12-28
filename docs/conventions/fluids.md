# Fluids

A fluid is what a block state holds (`world::fluid_of`: the id of its `FluidState`, tables `fluid::k*`), never a
block that is asked for by name; a cell of it is the fluid's own block (`world::fluid_block`), and a flow changes blocks through
`Game::set_block` like everything else - the next cell asks for its tick because it heard of the change (`LiquidBlock`'s hooks,
kind `kLiquid`). What a fluid asks of the world before it moves is a function of the blocks in `world/fluid.*`, named after
`FlowingFluid`'s method; what a tick does with the answers is `server/blocks/fluids.cpp`. A question that is answered by a table or
with a memory (`world::fluid_passes`, the search of `spread`) is held to the method written out the long way in
`tests/unit/fluid_test.cpp`. What decides whether a block gives way to a fluid, or holds one, is a bit a state
(`state::kFluidFacts`: a tag and an interface in vanilla) - never a list of blocks in code. A scenario that asks *when*
freezes the game and steps it (`step_game` in run.py): a fluid is counted in game ticks. New behaviour gets its steps in the
`water`, `lava`, `waterlogged`, `sponge` or `bubbles` section of `tools/vanilla/block_probe.py` - the console's, on a floor of stone, out of
the bots' reach - and is compared with the vanilla server (`compare.py block_probe -k water -k lava`) before it is called done.

**A fluid is its source and its flow both** (since 26.4: water and lava, with the properties `source` and `level`; there is no `flowing_water`). So
"it is water" says nothing of which, and each question of vanilla's has one word here - take the one that the jar has at that place:

| The jar | Here |
|---|---|
| `is(Fluids.WATER)`, a fluid's own class (`entityInside`) | `fluid_type(f) == fluid::kWater`, `fluid_family(f)`: any water |
| `is(FluidTags.X)` | `is_water`, `is_lava`, `holds_water`, `fluid_is(state, tag)`: any that is of the tag |
| `isSourceOfType(Fluids.WATER)`: what may be waterlogged asks it, a waterlogged block's own water, freezing, dripstone | `holds_water_source` |
| `isSourceOfType(FluidTags.X)`: lily pads, frogspawn, bubbles, frogs, axolotls and dolphins looking for water | `fluid_source_is(state, tag)` |
| `isSource()` | `fluid_source(f)`; `isFalling()` - no source, and of level 8 - is `fluid_falling(f)` |

A scheduled tick is for the fluid, whichever of the two its cell is by then. By a predicate (`matching_fluids`, `location_check`) the two are told apart by `state`
(`StateFilter::matches_fluid`); a pack that names `flowing_water` does not load, as in vanilla.

What gives way to a fluid breaks by `break_block`, in lava as in water (`FlowingFluid.spreadTo`). Water beside blue ice is `brittle_ice`, still or flowing
(`Game::should_spread_liquid`, where lava asks for water).
A class that says otherwise than `SimpleWaterloggedBlock` about taking and giving water is entered in `LIQUID_OVERRIDES`
(gen_game.py) with what it says, which gen.py turns into a bit of `state::kFluidFacts`.
A bucket asks the block (`place_liquid`, `pickup_block`: server/blocks/fluids.cpp) and aims by a look (`world::clip`, which is
`BlockGetter.clip` - a new use of it is a `ClipContext` written as its two enums, never a ray of one's own); an item class
whose `use` is ported is entered in `PORTED_ITEMS` (gen_game.py) with the hooks it overrides. Its cases go into
`tools/vanilla/swing_probe.py`, which compares the arm, the blocks, the sounds and the slots.

**Who goes into a bucket** (`Bucketable`: `server/items/mob_buckets.cpp`; the pure facts: `entity/bucketed.hpp`). A type that does is
a row of `gen::mob_bucket::kRows` (the generator's, of the jar's `MobBucketItem`s) and a case of `entity::bucketed_of`: which accessor
shows the int it is one of, what that is of a new one, which says it was in a bucket. That int is `entity::Cold::figure` - **less what
a new one has**, so that an ordinary one keeps nothing - and is written by `Game::set_figure` alone, which marks it; a class's tag keys,
components are cases in `mob_buckets.cpp`; what is drawn of one that comes by itself is its class's `finalize` hook (a fish's:
`server/mobs/mob_fish.cpp`; an axolotl's: `mob_axolotl.cpp`). A bucket's own tag (`BUCKET_ENTITY_DATA`) holds what `save_to_bucket` writes and what the
class's hook `to_bucket` adds - how long an axolotl hunts nobody yet; `from_bucket` reads that -, is
checked as any stack's value is, and one that would not fit leaves its mob where it is. By a hand and by a dispenser:
`mob_probe -k pickup`.

By the option `world.fluids` nothing flows: `run_fluid_ticks` is not run, and that is all of it. Whatever asks for a fluid's tick asks as ever, so the tick waits
in its chunk - in the file too - and comes when the option is on again. (What a fluid does by being put beside another - lava that turns to stone - it does.)
