// SPDX-License-Identifier: GPL-3.0-or-later
// What a game event is told to, and what a vibration is on its way: the data of server/game_events.cpp (GameEventDispatcher)
// and server/vibrations.cpp (VibrationSystem). docs/conventions/game-events.md says how the two are used.
#pragma once

#include <immintrin.h>

#include <algorithm>
#include <bit>
#include <vector>

#include "base/types.hpp"
#include "entity/store.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

namespace events = proto::gen::game_event;  // the ids: game_event(events::kStep, ...)

// GameEvent.Context.sourceEntity, as whoever heard of it may ask of it later. Vanilla keeps the entity itself, gone or not:
// a snowball is no more by the time its landing has reached a sensor, and the shrieker the sensor wakes asks who threw it.
// So what may be asked of one that is gone is taken down as the event is posted.
struct EventSource {
    bool there = false;         // (else null: nobody did it)
    bool has_owner = false;     // VibrationInfo.projectileOwnerUuid: whose shot it is
    bool has_player = false;    // SculkShriekerBlockEntity.tryGetPlayer of it: it, or whose shot or whose item it is
    bool living = false;        // it is a LivingEntity (of one read from a tag: not known, and asked of whoever has its uuid)
    entity::Handle entity = 0;  // 0: read from a tag, and looked up by its uuid
    // SculkShriekerBlockEntity.getLastDamagingEntity, of what hangs, and of an armor stand, as it dies: who broke it (0: nobody).
    // The event is of what died; a shrieker and a warden ask that for this one, and nobody else does.
    entity::Handle broken_by = 0;
    Uuid uuid{}, owner{}, player{};
};

// VibrationInfo: something that was heard.
struct Vibration {
    static constexpr u8 kNone = 0xFF;
    u8 event = kNone;    // proto::gen::game_event, kNone: null
    float distance = 0;  // from where it was to who heard it
    double pos[3] = {0, 0, 0};
    EventSource source;
    bool any() const { return event != kNone; }
};

// VibrationSystem.Data: what is on its way to one that listens, and what it will take next.
struct Vibrations {
    Vibration now;        // currentVibration
    i32 travel = 0;       // travelTimeInTicks: the ticks until it is there
    bool reload = false;  // reloadVibrationParticle: it was read from a tag, and nobody has been shown it yet
    // VibrationSelector: of what one tick brings the nearest is taken, and of two as near the one of the higher frequency.
    Vibration next;
    i64 next_tick = 0;
};

// WardenSpawnTracker: how often a player has been warned that a warden comes (server/blocks/sculk_shriekers.cpp), and is kept.
struct Warnings {
    i32 since = 0;     // ticksSinceLastWarning
    i32 level = 0;     // warningLevel: nought to four - but what a file said, until it changes
    i32 cooldown = 0;  // cooldownTicks: the ticks until he may be warned again
};

// One that is ticked, as the order of its tick goes by: which it was is told by `made` - an entry may be another's by now.
struct AwakeEar {
    u64 made;
    u32 entry;
};

// The block entity of a sculk sensor or a sculk shrieker (SculkSensorBlockEntity, SculkShriekerBlockEntity), beside its Gadget -
// whose `value` is its entry of Game::ears_ and one, and whose kept tag holds its components.
struct Ear {
    u32 gadget = ~0u;    // its Gadget; ~0: a free entry
    bool awake = false;  // something is on its way to it, or will be: it is ticked (Game::awake_ears_)
    i32 number = 0;      // lastVibrationFrequency; a shrieker's warningLevel (each any int: a tag says it)
    u64 made = 0;        // block entities tick in the order they were made
    Vibrations heard;
};

// What a mob that listens keeps behind its mind (ClassHooks::ear): its VibrationSystem.Data - and where its listener is on
// record.
struct MobEar {
    Vibrations heard;
    // DynamicGameEventListener.lastSection, by its height: the section its ears were in as the mob last came into another
    // (ServerLevel.EntityCallbacks.onSectionChange), and which that was. Ears that a step up has taken over the next border stay
    // where they are on record: what is told no nearer than that border is not told to them.
    static constexpr i32 kNowhere = INT32_MIN;
    i32 feet = kNowhere, listed = kNowhere;
    void goes(i32 feet_now, i32 ears_now) {
        if (UNLIKELY(feet_now != feet)) feet = feet_now, listed = ears_now;
    }
};

// What a mob that listens is told of (ClassHooks::can_hear, told): the event, where it was, and GameEvent.Context's entity - who
// is a row, or kNone: nobody, or somebody who is gone by now (`gone`: who lived - dead, as good as always).
struct Told {
    u32 event;
    double x, y, z;
    proto::BlockPos at;  // BlockPos.containing(sourcePosition)
    u32 who;
    bool gone;
};
// What has come to one (ClassHooks::heard): VibrationSystem.User.onReceiveVibration(level, pos, event, sourceEntity,
// projectileOwner, receivingDistance). Who is not here is kNone.
struct Heard {
    u32 event;
    proto::BlockPos at;
    u32 who, owner;
    float distance;
};

// Who listens, by where they are (EuclideanGameEventListenerRegistry: a list a section). Asked with every step anybody takes,
// and by a hand's click in the middle of as many as a /fill sets, so what is asked of all of them is little:
//   * a list for each kind of them - an event is looked for among those that could hear it, and if there are none it is over;
//   * a map of 64 by 64 chunks, folded over the world, a bit a column: "nobody about" is three words of it;
//   * a list a section and kind, with how far each listens NOW (`reach`: its radius squared; no further than what it has chosen
//     already in this tick; or -1: it is busy, and hears nothing before it is through). Sixteen are asked at once.
// So one that is busy costs a sixteenth of a comparison, and one that is not is asked once for all - what it hears makes it busy.
// The order within a section is nobody's to see: each hears for itself (and catalysts are told in the order of `came`).
//
// Those that go about with a mob (DynamicGameEventListener) are kinds of their own in the same map of columns, and listed by
// their column alone: where in it its ears are, and whether they are busy, the mob is asked - they are few, and elsewhere every
// tick.
class Listeners {
  public:
    enum Kind : u8 { kSensors, kShriekers, kCatalysts, kWardens, kAllays, kKinds };
    static constexpr Kind kFirstMob = kWardens;
    static constexpr u32 kSide = 64;
    static constexpr u32 kLanes = 16;

    struct Section {
        i32 cx, sy, cz;
        i32 most = 0;                     // the largest radius of any that has been in it
        u32 n = 0;                        // how many; the arrays go on to a whole number of lanes, and nobody listens there
        std::vector<i16> x, y, z, reach;  // the block, counted from the section's corner
        std::vector<i16> radius;
        std::vector<u32> gadget;
        std::vector<u64> came;
    };

    // (Before anything is told: so of a game that is deaf nobody hears anything - the option world.vibrations.)
    bool any() const { return total_ != 0 && !deaf_; }
    void deafen() { deaf_ = true; }
    bool deaf() const { return deaf_; }  // (of what is told past game_event: who steps on one)
    u32 count(Kind kind) const { return count_[kind]; }

    // `radius`: GameEventListener.getListenerRadius (of this version's 8 or 16; sixteen bits of a square bear 181).
    void add(Kind kind, u32 gadget, i32 x, i32 y, i32 z, i32 radius, i32 reach) {
        Field& f = fields_[kind];
        if (f.cells.empty()) f.cells.resize(kSide * kSide);
        const i32 cx = x >> 4, sy = y >> 4, cz = z >> 4;
        std::vector<Section>& cell = f.cells[cell_of(cx, cz)];
        Section* s = section(cell, cx, sy, cz);
        if (!s) {
            s = &cell.emplace_back();
            s->cx = cx, s->sy = sy, s->cz = cz;
        }
        if (s->n % kLanes == 0) {
            for (std::vector<i16>* v : {&s->x, &s->y, &s->z, &s->radius}) v->resize(s->n + kLanes, 0);
            s->reach.resize(s->n + kLanes, -1);
            s->gadget.resize(s->n + kLanes), s->came.resize(s->n + kLanes);
        }
        const u32 i = s->n++;
        s->x[i] = static_cast<i16>(x & 15), s->y[i] = static_cast<i16>(y & 15), s->z[i] = static_cast<i16>(z & 15);
        s->radius[i] = static_cast<i16>(radius), s->reach[i] = static_cast<i16>(reach);
        s->gadget[i] = gadget, s->came[i] = ++came_;
        s->most = std::max(s->most, radius);
        if (gadget >= place_.size()) place_.resize(gadget + 1);
        place_[gadget] = i;
        f.rows[static_cast<u32>(cz) % kSide] |= 1ull << static_cast<u32>(cx) % kSide;
        ++count_[kind], ++total_;
    }
    void remove(Kind kind, u32 gadget, i32 x, i32 y, i32 z) {
        const u32 cell_at = cell_of(x >> 4, z >> 4);
        Section* s = find(kind, gadget, x, y, z);
        if (!s) return;
        const u32 i = place_[gadget], last = --s->n;
        if (i != last) {
            s->x[i] = s->x[last], s->y[i] = s->y[last], s->z[i] = s->z[last];
            s->reach[i] = s->reach[last], s->radius[i] = s->radius[last];
            s->gadget[i] = s->gadget[last], s->came[i] = s->came[last];
            place_[s->gadget[i]] = i;
        }
        s->reach[last] = -1;
        --count_[kind], --total_;
        if (s->n != 0) return;
        std::vector<Section>& cell = fields_[kind].cells[cell_at];
        if (s != &cell.back()) *s = std::move(cell.back());
        cell.pop_back();
        if (cell.empty()) fields_[kind].rows[cell_at / kSide] &= ~(1ull << cell_at % kSide);
    }
    // How far it listens from now on: a radius squared, or -1.
    void set_reach(Kind kind, u32 gadget, i32 x, i32 y, i32 z, i32 reach) {
        if (Section* s = find(kind, gadget, x, y, z)) s->reach[place_[gadget]] = static_cast<i16>(reach);
    }
    i32 reach(Kind kind, u32 gadget, i32 x, i32 y, i32 z) {
        const Section* s = find(kind, gadget, x, y, z);
        return s ? s->reach[place_[gadget]] : -1;
    }

    // One of a mob's kind, by the column of chunks its mob is in: its place among those of the column's cell, which it is taken
    // out by - and whoever has that place then (a slot; ~0: nobody) is told so.
    u32 add_mob(Kind kind, u32 slot, i32 cx, i32 cz) {
        std::vector<std::vector<Mob>>& cells = mobs_[kind - kFirstMob];
        if (cells.empty()) cells.resize(kSide * kSide);
        std::vector<Mob>& cell = cells[cell_of(cx, cz)];
        cell.push_back({slot, cx, cz});
        fields_[kind].rows[static_cast<u32>(cz) % kSide] |= 1ull << static_cast<u32>(cx) % kSide;
        ++count_[kind], ++total_;
        return static_cast<u32>(cell.size()) - 1;
    }
    u32 remove_mob(Kind kind, i32 cx, i32 cz, u32 place) {
        std::vector<Mob>& cell = mobs_[kind - kFirstMob][cell_of(cx, cz)];
        u32 filler = ~0u;
        if (place + 1 != cell.size()) cell[place] = cell.back(), filler = cell[place].slot;
        cell.pop_back();
        if (cell.empty()) fields_[kind].rows[static_cast<u32>(cz) % kSide] &= ~(1ull << static_cast<u32>(cx) % kSide);
        --count_[kind], --total_;
        return filler;
    }
    // Every mob of this kind in the columns that something at a block may reach, being told `r` blocks about: f(slot), until one
    // of them says false.
    template <class F>
    void mobs(Kind kind, i32 x, i32 z, i32 r, F&& f) const {
        if (!about_block(kind, x, z, r)) return;
        const i32 cx0 = java_sub(x, r) >> 4, cz0 = java_sub(z, r) >> 4, cx1 = java_add(x, r) >> 4, cz1 = java_add(z, r) >> 4;
        for (i32 cx = cx0; cx <= cx1; ++cx)
            for (i32 cz = cz0; cz <= cz1; ++cz)
                for (const Mob& m : mobs_[kind - kFirstMob][cell_of(cx, cz)])
                    if (m.cx == cx && m.cz == cz && !f(m.slot)) return;
    }

    // May anybody of this kind listen in these columns of chunks (no more than 64 either way)?
    bool about(Kind kind, i32 cx0, i32 cz0, i32 cx1, i32 cz1) const {
        const u64 columns = std::rotl((2ull << static_cast<u32>(cx1 - cx0)) - 1, static_cast<i32>(static_cast<u32>(cx0) % kSide));
        u64 found = 0;
        for (i32 cz = cz0; cz <= cz1; ++cz) found |= fields_[kind].rows[static_cast<u32>(cz) % kSide];
        return (found & columns) != 0;
    }

    // ...or what is told `r` blocks about this one?
    bool about_block(Kind kind, i32 x, i32 z, i32 r) const {
        const i32 cx0 = java_sub(x, r) >> 4, cz0 = java_sub(z, r) >> 4, cx1 = java_add(x, r) >> 4, cz1 = java_add(z, r) >> 4;
        return cx1 >= cx0 && cz1 >= cz0 && about(kind, cx0, cz0, cx1, cz1);  // (a place beyond every int is nobody's near)
    }

    // Every section with a listener of this kind that something at a block may reach, being told `r` blocks about: f(section, the
    // block as the section counts), until one of them says false. (GameEventDispatcher.post: sections by x, z and from below - in
    // what order is told by nothing, but of catalysts: Section::came.)
    template <class F>
    void sections(Kind kind, i32 x, i32 y, i32 z, i32 r, F&& f) {
        const i32 cx0 = java_sub(x, r) >> 4, cz0 = java_sub(z, r) >> 4, cx1 = java_add(x, r) >> 4, cz1 = java_add(z, r) >> 4;
        const i32 sy0 = java_sub(y, r) >> 4, sy1 = java_add(y, r) >> 4;
        if (!about_block(kind, x, z, r)) return;
        Field& field = fields_[kind];
        for (i32 cx = cx0; cx <= cx1; ++cx) {
            for (i32 cz = cz0; cz <= cz1; ++cz) {
                for (Section& s : field.cells[cell_of(cx, cz)]) {
                    if (s.cx != cx || s.cz != cz || s.sy < sy0 || s.sy > sy1) continue;
                    const i32 at[3] = {x - (cx << 4), y - (s.sy << 4), z - (cz << 4)};
                    // (Further from its box than any in it hears.)
                    i32 off = 0;
                    for (const i32 a : at) {
                        const i32 d = a < 0 ? -a : a > 15 ? a - 15 : 0;
                        off += d * d;
                    }
                    if (off <= s.most * s.most && !f(s, at)) return;
                }
            }
        }
    }
    // Which of the sixteen from `i` on are near enough: as far as each listens now, or - `ever` - as far as it could.
    static u32 near(const Section& s, u32 i, const i32 at[3], bool ever = false) {
        const auto off = [&](const std::vector<i16>& v, i32 from) {
            const __m256i d = _mm256_sub_epi16(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(v.data() + i)),
                                               _mm256_set1_epi16(static_cast<i16>(from)));
            return _mm256_mullo_epi16(d, d);  // (no block of a section is further from one in reach of it than 31)
        };
        const __m256i far = _mm256_add_epi16(_mm256_add_epi16(off(s.x, at[0]), off(s.y, at[1])), off(s.z, at[2]));
        __m256i most = _mm256_loadu_si256(reinterpret_cast<const __m256i*>((ever ? s.radius : s.reach).data() + i));
        if (ever) most = _mm256_mullo_epi16(most, most);
        const __m256i out = _mm256_cmpgt_epi16(far, most);
        u32 found = ~_pext_u32(static_cast<u32>(_mm256_movemask_epi8(out)), 0x55555555u) & 0xFFFFu;
        if (s.n - i < kLanes) found &= (1u << (s.n - i)) - 1;
        return found;
    }

  private:
    struct Field {
        u64 rows[kSide] = {};
        std::vector<std::vector<Section>> cells;  // (none before the first listener; none at all of a mob's kind)
    };
    struct Mob {
        u32 slot;
        i32 cx, cz;
    };
    static u32 cell_of(i32 cx, i32 cz) { return static_cast<u32>(cz) % kSide * kSide + static_cast<u32>(cx) % kSide; }
    static Section* section(std::vector<Section>& cell, i32 cx, i32 sy, i32 cz) {
        for (Section& s : cell)
            if (s.sy == sy && s.cx == cx && s.cz == cz) return &s;
        return nullptr;
    }
    Section* find(Kind kind, u32 gadget, i32 x, i32 y, i32 z) {
        if (fields_[kind].cells.empty() || gadget >= place_.size()) return nullptr;
        Section* s = section(fields_[kind].cells[cell_of(x >> 4, z >> 4)], x >> 4, y >> 4, z >> 4);
        return s && place_[gadget] < s->n && s->gadget[place_[gadget]] == gadget ? s : nullptr;
    }

    u32 count_[kKinds] = {}, total_ = 0;
    bool deaf_ = false;
    u64 came_ = 0;
    Field fields_[kKinds];
    std::vector<u32> place_;                                  // of a listener's gadget: which of its section's it is
    std::vector<std::vector<Mob>> mobs_[kKinds - kFirstMob];  // (none before the first of its kind)
};

// The mobs that listen, in the order of their kinds: whose, how far about (GameEventListener.getListenerRadius: of its
// vibrations; of what its class is told at once, 0 where it is told of nothing so), from where up its feet
// (EntityPositionSource.yOffset: the eyes it was made with).
struct MobListener {
    u16 type;
    i32 radius, told_radius;
    float up;
};
inline constexpr MobListener kMobListeners[] = {
    // Warden.VibrationUser
    {proto::gen::entity_type::kWarden, 16, 0, proto::gen::entity_type::kInfo[proto::gen::entity_type::kWarden].eye_height},
    // Allay.VibrationUser; Allay.JukeboxListener: "GameEvent.JUKEBOX_PLAY.value().notificationRadius()"
    {proto::gen::entity_type::kAllay, 16, 10, proto::gen::entity_type::kInfo[proto::gen::entity_type::kAllay].eye_height},
};
static_assert(std::size(kMobListeners) == Listeners::kKinds - Listeners::kFirstMob);
// Which of them a type is of; kKinds: it does not listen.
constexpr Listeners::Kind mob_listener(u32 type) {
    for (u32 i = 0; i < std::size(kMobListeners); ++i)
        if (kMobListeners[i].type == type) return static_cast<Listeners::Kind>(Listeners::kFirstMob + i);
    return Listeners::kKinds;
}

}  // namespace server
