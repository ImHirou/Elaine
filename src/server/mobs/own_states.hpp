// SPDX-License-Identifier: GPL-3.0-or-later
// What the classes of a family keep behind their mind, a header a family (docs/conventions/mob-ai.md, "A class's hooks"):
// server/mobs/own/<family>.hpp has the structs and MOBS_OWN(<Class>, <Struct>) for each. The families are those of
// tools/mcgen/mobs/ (FAMILIES); one that keeps nothing has no file. Included by server/mobs/goals.hpp, and by nothing else.
#pragma once

#include "server/mobs/goals.hpp"

#if __has_include("server/mobs/own/shared.hpp")
#include "server/mobs/own/shared.hpp"
#endif
#if __has_include("server/mobs/own/tamable.hpp")
#include "server/mobs/own/tamable.hpp"
#endif
#if __has_include("server/mobs/own/fish.hpp")
#include "server/mobs/own/fish.hpp"
#endif
#if __has_include("server/mobs/own/squids.hpp")
#include "server/mobs/own/squids.hpp"
#endif
#if __has_include("server/mobs/own/dolphin.hpp")
#include "server/mobs/own/dolphin.hpp"
#endif
#if __has_include("server/mobs/own/axolotl.hpp")
#include "server/mobs/own/axolotl.hpp"
#endif
#if __has_include("server/mobs/own/tadpole.hpp")
#include "server/mobs/own/tadpole.hpp"
#endif
#if __has_include("server/mobs/own/turtle.hpp")
#include "server/mobs/own/turtle.hpp"
#endif
#if __has_include("server/mobs/own/guardians.hpp")
#include "server/mobs/own/guardians.hpp"
#endif
#if __has_include("server/mobs/own/drowned.hpp")
#include "server/mobs/own/drowned.hpp"
#endif
#if __has_include("server/mobs/own/nautiluses.hpp")
#include "server/mobs/own/nautiluses.hpp"
#endif
#if __has_include("server/mobs/own/cubes.hpp")
#include "server/mobs/own/cubes.hpp"
#endif
#if __has_include("server/mobs/own/sulfur_cube.hpp")
#include "server/mobs/own/sulfur_cube.hpp"
#endif
#if __has_include("server/mobs/own/phantom.hpp")
#include "server/mobs/own/phantom.hpp"
#endif
#if __has_include("server/mobs/own/bat.hpp")
#include "server/mobs/own/bat.hpp"
#endif
#if __has_include("server/mobs/own/ghasts.hpp")
#include "server/mobs/own/ghasts.hpp"
#endif
#if __has_include("server/mobs/own/illagers.hpp")
#include "server/mobs/own/illagers.hpp"
#endif
#if __has_include("server/mobs/own/vex.hpp")
#include "server/mobs/own/vex.hpp"
#endif
#if __has_include("server/mobs/own/raiders.hpp")
#include "server/mobs/own/raiders.hpp"
#endif
#if __has_include("server/mobs/own/wither.hpp")
#include "server/mobs/own/wither.hpp"
#endif
#if __has_include("server/mobs/own/piglins.hpp")
#include "server/mobs/own/piglins.hpp"
#endif
#if __has_include("server/mobs/own/warden.hpp")
#include "server/mobs/own/warden.hpp"
#endif
#if __has_include("server/mobs/own/breeze.hpp")
#include "server/mobs/own/breeze.hpp"
#endif
#if __has_include("server/mobs/own/wolf.hpp")
#include "server/mobs/own/wolf.hpp"
#endif
#if __has_include("server/mobs/own/cats.hpp")
#include "server/mobs/own/cats.hpp"
#endif
#if __has_include("server/mobs/own/parrot.hpp")
#include "server/mobs/own/parrot.hpp"
#endif
#if __has_include("server/mobs/own/allay.hpp")
#include "server/mobs/own/allay.hpp"
#endif
#if __has_include("server/mobs/own/bee.hpp")
#include "server/mobs/own/bee.hpp"
#endif
#if __has_include("server/mobs/own/fox.hpp")
#include "server/mobs/own/fox.hpp"
#endif
#if __has_include("server/mobs/own/panda.hpp")
#include "server/mobs/own/panda.hpp"
#endif
#if __has_include("server/mobs/own/rabbit.hpp")
#include "server/mobs/own/rabbit.hpp"
#endif
#if __has_include("server/mobs/own/copper_golem.hpp")
#include "server/mobs/own/copper_golem.hpp"
#endif
#if __has_include("server/mobs/own/villager.hpp")
#include "server/mobs/own/villager.hpp"
#endif
#if __has_include("server/mobs/own/trader.hpp")
#include "server/mobs/own/trader.hpp"
#endif
#if __has_include("server/mobs/own/camel_husk.hpp")
#include "server/mobs/own/camel_husk.hpp"
#endif
#if __has_include("server/mobs/own/giant.hpp")
#include "server/mobs/own/giant.hpp"
#endif
#if __has_include("server/mobs/own/spears.hpp")
#include "server/mobs/own/spears.hpp"
#endif
#if __has_include("server/mobs/own/frostbite.hpp")
#include "server/mobs/own/frostbite.hpp"
#endif
