// SPDX-License-Identifier: GPL-3.0-or-later
// A villager's places: its bed, its workplace, the bell it meets others at - how it looks for one and holds it, goes there and
// gives it up - and its way to a village (server/mobs/villager_brain.hpp). What a point of interest is and who may hold it is the
// index's (docs/conventions/villages.md).
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows: AcquirePoi, ValidateNearbyPoi,
// PoiCompetitorScan, YieldJobSite, GoToPotentialJobSite, AssignProfessionFromJobSite, ResetProfession,
// SetWalkTargetFromBlockMemory, GoToClosestVillage, VillageBoundRandomStroll; and what of BehaviorUtils and MoveToSkySeeingSpot
// the other files ask too.
//
// What is another here than in vanilla:
//   * a place in another dimension is given back a loop later (Game::release_place), and what is there is not known: a villager
//     that comes through a portal with a workplace in mind, and stands where that is there, takes no trade by it;
//   * what a client's debug view is told of them (LevelDebugSynchronizers.updatePoi) is not sent.
#include <algorithm>
#include <cmath>

#include "base/among.hpp"
#include "server/mobs/villager.hpp"

#include PROTO_GEN_BLOCK_INFO_HPP

namespace server {

using namespace proto;
using world::BlockState;
namespace of_brain = proto::gen::mobs::villager_brain;
namespace poi = world::poi;
namespace profession = proto::gen::villager_profession;

namespace {

constexpr u32 kNone = entity::kNone;
constexpr i32 kScanRange = 48;                  // AcquirePoi.SCAN_RANGE
constexpr u32 kBatch = 5;                       // batchSize
constexpr double kHalfPi = 1.5707963705062866;  // "(float) (Math.PI / 2)", as a double
constexpr u8 kHappyVillager = 14;               // EntityEvent.VILLAGER_HAPPY

// AcquirePoi.JitteredLinearRetry.markAttempt: forty to eighty ticks later than it waited the last time, four hundred at the most.
void mark_attempt(Game::MobTick& t, PlaceRetry& r) {
    r.last = t.env.game_time;
    r.delay = std::min(r.delay + static_cast<i32>(t.next_int(40)) + 40, 400);
    r.next = t.env.game_time + r.delay;
}

}  // namespace

// ---------------------------------------------------------------------------- what several of them ask

double VillagerMind::distance_sqr(const Game& g, u32 row, u32 to) {  // Entity.distanceToSqr
    const double dx = g.ents_.x[row] - g.ents_.x[to], dy = g.ents_.y[row] - g.ents_.y[to], dz = g.ents_.z[row] - g.ents_.z[to];
    return dx * dx + dy * dy + dz * dz;
}

// "(int) (xd + yd + zd)", each a float: "Math.abs(pos.getX() - getX())"
i32 VillagerMind::manhattan(BlockPos a, BlockPos b) {
    const auto apart = [](i32 x, i32 y) {
        const i32 d = java_sub(x, y);
        return static_cast<float>(d < 0 ? java_sub(0, d) : d);
    };
    return java_int(static_cast<double>(apart(b.x, a.x) + apart(b.y, a.y) + apart(b.z, a.z)));
}

bool VillagerMind::closer(BlockPos a, BlockPos b, double distance) {
    const double dx = static_cast<double>(a.x) - static_cast<double>(b.x),
                 dy = static_cast<double>(a.y) - static_cast<double>(b.y);
    const double dz = static_cast<double>(a.z) - static_cast<double>(b.z);
    return dx * dx + dy * dy + dz * dz < distance * distance;
}

void VillagerMind::by_schedule(T& t) {
    ai::update_activity_from_schedule(*t.brain, *t.def, t.env.game_time,
                                      [&] { return t.g.scheduled_activity(t.def->type->schedule); });
}

u32 VillagerMind::entity_in(T& t, u32 of) {
    const ai::Memory* const m = memory(t, of);
    return m ? t.g.ents_.resolve(m->v.entity) : kNone;
}

// "getMemory(memory).filter(mob -> mob.is(type)).filter(LivingEntity::isAlive).filter(mob -> entityIsVisible(brain, mob))"
u32 VillagerMind::valid_target(T& t, u32 of, u32 type) {
    const u32 who = entity_in(t, of);
    return who != kNone && t.g.ents_.type[who] == type && t.g.alive(who) && Behaviors::visible_contains(t, who) ? who : kNone;
}

void VillagerMind::walk_to(T& t, BlockPos at, float speed, i32 close_enough) {
    Behaviors::set_walk_target(t, Behaviors::block_tracker(at), speed, close_enough);
}

// "level.canSeeSky(target) && (double) level.getHeightmapPos(Heightmap.Types.MOTION_BLOCKING, target).getY() <= body.getY()"
bool VillagerMind::no_blocks_above(T& t, BlockPos at) {
    if (!t.g.sees_sky(at)) return false;
    const world::Chunk* const c = t.g.world_.find(at.x >> 4, at.z >> 4);
    const u32 top = c ? c->motion_blocking.get((static_cast<u32>(at.x) & 15) | (static_cast<u32>(at.z) & 15) << 4) : 0;
    return static_cast<double>(t.g.world_.min_y() + static_cast<i32>(top)) <= t.self.y;
}

bool VillagerMind::sleeps_on(BlockState s) { return base::among(of_brain::kSleepsOn, world::block_of(s)); }
bool VillagerMind::taken(BlockState s) {
    return (s - world::block_info_of(s).first_state) / gen::props::bed::kOccupiedStride % 2 == 0;
}

// ---------------------------------------------------------------------------- a place is looked for

// What a package hands a behaviour of these: "profession.value().heldJobSite()", "acquirableJobSite()", "p.is(PoiTypes.HOME)",
// "p.is(PoiTypes.MEETING)". (Of the trade it has now: with another it has another brain.)
poi::Types VillagerMind::places(const Game& g, u32 row, i32 kind) {
    switch (kind) {
        case of_brain::kPlacesHeldJobSite: return poi::kHeldJobSite[Villagers::data(g, row).profession];
        case of_brain::kPlacesAcquirableJobSite: return poi::kAcquirableJobSite[Villagers::data(g, row).profession];
        case of_brain::kPlacesHome: return poi::only(poi::kHome);
        default: return poi::only(poi::kMeeting);
    }
}

// (A path that was only looked for: not the navigation's own.)
void VillagerMind::drop(T& t, ai::Path* path) {
    if (path && path != t.way().nav.path) t.env.pool.drop(path);
}

// AcquirePoi.findPathToPois: a path to whichever of these is the nearest way off. (`places`: kBatch at the most.)
ai::Path* VillagerMind::path_to(T& t, std::span<const poi::Record> places) {
    if (places.empty()) return nullptr;
    BlockPos to[kBatch];
    i32 reach = 1;
    u32 n = 0;
    for (const poi::Record& r : places) {
        reach = std::max(reach, static_cast<i32>(poi::kValidRange[r.type]));
        to[n++] = r.pos;
    }
    return ai::nav_create_path_to_any(t.way(), t.goer(), t.env, {to, n}, reach);
}

// AcquirePoi.create(poiType, [memoryToValidate,] memoryToAcquire, onlyIfAdult, onPoiAcquisitionEvent, validPoi), its trigger:
// once in twenty to forty ticks the five nearest of the places with room within 48 blocks are looked at - but those no way led to
// a while ago - and the one it can get to is its own. (`memory2`, memoryToValidate, is one of the row's conditions.)
bool VillagerMind::acquire(T& t, const Row& row, void* state) {
    AcquireState& s = *static_cast<AcquireState*>(state);
    Game& g = t.g;
    const i64 now = t.env.game_time;
    if (row.n[1] != 0 && Behaviors::is_baby(g, t.row)) return false;
    if (s.next_start == 0) {
        s.next_start = now + t.next_int(20);
        return false;
    }
    if (now < s.next_start) return false;
    s.next_start = now + 20 + t.next_int(20);
    s.tried.remove_if([&](const PlaceRetry& r) { return java_sub(now, r.last) >= 400; });  // isStillValid
    const poi::Types types = places(g, t.row, row.n[0]);
    if (!types) return true;  // (a nitwit's workplace)
    std::vector<poi::Record>& found = g.poi_found_;
    // (Every one that is due again is marked as tried again, also those that are not among the five.)
    g.poi_.find_all_closest_first(types, feet(t), kScanRange, poi::Occupancy::kHasSpace, found, [&](BlockPos at) {
        PlaceRetry* const r = s.tried.find(at);
        if (!r) return true;
        if (now < r->next) return false;
        mark_attempt(t, *r);
        return true;
    });
    if (found.size() > kBatch) found.resize(kBatch);
    // validateBedPoi: "is(VILLAGERS_CAN_SLEEP_ON_BED) && !getValue(OCCUPIED)". (Vanilla brings the chunk in for that. Here one
    // whose chunk is not in the world is taken for a bed: no way leads there, so it rests, and the next ones have their turn.)
    if (row.n[0] == of_brain::kPlacesHome)
        std::erase_if(found, [&](const poi::Record& r) {
            if (UNLIKELY(!g.world_.find(r.pos.x >> 4, r.pos.z >> 4))) return false;
            const BlockState bed = g.state_for_client(r.pos);
            return !sleeps_on(bed) || taken(bed);
        });
    ai::Path* const path = path_to(t, found);
    const bool reached = path && path->reached;
    const BlockPos at = path ? path->target : BlockPos{};
    drop(t, path);
    if (reached) {
        if (g.poi_.type_at(at) == poi::kNoType) return true;
        g.poi_.take_at(at, types);
        ai::set_global(*t.brain, *t.def, row.memory, {{at.x, at.y, at.z}, g.dimension_});
        if (row.n[2] != 0) g.entity_event(t.row, static_cast<u8>(row.n[2]));
        s.tried.clear();
    } else {
        for (const poi::Record& r : found)
            if (!s.tried.find(r.pos)) mark_attempt(t, s.tried.add(r.pos));
    }
    return true;
}
void VillagerMind::acquire_end(void* state) { static_cast<AcquireState*>(state)->tried.release(); }
constinit const BehaviorOps kBehaviorOpsAcquirePoi = {
    .can_start = VillagerMind::acquire, .state_size = sizeof(AcquireState), .end = VillagerMind::acquire_end};

// ---------------------------------------------------------------------------- ...and is still its own

// ValidateNearbyPoi.create(poiType, memoryType), its trigger, within sixteen blocks of the place: one that is no more is
// forgotten - it has no ticket to give back - and a bed that somebody lies in while it does not: which, unless that is a
// villager, is free.
bool VillagerMind::validate(T& t, const Row& row, void*) {
    Game& g = t.g;
    const ai::Memory* const m = memory(t, row.memory);
    if (!m) return false;
    const ai::Place place = m->v.global;
    const BlockPos at = block_of(place);
    if (place.dimension != g.dimension_ || !Behaviors::near_center(at, t, 16.0)) return false;
    if (!g.poi_.exists(at, places(g, t.row, row.n[0]))) {
        forget(t, row.memory);
        return true;
    }
    const BlockState state = g.state_for_client(at);
    if (LIKELY(!sleeps_on(state)) || !taken(state) || g.sleeping(t.row)) return true;  // bedIsOccupied
    forget(t, row.memory);
    if (g.villager_in_bed(at) == kNone) g.poi_.release(at);  // bedIsOccupiedByVillager
    return true;
}
constinit const BehaviorOps kBehaviorOpsValidateNearbyPoi = {.can_start = VillagerMind::validate};

// PoiCompetitorScan.create(), its trigger, asked in every tick of one that has a workplace: of the villagers about it that work
// at the same one, all but the one who is furthest in the trade lose it. (Vanilla walks the list of everybody about it for that
// every tick, a crowd's square. Nobody new can be of them until the list is another or somebody was given a workplace - or a
// brain with one, or a trade: Game::jobs_given_ - so until then it is not walked again.)
bool VillagerMind::compete(T& t, const Row&, void* state) {
    CompetitorState& s = *static_cast<CompetitorState*>(state);
    Game& g = t.g;
    const ai::Memory* const job = memory(t, mobs::kMemoryJobSite);
    const ai::Memory* const near = memory(t, mobs::kMemoryNearestLivingEntities);
    if (!job || !near) return false;
    const ai::EntityList& list = near->v.list;
    if (LIKELY(s.list == list.stamp && s.jobs == g.jobs_given_)) return true;
    s.list = list.stamp, s.jobs = g.jobs_given_;
    const ai::Place at = job->v.global;
    const u32 type = g.poi_.type_at(block_of(at));
    if (type == poi::kNoType) return true;
    const auto job_of = [&](u32 row, ai::Brain*& b, const ai::BrainDef*& d) -> const ai::Memory* {
        return Behaviors::brain_at(g, row, b, d) ? ai::memory_of(*b, *d, mobs::kMemoryJobSite) : nullptr;
    };
    u32 best = t.row;  // "reduce(body, PoiCompetitorScan::selectWinner)"
    for (u32 i = 0; i < list.count; ++i) {
        const u32 other = g.ents_.resolve(list.items[i]);
        if (other == kNone || !is_villager(g, other) || !g.alive(other)) continue;
        ai::Brain* b = nullptr;
        const ai::BrainDef* d = nullptr;
        const ai::Memory* const its = job_of(other, b, d);
        if (!its || !(its->v.global == at) || !(poi::kHeldJobSite[Villagers::data(g, other).profession] >> type & 1)) continue;
        // selectWinner(best, other): "first.getVillagerXp() > second.getVillagerXp()" - of two as far in it the second
        const u32 loser = Villagers::xp(g, best) > Villagers::xp(g, other) ? other : best;
        if (loser == best) best = other;
        if (Behaviors::brain_at(g, loser, b, d)) ai::erase_memory(*b, *d, mobs::kMemoryJobSite);
    }
    return true;
}
constinit const BehaviorOps kBehaviorOpsPoiCompetitorScan = {.can_start = VillagerMind::compete,
                                                             .state_size = sizeof(CompetitorState)};

// ---------------------------------------------------------------------------- a workplace, on the way to it

// nearbyWantsJobsite: one of the trade that works there, who has none in mind and none of its own - and can get there -, or has
// this very one.
bool VillagerMind::wants_job_site(T& t, u32 other, BlockPos at, u32 type) {
    Game& g = t.g;
    ai::Brain* b = nullptr;
    const ai::BrainDef* d = nullptr;
    if (!Behaviors::brain_at(g, other, b, d) || ai::has_memory(*b, *d, mobs::kMemoryPotentialJobSite)) return false;
    if (!(poi::kHeldJobSite[Villagers::data(g, other).profession] >> type & 1)) return false;
    if (const ai::Memory* const job = ai::memory_of(*b, *d, mobs::kMemoryJobSite)) return block_of(job->v.global) == at;
    // canReachPos: "nearbyVillager.getNavigation().createPath(poiPos, type.validRange())"
    const u32 slot = g.ents_.slot[other];
    T its = g.tick_of(slot, other, *g.mind_of(slot), g.kind_of(slot, other));
    ai::Path* const path = ai::nav_create_path(its.way(), its.goer(), its.env, at, poi::kValidRange[type]);
    const bool reached = path && path->reached;
    drop(its, path);
    return reached;
}

// YieldJobSite.create(speedModifier), its trigger, of a grown one of no trade that has a workplace in mind: the first about it
// that is of the trade and has none is let have it.
bool VillagerMind::yield(T& t, const Row& row, void*) {
    Game& g = t.g;
    if (Behaviors::is_baby(g, t.row) || Villagers::data(g, t.row).profession != profession::kNone) return false;
    const ai::Memory* const potential = memory(t, mobs::kMemoryPotentialJobSite);
    const ai::Memory* const near = memory(t, mobs::kMemoryNearestLivingEntities);
    if (!potential || !near) return false;
    const BlockPos at = block_of(potential->v.global);
    const u32 type = g.poi_.type_at(at);
    if (type == poi::kNoType) return true;
    const ai::EntityList& list = near->v.list;
    for (u32 i = 0; i < list.count; ++i) {
        const u32 other = g.ents_.resolve(list.items[i]);
        if (other == kNone || !is_villager(g, other) || !g.alive(other) || !wants_job_site(t, other, at, type)) continue;
        for (const u32 of : {u32{mobs::kMemoryWalkTarget}, u32{mobs::kMemoryLookTarget}, u32{mobs::kMemoryPotentialJobSite}})
            forget(t, of);
        ai::Brain* b = nullptr;
        const ai::BrainDef* d = nullptr;
        if (Behaviors::brain_at(g, other, b, d) && !ai::has_memory(*b, *d, mobs::kMemoryJobSite)) {
            // setWalkAndLookTargetMemories(nearbyVillager, poiPos, speedModifier, 1)
            const ai::Tracker there = Behaviors::block_tracker(at);
            if (ai::Memory* const look = ai::set_memory(*b, *d, mobs::kMemoryLookTarget)) look->v.tracker = there;
            if (ai::Memory* const walk = ai::set_memory(*b, *d, mobs::kMemoryWalkTarget)) walk->v.walk = {there, row.f[0], 1};
            ai::set_global(*b, *d, mobs::kMemoryPotentialJobSite, {{at.x, at.y, at.z}, g.dimension_});
        }
        break;
    }
    return true;
}
constinit const BehaviorOps kBehaviorOpsYieldJobSite = {.can_start = VillagerMind::yield};

// GoToPotentialJobSite: for a minute at the most, while it is at nothing else than to idle, to work or to play - and what it did
// not get to is given back.
bool VillagerMind::to_potential_can_start(T& t, const Row&, void*) {
    const u8 at = ai::active_non_core(*t.brain);
    return at == ai::kNoActivity || at == mobs::kActivityIdle || at == mobs::kActivityWork || at == mobs::kActivityPlay;
}
bool VillagerMind::to_potential_can_still_use(T& t, const Row&, void*) {
    return ai::has_memory(*t.brain, *t.def, mobs::kMemoryPotentialJobSite);
}
void VillagerMind::to_potential_tick(T& t, const Row& row, void*) {
    if (const ai::Memory* const m = memory(t, mobs::kMemoryPotentialJobSite))
        Behaviors::walk_and_look_at(t, Behaviors::block_tracker(block_of(m->v.global)), row.f[0], 1);
}
void VillagerMind::to_potential_stop(T& t, const Row&, void*) {
    if (const ai::Memory* const m = memory(t, mobs::kMemoryPotentialJobSite)) t.g.release_place(m->v.global, poi::kAllTypes);
    forget(t, mobs::kMemoryPotentialJobSite);
}
constinit const BehaviorOps kBehaviorOpsGoToPotentialJobSite = {.can_start = VillagerMind::to_potential_can_start,
                                                                .can_still_use = VillagerMind::to_potential_can_still_use,
                                                                .tick = VillagerMind::to_potential_tick,
                                                                .stop = VillagerMind::to_potential_stop};

// AssignProfessionFromJobSite.create(), its trigger, within two blocks of the workplace it had in mind: it is its own - and it
// takes the trade that works there, if it has none.
bool VillagerMind::assign(T& t, const Row&, void*) {
    Game& g = t.g;
    const ai::Memory* const m = memory(t, mobs::kMemoryPotentialJobSite);
    if (!m) return false;
    const ai::Place place = m->v.global;
    if (!Behaviors::near_center(block_of(place), t, 2.0)) return false;
    forget(t, mobs::kMemoryPotentialJobSite);
    ai::set_global(*t.brain, *t.def, mobs::kMemoryJobSite, place);
    ++g.jobs_given_;
    g.entity_event(t.row, kHappyVillager);
    if (Villagers::data(g, t.row).profession != profession::kNone) return true;
    const u32 type = place.dimension == g.dimension_ ? g.poi_.type_at(block_of(place)) : poi::kNoType;
    if (type == poi::kNoType) return true;
    for (u32 p = 0; p < std::size(poi::kHeldJobSite); ++p) {  // "VILLAGER_PROFESSION.listElements().filter(..).findFirst()"
        if (!(poi::kHeldJobSite[p] >> type & 1)) continue;
        Villagers::set_profession(g, t.row, p);
        Villagers::refresh_brain(g, t.row);
        break;
    }
    return true;
}
constinit const BehaviorOps kBehaviorOpsAssignProfessionFromJobSite = {.can_start = VillagerMind::assign};

// ResetProfession.create(), its trigger, of one that has no workplace: the trade of who never sold anything is no more.
bool VillagerMind::reset(T& t, const Row&, void*) {
    const VillagerData data = Villagers::data(t.g, t.row);
    if (data.profession == profession::kNone || data.profession == profession::kNitwit) return false;
    if (Villagers::xp(t.g, t.row) != 0 || data.level > 1) return false;
    Villagers::set_profession(t.g, t.row, profession::kNone);
    Villagers::refresh_brain(t.g, t.row);
    return true;
}
constinit const BehaviorOps kBehaviorOpsResetProfession = {.can_start = VillagerMind::reset};

// ---------------------------------------------------------------------------- its way to them

// SetWalkTargetFromBlockMemory.create(memoryType, speedModifier, closeEnoughDist, tooFarDistance, tooLongUnreachableDuration),
// its trigger: it walks there; from far off some way towards it. A place in another dimension, one it could not get to for so
// long, or so far off that no way towards it is found in a thousand draws, it gives up.
bool VillagerMind::walk_to_block(T& t, const Row& row, void*) {
    Game& g = t.g;
    const ai::Memory* const m = memory(t, row.memory);
    if (!m) return false;
    const ai::Place place = m->v.global;
    const i64 now = t.env.game_time;
    const auto give_up = [&] {
        Villagers::release_poi(g, t.row, row.memory);
        forget(t, row.memory);
        ai::set_time(*t.brain, *t.def, mobs::kMemoryCantReachWalkTargetSince, now);
        return true;
    };
    const ai::Memory* const since = memory(t, mobs::kMemoryCantReachWalkTargetSince);
    if (place.dimension != g.dimension_ || (since && java_sub(now, since->v.time) > row.n[2])) return give_up();
    const BlockPos to = block_of(place), me = feet(t);
    const i32 off = manhattan(to, me);
    if (off > row.n[1]) {
        const double towards[3] = {static_cast<double>(to.x) + 0.5, static_cast<double>(to.y), static_cast<double>(to.z) + 0.5};
        const ai::PosAsk ask = Goals::pos_ask(t);
        BlockPos there{};
        bool found = false;
        u32 tries = 0;
        do {  // "while (towardsTargetPos == null || containing(towardsTargetPos).distManhattan(blockPosition()) >
              // tooFarDistance)"
            double pos[3];
            found = ai::default_random_pos_towards(ask, 15, 7, towards, kHalfPi, pos);
            if (found) there = {floor_int(pos[0]), floor_int(pos[1]), floor_int(pos[2])};
            if (++tries == 1000) return give_up();
        } while (!found || manhattan(there, me) > row.n[1]);
        walk_to(t, there, row.f[0], row.n[0]);
    } else if (off > row.n[0]) {
        walk_to(t, to, row.f[0], row.n[0]);
    }
    return true;
}
constinit const BehaviorOps kBehaviorOpsSetWalkTargetFromBlockMemory = {.can_start = VillagerMind::walk_to_block};

// GoToClosestVillage.create(speedModifier, closeEnoughDistance), its trigger, of one that is in none: of five places that are
// drawn the first that is nearer to one - or, failing that, the last that is no farther.
bool VillagerMind::to_village(T& t, const Row& row, void*) {
    Game& g = t.g;
    const BlockPos me = feet(t);
    if (g.is_village(me)) return false;
    const i32 here = g.sections_to_village(me);
    ai::PosAsk ask = Goals::pos_ask(t);
    ask.ctx = &g;  // "p -> (double) -poiManager.sectionsToVillage(SectionPos.of(p))"
    ask.value = [](void* game, BlockPos at) { return static_cast<float>(-static_cast<Game*>(game)->sections_to_village(at)); };
    BlockPos to{};
    bool any = false;
    for (u32 i = 0; i < 5; ++i) {
        double pos[3];
        if (!ai::land_random_pos(ask, 15, 7, pos)) continue;
        const BlockPos at{floor_int(pos[0]), floor_int(pos[1]), floor_int(pos[2])};
        const i32 there = g.sections_to_village(at);
        if (there <= here) to = at, any = true;
        if (there < here) break;
    }
    if (any) walk_to(t, to, row.f[0], row.n[0]);
    return true;
}
constinit const BehaviorOps kBehaviorOpsGoToClosestVillage = {.can_start = VillagerMind::to_village};

// VillageBoundRandomStroll.create(speedModifier, maxXyDist, maxYDist), its trigger: somewhere about it - and out of a village
// towards one, if a section within two of its own is nearer to it.
bool VillagerMind::stroll(T& t, const Row& row, void*) {
    Game& g = t.g;
    const BlockPos me = feet(t);
    const poi::SectionPos section = poi::section_of(me);
    // BehaviorUtils.findSectionClosestToVillage(level, sectionPos, 2): its own where none is nearer
    const poi::SectionPos nearest = g.is_village(me) ? section : g.poi_.closest_to_village(section, 2);
    const ai::PosAsk ask = Goals::pos_ask(t);
    double pos[3];
    bool found;
    if (nearest == section) {
        found = ai::land_random_pos(ask, row.n[0], row.n[1], pos);
    } else {
        const BlockPos middle = poi::center_of(nearest);
        const double towards[3] = {static_cast<double>(middle.x) + 0.5, static_cast<double>(middle.y),
                                   static_cast<double>(middle.z) + 0.5};
        found = ai::default_random_pos_towards(ask, row.n[0], row.n[1], towards, kHalfPi, pos);
    }
    if (found)
        walk_to(t, {floor_int(pos[0]), floor_int(pos[1]), floor_int(pos[2])}, row.f[0], 0);
    else
        forget(t, mobs::kMemoryWalkTarget);  // setOrErase
    return true;
}
constinit const BehaviorOps kBehaviorOpsVillageBoundRandomStroll = {.can_start = VillagerMind::stroll};

}  // namespace server
