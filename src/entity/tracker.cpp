// SPDX-License-Identifier: GPL-3.0-or-later
#include "entity/tracker.hpp"

#include <immintrin.h>

#include <algorithm>
#include <cstdlib>

#include "base/aligned.hpp"
#include "entity/bucketed.hpp"
#include "entity/variants.hpp"
#include "entity/visibility.hpp"
#include "proto/frame.hpp"
#include "proto/packets.hpp"

#include PROTO_GEN_MOBS_HPP

namespace entity {

using namespace proto;
namespace ed = proto::entity_data;

namespace {

// ServerEntity constants.
constexpr double kPositionTolerance = 7.62939453125E-6;  // TOLERANCE_LEVEL_POSITION, on the squared distance
constexpr u32 kForcedPositionPeriod = 60;                // FORCED_POS_UPDATE_PERIOD, in ticks
constexpr u32 kForcedTeleportPeriod = 400;               // FORCED_TELEPORT_PERIOD, in updates
constexpr double kMotionTolerance = 1.0E-7;
// The fixed-size values (the longest set is a player's six; a falling block's position fits in two of them); an
// item stack comes on top.
// (An armor stand that was posed has the most: three of Entity's, its health, its flags, six rotations of 14 bytes.)
// (...and the bed of what sleeps: eleven. A camel, whose one LONG takes twelve, has no pose of a stand's.)
// (...and a player's score; a monster's own four; and what is of gen::shown: nine values at most, a UUID the longest)
// (...and the stings that stick in what lives)
constexpr usize kDataEntriesMax = 18 * cb::kEntityDataEntryMax + 6 * 14 + 11 + 9 * 20;
static_assert([] {
    for (const auto& of : proto::gen::shown::kOf)
        if (of.count > 9) return false;
    return true;
}());
constexpr u32 kDefaultFacing = 3;  // HangingEntity.DEFAULT_DIRECTION: the south
constexpr i32 kDefaultFuse = 80;   // PrimedTnt.defineSynchedData: DATA_FUSE_ID starts at DEFAULT_FUSE_TIME

constexpr u32 bit_of(u32 accessor) { return 1u << accessor; }

template <class T>
void regrow(T*& p, u32 used, u32 cap) {
    T* fresh = static_cast<T*>(base::aligned_new(64, (static_cast<usize>(cap) * sizeof(T) + 63) & ~usize{63}));
    if (UNLIKELY(!fresh)) std::abort();
    if (used) std::memcpy(static_cast<void*>(fresh), p, static_cast<usize>(used) * sizeof(T));
    base::aligned_delete(p);
    p = fresh;
}

// SectionPos.of(entity) as one comparable word.
ALWAYS_INLINE u64 section_of(double x, double y, double z) {
    return pack_section_pos(floor_int(x) >> 4, floor_int(y) >> 4, floor_int(z) >> 4);
}
// The Grid cell a section is in (a cell is a whole number of sections wide).
static_assert(Grid::kCellShift >= 4);
ALWAYS_INLINE i32 cell_x(u64 section) { return static_cast<i32>(static_cast<i64>(section) >> 42) >> (Grid::kCellShift - 4); }
ALWAYS_INLINE i32 cell_z(u64 section) {
    return static_cast<i32>(static_cast<i64>(section << 22) >> 42) >> (Grid::kCellShift - 4);
}

// AbstractArrow (an arrow, a spectral arrow, a trident) and ThrowableItemProjectile, by type: what of
// Projectile has synchronized data here, and is sent its own way. (An EyeOfEnder is no Projectile, and nobody's; what it has is
// the same value of the same number.)
ALWAYS_INLINE bool is_arrow(u32 type) {
    return type == entity_type::kArrow || type == entity_type::kSpectralArrow || type == entity_type::kTrident;
}
ALWAYS_INLINE bool is_thrown_item(u32 type) {
    return type == entity_type::kSnowball || type == entity_type::kEgg || type == entity_type::kEnderPearl ||
           type == entity_type::kSplashPotion || type == entity_type::kLingeringPotion ||
           type == entity_type::kExperienceBottle || type == entity_type::kEyeOfEnder || type == entity_type::kIceBall;
}
// AbstractHurtingProjectile, of those that fly here: told with what it speeds up by.
ALWAYS_INLINE bool is_hurting(u32 type) {
    return type == entity_type::kSmallFireball || type == entity_type::kDragonFireball || type == entity_type::kFireball ||
           type == entity_type::kWindCharge || type == entity_type::kBreezeWindCharge || type == entity_type::kWitherSkull;
}

// ServerEntity.isFullPrecisionEncodingRequired: an item that lies against a block is not shown
// 1/4096 of a block into it - when a step of that grid would lose some of where it is along the
// block's face, it is sent as it is (entity_position_sync) instead.
ALWAYS_INLINE bool full_precision_required(u16 flags, u32 type, double x, double z, i64 dx, i64 dz) {
    if (type != entity_type::kItem || !(flags & (flag::kVerticalCollision | flag::kHorizontalCollision))) return false;
    const auto loss = [](double v) {
        return static_cast<double>(delta_units(v)) / 4096.0 - v;
    };  // VecDeltaCodec.encodingPrecisionLoss
    if ((flags & flag::kVerticalCollision) && ((dx != 0 && loss(x) != 0) || (dz != 0 && loss(z) != 0))) return true;
    return (flags & flag::kHorizontalCollision) && ((dx != 0 && loss(z) != 0) || (dz != 0 && loss(x) != 0));
}

}  // namespace

Tracker::Tracker(Store& store, i32 threshold, u32 range_percent)
    : s_(store), threshold_(threshold), range_percent_(range_percent), purses_(store.seats()) {
    static_assert(sizeof(Sent) == 64, "one cache line per entity");
    reserve(s_.capacity(), 64);
}

Tracker::~Tracker() {
    base::aligned_delete(sent_);
    base::aligned_delete(range2_);
    base::aligned_delete(section_);
    base::aligned_delete(cell_pos_);
    base::aligned_delete(equip_);
    base::aligned_delete(by_);
    base::aligned_delete(owing_);
}

// Capacities only grow, by doubling (the store's does): amortized, and never on a steady tick.
void Tracker::reserve(u32 entity_cap, u32 player_cap) {
    if (entity_cap == cap_ && player_cap == player_cap_) return;
    DCHECK(entity_cap % 64 == 0 && entity_cap >= cap_ && player_cap >= player_cap_);
    const u32 words = entity_cap / 64;
    std::vector<u64> seen(static_cast<usize>(player_cap) * words, 0);
    for (u32 p = 0; p < player_cap_; ++p) std::copy_n(row(p), words_, seen.data() + static_cast<usize>(p) * words);
    seen_ = std::move(seen);
    view2_.resize(player_cap, 0.0);
    view_.resize(player_cap, 0);
    if (entity_cap != cap_) {
        regrow(sent_, cap_, entity_cap);
        regrow(range2_, cap_, entity_cap);
        regrow(section_, cap_, entity_cap);
        regrow(cell_pos_, cap_, entity_cap);
        regrow(equip_, cap_, entity_cap);
        regrow(by_, cap_, entity_cap);
        regrow(owing_, cap_, entity_cap);
        std::fill(range2_ + cap_, range2_ + entity_cap, -1.0);  // rows nobody is in are never visible
        std::fill(equip_ + cap_, equip_ + entity_cap, kNone);
        std::fill(owing_ + cap_, owing_ + entity_cap, kNone);
        bundle_of_.resize(entity_cap, 0);
        vis_.resize(words);
        off_.reserve(entity_cap + 1);
    }
    cap_ = entity_cap;
    words_ = words;
    player_cap_ = player_cap;
}

// Mirror the store's row moves: per-entity state, the entity's column in every row of `seen`,
// and - when the row that moved was a player - that player's own row.
void Tracker::apply(const Store::Moves& moved, u32 players_before) {
    for (u32 i = 0; i < moved.n; ++i) {
        const u32 from = moved.m[i].from, to = moved.m[i].to;
        sent_[to] = sent_[from];
        range2_[to] = range2_[from];
        range2_[from] = -1.0;
        section_[to] = section_[from];
        cell_pos_[to] = cell_pos_[from];
        equip_[to] = equip_[from];
        equip_[from] = kNone;
        by_[to] = by_[from];
        owing_[to] = owing_[from];
        owing_[from] = kNone;
        if (from >= players_before) grid_.rename(cell_x(section_[to]), cell_z(section_[to]), cell_pos_[to], to);
        const u64 from_bit = 1ull << (from & 63), to_bit = 1ull << (to & 63);
        for (u32 p = 0; p < players_before; ++p) {
            u64* r = row(p);
            const u64 was = r[from >> 6] & from_bit;
            r[from >> 6] &= ~from_bit;
            r[to >> 6] = (r[to >> 6] & ~to_bit) | (was ? to_bit : 0);
        }
        if (from < players_before) {
            std::copy_n(row(from), words_, row(to));
            std::fill_n(row(from), words_, 0);
            view2_[to] = view2_[from];
            view_[to] = view_[from];
        }
    }
}

u32 Tracker::spawn(u32 type, bool player, Uuid uuid, double x, double y, double z, float yaw, float pitch, Store::Moves& moved,
                   u32 seat) {
    const u32 players_before = s_.players();
    const u32 e = s_.create(type, player, uuid, x, y, z, yaw, pitch, moved, seat);
    u32 player_cap = player_cap_;
    while (s_.players() > player_cap) player_cap *= 2;
    reserve(s_.capacity(), player_cap);
    apply(moved, players_before);

    // ChunkMap.addEntity + the ServerEntity constructor.
    const entity_type::Info& info = entity_type::kInfo[type];
    range2_[e] = range2_of(info.tracking_range);
    section_[e] = section_of(x, y, z);
    Sent& t = sent_[e];
    t = {};
    t.bx = x;
    t.by = y;
    t.bz = z;
    t.yaw = pack_degrees(s_.yaw[e]);
    t.pitch = pack_degrees(s_.pitch[e]);
    t.head = pack_degrees(s_.head_yaw[e]);
    t.since_step = -1;
    t.period = info.update_interval;
    t.to_next = info.update_interval ? 0 : kNever;  // tickCount 0 is a multiple of every interval
    DCHECK(equip_[e] == kNone && owing_[e] == kNone);
    by_[e] = acting_;
    if (!player) fresh_.push_back(s_.handle(e));
    if (player) {
        purses_.open(s_.slot[e]);
        std::fill_n(row(e), words_, 0);
        view2_[e] = 0.0;
        view_[e] = 0;
        s_.dirty[e] |= bit_of(ed::living_entity::kHealth);  // set in the constructor, so dirty from the start
    } else {
        cell_pos_[e] = grid_.add(cell_x(section_[e]), cell_z(section_[e]), e);
    }
    return e;
}

// Painting.trackingPosition: "Vec3.atLowerCornerOf(this.pos)", of the block it is in - and not where it stands, as of all else.
static void corner_of(u64 packed, double& x, double& y, double& z) {
    const proto::BlockPos pos = proto::unpack_block_pos(packed);
    x = pos.x, y = pos.y, z = pos.z;
}

// DedicatedServer.getScaledTrackingDistance, of a range in chunks: squared, and none where it is nought.
double Tracker::range2_of(u32 chunks) const {
    const i64 range = static_cast<i64>(range_percent_) * (chunks * 16) / 100;
    return range > 0 ? static_cast<double>(range) * static_cast<double>(range) : -1.0;
}

// (Up from the one it is about: what an entity is shown by is its own range and those of who sits on it, which are right
// already.)
void Tracker::passengers_changed(u32 e) {
    for (;;) {
        const u32 slot = s_.slot[e];
        double range = range2_of(entity_type::kInfo[s_.type[e]].tracking_range);
        for (const u32 who : s_.riding.passengers(slot)) range = std::max(range, range2_[s_.by_slot(who)]);
        range2_[e] = range;
        const u32 on = s_.riding.vehicle(slot);
        if (on == Riding::kNobody) return;
        e = s_.by_slot(on);
    }
}

void Tracker::write_passengers(u32 e, base::ByteBuf& to) {
    riders_.clear();
    for (const u32 who : s_.riding.passengers(s_.slot[e])) riders_.push_back(s_.net_id(s_.by_slot(who)));
    write_packet(to, threshold_, cb::SetPassengers{s_.net_id(e), riders_});
}

void Tracker::created_as_it_is(u32 e) {
    Sent& t = sent_[e];
    DCHECK(t.viewers == 0);
    t.bx = s_.x[e], t.by = s_.y[e], t.bz = s_.z[e];
    if (UNLIKELY(s_.type[e] == entity_type::kPainting)) corner_of(s_.hung_at(e), t.bx, t.by, t.bz);
    created_turned(e);
    created_with_velocity(e);
    created_on_ground(e);
}

// A non-player entity crossed into another section: keep it in the Grid cell it stands in.
void Tracker::regrid(u32 e, u64 from, u64 to) {
    const i32 fx = cell_x(from), fz = cell_z(from), tx = cell_x(to), tz = cell_z(to);
    if (fx == tx && fz == tz) return;
    const u32 filler = grid_.remove(fx, fz, cell_pos_[e]);
    if (filler != ~0u) cell_pos_[filler] = cell_pos_[e];
    cell_pos_[e] = grid_.add(tx, tz, e);
}

void Tracker::despawn(u32 e, base::ByteBuf* const* outs, Store::Moves& moved) {
    const u32 np = s_.players();
    const cb::RemoveEntity gone{s_.net_id(e)};
    const u64 bit = 1ull << (e & 63);
    for (u32 p = 0; p < np; ++p) {  // one word per player; a despawn is rare next to a tick
        u64& w = row(p)[e >> 6];
        if (w & bit) {
            w &= ~bit;
            write_packet(*outs[p], threshold_, gone);
        }
    }
    if (e < np) {  // a player: it no longer sees anyone (its client is leaving, nothing to tell it)
        u64* r = row(e);
        for (u32 k = 0; k < words_; ++k) {
            for (u64 w = r[k]; w; w &= w - 1) --sent_[k * 64 + static_cast<u32>(std::countr_zero(w))].viewers;
            r[k] = 0;
        }
        purses_.close(s_.slot[e]);
    } else {
        const u32 filler = grid_.remove(cell_x(section_[e]), cell_z(section_[e]), cell_pos_[e]);
        if (filler != ~0u) cell_pos_[filler] = cell_pos_[e];
    }
    drop_equipment(e);
    owe_no_more(e, ~0u);
    s_.destroy(e, moved);
    apply(moved, np);
}

void Tracker::vanish(u32 player, base::ByteBuf* const* outs) {
    const u32 np = s_.players();
    const cb::RemoveEntity gone{s_.net_id(player)};
    const u64 bit = 1ull << (player & 63);
    for (u32 p = 0; p < np; ++p) {
        u64& w = row(p)[player >> 6];
        if (w & bit) {
            w &= ~bit;
            --sent_[player].viewers;
            write_packet(*outs[p], threshold_, gone);
        }
    }
    u64* r = row(player);
    for (u32 k = 0; k < words_; ++k) {
        for (u64 w = r[k]; w; w &= w - 1) {
            const u32 e = k * 64 + static_cast<u32>(std::countr_zero(w));
            --sent_[e].viewers;
            if (UNLIKELY(tells_seen_[s_.type[e]])) sightings_.push_back({s_.slot[player], s_.slot[e], false});
            write_packet(*outs[player], threshold_, cb::RemoveEntity{s_.net_id(e)});
        }
        r[k] = 0;
    }
    s_.flags[player] |= flag::kGone | flag::kMoved;
}

void Tracker::appear(u32 player, base::ByteBuf* const* outs) {
    const u32 np = s_.players();
    find_hiding();
    for (u32 w = 0; w < np; ++w)
        if (w != player && !sees(w, player) && in_range(w, player)) pair(w, player, *outs[w]);
    full_row(player, *outs[player]);
    drop_bundles();  // (what is paired with the level's tick may have changed by then)
    // That was the look its creation asks for (a new TrackedEntity's lastSectionPos is where it is: ChunkMap.tick
    // looks at it again when it moves, or when a chunk it waited for has been sent).
    s_.flags[player] &= static_cast<u16>(~flag::kMoved);
}

void Tracker::show_now(u32 player, u32 e, base::ByteBuf& out) {
    find_hiding();
    if (sees(player, e) || !in_range(player, e)) return;
    pair(player, e, out);
    drop_bundles();  // (as behind appear)
}

void Tracker::show_again(u32 player, u32 e, base::ByteBuf& out) {
    if (!sees(player, e)) return;
    unpair(player, e, out);
    pair(player, e, out);
    drop_bundles();  // (as behind appear)
}

// Whether any player is hidden from some other, or sees nothing: what shown_to is asked for.
void Tracker::find_hiding() {
    u32 player_flags = 0;
    for (u32 e = 0, np = s_.players(); e < np; ++e) player_flags |= s_.flags[e];
    hiding_ = (player_flags & (flag::kSpectator | flag::kCameraAway | flag::kGone)) != 0;
}

// The pairing bundles are an entity's as it is now: made once for all who come to see it together.
void Tracker::drop_bundles() {
    for (const Bundle& b : bundled_) bundle_of_[b.entity] = 0;
    bundled_.clear();
    bundles_.clear();
}

void Tracker::set_view_distance(u32 player, u32 chunks) {
    const double blocks = static_cast<double>(chunks * 16);
    view2_[player] = blocks * blocks;
    view_[player] = static_cast<i32>(chunks * 16);
    s_.flags[player] |= flag::kMoved;  // the whole row has to be looked at again
}

// ---------------------------------------------------------------------------- synchronized data

namespace {

namespace mobs = proto::gen::mobs;

// The ported classes of a mob type's chain (gen::mobs::kClass*); none of a type that does not think.
ALWAYS_INLINE mobs::ClassMask classes_of(u32 type) {
    const u8 mob = mobs::kMobOf[type];
    return mob != mobs::kNoMob ? mobs::kMobs[mob].classes : mobs::ClassMask{};
}
// Which synchronized values are not what a monster is made with: Cold::monster, by its class.
u32 monster_data(u32 type, u16 monster) {
    u32 mask = (monster & cold::kAggressive) ? bit_of(ed::mob::kMobFlags) : 0;
    const mobs::ClassMask classes = classes_of(type);
    if (classes & mobs::kClassZombie) {
        if (monster & cold::kBabyZombie) mask |= bit_of(ed::zombie::kBaby);
        if (monster & cold::kConverting) mask |= bit_of(ed::zombie::kDrownedConversion);
        if (monster & cold::kFreezing) mask |= bit_of(ed::zombie::kFrostbiteConversion);
    } else if (classes & mobs::kClassCreeper) {
        if (monster & cold::kSwelling) mask |= bit_of(ed::creeper::kSwellDir);
        if (monster & cold::kPowered) mask |= bit_of(ed::creeper::kIsPowered);
        if (monster & cold::kIgnited) mask |= bit_of(ed::creeper::kIsIgnited);
    } else if (classes & mobs::kClassSpider) {
        if (monster & cold::kClimbing) mask |= bit_of(ed::spider::kFlags);
    } else if (classes & mobs::kClassSkeleton) {
        if (monster & cold::kConverting) mask |= bit_of(ed::skeleton::kStrayConversion);
    } else if (classes & mobs::kClassBogged) {
        if (monster & cold::kSheared) mask |= bit_of(ed::bogged::kSheared);
    } else if (classes & mobs::kClassEnderman) {
        if (monster & cold::kCreepy) mask |= bit_of(ed::enderman::kCreepy);
        if (monster & cold::kStaredAt) mask |= bit_of(ed::enderman::kStaredAt);
    } else if (classes & mobs::kClassZoglin) {
        if (monster & cold::kBabyZombie) mask |= bit_of(ed::zoglin::kBaby);
    } else if (classes & mobs::kClassBlaze) {
        if (monster & cold::kCharged) mask |= bit_of(ed::blaze::kFlags);
    } else if (classes & mobs::kClassSnowGolem) {
        if (monster & cold::kSheared) mask |= bit_of(ed::snow_golem::kPumpkin);
    } else if (classes & mobs::kClassPolarBear) {
        if (monster & cold::kStanding) mask |= bit_of(ed::polar_bear::kStanding);
    } else if (classes & mobs::kClassIronGolem) {
        if (monster & cold::kPlayerCreated) mask |= bit_of(ed::iron_golem::kFlags);
    } else if (classes & mobs::kClassHoglin) {
        if (monster & cold::kImmuneToZombification) mask |= bit_of(ed::hoglin::kImmuneToZombification);
    }
    return mask;
}

}  // namespace

// SynchedEntityData.getNonDefaultValues: what someone who has never seen the entity must be told.
u32 Tracker::non_default(u32 e) const {
    u32 mask = 0;
    if (s_.shared_flags[e]) mask |= bit_of(ed::entity::kSharedFlags);
    if (s_.flags[e] & flag::kNoGravity) mask |= bit_of(ed::entity::kNoGravity);
    if (s_.pose[e] != pose::kStanding) mask |= bit_of(ed::entity::kPose);
    if (const Cold* c = s_.cold(e); UNLIKELY(c != nullptr)) {  // what a tag said of it
        // LivingEntity.DATA_HEALTH_ID. Vanilla sends it with everything that lives (it is made
        // with all the health it may have, and the synchronized default is 1); a client makes
        // the entity the same way, so here it is sent where it is not what its type is made with.
        if (c->health >= 0.0f && e >= s_.players() && entity_type::kInfo[s_.type[e]].living &&
            c->health != static_cast<float>(attr::kBase[attr::kSupplierOf[s_.type[e]]][attr::kMaxHealth]))
            mask |= bit_of(ed::living_entity::kHealth);
        if (!c->name.empty()) mask |= bit_of(ed::entity::kCustomName);
        if (c->bits & cold::kNameVisible) mask |= bit_of(ed::entity::kCustomNameVisible);
        if (c->bits & cold::kSilent) mask |= bit_of(ed::entity::kSilent);
        if (c->ticks_frozen) mask |= bit_of(ed::entity::kTicksFrozen);
        if (c->bits & cold::kEffectAmbience) mask |= bit_of(ed::living_entity::kEffectAmbience);
        if (c->bits & cold::kSleeping) mask |= bit_of(ed::living_entity::kSleepingPos);
        if (c->arrows) mask |= bit_of(ed::living_entity::kArrowCount);
        if (c->stingers) mask |= bit_of(ed::living_entity::kStingerCount);
        if (c->absorption != 0.0f && e < s_.players()) mask |= bit_of(ed::player::kPlayerAbsorption);
        if (c->score != 0 && e < s_.players()) mask |= bit_of(ed::player::kScore);
        if (UNLIKELY((c->shoulder_parrot[0] | c->shoulder_parrot[1]) != 0)) {
            if (c->shoulder_parrot[0]) mask |= bit_of(ed::player::kShoulderParrotLeft);
            if (c->shoulder_parrot[1]) mask |= bit_of(ed::player::kShoulderParrotRight);
        }
        if (s_.type[e] == entity_type::kArmorStand) {
            if (c->bits & (cold::kShowArms | cold::kNoBasePlate | cold::kMarker)) mask |= bit_of(ed::armor_stand::kClientFlags);
            for (u32 i = 0; i < 6; ++i)
                if (c->posed & (1u << i)) mask |= bit_of(ed::armor_stand::kHeadPose + i);
        } else if (entity_type::kInfo[s_.type[e]].mob) {
            if (c->bits & (cold::kNoAi | cold::kLeftHanded)) mask |= bit_of(ed::mob::kMobFlags);
            if (c->monster) mask |= monster_data(s_.type[e], c->monster);
            if (UNLIKELY(c->carried != 0)) mask |= bit_of(ed::enderman::kCarryState);
            if (UNLIKELY(c->tongue_target != 0)) mask |= bit_of(ed::frog::kTongueTarget);
            // AgeableMob.DATA_BABY_ID and AGE_LOCKED, and what a farm animal is one of where that is not what its
            // kind is made as (a variant, a sound variant, a sheep's wool).
            if (entity_type::kInfo[s_.type[e]].ageable) {
                if (c->age < 0) mask |= bit_of(ed::ageable_mob::kBaby);
                if (c->bits & cold::kAgeLocked) mask |= bit_of(ed::ageable_mob::kAgeLocked);
            } else if (UNLIKELY(c->age < 0 && s_.type[e] == entity_type::kFrog)) {
                mask |= bit_of(ed::ageable_mob::kBaby);
            }
            if (c->variant | c->sound | c->wool) {
                const Variants v = variants_of(s_.type[e]);
                if (c->variant && v.data != kNoData && c->variant - 1u != v.standard) mask |= bit_of(v.data);
                if (c->sound && v.sound_data != kNoData && c->sound - 1u != v.sound_standard) mask |= bit_of(v.sound_data);
                if (c->wool && s_.type[e] == entity_type::kSheep) mask |= bit_of(ed::sheep::kWool);
            }
            if (c->state && s_.type[e] == entity_type::kArmadillo) mask |= bit_of(ed::armadillo::kArmadilloState);
            if (UNLIKELY(s_.type[e] == entity_type::kSniffer)) {
                if (c->state) mask |= bit_of(ed::sniffer::kState);
                if (c->drop_seed_at) mask |= bit_of(ed::sniffer::kDropSeedAtTick);
            }
            // (A dragon's phase is its id and one: HOVERING, the tenth, is what a new one is in.)
            if (UNLIKELY(c->state && s_.type[e] == entity_type::kEnderDragon) && c->state != 11)
                mask |= bit_of(ed::ender_dragon::kPhase);
            if (UNLIKELY(c->state && s_.type[e] == entity_type::kGoat)) {
                if (c->state & goat::kScreaming) mask |= bit_of(ed::goat::kIsScreamingGoat);
                if (c->state & goat::kNoLeftHorn) mask |= bit_of(ed::goat::kHasLeftHorn);
                if (c->state & goat::kNoRightHorn) mask |= bit_of(ed::goat::kHasRightHorn);
            }
            if (UNLIKELY(c->state && s_.type[e] == entity_type::kCreaking)) {
                if (c->state & creaking::kFrozen) mask |= bit_of(ed::creaking::kCanMove);
                if (c->state & creaking::kActive) mask |= bit_of(ed::creaking::kIsActive);
                if (c->state & creaking::kTearingDown) mask |= bit_of(ed::creaking::kIsTearingDown);
                if (c->state & creaking::kHasHome) mask |= bit_of(ed::creaking::kHomePos);
            }
            if (UNLIKELY(s_.type[e] == entity_type::kShulker)) {
                if (c->attach) mask |= bit_of(ed::shulker::kAttachFace);
                if (c->state) mask |= bit_of(ed::shulker::kPeek);
                if (c->variant) mask |= bit_of(ed::shulker::kColor);
            }
            if (UNLIKELY(is_horse(s_.type[e]))) {
                if (c->horse) mask |= bit_of(ed::abstract_horse::kIdFlags);
                if (c->mount & mount::kChest) mask |= bit_of(ed::abstract_chested_horse::kIdChest);
                if (is_camel(s_.type[e])) {
                    if (c->mount & mount::kDash) mask |= bit_of(ed::camel::kDash);
                    if (c->last_pose_tick) mask |= bit_of(ed::camel::kLastPoseChangeTick);
                } else if (is_llama(s_.type[e])) {
                    if (c->llama_strength) mask |= bit_of(ed::llama::kStrength);
                    if (c->horse_variant) mask |= bit_of(ed::llama::kVariant);
                }
            } else if (UNLIKELY(is_tamable(s_.type[e]))) {
                if (c->tame) mask |= bit_of(ed::tamable_animal::kFlags);
                if (c->owner.some) mask |= bit_of(ed::tamable_animal::kOwneruuid);
            } else if (UNLIKELY(c->boost_time | c->mount)) {  // (a pig, a strider)
                if (c->boost_time) mask |= bit_of(ed::pig::kBoostTime);
                if (c->mount & mount::kSuffocating) mask |= bit_of(ed::strider::kSuffocating);
            }
            if (UNLIKELY(c->villager_level) && villager_data_of(s_.type[e]) != kNoData)
                mask |= bit_of(villager_data_of(s_.type[e]));
            if (UNLIKELY(c->horse_variant) && s_.type[e] == entity_type::kHorse) mask |= bit_of(ed::horse::kIdTypeVariant);
            if (UNLIKELY(c->figure != 0 || c->from_bucket)) {
                const Bucketed of = bucketed_of(s_.type[e]);
                if (c->figure && of.figure != kNoData) mask |= bit_of(of.figure);
                if (c->from_bucket && of.from_bucket != kNoData) mask |= bit_of(of.from_bucket);
            }
            if (UNLIKELY(s_.type[e] == entity_type::kTadpole) && (c->bits & cold::kAgeLocked))
                mask |= bit_of(ed::tadpole::kAgeLocked);
            if (UNLIKELY(!c->shown.empty())) {
                const auto& of = proto::gen::shown::kOf[s_.type[e]];
                for (u32 i = 0; i < of.count; ++i)
                    if (const auto& v = proto::gen::shown::kValues[of.first + i]; c->shown[v.at] != v.standard)
                        mask |= bit_of(v.accessor);
            }
        }
    }
    if (UNLIKELY(!s_.effects.particles(s_.slot[e]).empty())) mask |= bit_of(ed::living_entity::kEffectParticles);
    // (LivingEntity.DATA_LIVING_ENTITY_FLAGS: a player that uses an item - and a skeleton that draws its bow.)
    if (UNLIKELY(s_.living_flags[e])) mask |= bit_of(ed::living_entity::kLivingEntityFlags);
    if (e < s_.players()) {
        mask |= bit_of(ed::living_entity::kHealth);
        if (s_.main_hand[e] != kMainHandRight) mask |= bit_of(ed::avatar::kPlayerMainHand);
        if (s_.skin_parts[e]) mask |= bit_of(ed::avatar::kPlayerModeCustomisation);
    } else if (s_.type[e] == entity_type::kItem) {
        if (!s_.item[e].empty()) mask |= bit_of(ed::item_entity::kItem);
    } else if (s_.type[e] == entity_type::kTnt) {
        if (s_.fuse[e] != kDefaultFuse) mask |= bit_of(ed::primed_tnt::kFuse);
    } else if (s_.type[e] == entity_type::kFallingBlock) {
        if (s_.start_pos[e] != 0) mask |= bit_of(ed::falling_block::kStartPos);
    } else if (s_.type[e] == entity_type::kExperienceOrb) {
        if (s_.fuse[e] != 0) mask |= bit_of(ed::experience_orb::kValue);  // (ExperienceOrb.DEFAULT_VALUE)
    } else if (is_arrow(s_.type[e])) {
        if (s_.shot_flags[e] & (shot::kCritical | shot::kNoPhysics)) mask |= bit_of(ed::abstract_arrow::kIdFlags);
        if (UNLIKELY(s_.block_state[e] != 0)) mask |= bit_of(ed::abstract_arrow::kPierceLevel);
        if (s_.shot_flags[e] & shot::kInGround) mask |= bit_of(ed::abstract_arrow::kInGround);
        if (s_.type[e] == entity_type::kArrow && s_.fuse[e] != shot::kNoColor) mask |= bit_of(ed::arrow::kIdEffectColor);
        if (UNLIKELY(s_.type[e] == entity_type::kTrident)) {
            if (s_.trident_loyalty(e) != 0) mask |= bit_of(ed::thrown_trident::kIdLoyalty);
            if (s_.trident_foil(e)) mask |= bit_of(ed::thrown_trident::kIdFoil);
        }
    } else if (is_thrown_item(s_.type[e])) {
        // (The stack it is shown as is never the default's: ItemStack has no equals, and SynchedEntityData asks.)
        mask |= bit_of(ed::throwable_item_projectile::kItemStack);
    } else if (s_.type[e] == entity_type::kSmallFireball || s_.type[e] == entity_type::kFireball) {
        // (...and a fireball's is only where a tag set it: one a blaze shot has the stack it was made with.)
        if (s_.shot_flags[e] & shot::kItemSet) mask |= bit_of(ed::fireball::kItemStack);
    } else if (s_.type[e] == entity_type::kWitherSkull) {
        if (s_.dangerous(e)) mask |= bit_of(ed::wither_skull::kDangerous);
    } else if (hangs(s_.type[e])) {
        if (s_.hung_dir(e) != kDefaultFacing) mask |= bit_of(ed::hanging_entity::kDirection);
        if (is_frame(s_.type[e])) {
            if (!s_.item[e].empty()) mask |= bit_of(ed::item_frame::kItem);
            if (s_.fuse[e] != 0) mask |= bit_of(ed::item_frame::kRotation);
        } else if (s_.fuse[e] != 0) {  // (defined as VariantUtils.getAny: the registry's first)
            mask |= bit_of(ed::painting::kPaintingVariant);
        }
    } else if (s_.type[e] == entity_type::kCushion) {
        if (s_.fuse[e] != 0) mask |= bit_of(ed::cushion::kColor);  // Cushion.DEFAULT_COLOR: white
    } else if (s_.type[e] == entity_type::kFireworkRocket) {
        mask |= bit_of(ed::firework_rocket_entity::kIdFireworksItem);  // (set by whatever makes one: as above)
        if (s_.fuse[e] != 0) mask |= bit_of(ed::firework_rocket_entity::kAttachedToTarget);
        if (s_.shot_flags[e] & shot::kAtAngle) mask |= bit_of(ed::firework_rocket_entity::kShotAtAngle);
    } else if (s_.type[e] == entity_type::kFishingBobber) {
        if (s_.fuse[e] != 0) mask |= bit_of(ed::fishing_hook::kHookedEntity);
        if (s_.biting(e)) mask |= bit_of(ed::fishing_hook::kBiting);
    } else if (s_.type[e] == entity_type::kEndCrystal) {
        if (s_.shot_flags[e] & crystal::kBeam) mask |= bit_of(ed::end_crystal::kBeamTarget);
        if (s_.shot_flags[e] & crystal::kNoBottom) mask |= bit_of(ed::end_crystal::kShowBottom);
    } else if (s_.type[e] == entity_type::kAreaEffectCloud) {
        if (s_.cloud_radius(e) != Store::kCloudRadius) mask |= bit_of(ed::area_effect_cloud::kRadius);
        if (s_.cloud_waits(e)) mask |= bit_of(ed::area_effect_cloud::kWaiting);
        if (const Cold* c = s_.cold(e); c && !c->particle.empty()) mask |= bit_of(ed::area_effect_cloud::kParticle);
    } else if (s_.type[e] == entity_type::kOminousItemSpawner) {
        if (!s_.item[e].empty()) mask |= bit_of(ed::ominous_item_spawner::kItem);
    } else if (const Hull* h = is_hull(s_.type[e]) ? s_.hulls.find(s_.slot[e]) : nullptr) {
        if (h->hurt) mask |= bit_of(ed::vehicle_entity::kIdHurt);
        if (h->hurt_dir != 1) mask |= bit_of(ed::vehicle_entity::kIdHurtdir);
        if (h->damage != 0.0f) mask |= bit_of(ed::vehicle_entity::kIdDamage);
        if (is_boat(s_.type[e])) {
            if (h->paddles[0]) mask |= bit_of(ed::abstract_boat::kIdPaddleLeft);
            if (h->paddles[1]) mask |= bit_of(ed::abstract_boat::kIdPaddleRight);
            if (h->bubble_time) mask |= bit_of(ed::abstract_boat::kIdBubbleTime);
        } else {
            if (h->display_block) mask |= bit_of(ed::abstract_minecart::kIdCustomDisplayBlock);
            if (h->offset_set && h->display_offset != cart_offset(s_.type[e]))
                mask |= bit_of(ed::abstract_minecart::kIdDisplayOffset);
            if (h->fuel) mask |= bit_of(ed::minecart_furnace::kIdFuel);
            if (!h->command.empty()) mask |= bit_of(ed::minecart_command_block::kIdCommandName);
            if (!h->last_output.empty()) mask |= bit_of(ed::minecart_command_block::kIdLastOutput);
        }
    }
    return mask;
}

// What a boat and a cart show of themselves (VehicleEntity and the classes below it).
u8* Tracker::put_hull(u8* p, u32 type, const Hull& h, u32 mask) {
    namespace vehicle = ed::vehicle_entity;
    if (mask & bit_of(vehicle::kIdHurt))
        p = cb::put_entity_varint(p, vehicle::kIdHurt, ed::serializer::kInt, static_cast<u32>(h.hurt));
    if (mask & bit_of(vehicle::kIdHurtdir))
        p = cb::put_entity_varint(p, vehicle::kIdHurtdir, ed::serializer::kInt, static_cast<u32>(h.hurt_dir));
    if (mask & bit_of(vehicle::kIdDamage)) p = cb::put_entity_float(p, vehicle::kIdDamage, h.damage);
    if (is_boat(type)) {
        namespace boat = ed::abstract_boat;
        if (mask & bit_of(boat::kIdPaddleLeft)) p = cb::put_entity_bool(p, boat::kIdPaddleLeft, h.paddles[0]);
        if (mask & bit_of(boat::kIdPaddleRight)) p = cb::put_entity_bool(p, boat::kIdPaddleRight, h.paddles[1]);
        if (mask & bit_of(boat::kIdBubbleTime))
            p = cb::put_entity_varint(p, boat::kIdBubbleTime, ed::serializer::kInt, static_cast<u32>(h.bubble_time));
        return p;
    }
    namespace cart = ed::abstract_minecart;
    if (mask & bit_of(cart::kIdCustomDisplayBlock))
        p = cb::put_entity_varint(p, cart::kIdCustomDisplayBlock, ed::serializer::kOptionalBlockState, h.display_block);
    if (mask & bit_of(cart::kIdDisplayOffset))
        p = cb::put_entity_varint(p, cart::kIdDisplayOffset, ed::serializer::kInt,
                                  static_cast<u32>(h.offset_set ? h.display_offset : cart_offset(type)));
    if (type == entity_type::kFurnaceMinecart && (mask & bit_of(ed::minecart_furnace::kIdFuel)))
        p = cb::put_entity_bool(p, ed::minecart_furnace::kIdFuel, h.fuel);
    if (type == entity_type::kCommandBlockMinecart) {
        namespace command = ed::minecart_command_block;
        // STRING: ByteBufCodecs.STRING_UTF8; COMPONENT: a tag - of none, the empty text ("CommonComponents.EMPTY").
        if (mask & bit_of(command::kIdCommandName)) {
            p = put_u8(put_u8(p, command::kIdCommandName), ed::serializer::kString);
            p = put_bytes(put_varint(p, static_cast<u32>(h.command.size())), h.command.data(), h.command.size());
        }
        if (mask & bit_of(command::kIdLastOutput)) {
            static constexpr u8 kNoText[3] = {8, 0, 0};
            const std::span<const u8> text = h.last_output.empty() ? std::span<const u8>(kNoText) : h.last_output;
            p = put_u8(put_u8(p, command::kIdLastOutput), ed::serializer::kComponent);
            p = put_bytes(p, text.data(), text.size());
        }
    }
    return p;
}

// What of gen::shown is among them: each as its serializer has it. (OPTIONAL_LIVING_ENTITY_REFERENCE: a bool, and the UUID.)
u8* Tracker::put_shown(u8* p, u32 e, u32 mask) const {
    namespace gs = proto::gen::shown;
    const gs::Of& of = gs::kOf[s_.type[e]];
    const std::vector<i64>& words = s_.cold(e)->shown;
    for (u32 i = 0; i < of.count; ++i) {
        const gs::Value& v = gs::kValues[of.first + i];
        if (!(mask & bit_of(v.accessor))) continue;
        const i64 now = words[v.at];
        switch (v.how) {
            case gs::kByte: p = cb::put_entity_byte(p, v.accessor, static_cast<u8>(now)); break;
            case gs::kBool: p = cb::put_entity_bool(p, v.accessor, now != 0); break;
            case gs::kVarint: p = cb::put_entity_varint(p, v.accessor, v.serializer, static_cast<u32>(now)); break;
            case gs::kLong: p = cb::put_entity_long(p, v.accessor, now); break;
            default:
                p = put_u8(put_u8(p, v.accessor), v.serializer);
                p = put_u8(p, now != 0);
                if (now != 0) p = put_uuid(p, Uuid{static_cast<u64>(words[v.at + 1u]), static_cast<u64>(words[v.at + 2u])});
                break;
        }
    }
    return p;
}

// Entries in accessor order, as SynchedEntityData walks its items. Accessor ids continue down
// the class hierarchy, so the ids past Entity's own mean different things for different types.
u8* Tracker::put_data(u8* p, u32 e, u32 mask, bool plain) const {
    const Cold* const c = s_.cold(e);
    const auto stack_view = [&] { return UNLIKELY(plain) ? item::plain_view(s_.item[e]) : item::view(s_.item[e]); };
    if (mask & bit_of(ed::entity::kSharedFlags)) p = cb::put_entity_byte(p, ed::entity::kSharedFlags, s_.shared_flags[e]);
    if (UNLIKELY(mask & bit_of(ed::entity::kAirSupply)))
        p = cb::put_entity_varint(p, ed::entity::kAirSupply, ed::serializer::kInt, static_cast<u32>(s_.air(e)));
    if (UNLIKELY(c != nullptr)) {
        if (mask & bit_of(ed::entity::kCustomName)) p = cb::put_entity_optional_component(p, ed::entity::kCustomName, c->name);
        if (mask & bit_of(ed::entity::kCustomNameVisible))
            p = cb::put_entity_bool(p, ed::entity::kCustomNameVisible, (c->bits & cold::kNameVisible) != 0);
        if (mask & bit_of(ed::entity::kSilent)) p = cb::put_entity_bool(p, ed::entity::kSilent, (c->bits & cold::kSilent) != 0);
    }
    if (mask & bit_of(ed::entity::kNoGravity))
        p = cb::put_entity_bool(p, ed::entity::kNoGravity, (s_.flags[e] & flag::kNoGravity) != 0);
    if (mask & bit_of(ed::entity::kPose)) p = cb::put_entity_varint(p, ed::entity::kPose, ed::serializer::kPose, s_.pose[e]);
    if (UNLIKELY(c != nullptr) && (mask & bit_of(ed::entity::kTicksFrozen)))
        p = cb::put_entity_varint(p, ed::entity::kTicksFrozen, ed::serializer::kInt, static_cast<u32>(c->ticks_frozen));
    // LivingEntity's own come before those of the classes below it. (A player is made with
    // setHealth(getMaxHealth()) while the synchronized default is 1: its health is always among
    // the values a viewer is sent.)
    if (UNLIKELY(mask & bit_of(ed::living_entity::kLivingEntityFlags)) && entity_type::kInfo[s_.type[e]].living)
        p = cb::put_entity_byte(p, ed::living_entity::kLivingEntityFlags, s_.living_flags[e]);
    if ((mask & bit_of(ed::living_entity::kHealth)) && entity_type::kInfo[s_.type[e]].living)
        p = cb::put_entity_float(p, ed::living_entity::kHealth, s_.health(e));
    // What its effects show: the particles of the visible ones, and whether those are all ambient.
    if (UNLIKELY(mask & (bit_of(ed::living_entity::kEffectParticles) | bit_of(ed::living_entity::kEffectAmbience))) &&
        entity_type::kInfo[s_.type[e]].living) {
        if (mask & bit_of(ed::living_entity::kEffectParticles))
            p = cb::put_entity_particles(p, ed::living_entity::kEffectParticles, s_.effects.particles(s_.slot[e]),
                                         fx::kColouredParticle);
        if (mask & bit_of(ed::living_entity::kEffectAmbience))
            p = cb::put_entity_bool(p, ed::living_entity::kEffectAmbience, c && (c->bits & cold::kEffectAmbience));
    }
    if (UNLIKELY(mask & bit_of(ed::living_entity::kArrowCount)) && entity_type::kInfo[s_.type[e]].living)
        p = cb::put_entity_varint(p, ed::living_entity::kArrowCount, ed::serializer::kInt, c ? c->arrows : 0u);
    if (UNLIKELY(mask & bit_of(ed::living_entity::kStingerCount)) && entity_type::kInfo[s_.type[e]].living)
        p = cb::put_entity_varint(p, ed::living_entity::kStingerCount, ed::serializer::kInt, c ? c->stingers : 0u);
    if (UNLIKELY(mask & bit_of(ed::living_entity::kSleepingPos)) && entity_type::kInfo[s_.type[e]].living)
        p = cb::put_entity_optional_block_pos(p, ed::living_entity::kSleepingPos, s_.sleeping(e),
                                              s_.sleeping(e) ? c->sleeping_pos : 0);
    if (UNLIKELY(c != nullptr)) {
        if (s_.type[e] == entity_type::kArmorStand) {  // ArmorStand.DATA_CLIENT_FLAGS: 4 arms, 8 no base plate, 16 marker
            if (mask & bit_of(ed::armor_stand::kClientFlags))
                p = cb::put_entity_byte(
                    p, ed::armor_stand::kClientFlags,
                    static_cast<u8>(((c->bits & cold::kShowArms) ? 4 : 0) | ((c->bits & cold::kNoBasePlate) ? 8 : 0) |
                                    ((c->bits & cold::kMarker) ? 16 : 0)));
            for (u32 i = 0; i < 6; ++i)
                if (mask & bit_of(ed::armor_stand::kHeadPose + i))
                    p = cb::put_entity_rotations(p, ed::armor_stand::kHeadPose + i, c->pose[i]);
            return p;
        }
        if (e >= s_.players() && entity_type::kInfo[s_.type[e]].mob) {
            if (mask & bit_of(ed::mob::kMobFlags))  // 1 NoAI, 2 left-handed, 4 aggressive
                p = cb::put_entity_byte(
                    p, ed::mob::kMobFlags,
                    static_cast<u8>(((c->bits & cold::kNoAi) ? 1 : 0) | ((c->bits & cold::kLeftHanded) ? 2 : 0) |
                                    ((c->monster & cold::kAggressive) ? 4 : 0)));
            // A shulker's: the face it sits on (EntityDataSerializers.DIRECTION: Direction.STREAM_CODEC, an id), how far
            // it is open, its colour - a DyeColor's id, or 16 for none.
            if (UNLIKELY(s_.type[e] == entity_type::kShulker)) {
                if (mask & bit_of(ed::shulker::kAttachFace))
                    p = cb::put_entity_varint(p, ed::shulker::kAttachFace, ed::serializer::kDirection, c->attach);
                if (mask & bit_of(ed::shulker::kPeek)) p = cb::put_entity_byte(p, ed::shulker::kPeek, c->state);
                if (mask & bit_of(ed::shulker::kColor))
                    p = cb::put_entity_byte(p, ed::shulker::kColor, c->variant ? static_cast<u8>(c->variant - 1) : u8{16});
                return p;
            }
            // What a villager and a zombie villager are, where a tag said it. (DATA_VILLAGER_DATA_FINALIZED, which vanilla sets
            // with it, is read by no client.)
            if (const u8 at = villager_data_of(s_.type[e]); UNLIKELY(at != kNoData) && (mask & bit_of(at)))
                p = cb::put_entity_villager_data(p, at, c->villager_type, c->villager_profession, std::max(c->villager_level, 1));
            // A monster's own, by its class (their accessors begin where Mob's end): a zombie that is a baby, or
            // shakes; a creeper's swelling - 1 or -1 -, charge and fuse; a spider at a wall; a skeleton that shakes; a
            // bogged that is shorn; a zoglin that is a baby; a snow golem's pumpkin; an iron golem a player built.
            if (const mobs::ClassMask classes = classes_of(s_.type[e]);
                UNLIKELY(classes & (mobs::kClassZombie | mobs::kClassCreeper | mobs::kClassSpider | mobs::kClassSkeleton |
                                    mobs::kClassBogged | mobs::kClassZoglin | mobs::kClassEnderman | mobs::kClassBlaze |
                                    mobs::kClassSnowGolem | mobs::kClassIronGolem))) {
                if (classes & mobs::kClassZombie) {
                    if (mask & bit_of(ed::zombie::kBaby))
                        p = cb::put_entity_bool(p, ed::zombie::kBaby, (c->monster & cold::kBabyZombie) != 0);
                    if (mask & bit_of(ed::zombie::kDrownedConversion))
                        p = cb::put_entity_bool(p, ed::zombie::kDrownedConversion, (c->monster & cold::kConverting) != 0);
                    if (mask & bit_of(ed::zombie::kFrostbiteConversion))
                        p = cb::put_entity_bool(p, ed::zombie::kFrostbiteConversion, (c->monster & cold::kFreezing) != 0);
                } else if (classes & mobs::kClassCreeper) {
                    if (mask & bit_of(ed::creeper::kSwellDir))
                        p = cb::put_entity_varint(p, ed::creeper::kSwellDir, ed::serializer::kInt,
                                                  (c->monster & cold::kSwelling) ? 1u : 0xFFFFFFFFu);
                    if (mask & bit_of(ed::creeper::kIsPowered))
                        p = cb::put_entity_bool(p, ed::creeper::kIsPowered, (c->monster & cold::kPowered) != 0);
                    if (mask & bit_of(ed::creeper::kIsIgnited))
                        p = cb::put_entity_bool(p, ed::creeper::kIsIgnited, (c->monster & cold::kIgnited) != 0);
                } else if (classes & mobs::kClassSpider) {
                    if (mask & bit_of(ed::spider::kFlags))
                        p = cb::put_entity_byte(p, ed::spider::kFlags, (c->monster & cold::kClimbing) ? 1 : 0);
                } else if (classes & mobs::kClassSkeleton) {
                    if (mask & bit_of(ed::skeleton::kStrayConversion))
                        p = cb::put_entity_bool(p, ed::skeleton::kStrayConversion, (c->monster & cold::kConverting) != 0);
                } else if (classes & mobs::kClassBogged) {
                    if (mask & bit_of(ed::bogged::kSheared))
                        p = cb::put_entity_bool(p, ed::bogged::kSheared, (c->monster & cold::kSheared) != 0);
                } else if (classes & mobs::kClassEnderman) {
                    // (EntityDataSerializers.OPTIONAL_BLOCK_STATE: "VarInt.write(output, Block.getId(state))", or 0
                    // for none - air's id, which nothing carries.)
                    if (mask & bit_of(ed::enderman::kCarryState))
                        p = cb::put_entity_varint(p, ed::enderman::kCarryState, ed::serializer::kOptionalBlockState, c->carried);
                    if (mask & bit_of(ed::enderman::kCreepy))
                        p = cb::put_entity_bool(p, ed::enderman::kCreepy, (c->monster & cold::kCreepy) != 0);
                    if (mask & bit_of(ed::enderman::kStaredAt))
                        p = cb::put_entity_bool(p, ed::enderman::kStaredAt, (c->monster & cold::kStaredAt) != 0);
                } else if (classes & mobs::kClassBlaze) {  // Blaze.DATA_FLAGS_ID: 1 charged
                    if (mask & bit_of(ed::blaze::kFlags))
                        p = cb::put_entity_byte(p, ed::blaze::kFlags, (c->monster & cold::kCharged) ? 1 : 0);
                } else if (classes & mobs::kClassSnowGolem) {  // SnowGolem.DATA_PUMPKIN_ID: 16 with its pumpkin, 0 without
                    if (mask & bit_of(ed::snow_golem::kPumpkin))
                        p = cb::put_entity_byte(p, ed::snow_golem::kPumpkin, (c->monster & cold::kSheared) ? 0 : 16);
                } else if (classes & mobs::kClassIronGolem) {  // IronGolem.DATA_FLAGS_ID: 1 built by a player
                    if (mask & bit_of(ed::iron_golem::kFlags))
                        p = cb::put_entity_byte(p, ed::iron_golem::kFlags, (c->monster & cold::kPlayerCreated) ? 1 : 0);
                } else if (mask & bit_of(ed::zoglin::kBaby)) {
                    p = cb::put_entity_bool(p, ed::zoglin::kBaby, (c->monster & cold::kBabyZombie) != 0);
                }
                return p;
            }
            // AgeableMob: is it a baby, is it kept one. A farm animal: its variant and its sound variant, each a
            // registry id (CowVariant.STREAM_CODEC ...: holderRegistry) - a mooshroom's an int - and a sheep's wool.
            if (entity_type::kInfo[s_.type[e]].ageable) {
                if (mask & bit_of(ed::ageable_mob::kBaby)) p = cb::put_entity_bool(p, ed::ageable_mob::kBaby, c->age < 0);
                if (mask & bit_of(ed::ageable_mob::kAgeLocked))
                    p = cb::put_entity_bool(p, ed::ageable_mob::kAgeLocked, (c->bits & cold::kAgeLocked) != 0);
            } else if (UNLIKELY(mask & bit_of(ed::ageable_mob::kBaby)) && s_.type[e] == entity_type::kFrog) {
                // (A frog is never young - canBeABaby -, but it has the value, which AgeableMob.setAge sets by its age
                // alone: Game::finalize_animal.)
                p = cb::put_entity_bool(p, ed::ageable_mob::kBaby, c->age < 0);
            }
            // What is ridden with an item on a stick: ItemBasedSteering's boost time; and a strider that shivers.
            if (UNLIKELY(s_.type[e] == entity_type::kPig || s_.type[e] == entity_type::kStrider)) {
                if (mask & bit_of(ed::pig::kBoostTime))
                    p = cb::put_entity_varint(p, ed::pig::kBoostTime, ed::serializer::kInt, static_cast<u32>(c->boost_time));
                if ((mask & bit_of(ed::strider::kSuffocating)) && s_.type[e] == entity_type::kStrider)
                    p = cb::put_entity_bool(p, ed::strider::kSuffocating, (c->mount & mount::kSuffocating) != 0);
            }
            if (const Variants v = variants_of(s_.type[e]); v.data != kNoData) {
                if (mask & bit_of(v.data))
                    p = cb::put_entity_varint(p, v.data, v.serializer, c->variant ? c->variant - 1u : v.standard);
                if (v.sound_data != kNoData && (mask & bit_of(v.sound_data)))
                    p = cb::put_entity_varint(p, v.sound_data, v.sound_serializer, c->sound ? c->sound - 1u : v.sound_standard);
            }
            if ((mask & bit_of(ed::sheep::kWool)) && s_.type[e] == entity_type::kSheep)
                p = cb::put_entity_byte(p, ed::sheep::kWool, c->wool);
            // An armadillo's state: an id (Armadillo.ArmadilloState.STREAM_CODEC: ByteBufCodecs.idMapper).
            if ((mask & bit_of(ed::armadillo::kArmadilloState)) && s_.type[e] == entity_type::kArmadillo)
                p = cb::put_entity_varint(p, ed::armadillo::kArmadilloState, ed::serializer::kArmadilloState, c->state);
            // A polar bear that stands up: PolarBear.DATA_STANDING_ID.
            if ((mask & bit_of(ed::polar_bear::kStanding)) && s_.type[e] == entity_type::kPolarBear)
                p = cb::put_entity_bool(p, ed::polar_bear::kStanding, (c->monster & cold::kStanding) != 0);
            // A horse's: AbstractHorse.DATA_ID_FLAGS; whether a donkey, a mule, a llama has a chest; how much a llama carries,
            // and its coat; whether a camel, or its husk, dashes, and when it lay down or stood up.
            if (UNLIKELY(is_horse(s_.type[e]))) {
                if (mask & bit_of(ed::abstract_horse::kIdFlags))
                    p = cb::put_entity_byte(p, ed::abstract_horse::kIdFlags, c->horse);
                if (is_chested_horse(s_.type[e]) && (mask & bit_of(ed::abstract_chested_horse::kIdChest)))
                    p = cb::put_entity_bool(p, ed::abstract_chested_horse::kIdChest, (c->mount & mount::kChest) != 0);
                if (is_llama(s_.type[e])) {
                    if (mask & bit_of(ed::llama::kStrength))
                        p = cb::put_entity_varint(p, ed::llama::kStrength, ed::serializer::kInt,
                                                  static_cast<u32>(c->llama_strength));
                    if (mask & bit_of(ed::llama::kVariant))
                        p = cb::put_entity_varint(p, ed::llama::kVariant, ed::serializer::kInt,
                                                  static_cast<u32>(c->horse_variant));
                } else if (is_camel(s_.type[e])) {
                    if (mask & bit_of(ed::camel::kDash))
                        p = cb::put_entity_bool(p, ed::camel::kDash, (c->mount & mount::kDash) != 0);
                    if (mask & bit_of(ed::camel::kLastPoseChangeTick))
                        p = cb::put_entity_long(p, ed::camel::kLastPoseChangeTick, c->last_pose_tick);
                }
            }
            // What may be tame: TamableAnimal.DATA_FLAGS_ID - it sits, it is somebody's -, and whose it is.
            if (UNLIKELY(is_tamable(s_.type[e]))) {
                if (mask & bit_of(ed::tamable_animal::kFlags)) p = cb::put_entity_byte(p, ed::tamable_animal::kFlags, c->tame);
                if (mask & bit_of(ed::tamable_animal::kOwneruuid))
                    p = cb::put_entity_optional_reference(p, ed::tamable_animal::kOwneruuid, c->owner.some, c->owner.id);
            }
            if ((mask & bit_of(ed::horse::kIdTypeVariant)) && s_.type[e] == entity_type::kHorse)
                p = cb::put_entity_varint(p, ed::horse::kIdTypeVariant, ed::serializer::kInt, static_cast<u32>(c->horse_variant));
            // Who goes into a bucket: what it is one of - an int -, and that it was in one; a tadpole that is kept one.
            if (const Bucketed of = bucketed_of(s_.type[e]); UNLIKELY(of.is_one)) {
                if (of.figure != kNoData && (mask & bit_of(of.figure)))
                    p = cb::put_entity_varint(p, of.figure, ed::serializer::kInt,
                                              static_cast<u32>(c->figure) + static_cast<u32>(of.standard));
                if (of.from_bucket != kNoData && (mask & bit_of(of.from_bucket)))
                    p = cb::put_entity_bool(p, of.from_bucket, c->from_bucket);
                if (s_.type[e] == entity_type::kTadpole && (mask & bit_of(ed::tadpole::kAgeLocked)))
                    p = cb::put_entity_bool(p, ed::tadpole::kAgeLocked, (c->bits & cold::kAgeLocked) != 0);
            }
            // A hoglin that is safe from becoming a zoglin: Hoglin.DATA_IMMUNE_TO_ZOMBIFICATION.
            if ((mask & bit_of(ed::hoglin::kImmuneToZombification)) && s_.type[e] == entity_type::kHoglin)
                p = cb::put_entity_bool(p, ed::hoglin::kImmuneToZombification, (c->monster & cold::kImmuneToZombification) != 0);
            // A sniffer's state: an id (Sniffer.State.STREAM_CODEC: ByteBufCodecs.idMapper) - and the tick its digging gives
            // a seed at.
            if (UNLIKELY(s_.type[e] == entity_type::kSniffer)) {
                if (mask & bit_of(ed::sniffer::kState))
                    p = cb::put_entity_varint(p, ed::sniffer::kState, ed::serializer::kSnifferState, c->state);
                if (mask & bit_of(ed::sniffer::kDropSeedAtTick))
                    p = cb::put_entity_varint(p, ed::sniffer::kDropSeedAtTick, ed::serializer::kInt,
                                              static_cast<u32>(c->drop_seed_at));
            }
            // What a dragon is about: EnderDragon.DATA_PHASE, an EnderDragonPhase's id (Cold::state: and one).
            if ((mask & bit_of(ed::ender_dragon::kPhase)) && s_.type[e] == entity_type::kEnderDragon)
                p = cb::put_entity_varint(p, ed::ender_dragon::kPhase, ed::serializer::kInt, c->state ? c->state - 1u : 10u);
            // A goat's: whether it screams, and which of its horns it has.
            if (UNLIKELY(s_.type[e] == entity_type::kGoat)) {
                if (mask & bit_of(ed::goat::kIsScreamingGoat))
                    p = cb::put_entity_bool(p, ed::goat::kIsScreamingGoat, (c->state & goat::kScreaming) != 0);
                if (mask & bit_of(ed::goat::kHasLeftHorn))
                    p = cb::put_entity_bool(p, ed::goat::kHasLeftHorn, !(c->state & goat::kNoLeftHorn));
                if (mask & bit_of(ed::goat::kHasRightHorn))
                    p = cb::put_entity_bool(p, ed::goat::kHasRightHorn, !(c->state & goat::kNoRightHorn));
            }
            // A creaking's: whether it may move, is after somebody, falls to pieces - and the block its heart is
            // (OPTIONAL_BLOCK_POS).
            if (UNLIKELY(s_.type[e] == entity_type::kCreaking)) {
                if (mask & bit_of(ed::creaking::kCanMove))
                    p = cb::put_entity_bool(p, ed::creaking::kCanMove, !(c->state & creaking::kFrozen));
                if (mask & bit_of(ed::creaking::kIsActive))
                    p = cb::put_entity_bool(p, ed::creaking::kIsActive, (c->state & creaking::kActive) != 0);
                if (mask & bit_of(ed::creaking::kIsTearingDown))
                    p = cb::put_entity_bool(p, ed::creaking::kIsTearingDown, (c->state & creaking::kTearingDown) != 0);
                if (mask & bit_of(ed::creaking::kHomePos))
                    p = cb::put_entity_optional_block_pos(p, ed::creaking::kHomePos, (c->state & creaking::kHasHome) != 0,
                                                          proto::pack_block_pos(c->home_pos[0], c->home_pos[1], c->home_pos[2]));
            }
            // What a frog's tongue is out for (OPTIONAL_UNSIGNED_INT: "VarInt.write(output, value.orElse(-1) + 1)"): an
            // entity's id and one, 0 for nothing.
            if ((mask & bit_of(ed::frog::kTongueTarget)) && s_.type[e] == entity_type::kFrog)
                p = cb::put_entity_varint(p, ed::frog::kTongueTarget, ed::serializer::kOptionalUnsignedInt,
                                          c->tongue_target != 0 ? static_cast<u32>(c->tongue_target) + 1 : 0);
            return p;
        }
    }
    if (s_.type[e] == entity_type::kItem) {
        if (mask & bit_of(ed::item_entity::kItem)) p = cb::put_entity_item(p, ed::item_entity::kItem, stack_view());
        return p;
    }
    if (s_.type[e] == entity_type::kTnt) {  // its block state is always the default one, TNT: never sent
        if (mask & bit_of(ed::primed_tnt::kFuse))
            p = cb::put_entity_varint(p, ed::primed_tnt::kFuse, ed::serializer::kInt, static_cast<u32>(s_.fuse[e]));
        return p;
    }
    if (s_.type[e] == entity_type::kExperienceOrb) {  // its value: which of the eleven orbs a client draws
        if (mask & bit_of(ed::experience_orb::kValue))
            p = cb::put_entity_varint(p, ed::experience_orb::kValue, ed::serializer::kInt, static_cast<u32>(s_.fuse[e]));
        return p;
    }
    if (s_.type[e] == entity_type::kFallingBlock) {
        if (mask & bit_of(ed::falling_block::kStartPos))
            p = cb::put_entity_block_pos(p, ed::falling_block::kStartPos, s_.start_pos[e]);
        return p;
    }
    if (is_arrow(s_.type[e])) {
        if (mask & bit_of(ed::abstract_arrow::kIdFlags))
            p = cb::put_entity_byte(p, ed::abstract_arrow::kIdFlags, s_.shot_flags[e] & (shot::kCritical | shot::kNoPhysics));
        if (mask & bit_of(ed::abstract_arrow::kPierceLevel))
            p = cb::put_entity_byte(p, ed::abstract_arrow::kPierceLevel, static_cast<u8>(s_.block_state[e]));
        if (mask & bit_of(ed::abstract_arrow::kInGround))
            p = cb::put_entity_bool(p, ed::abstract_arrow::kInGround, (s_.shot_flags[e] & shot::kInGround) != 0);
        if ((mask & bit_of(ed::arrow::kIdEffectColor)) && s_.type[e] == entity_type::kArrow)
            p = cb::put_entity_varint(p, ed::arrow::kIdEffectColor, ed::serializer::kInt, static_cast<u32>(s_.fuse[e]));
        if (UNLIKELY(s_.type[e] == entity_type::kTrident)) {
            if (mask & bit_of(ed::thrown_trident::kIdLoyalty))
                p = cb::put_entity_byte(p, ed::thrown_trident::kIdLoyalty, static_cast<u8>(s_.trident_loyalty(e)));
            if (mask & bit_of(ed::thrown_trident::kIdFoil))
                p = cb::put_entity_bool(p, ed::thrown_trident::kIdFoil, s_.trident_foil(e));
        }
        return p;
    }
    if (is_thrown_item(s_.type[e])) {
        if (mask & bit_of(ed::throwable_item_projectile::kItemStack))
            p = cb::put_entity_item(p, ed::throwable_item_projectile::kItemStack, stack_view());
        return p;
    }
    if (s_.type[e] == entity_type::kSmallFireball || s_.type[e] == entity_type::kFireball) {
        if (mask & bit_of(ed::fireball::kItemStack)) p = cb::put_entity_item(p, ed::fireball::kItemStack, stack_view());
        return p;
    }
    if (s_.type[e] == entity_type::kWitherSkull) {
        if (mask & bit_of(ed::wither_skull::kDangerous))
            p = cb::put_entity_bool(p, ed::wither_skull::kDangerous, s_.dangerous(e));
        return p;
    }
    if (s_.type[e] == entity_type::kCushion) {
        if (mask & bit_of(ed::cushion::kColor))
            p = cb::put_entity_varint(p, ed::cushion::kColor, ed::serializer::kDyeColor, static_cast<u32>(s_.fuse[e]));
        return p;
    }
    if (hangs(s_.type[e])) {
        if (mask & bit_of(ed::hanging_entity::kDirection))
            p = cb::put_entity_varint(p, ed::hanging_entity::kDirection, ed::serializer::kDirection, s_.hung_dir(e));
        if (is_frame(s_.type[e])) {
            if (mask & bit_of(ed::item_frame::kItem)) p = cb::put_entity_item(p, ed::item_frame::kItem, stack_view());
            if (mask & bit_of(ed::item_frame::kRotation))
                p = cb::put_entity_varint(p, ed::item_frame::kRotation, ed::serializer::kInt, static_cast<u32>(s_.fuse[e]));
        } else if (mask & bit_of(ed::painting::kPaintingVariant)) {
            // PaintingVariant.STREAM_CODEC, "ByteBufCodecs.holder(PAINTING_VARIANT, DIRECT_STREAM_CODEC)": its number and one
            p = cb::put_entity_varint(p, ed::painting::kPaintingVariant, ed::serializer::kPaintingVariant,
                                      static_cast<u32>(s_.fuse[e]) + 1);
        }
        return p;
    }
    if (s_.type[e] == entity_type::kFireworkRocket) {
        namespace rocket = ed::firework_rocket_entity;
        if (mask & bit_of(rocket::kIdFireworksItem)) p = cb::put_entity_item(p, rocket::kIdFireworksItem, stack_view());
        if (mask & bit_of(rocket::kAttachedToTarget))
            p = cb::put_entity_varint(p, rocket::kAttachedToTarget, ed::serializer::kOptionalUnsignedInt,
                                      static_cast<u32>(s_.fuse[e]));
        if (mask & bit_of(rocket::kShotAtAngle))
            p = cb::put_entity_bool(p, rocket::kShotAtAngle, (s_.shot_flags[e] & shot::kAtAngle) != 0);
        return p;
    }
    if (s_.type[e] == entity_type::kFishingBobber) {
        if (mask & bit_of(ed::fishing_hook::kHookedEntity))
            p = cb::put_entity_varint(p, ed::fishing_hook::kHookedEntity, ed::serializer::kInt, static_cast<u32>(s_.fuse[e]));
        if (mask & bit_of(ed::fishing_hook::kBiting)) p = cb::put_entity_bool(p, ed::fishing_hook::kBiting, s_.biting(e));
        return p;
    }
    if (s_.type[e] == entity_type::kEndCrystal) {
        u64 at = 0;
        const bool beam = s_.crystal_beam(e, at);
        if (mask & bit_of(ed::end_crystal::kBeamTarget))
            p = cb::put_entity_optional_block_pos(p, ed::end_crystal::kBeamTarget, beam, at);
        if (mask & bit_of(ed::end_crystal::kShowBottom))
            p = cb::put_entity_bool(p, ed::end_crystal::kShowBottom, s_.crystal_bottom(e));
        return p;
    }
    if (s_.type[e] == entity_type::kOminousItemSpawner) {
        if (mask & bit_of(ed::ominous_item_spawner::kItem))
            p = cb::put_entity_item(p, ed::ominous_item_spawner::kItem, stack_view());
        return p;
    }
    if (s_.type[e] == entity_type::kAreaEffectCloud) {
        if (mask & bit_of(ed::area_effect_cloud::kRadius))
            p = cb::put_entity_float(p, ed::area_effect_cloud::kRadius, s_.cloud_radius(e));
        if (mask & bit_of(ed::area_effect_cloud::kWaiting))
            p = cb::put_entity_bool(p, ed::area_effect_cloud::kWaiting, s_.cloud_waits(e));
        if ((mask & bit_of(ed::area_effect_cloud::kParticle)) && c && !c->particle.empty())
            p = cb::put_entity_particle(p, ed::area_effect_cloud::kParticle, c->particle);
        return p;
    }
    if (UNLIKELY(is_hull(s_.type[e]))) return put_hull(p, s_.type[e], s_.hull(e), mask);
    if (mask & bit_of(ed::avatar::kPlayerMainHand))
        p = cb::put_entity_varint(p, ed::avatar::kPlayerMainHand, ed::serializer::kHumanoidArm, s_.main_hand[e]);
    if (mask & bit_of(ed::avatar::kPlayerModeCustomisation))
        p = cb::put_entity_byte(p, ed::avatar::kPlayerModeCustomisation, s_.skin_parts[e]);
    if (UNLIKELY(mask & bit_of(ed::player::kPlayerAbsorption)) && e < s_.players())
        p = cb::put_entity_float(p, ed::player::kPlayerAbsorption, s_.absorption(e));
    if (UNLIKELY(mask & bit_of(ed::player::kScore)) && e < s_.players())
        p = cb::put_entity_varint(p, ed::player::kScore, ed::serializer::kInt, static_cast<u32>(s_.score(e)));
    // OPTIONAL_UNSIGNED_INT: "ByteBufCodecs.VAR_INT", what it is and one, and 0 for none.
    for (u32 side = 0; side < 2; ++side)
        if (UNLIKELY(mask & bit_of(ed::player::kShoulderParrotLeft + side)) && e < s_.players()) {
            const Cold* worn = s_.cold(e);
            p = cb::put_entity_varint(p, ed::player::kShoulderParrotLeft + side, ed::serializer::kOptionalUnsignedInt,
                                      worn ? worn->shoulder_parrot[side] : 0);
        }
    return p;
}

// ---------------------------------------------------------------------------- attributes

// ClientboundUpdateAttributesPacket of these attributes of `e`: of each its base and every
// modifier it has, in the order they came (AttributeInstance.getModifiers). The attributes in
// the order of their ids - vanilla's is that of a set of objects, another every run.
void Tracker::write_attributes(u32 e, u64 attributes, base::ByteBuf& to) {
    const Attributes& at = s_.attrs;
    const u32 slot = s_.slot[e];
    usize bound = 0;
    u32 count = 0;
    for (u64 left = attributes; left; left &= left - 1, ++count) {
        bound += cb::kAttributeBound;
        at.each_modifier(slot, static_cast<u32>(std::countr_zero(left)), false,
                         [&](std::string_view id, double, u32) { bound += cb::attribute_modifier_bound(id); });
    }
    if (!count) return;
    data_.clear();
    u8* const entries = data_.reserve(bound);
    u8* p = entries;
    for (u64 left = attributes; left; left &= left - 1) {
        const u32 a = static_cast<u32>(std::countr_zero(left));
        u32 modifiers = 0;
        at.each_modifier(slot, a, false, [&](std::string_view, double, u32) { ++modifiers; });
        p = cb::put_attribute(p, a, at.base(slot, a), modifiers);
        at.each_modifier(slot, a, false,
                         [&](std::string_view id, double amount, u32 op) { p = cb::put_attribute_modifier(p, id, amount, op); });
    }
    write_packet(to, threshold_, cb::UpdateAttributes{s_.net_id(e), count, {entries, static_cast<usize>(p - entries)}});
}

// Is anybody beside itself told of `e` what its own client is (set_cameras)? Of those who see it: "sendToTrackingPlayersAndSelf"
// - one that is not shown it yet, for its chunk is still to come, is told all of it with its bundle.
bool Tracker::watched(u32 e) const {
    if (LIKELY(!cameras_) || !(looks_ || s_.mounted(e))) return false;
    for (u32 w = 0, np = s_.players(); w < np; ++w)
        if (cameras_[w] == e && sees(w, e)) return true;
    return false;
}

// ServerEntity.sendDirtyEntityData, of the attributes: "attributes = getAttributesToSync(); if
// (!attributes.isEmpty()) sendToTrackingPlayersAndSelf(new ClientboundUpdateAttributesPacket(id,
// attributes)); attributes.clear()" - but those who merely see it are told the ones a client
// reads of what it sees (entity::kShown), and the entity's own client all of them.
void Tracker::sync_attributes(u32 e) {
    const u32 slot = s_.slot[e];
    const u64 dirty = s_.attrs.to_sync(slot);
    s_.attrs.synced(slot);
    if (const u64 shown = dirty & kShown; shown && sent_[e].viewers) write_attributes(e, shown, arena_);
    if (dirty && (e < s_.players() || UNLIKELY(watched(e)))) {
        const u32 at = own_.len;
        write_attributes(e, dirty, own_);
        self_.push_back({e, at, own_.len - at, true});
    }
}

void Tracker::write_data(u32 e, u32 mask, base::ByteBuf& to, bool plain) {
    data_.clear();
    const Cold* const c = s_.cold(e);
    u8* entries =
        data_.reserve(kDataEntriesMax + 2 + item_bound(item::view(s_.item[e])) +
                      (c ? c->name.size() + 4 + c->particle.size() + 2 : 0) + 7 + 9 * s_.effects.particles(s_.slot[e]).size() +
                      (UNLIKELY(s_.type[e] == entity_type::kCommandBlockMinecart)
                           ? s_.hull(e).command.size() + s_.hull(e).last_output.size() + 16
                           : 0));
    u8* end = put_data(entries, e, mask, plain);
    if (UNLIKELY(c != nullptr && !c->shown.empty())) end = put_shown(end, e, mask);
    write_packet(to, threshold_, cb::SetEntityData{s_.net_id(e), {entries, static_cast<usize>(end - entries)}});
}

void Tracker::values(u32 e, Values& out) {
    out.bytes.clear();
    base::ByteBuf one;
    const u32 mask = non_default(e);
    for (u32 bit = 0; bit < 32; ++bit) {
        out.ends[bit] = static_cast<u32>(out.bytes.size());
        if (!(mask >> bit & 1)) continue;  // (what its type is made with: as good as said)
        one.clear();
        write_data(e, 1u << bit, one);
        out.bytes.insert(out.bytes.end(), one.data, one.data + one.len);
    }
    out.ends[32] = static_cast<u32>(out.bytes.size());
}

u32 Tracker::changed_since(u32 e, const Values& before) {
    Values now;
    values(e, now);
    u32 changed = 0;
    for (u32 bit = 0; bit < 32; ++bit) {
        const auto of = [bit](const Values& v) {
            return std::span<const u8>(v.bytes).subspan(v.ends[bit], v.ends[bit + 1] - v.ends[bit]);
        };
        const std::span<const u8> was = of(before), is = of(now);
        if (!std::equal(was.begin(), was.end(), is.begin(), is.end())) changed |= 1u << bit;
    }
    return changed;
}

// ---------------------------------------------------------------------------- equipment

void Tracker::write_equipment(u32 e, const item::ItemStack* stacks, u32 slots, base::ByteBuf& to, u32 plain) {
    cb::EquipmentEntry entries[item::equip::kCount];
    u32 n = 0;
    for (u32 slot = 0; slot < item::equip::kCount; ++slot)
        if (slots & (1u << slot))
            entries[n++] = {static_cast<u8>(slot),
                            plain & (1u << slot) ? item::plain_view(stacks[slot]) : item::view(stacks[slot])};
    const cb::SetEquipment all{s_.net_id(e), {entries, n}};
    if (LIKELY(all.bound() + 16 <= proto::kMaxFrame)) {
        write_packet(to, threshold_, all);
    } else {  // heavy stacks, more than one frame holds: a packet a slot
        for (u32 i = 0; i < n; ++i) write_packet(to, threshold_, cb::SetEquipment{all.id, {entries + i, 1}});
    }
}

// ---------------------------------------------------------------------------- what has a size

namespace {

// Those that show the stack they are (put_data) - as the same value, whichever they are, but for a frame, which has it behind the
// way it faces. (An arrow keeps a stack too, the one it is picked up as: nobody is told of that, and the value of this number is
// its flags.)
constexpr u32 kStackData = bit_of(ed::item_entity::kItem);
static_assert(ed::item_entity::kItem == ed::throwable_item_projectile::kItemStack &&
              ed::item_entity::kItem == ed::eye_of_ender::kItemStack && ed::item_entity::kItem == ed::fireball::kItemStack &&
              ed::item_entity::kItem == ed::firework_rocket_entity::kIdFireworksItem &&
              ed::item_entity::kItem == ed::ominous_item_spawner::kItem);
bool shows_stack(u32 type) {
    return type == entity_type::kItem || is_thrown_item(type) || type == entity_type::kSmallFireball ||
           type == entity_type::kFireball || type == entity_type::kFireworkRocket || type == entity_type::kOminousItemSpawner ||
           is_frame(type);
}
constexpr u32 stack_data(u32 type) { return is_frame(type) ? bit_of(ed::item_frame::kItem) : kStackData; }

// The synchronized values among an entity's parts, and the other way round.
constexpr u32 data_of(u32 parts, u32 type) {
    return (parts & Purses::kName ? bit_of(ed::entity::kCustomName) : 0) | (parts & Purses::kStack ? stack_data(type) : 0);
}
constexpr u32 kSizedData = data_of(Purses::kName | Purses::kStack, entity_type::kItem) | stack_data(entity_type::kItemFrame);
u32 parts_of(u32 data, u32 type) {
    return (data & bit_of(ed::entity::kCustomName) ? Purses::kName : 0) |
           ((data & stack_data(type)) && shows_stack(type) ? Purses::kStack : 0);
}

bool is_heavy(u32 part, u32 bytes) { return bytes > (part == Purses::kName ? Tracker::kHeavyBytes : item::kHeavyPatchBytes); }

}  // namespace

u32 Tracker::part_bytes(u32 e, u32 part) const {
    static_assert(Purses::kSlots == (1u << item::equip::kCount) - 1 && Purses::kNobody == kNone);
    if (part & Purses::kSlots)
        return equip_[e] == kNone ? 0 : item::patch_bytes(equipment_[equip_[e]].slot[static_cast<u32>(std::countr_zero(part))]);
    if (part == Purses::kName) {
        const Cold* c = s_.cold(e);
        return c ? static_cast<u32>(c->name.size()) : 0;
    }
    return shows_stack(s_.type[e]) ? item::patch_bytes(s_.item[e]) : 0;
}

Tracker::Sizes Tracker::sizes(u32 e, u32 parts) const {
    Sizes z;
    if (equip_[e] == kNone) parts &= ~Purses::kSlots;
    for (; parts; parts &= parts - 1) {
        const u32 part = parts & (0u - parts), bytes = part_bytes(e, part);
        if (LIKELY(!bytes)) continue;
        z.sized |= part;
        if (is_heavy(part, bytes))
            z.heavy |= part;
        else
            z.light += bytes;
    }
    return z;
}

// A player's own for what it wears; else that of who made the entity, or changed it.
u32 Tracker::purse_of(u32 e, bool heavy) const {
    return e < s_.players() ? s_.slot[e] : purse_of(by_[e], floor_int(s_.x[e]) >> 4, floor_int(s_.z[e]) >> 4, heavy);
}

// These parts of the entity are owed: to everyone who sees it (kNone), or to who has come to see it, by its seat.
void Tracker::owe(u32 e, u32 parts, u32 seat) {
    static_assert((1u << Purses::kParts) - 1 == (Purses::kSlots | Purses::kName | Purses::kStack));
    if (owing_[e] == kNone) {
        if (owings_free_.empty()) {
            owing_[e] = static_cast<u32>(owings_.size());
            owings_.emplace_back();
        } else {
            owing_[e] = owings_free_.back();
            owings_free_.pop_back();
        }
        std::fill_n(owings_[owing_[e]].debt, Purses::kParts, kNone);
    }
    u32* debt = owings_[owing_[e]].debt;
    const Handle who = s_.handle(e);
    const u32 ground = purses_.ground(floor_int(s_.x[e]) >> 4, floor_int(s_.z[e]) >> 4, true);
    for (; parts; parts &= parts - 1) {
        const u32 part = parts & (0u - parts), bytes = part_bytes(e, part);
        u32& known = debt[std::countr_zero(part)];
        known = purses_.owe(known, {who, part, bytes, purse_of(e, is_heavy(part, bytes)), ground}, seat);
    }
}

// ...and these are owed no more: whoever sees it is told them with everybody else, or there is nothing left to tell.
void Tracker::owe_no_more(u32 e, u32 parts) {
    if (LIKELY(owing_[e] == kNone)) return;
    const u32* debt = owings_[owing_[e]].debt;
    const Handle who = s_.handle(e);
    bool still = false;
    for (u32 k = 0; k < Purses::kParts; ++k) {
        if (!purses_.find(debt[k], who, 1u << k)) continue;  // (it never was, or has been told)
        if (parts & (1u << k))
            purses_.forgive(debt[k]);
        else
            still = true;
    }
    if (still) return;
    owings_free_.push_back(owing_[e]);
    owing_[e] = kNone;
}

// Its viewers have swapped what is in its hands. Who was still owed what the one held has put something else into the other for
// it, and is owed what that one holds now: the same stack.
void Tracker::swap_owed_hands(u32 e) {
    constexpr u32 kMain = item::equip::kMainhand, kOff = item::equip::kOffhand;
    u32* debt = owings_[owing_[e]].debt;
    const Handle who = s_.handle(e);
    const bool main = purses_.find(debt[kMain], who, 1u << kMain), off = purses_.find(debt[kOff], who, 1u << kOff);
    if (main) purses_.becomes(debt[kMain], 1u << kOff);
    if (off) purses_.becomes(debt[kOff], 1u << kMain);
    std::swap(debt[kMain], debt[kOff]);
}

// Parts of an entity have changed. What comes back of them is not to be told now: it is owed to everyone who sees it - what is
// heavy, and with an empty purse whatever has a size. (Of a stack that is its components: what it is, and how many, is told.)
u32 Tracker::parts_changed(u32 e, u32 parts) {
    const u32 viewers = sent_[e].viewers;
    if (!viewers) {  // nobody is told now, or owed anything: none of it is written
        owe_no_more(e, parts);
        return parts;
    }
    const Sizes z = sizes(e, parts);
    const u32 held = UNLIKELY(z.light) && !purses_.pay(purse_of(e, false), Purses::copies(z.light, viewers)) ? z.sized : z.heavy;
    if (UNLIKELY(held)) owe(e, held, kNone);
    owe_no_more(e, parts & ~held);
    return held;
}

i64 Tracker::tell_owed(Purses::Debt& d, i64 most, base::ByteBuf* const* outs) {
    const u32 e = s_.resolve(d.what);
    looking_.clear();
    if (LIKELY(e != kNone) && sent_[e].viewers)
        for (u32 w = 0, np = s_.players(); w < np; ++w)
            if (sees(w, e) && d.owes(s_.slot[w])) looking_.push_back(w);
    if (looking_.empty()) {
        d.done = true;
        return 0;
    }
    i64 spent = 0;
    std::span<const u8> packets(d.framed);
    if (packets.empty()) {
        scratch_.clear();
        if (!(d.part & Purses::kSlots))
            write_data(e, data_of(d.part, s_.type[e]), scratch_);
        else if (equip_[e] != kNone)
            write_equipment(e, equipment_[equip_[e]].slot, d.part, scratch_);
        packets = {scratch_.data, scratch_.len};
        spent = static_cast<i64>(Purses::framing(d.bytes));
    }
    return spent + purses_.hand_out(d, looking_, s_.slot, packets, most - spent, outs);
}

void Tracker::broadcast(u32 e, std::span<const u8> framed, base::ByteBuf* const* outs) {
    if (!sent_[e].viewers) return;
    const u32 np = s_.players(), word = e >> 6;
    const u64 bit = 1ull << (e & 63);
    for (u32 p = 0; p < np; ++p)  // one word per player: sends of this kind are rare next to a tick
        if (row(p)[word] & bit) outs[p]->append(framed.data(), framed.size());
}

void Tracker::show_equipment(u32 e, const item::ItemStack* now, base::ByteBuf* const* outs) {
    namespace equip = item::equip;
    // collectEquipmentChanges: the slots whose stack is not the one viewers know (ItemStack.matches).
    u32 changed = 0;
    if (equip_[e] == kNone) {
        for (u32 slot = 0; slot < equip::kCount; ++slot) changed |= static_cast<u32>(!now[slot].empty()) << slot;
        if (!changed) return;  // shows nothing, as before
        if (!equipment_free_.empty()) {
            equip_[e] = equipment_free_.back();
            equipment_free_.pop_back();
        } else {
            equip_[e] = static_cast<u32>(equipment_.size());
            equipment_.emplace_back();
        }
    }
    Equipment& shown = equipment_[equip_[e]];
    for (u32 slot = 0; slot < equip::kCount; ++slot)
        changed |= static_cast<u32>(!item::matches(shown.slot[slot], now[slot])) << slot;
    if (!changed) return;

    base::ByteBuf& packets = scratch_;
    packets.clear();
    // handleHandSwap: both hands changed, each into what the other was - viewers get an event
    // and swap the two themselves.
    constexpr u32 kHands = (1u << equip::kMainhand) | (1u << equip::kOffhand);
    if ((changed & kHands) == kHands && item::matches(now[equip::kMainhand], shown.slot[equip::kOffhand]) &&
        item::matches(now[equip::kOffhand], shown.slot[equip::kMainhand])) {
        write_packet(packets, threshold_, cb::EntityEvent{s_.net_id(e), cb::EntityEvent::kSwapHands});
        changed &= ~kHands;
        shown.slot[equip::kMainhand] = now[equip::kMainhand];
        shown.slot[equip::kOffhand] = now[equip::kOffhand];
        if (UNLIKELY(owing_[e] != kNone)) swap_owed_hands(e);
    }
    if (changed) {      // handleEquipmentChanges
        u32 other = 0;  // ...of which these hold another item than before, or another number of it
        for (u32 slot = 0; slot < equip::kCount; ++slot) {
            if (!(changed & (1u << slot))) continue;
            other |=
                static_cast<u32>(shown.slot[slot].item() != now[slot].item() || shown.slot[slot].count() != now[slot].count())
                << slot;
            shown.slot[slot] = now[slot];
        }
        if (acting_) by_[e] = acting_;  // (who puts something on an armor stand pays for it. A player's own is its own.)
        // What is owed is a stack's components. Until they come, viewers see the item without them - or with those it had, where
        // nothing else about it has changed.
        const u32 held = parts_changed(e, changed);
        if (const u32 slots = changed & ~(held & ~other); slots && sent_[e].viewers)
            write_equipment(e, shown.slot, slots, packets, held);
    }
    if (packets.len) broadcast(e, {packets.data, packets.len}, outs);  // (all of it may be owed)
}

void Tracker::drop_equipment(u32 e) {
    if (equip_[e] == kNone) return;
    equipment_[equip_[e]] = {};
    equipment_free_.push_back(equip_[e]);
    equip_[e] = kNone;
}

// ---------------------------------------------------------------------------- A: visibility

// ServerEntity.addPairing: the bundle a player gets when an entity enters its view. It describes
// the entity as its viewers know it (position base, last sent rotation), so that the deltas they
// all get from now on apply to the newcomer too. Encoded once per entity and tick, however many
// players it appears to (a player joining a crowd appears to everyone at once).
// What a player decided the size of is paid for by whoever that was; and what is heavy of it, or cannot be paid, is not in the
// bundle, but owed the newcomer: the entity is there, if without its name for now, and what it holds without its components.
void Tracker::pair(u32 w, u32 e, base::ByteBuf& out) {
    if (!bundle_of_[e]) {
        bundled_.push_back({e, sizes(e, Purses::kSlots | Purses::kName | Purses::kStack)});
        bundle_of_[e] = static_cast<u32>(bundled_.size());
    }
    Bundle& b = bundled_[bundle_of_[e] - 1];
    // (One viewer more: four for the first, which cost what one does.)
    const u64 cost = Purses::copies(b.sizes.light, b.paid + 1) - Purses::copies(b.sizes.light, b.paid);
    const bool bare = UNLIKELY(cost != 0) && !purses_.pay(purse_of(e, false), cost);
    b.paid += !bare;
    const u32 held = bare ? b.sizes.sized : b.sizes.heavy;
    if (!b.len[bare]) {
        b.at[bare] = bundles_.len;
        write_bundle(e, held);
        b.len[bare] = bundles_.len - b.at[bare];
    }
    out.append(bundles_.data + b.at[bare], b.len[bare]);
    if (UNLIKELY(held)) owe(e, held, s_.slot[w]);
    if (UNLIKELY(is_frame(s_.type[e])) && !s_.item[e].empty()) frames_shown_.emplace_back(s_.slot[w], s_.slot[e]);
    // Who looks through it is told the rest as well (see set_cameras).
    if (UNLIKELY(cameras_ && cameras_[w] == e))
        write_attributes(e, s_.attrs.touched(s_.slot[e]) & attr::kSyncable & ~kShown, out);
    row(w)[e >> 6] |= 1ull << (e & 63);
    ++sent_[e].viewers;
    ++stats_.added;
    if (UNLIKELY(tells_seen_[s_.type[e]])) sightings_.push_back({s_.slot[w], s_.slot[e], true});
}

// The bundle, onto bundles_, for one who is owed these parts of it: without its name, and with stacks that are only what they are
// and how many. (Never without a stack: a client takes away an item that lies on the ground and is none, with its next tick -
// ItemEntity.tick begins "if (getItem().isEmpty()) discard()", on either side -, and what comes for it later finds nothing.)
void Tracker::write_bundle(u32 e, u32 owed) {
    const Sent& t = sent_[e];
    write_packet(bundles_, threshold_, cb::BundleDelimiter{});
    // Entity.getAddEntityPacket's `data`: of a falling block its state (FallingBlockEntity), of what flies the
    // id of who shot it, while that is there (Projectile: "owner == null ? 0 : owner.getId()").
    u32 data = 0;
    if (s_.type[e] == entity_type::kFallingBlock) {
        data = s_.block_state[e];
    } else if (UNLIKELY(is_arrow(s_.type[e]) || is_thrown_item(s_.type[e]) || s_.type[e] == entity_type::kShulkerBullet ||
                        is_hurting(s_.type[e]) || s_.type[e] == entity_type::kFireworkRocket ||
                        s_.type[e] == entity_type::kLlamaSpit)) {
        if (const u32 owner = s_.resolve(s_.shot_owner(e)); owner != kNone && !(s_.flags[owner] & flag::kGone))
            data = static_cast<u32>(s_.net_id(owner));
    } else if (UNLIKELY(s_.type[e] == entity_type::kFishingBobber)) {
        // (FishingHook.getAddEntityPacket: "owner == null ? this.getId() : owner.getId()". A client takes one away at once whose
        // owner it does not know, or is no player: recreateFromPacket.)
        const u32 owner = s_.resolve(s_.shot_owner(e));
        data = static_cast<u32>(s_.net_id(owner != kNone && !(s_.flags[owner] & flag::kGone) ? owner : e));
    } else if (UNLIKELY(s_.type[e] == entity_type::kWarden)) {
        // (Warden.getAddEntityPacket: "hasPose(Pose.EMERGING) ? 1 : 0" - its client has it come up from the first.)
        data = s_.pose[e] == pose::kEmerging ? 1 : 0;
    }
    double at[3] = {t.bx, t.by, t.bz};
    if (UNLIKELY(hangs(s_.type[e]))) {
        // ItemFrame, Painting.getAddEntityPacket: "new ClientboundAddEntityPacket(this, getDirection().get3DDataValue(),
        // getPos())" - the corner of the block it is in, and where it is on that its client works out.
        corner_of(s_.hung_at(e), at[0], at[1], at[2]);
        data = s_.hung_dir(e);
    } else if (UNLIKELY(s_.type[e] == entity_type::kLeashKnot)) {
        // LeashFenceKnotEntity.getAddEntityPacket: "new ClientboundAddEntityPacket(this, 0, getPos())" - that corner too.
        for (double& v : at) v = std::floor(v);
    }
    write_packet(
        bundles_, threshold_,
        cb::AddEntity{s_.net_id(e), s_.uuid[e], s_.type[e], at[0], at[1], at[2], t.mx, t.my, t.mz, t.pitch, t.yaw, t.head, data});
    if (const u32 mask = non_default(e) & ~data_of(owed & Purses::kName, s_.type[e]))
        write_data(e, mask, bundles_, (owed & Purses::kStack) != 0);
    // sendPairingData: "new ClientboundUpdateAttributesPacket(id, getSyncableAttributes())" -
    // every instance that exists and clients are told of; of those, what a viewer is told.
    if (const u64 attributes = s_.attrs.touched(s_.slot[e]) & attr::kSyncable & kShown; UNLIKELY(attributes))
        write_attributes(e, attributes, bundles_);
    if (equip_[e] != kNone) {  // sendPairingData: every slot that holds something
        const item::ItemStack* shown = equipment_[equip_[e]].slot;
        u32 slots = 0;
        for (u32 slot = 0; slot < item::equip::kCount; ++slot) slots |= static_cast<u32>(!shown[slot].empty()) << slot;
        if (slots) write_equipment(e, shown, slots, bundles_, owed);
    }
    if (UNLIKELY(s_.mounted(e))) {  // ...who sits on it, and with whom it sits on what it sits on
        if (!s_.riding.passengers(s_.slot[e]).empty()) write_passengers(e, bundles_);
        if (const u32 on = s_.riding.vehicle(s_.slot[e]); on != Riding::kNobody) write_passengers(s_.by_slot(on), bundles_);
    }
    // "if (entity instanceof Leashable leashable && leashable.isLeashed()) new ClientboundSetEntityLinkPacket(entity,
    // leashable.getLeashHolder())": the last of it. (Whoever holds it may be nobody this client sees: it waits for that one.)
    if (UNLIKELY(!s_.leads.none()))
        if (const Lead* lead = s_.leads.find(s_.slot[e]); lead && lead->held())
            write_packet(bundles_, threshold_, cb::SetEntityLink{s_.net_id(e), lead->net_id});
    write_packet(bundles_, threshold_, cb::BundleDelimiter{});
}

// ServerEntity.removePairing
void Tracker::unpair(u32 w, u32 e, base::ByteBuf& out) {
    write_packet(out, threshold_, cb::RemoveEntity{s_.net_id(e)});
    row(w)[e >> 6] &= ~(1ull << (e & 63));
    --sent_[e].viewers;
    ++stats_.removed;
    if (UNLIKELY(tells_seen_[s_.type[e]])) sightings_.push_back({s_.slot[w], s_.slot[e], false});
}

// ChunkMap.isChunkTracked, for a player that still has chunks to be sent: is the chunk the entity
// stands in one of them? (What is in range lies in the view: only a chunk that waits can fail this.)
bool Tracker::chunk_sent(u32 w, u32 e) const {
    const PendingChunks& p = pending_[w];
    const u32 dx = static_cast<u32>((floor_int(s_.x[e]) >> 4) - p.x0), dz = static_cast<u32>((floor_int(s_.z[e]) >> 4) - p.z0);
    if (dx >= p.side || dz >= p.side) return true;
    const u32 i = dz * p.side + dx;
    return !((p.bits[i >> 6] >> (i & 63)) & 1);
}

// The player moved: every entity may have entered or left its view.
void Tracker::full_row(u32 w, base::ByteBuf& out) {
    const u32 n = s_.size(), nwords = (n + 63) / 64;
    // The players - the first rows, and whatever shares their last word: one scan.
    const u32 pwords = (s_.players() + 63) / 64;
    const u32 scanned = std::min(pwords * 64, n);
    visible_words(s_.x, s_.z, range2_, pwords, s_.x[w], s_.z[w], view2_[w], vis_.data());
    vis_[w >> 6] &= ~(1ull << (w & 63));                                       // nobody is shown itself
    if (scanned == n && (n & 63)) vis_[pwords - 1] &= (1ull << (n & 63)) - 1;  // rows past the end
    if (UNLIKELY(hiding_)) {                                                   // ...and no player that is not shown to this one
        if (s_.flags[w] & flag::kGone)
            std::fill_n(vis_.data(), pwords, 0);  // (out of the level: nothing at all - what shares the players' words too)
        else
            for (u32 e = 0, np = s_.players(); e < np; ++e)
                if (!shown_to(w, e)) vis_[e >> 6] &= ~(1ull << (e & 63));
    }
    if (UNLIKELY(pending_ && pending_[w].count)) {  // ...and nobody that stands in a chunk still to come
        for (u32 k = 0; k < pwords; ++k) {
            for (u64 bits = vis_[k]; bits; bits &= bits - 1) {
                const u32 e = k * 64 + static_cast<u32>(std::countr_zero(bits));
                if (!chunk_sent(w, e)) vis_[k] &= ~(1ull << (e & 63));
            }
        }
    }
    u64* seen = row(w);
    for (u32 k = 0; k < pwords; ++k) {
        const u64 diff = vis_[k] ^ seen[k];
        if (LIKELY(!diff)) continue;
        for (u64 gone = diff & seen[k]; gone; gone &= gone - 1) unpair(w, k * 64 + static_cast<u32>(std::countr_zero(gone)), out);
        for (u64 came = diff & vis_[k]; came; came &= came - 1) pair(w, k * 64 + static_cast<u32>(std::countr_zero(came)), out);
    }
    if (scanned == n) return;
    // Everything else. What it sees may have left its range...
    for (u32 k = pwords; k < nwords; ++k) {
        for (u64 bits = seen[k]; bits; bits &= bits - 1) {
            const u32 e = k * 64 + static_cast<u32>(std::countr_zero(bits));
            if (!in_range(w, e)) unpair(w, e, out);
        }
    }
    // ...and what has come into range stands in one of the cells the range touches.
    // (r is whole blocks, so floor(x +- r) = floor(x) +- r: no entity within r is outside these cells.)
    const i32 x = floor_int(s_.x[w]), z = floor_int(s_.z[w]), r = view_[w];
    grid_.for_each(Grid::cell_of(x - r), Grid::cell_of(z - r), Grid::cell_of(x + r), Grid::cell_of(z + r), [&](u32 e) {
        if (e < scanned || ((seen[e >> 6] >> (e & 63)) & 1)) return;
        if (in_range(w, e)) pair(w, e, out);
    });
}

// The player stood still: only the entities that moved can have changed for it.
void Tracker::partial_row(u32 w, base::ByteBuf& out) {
    const u64* seen = row(w);
    for (const u32 e : changed_) {
        if (e == w) continue;
        const bool visible = in_range(w, e);
        if (visible == static_cast<bool>((seen[e >> 6] >> (e & 63)) & 1)) continue;
        if (visible)
            pair(w, e, out);
        else
            unpair(w, e, out);
    }
}

// ---------------------------------------------------------------------------- B: encode

// ServerEntity.sendChanges for one entity, into the arena. Everything it writes goes to all
// viewers; the ranges recorded in self_ also go to the entity's own client
// (sendToTrackingPlayersAndSelf). Not ported: the minecarts of the experiment (NewMinecartBehavior) - and paths of more than one
// step (what a living entity that bounces off a slime block is sent as).
HOT void Tracker::send_changes(u32 e) {
    Sent& t = sent_[e];
    u16 f = s_.flags[e];
    u32 dirty = s_.dirty[e];
    if (UNLIKELY(dirty & kPassengersDirty)) {  // who sits on it, first of all and whether anything else is due or not
        if (s_.riding.take_change(s_.slot[e])) write_passengers(e, arena_);
        s_.dirty[e] = dirty &= ~kPassengersDirty;
    }
    if (f & flag::kLiving) t.since_step = static_cast<i16>(std::min<i32>(t.since_step + 1, INT16_MAX));  // updateTracking

    // Entity.syncPosition (a bounce) brings the next update forward to this tick:
    // tickCount = updateInterval.nextInterval(tickCount). (For a living entity vanilla records
    // a step of its path instead - SteppedInterpolationTracker.updateTracking; paths of more
    // than one step are not sent here, so that bounce goes out with the next update.)
    if (UNLIKELY(f & flag::kSyncPosition)) {
        if (!(f & flag::kLiving)) {
            t.tick_count = t.period ? (t.tick_count / t.period) * t.period + t.period : 0;
            if (t.period) t.to_next = 0;
        }
        f = static_cast<u16>(f & ~flag::kSyncPosition);
        s_.flags[e] = f;
    }
    const bool due = t.to_next == 0;  // UpdateInterval.test(tickCount)
    if (t.to_next != kNever) t.to_next = due ? static_cast<u8>(t.period - 1) : static_cast<u8>(t.to_next - 1);
    if (due | ((f & flag::kNeedsSync) != 0) | (dirty != 0)) {
        const i32 id = s_.net_id(e);
        const u8 yaw = pack_degrees(s_.yaw[e]), pitch = pack_degrees(s_.pitch[e]);
        const bool rotated = yaw != t.yaw || pitch != t.pitch;
        const bool on_ground = (f & flag::kOnGround) != 0;
        double x = s_.x[e], y = s_.y[e], z = s_.z[e];
        if (UNLIKELY(s_.type[e] == entity_type::kPainting)) corner_of(s_.hung_at(e), x, y, z);
        // Who sits on something is where that is: its client puts it there, and it is told how it is turned, and no more.
        const bool rides = UNLIKELY((f & flag::kMounted) != 0) && s_.riding.vehicle(s_.slot[e]) != Riding::kNobody;
        t.teleport_delay += !rides;
        // InterpolationTracker.getPositionPath: a living entity reports one step that took the
        // ticks since its last update; before its first update, and for everything else, a point.
        u32 ticks = 0;
        if (f & flag::kLiving) {
            ticks = t.since_step > 0 ? static_cast<u32>(t.since_step) : 0;
            t.since_step = 0;
        }
        // "PositionPath.stepped(List.copyOf(trackedSteps), entity.needsSync)": is its client to begin the way at once, whatever
        // it has still to go of the one before? (Of a path alone: a point says nothing of it.)
        const bool at_once = (f & flag::kNeedsSync) != 0;
        const double ox = x - t.bx, oy = y - t.by, oz = z - t.bz;
        // "if (entity instanceof AbstractArrow) packet = createMovePacket(position, yRotn, xRotn, true, true)": an
        // arrow is told where it is and how it is turned with every update, moved or not - one in the ground too.
        const bool arrow = UNLIKELY(is_arrow(s_.type[e]));
        const bool send_position =
            arrow || ox * ox + oy * oy + oz * oz >= kPositionTolerance || t.tick_count % kForcedPositionPeriod == 0;

        // createMovePacket decides; the velocity goes out in front of whatever it decided.
        enum { kNothing, kPos, kPosRot, kRot, kSync } kind = kNothing;
        i64 dx = 0, dy = 0, dz = 0;
        if (rides) {
            t.was |= kWasRiding;
            if (rotated) kind = kRot;
        } else if (t.teleport_delay > kForcedTeleportPeriod || t.was != on_ground || (f & flag::kPrecise)) {
            static_assert(kWasOnGround == 1);
            t.was = on_ground;
            t.teleport_delay = 0;
            kind = kSync;
        } else if (send_position) {
            dx = delta_units(x) - delta_units(t.bx);
            dy = delta_units(y) - delta_units(t.by);
            dz = delta_units(z) - delta_units(t.bz);
            kind = !delta_fits(dx, dy, dz) || full_precision_required(f, s_.type[e], x, z, dx, dz) ? kSync
                   : rotated || arrow                                                              ? kPosRot
                                                                                                   : kPos;
        } else if (rotated) {
            kind = kRot;
        }
        // "if (entity.needsSync || trackDelta || entity instanceof LivingEntity living && living.isFallFlying())": where one that
        // glides leans to and how wide it spreads its wings a client makes out of how fast it goes.
        if (!rides &&
            ((f & (flag::kNeedsSync | flag::kTrackDeltas)) || UNLIKELY((s_.shared_flags[e] >> shared_flag::kFallFlying) & 1))) {
            const double vx = s_.vx[e], vy = s_.vy[e], vz = s_.vz[e];
            const double ax = t.mx - vx, ay = t.my - vy, az = t.mz - vz;
            const double diff = ax * ax + ay * ay + az * az;
            if (diff > kMotionTolerance || (diff > 0 && vx * vx + vy * vy + vz * vz == 0)) {
                t.mx = vx;
                t.my = vy;
                t.mz = vz;
                // "if (entity instanceof AbstractHurtingProjectile projectile)": with what it speeds up by, in one bundle.
                if (UNLIKELY(is_hurting(s_.type[e]))) {
                    const Cold* c = s_.cold(e);
                    write_packet(arena_, threshold_, cb::BundleDelimiter{});
                    write_packet(arena_, threshold_, cb::SetEntityMotion{id, vx, vy, vz});
                    write_packet(arena_, threshold_, cb::ProjectilePower{id, c ? c->power : 0.1});
                    write_packet(arena_, threshold_, cb::BundleDelimiter{});
                } else {
                    write_packet(arena_, threshold_, cb::SetEntityMotion{id, vx, vy, vz});
                }
            }
        }
        switch (kind) {
            case kPos:
                write_packet(arena_, threshold_,
                             cb::MoveEntityPos{id, on_ground, ticks, at_once, static_cast<i16>(dx), static_cast<i16>(dy),
                                               static_cast<i16>(dz)});
                break;
            case kPosRot:
                write_packet(arena_, threshold_,
                             cb::MoveEntityPosRot{id, on_ground, ticks, at_once, static_cast<i16>(dx), static_cast<i16>(dy),
                                                  static_cast<i16>(dz), yaw, pitch});
                break;
            case kRot: write_packet(arena_, threshold_, cb::MoveEntityRot{id, on_ground, yaw, pitch}); break;
            case kSync:
                write_packet(
                    arena_, threshold_,
                    cb::EntityPositionSync{id, ticks, at_once, x, y, z, s_.yaw[e], s_.pitch[e], s_.head_yaw[e], on_ground});
                // "lastSentYHeadRot = Mth.packDegrees(positionSyncPacket.yHeadRot())": said with it, and not once more below.
                t.head = pack_degrees(s_.head_yaw[e]);
                break;
            case kNothing: break;
        }
        if (dirty) {  // sendDirtyEntityData
            // (What is not told now is owed to those who see it: a name, the components of a stack.)
            u32 later = 0, owed = 0;
            if (UNLIKELY(dirty & kSizedData)) {
                if (const u32 parts = parts_of(dirty, s_.type[e])) owed = parts_changed(e, parts);
                later = data_of(owed & Purses::kName, s_.type[e]);
            }
            // Its air is its own client's to know, and of whoever looks through it: the one thing
            // a client reads it for is the bubbles over the hotbar of the player it shows (Hud).
            // Vanilla tells everyone who sees it, tick after tick while it is under water.
            const u32 own_bits = dirty & bit_of(ed::entity::kAirSupply);
            if (const u32 shown = dirty & ~(own_bits | later)) {
                const u32 at = arena_.len;
                write_data(e, shown, arena_, (owed & Purses::kStack) != 0);
                if (e < s_.players()) self_.push_back({e, at, arena_.len - at, false});
            }
            if (own_bits && (e < s_.players() || UNLIKELY(watched(e)))) {
                const u32 at = own_.len;
                write_data(e, own_bits, own_);
                self_.push_back({e, at, own_.len - at, true});
            }
            s_.dirty[e] = 0;
        }
        if (UNLIKELY(f & flag::kAttrSync)) {  // ...and its attributes behind its data
            f = static_cast<u16>(f & ~flag::kAttrSync);
            sync_attributes(e);
        }
        if (kind == kPos || kind == kPosRot || kind == kSync || rides) {
            t.bx = x;
            t.by = y;
            t.bz = z;
        }
        if (kind == kPosRot || kind == kRot || kind == kSync) {
            t.yaw = yaw;
            t.pitch = pitch;
        }
        const u8 head = pack_degrees(s_.head_yaw[e]);
        if (head != t.head) {
            t.head = head;
            write_packet(arena_, threshold_, cb::RotateHead{id, head});
        }
        s_.flags[e] = static_cast<u16>(f & ~flag::kNeedsSync);
    }
    ++t.tick_count;
    if (UNLIKELY(f & flag::kSyncVelocity)) {
        s_.flags[e] &= static_cast<u16>(~flag::kSyncVelocity);
        const u32 at = arena_.len;
        write_packet(arena_, threshold_, cb::SetEntityMotion{s_.net_id(e), s_.vx[e], s_.vy[e], s_.vz[e]});
        if (e < s_.players()) self_.push_back({e, at, arena_.len - at, false});
    }
}

// ---------------------------------------------------------------------------- C: fan out

// Copy the packets of every entity whose bit is set. The arena is in entity order, so a run of
// set bits [a, b) is one contiguous range of it: a player that sees everyone costs two copies,
// not one per entity. Short ranges (one entity's move is 11..20 bytes) are copied as one fixed
// 32-byte block: both buffers have that much slack, and it avoids a call into memcpy.
HOT void Tracker::fan_out(const u64* bits, u32 n, base::ByteBuf& out) {
    const u32* off = off_.data();
    const u8* arena = arena_.data;
    const auto copy = [&](u32 a, u32 b) {
        const u32 len = off[b] - off[a];
        if (!len) return;
        u8* p = out.reserve(len);
        if (len <= 32)
            _mm256_storeu_si256(reinterpret_cast<__m256i*>(p),
                                _mm256_loadu_si256(reinterpret_cast<const __m256i*>(arena + off[a])));
        else
            std::memcpy(p, arena + off[a], len);
        out.len += len;
        stats_.fanout_bytes += len;
    };
    const u32 nwords = (n + 63) / 64;
    u32 start = kNone;  // first entity of the open run
    for (u32 k = 0; k < nwords; ++k) {
        const u64 w = bits[k];
        if (start == kNone ? w == 0 : w == ~0ull) continue;  // the run state does not change in this word
        for (u32 pos = 0; pos < 64;) {
            if (start == kNone) {
                const u64 rest = w >> pos;
                if (!rest) break;
                pos += static_cast<u32>(std::countr_zero(rest));
                start = k * 64 + pos;
            } else {
                const u64 rest = ~w >> pos;  // zeros shifted in from the top end the search, not the run
                if (!rest) break;
                pos += static_cast<u32>(std::countr_zero(rest));
                copy(start, k * 64 + pos);
                start = kNone;
            }
        }
    }
    if (start != kNone) copy(start, n);  // bits past n are never set, so this is a run up to the last entity
}

// ---------------------------------------------------------------------------- tick

void Tracker::look(base::ByteBuf* const* outs) {
    const u32 n = s_.size(), np = s_.players();
    stats_ = {};
    fresh_.clear();  // (each of them is marked as moved)

    // A. Which pairs have to be looked at: ChunkMap.tick re-evaluates an entity when its section
    // changed, ChunkMap.move when a player sent a movement packet; both are in kMoved or found here.
    changed_.clear();
    find_hiding();
    for (u32 e = 0; e < n; ++e) {
        const u64 sec = section_of(s_.x[e], s_.y[e], s_.z[e]);
        if (UNLIKELY((sec != section_[e]) | ((s_.flags[e] & flag::kMoved) != 0))) {
            if (e >= np && sec != section_[e]) regrid(e, section_[e], sec);
            section_[e] = sec;
            changed_.push_back(e);
        }
    }
    if (!changed_.empty()) {
        for (u32 w = 0; w < np; ++w) {
            if (s_.flags[w] & flag::kMoved)
                full_row(w, *outs[w]);
            else
                partial_row(w, *outs[w]);
        }
        for (const u32 e : changed_) s_.flags[e] &= static_cast<u16>(~flag::kMoved);
        drop_bundles();
    }
}

void Tracker::show_new(base::ByteBuf* const* outs) {
    if (LIKELY(fresh_.empty())) return;
    const u32 np = s_.players();
    find_hiding();
    for (const Handle h : fresh_) {
        const u32 e = s_.resolve(h);
        if (e == kNone) continue;  // (it came and went)
        if (const u64 sec = section_of(s_.x[e], s_.y[e], s_.z[e]); sec != section_[e])
            regrid(e, section_[e], sec), section_[e] = sec;
        for (u32 w = 0; w < np; ++w)
            if (!sees(w, e) && in_range(w, e)) pair(w, e, *outs[w]);
        s_.flags[e] &= static_cast<u16>(~flag::kMoved);
    }
    fresh_.clear();
    drop_bundles();
}

void Tracker::tell(base::ByteBuf* const* outs) {
    show_new(outs);
    const u32 n = s_.size(), np = s_.players();

    // B. Every entity says what changed, once.
    arena_.clear();
    own_.clear();
    self_.clear();
    off_.resize(n + 1);
    for (u32 e = 0; e < n; ++e) {
        off_[e] = arena_.len;
        send_changes(e);
        stats_.updated += arena_.len != off_[e];
    }
    off_[n] = arena_.len;
    arena_.reserve(32);  // fan_out reads fixed 32-byte blocks: keep that much readable past the end

    // C. ...and every player gets the bytes of what it sees.
    if (arena_.len)
        for (u32 w = 0; w < np; ++w) fan_out(row(w), n, *outs[w]);
    for (const Self& self : self_) {
        const u8* bytes = (self.own ? own_ : arena_).data + self.off;
        if (self.entity < np) outs[self.entity]->append(bytes, self.len);
        // Who looks through it, or rides it, is told what its own client is - once it is shown it at all: one that comes back on
        // what it rides has no chunk of it yet, and is told all of it then (watched).
        if (UNLIKELY(self.own && cameras_) && (looks_ || s_.mounted(self.entity)))
            for (u32 w = 0; w < np; ++w)
                if (cameras_[w] == self.entity && w != self.entity && sees(w, self.entity)) outs[w]->append(bytes, self.len);
    }
}

}  // namespace entity
