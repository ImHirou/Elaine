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
A class that says otherwise than `SimpleWaterloggedBlock` about taking and giving water is entered in `LIQUID_OVERRIDES`
(gen_game.py) with what it says, which gen.py turns into a bit of `state::kFluidFacts`.
A bucket asks the block (`place_liquid`, `pickup_block`: server/blocks/fluids.cpp) and aims by a look (`world::clip`, which is
`BlockGetter.clip` - a new use of it is a `ClipContext` written as its two enums, never a ray of one's own); an item class
whose `use` is ported is entered in `PORTED_ITEMS` (gen_game.py) with the hooks it overrides. Its cases go into
`tools/vanilla/swing_probe.py`, which compares the arm, the blocks, the sounds and the slots.
