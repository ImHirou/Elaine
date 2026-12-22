// SPDX-License-Identifier: GPL-3.0-or-later
// Vibrations: what a sculk sensor and a sculk shrieker hear of the game's events, and how it gets to them.
//
// From the 26.3 jar, each function names the method it follows:
//   VibrationSystem.Listener (handleGameEvent, forceScheduleVibration, scheduleVibration, isOccluded), its Ticker (tick,
//   trySelectAndScheduleVibration, tryReloadVibrationParticle, receiveVibration, areAdjacentChunksTicking), its User
//   (isValidVibration, calculateTravelTimeInTicks), its Data; VibrationSelector (addCandidate, shouldReplaceVibration,
//   chosenCandidate); VibrationInfo; VibrationParticleOption
//   what each User asks and does is its block's: server/blocks/sculk_sensors.cpp, server/blocks/sculk_shriekers.cpp
//
// An event that is heard is a candidate until the next tick, which takes the nearest; it is shown on its way (a particle that
// knows where it goes, and in how many ticks) and is there after a tick a block. Meanwhile its listener hears nothing else.
//
// Vanilla ticks every one of these block entities every tick. One to which nothing is on its way does nothing in its tick,
// so only those to which something is are ticked here (Ear::awake, awake_ears_), in the order the block entities were made.
//
// What is NOT here:
//   * the advancement of who sneaks by a sensor (AVOID_VIBRATION);
//   * whose the item or the shot was, of a vibration read from a tag whose entity is not there: vanilla knows no more.
#include <cmath>

#include "server/game.hpp"
#include "server/save/tag_values.hpp"

#include PROTO_GEN_GAME_EVENTS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace events = proto::gen::game_event;

namespace {

// BlockGetter.isBlockInLine(new ClipBlockStateContext(from, to, state -> state.is(OCCLUDES_VIBRATION_SIGNALS))): does the line
// pass a cell of such a block? (BlockGetter.traverseBlocks, as world::clip walks it: both ends a hair further out, then cell by
// cell.)
bool wool_on_line(const world::Dimension& w, const double from[3], const double to[3]) {
    const auto wool = [&](const i32 cell[3]) {
        return events::in(events::kOccludes, world::block_of(w.block(cell[0], cell[1], cell[2])));
    };
    double a[3], b[3];
    for (u32 k = 0; k < 3; ++k) {
        a[k] = from[k] + -1.0e-7 * (to[k] - from[k]);  // Mth.lerp(-1.0E-7, from, to)
        b[k] = to[k] + -1.0e-7 * (from[k] - to[k]);
    }
    i32 cell[3] = {floor_int(a[0]), floor_int(a[1]), floor_int(a[2])};
    if (wool(cell)) return true;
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
        if (wool(cell)) return true;
    }
    return false;
}

// VibrationSystem.Listener.isOccluded: from the middle of the one block to the middle of the other, and from a hair beside
// the first on each of its six sides - wool on every one of the lines. (Of what no wool is about, one line is walked.)
bool occluded(const world::Dimension& w, BlockPos origin, BlockPos dest) {
    const double from[3] = {origin.x + 0.5, origin.y + 0.5, origin.z + 0.5}, to[3] = {dest.x + 0.5, dest.y + 0.5, dest.z + 0.5};
    constexpr double kNudge = 9.999999747378752e-6;  // (double) 1.0E-5f
    for (u32 dir = 0; dir < 6; ++dir) {
        const double nudged[3] = {from[0] + kNudge * world::kStepX[dir], from[1] + kNudge * world::kStepY[dir],
                                  from[2] + kNudge * world::kStepZ[dir]};
        if (!wool_on_line(w, nudged, to)) return false;
    }
    return true;
}

i32 frequency_of(const Vibration& v) { return events::kRows[v.event].frequency; }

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
    listeners_.add({gadget, g.x, g.y, g.z, ear_radius(info), false});
}

void Game::ear_freed(u32 gadget) {
    listeners_.remove(gadget, gadgets_[gadget].x, gadgets_[gadget].z);
    if (Ear* ear = ear_of(gadget)) {
        const u32 entry = static_cast<u32>(ear - ears_.data());
        if (ear->awake)  // (the pass that walks the list takes the entry out)
            for (std::vector<u32>* list : {&awake_ears_, &waking_ears_})
                for (u32& e : *list)
                    if (e == entry) e = kNone;
        *ear = {};
        ear_free_.push_back(entry);
    }
}

// VibrationSystem.User.getListenerRadius: twice as far of a calibrated sensor.
i32 Game::ear_radius(const world::BlockInfo& info) {
    return info.kind == block_kind::kSculkSensor && info.block_entity == gen::block_entity_type::kCalibratedSculkSensor ? 16 : 8;
}

// ---------------------------------------------------------------------------- what is heard

// VibrationSystem.Listener.handleGameEvent, down to where it asks for wool: nothing is on its way yet, the event is one it
// listens for and nobody's who is not heard (User.isValidVibration), and its block takes it (canReceiveVibration). None of
// it is changed, and what is asked first is what is cheapest.
bool Game::ear_minds(u32 gadget, u32 event, BlockPos at, u32 who, BlockState state, const EventSource* source) {
    const Ear* ear = ear_of(gadget);
    if (UNLIKELY(!ear) || ear->heard.now.any()) return false;
    const BlockPos pos{gadgets_[gadget].x, gadgets_[gadget].y, gadgets_[gadget].z};
    const BlockState own = world_.block(pos.x, pos.y, pos.z);
    const bool shrieker = world::block_info_of(own).kind == block_kind::kSculkShrieker;
    const u8 flags = events::kRows[event].flags;
    if (!(flags & (shrieker ? events::kShriekerHears : events::kVibration))) return false;
    if (who != kNone) {
        if (who < players_.size() && players_[who].spectator()) return false;
        // Entity.isSteppingCarefully: isShiftKeyDown, a player's. (And of a cat and an ocelot that stalk, which nobody here
        // does.)
        if ((flags & events::kIgnoredSneaking) && who < players_.size() && players_[who].shift) return false;
        if (dampens_vibrations(who)) return false;
    }
    if (state != world::Section::kNoState && events::in(events::kDampens, world::block_of(state))) return false;
    return shrieker ? shrieker_receives(own, who, source) : sensor_receives(own, pos, event, at);
}

// Entity.dampensVibrations: a warden, and an item of wool that lies about (ItemEntity: "getItem().is(DAMPENS_VIBRATIONS)").
bool Game::dampens_vibrations(u32 row) const {
    if (UNLIKELY(ents_.type[row] == entity_type::kWarden)) return true;
    return UNLIKELY(ents_.type[row] == entity_type::kItem) && events::in(events::kDampensItem, ents_.item[row].item());
}

// ...and the rest of it: no wool stops it on its way.
void Game::ear_hears(u32 gadget, u32 event, double x, double y, double z, const EventSource& source) {
    const Gadget& g = gadgets_[gadget];
    if (occluded(world_, {floor_int(x), floor_int(y), floor_int(z)}, {g.x, g.y, g.z})) return;
    schedule_vibration(gadget, event, x, y, z, source);
}

// VibrationSystem.Listener.scheduleVibration and VibrationSelector.addCandidate: "(float) origin.distanceTo(dest)".
void Game::schedule_vibration(u32 gadget, u32 event, double x, double y, double z, const EventSource& source) {
    Ear& ear = *ear_of(gadget);
    const Gadget& g = gadgets_[gadget];
    const double dx = (g.x + 0.5) - x, dy = (g.y + 0.5) - y, dz = (g.z + 0.5) - z;
    Vibration heard;
    heard.event = static_cast<u8>(event);
    heard.distance = static_cast<float>(std::sqrt(dx * dx + dy * dy + dz * dz));
    heard.pos[0] = x, heard.pos[1] = y, heard.pos[2] = z;
    heard.source = source;
    // shouldReplaceVibration
    Vibrations& v = ear.heard;
    if (v.next.any()) {
        if (static_cast<i64>(time_) != v.next_tick) return;
        if (heard.distance > v.next.distance) return;
        if (heard.distance == v.next.distance && frequency_of(heard) <= frequency_of(v.next)) return;
    }
    v.next = heard;
    v.next_tick = static_cast<i64>(time_);
    wake_ear(ear);
}

// ...of what stands on it, whatever else is on its way (forceScheduleVibration).
void Game::force_vibration(u32 gadget, u32 event, u32 who) {
    schedule_vibration(gadget, event, ents_.x[who], ents_.y[who], ents_.z[who], event_source(who));
}

void Game::wake_ear(Ear& ear) {
    if (ear.awake) return;
    ear.awake = true;
    waking_ears_.push_back(static_cast<u32>(&ear - ears_.data()));
}

// ---------------------------------------------------------------------------- the way there

// Level.tickBlockEntities, of those to which something is on its way: in the order they were made, where blocks tick. What is
// heard while this runs is a candidate of this tick, which none takes before the next.
void Game::tick_ears() {
    if (!waking_ears_.empty()) {
        awake_ears_.insert(awake_ears_.end(), waking_ears_.begin(), waking_ears_.end());
        waking_ears_.clear();
        std::erase(awake_ears_, kNone);
        std::sort(awake_ears_.begin(), awake_ears_.end(), [&](u32 a, u32 b) { return ears_[a].made < ears_[b].made; });
    }
    usize kept = 0;
    for (usize i = 0; i < awake_ears_.size(); ++i) {
        const u32 entry = awake_ears_[i];
        if (entry == kNone) continue;  // (it went with its block)
        const u32 gadget = ears_[entry].gadget;
        const BlockPos pos{gadgets_[gadget].x, gadgets_[gadget].y, gadgets_[gadget].z};
        if (const world::Chunk* chunk = world_.find(pos.x >> 4, pos.z >> 4); chunk && chunk->block_ticking())
            tick_vibrations(gadget, pos);
        if (awake_ears_[i] == kNone) continue;  // (...or did just now)
        Ear& ear = ears_[entry];
        if (!ear.heard.now.any() && !ear.heard.next.any()) {
            ear.awake = false;
            continue;
        }
        awake_ears_[kept++] = entry;
    }
    awake_ears_.resize(kept);
}

// VibrationSystem.Ticker.tick
void Game::tick_vibrations(u32 gadget, BlockPos pos) {
    Vibrations* v = &ear_of(gadget)->heard;
    if (!v->now.any()) {
        // trySelectAndScheduleVibration; VibrationSelector.chosenCandidate: what an earlier tick brought. (It is told of as
        // it sets out, and again below if it was read from a tag.)
        if (!v->next.any() || v->next_tick >= static_cast<i64>(time_)) return;
        v->now = v->next;
        v->travel = floor_int(static_cast<double>(v->now.distance));  // User.calculateTravelTimeInTicks
        v->next = {};                                                 // startOver
        send_vibration_particle(v->now.pos[0], v->now.pos[1], v->now.pos[2], pos, v->travel);
        ear_changed(pos);
        if (!ear_at(pos)) return;  // (a comparator that heard of it may have set off anything)
        v = &ear_of(gadget)->heard;
    }
    bool changed = v->travel > 0;
    // tryReloadVibrationParticle
    if (UNLIKELY(v->reload)) {
        const double* origin = v->now.pos;
        const double to[3] = {pos.x + 0.5, pos.y + 0.5, pos.z + 0.5};
        const i32 whole = floor_int(static_cast<double>(v->now.distance));
        const double alpha = 1.0 - static_cast<double>(v->travel) / static_cast<double>(whole);
        const auto lerp = [&](u32 a) { return origin[a] + alpha * (to[a] - origin[a]); };
        if (send_vibration_particle(lerp(0), lerp(1), lerp(2), pos, v->travel)) v->reload = false;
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
    if (Ear* ear = gadgets_[gadget].alive ? ear_of(gadget) : nullptr) ear->heard.now = {};
    return true;
}

// VibrationInfo.getEntity: the entity itself, or - of one that was read from a tag - whoever has its uuid; kNone: it is not
// here (any more).
u32 Game::vibration_entity(const EventSource& s) {
    if (!s.there) return kNone;
    if (s.entity != 0) return ents_.resolve(s.entity);
    return ents_.find(s.uuid);
}

// "level.sendParticles(new VibrationParticleOption(positionSource, travelTimeInTicks), x, y, z, 1, 0, 0, 0, 0) > 0": was
// anybody near enough to be told?
bool Game::send_vibration_particle(double x, double y, double z, BlockPos to, i32 ticks) {
    const cb::LevelParticles::Vibration option{to.x, to.y, to.z, static_cast<u32>(ticks)};
    return send_particles(gen::particle::kVibration, x, y, z, 1, 0.0, 0.0, 0.0, 0.0, 0, cb::LevelParticles::kNoBlock, &option) >
           0;
}

// VibrationSystem.User.onDataChanged -> BlockEntity.setChanged: its chunk is to be written, and the comparators that read it
// hear of it.
void Game::ear_changed(BlockPos pos) {
    world_.mark_dirty(pos.x, pos.z);
    container_changed(pos);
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

// SculkSensorBlockEntity / SculkShriekerBlockEntity.saveAdditional: its number, and VibrationSystem.Data.CODEC as `listener`.
void Game::write_ear(const Ear& ear, bool shrieker, nbt::Writer& w) {
    w.put_int(shrieker ? "warning_level" : "last_vibration_frequency", ear.number);
    const Vibrations& v = ear.heard;
    w.begin_compound("listener");
    if (v.now.any()) write_vibration(w, "event", v.now);
    w.begin_compound("selector");
    if (v.next.any()) write_vibration(w, "event", v.next);
    w.put_long("tick", v.next.any() ? v.next_tick : -1);
    w.end_compound();
    w.put_int("event_delay", v.travel);
    w.end_compound();
}

// ...loadAdditional: "input.read("listener", VibrationSystem.Data.CODEC).orElseGet(VibrationSystem.Data::new)" - the selector
// with its tick has to be there, and a delay that is no number, or less than nought, is none of it.
void Game::read_ear_tag(nbt::Tag tag, bool shrieker, Ear& ear) {
    ear.number = int_or(tag, shrieker ? "warning_level" : "last_vibration_frequency", 0);
    ear.heard = {};
    const nbt::Tag listener = tag.get("listener");
    if (listener.type != nbt::kCompound) return;
    const nbt::Tag selector = listener.get("selector"), delay = listener.get("event_delay");
    if (selector.type != nbt::kCompound) return;
    const nbt::Tag tick = selector.get("tick");
    if (!tick.numeric() || (delay && (!delay.numeric() || delay.as_int() < 0))) return;
    Vibrations read;
    read_vibration(listener.get("event"), read.now);
    if (!read.now.any()) read.now = {};
    if (read_vibration(selector.get("event"), read.next)) read.next_tick = tick.as_long();
    if (!read.next.any()) read.next = {};
    read.travel = delay ? delay.as_int() : 0;
    read.reload = true;
    ear.heard = read;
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
