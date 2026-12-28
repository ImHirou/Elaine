// SPDX-License-Identifier: GPL-3.0-or-later
// Statistics (docs/conventions/records.md, "Statistics"): the counts of a player, what its client is told of them, how they are
// kept - and what a player's own tick and what it rides count. (What a way on its own feet counts: Game::moved_so_far,
// server/players.cpp, which knows what it costs as well.)
//
// Read from the 26.3 jar: StatsCounter, ServerStatsCounter, ServerPlayer (awardStat, resetStat, doTick, checkRidingStatistics).
#include "server/records/stats.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <utility>

#include "entity/riding.hpp"
#include "proto/entity_codec.hpp"
#include "server/game.hpp"
#include "world/older.hpp"

namespace server {

using namespace proto;

// ---------------------------------------------------------------------------- numbers

u32 stat::ridden(u32 entity_type) {
    namespace type = proto::gen::entity_type;
    // "vehicle instanceof AbstractMinecart", AbstractBoat, Pig, AbstractHorse, Strider, HappyGhast, AbstractNautilus, one asked
    // behind the other. (No class is two of them: the order says nothing.)
    if (entity::is_cart(entity_type)) return gen::kMinecartOneCm;
    if (entity::is_boat(entity_type)) return gen::kBoatOneCm;
    if (entity::is_horse(entity_type)) return gen::kHorseOneCm;
    switch (entity_type) {
        case type::kPig: return gen::kPigOneCm;
        case type::kStrider: return gen::kStriderOneCm;
        case type::kHappyGhast: return gen::kHappyGhastOneCm;
        case type::kNautilus:
        case type::kZombieNautilus: return gen::kNautilusOneCm;
        default: return gen::kCustomCount;
    }
}

i32 stat::centimetres(double square) {
    // (A float and a half are a double exactly, and floor_int ends where Math.round(float) does.)
    return floor_int(static_cast<double>(static_cast<float>(std::sqrt(square)) * 100.0f) + 0.5);
}

i32 stat::hundredths(double blocks) {
    const double v = blocks * 100.0;
    if (std::isnan(v)) return 0;
    double whole = std::floor(v);
    if (v - whole >= 0.5) whole += 1.0;  // (not the floor of "v + 0.5", which is rounded before it is cut)
    constexpr double kEnd = 9223372036854775808.0;
    const i64 nearest = whole >= kEnd    ? std::numeric_limits<i64>::max()
                        : whole <= -kEnd ? std::numeric_limits<i64>::min()
                                         : static_cast<i64>(whole);
    return static_cast<i32>(nearest);
}

// ---------------------------------------------------------------------------- the store

u32 Stats::slot_of(stat::Id id) const {
    const u32 mask = static_cast<u32>(others_.size()) - 1;
    u32 at = (id * 0x9E3779B1u) >> std::countl_zero(mask);
    while (others_[at].key != kFree && (others_[at].key & ~kChanged) != id) at = (at + 1) & mask;
    return at;
}

Stats::Entry* Stats::entry(stat::Id id) {
    if (LIKELY(!others_.empty()))
        if (Entry& e = others_[slot_of(id)]; LIKELY(e.key != kFree)) return &e;
    if (UNLIKELY(!stat::valid(id))) return nullptr;
    if ((others_count_ + 1) * 4 > others_.size() * 3) {
        const std::vector<Entry> before = std::move(others_);
        others_.assign(std::max<usize>(kLeast, before.size() * 2), Entry{});
        for (const Entry& e : before)
            if (e.key != kFree) others_[slot_of(e.key & ~kChanged)] = e;
    }
    Entry& e = others_[slot_of(id)];
    e.key = id;
    ++others_count_;
    return &e;
}

i32 Stats::get(stat::Id id) const {
    const u32 which = stat::value_of(id);
    if (LIKELY(stat::type_of(id) == stat::gen::kCustom)) return which < custom_.size() ? custom_[which] : 0;
    if (others_.empty()) return 0;
    const Entry& e = others_[slot_of(id)];
    return e.key == kFree ? 0 : e.count;
}

void Stats::set(stat::Id id, i32 value) {
    if (LIKELY(stat::type_of(id) == stat::gen::kCustom)) {
        const u32 which = stat::value_of(id);
        if (UNLIKELY(which >= custom_.size())) return;
        custom_[which] = value;
        changed_custom(which);
    } else if (Entry* e = entry(id)) {
        e->count = value;
        changed(*e);
    }
}

i32 Stats::add(stat::Id id, i32 n) {
    // (To the most an int is - and below the least, which only a way of a negative length could come to, on from the other end.)
    const auto sum = [n](i32 has) {
        return static_cast<i32>(std::min<i64>(static_cast<i64>(has) + n, std::numeric_limits<i32>::max()));
    };
    if (LIKELY(stat::type_of(id) == stat::gen::kCustom)) {
        const u32 which = stat::value_of(id);
        if (UNLIKELY(which >= custom_.size())) return 0;
        changed_custom(which);
        return custom_[which] = sum(custom_[which]);
    }
    Entry* e = entry(id);
    if (UNLIKELY(e == nullptr)) return 0;
    changed(*e);
    return e->count = sum(e->count);
}

u32 Stats::size() const {
    u32 n = others_count_;
    for (const u64 word : has_) n += static_cast<u32>(std::popcount(word));
    return n;
}

void Stats::take_changed(std::vector<cb::AwardStats::Count>& out) {
    out.clear();
    u32 n = others_changed_;
    for (const u64 word : changed_) n += static_cast<u32>(std::popcount(word));
    if (n == 0) return;
    out.reserve(n);
    for (u32 w = 0; w < kWords; ++w)
        for (u64 left = std::exchange(changed_[w], 0); left; left &= left - 1) {
            const u32 which = w * 64 + static_cast<u32>(std::countr_zero(left));
            out.push_back({stat::gen::kCustom, which, custom_[which]});
        }
    if (others_changed_ == 0) return;
    for (Entry& e : others_) {
        if (e.key == kFree || !(e.key & kChanged)) continue;
        e.key &= ~kChanged;
        out.push_back({stat::type_of(e.key), stat::value_of(e.key), e.count});
    }
    others_changed_ = 0;
}

// ---------------------------------------------------------------------------- as it is kept

namespace {

// The registry that the statistics of a kind are of.
constexpr world::older::Kind kind_of(u32 type) {
    using world::older::Kind;
    switch (type) {
        case stat::gen::kMined: return Kind::kBlock;
        case stat::gen::kKilled:
        case stat::gen::kKilledBy: return Kind::kEntityType;
        case stat::gen::kCustom: return Kind::kCustomStat;
        default: return Kind::kItem;  // kCrafted, kUsed, kBroken, kPickedUp, kDropped
    }
}
static_assert(stat::gen::kTypeCount == 9);

}  // namespace

// A version, the data version whose numbers these are (be16), and of each kind of statistic how many there are and each: how far
// its number is behind the one before it, and the count. Version 1 does not say the data version (world/older.hpp).
void Stats::save(base::ByteBuf& out) const {
    std::vector<Entry> all;  // by their numbers: by kind, and in a kind by value
    all.reserve(size());
    for (const Entry& e : others_)
        if (e.key != kFree) all.push_back({e.key & ~kChanged, e.count});
    for (u32 which = 0; which < custom_.size(); ++which)
        if (has_[which / 64] >> (which % 64) & 1) all.push_back({stat::of(stat::gen::kCustom, which), custom_[which]});
    std::sort(all.begin(), all.end(), [](const Entry& a, const Entry& b) { return a.key < b.key; });

    u8* p = out.reserve(3 + stat::gen::kTypeCount * kVarIntMaxBytes + all.size() * 2 * kVarIntMaxBytes);
    p = put_be16(put_u8(p, kVersion), static_cast<u16>(proto::gen::kWorldVersion));
    auto at = all.cbegin();
    for (u32 type = 0; type < stat::gen::kTypeCount; ++type) {
        const auto end = std::find_if(at, all.cend(), [type](const Entry& e) { return stat::type_of(e.key) != type; });
        p = put_varint(p, static_cast<u32>(end - at));
        for (u32 next = 0; at != end; ++at) {
            const u32 value = stat::value_of(at->key);
            p = put_varint(put_varint(p, value - next), static_cast<u32>(at->count));
            next = value + 1;
        }
    }
    out.commit(p);
}

bool Stats::load(std::span<const u8> bytes) {
    Stats read;
    if (!bytes.empty()) {
        Reader r(bytes);
        const u8 version = r.u8v();
        const world::older::Numbers* old = nullptr;
        if (version != kVersion && version != kVersionWithoutDataVersion) return false;
        if (!(version == kVersion ? world::older::numbers_of(r.be16(), old) : world::older::numbers_unsaid(old))) return false;
        for (u32 type = 0; type < stat::gen::kTypeCount; ++type) {
            const world::older::Kind kind = kind_of(type);
            const u32 n = r.varint(), values = old ? old->count(kind) : stat::gen::kTypeValues[type];
            if (!r.ok || n > values) return false;
            for (u32 i = 0, next = 0; i < n; ++i) {
                const u32 between = r.varint();
                const i32 count = static_cast<i32>(r.varint());
                if (!r.ok || between >= values - next) return false;
                // (Of what is there no more nothing is kept: ServerStatsCounter.parse, "Invalid statistic".)
                if (const u32 value = world::older::now(old, kind, next + between); value != world::older::kGone)
                    read.set(stat::of(static_cast<stat::gen::Type>(type), value), count);
                next += between + 1;
            }
        }
        if (!r.done()) return false;
    }
    *this = std::move(read);
    return true;
}

// ---------------------------------------------------------------------------- what the game counts

// ServerPlayer.awardStat: "stats.increment(this, stat, count); getScoreboard().forAllObjectives(stat, this, score ->
// score.add(count))".
void Game::count_stat(u32 pi, stat::Id id, i32 n) {
    DCHECK(pi < players_.size() && stat::valid(id));
    players_[pi].records.stats.add(id, n);
    score_add(pi, id, n);
}

// ServerPlayer.resetStat: "stats.setValue(this, stat, 0); getScoreboard().forAllObjectives(stat, this, ScoreAccess::reset)".
void Game::reset_stat(u32 pi, stat::Id id) {
    DCHECK(pi < players_.size() && stat::valid(id));
    if (UNLIKELY(!has_.statistics)) {  // (what is left of them: tick_stats)
        if (id == stat::custom(stat::gen::kTimeSinceRest)) players_[pi].records.stats.set(id, 0);
        return;
    }
    players_[pi].records.stats.set(id, 0);
    score_set(pi, id, 0);
}

// ServerStatsCounter.sendStats, for a client that asks (REQUEST_STATS): what has changed since it asked last - all it has, the
// first time -, or a packet of none. Vanilla answers each time it is asked, and so does this: what an answer costs is what has
// changed since the last, so a client that asks a hundred times in a tick has a hundred packets of some four bytes. (Where they
// are switched off every answer is one of none: its screen opens when it has one, and shows noughts.)
void Game::send_stats(u32 pi) {
    std::vector<cb::AwardStats::Count> changed;
    if (LIKELY(has_.statistics)) players_[pi].records.stats.take_changed(changed);
    send(pi, cb::AwardStats{changed});
}

// ServerPlayer.doTick, of what it counts: in every loop, whether or not the game stands, of whoever is on the server - one that
// is dead or watches the credits too, but not the time since its death. In the middle of doTick: behind all that Player.tick does
// and "foodData.tick(this)" - a death in this very tick has set the two times to nought, and one of them is one already (of what
// it dies of behind this, see the end of tick_players) -, ahead of its health and its experience as its client is told them, and
// as the scoreboard has them (updateScoreForCriteria).
void Game::tick_stats(u32 pi) {
    if (UNLIKELY(!has_.statistics)) {  // Of all of them one is asked by the game: how long it has not slept (the phantoms).
        if (!sleeping(pi)) players_[pi].records.stats.add(stat::gen::kTimeSinceRest, 1);
        return;
    }
    const Player& p = players_[pi];
    if (UNLIKELY(p.spectator())) {
        // "if (!isSpectator() || !touchingUnloadedChunk())" stands over the whole of its tick: its box, a block wider all about.
        const world::Aabb box = world::inflated(box_of(pi), 1.0, 1.0, 1.0);
        const i32 x1 = floor_int(std::ceil(box.max[0])) >> 4, z1 = floor_int(std::ceil(box.max[2])) >> 4;
        for (i32 cx = floor_int(box.min[0]) >> 4; cx <= x1; ++cx)
            for (i32 cz = floor_int(box.min[2]) >> 4; cz <= z1; ++cz)
                if (!world_.find(cx, cz)) return;
    }
    award_stat(pi, stat::gen::kPlayTime);
    award_stat(pi, stat::gen::kTotalWorldTime);
    // "if (isAlive())": "!isRemoved() && getHealth() > 0.0f" - and who watches the credits was taken out of its level.
    if (LIKELY(alive(pi) && !p.won_game)) award_stat(pi, stat::gen::kTimeSinceDeath);
    if (UNLIKELY((ents_.shared_flags[pi] >> entity::shared_flag::kShiftKeyDown) & 1)) award_stat(pi, stat::gen::kSneakTime);
    if (LIKELY(!sleeping(pi))) award_stat(pi, stat::gen::kTimeSinceRest);
}

// ServerPlayer.checkRidingStatistics, of who sits on `vehicle` and has been carried so far by its last tick: what it sits on
// itself, whatever carries that. A way too short to be a hundredth of a block counts for none of it, and is a statistic it has.
void Game::rode_so_far(u32 pi, u32 vehicle, double dx, double dy, double dz) {
    if (!has_.statistics || (dx == 0 && dy == 0 && dz == 0)) return;  // didNotMove
    const u32 which = stat::ridden(ents_.type[vehicle]);
    if (which != stat::gen::kCustomCount)
        award_stat(pi, static_cast<stat::gen::Custom>(which), stat::centimetres(dx * dx + dy * dy + dz * dz));
}

}  // namespace server
