// SPDX-License-Identifier: GPL-3.0-or-later
// The sculk shrieker, and how often a player has been warned.
//
// From the 26.3 jar, each function names the method it follows:
//   SculkShriekerBlock (stepOn, tick), SculkShriekerBlockEntity (tryGetPlayer, tryShriek, tryToWarn, shriek, canRespond,
//   preRemoveSideEffects, tryRespond, playWardenReplySound, trySummonWarden) and its VibrationUser (canReceiveVibration,
//   onReceiveVibration)
//   WardenSpawnTracker (tick, tryWarn, hasNearbyWarden, getNearbyPlayers, increaseWarningLevel, copyData)
//   SpawnUtil (trySpawnMob, moveToPossibleSpawnPosition, Strategy.ON_TOP_OF_COLLIDER), Warden.applyDarknessAround,
//   MobEffectUtil.addEffectToPlayersAround
//
// A player who steps on one, or whom a sensor near it has heard, makes it shriek for ninety ticks. One that generation made can
// summon (its state says so): it shrieks only when it may warn - once in ten seconds, and no warden about -, which makes every
// player within sixteen blocks know one more warning than whoever of them knew most; and when it is over, or it is broken
// meanwhile, it is answered: from the dark, nearer with every warning, and with the fourth by a warden, once there are any.
// Whoever is within forty blocks is in the dark for thirteen seconds.
//
// What is NOT here:
//   * the warden, which has no mind: none is made (summon_warden, the one place);
//   * a player who is ridden to it (tryGetPlayer: getControllingPassenger): nobody rides here;
//   * `/warden_spawn_tracker`: a developer's command, which no vanilla server registers.
#include <cmath>

#include "server/game.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_EFFECTS_HPP
#include PROTO_GEN_GAME_EVENTS_HPP

namespace server {

using namespace proto;
using world::BlockState;
namespace shrieker = proto::gen::props::sculk_shrieker;

namespace {

constexpr i32 kShriekingTicks = 90;           // SHRIEKING_TICKS
constexpr u32 kLevelEventShriek = 3007;       // LevelEvent.PARTICLES_SCULK_SHRIEK: its rings, and its shriek
constexpr double kDarknessRadius = 40.0;      // DARKNESS_RADIUS
constexpr i32 kDarknessTicks = 260;           // Warden.DARKNESS_DURATION
constexpr i32 kDarknessKept = 200;            // ..., DARKNESS_DISPLAY_LIMIT: who has more left of it is given none
constexpr double kPlayerSearchRadius = 16.0;  // WardenSpawnTracker.PLAYER_SEARCH_RADIUS
constexpr double kWarningCheckReach = 24.0;   // WARNING_CHECK_DIAMETER, halved
constexpr i32 kDecreaseEvery = 12000;         // DECREASE_WARNING_LEVEL_EVERY_INTERVAL
constexpr i32 kIncreaseCooldown = 200;        // WARNING_LEVEL_INCREASE_COOLDOWN
constexpr i32 kMaxWarningLevel = 4;           // MAX_WARNING_LEVEL

u32 offset(BlockState s) { return s - shrieker::kFirst; }
bool can_summon(BlockState s) { return offset(s) / shrieker::kCan_summonStride % 2 == 0; }
bool shrieking(BlockState s) { return offset(s) / shrieker::kShriekingStride % 2 == 0; }
BlockState with_shrieking(BlockState s, bool on) {
    return shrieking(s) == on ? s : static_cast<BlockState>(on ? s - shrieker::kShriekingStride : s + shrieker::kShriekingStride);
}

// WardenSpawnTracker.setWarningLevel: "Mth.clamp(warningLevel, 0, 4)" - of a sum that wraps, for a file may say any level.
i32 clamp_level(i32 level) { return std::min(std::max(level, 0), kMaxWarningLevel); }

}  // namespace

// ---------------------------------------------------------------------------- whom it hears

// SculkShriekerBlockEntity.tryGetPlayer: a player - or whose shot it is, or whose hand an item was thrown out of. (Each is
// asked of whoever is in this dimension now; kNone: nobody.)
u32 Game::player_behind(u32 row) {
    if (row == kNone) return kNone;
    if (row < players_.size()) return row;
    u32 owner = kNone;
    if (const u32 slot = ents_.slot[row]; is_shot(slot))
        owner = shot_owner(slot);
    else if (ents_.type[row] == entity_type::kItem)
        owner = item_thrower(slot);
    return owner < players_.size() ? owner : kNone;
}

// VibrationUser.canReceiveVibration: it does not shriek already (which is asked wherever its block changes: ear_listens), and a
// player is behind what it hears.
bool Game::shrieker_ready(BlockState state) { return !shrieking(state); }
bool Game::shriekers_mind(u32 who, const EventSource* source) {
    if (source && source->has_player) return ents_.find(source->player) < players_.size();
    return player_behind(who) != kNone;
}

// VibrationUser.onReceiveVibration: "tryShriek(level, tryGetPlayer(projectileOwner != null ? projectileOwner : sourceEntity))"
void Game::shrieker_hears(BlockPos pos, const Vibration& heard) {
    const EventSource& s = heard.source;
    const u32 owner = s.has_owner ? ents_.find(s.owner) : kNone;
    u32 player = owner != kNone ? player_behind(owner) : player_behind(vibration_entity(s));
    if (player == kNone && owner == kNone && s.has_player) {
        player = ents_.find(s.player);
        if (player >= players_.size()) player = kNone;
    }
    if (player != kNone) try_shriek(pos, player);
}

// SculkShriekerBlock.stepOn: "tryGetPlayer(entity)" of what stands on it - an item that somebody threw there, too.
void Game::shrieker_stepped_on(u32 row, BlockPos pos) {
    if (const u32 player = player_behind(row); player != kNone) try_shriek(pos, player);
}

// ---------------------------------------------------------------------------- the shriek

// canRespond: one that can summon, in a game that is not peaceful, while the rule spawn_wardens holds.
bool Game::shrieker_responds(BlockState state) const {
    return can_summon(state) && difficulty_ != Difficulty::kPeaceful && spawn_wardens_;
}

// tryShriek, shriek. One that can answer shrieks only if whoever set it off may be warned.
void Game::try_shriek(BlockPos pos, u32 pi) {
    const BlockState state = world_.block(pos.x, pos.y, pos.z);
    Ear* ear = ear_at(pos);
    if (!ear || shrieking(state)) return;
    ear->number = 0;  // warningLevel
    if (shrieker_responds(state)) {
        i32 level = 0;
        if (!try_warn(pos, pi, level)) return;
        ear->number = level;
    }
    set_block(pos, with_shrieking(state, true), kUpdateClients);
    schedule_tick(pos, state, kShriekingTicks);
    if (ears_may_tell()) ears_told_ += tell_level_event(kLevelEventShriek, pos, 0);
    game_event(events::kShriek, pos, pi);
}

// SculkShriekerBlock.tick: it is over, and answered.
void Game::tick_shrieker(BlockState state, BlockPos pos) {
    if (!shrieking(state)) return;
    set_block(pos, with_shrieking(state, false));
    if (const Ear* ear = ear_at(pos)) shrieker_respond(pos, state, ear->number);
}

// SculkShriekerBlockEntity.preRemoveSideEffects: one that shrieks is answered as it goes.
void Game::shrieker_gone(u32 gadget, BlockState state, BlockPos pos) {
    if (const Ear* ear = shrieking(state) ? ear_of(gadget) : nullptr) shrieker_respond(pos, state, ear->number);
}

// tryRespond: what comes of its warning level.
void Game::shrieker_respond(BlockPos pos, BlockState state, i32 level) {
    if (!shrieker_responds(state) || level <= 0) return;
    if (level < kMaxWarningLevel || !summon_warden(pos)) {
        // playWardenReplySound: from somewhere about, by how often they were warned
        static constexpr u32 kReplies[] = {gen::sound::kEntityWardenNearbyClose, gen::sound::kEntityWardenNearbyCloser,
                                           gen::sound::kEntityWardenNearbyClosest, gen::sound::kEntityWardenListeningAngry};
        if (level <= 4) {
            const auto about = [&] { return static_cast<i32>(random_int(21)) - 10; };  // Mth.randomBetweenInclusive(-10, 10)
            const double x = pos.x + about(), y = pos.y + about(), z = pos.z + about();
            play_sound(kReplies[level - 1], cb::Sound::kSourceHostile, x, y, z, 5.0f, 1.0f);
        }
    }
    apply_darkness_around(pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, kDarknessRadius);
}

// Warden.applyDarknessAround(level, position, null, radius): MobEffectUtil.addEffectToPlayersAround - who is in survival or on an
// adventure, nearer than that, and has none of it, or not ten seconds of it.
void Game::apply_darkness_around(double x, double y, double z, double radius) {
    for (u32 pi = 0; pi < players_.size(); ++pi) {
        if (players_[pi].mode != GameType::kSurvival && players_[pi].mode != GameType::kAdventure) continue;
        const double dx = ents_.x[pi] - x, dy = ents_.y[pi] - y, dz = ents_.z[pi] - z;
        if (!(dx * dx + dy * dy + dz * dz < radius * radius)) continue;
        // ("... || !effect.endsWithin(limit - 1)": its amplifier is no less than nought)
        if (const entity::Active* has = ents_.effects.get(ents_.slot[pi], gen::effect::kDarkness);
            has && !has->now.ends_within(kDarknessKept - 1))
            continue;
        add_effect(pi, {kDarknessTicks, static_cast<u8>(gen::effect::kDarkness), 0, 0});
    }
}

// trySummonWarden: SpawnUtil.trySpawnMob(WARDEN, TRIGGERED, level, pos, 20, 5, 6, ON_TOP_OF_COLLIDER, false).
//
// Twenty tries, each at a floor somewhere about. Vanilla makes a warden at each it finds, and asks only then whether there is
// room for it: EntityType.create turns it, and Warden.finalizeSpawn plays "WARDEN_AGITATED, 5.0f, 1.0f" as of one that comes up
// (TRIGGERED) - so each floor without room is a voice, eighty blocks about, and nobody.
//
// THE ONE PLACE THAT MAKES A WARDEN - and it makes none yet: without a mind (docs/conventions/mob-ai.md) one would stand where it
// came up for good, never dig itself in again, be saved with its chunk, keep every shrieker about it silent (try_warn) and be
// killed at no risk. So where vanilla has room for one, that is the end of it here, as if there had been none: without the voice
// of one that comes up, for nothing does. What the tries before it said is vanilla's, and so is all that is heard where there is
// room nowhere: they, then the answer to the fourth warning (WARDEN_LISTENING_ANGRY), and darkness. Whoever gives it a mind sets
// kWardenThinks (game.hpp), and gives it here what else Warden.finalizeSpawn does of TRIGGERED: the pose EMERGING, the memories
// IS_EMERGING and DIG_COOLDOWN.
//
// What follows is trySpawnMob but for "level.getWorldBorder().isWithinBounds(searchPos)": there is no border here, and nothing
// stands beyond the blocks there are.
bool Game::summon_warden(BlockPos start) {
    constexpr i32 kAttempts = 20, kRangeXz = 5, kRangeY = 6;
    for (i32 i = 0; i < kAttempts; ++i) {
        const auto within = [&] { return static_cast<i32>(random_int(2 * kRangeXz + 1)) - kRangeXz; };
        BlockPos at{start.x + within(), start.y + kRangeY, 0};
        at.z = start.z + within();
        // moveToPossibleSpawnPosition: down to the first block with a whole top under one nothing runs into
        const auto nothing_there = [&](i32 y) {
            bool dynamic = false;
            return world::collision_boxes(world_.block(at.x, y, at.z), dynamic).empty() && !dynamic;
        };
        bool above_free = nothing_there(at.y), found = false;
        for (i32 y = kRangeY; y >= -kRangeY && !found; --y) {
            --at.y;
            if (above_free && world::collision_face_full(world_.block(at.x, at.y, at.z), world::kUp)) {
                ++at.y;
                found = true;
            } else {
                above_free = nothing_there(at.y);
            }
        }
        if (!found) continue;
        const double x = at.x + 0.5, y = at.y, z = at.z + 0.5;
        const float yaw = ai::wrap_degrees(random_float() * 360.0f);
        // Mob.checkSpawnRules and Warden.checkSpawnObstruction
        const bool room = mob_may_spawn(entity_type::kWarden, SpawnReason::kOther, x, y, z, true);
        if (room && (!kWardenThinks || ents_.full())) return false;
        play_sound(gen::sound::kEntityWardenAgitated, cb::Sound::kSourceHostile, x, y, z, 5.0f, 1.0f);
        if (!room) continue;
        finalize_spawn(summon(entity_type::kWarden, x, y, z, yaw), nullptr, SpawnReason::kOther);
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------- the warnings

// WardenSpawnTracker.tick, of every player in its tick: a warning that is ten minutes old is forgotten.
void Game::tick_warnings(Warnings& w) {
    if (w.since >= kDecreaseEvery) {
        w.level = clamp_level(java_sub(w.level, 1));
        w.since = 0;
    } else {
        ++w.since;
    }
    if (w.cooldown > 0) --w.cooldown;
}

// WardenSpawnTracker.tryWarn: false - nobody may be warned now: a warden is about, or one of the players about was warned less
// than ten seconds ago. (Who set it off is one of them, wherever he is by now; what nobody sees is asked in the order that costs
// least: one who stands on a shrieker asks every tick.)
bool Game::try_warn(BlockPos pos, u32 trigger, i32& level) {
    const double x = pos.x + 0.5, y = pos.y + 0.5, z = pos.z + 0.5;
    const auto about = [&](u32 pi) {
        if (pi == trigger) return true;
        if (players_[pi].spectator() || !alive(pi)) return false;
        const double dx = ents_.x[pi] - x, dy = ents_.y[pi] - y, dz = ents_.z[pi] - z;
        return dx * dx + dy * dy + dz * dz < kPlayerSearchRadius * kPlayerSearchRadius;
    };
    const u32 np = static_cast<u32>(players_.size());
    if (trigger < np && players_[trigger].warnings.cooldown > 0) return false;  // (one of them: most who ask are told by this)
    i32 most = INT32_MIN;  // "players.stream().map(..).max(comparingInt(getWarningLevel))"
    for (u32 pi = 0; pi < np; ++pi) {
        if (!about(pi)) continue;
        if (players_[pi].warnings.cooldown > 0) return false;
        most = std::max(most, players_[pi].warnings.level);
    }
    // hasNearbyWarden: "AABB.ofSize(Vec3.atCenterOf(pos), 48, 48, 48)"
    const world::Aabb area{{x - kWarningCheckReach, y - kWarningCheckReach, z - kWarningCheckReach},
                           {x + kWarningCheckReach, y + kWarningCheckReach, z + kWarningCheckReach}};
    // (Everybody is looked at only where there is one at all - and so often in a tick and no more: nobody is warned then.)
    if (type_count(entity_type::kWarden) != 0 && !may_ask(1 + ents_.size() / 8)) return false;
    for (u32 row = np; row < ents_.size() && type_count(entity_type::kWarden) != 0; ++row)
        if (UNLIKELY(ents_.type[row] == entity_type::kWarden) && world::intersects(box_of(row), area) &&
            !(ents_.flags[row] & entity::flag::kGone))
            return false;
    // increaseWarningLevel (none of them is on a cooldown), and copyData: all of what that one knows now
    const Warnings now{.since = 0, .level = clamp_level(java_add(most, 1)), .cooldown = kIncreaseCooldown};
    for (u32 pi = 0; pi < np; ++pi)
        if (about(pi)) players_[pi].warnings = now;
    level = now.level;
    return true;
}

}  // namespace server
