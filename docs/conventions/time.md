# Time

A clock is changed through `Game::clock_changed` (everyone is told at once, and what is computed
from the time is computed again), and nothing reads "the time of day" but through a clock and a timeline
(`server/clock.hpp`): there is no day-time field to add one to. `clock.cpp` keeps vanilla's float expressions
as they are - a client computes the same clocks by itself. A new command argument whose suggestions the
server gives (`ask_server`) is answered in `Game::ask_server`, and its lines go into `command_probe.py`.

# Weather

What is kept of the weather is `server::Weather` (`server/weather.hpp`: `WeatherData`, and a tick of its cycle
as a pure function that is handed its draws); the game changes it through `Game::set_weather` and
`reset_weather_cycle` only, and the two levels move in `Game::tick_weather` and nowhere else - a client is told
each step there. "Does it rain" is `Game::raining()` / `thundering()` (the levels, as `Level.isRaining` asks them),
never the flags of `Weather`. What rain takes from the sky's light is `sky_darken`'s (`clock.cpp`), brought up to
date once a tick (`update_sky_brightness`). Where rain falls is `Game::raining_at` (`Level.isRainingAt`),
for all who ask: a fire's tick (`server/fire.cpp`), and - through `phys::World::rains_at`, set only while it rains - whatever burns (`Entity.isInRain`). The rest of what rain does to a block or an entity is not written yet, and begins there. New behaviour gets its steps in `command_probe.py`, section
`weather` - with durations said, or fewer ticks watched than the least that is drawn (12000).
