// SPDX-License-Identifier: GPL-3.0-or-later
#include "proto/registries.hpp"

#include <algorithm>
#include <bit>

#include "base/live.hpp"
#include "proto/gen/current.hpp"

namespace proto::gen::reg {

LIVE_TABLE constinit Registry registries[] = {
#include PROTO_GEN_REGISTRIES_INC
};
static_assert(std::size(registries) == kRegistries);
LIVE_TABLE constinit bool apart = false;

u32 find(const Registry& r, std::string_view id) {
    if (!r.names || id.empty()) return kGone;
    const std::string_view* const end = r.names + r.count;
    const std::string_view* const at = std::find(r.names, end, id);
    return at != end ? static_cast<u32>(at - r.names) : kGone;
}

u32 to_draw(const Registry& r) {
    u32 n = r.count;
    for (u32 word = 0; r.taken && word < (r.jar + 63) / 64; ++word) n -= static_cast<u32>(std::popcount(r.taken[word]));
    return n;
}
u32 drawn(const Registry& r, u32 n) {
    if (LIKELY(!r.taken)) return n;
    for (u32 number = 0; number < r.count; ++number)
        if (has(r, number) && n-- == 0) return number;
    return 0;
}

u32 from_file_slow(const Registry& r, u32 number) {
    if (number < r.jar) return has(r, number) ? number : kGone;
    if (number >= r.kept) return kGone;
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
