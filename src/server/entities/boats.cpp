// SPDX-License-Identifier: GPL-3.0-or-later
// Boats and rafts, with a chest or without (AbstractBoat, Boat, Raft, AbstractChestBoat, ChestBoat, ChestRaft, BoatItem,
// BoatDispenseItemBehavior, LilyPadBlock.entityInside, 26.3): how one is put down, its tick, who gets in, the column of bubbles
// under it, its paddles. How it floats, slides and falls is phys/boat.hpp's; who sits where, gets on and off, and the word of the
// client that rows it are server/riding.cpp's; what every hull has in common - hit, broken, what is behind its screen -
// server/entities/vehicles.cpp's. docs/conventions/riding.md, "A boat".
//
// What is NOT here:
//   * what is the client's alone: controlBoat, how the hull rocks over bubbles (getBubbleAngle), the splashes, animateHurt.
#include "server/entities/boats.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <utility>

#include "base/log.hpp"
#include "nbt/nbt.hpp"
#include "phys/mth.hpp"
#include "server/game.hpp"
#include "server/mobs/piglins.hpp"
#include "world/fluid.hpp"

#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_RIDING_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace dmg = proto::gen::damage;
namespace entity_type = proto::gen::entity_type;
namespace gp = proto::gen::physics;
namespace gr = proto::gen::riding;

namespace {

constexpr float kTimeToEject = 60.0f;                                         // TIME_TO_EJECT
constexpr i32 kBubbleTime = 60;                                               // BUBBLE_TIME
constexpr u8 kEventBubblesDown = 71, kEventBubblesUp = 72;                    // handleEntityEvent
constexpr double kReach = 0.20000000298023224, kLow = -0.009999999776482582;  // "getBoundingBox().inflate(0.2f, -0.01f, 0.2f)"

// An AbstractChestBoat: its chest has the other seat (getMaxPassengers).
bool has_chest(u32 type) { return gr::kRows[type].room == 1; }

bool contains(const world::Aabb& box, const double at[3]) {  // AABB.contains
    return at[0] >= box.min[0] && at[0] < box.max[0] && at[1] >= box.min[1] && at[1] < box.max[1] && at[2] >= box.min[2] &&
           at[2] < box.max[2];
}

}  // namespace

// ---------------------------------------------------------------------------- it is made, it goes

void Game::boat_made(u32 slot) {
    const u32 row = ents_.by_slot(slot);
    Boat& boat = boats_.make(slot);
    boat.at[0] = ents_.x[row], boat.at[1] = ents_.y[row], boat.at[2] = ents_.z[row];
    if (has_chest(ents_.type[row])) make_hold(slot, 27);  // AbstractChestBoat.CONTAINER_SIZE
}

void Game::boat_gone(u32 slot) { boats_.drop(slot); }

// ---------------------------------------------------------------------------- its tick

// AbstractBoat.tick, in its order. Whoever sits in it is not moved here (tick_passengers, behind this) - but thrown out, where a
// boat has been under water for sixty ticks, or a column of bubbles drags it down.
void Game::tick_boat(u32 slot, u32 row) {
    // Nobody in it, and nothing about it that runs out by itself? Then what it was is kept, to see whether this tick changes any
    // of it (sleep).
    const bool alone = !ents_.mounted(row);
    const phys::Motion motion_before = motion_of(row);
    const i32 frost_before = ents_.frozen(row);
    phys::Body body_before;
    if (alone) body_before = movers_[slot].body;

    phys::World w = phys_world(slot);
    phys::Motion m = motion_before;
    Boat* boat = boats_.find(slot);
    const double yd_before = boat->way.last_yd;
    phys::look_about(w, phys::kBoat, m, 0.0);
    boat->way.before = boat->way.status;
    boat->way.status = phys::boat_status(w, m.pos, boat->way);
    boat->out_of_control = boat->way.under_water() ? boat->out_of_control + 1.0f : 0.0f;
    if (UNLIKELY(boat->out_of_control >= kTimeToEject) && is_vehicle(row)) {
        eject_passengers(row);
        if ((row = ents_.by_slot(slot)) == kNone) return;
    }
    if (const i32 hurt_time = ents_.hull(row).hurt; hurt_time > 0) ents_.set_hurt_time(row, hurt_time - 1);
    if (const float damage = ents_.hull(row).damage; damage > 0.0f) ents_.set_damage(row, damage - 1.0f);

    // Entity.baseTick. (Its portal has had its turn at the head of the pass: handle_portals.)
    const double began[3] = {m.pos[0], m.pos[1], m.pos[2]};
    if (UNLIKELY(phys::shot_base_tick(w, phys::kBoat, m, movers_[slot].body) == phys::Fate::kGone))
        return remove_entity(slot);              // "onBelowWorld() { discard(); }"
    const bool rowed = driver_of(row) != kNone;  // "!isLocalInstanceAuthoritative()": a client moves it
    if (phys::Body& body = movers_[slot].body; UNLIKELY(body.splashed) && rowed) {
        // Entity.doWaterSplashEffect: "entity = requireNonNullElse(getControllingPassenger(), this)", whose movement it is that
        // is heard, at 0.9 and not 0.2 of it.
        const u32 who = driver_of(row);
        const double x = ents_.vx[who], y = ents_.vy[who], z = ents_.vz[who];
        body.splash_volume = std::min(
            1.0f, static_cast<float>(std::sqrt(x * x * 0.20000000298023224 + y * y + z * z * 0.20000000298023224)) * 0.9f);
    }
    if (!boat_burnt(slot, took_fire(row, movers_[slot].body, began, false))) return;
    row = ents_.by_slot(slot), boat = boats_.find(slot);

    // Leashable.tickLeash, the end of Entity.baseTick (server/entities/leashes.cpp). A boat makes nothing of its own of it, and
    // does not follow. Of one that a player rows a pull leaves nothing but that it is turned: its velocity is nought below, and
    // where it is its client says - which knows of no pull.
    const bool led = UNLIKELY(!ents_.leads.none()) && ents_.leads.find(slot) != nullptr;
    if (led) {
        tick_leash(slot, w, phys::kBoat, m);
        row = ents_.by_slot(slot), boat = boats_.find(slot);
        m.pos[0] = ents_.x[row], m.pos[1] = ents_.y[row], m.pos[2] = ents_.z[row];  // (it got off what it sat on: lead_to)
        phys::look_about(w, phys::kBoat, m, 0.0);                                   // (it may go further now)
    }

    if (LIKELY(!rowed)) {
        ents_.set_paddles(row, false, false);  // "if (!(getFirstPassenger() instanceof Player)) setPaddleState(false, false)"
        // One that itself sits on something takes no step ("!isPassenger()", Entity.move).
        phys::Body& body = movers_[slot].body;
        const float way = body.move_dist, next = body.next_step;
        phys::boat_move(w, m, body, boat->way);
        if (UNLIKELY(ents_.mounted(row)) && is_passenger(row)) body.move_dist = way, body.next_step = next, body.heard = 0;
    } else {
        m.vel[0] = m.vel[1] = m.vel[2] = 0.0;  // "setDeltaMovement(Vec3.ZERO)"
    }

    // "applyEffectsFromBlocks(); applyEffectsFromBlocks(List.of(new Movement(oldPosition(), position())), false);": over the way
    // it went, and once more over the straight line of it -
    // so that a cactus pricks it twice, and what bubbles in it pushes twice. (How far it falls the first counts alone.)
    bool stepped = false;
    for (u32 pass = 0; pass < 2; ++pass) {
        if (pass == 0)
            phys::boat_effects(w, m, movers_[slot].body, boats_.find(slot)->way, began, rowed,
                               UNLIKELY(ents_.mounted(row)) && is_passenger(row));
        else
            phys::boat_effects_again(w, m, movers_[slot].body, began);
        stepped |= movers_[slot].body.stepped;
        // ("if (entity.canSimulateMovement())": what bubbles push is nobody's here but its client's. And nothing else here moves
        // what stands still.)
        if (UNLIKELY(rowed)) m.vel[0] = m.vel[1] = m.vel[2] = 0.0;
        store_motion(row, m, movers_[slot].body);
        move_in_push_grid(slot, m.pos[0], m.pos[2]);
        if (UNLIKELY(movers_[slot].body.heard)) play_step(row, movers_[slot].body);  // (its move's: a game event, and no sound)
        if (UNLIKELY(movers_[slot].body.told)) {
            // A plate, a string, a lily pad (Game::entity_inside) - and of more than four, the rest.
            boat_told_.assign(phys_scratch_.told_past.begin(), phys_scratch_.told_past.end());
            entities_told(slot);
            for (const std::array<i32, 3>& at : boat_told_) {
                if ((row = ents_.by_slot(slot)) == kNone) return;
                entity_inside(row, {at[0], at[1], at[2]});
            }
            if ((row = ents_.by_slot(slot)) == kNone) return;
        }
        if (!boat_burnt(slot, took_fire(row, movers_[slot].body, began, false))) return;
        if ((row = ents_.by_slot(slot)) == kNone) return;
    }
    boat_bubbles(slot);
    boat_strokes(slot);
    if ((row = ents_.by_slot(slot)) == kNone) return;
    boat = boats_.find(slot);
    // (A wall is where it was not: an item that lies there looks for a way out.)
    if (boat->at[0] != m.pos[0] || boat->at[1] != m.pos[1] || boat->at[2] != m.pos[2]) {
        std::copy_n(m.pos, 3, boat->at);
        wake_at_wall(row);
    }
    const bool met = boat_meets(slot);

    // At rest: a tick that left every bit of it as it was - on the ground, or on still water, where it takes its time -, with
    // nobody in it or about it. What may come to it is looked for all the same (boat_stirs). Not in a portal; nor on
    // what is told in every tick that it is stood on (Block.stepOn: a sensor hears it each time).
    if (!alone || met || stepped || led || w.walled || (row = ents_.by_slot(slot)) == kNone || portal_counts(slot)) return;
    boat = boats_.find(slot);
    const entity::Hull& hull = ents_.hull(row);
    if (ents_.mounted(row) || hull.hurt > 0 || hull.damage > 0.0f || hull.bubble_time != 0 ||
        boat->way.status != boat->way.before || std::bit_cast<u64>(boat->way.last_yd) != std::bit_cast<u64>(yd_before) ||
        ents_.frozen(row) != frost_before || movers_[slot].asleep)
        return;
    const phys::Motion motion_after = motion_of(row);
    if (phys::same_state(motion_before, body_before, motion_after, movers_[slot].body)) sleep(slot);
}

// The frost of what does not live and is no item - a boat, a cart -, taken. InsideBlockEffectType.FREEZE, once a step:
// "setTicksFrozen(Math.min(getTicksRequiredToFreeze(), getTicksFrozen() + 1))" - and nothing thaws it but a fire
// (Entity.igniteForTicks: clearFreeze), which is heard ("wasFreezing && !isFreezing()"): only what lives thaws by itself
// (LivingEntity.aiStep). True: it is another than it was.
bool Game::frost_of(u32 row, phys::Body& body) {
    const u32 freezes = body.freezes;
    const bool ignited = body.ignited;
    body.freezes = 0, body.ignited = false;
    const i32 before = ents_.frozen(row);
    i32 frozen = before;
    if (ignited && before > 0) hiss(row, body);
    for (u32 i = 0; i < freezes; ++i) frozen = std::min(140, java_add(frozen, 1));
    if (ignited) frozen = 0;
    ents_.set_frozen(row, frozen);
    return frozen != before;
}

// What the blocks and the fluids of a tick took of it - VehicleEntity.hurtServer knows no cooldown, so each of them counts: a
// tick of burning, a cactus it touches, each fire, each cell of lava -, and what else a tick said of it that its keeper does.
// False: it is broken.
bool Game::boat_burnt(u32 slot, const Burnt& burnt) {
    phys::Body& body = movers_[slot].body;
    const u32 cacti = (body.hurts & phys::kHurtCactus) ? body.cacti : 0;
    const bool stepped = body.stepped;
    if (UNLIKELY(body.freezes || body.ignited)) frost_of(ents_.by_slot(slot), body);
    const BlockPos stepped_at{body.stepped_at[0], body.stepped_at[1], body.stepped_at[2]};
    body.hurts = 0, body.cacti = 0;
    body.stepped = false;
    if (LIKELY(!burnt.any() && !cacti && !stepped && !body.melted)) return true;
    // (`body` is not touched again: what follows may make entities, and the Movers move.)
    const bool melted = body.melted != 0;
    if (stepped) stepped_on(ents_.by_slot(slot), stepped_at, false);
    if (melted) melt_all(movers_[slot].body, ents_.by_slot(slot));  // it burns in powder snow, or in a cauldron
    const auto strike = [&](u32 type, float amount) {
        const u32 row = ents_.by_slot(slot);
        return row == kNone ? false : hurt(row, entity::damage_of(type), amount);
    };
    if (burnt.burned) strike(dmg::kOnFire, 1.0f);
    for (u32 i = 0; i < cacti; ++i) strike(dmg::kCactus, 1.0f);
    for (u32 i = 0; i < burnt.fire; ++i) strike(dmg::kInFire, burnt.fire_damage(i));
    // Entity.lavaHurt: "if (hurtServer(serverLevel, damageSources().lava(), 4.0f) && shouldPlayLavaHurtSound() && !isSilent())" -
    // the second cell breaks it. (In vanilla the rest of the cells are heard as well: "if (isRemoved()) return true".)
    for (u32 i = 0; i < burnt.lava; ++i) {
        const u32 row = ents_.by_slot(slot);
        if (row == kNone) return false;
        const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
        const bool mute = silent(row);
        if (!strike(dmg::kLava, 4.0f)) break;  // (what cannot be hurt by one is hurt by none of them)
        if (!mute)
            play_sound(gen::sound::kEntityGenericBurn, cb::Sound::kSourceNeutral, x, y, z, 0.4f, 2.0f + random_float() * 0.4f);
    }
    return ents_.by_slot(slot) != kNone;
}

// onAboveBubbleColumn - of each cell of a column under air it was in: "isAboveBubbleColumn = true;
// bubbleColumnDirectionIsDown = dragDown; if (getBubbleTime() == 0) setBubbleTime(60)" - and tickBubbleColumn: it rocks for three
// seconds, and then goes down, with nobody in it any more, or is thrown up. Off the column it is at rest at once.
void Game::boat_bubbles(u32 slot) {
    u32 row = ents_.by_slot(slot);
    const u8 over = std::exchange(movers_[slot].body.over_bubbles, u8{0});
    const u32 cells = std::exchange(movers_[slot].body.bubble_cells, u8{0});
    const i32 time = ents_.hull(row).bubble_time;
    if (LIKELY(over == 0)) {
        if (UNLIKELY(time != 0)) ents_.set_bubble_time(row, 0);
        return;
    }
    // "if (!isUnderWater() && random.nextInt(100) == 0) { ...; gameEvent(GameEvent.SPLASH, getControllingPassenger()); }", of
    // each cell of it. (The sound and the drops with it are its clients' own.)
    if (UNLIKELY(listeners_.any()) && !boats_.find(slot)->way.under_water())
        for (u32 i = 0; i < cells; ++i)
            if (random_int(100) == 0) game_event_of(events::kSplash, row, controlling_passenger(row));
    const bool down = over == 2;
    const i32 left = (time == 0 ? kBubbleTime : time) - 1;
    ents_.set_bubble_time(row, left);
    if (LIKELY(left > 0)) return;  // ("int diff = 60 - bubbleTime - 1; if (diff > 0 && bubbleTime == 0)")
    if (down) {
        eject_passengers(row);
        if ((row = ents_.by_slot(slot)) == kNone) return;
    }
    entity_event(row, down ? kEventBubblesDown : kEventBubblesUp);
    // handleBubbleColumnEffect: "if (!canSimulateMovement()) return" - of one that is rowed its client, which has been told, does
    // it.
    if (driver_of(row) != kNone) return;
    if (down)
        ents_.vx[row] = ents_.vx[row] + 0.0, ents_.vy[row] = ents_.vy[row] + -0.7, ents_.vz[row] = ents_.vz[row] + 0.0;
    else
        ents_.vy[row] = 0.6;
}

// The strokes of its paddles, as long as somebody rows: "getPaddleState(i)" is what that client said of it (boat_paddles) "&&
// getControllingPassenger() != null".
void Game::boat_strokes(u32 slot) {
    const u32 row = ents_.by_slot(slot);
    if (row == kNone) return;
    Boat& boat = *boats_.find(slot);
    const bool rowed = driver_of(row) != kNone;
    for (u32 side = 0; side < 2; ++side) {
        if (LIKELY(!rowed || !ents_.hull(row).paddles[side])) {
            boat.paddle[side] = 0.0f;
            continue;
        }
        if (UNLIKELY(phys::paddle_is_heard(boat.paddle[side])) && !silent(row)) {
            // getPaddleSound: by what it is in where it is now ("switch (getStatus())") - in the air there is none.
            const phys::Motion m = motion_of(row);
            phys::BoatWay now = boat.way;
            const phys::BoatStatus in = phys::boat_status(phys::World{world_, phys_scratch_}, m.pos, now);
            if (in != phys::BoatStatus::kInAir) {
                // Entity.getViewVector: a stroke to the left of where it looks, and to the right.
                const float real_x = ents_.pitch[row] * 0.017453292f, real_y = -ents_.yaw[row] * 0.017453292f;
                const float x_cos = phys::mth_cos(static_cast<double>(real_x));
                const double view_x = static_cast<double>(phys::mth_sin(static_cast<double>(real_y)) * x_cos);
                const double view_z = static_cast<double>(phys::mth_cos(static_cast<double>(real_y)) * x_cos);
                const double dx = side == 1 ? -view_z : view_z, dz = side == 1 ? view_x : -view_x;
                play_sound_near(
                    in == phys::BoatStatus::kOnLand ? gen::sound::kEntityBoatPaddleLand : gen::sound::kEntityBoatPaddleWater,
                    cb::Sound::kSourceNeutral, m.pos[0] + dx, m.pos[1], m.pos[2] + dz, 1.0f, 0.8f + 0.4f * random_float(), kNone);
            }
        }
        boat.paddle[side] = boat.paddle[side] + phys::kPaddleSpeed;
    }
}

world::Aabb Game::boat_reach(u32 row) const { return world::inflated(box_of(row), kReach, kLow, kReach); }

// The end of its tick: whoever can be pushed and is within a fifth of a block of its side. Where no player rows it and there is
// room, what lives and is narrower than it gets in - a cow, a villager; no player, and no swimmer (#cannot_be_pushed_onto_boats)
// -, and everybody else is pushed off, and pushes it. True: there was somebody.
bool Game::boat_meets(u32 slot) {
    u32 row = ents_.by_slot(slot);
    boat_near_.clear();
    pushables_by(slot, boat_reach(row), boat_near_);
    if (LIKELY(boat_near_.empty())) return false;
    const bool takes_in = driver_of(row) == kNone;
    const u32 room = gr::kRows[ents_.type[row]].room;
    for (usize i = 0; i < boat_near_.size(); ++i) {  // (by index, and by slot: who gets in is put elsewhere)
        const u32 who = ents_.by_slot(boat_near_[i]);
        if ((row = ents_.by_slot(slot)) == kNone) return true;
        if (who == kNone || vehicle_of(row) == who) continue;  // "entity.hasPassenger(this)"
        if (takes_in && passenger_count(row) < room && !is_passenger(who) && living(who) &&
            size_of(who).width < phys::kBoat.width &&  // hasEnoughSpaceFor
            !(gr::kRows[ents_.type[who]].flags & gr::kBoardsNoBoat))
            start_riding(who, row);  // (whether it may or not: one that got out a moment ago is not pushed either)
        else
            push_by(row, who);
    }
    return true;
}

// One at rest (kAsleepBoat): is anything about it that a tick would see to? A mob that comes within its reach touches nothing
// yet, so nobody wakes the boat for it. (What pushes it, a block that changes and whoever is put into it do: Game::wake.)
bool Game::boat_stirs(u32 slot) {
    const u32 row = ents_.by_slot(slot);
    if (UNLIKELY(ents_.mounted(row))) return true;
    if (const entity::Hull* h = ents_.hulls.find(slot); UNLIKELY(h != nullptr) && (h->hurt > 0 || h->damage > 0.0f)) return true;
    boat_near_.clear();
    pushables_by(slot, boat_reach(row), boat_near_);
    return !boat_near_.empty();
}

// ---------------------------------------------------------------------------- pushed

// AbstractBoat.push: another boat, but one that is all over it; and anything else only where it stands no higher than the boat's
// floor - what is on it, or falls into it, does not shove it about.
void Game::boat_pushed(u32 row, u32 by) {
    const world::Aabb own = box_of(row), other = box_of(by);
    if (entity::is_boat(ents_.type[by]) ? other.min[1] < own.max[1] : other.min[1] <= own.min[1]) push_apart(row, by);
}

// ---------------------------------------------------------------------------- who sits in it

// AbstractBoat.positionRider, behind Entity's: "if (passenger.is(CAN_TURN_IN_BOATS)) return" - a breeze -; deltaRotation is
// nothing here; and clampRotation: its body looks where the boat does - an animal in a boat that is full lies across it, to the
// one side or the other by its id -, and its head no further aside than it can.
void Game::boat_turns_rider(u32 row, u32 rider) {
    const u32 type = ents_.type[rider];
    if (UNLIKELY(gr::kRows[type].flags & gr::kTurnsInBoats)) return;
    float body = ents_.yaw[row];  // calculatePassengerBodyYRot
    if ((gr::kRows[type].flags & gr::kAnimal) && passenger_count(row) == gr::kRows[ents_.type[row]].room)
        body = body + (ents_.net_id(rider) % 2 == 0 ? 90.0f : 270.0f);
    if (entity_type::kInfo[type].mob) {
        // "passenger.setYBodyRot(body); passenger.setYRot(body); mob.clampHeadRotationToBody()"
        ai::Mind* const mind = mind_of(ents_.slot[rider]);
        if (mind) mind->body_yaw = body;
        ents_.yaw[rider] = body;
        const float most = mind ? static_cast<float>(gen::mobs::kMobs[gen::mobs::kMobOf[type]].max_head_y) : 75.0f;
        set_head_yaw(rider, phys::clamp_head_to_body(ents_.head_yaw[rider], body, most));
    } else {
        ents_.yaw[rider] = phys::boat_clamp_rider(ents_.yaw[rider], body);
    }
}

// Entity.isEyeInFluid(WATER), as its last look about it found: "canAddPassenger: getPassengers().size() < getMaxPassengers() &&
// !isEyeInFluid(FluidTags.WATER)".
bool Game::boat_eyes_in_water(u32 row) const {
    const u32 slot = ents_.slot[row];
    return slot < movers_.size() && movers_[slot].body.eyes_in_water;
}

// AbstractBoat.modifyPassengerFluidInteractionBox, of who sits on `vehicle`: from what height up it can be in a fluid at all
// (phys::World::fluid_from).
double Game::dry_below(u32 vehicle) const {
    constexpr double kAnywhere = -std::numeric_limits<double>::infinity();
    if (!entity::is_boat(ents_.type[vehicle])) return kAnywhere;
    const Boat* boat = boats_.find(ents_.slot[vehicle]);
    return !boat || boat->way.under_water() ? kAnywhere : box_of(vehicle).max[1];
}

// handleMoveVehicle's updateFallDistanceAndCheckFallDamageForClientControlledEntity, a piston's applyEffectsFromBlocks: of what
// AbstractBoat.checkFallDamage has of its own beside the fall "lastYd = getDeltaMovement().y", which is nothing of a boat that is
// rowed.
void Game::boat_moved(u32 row) {
    if (Boat* boat = boats_.find(ents_.slot[row])) boat->way.last_yd = ents_.vy[row];
}

// ServerGamePacketListenerImpl.handlePaddleBoat -> AbstractBoat.setPaddleState: what whoever sees it is shown of its paddles.
void Game::boat_paddles(u32, u32 row, bool left, bool right) { ents_.set_paddles(row, left, right); }

// AbstractBoat.interact, and AbstractChestBoat's around it: who does not sneak gets in, unless it has been under water for three
// seconds; what holds a chest and has no room, or is asked by who sneaks, opens it. (Entity.interact, before either: leashes.)
Game::Used Game::boat_interact(u32 pi, u32 row, u32) {
    const u32 slot = ents_.slot[row];
    const bool sneaks = players_[pi].shift;  // Player.isSecondaryUseActive
    if (!sneaks && boats_.find(slot)->out_of_control < kTimeToEject && start_riding(pi, row)) return Used::kSuccess;
    if (!holds_.find(slot)) return Used::kPass;
    if (can_add_passenger(row, pi) && !sneaks) return Used::kPass;
    open_hold(pi, row);  // (interactWithContainerVehicle: "player.openMenu(this); return SUCCESS", whatever comes of it)
    game_event_of(events::kContainerOpen, row, pi);
    piglins::anger_nearby(*this, pi, true);
    return Used::kSuccess;
}

// ---------------------------------------------------------------------------- its item

// EntityType.create, "EntityType.createDefaultStackConfig(level, itemStack, player).apply(boat)" - the stack's name and data on
// it, then its ENTITY_DATA loaded over it, if that is of this very type and says anything besides (an item's own does not) -,
// "boat.setYRot(yaw)" and addFreshEntity: the slot, kNone where the world is full. (EntityType.onlyOpCanSetNbt: of no boat.)
u32 Game::make_boat(u32 type, const double at[3], float yaw, const ItemStack& stack) {
    if (UNLIKELY(ents_.full())) return kNone;
    const u32 slot = summon(type, at[0], at[1], at[2], yaw);
    take_stack_components(ents_.by_slot(slot), stack);
    if (const EggType data = egg_type(stack); UNLIKELY(data.ok && data.type == type && data.says())) {
        nbt::Doc doc;
        std::string why;
        if (doc.parse(data.rest, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone && doc.root().type == nbt::kCompound &&
            !load_over(slot, doc.root(), why))
            LOG_DEBUG("a boat whose item's data this server cannot load: %s", why.c_str());
        const u32 row = ents_.by_slot(slot);
        if (ents_.yaw[row] != yaw) {
            ents_.yaw[row] = yaw;
            tracker_.created_turned(row);
        }
    }
    return slot;
}

// Level.noCollision(boat, box): no block, nobody who is a wall, and nobody who can be pushed (AbstractBoat.canCollideWith) - the
// player that puts it down among them. `slot`: the boat, kNone of one that is not there yet.
bool Game::boat_fits(const world::Aabb& box, u32 slot) {
    if (!no_collision(box, slot, {world::Who::kSnowNone, box.min[1], true})) return false;
    if (slot != kNone) return true;  // (walls_in knows whom a boat is stopped by, by its slot, and no_collision where it is)
    if (UNLIKELY(world::border_meets(world_.border(), (box.min[0] + box.max[0]) / 2.0, (box.min[2] + box.max[2]) / 2.0, box)))
        return false;
    boat_near_.clear();
    pushables_in(world::inflated(box, 1.0E-7, 1.0E-7, 1.0E-7), kNone, boat_near_);
    return boat_near_.empty();
}

// BoatItem.use: where its holder looks, as far as the hand reaches - at a fluid of any height, or at a block -, if it has not its
// eyes in something that can be picked ("bb.contains(from)": in another boat), and if the boat has room there. Which boat it is
// the stack says (TypedEntityData.getType, of its ENTITY_DATA), whatever its item is called; one that says none is none.
Game::Used Game::use_boat(u32 pi, const ItemStack& held, u32 hand) {
    const world::ClipHit hit = pov_hit(pi, world::ClipFluid::kAny);
    if (!hit.hit) return Used::kPass;
    double view[3];
    look_of(pi, ents_.yaw[pi], view);
    const double eyes[3] = {ents_.x[pi], eye_y(pi), ents_.z[pi]};
    // "getEntities(player, player.getBoundingBox().expandTowards(viewVector.scale(5.0)).inflate(1.0), CAN_BE_PICKED)", each with
    // "inflate(entity.getPickRadius())", which is one of what flies and can be hit back.
    const world::Aabb area =
        world::inflated(world::expand_towards(box_of(pi), view[0] * 5.0, view[1] * 5.0, view[2] * 5.0), 1.0, 1.0, 1.0);
    std::vector<u32> rows;
    pickable_in(area, rows);
    for (const u32 row : rows) {
        if (row == pi || !can_be_hit(row)) continue;
        const double more = is_shot(ents_.slot[row]) ? 1.0 : 0.0;
        if (contains(world::inflated(box_of(row), more, more, more), eyes)) return Used::kPass;
    }
    bool in_dragon = false;
    parts_in(area, [&](u32 row, u32 part) { in_dragon |= contains(dragon_part_box(row, part), eyes); });
    if (UNLIKELY(in_dragon)) return Used::kPass;
    const EggType its = egg_type(held);
    if (!its.ok || !entity::is_boat(its.type)) return Used::kFail;

    if (!boat_fits(world::entity_box(hit.at[0], hit.at[1], hit.at[2], phys::kBoat.width, phys::kBoat.height), kNone))
        return Used::kFail;
    const ItemStack stack = held;  // (`held` is the hand's own)
    const u32 slot = make_boat(its.type, hit.at, ents_.yaw[pi], stack);
    if (slot == kNone) return Used::kFail;
    // (Its item's data may have put it elsewhere: "noCollision(boat, boat.getBoundingBox())" is asked behind that.)
    if (const u32 row = ents_.by_slot(slot);
        UNLIKELY(ents_.x[row] != hit.at[0] || ents_.y[row] != hit.at[1] || ents_.z[row] != hit.at[2]) &&
        !boat_fits(box_of(row), slot)) {
        remove_entity(slot, true);  // (it never was in the level: nothing falls out of it)
        return Used::kFail;
    }
    game_event(events::kEntityPlace, hit.at[0], hit.at[1], hit.at[2], pi);
    consume(pi, hand);
    award_stat(pi, stat::used(stack.item()));
    return Used::kSuccess;
}

// PlaceBoatDispenseBehavior.execute: beside the dispenser at `pos`, a boat's half width off its face - in the water before it, a
// block up; or over the water below that, where nothing is before it.
Game::Dispensed Game::dispense_boat(BlockPos pos, u32 facing, const ItemStack& stack) {
    const auto water = [&](i32 x, i32 y, i32 z) { return world::holds_water(world_.block(x, y, z)); };
    const EggType its = egg_type(stack);
    if (!its.ok || !entity::is_boat(its.type)) return Dispensed::kFailed;
    const i32 x = pos.x + world::kStepX[facing], y = pos.y + world::kStepY[facing], z = pos.z + world::kStepZ[facing];
    double up;
    if (water(x, y, z))
        up = 1.0;
    else if (world::is_air(world_.block(x, y, z)) && water(x, y - 1, z))
        up = 0.0;
    else
        return Dispensed::kFailed;
    if (ents_.full() || !dispenser_may_use(stack)) return Dispensed::kStopped;  // (what it is called, its data: the boat's then)
    const double outside = 0.5625 + static_cast<double>(phys::kBoat.width) / 2.0;  // justOutsideDispenser
    const double at[3] = {pos.x + 0.5 + static_cast<double>(world::kStepX[facing]) * outside,
                          pos.y + 0.5 + static_cast<double>(static_cast<float>(world::kStepY[facing]) * 1.125f) + up,
                          pos.z + 0.5 + static_cast<double>(world::kStepZ[facing]) * outside};
    // Direction.toYRot: "(data2d & 3) * 90" - and of up and down, whose data2d is -1, 270.
    const float yaw = facing == world::kSouth ? 0.0f : facing == world::kWest ? 90.0f : facing == world::kNorth ? 180.0f : 270.0f;
    return make_boat(its.type, at, yaw, stack) == kNone ? Dispensed::kStopped : Dispensed::kDone;
}

// ---------------------------------------------------------------------------- its tag

// AbstractChestBoat.readAdditionalSaveData, addAdditionalSaveData: what it holds (readChestVehicleSaveData). A boat without a
// chest has nothing of its own to say but its leash.
void Game::read_boat_tag(u32 type, nbt::Tag tag, EntityTag& out) {
    if (has_chest(type)) read_hold_tag(tag, 27, out.boat.hold);
}

void Game::take_boat_tag(u32 slot, BoatTag&& tag) {
    if (holds_.find(slot)) take_hold_tag(slot, std::move(tag.hold));
}

void Game::write_boat_tag(u32 row, nbt::Writer& w, bool all) const {
    const u32 slot = ents_.slot[row];
    const Hold* hold = holds_.find(slot);
    if (!hold) return;
    if (!all && hold->keep == ~0u &&
        std::all_of(hold->items, hold->items + hold->size, [](const ItemStack& s) { return s.empty(); }))
        return;
    write_hold_tag(slot, w);
}

}  // namespace server
