// SPDX-License-Identifier: GPL-3.0-or-later
// The goals of what patrols and what raids (docs/conventions/raids.md), each read from the 26.3 jar:
//   PatrollingMonster.LongDistancePatrolGoal   the way to where its patrol goes, a leader slower and the others behind it
//   Raider.ObtainRaidLeaderBannerGoal          the banner of a wave whose leader is dead: whoever gets it leads
//   PathfindToRaidGoal                         to the village of its raid, calling to it whoever it passes
//   Raider.RaiderMoveThroughVillageGoal        from bed to bed through the village
//   Raider.RaiderCelebration                   a village that was lost: it cheers, and jumps
//   Raider.HoldGroundAttackGoal                one of a patrol that sees somebody stands and stares until they come near
//   NearestHealableRaiderTargetGoal, NearestAttackableWitchTargetGoal   a witch's: the raiders of its raid before any player
// What a raider does at a door is goals_doors.cpp's (AbstractIllager.RaiderOpenDoorGoal, Vindicator.VindicatorBreakDoorGoal).
// docs/conventions/mob-ai.md has the rules: a draw is made in the form vanilla makes it and as often, and where in a function it
// is made is vanilla's place.
#include <algorithm>
#include <cmath>

#include "ai/control.hpp"
#include "phys/mth.hpp"
#include "server/mobs/goals.hpp"

namespace server {

using namespace proto;
namespace attr = entity::attr;

namespace {

constexpr u32 kNone = entity::kNone;
constexpr double kQuarterTurn = 1.5707963705062866;  // (double) (float) (Math.PI / 2)

ALWAYS_INLINE BlockPos block_of(const ai::Self& self) { return {floor_int(self.x), floor_int(self.y), floor_int(self.z)}; }
ALWAYS_INLINE RaiderOwn& raider(Game::MobTick& t) { return own<RaiderOwn>(t.mind, mobs::kClassRaider); }

// Vec3i.closerToCenterThan(position, distance)
bool closer_to_center(BlockPos p, const ai::Self& self, double distance) {
    const double dx = static_cast<double>(p.x) + 0.5 - self.x, dy = static_cast<double>(p.y) + 0.5 - self.y,
                 dz = static_cast<double>(p.z) + 0.5 - self.z;
    return dx * dx + dy * dy + dz * dz < distance * distance;
}
world::Aabb about(const ai::Self& self, double dx, double dy, double dz) {  // getBoundingBox().inflate(dx, dy, dz)
    return world::inflated(world::entity_box(self.x, self.y, self.z, self.width, self.height), dx, dy, dz);
}

struct PatrolState {
    i64 cooldown_until;  // cooldownUntil (-1 as it is made: no game time is before either)
};
struct BannerState {
    const ai::Path* path;  // pathToBanner, for as long as the navigation has it; has_path: not null
    u64 banner;            // pursuedBannerItemEntity (an entity handle); 0: null
    bool has_path;
    // unreachableBannerCache: until which game time one it found no way to is not asked for. (So many and no more: with all of
    // these taken no other is asked for either - where vanilla would search a way to every banner there is, every other tick.)
    static constexpr u32 kShut = 8;
    u8 shut_count;
    struct Shut {
        u64 banner;
        i64 until;
    } shut[kShut];
};
struct ToRaidState {
    i32 recruitment_tick;  // recruitmentTick
};
struct ThroughVillageState {
    BlockPos poi;  // poiPos
    bool stuck;
    // visited: two places it has been to, and the one it adds as it stops; the first is forgotten as it next looks
    // (updateVisited)
    u8 visited_count;
    BlockPos visited[4];
};

}  // namespace

const u16 Goals::kPatrolState = sizeof(PatrolState);
const u16 Goals::kBannerState = sizeof(BannerState);
const u16 Goals::kToRaidState = sizeof(ToRaidState);
const u16 Goals::kThroughVillageState = sizeof(ThroughVillageState);

// "level.getEntitiesOfClass(Raider.class, area)": whoever has a mind of a raider's and whose box touches the area - and
// PatrollingMonster.class, for no other class is one. `f(row, RaiderOwn&)` makes and removes nobody.
template <class F>
void Game::raiders_in(const world::Aabb& area, F&& f) {
    const double reach = static_cast<double>(push_half_width_);
    push_grid_.for_each(push_cell_of(area.min[0] - reach), push_cell_of(area.min[2] - reach), push_cell_of(area.max[0] + reach),
                        push_cell_of(area.max[2] + reach), [&](u32 slot) {
                            const u32 row = ents_.by_slot(slot);
                            if (row == kNone) return;
                            RaiderOwn* o = raider_own(row);
                            if (o && world::intersects(area, box_of(row)) && in_search(row, area)) f(row, *o);
                        });
}

// "level.getHeightmapPos(MOTION_BLOCKING_NO_LEAVES, pos)": the first cell over the ground of its column; of a chunk that is not
// here the bottom of the world.
BlockPos Game::on_the_ground(BlockPos p) const {
    const world::Chunk* c = world_.find(p.x >> 4, p.z >> 4);
    const u32 top = c ? c->motion_blocking_no_leaves.get((static_cast<u32>(p.x) & 15) | (static_cast<u32>(p.z) & 15) << 4) : 0;
    return {p.x, world_.min_y() + static_cast<i32>(top), p.z};
}

// ---------------------------------------------------------------------------- LongDistancePatrolGoal

bool Goals::patrol_can_use(T& t, const Row&, void* state) {
    const RaiderOwn& o = raider(t);
    if (LIKELY(!o.patrolling) || !o.has_patrol_target) return false;
    return t.g.target_of(t.row, t.mind) == kNone && !steered(t) &&
           t.env.game_time >= static_cast<const PatrolState*>(state)->cooldown_until;
}

void Goals::patrol_tick(T& t, const Row& row, void* state) {
    if (!t.way().nav.done()) return;
    Game& g = t.g;
    RaiderOwn& o = raider(t);
    const auto move_to = [&](BlockPos to, double speed) {
        return ai::nav_move_to(t.way(), t.goer(), t.env, static_cast<double>(to.x), static_cast<double>(to.y),
                               static_cast<double>(to.z), 1, speed);
    };
    // findPatrolCompanions: whoever is within sixteen blocks of it and of no raid (canJoinPatrol).
    const world::Aabb area = about(t.self, 16.0, 16.0, 16.0);
    const auto companions = [&](auto&& f) {
        g.raiders_in(area, [&](u32 other, RaiderOwn&) {
            if (other != t.row && !g.has_active_raid(other)) f(other);
        });
    };
    bool alone = true;
    companions([&](u32) { alone = false; });
    if (alone) {
        o.patrolling = false;
        return;
    }
    if (o.leader && closer_to_center(o.patrol_target, t.self, 10.0)) return g.find_patrol_target(t.row, block_of(t.self));
    // "distance.yRot(90.0f).scale(0.4).add(longDistanceTarget)" - radians, whatever was meant: a place beside where it goes, the
    // nearer the nearer it is itself - and ten blocks of the way there.
    const double tx = static_cast<double>(o.patrol_target.x) + 0.5, ty = static_cast<double>(o.patrol_target.y),
                 tz = static_cast<double>(o.patrol_target.z) + 0.5;
    const double dx = t.self.x - tx, dy = t.self.y - ty, dz = t.self.z - tz;
    const double cos = static_cast<double>(phys::mth_cos(90.0)), sin = static_cast<double>(phys::mth_sin(90.0));
    const double wx = (dx * cos + dz * sin) * 0.4 + tx - t.self.x, wy = dy * 0.4 + ty - t.self.y,
                 wz = (dz * cos - dx * sin) * 0.4 + tz - t.self.z;
    const double length = std::sqrt(wx * wx + wy * wy + wz * wz);
    const bool some = length >= 9.999999747378752e-6;  // (Vec3.normalize)
    const auto along = [&](double way, double from) { return (some ? way / length : 0.0) * 10.0 + from; };
    const BlockPos to =
        g.on_the_ground({floor_int(along(wx, t.self.x)), floor_int(along(wy, t.self.y)), floor_int(along(wz, t.self.z))});
    if (!move_to(to, o.leader ? row.speed2 : row.speed)) {
        // moveRandomly, and ten seconds of nothing
        const BlockPos here = block_of(t.self);
        const i32 rx = -8 + static_cast<i32>(t.next_int(16)), rz = -8 + static_cast<i32>(t.next_int(16));
        move_to(g.on_the_ground({here.x + rx, here.y, here.z + rz}), row.speed);
        static_cast<PatrolState*>(state)->cooldown_until = t.env.game_time + 200;
    } else if (o.leader) {
        companions([&](u32 other) { g.set_patrol_target(other, to); });
    }
}

// ---------------------------------------------------------------------------- ObtainRaidLeaderBannerGoal

// cannotPickUpBanner: it is of no raid that goes on, it may not lead, it has one, or its wave's leader lives.
bool Goals::banner_unwanted(const T& t) {
    const RaiderOwn& o = own<RaiderOwn>(t.mind, mobs::kClassRaider);
    if (LIKELY(o.raid == 0)) return true;
    const Raid* r = t.g.raid_by_id(o.raid);
    if (!r || !r->active || r->over() || !raider_row(t.mind.type)->may_lead || t.g.wears_ominous_banner(t.row)) return true;
    const entity::Handle leader = r->leader_of(o.wave);
    const u32 row = leader ? t.g.ents_.resolve(leader) : kNone;
    return row != kNone && !t.g.dead_or_dying(row);
}

bool Goals::banner_can_use(T& t, const Row&, void* state) {
    if (LIKELY(banner_unwanted(t))) return false;
    BannerState& s = *static_cast<BannerState*>(state);
    Game& g = t.g;
    BannerState::Shut shut[BannerState::kShut];  // tempCache
    u32 n = 0;
    const double range = g.ents_.attrs.value(t.slot, attr::kFollowRange);
    const world::Aabb area = about(t.self, range, 8.0, range);
    // ALLOWED_ITEMS: "!e.hasPickUpDelay() && e.isAlive() && ItemStack.matches(e.getItem(), getOminousBannerInstance(...))"
    constexpr double kHalf = 0.125;  // (an item's box, about where its cell has it: pickup.cpp)
    g.item_scratch_.clear();
    g.item_grid_.for_each(g.item_cell_of(area.min[0] - kHalf), g.item_cell_of(area.min[2] - kHalf),
                          g.item_cell_of(area.max[0] + kHalf), g.item_cell_of(area.max[2] + kHalf), [&](u32 lies) {
                              const u32 row = g.ents_.by_slot(lies), k = g.item_of_slot_[lies];
                              if (row == kNone || k == kNone || !g.is_ominous_banner(g.ents_.item[row])) return;
                              const u64 ticked = g.entity_tick_ + (g.movers_[lies].order < g.movers_[t.slot].order ? 1 : 0);
                              if (g.item_pickup_[k] > static_cast<i64>(std::max(g.item_born_[k], ticked))) return;
                              if (world::intersects(area, g.box_of(row))) g.item_scratch_.push_back(lies);
                          });
    std::sort(g.item_scratch_.begin(), g.item_scratch_.end(),
              [&](u32 a, u32 b) { return g.movers_[a].order < g.movers_[b].order; });
    for (const u32 lies : g.item_scratch_) {
        const u32 row = g.ents_.by_slot(lies);
        const u64 banner = g.ents_.handle(row);
        i64 until = INT64_MIN;
        for (u32 i = 0; i < s.shut_count; ++i)
            if (s.shut[i].banner == banner) until = s.shut[i].until;
        if (n == BannerState::kShut) break;
        if (t.env.game_time < until) {
            shut[n++] = {banner, until};
            continue;
        }
        ai::Path* path = ai::nav_create_path(
            t.way(), t.goer(), t.env, {floor_int(g.ents_.x[row]), floor_int(g.ents_.y[row]), floor_int(g.ents_.z[row])}, 1);
        if (path && path->reached) {  // (and what was found out about the others is forgotten: the cache stays what it was)
            ai::nav_lend(t.way().nav, path);
            s.path = path, s.has_path = true, s.banner = banner;
            return true;
        }
        if (path && path != t.way().nav.path) t.env.pool.drop(path);
        shut[n++] = {banner, t.env.game_time + 600};
    }
    std::copy_n(shut, n, s.shut);
    s.shut_count = static_cast<u8>(n);
    return false;
}

// "pathToBanner.isDone()": of a path that the navigation has given up for another it is never, as it was not when it was left.
bool Goals::banner_can_continue(T& t, const Row&, void* state) {
    const BannerState& s = *static_cast<const BannerState*>(state);
    if (!s.banner || !s.has_path || t.g.ents_.resolve(s.banner) == kNone) return false;
    if (s.path && s.path == t.way().nav.path && s.path->done()) return false;
    return !banner_unwanted(t);
}

void Goals::banner_start(T& t, const Row&, void* state) {
    BannerState& s = *static_cast<BannerState*>(state);
    ai::Nav& nav = t.way().nav;
    ai::nav_take(nav);
    ai::Path* path = const_cast<ai::Path*>(s.path);
    ai::nav_move_to(t.way(), t.goer(), t.env, path, 1.149999976158142);
    if (nav.path != path) s.path = nullptr;  // (it had one of the same nodes, and goes on along that)
}

void Goals::banner_stop(T&, const Row&, void* state) {
    BannerState& s = *static_cast<BannerState*>(state);
    s.path = nullptr, s.has_path = false, s.banner = 0;
}

void Goals::banner_tick(T& t, const Row&, void* state) {
    const BannerState& s = *static_cast<const BannerState*>(state);
    Game& g = t.g;
    const u32 lies = s.banner ? g.ents_.resolve(s.banner) : kNone;
    if (lies == kNone) return;
    const double dx = g.ents_.x[lies] - t.self.x, dy = g.ents_.y[lies] - t.self.y, dz = g.ents_.z[lies] - t.self.z;
    if (!(dx * dx + dy * dy + dz * dz < 1.414 * 1.414)) return;
    g.raider_picks_up(t.slot, g.ents_.slot[lies]);
    t.row = g.ents_.by_slot(t.slot);
}

// ---------------------------------------------------------------------------- PathfindToRaidGoal

bool Goals::to_raid_can_continue(T& t, const Row&, void*) {
    const RaiderOwn& o = raider(t);
    if (LIKELY(o.raid == 0)) return false;
    const Raid* r = t.g.raid_by_id(o.raid);
    return r && r->active && !r->over() && !t.g.is_village(block_of(t.self));
}

bool Goals::to_raid_can_use(T& t, const Row& row, void* state) {
    return UNLIKELY(raider(t).raid != 0) && t.g.target_of(t.row, t.mind) == kNone && !steered(t) &&
           to_raid_can_continue(t, row, state);
}

void Goals::to_raid_tick(T& t, const Row&, void* state) {
    Game& g = t.g;
    Raid* r = g.raid_of(t.row);
    if (!r || !r->active) return;
    ToRaidState& s = *static_cast<ToRaidState*>(state);
    if (const i32 now = g.tick_count(t.row); now > s.recruitment_tick) {
        s.recruitment_tick = java_add(now, 20);
        // recruitNearby
        g.raiders_in(about(t.self, 16.0, 16.0, 16.0), [&](u32 other, RaiderOwn&) {
            if (!g.has_active_raid(other) && g.may_join_raid(other)) g.join_raid(*r, r->groups_spawned, other);
        });
    }
    if (!t.way().nav.done()) return;  // Mob.isPathFinding
    const double towards[3] = {static_cast<double>(r->center.x) + 0.5, static_cast<double>(r->center.y),
                               static_cast<double>(r->center.z) + 0.5};
    double to[3];
    if (ai::default_random_pos_towards(pos_ask(t), 15, 4, towards, kQuarterTurn, to))
        ai::nav_move_to(t.way(), t.goer(), t.env, to[0], to[1], to[2], 1, 1.0);
}

// ---------------------------------------------------------------------------- RaiderMoveThroughVillageGoal

bool Goals::through_village_can_use(T& t, const Row&, void* state) {
    ThroughVillageState& s = *static_cast<ThroughVillageState*>(state);
    if (s.visited_count > 2) {  // updateVisited
        std::copy(s.visited + 1, s.visited + s.visited_count, s.visited);
        --s.visited_count;
    }
    const RaiderOwn& o = raider(t);
    if (LIKELY(o.raid == 0)) return false;
    const Raid* r = t.g.raid_by_id(o.raid);
    if (!r || !r->active || r->over()) return false;
    // hasSuitablePoi: "getPoiManager().getRandom(p -> p.is(PoiTypes.HOME), this::hasNotVisited, ANY, blockPosition(), 48,
    // random)"
    const auto not_visited = [&](BlockPos p) {
        for (u32 i = 0; i < s.visited_count; ++i)
            if (s.visited[i].x == p.x && s.visited[i].y == p.y && s.visited[i].z == p.z) return false;
        return true;
    };
    namespace poi = world::poi;
    const auto bed = t.g.poi_.random(poi::only(poi::kHome), block_of(t.self), 48, poi::Occupancy::kAny, not_visited,
                                     [&](u32 bound) { return t.next_int(bound); });
    if (!bed) return false;
    s.poi = *bed;
    return t.g.target_of(t.row, t.mind) == kNone;
}

bool Goals::through_village_can_continue(T& t, const Row& row, void* state) {
    const ThroughVillageState& s = *static_cast<const ThroughVillageState*>(state);
    if (t.way().nav.done()) return false;
    return t.g.target_of(t.row, t.mind) == kNone &&
           !closer_to_center(s.poi, t.self, static_cast<double>(t.self.width + static_cast<float>(row.n))) && !s.stuck;
}

void Goals::through_village_start(T& t, const Row& row, void* state) {
    ThroughVillageState& s = *static_cast<ThroughVillageState*>(state);
    t.mind.no_action_time = 0;
    ai::nav_move_to(t.way(), t.goer(), t.env, static_cast<double>(s.poi.x), static_cast<double>(s.poi.y),
                    static_cast<double>(s.poi.z), 1, row.speed);
    s.stuck = false;
}

void Goals::through_village_stop(T& t, const Row& row, void* state) {
    ThroughVillageState& s = *static_cast<ThroughVillageState*>(state);
    if (!closer_to_center(s.poi, t.self, static_cast<double>(row.n))) return;
    DCHECK(s.visited_count < std::size(s.visited));
    s.visited[s.visited_count++] = s.poi;
}

void Goals::through_village_tick(T& t, const Row& row, void* state) {
    ThroughVillageState& s = *static_cast<ThroughVillageState*>(state);
    if (!t.way().nav.done()) return;
    const double towards[3] = {static_cast<double>(s.poi.x) + 0.5, static_cast<double>(s.poi.y),
                               static_cast<double>(s.poi.z) + 0.5};
    double to[3];
    if (!ai::default_random_pos_towards(pos_ask(t), 16, 7, towards, 0.3141592741012573, to) &&
        !ai::default_random_pos_towards(pos_ask(t), 8, 7, towards, kQuarterTurn, to)) {
        s.stuck = true;
        return;
    }
    ai::nav_move_to(t.way(), t.goer(), t.env, to[0], to[1], to[2], 1, row.speed);
}

// ---------------------------------------------------------------------------- RaiderCelebration

// "currentRaid != null && currentRaid.isLoss()": the village lost, and they won.
bool Goals::celebrate_can_use(T& t, const Row&, void*) {
    if (LIKELY(raider(t).raid == 0)) return false;
    const Raid* r = t.g.raid_of(t.row);
    return r && r->loss() && !t.g.dead_or_dying(t.row) && t.g.target_of(t.row, t.mind) == kNone;
}
void Goals::celebrate_start(T& t, const Row&, void*) { t.g.set_celebrating(t.row, true); }
void Goals::celebrate_stop(T& t, const Row&, void*) { t.g.set_celebrating(t.row, false); }
void Goals::celebrate_tick(T& t, const Row&, void*) {
    Game& g = t.g;
    const entity::Cold* c = g.ents_.cold(t.row);
    if (!(c && (c->bits & entity::cold::kSilent)) && t.next_int(static_cast<u32>(ai::reduced_tick_delay(100))) == 0)
        g.make_sound(t.row, raider_row(t.mind.type)->celebrates);
    if (!g.is_passenger(t.row) && t.next_int(static_cast<u32>(ai::reduced_tick_delay(50))) == 0) ai::jump(t.mind);
}

// ---------------------------------------------------------------------------- HoldGroundAttackGoal

// One of a patrol - "getCurrentRaid() == null && isPatrolling()" - that is after somebody and not up in arms yet, unless it was a
// player who hurt it last.
bool Goals::hold_ground_can_use(T& t, const Row&, void*) {
    const RaiderOwn& o = raider(t);
    if (LIKELY(!o.patrolling) || o.raid != 0) return false;
    Game& g = t.g;
    if (g.target_of(t.row, t.mind) == kNone || g.ents_.monster(t.row, entity::cold::kAggressive)) return false;
    const u32 by = g.last_hurt_by_mob(t.row);
    return by == kNone || g.ents_.type[by] != entity_type::kPlayer;
}

// Whoever of them is within eight blocks - "TargetingConditions.forNonCombat().range(8.0).ignoreLineOfSight()
// .ignoreInvisibilityTesting()" - is after the same one.
void Goals::hold_ground_start(T& t, const Row&, void*) {
    Game& g = t.g;
    ai::nav_stop(t.way().nav, t.env.pool);
    const u32 target = g.target_of(t.row, t.mind);
    Game::Targeting how;
    how.range = 8.0, how.line_of_sight = false, how.test_invisible = false;
    g.raiders_in(about(t.self, 8.0, 8.0, 8.0), [&](u32 other, RaiderOwn&) {
        if (g.can_target(t, other, how)) g.set_target(other, *g.mind_of(g.ents_.slot[other]), target);
    });
}

void Goals::hold_ground_stop(T& t, const Row&, void*) {
    Game& g = t.g;
    const u32 target = g.target_of(t.row, t.mind);
    if (target == kNone) return;
    Game::Targeting how;
    how.range = 8.0, how.line_of_sight = false, how.test_invisible = false;
    g.raiders_in(about(t.self, 8.0, 8.0, 8.0), [&](u32 other, RaiderOwn&) {
        if (!g.can_target(t, other, how)) return;
        g.set_target(other, *g.mind_of(g.ents_.slot[other]), target);
        g.set_aggressive(other, true);
    });
    g.set_aggressive(t.row, true);
}

void Goals::hold_ground_tick(T& t, const Row& row, void*) {
    Game& g = t.g;
    const u32 target = g.target_of(t.row, t.mind);
    if (target == kNone) return;
    const double x = g.ents_.x[target], y = g.ents_.y[target], z = g.ents_.z[target];
    const double dx = t.self.x - x, dy = t.self.y - y, dz = t.self.z - z;
    if (!(dx * dx + dy * dy + dz * dz > static_cast<double>(row.f[0] * row.f[0]))) return g.set_aggressive(t.row, true);
    ai::set_look_at(t.mind, x, y + static_cast<double>(g.size_of(target).eyes), z, 30.0f, 30.0f);
    if (t.next_int(50) == 0) g.play_ambient_sound(t.row, t.mind);
}

// ---------------------------------------------------------------------------- a witch's

// NearestHealableRaiderTargetGoal.canUse, with its selector - "hasActiveRaid() && !target.is(EntityTypes.WITCH)". (It looks at
// every other of its selector's looks, whatever interval it was made with.)
bool Goals::heal_raider_can_use(T& t, const Row& row, void* state) {
    Game& g = t.g;
    if (raider(t).heal_cooldown > 0 || !(g.random() >> 63)) return false;  // RandomSource.nextBoolean
    if (!g.has_active_raid(t.row)) return false;
    Game::Targeting how;
    how.combat = true;
    how.range = g.ents_.attrs.value(t.slot, attr::kFollowRange);
    const u32 found =
        g.nearest_of(t, {mobs::kTypes + row.types, row.type_count}, about(t.self, how.range, how.range, how.range), how, t.self.x,
                     t.self.eye_y(), t.self.z, [&](u32 other) { return g.ents_.type[other] != entity_type::kWitch; });
    static_cast<TargetState*>(state)->target = found == kNone ? 0 : g.ents_.handle(found);
    return found != kNone;
}

void Goals::heal_raider_start(T& t, const Row& row, void* state) {
    raider(t).heal_cooldown = ai::reduced_tick_delay(200);
    nearest_target_start(t, row, state);
}

// NearestAttackableWitchTargetGoal.canUse: "canAttack && super.canUse()"
bool Goals::witch_attack_can_use(T& t, const Row& row, void* state) {
    return !raider(t).no_players && nearest_target_can_use(t, row, state);
}

// Witch.aiStep, of one that lives, before all the rest of it: "healRaidersGoal.decrementCooldown();
// attackPlayersGoal.setCanAttack( healRaidersGoal.getCooldown() <= 0)".
void Game::witch_goals_step(u32 row) {
    RaiderOwn* o = raider_own(row);
    if (!o) return;
    o->heal_cooldown = java_add(o->heal_cooldown, -1);
    o->no_players = o->heal_cooldown > 0;
}

}  // namespace server
