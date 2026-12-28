// SPDX-License-Identifier: GPL-3.0-or-later
// The player as an entity: what its packets do to its row of the entity table, and its own tick.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   ServerGamePacketListenerImpl.handleMovePlayer / handlePlayerPositionChange / handlePlayerCommand
//   / handleClientInformation, Entity.absSnapTo / absSnapRotationTo, Player.aiStep / updatePlayerPose
//
// In 26.x a player's movement is simulated on both sides (Player.getMoveSimulationType() is AUTHORITATIVE_SIDE_AND_SERVER):
// the server lets the body travel by a velocity of its own and puts it back where its client has it (phys::player_moved,
// phys::player_tick). That velocity is the entity table's, as anybody's is, and what a client is told when something has
// thrown it.
//
// What its client says is held against what it could have done (docs/conventions/physics.md, "What a client says of its place"):
// not too far in a tick (moved_too_quickly), not through anything (phys::player_moved), and not hanging in the air (tick_aloft).
//
// What is NOT here yet, all of it physics:
//   * of that travel, the ground: vanilla knows a player is on it before the client says so. Here it is so to its velocity
//     and its steps (phys::OwnWay::on_ground); to the rest of the game, and to whoever sees it, "on the ground" is the flag of
//     the client's last movement packet;
//   * players that push each other (push_entities, server/entities/physics.cpp).
// (Its attributes are server/entities/attributes.cpp's: who sprints has the modifier vanilla gives it.)
#include <algorithm>
#include <cmath>

#include "base/java_number.hpp"
#include "base/log.hpp"
#include "server/game.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/records/criteria.hpp"
#include "server/records/scores.hpp"
#include "server/records/tracks.hpp"

namespace server {

using namespace proto;
namespace flag = entity::flag;
namespace shared_flag = entity::shared_flag;

namespace {
// Avatar.POSES: every pose is 0.6 wide; what a player on foot can be in differs by height.
constexpr float kWidth = 0.6f, kStandingHeight = 1.8f, kCrouchingHeight = 1.5f, kSwimmingHeight = 0.6f;
}  // namespace

// ServerPlayerGameMode.isInRangeOfGround: something in the player's box, or less than a block of
// room under it - a block, or who is a wall (Entity.collectAllColliders).
bool Game::in_range_of_ground(u32 pi) const {
    const PoseSize size = pose_size(ents_.pose[pi]);
    const world::Aabb box = world::entity_box(ents_.x[pi], ents_.y[pi], ents_.z[pi], size.width, size.height);
    if (!no_collision(box)) return true;
    // (collectAllColliders has the border among them as soon as it is near, whether the box is in its wall or not.)
    if (UNLIKELY(world_.border().close_to(ents_.x[pi], ents_.z[pi], box.max[0] - box.min[0], box.max[2] - box.min[2])))
        return true;
    // Entity.getAvailableSpaceBelow(1): how far the box can go down, of one block.
    const double down[3] = {0.0, -1.0, 0.0};
    double left[3];
    world::CollideScratch scratch;
    std::vector<world::Aabb> walls;
    walls_in(world::expand_towards(box, down[0], down[1], down[2]), kNone, &walls);
    world::collide(world_, box, down, 0.0f, false, left, scratch, world::kAskSections, {}, walls);
    return -left[1] < 1.0;
}

// ServerPlayer.onUpdateAbilities: the client is told, and who watches a game is not seen.
void Game::send_abilities(u32 pi) {
    const Player& p = players_[pi];
    send(pi, cb::PlayerAbilities{p.abilities().flags});
    // ServerPlayer.setGameMode: "updateEffectVisibility()" - a spectator is not seen and shows no
    // effect; anybody else by the effects it has (updateInvisibilityStatus, when the tracker next sends).
    ents_.set_shared_flag(pi, shared_flag::kInvisible,
                          p.spectator() || ents_.effects.has(ents_.slot[pi], gen::effect::kInvisibility));
    effects_dirty(pi);
}

// ServerPlayer.setGameMode, with ServerPlayerGameMode.changeGameModeForPlayer in it, in their
// order. False, and nothing sent: it is that mode already.
bool Game::set_game_mode(u32 pi, GameType mode) {
    Player& p = players_[pi];
    if (mode == p.mode) return false;
    p.prev_mode = static_cast<i8>(p.mode);
    p.mode = mode;
    p.flying = (p.abilities().flags & Abilities::kFlying) != 0;  // GameType.updatePlayerAbilities
    update_sleeping_player_list();  // ServerPlayerGameMode.setGameModeForPlayer: a spectator counts for no night
    if (mode == GameType::kCreative) reset_impulse(pi);  // ServerPlayerGameMode.changeGameModeForPlayer
    // Who is shown it, and whom it is shown, is another matter now (ServerPlayer.broadcastToPlayer) -
    // which is asked when one of the two next moves, as in vanilla (ChunkMap.move), not here: a
    // spectator that stands still is still there for those who saw it, invisible.
    ents_.flags[pi] = static_cast<u16>((ents_.flags[pi] & ~entity::flag::kSpectator) |
                                       (mode == GameType::kSpectator ? entity::flag::kSpectator : 0));
    forget_near();  // (players_near: a step in this very loop may have asked whether anybody is there who is no spectator)
    view_asks_again(pi);
    // Whoever flew and may go on flying comes down if it is at the ground.
    if (p.flying && mode != GameType::kSpectator && in_range_of_ground(pi)) p.flying = false;
    send_abilities(pi);
    broadcast(cb::PlayerInfoGameMode{p.uuid, static_cast<u8>(mode)});
    report_roster(pi, RosterWord::kMode);  // (the tab list is the server's: the other games' players are told too)
    send(pi, cb::GameEvent{cb::GameEvent::kChangeGameMode, static_cast<float>(static_cast<u8>(mode))});
    if (mode != GameType::kSpectator) {
        set_camera(pi, pi);
    } else {
        if (UNLIKELY(p.shouldered)) empty_shoulders(pi);  // ...carries nobody
        stop_riding(pi);                                  // a spectator rides nothing
        stop_using(pi);                                   // ...and uses nothing: "stopUsingItem()"
    }
    // "EnchantmentHelper.stopLocationBasedEffects(this)" of who is a spectator from now on, runLocationChangedEffects of who was
    // one.
    if (UNLIKELY(movers_[ents_.slot[pi]].boots)) {
        if (mode == GameType::kSpectator)
            stop_boots(pi);
        else if (p.prev_mode == static_cast<i8>(GameType::kSpectator))
            run_boots(pi);
    }

    send_abilities(pi);
    touch_inventory(pi);       // what a menu does with a click is the mode's
    dirty_[pi] |= kAttrDirty;  // ...and how far it reaches (update_player_attributes, with its next tick)
    return true;
}

// handleAcceptTeleportPacket: the answer to the last teleport, and with it where the client is
// now and how it is turned - taken as a movement of its own (handlePlayerPositionChange, neither
// on the ground nor against a wall). So whatever turned the player after the teleport was sent
// (`/tp ... facing`) holds here until the client, which turns itself, says so.
void Game::on_accept_teleport(u32 pi, const sb::AcceptTeleportation& a) {
    Player& p = players_[pi];
    if (a.id != p.teleport_id) return;
    // An answer to a teleport that was answered already, or one that names no place.
    if (!p.awaiting_teleport || std::isnan(a.x) || std::isnan(a.y) || std::isnan(a.z) || !std::isfinite(a.yaw) ||
        !std::isfinite(a.pitch)) {
        kick(pi, text::Text::translatable("multiplayer.disconnect.invalid_player_movement"));
        return;
    }
    p.awaiting_teleport = false;
    p.changing_dimension = false;  // "if (player.isChangingDimension()) player.hasChangedDimension()"
    // "player.absSnapTo(awaitingPositionFromClient.x, ...); lastGoodX = awaitingPositionFromClient.x": from now on it is where it
    // was put - which it was not yet, if that was in the middle of its own tick (Game::go_back). The ground there is for its next
    // travel to find. (lastGoodX is where it is, here: whatever else moves a player does so in a tick, which resets that.)
    if (LIKELY(!(ents_.flags[pi] & flag::kGone))) {
        ents_.x[pi] = p.awaited[0], ents_.y[pi] = p.awaited[1], ents_.z[pi] = p.awaited[2];
        ents_.flags[pi] |= flag::kMoved;
        move_in_push_grid(ents_.slot[pi], p.awaited[0], p.awaited[2]);
    }
    p.own.stands = false;
    movers_[ents_.slot[pi]].body.has_support = false;
    // Vanilla takes the player off the ground with that (isOnGround is false: on_move) and its own simulation
    // of the player has it land again in the tick. So does its body's own travel here; to the rest of
    // the game the ground a teleport put it on stays under it.
    const u16 on_ground = ents_.flags[pi] & flag::kOnGround;
    // Its client has the question with the end of the loop it was asked in, at the soonest: an answer in the same one is guessed
    // - the numbers go up by one -, by who has been put back and will not wait for it. It is an answer, and the place in it
    // nobody's word: else each of the 256 packets that a client has read in a loop could be a way to be looked at, for none of
    // them is a place of a tick of its own (receivedPositionThisTick). Vanilla looks at each.
    const bool guessed = p.awaiting_loop == tick_;
    const double at[3] = {guessed ? p.awaited[0] : a.x, guessed ? p.awaited[1] : a.y, guessed ? p.awaited[2] : a.z};
    on_move(pi, sb::MovePlayer{at[0], at[1], at[2], a.yaw, a.pitch, 0}, true, true, false);
    ents_.flags[pi] |= on_ground;
}

// "if (awaitingPositionFromClient != null) { if (tickCount - awaitingTeleportTime > 20) { awaitingTeleportTime = tickCount;
// teleport(awaitingPositionFromClient.x, ..., player.getYRot(), player.getXRot()); } return true; }" - updateAwaitingTeleport:
// until the client has answered, its positions are stale; and one that has not for twenty ticks, and says so by going on, is
// asked anew.
bool Game::awaits_answer(u32 pi) {
    Player& p = players_[pi];
    if (LIKELY(!p.awaiting_teleport)) return false;
    // (Who is dead says nothing here - hasClientLoaded -, and who is out of the level is put nowhere in it.)
    if (LIKELY(p.ticks - p.awaiting_since <= 20) || p.dead || (ents_.flags[pi] & flag::kGone)) return true;
    ents_.x[pi] = p.awaited[0], ents_.y[pi] = p.awaited[1], ents_.z[pi] = p.awaited[2];
    resend_position(pi);
    return true;
}

// handleMovePlayer, for all four move_player_* packets, and handlePlayerPositionChange behind it: `m` holds what the packet
// carried. `body`: it is one of those - and not the answer to a teleport, which counts for no place of the client's tick.
void Game::on_move(u32 pi, const sb::MovePlayer& m, bool has_pos, bool has_rot, bool body) {
    Player& p = players_[pi];
    if (UNLIKELY((has_pos && (std::isnan(m.x) || std::isnan(m.y) || std::isnan(m.z))) ||
                 (has_rot && !(std::isfinite(m.yaw) && std::isfinite(m.pitch))))) {
        kick(pi, text::Text::translatable("multiplayer.disconnect.invalid_player_movement"));
        return;
    }
    // "if (packet.hasPosition()) { if (receivedPositionThisTick) { disconnect(...); return; } receivedPositionThisTick = true;
    // }": a client says where it is once in a tick of its own, and says when that tick is over (client_tick_end). Whatever else
    // there is to a place - its client is dead, asleep, or has yet to answer a teleport - it counts; the one in that answer
    // (on_accept_teleport) does not.
    if (has_pos && body) {
        if (UNLIKELY(p.placed_this_tick))
            return kick(pi, text::Text::translatable("multiplayer.disconnect.invalid_player_movement"));
        p.placed_this_tick = true;
    }
    if (UNLIKELY(p.won_game) && body) return;  // "if (player.wonGame) return": it watches the credits, and is in no level
    const bool awaits = awaits_answer(pi);     // updateAwaitingTeleport
    const float yaw_before = ents_.yaw[pi], pitch_before = ents_.pitch[pi];
    if (has_rot) {  // absSnapRotationTo(wrapDegrees(yRot), wrapDegrees(xRot)); Entity.setXRot clamps
        ents_.yaw[pi] = wrap_degrees(m.yaw);
        ents_.pitch[pi] = std::clamp(wrap_degrees(m.pitch), -90.0f, 90.0f);
    }
    if (awaits) return;  // (only the rotation is taken)
    // (hasClientLoaded: who is dead moves no more. Vanilla takes no move either of a client that has
    // not said it has loaded its level, for sixty ticks at most; here that one's are taken.)
    if (UNLIKELY(p.dead)) return;
    // "if (player.isPassenger()) { player.absSnapTo(player.getX(), player.getY(), player.getZ(), targetYRot, targetXRot);
    // chunkSource.move(player); return; }": how it is turned is all that is its own to say. Where it is its vehicle says.
    if (UNLIKELY(is_passenger(pi))) {
        ents_.flags[pi] |= flag::kMoved;
        return;
    }
    const double to[3] = {has_pos ? std::clamp(m.x, -kMaxHorizontal, kMaxHorizontal) : ents_.x[pi],
                          has_pos ? std::clamp(m.y, -kMaxVertical, kMaxVertical) : ents_.y[pi],
                          has_pos ? std::clamp(m.z, -kMaxHorizontal, kMaxHorizontal) : ents_.z[pi]};
    // "if (player.isSleeping()) { if (movedDist > 1.0) teleport(player's place, the packet's rotation); return; }":
    // who sleeps lies where its bed is, turned as it was - whatever it answers to being put there, too.
    if (UNLIKELY(sleeping(pi))) {
        const double dx = to[0] - p.first_good[0], dy = to[1] - p.first_good[1], dz = to[2] - p.first_good[2];
        if (dx * dx + dy * dy + dz * dz > 1.0)
            resend_position(pi);
        else
            ents_.yaw[pi] = yaw_before, ents_.pitch[pi] = pitch_before;
        return;
    }

    if (UNLIKELY(moved_too_quickly(pi, to))) {
        // "teleport(player.getX(), ..., player.getYRot(), player.getXRot())": nothing of the packet is taken.
        ents_.yaw[pi] = yaw_before, ents_.pitch[pi] = pitch_before;
        return resend_position(pi);
    }

    const double from[3] = {ents_.x[pi], ents_.y[pi], ents_.z[pi]};
    // How far it went: "clientDeltaMovement", by the client's word.
    const double went[3] = {to[0] - from[0], to[1] - from[1], to[2] - from[2]};
    const bool on_ground = (m.flags & sb::MovePlayer::kOnGround) != 0;
    const u32 slot = ents_.slot[pi];
    const bool sprinting = (ents_.shared_flags[pi] >> shared_flag::kSprinting) & 1;
    phys::Body& b = movers_[slot].body;
    b.no_physics = p.spectator();
    // isFallFlying(), and "playerStandsOnSomething = player.verticalCollisionBelow": by the last move its body made here.
    const bool glides = p.own.glides, stands = b.vertical_collision_below;
    // The answer to a teleport is handled as a way like any other (handleAcceptTeleportPacket: handlePlayerPositionChange), and
    // is one of nothing, as a rule: there is no more to it than that it is in the air. (Whom a web has held since - it stood in
    // one while it was waited for - is let go by it all the same, as by any move: stuckSpeedMultiplier.)
    const bool held = b.stuck[0] != 0 || b.stuck[1] != 0 || b.stuck[2] != 0;
    if (UNLIKELY(!body) && !held && went[0] == 0 && went[1] == 0 && went[2] == 0) {
        ents_.flags[pi] = static_cast<u16>((ents_.flags[pi] & ~flag::kOnGround) | flag::kMoved);
        p.known[0] = p.known[1] = p.known[2] = 0;
        p.moved_this_tick = true;
        p.own.on_ground = false;
        p.aloft.floats = floats(pi, 0.0, stands, glides);
        return;
    }
    phys::Movement leg;
    // (isSleeping is done with, isSpectator has no physics, and isChangingDimension has yet to answer.)
    phys::Checked check;
    check.excused = p.mode == GameType::kCreative || p.impulse_grace > 0;
    bool jumped;
    {
        phys::World w = phys_world(slot);
        phys::Motion goes = motion_of(pi);
        std::copy_n(to, 3, goes.pos);
        jumped = phys::player_moved(w, player_kind(pi), goes, b, p.own, from, on_ground, yaw_before, leg, check);
        // "player.move(MoverType.PLAYER, ...); if (isOnGround && !playerStandsOnSomething) forceSendPlayerSupportBlocks()": about
        // where that took it (Movement::to), whether or not it may stay there. (Until 26.4: about where it came from.)
        if (UNLIKELY(on_ground && !stands)) send_support_blocks(pi, leg.to);
        if (UNLIKELY(check.wrong)) say_moved(pi, p.wrong_said, "wrongly!");
        if (UNLIKELY(check.put_back)) {
            put_back(pi, goes, from, went[1] != 0, jumped, sprinting);
            if (on_ground) players_[pi].climbed = 0;
            return;
        }
        keep_velocity(pi, goes);
    }
    // "player.absSnapTo(targetX, targetY, targetZ, targetYRot, targetXRot)", and setOnGroundWithMovement.
    // ChunkMap.move runs for every movement packet, moved or not: who sees whom is re-evaluated.
    ents_.flags[pi] = static_cast<u16>((ents_.flags[pi] & ~flag::kOnGround) | flag::kMoved | (on_ground ? flag::kOnGround : 0));
    if (has_pos) {
        ents_.x[pi] = to[0], ents_.y[pi] = to[1], ents_.z[pi] = to[2];
        move_in_push_grid(slot, to[0], to[2]);
        // ChunkMap.move: the view follows the chunk the player is in - when this loop's packets have been read (update_views).
        const i32 cx = chunk_of(to[0]), cz = chunk_of(to[2]);
        if (UNLIKELY(cx != pcx_[pi] || cz != pcz_[pi])) view_behind(pi);
        if (UNLIKELY(cx != chunk_of(from[0]) || cz != chunk_of(from[2]))) forget_near();  // (players_near)
    }
    p.aloft.floats = floats(pi, went[1], stands, glides);
    Tracks::moved(*this, pi, from);
    if (UNLIKELY(jumped)) pay_jump(pi, sprinting);
    if (UNLIKELY(b.needs_sync)) ents_.flags[pi] |= flag::kNeedsSync;
    b.needs_sync = false;
    // What the others hear of it, in the order of handlePlayerPositionChange: the step that Entity.move ended with, the
    // splash of a player that is in water now (doCheckFallDamage) - and then what its fall did, below.
    if (UNLIKELY(b.heard)) play_step(pi, b);
    if (UNLIKELY(b.splashed)) {
        splash(pi, ents_.x[pi], ents_.y[pi], ents_.z[pi], b.splash_volume);
        b.splashed = 0, b.splash_volume = 0;
    }
    std::copy_n(went, 3, p.known);  // handlePlayerKnownMovement
    p.moved_this_tick = true;
    if (went[0] * went[0] + went[1] * went[1] + went[2] * went[2] > 9.999999747378752E-6) acted(pi);
    if (leg.to[0] != leg.from[0] || leg.to[1] != leg.from[1] || leg.to[2] != leg.from[2]) {
        if (LIKELY(p.leg_count < phys::kPlayerLegs)) {
            p.legs[p.leg_count++] = leg;
        } else {  // more packets in a tick than a tick should bring: the last leg goes on to here
            phys::Movement& last = p.legs[phys::kPlayerLegs - 1];
            for (u32 a = 0; a < 3; ++a) last.to[a] = leg.to[a];
            last.ordered = false;
        }
    }
    if (UNLIKELY(b.landed)) came_down(pi);
    if (UNLIKELY(movers_[slot].body.happened)) tell_move(pi, movers_[slot].body);
    if (on_ground) players_[pi].climbed = 0;  // LivingEntity.checkFallDamage: lastClimbablePos is no more
    moved_so_far(pi, ents_.x[pi] - from[0], ents_.y[pi] - from[1], ents_.z[pi] - from[2], on_ground, sprinting);
}

// ServerPlayer.jumpFromGround: what a jump costs. Whom a hit took off the ground has not jumped, though its client goes
// up from it: the server's own body was off it before (Entity.onGround). And whoever sees it is told how it goes.
void Game::pay_jump(u32 pi, bool sprinting) {
    award_stat(pi, stat::gen::kJump);
    cause_exhaustion(pi, sprinting ? food::kExhaustionSprintJump : food::kExhaustionJump);
}

// Block.fallOn, of a fall that a packet ended (Body::landed). The fall is the body's until the hit is taken: what it died of says
// how far it fell.
void Game::came_down(u32 pi) {
    const u32 slot = ents_.slot[pi];
    phys::Body& b = movers_[slot].body;
    const world::BlockState on = b.landed_on;
    const BlockPos at{b.landed_at[0], b.landed_at[1], b.landed_at[2]};
    const double fell = b.landed_distance;
    b.landed = false;
    b.fall_distance = fell;
    // LivingEntity.checkFallDamage: "if (onGround && fallDistance > 0.0) { onChangedBlock(level, pos); ..." (`b` is not good
    // behind it: ice may make something of what grew in the water.)
    if (UNLIKELY(movers_[slot].boots) && !players_[pi].spectator()) run_boots(pi);
    fall_on(pi, on, at, fell, players_[pi].shift);
    Tracks::reset_fall_distance(*this, pi);  // (a death drops things: the Movers may have moved)
}

// "teleport(startX, startY, startZ, targetYRot, targetXRot); player.doCheckFallDamage(...);
// player.removeLatestMovementRecording()": its client said that it is somewhere it cannot be, and is told where it is - `from`,
// turned as it said -, and nothing it says of its place counts until it has answered. What the server's own move of it did it
// did: a jump, a step, the ground under it or not
// (`up_or_down`: "movedVertically"). `goes`: how it is left there.
void Game::put_back(u32 pi, const phys::Motion& goes, const double from[3], bool up_or_down, bool jumped, bool sprinting) {
    const u32 slot = ents_.slot[pi];
    phys::Body& b = movers_[slot].body;
    if (up_or_down)
        ents_.flags[pi] =
            static_cast<u16>((ents_.flags[pi] & ~flag::kOnGround) | (players_[pi].own.on_ground ? flag::kOnGround : 0));
    Tracks::moved(*this, pi, from);
    if (UNLIKELY(jumped)) pay_jump(pi, sprinting);
    if (UNLIKELY(b.needs_sync)) ents_.flags[pi] |= flag::kNeedsSync;
    b.needs_sync = false;
    if (UNLIKELY(b.heard)) play_step(pi, b);
    resend_position(pi);
    keep_velocity(pi, goes);  // (none: but what a current gave it as its fall was asked for)
    if (UNLIKELY(b.splashed)) {
        splash(pi, ents_.x[pi], ents_.y[pi], ents_.z[pi], b.splash_volume);
        b.splashed = 0, b.splash_volume = 0;
    }
    if (UNLIKELY(b.landed)) came_down(pi);
    if (UNLIKELY(movers_[slot].body.happened)) tell_move(pi, movers_[slot].body);
}

// clientIsFloating, of a packet that took it `up` so far: it does not fall, stood on nothing (`stood`) before that, and nothing
// is about it; and it is nobody who may fly, rises by an effect, glides or spins. (`glides`: as the packet came.) What is about
// it is asked last, and of few: who stands stands on something, and of a jump's twelve ticks it is the five that go up.
bool Game::floats(u32 pi, double up, bool stood, bool glides) {
    const Player& p = players_[pi];
    if (LIKELY(up < -0.03125 || stood) || p.may_fly() || s_.allow_flight || glides) return false;
    if (ents_.effects.has(ents_.slot[pi], gen::effect::kLevitation) || spinning(pi)) return false;
    const PoseSize size = pose_size(ents_.pose[pi]);
    phys::World w = phys_world(ents_.slot[pi]);
    return phys::nothing_around(w, phys::living_kind(size.width, size.height, 0.6f, 0.0),
                                std::array<double, 3>{ents_.x[pi], ents_.y[pi], ents_.z[pi]}.data());
}

// ServerGamePacketListenerImpl.tickPlayer, behind doTick: who hangs in the air, itself or on what it steers, is out after eighty
// ticks of it, or more, the less weight it has - by what its client said last: one that says nothing any more hangs there still.
void Game::tick_aloft() {
    for (u32 pi = static_cast<u32>(players_.size()); pi-- > 0;) {  // backwards: kick() swap-removes
        Player& p = players_[pi];
        if (LIKELY(!p.aloft.any())) continue;
        const char* what = "";
        // "if (clientIsFloating && !player.isSleeping() && !player.isPassenger() && !player.isDeadOrDying())"
        if (p.aloft.floats && !sleeping(pi) && !is_passenger(pi) && !dead_or_dying(pi)) {
            const double gravity =
                movers_[ents_.slot[pi]].body.no_gravity ? 0.0 : ents_.attrs.value(ents_.slot[pi], entity::attr::kGravity);
            if (UNLIKELY(++p.aloft.ticks > phys::most_ticks_aloft(gravity))) what = "floating";
        } else {
            p.aloft.floats = false, p.aloft.ticks = 0;
        }
        // "lastVehicle" is Player::steers by now (note_steered).
        if (*what == 0) {
            const u32 row = p.steers == 0 ? kNone : ents_.resolve(p.steers);
            if (p.aloft.vehicle_floats && row != kNone && controlling_passenger(row) == pi) {
                if (UNLIKELY(++p.aloft.vehicle_ticks > phys::most_ticks_aloft(gravity_of(row)))) what = "floating a vehicle";
            } else {
                p.aloft.vehicle_floats = false, p.aloft.vehicle_ticks = 0;
            }
        }
        if (LIKELY(*what == 0)) continue;
        LOG_WARN("%s was kicked for %s too long!", p.name.c_str(), what);
        kick(pi, "multiplayer.disconnect.flying");
    }
}

// handlePlayerPositionChange, from "if (level.tickRateManager().runsNormally())" to "moved too quickly!": does a packet say that
// the player is somewhere it cannot have got to since its last tick (phys::too_quick)? Then the packet is not taken; its client
// is told where the player is, and nothing it says of its place counts until it has answered. (A client that brings a second
// of its ticks at once is held to one packet's ten blocks for all of them - as on a vanilla server, where a player that flies
// fast on a bad line is put back too.)
//
// Nobody is asked while the game stands still, nor where the game rules say so. Of shouldCheckPlayerMovement there is no
// isSingleplayerOwner on a server like this one, and who isChangingDimension has yet to answer a teleport, and is not listened
// to before.
//
// Vanilla writes a line for each such packet. Here it is one a second for each player, with how many there were since: a
// client could have its server write as much as it sends.
bool Game::moved_too_quickly(u32 pi, const double to[3]) {
    if (UNLIKELY(!rate_.runs_normally())) return false;
    Player& p = players_[pi];
    if (LIKELY(p.moves != 0xFF)) ++p.moves;
    const bool glides = p.own.glides;
    const double vel[3] = {ents_.vx[pi], ents_.vy[pi], ents_.vz[pi]};
    if (LIKELY(!phys::too_quick(p.first_good.data(), to, vel, p.moves, glides))) return false;
    if (!player_movement_check_ || (glides && !elytra_movement_check_)) return false;
    say_moved(pi, p.quick_said, "too quickly!", to[0] - p.first_good[0], to[1] - p.first_good[1], to[2] - p.first_good[2]);
    return true;
}

// ...that line, and whatever else a client could have its server write: may it be written, or was one like it (`said`) a second
// ago? `more`: how many were left out since.
bool Game::may_say(Player::Said& said, std::string& more) {
    if (said.at != kNever && tick_ - said.at < 20) {
        ++said.unsaid;
        return false;
    }
    if (said.unsaid != 0) more = " (and " + std::to_string(said.unsaid) + " times since that was last said)";
    said.at = tick_, said.unsaid = 0;
    return true;
}
void Game::say_moved(u32 pi, Player::Said& said, const char* how) {
    if (std::string more; may_say(said, more)) LOG_WARN("%s moved %s%s", players_[pi].name.c_str(), how, more.c_str());
}
void Game::say_moved(u32 pi, Player::Said& said, const char* how, double x, double y, double z) {
    if (std::string more; may_say(said, more))
        LOG_WARN("%s moved %s %s,%s,%s%s", players_[pi].name.c_str(), how, base::java_double(x).c_str(),
                 base::java_double(y).c_str(), base::java_double(z).c_str(), more.c_str());
}

// ServerGamePacketListenerImpl.forceSendPlayerSupportBlocks: its client says that it stands, and the last move of its body here
// ended on nothing (Entity.verticalCollisionBelow: its own travel's, or a packet's before this one in the same tick). So what
// is under the four corners of where it is now is told it once more, with what the block entities there show - and a block that
// is its client's alone is gone. Every two hundred ticks at most: who lands comes down here in another tick often enough.
void Game::send_support_blocks(u32 pi, const double at[3]) {
    Player& p = players_[pi];
    if (p.ticks - p.support_sent < 200) return;
    p.support_sent = p.ticks;
    LOG_DEBUG("Player %s standing on air - force-sending blocks below", p.name.c_str());
    const PoseSize size = pose_size(ents_.pose[pi]);
    const world::Aabb box = world::entity_box(at[0], at[1], at[2], size.width, size.height);
    const i32 y = floor_int(box.min[1] - 9.999999747378752E-6);
    BlockPos sent[4];
    u32 n = 0;
    for (const double z : {box.min[2], box.max[2]}) {
        for (const double x : {box.min[0], box.max[0]}) {
            const BlockPos pos{floor_int(x), y, floor_int(z)};
            if (std::find(sent, sent + n, pos) != sent + n) continue;  // distinct()
            sent[n++] = pos;
            send(pi, cb::BlockUpdate{pos.x, pos.y, pos.z, state_for_client(pos)});
            if (cb::BlockEntityData shows; block_entity_shows(pos, shows)) {
                scratch_.clear();
                write_shown(shows);
                out(pi).append(scratch_.data, scratch_.len);
            }
        }
    }
}

// ServerPlayer.checkMovementStatistics: a way it went on its own - who rides says nothing of one (on_move) - is counted by what
// it went through, the first of these that is so, and costs what that costs: swimming and wading a hundredth of a point a block,
// sprinting on the ground a tenth, by the hundredths of a block that are counted. The water is what its last look at it found
// (Entity.isInWater, isEyeInFluid: its base tick's, or this very move's, if that took it in - doCheckFallDamage, "if
// (!isInWater()) updateFluidInteraction()"); where it climbs is where it is now.
void Game::moved_so_far(u32 pi, double dx, double dy, double dz, bool on_ground, bool sprinting) {
    if (dx == 0 && dy == 0 && dz == 0) return;               // didNotMove
    if (UNLIKELY(!has_.statistics && !has_.hunger)) return;  // (it counts nothing, and costs nothing)
    const Player& p = players_[pi];
    const phys::Body& body = movers_[ents_.slot[pi]].body;
    const u32 flags = ents_.shared_flags[pi];
    const auto whole = [&] { return stat::centimetres(dx * dx + dy * dy + dz * dz); };
    const auto across = [&] { return stat::centimetres(dx * dx + dz * dz); };
    const auto went = [&](stat::gen::Custom which, i32 distance, float costs) {
        if (distance <= 0) return;
        award_stat(pi, which, distance);
        if (costs != 0.0f) cause_exhaustion(pi, costs * static_cast<float>(distance) * 0.01f);
    };
    bool in_water = body.in_water, eyes_in_water = body.eyes_in_water;
    if (UNLIKELY(p.spectator()) && !in_water) {  // (whose moves look at nothing here: phys::player_moved)
        const PoseSize size = pose_size(ents_.pose[pi]);
        const world::InWater now =
            world::water_around(world_, box_of(pi), ents_.x[pi], ents_.y[pi] + static_cast<double>(size.eyes), ents_.z[pi]);
        in_water = now.in, eyes_in_water = now.eyes;
    }
    if (((flags >> shared_flag::kSwimming) & 1) && !p.flying && !p.spectator()) {  // Player.isSwimming
        went(stat::gen::kSwimOneCm, whole(), food::kExhaustionSwim);
    } else if (eyes_in_water) {
        went(stat::gen::kWalkUnderWaterOneCm, whole(), food::kExhaustionSwim);
    } else if (in_water) {
        went(stat::gen::kWalkOnWaterOneCm, across(), food::kExhaustionSwim);
    } else if (UNLIKELY(!has_.statistics)) {  // (of all that is left only a sprint costs anything)
        if (on_ground && sprinting && !on_climbable(pi)) went(stat::gen::kSprintOneCm, across(), food::kExhaustionSprint);
    } else if (UNLIKELY(on_climbable(pi))) {
        if (dy > 0) award_stat(pi, stat::gen::kClimbOneCm, stat::hundredths(dy));
    } else if (on_ground) {
        if (sprinting)
            went(stat::gen::kSprintOneCm, across(), food::kExhaustionSprint);
        else  // (either costs "0.0f * (float) distance * 0.01f")
            went(ents_.pose[pi] == pose::kCrouching ? stat::gen::kCrouchOneCm : stat::gen::kWalkOneCm, across(), 0.0f);
    } else if ((flags >> shared_flag::kFallFlying) & 1) {
        award_stat(pi, stat::gen::kAviateOneCm, whole());  // (nought too)
    } else if (const i32 distance = across(); distance > 25) {
        award_stat(pi, stat::gen::kFlyOneCm, distance);
    }
}

// handlePlayerCommand. (What acts on a mount: on_riding_command, server/riding.cpp.)
void Game::on_player_command(u32 pi, const sb::PlayerCommand& c) {
    if (!client_loaded(players_[pi])) return;
    acted(pi);
    if (c.action == sb::PlayerCommand::kStartSprinting)
        set_sprinting(pi, true);
    else if (c.action == sb::PlayerCommand::kStopSprinting)
        set_sprinting(pi, false);
    else if (c.action == sb::PlayerCommand::kStopSleeping && sleeping(pi))
        stop_sleep_in_bed(pi, false, true);  // (and "awaitingPositionFromClient = position()": the teleport it ends with)
    else if (c.action == sb::PlayerCommand::kStartRidingJump || c.action == sb::PlayerCommand::kStopRidingJump ||
             c.action == sb::PlayerCommand::kOpenInventory)
        on_riding_command(pi, c);
    else if (c.action == sb::PlayerCommand::kStartFallFlying) {
        // "if (!player.tryToStartFallFlying()) player.stopFallFlying()": not on the ground, in water or lava, flying, or
        // levitating, nor without wings, nor riding (canGlide) - or whoever says that it glides would never fall far -, nor
        // twice.
        phys::OwnWay& own = players_[pi].own;
        const u32 slot = ents_.slot[pi];
        const phys::Body& body = movers_[slot].body;
        own.glides = !own.glides && !own.on_ground && !is_passenger(pi) && !players_[pi].flying && !body.in_water &&
                     !(body.lava_height > 0) && !ents_.effects.has(slot, gen::effect::kLevitation) && has_wings(pi);
        // Whether it glides everybody knows by a flag of it (LivingEntity.isFallFlying), its own client too - which sets that as
        // it asks for this, and never takes it back by itself, not on the ground either: the server says when it is over. So one
        // that may not is told so though nothing has changed here (stopFallFlying: "setSharedFlag(7, true); setSharedFlag(7,
        // false)", which is news). Without the flag any other of the byte - a sprint that ends - would end its client's glide,
        // and not the one here: from then on the two would take turns.
        if (!own.glides) ents_.set_shared_flag(pi, shared_flag::kFallFlying, true);
        ents_.set_shared_flag(pi, shared_flag::kFallFlying, own.glides);
    }
}

// handleClientInformation -> ServerPlayer.updateOptions: the part other players can see, and the
// view distance - a number that is kept (ChunkMap.getPlayerViewDistance: what the client asks for,
// within 2 and the server's own), and the view grows or shrinks with it at the next ChunkMap.tick:
// of a client that says ten things in a loop, to the last of them (update_views).
void Game::on_client_information(u32 pi, const sb::ClientInformation& info) {
    ents_.set_skin_parts(pi, info.skin_parts);
    ents_.set_main_hand(pi, info.main_hand == entity::kMainHandRight ? entity::kMainHandRight : entity::kMainHandLeft);
    chat_visibility_[pi] = sb::ClientInformation::visibility(info.chat_visibility);
    players_[pi].view_asked = static_cast<u8>(std::clamp<i32>(info.view_distance, 2, static_cast<i32>(s_.view_distance)));
    view_behind(pi);
}

// What a player's body is to the blocks: as wide and high as its pose, with its eyes where the
// pose has them (Avatar.POSES) - and how it goes, for what the server lets it travel by itself (phys::OwnWay).
phys::Kind Game::player_kind(u32 pi) const {
    namespace attr = entity::attr;
    const Player& p = players_[pi];
    const PoseSize size = pose_size(ents_.pose[pi]);
    const u32 slot = ents_.slot[pi];
    phys::Kind k = phys::living_kind(size.width, size.height, 0.6f, ents_.attrs.value(slot, attr::kGravity));
    phys::resize(k, size.width, size.height, size.eyes);
    k.carefully = p.shift;  // Entity.isSteppingCarefully: isShiftKeyDown
    k.player = true;
    k.burning_time = ents_.attrs.value(slot, attr::kBurningTime);
    // Player.isPushedByFluid, getMovementEmission: neither of who flies.
    k.flies = p.flying;
    k.pushed_by_fluid = k.steps = !p.flying;
    const u32 flags = ents_.shared_flags[pi];
    k.sprints = (flags >> shared_flag::kSprinting) & 1;
    k.swims = ((flags >> shared_flag::kSwimming) & 1) && !p.flying && !p.spectator();  // Player.isSwimming
    k.crouches = ents_.pose[pi] == pose::kCrouching;
    k.water_slow_down = k.sprints ? 0.9f : 0.8f;  // travelInWater: "isSprinting() ? 0.9f : getWaterSlowDown()"
    // What else its travel asks of its attributes is what a Kind has by itself, until one of them is a player's own.
    static constexpr u64 kTravels = (1ull << attr::kStepHeight) | (1ull << attr::kFrictionModifier) |
                                    (1ull << attr::kAirDragModifier) | (1ull << attr::kBounciness) |
                                    (1ull << attr::kWaterMovementEfficiency) | (1ull << attr::kMovementEfficiency) |
                                    (1ull << attr::kJumpStrength);
    if (UNLIKELY(ents_.attrs.touched(slot) & kTravels)) {
        const phys::AttributeValues v = physics_values(slot);
        k.max_up_step = static_cast<float>(v.step_height);
        k.friction_modifier = v.friction_modifier, k.air_drag_modifier = v.air_drag_modifier, k.bounciness = v.bounciness;
        k.water_efficiency = v.water_movement_efficiency, k.movement_efficiency = v.movement_efficiency;
        k.jump_strength = static_cast<float>(v.jump_strength);
    }
    return k;
}

void Game::keep_velocity(u32 pi, const phys::Motion& m) {
    ents_.vx[pi] = m.vel[0], ents_.vy[pi] = m.vel[1], ents_.vz[pi] = m.vel[2];
}

// Entity.teleportSetPosition, what of it is its velocity: what the teleport gives it - nothing, but along what it is relative
// in: there it goes on as its client last went (PositionMoveRotation.of asks getKnownMovement) - and no more than a
// packet may (phys::kFarthestSquared). The ground is for its next travel to find; what a hit made of its velocity
// before this is over. (Called where the player already is at its new place.)
void Game::put_down(u32 pi, double vx, double vy, double vz) {
    const bool goes = vx * vx + vy * vy + vz * vz <= phys::kFarthestSquared;
    ents_.vx[pi] = goes ? vx : 0.0, ents_.vy[pi] = goes ? vy : 0.0, ents_.vz[pi] = goes ? vz : 0.0;
    phys::OwnWay& own = players_[pi].own;
    own.stands = false;
    players_[pi].leg_count = 0;  // Entity.teleportSetPosition: clearMovementThisTick() - it touches nothing on the way there
    own.at[0] = ents_.x[pi], own.at[1] = ents_.y[pi], own.at[2] = ents_.z[pi];
    movers_[ents_.slot[pi]].body.has_support = false;
}

// The per-connection half of the tick: ServerGamePacketListenerImpl.tick acknowledges block
// changes, then ticks the player (ServerPlayer.doTick -> Player.tick, aiStep). It runs after the
// entity tracker, as in vanilla - which is why others see a head turn one tick after the body and
// a new pose one tick after the key that caused it.
void Game::tick_players() {
    const u32 n = static_cast<u32>(players_.size());
    for (u32 pi = 0; pi < n; ++pi) {
        if (ack_[pi] >= 0) {
            send(pi, cb::BlockChangedAck{ack_[pi]});
            ack_[pi] = -1;
        }
        reset_position(pi);                                                          // tickPlayer
        players_[pi].moves = 0;                                                      // (knownMovePacketCount)
        if (UNLIKELY(players_[pi].take_xp_delay > 0)) --players_[pi].take_xp_delay;  // Player.tick begins with it...
        tick_sleep(pi);                                                              // ...and goes on with this
        tick_player_health(pi);
        if (UNLIKELY(ents_.mounted(pi))) leave_underwater(pi);
        // Player.tick, after its LivingEntity's: "if (!isEyeInFluid(FluidTags.WATER) && isEquipped(Items.TURTLE_HELMET))
        // turtleHelmetTick()" - ten seconds of water breathing, given anew every tick it is out of the
        // water (and told anew: the one it has is a tick shorter).
        // (isEquipped: in any slot, if that is the one its EQUIPPABLE names.)
        if (LIKELY(!players_[pi].eyes_in_water))
            for (u32 slot = 0; slot < item::equip::kCount; ++slot)
                if (const ItemStack& helmet = equipment(pi, slot);
                    UNLIKELY(helmet.item() == gen::item::kTurtleHelmet) && !helmet.empty() && helmet.equip_slot() == slot) {
                    add_effect(pi, {200, static_cast<u8>(gen::effect::kWaterBreathing), 0, entity::Effect::kShowIcon});
                    break;
                }
        // LivingEntity.aiStep, of a player's first tick: removeFrost asks for its speed, and from
        // then on that attribute is one it has (and is told of).
        if (UNLIKELY(dirty_[pi] & kAttrFresh)) {
            dirty_[pi] &= static_cast<u8>(~kAttrFresh);
            change_attribute(pi, entity::attr::kMovementSpeed,
                             [](entity::Attributes& at, u32 s) { at.touch(s, entity::attr::kMovementSpeed); });
            // Player.tick, of the same one: what it holds is another item than none, which lastItemInMainHand is as it is
            // made - its arm begins to rest with this tick, and not with what came before it.
            if (!players_[pi].menu.inv.selected_item().empty()) players_[pi].attack_reset = players_[pi].ticks;
        }
        // LivingEntity.tick: detectEquipmentUpdates, before aiStep. Only for those whose
        // inventory something touched since the last look.
        if (UNLIKELY(dirty_[pi] & kEquipDirty)) {
            dirty_[pi] &= static_cast<u8>(~kEquipDirty);
            show_equipment(pi, true);
        }
        if (UNLIKELY(dirty_[pi] & kSwingOwed)) show_owed_swing(pi);
        // Inventory.tick, of what ticks there: a map, a compass on a lodestone (and nothing, in a world that has neither).
        if (UNLIKELY(!maps_.empty() || maps_elsewhere_ || item::patches().trackers() != 0)) tick_maps(pi);
        // (Asked here, for what this tick did with it: who is hit out of its bed by another's stays where that put it.)
        const std::array<double, 3>& began = players_[pi].first_good;
        players_[pi].goes_back = ents_.x[pi] != began[0] || ents_.y[pi] != began[1] || ents_.z[pi] != began[2];
    }
    std::copy_n(ents_.yaw, n, ents_.head_yaw);  // Player.aiStep: yHeadRot = getYRot()
    // ...then it touches what is around it (items), and Player.tick ends with the pose. (One that is out of the
    // level touches nothing: it has died, or a command of this loop has sent it to another dimension.)
    const auto touches = [&](u32 pi) { return LIKELY(!players_[pi].dead && !(ents_.flags[pi] & entity::flag::kGone)); };
    if (UNLIKELY(!item_slot_.empty()))
        for (u32 pi = 0; pi < n; ++pi)
            if (touches(pi)) pick_up_items(pi);  // Player.aiStep: "if (getHealth() > 0 && !isSpectator())"
    // ...the arrows that are in the ground there (AbstractArrow.playerTouch),
    if (UNLIKELY(arrow_grid_.size() != 0))
        for (u32 pi = 0; pi < n; ++pi)
            if (touches(pi)) pick_up_arrows(pi);
    // ...and one of the orbs there, any of them. What that gave it its client hears in this tick
    // (ServerPlayer.doTick tells of its experience after Player.tick, which is where it touches).
    if (UNLIKELY(orb_count_ != 0)) {
        for (u32 pi = 0; pi < n; ++pi) {
            if (!touches(pi)) continue;
            pick_up_orbs(pi);
            if (LIKELY(players_[pi].xp.total == players_[pi].sent_xp)) continue;
            Scores::tick(*this, pi);
            send_experience(pi);
        }
    }
    // ...and the mobs whose class does something about it (a slime, a pufferfish: ClassHooks::touched).
    if (UNLIKELY(count_of_types(touching_types()) != 0))
        for (u32 pi = 0; pi < n; ++pi)
            if (touches(pi) && !players_[pi].spectator()) touch_mobs(pi);
    // LivingEntity.aiStep ends with pushEntities: what a player stands in is pushed away from it, and it from that. (Only
    // asked while there is anything but players to push - and not while the game stands: ServerPlayer.pushEntities.)
    if (UNLIKELY(push_grid_.size() > n) && rate_.runs_normally() && LIKELY(has_.push)) {
        for (u32 pi = 0; pi < n; ++pi) {
            if (players_[pi].spectator() || !touches(pi)) continue;  // Player.aiStep: a spectator touches nothing
            const PoseSize size = pose_size(ents_.pose[pi]);
            push_entities(pi, size.width, size.height);
        }
    }
    bool aloft = false;  // (clientIsFloating of anybody, or a count of it that is to begin again)
    for (u32 pi = 0; pi < n; ++pi) {
        // Player.aiStep ends with handleShoulderEntities.
        if (UNLIKELY(players_[pi].shouldered) && !(ents_.flags[pi] & entity::flag::kGone)) tick_shoulders(pi);
        if (UNLIKELY(players_[pi].camera != Player::kNoCamera)) tick_camera(pi);
        update_swimming(pi);
        const u8 pose_before = ents_.pose[pi];
        update_pose(pi);
        // ServerPlayer.updatePlayerAttributes asks whether it crouches: with its next tick.
        if (UNLIKELY((pose_before == pose::kCrouching) != (ents_.pose[pi] == pose::kCrouching))) dirty_[pi] |= kAttrDirty;
        // tick_stats stands where doTick has it, but ahead of what the player touched and stood in above, which is Player.tick's
        // in vanilla and comes before it: whoever that killed has its time since it slept at one with this tick, not at nought.
        if (UNLIKELY(players_[pi].dead) && !players_[pi].spectator() &&
            players_[pi].records.stats.get(stat::gen::kTimeSinceRest) == 0)
            award_stat(pi, stat::gen::kTimeSinceRest);
        // ServerPlayer.doTick ends with "if (tickCount % 20 == 0) CriteriaTriggers.LOCATION.trigger(this)". Not of who is out of
        // the level: on its way to another dimension it is there by now in vanilla, and whose death is over is counted no more -
        // it is the level that raises tickCount (Entity.commonTick).
        if (UNLIKELY(players_[pi].ticks % 20 == 0) && LIKELY(!(ents_.flags[pi] & flag::kGone))) Criteria::location(*this, pi);
        if (UNLIKELY(players_[pi].goes_back)) go_back(pi);
        if (UNLIKELY(ents_.mounted(pi) || players_[pi].steers != 0)) note_steered(pi);
        Player& p = players_[pi];
        if (UNLIKELY(ents_.mounted(pi))) {  // "Math.abs(lastKnownSpeed.horizontalDistance()) > 9.999999747378752E-6"
            const double x = ents_.x[pi] - p.was_at[0], z = ents_.z[pi] - p.was_at[1];
            p.went_across = std::sqrt(x * x + z * z) > 9.999999747378752E-6;
        }
        p.was_at = {ents_.x[pi], ents_.z[pi]};
        aloft |= p.aloft.any();
    }
    if (UNLIKELY(aloft)) tick_aloft();
}

// ServerGamePacketListenerImpl.teleport, of what the connection keeps: the number its client is to answer with
// (awaitingTeleport), and where it was put (awaitingPositionFromClient) - called where it is there already.
void Game::await_answer(u32 pi) {
    Player& p = players_[pi];
    if (++p.teleport_id == 0x7FFFFFFF) p.teleport_id = 0;
    p.awaiting_teleport = true;
    p.awaited = {ents_.x[pi], ents_.y[pi], ents_.z[pi]};
    p.awaiting_since = p.ticks;
    p.awaiting_loop = tick_;
}

// ServerGamePacketListenerImpl.resetPosition: where it is now is where it is - as its tick begins, and where a teleport that
// says so has put it.
void Game::reset_position(u32 pi) { players_[pi].first_good = {ents_.x[pi], ents_.y[pi], ents_.z[pi]}; }

// ...and tickPlayer ends with "player.absSnapTo(firstGoodX, firstGoodY, firstGoodZ, ...)". So who was taken elsewhere in its
// own tick without the above - by a chorus fruit, or as it rose from its bed - is told where it is to be, and is, to the
// server and to whoever sees it, where its tick began until its client has answered (on_accept_teleport).
void Game::go_back(u32 pi) {
    Player& p = players_[pi];
    p.goes_back = false;
    if (UNLIKELY(ents_.flags[pi] & flag::kGone)) return;  // (it is on its way into another dimension)
    ents_.x[pi] = p.first_good[0], ents_.y[pi] = p.first_good[1], ents_.z[pi] = p.first_good[2];
    move_in_push_grid(ents_.slot[pi], ents_.x[pi], ents_.z[pi]);
    p.own.stands = false;  // (how fast it goes, and whether it is on the ground, is as the other place left it)
    std::copy_n(p.first_good.data(), 3, p.own.at);
    movers_[ents_.slot[pi]].body.has_support = false;
}

// ServerPlayer.setCamera: the entity `pi` looks through from now on - `row`, or the `part` of a dragon that is; itself, if that
// is its own. Where that is another than before, it is taken there and its client told.
void Game::set_camera(u32 pi, u32 row, bool move, u32 part) {
    Player& p = players_[pi];
    const entity::Handle now = row == pi ? Player::kNoCamera : ents_.handle(row);
    const u8 which = part == kNone ? 0 : static_cast<u8>(part + 1);
    if (now == p.camera && (which == p.camera_part || now == Player::kNoCamera)) return;
    p.camera = now;
    p.camera_part = which;
    // (ServerPlayer.broadcastToPlayer: a spectator is not shown who looks through another.)
    ents_.flags[pi] = static_cast<u16>((ents_.flags[pi] & ~flag::kCameraAway) | (row == pi ? 0 : flag::kCameraAway));
    // teleportTo(camera's place, its own rotation, resetCamera: false) - to where it is, if it is its own again.
    if (UNLIKELY(which != 0)) {
        std::copy_n(dragon_of(row).body.part[part], 3, p.camera_at);
        teleport(pi, p.camera_at[0], p.camera_at[1], p.camera_at[2], 0, ents_.yaw[pi], ents_.pitch[pi], false);
        // (Its number is the dragon's and as many more: EnderDragon.recreateFromPacket. It has no attributes.)
        send(pi, cb::SetCamera{ents_.net_id(row) + static_cast<i32>(which)});
        return;
    }
    // (`move` false: it was sent into the camera's level a moment ago, to that place - one teleport, as vanilla's.)
    if (move) teleport(pi, ents_.x[row], ents_.y[row], ents_.z[row], 0, ents_.yaw[pi], ents_.pitch[pi], false);
    send(pi, cb::SetCamera{ents_.net_id(row)});
    // What a camera reads of the entity it is in - how fast it is (the field of view), how far
    // behind it the camera hangs - a mere viewer was never told: now, and from now on with the
    // entity's own client (Tracker::set_cameras). (`/spectate` may name what the client has not been
    // shown yet - its set_camera is passed over there, as is anything else about an entity it does not know.)
    if (row != pi) tell_own_attributes(pi, row);
}

// The attributes of an entity that a client reads of its own alone, to one that has to do with it from now on as with its own: it
// looks through it, or rides it. (One it is not shown yet it is told all of as it is shown it: Tracker::set_cameras.)
void Game::tell_own_attributes(u32 pi, u32 row) {
    if (!tracker_.sees(pi, row)) return;
    tracker_.write_attributes(row, ents_.attrs.touched(ents_.slot[row]) & entity::attr::kSyncable & ~entity::kShown, out(pi));
}

// ServerPlayer.tick, of who looks through another: it is where that is and turned as that is
// (absSnapTo: nobody is told), its view of the world follows - until it sneaks, or the other is gone.
void Game::tick_camera(u32 pi) {
    Player& p = players_[pi];
    const u32 row = ents_.resolve(p.camera);
    // A part of a dragon is no LivingEntity and nobody removes it: it is alive when its dragon is dead, and when that is gone
    // it is where it was. Nothing turns it.
    const bool part = UNLIKELY(p.camera_part != 0);
    if (part && row != kNone) std::copy_n(dragon_of(row).body.part[p.camera_part - 1], 3, p.camera_at);
    if (!part && (row == kNone || !alive(row))) return set_camera(pi, pi);  // "if (camera.isAlive()) ... else setCamera(this)"
    const double x = part ? p.camera_at[0] : ents_.x[row], z = part ? p.camera_at[2] : ents_.z[row];
    ents_.x[pi] = x;
    ents_.y[pi] = part ? p.camera_at[1] : ents_.y[row];
    ents_.z[pi] = z;
    ents_.yaw[pi] = part ? 0.0f : ents_.yaw[row];
    ents_.pitch[pi] = part ? 0.0f : ents_.pitch[row];
    ents_.flags[pi] |= flag::kMoved;
    move_in_push_grid(ents_.slot[pi], x, z);
    const i32 cx = chunk_of(x), cz = chunk_of(z);
    if (UNLIKELY(cx != pcx_[pi] || cz != pcz_[pi])) apply_view(pi, cx, cz, pview_[pi]);  // ChunkMap.move
    if (p.shift) set_camera(pi, pi);                                                     // wantsToStopRiding
}

// handleSpectatorAction: a spectator looks through what it clicked - if that is near enough and
// can be picked (Entity.isPickable: what lives, a primed TNT, a falling block - no item, and no
// player who is a spectator itself, and no dragon: its parts can be, each by its own number and its own box).
void Game::on_spectator_action(u32 pi, const sb::SpectatorAction& a) {
    Player& p = players_[pi];
    if (!client_loaded(p) || !p.spectator()) return;
    acted(pi);
    if (!a.has_entity) return;
    u32 part = kNone;
    u32 row = named_by(pi, a.entity_id);
    if (row == kNone && (row = part_named_by(pi, a.entity_id, part)) == kNone) return;
    if (UNLIKELY(!in_border(block_of_target(row, part)))) return;  // "getWorldBorder().isWithinBounds(target.blockPosition())"
    if (!within_entity_reach(pi, part == kNone ? box_of(row) : dragon_part_box(row, part), 3.0)) return;
    if (part == kNone && (ents_.type[row] == entity_type::kItem || ents_.type[row] == entity_type::kEnderDragon ||
                          (row < players_.size() && players_[row].spectator())))
        return;
    set_camera(pi, row, true, part);
}

// handleTeleportToEntityPacket: a spectator goes to an entity it names, and looks where that looks.
//
// Whom this game does not have is asked for in the other dimensions, by a command. So the first of a tick is answered
// as it comes, and of whatever else comes in that tick the last, when the loop's packets have been read - or before a
// command, which may ask where somebody is, or take them on from there (on_chat_command): the client is taken to one
// place on the way instead of to all of them. (Each is a click in its menu: only one that brings a second of its ticks
// at once has more than one here.)
void Game::on_teleport_to_entity(u32 pi, Uuid uuid) {
    Player& p = players_[pi];
    if (!p.spectator()) return;
    if (UNLIKELY(p.jump_tick == tick_)) {
        p.jump_to = uuid;
        p.jump_waits = jumps_wait_ = true;
        return;
    }
    p.jump_tick = tick_;
    jump_to_entity(pi, uuid);
}

void Game::run_waiting_jumps() {
    jumps_wait_ = false;
    for (u32 pi = 0; pi < players_.size(); ++pi) {
        Player& p = players_[pi];
        if (LIKELY(!p.jump_waits)) continue;
        p.jump_waits = false;
        if (dirty_[pi] & kLeaving) continue;  // (what came after it sends it to another dimension)
        jump_to_entity(pi, p.jump_to);
    }
}

void Game::jump_to_entity(u32 pi, Uuid uuid) {
    if (const u32 row = entity_with(uuid); row != kNone) {
        teleport(pi, ents_.x[row], ents_.y[row], ents_.z[row], 0, ents_.yaw[row], ents_.pitch[row]);
        return;
    }
    // "for (ServerLevel level : server.getAllLevels())": it may be in another dimension, where this game cannot look. Nobody
    // stands still for what any spectator may ask twice a tick: it is asked by mail, and sent there when there is an answer.
    const Roster::Row* const player = others_.who(uuid);
    const Uuid& who = players_[pi].uuid;
    Note note;
    note.kind = Note::kSeeks;
    note.to = player ? player->dimension : static_cast<u8>(Note::kEveryOther);
    note.who_hi = who.hi, note.who_lo = who.lo;
    u8 of[sizeof uuid];
    std::memcpy(of, &uuid, sizeof of);
    send_note(note, of);
}
void Game::on_seeks(const Note& note, std::span<const u8> tail) {
    Uuid uuid;
    if (tail.size() != sizeof uuid) return;
    std::memcpy(&uuid, tail.data(), sizeof uuid);
    const u32 row = entity_with(uuid);
    if (row == kNone) return;
    Note seen = note;
    seen.kind = Note::kSeen;
    seen.to = note.from;
    seen.x = ents_.x[row], seen.y = ents_.y[row], seen.z = ents_.z[row];
    const float turn[2] = {ents_.yaw[row], ents_.pitch[row]};
    u8 bytes[sizeof turn];
    std::memcpy(bytes, turn, sizeof turn);
    send_note(seen, bytes);
}
// (Of two dimensions that have one of that UUID the first to answer is it: vanilla's is the first of its levels.)
void Game::on_seen(const Note& note, std::span<const u8> tail) {
    float turn[2];
    const u32 pi = ents_.find({note.who_hi, note.who_lo});
    if (tail.size() != sizeof turn || pi >= players_.size() || !players_[pi].spectator()) return;
    std::memcpy(turn, tail.data(), sizeof turn);
    teleport_across(pi, note.from, note.x, note.y, note.z, 0, turn[0], turn[1]);
}

// Entity.baseTick, the part a player's swimming is made of: wasEyeInWater is what its last look
// at the fluids found, updateFluidInteraction looks again, and Player.updateSwimming says
// whether it swims - never while it flies; else (Entity.updateSwimming) it goes on swimming
// for as long as it sprints in water, and begins when it sprints with its eyes under water in
// a block that holds water. The flag is what others are shown; the pose follows it.
void Game::update_swimming(u32 pi) {
    Player& p = players_[pi];
    const bool was_eyes_in_water = p.eyes_in_water;
    const PoseSize size = pose_size(ents_.pose[pi]);
    const world::InWater water =
        world::water_around(world_, world::entity_box(ents_.x[pi], ents_.y[pi], ents_.z[pi], size.width, size.height),
                            ents_.x[pi], ents_.y[pi] + static_cast<double>(size.eyes), ents_.z[pi]);
    p.in_water = water.in, p.eyes_in_water = water.eyes;
    const u32 flags = ents_.shared_flags[pi];
    const bool sprinting = (flags >> shared_flag::kSprinting) & 1;
    bool swimming = (flags >> shared_flag::kSwimming) & 1;
    if (LIKELY(!sprinting && !swimming)) return;
    if (p.flying || is_passenger(pi))
        swimming = false;
    else if (swimming)
        swimming = sprinting && p.in_water;
    else  // isUnderWater(), and the fluid of its blockPosition is #water
        swimming = sprinting && was_eyes_in_water && p.in_water &&
                   world::holds_water(world_.block(floor_int(ents_.x[pi]), floor_int(ents_.y[pi]), floor_int(ents_.z[pi])));
    ents_.set_shared_flag(pi, shared_flag::kSwimming, swimming);
}

// Player.aiStep, "pickupArea": what a player touches - a block to each side of it and half of one up and down; of one that rides,
// a block to each side of it and what it sits on, taken together.
world::Aabb Game::touch_area(u32 pi) const {
    world::Aabb area = box_of(pi);
    double up = 0.5;
    if (const u32 vehicle = vehicle_of(pi); UNLIKELY(vehicle != kNone)) {
        const world::Aabb its = box_of(vehicle);
        for (u32 a = 0; a < 3; ++a)
            area.min[a] = std::min(area.min[a], its.min[a]), area.max[a] = std::max(area.max[a], its.max[a]);
        up = 0.0;
    }
    return world::inflated(area, 1.0, up, 1.0);
}

// Player.updatePlayerPose, with the poses a player on foot, in the water or on wings can ask for.
void Game::update_pose(u32 pi) {
    if (UNLIKELY(sleeping(pi))) return;  // getDesiredPose: SLEEPING before anything, and a fifth of a block fits in a bed
    // getDesiredPose: one that swims (Player.isSwimming: the flag, which nobody has who flies) lies in the water, and one that
    // glides in the air, one whom a trident takes along spins ("isAutoSpinAttack() ? Pose.SPIN_ATTACK"). Any is as low as the
    // others: where the one fits that is asked first, so does the one that is wanted.
    if (const u32 flags = ents_.shared_flags[pi];
        UNLIKELY((flags & ((1u << shared_flag::kSwimming) | (1u << shared_flag::kFallFlying))) || spinning(pi))) {
        if (fits(pi, kSwimmingHeight))
            ents_.set_pose(pi, (flags >> shared_flag::kSwimming) & 1     ? pose::kSwimming
                               : (flags >> shared_flag::kFallFlying) & 1 ? pose::kFallFlying
                                                                         : pose::kSpinAttack);
        return;
    }
    const u8 desired = static_cast<u8>(crouching(players_[pi]) ? pose::kCrouching : pose::kStanding);
    if (UNLIKELY(players_[pi].spectator() || is_passenger(pi))) {  // ...whose pose is the one it wants, wherever it is
        if (fits(pi, kSwimmingHeight)) ents_.set_pose(pi, desired);
        return;
    }
    // The standing box contains the two smaller ones: where it fits, vanilla's three checks pass.
    if (LIKELY(fits(pi, kStandingHeight))) {
        ents_.set_pose(pi, desired);
        return;
    }
    if (!fits(pi, kSwimmingHeight)) return;  // nowhere to be: the pose stays
    const bool crouch_fits = fits(pi, kCrouchingHeight);
    ents_.set_pose(pi, desired == pose::kCrouching && crouch_fits ? desired : crouch_fits ? pose::kCrouching : pose::kSwimming);
}

// Player.canPlayerFitWithinBlocksAndEntitiesWhen, of a pose that is so high.
bool Game::fits(u32 pi, float height) {
    const u32 slot = ents_.slot[pi];
    phys::Kind kind = phys::living_kind(kWidth, height, 0.6f, 0.0);
    kind.carefully = players_[pi].shift;  // Entity.isDescending: through what it could stand on
    phys::World w = phys_world(slot);
    return phys::fits(w, kind, motion_of(pi), movers_[slot].body, height);
}

}  // namespace server
