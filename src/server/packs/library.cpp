// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/library.hpp"

#include <algorithm>

namespace server::packs {

namespace {

template <class T>
const T* named(const std::vector<T>& all, std::string_view id) {
    const auto at =
        std::lower_bound(all.begin(), all.end(), id, [](const T& one, std::string_view name) { return one.id < name; });
    return at != all.end() && at->id == id ? &*at : nullptr;
}

}  // namespace

const std::shared_ptr<const Loot>& Loot::none() {
    static const std::shared_ptr<const Loot> nothing = std::make_shared<const Loot>();
    return nothing;
}

const Function* Library::function(std::string_view id) const { return named(functions, id); }
const FunctionTag* Library::function_tag(std::string_view id) const { return named(function_tags, id); }

// (None of the three is read out of packs yet: they are the program's, and what a client has of them is what it would be told.
// Whoever puts one into the Library compares it here - by what is sent of it, not by its files - and gives it `now.version` where
// it differs; Game::Packs::tell_some tells it.)
Parts parts_of(const Library& last, const Library&) { return last.parts; }

}  // namespace server::packs
