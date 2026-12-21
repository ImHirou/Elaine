// SPDX-License-Identifier: GPL-3.0-or-later
// The endermite (net.minecraft.world.entity.monster.Endermite, 26.3): what is its class's own beside its goals
// (gen_mobs.PORTED_MOBS has the goals; ClimbOnTopOfPowderSnowGoal is goals_idle.cpp's), each function named for
// the method it follows:
//   Endermite.tick                 its body is turned the way it is, before the rest of its tick
//   Endermite.aiStep               it lives two minutes unless something keeps it (`Lifetime`)
// What is NOT here: the particles of the portal about it (a client's).
#include "server/goals.hpp"

namespace server {

using namespace proto;
namespace cold = entity::cold;

// Endermite.tick: "yBodyRot = getYRot(); super.tick()" - whatever turned its body in the last tick, it begins this
// one the way it is turned. (Its setYBodyRot, which turns it the way its body is, is called by nothing that sets
// the body of an endermite: Entity.load, of its own yaw.)
void Game::mite_tick(u32 row, ai::Mind& m) { m.body_yaw = ents_.yaw[row]; }

// Endermite.aiStep, behind Monster's: "if (!isPersistenceRequired()) life = life + 1; if (life >= 2400) discard()" -
// counted where it ticks (a chunk that does not tick keeps it as it was, as vanilla does), and one that a tag says
// is older than that goes in its first tick, kept or not. (Its life is an int: what a tag says may be near the end
// of one, and wraps as Java's does.)
void Game::endermite_ages(u32 slot, u32 row, ai::Mind& m) {
    EndermiteOwn& o = own<EndermiteOwn>(m, mobs::kClassEndermite);
    const entity::Cold* c = ents_.cold(row);
    if (!(c && (c->bits & cold::kPersistent))) o.life = static_cast<i32>(static_cast<u32>(o.life) + 1u);
    if (o.life >= 2400) remove_entity(slot);
}

}  // namespace server
