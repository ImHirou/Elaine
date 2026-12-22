// SPDX-License-Identifier: GPL-3.0-or-later
// Clouds of an effect: AreaEffectCloud - what a lingering potion leaves, and the dragon's breath. (Not built yet.)
#include "server/game.hpp"

namespace server {

u32 Game::spawn_cloud(const CloudSpec&) { return kNone; }
u32 Game::shoot_dragon_fireball(u32, const double[3], const double[3]) { return kNone; }

}  // namespace server
