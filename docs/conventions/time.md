# Time

A clock is changed through `Game::clock_changed` (everyone is told at once, and what is computed
from the time is computed again), and nothing reads "the time of day" but through a clock and a timeline
(`server/clock.hpp`): there is no day-time field to add one to. `clock.cpp` keeps vanilla's float expressions
as they are - a client computes the same clocks by itself. A new command argument whose suggestions the
server gives (`ask_server`) is answered in `Game::ask_server`, and its lines go into `command_probe.py`.
