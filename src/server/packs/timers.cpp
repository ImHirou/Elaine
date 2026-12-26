// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/timers.hpp"

#include <utility>

#include "base/log.hpp"

namespace server {

void TimerQueue::take_out(std::map<At, ScheduledFunction>::iterator event) {
    const auto named = named_.find(event->second.name);
    named->second.erase(event->first.due);
    if (named->second.empty()) named_.erase(named);
    bytes_ -= bytes_of(event->second);
    events_.erase(event);
}

bool TimerQueue::take(i64 now, ScheduledFunction& out) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto next = events_.begin();
    if (next == events_.end() || next->first.due > now) return false;  // "event == null || event.triggerTime > currentTick"
    out = next->second;
    take_out(next);
    changed();
    return true;
}

bool TimerQueue::schedule(ScheduledFunction what, bool replace) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (replace) take_out(what.name);
    const auto named = named_.find(what.name);
    bool kept = named != named_.end() && named->second.contains(what.due);
    if (!kept && events_.size() < kMost && bytes_ + bytes_of(what) <= kMostBytes) {
        bytes_ += bytes_of(what);
        named_[what.name].emplace(what.due, ++order_);
        const At at{what.due, order_};
        events_.emplace(at, std::move(what));
        kept = true;
    }
    changed();
    return kept;
}

u32 TimerQueue::take_out(std::string_view name) {
    const auto named = named_.find(name);
    if (named == named_.end()) return 0;
    const u32 count = static_cast<u32>(named->second.size());
    for (const auto& [due, order] : named->second) {
        const auto event = events_.find({due, order});
        bytes_ -= bytes_of(event->second);
        events_.erase(event);
    }
    named_.erase(named);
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
    for (const auto& [name, _] : named_) out.push_back(name);
    return out;
}

std::vector<ScheduledFunction> TimerQueue::all() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<ScheduledFunction> out;
    out.reserve(events_.size());
    for (const auto& [_, what] : events_) out.push_back(what);
    return out;
}

void TimerQueue::load(const std::vector<ScheduledFunction>& kept, i64 now) {
    now_.store(now, std::memory_order_relaxed);
    usize lost = 0;
    for (const ScheduledFunction& one : kept) lost += !schedule(one, false);
    if (lost != 0)
        LOG_WARN("%zu of the %zu functions that were put off are not: there are as many as are kept", lost, kept.size());
}

}  // namespace server
