// SPDX-License-Identifier: GPL-3.0-or-later
#include "entity/riding.hpp"

#include <algorithm>

namespace entity {

i32 Riding::place(u32 vehicle, u32 who) const {
    const std::span<const u32> all = passengers(vehicle);
    const auto at = std::find(all.begin(), all.end(), who);
    return at == all.end() ? -1 : static_cast<i32>(at - all.begin());
}

// (No circle can be made: Game::start_riding asks, as Entity.startRiding does.)
u32 Riding::root(u32 slot) const {
    for (u32 on = vehicle(slot); on != kNobody; on = vehicle(slot)) slot = on;
    return slot;
}

bool Riding::carries(u32 vehicle_slot, u32 who) const {
    for (u32 on = vehicle(who); on != kNobody; on = vehicle(on))
        if (on == vehicle_slot) return true;
    return false;
}

// (A list and not a walk that calls: a stack of a thousand pigs is a thousand deep.)
void Riding::indirect(u32 slot, std::vector<u32>& out) const {
    std::vector<u32> left;
    const auto push = [&](u32 of) {
        const std::span<const u32> all = passengers(of);
        left.insert(left.end(), all.rbegin(), all.rend());
    };
    push(slot);
    while (!left.empty()) {
        const u32 who = left.back();
        left.pop_back();
        out.push_back(who);
        push(who);
    }
}

void Riding::board(u32 who, u32 vehicle_slot, bool in_front) {
    own_.make(who).vehicle = vehicle_slot;
    std::vector<u32>& list = own_.make(vehicle_slot).passengers;
    list.insert(in_front ? list.begin() : list.end(), who);
}

void Riding::leave(u32 who) {
    Own* const o = own_.find(who);
    if (!o || o->vehicle == kNobody) return;
    const u32 on = o->vehicle;
    o->vehicle = kNobody;
    if (Own* v = own_.find(on)) std::erase(v->passengers, who);
    drop_if_idle(who);
    drop_if_idle(on);
}

bool Riding::take_change(u32 slot) {
    Own* const o = own_.find(slot);
    if (!o || o->passengers == o->told) return false;
    o->told = o->passengers;
    drop_if_idle(slot);
    return true;
}

void Riding::forget(u32 slot) {
    Own* const o = own_.find(slot);
    if (!o) return;
    const std::vector<u32> on_it = std::move(o->passengers);  // (none, as a rule: whoever removes it has let them off)
    o->passengers.clear();
    for (const u32 who : on_it)
        if (Own* p = own_.find(who)) p->vehicle = kNobody, drop_if_idle(who);
    leave(slot);
    own_.drop(slot);
}

// (One whose viewers have yet to be told that nobody is on it any more keeps its record until they are.)
void Riding::drop_if_idle(u32 slot) {
    const Own* const o = own_.find(slot);
    if (o && o->vehicle == kNobody && o->passengers.empty() && o->told.empty()) own_.drop(slot);
}

}  // namespace entity
