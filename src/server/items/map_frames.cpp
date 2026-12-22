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
//  * Of maps that somebody begins to see, so many are told in a loop, and the rest in the next ones; and of all that is told of
//    maps in frames, to everybody, so many bytes (server/items/framed_line.hpp): a crowd that comes to a wall of maps has it
//    a little later, and the tick is no longer for it.
//
// A frame whose map shows another dimension: the map is a copy here (server/items/maps.cpp, "a map held where it is not
// drawn"), kept and told on as for somebody who carries it. The mark of such a frame is NOT here: vanilla puts one on the map
// where that has the same coordinates.
#include <algorithm>

#include "server/game.hpp"
#include "server/items/maps.hpp"

namespace server {

using namespace proto;

// MapItemSavedData.tickCarriedBy's mark for the frame, where there is one to put: "if (placedInFrame != null &&
// this.trackingPosition)".
void Game::mark_frame(MapData& map, Hung& h, u32 dir) {
    h.mark_key = 0;
    if (map.foreign || !map.tracking) return;
    // "getDirection().get2DDataValue() * 90": of one on a floor or under a ceiling that is -1
    const i32 turned = dir < world::kNorth ? -90 : static_cast<i32>(hanging::quarter(dir)) * 90;
    h.mark_key = map.put_frame({h.pos.x, h.pos.y, h.pos.z, turned}, map_rotation(static_cast<double>(turned)));
}

// removedFromFrame, of the frame in `slot`: its mark is off the map. A mark is a block's: where another frame hangs in the same
// one with the same map, that puts its own there within ten ticks in vanilla. Nobody looks again here, so it is done now.
void Game::unmark_frame(MapData& map, u32 slot) {
    Hung& h = hung_[hung_of_slot_[slot]];
    h.mark_key = 0;
    if (map.foreign) return;
    map.take_frame(h.pos.x, h.pos.y, h.pos.z);
    for (const u32 other : framed_[map.framed].frames) {
        Hung& o = hung_[hung_of_slot_[other]];
        if (other != slot && o.pos == h.pos) mark_frame(map, o, ents_.hung_dir(ents_.by_slot(other)));
    }
}

// What the frame in `slot` holds is another, or it has come into the world with it: if that is a map - of which there is any -,
// whoever sees the frame is to be told what it shows. ("frame.getItem().getItem() instanceof MapItem": anything else may name a
// map in its components, and has the frame's box as large as one, but is none.)
void Game::frame_takes(u32 slot) {
    const u32 row = ents_.by_slot(slot);
    Hung& h = hung_[hung_of_slot_[slot]];
    const ItemStack& framed = ents_.item[row];
    const i32 number = !framed.empty() && framed.info().kind == gen::item_kind::kMap ? framed_map_of(framed) : -1;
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
        framed_.push_back({id, {}, {}, {}, {}, false});
        MapData::Holder& all = map.carried_by.emplace_back();
        all.who = Uuid{~0ull, MapData::Holder::kFrames};
        all.game = MapData::Holder::kFrames;
        copies_changed_ |= map.foreign;
    }
    h.map = id;
    framed_[map.framed].frames.push_back(slot);
    mark_frame(map, h, ents_.hung_dir(row));
    // ...and the marks its stack brings, a treasure's cross: the last of tickCarriedBy, whoever it is asked for. (No file keeps
    // those: after a restart it is the stack that has them. A copy's are its own game's to know.)
    if (!map.foreign) bring_marks(map, framed);
    for (u32 pi = 0; pi < players_.size(); ++pi)
        if (tracker_.sees(pi, row)) ask_framed(ents_.slot[pi], id);
}

// The frame has that map no more. `taken`: it was taken out, or down - removedFromFrame: its mark is off the map. (Of one whose
// chunk goes the mark stays, as the map's file keeps it.)
void Game::frame_lets_go(u32 slot, bool taken) {
    Hung& h = hung_[hung_of_slot_[slot]];
    if (h.map == kNone) return;
    const u32 id = h.map;
    h.map = kNone;
    MapData& map = *maps_[id];
    if (taken) unmark_frame(map, slot);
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

// Who sits there begins to see a frame with that map: is there anything to tell of it? Not to who was told, and has seen it or
// was told of nothing new since (turn_framed), nor twice to who stands in line for it.
void Game::ask_framed(u32 seat, u32 id) {
    FramedMap& f = framed_[maps_[id]->framed];
    const usize word = seat / 64;
    const u64 bit = 1ull << (seat & 63);
    if (f.told.size() <= word) f.told.resize(word + 1), f.waits.resize(word + 1);
    if ((f.told[word] | f.waits[word]) & bit) return;
    f.waits[word] |= bit;
    framed_line_.ask(seat, id);
}

// Who is another player from now on, or none of this game's, has been told nothing (Game::leave_maps).
void Game::forget_framed(u32 seat) {
    const usize word = seat / 64;
    const u64 bit = 1ull << (seat & 63);
    for (FramedMap& f : framed_)
        if (word < f.told.size()) f.told[word] &= ~bit, f.waits[word] &= ~bit;
    framed_line_.forget(seat);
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

// With the end of every loop, where there are maps in frames: whoever was shown one since the last is told all of it, in turn;
// and of a tenth of the maps, what changed since their last turn, to who was.
void Game::tend_framed() {
    for (const auto& [seat, slot] : tracker_.frames_shown())
        if (slot < hung_of_slot_.size() && hung_of_slot_[slot] != kNone && hung_[hung_of_slot_[slot]].map != kNone)
            ask_framed(seat, hung_[hung_of_slot_[slot]].map);
    tracker_.frames_shown().clear();
    if (UNLIKELY(!framed_line_.empty()))
        framed_line_.serve([&](u32 seat, u32 id, usize& bytes) {
            if (id >= maps_.size() || !maps_[id] || maps_[id]->framed == kNone) return FramedLine::Answer::kGone;
            FramedMap& f = framed_[maps_[id]->framed];
            const usize word = seat / 64;
            const u64 bit = 1ull << (seat & 63);
            if (word >= f.waits.size() || !(f.waits[word] & bit)) return FramedLine::Answer::kGone;
            const u32 pi = ents_.by_slot(seat);
            const bool sees = pi < players_.size() && sees_framed(pi, f);
            if (sees && maps_[id]->foreign && !maps_[id]->known)
                return FramedLine::Answer::kWaits;  // (nothing has come of it yet)
            f.waits[word] &= ~bit;
            if (!sees) return FramedLine::Answer::kGone;
            f.told[word] |= bit;
            const usize before = out(pi).len;
            tell_framed(pi, f);
            bytes = out(pi).len - before;
            return FramedLine::Answer::kTold;
        });
    // (One telling may be more than there is room for: a map that five hundred look at. The next waits then until the loops have
    // made up for it; what changes meanwhile is gathered.)
    constexpr i64 kRoom = static_cast<i64>(FramedLine::kBytes);
    framed_room_ = std::min(framed_room_ + kRoom, kRoom);
    for (usize k = 0, n = framed_turns(tick_, framed_.size()); k < n && framed_room_ > 0; ++k)
        framed_room_ -= static_cast<i64>(turn_framed(framed_[framed_turn(tick_, framed_.size(), k)]));
}

// ...the turn of one. (tickCarriedBy with it: who carries the map no more is no holder of it, and off it. And in the nether every
// mark spins.) How many bytes were told of it, to all of them together.
usize Game::turn_framed(FramedMap& f) {
    MapData& map = *maps_[f.map];
    if (map.foreign && !map.known) return 0;
    if (!map.foreign) {
        drop_stale_holders(f.map);
        if (dimension_ == kNetherDimension)
            for (const u32 slot : f.frames)
                if (Hung& h = hung_[hung_of_slot_[slot]]; h.mark_key != 0)
                    map.turn_frame(h.mark_key, h.pos.x, h.pos.z, map_rotation(0.0), &h.mark);
    }
    MapData::Holder& all = *map.watcher(MapData::Holder::kFrames);
    if (!f.asked) f.whole.clear();
    f.asked = false;
    if (!all.dirty_data && !map.marks_due(all)) return 0;
    // Who has been told of it, and sees it still: the others are told all of it when they do again.
    u32 first = kNone;
    usize at = 0, len = 0, told = 0;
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
                if (len == 0) return 0;  // (marks alone, which are told with every fifth)
                f.whole.clear();
            } else {
                out(pi).append(out(first).data + at, len);
            }
            told += len;
        }
    if (first == kNone) {  // Nobody: nothing is owed.
        all.dirty_data = false;
        all.marks = map.marks;
        f.whole.clear();
    }
    return told;
}

}  // namespace server
