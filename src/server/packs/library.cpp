// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/library.hpp"

#include <algorithm>

namespace server::packs {

namespace {

template <class T>
const T* by_name(const std::vector<T>& all, std::string_view id) {
    const auto at =
        std::lower_bound(all.begin(), all.end(), id, [](const T& one, std::string_view name) { return one.id < name; });
    return at != all.end() && at->id == id ? &*at : nullptr;
}

}  // namespace

const Function* Functions::function(std::string_view id) const { return by_name(all, id); }
const FunctionTag* Functions::tag(std::string_view id) const { return by_name(tags, id); }

const std::shared_ptr<const Functions>& Functions::none() {
    static const std::shared_ptr<const Functions> nothing = std::make_shared<const Functions>();
    return nothing;
}
const std::shared_ptr<const Loot>& Loot::none() {
    static const std::shared_ptr<const Loot> nothing = std::make_shared<const Loot>();
    return nothing;
}

// (A reader that finds what was there before hands that on: another object is something else to tell.)
Parts parts_of(const Library& last, const Library& now) {
    Parts parts = last.parts;
    if (now.tags != last.tags) parts.tags = now.version;
    if (now.recipes != last.recipes) parts.recipes = now.version;
    if (now.advancements != last.advancements) parts.advancements = now.version;
    return parts;
}

}  // namespace server::packs
