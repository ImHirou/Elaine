# Block updates

A block's reaction to the world is a case in the hook functions of `server/block_updates.cpp`
(`neighbor_changed`, `update_shape`, `on_place`, `tick_block`, `random_tick`, `can_survive`), written from the method of
its class and named after it; which states have which hook is generated (`state::kHooks`). The orders are vanilla's
and stay: neighbours are told W E D U N S, shapes are asked W E N S D U, ticks run by (time, priority, order of
scheduling). A block with a `randomTick` is entered in `RANDOM_TICK_KINDS` (gen_game.py) - and in `RANDOM_TICK_ALWAYS`
unless `world::Dimension` can count when its tick has something to do (as it does for what spreads and what dies):
a section that is counted as dormant is not ticked, and the `dev` build stops when one changes a block. A block
whose state is its shape answers in `server/block_shapes.cpp` (`shaped_for_placement`, `shaped_update`): its
properties are one layout for the whole family (`FAMILY_LAYOUTS` in gen_game.py, checked for every block of it),
and what it asks of the blocks around it is a bit a state (`state::kConnect`, `state::kWallAbove`: tags, classes
and shapes, made into tables by gen.py) - never a list of blocks in code. What opens asks its `BlockSetType` (a gate its `WoodType`) for its sounds and for whether a hand or the wind opens it: a field of the block that gen.py puts into `BlockInfo::alt`, never the name of a wood or a metal in code. A block of two halves (`Game::two_halves`) is placed by `Game::place_block` alone - the room above asked for, the upper half set after the lower (`door_placed`, `double_plant_placed`) - and a command sets its halves one by one, as vanilla's does. A class whose `updateShape` only asks
for the tick of the water in it is entered in `NO_SHAPE_HOOK` (its dry states have no shape hook; the tick of a wet block's
water is asked for in `Game::update_shape`, for every class at once). A plant (`VegetationBlock`) is entered in
`PLANT_SUPPORT` with the rule of what it stands on - a tag, mostly - which gen.py makes a bit a state
(`state::kSupport`); the block names its bit, the code names no rule. What grows by itself is `server/growers.cpp`: its hooks are cases
there (`grower_survives`, `grower_update`, `tick_grower`, `meal_grower`), what it asks of the blocks around it is a bit a
state (`state::kHolds`, `kGrow`, `kFaceFull`: `HOLD_FLAGS` / `GROW_FLAGS` in gen.py), and a head and its body are entered
in `GROWING`. What grows into a feature - a sapling into its tree - is `server/trees.cpp`: the feature is world generation's and is not written again for the live world. What bone meal does to a block whose kind has no case of its own is its class's entry in `MEALS` (gen_game.py: `proto::gen::meal`, a case in `server/bone_meal.cpp`); a feature a block names is a row the generator made of that field (`kBlockFeatures`). `Game::live_begin` .. `live_end` (`grow_feature` for one) places features in a copy of the chunks around (a `worldgen::Region` whose sections are borrowed and which is told to forget what it wrote: nothing there may pack a section or keep a pointer into one once the world changes) and sets what it set in the world, in its order, with the flags it set them with there (`Region::set_trace_flags`; `Region::destroy_block` for what a feature breaks in a level); whoever places several reads what they made through `live_block`, never the world; what a class does to a level and not to a chunk in the making (the shapes at a tree's edge) is done by the game's hooks, never by `worldgen/shape.hpp`'s rules. Which feature is a row the generator made of the block's own field (`gen_features.tree_growers`); what a state is to a tree is a bit of it (`state::kTree`: `TREE_FLAGS` in gen.py). What lives in the sea - corals, seagrass, sea pickles, bone meal under water - is `server/water_plants.cpp`: a coral names what it dies into (`BlockInfo::alt[2]`, a field of its class; the dead have none), and a new one is a row of its class in `PORTED_BLOCKS` with nothing to write. A change vanilla keeps from its clients (a `setBlock` without `UPDATE_CLIENTS`: an age) is set with
`kUpdateUnseen`. New behaviour gets its steps in
`tools/vanilla/block_probe.py` and is compared with the vanilla server before it is called done - tick by tick in a game
without random ticks (`gamerule minecraft:random_tick_speed 0`, which both servers have), and by what comes of it
(`about`) where it is chance (`chance=True`: what drops is drawn).
