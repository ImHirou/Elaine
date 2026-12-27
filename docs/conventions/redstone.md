# Redstone

**A signal is a table.** What a state gives - weakly and strongly, by direction - is a row of `state::kSignalRows`
that the generator makes from the class's own `ownSignal` / `getSignal` / `getDirectSignal` (`SIGNALS` in gen_game.py:
one rule a class tuple; a placeable block with signal hooks and no rule stops the generator). Three blocks ask the
level and are code (`Game::dynamic_signal`): dust, a comparator, a trapped chest. A signal is an int, nought to fifteen of all
of them but a comparator, which gives what its block entity holds: what a tag said, or a command block's successes, as many as
they are. Less than nought is no signal, and more than fifteen is fifteen to dust (`getBestNeighborSignal`). What arrives at a block is
`SignalGetter`, method for method (`server/redstone/signals.cpp`): the sides in its order, stopping where it stops. Nothing
else reads a signal - not "is there a block of redstone beside me". What dust joins is a bit a state
(`state::kWireConnect`, `WIRE_CONNECTS`), what a diode stands on and what stops a hopper likewise (`state::kRedstone`).

**The order is vanilla's, and is not improved.** Dust is `DefaultRedstoneWireEvaluator` (the experimental one is
behind a feature flag this server does not set): a piece that changes tells the seven places of a
`HashSet<BlockPos>` in that set's order (`redstone::wire_update_order`: `Vec3i.hashCode`, `HashMap`'s spread, sixteen
buckets - held to a run of the JDK in `tests/unit/redstone_test.cpp`); a piston's blocks leave in a `HashMap`'s order
(`java_hash_bucket`). Which of two pistons a row of dust sets off first is that order. The one thing left out is work
whose answer is known: a piece of dust that is asked again before anything a signal is read from has changed
(`Game::wire_memo_`, `signal_serial_` - "asked again" in server/redstone/wire.cpp). Whatever a signal is read from that is no
block state moves that counter where it changes (a comparator's output); the `dev` build asks all the same and stops
on another answer. A shortcut that changes which update runs, or when, is not taken, whatever it saves.

**Where things are.** A hook of a redstone block is a case in the dispatchers that `server/blocks/block_updates.cpp` falls
through to: `redstone_*` (diodes.cpp: torch, repeater, comparator, observer), then `detector_*` (detectors.cpp: plates,
tripwire, note block, bulb, daylight detector, target, rod, and the hooks of pistons, hoppers, droppers, the crafter and
rails, whose bodies are in pistons.cpp, hoppers.cpp, dispensers.cpp, rails.cpp). How each keeps its properties in its
state is `server/redstone/redstone.hpp` (arithmetic on the layout the generator checks: `STATE_LAYOUTS` / `FAMILY_LAYOUTS`) -
no property is read anywhere else. `Level.setBlock`'s parts are `Game::set_block`'s: `affectNeighborsAfterRemoval`
(`kHookRemoved`, with `movedByPiston`), `updateIndirectNeighbourShapes` (dust), `updateNeighbourForOutputSignal` (a
block with an analog output, and a container that changed: `Game::container_changed`). A command that sets blocks is
`ServerLevel.updateNeighboursOnBlockSet` (`update_neighbours_on_block_set`): the block it set is not told, so a
scenario or a probe sets what reads a signal before what gives it.

**Block events** (`Game::block_event` / `run_block_events`) carry their block and run in a loop until none is left,
as `ServerLevel.runBlockEvents` does; `trigger_event` is the block's answer (a piston moves there). A block on its
way is a block entity of its own (`MovingPiston`, ticked in the order they were made); its shape is where it is, which
`Game::supports_rigid` knows - ask that, not `state::kRigidTop`, for what a rail or a diode lies on. What is in a
moving block's way is pushed by one function whoever it is (`Game::move_entity_by_piston`: an item, a mob, a player -
whose place is the server's until its client reports another) - and no cobweb slows that push, as it does a lid's and any other
move (`Entity.move`: all but `MoverType.PISTON`); what the block is to an entity's collision is its
block entity's to say (`Game::moving_piston_shape`, which `world::block_collisions` asks through
`Dimension::moving_shape` - as it asks for a shulker box's lid), and `piston_noclip_` is vanilla's `NOCLIP`: set
around a push and nowhere else. A move from outside an entity's tick sets no sync flag: the tracker tells of it in its turn.

**Containers of redstone** are `Chest` entries (`chest_kind`): a hopper's five stacks, a dropper's nine, a crafter's
nine and its shut slots. One container seen from outside is a `ContainerView` (`Game::container_at`:
`HopperBlockEntity.getContainerAt` for blocks) and the one way in is `add_item_to_container` (`HopperBlockEntity.addItem`). Whoever would take a cart's or a boat's too - a hopper, a
dropper, a crafter - asks `Game::any_container_at` (riding.md, "A cart"). That also finds a composter, which has no block entity: a view of no stacks
that holds its state (`ContainerView::composter`), takes one thing through its top and gives its bone meal through its bottom.
Block entities tick by kind, each kind in the order its entries were made - not in one list as vanilla's do.

**What a dispenser does** with an item is a `DispenseItemBehavior`: of the items in `gen::dispenser::kSpecial`
(`DispenserBlock.DISPENSER_REGISTRY`) their own, of the rest `getDefaultDispenseMethod`'s - what is worn, then what a sulfur cube
swallows, then an egg, then a drop. All of them:

| Behaviour | Items | Here |
|---|---|---|
| `ProjectileDispenseBehavior` | arrows, eggs, snowballs, thrown bottles, rockets, wind and fire charges | `Game::shoot_stack`: a row of `kShots` (`projectiles.md`) |
| `bootStrap`: full buckets | water, lava, powder snow | `dispense_use` -> `empty_bucket`, `empty_snow_bucket` |
| the same, with somebody in it | the seven of `gen::mob_bucket` | `dispense_use` -> `server/items/mob_buckets.cpp` |
| `bootStrap`: an empty bucket, a glass bottle, a potion | | `dispense_from`; `server/items/bottles.cpp` |
| `bootStrap`: bone meal, glowstone, honeycomb, a brush | | `dispense_use` -> `grow_crop`, `charge_anchor`, `wax_block`, `brush_armadillo` |
| `ShearsDispenseItemBehavior` | shears | `dispense_use` -> `shear_hive`, `shear_somebody` |
| `FlintAndSteelDispenseItemBehavior` | flint and steel | `SulfurCubeCode::light` (a cube with TNT in it), else `dispense_from` |
| `bootStrap`: TNT; a carved pumpkin, a wither skeleton's skull | | `prime_tnt`; `Game::dispense_head` (`server/blocks/golems.cpp`), or on somebody's head |
| `ShulkerBoxDispenseBehavior` | shulker boxes | `dispense_shulker_box` |
| `EquipmentDispenseItemBehavior` | what is worn and has none of its own | `Game::dispense_equipment` (`server/mobs/pickup.cpp`) |
| `SulfurCubeBlockDispenseItemBehavior` | `#sulfur_cube_swallowable`, and TNT where it may go off, before it is lit | `dispense_use` -> `SulfurCubeCode::feed` (`server/mobs/mob_sulfur_cube.cpp`) |
| `SpawnEggItemBehavior` | an egg that names somebody | `dispense_use` -> `Game::hatch` |
| `bootStrap`: an armor stand | | `dispense_armor_stand` (`server/entities/armor_stands.cpp`) |
| `BoatDispenseItemBehavior`, `MinecartDispenseItemBehavior` | boats, minecarts | `Game::dispense_boat` (`server/entities/boats.cpp`), `Game::dispense_minecart` (`server/entities/minecarts.cpp`): where it can stand, or dropped |
| `bootStrap`: a chest | | `Game::dispense_chest`: onto a tame donkey, mule or llama that has none, or dropped |

`dispense_use` (`server/redstone/dispense_items.cpp`) is where one that uses its item on the block before it, or on whoever stands
there, is a case: it uses the function the hand's use is made of, and answers what became of the item (`Dispensed`), by which
`dispense_from` does the rest. A behaviour that is not ported fails with the click of an empty dispenser - never a drop where
vanilla would use the item. Who stands there, in the order they are asked, is `Game::living_in_block`. **What is heard is not always
what was done**: only an `OptionalDispenseItemBehavior` clicks (an egg that hatches nothing does not), a bucket that is thrown out is
heard and seen twice, and the brush's success stays false once it was (`brush_failed_`). What is thrown out has no pickup delay.
What makes somebody of a stack copies its components, and nobody stands behind a dispenser who could pay: `Game::dispenser_may_use`
is asked first - one purse for all the dispensers of a dimension, as large as one player's; over it the item stays, with a click.
Compared by `shot_probe -k dispense` (blocks) and `mob_probe -k pickup` (who stands there).

**Tests and probes.** Scenarios freeze the game and count ticks (`step_game`, `after`; run.py "redstone"). New
behaviour gets its steps in the section of `tools/vanilla/block_probe.py` it belongs to - `wire`, `diodes`,
`comparator`, `switches`, `detectors`, `pistons`, `pushed` (what pistons do to entities: compared by where each ends,
`follow="ends"`), `hoppers`, `rails`, `carts` (a detector rail, an activator rail and a hopper with a cart), `crafter` - and is compared before it is called
done (`compare.py block_probe -k wire -k pistons`): tick by tick, the same blocks on both servers, because the order
is by place. What is drawn (where a dropped item flies) is `chance=True`; what waits for the game's clock (a daylight
detector) is `about=`. A claim of speed is `tools/vanilla/redstone_perf.py`: the same contraptions on both servers
under `/tick sprint`, and the table in docs/architecture.md "Redstone" is its output.
