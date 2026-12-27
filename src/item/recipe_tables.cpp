// SPDX-License-Identifier: GPL-3.0-or-later
#include "item/recipe_tables.hpp"

#include <algorithm>
#include <cstring>

#include "world/block.hpp"

namespace item {

namespace rc = proto::gen::recipe;
namespace rb = proto::gen::recipe_book;

namespace {

static_assert(rb::kCrafting == static_cast<u32>(RecipeTable::kCrafting) &&
              rb::kCooking == static_cast<u32>(RecipeTable::kCooking) &&
              rb::kStonecutting == static_cast<u32>(RecipeTable::kStonecutting) &&
              rb::kSmithing == static_cast<u32>(RecipeTable::kSmithing) && Recipes::kTables == rb::kSmithing + 1);
static_assert(rb::kCount <= Recipes::kMostRows);

constinit const Recipes kOwn = [] {
    Recipes r;
    r.crafting = rc::kCrafting;
    r.cooking = rc::kCooking;
    r.stonecutting = rc::kStonecutting;
    r.smithing = rc::kSmithing;
    r.brewing = rc::kBrewing;
    r.ingredient_first = rc::kIngredientFirst;
    r.ingredient_items = rc::kIngredientItems;
    r.patch_first = rc::kPatchFirst;
    r.patch_bytes = rc::kPatchBytes;
    r.all = rb::kRecipes;
    r.displays = rb::kDisplays;
    r.display_bytes = rb::kBytes;
    r.numbers[rb::kCrafting] = rb::kCraftingNumbers;
    r.numbers[rb::kCooking] = rb::kCookingNumbers;
    r.numbers[rb::kStonecutting] = rb::kStonecuttingNumbers;
    r.numbers[rb::kSmithing] = rb::kSmithingNumbers;
    return r;
}();

// This thread's, and what is worked out of them. A furnace asks for both with every tick it burns: so there is always one,
// whoever's it is, and no `static` to be asked whether it is made (2 ns of the 4.5 that a lookup took: bench "smelting").
struct Here {
    const Recipes* of;
    const RecipeIndex* index;  // null: nobody has asked yet
};
constinit thread_local Here t_here{&kOwn, nullptr};

// The ingredients of a crafting recipe. (mcgen and the packs' reader fill what a recipe does not use with kNoIngredient.)
template <class F>
void ingredients_of(const rc::Crafting& c, F&& f) {
    for (const u16 ing : c.ing)
        if (ing != rc::kNoIngredient) f(ing);
}

// Which rows name an item: `each(row, f)` calls f(ingredient) for the ingredients of a row. A row is on an item's list once.
template <class F>
RecipeIndex::ByItem by_item(const Recipes& of, u32 rows, F&& each, u32 on_all = kNoRecipe) {
    const u32 items = world::item_count();
    RecipeIndex::ByItem out;
    out.first.assign(items + 1, 0);
    std::vector<u32> last(items);
    const auto walk = [&](auto&& put) {
        std::fill(last.begin(), last.end(), kNoRecipe);
        for (u32 row = 0; row < rows; ++row) {
            if (row == on_all) {
                for (u32 item = 0; item < items; ++item) put(item, row);
                continue;
            }
            each(row, [&](u32 ingredient) {
                for (const u16 item : of.items_of(ingredient)) {
                    if (last[item] == row) continue;
                    last[item] = row;
                    put(item, row);
                }
            });
        }
    };
    walk([&](u32 item, u32) { ++out.first[item + 1]; });
    for (u32 item = 0; item < items; ++item) out.first[item + 1] += out.first[item];
    out.of.resize(out.first[items]);
    std::vector<u32> at(out.first.begin(), out.first.end() - 1);
    walk([&](u32 item, u32 row) { out.of[at[item]++] = static_cast<u16>(row); });
    return out;
}

// RepairItemRecipe takes two of any item that wears (MAX_DAMAGE may come with a patch), so it is on every item's list, where its
// place in the order is kept. There is one at the most (RepairItemRecipe.INSTANCE, which a registry takes once).
u32 repair_of(const Recipes& of) {
    for (u32 i = 0; i < of.crafting.size(); ++i)
        if (of.crafting[i].kind == rc::kRepairItem) return i;
    return kNoRecipe;
}

}  // namespace

bool Recipes::takes(u32 ingredient, u32 item) const {
    const u16* const lo = ingredient_items.data() + ingredient_first[ingredient];
    const u16* const hi = ingredient_items.data() + ingredient_first[ingredient + 1];
    if (hi - lo == 1) return *lo == item;
    return std::binary_search(lo, hi, static_cast<u16>(item));
}

const Recipes& Recipes::the_jars() { return kOwn; }

RecipeIndex::RecipeIndex(const Recipes& of) {
    const u32 items = world::item_count();
    crafting = by_item(
        of, static_cast<u32>(of.crafting.size()), [&](u32 row, auto&& f) { ingredients_of(of.crafting[row], f); }, repair_of(of));
    stonecutting =
        by_item(of, static_cast<u32>(of.stonecutting.size()), [&](u32 row, auto&& f) { f(of.stonecutting[row].ingredient); });
    brewing = by_item(of, static_cast<u32>(of.brewing.size()), [&](u32 row, auto&& f) { f(of.brewing[row].reagent); });
    // The first cooking recipe of each type, in the order of the ids, that takes the item.
    for (auto& table : cook) table.assign(items, 0);
    for (usize i = of.cooking.size(); i-- > 0;) {
        for (const u16 item : of.items_of(of.cooking[i].ingredient)) {
            u16& first = cook[of.cooking[i].type][item];
            cook_twice |= first != 0;
            first = static_cast<u16>(i + 1);
        }
    }
    const usize words = (items + 63) / 64;
    const auto enter = [&](std::vector<u64>& set, u32 ingredient) {
        if (ingredient == rc::kNoIngredient) return;
        for (const u16 item : of.items_of(ingredient)) set[item >> 6] |= 1ull << (item & 63);
    };
    for (auto* set : {&smithing[0], &smithing[1], &smithing[2], &brewing_inputs, &brewing_reagents}) set->assign(words, 0);
    // (RecipeManager.finalizeRecipeLoading: a recipe that cannot be laid because one of its ingredients takes nothing - an empty
    // tag - names nothing for the others either. What is brewed is special, and is not asked that.)
    const auto nothing = [&](u32 ingredient) { return ingredient != rc::kNoIngredient && of.items_of(ingredient).empty(); };
    for (const rc::Smithing& s : of.smithing) {
        if (nothing(s.tmpl) || nothing(s.base) || nothing(s.addition)) continue;
        enter(smithing[0], s.tmpl), enter(smithing[1], s.base), enter(smithing[2], s.addition);
    }
    for (const rc::Brewing& b : of.brewing) enter(brewing_inputs, b.input), enter(brewing_reagents, b.reagent);
    for (usize n = 0; n < of.all.size(); ++n)
        if (of.all[n].table == rb::kBrewing) brewing_numbers.push_back(static_cast<u16>(n));
}

RecipeNames::RecipeNames(const Recipes& of) {
    const u32 n = static_cast<u32>(of.all.size());
    by_id.resize(n), keys.resize(n), by_key.resize(n);
    for (u32 i = 0; i < n; ++i) {
        by_id[i] = static_cast<u16>(i);
        keys[i] = recipe_key(of.all[i].id);
        by_key[i] = {keys[i], static_cast<u16>(i)};
        if (!(of.all[i].flags & rb::kSpecial)) learnable.push_back(static_cast<u16>(i));
    }
    std::ranges::sort(by_id, [&](u16 a, u16 b) { return std::strcmp(of.all[a].id, of.all[b].id) < 0; });
    std::ranges::sort(by_key);
}

u32 RecipeNames::find(const Recipes& of, std::string_view id) const {
    const auto at = std::lower_bound(by_id.begin(), by_id.end(), id,
                                     [&](u16 n, std::string_view want) { return std::string_view(of.all[n].id) < want; });
    return at != by_id.end() && of.all[*at].id == id ? *at : kNoRecipe;
}
u32 RecipeNames::find(u64 key) const {
    const auto at = std::ranges::lower_bound(by_key, key, {}, &std::pair<u64, u16>::first);
    return at != by_key.end() && at->first == key ? at->second : kNoRecipe;
}

const Recipes& recipes() { return *t_here.of; }

const RecipeIndex& recipe_index(const Recipes& of) {
    if (UNLIKELY(of.index)) return *of.index;
    static const RecipeIndex own(kOwn);  // (of data that never changes, read by every thread)
    return own;
}
const RecipeIndex& recipe_index() {
    if (UNLIKELY(!t_here.index)) t_here.index = &recipe_index(*t_here.of);
    return *t_here.index;
}

const RecipeNames& recipe_names(const Recipes& of) {
    if (UNLIKELY(of.names)) return *of.names;
    static const RecipeNames own(kOwn);
    return own;
}

u32 row_now(const Recipes& of, RecipeTable table, u32 row) {
    const Recipes& now = recipes();
    const std::span<const u16> numbers = of.numbers[static_cast<u32>(table)];
    if (LIKELY(&of == &now) || row >= numbers.size()) return row;
    const u32 n = recipe_names(now).find(recipe_names(of).keys[numbers[row]]);
    return n != kNoRecipe && now.all[n].table == static_cast<u32>(table) ? now.all[n].row : kNoRecipe;
}

void use_recipes(const Recipes* made) {
    const Recipes* const of = made ? made : &kOwn;
    const bool same = of == t_here.of;
    t_here = {of, nullptr};
    if (same) return;
    // (What the last one's results were made with is held by them no longer: item/recipes.cpp makes these anew.)
    if (!t_patches) return;
    for (const PatchId id : patches().recipe_results())
        if (id) patches().release(id);
    patches().recipe_results().clear();
}

std::span<const u8> recipes_told() { return recipes().told; }

bool same_recipes(const Recipes& a, const Recipes& b) {
    using std::ranges::equal;
    for (u32 t = 0; t < Recipes::kTables; ++t)
        if (!equal(a.numbers[t], b.numbers[t])) return false;
    return equal(a.crafting, b.crafting) && equal(a.cooking, b.cooking) && equal(a.stonecutting, b.stonecutting) &&
           equal(a.smithing, b.smithing) && equal(a.brewing, b.brewing) && equal(a.ingredient_first, b.ingredient_first) &&
           equal(a.ingredient_items, b.ingredient_items) && equal(a.patch_first, b.patch_first) &&
           equal(a.patch_bytes, b.patch_bytes) && equal(a.displays, b.displays) && equal(a.display_bytes, b.display_bytes) &&
           equal(a.told, b.told) && equal(a.in_the_jar, b.in_the_jar) &&
           equal(a.tests, b.tests, {}, &Recipes::Test::said, &Recipes::Test::said) &&
           equal(a.all, b.all, [](const rb::Recipe& x, const rb::Recipe& y) {
               return x.table == y.table && x.flags == y.flags && x.displays == y.displays && x.row == y.row &&
                      x.display == y.display && std::strcmp(x.id, y.id) == 0;
           });
}

}  // namespace item
