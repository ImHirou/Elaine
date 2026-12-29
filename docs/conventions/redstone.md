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

**What a dispenser does** with a stack is data (26.4): its component `dispense_behavior` names an entry of the registry of that
name, or has a list written out, or is missing - and then nothing is done. An entry is a list of behaviours, which are tried one after
another until one says that it is done, or that nothing more is to be tried (`DispenseResult.shouldStop`). A dropper has one entry for
whatever it holds, `minecraft:dropper`. The rows are `gen::dispense::kLists` and `kBehaviors` (`gen_dispense.py`, or a data pack's:
`server/packs/read/dispense.cpp`, read once); what a stack says for itself is `item::dispense_behavior_of`, made into a row by
`dispense_row` (`server/redstone/dispense.hpp`). `Game::dispense_from` (dispensers.cpp) goes through them, `Game::dispense_one`
(dispense_items.cpp) has a case for each type, which uses the function that a hand's use of the item is made of:

| `dispense_behavior_type` | The jar's entries with it | Here |
|---|---|---|
| `shoot_projectile` | `default_projectile`, `thrown_potion`, `fire_charge`, `firework_rocket`, `wind_charge` | `Game::shoot_stack`: what an item flies as is `gen::dispense::kShots` (`projectiles.md`) |
| `empty_bucket`, `fill_bucket` | `filled_bucket`; `empty_bucket` | `empty_bucket`, `empty_snow_bucket`, `server/items/mob_buckets.cpp` for one with somebody in it; `pickup_block` |
| `fill_bottle`, `convert_to_mud` | `glass_bottle`; `potion` | `server/items/bottles.cpp` |
| `grow_plant`, `charge_respawn_anchor`, `transform_block` | `bone_meal`; `glowstone`; `honeycomb` | `grow_crop`, `grow_water_plant`; `charge_anchor`; `transform_by_nobody`, whichever `block_transformer` the row names |
| `ignite`, `spawn_tnt` | `flint_and_steel`; `tnt` | `dispense_light`: a sulfur cube with TNT in it (`SulfurCubeCode::light`), a fire, a candle or a campfire, TNT; `prime_tnt` |
| `shear`, `brush_armadillo` | `shears`; `brush` | `shear_hive`, `shear_somebody`; `brush_armadillo` |
| `equip`, `equip_chest`, `equip_sulfur_cube` | `equipment` and the two heads; `chest`; `default`, `tnt`, `glowstone`, `carved_pumpkin` | `dispense_equipment` (`server/mobs/pickup.cpp`); `dispense_chest`; `SulfurCubeCode::feed` |
| `spawn_golem_from_carved_pumpkin`, `spawn_wither_from_wither_skeleton_skull` | `carved_pumpkin`; `wither_skeleton_skull` | `dispense_golem_head`, `dispense_wither_head` (`server/blocks/golems.cpp`) |
| `spawn_mob` | `spawn_egg` | `Game::hatch` |
| `place_armor_stand`, `place_boat`, `place_minecart` | `armor_stand`; `boat`; `minecart` | `dispense_armor_stand`, `dispense_boat`, `dispense_minecart` |
| `place_block` | `shulker_box` | `dispense_block`: `Game::place_block` by nobody (below) |
| `insert_into_container`, `drop_item` | `dropper`; behind most others | `any_container_at`, `add_item_to_container`; `dispenser_spawn_item` |

- **A type does not ask whether its item is one that names it**: a pack may name any for anything. What is no bucket, no egg, no
  `ProjectileItem` fails there.
- **What is heard**: of one that is done the smoke (2000) and then a sound - level event 1000, but the behaviour's own of
  `shoot_projectile` (`sound`, else the dispenser's launch), `ignite` and `fill_bottle` -; of one that stops the others without having
  done anything (an anchor that is full) the smoke, then the click (1001); where none did anything the click, then the smoke.
  `insert_into_container` says nothing at all.
- **What is left of an item** - an empty bucket, a bottle - takes its slot where it was the last (`dispenser_remainder`), else goes
  beside it, or is thrown out.
- **Nobody places a block** (`DirectionalPlaceContext`): `pi` is `kNone` in `place_block` and in every `*_for_placement`. How whoever
  places looks, turns and sneaks, and what the hand holds, is asked by `placer_looks`, `placer_turn`, `placer_sneaks`,
  `placer_holds`, `nearest_looking_directions` - never of `ents_.yaw[pi]` or `players_[pi]` there. A new block class asks them so.
- **Its numbers are anybody's**: `offset` and `scale` any double. A shot that would leave from where `/summon` makes nobody, or where no
  chunk is, stays in the dispenser, with a click: a dispenser brings no chunk in. (Vanilla does not either, and keeps such a shot in a
  section by itself until somebody comes; here an entity is its chunk's.) `power` and `uncertainty` are up to 128 each, with which a
  rocket would look through millions of blocks a tick (it moves by `Entity.move`): over 131 072 it is not shot.
- **One purse for all the dispensers of a dimension**, as large as one player's: what makes somebody, or a block, of a stack copies its
  components, and nobody stands behind a dispenser who could pay (`Game::dispenser_may_use`). It is asked behind all that refuses for
  nothing - no water, no rail, a block in the way -, and whoever has paid is done or stops the others: one shot pays once, however many
  behaviours it lists. Over it the item stays, with a click, as it does where there is no room for another entity.

Who stands there, in the order they are asked, is `Game::living_in_block`. What is thrown out has no pickup delay. Compared by
`shot_probe -k dispense` (blocks) and `mob_probe -k pickup` (who stands there).

**Tests and probes.** Scenarios freeze the game and count ticks (`step_game`, `after`; run.py "redstone"). New
behaviour gets its steps in the section of `tools/vanilla/block_probe.py` it belongs to - `wire`, `diodes`,
`comparator`, `switches`, `detectors`, `pistons`, `pushed` (what pistons do to entities: compared by where each ends,
`follow="ends"`), `hoppers`, `rails`, `carts` (a detector rail, an activator rail and a hopper with a cart), `crafter` - and is compared before it is called
done (`compare.py block_probe -k wire -k pistons`): tick by tick, the same blocks on both servers, because the order
is by place. What is drawn (where a dropped item flies) is `chance=True`; what waits for the game's clock (a daylight
detector) is `about=`. A claim of speed is `tools/vanilla/redstone_perf.py`: the same contraptions on both servers
under `/tick sprint`, and the table in docs/architecture.md "Redstone" is its output.
