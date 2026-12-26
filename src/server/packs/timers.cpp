// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/timers.hpp"

#include <algorithm>
#include <utility>

namespace server {

bool TimerQueue::take(i64 now, ScheduledFunction& out) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (events_.empty() || events_.front().due > now) return false;  // "event == null || event.triggerTime > currentTick"
    std::pop_heap(events_.begin(), events_.end(), later);
    out = std::move(events_.back().what);
    events_.pop_back();
    changed();
    return true;
}

void TimerQueue::schedule(ScheduledFunction what, bool replace) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (replace) take_out(what.name);
    const bool there = std::any_of(events_.begin(), events_.end(),
                                   [&](const Event& e) { return e.due == what.due && e.what.name == what.name; });
    if (!there && events_.size() < kMost) {
        const i64 due = what.due;
        events_.push_back({due, ++order_, std::move(what)});
        std::push_heap(events_.begin(), events_.end(), later);
    }
    changed();
}

u32 TimerQueue::take_out(std::string_view name) {
    const auto gone = std::remove_if(events_.begin(), events_.end(), [&](const Event& e) { return e.what.name == name; });
    const u32 count = static_cast<u32>(events_.end() - gone);
    if (count == 0) return 0;
    events_.erase(gone, events_.end());
    std::make_heap(events_.begin(), events_.end(), later);
    return count;
}

u32 TimerQueue::remove(std::string_view name) {
    std::lock_guard<std::mutex> lock(mutex_);
    const u32 count = take_out(name);
    changed();
    return count;
}

std::vector<std::string> TimerQueue::names() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::string> out;
    for (const Event& e : events_) out.push_back(e.what.name);
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

std::vector<ScheduledFunction> TimerQueue::all() const {
    std::vector<Event> events;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        events = events_;
    }
    std::sort(events.begin(), events.end(), [](const Event& a, const Event& b) { return later(b, a); });
    std::vector<ScheduledFunction> out;
    for (Event& e : events) out.push_back(std::move(e.what));
    return out;
}

void TimerQueue::load(const std::vector<ScheduledFunction>& kept, i64 now) {
    now_.store(now, std::memory_order_relaxed);
    for (const ScheduledFunction& one : kept) schedule(one, false);
}

}  // namespace server
