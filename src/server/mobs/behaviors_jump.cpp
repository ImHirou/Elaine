// SPDX-License-Identifier: GPL-3.0-or-later
// The behaviours of a Brain that jump far (net.minecraft.world.entity.ai.behavior, 26.3), each read from the jar:
//   LongJumpToRandomPos   where it could land and not walk to, it jumps: a block is chosen in the tick it starts in,
//                         two seconds it looks there and gathers itself, and then it is off
//   LongJumpMidJump       while it is in the air: nothing slows it, and it is in another pose
// and the arithmetic of both is ai/long_jump.hpp (LongJumpUtil). They are an activity of their own beside each other -
// Activity.LONG_JUMP - and speak by two memories: LONG_JUMP_MID_JUMP, from the jump until it has landed, and
// LONG_JUMP_COOLDOWN_TICKS, which a CountDownCooldownTicks of the core counts down. A class that chooses its landing
// in another way is built on behaviors_jump.hpp.
#include <cmath>

#include "server/mobs/behaviors_jump.hpp"

#include "ai/navigation.hpp"
#include "ai/path_type.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace attr = entity::attr;

namespace {

// "timeBetweenLongJumps.sample(random)": UniformInt.sample, of the two bounds its row was made with
i32 between_jumps(Game::MobTick& t, const mobs::BehaviorRow& row) {
    return row.n[0] + static_cast<i32>(t.next_int(static_cast<u32>(row.n[1] - row.n[0] + 1)));
}

// What a class makes its two behaviours with: getJumpSound, and LongJumpMidJump.landingSound.
u32 jump_sound(const Game::MobTick& t) {
    switch (t.mind.type) {
        case gen::entity_type::kFrog: return gen::sound::kEntityFrogLongJump;
        default: return gen::sound::kEntityGoatLongJump;
    }
}
u32 landing_sound(const Game::MobTick& t) {
    switch (t.mind.type) {
        case gen::entity_type::kFrog: return gen::sound::kEntityFrogStep;
        default: return gen::sound::kEntityGoatStep;
    }
}

}  // namespace

// ---------------------------------------------------------------------------- a pose

// Entity.setPose of a mob in the middle of its thought. DATA_POSE is refreshDimensions, at once: what the pose makes
// larger again is moved to where it fits (fudgePositionAfterSizeChange), and the rest of its tick is the body of its
// new size (Game::tick_living).
void Behaviors::set_pose(T& t, u8 pose) {
    Game& g = t.g;
    if (g.ents_.pose[t.row] == pose) return;
    const PoseSize before = g.size_of(t.row);
    if (pose != gen::pose::kStanding) g.ents_.make_cold(t.row);  // (which is where Game::has_own_size is asked)
    g.ents_.set_pose(t.row, pose);
    g.wake(t.slot);
    const PoseSize now = g.size_of(t.row);
    if (now.width > before.width || now.height > before.height) g.grown(t.row, before);
    t.self.x = g.ents_.x[t.row], t.self.y = g.ents_.y[t.row], t.self.z = g.ents_.z[t.row];
    t.self.width = now.width, t.self.height = now.height, t.self.eye_height = now.eyes;
}

// ---------------------------------------------------------------------------- LongJumpMidJump

bool Behaviors::mid_jump_can_still_use(T& t, const Row&, void*) { return !t.self.on_ground; }

void Behaviors::mid_jump_start(T& t, const Row&, void*) {
    t.g.movers_[t.slot].body.discard_friction = true;
    set_pose(t, gen::pose::kLongJumping);
}

// stop: on the ground it keeps a tenth of its speed, and is heard to land.
void Behaviors::mid_jump_stop(T& t, const Row& row, void*) {
    Game& g = t.g;
    if (t.self.on_ground) {
        g.ents_.vx[t.row] = g.ents_.vx[t.row] * 0.10000000149011612;
        g.ents_.vz[t.row] = g.ents_.vz[t.row] * 0.10000000149011612;
        g.entity_sound(t.slot, landing_sound(t), cb::Sound::kSourceNeutral, 2.0f, 1.0f);
    }
    g.movers_[t.slot].body.discard_friction = false;
    set_pose(t, gen::pose::kStanding);
    ai::erase_memory(*t.brain, *t.def, mobs::kMemoryLongJumpMidJump);
    ai::set_number(*t.brain, *t.def, mobs::kMemoryLongJumpCooldownTicks, between_jumps(t, row));
}

// ---------------------------------------------------------------------------- LongJumpToRandomPos

// checkExtraStartConditions: on the ground, in no water and no lava, and not in honey - or it is asked again after
// half a cooldown.
bool Behaviors::long_jump_can_start(T& t, const Row& row, void*) {
    const BlockPos at{floor_int(t.self.x), floor_int(t.self.y), floor_int(t.self.z)};
    if (t.self.on_ground && !t.self.in_water && !t.self.in_lava &&
        world::block_of(t.g.world_.block(at.x, at.y, at.z)) != world::block_of(gen::block::kHoneyBlock))
        return true;
    ai::set_number(*t.brain, *t.def, mobs::kMemoryLongJumpCooldownTicks, between_jumps(t, row) / 2);
    return false;
}

void Behaviors::long_jump_start(T& t, const Row&, void* state) {
    LongJumpState& s = *static_cast<LongJumpState*>(state);
    s.has_jump = false;
    s.tries = 20;  // FIND_JUMP_TRIES
    s.from[0] = t.self.x, s.from[1] = t.self.y, s.from[2] = t.self.z;
    s.more = true;  // (jumpCandidates: made where they are looked through, long_jump_tick)
}

// canStillUse: it stands where it stood, and has a jump or may find one. What stops it before it has jumped - it was
// pushed, it found nothing - has it wait for half a cooldown and look elsewhere.
bool Behaviors::long_jump_can_still_use(T& t, const Row& row, void* state) {
    const LongJumpState& s = *static_cast<const LongJumpState*>(state);
    const bool valid = s.from[0] == t.self.x && s.from[1] == t.self.y && s.from[2] == t.self.z && s.tries > 0 &&
                       !t.self.in_water && (s.has_jump || s.more);
    if (!valid && !ai::has_memory(*t.brain, *t.def, mobs::kMemoryLongJumpMidJump)) {
        ai::set_number(*t.brain, *t.def, mobs::kMemoryLongJumpCooldownTicks, between_jumps(t, row) / 2);
        ai::erase_memory(*t.brain, *t.def, mobs::kMemoryLookTarget);
    }
    return valid;
}

void Behaviors::long_jump_tick(T& t, const Row& row, void* state) {
    LongJumpState& s = *static_cast<LongJumpState*>(state);
    if (long_jump_take_off(t, s)) return;
    --s.tries;
    ai::JumpCandidates left({floor_int(t.self.x), floor_int(t.self.y), floor_int(t.self.z)}, static_cast<i32>(row.f[1]),
                            static_cast<i32>(row.f[2]));
    const auto next = [&](BlockPos& pos) {
        pos = left.take([&](u32 bound) { return t.next_int(bound); });
        return true;
    };
    long_jump_pick(t, row, s, left, next, [&](BlockPos pos) { return long_jump_lands(t, pos); });
}

// tick, of one that has chosen: forty ticks after it did (PREPARE_JUMP_DURATION) it jumps the way its body faces to
// be seen - as fast as the way there needs, and with a jump boost faster by that. False: it has not chosen.
bool Behaviors::long_jump_take_off(T& t, LongJumpState& s) {
    if (!s.has_jump) return false;
    if (t.env.game_time - s.prepare_start < 40) return true;
    Game& g = t.g;
    phys::Body& body = g.movers_[t.slot].body;
    t.self.yaw = t.mind.body_yaw;
    body.discard_friction = true;
    const double length = std::sqrt(s.jump[0] * s.jump[0] + s.jump[1] * s.jump[1] + s.jump[2] * s.jump[2]);
    const double boosted = length + static_cast<double>(0.1f * static_cast<float>(body.jump_boost));  // getJumpBoostPower
    const double scale = boosted / length;
    const double vel[3] = {s.jump[0] * scale, s.jump[1] * scale, s.jump[2] * scale};
    // Entity.setDeltaMovement: "if (deltaMovement.isFinite())" (a jump of no length at all: to half a block from where
    // it stands)
    if (std::isfinite(vel[0]) && std::isfinite(vel[1]) && std::isfinite(vel[2]))
        g.ents_.vx[t.row] = vel[0], g.ents_.vy[t.row] = vel[1], g.ents_.vz[t.row] = vel[2];
    ai::set_flag(*t.brain, *t.def, mobs::kMemoryLongJumpMidJump, true);
    // (A goat's getJumpSound is by its voice: "goat.isScreamingGoat() ? GOAT_SCREAMING_LONG_JUMP : GOAT_LONG_JUMP".)
    const bool screams = t.mind.type == gen::entity_type::kGoat && g.screams(t.row);
    g.entity_sound(t.slot, screams ? gen::sound::kEntityGoatScreamingLongJump : jump_sound(t), cb::Sound::kSourceNeutral, 1.0f,
                   1.0f);
    return true;
}

// defaultAcceptableLandingSpot: "level.getBlockState(targetPos.below()).isSolidRender() &&
// body.getPathfindingMalus(WalkNodeEvaluator.getPathTypeStatic(body, targetPos)) == 0.0f".
bool Behaviors::long_jump_lands(T& t, BlockPos pos) {
    return ai::nav_stable_destination(t.env.blocks, pos) &&
           t.self.malus[static_cast<u32>(ai::cell_type(t.env.blocks, pos.x, pos.y, pos.z))] == 0.0f;
}

// calculateOptimalJumpVector: of the four angles (ALLOWED_ANGLES), in an order that is drawn ("Collections.shuffle":
// java.util.Random's draws, one for each but the first, from the end), the first that has a jump to the middle of the
// block no faster than "(float) (getAttributeValue(JUMP_STRENGTH) * maxJumpVelocityMultiplier)".
bool Behaviors::long_jump_vector(T& t, const Row& row, BlockPos pos, double out[3]) {
    Game& g = t.g;
    i32 angles[4] = {65, 70, 75, 80};
    for (u32 i = 4; i > 1; --i) std::swap(angles[i - 1], angles[t.next_int(i)]);
    const float fastest = static_cast<float>(g.ents_.attrs.value(t.slot, attr::kJumpStrength) * static_cast<double>(row.f[0]));
    const double gravity =  // getGravity
        g.movers_[t.slot].body.no_gravity ? 0.0 : g.ents_.attrs.value(t.slot, attr::kGravity);
    const PoseSize size = g.long_jump_size(t.row);
    const double from[3] = {t.self.x, t.self.y, t.self.z};
    const double to[3] = {static_cast<double>(pos.x) + 0.5, static_cast<double>(pos.y) + 0.5, static_cast<double>(pos.z) + 0.5};
    // Level.noCollision(body, box): no block's shape, and nothing that can be collided with. (The world's border is not
    // built.)
    const auto clear = [&](const world::Aabb& box) {
        return world::no_collision(t.env.blocks, box, world::kAskSections, t.self.who) && !g.shulker_touches(box, t.row);
    };
    for (const i32 angle : angles)
        if (ai::jump_vector(from, to, fastest, angle, gravity, size.width, size.height, clear, out)) return true;
    return false;
}

}  // namespace server
