// SPDX-License-Identifier: GPL-3.0-or-later
// A map in a frame: who is told what it shows, and the mark it leaves on it. From the 26.3 jar: ServerEntity.sendChanges (the
// part that begins "if (this.entity instanceof ItemFrame frame && this.tickCount % 10 == 0)"), MapItemSavedData.tickCarriedBy
// with a frame, removedFromFrame, MapFrame, ItemFrame.removeFramedMap.
//
// Vanilla makes every player of the level a holder of every map that hangs in a frame somewhere in it, and with every tenth
// tick of each frame looks through them all, once for each of them. What each of them is told is the same: all of the map once,
// and what changes on it. So here a map in frames has one holder for all who look at it (MapData::Holder::kFrames), which
// gathers what changes as a player's does; with every tenth loop what it gathered is written once, and copied to everybody who
// has been told the rest (FramedMap::told). Two things of that differ from vanilla:
//
//  * It is told to who is shown a frame with it, as that begins, and for as long as it lasts - not to the whole level. No
//    client shows what it has of a map but on one of its frames, or in a hand (which is the carrier's to be told). Whoever sees a
//    frame again after it saw none is told all of it again.
//  * Of maps that somebody begins to see, so many are told in a loop (kFramedAtOnce), and the rest in the next ones: a wall of a
//    hundred is there within a second.
//
// A frame whose map shows another dimension: the map is a copy here (server/items/maps.cpp, "a map held where it is not
// drawn"), kept and told on as for somebody who carries it. The mark of such a frame is NOT here: vanilla puts one on the map
// where that has the same coordinates.
#include <algorithm>

#include "server/game.hpp"
#include "server/items/maps.hpp"

namespace server {

using namespace proto;

namespace {
constexpr u32 kFramedTurn = 10;   // "this.tickCount % 10 == 0", of every frame in its own loop; here of every map
constexpr u32 kFramedAtOnce = 8;  // so many whole maps for one player and loop
}  // namespace

// MapItemSavedData.tickCarriedBy's mark for the frame, where there is one to put: "if (placedInFrame != null &&
// this.trackingPosition)".
void Game::mark_frame(MapData& map, const Hung& h, u32 dir) {
    if (map.foreign || !map.tracking) return;
    // "getDirection().get2DDataValue() * 90": of one on a floor or under a ceiling that is -1
    const i32 turned = dir < world::kNorth ? -90 : static_cast<i32>(hanging::quarter(dir)) * 90;
    map.put_frame({h.pos.x, h.pos.y, h.pos.z, turned}, map_rotation(static_cast<double>(turned)));
}

// What the frame in `slot` holds is another, or it has come into the world with it: if that is a map - of which there is any -,
// whoever sees the frame is to be told what it shows.
void Game::frame_takes(u32 slot) {
    const u32 row = ents_.by_slot(slot);
    Hung& h = hung_[hung_of_slot_[slot]];
    const i32 number = framed_map_of(ents_.item[row]);
    if (h.map != kNone && (number < 0 || h.map != static_cast<u32>(number))) frame_lets_go(slot, true);
    if (number < 0 || number > shared_.last_map()) return;
    const u32 id = static_cast<u32>(number);
    if (h.map == id) return mark_frame(*maps_[id], h, ents_.hung_dir(row));  // (it hangs in another place, or faces another way)
    if (maps_.size() <= id) maps_.resize(id + 1);
    if (!maps_[id]) {  // (another dimension's: asked for, as for who begins to carry it - Game::hold_map)
        maps_[id] = std::make_unique<MapData>();
        maps_[id]->foreign = true;
        copies_.push_back(id);
    }
    MapData& map = *maps_[id];
    if (map.framed == kNone) {
        map.framed = static_cast<u32>(framed_.size());
        framed_.push_back({id, {}, {}, {}, false});
        MapData::Holder& all = map.carried_by.emplace_back();
        all.who = Uuid{~0ull, MapData::Holder::kFrames};
        all.game = MapData::Holder::kFrames;
        copies_changed_ |= map.foreign;
    }
    h.map = id;
    framed_[map.framed].frames.push_back(slot);
    mark_frame(map, h, ents_.hung_dir(row));
    for (u32 pi = 0; pi < players_.size(); ++pi)
        if (tracker_.sees(pi, row)) framed_asks_.emplace_back(ents_.slot[pi], id);
}

// The frame has that map no more. `taken`: it was taken out, or down - removedFromFrame: its mark is off the map. (Of one whose
// chunk goes the mark stays, as the map's file keeps it.)
void Game::frame_lets_go(u32 slot, bool taken) {
    Hung& h = hung_[hung_of_slot_[slot]];
    if (h.map == kNone) return;
    const u32 id = h.map;
    h.map = kNone;
    MapData& map = *maps_[id];
    if (taken && !map.foreign) map.take_frame(h.pos.x, h.pos.y, h.pos.z);
    FramedMap& f = framed_[map.framed];
    const auto at = std::find(f.frames.begin(), f.frames.end(), slot);
    *at = f.frames.back();
    f.frames.pop_back();
    if (!f.frames.empty()) return;
    std::erase_if(map.carried_by, [](const MapData::Holder& o) { return o.game == MapData::Holder::kFrames; });
    copies_changed_ |= map.foreign;  // (nobody may carry it either: Game::tend_copies)
    const u32 place = map.framed;
    map.framed = kNone;
    if (place + 1 != framed_.size()) {
        framed_[place] = std::move(framed_.back());
        maps_[framed_[place].map]->framed = place;
    }
    framed_.pop_back();
}

bool Game::sees_framed(u32 pi, const FramedMap& f) const {
    return std::any_of(f.frames.begin(), f.frames.end(), [&](u32 slot) { return tracker_.sees(pi, ents_.by_slot(slot)); });
}

// Who is another player from now on, or none of this game's, has been told nothing (Game::leave_maps).
void Game::forget_framed(u32 seat) {
    for (FramedMap& f : framed_)
        if (seat / 64 < f.told.size()) f.told[seat / 64] &= ~(1ull << (seat & 63));
    std::erase_if(framed_asks_, [&](const auto& ask) { return ask.first == seat; });
}

// All of a map, to one who has begun to see it: written once for all who do before it changes.
void Game::tell_framed(u32 pi, FramedMap& f) {
    base::ByteBuf& to = out(pi);
    f.asked = true;
    if (!f.whole.empty()) {
        to.append(f.whole.data(), f.whole.size());
        return;
    }
    MapData::Holder all;  // (one that has been told nothing)
    const usize at = to.len;
    send_map(pi, f.map, *maps_[f.map], all);
    f.whole.assign(to.data + at, to.data + to.len);
}

// With the end of every loop, where there are maps in frames: whoever was shown one since the last is told all of it; and of a
// tenth of the maps, what changed since their last turn, to who was.
void Game::tend_framed() {
    for (const auto& [seat, slot] : tracker_.frames_shown())
        if (slot < hung_of_slot_.size() && hung_of_slot_[slot] != kNone && hung_[hung_of_slot_[slot]].map != kNone)
            framed_asks_.emplace_back(seat, hung_[hung_of_slot_[slot]].map);
    tracker_.frames_shown().clear();
    if (UNLIKELY(!framed_asks_.empty())) {
        framed_given_.assign(ents_.slot_count(), 0);
        usize kept = 0;
        for (const auto& [seat, id] : framed_asks_) {
            const u32 pi = ents_.by_slot(seat);
            if (pi >= players_.size() || id >= maps_.size() || !maps_[id] || maps_[id]->framed == kNone) continue;
            FramedMap& f = framed_[maps_[id]->framed];
            if (f.told.size() <= seat / 64) f.told.resize(seat / 64 + 1);
            const u64 bit = 1ull << (seat & 63);
            if ((f.told[seat / 64] & bit) || !sees_framed(pi, f)) continue;
            // (...of a copy, when something has come of it)
            if (framed_given_[seat] == kFramedAtOnce || (maps_[id]->foreign && !maps_[id]->known)) {
                framed_asks_[kept++] = {seat, id};
                continue;
            }
            ++framed_given_[seat];
            f.told[seat / 64] |= bit;
            tell_framed(pi, f);
        }
        framed_asks_.resize(kept);
    }
    for (usize i = tick_ % kFramedTurn; i < framed_.size(); i += kFramedTurn) turn_framed(framed_[i]);
}

// ...the turn of one. (tickCarriedBy with it: who carries the map no more is no holder of it, and off it. And in the nether every
// mark spins.)
void Game::turn_framed(FramedMap& f) {
    MapData& map = *maps_[f.map];
    if (map.foreign && !map.known) return;
    if (!map.foreign) {
        drop_stale_holders(f.map);
        if (dimension_ == kNetherDimension)
            for (const u32 slot : f.frames) mark_frame(map, hung_[hung_of_slot_[slot]], ents_.hung_dir(ents_.by_slot(slot)));
    }
    MapData::Holder& all = *map.watcher(MapData::Holder::kFrames);
    if (!f.asked) f.whole.clear();
    f.asked = false;
    if (!all.dirty_data && !map.marks_due(all)) return;
    // Who has been told of it, and sees it still: the others are told all of it when they do again.
    u32 first = kNone;
    usize at = 0, len = 0;
    for (usize w = 0; w < f.told.size(); ++w)
        for (u64 bits = f.told[w]; bits != 0; bits &= bits - 1) {
            const u32 seat = static_cast<u32>(w * 64) + static_cast<u32>(std::countr_zero(bits)), pi = ents_.by_slot(seat);
            if (pi >= players_.size() || !sees_framed(pi, f)) {
                f.told[w] &= ~(bits & -bits);
                continue;
            }
            if (first == kNone) {
                first = pi, at = out(pi).len;
                send_map(pi, f.map, map, all);
                len = out(pi).len - at;
                if (len == 0) return;  // (marks alone, which are told with every fifth)
                f.whole.clear();
            } else {
                out(pi).append(out(first).data + at, len);
            }
        }
    if (first == kNone) {  // Nobody: nothing is owed.
        all.dirty_data = false;
        all.marks = map.marks;
        f.whole.clear();
    }
}

}  // namespace server
