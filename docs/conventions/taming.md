# Taming

Whose a mob is and what it does for being somebody's: `OwnableEntity` and `TamableAnimal` - a wolf, a cat, a parrot, a nautilus and
its zombie. (A horse is somebody's too, but no `TamableAnimal`: its flags and its temper are `mob_horse.cpp`'s; and a vex is the evoker's
that called it: `mob_vex.cpp`. `owner_of`, `owner_ref` and `root_owner` know all three; `is_tame` and `owned_by` are a
`TamableAnimal`'s alone.) The first that is whole is the wolf, `mob_wolf.cpp`: read it before writing another.

## Where things are

| Where | What |
|---|---|
| `entity::Cold::tame`, `owner`, `told_to_sit` | `DATA_FLAGS_ID` as it is (`tame::kSits`, `kTame`), `DATA_OWNERUUID_ID` (an `entity::Ref`), `orderedToSit`, which nobody is told. The entity's and not the mind's: one that does not think has them, shown and kept. Written by `Store::set_tame_flag` and `set_owner`, and by the game's functions below |
| `src/server/mobs/tame.cpp` | everything the game does about them, a function a method of `TamableAnimal` |
| `src/server/mobs/class_hooks.hpp`, "what may be tame" | what a class below `TamableAnimal` says of itself: `tamed`, `wants_to_attack`, `flies_to_owner`, and `may_mate`, `use_item`, `eats` |
| `src/server/mobs/goals_tame.cpp` | the six goals: `SitWhenOrderedToGoal`, `FollowOwnerGoal`, `OwnerHurtByTargetGoal`, `OwnerHurtTargetGoal`, `NonTameRandomTargetGoal`, `TamableAnimal$TamableAnimalPanicGoal` |
| `entity::is_tamable(type)`, `mobs::kClassTamableAnimal` | "instanceof TamableAnimal": of a type, whether it thinks or not; of a mind |

## The rules

- **Tame, and whose** are two things in vanilla and here: `is_tame(row)`, and `owner_of(row)` (`getOwner`: the row of who that is, if
  that one is here and lives), `owner_ref(row)` (`getOwnerReference`: the UUID, for ever), `owned_by(row, who)` (`isOwnedBy`: no
  lookup). `isTame()` in the jar is the first, `getOwner() != null` the second: a dog whose player is not on the server is tame and
  has no owner.
- **`told_to_sit` is what it was told, `sits` what is seen**: a hand calls `tell_to_sit`, and goals call `set_sits`: `SitWhenOrderedToGoal`,
  and a cat's own, which sits down on a chest that nobody told it to (`CatSitOnBlockGoal`). Who asks whether one sits there, as a chest
  does (`Game::chest_blocked`), asks `sits`.
- **One becomes somebody's by `tame_by(row, pi)`** (`tame(player)`), a young one by `Offspring::owner` (`tame_offspring`, which
  `offspring_of` runs for every tamable class; an egg used on a tame one goes the same way), one that is read by its tag.
  All of them end in `set_tame`, which runs the class's `tamed` hook: a class changes what goes with it - a wolf's health, a cat's goal
  of keeping away - there and nowhere else. It may be run for one that is so already.
- **`try_to_tame(row, pi, one_in)`** is what every `tryToTame` begins with: the draw, then hearts (event 7) or smoke (6). What a class
  does beside - it stops, forgets whom it is after, sits down - stands behind it, where it answers true.
- **What is fed** - `feed_tame(row, pi, hand, factor, otherwise)`: `feed`, which mends by what the stack is worth as food
  (`item::food_of`: a fish in a bucket too, which nobody eats) - and what is used up on any animal goes through
  `use_up_food` (`Mob.usePlayerItem`), which leaves what the stack leaves (a stew's bowl); never `consume` for a food.
- **Whom it goes after**: `can_attack` is never its owner (for every tamable type), `can_target` of a fight is never an ally of it
  (`allied`: `isAlliedTo` - its owner, whom its owner sides with, who is of its team, which is its owner's where it has none of its own), and the class's `wants_to_attack` (`wantsToAttack`) is asked by
  the two goals that go by the owner alone. A pack that is called (`alert_others`) is who has the same owner, nobody's among them
  (`same_owner`).
- **Whom somebody hurt last** (`getLastHurtMob`, its tick) is `last_hurt_mob` and `last_hurt_mob_tick`, of anybody that lives, set by
  `hurt_somebody` where vanilla calls `setLastHurtMob`: a player's blow and stab, a mob's (`mob_attack` - a class with a blow of its own
  that ends in `Mob.doHurtTarget` calls it itself), an arrow and a burst of wind, hurt or not. What hurt it, within so many ticks, is
  `last_damage(row, ticks)`.
- **What a wolf bites, its owner bit**: `hurt_by_player` (`LivingEntity.resolvePlayerResponsibleForDamage`) is the one place that says
  whose the last hit was. It goes by the UUID - the owner may be anywhere -, and it is a wolf's alone, not a cat's.
- **Its owner reads what it died of** (`TamableAnimal.die`; the rule `show_death_messages`): `tell_owner_of_death`, which
  `Game::die` runs for every tamable type behind its class's `die` - no class does it. The message is `death_message(row)`, a
  player's too; what hurt one that may be tame is kept in `fights_` (`record_fight`), of no other mob. An owner in another
  dimension is told by a note (`Note::kSays`: a system message for a player who is elsewhere).
- **Its eating** is heard by `tame_eats`: the `eats` hook, or the eating sound of its variant at a pitch of one (a cat's). A wolf has none.
- **What only a tame one may wear** is asked where slots are: the hook `can_use_slot` (a nautilus's saddle and armor),
  and `dispenser_slot` for who takes it of a dispenser. Neither `TamableAnimal` nor `Wolf` says anything of a dispenser: a wolf is
  dressed by one only if it may pick things up.
- **While it follows, water costs it nothing** (`FollowOwnerGoal` sets the malus): `TamableOwn::water_free`, which `self_of` asks by
  `malus_of`. A class that writes the malus of water at another time does it there too.
- **An owner who is elsewhere** - in another dimension - is nobody to `owner_of`, where vanilla's `getOwner` finds them (`owner_elsewhere`
  says that they are). Its animal sits down in both; in water or in the air vanilla's makes for the place in its own dimension that
  has the owner's coordinates, and here it stays about (agreed to: `dimensions.md`, 13).
- **One that nobody told to sit and whose owner is away** starts its goal anew with every look in vanilla, and whoever sees it is
  told the same flags ten times a second; here it goes on (`sit_can_continue`).

## A class that may be tame

1. Its chain in `gen_mobs.PORTED_MOBS`: `TamableAnimal` is there. Its goals, as the bytecode has them, with what the port makes of
   them: `("goal", 2, "SitWhenOrderedToGoal", "", {})`,
   `("goal", 6, "FollowOwnerGoal", "1, 10.0f, 2", {"speed": 1.0, "start": 10.0, "stop": 2.0})`,
   `("goal", 1, "TamableAnimal$TamableAnimalPanicGoal", "1.5d", {"speed": 1.5})` - with a tag of its own, `"causes":
   "PANIC_ENVIRONMENTAL_CAUSES"` -, `("target", 1, "OwnerHurtByTargetGoal", "", {})`, `("target", 2, "OwnerHurtTargetGoal", "", {})`,
   `("target", 1, "NonTameRandomTargetGoal", "Turtle.class, 0, Turtle.BABY_ON_LAND_SELECTOR", {"target": "Turtle", "must_see": False,
   "selector": "Turtle.BABY_ON_LAND_SELECTOR"})`; a selector that asks for nothing but types is `"only": ["sheep", ...]`.
2. Its hooks (`mob-ai.md`, "A class's hooks"), with whatever of `flies_to_owner`, `tamed`, `wants_to_attack`, `may_mate`, `use_item`,
   `eats` it has of its own.
3. Its hand (`interact`). A wolf and a cat act on both sides of `Animal`'s: what is behind it - "`interactionResult = super.
   mobInteract(player, hand); if (!interactionResult.consumesAction() && isOwnedBy(player)) setOrderedToSit(...)`" - asks
   `Game::mob_interact_shared(pi, row, hand)`, which is "`super.`", and answers for good. (Food for one that is whole has it fall in
   love; one that sat down before `Animal`'s hand would never.) Ask for the row by its slot behind it.
4. Nothing of its owner, its flags, its tag (`Owner`, `Sitting`): those are read, shown and kept for every tamable type.
5. Whether it goes when nobody is near is the class's (`removeWhenFarAway`, `requiresCustomPersistence`), not `TamableAnimal`'s.

## On a shoulder

`src/server/mobs/shoulders.cpp`, a function a method of `ServerPlayer`; whoever wants to sit there is a class below
`ShoulderRidingEntity` - of which there is the parrot.

- **Who sits on a player is no entity**: it is its tag (`Player::shoulders[2]`, the left one first; `saveWithoutId` and its `id`), in no
  level, with no tick and no id. It is an entity again, of the UUID it had, when it comes off - and anew: what no tag keeps (how long ago
  it was hurt, where it was going, the hundred ticks before it may sit down again) begins at nought.
- **`put_on_shoulder(pi, side, tag)` is the one writer** (`setShoulderEntityLeft`, `Right`): with the tag goes what everybody who sees the
  player is shown, the coat of the parrot it names (`entity::Cold::shoulder_parrot`: DATA_SHOULDER_PARROT_LEFT and `_RIGHT`, a variant and
  one, 0 for nobody), and whether it is heard (`Shoulder::voice`).
- **`sit_on_shoulder(pi, row)`** says no to who rides, does not stand on the ground, or is in water or powder snow, and to a third (that
  its owner does not fly is the goal's to ask). The mob is the caller's to
  take away, behind its own tick (`ParrotOwn::landed`, the class's `after` hook): nothing in the middle of a tick loses its row.
- **`empty_shoulders(pi)`** (`removeEntitiesOnShoulder`) takes both off, the left one first, seven tenths of a block over the player's feet
  - in the player's own tick over where its travel on the server has just taken it (`Player::own.at`), not where its client is -,
  and does nothing until twenty-one ticks after the last sat down. Who calls it: a hit, ahead of what the difficulty makes of it - one that
  hurts nobody in peace has them off -, a death, riptide, becoming a spectator, and the end of the player's tick (`tick_shoulders`: fallen
  more than half a block, in water or powder snow, flying, asleep). A new way for a player to be thrown about is asked in the jar whether it
  calls it too. A tick of a player with nobody on it is one test (`Player::shouldered`).
- **They go where the player goes**: through a portal and into its file with it (`what-is-kept-on-disk.md`, a player's file 17), and it is
  only in that file that they are, not in a chunk's. Whoever dies within those twenty ticks still has them when it comes back (`restoreFrom` takes both over).
- Compared by `mob_probe.py -k parrot`; the scenarios are `tests/integration/scenarios/parrot.py`.
