// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/commands/stopwatches.hpp"

#include "base/clock.hpp"

namespace server {

namespace {

i64 now_ms() { return static_cast<i64>(base::now_ns() / 1'000'000); }  // Stopwatches.currentTime: Util.getMillis

}  // namespace

Stopwatches::Stopwatches(const std::vector<KeptStopwatch>& kept) {
    const i64 now = now_ms();
    for (const KeptStopwatch& k : kept) all_.insert_or_assign(k.id, Stopwatch{now, k.elapsed_ms});
}

std::optional<double> Stopwatches::elapsed(std::string_view id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto at = all_.find(id);
    if (at == all_.end()) return std::nullopt;
    return static_cast<double>(at->second.elapsed(now_ms())) / 1000.0;
}

bool Stopwatches::add(std::string_view id) {
    std::lock_guard<std::mutex> lock(mutex_);
    return all_.try_emplace(std::string(id), Stopwatch{now_ms(), 0}).second;
}

bool Stopwatches::restart(std::string_view id) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto at = all_.find(id);
    if (at == all_.end()) return false;
    at->second = {now_ms(), 0};
    return true;
}

bool Stopwatches::remove(std::string_view id) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto at = all_.find(id);
    if (at == all_.end()) return false;
    all_.erase(at);
    return true;
}

std::vector<std::string> Stopwatches::ids() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::string> out;
    out.reserve(all_.size());
    for (const auto& [id, stopwatch] : all_) out.push_back(id);
    return out;
}

std::vector<KeptStopwatch> Stopwatches::kept() const {
    std::lock_guard<std::mutex> lock(mutex_);
    const i64 now = now_ms();
    std::vector<KeptStopwatch> out;
    out.reserve(all_.size());
    for (const auto& [id, stopwatch] : all_) out.push_back({id, stopwatch.elapsed(now)});
    return out;
}

}  // namespace server
