// SPDX-License-Identifier: GPL-3.0-or-later
// The bee (net.minecraft.world.entity.animal.bee.Bee and its inner classes, 26.3): it goes from flower to flower, takes its
// nectar home, grows what it flies over on the way, and stings once who hurts it, one of its kind near it, or its hive. Its rows
// are tools/mcgen/mobs/bee.py's; its hive - how it goes in, what it is there, how it comes out and whom it is angry at then - is
// server/blocks/hives.cpp. Its functions here are named for the methods they follow:
//   BeeAttackGoal - a MeleeAttackGoal of one that is angry and has its sting still
//   BeeEnterHiveGoal, BeeLocateHiveGoal, BeeGoToHiveGoal, ValidateHiveGoal - its hive: in, which one, the way there, is it there
//   BeePollinateGoal, BeeGoToKnownFlowerGoal, ValidateFlowerGoal - its flower: likewise
//   BeeGrowCropGoal, BeeWanderGoal
//   BeeHurtByOtherGoal, BeeBecomeAngryTargetGoal - whom it is after: goals_target.cpp's, while it is angry
//   BeeLookControl, the navigation of its own (that it holds still over a flower: ai::Nav::held), customServerAiStep, aiStep,
//   doHurtTarget, hurtServer, mobInteract, registerDebugValues, its tag
// A goal of BaseBeeGoal is "canBeeUse() && !isAngry()", in that order: what canBeeUse does on its way - a draw, a flower it
// remembers, a hive it forgets - is done by one that is angry too.
//
// What is NOT here:
//   * its hive or its flower in a chunk that is not loaded: vanilla loads the chunk to look. Here such a hive counts as one
//     that is there, with no fire about it (Hives: kUnknown), so that a bee at the edge of what is loaded does not forget it;
//   * all the flowers it cannot get to, in one look: of those it has not tried kMostSearches are tried, and the others with its
//     next looks, one to three seconds apart. Until one of them has come through nothing is tried a second time, though its
//     thirty seconds be over (nearby_flower);
//   * how far it is rolled, the nectar that drips from it (updateRollAmount, tick: its client's; the draws of the drops are
//     not made).
#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

#include "server/mobs/behaviors.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/mobs/goals.hpp"

#include "ai/control.hpp"
#include "ai/random_pos.hpp"
#include "server/blocks/block_entity.hpp"
#include "server/save/tag_values.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_EFFECTS_HPP
#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockState;
namespace attr = entity::attr;
namespace bee = proto::gen::mobs::bee;
namespace block_kind = proto::gen::block_kind;
namespace dmg = proto::gen::damage;
namespace ed = proto::gen::entity_data;
namespace fx = proto::gen::effect;

namespace {

constexpr u32 kNone = entity::kNone;

constexpr double kTooFar = 48.0;             // TOO_FAR_DISTANCE: of its hive, and of its flower
constexpr double kHiveCloseEnough = 2.0;     // HIVE_CLOSE_ENOUGH_DISTANCE
constexpr double kPathfindClose = 16.0;      // PATHFIND_TO_HIVE_WHEN_CLOSER_THAN
constexpr i32 kHiveSearch = 20;              // HIVE_SEARCH_DISTANCE
constexpr i32 kMostCrops = 10;               // MAX_CROPS_GROWABLE
constexpr i32 kTiredOfLooking = 3600;        // TICKS_WITHOUT_NECTAR_BEFORE_GOING_HOME
constexpr i32 kToKnownFlower = 600;          // TICKS_BEFORE_GOING_TO_KNOWN_FLOWER: likewise without nectar
constexpr i32 kLocatesAgain = 200;           // COOLDOWN_BEFORE_LOCATING_NEW_HIVE, _NEW_FLOWER
constexpr i32 kStingDeath = 1200;            // STING_DEATH_COUNTDOWN
constexpr i32 kDrowns = 20;                  // customServerAiStep: "underWaterTicks > 20"
constexpr i32 kTravels = 2400;               // MAX_TRAVELLING_TICKS
constexpr i32 kStuckTicks = 60;              // TICKS_BEFORE_HIVE_DROP
constexpr usize kMostBlacklisted = 3;        // MAX_BLACKLISTED_TARGETS
constexpr i32 kPollinates = 400;             // MIN_POLLINATION_TICKS
constexpr i32 kMostPollinating = 600;        // MAX_POLLINATING_TICKS
constexpr i32 kFlowerReach = 5;              // FLOWER_SEARCH_RADIUS
constexpr i64 kUnreachableFor = 600;         // findNearbyFlower: "getGameTime() + 600L"
constexpr float kHoverOffset = 0.33333334f;  // HOVER_POS_OFFSET
// The flowers that one look tries to find a way to at the most. Vanilla tries every one of the 1331 cells about it that is a
// flower and that it has not tried for thirty seconds, in one tick: for a bee shut in beside a cherry tree that is hundreds of
// searches, none of which arrives.
constexpr u32 kMostSearches = 16;

ALWAYS_INLINE BlockPos block_at(const ai::Self& self) { return {floor_int(self.x), floor_int(self.y), floor_int(self.z)}; }
// Bee.closerThan(targetPos, distance): "targetPos.closerThan(blockPosition(), distance)" - Vec3i.distSqr, of the two corners.
bool closer(const ai::Self& self, BlockPos to, double than) {
    const BlockPos from = block_at(self);
    const double dx = static_cast<double>(to.x) - static_cast<double>(from.x),
                 dy = static_cast<double>(to.y) - static_cast<double>(from.y);
    const double dz = static_cast<double>(to.z) - static_cast<double>(from.z);
    return dx * dx + dy * dy + dz * dz < than * than;
}
constexpr bool same(BlockPos a, BlockPos b) { return a.x == b.x && a.y == b.y && a.z == b.z; }

constexpr auto kAttractiveBits = [] {
    constexpr usize kMost = *std::max_element(std::begin(bee::kAttractive), std::end(bee::kAttractive));
    std::array<u64, kMost / 64 + 1> bits{};
    for (const unsigned short block : bee::kAttractive) bits[block / 64] |= u64{1} << (block % 64);
    return bits;
}();
// Bee.attractsBees: #bee_attractive, dry, and of a sunflower the upper half.
bool attracts(BlockState s) {
    const u32 block = world::block_of(s);
    if (LIKELY(block / 64 >= kAttractiveBits.size() || !(kAttractiveBits[block / 64] >> (block % 64) & 1))) return false;
    return s != bee::kSunflowerLower && !world::holds_water(s);  // ("getValueOrElse(WATERLOGGED, false)")
}
// LevelChunkSection.maybeHas: whether a section's palette has one.
bool may_attract(const world::Section& s) {
    if (s.bits == 0) return attracts(s.single);
    if (s.bits > world::Section::kMaxPaletteBits) return true;
    return std::any_of(s.palette, s.palette + s.palette_len, attracts);
}

// LevelReader.findBlocksInBoxByManhattanDistance(origin, 5).filterState(Bee::attractsBees).findFirst(take): of the 11 x 11 x 11
// cells about it those that are flowers, nearest first, as BlockPos.withinBoxByManhattanDistance walks them - of those as near
// from the lowest x up, then from the lowest y, the one on the side of greater z before its mirror -, until one is taken.
template <class Take>
void flowers_about(const world::Dimension& blocks, BlockPos origin, Take&& take) {
    constexpr i32 kReach = kFlowerReach;
    const i32 cx = (origin.x - kReach) >> 4, cz = (origin.z - kReach) >> 4, cy = (origin.y - kReach) >> 4;
    const world::Section* may[8] = {};  // (the sections the box touches: two each way at the most)
    bool any = false;
    for (i32 i = 0; i < 4; ++i) {
        const world::Chunk* c = blocks.find(cx + (i & 1), cz + (i >> 1));
        if (!c) continue;
        for (i32 k = 0; k < 2; ++k) {
            const u32 si = static_cast<u32>(cy + k - (blocks.min_y() >> 4));
            if (si < blocks.sections() && may_attract(c->sections[si])) may[i | k << 2] = &c->sections[si], any = true;
        }
    }
    if (LIKELY(!any)) return;
    for (i32 depth = 0; depth <= 3 * kReach; ++depth) {
        const i32 max_x = std::min(kReach, depth);
        for (i32 x = -max_x; x <= max_x; ++x) {
            const i32 max_y = std::min(kReach, depth - std::abs(x));
            for (i32 y = -max_y; y <= max_y; ++y) {
                const i32 z = depth - std::abs(x) - std::abs(y);
                if (z > kReach) continue;
                for (const i32 zz : {z, -z}) {
                    const BlockPos p{origin.x + x, origin.y + y, origin.z + zz};
                    const world::Section* s = may[((p.x >> 4) - cx) | ((p.z >> 4) - cz) << 1 | ((p.y >> 4) - cy) << 2];
                    if (s &&
                        attracts(s->get(static_cast<u32>(p.x & 15), static_cast<u32>(p.y & 15), static_cast<u32>(p.z & 15))) &&
                        take(p))
                        return;
                    if (z == 0) break;  // (its mirror is itself)
                }
            }
        }
    }
}

// The goals' fields that nobody else reads.
struct PollinateState {
    double hover[3];  // hoverPos, where there is one: kept from one flower to the next
    i32 successful;   // successfulPollinatingTicks
    i32 last_sound;   // lastSoundPlayedTick
    i32 ticks;        // pollinatingTicks
    bool hovers;
};
struct ToHiveState {
    u64 last_path;  // lastPath: a hash of its nodes (Path.sameAs asks no more); 0: null
    i32 stuck;      // ticksStuck
};

u64 nodes_hash(const ai::Path& path) {
    u64 hash = 0xcbf29ce484222325ull;  // (FNV-1a, a coordinate at a time)
    for (u32 i = 0; i < path.count; ++i)
        for (const i32 at : {path.nodes()[i].x, path.nodes()[i].y, path.nodes()[i].z})
            hash = (hash ^ static_cast<u32>(at)) * 0x100000001b3ull;
    return hash | 1;
}

}  // namespace

struct Bee;
template <>
struct ClassCode<Bee> {
    using T = Game::MobTick;
    using Row = mobs::GoalRow;
    static BeeOwn& own_of(ai::Mind& m) { return own<BeeOwn>(m, mobs::kClassBee); }
    static const BeeOwn& own_of(const ai::Mind& m) { return own<BeeOwn>(m, mobs::kClassBee); }
    static BeeOwn& own_of(T& t) { return own_of(t.mind); }

    // ---- what it is
    static bool shows(const Game& g, u32 row, u32 flag) { return g.ents_.shown_flag(row, ed::bee::kFlags, flag); }
    static bool angry(const T& t) { return t.g.angry(own_of(static_cast<const ai::Mind&>(t.mind)).anger); }
    static bool has_nectar(const T& t) { return shows(t.g, t.row, kBeeHasNectar); }
    static bool has_stung(const T& t) { return shows(t.g, t.row, kBeeHasStung); }
    // setHasNectar(true): "resetTicksWithoutNectarSinceExitingHive()", too
    static void set_nectar(Game& g, u32 row, BeeOwn& o, bool on) {
        if (on) o.without_nectar = 0;
        g.ents_.set_shown_flag(row, ed::bee::kFlags, kBeeHasNectar, on);
    }
    static void set_pollinating(ai::Mind& m, bool on) { own_of(m).pollinating = m.nav.held = on; }
    // Mth.nextInt(random, least, most)
    static i32 between(Game& g, i32 least, i32 most) {
        return least + static_cast<i32>(g.random_int(static_cast<u32>(most - least + 1)));
    }
    static void drop_hive(BeeOwn& o) { o.has_hive = false, o.next_hive_search = kLocatesAgain; }
    static void drop_flower(Game& g, BeeOwn& o) { o.has_flower = false, o.next_flower_search = between(g, 20, 60); }
    static bool too_far(const T& t, BlockPos pos) { return !closer(t.self, pos, kTooFar); }

    // getBeehiveBlockEntity: that of its hive, if it has one and is not too far from it. (kUnknown: its chunk is not here.)
    enum Hives : u8 { kNoHive, kUnknown, kThere };
    static Hives hive_of(Game& g, const ai::Self& self, const BeeOwn& o) {
        if (!o.has_hive || !closer(self, o.hive, kTooFar)) return kNoHive;
        if (UNLIKELY(!g.world_.find(o.hive.x >> 4, o.hive.z >> 4))) return kUnknown;
        return g.hive_at(o.hive) ? kThere : kNoHive;
    }
    static bool hive_valid(T& t) { return hive_of(t.g, t.self, own_of(t)) != kNoHive; }  // isHiveValid

    // wantsToEnterHive (isTiredOfLookingForNectar, isHiveNearFire)
    static bool wants_to_enter(T& t) {
        const BeeOwn& o = own_of(t);
        if (o.stay_out > 0 || o.pollinating || has_stung(t) || t.g.target_of(t.row, t.mind) != kNone) return false;
        if (!has_nectar(t) && o.without_nectar <= kTiredOfLooking && !t.g.bees_stay_in()) return false;
        return hive_of(t.g, t.self, o) != kThere || !t.g.hive_near_fire(o.hive);
    }

    // pathfindRandomlyTowards(targetPos): a place in the air, towards it. (Of what is no further than 48: no number wraps.)
    static void path_towards(T& t, BlockPos to) {
        const BlockPos from = block_at(t.self);
        const i32 up = to.y - from.y;
        const i32 dist = std::abs(to.x - from.x) + std::abs(to.y - from.y) + std::abs(to.z - from.z);
        const double towards[3] = {to.x + 0.5, static_cast<double>(to.y), to.z + 0.5};
        double at[3];
        if (!ai::air_random_pos_towards(Goals::pos_ask(t), dist < 15 ? dist / 2 : 6, dist < 15 ? dist / 2 : 8,
                                        up > 2    ? 4
                                        : up < -2 ? -4
                                                  : 0,
                                        towards, 0.3141592741012573, at))
            return;
        t.mind.nav.visited_multiplier = 0.5f;
        ai::nav_move_to(t.mind, t.self, t.env, at[0], at[1], at[2], 1, 1.0);
    }

    // ---- BaseBeeGoal
    template <bool (*kUse)(T&, const Row&, void*)>
    static bool calm(T& t, const Row& row, void* state) {
        return kUse(t, row, state) && !angry(t);
    }
    static bool never(T&, const Row&, void*) { return false; }

    // ---- BeeAttackGoal
    static bool attack_can_use(T& t, const Row& row, void* state) {
        if (!Goals::melee_can_use(t, row, state)) return false;
        return LIKELY(angry(t) && !has_stung(t)) || Goals::melee_not_used(t, state);
    }
    static bool attack_can_continue(T& t, const Row& row, void* state) {
        return Goals::melee_can_continue(t, row, state) && angry(t) && !has_stung(t);
    }

    // ---- BeeEnterHiveGoal
    static bool enter_hive_can_use(T& t, const Row&, void*) {
        BeeOwn& o = own_of(t);
        if (!o.has_hive) return false;
        // "hivePos.closerToCenterThan(position(), 2.0)" (behind wantsToEnterHive in the jar: neither changes anything)
        const double dx = o.hive.x + 0.5 - t.self.x, dy = o.hive.y + 0.5 - t.self.y, dz = o.hive.z + 0.5 - t.self.z;
        if (dx * dx + dy * dy + dz * dz >= kHiveCloseEnough * kHiveCloseEnough || !wants_to_enter(t)) return false;
        const Hive* h = t.g.hive_at(o.hive);
        if (!h) return false;
        if (h->bees.size() != 3) return true;  // isFull: "stored.size() == 3"
        o.has_hive = false;
        return false;
    }
    static void enter_hive_start(T& t, const Row&, void*) {
        t.g.enter_hive(t.slot, own_of(t).hive);
        t.row = t.g.ents_.by_slot(t.slot);  // (a lead that dropped is an entity: rows move)
    }

    // ---- ValidateHiveGoal, ValidateFlowerGoal
    static bool validate_hive_can_use(T& t, const Row&, void*) {
        const BeeOwn& o = own_of(t);
        return t.env.game_time > o.hive_validated + o.validate_hive_every;
    }
    // Level.isLoaded(pos): of a height outside the world - a tag may say any - it is not, wherever that is: nothing is dropped.
    static bool is_loaded(const T& t, BlockPos pos) {
        const world::Dimension& w = t.g.world_;
        const i64 up = static_cast<i64>(pos.y) - w.min_y();
        return up >= 0 && up < static_cast<i64>(w.sections()) * 16 && w.find(pos.x >> 4, pos.z >> 4) != nullptr;
    }
    static void validate_hive_start(T& t, const Row&, void*) {
        BeeOwn& o = own_of(t);
        if (o.has_hive && is_loaded(t, o.hive) && !hive_valid(t)) drop_hive(o);
        o.hive_validated = t.env.game_time;
    }
    static bool validate_flower_can_use(T& t, const Row&, void*) {
        const BeeOwn& o = own_of(t);
        return t.env.game_time > o.flower_validated + o.validate_flower_every;
    }
    static void validate_flower_start(T& t, const Row&, void*) {
        BeeOwn& o = own_of(t);
        if (o.has_flower && is_loaded(t, o.flower) && !attracts(t.g.world_.block(o.flower.x, o.flower.y, o.flower.z)))
            drop_flower(t.g, o);
        o.flower_validated = t.env.game_time;
    }

    // ---- BeeLocateHiveGoal
    static bool locate_hive_can_use(T& t, const Row&, void*) {
        const BeeOwn& o = own_of(t);
        return o.next_hive_search == 0 && !o.has_hive && wants_to_enter(t);
    }
    // The nearest hive with room in it that it has not given up on - or, if it has on all, the nearest.
    static void locate_hive_start(T& t, const Row&, void*) {
        BeeOwn& o = own_of(t);
        o.next_hive_search = kLocatesAgain;
        std::vector<world::poi::Record> hives;
        t.g.poi_.find_all_closest_first(world::poi::tag::kBeeHome, block_at(t.self), kHiveSearch, world::poi::Occupancy::kAny,
                                        hives, [&](BlockPos pos) {  // doesHiveHaveSpace
                                            const Hive* h = t.g.hive_at(pos);
                                            return h && h->bees.size() != 3;
                                        });
        if (hives.empty()) return;
        const auto given_up = [&](BlockPos pos) {
            return std::any_of(o.blacklist, o.blacklist + o.blacklisted, [&](BlockPos b) { return same(b, pos); });
        };
        const auto to = std::find_if(hives.begin(), hives.end(), [&](const auto& r) { return !given_up(r.pos); });
        if (to == hives.end()) o.blacklisted = 0;
        o.has_hive = true, o.hive = (to == hives.end() ? hives.front() : *to).pos;
    }

    // ---- BeeGoToHiveGoal
    static bool go_to_hive_can_use(T& t, const Row&, void*) {
        const BeeOwn& o = own_of(t);
        if (!o.has_hive || too_far(t, o.hive) || t.self.home_radius != -1 || !wants_to_enter(t)) return false;  // (hasHome)
        // hasReachedTarget
        if (closer(t.self, o.hive, kHiveCloseEnough)) return false;
        if (const ai::Path* p = t.mind.nav.path; p && same(p->target, o.hive) && p->reached && p->done()) return false;
        // "level().getBlockState(hivePos).is(BlockTags.BEEHIVES)"
        return UNLIKELY(!t.g.world_.find(o.hive.x >> 4, o.hive.z >> 4)) ||
               world::block_info_of(t.g.world_.block(o.hive.x, o.hive.y, o.hive.z)).kind == block_kind::kBeehive;
    }
    static void go_to_hive_start(T& t, const Row&, void* state) {
        own_of(t).to_hive_ticks = 0, static_cast<ToHiveState*>(state)->stuck = 0;
    }
    static void go_to_hive_stop(T& t, const Row& row, void* state) {
        go_to_hive_start(t, row, state);
        ai::nav_stop(t.mind.nav, t.env.pool);
        t.mind.nav.visited_multiplier = 1.0f;  // resetMaxVisitedNodesMultiplier
    }
    static void drop_and_blacklist(BeeOwn& o) {
        if (o.has_hive) {
            if (o.blacklisted == kMostBlacklisted)
                std::copy(o.blacklist + 1, o.blacklist + kMostBlacklisted, o.blacklist), --o.blacklisted;
            o.blacklist[o.blacklisted++] = o.hive;
        }
        drop_hive(o);
    }
    static void go_to_hive_tick(T& t, const Row&, void* state) {
        BeeOwn& o = own_of(t);
        ToHiveState& s = *static_cast<ToHiveState*>(state);
        ai::Nav& nav = t.mind.nav;
        if (!o.has_hive) return;
        if (++o.to_hive_ticks > ai::reduced_tick_delay(kTravels)) return drop_and_blacklist(o);
        if (!nav.done()) return;
        if (!closer(t.self, o.hive, kPathfindClose)) {
            if (too_far(t, o.hive)) return drop_hive(o);
            return path_towards(t, o.hive);
        }
        // pathfindDirectlyTowards
        nav.visited_multiplier = 10.0f;
        ai::nav_move_to(t.mind, t.self, t.env, o.hive.x, o.hive.y, o.hive.z, closer(t.self, o.hive, 3.0) ? 1 : 2, 1.0);
        if (!nav.path || !nav.path->reached) return drop_and_blacklist(o);
        const u64 path = nodes_hash(*nav.path);
        if (path != s.last_path) {
            s.last_path = path;
        } else if (++s.stuck > kStuckTicks) {
            drop_hive(o);
            s.stuck = 0;
        }
    }

    // ---- BeeGoToKnownFlowerGoal
    static bool go_to_flower_can_use(T& t, const Row&, void*) {
        const BeeOwn& o = own_of(t);
        return o.has_flower && t.self.home_radius == -1 && o.without_nectar > kToKnownFlower && !closer(t.self, o.flower, 2.0);
    }
    static void go_to_flower_start(T& t, const Row&, void*) { own_of(t).to_flower_ticks = 0; }
    static void go_to_flower_stop(T& t, const Row&, void*) {
        own_of(t).to_flower_ticks = 0;
        ai::nav_stop(t.mind.nav, t.env.pool);
        t.mind.nav.visited_multiplier = 1.0f;
    }
    static void go_to_flower_tick(T& t, const Row&, void*) {
        BeeOwn& o = own_of(t);
        if (!o.has_flower) return;
        if (++o.to_flower_ticks > ai::reduced_tick_delay(kTravels)) return drop_flower(t.g, o);
        if (!t.mind.nav.done()) return;
        if (too_far(t, o.flower)) return drop_flower(t.g, o);
        path_towards(t, o.flower);
    }

    // ---- BeeGrowCropGoal
    static bool grow_can_use(T& t, const Row&, void*) {
        if (own_of(t).crops_grown >= kMostCrops) return false;
        if (t.next_float() < 0.3f) return false;
        return has_nectar(t) && hive_valid(t);
    }
    // What is under it, and what is under that, is a stage older: a crop, a stem, a bush of sweet berries - and cave vines have
    // berries (CaveVinesBlock.performBonemeal).
    static void grow_tick(T& t, const Row&, void*) {
        Game& g = t.g;
        if (t.next_int(static_cast<u32>(ai::reduced_tick_delay(30))) != 0) return;
        for (i32 i = 1; i <= 2; ++i) {
            BlockPos below = block_at(t.self);
            below.y -= i;
            const BlockState state = g.world_.block(below.x, below.y, below.z);
            const u32 block = world::block_of(state);
            if (std::find(std::begin(bee::kGrowables), std::end(bee::kGrowables), block) == std::end(bee::kGrowables)) continue;
            const world::BlockInfo& info = world::block_info_of(state);
            const u32 age = state - info.first_state;
            BlockState grown = state;
            bool grew = false;
            switch (info.kind) {
                case block_kind::kCrop:  // CropBlock.getStateForAge (`alt`: server/blocks/crops.cpp)
                    if (grew = age < (info.alt[1] & 0xFFu); grew)
                        grown = age + 1 < info.state_count ? static_cast<BlockState>(state + 1)
                                                           : static_cast<BlockState>(info.alt[2]);
                    break;
                case block_kind::kStem:
                    if (grew = age < 7; grew) grown = static_cast<BlockState>(state + 1);
                    break;
                case block_kind::kBerryBush:
                    if (grew = age < 3; grew) grown = static_cast<BlockState>(state + 1);
                    break;
                case block_kind::kGrowHead:
                case block_kind::kGrowBody:
                    grew =
                        g.meal_growing(state, info, below);  // (it is set by this: "growState = level().getBlockState(belowPos)")
                    grown = g.world_.block(below.x, below.y, below.z);
                    break;
                default: break;
            }
            if (!grew) continue;
            g.level_event(kBeeGrowth, below, 15);
            g.set_block(below, grown);  // setBlockAndUpdate
            ++own_of(t).crops_grown;
        }
        t.row = g.ents_.by_slot(t.slot);  // (what a block's change breaks drops)
    }
    static constexpr u32 kBeeGrowth = 2011;  // LevelEvent.PARTICLES_BEE_GROWTH

    // ---- BeeWanderGoal
    static bool wander_can_use(T& t, const Row&, void*) { return t.mind.nav.done() && t.next_int(10) == 0; }
    static bool wander_can_continue(T& t, const Row&, void*) { return !t.mind.nav.done(); }
    // Ahead - or back to its hive, once it is further from it than half of what is too far (getWanderThreshold).
    static void wander_start(T& t, const Row&, void*) {
        const BeeOwn& o = own_of(t);
        double way[3];
        if (hive_valid(t) && !closer(t.self, o.hive, kTooFar - 24.0)) {
            way[0] = o.hive.x + 0.5 - t.self.x, way[1] = o.hive.y + 0.5 - t.self.y, way[2] = o.hive.z + 0.5 - t.self.z;
            const double length = std::sqrt(way[0] * way[0] + way[1] * way[1] + way[2] * way[2]);  // Vec3.normalize
            for (double& w : way) w = length < 9.999999747378752e-6 ? 0.0 : w / length;
        } else {
            Goals::looks_along(t.self, way);
        }
        const ai::PosAsk ask = Goals::pos_ask(t);
        double to[3];
        if (!ai::hover_random_pos(ask, 8, 7, way[0], way[2], 1.5707964f, 3, 1, to) &&
            !ai::air_and_water_random_pos(ask, 8, 4, -2, way[0], way[2], 1.5707963705062866, to))
            return;
        ai::nav_move_to(t.mind, t.self, t.env, to[0], to[1], to[2], 1, 1.0);
    }

    // ---- BeePollinateGoal

    // findNearbyFlower: the nearest it finds a way to; what it finds none to is not tried again for six hundred ticks.
    static bool nearby_flower(T& t, BlockPos& found) {
        Game& g = t.g;
        BeeOwn& o = own_of(t);
        const i64 time = t.env.game_time;
        std::vector<Game::FarFlower>& next = g.far_flowers_next_;  // (tempCache)
        next.clear();
        const std::vector<Game::FarFlower> none;
        const std::vector<Game::FarFlower>& known = o.far_flowers != 0 ? g.far_flowers_[o.far_flowers - 1] : none;
        u32 searches = 0;
        bool some = false, cut = false;
        flowers_about(g.world_, block_at(t.self), [&](BlockPos p) {
            const i64 at = static_cast<i64>(pack_block_pos(p.x, p.y, p.z));  // BlockPos.asLong
            for (const Game::FarFlower& f : known) {
                if (f.at != at) continue;
                if (time >= f.until && !o.look_cut) break;
                next.push_back(f);
                return false;
            }
            if (searches++ == kMostSearches) return cut = true;
            ai::Path* const path = ai::nav_create_path(t.mind, t.self, t.env, p, 1);
            const bool reaches = path && path->reached;
            if (path != t.mind.nav.path) t.env.pool.drop(path);
            if (reaches) {
                found = p;
                return some = true;
            }
            next.push_back({at, time + kUnreachableFor});
            return false;
        });
        // (A look that was cut short has not come to all it knows: those are kept. And none is tried anew until a look has come
        // through, however long that takes: the nearest would be tried again before the furthest were tried at all. What is out
        // of its reach by now and has run out goes all the same: no more is kept than a look can see and thirty seconds bring.)
        const bool was_cut = std::exchange(o.look_cut, cut);
        if (UNLIKELY(cut)) {
            const BlockPos from = block_at(t.self);
            const auto about = [&](const Game::FarFlower& f) {
                const BlockPos p = unpack_block_pos(static_cast<u64>(f.at));
                return std::abs(p.x - from.x) <= kFlowerReach && std::abs(p.y - from.y) <= kFlowerReach &&
                       std::abs(p.z - from.z) <= kFlowerReach;
            };
            const usize seen = next.size();
            for (const Game::FarFlower& f : known)
                if ((time < f.until || (was_cut && about(f))) &&
                    std::none_of(next.begin(), next.begin() + static_cast<std::ptrdiff_t>(seen),
                                 [&](const Game::FarFlower& n) { return n.at == f.at; }))
                    next.push_back(f);
        }
        if (o.far_flowers == 0 && !next.empty()) {
            if (g.far_flowers_free_.empty()) {
                g.far_flowers_.emplace_back();
                o.far_flowers = static_cast<u32>(g.far_flowers_.size());
            } else {
                o.far_flowers = g.far_flowers_free_.back() + 1;
                g.far_flowers_free_.pop_back();
            }
        }
        if (o.far_flowers != 0) std::swap(g.far_flowers_[o.far_flowers - 1], next);
        return some;
    }
    static bool pollinate_can_use(T& t, const Row&, void*) {
        BeeOwn& o = own_of(t);
        if (o.next_flower_search > 0 || has_nectar(t) || t.g.raining()) return false;
        if (BlockPos flower; nearby_flower(t, flower)) {
            o.has_flower = true, o.flower = flower;
            ai::nav_move_to(t.mind, t.self, t.env, flower.x + 0.5, flower.y + 0.5, flower.z + 0.5, 1, 1.2000000476837158);
            return true;
        }
        o.next_flower_search = between(t.g, 20, 60);
        return false;
    }
    static bool pollinate_can_continue(T& t, const Row&, void* state) {
        const BeeOwn& o = own_of(t);
        if (!o.pollinating || !o.has_flower || t.g.raining()) return false;
        return static_cast<const PollinateState*>(state)->successful <= kPollinates || t.next_float() < 0.2f;
    }
    static void pollinate_start(T& t, const Row&, void* state) {
        PollinateState& s = *static_cast<PollinateState*>(state);
        s.successful = s.ticks = s.last_sound = 0;
        set_pollinating(t.mind, true);
        own_of(t).without_nectar = 0;
    }
    static void pollinate_stop(T& t, const Row&, void* state) {
        BeeOwn& o = own_of(t);
        if (static_cast<const PollinateState*>(state)->successful > kPollinates) set_nectar(t.g, t.row, o, true);
        set_pollinating(t.mind, false);
        ai::nav_stop(t.mind.nav, t.env.pool);
        o.next_flower_search = kLocatesAgain;
    }
    // It goes to the flower, and hovers over it: here a while, there a while.
    static void pollinate_tick(T& t, const Row&, void* state) {
        BeeOwn& o = own_of(t);
        PollinateState& s = *static_cast<PollinateState*>(state);
        if (!o.has_flower) return;
        if (++s.ticks > kMostPollinating) {
            drop_flower(t.g, o);
            set_pollinating(t.mind, false);
            o.next_flower_search = kLocatesAgain;
            return;
        }
        const auto hover = [&] {  // setWantedPos
            ai::set_wanted_position(t.way(), s.hover[0], s.hover[1], s.hover[2], 0.3499999940395355);
        };
        const auto from = [&](const double at[3]) {
            const double dx = at[0] - t.self.x, dy = at[1] - t.self.y, dz = at[2] - t.self.z;
            return std::sqrt(dx * dx + dy * dy + dz * dz);
        };
        const double flower[3] = {o.flower.x + 0.5, static_cast<double>(o.flower.y) + 0.6000000238418579, o.flower.z + 0.5};
        if (from(flower) > 1.0) {
            std::copy_n(flower, 3, s.hover);
            s.hovers = true;
            return hover();
        }
        if (!s.hovers) std::copy_n(flower, 3, s.hover), s.hovers = true;
        // (Of one that has not arrived the jar asks here once more whether it has been at it for too long: it is asked above.)
        bool goes = true;
        if (from(s.hover) <= 0.1) {
            if (t.next_int(25) == 0) {
                const auto offset = [&] { return static_cast<double>((t.next_float() * 2.0f - 1.0f) * kHoverOffset); };
                s.hover[0] = flower[0] + offset(), s.hover[1] = flower[1];
                s.hover[2] = flower[2] + offset();
                ai::nav_stop(t.mind.nav, t.env.pool);
            } else {
                goes = false;
            }
            ai::set_look_at(t.mind, t.self, flower[0], flower[1], flower[2]);
        }
        if (goes) hover();
        ++s.successful;
        if (t.next_float() < 0.05f && s.successful > s.last_sound + 60) {
            s.last_sound = s.successful;
            t.g.mob_play_sound(t.row, gen::sound::kEntityBeePollinate, 1.0f, 1.0f);
        }
    }

    // ---- BeeHurtByOtherGoal
    static bool hurt_by_can_continue(T& t, const Row& row, void* state) {
        return angry(t) && Goals::target_can_continue(t, row, state);
    }
    // alertOther: "if (other instanceof Bee && mob.hasLineOfSight(hurtByMob)) other.setTarget(hurtByMob)" - whether it sees who
    // hurt it, the same for every one it would call: one that does not calls nobody.
    static void hurt_by_start(T& t, const Row& row, void* state) {
        const u32 by = t.g.last_hurt_by_mob(t.row);
        Row its = row;
        if (by == kNone || !t.g.has_line_of_sight(t, by)) its.opts &= static_cast<unsigned short>(~mobs::kOptAlert);
        Goals::hurt_by_start(t, its, state);
    }

    // ---- BeeBecomeAngryTargetGoal
    static bool become_angry_can_use(T& t, const Row& row, void* state) {
        return angry(t) && !has_stung(t) && Goals::nearest_target_can_use(t, row, state);  // beeCanTarget
    }
    static bool become_angry_can_continue(T& t, const Row& row, void* state) {
        if (angry(t) && !has_stung(t) && t.g.target_of(t.row, t.mind) != kNone) return Goals::target_can_continue(t, row, state);
        static_cast<TargetState*>(state)->target_mob = 0;
        return false;
    }

    // ---- the class

    // Its constructor: what its two goals that validate draw as they are made, in their order, then its own.
    static void made(Game& g, ai::Mind& m) {
        BeeOwn& o = own_of(m);
        o.anger.anger_end = -1;  // (DATA_ANGER_END_TIME's default)
        o.validate_hive_every = between(g, 20, 40), o.validate_flower_every = between(g, 20, 40);
        o.hive_validated = o.flower_validated = -1;
        o.next_flower_search = between(g, 20, 60);
    }

    // BeeLookControl: one that is angry looks nowhere; one over a flower keeps its pitch (resetXRotOnTick).
    static void look_control(T& t) {
        if (!angry(t)) ai::look_control(t.mind, t.self, own_of(t).pollinating, &t.way().nav);
    }

    // customServerAiStep (nothing of Animal's: it asks for no "super.")
    static void step(T& t) {
        Game& g = t.g;
        BeeOwn& o = own_of(t);
        const bool stung = has_stung(t);
        o.under_water = t.self.in_water ? java_add(o.under_water, 1) : 0;
        if (UNLIKELY(o.under_water > kDrowns)) {
            g.hurt(t.row, entity::damage_of(dmg::kDrown), 1.0f);
            if ((t.row = g.ents_.by_slot(t.slot)) == kNone) return;
        }
        if (UNLIKELY(stung) && (o.time_since_sting = java_add(o.time_since_sting, 1)) % 5 == 0 &&
            t.next_int(static_cast<u32>(std::clamp(java_sub(kStingDeath, o.time_since_sting), 1, kStingDeath))) == 0) {
            g.hurt(t.row, entity::damage_of(dmg::kGeneric), g.health(t.row));
            if ((t.row = g.ents_.by_slot(t.slot)) == kNone) return;
        }
        if (!has_nectar(t)) o.without_nectar = java_add(o.without_nectar, 1);
        g.update_persistent_anger(t.row, t.mind, false);
    }

    // aiStep, behind super's - and, where a hive took it in, "discard()".
    static bool after(Game& g, u32 slot, u32 row, ai::Mind& m) {
        BeeOwn& o = own_of(m);
        if (UNLIKELY(o.in_hive)) {
            g.remove_entity(slot);
            return false;
        }
        if (o.stay_out > 0) --o.stay_out;
        if (o.next_hive_search > 0) --o.next_hive_search;
        if (o.next_flower_search > 0) --o.next_flower_search;
        const auto near_target = [&] {
            const u32 target = g.target_of(row, m);
            if (target == kNone) return false;
            const double dx = g.ents_.x[target] - g.ents_.x[row], dy = g.ents_.y[target] - g.ents_.y[row],
                         dz = g.ents_.z[target] - g.ents_.z[row];
            return dx * dx + dy * dy + dz * dz < 4.0;
        };
        g.ents_.set_shown_flag(row, ed::bee::kFlags, kBeeRolls,
                               g.angry(o.anger) && !shows(g, row, kBeeHasStung) && near_target());
        if (o.has_hive && g.tick_count(row) % 20 == 0) {
            ai::Self at{};
            at.x = g.ents_.x[row], at.y = g.ents_.y[row], at.z = g.ents_.z[row];
            if (hive_of(g, at, o) == kNoHive) o.has_hive = false;
        }
        return false;
    }

    // doHurtTarget: its sting - which stays in whom it stung, poisons by the world's difficulty, and is its last.
    static bool attack(T& t, u32 target) {
        Game& g = t.g;
        const entity::Handle victim = g.ents_.handle(target);
        entity::DamageSource source;  // damageSources().sting(this)
        source.type = dmg::kSting;
        source.cause = source.direct = t.slot;
        const item::ItemStack weapon = g.equipment(t.row, item::equip::kMainhand);  // (a copy: a hit may move what holds it)
        const float damage = static_cast<float>(java_int(g.ents_.attrs.value(t.slot, attr::kAttackDamage)));
        const bool was_hurt = g.hurt(target, source, damage);
        if ((t.row = g.ents_.by_slot(t.slot)) == kNone || !was_hurt) return was_hurt;
        g.post_attack_effects(victim, source, &weapon);
        if (const u32 whom = g.ents_.resolve(victim); whom != kNone && g.living(whom)) {
            entity::Vitals& v = g.vitals_of(whom);
            if (v.stingers < 255) ++v.stingers;  // setStingerCount(getStingerCount() + 1)
            g.ents_.set_stinger_count(whom, v.stingers);
            // (What nothing ticks has its counters looked at beside the others': Game::hurt entered it.)
            g.wake(g.ents_.slot[whom]);
            const i32 seconds = g.difficulty_ == Difficulty::kNormal ? 10 : g.difficulty_ == Difficulty::kHard ? 18 : 0;
            if (seconds > 0) g.add_effect(whom, entity::Effect{seconds * 20, static_cast<u8>(fx::kPoison), 0}, t.slot);
        }
        if ((t.row = g.ents_.by_slot(t.slot)) == kNone) return true;
        g.ents_.set_shown_flag(t.row, ed::bee::kFlags, kBeeHasStung, true);
        g.stop_being_angry(t.row, t.mind);
        g.mob_play_sound(t.row, gen::sound::kEntityBeeSting, 1.0f, 1.0f);
        return true;
    }

    // hurtServer: "if (isInvulnerableTo(level, source)) return false; beePollinateGoal.stopPollinating(); return super..."
    static bool hurt(Game& g, u32 row, const entity::DamageSource& source, float damage) {
        if (g.invulnerable_to(row, source)) return false;
        if (ai::Mind* m = g.mind_of(g.ents_.slot[row])) {
            if (own_of(*m).in_hive) return false;  // isInvulnerableToBase: "isRemoved() || ..."
            set_pollinating(*m, false);
        }
        return g.hurt_living(row, source, damage);
    }

    // mobInteract, before Animal's: a flower that does something to it is used up, and does it.
    static bool interact(Game& g, u32 pi, u32 row, u32 hand, Game::Used& used) {
        const Inventory& inv = g.players_[pi].menu.inv;
        const item::ItemStack& held = hand == 0 ? inv.selected_item() : inv.items[inv::kOffhand];
        if (held.empty()) return false;
        for (const bee::FlowerEffect& f : bee::kFlowerEffects) {
            if (f.item != held.item()) continue;
            const u32 slot = g.ents_.slot[row];
            g.use_up_food(row, pi, hand);
            if ((row = g.ents_.by_slot(slot)) != kNone) g.add_effect(row, entity::Effect{f.ticks, f.effect, 0});
            used = Game::Used::kSuccess;
            return true;
        }
        return false;
    }

    static float walk_value(const T& t, BlockPos pos) {
        return world::is_air(t.g.world_.block(pos.x, pos.y, pos.z)) ? 10.0f : 0.0f;
    }

    static NeutralOwn* neutral(ai::Mind& m) { return &own_of(m).anger; }
    // setPersistentAngerEndTime: DATA_ANGER_END_TIME (its keys, and what it is by them, are every neutral mob's)
    static void anger_ends(Game& g, u32 row, i64 end) { g.ents_.set_shown(row, ed::bee::kAngerEndTime, end); }

    static void removed(Game& g, u32 slot, bool) {
        ai::Mind* const m = g.mind_of(slot);
        if (!m || own_of(*m).far_flowers == 0) return;
        const u32 at = own_of(*m).far_flowers - 1;
        g.far_flowers_[at].clear();
        g.far_flowers_free_.push_back(at);
        own_of(*m).far_flowers = 0;
    }

    // ---- its tag
    static void loaded(Game& g, u32 row, ai::Mind& m, const nbt::Tag& tag) {
        BeeOwn& o = own_of(m);
        const auto place = [&](std::string_view key, BlockPos& out) {
            i32 at[3];
            if (!three_ints(tag.get(key), at)) return false;
            out = {at[0], at[1], at[2]};
            return true;
        };
        set_nectar(g, row, o, bool_or(tag, "HasNectar", false));
        g.ents_.set_shown_flag(row, ed::bee::kFlags, kBeeHasStung, bool_or(tag, "HasStung", false));
        o.without_nectar = int_or(tag, "TicksSincePollination", 0);
        o.stay_out = int_or(tag, "CannotEnterHiveTicks", 0);
        o.crops_grown = int_or(tag, "CropsGrownSincePollination", 0);
        o.has_hive = place("hive_pos", o.hive);
        o.has_flower = place("flower_pos", o.flower);
    }
    static void write(const Game& g, u32 row, const ai::Mind& m, nbt::Writer& w, bool all) {
        const BeeOwn& o = own_of(m);
        const auto place = [&](std::string_view key, BlockPos p) {
            const i32 at[3] = {p.x, p.y, p.z};
            w.put_int_array(key, at);
        };
        const auto flag = [&](std::string_view key, u32 of) {
            if (const bool on = shows(g, row, of); all || on) w.put_byte(key, on);
        };
        const auto number = [&](std::string_view key, i32 v) {
            if (all || v != 0) w.put_int(key, v);
        };
        if (o.has_hive) place("hive_pos", o.hive);
        if (o.has_flower) place("flower_pos", o.flower);
        flag("HasNectar", kBeeHasNectar);
        flag("HasStung", kBeeHasStung);
        number("TicksSincePollination", o.without_nectar);
        number("CannotEnterHiveTicks", o.stay_out);
        number("CropsGrownSincePollination", o.crops_grown);
    }

    // registerDebugValues: DebugBeeInfo, of the subscription `bees`
    static u32 debug(const Game&, u32, const ai::Mind& m, base::ByteBuf& out) {
        const BeeOwn& o = own_of(m);
        const cb::DebugBee told{o.has_hive ? &o.hive : nullptr,
                                o.has_flower ? &o.flower : nullptr,
                                std::max(o.to_hive_ticks, o.to_flower_ticks),
                                {o.blacklist, o.blacklisted}};
        out.commit(told.encode(out.reserve(told.bound())));
        return gen::debug_subscription::kBees;
    }
};

using BeeCode = ClassCode<Bee>;

constinit const ClassHooks kHooksBee = {
    .step = BeeCode::step,
    .look_control = BeeCode::look_control,
    .after = BeeCode::after,
    .attack = BeeCode::attack,
    .neutral = BeeCode::neutral,
    .anger_ends = BeeCode::anger_ends,
    .hurt = BeeCode::hurt,
    .removed = BeeCode::removed,
    .walk_value = BeeCode::walk_value,
    .made = BeeCode::made,
    .loaded = BeeCode::loaded,
    .write = BeeCode::write,
    .interact = BeeCode::interact,
    .debug = BeeCode::debug,
};

constinit const GoalOps kGoalOpsBeeAttack = {BeeCode::attack_can_use, BeeCode::attack_can_continue,
                                             Goals::melee_start,      Goals::melee_stop,
                                             Goals::melee_tick,       Goals::kMeleeBytes};
constinit const GoalOps kGoalOpsBeeEnterHive = {BeeCode::calm<BeeCode::enter_hive_can_use>, BeeCode::never,
                                                BeeCode::enter_hive_start};
constinit const GoalOps kGoalOpsValidateHive = {BeeCode::calm<BeeCode::validate_hive_can_use>, BeeCode::never,
                                                BeeCode::validate_hive_start};
constinit const GoalOps kGoalOpsValidateFlower = {BeeCode::calm<BeeCode::validate_flower_can_use>, BeeCode::never,
                                                  BeeCode::validate_flower_start};
constinit const GoalOps kGoalOpsBeePollinate = {BeeCode::calm<BeeCode::pollinate_can_use>,
                                                BeeCode::calm<BeeCode::pollinate_can_continue>,
                                                BeeCode::pollinate_start,
                                                BeeCode::pollinate_stop,
                                                BeeCode::pollinate_tick,
                                                sizeof(PollinateState)};
constinit const GoalOps kGoalOpsBeeLocateHive = {BeeCode::calm<BeeCode::locate_hive_can_use>, BeeCode::never,
                                                 BeeCode::locate_hive_start};
constinit const GoalOps kGoalOpsBeeGoToHive = {BeeCode::calm<BeeCode::go_to_hive_can_use>,
                                               nullptr,
                                               BeeCode::go_to_hive_start,
                                               BeeCode::go_to_hive_stop,
                                               BeeCode::go_to_hive_tick,
                                               sizeof(ToHiveState)};
constinit const GoalOps kGoalOpsBeeGoToKnownFlower = {BeeCode::calm<BeeCode::go_to_flower_can_use>, nullptr,
                                                      BeeCode::go_to_flower_start, BeeCode::go_to_flower_stop,
                                                      BeeCode::go_to_flower_tick};
constinit const GoalOps kGoalOpsBeeGrowCrop = {BeeCode::calm<BeeCode::grow_can_use>, nullptr, nullptr, nullptr,
                                               BeeCode::grow_tick};
constinit const GoalOps kGoalOpsBeeWander = {BeeCode::wander_can_use, BeeCode::wander_can_continue, BeeCode::wander_start};
constinit const GoalOps kGoalOpsBeeHurtByOther = {
    Goals::hurt_by_can_use, BeeCode::hurt_by_can_continue, BeeCode::hurt_by_start, Goals::target_stop, nullptr,
    sizeof(TargetState)};
constinit const GoalOps kGoalOpsBeeBecomeAngryTarget = {BeeCode::become_angry_can_use,
                                                        BeeCode::become_angry_can_continue,
                                                        Goals::nearest_target_start,
                                                        Goals::target_stop,
                                                        nullptr,
                                                        sizeof(TargetState)};

}  // namespace server
