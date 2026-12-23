# Leads

Who is on a lead, who holds it, and what that does to a mob: `Leashable`, what `Mob` and `PathfinderMob` make of it,
`Entity.interact`, `LeadItem`, and the knot on a fence (`LeashFenceKnotEntity`).

## Where things are

| Where | What |
|---|---|
| `tools/mcgen/gen_leashes.py` -> `leashes.hpp` | a row an entity type: whether a lead may hold it and by what (`kCan*`), how long the lead is before it pulls and before it snaps, how fast it follows, four leads or one. Every class of the jar that says something of its own about a lead is a word of its tables, held to the class's code |
| `src/entity/leads.hpp`, `Store::leads`, `Store::homes` | the record of each that is on a lead, and of each that has a home, by slot (`BySlot`): nobody else pays more than `none()` |
| `src/phys/leash.hpp` | the pull: where a lead is made fast to either, the spring, the turning. Pure; `phys::angular_friction` is what is left of the turning a tick later |
| `src/server/entities/leashes.cpp` | everything else |

## The rules

- **`Game::lead_to(slot, holder)` and `Game::let_go(slot, item)` are the only two ways** a mob comes onto a lead and off it
  (`setLeashedTo`; `dropLeash`, and with `item` false `removeLeash`). They tell who sees it, drop the lead, take its home, and
  ask the knot it was tied to whether that holds anybody still. Beside them `Store::leads` is written by a tag that is read
  (`apply_entity_tag`), by a mob that becomes another (`convert_mob`), and by `Store::destroy`, which tells nobody: a knot
  stays when who was tied to it is gone, as in vanilla. **Rows move** in both: ask by slot again.
- **A holder is an entity handle, and is never looked for again.** One that does not resolve is gone, and the lead falls with
  the next tick of who is on it - also where a knot's chunk was unloaded and is back: vanilla has hold of the object, and that
  was removed. A UUID is looked for only where a tag has said it (`Lead::kSaid`), for a hundred ticks.
- **A player who holds leads and goes to another dimension is the same player** (`Lead::kAway`): nothing happens to whom it leads
  until it is back, dies there (`Note::kOwnerDied`), watches there (`RosterWord::kMode`), sees the credits (`Note::kSeesCredits`) or leaves the server
  (`RosterWord::kGone`). One that comes back from death or the credits is another: `holder_leaves(pi, false)`.
- **The tick is at the end of the base tick** (`Entity.baseTick`), between `phys::living_base` and `phys::living_settle`: behind
  gravity's fall count and the water, before what is under 0.003 a tick is dropped, before the mob thinks. `tick_living` does it
  for whoever has a record, and who has one does not rest. What has no tick of its own here (a bee) - no mover that is `kMoverLiving` or `kMoverBoat` - is seen to by
  `tick_still_leads`: it is found, let go of and snapped, not pulled.
- **A boat is led as a mob is** (`tick_boat`, behind its base tick), but makes nothing of its own of it: it does not follow, has no home,
  and when it is broken its lead lies there at once (`AbstractBoat.remove`: `remove_entity`, but where it only leaves). One that a
  player rows is turned by a pull and no more: its velocity is nought on the server, and its client knows of no pull. It snaps as any.
- **A dispenser's shears** cut the leads of the first in the block that has any, of what does not live too (`living_in_block(...,
  true)`), before they shear anybody (`shear_somebody`); who is taken into a bucket leaves its lead (`take_into_bucket`).
- **What a class says of itself is a row**, not a test of a type in `leashes.cpp`. `kCanUnlessAngry` and `kCanUnlessMobRides` answer
  yes: a wolf that can be angry, and what rides, come with whoever ports them - `can_be_leashed` is the place.
- **A home** (`Mob.setHomeTo`: `Game::set_home`, `clear_home`, whoever gives one) is five blocks about the holder, while there is one; an elder
  guardian and a happy ghast make one for themselves. A mind reads it off `ai::Self` (`within_home`,
  `restricted`): `random_pos`, a melee attack that goes on, a target, a block to go to, a blaze's way back. A new goal that asks
  `isWithinHome` or `hasHome` in the jar asks these. It is saved, and outlives a lead that nobody came for: vanilla's.
- **Who is led looks for its way in every tick** (`closeRangeLeashBehaviour`: `ai::nav_move_to_again`, `pathfinding.md`) - and in
  a pen, with its holder outside, looks at all it can reach: what would find the same again is not looked for.
- **What either end makes of it** is a hook of its class (`ClassHooks`), called by `when_leashed_to` (`whenLeashedTo`: in every tick of who is
  led, whatever the distance) and by a pull: `leads`, of who holds the lead - a happy ghast is shown for five ticks more as one that four
  leads hang from (`IS_LEASH_HOLDER`), where what it leads is something four leads hold -, and `pulled`, of who is on it - a happy ghast wants
  to go nowhere any more. It does not walk after its holder (`shouldStayCloseToLeashHolder`: its row has no `kStaysClose`), and keeps no
  home of its own while it is led.
- **A lead that snaps stops the goals that move** (`Mind::disabled`, `Mob.leashTooFarBehaviour`) until the mob's next fifth tick
  (`updateControlFlags`), or until it is led again.
- **`Entity.interact` comes before the mob's own answer** (`interact_on` -> `leash_interact`), and posts its own events: an answer of
  it is final. It is asked of everything that can be clicked: shears cut the leads a player holds, too.
- **The knot** stands in the still grid at the middle of its block, is shown at the block's corner, is not saved, and is no thing of
  the fence's: nobody tells it that the fence is gone. It looks in every hundred and first of its ticks (`tick_knot`), and
  that in its own place of the pass over the entities (`tick_order_`, `kAsleepKnot`): whoever is older - as a rule all that it holds - is
  off its lead a tick after the knot is gone, who is younger in the same. It is a
  `BlockAttachedEntity` as a frame is - a blow, a blast, a spear, a push takes it down - but has no `Hung`: it is **not**
  `entity::is_attached`, nor `Game::hangs`. What may push or hit either asks `Game::attached`, and calls `knock_off`.
- **Who rides and who is led**: a mob that gets on something is let go of (`start_riding`, behind all else: rows have moved), one that is
  put on a lead gets off (`lead_to`); what a player steers has its lead's part in the tick as well (`begin()` in `tick_living`), and
  how fast either end goes is `known_movement` (`getKnownMovement`: of what is steered, who steers it). Who goes to another
  dimension with riders on it lets go of all their leads there (`cross_entity`: `holders_of` while they sit, `led_no_more` when all are gone).

## Who else calls it

A firework rocket in the hand of who glides (`drop_all_leads`); a portal and `/execute in` (`cross_entity`: `led_no_more` of its
holder, once it is gone); `armadillo_roll_up` and a creaking that stops (`still_turning`: `Mob.stopInPlace`); a camel, a sniffer
and an armadillo, who do some things only when they are on no lead (`leashed`); `Game::persistent`.

## What is not there

- A wandering trader's llamas, which it leads from the start: there is no trader. (A llama's caravan is `mob_llama.cpp`'s: it asks `Game::leashed`.)
- A bee that is let go of as it goes into its hive.

## Tests

`tests/unit/leash_test.cpp` (the pull against numbers of a second program, the table, the packet, a home, the way that is looked for
once), `tests/integration/run.py -k lead_ -k leads_are -k a_fence_holds -k who_is_led -k has_a_home -k pulled_up -k moves_a_knot`,
`compare.py mob_probe -k leash`, `bench 'ai: led'`.
