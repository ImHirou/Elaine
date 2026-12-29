# Plugins: the surface (proposed 2026-12-29; nothing of it is built)

*What* a plugin can ask, do and hear, and on which function of this server each of it lands. (What runs a module is `plugin-runtime.md`; how a call
and its data cross, and the words used here for it - *ask*, *tell*, *standing answer*, *delivery*, *thing*, *place* -, `plugin-border.md`; whose a
thing is that a plugin keeps, home, timers, coming and going, `plugin-life.md`.) The file decides:

- **Of everything that happens, which of the three it is**: an *ask* (before it is done, one at a time, and it may answer), a *tell* (a row, after),
  or both - and where in the code each stands.
- **What people run most never enters a module**: protection, spawn control, custom blocks made of note blocks are *standing answers*, over
  **areas** and **rights**.
- **One register says why a thing happens** (`Because`: what the game is at, who, from where). Without it no log, no protection, no anti-grief can
  be written; it is the first thing the server lacks, and some thirty lines set it.
- **A call lands on the one writer of its area** and on nothing beneath it: the tables name it, file and function.
- **Rights are data**: a named right is a bit of its player, not a question to a module. The server's own commands ask the same bits.
- **What one player alone sees is laid over what all share, behind it, never mixed into it**: the shared bytes stay shared.
- **Five wide doors** take what is rare (a command line, a tag, a raw packet, a data pack, a fact by name), and the catalogue is for what is not.
- What is left out is left out by name ("Left out"), and what the server itself lacks is listed in the order to build it ("What the server lacks").

## How the list was made

| Source (all read 2026-12-29) | Version | What was taken |
|---|---|---|
| `jd.papermc.io/paper/26.4.1/` (class hierarchy, class index, a page for each event) | paper-api 26.4.1.build.94-beta | 470 classes under `org.bukkit.event.Event`, 396 of them leaves, 251 `Cancellable` by themselves; what each hands over and what can be set on it; the methods of 105 interfaces |
| `hub.spigotmc.org/javadocs/spigot/` | Spigot-API 26.4.1-R0.1-SNAPSHOT | 285 event classes: 279 are Paper's too, six are its own |
| `io.papermc.paper.threadedregions.scheduler` in the first of these (Folia's own pages, `jd.papermc.io/folia/26.2/`, were opened and add no class to it that matters here) | | the four schedulers, as the precedent for worlds that share no thread |
| Downloads: `api.modrinth.com` (projects of type plugin), `hangar.papermc.io`, `api.spiget.org` | the day's | which plugins people run ("The measure") |
| This repository | `872923e0b` | every function named below was looked up; what was read closely and what only found is said in "Not looked at" |

No server's source was read. The API's two halves were gone through package by package; a class that is a base of others and is never called itself
is marked so in "Every event".

## How to read the tables

**An event** is written with a mark:

| Written | Is |
|---|---|
| `block_break?` | an **ask** that takes a "no" |
| `enters!` | an **ask that takes no "no"**: the thing happens whatever is said, and is asked because a handler has to act while it is still there, or may change a field of it |
| `block_changed=` | a **tell**: a row, handed over at the next of the two places of a loop (behind the packets; behind the block entities) |

An ask may have a tell of the same name beside it (`bell?` asks, `bell=` says that it rang); where the tell is wanted much more often than the ask
it has a name of its own (`player_move?`, `player_moved=`). **The rule by which this file made its choice**: what is only heard is a tell. It is an
ask that takes no "no" in three cases, and they are all there are: something goes with its state (`leaves!`, `chunk_goes!`, `entity_goes!`),
something has come and nothing may be done with it before (`enters!`, `chunk_new!`), a field may still be changed of what cannot be refused
(`cook_starts!`: how long it takes; `advanced!`: what is said of it).

In braces stands what it can be **filtered** by on the server's side.

**Where the hook stands**:

| Mark | Means |
|---|---|
| **P** | one place, there today: the test goes in front of what vanilla does there, and "no" leaves what vanilla leaves when its own condition fails |
| **P3** | so many places, a line each |
| **S** | the place is there, but one function decides and does: it has to be cut in two first |
| **N** | the server has nothing yet that it could stand at |
| **hot** | per packet, per entity, per block or per tick: as an ask never on without a filter; as a tell a row |

**A call** is `area.word` and names the function it binds to. Where `plugin-border.md` has specified one ("The calls this file names") it is that
one, and this file only says what it is for; the others have the form its table gives them. "door" behind it: it is better left to one of the five
wide doors.

- **Every call that takes a count or a box has a most of its own**, for nobody can end the server's code in its middle: 65 536 rows, 65 536 cells
  read and 32 768 set, as there; and here 4 096 looks in a `block.clip`, 128 blocks each; 54 slots a box, 15 lines a side; 65 536 blocks of an
  overlay a viewer; one `mob.path` as far as vanilla's own search goes; one chunk a `chunk.want`, and 64 at once of all that a plugin has made
  ahead. A search that vanilla lets run (`/locate`) is a worker's and is answered later.
- **Behind a call that reached into another dimension anything may have changed**: this game does what the others ask of it while it waits. There is
  one such call, `command.run` (and `command.go`) with a line whose selector has no place or that says `execute in`; all else that concerns another
  dimension is a loop later and waits for nothing.

## The shape

### Ask, tell, or neither

An *ask* stands where vanilla's own code decides, and "no" is that condition failing: what vanilla does then is known from the jar, and nothing is
undone behind it. A thing is asked once, however many follow of it: one `explode?` for a blast with the list of its blocks, not one for each. A
*tell* is for what happens by the hundred and is only watched: changed blocks, who comes into whose sight, what moved. What is told cannot be
answered; what of the same has to be answered is an ask, with a filter.

Bukkit has one form for all of it, and pays for it: `BlockPhysicsEvent`, `EntityMoveEvent`, `InventoryMoveItemEvent` are known by the servers they
slow down. Here the mark says what a thing costs. And **most plugins hear nothing hot at all**: of those in "The measure" the anti-cheats and the
custom blocks want every movement packet or every block update; the others want a step *into another block* or *into this area* - which is a filter
-, or always the same answer.

### Standing answers, over areas and rights

`event.say` (`plugin-border.md`, "Events") is an answer given in advance - a no, a yes, or a field with its value -; the server gives it by itself
and crosses no border, to everybody's doing but the plugin's own. It is what the most used plugins do for a living:

| What people install | Said once |
|---|---|
| Spawn protection, a region where nobody builds | `say(block_break, no, {area: lobby, unless: right "lobby.build"})`, and the same for `block_place`, `use_block`, `use_entity`, `hurt` |
| No creeper holes, no enderman griefing | `say(explode, no, {by: creeper})` - its blocks stay, whom it hurts it hurts -, `say(changes_block, no, {by: enderman})` |
| No mobs here, no phantoms | `say(spawn, no, {type: ..., area: ...})` - and it is asked before anything is made |
| No fire spread, no leaf decay, no ice | `say(block_burn, no)`, `say(block_spread, no, {of: fire})`, `say(block_fade, no, {of: leaves})` |
| Custom blocks made of note blocks, tripwire, mushroom blocks | `say(block_update, no, {of: note_block})`: their states stay what they were set to |
| Hoppers that do not reach into a shop | `say(hopper_move, no, {area: ...})` |

**An area** is a thing (`plugin-border.md`, "Things") of any number of boxes of one dimension: `area.new() -> area`, `area.add(area, boxes, n)`,
`area.cut(area, boxes, n)`, `area.at(x, y, z, out, cap) -> n`: which of this plugin's areas a place is in, `area.has(area, who) -> i32`. Ten
thousand claims are ten thousand boxes in one area or in ten thousand, as the plugin likes, and one subscription over them all: the server finds a
place's boxes by the chunk it is in (nearly every chunk has none, which is one load), never by walking a list. An area counts as it is at the moment
something happens, so a claim that is added counts at once.

**`unless` a right** is what makes a standing answer whole: who may, is a bit of the player ("Rights").

**Whose right it is**: of `who`, if that is a player; else of `behind` - who lit the TNT, who shot, whose wolf it is -; else nobody's, and then "no"
holds. So a builder's own TNT works in the builder's own region, and a creeper does not.

**A deed with several places** is held against an area by each of them, or a protection has holes. What *in part* and *whole* mean for a row and for
an answer is the filter's (`plugin-border.md`, "Filters"); which ask is which stands here:

| | Asks | Its places |
|---|---|---|
| **In part**: a "no" is for the places that lie in the area, or for those a handler names, and the rest is done | `explode?`, `structure_grow?`, `sponge?`; `shot_hits?` of a splash and a cloud | the blocks of the blast, of the tree and of bone meal, the cells of water; those who are reached, each where they stand |
| **Whole**: one place inside, and nothing of it is done | `piston?` | each block that moves, where it is and where it comes to; each that breaks; the piston |
| | `block_place?` | each block of it: a door's two, a bed's two |
| | `hopper_move?`, `dispense?`, `craft_by_block?` | both containers; the block itself and the one before it |
| | `portal_made?`, `golem_built?` | every block of the frame, of the pattern |
| **By the place it comes to**, and that alone | `block_flow?`, `block_spread?`, `block_ignite?`, `block_grow?`, `block_form?`, `block_fall?` (as it lands), `egg_moves?` | so water, fire and roots from outside stop at the line |
| | `teleport?`, `crosses?`, `spawn?`, `item_dropped?` | where somebody or something is to be |
| **By whom it is done to** | `hurt?`, `use_entity?`, `hurt_thing?`, `mount?`, `effect?` | where that one stands: who shoots into a region from outside is refused, too |
| **By its one place** | all others | the block; where who does it stands, where there is none |

A step over an area's edge is a filter of `player_move?` and `player_moved=` (*crosses*), told with which way.

### Why: `Because`

Every Bukkit event has a cause of its own making (`SpawnReason`, `DamageCause`, `IgniteCause`, `RemoveCause`, `TeleportCause`, ...: 42 enums of
causes and reasons in its event packages), and what has none - a block that merely changed - is guessed at by every logging plugin. Here there is
one register in each game, and every ask, and every tell whose row says so, carries it. How it lies in a row is `plugin-border.md`'s; what is in it:

| | |
|---|---|
| `what` | what the game is at: a packet, a command, a function, a block's tick, a random tick, a fluid, a block event, an entity, an explosion, a dispenser, a hopper, spawning, the weather, a portal, a raid, a chunk, a plugin, the hub |
| `detail` | which packet; which kind of blast (`Game::Blast`); which `SpawnReason`; which effect, which goal |
| `who` | at whose turn it happens: the player of the packet, the mob, the projectile; 0: nobody's |
| `behind` | who answers for that: the shooter (`Game::shot_owner`), who lit the TNT (`Game::tnt_owner`), whose wolf it is (`Game::owner_of`) |
| `from` | the block it came out of: the fluid that flows, the fire that spreads, the piston, the dispenser |
| `plugin` | whose call it was, where a plugin did it |

- **It is set where the game takes up something new, and put back behind it** (a scope): `Game::take_packet` (which has `set_acting` already: the
  precedent), `run_command` and `run_functions`, `tick_block`, `random_tick`, `tick_fluid`, `run_block_events`, each entity's turn in
  `tick_entities`, `explode`, `dispense`, `tick_hoppers`, `tick_spawning` and `tick_custom_spawners`, `tick_precipitation`, `thunder_hit`,
  `tick_raid`, `handle_portals`, `tick_effects`, `live_run`, a delivery to a module. Some thirty places; none of the some 440 places in
  `src/server/` that set or break a block is touched.
- **What follows inside keeps the first**: the neighbours of a block that a player broke are told within that packet (`Game::run_updates`), so the
  torch that falls off has the player's name on it. (A log for Bukkit has to work that out of the blocks around.)
- **What follows later has the later cause**: the water that runs in five ticks on is a fluid, `from` its source. Who poured that is in the log of
  whoever keeps one.
- With no plugin that hears anything it is not written: one test at each of the thirty.

### Who hears it

A thing with a place is heard by the instance of the game it happens in. What happens to the server and to no dimension - a login, a question of the
server list, a ban, a profile - is **home's**, or for a login the plugin's own thread's (`plugin-life.md`, "Home", "Who comes in"; what each of them
needs: section 12). What everyone hears in every dimension (chat, who came and went) is *asked* once, in the game of whoever did it, and *told* in
the others to who subscribed for elsewhere as well.

What a handler may do in the middle of what goes by the *place* of the ask: `plugin-border.md`, "What a handler may do, and where". Which place that
is of each ask here: below, "How a row here is read as a row of the interface's table".

### Five wide doors

| Door | What goes through | Binds to |
|---|---|---|
| **A command line** | anything that is asked seldom and that a command does: `/place`, `/locate`, `/spreadplayers`, `/loot`, `/worldborder`, another plugin's command | `command.run(source, line)`: `Game::run_command`; what was said, `command.said`. Up to level 2 by any plugin, for its calls can do all that those commands do; levels 3 and 4 by grant (`plugin-life.md`) |
| **A tag** | every field of an entity, a block entity, a storage, a stack that has no call of its own | `data.read`, `data.number`, `data.merge`, `data.set`, `data.remove`: `Game::DataAccess` (`server/commands/data_access.hpp`), as `/data` does, with its refusals; a stack's by `item.part` and `item.with` |
| **A packet** | what a client can be shown that vanilla never shows; what it says that nobody reads | section 15 |
| **A data pack** | recipes, loot tables, advancements, enchantments, damage types, dimensions, biomes, structures, dialogs, chat types, paintings, songs, trims, tags - all kinds of `server/packs/kinds.cpp` | the plugin's own. A plugin is a `.wasm`, and that has no pack; one that brings more than its code is an archive, and the pack is in it (`plugin-life.md`, "What a plugin is on the disk"): `packs::Repository` gains a source beside `kBuiltIn`, `kFeature`, `kWorld` |
| **A fact by name** | what the jar says of a block, an item, a type of entity, an effect: hardness, light, sounds, size, food, burn time | the generated tables, read-only: one call `name.fact(kind, number, field) -> f64` in the place of some four hundred getters of `Material`, `BlockType`, `ItemType`, `EntityType`; which tags hold it is `name.set` |

**The rule for which door**: what is done more than once a second for each player, or in answer to an ask, has a call. The rest has a door until
somebody shows that it is asked for often.

### How a row here is read as a row of the interface's table

`plugin-border.md` ("One table") has a row for each call and each event, with columns that this file does not write out four hundred times. They
follow by rule from what is written here, and where they do not it says so:

| Its column | From here |
|---|---|
| ask or tell; whether a "no" is taken | the mark: `?`, `!`, `=` |
| `stands` | "Where it stands": the function. The method of vanilla's is in the comment over that function, and whoever enters the row copies it from the jar |
| `place` | **a tell, a button, a dialog's answer, a command: open**; and so are the asks that come by mail, in whose middle nothing is: `login?`, `configures?`, `ping?`. **Every other ask: in a deed.** *Shut* are six: `packet_made?`; `result?`, `enchants?` as offers are made (a menu does not reach for the game: `MenuWorld` asks); `chunk_goes!`, `entity_goes!` (they are being written: what is theirs may be written by `data.*` until the handler returns, and nothing else); `hears?` |
| what is in hand | by what it is about, below: so that the usual handler makes no call |
| `changes(...)` | "An answer may change" |
| the filter | what stands in braces: *of*, *type*, *item*, *effect*, *event*, *kind of hit* are all its `of`, by what the event is named for; *by*: the types of who does it, or who stands behind; *area*: by the places of the table above; *crosses*: its *over the edge*; *another block*; *who*: whoever does it, or - where nobody does - whom it is about; *kind* is a mob kind of a plugin's (section 4), and a handler's to look at |
| begins with a "no" | where vanilla itself refuses and a plugin may allow, eight: `block_place?` where somebody stands or it cannot stay, `use_block?` of what is locked, `attack?` of a mace that has not fallen far enough (`can_smash`), `targets?` of an enderman nobody looks at, `sleeps?` with its reason, `move_failed?`, `command?` of a line that is none, `login?` where the door says no (banned, not on the list, full) |
| can wait, and for how long | five, the first three by `plugin-life.md`: `login?` ten seconds for all who hear it, and never past `login-timeout`; `configures?` ten to say what is wanted, and the player `login-timeout` for each thing they are asked; `ping?` one; `chat?` ten; `suggests?` two (the client waits for nothing meanwhile) |
| which calls raise it | **a call raises no ask of the deed that it is itself** - `block.set` breaks nothing, `item.with` crafts nothing - **and every ask of what follows from it**: the sand that falls of it, whom the blast hurts. Those that do something *in somebody's name*, or to somebody, raise what that raises: `player.break` (`block_break?`), `player.place` (`block_place?`), `player.attack` (`attack?`), `player.use`; `entity.put` and `entity.send` (`teleport?`, `crosses?`), `entity.spawn` (`spawn?`), `entity.ride` (`mount?`), `life.hurt` (`hurt?`, `loses_health?`, `dies?`), `life.give_effect` (`effect?`), `mob.target` (`targets?`), `player.mode` (`mode?`), `player.kick` (`kick?`) |
| what the server holds there | nothing but handles, as the four rules there ask; where a place has a **list** in hand it is moved out of its member for as long (`blown_`, `mined_`, `item_scratch_`, `lf.trace`, the piston's `Resolver`) and handed over as rows. What a deed is made *of* - the blocks of a blast, of a tree - comes back with a word for each, whether it stays, and never longer. What *comes of* one may be another list: the stacks of `block_drop?`, `death_drops?`, `loot?`, who reads a line of `chat?` |
| `costs` | **hot** or not; the deed's own cost is what is told of it in `docs/architecture.md` |
| `needs` (a call) | what sets, makes or removes: *a deed*. What reads: *shut*. A call that is a line or somebody's doing (`command.run`, `player.break`, `player.use`), that opens a screen, or that sends somebody to another dimension: *open* - in a deed it answers `kLater` |
| `may_say` | by its parameters: a handle `kGone`, `kElsewhere`; a place `kNotThere`; a number `kNoSuch`; a deed that is asked about `kRefused`; what "Five wide doors" and `plugin-life.md` keep for grants `kNotAllowed` |

**What is in hand** - every ask, and every tell that is a deed, has `Because` beside it:

| An event about | Has |
|---|---|
| a player's doing (`who` is a player) | `who`, `seat`, `mode`; the hand, the stack in it (`item`, `parts`) |
| a block | `at`, `state`, `block`; of a change what it was and what it is; the face and where on it that was clicked |
| an entity | its handle, `type`, where it is (three `f64`); of two of them both |
| a hit | whom, by whom, with what (`direct`), the kind of hit, the amount, whether it was critical |
| a stack | its three numbers, which slot of what |
| a death | that of a hit; the points; how many stacks fall |
| a text (chat, a sign, a name) | the words; whether there is more to it than words (then a call has the component) |
| a chunk | `cx`, `cz`; whether it is new |
| who logs in | the name, the UUID, the host that was typed; whether the door says no, and which; the address by grant |

An experience, a price, a name with its colours, what somebody else is wearing are *not*: they are worked out by a call, or written over a "-1: as
ever".

## 1. Blocks

*Bukkit*: `Block`, `BlockState` (a snapshot that is written back), `BlockData`, 46 events and Paper's 19. *Here*: `status.md`, "Blocks", "Block
updates"; every change goes through `Game::set_block` (`server/blocks/block_updates.cpp`) - it is the only caller of `world_.set_block` in the game
-, and what breaks by itself through `Game::break_block`.

| Call | What | Binds to |
|---|---|---|
| `block.get`, `block.read`; `block.set`, `block.set_many`, `block.fill`, `block.write`; `block.value`, `block.with` | one state, a box of states, biomes or light as cells; one block, a list, a box, a schematic; the properties of a state | specified in `plugin-border.md` ("Blocks", "Writing many", "Names and numbers"): `Game::set_block` for each |
| `block.break(x, y, z, drops)`; `player.break(who, x, y, z)` | as if it broke by itself; as if that player had mined it, tool, wear and all | `Game::break_block`; `Game::destroy_block(pi, pos)` (`server/blocks/mining.cpp`) |
| `block.place(x, y, z, face, stack)`, `player.place(who, ...)` | everything a hand does: orientation, halves, what the stack carries; by nobody, by somebody | `Game::place_block` (`server/blocks/block_actions.cpp`), which takes nobody already, for dispensers |
| `block.can_stay(state, x, y, z)`, `block.gives_way`, `block.free_for` | may it be there; is it replaced; does somebody stand there | `can_survive`, `can_be_replaced`, `obstructed` |
| `block.drops(x, y, z, tool, by, out)` | the stacks it would give | `Game::block_drops` (`server/items/loot.cpp`) |
| `block.tick_in(x, y, z, ticks)`, `block.random_tick`, `block.tell_neighbours` | | `schedule_tick`, `random_tick`, `update_neighbors_at` |
| `block.signal(x, y, z, face)`, `block.powered` | | `get_signal`, `best_neighbour_signal` (`server/redstone/signals.cpp`) |
| `block.set_biomes(box, biome)` | | `Dimension::refill_biomes`, `resend_biomes` |
| `block.clip(looks, n, out)` | many looks in one call: what each meets of blocks, of fluids, of entities | `world::clip` (`world/collide.cpp`), `entities_along` |
| `block.shape(state, x, y, z, out)`, `block.free(box)` | the boxes that are in the way there, as an anti-cheat and a path want it | the collision boxes (`world/collide.cpp`), `Game::no_collision` |
| `block.grow(feature or tree, x, y, z)`, `block.meal` | | `Game::grow_feature`, `grow_crop` |
| `block.cracks(x, y, z, stage, by)`, `block.lid(x, y, z, open)` | cracks nobody makes; a chest that stands open | `destroy_block_progress`; `block_event` |

**A deed of many blocks tells of itself once** (`plugin-border.md`, "Tells"): a `/fill`, a `block.write`, a blast is one row of `blocks_changed=`
with its box, how many, and `Because` - not a row a block. A log that is to put things back needs one thing more, and has it if it subscribes *in
full* (`event.on`, flag 8): **what stood there**, as cells of that box, the border's own layout, with "nothing" where nothing was changed - so
`block.write` of them is the way back. 32 768 blocks are some 33 KB so, and would be two megabytes in rows. What the blocks set off around them, and
every block that changes by itself, is a `block_changed=` each.

**Asks and tells, of blocks.** `{area, of: a set of blocks, by}` filter all of them.

| Event | Bukkit's | Where it stands | Mark | An answer may change |
|---|---|---|---|---|
| `block_break?` | BlockBreakEvent | `Game::destroy_block`, behind `action_restricted`, ahead of `player_will_destroy`; its client is told the block again by `destroy_and_ack` | P | `drops` (none, a list), `experience` |
| `block_broken=`, `block_drop?` | BlockDropItemEvent | ...at the end of `player_destroy`, and in it ahead of the first stack that falls (`mined_` is the list) | P2 | the stacks |
| `block_dig?` | BlockDamageEvent, BlockDamageAbortEvent, BlockBreakProgressUpdateEvent | `Game::handle_block_break_action`, at `kStartDestroyBlock`; a tell `block_dig=` in `abort_destroy_block` and, hot, `increment_destroy_progress` | P | `at_once` |
| `block_place?` | BlockPlaceEvent, BlockMultiPlaceEvent, BlockCanBuildEvent | `Game::place_block`, behind `can_survive` and `obstructed`, **ahead of** `set_block`: nothing has to be taken back, as Bukkit does. Where vanilla would refuse because somebody stands there or it cannot stay it begins with a no. How many blocks it is (a door's two, a bed's) is said | P | `state` |
| `use_block?` | PlayerInteractEvent (a block) and its kin: PlayerHarvestBlock, PlayerShearBlock, PlayerFlowerPotManipulate, PlayerInsertLecternBook, PlayerTakeLecternBook, PlayerOpenSign, CompostItem, BlockLockCheck | `Game::on_use_item_on`, ahead of `use_block`: two answers, for the block and for the stack in the hand, as Bukkit's `useInteractedBlock` and `useItemInHand` | P | either of the two |
| `hit_block?` | PlayerInteractEvent (LEFT_CLICK_BLOCK) | the first lines of `handle_block_break_action` | P | |
| `step_on_block?` | EntityInteractEvent, PlayerInteractEvent (PHYSICAL), EntityInsideBlockEvent | `plate_check_pressed`, `trample`, `trample_egg`, `sensor_stepped_on`, `dripleaf_entity_inside`, `tripwire_set_pressed`; all else that a block does to who is in it: `Game::entity_inside` | P7, hot | |
| `block_update?` | BlockPhysicsEvent | `Game::run_next` (`neighborChanged`, `updateShape`): **a standing answer, or a handler for a few blocks of one's own** | P, hot | |
| `block_changed=`, `blocks_changed=` | (none: every logger's wish) | `Game::set_block`, behind `world_.set_block`: place, what was, what is, `Because` - whatever changed it; the second where a deed of many ends (above) | P, hot | |
| `block_flow?` | BlockFromToEvent, FluidLevelChangeEvent | `Game::spread_to` (`server/blocks/fluids.cpp`), first line; `tick_fluid` for one that dries | P2, hot | |
| `block_burn?` | BlockBurnEvent | `Game::fire_check_burn_out`, behind the odds | P | |
| `block_ignite?` | BlockIgniteEvent | where a fire is set: `tick_fire`, `lava_random_tick`, `use_lighter`, `dispense_light`, `explosion_fire`, `bolt_lights`, `fireball_hit_block`, `light_nether_portal`'s caller | P7 | |
| `block_spread?` | BlockSpreadEvent, SculkBloomEvent | `tick_spreading`, `tick_mushroom`, `tick_vine`, `tick_budding_amethyst`, `add_sculk_cursors`, `grow_speleothem` | P6 | `state` |
| `block_grow?` | BlockGrowEvent | one line in front of the `set_block` of each grower: `tick_crop`, `tick_stem`, `grow_pitcher_crop`, `tick_column`, `grow_bamboo`, `tick_chorus_flower`, `tick_grower`, `tick_egg`, `tick_turtle_egg`: better **one helper they all call** (`grows(pos, state)`), which there is not | S | `state` |
| `structure_grow?` | StructureGrowEvent, BlockFertilizeEvent | trees, huge mushrooms, all that bone meal makes: `Game::live_end`, where every block of it lies in a list (`lf.trace`) before the first is set: the list is what is handed over | P | the list, less some |
| `block_form?` | BlockFormEvent, EntityBlockFormEvent, MoistureChangeEvent, CauldronLevelChangeEvent | `precipitate`, `liquid_changed` (stone, obsidian, basalt), `lay_disk` (frost walker), `snow_golem_step`, `tick_farmland`, the seven writers of a cauldron's level | S (12 places, one helper) | `state` |
| `block_fade?` | BlockFadeEvent, LeavesDecayEvent | `melt_ice`, `slightly_melt`, `tick_snow_layer`, `tick_coral`, `turn_to_base_block`, `tick_tree` (leaves), a fire that goes out | S (8 places, the same helper) | |
| `block_fall?` | EntityChangeBlockEvent (a falling block) | `Game::fall` (`server/blocks/falling.cpp`) as it goes, `tick_falling` as it lands | P2 | |
| `piston?` | BlockPistonExtendEvent, BlockPistonRetractEvent, BlockBreakBlockEvent | `Game::piston_move_blocks`, behind `resolver.resolve()`: the list of what moves and what breaks is there. "No" is what an immovable block does | P | |
| `explosion_starts?`, `explode?` | ExplosionPrimeEvent; EntityExplodeEvent, BlockExplodeEvent | `Game::explode`: ahead of `blast_positions`, and behind the shuffle, where `blown_` is the list | P2 | `radius`, `fire`; the list of blocks, whether they drop, whom it hurts |
| `tnt?` | TNTPrimeEvent | `Game::prime_tnt` (`server/entities/explosion.cpp`), by whom, why | P | `fuse` |
| `signal?` | BlockRedstoneEvent | dust alone: `wire_update_power`; levers and buttons are `use_block?`, a plate is `step_on_block?`; the diodes are `block_update?` | P, hot | `power` (of dust) |
| `dispense?` | BlockPreDispenseEvent, BlockDispenseEvent, BlockDispenseArmorEvent, BlockShearEntityEvent, BlockFailedDispenseEvent | `Game::dispense_from` behind the draw of the slot; `dispense` ahead of the behaviour; `dispense=` behind it | P2 | the stack, how it flies |
| `craft_by_block?` | CrafterCraftEvent | `Game::crafter_dispense` | P | the result |
| `hopper_move?` | InventoryMoveItemEvent, InventoryPickupItemEvent, PrepareHopperTransferEvent, HopperInventorySearchEvent | `hopper_try_move`, `hopper_suck`, `hopper_take_item_entity`, `hopper_eject`, and a dropper's `dispenser_insert` | P5, hot | which slots, the stack |
| `cook?`, `fuel?`, `cook_starts!` | BlockCookEvent, FurnaceSmeltEvent, FurnaceBurnEvent, FurnaceStartSmeltEvent, CampfireStartEvent, BrewEvent, BrewingStandFuelEvent, BrewingStartEvent | `tick_campfire`, `use_campfire`, `tick_brewing_stand`, `brew`; a furnace's is `Furnace::tick` (`block_entity.hpp`), which knows no game and asks it for the fuel by a function already: it asks for the rest the same way | P4, S | the result; how long |
| `bell?`, `bell=`, `note?`, `jukebox_next?`, `beacon_gives?`, `beacon=` | BellRingEvent; BellResonateEvent (a tell); NotePlayEvent; JukeboxPlaylistAdvanceEvent; BeaconEffectEvent; BeaconActivatedEvent, BeaconDeactivatedEvent (tells) | `ring_bell`, `bell_rings`; `play_note`; `jukebox_advance`; `beacon_effects`, `beacon_levels` | P5 | the note; the effect |
| `sign_written?` | SignChangeEvent, UncheckedSignChangeEvent | `Game::on_sign_update` (`server/blocks/signs.cpp`) | P | the lines, as texts |
| `portal_made?` | PortalCreateEvent | `light_nether_portal` (a frame), `create_portal` (`server/portals.cpp`: the far side), `create_end_platform` | P3 | |
| `sponge?`, `brush?`, `hears?`, `egg_moves?`, `vault?`, `golem_built?` | SpongeAbsorbEvent, BlockBrushEvent (Spigot), BlockReceiveGameEvent, BlockFromToEvent (an egg), VaultChangeState / VaultDisplayItem, EntityConstructEvent | `remove_water_around`; `brush_block`; `sensor_receives`; `teleport_dragon_egg`; `vault_set_state`, `vault_cycle`; `try_spawn_golem`, `try_spawn_wither` | P1 each | |

*What is worth making first*: `grows(pos, state)`, `forms(pos, state)` and `fades(pos)`, three helpers in `block_updates.cpp` through which the
thirty-odd places of growing, forming and going pass on their way to `set_block`. They are asks with one place each from then on, and cost one test.

## 2. Entities

*Bukkit*: `Entity` (124 methods), `LivingEntity` (106), `RegionAccessor.spawn`, 76 events and Paper's 65. *Here*: one table, `entity::Store`;
whoever makes one goes through `tracker_.spawn` - in fifteen places, one a family -, whoever takes one away through `Game::remove_entity`. A handle
is good in its dimension only (`docs/plugins.md`).

| Call | What | Binds to |
|---|---|---|
| `entity.read`, `entity.look`, `entity.health`; `entity.put`, `entity.push` | who is about, and how, by columns; one of them; places and velocities of many | specified in `plugin-border.md` ("Reading many", "Writing many"); `entity.put` is `Game::teleport` a row, `entity.push` `Game::push`, and for a player `put_down`, whose client is told |
| `entity.find(uuid_hi, uuid_lo)`; items on the ground, what flies | by UUID; two sets of types more for `entity.read` | `Game::entity_with`; `item_grid_`, `shots_near` |
| `entity.spawn(type, at, turn, tag, how, why)` | what `/summon` makes; `how`: *finished as a mob that comes by itself* or not; of a kind (section 4); **`unkept`**, not written with its chunk: new, one flag that `write_entities` asks, and it goes with the plugin | `Game::summon(..., tag, ...)`, `summon_with_riders`; `Game::spawn_type(type, at, SpawnReason)` |
| `entity.remove(who)`, `entity.kill(who)` | gone without a word; dead | `Game::remove_entity`; `Game::kill` |
| `entity.send(who, dimension, at, turn)` | into another dimension, when the loop ends; the handle is nobody's then | `teleport_across`, `cross_entity` (`server/travel.cpp`, `portals.cpp`) |
| `entity.face(who, at)`, `entity.turn(who, yaw, pitch)` | | `look_at`, `force_set_rotation` |
| `entity.ride(who, on)`, `entity.get_off`, `entity.riders`; `entity.lead(who, by)`, `entity.unlead` | | `start_riding`, `stop_riding`, `eject_passengers` (`server/riding.cpp`); `lead_to`, `let_go` (`leashes.cpp`) |
| `entity.set(who, what, value)`: glows, silent, no gravity, invulnerable, unseen, burns, frozen, a pose; `entity.name(who, text, shown)`; `entity.mark(who, word, on)` for a scoreboard tag | | the setters of `entity::Store` over `Cold`; `ignite`; `Game::set_no_gravity` |
| `item.slots` over what it wears; `entity.wear(who, slot, stack, heard)` | | `Game::equipment`; `equip_in_world` (heard), `set_mob_item` (not) |
| what a plugin keeps with it | Bukkit's `PersistentDataContainer`: there, kept with its chunk, carried across | `data.read`, `data.set` below the plugin's own id (`plugin-life.md`, "A thing's"): `Cold::data` |
| `entity.drop(stack, at, v, wait, for whom)`, `entity.shoot(type, by, stack, way, speed, spread)`, `entity.orbs(at, points)`, `entity.fall(state, at)`, `entity.cloud(...)`, `world.lightning(at, by, seen only)`, `world.explode(at, power, how)` | | `spawn_item`; `shoot_from`, `shoot_towards` (all end in `add_shot`); `award_experience`; `add_falling`; `spawn_cloud`; `strike_lightning`; `explode` with a `Blast` |
| `entity.swing`, `entity.play(who, event)`, `entity.become(who, type)` | | `Game::swing`; `entity_event`, `animate`; `convert_mob` |
| `display.pose(rows, n)` | a hundred bones of a model turned in one call: rows of a handle, a shift, a scale, two turns, over how many ticks | the setter of a display's values (section 14; `Store::set_shown`) |
| the rest: an armor stand's pose, a frame's stack, a display's text, a villager's trades | door | `data.merge` |

| Event | Bukkit's | Where it stands | Mark | An answer may change |
|---|---|---|---|---|
| `spawn?` | CreatureSpawnEvent, EntitySpawnEvent, ItemSpawnEvent, ProjectileLaunchEvent, VehicleCreateEvent, PreCreatureSpawnEvent, SpawnerSpawnEvent, TrialSpawnerSpawnEvent, PreSpawnerSpawnEvent, PhantomPreSpawnEvent, EntityPlaceEvent, HangingPlaceEvent, PlayerLaunchProjectileEvent, ShulkerDuplicateEvent, EntityConstructEvent | **ahead of the making**: `check_spawn_rules` for what comes by itself (`tick_spawning`: nothing is made yet, so a "no" costs what a failed place costs), `make_spawned`, `trial_spawn_mob`, `try_spawn_mob`, `spawn_type`, `summon`, `add_item`, `add_shot`, the four that a hand puts down (`place_armor_stand`, `use_boat`, `use_minecart_on`, `hang_item`) | S: fifteen makers; **one function in front of `tracker_.spawn`** that takes the type, the place and `SpawnReason` | `type` no; its tag |
| `spawned=`, `gone=` | EntityAddToWorldEvent, EntityRemoveFromWorldEvent, EntityRemoveEvent, EntitiesLoadEvent, EntitiesUnloadEvent | ...behind it; `Game::remove_entity` and a chunk's going (`take_group`) | P2, hot | each with why: made, came with its chunk, came from another dimension; killed, despawned, left with its chunk |
| `entity_goes!` | (ChunkUnloadEvent, there; EntitiesUnloadEvent) | ahead of `write_group`, of one that leaves with its chunk or for another dimension: who keeps something of it in memory writes it into its `data` now. `{type, kind}` | P, hot | |
| `moved=` | EntityMoveEvent, VehicleMoveEvent, VehicleUpdateEvent | `Game::store_motion`: `{another block, crosses an area's edge, type}` | P, hot | |
| `teleport?` | EntityTeleportEvent, EntityPortalEvent, EntityPortalReadyEvent, EntityPortalExitEvent, EntityTeleportEndGatewayEvent, EntityPortalEnterEvent, EndermanEscapeEvent | `Game::teleport` for commands and calls; `random_teleport`, `shulker_teleport`, `teleport_to_owner`; portals: `set_inside_portal` (it stands in one), `go_through_portal`, `go_through_gateway` (it goes) | P6 | where to; whether a portal is built |
| `use_entity?` | PlayerInteractEntityEvent, PlayerInteractAtEntityEvent, PlayerArmorStandManipulateEvent, PlayerItemFrameChangeEvent, PlayerShearEntityEvent, PlayerLeashEntityEvent, PlayerUnleashEntityEvent, PlayerNameEntityEvent, PlayerBucketEntityEvent, SheepDyeWoolEvent, EntityDyeEvent, SulfurCubeSwallowItemEvent, PlayerToggleEntityAgeLockEvent | `Game::on_interact`, behind the reach, ahead of `interact_on`; what it comes to - shear, dye, name, lead, bucket - is told as `entity_used=` with the deed | P | |
| `mount?`, `get_off?` | EntityMountEvent, EntityDismountEvent, VehicleEnterEvent, VehicleExitEvent | `start_riding`; `stop_riding` where who rides wants to (not where the seat goes) | P2 | |
| `lead?`, `lead_ends?` | PlayerLeashEntityEvent; EntityUnleashEvent, PlayerUnleashEntityEvent | `lead_to`; `let_go` (`leashes.cpp`: the one way off a lead), `lead_snaps` | P3 | whether the lead drops |
| `hurt_thing?` | VehicleDamageEvent, VehicleDestroyEvent, HangingBreakEvent, HangingBreakByEntityEvent, EntityBreakEvent, EntityBreakByEntityEvent | `hurt_vehicle`, `destroy_vehicle`; `hung_goes`, `take_down` | P4 | |
| `item_gone?`, `items_merge?`, `item_taken?` | ItemDespawnEvent; ItemMergeEvent, ExperienceOrbMergeEvent; EntityPickupItemEvent, PlayerAttemptPickupItemEvent, PlayerPickupArrowEvent, PlayerPickupExperienceEvent | where `tick_item` asks `item_expires`; `merge_item`, `merge_into_orb`; `pick_up_items`, `pick_up_arrows`, `pick_up_orbs`, `mob_picks_up` | P7, hot: `{item, who}`, a standing answer | |
| `item_dropped?` | PlayerDropItemEvent, EntityDropItemEvent | `Game::drop` (a player's), `spawn_at_location` | P2 | the stack, how it flies |
| `shot_hits?` | ProjectileHitEvent, ProjectileCollideEvent, TargetHitEvent, ExpBottleEvent, PlayerEggThrowEvent, ThrownEggHatchEvent, PotionSplashEvent, LingeringPotionSplashEvent, WaterBottleSplashEvent, EnderDragonFireballHitEvent, FireworkExplodeEvent, AreaEffectCloudApplyEvent | `shot_hit_entity`, `shot_hit_block` ahead of what it does; then what comes of it: `experience_bottle_hit`, `egg_hit`, `splash_effects`, `lingering_cloud`, `explode_rocket`, `tick_cloud` | P2 and P6 | flies on; points; how many hatch; whom a splash reaches, how much |
| `fishing?` | PlayerFishEvent, FishHookStateChangeEvent | `use_fishing_rod`, `tick_fishing_hook`, `draw_in_hook` | P3 | what is caught, the points |
| `becomes?` | EntityTransformEvent, EntityZapEvent, PigZapEvent | `Game::convert_mob`; a slime's parts, a mooshroom shorn, a tadpole grown are makers of their own | P4 | |
| `sees=` | PlayerTrackEntityEvent, PlayerUntrackEntityEvent | `entity::Tracker::pair`, `unpair` (`Tracker::sightings` has the rows for the types that ask). To hold one out of sight is `view.hide`, and no answer | P, hot | |
| `pushes?`, `bumps=` | EntityCollideWithEntityEvent, VehicleEntityCollisionEvent; VehicleBlockCollisionEvent | `push_entities`, `cart_pushed`, `boat_pushed`: **a standing answer alone** (`{type, area}`, and the teams' collision rule); a boat or a cart against a block: `phys`' answer to `tick_boat`, `tick_minecart` | P5, hot | |

## 3. Life: hits, death, effects, attributes, food, experience

*Here*: each has one writer, which its file in `docs/conventions/` names: `Game::hurt` (`damage.md`), `heal`, `set_health`; `add_effect` /
`remove_effect` (`effects.md`); `change_attribute` (`attributes.md`); `cause_exhaustion` and the bite (`hunger.md`); `give_experience_points` and
its three kin (`experience.md`).

| Call | Binds to |
|---|---|
| `life.hurt(who, amount, type, by, with, from)`, `life.heal(who, amount)`, `life.set_health`, `life.set_absorption` | `Game::hurt` with an `entity::DamageSource` - a data pack's damage type by its number -; `heal`, `set_health`, `set_absorption` |
| `life.give_effect(who, effect, ticks, level, shown, by)`, `life.take_effect`, `life.effects(who) -> rows` | `Game::add_effect`, `remove_effect`, `remove_all_effects`; `ents_.effects` |
| `life.attribute(who, a)`, `life.set_base`, `life.modify(who, a, id, amount, how, kept)`, `life.unmodify` | `ents_.attrs.value`; `Game::change_attribute`, which tells who has to know. (Refused as in a tag: a `scale` other than 1, until entities have sizes) |
| `life.throw_back(who, power, way)`, `life.burn(who, seconds)`, `life.freeze(who, ticks)`, `life.breath(who)` | `knockback`; `ignite`; `freeze_for_ticks`; `Cold::air` |
| `player.food(who)`, `player.feed(who, food, saturation)`, `player.tire(who, amount)` | `Player::food`; `cause_exhaustion` |
| `player.points(who, how, amount)`: given, taken, set; points or levels | the four of `server/entities/experience.cpp` |
| `player.cool(who, group or item, ticks)`, `player.cooling(who, group)` | `add_cooldown`, `on_cooldown` |
| `life.attack(by, whom)` | `Game::attack` for a player, `mob_attack` for a mob |

| Event | Bukkit's | Where it stands | Mark | An answer may change |
|---|---|---|---|---|
| `attack?` | PrePlayerAttackEntityEvent, EntityAttemptSmashAttackEvent, EntityAttemptSpinAttackEvent, PlayerAttackEntityCooldownResetEvent, EntityLungeEvent | `Game::on_attack` behind its checks; `can_smash`; `spin_interaction`; `post_piercing_attack` | P4 | |
| `hurt?` | EntityDamageEvent, ...ByEntityEvent, ...ByBlockEvent, EntityDamageItem (below) | `Game::hurt_living`, behind everything that spares - who is invulnerable, the rules, the difficulty, fire resistance -, ahead of "noActionTime = 0": **the hit as it was dealt** | P | `amount` |
| `loses_health?` | (`getFinalDamage`) | `Game::actually_hurt`, behind armor, enchantments and absorption, ahead of `set_health`: **the hit as it is felt**. Two events, for Bukkit's one gives both by working out armor twice | P | `amount` |
| `was_hurt=` | (none: MONITOR) | the end of `hurt_living` | P, hot in a farm | |
| `dies?` | EntityDeathEvent (cancelled), EntityResurrectEvent | `hurt_living`, between "is it dead" and `death_protection`: "no" is a totem that nobody sees: it has the health that is answered | P | `health` |
| `death_drops?` | EntityDeathEvent, PlayerDeathEvent | `Game::die` ahead of `drop_death_loot`; `player_dies` ahead of `drop_all` | S: the stacks are made one by one; the evaluator fills a list first | the stacks, the points, `keep` (per player: `keep_inventory_` is asked here and in `respawn`: a bit of the player beside the rule), the message, heard or not |
| `died=` | | the end of both | P | |
| `heals?` | EntityRegainHealthEvent | `Game::heal`: takes no reason today; each caller says one | P | `amount` |
| `effect?` | EntityPotionEffectEvent, BeaconEffectEvent, EntityEffectTickEvent, ElderGuardianAppearanceEvent | `add_effect`; `remove_effect`, `remove_all_effects`; one that is over: `tick_effects`; its tick: `apply_effect_tick` (hot) | P5 | the effect |
| `burns?` | EntityCombustEvent, ...ByBlock, ...ByEntity | `Game::ignite`; what `phys` set alight: `took_fire` | P2 | seconds |
| `thrown_back?` | EntityKnockbackEvent, EntityKnockbackByEntity (two of each name), EntityPushedByEntityAttackEvent, PlayerVelocityEvent | `Game::knockback`; `push` of a blast; what a player is told of its own velocity: where `flag::kSyncVelocity` is read | P3 | the vector |
| `lands?`, `glides?`, `swims?`, `poses=`, `air?`, `jumps?` | EntityLandEvent; EntityToggleGlideEvent, EntityToggleSwimEvent; EntityPoseChangeEvent; EntityAirChangeEvent; EntityJumpEvent | `fall_on`; `on_player_command`, `update_swimming`; `Store::set_pose`; `breathe` (hot); a jump of a mob: `ai::JumpControl` | P6 | fall; air |
| `eats?` | PlayerItemConsumeEvent, FoodLevelChangeEvent, EntityExhaustionEvent | `complete_using`, ahead of `consume_it`; `tick_food` (it goes down), `eat_cake`; `cause_exhaustion` (hot: a standing no - nobody tires -, or the amount) | P4 | the stack, what is left of it; points |
| `points?`, `level=` | PlayerExpChangeEvent, PlayerLevelChangeEvent, PlayerExpCooldownChangeEvent, PlayerItemMendEvent, BlockExpEvent | `give_experience_points`, `repair_player_items`; `level=` behind that and `give_experience_levels`, where the level is another | P3 | amount |
| `wears?`, `broke=` | PlayerItemDamageEvent, EntityDamageItemEvent, PlayerItemBreakEvent, AnvilDamagedEvent, PlayerShieldDisableEvent | `hurt_and_break` / `wear_stack`; `item_broke`; `anvil_taken`; where `disables_blocking` is acted on | P4 | how much |
| `worn_changed=` | EntityEquipmentChangedEvent, PlayerArmorChangeEvent, PlayerItemHeldEvent (told) | `Game::equipment_changed` | P | |

## 4. Mobs: minds, spawning, breeding, trade, raids

*Bukkit*: `Mob` (22 methods), Paper's `Pathfinder` and `MobGoals` (189 vanilla goals by name), `Villager`, `Raid`. *Here*: every mob thinks
(`mob-ai.md`): goals are rows of its type, a mind is plain data by slot, a target has one way in (`Game::set_target`).

**A mob kind of a plugin's own** is what `MobGoals.addGoal(mob, ...)`, MythicMobs and every boss plugin are after, and it is not a list a mob:
`Mind::running` is 32 rows a selector, laid out once a type. So: `mob.kind(name, type, rows)`, as the instance starts - a type's rows, less those
named by their class (`MeleeAttackGoal`), and new ones with a priority, their flags (move, look, jump, target) and either **one of the server's own
goals** with its parameters (`kGoalOps`: speed, range, types) or **a goal of the module**: `can_use`, `can_continue`, `start`, `stop`, `tick`, a
state of so many bytes. A mob is of a kind from its making (`entity.spawn(..., kind)`) and says so in its `data`, so one that comes back with its
chunk is of it again; `Game::make_mind` asks for the kind's rows where it asks for the type's. The selector does not know who entered a row
(`mob-ai.md`, "What is shown, and kept"). *What a module's goal costs*: `can_use` is asked every second tick of every mob of the kind that does not
run it. So a row has parameters that say **when it is asked at all** - one tick in n (vanilla's own `nextInt(interval)`), only with a target, only
with a player within r -, which the server tests as it tests its own goals' (`Game::players_near`); a filter of an ask they are not. A kind made of
the server's goals alone never crosses the border.

| Call | Binds to |
|---|---|
| `mob.kind(...)`, `mob.goals(who)`, `mob.running(who)` | above; `Mind::running` |
| `mob.go(who, pos or entity, speed)`, `mob.path(who, to) -> nodes`, `mob.stop(who)`, `mob.on_its_way(who)` | `ai::nav_move_to`, `nav_move_to_entity`, `nav_create_path` (`ai/navigation.hpp`): vanilla's search, its cost its own (`pathfinding.md`) |
| `mob.look(who, at)`, `mob.jump(who)`, `mob.target(who, whom)`, `mob.angry(who, whom, ticks)`, `mob.think(who, yes)`, `mob.home(who, pos, r)` | the controls of the `Mind`; `set_target`; `start_anger_timer`; `make_mind`, `end_mind`; `set_home` |
| `mob.memory(who, which)`, `mob.remember(who, which, value, ticks)` | the memories of a Brain (`mob-brains.md`), for the types that have one |
| `mob.uses(who, hand)`, `mob.shoot(who, at, power)`, `mob.says(who)` | `mob_start_using`; `ranged_attack`; `play_ambient_sound` |
| `mob.age`, `mob.love`, `mob.tame(who, owner)`, `mob.sit`, `mob.variant` | `set_age`; `set_in_love`; `set_tame`, `tame_by`; `tell_to_sit`; `set_variant` and its kin |
| `mob.offers(who) -> rows`, `mob.set_offers`, `mob.trade(who, player)`, and a trade nobody stands behind | `offers_of`, `set_offers`, `open_trading_screen`; a merchant's menu wants an entity: "Screens" |
| `world.spawn_rules(type, pos)`, `world.caps`, `world.raid(pos)`, `raid.*`, `world.patrol` | `check_spawn_rules`; `mobs.caps.*` (`elaine.json`), per dimension a call; `raid_at`, `create_or_extend_raid`, `stop_raid`; door |

| Event | Bukkit's | Where it stands | Mark | An answer may change |
|---|---|---|---|---|
| `targets?` | EntityTargetEvent, EntityTargetLivingEntityEvent, EndermanAttackPlayerEvent, PigZombieAngerEvent, WardenAngerChangeEvent, SlimeTargetLivingEntityEvent, EntityTargetBlockEvent (Spigot) | `Game::set_target`, behind `can_attack`; `stared_at_by` | P2 | whom |
| `path?` | EntityPathfindEvent, SlimePathfindEvent and its three, TurtleGoHomeEvent | `ai::nav_move_to` | P, hot: `{type, kind}` | |
| `breeds?`, `in_love?`, `tamed?` | EntityBreedEvent, EntityFertilizeEggEvent; EntityEnterLoveModeEvent; EntityTameEvent | `Game::breed`, behind `offspring_of` and ahead of what is counted; `set_in_love`; `tame_by` | P3 | points; the young one's tag |
| `changes_block?` | EntityChangeBlockEvent, EntityBreakDoorEvent, EntityEnterBlockEvent | the mobs' own calls of `set_block` and `break_block` - some thirty, in `server/mobs/` -, each of which asks `mob_griefing_` first where vanilla does: **that test becomes the hook** (`may_grief(row, pos, state)`), and vanilla's own "no" is the answer | S: one helper | |
| `natural_spawn?` | PlayerNaturallySpawnCreaturesEvent, PreCreatureSpawnEvent | `tick_spawning`, a chunk at a time: `{type, area}`, a standing answer | P, hot | |
| `mob_does?` | the small ones, one event with a number for the deed: BatToggleSleep, CreeperPower, CreeperIgnite, EntityIgnite, EntitySpellCast, SheepRegrowWool, SlimeSplit, SlimeSwim, SlimeWander, SlimeChangeDirection, StriderTemperatureChange, PufferFishStateChange, PiglinBarter, TurtleLayEgg, TurtleStartDigging, WitchReadyPotion, WitchConsumePotion, WitchThrowPotion, EntityToggleSit, EnderDragonChangePhase, EnderDragonFlame, EnderDragonShootFireball, SkeletonHorseTrap, HorseJump, EntityLoadCrossbow, EntityShootBow, ItemTransportingEntitySort / ValidateTarget, ArrowBodyCountChange, EntityPotentSulfurLaunch | a line in the class's own file each: `mob_bat.cpp`, `thunder_hit`, `creeper_tick`, `spells.hpp`, `mob_ate`, `mob_cubes.cpp`, `set_suffocating`, `mob_fish.cpp`, `mob_piglins.cpp`, `mob_turtle.cpp`, `mob_witch.cpp`, `set_sits`, `dragon_phases.cpp`, `skeleton_trap_at`, `horse_jumps`, `load_crossbow`, `perform_ranged_attack`, `mob_copper_golem.cpp`, `Store::set_arrow_count`, `geyser_launch` | P, some thirty | one number of the deed's own (a colour, a count, a phase) |
| `trades?`, `trade_ready=`, `restocks?`, `learns_trade?`, `career?`, `reputation?` | PlayerTradeEvent, PlayerPurchaseEvent, TradeSelectEvent, TradeResultUpdateEvent; VillagerReplenishTradeEvent; VillagerAcquireTradeEvent; VillagerCareerChangeEvent; VillagerReputationChangeEvent (Spigot) | `on_select_trade`, `merchant_traded`; `Villagers::restock`; `add_offers`; `Villagers::set_profession`; `Villagers::on_reputation_event` | P6 | the offer; whether it counts |
| `raid?` | RaidTriggerEvent, RaidSpawnWaveEvent, RaidFinishEvent, RaidStopEvent | `create_or_extend_raid`; `spawn_wave`; `win_raid`, `stop_raid` | P4 | |

## 5. Players

*Bukkit*: `Player` (175 methods), `HumanEntity`, `OfflinePlayer`. *Here*: a player is a row of the entity table and a `Game::Player` beside it; its
packets are read by `Game::on_packet`, and what follows from each is one `on_*` function. What a plugin keeps of a player is `plugin-life.md`'s ("A
player's").

| Call | Binds to |
|---|---|
| who is on the server, wherever: `player.online(out, cap)` (a name, a UUID, a dimension, a mode, a latency); who is here: `entity.read` of players | `Game::others_` (the roster) and its own rows; `players_` |
| `player.mode(who, mode)`, `player.flight(who, may, does, speed)` | `set_game_mode`; flight and its speed are **the mode's alone today** (`Abilities`, `abilities_of`): fields of the player's own, new, told by `send_abilities`; how fast somebody walks is an attribute |
| a word, over the hotbar too: `text.send`; `text.title(whom, title, sub, times)`, `text.clear(whom)` | `text.send` is specified in `plugin-border.md`; `Game::Shown` (`server/commands/shown.hpp`) |
| `player.sound(whom, sound, from, volume, pitch)`, `player.hush(whom, sound)`, `player.particles(whom, rows, n)`, `player.effect(whom, event, at)` | `play_sound`'s packet to an audience; `send_particles`; `level_event` to some: new, packets |
| `player.skin(who, profile)` | new, small: another skin while they play - `Player::profile_wire`, out of the list and in again (`PlayerInfoRemove`, `PlayerInfoAdd`), shown anew to who sees them (`Tracker::show_again`), `respawn` to themselves |
| `player.kick(who, why)`; `player.transfer(who, host, port)`; bans, the whitelist, operators | `Game::kick`; `/transfer`; door: a line of level 3 (`Game::Gate`), by grant |
| `player.home(who, at, ...)` where they come back to, `player.death_place`, `player.respawn` | `Player::respawn`, `Game::respawn` |
| `player.facts(who, out)`: latency, language, how far they see, brand, keys held down, skin parts, main hand, for how long they did nothing; the address by grant | `Player::latency_ms`, `input`, `last_action_ms`, `said`; the language and five more fields of `client_information` are read and not kept today: keep them |
| `player.look_through(who, entity)`, `player.wake`, `player.sleep(who, x, y, z)`, `player.credits` | `set_camera`; `get_up`, `lie_down`; `show_end_credits` |
| `player.file(uuid) -> ticket`: what is kept of somebody who is not here, the whole of it as a tag, and `player.file_put(uuid, tag)` while they stay away | the hub reads it (`Hub::begin_read`) and writes it. New. What plugins keep of them (`player.keep`: `plugin-life.md`, "A player's") lies in it |

| Event | Bukkit's | Where it stands | Mark | An answer may change |
|---|---|---|---|---|
| `online=`, `offline=` | (PlayerJoinEvent and PlayerQuitEvent, heard for the server) | the roster: `Game::hear_roster` for who is elsewhere, `finish_join` and `remove_player` for its own | P3 | |
| `join?` | PlayerJoinEvent, PlayerLoginEvent, PlayerSpawnLocationEvent, AsyncPlayerSpawnLocationEvent | `Game::finish_join`: behind what their file says of them, ahead of `login`, the first packet of the burst. In the first game alone | P | where they appear, in this dimension (in which: `login?`); the words that are said of it. "No" turns them away with a text |
| `enters!` (`how`) | PlayerJoinEvent, PlayerChangedWorldEvent | `Game::admit_arrivals`: when all who arrive in this loop have been told what they are told, ahead of the first packet of theirs that is read (`run_strays`): "Who comes, crosses and goes" | P | |
| `loaded=` | PlayerClientLoadedWorldEvent | `kPlayerLoaded` in `on_packet`, or its time is over | P | |
| `crosses?` | PlayerPortalEvent, PlayerTeleportEvent (into another world), PlayerChangedWorldEvent | `Game::mark_leaving`, behind its own refusals, ahead of `remove_vehicle` | P | where to |
| `leaves!` (`why`) | PlayerQuitEvent, PlayerChangedWorldEvent | the first line of `Game::remove_player`; `Game::leave`, ahead of `pack_traveller` | P2 | the words that are said, of who quits |
| `kick?` | PlayerKickEvent | `Game::kick` | P | the reason |
| `player_move?`, `player_moved=` | PlayerMoveEvent, PlayerJumpEvent, PlayerInputEvent | `Game::on_move`, behind `moved_too_quickly` and ahead of the body's own move (`phys::player_moved`): laid out in `plugin-border.md`, "Steps". `{another block, crosses an area's edge}` for most; an anti-cheat hears `packet_in?` rather | P, hot | where to; the turn |
| `move_failed?` | PlayerFailMoveEvent | `moved_too_quickly`; `put_back`: begins with a no | P2 | |
| `teleport?` (of a player) | PlayerTeleportEvent, PlayerTeleportEndGatewayEvent, PlayerPortalEvent | as of any entity: section 2 | | |
| `toggles?` | PlayerToggleSneakEvent, PlayerToggleSprintEvent, PlayerToggleFlightEvent, PlayerRiptideEvent | `on_player_input` (`keys=` tells of every key); `on_player_command`; `kPlayerAbilities` in `on_packet`; `release_trident` | P4 | |
| `slot?`, `swaps?`, `swings?` | PlayerItemHeldEvent, PlayerSwapHandItemsEvent, PlayerSwapWithEquipmentSlotEvent, PlayerAnimationEvent, PlayerArmSwingEvent | `kSetCarriedItem` in `on_packet`; `on_swap_hands`; `use_equippable`; `on_punch` | P4 | |
| `uses?`, `stops_using=` | PlayerInteractEvent (air), PlayerStopUsingItemEvent, PlayerElytraBoostEvent, PlayerReadyArrowEvent, PlayerBucketFill / EmptyEvent, PlayerMapFilledEvent, PlayerItemCooldownEvent, PlayerItemGroupCooldownEvent, PlayerPickItemEvent and its two | `on_use_item`; `stop_using`; `rocket_pulls`; `ammo_at`; `use_bucket`; `use_empty_map`; `add_cooldown`; `pick_item` | P8 | the stack |
| `respawns?`, `respawned=` | PlayerRespawnEvent, PlayerPostRespawnEvent, PlayerSetSpawnEvent, PlayerSpawnChangeEvent | `Game::respawn`; where `Player::respawn` is set (a bed, an anchor, a command: three) | P3 | where |
| `sleeps?`, `rises?`, `sleeps_deeply?` | PlayerBedEnterEvent, PlayerBedFailEnterEvent, PlayerBedLeaveEvent, PlayerDeepSleepEvent | `Game::start_sleep_in_bed`, which has vanilla's reasons in their order and answers with the one that holds: it begins with that no; `get_up`; `update_sleeping_player_list` | P3 | the reason; whether the bed becomes the place they come back to |
| `mode?` | PlayerGameModeChangeEvent | `Game::set_game_mode` | P | |
| `options=`, `idle?` | PlayerClientOptionsChangeEvent, PlayerLocaleChangeEvent, PlayerChangedMainHandEvent | `on_client_information`; `kick_idle` | P2 | |
| `spectates?` | PlayerStartSpectatingEntityEvent, PlayerStopSpectatingEntityEvent | `Game::set_camera` | P | |
| `book_written?`, `book_page?` | PlayerEditBookEvent, PlayerLecternPageChangeEvent | `on_edit_book`; `lectern_button` | P2 | the pages, the title |

### Who comes, crosses and goes

In one instance `enters!` and `leaves!` always come in pairs - a bit of the player says that the first was asked; for who is there as an instance
becomes ready it is asked with a `how` of its own, *was here* (`plugin-life.md`) -, and between the two the player's row is this game's and every
call finds it. What is said around them, in the order it happens:

| | In the game | Is asked or told |
|---|---|---|
| **A join** | `admit` -> `finish_join`: the row is made (`seat_player`), the file read into it | |
| | | `rights?`, then `join?` |
| | `login` and the rest of the burst: difficulty, abilities, recipes, **its rights and with them the tree of commands** (`send_permission_level`), the scoreboard, "joined the game" to the others, its place, the tab list, its view, its effects, the menu | |
| | all who arrive in this loop are here | `enters!(joined)`, `online=` |

| | what it sent on the way is read (`run_strays`), the loop goes on | `loaded=`, some ticks later |
| **A crossing**, there | `mark_leaving`: it is dead, marked already, or that game stands: nothing | |
| | | `crosses?` |
| | off what it rides, out of the level (`take_out`): its menus close, nobody sees it any more | `closes=` and its like |
| | the loop ends: `leave_marked`. If that game stands by now it is put back into the level, **and nobody has heard that it left** | |
| | `leave` | `leaves!(crossed)`, its first line: what the plugin keeps of it is written now; then `pack_traveller` |
| **...and here** | `arrive`: the `Player` is moved in (`unpack_traveller`) | `rights?` |
| | `respawn` and what follows it, the tree of commands among it; `arrive_mounted`; `settle`: what it missed | |
| | | `enters!(crossed)`: ahead of the kick that may have come for it, and of the word that its connection has closed - each a `leaves!` of its own, behind. (`settle` does both today, a player at a time: it is cut in two) |
| **A death** | `dies?`, `death_drops?`, `died=`. **It is no leaving**: the row stays, out of the level after twenty ticks (`player_gone`), and most calls answer as of somebody who is not there | |
| | `respawn`: here | `respawns?`, `respawned=` |
| | `respawn`: its place is in another dimension | `crosses?`, `leaves!(respawns)`; there `enters!(respawns)`, `respawns?`, `respawned=` |
| **A quit**, a kick | `remove_player` | `leaves!(quit)` first: its words may be changed, what is kept of it written; then "left the game", the file, `offline=` |
| **The stop** | `remove_player` of each, behind the loop | the same |

So a departure that is taken back is heard by nobody, for `leaves!` stands where the departure is carried out and not where it is decided; and who
is only passing through (`Traveller::goes_on`: its place turned out to be in yet another dimension) is asked about in neither way. What a plugin
keeps of a player crosses with them (`plugin-life.md`), and so does what it has said of them to the server - rights, a view of their own, a sidebar
-, which is the server's.

**What can be done to somebody who is elsewhere**, from here: all that only *shows* them something - a line, a title, a sound, a toast, a line of a
board, a raw packet -, for that is a frame, and the hub hands a frame to whichever game has them (`Hub::say_to`, `MailKind::kFor`): the audience
`kWherever` (`plugin-border.md`, "Writing many"), by UUID. A kick, and being fetched to a place here. All that *changes* them - a stack, health, a
mode, a right, a place there - is a message to the instance they are with; a binding has every call that begins with a player once more for one who
is elsewhere, and sends it by itself (`plugin-life.md`, "Between dimensions"). Each is a loop later.

## 6. Screens and what lies in them

*Bukkit*: `Bukkit.createInventory`, `InventoryView`, `MenuType` (26), 24 events. *Here*: `server::Menu` is every menu; the stacks behind it are
handed in for each operation (`Containers`), and `Game::containers` is where whose they are is asked - a block's, a cart's, the player's own ender
chest (`menus.md`).

**A box** is what a plugin's screen shows: stacks that no block backs. It is a thing of the server's (`plugin-border.md`, "Things"), not of the
module's memory: `box.new(slots, title) -> box`, filled by rows of a slot, a stack and what the slot is, and opened by any number of players at
once. On the server it is one branch more in `Game::containers`, beside `open_ender` and `open_entity` (`Player::open_box`), and `menu_still_valid`
answers "while the box is there". *What a slot is* is said when it is filled, and it is what makes such a screen safe:

| A slot is | A click on it |
|---|---|
| **a button** | moves nothing, whatever kind of click it was: the server refuses by itself, and shows the client its slot again. The plugin is told, `button=` (who, which box, which slot, how), behind the packets of the same loop: in the open, where it may do anything - another screen, a command. This is what nine in ten of all screens are, and what a Bukkit plugin gets by cancelling `InventoryClickEvent` - and loses stacks by when it forgets one of the seven ways to click |
| **to take**, **to put** | works as in a chest, in that one direction; `box_changed=` tells what went where. Where the plugin has to say yes to each - a shop that takes the money first - it is `box_take?` |
| **free** | is a chest's |

The player's own 36 slots below it are the player's, unless the box says `alone`. A box can be asked for its stacks, changed while it is open (the
changed slots go out with `sync_menus`), and kept: as bytes, by whoever wants it.

| Call | Binds to |
|---|---|
| `box.new`, `box.fill(box, rows, n)`, `box.slots(box, ...)`, `box.open(box, who)`, `box.close(who)`, `box.who(box, out, cap)`; over somebody's own inventory: `box.of(whose)` | above; `Game::open_menu`, `close_menu` |
| `screen.open(player, kind)`: a crafting table, a stonecutter, an anvil, an enchanting table with n shelves, with no block | `open_menu`, `use_station`: a menu whose `menu_still_valid` asks a block needs the word "of none" |
| `screen.ask(player, dialog)` | **the way to ask for a text, a number, a choice**: `Shown::open_dialog` over `item/dialog.*`; what was filled in comes as `clicked=` |
| `screen.sign(player, lines)` | the old way: the client wants a sign's block entity where it is told to write (`ClientPacketListener.handleOpenSignEditor`: else "Ignoring openTextEdit on an invalid entity"), so a false sign is laid first (`view.blocks`), `open_sign_editor` asked, and `on_sign_update` told that this one is awaited: `sign_written?` of a place that is none |
| `screen.name(player, stack)` -> text | an anvil of none; `rename_item` is heard as it is typed |
| `screen.book(player, pages)` | `Game::open_book`: a stack in the hand for as long as the packet takes |
| `screen.trade(player, offers, title)` | `open_trading_screen` wants a merchant that is an entity: a merchant of none is new (`Containers::merchant`, `merchant_menu_valid`) |
| `item.slots` of a player, of a block; `item.set_slot(kind, whose, slot, stack)`, `player.give(who, stack)`, `player.take(who, what, n)` | `Game::Slots` (`server/items/slots.hpp`), by the numbers of `item/slot_range.*`; `touch_inventory`, `container_changed`; `/give`'s way (what finds no room falls); `/clear`'s predicate |

| Event | Bukkit's | Where it stands | Mark | An answer may change |
|---|---|---|---|---|
| `button=`, `box_changed=`, `box_take?` | InventoryClickEvent, InventoryDragEvent on a plugin's own | `Menu::click`'s slot test | N | |
| `opens?`, `closes=` | InventoryOpenEvent; InventoryCloseEvent | each opener ahead of `open_menu`; `Game::close_menu`, with the box if it is one | P2: `open_menu` gains a yes or no | the title |
| `click?` | InventoryClickEvent, InventoryDragEvent, InventoryCreativeEvent, InventoryInteractEvent, PlayerInventorySlotChangeEvent (`slot_changed=`: `Criteria::look` finds each changed stack), PlayerBundleItemSelectEvent | `Game::on_container_click`, `on_creative_slot`, ahead of the menu; "no" is `resend_menu` | P3 | |
| `result?` | PrepareItemCraftEvent, PrepareAnvilEvent, PrepareSmithingEvent, PrepareGrindstoneEvent, PrepareResultEvent, PrepareInventoryResultEvent, PlayerStonecutterRecipeSelectEvent, PlayerLoomPatternSelectEvent | where a menu makes a result: `Menu::set` -> `combine`, `station_changed`, the grid's. A menu does not reach for the game: the question goes through `MenuWorld`, as `may_make` does; the place is shut | S, hot while one drags | the stack; its cost |
| `crafted?`, `crafted=` | CraftItemEvent, SmithItemEvent, CartographyItemEvent, FurnaceExtractEvent, PlayerRecipeBookClickEvent; ItemCraftedEvent (a tell) | `Menu::on_take`, `MenuWorld::crafted`; `Effect::kRecipeUsed`; `on_place_recipe` | P3 | the stack; the points |
| `enchants?` | EnchantItemEvent, PrepareItemEnchantEvent | `Game::enchant_button`; `Menu::enchant_changed` | P2 | the offers; levels |
| `beacon?`, `renames?` | PlayerChangeBeaconEffectEvent; (none) | `on_set_beacon`; `on_rename_item` | P2 | |

## 7. Stacks, recipes, loot

*Bukkit*: `ItemStack`, twenty kinds of `ItemMeta`, `DataComponentTypes` (92 of them), recipes, `LootTable`. *Here*: what a stack is to a module -
three numbers, its components behind a token - is `plugin-border.md`'s ("A stack is three numbers"), and so are `item.make`, `item.part`,
`item.with`, `item.keep`, `item.let_go`, `item.to_tag`, `item.from_tag`, `item.slots`.

| Call beside those | Binds to |
|---|---|
| the parts everybody asks for, without a tag: `item.damage`, `item.level(item, parts, enchantment)`, `item.model`, `item.shown(stack, out)`: its name as a client shows it; each with a `with_` that gives a new token | `item::effective`; `item_display_name` |
| a plugin's own word on a stack | `item.part` and `item.with` of the component `custom_data`, below its id (`plugin-life.md`): **there** |
| `item.enchant(stack, e, level)`, `item.use_up(who, slot, n)`: so much damage | `Tables`; `hurt_and_break` |
| `recipe.make(grid, out)`, `recipe.of(item, out)` | `item::craft`, `item::remaining` |
| a recipe that comes or goes while the server runs | `item::Recipes` is made whole and then never changed: a file of the plugin's pack and `/reload` (door), or a new library with one more in it, which every game takes over at one moment (`data-packs.md`): seldom |
| `loot.roll(table, at, who, luck, seed, out)`, `loot.fill(box or block, table)` | `Game::roll_table`, `fill_loot`; a table by its name, or written out (`/loot`) |

**Asks**: `loot?` (LootGenerateEvent, BlockDispenseLootEvent: `fill_loot`, `vault_eject`, `trial_eject`; P3; the stacks). Damage to a stack, eating,
dropping are above. A *custom item* wants no ask at all as a rule: since 26.x a stack says of itself what it eats, wears, mines, hits, shoots and
how it looks (`item-stacks.md`, "What a stack says of itself"), so a plugin makes it once and is asked only for what no component can say.

## 8. Text and chat

How a text crosses is `plugin-border.md`'s ("A text is words, or a component"), and `text.send` says one to one, some or all.

| Call beside that | Binds to |
|---|---|
| `chat.say(who, text)`: as that player's words, which nobody signed | `broadcast_chat` with a message that is nobody's |
| `event.answer(ticket, ...)` of a line that was held; `chat.forget(signature)` | below; `delete_chat`, which this server never sends: new |
| `chat.offer(who, words)` | `custom_chat_completions`: new, a packet |

| Event | Bukkit's | Where it stands | Mark | An answer may change |
|---|---|---|---|---|
| `chat?` | AsyncChatEvent, ChatEvent, AsyncPlayerChatEvent, PlayerChatEvent, AsyncChatDecorateEvent, AsyncChatCommandDecorateEvent | `Game::on_chat`, behind `unpack_chat` (the chain has taken the message, whatever becomes of it), ahead of `broadcast_chat`; `Commands::chat_message` for `/me`, `/msg`, `/say` | P2 | who reads it; the name in front; the chat type; the text as it is shown. It can wait |
| `said=` | (MONITOR), BroadcastMessageEvent | `broadcast_chat`, `broadcast_system`: for a bridge, a log | P2 | |
| `logged=` | (an appender of the logger's, there) | `base/log`: the lines of a loop; home's | N | |

**What may be changed in a signed line, and what it costs its reader.** A signature is over the words, the time, the salt and what the sender had
seen - nothing else. Read off the 26.4.1 client (`ChatTrustLevel.evaluate`, `isModified`; `ChatListener.handlePlayerChatMessage`):

| A plugin changes | What the reader sees |
|---|---|
| nobody or fewer read it | nothing: a line that is not told breaks no chain (`Relay::may_prove` asks only that numbers rise) |
| the name (a prefix, a colour, a rank, a hover) and the chat type (`chat_type/` in the plugin's pack: how name and words are put together) | **nothing at all**: neither is signed. So every "format" of LuckPerms and its like is free |
| the words' look - colours, a link, a picture, an item in brackets - as long as **the line still contains what was signed, letter for letter, and every part is in the default font** | nothing: `SECURE`. It travels as the *unsigned content*, which `ChatMessage::shown` is already |
| the words themselves (a filter's stars, a translation), or a font of a resource pack | a grey bar and a sign, and when pointed at "Message modified by the server. Original:" with the signed words. With "Only Show Secure Chat" on, the client drops the change and shows **the signed words** |
| the line, for one of the server's own (`system_chat`) | a light bar: "Server message. Cannot be reported." |

So a filter that must not show a word *silences* the line and says it again as the server's. **It can wait** (the answer *later*, a ticket) for who
has to ask somebody - a translation, a moderation service: one that was overtaken meanwhile goes without its proof (`Relay::said_by`), as one that
waited for another dimension does today. **Whispers and `/me`** pass the same event with their kind; a line to some (a staff channel, a town) is the
same line with a list of readers, which has to cross to the other dimensions: `MailKind::kChat` says "everybody" today and gains a list.

## 9. Commands and rights

**A plugin's commands stand in its manifest** (`plugin-life.md`, "The manifest"): a line as `Registry::add` takes it (`server/commands/command.hpp`:
literals, 87 types of argument, brackets, alternatives, texts that are offered) and the right it asks for. They have to, for the packs' functions
are read against the tree before there is a game (`packs::read_packs` with `Game::fill_commands`), and one that names a command nobody has is no
function. Each is entered in every game's registry ahead of that. `command.add` is for what is only known as it runs - the commands an operator
makes up in a menu plugin -; it is put off while a run is under way, and no function finds such a command before the next `/reload`.

A command hears the line by its arguments and answers by `command.say`, `command.fail` and its number, all of it as `plugin-border.md` lays it out
("A command of a plugin's"); what is offered while one types is a list by its name (`=@list`: `Registry::Asked::list`, which `Game::ask_server`
hands on) that the plugin has put there, `command.offers(list, words, n)`, or `suggests?` where it depends on who types.

| Call | Binds to |
|---|---|
| `command.on`: who hears a command of the manifest; `command.add`, `command.run`, `command.line`, `command.go`, `command.said`, `command.whom`, `command.say`, `command.fail` | specified in `plugin-border.md` |
| `command.select(source, "@e[...]", out, cap)` | `cmd::parse_selector`, `Game::select` |
| `command.offers(list, words, n)` | `Registry::Asked::list` |

| Event | Bukkit's | Where it stands | Mark | An answer may change |
|---|---|---|---|---|
| `command?` | PlayerCommandPreprocessEvent, ServerCommandEvent, RemoteServerCommandEvent, PlayerSignCommandPreprocessEvent, UnknownCommandEvent | `Game::on_chat_command` behind the signatures, `Game::run_console` (the console's and RCON's, `who` 0: the overworld's game, which is home as a rule), a sign's click (`signs.cpp`): ahead of `Packs::run_typed`. A line that is no command begins with a no, and with the words that are said of it | P3 | the line - but one with a signed argument only as `chat?` may; the words |
| `suggests?` | TabCompleteEvent, AsyncTabCompleteEvent, AsyncPlayerSendSuggestionsEvent | `Game::answer_suggestions`: only what the client asks the server for (`ask_server`); the rest a client completes by itself out of the tree. It can wait | P | the texts |
| none | PlayerCommandSendEvent, AsyncPlayerSendCommandsEvent, CommandRegisteredEvent | what somebody sees of the tree is what they have the right to (below) | | |

### Rights: how a permissions plugin gets to answer for every command

*The question*: vanilla asks one number, 0 to 4, of a player (`Player::level`, out of `ops.json`), and compares it with a node's
(`Registry::parse(line, level)`, `encode_tree(level)`, `usage`, `suggest`) and in a dozen places more. Bukkit asks a name, and whoever owns the
names answers - by code, for every check: LuckPerms, as is known of it, puts itself in the place of the server's own class for it and is called for
each.

*The answer*: **a right is a name with a number, and a player has a bit for it. The plugin writes the bits; nobody is called when one is asked.**

- A right's number is found as any name's is (`name.find`, of the kind `kRight`). The server's own are there from the start, one for each command
  (`minecraft.command.<name>`), one for each of the dozen places: selectors in a line, the operators' lines in the chat, game master's blocks, the
  debug stick, the switcher of game modes, the screen of the game rules, a sign's operator features, and `minecraft.command.<name>.<word>` where a
  node asks for more than its command (`@3function`). A plugin declares its own in its manifest with a **default** - everybody, nobody, or from
  which level on -, or makes one by a call, `right.new(name, default) -> i32`. One table of names for the server, behind a mutex of its own beside
  `server::Shared`'s (cold: a name is looked up once, and only grows), numbers never given twice in a run: **the same in every game, so a player's
  bits cross with the player as they are**.
- A player's answers are two rows of bits - *is there an answer*, *what is it* - in `Game::Player`: 2 000 names are 500 bytes a player. `may(player,
  right)` is: answered? then the bit; else level against default. Two loads and a test; part of what a filter can say (`unless: right`), so
  protection asks it without a call.
- **Who answers**: any plugin may set bits (`right.set(who, right, yes | no | unset)`), the last word wins; a permissions plugin is the one that
  sets them all. It is asked in time: `rights?` comes ahead of `join?`, of the tree of commands and of every plugin's `enters!`, and again as
  somebody crosses into another dimension, for worlds with groups of their own - who has nothing to change there says nothing, for the bits came
  along. An instance sets the bits of the players that are with it; that a group has changed its instances tell each other (`plugin-life.md`,
  "Between dimensions").
- **What other plugins ask of a permissions plugin** - which groups, which prefix, somebody who is offline - is no right but a service
  (`plugin-life.md`, "Services").
- **Names nobody has asked for yet** (`kits.vip`, `essentials.home.multiple.5`): `right.may(who, right.new("kits.vip", nobody))` gives such a name
  its number then, and finds it the next time. `right.set_all(who, "kits.*", yes)` answers for all there are under it **and all that come**: a short
  list of beginnings a player, looked at only when a new name is entered (for everybody who is on).
- **Of the server's own commands**: a node of the tree has a right's number beside its level. `Registry::parse`, `usage`, `suggest` and
  `encode_tree` take *who may* (a level, two rows of bits) in the place of a level; `command_frames_`, one a level today, becomes a small table by
  (level, the bits of those rights that nodes name): forty groups of players are forty frames, each made once.
- **Of a line that is run as somebody**: vanilla keeps the rights of who typed under `execute as`. `cmd::Source::level` is that today, and gains a
  handle: whose bits. A command block, a function, the console have a level and no bits.
- **What is not given**: a right that depends on what is asked about ("may build *here*"). That is an area's, or an ask's; it is what region plugins
  do beside a permissions plugin, not in it.

*What it costs without a plugin*: a pointer that is null, and the level as today.

## 10. The world: chunks, reading in bulk, making

*Bukkit*: `World` (145 methods), `Chunk`, `ChunkSnapshot`, `ChunkGenerator`, 20 events. *Here*: `world::Dimension`, one a game; a chunk comes by
`request`, out of a file or a generator, on a worker (`docs/architecture.md`, "World").

| Call | Binds to |
|---|---|
| `chunk.want(cx, cz) -> ticket`: answered when it is there; `chunk.hold(cx, cz) -> hold`, `chunk.force(cx, cz, on)` | `Dimension::request`; a ticket of the game's own kind (`Game::place_ticket`: a portal's and a pearl's have an end, a plugin's lasts as long as the thing: a kind more); `force_chunk`, which stays. **Never by standing still**: `Dimension::load` reads on the spot, and is for a command |
| `chunk.facts(cx, cz, out)`: is it here, has it ever been made, does it tick, does anybody see it, for how long somebody was about, do slimes come | `find`; `ChunkStore`; `Chunk::ticking`; `chunk_tracked`; `Chunk::inhabited` |
| `chunk.copy(cx, cz) -> copy`, `chunk.cells(copy, section, what, out, cap)` | the copy is a thing of the server's: the sections' palettes and cells, light, biomes, heights taken by `memcpy` - some tens of KiB by the sizes of the palettes (worked out, not measured) - and no walk. It is read a section at a time in the border's one layout for blocks (`plugin-border.md`, "Blocks"), now, later, or by the plugin's own thread, which is handed the thing (`plugin-life.md`, "What takes long"). What a map, a logger, a schematic, an anti-cheat reads |
| `chunk.peek(cx, cz) -> ticket`, answered with a copy | one that is not in the world, read by a worker **and never put into it**: `ChunkStore` makes a `world::LoadedChunk` in an arena of its own already. A web map of an explored world is made of this |
| `chunk.make_ahead(from, to, how many at once) -> ticket` | what Chunky does: `request`, `forget` when it has been written; the store's queue says how much is out (`loading_count`) |
| what a plugin keeps with a chunk, with the world | `data.*` of a chunk, of a storage (`plugin-life.md`, "A thing's"): the first new, a version more of a chunk's bytes |
| `world.height(x, z, which)`, `world.top(x, z)`, `world.sea_level`; `world.nearest(what, name, x, z) -> ticket`; `world.poi(kind, near, r, out, cap)`, `world.structures_at(x, y, z, out)` | the heightmaps; `/locate`'s searches (`Game::locate_structure`, `queue_search_for`), which are a worker's; `poi_`; boxes: of ten structures alone (`Chunk::structure_boxes`) |
| `world.place(template, x, y, z, turn, mirror)`, `world.save_template(name, box)` | `Game::Structures`; `templates.*` |
| `world.save`, `world.autosave(on)`, `world.rule(name)`, `world.set_rule`, `world.spawn`, `world.set_spawn`; the border | `/save-all`'s way; section 11 |

A chunk that is wanted, looked for or copied away from the tick answers by a ticket (`plugin-border.md`; `done`, `plugin-life.md`), in the tick
after it is ready.

| Event | Bukkit's | Where it stands | Mark | An answer may change |
|---|---|---|---|---|
| `chunks=` | ChunkLoadEvent, ChunkUnloadEvent, ChunkPopulateEvent, EntitiesLoadEvent, EntitiesUnloadEvent | `Game::chunk_ready`; behind `Dimension::unload` in `tend_chunks`: each *new*, *from its file*, or *gone* | P | |
| `chunk_goes!` | ChunkUnloadEvent, by who keeps something of it in memory | `Game::save_chunk` of one that leaves, ahead of its first look at `dirty`: the last moment at which something is written to it. By area | P | that it is not written (`unsaved`: an arena that is to be as it was; also as a standing answer) |
| `chunk_new!` | BlockPopulator, ChunkPopulateEvent | `Game::spawn_pending_chunks`: a chunk that was generated and lit, once in its life, in the loop in which it could be sent at the earliest and ahead of that | P | nothing: it is changed by `block.write` |
| `sent=` | PlayerChunkLoadEvent, PlayerChunkUnloadEvent | `Game::send_chunks`, `forget_view` | P, hot | |
| `locates?` | StructuresLocateEvent | `locate_structure`, `queue_search_for` | P2 | which, where from |
| `heard_event=` | GenericGameEvent | `Game::game_event`: `{event, area}`; one test while nobody listens is there already (`listeners_.any()`). Who shall not hear it is `hears?` | P, hot | |
| `spawn_moved=` | SpawnChangeEvent | `Game::set_world_spawn` | P | |

A world's own events (WorldInitEvent, WorldLoadEvent, WorldSaveEvent, WorldUnloadEvent) are an instance's life: its start, `saves`, `stop`
(`plugin-life.md`, "What an instance hears of its life").

### Making the world

Rule 12 stands: a chunk is a function of the seed and its place, made on workers, and an instance is a game's. Bukkit's `ChunkGenerator` is code
that runs where a chunk is made. What is offered, from the least to the most:

1. **A data pack that the plugin brings** (it is an archive then). Everything vanilla's generator is made of is a file: noise, density functions,
   biomes, features, structures, layers, the material of the ground. Five large packs come out here as on a vanilla server (`status.md`, "World").
   Other biomes, another shape of the land, a void with one island (a flat preset and one structure), other ores: all of it is this, **and it costs
   no call**.
2. **After the fact, on the tick**: `chunk_new!`, for what is little and cannot be said in a pack - a name on a sign, a chest by a database. It
   takes the tick's time, and what reaches into the chunk beside it is the plugin's to get right.
3. **An instance of another kind, on a worker**: a module's `generate(seed, dimension, cx, cz, height) -> states, biomes`, which imports nothing but
   noise and random numbers *of a seed* (`worldgen/random.*`, `noise.*`), has no clock, no world, no other chunk, and is made new for each piece of
   work (`plugin-runtime.md`, "A thread that is no game's"). That keeps rule 12 by construction: what it is not handed it cannot read. It breaks
   what is decided ("called from no other thread - never from a worker"), so it is a question for the user below. (The plugin's own thread,
   `plugin-life.md`, does not do it: a chunk is made when a worker comes to it, and must not wait for anybody's queue.) It is needed by the plugins
   that *compute* land (mazes, plots, SkyBlock grids, planets) - of which plots and grids are layers and a structure by placement, thus 1.

### Worlds that come and go

Bukkit makes and drops worlds while it runs: Multiverse, islands a player, an arena a match. Here a dimension is a game, a thread, a row of
`kDimensions` made before the first loop: the ports of every reactor, the seats, the roster, `login`'s list go by how many there are. In order of
what they cost:

| Way | For | What it takes |
|---|---|---|
| **The dimensions a pack brings** - a plugin's own does -, as many as thirty-one, from the start | Multiverse: named worlds, a creative one, a resource world | nothing: there. A new one with the next start |
| **A process a match**, over a map that is read and never written (`saving.world=false`: any number of servers over one directory) | SkyWars and all of its kind - the user's own case | nothing: there. A match's end is the process's |
| **Taken back**: `world.restore(box) -> ticket`: the chunks of a dimension forgotten and read again from their files, or from a template's directory | an arena used twice; a resource world made new each week | `Dimension::unload` without a save, players sent out first; new, small |
| **Spare games**: so many made at the start with nothing in them (15 ms of a core a minute and a megabyte each, by `status.md`, a quick build), each opened over a directory and closed again by a call | islands and arenas that share one server | open and close a `ChunkStore`, a border, a clock, `poi.bin` on a game that goes on looping; the client is told of a level by `respawn` and needs no list; new, a week |
| A game made and ended while others run | nothing that the four above do not do | rings, ports, seats, the roster's words: every owner's tables. Not proposed |

**The end of a world** (a regenerating nether) is the third row with "from the generator" in place of "from a template".

## 11. Time, weather, the border, rules

*Here*: one writer each (`time.md`, `world-border.md`): `clock_changed`, `set_weather`, `Game::Borders`, `put_game_rule` with `tell_hub`. Each is
asked where it is written, whoever writes.

| Event | Bukkit's | Where it stands | Mark |
|---|---|---|---|
| `time_skips?` | TimeSkipEvent, ClockTimeSkipEvent | `tick_sleep_status` (a night slept through), `/time` | P2 |
| `weather?`, `lightning?` | WeatherChangeEvent, ThunderChangeEvent; LightningStrikeEvent | `Game::tick_weather` where a spell ends, `set_weather`; `strike_lightning` | P3 |
| `border?`, `border=` | WorldBorderBoundsChangeEvent, WorldBorderCenterChangeEvent; WorldBorderBoundsChangeFinishEvent (a tell) | `Game::Borders`; `tick_border` | P2 |
| `rule?`, `difficulty=` | WorldGameRuleChangeEvent, WorldDifficultyChangeEvent | `put_game_rule`; `set_difficulty` | P2 |
| `tick`, `tick_ends` | ServerTickStartEvent, ServerTickEndEvent | `plugin-life.md`'s, "Where in a loop". **Each game's own**, twenty a second each; what a loop took is `tick_times_` | P |

A rule is the server's here as in vanilla, not a world's as in Bukkit: `/gamerule` in one dimension is all of them's. What a plugin wants different
by world - `keep_inventory` in the nether - is an answer to the ask that the rule is about.

## 12. What happens to the server and to no dimension

A login, a ping, the console, a ban: no game hears them, and an instance is a game's. **Home hears them** (`plugin-life.md`, "Home": the instance of
the lowest dimension the plugin is in) - and `login?`, `configures?`, `ping?` the plugin's own thread instead, if its manifest says so (there, "Who
comes in"). What each needs is here. Two forms are enough for all of them:

- **Said ahead, as data**: the plugin puts out what is to be answered, and whoever needs it reads what was put out last - as a reactor reads the
  `Door` (`server/access.hpp`: whole, never written again, behind a mutex that is taken once a login). Nobody waits. The status is this
  (`status.set`), and so is a standing answer to `login?` with the words that are read (`door.say`): *the match has begun*. Both are
  `plugin-life.md`'s.
- **An ask that can wait** (`plugin-border.md`, "Who is asked, in which order"): a login may take as long as it likes, and one waits already -
  `Prelogin::finish_login` for Mojang's keys (`Stage::Wait`, `ServicesKeys::when_answered`, then `run_on_loop` and `lookup` by slot and generation).
  A plugin's answer comes the same way, by mail. It has to come in time: a connection's end (`Conn::deadline_ns`) is set as it comes,
  `login-timeout` from then, and whoever is not in play by then is closed (`Reactor::housekeeping`), whomever they wait for. (`Reactor::is_ours`,
  said while Mojang is asked, does not put that off: it only has a connection make way later than others where slots run short, `make_room`.)

| Event | Bukkit's | Where, today | What is known there | What may be answered | Form, and what it needs |
|---|---|---|---|---|---|
| the status; `ping?` | ServerListPingEvent, PaperServerListPingEvent | `Prelogin::status`, on a reactor | the host that was typed, the address, the protocol | the text, the picture, most and how many players, which names, the version's words | `status.set`, ahead; who has to know who asks hears `ping?` (both `plugin-life.md`'s). The server has no `server-icon.png` and names nobody in its status: both new |
| `login?` | AsyncPlayerPreLoginEvent, PlayerPreLoginEvent, PlayerLoginEvent, PlayerConnectionValidateLoginEvent, PlayerServerFullCheckEvent, ProfileWhitelistVerifyEvent, PlayerHandshakeEvent | `Prelogin::finish_login`, **with the door's answer in its hand and not behind it** | the name, the UUID, its properties, the address, the host, whether Mojang or a proxy vouches; whether the door says no, and which no | turned away with a text; in, though the door says no - of the door's reasons (a ban, the list, a full server: a bit each) only those that the handler clears, so who lets a friend past a full server lifts no ban (`plugin-border.md`, worked example 9); in which dimension they begin; **another skin** (the property `textures`); another UUID (offline servers with accounts of their own); **first values of what the plugin keeps of them**: a list, `with`, empty as it comes, of a key (`player.key`), where its bytes lie and how many - theirs from the first tick on | can wait: ten seconds for all who hear it, and never past `login-timeout`. `Prelogin::may_come_in` judges and refuses in one: it has to be cut in two |
| `configures?` | AsyncPlayerConnectionConfigureEvent, PlayerConnectionInitialConfigureEvent, PlayerCodeOfConductSendEvent, PlayerLinksSendEvent | `Prelogin::config`, between `select_known_packs` and `finish_configuration` | that, and what the client said of itself | a resource pack to be taken *before* the world is seen; a dialog to be answered (rules, a password) before anybody sees the player; a cookie asked for; links | can wait: a task more in the row of tasks, each with a deadline of its own. All of it new |
| `configures?` again: `player.reconfigure(who)` | PlayerConnectionReconfigureEvent | nowhere: `start_configuration` is never sent, and its answer puts a client out (`Game::on_packet`) | | back to the configuration and in again, without a new login | new: the player leaves its game as for another dimension, and the hub has it as a `Joining` once more |
| `closed=` | PlayerConnectionCloseEvent | `Hub::on_leave`, and a login that ends | who it was, how far it had come | - | a row by mail |
| `command?` | ServerCommandEvent, RemoteServerCommandEvent | `Hub::read_console` hands a line to the overworld's game: heard there | | | an ask like that of a player's line |
| `banned=`, `whitelisted=`, `opped=` | WhitelistToggleEvent, WhitelistStateUpdateEvent | `Hub::on_access`; the line that did it is `command?` | | - | a row by mail, to every instance: a command tree may be another |
| who somebody is: `profile.set(name, uuid, properties)` | PreLookupProfileEvent, LookupProfileEvent, PreFillProfileEvent, FillProfileEvent | `server/names.*`, `server/profiles.*`: threads of their own | a name, or a UUID | who that is; its textures | ahead: a table that is looked at in front of `usercache.json` and Mojang |
| the query's fields | GS4QueryEvent | `server/remote_console.cpp` | | the fields | ahead: those of the status |

- **A "no" of the door is taken back by a "yes"**, as everywhere where vanilla refuses and a plugin may allow: a friend let in past a full server, a
  ban that has been lifted elsewhere, a whitelist that is a table of a database. That is what half of Bukkit's `PlayerLoginEvent` is used for
  (`allow()`). A plugin that only wants to refuse says *not if it was refused* and is not asked about anybody whom the door keeps out, so a crowd of
  the banned costs it nothing. What such a "yes" needs is `plugin-life.md`'s, "Who comes in": the grant `console`, for it goes over the operator's
  head; a bit for each reason that was taken back, which travels in the `JoinInfo`, the `Joining` and the roster's `Online`, for behind the login
  the lists are asked again (`Hub::on_join`, `Hub::route`, `Hub::keep_access` where the whitelist is enforced); and past a full server a seat, of
  which the manifest says how many there are to be.
- **Several plugins hear one login**, one after another, and each sees what was said before it. `with` is the exception: a key is its plugin's own,
  so each finds the list empty, and what they wrote is put together.
- **Two doors that are no rights**: who may come in past a full server or past the whitelist is asked before there is a player with bits. It is
  `login?`'s to say.
- **A server that opens and closes** - `ServerLoadEvent`, `PluginEnableEvent`, `PluginDisableEvent` - is an instance's own life: its start,
  `stopping`, `stop`, `unload`; `ServerResourcesReloadedEvent` is `packs_changed` (`Packs::see_to_news`, in each game).

`accepts-transfers` is no setting (`Prelogin`: a transfer is refused), so a player cannot be *sent here* by another server's `/transfer`: a line,
wanted by networks without a proxy.

## 13. What is counted and shown: boards, bars, the tab list, advancements

*Here*: one scoreboard for the server, behind a mutex, whose changes each game tells its players from a log (`records.md`); a plugin's writes to it
go the commands' way (`Game::scoreboard()`), and `board.*` is that: objectives, scores, teams, all of them the whole server's and kept with the
world.

**A board of a player's own** (Bukkit's `player.setScoreboard`) is nearly always a sidebar, or names over heads. A second scoreboard a player would
be a second log a player. So the two things themselves are offered:

- **`side.show(whom, title, lines, n)`**: up to fifteen lines, each a text and what stands for its number. To a client it is an objective like any
  other (`set_objective`, `set_score` with a text for a name and a number format), under a name no world's objective can have; what makes it *the*
  sidebar is `set_display_objective`. So the player is marked as having a sidebar of a plugin's, and `Scores::tell` leaves out of the log's bytes,
  for the marked, the one record that says what stands in that slot. The lines are encoded once for all who are shown the same - a line may be one
  reader's own, and is a packet of theirs behind the others' -; a line that changed is one packet. When it is taken away the server's own is shown
  again. The list's numbers and the line below a name are slots likewise.
- **`nametag.set(whose, whom, before, behind, colour, seen, pushes)`**: what stands about a name over a head and in the list. To a client it is a
  team, and an entry is in one team at a time - the last that took it. So for whom the plugin has taken a name the server's own team of that name is
  not told, and told again when it is let go. For all viewers alike (a rank) it is encoded once; by viewer (red for enemies, green for friends) once
  a group of viewers. A *real* team - friendly fire, who pushes whom - stays `board.team`.

| Call | Binds to |
|---|---|
| `board.objective(name, ...)`, `board.score(objective, holder)`, `board.set_score`, `board.add_score`, `board.team(name, ...)`, `board.join(team, holder)`, `board.show(slot, objective)`, `board.read(objective, out, cap)` | `Game::scoreboard()`: `Scoreboard::Held`; `follow_teams` behind a write |
| `side.*`, `nametag.*` | new, above: things, each |
| `bar.new(title, colour, notches, ...)`, `bar.show(bar, whom)`, `bar.progress`, `bar.title`, `bar.flags` | `BossBar` and `Game::bar_*` (`server/boss_bars.*`): **there**, a game's; one for the server is `/bossbar`'s |
| `tab.header(whom, above, below)` | `tab_list`: never sent today; new, a packet |
| `tab.name(whose, whom, text)`, `tab.order(whose, n)`, `tab.unlist(whose, whom)`, `tab.add(uuid, name, skin, latency, text)` | `player_info_update` with display name, order, listed: the actions this server does not write yet; an entry nobody stands behind is one of these |
| `advancement.give(who, which, criterion)`, `advancement.take`, `advancement.of(who, out)`, `advancement.toast(whom, icon, title, frame)` | `award_criterion`, `revoke_criterion`; a toast is an advancement a client is told of and has taken away again |
| `stat.get`, `stat.add`, `stat.set` | `award_stat`, `reset_stat`; `Player::records` |
| `recipe.teach`, `recipe.forget`, `recipe.knows` | `award_recipes`, `reset_recipes` |

| Event | Bukkit's | Where it stands | Mark |
|---|---|---|---|
| `advances?`, `advanced!` | PlayerAdvancementCriterionGrantEvent (Paper's, Spigot's), PlayerAdvancementDoneEvent, PlayerAdvancementCriterionRevokeEvent, PlayerAdvancementRevokeEvent | `award_criterion`, `revoke_criterion`; `reward_advancement`: what is said of it, and whether, may be changed | P3 |
| `counts=` | PlayerStatisticIncrementEvent | `Game::count_stat`: `{which}` | P, hot |
| `learns?`, `book_open=` | PlayerRecipeDiscoverEvent, PlayerRecipeBookSettingsChangeEvent, PlayerRecipeBookClickEvent (two of the name) | `award_recipes`; `on_recipe_book_settings`; `on_place_recipe` | P3 |
| `map_made=` | MapInitializeEvent (`MapRenderer`: below) | `Game::new_map`, `load_maps` | P |

**Maps as pictures.** `map.new() -> i32`, `map.draw(number, x, y, w, h, colours)`, `map.marks(number, rows, n)`, `map.lock(number, on)`: Bukkit
calls a renderer whenever it wants the picture; here a plugin draws when the picture is another. A map's 128 x 128 is `MapData`
(`server/items/maps.*`), told to who carries it and, once for all, to who sees it in a frame (`tend_framed`: half a megabyte a loop at the most).
One that is locked nobody's walking draws over. A picture *by player* is `map_item_data` to one: a raw packet.

## 14. What one player alone sees

Everything of the world is encoded once and copied (rule 5): a chunk's frame, an entity's update, a changed block. A plugin that wanted those bytes
to differ by viewer would undo the server. **So the shared bytes go out as they are, and what is a player's own goes behind them in the same loop**;
a client keeps what it was told last.

| Call | How it holds | Where |
|---|---|---|
| `view.hide(viewer, who)`, `view.show`, `view.hide_from_all(who)` | the pair is not sent, so nothing has to follow | `entity::Tracker::shown_to`: the one place that says who may see whom, behind `hiding_`, which is one test while nobody is hidden. A flag on the entity, then a flat set of pairs. The tab list and what is heard of it are apart: `tab.unlist`, `silent` |
| `view.blocks(whom, rows, n) -> overlay`: rows of a place and a state | an **overlay** a player, a thing: told at once; again behind each `level_chunk_with_light` that brings the place anew (`send_chunks`), and behind each change the server tells of that very block (`broadcast_changes`). A block that is clicked is asked at the true world: `use_block?` says that it lay under an overlay | new: one bit a player, one hash of places for who has the bit |
| `view.block_entity(viewer, x, y, z, tag)`: other lines on a sign | the same overlay | `block_entity_data` |
| `view.border`, `view.time`, `view.weather`, `view.spawn` (a compass) | a mark on the player: from then on the server's own packet of that kind is not sent to the marked, and theirs is | `send_border`, `border_moved`; `send_clocks`, `tick_clocks`; `send_weather`, `tell_weather`; `spawn_position` |
| `view.data(viewer, who, glows, name, unseen, ...)` | the entity's own data goes to all; behind it, to these viewers, the values that differ, whenever `tell` sent the shared ones | behind `Tracker::tell`: a list of (viewer, entity) that is short. Glowing for one's team, names by rank |
| `view.worn(viewer or all, who, slot, stack)` | what others are shown it wears (armour that cannot be read off, a cosmetic hat) | `Tracker::show_equipment`: for all alike in the place of the real one; by viewer behind it |
| `view.camera`, `view.level(viewer, 0..4)`, `view.health`, `view.points` | one packet; the next true one ends it | `set_camera`; `send_permission_level`; a mark as above for the two that are told every tick |
| `view.distance(viewer, n)`, `view.pace` | | `apply_view`, `ChunkSender` |

**What cannot be had this way**: a player who *walks* in a world that differs - a wall that is there for one alone. The client goes by what it sees
and the server puts it back (`phys::player_moved`: "moved wrongly!"). Either the overlay is made true of who stands where it differs (a yes to
`move_failed?`), or it is a dimension of its own. **Ores hidden from x-ray clients** are the same for everybody and belong in the chunk's frame,
which is made once and kept until a change (`Dimension::frame_if_ready`: the tick thread writes the body, a worker frames and deflates it):
`world.mask(blocks, as, area) -> mask` - "these, where six neighbours hide them, are sent as stone" - is a table for whoever writes that body, a
pass over the cells of a section that holds any of them, and no event; a change that bares one is told as any change. It costs nothing a viewer.

### Entities that are not quite there

- **A hologram, a floating shop item, a custom model** is a *display entity* - text, item, block - with an `interaction` box to be clicked. **This
  server makes none of the four what it is**: `/summon` gives a row that shows nothing, for their data has no writer (only `nbt/upgrade/` and a
  pressure plate know the names). Their data are plain shown values (`Cold::shown` and `Tracker::put_shown` carry the numbers of other types so
  already; a text, a stack, a place and a turn are forms more), they have no tick and no physics: the cheapest entities there are, and the most
  asked for by plugins. High on the list below.
- **An NPC with a player's skin** is a `mannequin`: an entity that carries a profile, a pose, a main hand, layers and a line under its name
  (`Mannequin.DATA_PROFILE`, `DATA_IMMOVABLE`, `DATA_DESCRIPTION`, read off the jar), and needs no entry in the tab list. The server knows the type
  and not its data (`fetchprofile.cpp`: "a mannequin, whose is none"). With them an NPC is `entity.spawn` of a mannequin with its profile in the
  tag, `unkept`; `use_entity?`; `entity.face`.
- **An entity for some**: `entity.spawn`, `unkept`; `view.hide_from_all`, `view.show(viewer, it)`. It costs a row and nothing of the tracker's for
  who does not see it. That is what "packet entities" are for elsewhere; here the row is cheaper than a module that keeps what every client has been
  told.
- **Somebody shown as something else** (disguises): `view.as(who, type, tag) -> disguise`: `Tracker::pair` writes the type it is shown as in
  `add_entity`, and of its data what that type has. For all viewers alike, so it is encoded once. A player shown as another player is a profile:
  `tab.add`, then `add_entity` with that UUID (a client refuses a player it has no entry of: `createEntityFromPacket`).
- **A number with nobody behind it**: whoever sends entities by raw packets has their numbers from `packet.ids` (`plugin-border.md`), and hears a
  click on one as `unknown_used=` (PlayerUseUnknownEntityEvent): `on_attack`, `on_interact`, where today it is nobody's.

## 15. Packets, channels, resource packs

**What ProtocolLib and PacketEvents are used for, and what deserves a call instead.** The uses, by what the plugins of "The measure" do with them:

| Use | Here |
|---|---|
| holograms, NPCs, items that float | entities (section 14) |
| false blocks, glowing for one, names by viewer, armour that is hidden, a border or a time of one's own | `view.*` |
| the tab list, sidebars, names over heads | `tab.*`, `side.*`, `nametag.*` |
| a sign, an anvil, a dialog as input | `screen.*` |
| disguises | `view.as` |
| hidden ores | `world.mask` |
| a text in the reader's own language | a `translatable` component with a resource pack; by the language a client says it has, the plugin tells each group its own |
| sounds and particles that are taken away or changed for everybody | a standing "no" to `sound?` (`{set, area}`), **hot**, at `Game::play_sound`; `send_particles` likewise; or `packet_made?` |
| any packet of a kind taken away or changed for everybody alike: a boss bar's text, an advancement's toast, what `tab_list` says | `packet_made?` |
| every movement, with the order in which packets came (an anti-cheat) | `packet_in?` |
| an exploit is stopped before it is read | what a client may send is bounded by `kPlayBodyLimits` and the handlers; else `packet_in?` |
| to see all that one player is sent | the tap |
| the other side speaks another version, or is a Bedrock client | **not here** ("Left out") |
| a client's mod talks to the server | channels, below |

How the raw doors work is `plugin-border.md`'s ("Raw packets, out and in", "Packets on their way out"). What belongs to the catalogue:

| Event, call | Bukkit's | Where it stands | Mark | An answer may change |
|---|---|---|---|---|
| `packet_in?` | ClientTickEndEvent; ProtocolLib | `Game::take_packet`, ahead of `on_packet`: `{set: 69 kinds, who}`. The body as it came, decrypted and inflated | P, hot | the body - but of what the server keeps an account of (a keep-alive, the answer to a teleport, what was seen of the chat, a click's number) it may be heard and not touched, or the account puts the client out |
| `packet_made?` | ProtocolLib, for everybody alike | `proto/frame.hpp`: `try_write_packet`, `frame_raw`, `frame_stored`; once a packet, whoever is sent it. Not a chunk's, nor its light's: `world.mask`, `view.blocks`. The place is shut | N, hot | the body, or that there is none |
| `packet.send` | ProtocolLib | `Game::broadcast`'s way | N | |
| `packet.tap` | ProtocolLib, for one | `Game::flush`, and where somebody leaves: a player's bytes of a loop, frame by frame. For finding out, and for who watches one suspect; none of the uses above needs it of everybody | N | the body, or that there is none |
| `packet.ping(who, n)`, `ponged=` | (an anti-cheat's own pings) | `ping`, `pong`: both new here | N | |

*What the server never reads* (`kPlayBodyLimits`: six ids, `unread`) a reactor leaves out before it is copied: a set of wanted ids is put out to the
reactors, as the `Door` is. *The delay*: a packet waits for the next loop, 25 ms in the middle and 50 at the most, in the order it came among its
own connection's. An anti-cheat of today's kind goes by that order and by its own pings in between, not by the clock. For one that wants the time as
well, `InHeader::reserved` has room for the microsecond a record was read at; it is filled where a plugin asks for it.

| Call or event | Bukkit's | Binds to |
|---|---|---|
| `channel.open(name)`, `channel.send(whom, name, bytes)`, `channel_said=`, `channels=` | `Messenger`; PlayerRegisterChannelEvent, PlayerUnregisterChannelEvent, PlayerChannelEvent | `custom_payload`, both ways: `ClientSays::take` throws away what is of no channel of vanilla's; `minecraft:register` is read there. **BungeeCord's and Velocity's messages** (send a player on, who is where) are a channel (`bungeecord:main`) and nothing more |
| `cookie.store(who, key, bytes)`, `cookie.ask(who, key) -> ticket` | `storeCookie`, `retrieveCookie` | `store_cookie`, `cookie_request`: new; what is asked is remembered, for an answer that was not asked for puts a client out (`on_packet`) |
| `pack.push(whom, uuid, url, hash, needed, words)`, `pack.pop`, `pack_said=` | `addResourcePack`; PlayerResourcePackStatusEvent | `resource_pack_push`, `_pop`, and their answer: never sent, never read in play; new - and `resource-pack=` of `server.properties` with it. (Who *serves* the file is a web server: a plugin's own, `plugin-life.md`, or elsewhere) |
| `player.links(whom, rows, n)`, `player.report_details` | PlayerLinksSendEvent | `server_links`, `custom_report_details`: new, packets |
| `clicked=` (who, an id, a tag) | PlayerCustomClickEvent | `kCustomClickAction` in `Game::on_packet`, where it is read and logged today: **P**; also in the configuration (`Prelogin::config`) |

Of the 145 packets that a server may send in play this one has a writer for 124. Of the other 21, thirteen are wanted by plugins: `cookie_request`,
`store_cookie`, `custom_payload`, `ping`, `resource_pack_push`, `resource_pack_pop`, `tab_list`, `server_links`, `custom_report_details`,
`custom_chat_completions`, `delete_chat`, `start_configuration`, `server_data`.

## 16. What a plugin finds by name, and what it keeps

**Kept with a thing** - Bukkit's `PersistentDataContainer` of a stack, an entity, a block entity, a player, a chunk, a world - is
`plugin-life.md`'s, "What is kept": four of the six have vanilla's own place and are read by `/data`, a selector (`nbt=`) and a loot table's
condition as well. For a block entity of ours one thing has to be known: a chest or a furnace is kept as what its fields say, and what is no field
is lost; what a plugin adds stands in its `components` (`Game::kept_entry` holds them, its name and its lock beside it).

**By name**: `name.find`, `name.of`, `name.count`, `name.set` (`plugin-border.md`, "Names and numbers") are the registries as they are in this run
(`proto/registries.*`, `proto/tags.*`), those of data packs in them. Bukkit's `Registry`, `Tag`, `Material`, `Keyed` are this and the fifth door.

What Paper calls lifecycle: `RegistryEvents` (a plugin that adds an enchantment, a damage type, a painting, a dialog, as the server starts) and
`LifecycleEvents.DATAPACK_DISCOVERY` are the data pack that the plugin brings in its archive; `LifecycleEvents.TAGS` is a tag file in it;
`LifecycleEvents.COMMANDS` is the manifest. *A pack is read before a world is opened and the module is asked for nothing then*: what a plugin adds
to a registry is a file, not code. One that has to work its files out - from its own configuration - cannot write them into its pack, for that lies
in its archive: it writes another into the world's `datapacks/`, from its own thread and by the grant `write`. They are there with a `/reload` - or,
where a registry is read only as the server starts, with the next start, which is when Bukkit's are too.

### What goes when the plugin goes

`plugin-life.md` ("While it runs") has the list of what an instance leaves behind (`Owned`) and what becomes of what is its own: what it hears, its
commands, timers, tickets, services. Here is what the calls of this file make. Each is a thing with a number, or hangs on one, and is let go of by
the one way beside it. Whoever adds a call that makes one adds a row here.

**When.** At an unload, all of it. At a reload and behind a trap **as the next instance is ready**, which by then has said and shown its own: a loop
later as a rule, so a protection has no gap, and nobody sees a board go and come. Only what wants the instance itself goes at once: a screen of its
own, for nobody would hear a click. And for as long as there is no next one - its start has answered *later*, or the plugin has given up -:

- **standing answers hold, with the areas they go by**: they are data, and want no module. **What a subscription *guards* is a standing "no"** for
  as long (the mechanism is `plugin-border.md`'s). So do the bits of rights, who is hidden, and a mask. A plugin that has given up goes on guarding
  until somebody reloads it or takes it out: that is when they go;
- the rest goes when it has given up: a board that nobody writes any more says what is not so.

| Goes | How |
|---|---|
| standing answers and areas | out of the event's list; out of the index by chunk |
| an ask that waits for it: a login, a line of chat | goes on as if nothing had been said, or as its subscription *guards* |
| boxes | each menu over one is closed, what lies on the cursor goes back to its player. What lay in it is the plugin's to have kept: `box_changed=` tells of every stack that moved |
| bars, sidebars, name tags, a list's header, names and entries in it | taken away; for whom one stood in the place of the server's own, that is told again |
| overlays; who is hidden; other data, other clothes; a border, a time, a weather, a compass of one's own; disguises | the truth is told once more: `block_update`, `Tracker::show_again`, the server's own packet of that kind |
| a mask over ores | frames made with it are made anew as they are next wanted; what was sent stays as it was |
| holds on chunks | the ticket is given back |
| entities that are `unkept` | `Game::remove_entity`, with no loot and no word |
| a mob kind | its mobs have their type's mind again (`Game::make_mind`), and are of the kind once more when it comes back, by the word in their `data` |
| lists that a command's word is completed from; channels | taken out; `minecraft:unregister` |
| the bits of rights | every player's are cleared, and `rights?` is asked of whoever is left. (At a reload and behind a trap the next instance is asked `rights?` ahead of its `enters!(was here)`, and writes over what is there) |

**Stays**, for it is the world's, a player's or a client's: blocks, entities, effects, attributes and their modifiers, modes, objectives, teams,
rules, the border, forced chunks, maps, templates, what was said to `/ban`; a resource pack a client has taken (to take it back means that it loads
for seconds; the next instance knows it by its UUID).

## Every event

Every class under `org.bukkit.event.Event` in paper-api 26.4.1.build.94-beta, by package, and the six of Spigot-API 26.4.1 that Paper has not. *x*:
it can be cancelled there. *Here*: the event of this file with its mark ("part 4": it is `plugin-life.md`'s). *Stands at*: the function, with the
mark of "How to read the tables". *May change*: beside a "no" or a "yes". *Hot, filter*: where it is hot, what keeps it cheap; else what a filter is
worth having by. The whole table was written beside a list of the classes and held against it, and every function in it against the source.

**What it comes to**: 476 classes. 27 are bases that are never called, 7 are another's second name, 4 are a plugin's own life. 13 have nothing here,
each with why. Of the 425 that are left, **389 have their place in the code today** - a line in front of a decision that is one line already -, 28
want one function cut in two or one helper that several writers share, and 8 want what the server does not have: the configuration phase as a place
where a plugin works, channels, resource packs. 56 are hot.

**`org.bukkit.event`** (1)

| Event | x | Here | Stands at | May change | Hot, filter |
|---|---|---|---|---|---|
| Event |  | (base) |  |  |  |

**`org.bukkit.event.block`** (46)

| Event | x | Here | Stands at | May change | Hot, filter |
|---|---|---|---|---|---|
| BellResonateEvent |  | bell= | bell_rings P |  |  |
| BellRingEvent | x | bell? | ring_bell P |  |  |
| BlockBreakEvent | x | block_break? | destroy_block P | drops, experience | of, area, unless right |
| BlockBurnEvent | x | block_burn? | fire_check_burn_out P |  | of, area |
| BlockCanBuildEvent |  | block_place? | place_block: `obstructed`, `can_survive` P | yes where vanilla says no |  |
| BlockCookEvent | x | cook? | Furnace::tick S, tick_campfire P | result | of |
| BlockDamageAbortEvent |  | block_dig= | abort_destroy_block P |  |  |
| BlockDamageEvent | x | block_dig? | handle_block_break_action P | at once | of, area |
| BlockDispenseArmorEvent | x | dispense? | dispense_equipment P | stack |  |
| BlockDispenseEvent | x | dispense? | dispense P | stack, motion | of, area |
| BlockDispenseLootEvent | x | loot? | vault_eject, trial_eject P2 | stacks |  |
| BlockDropItemEvent | x | block_drop? | player_destroy P | stacks |  |
| BlockEvent |  | (base) |  |  |  |
| BlockExpEvent |  | (base) points? | pop_experience P | amount |  |
| BlockExplodeEvent | x | explode? | explode, behind the shuffle P | blocks, drops | by, area |
| BlockFadeEvent | x | block_fade? | 8 places S |  | of, area |
| BlockFertilizeEvent | x | structure_grow? | live_end, grow_crop P2 | blocks |  |
| BlockFormEvent | x | block_form? | 12 places S | state | of, area |
| BlockFromToEvent | x | block_flow?, egg_moves? | spread_to P, teleport_dragon_egg P |  | hot: of, area |
| BlockGrowEvent | x | block_grow? | 9 growers S | state | of, area |
| BlockIgniteEvent | x | block_ignite? | 7 places P7 |  | by, area |
| BlockMultiPlaceEvent | x | block_place? | place_block P (says how many) |  |  |
| BlockPhysicsEvent | x | block_update? | run_next P |  | hot: a standing answer, or of + area |
| BlockPistonEvent | x | (base) piston? |  |  |  |
| BlockPistonExtendEvent | x | piston? | piston_move_blocks P |  | area |
| BlockPistonRetractEvent | x | piston? | piston_move_blocks P |  | area |
| BlockPlaceEvent | x | block_place? | place_block, ahead of set_block P | state | of, area, unless right |
| BlockReceiveGameEvent | x | hears? | sensor_receives P |  | hot: area |
| BlockRedstoneEvent |  | signal? | wire_update_power P; others: use_block?, step_on_block?, block_update? | power | hot: area |
| BlockShearEntityEvent | x | dispense? | shear_somebody P | stacks |  |
| BlockSpreadEvent | x | block_spread? | 6 places P6 | state | of, area |
| BrewingStartEvent |  | cook_starts! | tick_brewing_stand P | ticks |  |
| CampfireStartEvent |  | cook_starts! | use_campfire P | ticks |  |
| CauldronLevelChangeEvent | x | block_form? | 7 writers S | state |  |
| CrafterCraftEvent | x | craft_by_block? | crafter_dispense P | result |  |
| EntityBlockFormEvent | x | block_form? | lay_disk, snow_golem_step P2 |  |  |
| FluidLevelChangeEvent | x | block_flow? | tick_fluid P | state | hot: area |
| InventoryBlockStartEvent |  | (base) cook_starts! |  |  |  |
| LeavesDecayEvent | x | block_fade? | tick_tree S |  | a standing answer |
| MoistureChangeEvent | x | block_form? | tick_farmland S | state | a standing answer |
| NotePlayEvent | x | note? | play_note P | note, instrument |  |
| SculkBloomEvent | x | block_spread? | add_sculk_cursors P | charge |  |
| SignChangeEvent | x | sign_written? | on_sign_update P | lines |  |
| SpongeAbsorbEvent | x | sponge? | remove_water_around P | blocks |  |
| TNTPrimeEvent | x | tnt? | prime_tnt P | fuse | by, area |
| VaultDisplayItemEvent | x | vault? | vault_cycle P | stack |  |

**`org.bukkit.event.command`** (1)

| Event | x | Here | Stands at | May change | Hot, filter |
|---|---|---|---|---|---|
| UnknownCommandEvent |  | command? | run_command: Parsed::error P | what is said |  |

**`org.bukkit.event.enchantment`** (2)

| Event | x | Here | Stands at | May change | Hot, filter |
|---|---|---|---|---|---|
| EnchantItemEvent | x | enchants? | enchant_button P | enchantments, levels |  |
| PrepareItemEnchantEvent | x | enchants? | Menu::enchant_changed S | offers |  |

**`org.bukkit.event.entity`** (76)

| Event | x | Here | Stands at | May change | Hot, filter |
|---|---|---|---|---|---|
| AreaEffectCloudApplyEvent | x | shot_hits? | tick_cloud P | whom | every 5th tick |
| ArrowBodyCountChangeEvent | x | mob_does? | Store::set_arrow_count P | count |  |
| BatToggleSleepEvent | x | mob_does? | mob_bat.cpp P |  |  |
| CreatureSpawnEvent | x | spawn? | check_spawn_rules, make_spawned, spawn_type, summon S | tag | type, why, area |
| CreeperPowerEvent | x | mob_does? | thunder_hit P |  |  |
| EnderDragonChangePhaseEvent | x | mob_does? | dragon_phases.cpp P | phase |  |
| EntityAirChangeEvent | x | air? | breathe P | air | hot: type |
| EntityBreakDoorEvent | x | changes_block? | goals_doors.cpp P |  |  |
| EntityBreedEvent | x | breeds? | Game::breed, behind offspring_of P | points |  |
| EntityChangeBlockEvent | x | changes_block?, block_fall? | `mob_griefing_` in mobs/ S; fall, tick_falling P2 |  | by, area |
| EntityCombustByBlockEvent | x | burns? | took_fire P | seconds |  |
| EntityCombustByEntityEvent | x | burns? | ignite P | seconds |  |
| EntityCombustEvent | x | burns? | ignite, took_fire P2 | seconds |  |
| EntityCreatePortalEvent | x | none: deprecated, and called by nobody (portal_made?) |  |  |  |
| EntityDamageByBlockEvent | x | hurt? | hurt_living P | amount | type, kind of hit, area |
| EntityDamageByEntityEvent | x | hurt?, loses_health? | hurt_living, actually_hurt P2 | amount | type, by, area, unless right |
| EntityDamageEvent | x | hurt?, loses_health? | hurt_living, actually_hurt P2 | amount | type, kind of hit, area |
| EntityDeathEvent | x | dies?, death_drops? | hurt_living P; die S; health | stacks, points | type |
| EntityDismountEvent | x | get_off? | stop_riding P |  |  |
| EntityDropItemEvent | x | item_dropped? | spawn_at_location P | stack | type |
| EntityEnterBlockEvent | x | changes_block? | enter_hive P |  |  |
| EntityEnterLoveModeEvent | x | in_love? | set_in_love P | ticks |  |
| EntityEvent |  | (base) |  |  |  |
| EntityExhaustionEvent | x | eats? | cause_exhaustion P | amount | hot: a standing answer |
| EntityExplodeEvent | x | explode? | explode, behind the shuffle P | blocks, drops | by, area |
| EntityInteractEvent | x | step_on_block? | 7 places P7 |  | hot: of, area |
| EntityKnockbackByEntityEvent | x | thrown_back? | knockback P | vector |  |
| EntityKnockbackEvent | x | thrown_back? | knockback, push P2 | vector |  |
| EntityMountEvent | x | mount? | start_riding P |  |  |
| EntityPickupItemEvent | x | item_taken? | pick_up_items, mob_picks_up P2 |  | hot: item, who |
| EntityPlaceEvent | x | spawn? | place_armor_stand, use_boat, use_minecart_on, use_end_crystal P4 |  |  |
| EntityPortalEnterEvent | x | teleport? | set_inside_portal P |  | hot: type |
| EntityPortalEvent | x | teleport? | go_through_portal, go_through_gateway P2 | place, dimension |  |
| EntityPortalExitEvent | x | teleport? | arrive_here P | motion |  |
| EntityPoseChangeEvent |  | poses= | Store::set_pose P |  |  |
| EntityPotionEffectEvent | x | effect? | add_effect, remove_effect, remove_all_effects, tick_effects P4 | effect | effect, who |
| EntityRegainHealthEvent | x | heals? | heal P | amount |  |
| EntityRemoveEvent |  | gone= | remove_entity P |  | rows |
| EntityResurrectEvent | x | dies? | death_protection P |  |  |
| EntityShootBowEvent | x | mob_does?, uses? | shoot_projectiles, perform_ranged_attack P2 | stack, used up |  |
| EntitySpawnEvent | x | spawn? | fifteen makers S | tag | type, why, area |
| EntitySpellCastEvent | x | mob_does? | spells.hpp P |  |  |
| EntityTameEvent | x | tamed? | tame_by P |  |  |
| EntityTargetEvent | x | targets? | set_target P | whom | type, kind |
| EntityTargetLivingEntityEvent | x | targets? | set_target P | whom | type, kind |
| EntityTeleportEvent | x | teleport? | teleport, random_teleport, shulker_teleport, teleport_to_owner P4 | place | type |
| EntityToggleGlideEvent | x | glides? | on_player_command P |  |  |
| EntityToggleSwimEvent | x | swims? | update_swimming P |  |  |
| EntityTransformEvent | x | becomes? | convert_mob and three more P4 |  |  |
| EntityUnleashEvent | x | lead_ends? | let_go (leashes.cpp), lead_snaps P | whether the lead drops |  |
| ExpBottleEvent | x | shot_hits? | experience_bottle_hit P | points |  |
| ExplosionPrimeEvent | x | explosion_starts? | explode, first lines P | radius, fire | by |
| FireworkExplodeEvent | x | shot_hits? | explode_rocket P |  |  |
| FoodLevelChangeEvent | x | eats? | tick_food, consume_it, eat_cake P3 | level |  |
| HorseJumpEvent | x | mob_does? | horse_jumps P | power |  |
| ItemDespawnEvent | x | item_gone? | tick_item: item_expires P |  | a standing answer |
| ItemMergeEvent | x | items_merge? | merge_item P |  | hot: a standing answer |
| ItemSpawnEvent | x | spawn? | add_item S |  | hot: item, area |
| LingeringPotionSplashEvent | x | shot_hits? | lingering_cloud P |  |  |
| PiglinBarterEvent | x | mob_does?, loot? | mob_piglins.cpp P | stacks |  |
| PigZapEvent | x | becomes? | pig_struck P |  |  |
| PigZombieAngerEvent | x | targets? | zombified_piglin_set_target P | ticks |  |
| PlayerDeathEvent | x | death_drops? | player_dies S | stacks, points, keep, message |  |
| PlayerLeashEntityEvent | x | lead? | leash_interact, lead_to P |  |  |
| PotionSplashEvent | x | shot_hits? | splash_effects P | whom, how much |  |
| ProjectileHitEvent | x | shot_hits? | shot_hit_entity, shot_hit_block P2 | flies on | type |
| ProjectileLaunchEvent | x | spawn? | add_shot P | motion | type |
| SheepDyeWoolEvent | x | use_entity? | mob_interact P | colour |  |
| SheepRegrowWoolEvent | x | mob_does? | mob_ate P |  |  |
| SlimeSplitEvent | x | mob_does? | mob_cubes.cpp P | count |  |
| SpawnerSpawnEvent | x | spawn? | make_spawned P | tag | type, area |
| StriderTemperatureChangeEvent | x | mob_does? | set_suffocating P |  |  |
| TrialSpawnerSpawnEvent | x | spawn? | trial_spawn_mob P | tag |  |
| VillagerAcquireTradeEvent | x | learns_trade? | add_offers P | offer |  |
| VillagerCareerChangeEvent | x | career? | Villagers::set_profession P | profession |  |
| VillagerReplenishTradeEvent | x | restocks? | Villagers::restock P |  |  |

**`org.bukkit.event.hanging`** (4)

| Event | x | Here | Stands at | May change | Hot, filter |
|---|---|---|---|---|---|
| HangingBreakByEntityEvent | x | hurt_thing? | take_down P |  | by, area |
| HangingBreakEvent | x | hurt_thing? | hung_goes, take_down P2 |  | area |
| HangingEvent |  | (base) |  |  |  |
| HangingPlaceEvent | x | spawn? | hang_item P |  | area |

**`org.bukkit.event.inventory`** (24)

| Event | x | Here | Stands at | May change | Hot, filter |
|---|---|---|---|---|---|
| BrewEvent | x | cook? | brew P | stacks |  |
| BrewingStandFuelEvent | x | fuel? | tick_brewing_stand P | fuel |  |
| CraftItemEvent | x | crafted? | Menu::on_take, MenuWorld::crafted S | stack |  |
| FurnaceBurnEvent | x | fuel? | Furnace::tick: the fuel is asked of the game already P | ticks |  |
| FurnaceExtractEvent |  | crafted? | furnace_taken P | points |  |
| FurnaceSmeltEvent | x | cook? | Furnace::tick, which knows no game S | result |  |
| FurnaceStartSmeltEvent |  | cook_starts! | Furnace::tick S | ticks |  |
| HopperInventorySearchEvent |  | hopper_move? | sucker_view, container_at P | whose | hot: area |
| InventoryClickEvent | x | click?, button= | on_container_click P | the click is not done | kind of menu |
| InventoryCloseEvent |  | closes= | close_menu P |  |  |
| InventoryCreativeEvent | x | click? | on_creative_slot P | stack |  |
| InventoryDragEvent | x | click? | on_container_click P |  |  |
| InventoryEvent |  | (base) |  |  |  |
| InventoryInteractEvent | x | (base) click? |  |  |  |
| InventoryMoveItemEvent | x | hopper_move? | hopper_try_move, hopper_suck, hopper_eject, dispenser_insert P4 | stack | hot: a standing answer, area |
| InventoryOpenEvent | x | opens? | open_menu P | title | kind of menu, area |
| InventoryPickupItemEvent | x | hopper_move? | hopper_take_item_entity P |  | hot: area |
| PrepareAnvilEvent |  | result? | Menu: combine, by MenuWorld S | result, cost |  |
| PrepareGrindstoneEvent |  | result? | Menu::station_changed S | result |  |
| PrepareInventoryResultEvent |  | (base) result? |  |  |  |
| PrepareItemCraftEvent |  | result? | the grid's result S | result |  |
| PrepareSmithingEvent |  | result? | Menu::station_changed S | result |  |
| SmithItemEvent | x | crafted? | Menu::on_take S |  |  |
| TradeSelectEvent | x | trades? | on_select_trade P |  |  |

**`org.bukkit.event.player`** (73)

| Event | x | Here | Stands at | May change | Hot, filter |
|---|---|---|---|---|---|
| AsyncPlayerChatEvent | x | chat? | on_chat P | readers, name, type, shown |  |
| AsyncPlayerChatPreviewEvent | x | none: the protocol has no preview any more |  |  |  |
| AsyncPlayerPreLoginEvent |  | login? | Prelogin::finish_login P | no with a text; yes past the door; skin; UUID; first values of its data |  |
| PlayerAdvancementDoneEvent |  | advanced! | reward_advancement P | what is said |  |
| PlayerAnimationEvent | x | swings? | on_punch P |  |  |
| PlayerArmorStandManipulateEvent | x | use_entity? | use_armor_stand P |  |  |
| PlayerAttemptPickupItemEvent | x | item_taken? | pick_up_items P |  | hot: item, who |
| PlayerBedEnterEvent | x | sleeps? | start_sleep_in_bed P | reason |  |
| PlayerBedLeaveEvent | x | rises? | get_up P | sets the place to come back to |  |
| PlayerBucketEmptyEvent | x | uses? | empty_bucket P | stack | area |
| PlayerBucketEntityEvent | x | use_entity? | take_into_bucket P |  |  |
| PlayerBucketEvent | x | (base) uses? |  |  |  |
| PlayerBucketFillEvent | x | uses? | use_bucket: pickup_block P | stack | area |
| PlayerBucketFishEvent | x | = PlayerBucketEntityEvent |  |  |  |
| PlayerChangedMainHandEvent |  | options= | on_client_information P |  |  |
| PlayerChangedWorldEvent |  | enters!, leaves! | Game::settle; Game::leave P2 |  |  |
| PlayerChannelEvent |  | (base) channels= |  |  |  |
| PlayerChatEvent | x | chat? | on_chat P |  |  |
| PlayerChatTabCompleteEvent |  | suggests? | answer_suggestions P | texts |  |
| PlayerCommandPreprocessEvent | x | command? | on_chat_command P | line | word |
| PlayerCommandSendEvent |  | none: what is seen of the tree is a right | send_commands |  |  |
| PlayerDropItemEvent | x | item_dropped? | Game::drop P | stack |  |
| PlayerEditBookEvent | x | book_written? | on_edit_book P | pages, title |  |
| PlayerEggThrowEvent |  | shot_hits? | egg_hit P | hatches, type, how many |  |
| PlayerEvent |  | (base) |  |  |  |
| PlayerExpChangeEvent |  | points? | give_experience_points P | amount |  |
| PlayerExpCooldownChangeEvent |  | points? | pick_up_orbs P | ticks | hot |
| PlayerFishEvent | x | fishing? | use_fishing_rod, tick_fishing_hook, draw_in_hook P3 | points, catch |  |
| PlayerGameModeChangeEvent | x | mode? | set_game_mode P |  |  |
| PlayerHarvestBlockEvent | x | use_block?, loot? | pick_berries P | stacks |  |
| PlayerHideEntityEvent |  | none: a plugin's own doing (view.hide) |  |  |  |
| PlayerInputEvent |  | keys= | on_player_input P |  | hot |
| PlayerInteractAtEntityEvent | x | use_entity? | on_interact P (says where) |  |  |
| PlayerInteractEntityEvent | x | use_entity? | on_interact P |  | type, area, unless right |
| PlayerInteractEvent | x | use_block?, hit_block?, uses?, step_on_block? | on_use_item_on, handle_block_break_action, on_use_item P3 | the block's part, the stack's part | of, area, unless right |
| PlayerItemBreakEvent |  | broke= | item_broke P |  |  |
| PlayerItemConsumeEvent | x | eats? | complete_using P | stack, what is left |  |
| PlayerItemDamageEvent | x | wears? | hurt_and_break, wear_stack P2 | amount | hot: item |
| PlayerItemHeldEvent | x | slot? | on_packet: kSetCarriedItem P |  |  |
| PlayerItemMendEvent | x | points? | repair_player_items P | amount |  |
| PlayerJoinEvent |  | join?, enters! | finish_join; behind it, ahead of run_strays P2 | what is said, where |  |
| PlayerKickEvent | x | kick? | Game::kick P | reason, what is said |  |
| PlayerLevelChangeEvent |  | level= | give_experience_levels P |  |  |
| PlayerLinksSendEvent |  | configures? | Prelogin::config N | links |  |
| PlayerLocaleChangeEvent |  | options= | on_client_information P (the language is not kept today) |  |  |
| PlayerLoginEvent |  | login? | Prelogin::finish_login, Hub::on_join P2 | no with a text |  |
| PlayerMoveEvent | x | player_move? | on_move, behind its checks P | place | hot: another block, an area's edge |
| PlayerPickupArrowEvent | x | item_taken? | pick_up_arrows P |  |  |
| PlayerPickupItemEvent | x | item_taken? | pick_up_items P |  | hot: item, who |
| PlayerPortalEvent | x | crosses?, teleport? | mark_leaving, go_through_portal P2 | dimension, place, builds |  |
| PlayerPreLoginEvent |  | login? | as AsyncPlayerPreLoginEvent |  |  |
| PlayerQuitEvent |  | leaves! | Game::remove_player, first line P | what is said |  |
| PlayerRecipeBookClickEvent |  | crafted? | on_place_recipe P | recipe |  |
| PlayerRecipeBookSettingsChangeEvent |  | book_open= | on_recipe_book_settings P |  |  |
| PlayerRecipeDiscoverEvent | x | learns? | award_recipes P | shown or not |  |
| PlayerRegisterChannelEvent |  | channels= | ClientSays::take N |  |  |
| PlayerResourcePackStatusEvent |  | pack_said= | on_packet N (nobody reads it) |  |  |
| PlayerRespawnEvent |  | respawns? | Game::respawn P | place |  |
| PlayerRiptideEvent | x | toggles? | release_trident P | motion |  |
| PlayerShearEntityEvent | x | use_entity? | mob_interact: shears P | stacks |  |
| PlayerShowEntityEvent |  | none: a plugin's own doing (view.show) |  |  |  |
| PlayerSignOpenEvent | x | opens? | open_sign_editor P |  |  |
| PlayerSpawnChangeEvent | x | respawns? | where Player::respawn is set P3 | place |  |
| PlayerStatisticIncrementEvent | x | counts= | count_stat P |  | hot: rows, which |
| PlayerSwapHandItemsEvent | x | swaps? | on_swap_hands P | stacks |  |
| PlayerTakeLecternBookEvent | x | use_block? | lectern_button P |  |  |
| PlayerTeleportEvent | x | teleport? | Game::teleport, teleport_across P2 | place |  |
| PlayerToggleFlightEvent | x | toggles? | on_packet: kPlayerAbilities P |  |  |
| PlayerToggleSneakEvent | x | toggles? | on_player_input P |  |  |
| PlayerToggleSprintEvent | x | toggles? | on_player_command: set_sprinting P |  |  |
| PlayerUnleashEntityEvent | x | lead_ends? | let_go, shear_leads P | whether the lead drops |  |
| PlayerUnregisterChannelEvent |  | channels= | ClientSays::take N |  |  |
| PlayerVelocityEvent | x | thrown_back? | flag::kSyncVelocity of a player P | motion |  |

**`org.bukkit.event.raid`** (5)

| Event | x | Here | Stands at | May change | Hot, filter |
|---|---|---|---|---|---|
| RaidEvent |  | (base) |  |  |  |
| RaidFinishEvent |  | raid? | win_raid P |  |  |
| RaidSpawnWaveEvent |  | raid? | spawn_wave P |  |  |
| RaidStopEvent |  | raid? | stop_raid P |  |  |
| RaidTriggerEvent | x | raid? | create_or_extend_raid P |  |  |

**`org.bukkit.event.server`** (14)

| Event | x | Here | Stands at | May change | Hot, filter |
|---|---|---|---|---|---|
| BroadcastMessageEvent | x | said= | broadcast_system P |  |  |
| MapInitializeEvent |  | map_made= | new_map, load_maps P |  |  |
| PluginDisableEvent |  | part 4: unload, stop | an instance's own life |  |  |
| PluginEnableEvent |  | part 4: the start | an instance's own life |  |  |
| PluginEvent |  | (base) |  |  |  |
| RemoteServerCommandEvent | x | command? | run_console P | line |  |
| ServerCommandEvent | x | command? | run_console P | line |  |
| ServerEvent |  | (base) |  |  |  |
| ServerListPingEvent |  | the status, said ahead; ping? | Prelogin::status P, ahead as data | all but the address | by host |
| ServerLoadEvent |  | the start (part 4) | Hub::start_games P |  |  |
| ServiceEvent |  | (base) part 4 |  |  |  |
| ServiceRegisterEvent |  | part 4: services |  |  |  |
| ServiceUnregisterEvent |  | part 4: services |  |  |  |
| TabCompleteEvent | x | suggests? | answer_suggestions P | texts |  |

**`org.bukkit.event.vehicle`** (11)

| Event | x | Here | Stands at | May change | Hot, filter |
|---|---|---|---|---|---|
| VehicleBlockCollisionEvent |  | bumps= | tick_boat, tick_minecart: phys P2 |  | hot: type |
| VehicleCollisionEvent |  | (base) |  |  |  |
| VehicleCreateEvent | x | spawn? | make_boat, use_minecart_on S |  |  |
| VehicleDamageEvent | x | hurt_thing? | hurt_vehicle P | amount |  |
| VehicleDestroyEvent | x | hurt_thing? | destroy_vehicle P |  |  |
| VehicleEnterEvent | x | mount? | start_riding P |  |  |
| VehicleEntityCollisionEvent | x | pushes? | cart_pushed, boat_pushed P2 |  | hot: a standing answer |
| VehicleEvent |  | (base) |  |  |  |
| VehicleExitEvent | x | get_off? | stop_riding P |  |  |
| VehicleMoveEvent |  | moved= | store_motion P |  | hot: another block, an area's edge |
| VehicleUpdateEvent |  | none: a tick of each vehicle, for whoever polls (entity.read) |  |  |  |

**`org.bukkit.event.weather`** (4)

| Event | x | Here | Stands at | May change | Hot, filter |
|---|---|---|---|---|---|
| LightningStrikeEvent | x | lightning? | strike_lightning P |  |  |
| ThunderChangeEvent | x | weather? | tick_weather, set_weather P2 |  |  |
| WeatherChangeEvent | x | weather? | tick_weather, set_weather P2 |  |  |
| WeatherEvent |  | (base) |  |  |  |

**`org.bukkit.event.world`** (20)

| Event | x | Here | Stands at | May change | Hot, filter |
|---|---|---|---|---|---|
| AsyncStructureGenerateEvent |  | none: a structure is made on a worker (rule 12); its processors are a pack's |  |  |  |
| AsyncStructureSpawnEvent | x | none: as above; which structures there are, a pack says |  |  |  |
| ChunkEvent |  | (base) |  |  |  |
| ChunkLoadEvent |  | chunks= | Game::chunk_ready P |  | rows |
| ChunkPopulateEvent |  | chunk_new! | spawn_pending_chunks P |  |  |
| ChunkUnloadEvent |  | chunks=, chunk_goes! | Game::save_chunk of one that leaves P | that it is not written | rows |
| ClockTimeSkipEvent | x | time_skips? | tick_sleep_status, /time P2 | how far |  |
| EntitiesLoadEvent |  | spawned= | read_entities P |  | rows |
| EntitiesUnloadEvent |  | gone=, entity_goes! | take_group P |  | rows |
| GenericGameEvent | x | heard_event= | game_event P |  | hot: event, area |
| LootGenerateEvent | x | loot? | fill_loot P | stacks | table |
| PortalCreateEvent | x | portal_made? | light_nether_portal, create_portal, create_end_platform P3 |  |  |
| SpawnChangeEvent |  | spawn_moved= | set_world_spawn P |  |  |
| StructureGrowEvent | x | structure_grow? | live_end: its list P | blocks | of, area |
| TimeSkipEvent | x | time_skips? | tick_sleep_status, /time P2 | how far |  |
| WorldEvent |  | (base) |  |  |  |
| WorldInitEvent |  | the start (part 4) | Game::run P |  |  |
| WorldLoadEvent |  | the start (part 4) | Game::run P |  |  |
| WorldSaveEvent |  | saves (part 4) | begin_saves P |  |  |
| WorldUnloadEvent | x | stop (part 4) | stop_with_the_hub P |  |  |

**`org.spigotmc.event.player`** (1)

| Event | x | Here | Stands at | May change | Hot, filter |
|---|---|---|---|---|---|
| PlayerSpawnLocationEvent |  | join? | finish_join P | place |  |

**`com.destroystokyo.paper.event.block`** (4)

| Event | x | Here | Stands at | May change | Hot, filter |
|---|---|---|---|---|---|
| AnvilDamagedEvent | x | wears? | anvil_taken P | state |  |
| BeaconEffectEvent | x | beacon_gives? | beacon_effects P | effect |  |
| BlockDestroyEvent | x | block_break? (by nobody) | break_block P | drops, effect | of, area |
| TNTPrimeEvent | x | = org.bukkit's |  |  |  |

**`com.destroystokyo.paper.event.brigadier`** (3)

| Event | x | Here | Stands at | May change | Hot, filter |
|---|---|---|---|---|---|
| AsyncPlayerSendCommandsEvent |  | none: what is seen of the tree is a right | send_commands |  |  |
| AsyncPlayerSendSuggestionsEvent | x | suggests? | answer_suggestions P | texts |  |
| CommandRegisteredEvent | x | none: commands stand in manifests |  |  |  |

**`com.destroystokyo.paper.event.entity`** (32)

| Event | x | Here | Stands at | May change | Hot, filter |
|---|---|---|---|---|---|
| CreeperIgniteEvent | x | mob_does? | creeper_tick, mob_interact P2 | fuse |  |
| EnderDragonFireballHitEvent | x | shot_hits? | dragon_fireball_hit P |  |  |
| EnderDragonFlameEvent | x | mob_does? | dragon_phases.cpp P |  |  |
| EnderDragonShootFireballEvent | x | mob_does? | shoot_dragon_fireball P |  |  |
| EndermanAttackPlayerEvent | x | targets? | stared_at_by P |  |  |
| EndermanEscapeEvent | x | teleport? | enderman_teleport P |  |  |
| EntityAddToWorldEvent |  | spawned= | behind tracker_.spawn S |  | rows |
| EntityJumpEvent | x | jumps? | ai::jump_control P |  | hot: type, kind |
| EntityKnockbackByEntityEvent | x | thrown_back? | knockback P | vector |  |
| EntityPathfindEvent | x | path? | ai::nav_move_to P |  | hot: type, kind |
| EntityRemoveFromWorldEvent |  | gone= | remove_entity P |  | rows |
| EntityTeleportEndGatewayEvent | x | teleport? | go_through_gateway P | place |  |
| EntityZapEvent | x | becomes? | thunder_hit P |  |  |
| ExperienceOrbMergeEvent | x | items_merge? | merge_into_orb, scan_orb_merges P2 |  | a standing answer |
| PhantomPreSpawnEvent | x | spawn? | tick_phantom_spawner P |  | a standing answer |
| PlayerNaturallySpawnCreaturesEvent | x | natural_spawn? | tick_spawning P | how far | a standing answer |
| PreCreatureSpawnEvent | x | spawn? | check_spawn_rules P |  | type, area |
| PreSpawnerSpawnEvent | x | spawn? | spawner_tick P |  | type, area |
| ProjectileCollideEvent | x | shot_hits? | shot_hit_entity P | flies on |  |
| SkeletonHorseTrapEvent | x | mob_does? | spring_trap P |  |  |
| SlimeChangeDirectionEvent | x | mob_does? | mob_cubes.cpp P | turn | hot: kind |
| SlimePathfindEvent | x | (base) path? |  |  |  |
| SlimeSwimEvent | x | mob_does? | mob_cubes.cpp P |  | hot: kind |
| SlimeTargetLivingEntityEvent | x | targets? | mob_cubes.cpp P |  |  |
| SlimeWanderEvent | x | mob_does? | mob_cubes.cpp P |  | hot: kind |
| ThrownEggHatchEvent |  | shot_hits? | egg_hit P | hatches, type, how many |  |
| TurtleGoHomeEvent | x | path? | mob_turtle.cpp P |  |  |
| TurtleLayEggEvent | x | mob_does? | mob_turtle.cpp P | count |  |
| TurtleStartDiggingEvent | x | mob_does? | mob_turtle.cpp P |  |  |
| WitchConsumePotionEvent | x | mob_does? | mob_witch.cpp P | stack |  |
| WitchReadyPotionEvent | x | mob_does? | mob_witch.cpp P | stack |  |
| WitchThrowPotionEvent | x | mob_does? | mob_witch.cpp P | stack |  |

**`com.destroystokyo.paper.event.inventory`** (2)

| Event | x | Here | Stands at | May change | Hot, filter |
|---|---|---|---|---|---|
| PrepareGrindstoneEvent |  | = org.bukkit's |  |  |  |
| PrepareResultEvent |  | (base) result? |  |  |  |

**`com.destroystokyo.paper.event.player`** (19)

| Event | x | Here | Stands at | May change | Hot, filter |
|---|---|---|---|---|---|
| IllegalPacketEvent |  | none: "not used" in Paper itself (kick?, with the reason) |  |  |  |
| PlayerAdvancementCriterionGrantEvent | x | advances? | award_criterion P |  |  |
| PlayerArmorChangeEvent |  | worn_changed= | equipment_changed P |  | rows |
| PlayerAttackEntityCooldownResetEvent | x | attack? | Game::attack P |  |  |
| PlayerClientOptionsChangeEvent |  | options= | on_client_information P (six of its nine fields are not kept today) |  |  |
| PlayerConnectionCloseEvent |  | closed= | Hub::on_leave P |  |  |
| PlayerElytraBoostEvent | x | uses? | use_rocket P | used up |  |
| PlayerHandshakeEvent | x | login? | Prelogin: forwarding is the server's own (proxies.md) |  |  |
| PlayerJumpEvent | x | player_move? (says that it jumped) | on_move P |  | hot |
| PlayerLaunchProjectileEvent | x | spawn? | throw_item P | used up |  |
| PlayerPickupExperienceEvent | x | item_taken? | pick_up_orbs P |  | hot: who |
| PlayerPostRespawnEvent |  | respawned= | Game::respawn P |  |  |
| PlayerReadyArrowEvent | x | uses? | ammo_at P | which stack |  |
| PlayerRecipeBookClickEvent | x | crafted? | on_place_recipe P | recipe |  |
| PlayerSetSpawnEvent | x | respawns? | where Player::respawn is set P3 | place, what is said |  |
| PlayerStartSpectatingEntityEvent | x | spectates? | set_camera P |  |  |
| PlayerStopSpectatingEntityEvent | x | spectates? | set_camera, drop_camera P2 |  |  |
| PlayerTeleportEndGatewayEvent | x | teleport? | go_through_gateway P | place |  |
| PlayerUseUnknownEntityEvent |  | unknown_used= | on_attack, on_interact P2 |  |  |

**`com.destroystokyo.paper.event.profile`** (5)

| Event | x | Here | Stands at | May change | Hot, filter |
|---|---|---|---|---|---|
| FillProfileEvent |  | profile.set, ahead | server/profiles.* P |  |  |
| LookupProfileEvent |  | profile.set, ahead | server/names.* P |  |  |
| PreFillProfileEvent |  | profile.set, ahead | server/profiles.*, ahead as data P | textures |  |
| PreLookupProfileEvent |  | profile.set, ahead | server/names.*, ahead as data P | UUID |  |
| ProfileWhitelistVerifyEvent |  | login? | refusal (access.cpp) P | yes, text |  |

**`com.destroystokyo.paper.event.server`** (7)

| Event | x | Here | Stands at | May change | Hot, filter |
|---|---|---|---|---|---|
| AsyncTabCompleteEvent | x | suggests? | answer_suggestions P | texts |  |
| GS4QueryEvent |  | the status, said ahead | remote_console.cpp, ahead as data P | fields |  |
| PaperServerListPingEvent | x | the status, said ahead; ping? | Prelogin::status P, ahead as data | all | by host |
| ServerExceptionEvent |  | none: what goes wrong in a module is said to it and to the log (parts 1, 2) |  |  |  |
| ServerTickEndEvent |  | tick_ends (part 4) | Game::run, ahead of leave_marked P |  | each tick |
| ServerTickStartEvent |  | tick (part 4) | Game::run P |  | each tick |
| WhitelistToggleEvent |  | whitelisted= | Hub::on_access P |  |  |

**`com.destroystokyo.paper.loottable`** (1)

| Event | x | Here | Stands at | May change | Hot, filter |
|---|---|---|---|---|---|
| LootableInventoryReplenishEvent | x | loot? | unpack_loot P (a table is used once here: filling again is loot.fill) |  |  |

**`io.papermc.paper.event.block`** (15)

| Event | x | Here | Stands at | May change | Hot, filter |
|---|---|---|---|---|---|
| BeaconActivatedEvent |  | beacon= | beacon_levels P |  |  |
| BeaconDeactivatedEvent |  | beacon= | beacon_levels, beacon_freed P2 |  |  |
| BellRevealRaiderEvent | x | = BellResonateEvent |  |  |  |
| BellRingEvent |  | = org.bukkit's |  |  |  |
| BlockBreakBlockEvent |  | block_break? (by a block) | break_block: from pistons.cpp, fluids.cpp P | drops | of, area |
| BlockBreakProgressUpdateEvent |  | block_dig= | increment_destroy_progress P |  | hot: area |
| BlockFailedDispenseEvent |  | dispense? (of nothing) | dispense_from P | heard or not |  |
| BlockLockCheckEvent |  | use_block? | Game::unlocks P | opens, key, words |  |
| BlockPreDispenseEvent | x | dispense? | dispense_from P | which slot |  |
| CompostItemEvent |  | use_block?, hopper_move? | Game::compost P | rises or not |  |
| DragonEggFormEvent | x | block_form? | fight_dragon_killed P |  |  |
| JukeboxPlaylistAdvanceEvent | x | jukebox_next? | jukebox_advance P | which slot |  |
| PlayerShearBlockEvent | x | use_block?, loot? | use_shears, carve (block_entities.cpp) P | stacks |  |
| TargetHitEvent | x | shot_hits? | shot_hits_block P | signal |  |
| VaultChangeStateEvent | x | vault? | vault_set_state P |  |  |

**`io.papermc.paper.event.connection`** (1)

| Event | x | Here | Stands at | May change | Hot, filter |
|---|---|---|---|---|---|
| PlayerConnectionValidateLoginEvent |  | login? | Prelogin::may_come_in, cut in two; Hub::on_join P2 | no with a text |  |

**`io.papermc.paper.event.connection.configuration`** (4)

| Event | x | Here | Stands at | May change | Hot, filter |
|---|---|---|---|---|---|
| AsyncPlayerConnectionConfigureEvent |  | configures? | Prelogin::config N | waits |  |
| PlayerCodeOfConductSendEvent |  | configures? | Prelogin::config N | text |  |
| PlayerConnectionInitialConfigureEvent |  | configures? | Prelogin::config N |  |  |
| PlayerConnectionReconfigureEvent |  | configures?, again | N |  |  |

**`io.papermc.paper.event.entity`** (33)

| Event | x | Here | Stands at | May change | Hot, filter |
|---|---|---|---|---|---|
| ElderGuardianAppearanceEvent | x | effect? | mob_guardians.cpp P |  |  |
| EntityAttemptSmashAttackEvent |  | attack? | can_smash P | yes, no |  |
| EntityAttemptSpinAttackEvent | x | attack? | spin_interaction P |  |  |
| EntityBreakByEntityEvent | x | hurt_thing? | take_down, hurt_hung P2 |  | by, area |
| EntityBreakEvent | x | hurt_thing? | hung_goes P |  | area |
| EntityCollideWithEntityEvent | x | pushes? | push_entities P |  | hot: a standing answer, or type + area |
| EntityCompostItemEvent | x | use_block? | Game::compost P |  |  |
| EntityConstructEvent | x | golem_built? | try_spawn_golem, try_spawn_wither P2 |  |  |
| EntityDamageItemEvent | x | wears? | Game::wear P | amount | hot: item |
| EntityDyeEvent | x | use_entity? | mob_interact P | colour |  |
| EntityEffectTickEvent | x | effect? | apply_effect_tick P |  | hot: effect |
| EntityEquipmentChangedEvent |  | worn_changed= | equipment_changed P |  | rows |
| EntityFertilizeEggEvent | x | breeds? | Game::breed P | points |  |
| EntityIgniteEvent | x | tnt?, mob_does? | prime_tnt, light_cart, creeper_tick P3 | fuse |  |
| EntityInsideBlockEvent | x | step_on_block? | entity_inside, phys: kInside* P2 |  | hot: of, area |
| EntityKnockbackEvent | x | thrown_back? | knockback, push P2 | vector |  |
| EntityLandEvent | x | lands? | fall_on P | how far it fell | hot: type |
| EntityLoadCrossbowEvent | x | mob_does?, uses? | load_crossbow P | used up |  |
| EntityLungeEvent | x | attack? | post_piercing_attack P | power |  |
| EntityMoveEvent | x | moved= | store_motion P |  | hot: another block, an area's edge, type |
| EntityPortalReadyEvent | x | teleport? | handle_portal P | dimension |  |
| EntityPotentSulfurLaunchEvent |  | mob_does? | geyser_launch P |  |  |
| EntityPushedByEntityAttackEvent | x | thrown_back? | knockback, extra_knockback P2 | vector |  |
| EntityToggleSitEvent | x | mob_does? | set_sits, camel_sit_down P2 |  |  |
| FishHookStateChangeEvent |  | fishing? | tick_fishing_hook P |  |  |
| ItemTransportingEntitySortEvent |  | mob_does? | mob_copper_golem.cpp P | yes, no |  |
| ItemTransportingEntityValidateTargetEvent |  | mob_does? | mob_copper_golem.cpp P | yes, no |  |
| PufferFishStateChangeEvent | x | mob_does? | mob_fish.cpp P |  |  |
| ShulkerDuplicateEvent | x | spawn? | shulker_hit_by_bullet P |  |  |
| SulfurCubeSwallowItemEvent | x | use_entity? | mob_sulfur_cube.cpp P | stack |  |
| TameableDeathMessageEvent | x | death_drops? | tell_owner_of_death P | message |  |
| WardenAngerChangeEvent | x | targets? | warden_anger.hpp P | anger |  |
| WaterBottleSplashEvent | x | shot_hits? | potion_hit P | whom |  |

**`io.papermc.paper.event.inventory`** (4)

| Event | x | Here | Stands at | May change | Hot, filter |
|---|---|---|---|---|---|
| ItemCraftedEvent |  | crafted= | Menu::on_take S |  |  |
| PlayerBundleItemSelectEvent |  | click? | on_bundle_item_selected P |  |  |
| PrepareHopperTransferEvent |  | hopper_move? | hopper_suck, hopper_eject P2 | which slots | hot: area |
| TradeResultUpdateEvent |  | trade_ready= | merchant_menu.cpp S |  |  |

**`io.papermc.paper.event.packet`** (4)

| Event | x | Here | Stands at | May change | Hot, filter |
|---|---|---|---|---|---|
| ClientTickEndEvent |  | packet_in? | on_packet: kClientTickEnd P |  | hot |
| PlayerChunkLoadEvent |  | sent= | send_chunks P |  | hot: rows |
| PlayerChunkUnloadEvent |  | sent= | forget_view P |  | hot: rows |
| UncheckedSignChangeEvent | x | sign_written? | on_sign_update, first lines P |  |  |

**`io.papermc.paper.event.player`** (43)

| Event | x | Here | Stands at | May change | Hot, filter |
|---|---|---|---|---|---|
| AbstractChatEvent | x | (base) chat? |  |  |  |
| AbstractRespawnEvent |  | (base) respawns? |  |  |  |
| AsyncChatCommandDecorateEvent | x | chat? | Commands::chat_message P | shown |  |
| AsyncChatDecorateEvent | x | chat? | on_chat P | shown |  |
| AsyncChatEvent | x | chat? | on_chat P | readers, name, type, shown |  |
| AsyncPlayerSpawnLocationEvent |  | login?, join? | Hub::advance_joins, newcomer_waits P2 | dimension, place |  |
| CartographyItemEvent | x | crafted? | map_crafted S |  |  |
| ChatEvent | x | chat? | on_chat P |  |  |
| PlayerAdvancementCriterionRevokeEvent | x | advances? | revoke_criterion P |  |  |
| PlayerAdvancementRevokeEvent |  | advances? | revoke_criterion P |  |  |
| PlayerArmSwingEvent | x | swings? | on_punch P |  |  |
| PlayerBedFailEnterEvent | x | sleeps? | start_sleep_in_bed: what it answers P | words, blows up |  |
| PlayerChangeBeaconEffectEvent | x | beacon? | on_set_beacon P | effects, used up |  |
| PlayerClientLoadedWorldEvent |  | loaded= | on_packet: kPlayerLoaded P |  |  |
| PlayerCustomClickEvent |  | clicked= | on_packet: kCustomClickAction P |  | id |
| PlayerDeepSleepEvent | x | sleeps_deeply? | update_sleeping_player_list P |  |  |
| PlayerFailMoveEvent |  | move_failed? | moved_too_quickly, put_back P2 | yes: it moved all the same |  |
| PlayerFlowerPotManipulateEvent | x | use_block? | use_pot P |  |  |
| PlayerInsertLecternBookEvent | x | use_block? | use_lectern P | stack |  |
| PlayerInventorySlotChangeEvent |  | slot_changed= | Criteria::look P |  | hot: rows |
| PlayerItemCooldownEvent | x | uses? | add_cooldown P | ticks |  |
| PlayerItemFrameChangeEvent | x | use_entity? | use_frame, hurt_hung P2 | stack |  |
| PlayerItemGroupCooldownEvent | x | uses? | add_cooldown P | ticks |  |
| PlayerLecternPageChangeEvent | x | book_page? | lectern_button P | page |  |
| PlayerLoomPatternSelectEvent | x | result? | on_container_button P | pattern |  |
| PlayerMapFilledEvent |  | uses? | use_empty_map P | stack |  |
| PlayerNameEntityEvent | x | use_entity? | name_with_tag P | name, stays |  |
| PlayerOpenSignEvent | x | opens? | open_sign_editor P |  |  |
| PlayerPickBlockEvent | x | uses? | on_pick_block P | slots |  |
| PlayerPickEntityEvent | x | uses? | on_pick_entity P | slots |  |
| PlayerPickItemEvent | x | uses? | pick_item P | slots |  |
| PlayerPurchaseEvent | x | trades? | merchant_traded P | offer, counts, points |  |
| PlayerServerFullCheckEvent |  | login? | Prelogin::may_come_in P | yes, text |  |
| PlayerShieldDisableEvent | x | wears? | disables_blocking P | ticks |  |
| PlayerSignCommandPreprocessEvent | x | command? | signs.cpp P | line |  |
| PlayerStonecutterRecipeSelectEvent | x | result? | on_container_button P | recipe |  |
| PlayerStopUsingItemEvent |  | stops_using= | stop_using, release_using P2 |  |  |
| PlayerSwapWithEquipmentSlotEvent | x | swaps? | use_equippable P |  |  |
| PlayerToggleEntityAgeLockEvent | x | use_entity? | lock_age P |  |  |
| PlayerTrackEntityEvent | x | sees= | Tracker::pair P (no "no": view.hide) |  | hot: rows, type |
| PlayerTradeEvent | x | trades? | merchant_traded P | offer, counts, points |  |
| PlayerUntrackEntityEvent |  | sees= | Tracker::unpair P |  | hot: rows, type |
| PrePlayerAttackEntityEvent | x | attack? | on_attack P |  | type, area, unless right |

**`io.papermc.paper.event.server`** (3)

| Event | x | Here | Stands at | May change | Hot, filter |
|---|---|---|---|---|---|
| AsyncServerDataFixerRemoveBlockEntityEvent |  | none: a chunk of an older version is read by a worker; what is left out is in the log |  |  |  |
| ServerResourcesReloadedEvent |  | packs_changed | Packs::see_to_news P |  |  |
| WhitelistStateUpdateEvent | x | whitelisted= | Game::Gate::put, take P2 |  |  |

**`io.papermc.paper.event.world`** (3)

| Event | x | Here | Stands at | May change | Hot, filter |
|---|---|---|---|---|---|
| StructuresLocateEvent | x | locates? | locate_structure, queue_search_for P2 | where, which, how far |  |
| WorldDifficultyChangeEvent |  | difficulty= | set_difficulty P |  |  |
| WorldGameRuleChangeEvent | x | rule? | put_game_rule P | value |  |

**`io.papermc.paper.event.world.border`** (4)

| Event | x | Here | Stands at | May change | Hot, filter |
|---|---|---|---|---|---|
| WorldBorderBoundsChangeEvent | x | border? | Game::Borders P | size, ticks |  |
| WorldBorderBoundsChangeFinishEvent |  | border= | tick_border P |  |  |
| WorldBorderCenterChangeEvent | x | border? | Game::Borders P | middle |  |
| WorldBorderEvent |  | (base) |  |  |  |

**`io.papermc.paper.threadedregions`** (1)

| Event | x | Here | Stands at | May change | Hot, filter |
|---|---|---|---|---|---|
| RegionizedServerInitEvent |  | the start (part 4) | Hub::start_games P |  |  |

**Spigot alone** (6)

| Event | x | Here | Stands at | May change | Hot, filter |
|---|---|---|---|---|---|
| BlockBrushEvent | x | brush? | brush_block P | stack |  |
| CubeMobSplitEvent | x | mob_does? | mob_cubes.cpp P | count |  |
| EntityTargetBlockEvent | x | targets? | the goals that want a block (goals_blocks.cpp) S |  |  |
| VillagerReputationChangeEvent | x | reputation? | Villagers::on_reputation_event P | amount |  |
| PlayerAdvancementCriterionGrantEvent | x | = Paper's |  |  |  |
| PlayerCustomClickEvent |  | = Paper's |  |  |  |

## The measure

What people run: the first hundred by downloads of Modrinth (type *plugin*, 20 559 of them), the first hundred of Hangar, the first seventy free
ones of SpigotMC (by `api.spiget.org`), all on 2026-12-29 - much the same names on the three -, and beside them the kinds the user's own servers
need. What each is known to do; none was opened. **full**: can be written with what the four files propose and nothing the server lacks but
`Because`, areas and rights. **gap**: with the thing named, from the list below. **no**: not as a plugin.

| Plugin, and its kin | What it wants that is out of the ordinary | Here | |
|---|---|---|---|
| WorldEdit, FastAsyncWorldEdit | millions of blocks without an update; undo; copies with block entities; work off the tick; a client's mod that draws the selection | `chunk.copy`, `block.read`; `block.write` *still*, a slice a tick; a channel | gap 10, 5 |
| Axiom, WorldEditSUI, BuildPaste | the same, by a client's mod | the same | gap 10, 5 |
| WorldGuard | asks about every deed at every place, sixty flags | standing answers over areas, `unless: right`; `player_moved=` across an area's edge for greetings | full |
| GriefPrevention, Towny, ProtectionStones, Lands, Factions | the same with tens of thousands of areas, whose they are; borders shown to one | areas by chunk; `view.blocks` | gap 7 |
| PlotSquared, BentoBox, ASkyBlock, OneBlock | a world of plots; an island a team | layers and one structure by a pack; one void dimension with islands far apart; `block.write` | full |
| EssentialsX, HuskHomes, SetHome, BetterRTP, TPA | places far away before anybody is there; somebody who is not on; names, mail, vanish | `chunk.want` then `entity.put`; `player.file`; `view.hide_from_all`, `tab.unlist` | gap 11, 7 |
| LuckPerms, PowerRanks, GroupManager | answers for every command and every plugin; groups by world; a database | rights as bits, `rights?`; the plugin's own thread | full |
| Vault, VaultUnlocked, PlaceholderAPI | plugins that ask each other | services (`plugin-life.md`) | full |
| ProtocolLib, PacketEvents | every packet, in and out | section 15: in yes; out once for all, or one player's; not for each viewer | gap 5, 20 |
| CoreProtect, Prism | who changed each block and each chest, and why; put back | `block_changed=`, `blocks_changed=` with what stood there, `Because`; `box_changed=`, `slot_changed=`, `hopper_move?`; `block.write` with tags | full - with less guessing than there |
| Citizens, ZNPCs, FancyNpcs | a player's figure with a skin and no player | mannequins; `entity.face`, `mob.go` | gap 6 |
| DecentHolograms, FancyHolograms, HolographicDisplays | texts in the air, by viewer | text displays; `view.hide` | gap 6, 7 |
| MythicMobs, LevelledMobs, EliteMobs | mobs of one's own: goals, skills, drops, a bar | mob kinds; `hurt?`, `death_drops?`; `bar.*` | gap 12; 6 for models |
| ModelEngine, BetterModel | hundreds of item displays moved each tick | displays; `display.pose`, a row a bone, one call a tick | gap 6 |
| ItemsAdder, Oraxen, Nexo, ExecutableItems, CustomCrafting | items, blocks and furniture of one's own; a resource pack made, served, pushed | components; note blocks under a standing answer; displays with `interaction`; `pack.push`; a pack's recipes | gap 5, 6 |
| Slimefun, Nova, Machines, Logistics | machines: blocks that keep things and tick | the `components` of a head or a chest, or the chunk's bytes; a timer; boxes | gap 9 for blocks that keep nothing themselves |
| AuraSkills, mcMMO, Jobs Reborn | was this block set by a hand? points for each deed; drops doubled | `block_broken=` with its cause; a bit a block in the chunk's bytes; `block_drop?`; attributes | gap 9 |
| VeinMiner, TreeFella, Timber, Vanilla-Hammers | one swing, many blocks | `player.break` for each | full |
| QuickShop, ChestShop, Shopkeepers, EconomyShopGUI, AuctionHouse | a chest or a sign that sells; a villager's screen without one | `use_block?`, buttons; an item display; `screen.trade` | gap 6, 8 |
| DeluxeMenus, CommandPanels, CrazyCrates | screens of buttons, moving | boxes | gap 8 |
| Multiverse-Core, -Inventories, -Portals | worlds by name; an inventory a world | dimensions of packs, with the next start; `leaves!`, `enters!`, `item.set_slot` | full; new worlds at once: gap 18 |
| **SkyWars, BedWars, minigame frameworks** | a match in a map that is as new; who is out watches; kits, chests by a table, a border that closes in, a board, back to the lobby | a process over a map that is never written; `player.mode`; boxes; `loot.fill`; `world.border`; `side.show`; a channel to the proxy or `player.transfer` | gap 4, 5, 8 |
| Dynmap, BlueMap, squaremap | every chunk, off the tick; a web server | `chunk.copy`, `chunk.peek`; the plugin's own thread and a socket | gap 14 |
| Chunky, ChunkyBorder | the land made ahead | `chunk.make_ahead` | full |
| Terra, Iris, TerraformGenerator | land of its own | a pack; code on a worker: the user's question | pack: full; code: gap 19 |
| DiscordSRV, Discord Integration | chat both ways; the console outside; a connection that stays open | `said=`, `text.send`; the log's lines (`logged=`: new, `base/log`); the plugin's own thread | gap 16 |
| ChatControl, Carbon, InteractiveChat, EssentialsX Chat | formats, channels, filters, items in a line | `chat?`; section 8 | full |
| TAB, NametagEdit, Velocitab, TitleManager, SimpleScore | the list, names over heads, sidebars, by viewer | `tab.*`, `nametag.*`, `side.*` | gap 4 |
| Grim, Vulcan, NoCheatPlus | each movement packet, in order, with pings between; the shapes of blocks; a player put back | `packet_in?` of the movement kinds; `packet.ping`; `block.shape`; `player_move?` | gap 5 |
| Orebfuscator | ores nobody can see from outside | `world.mask` | gap 15 |
| AuthMe, LoginSecurity, nLogin | nobody in the world before a password | `configures?` with a dialog; or `join?` and standing answers until then | gap 3 |
| LiteBans, LibertyBans, AdvancedBan | a login that waits for a database | `login?` | gap 3 |
| SkinsRestorer | another skin, at a login and later | `login?`; later `player.skin` | gap 3, 4 |
| MiniMOTD, AdvancedServerList, Maintenance | what the server list says; who comes in meanwhile | `status.set`, `ping?`; `door.say` | gap 3 |
| Simple Voice Chat, Plasmo Voice | a UDP socket, positions many times a second, a client's mod | a channel; `entity.read`; the plugin's own thread | gap 5 |
| LibsDisguises, SuperVanish | seen as something else; seen by nobody | `view.as`; `view.hide_from_all`, `tab.unlist`, silent | gap 17, 7 |
| GSit, Leashable Players | on a stair, on each other | `entity.ride` on a display or a cushion; `entity.lead` holds what vanilla lets hold | gap 6 |
| InvSee++, OpenInv | another's inventory, live, or of who is away | `box.of` (one branch of `containers`); `player.file` | gap 8, 11 |
| ImageFrame, ImageOnMap | a picture over many maps | `map.draw` | full |
| ClearLagg, LagFixer, Let Me Despawn, SmartSpawner | entities counted, taken away; rates | `entity.read`, `entity.remove`, standing answers, `elaine.json`'s own | full |
| AxGraves, DeathChest, LifeSteal, CombatLogX | what the dead leave; hearts; who fights | `death_drops?`; attributes; `hurt?`, `leaves!` | full |
| Skript, SkBee, Denizen | every event and every call by its name, while it runs | a table of names and thunks that is built into the plugin (`gen.py` writes it: `plugin-border.md`, "One table"); `command.add` | full |
| ViaVersion, ViaBackwards, Geyser, Floodgate | other versions, other games | "Left out" | no |
| spark, TabTPS | a look at the server from inside | what a loop and a plugin costs is the server's to say (`/perf`, `tick_times_`, `/plugin list`) | no - and not needed |
| Advanced Backups | the world's files as of one moment | `world.save`, `world.autosave`; then a tool that reads the directory | no - a script beside the server |

Forty-five rows: **twelve in full, two in full but for land and worlds that come about while the server runs, twenty-eight with a gap that is named,
three not.** The first eight of the list below close sixteen of the twenty-eight, the first twelve twenty-three; what is left then is a web map
(14), hidden ores (15), a console outside (16), disguises (17), packets on their way out (20) - and, of the two, worlds at once (18) and land by
code (19).

## What the server lacks, in the order to build it

The number is what "The measure" names. What many kinds of plugin wait for stands ahead of what one waits for, and what would change every event if
it came later ahead of all. (What the border, the engine and a plugin's life need built is in their files; `plugins.md` has the one order that the
four make.)

| | What | Where | Why here in the order |
|---|---|---|---|
| 1 | **`Because`**, and the tells of what changes (`block_changed=`, `blocks_changed=`, `spawned=`, `gone=`) | a scope at some thirty places; one line in `Game::set_block`; one function in front of the fifteen `tracker_.spawn` | every event carries it: put in later it would change every one of them. It answers "why did this block change" for whoever works on the server, too |
| 2 | **Areas, standing answers, rights** | an index of boxes by chunk; a node's right beside its level, bits in `Game::Player`, `command_frames_` by (level, bits) | the most used plugins need nothing else, and with them hot asks never reach a module |
| 3 | **The login as a place to ask**: the status said ahead, `login?` with the door's answer in its hand, the configuration's own tasks (packs, dialogs, cookies, links) | `Prelogin::status`, `finish_login` and `may_come_in`, `config`; `Hub::on_join`, `route`, `keep_access`; the shape of `ServicesKeys::when_answered` | bans, accounts, skins, resource packs; nothing else can stand in for it. Four of vanilla's own gaps go with it: `server-icon.png`, names in the status, `resource-pack`, `accepts-transfers` |
| 4 | **Boards and the list**: `tab_list`, the other actions of `player_info_update`, a sidebar and name tags of a plugin's | `proto/packets.hpp`; `Game::Scores::tell`; `Game::Teams` | every server with more than one group of players |
| 5 | **Channels, pings, raw packets in and to one or many, resource packs in play** | `ClientSays::take`, `Game::take_packet`, thirteen packets | the proxy, mods, anti-cheats; small, each a packet by the skill `add-packet` |
| 6 | **Display entities, `interaction`, `mannequin`'s own data, small armor stands and markers, a `scale` other than 1** | rows of `gen::shown`, a form more for a text, a stack and a transformation; `phys` for a size | vanilla has them, maps and data packs use them too: they are owed anyway |
| 7 | **What one player alone sees**: hidden entities, overlays, a border, a time and a weather of one's own | `Tracker::shown_to`; `send_chunks`, `broadcast_changes`; marks on the player | vanish, claims, quests, minigames |
| 8 | **Boxes**: a screen nobody's block backs, buttons; a merchant of none; a menu of none's | `Game::containers`, `menu_still_valid`, `Menu`'s slot test | every plugin with a screen; until then a dialog (which is there) does for a choice |
| 9 | **A place for bytes** in a chunk and in a player's file (`plugin-life.md`, "What is kept", says how); a flag `unkept` on an entity | `world::Chunk`, `PlayerData`, `write_entities`: one version more of each record | what is not kept from the start is lost for good |
| 10 | **Bulk reads**: `block.read` of a box, `chunk.copy` | `world::unpack_indices`, a section's palette and cells (`plugin-border.md`, "Blocks") | speed alone: one by one works meanwhile. A second *writer* is a question (2) |
| 11 | **The files of players who are not here, whole** | `Hub::begin_read`, its answer to a game; `player_data.*` to a tag and back | homes, inventories, statistics |
| 12 | **Mob kinds** | `Game::make_mind`, `Mind`'s layout by kind; `kGoalOps` for a module's | bosses, pets, guards; until then vanilla's own goals, tags, attributes and `mob.go` |
| 13 | **The shared helpers** of what is marked **S**: `grows`, `forms`, `fades`; `may_grief`; the drops as a list; a menu's result by `MenuWorld` | `block_updates.cpp`; `damage.cpp`; `items/inventory.*` | each closes a row of events; none waits for another. The number of the **S** rows is "Every event"'s |
| 14 | **`chunk.peek`**: a chunk read and never let in | `world::ChunkStore`, a `LoadedChunk` handed on | web maps |
| 15 | **`world.mask`** | `Dimension::frame_if_ready` | one kind of plugin; for every chunk that is sent, so not by a module |
| 16 | The log's lines, as a tell | `base/log` | bridges to Discord |
| 17 | **`view.as`** | `Tracker::pair` | disguises |
| 18 | Spare games; `world.restore` | `docs/conventions/dimensions.md` is to say how a game changes its world | arenas on one server; the user's own servers do without |
| 19 | A generator's instance on a worker | the user's word first | land that is computed |
| 20 | `packet_made?`, the tap | `proto/frame.hpp`; `Game::flush` (`plugin-border.md`, "Packets on their way out") | the uses of it that have a name have a call of their own; what is left is what nobody has thought of |

## Three plugins in the words of this file

Not a syntax - that is the bindings' -, but a test of the catalogue: does what people want come to few lines, and does anything have to be said that
is not here?

```
// A lobby nobody builds in, and a word as one comes in. After the start the module is entered for the word alone.
lobby = area.new();  area.add(lobby, {-64, 0, -64, 64, 319, 64})
for e in block_break, block_place, use_block, use_entity, hurt, explode, piston, block_flow, hopper_move
    event.say(e, no, {area: lobby, unless: right "lobby.build"})
on(player_moved=, {area: lobby, crosses}, (who, into) -> text.send(who, into ? "The lobby" : "The wild", over the hotbar))

// Who changed what, and back again. In the manifest: "who <pos:block_pos>" by log.look, "undo <who:word> <minutes:int(1)>" by log.undo.
on(block_changed=, blocks_changed= and what stood there, rows -> my thread: append)      // place, was, is, Because
command who:   my thread: what is of this place?   -> later: text.send(who asked, it)
command undo:  my thread: what was before that?    -> later: block.write(box, cells, still), a slice a tick

// A match of SkyWars. The process is the match; its map is read and never written.
on(enters! joined, who -> { player.mode(who, adventure); entity.put(who, cage[n++]); box.open(kits, who) })
on(button=, (who, slot) -> { kit[who] = slot; box.close(who) })
in 30 s: door.say(no, "The match has begun"); block.set_many(cages, air, still); world.border to 20 in 600 s
         each: player.mode(survival), give(kit)
on(opens?, {of: chest}, (who, at) -> if this place is new to me: loot.fill(at, "sky:island"))
on(dies?, {type: player}, (who, by) -> { drop what it has; player.mode(who, spectator); alive -= 1; kills[by] += 1; board(); no, health 20 })
board() = side.show(all, "SkyWars", ["Alive: " alive, "Kills: " kills[reader]])
one alive: text.title(all, winner); in 10 s: channel.send(all, "bungeecord:main", connect "lobby"), then command.run("stop") by grant
```

The third says two things that were not in the first draft of the tables and are now: a line of a board that differs by its reader (`side.show`
takes the lines all have, and those of one), and that a box is closed by the plugin. That a chest is filled once is a set of places in the module's
own memory, and no filter's.

## Left out

| What | Why, and what there is instead |
|---|---|
| **Another version of the game, another game** (ViaVersion, Geyser) | It rewrites every byte of every stream, both ways, from the handshake on, by tables as large as a version: on the thread that sends (`Reactor::encipher` is next to it), not a game's. The server is of one version (AGENTS.md, "Status"). Both run on a proxy, where the bytes are plain and nobody ticks |
| **An event for each packet and each viewer** | "Packets on their way out" in `plugin-border.md`: what it would cost, and the three forms there are |
| A look inside the server's memory (NMS, reflection, `UnsafeValues`) | the interface is all there is (`PLUGIN-EXCEPTION`). What a plugin there reaches in for is what this file has to have; what it lacks is asked for |
| The interface's own table, handed to a module as it runs | a module can call what it imported as it was built, and nothing else. A plugin that runs scripts has the names and a thunk each built in, by `gen.py` |
| A player nobody plays | `Game::Player` is a connection's: a ring, a cipher, a view. A figure is a mannequin; a bot is a client that logs in |
| A player who is none, for a plugin's tests | not designed. What stands in for one: under `--plugin-test`, which has no port (`plugin-life.md`, "Edit and try"), a mannequin or any mob, for all that a living thing is asked - a hit, an effect, an area, a step; and for what a player alone has - a screen, a mode, a right, a line of chat - a client that logs in to a server with a port, as this server's own scenarios have one (`tests/integration/mcproto.py`) |
| `BlockState` as a copy that is written back, `Metadata` in a thing's memory, `Material`, `ItemMeta` | a tag; the module's own memory by handle; numbers of registries; components |
| Events that are heard on another thread (`Async*`) | a line of chat and a login *can wait* instead: the plugin says when, whatever it did meanwhile |
| `Conversation`, `PlayerChatTabCompleteEvent`, chat preview | `screen.ask`; the last two the protocol has no more |
| A game rule, a difficulty a world | the server's, as in vanilla ("Time, weather, the border, rules") |
| A recipe, an advancement, an enchantment registered by a call | a file of the plugin's pack, `/reload` or the next start: one way for all that packs hold, checked by the same readers |
| `reload()` of the server | `plugin-life.md` |
| An answer to a tell | the ask of the same thing, filtered |

## Why not the other ways

- **An event for each of Bukkit's.** 425 classes are 166 events here, and 21 more there are for which Bukkit has none. Theirs grew one by one, a
  second beside the first where that would not do (two `EntityKnockbackByEntityEvent`, `PlayerSetSpawnEvent` beside `PlayerSpawnChangeEvent`); a
  filter by kind and a `Because` say what a class of its own says there. What it costs an author is one look into "Every event".
- **A cause handed to every function that changes something.** Some 440 places for blocks alone, and each new one a place to forget it. A register
  is wrong in one way only: where somebody takes up new work and does not say so - thirty places, which a build with checks can watch (a
  `block_changed=` whose `what` is none is a bug).
- **Do it, tell of it, take it back** (what Bukkit does with a placed block, a burnt one, an item in a click). It shows a client what did not
  happen, runs the neighbours twice and cannot take back what they set off. Here an ask stands ahead of the deed or it is not offered.
- **Rights by asking a module.** Every command of every tab, every protected block, every chat line with a name in it: 500 players' checks across a
  border, in a dimension whose instance has to have the groups loaded. Bits cost a load, and the module works when something changes.
- **Areas as so many filters.** Ten thousand claims would be ten thousand subscriptions, each looked at for every block; and with one filter without
  an area every deed on the server enters the module to be told "not here".
- **Bytes of one's own for each viewer.** 500 viewers are 500 encodings of what one is now (rule 5), and each byte is one more to encipher. Laid
  behind, a player's own is paid for by what is its own.
- **A second scoreboard a player**, as Bukkit has it: a log, a mutex and a "what has it been told" for each, where the wish is fifteen lines.
- **Displays and figures by raw packets.** The plugin then keeps who sees what, follows each player's chunks, resends on every return - in linear
  memory, a copy of what `Tracker` knows. A row of the table is cheaper for both.
- **Goals added to one mob.** The rows of a mind are laid out once a type, thirty-two a selector; a list a mob would be a pointer more in the tick
  of every mob there is. A kind is a type's rows with changes, and costs only those that are of it.

## Where the parts met

Four wrote at once, and here is what this file said otherwise. (B is `plugin-border.md`, L `plugin-life.md`.)

| The matter | It said | It says |
|---|---|---|
| Ways to hear | asked, told, rows, a constant | B's: ask, tell, standing answer. What was "told" is a tell, but for the three cases in "How to read the tables", which are an ask that takes no "no" (`!`): seven of them |
| Filters | *every n ticks*, *once for this pair*, *once for this place* tested by the server | areas, `unless` a right and the crossing of an area's edge are the server's; those three are a bit in the module's memory. When a mob's goal is asked at all stays the server's: it is a parameter of the goal, and no filter |
| A deed with several places | two rules and a list | the rules are B's mechanism, with a word for each place, whether it stays; the list is here, and has two groups more: by the place it comes to, by whom it is done to |
| A block that changed | a row for each, whatever changed it | a deed of many tells of itself once (B). For a log that puts things back, `blocks_changed=` hands over **what stood there** as B's cells, to who subscribes *in full*. Without that a `/fill` could be told of and not undone |
| What no dimension hears | an instance beside the games, recommended | home (L); this file says what each such event needs |
| `login?` | asked ahead of the server's own door, and heard beside the games | asked with the door's answer in its hand: it begins with a "no" where the door says one, and a "yes" takes that back. L has it so as well, with all that such a "yes" needs on its way; it is heard at home or on the plugin's own thread, as the plugin says |
| Presence | `joined`, `arrives`, `left`, a "luggage" that a plugin packs | L's `online`, `offline`, `enters!`, `leaves!`; a player's data cross by themselves |
| Commands | added as an instance starts | in the manifest; `command.add` for the rest |
| Names of calls | `cmd.*`, `wire.*`, `reg.*`, `player.tell`, `player.set_mode`, ... | B's where B has the call, and the form `area.word` everywhere; what stands about a player's name is `nametag.*`, for a tag is NBT in B |
| Rows into many entities | `entity.write`, columns as they are read | there is no way to write a column (B). For the one use it had - a model's bones - `display.pose`, rows of its own |
| Packets on their way out | `packet_out?`, a player who is watched | B's `packet_made?` and tap |
| Blocks in bulk | `set_section`, a writer beside `Game::set_block`; a chunk's copy "as it lies" | `block.write`, by `set_block`; the copy gives B's cells, a section at a time. A second writer is the user's to want |
| What is kept | keys in chunks, worlds, players | L's, "What is kept" |
| A plugin's data pack | files in a folder of the plugin's, which it may write | in the archive of a plugin that brings one; a bare `.wasm`, which is the main form, has none (L, by the user's word). What has to be worked out is a pack in the world's folder, by a grant |
| What an instance had, as it falls over | all of it goes | it holds until the next is ready; where there is none standing answers, their areas and what is guarded go on holding (L) |
| The table as it runs | asked for, for scripts | built into the plugin by `gen.py` |

## The order to build it in

Each step ends in something that can be tested by a module of the tests' own, and each scenario tests the refusal: that with "no" the world, the
stacks and what every client was sent are what vanilla leaves when its own condition fails. (The steps that the four files make together are
`plugins.md`'s; these are this file's share.)

1. **The register and the tells of what changes.** `Because`, `block_changed=`, `blocks_changed=`, `spawned=`, `gone=`; the calls `block.get`,
   `block.set`, `text.send`, `command.run`. *Test*: a log in a module names, for each of fourteen ways a block can change - a hand, a creative hand,
   a torch that falls behind it, a piston, water, lava, fire, a sapling, TNT that B lit, a creeper, an enderman, a dispenser, `/fill`, a plugin -,
   who and why.
2. **Asks of blocks, stacks and entities that are marked P**, with handlers and with standing answers; filters by kind. *Test*: a scenario an event,
   each side of it; the redstone probe with the *silent* module, which hears everything and says nothing (`plugin-border.md`): no step differs, and
   `redstone_perf` says what it costs.
3. **Areas and rights.** *Test*: a protection of a hundred lines - a box, `unless: right` - against a player with and without, a piston and water
   from outside, a hopper, TNT, an arrow; the tree of commands of two groups is two frames.
4. **The login.** The status, `login?`, tasks of the configuration. *Test*: turned away by a module after two seconds, while others log in; let in
   past a full server and past the whitelist; what was sent along with a login is there in the first tick; a pack taken before the world; a dialog
   answered; a client that leaves while it waits.
5. **Boards, the list, bars, titles; channels, pings, resource packs, raw packets in.** *Test*: the test client's own model of what it was told
   (`tests/integration/mcproto.py`), after the server's scoreboard changes under a plugin's sidebar and a team under a name tag.
6. **Displays, interaction, mannequins, sizes** - as entities of vanilla's: compared with a vanilla server by `entity_probe`, like any other.
7. **Boxes and screens.** *Test*: each of the seven kinds of click on a button, a drag over buttons, a box that goes while it is open, two players
   in one, a disconnect with a stack on the cursor: the stacks are counted before and after.
8. **What one player alone sees.** *Test*: A hides from B and walks out of B's sight and back; an overlay over a chunk that is sent again, over a
   block that changes, over one that B mines.
9. **`unkept`, the bytes of a chunk, files of who is away**, bulk reads. *Test*: over a restart, over a portal; a box read as cells and written
   again changes nothing.
10. **Mob kinds**; then the helpers of the **S** rows, one after the other; then the list's 14 to 17 as they are wanted.

Then SkyWars, written whole as a plugin (match, kits, chests, border, board, spectators, back to the lobby): what it had to do by a door is what the
catalogue lacks.

## What is to be measured

By `bench` and `perf` on a release build, before and after, on the machine measurements are taken on; none of it has been.

| What | How, and what it is held against |
|---|---|
| **Nobody listens**: what the tests cost where they are hot | `Game::set_block`, `run_next`, `store_motion`, `play_sound`, `hurt_living`, `on_move`; the redstone machines of `redstone_perf.py`; the 500 of `loadtest`: no difference that can be told from noise |
| `Because` | one scope around each entity's turn and each block tick: nanoseconds an entity, with a listener somewhere and without |
| `block_changed=`; `blocks_changed=` with what stood there | a clock of dust and pistons, per block; a `/fill` of 32 768: what the copy of them adds to its 50 ms |
| Areas | none, a thousand, a hundred thousand boxes: a lookup in a chunk without, with one, with fifty |
| Rights | `may`; `encode_tree` for forty groups at a join of 500 |
| `player_move?` with a filter: another block, an area's edge | 500 players at twenty packets a second: 10 000 times the filter, and what of it is left to cross |
| `packet_in?` of the movement kinds for an anti-cheat, with the block shapes it asks for | the same 500: this is the plugin that sets the price of the border |
| `display.pose` of 2 000 displays a tick; what `tell` makes of it | the work of a model plugin with sixty models |
| A sidebar of one's own for 500, a line changed each second; name tags by group | bytes sent, microseconds a player |
| An overlay: 100 blocks for 500 viewers | `send_chunks`, `broadcast_changes`, with nobody marked and with all |
| `chunk.copy`; a mask over ores | per chunk, against `loadtest`'s tick |

## What this needs of the other parts

Nothing is open. What the first two rounds asked for is answered: of the border the area in a filter, a deed of several places, what stood in a box
before it was filled, an audience by UUID; of the runtime a generator's instance; of a plugin's life the login with the door's answer in its hand,
the tasks of the configuration, `rights?` at a reload, and every call that begins with a player once more for one who is elsewhere
(`plugin-life.md`, "Between dimensions").

## Questions for the user

1. **May a module make land?** Decision 2 has an instance called from its game's thread alone; code that generates has to run on a worker. *Yes*
   means instances of a second kind, without any import but noise and numbers of a seed, made new for each piece of work: rule 12 holds by what they
   are not given. *No* means land is a data pack's, and mazes, planets and the like are not written. **Recommended: yes, but last** (19 of the
   list): packs do most of it, and nothing before it depends on the answer.
2. **A second writer for blocks?** Rule 8 is kept: what a plugin writes by the hundred thousand goes through `Game::set_block`, a second and a half
   for a million, in slices. A writer of whole sections would be some ten times as fast - the cells written, light made once
   (`world/light_alone.*`), the chunk sent again - and an exception to the rule, with block entities, points of interest and who listens to be seen
   to by itself. **Recommended: not now**, with `plugin-border.md` (its question 6): when somebody has measured a plugin that waits for it.
3. **Vanilla's own gaps first?** Display entities, `interaction`, a mannequin's data, small stands and markers, `scale`, `server-icon.png`, names in
   the status, `resource-pack`, `accepts-transfers` are the vanilla server's, and eight rows of the measure hang on them. **Recommended: yes**: they
   are ordinary ports with a probe each, need no word of this design, and can be begun today. If not, they come with steps 4 and 6, and holograms,
   figures and models wait for those.
4. **Arenas in one server, or a process a match?** For a process a match the world is there as it is (`saving.world=false`), and what such a plugin
   waits for is boards, channels and boxes (4, 5, 8). If one server is to hold many arenas that come and go, spare games and `world.restore` (18)
   move up to ninth, a week's work in `dimensions.md`'s field. **Recommended: stay with the process** until a server that is no SkyWars asks for it.
5. **Groups without a plugin?** With rights as bits a file - `groups.json`: a group, its rights, who is in it - would be some two hundred lines of
   the server's, and small servers would need no permissions plugin at all. It is not vanilla's, as `elaine.json` is not. **Recommended: later,
   after step 3 has been used by a real plugin**; the bits are the same, so nothing is lost by waiting, and without it every server with a moderator
   who is no operator needs a plugin.
6. **Other versions and Bedrock stay outside** (ViaBackwards and ViaVersion lead Hangar's list, and ViaVersion is third of SpigotMC's)?
   **Recommended: yes**, and the manual says how a proxy does it. The other answer is a translator for each connection beside the cipher, on the
   reactors, with tables for every version it speaks: a project of its own, and not a plugin's.

(Who hears what no dimension does was a question here; `plugin-life.md` answers it: home, and for a login the plugin's own thread if it says so.)

## Not looked at

- **Read closely** were some seventy functions - `Game::run`, `flush`, `on_packet`, `set_block`, `break_block`, the mining, clicking and placing of
  blocks, `spread_to`, the piston's event, `fire_check_burn_out`, `explode` as far as the hits, `hurt` to `player_dies`, `on_move` as far as the
  check, chat, commands' ways in, the scoreboard's telling, menus' opening and what lies behind them, `Prelogin` from the status to the
  configuration, `Hub::on_join`, a player's join, crossing and leaving, a chunk's saving and leaving, `Tracker`'s tests, `live_end`, `breed`,
  `convert_mob`, `start_riding`, `merge_item`, the dispenser, the crafter, the hopper, `complete_using`, `pick_up_items`, `set_target`. The other
  functions named were found, with the comment they stand under, and not gone through line by line: a **P** there says that the decision has a
  function of its own, not that a line has been chosen in it - nor what the server holds there, which has to be read when the ask is put in ("How a
  row here is read": rule 2 of `plugin-border.md`).
- **The jar** was asked for the client's side of six things (a changed line of chat, a sign's editor, a new player entity, teams, the
  configuration's start, the list's header) and for the data of displays and mannequins. What a client does with an overlay under its own
  prediction, with a team that takes a name from another, with a sidebar whose objective goes - is from what is generally known of it, and wants a
  look before it is built.
- The javadoc's methods were gone through by name for 105 interfaces, not each for its words; `org.bukkit.conversations`, `help`, `configuration`,
  `util.noise`, `material` and the 5 100 entries of `org.bukkit.entity`'s hierarchy page (mostly the same interfaces again) were passed over.
- The plugins of "The measure" were judged by what they are known to do. None was opened; three are guesses even so: Axiom's own channel, what Nova
  keeps in a chunk, how Vulcan orders its pings.
- Folia's precedent was taken for the timers alone. Whether an event should be *asked* in one dimension about a thing in another (a player that
  takes damage from a pearl's owner elsewhere) follows `dimensions.md`: who is elsewhere is nobody.
- Costs: no number here was measured for this. What an empty dimension takes and how much of a framed map goes out a loop is `status.md`'s; bytes a
  player, a delay in ticks are worked out.
