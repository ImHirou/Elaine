// SPDX-License-Identifier: GPL-3.0-or-later
// What a mob does for there being a village (docs/conventions/villages.md), read from the 26.3 jar:
//   MoveThroughVillageGoal   by night a zombie goes from one place of a village that is held to the next
// (An iron golem's two strolls are RandomStrollGoals: goals_idle.cpp. A raider's way from bed to bed: goals_raid.cpp.)
// docs/conventions/mob-ai.md has the rules: a draw is made in the form vanilla makes it and as often, and where in a function it
// is made is vanilla's place.
#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>

#include "server/mobs/goals.hpp"

namespace server {

using namespace proto;
namespace poi = world::poi;

namespace {

ALWAYS_INLINE i32 floor_i(double v) { return static_cast<i32>(std::floor(v)); }

struct MoveThroughState {
    ai::Path* path;  // path: from canUse to start
    BlockPos poi;    // poiPos
    u8 visited_count;
    BlockPos visited[16];  // visited: more than fifteen, and the first is forgotten as it next looks (updateVisited)

    bool been_to(BlockPos p) const {  // hasNotVisited, the other way round
        return std::find(visited, visited + visited_count, p) != visited + visited_count;
    }
};

// Vec3i.closerToCenterThan(position, distance)
bool closer_to_center(BlockPos p, const ai::Self& self, double distance) {
    const double dx = static_cast<double>(p.x) + 0.5 - self.x, dy = static_cast<double>(p.y) + 0.5 - self.y,
                 dz = static_cast<double>(p.z) + 0.5 - self.z;
    return dx * dx + dy * dy + dz * dz < distance * distance;
}

// "getPoiManager().find(e -> e.is(PoiTypeTags.VILLAGE), this::hasNotVisited, center, 10, IS_OCCUPIED)"
std::optional<BlockPos> next_place(const poi::Index& index, const MoveThroughState& s, BlockPos center) {
    return index.find(poi::tag::kVillage, center, 10, poi::Occupancy::kOccupied, [&](BlockPos p) { return !s.been_to(p); });
}

// What a place is worth by the goal's lambda: nothing outside a village, or with nothing within ten blocks that it has not
// been to; else the nearer that is to where the mob stands, the better.
struct Weigh {
    const poi::Index& index;
    const MoveThroughState& s;
    BlockPos from;
    static float value(void* ctx, BlockPos p) {
        const Weigh& w = *static_cast<const Weigh*>(ctx);
        constexpr float kNever = -std::numeric_limits<float>::infinity();
        if (!w.in_village(p)) return kNever;
        const std::optional<BlockPos> to = next_place(w.index, w.s, p);
        if (!to) return kNever;
        // "-poiPos.distSqr(pos)": a whole number, and a small one - a float has it as it is
        const i64 dx = to->x - w.from.x, dy = to->y - w.from.y, dz = to->z - w.from.z;
        return -static_cast<float>(dx * dx + dy * dy + dz * dz);
    }
    bool in_village(BlockPos p) const { return index.sections_to_village(poi::section_of(p)) <= 1; }  // ServerLevel.isVillage
};

}  // namespace

// The row: `speed`, distanceToPoi (n), onlyAtNight (f[0]). canDealWithDoors is Zombie.canBreakDoors of the one class that has it.
bool Goals::move_through_village_can_use(T& t, const Row& row, void* state) {
    MoveThroughState& s = *static_cast<MoveThroughState*>(state);
    Game& g = t.g;
    s.path = nullptr;
    if (!ai::nav_on_ground(t.way().nav)) return false;  // GoalUtils.hasGroundPathNavigation
    if (s.visited_count > 15) {
        std::copy(s.visited + 1, s.visited + s.visited_count, s.visited);
        --s.visited_count;
    }
    if (row.f[0] != 0.0f && g.bright_outside()) return false;
    const BlockPos at{floor_i(t.self.x), floor_i(t.self.y), floor_i(t.self.z)};
    if (LIKELY(!g.close_to_village(at, 6))) return false;
    Weigh weigh{g.poi_, s, at};
    ai::PosAsk ask = pos_ask(t);
    ask.value = &Weigh::value, ask.ctx = &weigh;
    double land[3];
    if (!ai::land_random_pos(ask, 15, 7, land)) return false;
    const std::optional<BlockPos> target = next_place(g.poi_, s, {floor_i(land[0]), floor_i(land[1]), floor_i(land[2])});
    if (!target) return false;
    s.poi = *target;
    // "navigation.setCanOpenDoors(canDealWithDoors.getAsBoolean()); createPath(...); navigation.setCanOpenDoors(true)" - and true
    // it stays, also of one that breaks none: from its first look in a village on, every zombie's way leads through shut doors,
    // and one that cannot break them stands at them.
    ai::Mind& way = t.way();
    const bool breaks_doors = g.ents_.monster(t.row, entity::cold::kBreaksDoors) != 0;
    const auto path_to = [&](BlockPos to, bool doors) {
        way.nav.can_open_doors = doors;
        ai::Path* path = ai::nav_create_path(way, t.goer(), t.env, to, 0);
        way.nav.can_open_doors = true;
        return path;
    };
    s.path = path_to(s.poi, breaks_doors);
    if (!s.path) {
        // "DefaultRandomPos.getPosTowards(mob, 10, 7, Vec3.atBottomCenterOf(poiPos), PI / 2)": some of the way
        const double towards[3] = {static_cast<double>(s.poi.x) + 0.5, static_cast<double>(s.poi.y),
                                   static_cast<double>(s.poi.z) + 0.5};
        double step[3];
        if (!ai::default_random_pos_towards(pos_ask(t), 10, 7, towards, 1.5707963705062866, step)) return false;
        s.path = path_to({floor_i(step[0]), floor_i(step[1]), floor_i(step[2])}, breaks_doors);
        if (!s.path) return false;
    }
    // A door on the way: it goes as far as the door, and not beyond.
    for (u32 i = 0; i < s.path->count; ++i) {
        const ai::PathNode node = s.path->nodes()[i];
        if (!wooden_door(g.world_.block(node.x, node.y + 1, node.z))) continue;
        ai::Path* to_door = path_to({node.x, node.y, node.z}, true);
        if (s.path != to_door && s.path != way.nav.path) t.env.pool.drop(s.path);
        s.path = to_door;
        break;
    }
    ai::nav_lend(way.nav, s.path);
    return s.path != nullptr;
}

bool Goals::move_through_village_can_continue(T& t, const Row& row, void* state) {
    const MoveThroughState& s = *static_cast<const MoveThroughState*>(state);
    return !t.way().nav.done() && !closer_to_center(s.poi, t.self, static_cast<double>(t.self.width + static_cast<float>(row.n)));
}

void Goals::move_through_village_start(T& t, const Row& row, void* state) {
    MoveThroughState& s = *static_cast<MoveThroughState*>(state);
    ai::nav_take(t.way().nav);
    ai::nav_move_to(t.way(), t.goer(), t.env, s.path, row.speed);
    s.path = nullptr;
}

void Goals::move_through_village_stop(T& t, const Row& row, void* state) {
    MoveThroughState& s = *static_cast<MoveThroughState*>(state);
    if (!t.way().nav.done() && !closer_to_center(s.poi, t.self, static_cast<double>(row.n))) return;
    DCHECK(s.visited_count < std::size(s.visited));
    s.visited[s.visited_count++] = s.poi;
}

constinit const GoalOps kGoalOpsMoveThroughVillage = {.can_use = Goals::move_through_village_can_use,
                                                      .can_continue = Goals::move_through_village_can_continue,
                                                      .start = Goals::move_through_village_start,
                                                      .stop = Goals::move_through_village_stop,
                                                      .state_size = sizeof(MoveThroughState)};

}  // namespace server
