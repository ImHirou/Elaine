// SPDX-License-Identifier: GPL-3.0-or-later
#include "proto/registries.hpp"

#include <algorithm>
#include <atomic>
#include <bit>

#include "base/live.hpp"
#include "base/log.hpp"
#include "proto/gen/current.hpp"

namespace proto::gen::reg {

LIVE_TABLE constinit Registry registries[] = {
#include PROTO_GEN_REGISTRIES_INC
};
static_assert(std::size(registries) == kRegistries);
LIVE_TABLE constinit bool apart = false;

u32 find_carried(const Registry& r, std::string_view id) {
    if (!r.names || id.empty()) return kGone;  // (one that a filter has taken has no name)
    const std::string_view* const end = r.names + r.count;
    const std::string_view* const at = std::find(r.names, end, id);
    return at != end ? static_cast<u32>(at - r.names) : kGone;
}
u32 find(const Registry& r, std::string_view id) {
    const u32 number = find_carried(r, id);
    return LIKELY(!r.absent) || has(r, number) ? number : kGone;
}

u32 to_draw(const Registry& r) {
    u32 n = r.count;
    for (u32 word = 0; r.absent && word < (r.count + 63) / 64; ++word) n -= static_cast<u32>(std::popcount(r.absent[word]));
    return n;
}
u32 drawn(const Registry& r, u32 n) {
    if (LIKELY(!r.absent)) return n;
    for (u32 number = 0; number < r.count; ++number)
        if (has(r, number) && n-- == 0) return number;
    return 0;
}

namespace {
// A file of the world's has a number that its world.json knows nothing of. (Whoever reads it is a worker or a game: any thread.)
void say_that_it_was_never_given(const Registry& r, u32 number) {
    static std::atomic<bool> said{false};
    if (said.exchange(true, std::memory_order_relaxed)) return;
    LOG_ERROR(
        "The world's files know more of its data packs than its world.json does: one of them holds number %u of %.*s, and the "
        "last that was given is %u. That world.json is older than the rest, or was put back from a copy. What has such a number "
        "goes on without what it stood for - a stack loses an enchantment, a biome is plains -, and is written so: if there is "
        "the world.json of then, stop the server and put it back",
        number, static_cast<int>(r.key.size()), r.key.data(), r.kept - 1);
}
}  // namespace

u32 from_file_slow(const Registry& r, u32 number) {
    if (number < r.jar) return has(r, number) ? number : kGone;
    if (UNLIKELY(number >= r.kept)) return say_that_it_was_never_given(r, number), kGone;
    if (r.from) return r.from[number - r.jar];
    return number < r.count ? number : kGone;
}

const Registry* registry_named(std::string_view key) {
    if (!key.starts_with("minecraft:")) {
        for (const Registry& r : registries)
            if (r.key.substr(std::string_view("minecraft:").size()) == key) return &r;
        return nullptr;
    }
    const auto at = std::ranges::find(registries, key, &Registry::key);
    return at != std::end(registries) ? at : nullptr;
}

}  // namespace proto::gen::reg
