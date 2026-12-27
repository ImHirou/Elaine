# The end: the dragon, the crystals, the fight

What happens in the middle of the end is five things that vanilla keeps in one another's hands. Here each has a file and an
owner, and what one asks of another is a function of Game's block "the end" (`server/game.hpp`) - never a field of the other.

| What | Where | Vanilla |
|---|---|---|
| the dragon: its flight, its phases, its parts, its death | `server/end/dragon.cpp` | `EnderDragon`, `EnderDragonPart`, `DragonFlightHistory`, `phases.*` |
| a crystal, and the item that puts one down | `server/end/crystals.cpp` | `EndCrystal`, `EndCrystalItem` |
| the fight: whose dragon it is, the exit portal, the egg, the gateways, the dragon that is called back, the bar | `server/end/fight.cpp` | `EnderDragonFight`, `DragonRespawnStage` |
| a gateway that knows no exit: where it leads, and the one that leads back | `server/end/gateways.cpp` | `TheEndGatewayBlockEntity` |
| a cloud (its breath, a lingering potion), what it spits | `server/entities/clouds.cpp` | `AreaEffectCloud`, `DragonFireball` |
| a boss bar | `server/boss_bars.cpp` | `ServerBossEvent`, `ClientboundBossEventPacket` |

- **The fight is its game's alone**: the end's, where the end is made by its generator, and with a data pack that of any dimension whose type
  has one (`has_ender_dragon_fight`; `ServerLevel.getDragonFight` is null in every other level). It lives on that game's thread, is kept beside that dimension's chunks, and nothing of it is asked for from
  another dimension: a player who leaves the end is taken off the bar before it goes.
- **A dragon is a row of the entity table and eight network ids behind it.** A client numbers a dragon's parts itself - its id and
  one to eight (`EnderDragon.recreateFromPacket`) -, so a dragon takes nine slots in a row, and the eight behind its own have no row:
  `by_net_id` finds nothing there, and whoever is handed a number by a client asks for a part where it finds no entity
  (`Level.getEntityOrPart`: an attack, a pick - and an interaction, to which a part answers PASS: nothing is asked of it here). They
  rest with the dragon's own when it is gone.
- **Who asks for entities by a box, and what it is told of a dragon** goes by which of vanilla's two questions it is.
  `Level.getEntities(except, box, filter)` - what flies looking for what it hits, an explosion, a block that is put down - finds the
  dragon *and* its parts; `getEntitiesOfClass(X.class, box)` finds a part only where a part is an X: for `LivingEntity` it is the
  dragon alone, by its own box of sixteen by eight. The dragon itself is not pickable; its parts are - so whoever asks for what can
  be picked, or hit, passes its box by and asks for the parts (`can_be_hit`, `brush_hit`). What was hit is then the part, and is where
  *that* is (`Shot::met_part`: the cloud of a lingering potion).
- **A hit on a part** is `hurt_dragon(row, part, source, damage)`, and a hit on the dragon (`hurt`, what sweeps, a cloud) is one on its
  body. Nothing else takes health off a dragon.
- **A crystal is destroyed one way**, whoever does it: it blows up unless a blast did it, is taken out of the level, and then the fight
  is told (`crystal_destroyed`), which counts what is left and tells its dragon (`dragon_lost_crystal`).
- **A bar** is a `BossBar` its owner keeps where it stays (`Game::shown_bars_` has its address while anybody sees it) and changes
  through `Game::bar_*` alone: each tells those who see it what is another than it was, encoded once, and nobody while it is hidden.
  Who goes is taken off every bar by the game, not by the bar's owner: one that leaves the server (`drop_from_bars`), and one
  that leaves the dimension, which is told so before it goes (`leave_bars`; vanilla finds it out with the fight's next look at
  who is near). Who is marked to leave is added to none. Bars that are the server's and not a dimension's (`BossBar::everywhere`) are
  `/bossbar`'s: `dimensions.md`, "What everyone hears". **A mob's own** (`ServerBossEvent` in a mob's class: a wither) stays in
  `Game::mob_bars_`, by the mob's slot, from its class's `made` to its `removed`; who sees the mob sees the bar, by the hook `seen`
  (`startSeenByPlayer`, `stopSeenByPlayer`: `Tracker::tell_seen_of`), and `named` and `loaded` say what it is called.
- **What is known of a crystal** is two columns of the entity table (`Store::set_crystal_beam`, `set_crystal_bottom`: its synchronized
  values) and `cold::kInvulnerable`. It goes nowhere by itself: it stands in `still_grid_`, and has a turn among what ticks
  (`kMoverCrystal`: what the blocks do to it, a portal, and last the fire at its feet - of whatever has become of it by then, for
  `EndCrystal.tick` does not ask). A blow or a blast throws it nowhere (`Game::stays_put`); a piston, a lid and a teleport move it, as
  they do anything (`Game::collect_entities`, `move_entity`). Its clients are told of no such move, as in vanilla (its type's interval
  is never): they move it by the same blocks. Whoever looks for what may be hit asks `crystals_in`. Every way one is made ends in `crystal_made`; every way one ends is
  `hurt_crystal` - and `kill_crystal`, where vanilla tells the fight *before* the crystal is gone, so that it is counted still. Its
  blast comes ahead of its going, as a TNT's does: what it hurts is told what blew up. The generator's crystals are tags in their
  chunk (`Chunk::made_entities`) and become entities when it first ticks, in a world of before this too - once: the tag is gone then.
- **What a crystal's blast is told apart by** is in `Game::Blast`: `cause`, who is behind it though somebody else blows up
  (`DamageSources.explosion(crystal, whoever hit it)`), and `keeps_blocks` (`ExplosionInteraction.NONE`: the four that called the
  dragon). Drops decay by it as they do by a bed's: `Blast::interaction` says by which rule (`kBlock`: `block_explosion_drop_decay`).
- **The fight keeps its state in a file of its own**, `dragon_fight.bin` beside the end's chunks (`KeptFight`; a version, a reader that
  refuses): it is this game's alone and has nothing to say to the hub, which `world.json` is. What changes it for good - the dragon is
  dead, a stage begins - is written as it happens (`fight_changed`), **and in the same loop every chunk it speaks of**: whatever the
  fight builds, takes away or kills names its chunks (`save_with_fight`: the way home, a gateway, a spike and its crystal, the egg,
  the chunks whose bytes on disk have the dragon in them), and `tend_chunks` writes them before the loop is over and has their
  regions written at once (`ChunkStore::hurry`), which else keep a chunk's bytes for five seconds. So after a crash the end is as the file says; what is left is a few
  loops, in which a worker writes the one and then the other. New things the fight does to the end call it too. What counts up is written with the world's other files: of a spike that was being
  made the stage begins again, and makes it once more.
  **What goes on is written every five seconds** (`keep_fight`): the chunk the dragon is in, and those of the crystals that are gone. A
  chunk's own turn comes every few minutes, and by then a dragon has left the one and long since come into the other: a crash left it
  on disk nowhere, or as it was made.
  **Of a chunk whose bytes have the dragon there is one rule** (`may_be_written`): it is written without it, and leaves, only when newer
  bytes have it and are in their file; and there is no third copy while there are two. Whoever writes a chunk or lets one leave asks it
  (`tend_chunks`: the clock, `save_with_fight`, nobody near), and in every loop, in a game that stands and with nobody in the end as well,
  `tend_kept_dragon` has the dragon written where it is if such a chunk waits for that. A new way for a chunk to be written asks it too.
  Who is dead is not read again (`read_entity`): the fight's file may be on disk before the chunk the dragon died in.
  **A world without the file is one of before this**, and so is a new one: `needs_scan`, and the end itself is asked (`scan_for_dragon`).
- **Nothing of the fight reads a chunk by asking for it.** Vanilla loads what it asks for on the spot; here the arena is asked for when
  somebody comes within 192 blocks (`hold_arena`: `TicketType.DRAGON` - ten chunks about the middle, those within eight of which run
  their scheduled ticks and those within seven all of them, whoever is near), and until every chunk of it ticks nothing goes on but
  the bar (`arena_ready`; vanilla's `isArenaLoaded` looks at one row of them, and loads the rest as it goes). A crystal put down
  anywhere in the end asks for them as well, where it has to be known where the way home stands (`try_respawn_dragon`,
  `portal_chunks_here`): they are held until all are there, and it is asked again. When nobody is near the
  chunks are nobody's, and leave as any others do - the dragon with the one it is in.
- **What is built is world generation's**: `worldgen/end_feature.cpp` has the podium, a gateway and a spike as functions over a
  `Region`, and `Game::live_run` lends it the living chunks and sets what it set, in its order and with its flags. The ten spikes are
  `worldgen::end_spikes_of(seed)`, in vanilla's order - the order they are made anew in. The crystal of a spike is no block: the
  generator leaves a tag, the fight makes an entity.
- **A gateway of the fight knows no exit** (`END_GATEWAY_DELAYED`), nor does one a command puts into the end: the first that goes in
  has it looked for (`find_gateway_exit`) - along the way it lies from the middle, a thousand and twenty-four blocks out, back while
  there is land and out again while there is none, then the ground there or an island that is made, and a gateway ten blocks over it.
  That asks for chunks and goes on with the next loop (`GatewaySearch`, one a gateway), while who goes through waits as for any
  portal of its own dimension (`dimensions.md`, "By a portal"). When nobody waits for it any more it is given up (`place_locals`), and
  begins anew with whoever goes in next. It has nothing to do with a fight: an end of nothing has islands made.
- **Left out**: `waitForLightBeforeSending`, by which vanilla holds back the chunks about a new way home until their light is known; a calling crystal that has gone to another dimension, which
  vanilla finds there and counts on (`Level.getEntityInAnyDimension`) - here it is as good as destroyed when it was the last;
  a fight where the end's generator is not (a void, an imported world).
- **Compared by** `tools/vanilla/compare.py end_probe -k arrive|crystal|killed|respawn|gateway`: both servers in a world of one seed,
  with the end its generator makes. The probe steps the ticks
  of the end one by one: a sprint is counted by the game that was asked for it, the overworld's, and the end's runs one tick on
  until it hears that it is over (`dimensions.md`).
- **Order**: the fight ticks where `ServerLevel.tick` has `dragonFight.tick()`, ahead of the entities.

## The dragon

`Dragon` (`server/end/dragon.hpp`) is what the game keeps of one beside its row: a list, `Game::dragons_`, and in the entity table's
column `fuse` a dragon's place in it (`dragon_of`). What is arithmetic is apart from the game: how it flies and where its parts are,
`phys/dragon.*`; the twenty-four nodes it goes by and its search over them, `ai/dragon_nodes.*`. What it is about is
`server/end/dragon_phases.cpp`, a few functions a phase, named after the methods of vanilla's class; `DragonPhases::set` is the one way
from one phase to another, for it ends the one and begins the other (`EnderDragonPhaseManager.setPhase`).

- **Its tick is its own** (`tick_dragon`, `dragon_ai`): `Mob.baseTick`, then `EnderDragon.aiStep`, in which nothing of
  `LivingEntity.aiStep` is - it is not pushed, does not freeze, has no goals and **no mind**. What `Mob` counts all the same (when it is
  next heard, how its head follows its body) it keeps in an `ai::Mind` that nothing else looks at.
- **It is `noPhysics`**: it goes through everything, no block does anything to it and it is never on the ground; water that runs
  carries it. What is in the way of its head, its neck and its body goes, without a drop (`dragon_breaks`), but for `#dragon_immune`,
  which slows it, and `#dragon_transparent`, which it does not mind.
- **Until its first tick - and for ever, of one with `NoAI` - its parts are at (0, 0, 0)**, where every entity is made: such a dragon is
  hit by its own number, a blast or a sweep, and by no arrow. That is vanilla's.
- **It is in the push grid** by its own box, sixteen blocks wide - so while a game has a dragon, all that looks for who is about looks
  eight blocks further -, and its parts are in no grid: whoever asks `Level.getEntities` walks the dragons there are (`parts_in`, none
  or one) and is handed a row and a part. **A new question of that kind asks `parts_in` too.** Vanilla walks all the parts there are as
  well, and asks each by its box alone (`Level.getEntities(except, box, filter)`). The dragon itself it finds as it finds everybody, by the
  section its feet are in, two blocks about the box that is asked for: `in_search` is that rule - of a mob that looks about it as well.
- **Its health** goes down in `hurt_dragon` alone, and only by a player's hit or a blast (`#always_hurts_ender_dragons`): anything else is
  told that it hurt, and took nothing. A part that is not its head nor its neck takes a quarter, and one more. At nothing it is not
  dead yet if it flies (`dragon_dying`: a point left, and the phase that takes it to the middle), and one that sits is.
- **It is not told to clients** how it flaps, that it growls, what falls off it as it dies and the beam of its crystal: a client has all
  that from its phase, its place and its health.
- **Whom it saw once it sees** (`Dragon::sensed`): nothing clears a dragon's `Sensing` (`Mob.serverAiStep` does, which it never comes to), so
  who stood behind a wall when it first looked is not seen by it until they leave and come back.
- **A spectator that clicks a part looks through that part** (`Player::camera_part` beside `camera`, which is the dragon): it is where the
  part is, turned no way, and stays where that was last when the dragon is gone or has left for another dimension - nobody removes a part -
  until it sneaks.
- **Left out**: a selector with a box - `distance=..n`, `dx` - names a dragon once: vanilla's (`Level.getEntities(type, box, ...)`) names each of
  its parts that passes beside it, up to nine targets of the command, and here what a command is about has a row. And a dragon that is
  after somebody who goes to another dimension alive flies on to where they were, as after one who died or left; vanilla's holds the
  player, and flies to where they are *there*, by the numbers.
- Held to vanilla by `tools/vanilla/dragon_probe.py`: a part a subject (`-k flight`, `about`, `strike`, `hit`, `shot`, `potion`, `blast`, `wall`, `sit`, `mend`, `breath`, `death`,
  `tag`). The flights nothing draws - dying, landing, hovering - are compared to the last bit, and are the vectors of
  `tests/unit/dragon_test.cpp` (`dragon_probe.py emit`). Where it goes as it circles is drawn: that is held by the unit tests of its nodes, and by `about`,
  which leaves one to itself for forty-five thousand ticks and compares from what to what it goes (five minutes: only after a change of
  its phases). The probe is played in the overworld, where a dragon has no fight and no crystal counts: with a fight it is
  `end_probe -k killed -k respawn`, and `the_dragon_of_the_end_is_fought`.
