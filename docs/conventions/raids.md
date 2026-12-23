# Raids and patrols

What raiders do together: a wave that comes for a village, a patrol that crosses the land, the omens that begin a raid. Ports of `Raids`,
`Raid`, `Raider`, `PatrollingMonster`, `PatrolSpawner` and the two omens (26.3; `tools/mcgen/gen_raids.py` holds them to a digest each).
A raider's own fight - an evoker's spells, a witch's bottles - is its own file's (`mob-ai.md`).

| File | What is there |
|---|---|
| `server/mobs/raids.hpp` | `Raid`: its state and what is asked of it; the pure rules (how many of whom a wave has); the kept form |
| `server/mobs/raids.cpp` | a raid's tick, its waves, who is of it; what every raider and patrolling mob is beside its class's own; `raids.bin` |
| `server/mobs/goals_raid.cpp`, `goals_doors.cpp` | their goals |
| `gen_raids.py` -> `raids.hpp` (`gen::raids`) | the waves by difficulty and type, who may lead, what they celebrate with, where a raid may begin and a patrol come |

## Whose it is, and how one is named

A raid is its dimension's game's (`Game::raids_`). It stays where it was made, for its boss bar may not move. Everybody else keeps its
**number** (`Raid::id`) and asks again: `raid_by_id(id)`. No number is given twice, so there are three answers, and vanilla has the same three:

- nought: "`getCurrentRaid() == null`";
- a number and a raid: it goes on, or is over (won, lost) and celebrated;
- a number and no raid: it was **stopped**. Vanilla's raider goes on holding the object, which is active, over and lost to nobody; it stays
  (`requiresCustomPersistence`), and joins no other. `raid_of` is null then, `raid_id` is not nought.

A pointer to a raid is good for the length of the call that asked for it: `tick_raids` takes away what was stopped.

## What anybody asks

`raid_at(pos)` is `getRaidAt`: the nearest raid that is **active** within 96 blocks of the place, null for none; `raided(pos)` is `isRaided`. Both cost a test of
an empty list where there is no raid. Of the raid: `active`, `stopped()`, `over()`, `victory()`, `loss()`, `first_wave_spawned()`,
`between_waves()`, `alive()`, `center`, `omen_level`.

What a villager's brain asks, by its behaviours (theirs to write):

| Behaviour | Asks |
|---|---|
| `SetRaidStatus` | `raid_at(pos)`; `!first_wave_spawned() \|\| between_waves()` -> PRE_RAID, else RAID |
| `ResetRaidStatus` | null, `stopped()` or `loss()` -> back to its schedule |
| `ReactToBell` | null -> HIDE |
| `VillagerGoalPackages.raidExistsAndActive` | `r && r->active && !r->victory() && !r->loss()` |
| `VillagerGoalPackages.raidExistsAndNotVictory` | reads, whatever its name says, `r && r->victory()` |
| `CelebrateVillagersSurvivedRaid` | `r && r->victory()` to begin; it keeps the **number** and goes on until `raid_by_id(id)` is null (`isStopped`) |
| `Villager.customServerAiStep` | `r && r->active && !r->over()` -> event 42 (it sweats), once in a hundred ticks |

## What a raider's class has to do

`RaiderOwn` (`goals.hpp`) is the state of `Raider` and `PatrollingMonster`: it comes with the class in the chain. `raider_own(row)` is null
of whoever is none. A class that is a raider

- is entered in `PORTED_MOBS` with `RAIDER_GOALS + [...]` where its `registerGoals` begins with `super.registerGoals()`; its `applyRaidBuffs`,
  `getCelebrateSound` and `canBeLeader` are **ported** by being there: `apply_raid_buffs` has all six (four are empty), the other two are
  `gen::raids::kRaiderRows`;
- does nothing for raids in its own file. The hooks are called for every raider: `finalize_raider(row, reason)` before Mob's
  finalizeSpawn (who leads, the banner, one that patrols), `raider_before` (aiStep: it looks for a raid about it), `raider_hurt`, `raider_dies`,
  `raider_gone`, `raider_takes_banner` (from `pick_up_loot`);
- that overrides `pickUpItem` ends in `raider_picks_up(slot, item_slot)` where vanilla calls `super.pickUpItem` (a pillager, of a banner);
- comes with a wave as soon as it has a mind: the waves are a table, and a type without one is passed over as vanilla passes over a
  `create` that answers null.

The kinds of goal that are here for others: `Raider$HoldGroundAttackGoal` (`{"radius": 10.0}`), `AbstractIllager$RaiderOpenDoorGoal`,
`Vindicator$VindicatorBreakDoorGoal`; a witch's `NearestHealableRaiderTargetGoal` (`{"target": "Raider", "interval": 500, "must_see": True}`)
and `NearestAttackableWitchTargetGoal` (`{"target": "Player", "interval": 10, "must_see": True}`), whose fields are in `RaiderOwn` because
`Witch.aiStep` counts them: it calls `witch_goals_step(row)` first, while it lives. What it does to a target that is a raider is the witch's.

To be made for a raid or a patrol is a reason: `SpawnReason::kEvent`, `kPatrol`.

## An illager that casts spells

An evoker (`mob_evoker.cpp`) and an illusioner (`mob_illusioner.cpp`) are `SpellcasterIllager`s, which is `spells.hpp`: `Spellcaster` has the time a
spell takes (`SpellTicks`), what is shown of it, and the two kinds of goal every spell is made of. To cast one more: a `constexpr Spell` of
its numbers and its two sounds, a goal whose state begins with a `SpellState`, and four functions - `spell_can_use` and what the spell asks
beside it, `spell_can_continue`, `begin`, and a tick that is `if (!due(state)) return;`, the spell, `cast` (its mob may be gone by then: `t.row`
is asked for again after whatever makes or hurts). Such a goal has no flags and is ticked with every other tick, so a warmup of twenty ticks
is ten of its ticks, the one it began in the first: the spell is done eighteen ticks behind that. What a spell gives its own mob goes through
`add_own_effect`. Around it stands the casting goal, which has the mob stand and look on until the time is up.

- **Fangs** (`evoker_fangs.cpp`, and `fangs.hpp` for what needs no game: where a spell puts them, what one does in which of its ticks) are no
  projectile, whatever their package says: a row of the entity table that goes nowhere, in `still_grid_`, with a turn of its own
  (`kMoverFangs`) and a `Game::Fangs` by slot. `cast_fangs` is the one way the game makes one, `fangs_made` + `load_fangs` the way out of a tag or
  a chunk. Nothing hurts or throws them; a piston and a lid move them. `Warmup` and `Owner` are all that is kept.
- **A vex** (`mob_vex.cpp`, and `vexes.hpp`: how it steers and withers) has its owner as an `entity::Ref` in `VexOwn`, which `Game::owner_of` answers of;
  that the evoker and its friends count it among themselves is the evoker's `ally` hook. How it flies through things is `gen_physics.FLIES`'s.
- Compared by `compare.py mob_probe -k evoker`, `-k fangs`, `-k illusioner`, `-k vex`. With eight vexes about it an evoker calls no more, and what it
  does then is not drawn.

## A raid

`tick_raids` runs once a tick, between the scheduled ticks of the fluids and the chunks' (`ServerLevel.tick`), in a game that does not stand.

- **It begins** with `create_or_extend_raid(pi, pos)`: a player's raid omen that has run out, at the place it was had. The centre is the middle
  of the village's points of interest that are held within 64 blocks.
- **It goes on** while the chunk of its centre is here (`active`) and that is in a village; the centre moves with the village.
- **A wave** comes when nobody of the last is left and its three hundred ticks have run (`should_spawn_group`), three, five or seven of them by the
  difficulty it began on, and one more for an omen of two and up. `spawn_wave`: the first who may lead leads.
- **A member** (`Raid::Member`) is an entity by its handle. One that is gone is a member until the raid next looks, once a second
  (`raid_members`), with the health it went with; one that comes back out of a chunk is the same one by its UUID.
- **It is won** forty ticks after the last of them died, lost when the village is no more, and stopped 600 ticks later, or by peace, by the
  game rule, after forty minutes, or for want of a place for a wave to come.

What a vanilla server does with a raid that it has just stopped inside its own tick - the rest of that tick goes on - is kept (`tick_raid`).

## What is kept

`raids.bin`, beside the dimension's chunks: version 1; `Raids.CODEC`'s fields (`write_raids` says the bytes). A reader refuses what no raid can be. The bar is
made anew, `celebration_ticks` and the place of the next wave are not kept, as in vanilla. Who is of a raid is not in it: each raider's tag has
`RaidId`, `Wave` and `CanJoinRaid`, and enters its wave as it is loaded.
