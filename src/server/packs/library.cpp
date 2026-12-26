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
template <class T>
const T* what(const std::vector<Entry<T>>& all, std::string_view id) {
    const Entry<T>* const at = named(all, id);
    return at ? at->what.get() : nullptr;
}

}  // namespace

const Function* Library::function(std::string_view id) const { return named(functions, id); }
const FunctionTag* Library::function_tag(std::string_view id) const { return named(function_tags, id); }
const LootCondition* Library::predicate(std::string_view id) const { return what(predicates, id); }
const ItemModifier* Library::modifier(std::string_view id) const { return what(modifiers, id); }
const LootTable* Library::loot_table(std::string_view id) const { return what(loot_tables, id); }
const SlotSource* Library::slot_source(std::string_view id) const { return what(slot_sources, id); }
const LootNumber* Library::number(std::string_view id, bool whole) const {
    return what(whole ? int_providers : float_providers, id);
}
bool Library::took_away(std::string_view registry, std::string_view id) const {
    if (LIKELY(gone.empty())) return false;
    return std::binary_search(gone.begin(), gone.end(), std::string(registry) + "/" + std::string(id));
}

// (None of the three is read out of packs yet: they are the program's, and what a client has of them is what it would be told.
// Whoever puts one into the Library compares it here - by what is sent of it, not by its files - and gives it `now.version` where
// it differs; Game::Packs::tell_some tells it.)
Parts parts_of(const Library& last, const Library&) { return last.parts; }

}  // namespace server::packs
