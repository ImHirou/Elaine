# The end: the dragon, the crystals, the fight

What happens in the middle of the end is five things that vanilla keeps in one another's hands. Here each has a file and an
owner, and what one asks of another is a function of Game's block "the end" (`server/game.hpp`) - never a field of the other.

| What | Where | Vanilla |
|---|---|---|
| the dragon: its flight, its phases, its parts, its death | `server/end/dragon.cpp` | `EnderDragon`, `EnderDragonPart`, `DragonFlightHistory`, `phases.*` |
| a crystal, and the item that puts one down | `server/end/crystals.cpp` | `EndCrystal`, `EndCrystalItem` |
| the fight: whose dragon it is, the exit portal, the egg, the gateways, the dragon that is called back, the bar | `server/end/fight.cpp` | `EnderDragonFight`, `DragonRespawnStage` |
| a cloud (its breath, a lingering potion), what it spits | `server/entities/clouds.cpp` | `AreaEffectCloud`, `DragonFireball` |
| a boss bar | `server/boss_bars.cpp` | `ServerBossEvent`, `ClientboundBossEventPacket` |

- **The fight is the end's game's alone**, and only where the end is made by its generator (`ServerLevel.getDragonFight` is null in
  every other level). It lives on that game's thread, is kept beside that dimension's chunks, and nothing of it is asked for from
  another dimension: a player who leaves the end is taken off the bar before it goes.
- **A dragon is a row of the entity table and eight network ids behind it.** A client numbers a dragon's parts itself - its id and
  one to eight (`EnderDragon.recreateFromPacket`) -, so a dragon takes nine slots in a row, and the eight behind its own have no row:
  `by_net_id` finds nothing there, and whoever is handed a number by a client asks for a part where it finds no entity
  (`Level.getEntityOrPart`: an attack, an interaction, a pick). They rest with the dragon's own when it is gone.
- **Who asks for entities by a box, and what it is told of a dragon** goes by which of vanilla's two questions it is.
  `Level.getEntities(except, box, filter)` - what flies looking for what it hits, an explosion, a block that is put down - finds the
  dragon *and* its parts; `getEntitiesOfClass(X.class, box)` finds a part only where a part is an X: for `LivingEntity` it is the
  dragon alone, by its own box of sixteen by eight. The dragon itself is not pickable; its parts are.
- **A hit on a part** is `hurt_dragon(row, part, source, damage)`, and a hit on the dragon (`hurt`, what sweeps, a cloud) is one on its
  body. Nothing else takes health off a dragon.
- **A crystal is destroyed one way**, whoever does it: it is taken out of the level, blows up unless a blast did it, and then the fight
  is told (`crystal_destroyed`), which counts what is left and tells its dragon (`dragon_lost_crystal`).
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
  or one) and is handed a row and a part. **A new question of that kind asks `parts_in` too.** Vanilla finds a part only in the chunk
  sections about the box that is asked for, and the dragon by the section its middle is in: `out_of_sections` is that rule.
- **Its health** goes down in `hurt_dragon` alone, and only by a player's hit or a blast (`#always_hurts_ender_dragons`): anything else is
  told that it hurt, and took nothing. A part that is not its head nor its neck takes a quarter, and one more. At nothing it is not
  dead yet if it flies (`dragon_dying`: a point left, and the phase that takes it to the middle), and one that sits is.
- **It is not told to clients** how it flaps, that it growls, what falls off it as it dies and the beam of its crystal: a client has all
  that from its phase, its place and its health.
- **Whom it saw once it sees** (`Dragon::sensed`): nothing clears a dragon's `Sensing` (`Mob.serverAiStep` does, which it never comes to), so
  who stood behind a wall when it first looked is not seen by it until they leave and come back.
- **Left out**: a spectator that clicks one of its parts does not look through it (`setCamera` takes any entity; here the camera is a
  row's).
- Held to vanilla by `tools/vanilla/dragon_probe.py`: a part a subject (`-k flight`, `about`, `strike`, `hit`, `shot`, `blast`, `wall`, `sit`, `death`,
  `tag`). The flights nothing draws - dying, landing, hovering - are compared to the last bit, and are the vectors of
  `tests/unit/dragon_test.cpp` (`dragon_probe.py emit`). Where it goes as it circles is drawn: that is held by the unit tests of its nodes.
