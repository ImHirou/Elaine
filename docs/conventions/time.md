# Time

A clock is changed through `Game::clock_changed` (everyone is told at once, and what is computed
from the time is computed again), and nothing reads "the time of day" but through a clock and a timeline
(`server/clock.hpp`): there is no day-time field to add one to. `clock.cpp` keeps vanilla's float expressions
as they are - a client computes the same clocks by itself. A new command argument whose suggestions the
server gives (`ask_server`) is answered in `Game::ask_server`, and its lines go into `command_probe.py`.

**Every game has a copy of every clock** (`dimensions.md`): a clock is one dimension's (`clock_owner`: the first
whose default it is) and is counted by all three, each for its own players. `clock_changed` is still the one way
one is written, in whichever game the command is typed: it tells that game's players and the hub
(`Setting::kClock`), whose word sets the other copies. A copy that has drifted is set right by the owner
(`sync_clocks`, every twentieth tick) without a word to any client. So: nothing changes a clock but
`clock_changed` and `hear_setting`, a clock's rate and pause are read from the game's own copy, and what must
happen "when the overworld's day begins" happens in the game that asks, by its copy. The game time a client is told
is its own game's count of ticks (the three begin together and part only when one falls behind).

**Without a data pack a day and a moon are the overworld's alone.** What the timelines make of the overworld's clock is read where they
run (`dimension::Type::has_day`, `has_moon`): `sky_darken`, `sun_angle` and `turtle_egg_hatch_chance` are handed the
dimension's type, and in the nether and the end give what the attribute is without a timeline (`dimensions.md`, "What
of a dimension is its type's").

**How many clocks there are is the run's** (`clock_count()`; a data pack brings more, 256 in all): each is an entry of the
arrays that games and world.json have, by its number in memory and by its name on the disk, runs in every dimension, and
is told to whoever joins. One that is no dimension's default is the overworld's to keep (`clock_owner`). A clock whose
pack has gone is forgotten.

# The attributes of a place

What vanilla asks `level.environmentAttributes()` for (`EnvironmentAttributeSystem`): how much light the sky gives, whether
monsters burn or bees stay in, what a bed is for, what a villager is about. **There are two ways to an answer, and whoever
asks one takes the first ahead of the second:**

| Way | When | What |
|---|---|---|
| `if (UNLIKELY(places_ != nullptr)) return says(of_place::kGameplay..., pos)` (`Game::says`, `says_number`; `server/packs/places.cpp`) | a data pack has something to say that no row has, or a test's environment lets timelines run | the general way: `packs::Surroundings` (`server/packs/environment.hpp`), layer over layer as vanilla has them - the attribute's default, the dimension's type, the biome, each timeline of the dimension's by its clock, the weather |
| a constant, a field of `dimension::Type`, `environment::kSays` by the biome, a function of `server/clock.hpp` | else | what the jar's files come to, worked out by `mcgen` |

- **The two are held to one another** by `tests/unit/packs/environment_test.cpp`: at each tick of eight days, in every dimension, in any weather and
  biome. Who changes either sees it there, and **a new question of an attribute has both ways and a line in that test**.
- What a track holds is worked out once a tick, when it is first asked (`next_tick`: a tick begins, or a clock was changed: `Game::attributes_changed`). Eases, keyframes and modifiers are vanilla's expressions in floats, for a client works
  out the same; a track of what is no quantity steps from one keyframe to the next.
- **What goes by a timeline and is no attribute** is asked of the timeline: how many days a villager has seen is `timeline_repetitions` of
  `minecraft:day`, by the clock and the period it has now - never a clock divided by 24000. (It is the one there is.)
- A test's environment lets timelines run behind the weather; what spawns by itself does not go by those (`spawn_rows` stops ahead of them: rows are laid as the server starts).
- Whoever *names* an attribute - the condition `environment_attribute_check`, the number `environment_attribute` - asks `Game::surroundings()`, which is made when it is first asked for: without a pack of the jar's files (`environment_of_the_jar`, some milliseconds once), and no tick goes by it then. All fifty-one are there, a client's too: colours as floats, and what is no quantity
  (a particle, a music) as the tag its codec writes, by which two are one. A line that asks pays by what is there to be worked out (`Surroundings::cost`): a pack may have a thousand tracks run.
- `gameplay/natural_mob_spawns` is rows, by the biome (`spawning::kSpawns`). A dimension that has a say in it - its type, a timeline - has rows of its own behind them, as many again for each thing its timelines come to say, laid as the server starts (`lay_spawns`): `Game::spawn_row` is where a biome's are now. A chunk is populated as it is made by what
  no hour has a say in (`spawn_rows_as_made`: `WorldGenRegion` has the static layers alone).
- It is asked of a block, or of whoever stands there: the biome is that of the cell of four blocks (`noise_biome_at`), and only where a biome says anything of the attribute.
- What the files may say, and what is refused: `data-packs.md`, "Clocks, timelines, dimension types". Compared by `compare.py records_probe -k timelines --pack tools/vanilla/packs/timelines`; scenarios `timelines_*`.

# Weather

What is kept of the weather is `server::Weather` (`server/weather.hpp`: `WeatherData`, and a tick of its cycle
as a pure function that is handed its draws); the game changes it through `Game::set_weather` and
`reset_weather_cycle` only, and the two levels move in `Game::tick_weather` and nowhere else - a client is told
each step there. "Does it rain" is `Game::raining()` / `thundering()` (the levels, as `Level.isRaining` asks them),
never the flags of `Weather`. What rain takes from the sky's light is `sky_darken`'s (`clock.cpp`), brought up to
date once a tick (`update_sky_brightness`). Where rain falls is `Game::raining_at` (`Level.isRainingAt`),
for all who ask: a fire's tick (`server/blocks/fire.cpp`), and - through `phys::World::rains_at`, set only while it rains - whatever burns (`Entity.isInRain`). New behaviour gets its steps in `command_probe.py`, section
`weather` - with durations said, or fewer ticks watched than the least that is drawn (12000).

**What falls, and what freezes**, is `server/precipitation.cpp` (`ServerLevel.tickPrecipitation`): water that turns to ice
in any weather where it is cold, snow that lies and grows to the rule `max_snow_accumulation_height`, and the hand-over
to a cauldron. Vanilla draws a column in every chunk and nearly always finds nothing to do; here the chunks where
something can happen are listed (`SkyChunks`, server/precipitation.hpp: cold at some height by `worldgen::may_freeze`, beside one that is, or
with a cauldron). **A block that comes to care what falls on it is entered there twice**: where a chunk is looked at as
it comes (`look_at_new_chunk`) and where the block is set (`Game::set_block`).

**Lightning** is `server/lightning.cpp`. When it strikes is drawn by the strike and not by the chunk (`draws_before_hit`:
how many draws of `nextInt(n)` miss before the next that hits - the same law, and a tick in which nothing is hit asks
one number); under a clear sky `tick_thunder` is one test. A bolt is made by `Game::strike_lightning` (or `/summon`)
and acts in its own tick, among the entities. Whom it hits it hands to `struck_by_lightning`, which is
`Entity.thunderHit`: **a class with one of its own gets its case there**, and its `thunderHit` in
`gen_mobs.PORTED_MOBS`. Where the rods are is kept by chunk (`rod_chunks_`), and only a rod that is the highest block of
its column counts. The order of a tick is vanilla's: thunder, the mobs that spawn, what falls, the random ticks.
The probes: `block_probe.py`, section `lightning` (rods, copper, fire), `mob_probe.py`, part `lightning` (whom it
hits); a storm and a snowfall are compared with the jar alone, for what they do is drawn.

**The weather is one for the server, and without a data pack only the overworld has any** (`can_have_weather`: `Level.canHaveWeather`;
`Game::has_weather_`): the other games tick none, and `raining()` there is never true. One game advances it (`weather_owner`: the
first dimension that can have any). A pack may give the nether a sky and take its roof: then that game has weather too - the same,
which it is told when it turns (`tell_weather`, `Setting::kWeather`), with two levels of its own that follow a loop later -, and the
timers run twice as fast, for each such level of vanilla's counts them on (`Game::weather_steps_`). `/weather` typed anywhere is
`set_weather`, which tells the hub, and whoever can have weather takes it. That it began or stopped, with the two levels as they are
then, is told to every player of the server (`broadcast_all`: `advanceWeatherCycle`'s `broadcastAll` without a dimension); a level that moves is told to the players of its dimension alone.
