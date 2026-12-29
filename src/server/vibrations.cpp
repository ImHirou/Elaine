// SPDX-License-Identifier: GPL-3.0-or-later
// Vibrations: what a sculk sensor, a sculk shrieker and a mob that listens hear of the game's events, and how it gets to them.
//
// From the 26.3 jar, each function names the method it follows:
//   VibrationSystem.Listener (handleGameEvent, forceScheduleVibration, scheduleVibration, isOccluded), its Ticker (tick,
//   trySelectAndScheduleVibration, tryReloadVibrationParticle, receiveVibration, areAdjacentChunksTicking), its User
//   (isValidVibration, calculateTravelTimeInTicks), its Data; VibrationSelector (addCandidate, shouldReplaceVibration,
//   chosenCandidate); VibrationInfo; VibrationParticleOption
//   EntityPositionSource, of a mob
//   what each User asks and does is its block's: server/blocks/sculk_sensors.cpp, server/blocks/sculk_shriekers.cpp - or its mob
//   class's: ClassHooks::can_hear, heard (server/mobs/class_hooks.hpp)
//
// An event that is heard is a candidate until the next tick, which takes the nearest; it is shown on its way (a particle that
// knows where it goes, and in how many ticks) and is there after a tick a block. Meanwhile its listener hears nothing else.
//
// Vanilla ticks every one of these block entities every tick. One to which nothing is on its way does nothing in its tick,
// so only those to which something is are ticked here (Ear::awake, awake_ears_), in the order the block entities were made.
//
// What is NOT here:
//   * whose the item or the shot was, of a vibration read from a tag whose entity is not there: vanilla knows no more.
#include <bit>
#include <cmath>

#include "server/game.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/records/criteria.hpp"
#include "server/save/tag_values.hpp"

#include PROTO_GEN_GAME_EVENTS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace events = proto::gen::game_event;

namespace {

bool stops_vibrations(BlockState s) { return base::among(events::kOccludes, world::block_of(s)); }

// The blocks a line passes: most of them are in the chunk the last one was in.
struct Cells {
    const world::Dimension& w;
    const world::Chunk* chunk = nullptr;
    i32 cx = 0, cz = 0;

    bool wool(const i32 cell[3]) {
        if (!chunk || cell[0] >> 4 != cx || cell[2] >> 4 != cz) {
            cx = cell[0] >> 4, cz = cell[2] >> 4;
            chunk = w.find(cx, cz);
            if (!chunk) return false;
        }
        const u32 si = static_cast<u32>((cell[1] - w.min_y()) >> 4);
        if (UNLIKELY(si >= w.sections())) return false;
        return stops_vibrations(chunk->sections[si].get(world::Section::index(
            static_cast<u32>(cell[0] & 15), static_cast<u32>(cell[1] & 15), static_cast<u32>(cell[2] & 15))));
    }
};

// Is there anything that stops a vibration in the sections about this block, as far as anybody hears? By their palettes, which
// may name a block that is gone: "no" is sure, and "yes" is asked of every line. Once an event, for all who hear it: where nobody
// has laid wool no line is walked, and the walk is what most of an event in a field of sensors would cost.
bool wool_about(const world::Dimension& w, BlockPos at) {
    constexpr i32 kFurthest = 16;  // (a calibrated sensor's; and the lines run from the one block to the other)
    const i32 s0 = std::max((at.y - kFurthest - w.min_y()) >> 4, 0),
              s1 = std::min((at.y + kFurthest - w.min_y()) >> 4, static_cast<i32>(w.sections()) - 1);
    for (i32 cx = (at.x - kFurthest) >> 4; cx <= (at.x + kFurthest) >> 4; ++cx) {
        for (i32 cz = (at.z - kFurthest) >> 4; cz <= (at.z + kFurthest) >> 4; ++cz) {
            const world::Chunk* c = w.find(cx, cz);
            for (i32 i = s0; c && i <= s1; ++i) {
                const world::Section& s = c->sections[i];
                if (s.bits == world::Section::kDirectBits) return true;
                if (s.bits == 0 && stops_vibrations(s.single)) return true;
                for (u32 k = 0; s.bits != 0 && k < s.palette_len; ++k)
                    if (s.palette[k] != world::Section::kNoState && stops_vibrations(s.palette[k])) return true;
            }
        }
    }
    return false;
}

// BlockGetter.isBlockInLine(new ClipBlockStateContext(from, to, state -> state.is(OCCLUDES_VIBRATION_SIGNALS))): does the line
// pass a cell of such a block? (BlockGetter.traverseBlocks, as world::clip walks it: both ends a hair further out, then cell by
// cell.)
bool wool_on_line(Cells& cells, const double from[3], const double to[3]) {
    double a[3], b[3];
    for (u32 k = 0; k < 3; ++k) {
        a[k] = from[k] + -1.0e-7 * (to[k] - from[k]);  // Mth.lerp(-1.0E-7, from, to)
        b[k] = to[k] + -1.0e-7 * (from[k] - to[k]);
    }
    i32 cell[3] = {floor_int(a[0]), floor_int(a[1]), floor_int(a[2])};
    if (cells.wool(cell)) return true;
    i32 sign[3];
    double t_delta[3], t[3];
    for (u32 k = 0; k < 3; ++k) {
        const double dk = b[k] - a[k];
        sign[k] = dk > 0 ? 1 : dk < 0 ? -1 : 0;
        t_delta[k] = sign[k] == 0 ? 1.7976931348623157e308 : static_cast<double>(sign[k]) / dk;
        const double frac = a[k] - std::floor(a[k]);
        t[k] = t_delta[k] * (sign[k] > 0 ? 1.0 - frac : frac);
    }
    while (t[0] <= 1.0 || t[1] <= 1.0 || t[2] <= 1.0) {
        const u32 k = t[0] < t[1] ? (t[0] < t[2] ? 0u : 2u) : (t[1] < t[2] ? 1u : 2u);
        cell[k] += sign[k];
        t[k] += t_delta[k];
        if (cells.wool(cell)) return true;
    }
    return false;
}

// VibrationSystem.Listener.isOccluded: from the middle of the one block to the middle of the other, and from a hair beside
// the first on each of its six sides - wool on every one of the lines. (Of what no wool is about, one line is walked.)
bool occluded(const world::Dimension& w, BlockPos origin, BlockPos dest) {
    const double from[3] = {origin.x + 0.5, origin.y + 0.5, origin.z + 0.5}, to[3] = {dest.x + 0.5, dest.y + 0.5, dest.z + 0.5};
    constexpr double kNudge = 9.999999747378752e-6;  // (double) 1.0E-5f
    Cells cells{.w = w};
    for (u32 dir = 0; dir < 6; ++dir) {
        const double nudged[3] = {from[0] + kNudge * world::kStepX[dir], from[1] + kNudge * world::kStepY[dir],
                                  from[2] + kNudge * world::kStepZ[dir]};
        if (!wool_on_line(cells, nudged, to)) return false;
    }
    return true;
}

i32 frequency_of(const Vibration& v) { return events::kRows[v.event].frequency; }

// "(float) origin.distanceTo(dest)"
float distance_to(double x, double y, double z, const double to[3]) {
    const double dx = to[0] - x, dy = to[1] - y, dz = to[2] - z;
    return static_cast<float>(std::sqrt(dx * dx + dy * dy + dz * dz));
}

// VibrationSelector.addCandidate, of what Game::would_choose has said yes to.
void add_candidate(Vibrations& v, u32 event, float distance, double x, double y, double z, const EventSource& source, i64 now) {
    v.next.event = static_cast<u8>(event);
    v.next.distance = distance;
    v.next.pos[0] = x, v.next.pos[1] = y, v.next.pos[2] = z;
    v.next.source = source;
    v.next_tick = now;
}

// trySelectAndScheduleVibration: "chosenCandidate(level.getGameTime()).ifPresent(...)" - what an earlier tick brought sets out.
// (Its travel: User.calculateTravelTimeInTicks.)
bool sets_out(Vibrations& v, i64 now) {
    if (!v.next.any() || v.next_tick >= now) return false;
    v.now = v.next;
    v.travel = floor_int(static_cast<double>(v.now.distance));
    v.next = {};  // startOver
    return true;
}

}  // namespace

// ---------------------------------------------------------------------------- who listens

Ear* Game::ear_of(u32 gadget) {
    const i32 entry = gadgets_[gadget].value - 1;
    return entry >= 0 && static_cast<usize>(entry) < ears_.size() && ears_[static_cast<u32>(entry)].gadget == gadget
               ? &ears_[static_cast<u32>(entry)]
               : nullptr;
}

Ear* Game::ear_at(BlockPos pos) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity) || !ear_kind(world::block_info_of(world_.block(pos.x, pos.y, pos.z)).kind))
        return nullptr;
    return ear_of(ref->data);
}

// The block entity of a sensor or a shrieker is made (its block stands already): it listens from now on
// (LevelChunk.addAndRegisterBlockEntity: "addGameEventListener").
void Game::new_ear(u32 gadget, const world::BlockInfo& info) {
    u32 entry;
    if (!ear_free_.empty()) {
        entry = ear_free_.back();
        ear_free_.pop_back();
    } else {
        entry = static_cast<u32>(ears_.size());
        ears_.emplace_back();
    }
    ears_[entry] = {};
    ears_[entry].gadget = gadget;
    ears_[entry].made = ++ears_made_;
    Gadget& g = gadgets_[gadget];
    g.value = static_cast<i32>(entry) + 1;
    listeners_.add(ear_listener(info.kind), gadget, g.x, g.y, g.z, ear_radius(info), -1);
    ear_listens(gadget);
}

// How far it hears from now on (Listeners::set_reach): nothing at all while something is on its way to it, or its block takes
// nothing (canReceiveVibration: a sensor that is active or deaf, a shrieker that shrieks); no further than what it has chosen of
// this tick - of what is further off none replaces it; else as far as it does. Called wherever one of the three has changed.
void Game::ear_listens(u32 gadget) {
    const Ear* ear = ear_of(gadget);
    if (!ear) return;
    const Gadget& g = gadgets_[gadget];
    const BlockState state = world_.block(g.x, g.y, g.z);
    const world::BlockInfo& info = world::block_info_of(state);
    if (UNLIKELY(!ear_kind(info.kind))) return;
    const i32 radius = ear_radius(info);
    i32 reach = radius * radius;
    if (ear->heard.now.any() || !(info.kind == block_kind::kSculkShrieker ? shrieker_ready(state) : sensor_ready(state))) {
        reach = -1;
    } else if (ear->heard.next.any()) {
        // From block to block it may be so much further than from the place itself: half the diagonal of a block.
        const double most = static_cast<double>(ear->heard.next.distance) + 0.8661;
        if (most * most < reach) reach = static_cast<i32>(std::ceil(most * most));
    }
    listeners_.set_reach(ear_listener(info.kind), gadget, g.x, g.y, g.z, reach);
}

// Its block is in another state (Game::set_block).
void Game::ear_state_changed(BlockPos pos) {
    if (const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z); ref && !(ref->data & kOpaqueBlockEntity))
        ear_listens(ref->data);
}

void Game::ear_freed(u32 gadget, u32 kind) {
    listeners_.remove(ear_listener(kind), gadget, gadgets_[gadget].x, gadgets_[gadget].y, gadgets_[gadget].z);
    if (Ear* ear = ear_of(gadget)) {
        const u32 entry = static_cast<u32>(ear - ears_.data());
        *ear = {};  // (one that was awake: the pass that walks the list finds another `made` there, and takes it out)
        ear_free_.push_back(entry);
    }
}

// VibrationSystem.User.getListenerRadius: twice as far of a calibrated sensor.
i32 Game::ear_radius(const world::BlockInfo& info) {
    return info.kind == block_kind::kSculkSensor && info.block_entity == gen::block_entity_type::kCalibratedSculkSensor ? 16 : 8;
}

// ---------------------------------------------------------------------------- what is heard

// User.isValidVibration, of what is the same for everybody who hears it: is it nobody's who is not heard, and of no block that
// muffles it?
bool Game::vibration_audible(u8 flags, u32 who, BlockState state) const {
    if (who != kNone) {
        if (who < players_.size() && players_[who].spectator()) return false;
        if ((flags & events::kIgnoredSneaking) && steps_carefully(who)) return false;
        if (dampens_vibrations(who)) return false;
    }
    return state == world::Section::kNoState || !base::among(events::kDampens, world::block_of(state));
}

// User.isValidVibration, of a player who does carefully what is not heard then: "if (canTriggerAvoidVibration() && sourceEntity
// instanceof ServerPlayer player) CriteriaTriggers.AVOID_VIBRATION.trigger(player)" - of a sensor and of a warden (no other
// User's is true) that are near enough and to which nothing is on its way ("data.getCurrentVibration() != null": who is busy so
// is not asked). Whether its block or its mind would take it - a sensor that is active, a warden that digs - is asked behind
// this, and so not here. Each of them says it in vanilla; the first is enough, for each would be answered the same.
void Game::sneaks_by(u32 pi, BlockPos at, i32 r, bool sensors, bool wardens) {
    bool found = false;
    if (sensors)
        listeners_.sections(Listeners::kSensors, at.x, at.y, at.z, r, [&](Listeners::Section& s, const i32(&from)[3]) {
            if (!may_ask(1 + s.n / 64)) return false;
            for (u32 i = 0; i < s.n && !found; i += Listeners::kLanes) {
                for (u32 near = Listeners::near(s, i, from, true); near != 0 && !found; near &= near - 1) {
                    if (!may_ask(kAskEar)) return false;
                    const Ear* ear = ear_of(s.gadget[i + static_cast<u32>(std::countr_zero(near))]);
                    found = ear && !ear->heard.now.any();
                }
            }
            return !found;
        });
    if (wardens && !found) {
        const MobListener& how = kMobListeners[Listeners::kWardens - Listeners::kFirstMob];
        listeners_.mobs(Listeners::kWardens, at.x, at.z, r, [&](u32 slot) {
            if (!may_ask(kAskEar)) return false;
            found = mob_in_reach(slot, how, at, r, false) && !hooks_of(how.type).ear(*mind_of(slot))->heard.now.any();
            return !found;
        });
    }
    if (found) Criteria::avoid_vibration(*this, pi);
}

// Entity.isSteppingCarefully: isShiftKeyDown, a player's; and of a cat and an ocelot that stalk "isCrouching()".
bool Game::steps_carefully(u32 row) const {
    if (row < players_.size()) return players_[row].shift;
    const u32 type = ents_.type[row];
    return UNLIKELY(type == entity_type::kCat || type == entity_type::kOcelot) && ents_.pose[row] == gen::pose::kCrouching;
}

// Entity.dampensVibrations: a warden, and an item of wool that lies about (ItemEntity: "getItem().is(DAMPENS_VIBRATIONS)").
bool Game::dampens_vibrations(u32 row) const {
    if (UNLIKELY(ents_.type[row] == entity_type::kWarden)) return true;
    return UNLIKELY(ents_.type[row] == entity_type::kItem) && base::among(events::kDampensItem, ents_.item[row].item());
}

// "(float) origin.distanceTo(dest)": from where it was to the middle of who hears it.
float Game::vibration_distance(const Gadget& g, double x, double y, double z) {
    const double to[3] = {g.x + 0.5, g.y + 0.5, g.z + 0.5};
    return distance_to(x, y, z, to);
}

// VibrationSelector.shouldReplaceVibration
bool Game::would_choose(const Vibrations& v, u32 event, float distance) const {
    if (!v.next.any()) return true;
    if (static_cast<i64>(time_) != v.next_tick) return false;
    if (distance != v.next.distance) return distance < v.next.distance;
    return events::kRows[event].frequency > frequency_of(v.next);
}

// VibrationSystem.Listener.handleGameEvent, of one that listens and is near enough (Listeners::near: so nothing is on its way to
// it, and its block takes something), of what it could hear: would it be chosen, does the sensor's block take this
// (canReceiveVibration), does no wool stop it on its way? In that order, for what each of them costs: none of them tells of it.
// `wool`: whether there is any about (wool_about); below nought it is not known yet.
void Game::ear_hears(u32 gadget, u32 event, double x, double y, double z, const EventSource& source, i8& wool) {
    const Gadget& g = gadgets_[gadget];
    const Ear* ear = ear_of(gadget);
    if (UNLIKELY(!ear) || !would_choose(ear->heard, event, vibration_distance(g, x, y, z)) || !may_ask(kAskTaken)) return;
    const BlockPos pos{g.x, g.y, g.z}, at{floor_int(x), floor_int(y), floor_int(z)};
    const BlockState own = world_.block(pos.x, pos.y, pos.z);
    if (world::block_info_of(own).kind == block_kind::kSculkSensor && !sensor_receives(own, pos, event, at)) return;
    if (wool < 0) wool = wool_about(world_, at);
    if (UNLIKELY(wool != 0) && (!may_ask(kAskWay) || occluded(world_, at, pos))) return;
    schedule_vibration(gadget, event, x, y, z, source);
}

// VibrationSystem.Listener.scheduleVibration and VibrationSelector.addCandidate.
void Game::schedule_vibration(u32 gadget, u32 event, double x, double y, double z, const EventSource& source) {
    Ear& ear = *ear_of(gadget);
    const float distance = vibration_distance(gadgets_[gadget], x, y, z);
    if (!would_choose(ear.heard, event, distance)) return;
    add_candidate(ear.heard, event, distance, x, y, z, source, static_cast<i64>(time_));
    ear_listens(gadget);
    wake_ear(ear);
}

// ...of what stands on it, though something is on its way already: a candidate like any (forceScheduleVibration).
void Game::force_vibration(u32 gadget, u32 event, u32 who) {
    schedule_vibration(gadget, event, ents_.x[who], ents_.y[who], ents_.z[who], event_source(who));
}

void Game::wake_ear(Ear& ear) {
    if (ear.awake) return;
    ear.awake = true;
    waking_ears_.push_back({ear.made, static_cast<u32>(&ear - ears_.data())});
}

// ---------------------------------------------------------------------------- the way there

// Level.tickBlockEntities, of those to which something is on its way: in the order they were made, where blocks tick. What is
// heard while this runs is a candidate of this tick, which none takes before the next.
//
// Where vanilla is left, for the tick's sake: no more than kMostAwake of them have their tick in one, and no more than
// kMostArrivals hear what has come - the rest a tick later, as where the chunks about them do not tick. (A stone that is set in
// the middle of a cube of sensors twenty-two a side has two thousand that hear it, three hundred in a tick at the most.)
void Game::tick_ears() {
    if (!waking_ears_.empty()) {
        const auto older = [](const AwakeEar& a, const AwakeEar& b) { return a.made < b.made; };
        std::sort(waking_ears_.begin(), waking_ears_.end(), older);
        merged_ears_.resize(awake_ears_.size() + waking_ears_.size());
        std::merge(awake_ears_.begin(), awake_ears_.end(), waking_ears_.begin(), waking_ears_.end(), merged_ears_.begin(), older);
        awake_ears_.swap(merged_ears_);
        waking_ears_.clear();
    }
    const usize n = awake_ears_.size();
    usize turn = 0;  // whose turn is first, where there are too many
    if (UNLIKELY(n > kMostAwake)) turn = ears_turn_ % n, ears_turn_ = static_cast<u32>((turn + kMostAwake) % n);
    arrivals_left_ = kMostArrivals;
    usize kept = 0;
    for (usize i = 0; i < n; ++i) {
        const AwakeEar one = awake_ears_[i];
        if (ears_[one.entry].made != one.made) continue;  // (it went with its block)
        if (LIKELY(n <= kMostAwake) || (i + n - turn) % n < kMostAwake) {
            const u32 gadget = ears_[one.entry].gadget;
            const BlockPos pos{gadgets_[gadget].x, gadgets_[gadget].y, gadgets_[gadget].z};
            if (const world::Chunk* chunk = world_.find(pos.x >> 4, pos.z >> 4);
                chunk && chunk->block_ticking() && in_border(pos))
                tick_vibrations(gadget, pos);
            if (ears_[one.entry].made != one.made) continue;  // (...or did just now)
        }
        Ear& ear = ears_[one.entry];
        if (!ear.heard.now.any() && !ear.heard.next.any()) {
            ear.awake = false;
            continue;
        }
        awake_ears_[kept++] = one;
    }
    awake_ears_.resize(kept);
}

// VibrationSystem.Ticker.tick
void Game::tick_vibrations(u32 gadget, BlockPos pos) {
    Vibrations* v = &ear_of(gadget)->heard;
    if (!v->now.any()) {
        // (It is told of as it sets out, and again below if it was read from a tag.)
        if (!sets_out(*v, static_cast<i64>(time_))) return;
        ear_listens(gadget);
        send_vibration_particle(v->now.pos[0], v->now.pos[1], v->now.pos[2], {pos.x, pos.y, pos.z, static_cast<u32>(v->travel)});
        ear_changed(pos);
        if (!ear_at(pos)) return;  // (a comparator that heard of it may have set off anything)
        v = &ear_of(gadget)->heard;
    }
    bool changed = v->travel > 0;
    if (UNLIKELY(v->reload)) {
        const double to[3] = {pos.x + 0.5, pos.y + 0.5, pos.z + 0.5};
        if (show_vibration(*v, to, {pos.x, pos.y, pos.z, static_cast<u32>(v->travel)})) v->reload = false;
    }
    v->travel = std::max(0, v->travel - 1);  // decrementTravelTime
    if (v->travel <= 0) {
        changed = receive_vibration(gadget, pos);
        v = nullptr;  // (it may have set off anything)
    }
    if (changed && ear_at(pos)) ear_changed(pos);
}

// receiveVibration: it is there - if the chunks about its listener tick (User.requiresAdjacentChunksToBeTicking), else it waits.
bool Game::receive_vibration(u32 gadget, BlockPos pos) {
    for (i32 cx = (pos.x >> 4) - 1; cx <= (pos.x >> 4) + 1; ++cx)
        for (i32 cz = (pos.z >> 4) - 1; cz <= (pos.z >> 4) + 1; ++cz)
            if (const world::Chunk* chunk = world_.find(cx, cz); !chunk || !chunk->block_ticking()) return false;
    if (UNLIKELY(arrivals_left_ == 0)) return false;
    --arrivals_left_;
    const Vibration heard = ear_of(gadget)->heard.now;
    // ("data.setCurrentVibration(null)" is behind onReceiveVibration in vanilla: what that sets off is not heard by it.)
    if (world::block_info_of(world_.block(pos.x, pos.y, pos.z)).kind == block_kind::kSculkShrieker) {
        shrieker_hears(pos, heard);
    } else {
        // Listener.distanceBetweenInBlocks(origin, destination): "(float) Math.sqrt(origin.distSqr(dest))"
        const double dx = static_cast<double>(floor_int(heard.pos[0])) - pos.x,
                     dy = static_cast<double>(floor_int(heard.pos[1])) - pos.y,
                     dz = static_cast<double>(floor_int(heard.pos[2])) - pos.z;
        sensor_hears(pos, heard, static_cast<float>(std::sqrt(dx * dx + dy * dy + dz * dz)));
    }
    if (Ear* ear = gadgets_[gadget].alive ? ear_of(gadget) : nullptr) ear->heard.now = {}, ear_listens(gadget);
    return true;
}

// VibrationInfo.getEntity: the entity itself, or - of one that was read from a tag - whoever has its uuid; kNone: it is not
// here (any more).
u32 Game::vibration_entity(const EventSource& s) {
    if (!s.there) return kNone;
    if (s.entity != 0) return ents_.resolve(s.entity);
    return ents_.find(s.uuid);
}

// tryReloadVibrationParticle, of what was read from a tag: shown from where it has come to by now, on its way to `to`. True:
// somebody saw it.
bool Game::show_vibration(const Vibrations& v, const double to[3], const cb::LevelParticles::Vibration& way) {
    const double* origin = v.now.pos;
    const i32 whole = floor_int(static_cast<double>(v.now.distance));
    const double alpha = 1.0 - static_cast<double>(v.travel) / static_cast<double>(whole);
    const auto lerp = [&](u32 a) { return origin[a] + alpha * (to[a] - origin[a]); };
    return send_vibration_particle(lerp(0), lerp(1), lerp(2), way);
}

// "level.sendParticles(new VibrationParticleOption(positionSource, travelTimeInTicks), x, y, z, 1, 0, 0, 0, 0) > 0": was
// anybody near enough to be told? (`way`: with the block it goes to, or the one its mob is in.)
bool Game::send_vibration_particle(double x, double y, double z, const cb::LevelParticles::Vibration& way) {
    if (UNLIKELY(!ears_may_tell({way.x, way.y, way.z}))) return false;
    return send_particles(gen::particle::kVibration, x, y, z, 1, 0.0, 0.0, 0.0, 0.0, 0, cb::LevelParticles::kNoBlock, &way) > 0;
}

// What is only to be seen and heard of them - where a vibration goes, a click, a shriek - is told so often in a tick and no more,
// counted by who gets a copy: a field of them beside a crowd is as many packets as the one times the other, and each is
// encrypted for itself. Alone beside ten thousand of them, a player misses nothing.
bool Game::ears_may_tell() {
    if (ears_told_tick_ != tick_) ears_told_tick_ = tick_, ears_told_ = 0;
    return ears_told_ < kMostEarCopies;
}

// ...a click goes sixteen blocks and a vibration's way is seen from thirty-two: nobody farther than two chunks gets either. (A
// shriek goes sixty-four, and is counted by whom it was told to: Game::try_shriek.)
bool Game::ears_may_tell(BlockPos pos) {
    if (UNLIKELY(!ears_may_tell())) return false;
    ears_told_ += static_cast<u32>(players_near(pos.x >> 4, pos.z >> 4).players.size());
    return true;
}

// VibrationSystem.User.onDataChanged -> BlockEntity.setChanged: its chunk is to be written, and the comparators that read it
// hear of it.
void Game::ear_changed(BlockPos pos) {
    world_.mark_dirty(pos.x, pos.z);
    container_changed(pos);
}

// ---------------------------------------------------------------------------- a mob that listens

// VibrationSystem.Listener.handleGameEvent, of a mob whose ears are near enough (mob_in_reach) and that could hear this
// (User.isValidVibration: Game::post_game_event): nothing is on its way to it, its class takes it (canReceiveVibration), no wool
// stops it - and it would be chosen, which is asked first, for none of them tells of it.
void Game::mob_hears(u32 slot, const MobListener& how, const Told& told, const EventSource& source, i8& wool) {
    const u32 row = ents_.by_slot(slot);
    ai::Mind& m = *mind_of(slot);
    const ClassHooks& own_code = hooks_of(how.type);
    Vibrations& v = own_code.ear(m)->heard;
    if (v.now.any()) return;
    const double to[3] = {ents_.x[row], ents_.y[row] + static_cast<double>(how.up), ents_.z[row]};
    const float distance = distance_to(told.x, told.y, told.z, to);
    if (!would_choose(v, told.event, distance) || !may_ask(kAskTaken) || !own_code.can_hear(*this, row, m, told)) return;
    if (wool < 0) wool = wool_about(world_, told.at);
    if (UNLIKELY(wool != 0) &&
        (!may_ask(kAskWay) || occluded(world_, told.at, {floor_int(to[0]), floor_int(to[1]), floor_int(to[2])})))
        return;
    stir(slot);
    add_candidate(v, told.event, distance, told.x, told.y, told.z, source, static_cast<i64>(time_));
}

// VibrationSystem.Ticker.tick, of a mob: its class calls it where its own tick() does. (What is heard meanwhile is a candidate of
// this tick, which none takes before the next. There is no onDataChanged of a mob, and the chunks about it need not tick:
// requiresAdjacentChunksToBeTicking.) False: the mob is gone - then nothing of it is touched any more.
bool Game::tick_mob_ear(u32 slot, u32& row, ai::Mind& m) {
    const ClassHooks& own_code = hooks_of(m.type);
    MobEar& ear = *own_code.ear(m);
    const MobListener& how = kMobListeners[mob_listener(m.type) - Listeners::kFirstMob];
    const double to[3] = {ents_.x[row], ents_.y[row] + static_cast<double>(how.up), ents_.z[row]};
    ear.goes(floor_int(ents_.y[row]) >> 4, floor_int(to[1]) >> 4);
    Vibrations& v = ear.heard;
    if (LIKELY(!v.now.any() && !v.next.any())) return true;
    const auto way = [&] {  // "new VibrationParticleOption(user.getPositionSource(), travelTimeInTicks)"
        return cb::LevelParticles::Vibration{.x = floor_int(to[0]),
                                             .y = floor_int(to[1]),
                                             .z = floor_int(to[2]),
                                             .ticks = static_cast<u32>(v.travel),
                                             .entity = ents_.net_id(row),
                                             .up = how.up};
    };
    if (!v.now.any()) {
        if (!sets_out(v, static_cast<i64>(time_))) return true;
        send_vibration_particle(v.now.pos[0], v.now.pos[1], v.now.pos[2], way());
    }
    if (UNLIKELY(v.reload) && show_vibration(v, to, way())) v.reload = false;
    v.travel = std::max(0, v.travel - 1);  // decrementTravelTime
    if (v.travel > 0) return true;
    // receiveVibration. (Listener.distanceBetweenInBlocks(origin, destination): "(float) Math.sqrt(origin.distSqr(dest))")
    const BlockPos at{floor_int(v.now.pos[0]), floor_int(v.now.pos[1]), floor_int(v.now.pos[2])};
    const double dx = static_cast<double>(at.x) - floor_int(to[0]), dy = static_cast<double>(at.y) - floor_int(to[1]),
                 dz = static_cast<double>(at.z) - floor_int(to[2]);
    // (VibrationInfo.getProjectileOwner: whose shot it was, if that one is in this level.)
    // (...and who it was: getLastDamagingEntity, of what somebody broke.)
    const EventSource& by = v.now.source;
    const Heard heard{.event = v.now.event,
                      .at = at,
                      .who = UNLIKELY(by.broken_by != 0) ? ents_.resolve(by.broken_by) : vibration_entity(by),
                      .owner = by.has_owner ? ents_.find(by.owner) : kNone,
                      .distance = static_cast<float>(std::sqrt(dx * dx + dy * dy + dz * dz))};
    own_code.heard(*this, row, m, heard);
    if (UNLIKELY((row = ents_.by_slot(slot)) == kNone) || mind_of(slot) != &m) return false;
    v.now = {};  // "data.setCurrentVibration(null)", behind it: what that set off is not heard by it
    return true;
}

// ---------------------------------------------------------------------------- kept

namespace {

// VibrationInfo.CODEC
void write_vibration(nbt::Writer& w, std::string_view name, const Vibration& v) {
    w.begin_compound(name);
    w.put_string("game_event", events::kNames[v.event]);
    w.put_float("distance", v.distance);
    w.begin_list("pos", nbt::kDouble, 3);
    for (const double c : v.pos) w.put_double(c);
    if (v.source.there) put_uuid(w, "source", v.source.uuid);
    if (v.source.has_owner) put_uuid(w, "projectile_owner", v.source.owner);
    w.end_compound();
}
// ...false: it reads as none ("lenientOptionalFieldOf("event")"). The place is any three doubles, a NaN too: what is made of it
// is a block (proto::floor_int), a distance, and a particle nobody is near.
bool read_vibration(nbt::Tag t, Vibration& out) {
    if (t.type != nbt::kCompound) return false;
    const u8 event = named_entry(t, "game_event", events::kNames, true);
    const nbt::Tag distance = t.get("distance"), pos = t.get("pos");
    if (event == 0 || !distance.numeric() || !pos.collection() || pos.size() != 3 || !doubles_of(pos, out.pos)) return false;
    // Codec.floatRange(0, Float.MAX_VALUE), by Float.compareTo: no NaN, no infinity, no -0.
    const float d = distance.as_float();
    if (!(d >= 0.0f && d <= 3.4028234663852886e38f) || std::signbit(d)) return false;
    out.event = static_cast<u8>(event - 1);
    out.distance = d;
    out.source = {};
    out.source.there = uuid_of(t.get("source"), out.source.uuid);
    out.source.has_owner = uuid_of(t.get("projectile_owner"), out.source.owner);
    return true;
}

}  // namespace

// VibrationSystem.Data.CODEC, as `listener`: a block's, a mob's.
void Game::write_listener(const Vibrations& v, nbt::Writer& w) {
    w.begin_compound("listener");
    if (v.now.any()) write_vibration(w, "event", v.now);
    w.begin_compound("selector");
    if (v.next.any()) write_vibration(w, "event", v.next);
    w.put_long("tick", v.next.any() ? v.next_tick : -1);
    w.end_compound();
    w.put_int("event_delay", v.travel);
    w.end_compound();
}
// "input.read("listener", VibrationSystem.Data.CODEC).orElseGet(VibrationSystem.Data::new)": the selector with its tick has to be
// there, and a delay that is no number, or less than nought, is none of it.
Vibrations Game::read_listener(const nbt::Tag& tag) {
    const nbt::Tag listener = tag.get("listener");
    if (listener.type != nbt::kCompound) return {};
    const nbt::Tag selector = listener.get("selector"), delay = listener.get("event_delay");
    if (selector.type != nbt::kCompound) return {};
    const nbt::Tag tick = selector.get("tick");
    if (!tick.numeric() || (delay && (!delay.numeric() || delay.as_int() < 0))) return {};
    Vibrations read;
    read_vibration(listener.get("event"), read.now);
    if (!read.now.any()) read.now = {};
    if (read_vibration(selector.get("event"), read.next)) read.next_tick = tick.as_long();
    if (!read.next.any()) read.next = {};
    read.travel = delay ? delay.as_int() : 0;
    read.reload = true;
    return read;
}

// SculkSensorBlockEntity / SculkShriekerBlockEntity.saveAdditional: its number, and its listener.
void Game::write_ear(const Ear& ear, bool shrieker, nbt::Writer& w) {
    w.put_int(shrieker ? "warning_level" : "last_vibration_frequency", ear.number);
    write_listener(ear.heard, w);
}

// ...loadAdditional
void Game::read_ear_tag(nbt::Tag tag, bool shrieker, Ear& ear) {
    ear.number = int_or(tag, shrieker ? "warning_level" : "last_vibration_frequency", 0);
    ear.heard = read_listener(tag);
    ear_listens(ear.gadget);
    if (ear.heard.now.any() || ear.heard.next.any()) wake_ear(ear);
}

// The tag its record keeps (server/save/persist.cpp, kGadget): what it saves and its components.
void Game::ear_record(u32 gadget, bool shrieker, base::ByteBuf& out) const {
    out.clear();
    nbt::Writer w(out);
    w.root(nbt::kCompound);
    if (const Ear* ear = const_cast<Game*>(this)->ear_of(gadget)) write_ear(*ear, shrieker, w);
    nbt::Doc doc;
    if (const nbt::Tag components = kept_entry(gadgets_[gadget].keep, "components", doc); components.type == nbt::kCompound)
        w.put_raw("components", nbt::kCompound, components.bytes());
    w.end_compound();
}

}  // namespace server
