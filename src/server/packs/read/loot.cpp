// SPDX-License-Identifier: GPL-3.0-or-later
// `loot_table/`, `predicate/`, `item_modifier/`, `slot_source/`, `context_int_provider/`, `context_float_provider/`: what is
// drawn, and what it is made of (ReloadableServerRegistries) - docs/conventions/mining-and-loot.md.
#include <algorithm>
#include <utility>

#include "base/log.hpp"
#include "server/items/item_modifier.hpp"
#include "server/items/jar_loot.hpp"
#include "server/items/loot_table.hpp"
#include "server/items/slot_source.hpp"
#include "server/packs/read/readers.hpp"

namespace server::packs {

namespace {

// A registry, each entry by its codec (ResourceManagerRegistryLoadTask). What is the jar's still is entered by its name, and read
// when somebody asks for it (server/items/jar_loot.hpp) - but where it names a tag that holds something else now: what is read
// there is kept for good, and is of the jar's tags. So that is read here, as if a pack said it.
template <class T>
void read_registry(const Reading& r, LootRegistry which, bool (*read)(nbt::Tag, T&, std::string&), Loot::Registry<T>& out) {
    const std::string_view folder = loot_folder(which);
    if (!r.wants(folder)) return;
    out.touched = true;
    std::vector<std::string> tags;  // (as a set of entries says one, and as an entry of a pool does: "#minecraft:planks")
    for (const std::string_view tag : r.changed_tags_of(folder)) tags.push_back("#" + std::string(tag));
    const LootNames changed(tags.begin(), tags.end());
    Reading::Buffers buffers;
    r.files.each(folder, ".json", [&](std::string id, std::span<const Resources::Resource> stack) {
        const Resources::Resource& top = stack.back();
        if (r.files.own(top) && (changed.empty() || says_one(r.files.own_text(top), changed).empty())) {
            out.all.push_back({std::move(id), nullptr});
            return;
        }
        auto made = std::make_shared<T>();
        std::string why;
        if (r.read(top, buffers, why) && read(buffers.doc.root(), *made, why))
            out.all.push_back({std::move(id), std::move(made)});
        else if (!r.files.may().over())  // (that is said once, of the pack)
            r.problems.wrong(folder, top, id, why);
    });
    std::sort(out.all.begin(), out.all.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
}

// A registry whose codec is a TYPED_CODEC - "RegistryData(Registries.ITEM_MODIFIER, LootItemFunctions.TYPED_CODEC)", and
// SLOT_SOURCE's -: one of them, where what somebody types may be a list too (DIRECT_CODEC, which is what `Read` reads).
template <class T, bool (*Read)(nbt::Tag, T&, std::string&)>
bool read_typed(nbt::Tag tag, T& out, std::string& why) {
    if (tag.type == nbt::kCompound) return Read(tag, out, why);
    why = "Not a JSON object";
    return false;
}

template <bool Whole>
bool read_number(nbt::Tag tag, LootNumber& out, std::string& why) {
    return read_loot_number(tag, Whole, out, why);
}

}  // namespace

// All of them, and then whether what they name is there (ValidationContext) - which is asked when all have been read, for a file
// may name one that is read behind it.
void read_loot(const Reading& r, Library& out) {
    auto loot = std::make_shared<Loot>();
    read_registry(r, LootRegistry::kTable, &read_loot_table, loot->tables);
    read_registry(r, LootRegistry::kPredicate, &read_loot_condition, loot->predicates);
    read_registry(r, LootRegistry::kFloat, &read_number<false>, loot->floats);
    read_registry(r, LootRegistry::kInt, &read_number<true>, loot->ints);
    read_registry(r, LootRegistry::kModifier, &read_typed<ItemModifier, &read_item_modifier>, loot->modifiers);
    read_registry(r, LootRegistry::kSlotSource, &read_typed<SlotSource, &read_slot_source>, loot->slot_sources);
    if (r.files.may().over()) return;
    loot->tables_changed = tables_changed_by(*loot);
    loot->own_numbers = own_numbers_changed_by(*loot);
    out.loot = std::move(loot);
    std::vector<std::string> problems;
    if (!loot_problems(out, problems))
        r.problems.wrong("loot_table", "what one of these names is not there, or comes back to it");
    for (const std::string& problem : problems) LOG_WARN("Found loot table element validation problem in %s", problem.c_str());
}

}  // namespace server::packs
