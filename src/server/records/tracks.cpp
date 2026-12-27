// SPDX-License-Identifier: GPL-3.0-or-later
// What a player is in the middle of, and who is credited with a death (docs/conventions/records.md, "What a body, a fight and a
// death say").
#include "server/records/tracks.hpp"

#include "server/dimensions.hpp"
#include "server/records/criteria.hpp"
#include "server/records/scores.hpp"

namespace server {

using namespace proto;

// Nearly everybody nearly always stands, with nothing begun: four tests.
void Game::Tracks::tick(Game& g, u32 pi) {
    Deeds& d = g.players_[pi].deeds;
    const u32 slot = g.ents_.slot[pi];
    // "if (levitationStartPos != null) CriteriaTriggers.LEVITATION.trigger(this, levitationStartPos, tickCount -
    // levitationStartTime)" - and tickCount has this tick in it (Entity.commonTick), which is counted later in the loop here
    // (tick_player_health).
    if (UNLIKELY(d.levitates_from.set))
        Criteria::levitation(g, pi, d.levitates_from.at, java_sub(java_add(g.tick_count(pi), 1), d.levitates_since));
    // trackStartFallingPosition: "if (fallDistance > 0.0 && startingToFallPosition == null) { startingToFallPosition =
    // position(); if (currentExplosionImpactPos != null && currentExplosionImpactPos.y <= startingToFallPosition.y)
    // CriteriaTriggers.FALL_AFTER_EXPLOSION.trigger(this, currentExplosionImpactPos, currentExplosionCause);
    // currentExplosionImpactPos = null; currentExplosionCause = null; }"
    if (UNLIKELY(g.movers_[slot].body.fall_distance > 0.0) && !d.falls_from.set) {
        d.falls_from.put(g.ents_.x[pi], g.ents_.y[pi], g.ents_.z[pi]);
        if (UNLIKELY(d.thrown_at.set) && d.thrown_at.at[1] <= d.falls_from.at[1])
            Criteria::fall_after_explosion(g, pi, d.thrown_at.at,
                                           {d.thrown_by, d.thrown_by_whom ? g.ents_.resolve(d.thrown_by_whom) : kNone});
        d.thrown_at.set = false;
        d.thrown_by = Deeds::kNothing, d.thrown_by_whom = 0;
    }
    // trackEnteredOrExitedLavaOnVehicle: "if (getVehicle() != null && getVehicle().isInLava()) { if (enteredLavaOnVehiclePosition
    // == null) enteredLavaOnVehiclePosition = position(); else CriteriaTriggers.RIDE_ENTITY_IN_LAVA_TRIGGER.trigger(this,
    // enteredLavaOnVehiclePosition); } if (enteredLavaOnVehiclePosition != null && (getVehicle() == null ||
    // !getVehicle().isInLava())) enteredLavaOnVehiclePosition = null"
    if (UNLIKELY(g.ents_.mounted(pi) || d.rides_from.set)) {
        const u32 vehicle = g.vehicle_of(pi), on = vehicle == kNone ? kNone : g.ents_.slot[vehicle];
        if (on < g.movers_.size() && phys::is_in_lava(g.movers_[on].body)) {
            if (!d.rides_from.set)
                d.rides_from.put(g.ents_.x[pi], g.ents_.y[pi], g.ents_.z[pi]);
            else
                Criteria::ride_entity_in_lava(g, pi, d.rides_from.at);
        } else {
            d.rides_from.set = false;
        }
    }
}

// ServerPlayer.resetFallDistance: "if (getHealth() > 0.0f && startingToFallPosition != null)
// CriteriaTriggers.FALL_FROM_HEIGHT.trigger(this, startingToFallPosition); startingToFallPosition = null". `at`: where it was at
// that moment, if it is somewhere else by now: the trigger asks how far the fall was, and where the player is.
void Game::Tracks::fall_over(Game& g, u32 pi, const double* at) {
    Deeds& d = g.players_[pi].deeds;
    d.falls_from.set = false;
    if (!(g.health(pi) > 0.0f) || !Criteria::heard(g, pi, trigger::kFallFromHeight)) return;
    if (UNLIKELY(at != nullptr)) {
        const double now[3] = {g.ents_.x[pi], g.ents_.y[pi], g.ents_.z[pi]};
        g.ents_.x[pi] = at[0], g.ents_.y[pi] = at[1], g.ents_.z[pi] = at[2];
        Criteria::fall_from_height(g, pi, d.falls_from.at);
        g.ents_.x[pi] = now[0], g.ents_.y[pi] = now[1], g.ents_.z[pi] = now[2];
        return;
    }
    Criteria::fall_from_height(g, pi, d.falls_from.at);
}

// "currentExplosionImpactPos = position(); currentExplosionCause = explosionCausedBy"
void Game::Tracks::thrown(Game& g, u32 pi, u32 by) {
    Deeds& d = g.players_[pi].deeds;
    const u32 what = by == kNone ? kNone : g.ents_.by_slot(by);
    d.thrown_at.put(g.ents_.x[pi], g.ents_.y[pi], g.ents_.z[pi]);
    d.thrown_by = what == kNone ? Deeds::kNothing : g.ents_.type[what];
    d.thrown_by_whom = what == kNone ? 0 : g.ents_.handle(what);
}

// "if (effect.is(MobEffects.LEVITATION)) { levitationStartTime = tickCount; levitationStartPos = position(); }"; "...
// levitationStartPos = null"
void Game::Tracks::levitates(Game& g, u32 pi, bool begins) {
    Deeds& d = g.players_[pi].deeds;
    if (!begins) {
        d.levitates_from.set = false;
        return;
    }
    d.levitates_from.put(g.ents_.x[pi], g.ents_.y[pi], g.ents_.z[pi]);
    d.levitates_since = g.tick_count(pi);
}

// "CHANGED_DIMENSION.trigger(this, oldKey, newKey); if (oldKey == Level.NETHER && newKey == Level.OVERWORLD &&
// enteredNetherPosition != null) NETHER_TRAVEL.trigger(this, enteredNetherPosition); if (newKey != Level.NETHER)
// enteredNetherPosition = null"
void Game::Tracks::changed_dimension(Game& g, u32 pi, u32 from, const double (&left)[3]) {
    Deeds& d = g.players_[pi].deeds;
    const u32 to = g.dimension_;
    if (from == kOverworldDimension && to == kNetherDimension) d.left_for_nether.put(left[0], left[1], left[2]);
    Criteria::changed_dimension(g, pi, static_cast<u8>(from), static_cast<u8>(to));
    if (from == kNetherDimension && to == kOverworldDimension && d.left_for_nether.set)
        Criteria::nether_travel(g, pi, d.left_for_nether.at);
    if (to != kNetherDimension) d.left_for_nether.set = false;
}

u32 Game::Tracks::kill_credit(Game& g, u32 row) {
    // "if (lastHurtByPlayer != null) return lastHurtByPlayer.getEntity(level(), Player.class)": nobody else, if that one is
    // nowhere.
    if (entity::Ref& by = g.vitals_of(row).by_player; by.some) {
        const u32 player = g.referred(by);
        return player < g.players_.size() ? player : kNone;
    }
    // "if (lastHurtByMob != null) return lastHurtByMob.getEntity(level(), LivingEntity.class)": whoever is not removed yet, for
    // twenty ticks after its own death too - an arrow kills for the skeleton that is falling over. What forgets one that is dead
    // is the next tick of whom it hurt (baseTick), and that is all last_hurt_by_mob answers for: so a hit of this very tick is
    // asked for here.
    entity::Vitals& v = g.vitals_of(row);
    if (v.by_mob.some && v.by_mob_tick == g.tick_count(row)) {
        const u32 by = g.referred(v.by_mob);
        return by != kNone && g.living(by) ? by : kNone;
    }
    return g.last_hurt_by_mob(row);
}

void Game::Tracks::award_kill_score(Game& g, u32 killer, u32 victim, const DamageSource& blow) {
    const u32 np = static_cast<u32>(g.players_.size());
    const bool player = killer < np;
    if (player && killer == victim) return;  // ServerPlayer.awardKillScore: "if (victim != this) {...}"
    if (victim < np) Criteria::entity_killed_player(g, victim, killer, blow);  // Entity.awardKillScore
    if (!player) return;
    // "scoreboard.forAllObjectives(KILL_COUNT_ALL, this, increment); if (victim instanceof Player) {
    // awardStat(Stats.PLAYER_KILLS); scoreboard.forAllObjectives(KILL_COUNT_PLAYERS, this, increment); } else {
    // awardStat(Stats.MOB_KILLS); } handleTeamKill(this, victim, TEAM_KILL); handleTeamKill(victim, this, KILLED_BY_TEAM)"
    g.score_add(killer, criterion::kTotalKillCount, 1);
    g.award_stat(killer, victim < np ? stat::gen::kPlayerKills : stat::gen::kMobKills);
    if (victim < np) g.score_add(killer, criterion::kPlayerKillCount, 1);
    Scores::team_kill(g, killer, victim);
    Criteria::player_killed_entity(g, killer, victim, blow);
}

}  // namespace server
