// SPDX-License-Identifier: GPL-3.0-or-later
// The behaviours of a Brain that keep a mob away from something, and that make it forget
// (net.minecraft.world.entity.ai.behavior, 26.3), each read from the jar - one-shots all of them, over the memory
// their row names (gen::mobs::BehaviorRow::memory):
//   BecomePassiveIfMemoryPresent     while it knows of that, it is passive for a time, and after nobody (PACIFIED)
//   SetWalkTargetAwayFrom            nearer to it than it would be, it walks away from it: a place, or an entity
//   EraseMemoryIf                    it forgets it, where its class says so (gen::mobs::kForget*)
#include "server/mobs/behaviors.hpp"

#include "ai/random_pos.hpp"

namespace server {

using namespace proto;

// An entity as a memory keeps it that asks where it is (ai::Remembered): who, and its place now.
ai::Remembered Behaviors::remember(Game& g, u32 row) {
    return {g.ents_.handle(row), {g.ents_.x[row], g.ents_.y[row], g.ents_.z[row]}};
}
// Where one of those is now. Its row; kNone: it is gone, and its place is where it was when it was last asked for - which,
// of one that is fled from or kept away from, is the last tick it was there (walk_away_trigger asks every tick). (Vanilla's
// object is where it was as it went.)
u32 Behaviors::refresh(Game& g, ai::Remembered& who) {
    const u32 row = g.ents_.resolve(who.entity);
    if (row != entity::kNone) who = remember(g, row);
    return row;
}

// Its trigger, of a mob that is not passive yet and knows of what makes it so: "pacified.setWithExpiry(true,
// pacifyDuration); attackTarget.erase()".
bool Behaviors::become_passive_trigger(T& t, const Row& row, void*) {
    ai::set_flag(*t.brain, *t.def, mobs::kMemoryPacified, true, row.n[0]);
    ai::erase_memory(*t.brain, *t.def, mobs::kMemoryAttackTarget);
    return true;
}

// Its trigger. One that walks somewhere already is let be, unless this may interrupt it (n[1]) - and also then, where it
// walks at this speed and not towards what it is to be away from. Else, nearer to it than n[0], the first of ten places
// away from it that will do is walked to (LandRandomPos.getPosAway(body, 16, 7, avoidPosition)).
bool Behaviors::walk_away_trigger(T& t, const Row& row, void*) {
    Game& g = t.g;
    ai::Memory* from = ai::memory_of(*t.brain, *t.def, row.memory);
    if (!from) return false;  // (its condition says it is there)
    double avoid[3];
    if (mobs::kMemoryValue[row.memory] == mobs::kValuePos) {  // "Vec3::atBottomCenterOf"
        avoid[0] = static_cast<double>(from->v.pos.x) + 0.5, avoid[1] = static_cast<double>(from->v.pos.y);
        avoid[2] = static_cast<double>(from->v.pos.z) + 0.5;
    } else {  // "Entity::position"
        // (Before anything is answered, so that the memory keeps up with them while the mob walks: who goes meanwhile was
        // where they last were, not where they stood as the walk was chosen.)
        refresh(g, from->v.who);
        for (u32 k = 0; k < 3; ++k) avoid[k] = from->v.who.at[k];
    }
    ai::Memory* walk = ai::memory_of(*t.brain, *t.def, mobs::kMemoryWalkTarget);
    if (walk && row.n[1] == 0) return false;
    // "bodyPosition.closerThan(avoidPosition, (double) desiredDistance)"
    const double ax = avoid[0] - t.self.x, ay = avoid[1] - t.self.y, az = avoid[2] - t.self.z;
    const double distance = static_cast<double>(row.n[0]);
    if (!(ax * ax + ay * ay + az * az < distance * distance)) return false;
    if (walk && walk->v.walk.speed == row.f[0]) {
        // "currentDirection.dot(avoidDirection) < 0.0": it is on its way from it
        double to[3];
        current_position(g, walk->v.walk.target, to);
        if ((to[0] - t.self.x) * ax + (to[1] - t.self.y) * ay + (to[2] - t.self.z) * az < 0.0) return false;
    }
    for (u32 i = 0; i < 10; ++i) {
        double pos[3];
        if (!ai::land_random_pos_away(Goals::pos_ask(t), 16, 7, avoid, pos)) continue;
        // "new WalkTarget(fleeToPos, speedModifier, 0)", of a Vec3: "new BlockPosTracker(BlockPos.containing(target))" - the
        // block it is in, whose middle currentPosition is, above.
        set_walk_target(t, block_tracker({floor_int(pos[0]), floor_int(pos[1]), floor_int(pos[2])}), row.f[0], 0);
        break;
    }
    return true;
}

// Its trigger: "if (!predicate.test(body)) return false; memory.erase(); return true".
bool Behaviors::erase_memory_trigger(T& t, const Row& row, void*) {
    bool forgets = false;
    switch (row.n[0]) {
        // HoglinAi.isBreeding: "body.getBrain().hasMemoryValue(MemoryModuleType.BREED_TARGET)"
        case mobs::kForgetHoglinBreeding: forgets = ai::has_memory(*t.brain, *t.def, mobs::kMemoryBreedTarget); break;
        // HoglinAi.wantsToStopFleeing: "body.isAdult() && !piglinsOutnumberHoglins(body)"
        case mobs::kForgetHoglinStopsFleeing:
            forgets = !is_baby(t.g, t.row) && !piglins_outnumber(t.g, t.row, *t.brain, *t.def);
            break;
        default: forgets = row.n[0] >= mobs::kFirstNamedForget && named_forget(t, row.n[0]); break;
    }
    if (forgets) ai::erase_memory(*t.brain, *t.def, row.memory);
    return forgets;
}

}  // namespace server
