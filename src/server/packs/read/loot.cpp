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

// Whether what stands in a file can be one of these at all. A file is no name of another; and the codec of a modifier's and a
// slot source's registry is a TYPED_CODEC ("RegistryData(Registries.ITEM_MODIFIER, LootItemFunctions.TYPED_CODEC)"): one of them,
// where what somebody types may be a list too, or a tag (DIRECT_CODEC, which is what their readers read).
bool is_one(LootRegistry which, nbt::Tag tag, std::string& why) {
    if (tag.type == nbt::kCompound) return true;
    why = "Not a JSON object";
    return tag.type != nbt::kString && which != LootRegistry::kModifier && which != LootRegistry::kSlotSource;
}

// A registry, each entry by its codec (ResourceManagerRegistryLoadTask). What is the jar's still is entered by its name, and read
// when somebody asks for it (server/items/jar_loot.hpp) - but where it names a tag that holds something else now: what is read
// there is kept for good, and is of the jar's tags. So that is read here, as if a pack said it.
template <class T>
void read_registry(const Reading& r, const Loot& made, LootRegistry which, bool (*read)(LootReading&, nbt::Tag, T&),
                   Loot::Registry<T>& out) {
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
        auto one = std::make_shared<T>();
        std::string why;
        LootReading reading{nullptr, why};
        reading.made = &made, reading.may = &r.files.may();
        if (r.read(top, buffers, why) && is_one(which, buffers.doc.root(), why) && read(reading, buffers.doc.root(), *one))
            out.all.push_back({std::move(id), std::move(one)});
        else if (!r.files.may().over())  // (that is said once, of the pack)
            r.problems.wrong(folder, top, id, why);
    });
    std::sort(out.all.begin(), out.all.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
}

template <bool Whole>
bool read_number(LootReading& r, nbt::Tag tag, LootNumber& out) {
    return server::read_number(r, tag, Whole, out);
}

}  // namespace

// All of them, and then whether what they name is there (ValidationContext) - which is asked when all have been read, for a file
// may name one that is read behind it.
void read_loot(const Reading& r, Library& out) {
    auto loot = std::make_shared<Loot>();
    // (Their tags first, though vanilla has them behind the entries: there a set of a tag is empty until then, and full before
    // anybody looks into it.)
    for (usize which = 0; which < loot->tags.size(); ++which)
        loot->tags[which] = read_named_tags(r, loot_folder(static_cast<LootRegistry>(which)));
    read_registry(r, *loot, LootRegistry::kTable, &read_loot_table, loot->tables);
    read_registry(r, *loot, LootRegistry::kPredicate, &read_condition, loot->predicates);
    read_registry(r, *loot, LootRegistry::kFloat, &read_number<false>, loot->floats);
    read_registry(r, *loot, LootRegistry::kInt, &read_number<true>, loot->ints);
    read_registry(r, *loot, LootRegistry::kModifier, &read_item_modifier, loot->modifiers);
    read_registry(r, *loot, LootRegistry::kSlotSource, &read_slot_source, loot->slot_sources);
    if (r.files.may().over()) return;
    loot->tables_changed = tables_changed_by(*loot);
    loot->own_numbers = own_numbers_changed_by(*loot);
    out.loot = std::move(loot);
    std::vector<std::string> problems;
    if (!loot_problems(out, problems))
        r.problems.wrong("loot_table",
                         "what one of these names is not there, or comes back to it, or it asks for what its type does not give");
    for (const std::string& problem : problems) LOG_WARN("Found a validation problem in loot data: %s", problem.c_str());
}

}  // namespace server::packs
