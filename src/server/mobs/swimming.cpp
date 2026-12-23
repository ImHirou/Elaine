// SPDX-License-Identifier: GPL-3.0-or-later
// The game's side of a body that swims (docs/conventions/physics.md, "What swims"): what the physics is told of it that only
// its mind knows - is it after somebody, does it want to swim - and a goal that moves its mob itself.
#include "server/mobs/class_hooks.hpp"

#include PROTO_GEN_PHYSICS_HPP

namespace server {

namespace gp = proto::gen::physics;

// Drowned.wantsToSwim(), of whoever has such a thing (ClassHooks::wants_to_swim).
bool Game::wants_to_swim(u32 row, const ai::Mind& m) const {
    const auto wants = hooks_of(m.type).wants_to_swim;
    return wants != nullptr && !no_ai(row) && wants(*this, row, m);
}

// Behind the thought, before the body moves: what travelInWater of its class asks of the mob (Kind::water_travel is not
// kWaterDefault's).
void Game::swims_on(u32 row, const ai::Mind& m, const phys::Kind& kind, phys::Body& b) const {
    if (kind.water_travel == gp::kWaterSwims) b.wants_to_swim = wants_to_swim(row, m);
    if (kind.water_sink == 0.0) return;
    b.keeps_up = target_of(row, m) != kNone;  // "if (getTarget() == null)" it sinks
    if (const auto more = hooks_of(m.type).swims) more(*this, row, m, b);
}

// "mob.moveRelative(speed, new Vec3(mob.xxa, mob.yya, mob.zza)); mob.move(MoverType.SELF, mob.getDeltaMovement())", in the
// middle of a goal's tick: the mob is where that took it for the rest of its thought, and its tick's own move goes on from there.
void Game::stroke(MobTick& t, float speed) {
    const phys::Kind kind = kind_of(t.slot, t.row);
    phys::World w = phys_world(t.slot);
    phys::Motion m = motion_of(t.row);
    phys::Body& b = movers_[t.slot].body;
    phys::stroke(w, kind, m, b, t.mind.steer, speed, t.self.yaw);
    store_motion(t.row, m, b);
    t.self.x = m.pos[0], t.self.y = m.pos[1], t.self.z = m.pos[2];
    t.self.who.bottom = m.pos[1];
    t.self.on_ground = b.on_ground;
    t.self.in_water = b.in_water, t.self.eyes_in_water = b.eyes_in_water;
}

}  // namespace server
