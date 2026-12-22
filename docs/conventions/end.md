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
- **A bar** is a `BossBar` its owner keeps where it stays (`Game::shown_bars_` has its address while anybody sees it) and changes
  through `Game::bar_*` alone: each tells those who see it what is another than it was, encoded once, and nobody while it is hidden.
  Who goes is taken off every bar by the game, not by the bar's owner: one that leaves the server (`drop_from_bars`), and one
  that leaves the dimension, which is told so before it goes (`leave_bars`; vanilla finds it out with the fight's next look at
  who is near). Who is marked to leave is added to none. Bars that are the server's and not a dimension's (`BossBar::everywhere`) are
  `/bossbar`'s: `dimensions.md`, "What everyone hears".
- **Order**: the fight ticks where `ServerLevel.tick` has `dragonFight.tick()`, ahead of the entities.
