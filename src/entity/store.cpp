// SPDX-License-Identifier: GPL-3.0-or-later
#include "entity/store.hpp"

#include <bit>
#include <cstdlib>
#include <cstring>

#include "base/aligned.hpp"

namespace entity {

namespace {
template <class T>
void regrow(T*& p, u32 used, u32 cap) {
    // 64-byte alignment and a capacity that is a multiple of 64 rows: the tracker's SIMD scans
    // read whole 64-row blocks, and rows past the end must read as zeros, not as garbage.
    // Rows are moved to the new block as bytes: every column type, item stacks included, can be
    // relocated that way, and all-zero bytes are its empty value.
    const usize bytes = (static_cast<usize>(cap) * sizeof(T) + 63) & ~usize{63};
    T* fresh = static_cast<T*>(base::aligned_new(64, bytes));
    if (UNLIKELY(!fresh)) std::abort();
    if (used) std::memcpy(static_cast<void*>(fresh), p, static_cast<usize>(used) * sizeof(T));
    std::memset(static_cast<void*>(fresh + used), 0, bytes - static_cast<usize>(used) * sizeof(T));
    base::aligned_delete(p);
    p = fresh;
}
}  // namespace

Seats::Seats(u32 count) : free_((count + 63) / 64, ~0ull), count_(count) {
    if (count % 64) free_.back() = (1ull << (count % 64)) - 1;
}

u32 Seats::take() {
    for (usize w = 0; w < free_.size(); ++w) {
        if (!free_[w]) continue;
        const u32 bit = static_cast<u32>(std::countr_zero(free_[w]));
        free_[w] &= free_[w] - 1;
        return static_cast<u32>(w) * 64 + bit;
    }
    return kNone;
}

void Seats::give(u32 seat) {
    DCHECK(seat < count_ && !(free_[seat / 64] >> (seat % 64) & 1));
    free_[seat / 64] |= 1ull << (seat % 64);
}

// The seats are slots from the start, free, and never on the list of the free ones: nothing but a
// player is made in one.
Store::Store(u32 seats, u32 dimension, u32 most)
    : seats_(seats),
      most_(most),
      dimension_(dimension),
      rests_(seats) {
    DCHECK(seats < most && most <= kMaxEntities && dimension < kDimensions);
    slot_dense_.reserve(seats), handle_of_slot_.reserve(seats);
    for (u32 seat = 0; seat < seats; ++seat) slot_dense_.push_back(kNone), handle_of_slot_.push_back(handle_of(dimension, 1, seat));
    grow(1024);
}

Store::~Store() {
    for (u32 i = 0; i < n_; ++i) item[i] = {};  // the one column whose values own something (a patch reference)
    each_column([](auto*& col) { base::aligned_delete(col); });
}

void Store::grow(u32 cap) {
    cap = (cap + 63u) & ~63u;
    each_column([&](auto*& col) { regrow(col, n_, cap); });
    cap_ = cap;
}

void Store::clear_row(u32 i) {
    each_column([&](auto*& col) { col[i] = {}; });
}

void Store::move_row(u32 from, u32 to, Moves& moved) {
    each_column([&](auto*& col) { col[to] = col[from]; });
    slot_dense_[slot[to]] = to;
    moved.m[moved.n++] = {from, to};
}

void Store::new_slot() {
    handle_of_slot_.push_back(handle_of(dimension_, 1, static_cast<u32>(slot_dense_.size())));
    slot_dense_.push_back(kNone);
    rests_.emplace_back();
}

// Nine slots in a row, for a dragon: another's that have rested - or that are the first of too many that rest, as with
// the others - or nine new ones.
u32 Store::take_run() {
    if (!resting_runs_.empty() &&
        (clock_ms - resting_runs_.front().since >= kRestMs || resting_runs_.size() * kDragonSlots > kMostResting ||
         slot_dense_.size() + kDragonSlots > most_)) {
        const u32 first = resting_runs_.front().first;
        resting_runs_.erase(resting_runs_.begin());
        return first;
    }
    DCHECK(slot_dense_.size() + kDragonSlots <= most_);
    const u32 first = static_cast<u32>(slot_dense_.size());
    for (u32 i = 0; i < kDragonSlots; ++i) new_slot();
    ++dragon_runs_;
    return first;
}

u32 Store::create(u32 type_id, bool player, Uuid id, double px, double py, double pz, float yaw_deg, float pitch_deg,
                  Moves& moved, u32 seat) {
    DCHECK(type_id < proto::gen::entity_type::kCount);
    DCHECK(player ? seat < seats_ && slot_dense_[seat] == kNone : seat == kNone && room() > 0);
    moved.n = 0;
    if (UNLIKELY(n_ == cap_)) grow(cap_ * 2);
    u32 ei = n_, s = seat;
    if (player) {
        ei = players_++;
        if (ei != n_) move_row(ei, n_, moved);  // the first non-player gives up its row
    } else if (UNLIKELY(type_id == proto::gen::entity_type::kEnderDragon)) {
        s = take_run();
    } else if (first_free_ != kNone &&
               (clock_ms - rests_[first_free_].since >= kRestMs || free_ > kMostResting || slot_dense_.size() == most_)) {
        s = first_free_;
        first_free_ = rests_[s].next;
        --free_;
    } else {
        s = static_cast<u32>(slot_dense_.size());
        new_slot();
    }
    ++n_;
    clear_row(ei);
    slot_dense_[s] = ei;
    attrs.create(s, type_id);

    const proto::gen::entity_type::Info& info = proto::gen::entity_type::kInfo[type_id];
    x[ei] = px;
    y[ei] = py;
    z[ei] = pz;
    yaw[ei] = yaw_deg;
    pitch[ei] = pitch_deg;
    head_yaw[ei] = info.living ? yaw_deg : 0.0f;  // Entity.getYHeadRot() is 0 for everything not alive
    flags[ei] = static_cast<u16>(flag::kMoved | (info.living ? flag::kLiving : 0) | (info.track_deltas ? flag::kTrackDeltas : 0));
    type[ei] = static_cast<u16>(type_id);
    slot[ei] = s;
    main_hand[ei] = kMainHandRight;
    uuid[ei] = id;
    if (by_uuid_.kept()) enter_uuid(id, s);
    if (!player) teams.enter(s, id);
    return ei;
}

// (An entity with that UUID is in the table already: a remade index has it.)
void Store::enter_uuid(const Uuid& id, u32 s) {
    if (LIKELY(by_uuid_.add(id, s))) return;
    if (by_uuid_.asked())
        by_uuid_.make(uuid, slot, n_);
    else
        by_uuid_.give_up();
}

u32 Store::find(const Uuid& id) {
    if (UNLIKELY(!by_uuid_.kept())) by_uuid_.make(uuid, slot, n_);
    const u32 s = by_uuid_.find(id, [&](u32 at) {
        const u32 row = slot_dense_[at];
        return row != kNone && uuid[row] == id;
    });
    return s == kNone ? kNone : slot_dense_[s];
}

void Store::set_uuid(u32 ei, const Uuid& id) {
    uuid[ei] = id;
    if (by_uuid_.kept()) enter_uuid(id, slot[ei]);  // (what stands there for the one it had is believed no more)
    if (ei >= players_) teams.enter(slot[ei], id);
}

void Store::destroy(u32 ei, Moves& moved) {
    DCHECK(ei < n_);
    moved.n = 0;
    const u32 s = slot[ei];
    // (Whoever removes it has had it get off, and who sat on it: Game::remove_entity. What was left would name another's slot.)
    if (UNLIKELY(flags[ei] & flag::kMounted)) {
        while (!riding.passengers(s).empty()) get_off(slot_dense_[riding.passengers(s).back()]);
        get_off(ei);
    }
    slot_dense_[s] = kNone;
    if (s < cold_of_slot_.size() && cold_of_slot_[s]) {  // what a tag said of it goes with it
        cold_[cold_of_slot_[s] - 1] = {};
        cold_free_.push_back(cold_of_slot_[s]);
        cold_of_slot_[s] = 0;
    }
    attrs.destroy(s);
    effects.destroy(s);
    icons.drop(s);
    leads.drop(s), homes.drop(s);  // (nobody is told: a knot stays where who was tied to it is gone, as in vanilla)
    riding.forget(s);
    hulls.drop(s);
    teams.put(s, 0);  // (whether it is of its team no more is the scoreboard's: Game::Scores::gone)
    handle_of_slot_[s] = next_in_slot(handle_of_slot_[s]);
    if (UNLIKELY(type[ei] == proto::gen::entity_type::kEnderDragon)) {
        resting_runs_.push_back({s, clock_ms});
    } else if (s >= seats_) {  // (a seat is the next player's to be given)
        rests_[s] = {kNone, clock_ms};
        (first_free_ == kNone ? first_free_ : rests_[last_free_].next) = s;
        last_free_ = s;
        ++free_;
    }

    u32 hole = ei;
    if (ei < players_) {  // keep the player prefix dense: the last player fills the hole first
        const u32 last_player = --players_;
        if (hole != last_player) move_row(last_player, hole, moved);
        hole = last_player;
    }
    const u32 last = --n_;
    if (hole != last) move_row(last, hole, moved);
    clear_row(last);
}

void Store::board(u32 who, u32 vehicle, bool in_front) {
    riding.board(slot[who], slot[vehicle], in_front);
    flags[who] |= flag::kMounted, flags[vehicle] |= flag::kMounted;
    dirty[vehicle] |= kPassengersDirty;
}

void Store::get_off(u32 who) {
    const u32 on = riding.vehicle(slot[who]);
    if (on == Riding::kNobody) return;
    const u32 vehicle = slot_dense_[on];
    riding.leave(slot[who]);
    for (const u32 ei : {who, vehicle})
        if (riding.vehicle(slot[ei]) == Riding::kNobody && riding.passengers(slot[ei]).empty())
            flags[ei] &= static_cast<u16>(~flag::kMounted);
    dirty[vehicle] |= kPassengersDirty;
}

Cold& Store::make_cold(u32 ei) {
    const u32 s = slot[ei];
    if (s >= cold_of_slot_.size()) cold_of_slot_.resize(s + 1, 0);
    if (!cold_of_slot_[s]) {
        if (!cold_free_.empty()) {
            cold_of_slot_[s] = cold_free_.back();
            cold_free_.pop_back();
        } else {
            cold_.emplace_back();
            cold_of_slot_[s] = static_cast<u32>(cold_.size());
        }
    }
    return cold_[cold_of_slot_[s] - 1];
}

}  // namespace entity
