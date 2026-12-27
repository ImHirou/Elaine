// SPDX-License-Identifier: GPL-3.0-or-later
#include "item/recipes.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <utility>
#include <vector>

#include "base/buf.hpp"
#include "base/few.hpp"
#include "item/codec.hpp"
#include "item/recipe_tables.hpp"
#include "item/stations.hpp"
#include "item/tool.hpp"
#include "proto/static_data.hpp"
#include "proto/varint.hpp"
#include "world/block.hpp"

#include PROTO_GEN_ITEMS_HPP

namespace item {

namespace rc = proto::gen::recipe;

bool accepts(u32 ingredient, u32 item) { return recipes().takes(ingredient, item); }

namespace {

// ...of the program's own: what a menu asks of a tag that is an ingredient of its table (#loom_dyes).
bool own_takes(u32 ingredient, u32 item) { return Recipes::the_jars().takes(ingredient, item); }

// The components that recipe `patch` - 1 of a table puts on what it makes, as a patch of this thread's store: made when it is
// first wanted and held until the thread has other recipes (Patches::recipe_results). 0: it has none.
PatchId result_patch(const Recipes& t, u32 patch) {
    if (!patch) return 0;
    std::vector<PatchId>& held = patches().recipe_results();
    if (UNLIKELY(held.empty())) held.resize(t.patch_first.size() - 1);
    PatchId& its = held[patch - 1];
    // (Whoever made the table has read it once: it cannot fail.)
    if (UNLIKELY(!its) && nested_patch(t.patch(patch - 1), its) != Verdict::kOk) std::abort();
    return its;
}

// ItemStack.validateStrict: what ItemStackTemplate.create and apply hand over is a stack, or nothing.
ItemStack valid(ItemStack s) {
    u32 held, most;
    if (UNLIKELY(s.count() > s.max_stack())) return {};
    if (UNLIKELY(s.has_patch()) && (s.damageable_and_stackable() || !contained_sizes_fit(s, held, most))) return {};
    return s;
}

// ItemStackTemplate.create: whether it makes a stack at all does not hang on what it is made of, and is known by now - a count
// of nought says that it makes none.
ItemStack created(const Recipes& t, u32 item, u32 count, u32 patch) {
    if (LIKELY(!patch) || count == 0) return ItemStack(item, count);
    if (UNLIKELY(&t != &recipes())) {  // (others than this thread's, whose patches nobody holds)
        PatchId anew = 0;
        if (nested_patch(t.patch(patch - 1), anew) != Verdict::kOk) std::abort();  // (as below)
        return ItemStack(item, count, anew);
    }
    const PatchId its = result_patch(t, patch);
    patches().retain(its);
    return ItemStack(item, count, its);
}

// The entries of a patch over those of another (PatchedDataComponentMap.applyPatch).
void lay_over(PatchBuilder& onto, PatchId patch) {
    const std::span<const u8> wire = patches().wire(patch);
    for (const Patches::Entry& e : patches().entries(patch)) {
        if (e.removed)
            onto.remove(e.type);
        else
            onto.set(e.type, wire.subspan(e.off, e.len));
    }
}

// ItemStackTemplate.apply(count, additionalPatch): "new ItemStack(this.item, count, additionalPatch)", over which the template
// lays its own components, and which has to be a stack. What equals the item's own is no part of a patch
// (PatchedDataComponentMap.fromPatch). `given`: the caller's, who keeps it.
ItemStack applied(const Recipes& t, u32 item, u32 count, u32 patch, PatchId given) {
    if (count > kMaxCount) return {};  // (more than a stack of anything may be: a transmute adds to its count)
    if (LIKELY(!patch)) {
        if (!given) return valid(ItemStack(item, count));
        patches().retain(given);
        return valid(ItemStack(item, count, sanitized(item, given)));
    }
    PatchBuilder both(given);
    lay_over(both, result_patch(t, patch));
    PatchId made = 0;
    if (both.build(made) != Verdict::kOk) return {};
    return valid(ItemStack(item, count, sanitized(item, made)));
}

// CraftingInput: the grid's cells inside the bounding box of what is in it.
struct Input {
    const ItemStack* cell[9];
    u32 width = 0, height = 0, count = 0;  // ingredientCount: the cells that hold something
    u32 size() const { return width * height; }
    mutable u32 steps = 0;  // recipe_steps, of this one
};

bool matches_shaped(const Recipes& t, const rc::Crafting& c, const Input& in) {
    if (in.width != c.a || in.height != c.b) return false;
    u32 wanted = 0;
    for (u32 k = 0; k < in.size(); ++k) wanted += c.ing[k] != rc::kNoIngredient;
    if (in.count != wanted) return false;
    in.steps += 2 * in.size();
    // Ingredient.testOptionalIngredient: an empty pattern cell wants an empty grid cell.
    const auto fits = [&](bool flip) {
        for (u32 y = 0; y < c.b; ++y) {
            for (u32 x = 0; x < c.a; ++x) {
                const u32 ing = c.ing[(flip ? c.a - x - 1 : x) + y * c.a];
                const ItemStack& s = *in.cell[x + y * c.a];
                if (ing == rc::kNoIngredient ? !s.empty() : s.empty() || !t.takes(ing, s.item())) return false;
            }
        }
        return true;
    };
    return fits(true) || fits(false);
}

// StackedItemContents.canCraft: every ingredient needs a cell of its own. A matching in a graph
// of at most 9 x 9, by augmenting paths.
bool matches_shapeless(const Recipes& t, const rc::Crafting& c, const Input& in) {
    if (in.count != c.a) return false;
    if (in.size() == 1 && c.a == 1) return t.takes(c.ing[0], in.cell[0]->item());
    u32 items[9], n = 0;
    for (u32 k = 0; k < in.size(); ++k)
        if (!in.cell[k]->empty()) items[n++] = in.cell[k]->item();
    i32 cell_of[9];  // ingredient -> the cell it took
    std::fill_n(cell_of, 9, -1);
    i32 ing_of[9];  // cell -> the ingredient that took it
    std::fill_n(ing_of, 9, -1);
    for (u32 start = 0; start < n; ++start) {
        // Breadth-first over ingredients for a free cell, then flip the path.
        i32 from_cell[9], queue[9];  // from_cell[cell]: the ingredient that reached it
        std::fill_n(from_cell, 9, -1);
        u32 head = 0, tail = 0;
        queue[tail++] = static_cast<i32>(start);
        i32 free_cell = -1;
        while (head < tail && free_cell < 0) {
            const i32 ing = queue[head++];
            in.steps += n;
            for (u32 cell = 0; cell < n; ++cell) {
                if (from_cell[cell] >= 0 || !t.takes(c.ing[ing], items[cell])) continue;
                from_cell[cell] = ing;
                if (ing_of[cell] < 0) {
                    free_cell = static_cast<i32>(cell);
                    break;
                }
                queue[tail++] = ing_of[cell];
            }
        }
        if (free_cell < 0) return false;
        for (i32 cell = free_cell; cell >= 0;) {
            const i32 ing = from_cell[cell], was = cell_of[ing];
            cell_of[ing] = cell;
            ing_of[cell] = ing;
            cell = was;
        }
    }
    return true;
}

// TransmuteRecipe.matches / assemble. `out` receives the result when it matches.
bool transmute(const Recipes& t, const rc::Crafting& c, const Input& in, ItemStack& out) {
    const u32 lo = c.a, hi = c.b;
    if (in.count < lo + 1 || in.count > hi + 1) return false;
    const ItemStack* found = nullptr;
    u32 material = 0;
    for (u32 k = 0; k < in.size(); ++k) {
        const ItemStack& s = *in.cell[k];
        if (s.empty()) continue;
        if (t.takes(c.ing[0], s.item())) {
            if (found) return false;
            found = &s;
        } else if (t.takes(c.ing[1], s.item())) {
            if (++material > hi) return false;
        } else {
            return false;
        }
    }
    if (!found || material < lo || material > hi) return false;
    // createWithOriginalComponents: the result's item (the input's own when the recipe names none) with the input's component
    // patch, and what the recipe says of components over it.
    const auto make = [&](u32 extra) {
        return applied(t, c.result ? c.result : found->item(), c.count + extra, c.patch, found->patch());
    };
    const u32 size = c.extra ? material + c.count : c.count;
    if (size == 1) {  // a recipe that would hand back what went in is no recipe
        const ItemStack same = make(0);
        if (same.empty() || same_item_same_components(*found, same)) return false;
    }
    out = make(c.extra ? material : 0);
    return true;
}

}  // namespace

static_assert(static_cast<u32>(Cooker::kSmelting) == rc::kSmelting && static_cast<u32>(Cooker::kSmoking) == rc::kSmoking &&
              static_cast<u32>(Cooker::kBlasting) == rc::kBlasting && static_cast<u32>(Cooker::kCampfire) == rc::kCampfire &&
              rc::kCookers == 4);

namespace {

Smelting smelting_of(const Recipes& t, u32 row) {
    const rc::Cooking& s = t.cooking[row];
    return {s.result, s.patch, static_cast<u16>(row), s.count, s.ticks, s.experience};
}

}  // namespace

Smelting cooking(Cooker type, u32 item) {
    const u16 at = recipe_index().cook[static_cast<u32>(type)][item];
    return at ? smelting_of(recipes(), at - 1u) : Smelting{};
}
Smelting cooking(Cooker type, u32 item, u16& last) {
    const Recipes& t = recipes();
    const RecipeIndex& index = recipe_index(t);
    if (UNLIKELY(index.cook_twice) && last && last <= t.cooking.size()) {
        const rc::Cooking& c = t.cooking[last - 1u];
        if (c.type == static_cast<u32>(type) && t.takes(c.ingredient, item)) return smelting_of(t, last - 1u);
    }
    const u16 at = index.cook[static_cast<u32>(type)][item];
    if (!at) return {};
    last = at;
    return smelting_of(t, at - 1u);
}
ItemStack cooked(const Smelting& by) { return created(recipes(), by.result, by.count, by.patch); }

std::string_view cooking_name(u32 recipe) {
    const Recipes& t = recipes();
    return t.all[t.numbers[static_cast<u32>(RecipeTable::kCooking)][recipe]].id;
}

namespace {

template <usize N>
bool listed(const unsigned short (&items)[N], u32 item) {
    return std::binary_search(std::begin(items), std::end(items), item);
}

}  // namespace

// PotionContents.STREAM_CODEC: an optional potion first.
Brewer::Contents Brewer::contents_of(const ItemStack& s) {
    const Patches::Found contents = effective(s, component::kPotionContents);
    if (contents.state != Patches::State::kSet) return {};
    proto::Reader r(contents.value);
    if (r.u8v() == 0) return {true, 0};
    const u32 potion = r.varint();
    return {true, r.ok && potion < 64 ? 1ull << potion : 0};
}

// BrewingRecipe.matches, PotionIngredient.test, PotionsPredicate.matches.
bool Brewer::takes(const Recipes& t, u32 row, const ItemStack& bottle, const Contents& of_bottle) {
    const rc::Brewing& b = t.brewing[row];
    if (!t.takes(b.input, bottle.item())) return false;
    if ((b.asks & rc::kOfInput) && !of_bottle.there) return false;
    if ((b.asks & rc::kInputPotion) && !(of_bottle.potion & b.input_potions)) return false;
    if (b.asks & (rc::kOfReagent | rc::kReagentPotion)) {
        if (!std::exchange(looked_, true)) of_reagent_ = contents_of(reagent_);
        if (!of_reagent_.there || ((b.asks & rc::kReagentPotion) && !(of_reagent_.potion & b.reagent_potions))) return false;
    }
    if (UNLIKELY(b.reagent_test) && !reagent_holds(t, b.reagent_test)) return false;
    if (LIKELY(!b.input_test)) return true;
    const Recipes::Test& test = t.tests[b.input_test - 1u];
    return left_ > 0 && test.holds(test.what.get(), bottle, left_);
}

bool Brewer::reagent_holds(const Recipes& t, u16 test) {
    for (const auto& [of, said] : holds_)
        if (of == test) return said;
    const Recipes::Test& its = t.tests[test - 1u];
    return holds_.emplace_back(test, left_ > 0 && its.holds(its.what.get(), reagent_, left_)).second;
}

bool Brewer::makes(const ItemStack& bottle, ItemStack* out) {
    if (bottle.empty() || reagent_.empty()) return false;
    const Recipes& t = recipes();
    const Contents of_bottle = contents_of(bottle);
    u32 found = kNoRecipe;
    if (last_ && last_ <= t.brewing.size() && t.takes(t.brewing[last_ - 1u].reagent, reagent_.item()) &&
        takes(t, last_ - 1u, bottle, of_bottle)) {
        found = last_ - 1u;
    } else {
        for (const u16 row : recipe_index(t).brewing.rows(reagent_.item())) {
            if (!takes(t, row, bottle, of_bottle)) continue;
            found = row;
            break;
        }
    }
    if (found == kNoRecipe) return false;
    last_ = static_cast<u16>(found + 1);
    if (const rc::Brewing& b = t.brewing[found]; out) *out = created(t, b.result, b.count, b.patch);
    return true;
}

bool brewing_reagent(const ItemStack& stack) {
    return !stack.empty() && RecipeIndex::has(recipe_index().brewing_reagents, stack.item());
}

bool potion_input(const ItemStack& stack) {
    return !stack.empty() &&
           (RecipeIndex::has(recipe_index().brewing_inputs, stack.item()) || listed(rc::kPotionInputs, stack.item()));
}

bool cooking_experience(std::string_view name, float& out) {
    const Recipes& t = recipes();
    const u32 n = recipe_names(t).find(t, name);
    if (n == kNoRecipe || t.all[n].table != proto::gen::recipe_book::kCooking) return false;
    out = t.cooking[t.all[n].row].experience;
    return true;
}

u32 fuel_ticks(const ItemStack& s, bool fast) {
    if (s.empty()) return 0;
    if (UNLIKELY(s.has_patch()) && patches().find(s.patch(), component::kCookingFuel).state != Patches::State::kInherit) return 0;
    return fast ? s.info().fuel_ticks_fast : s.info().fuel_ticks;
}

bool said_fuel(const ItemStack& s, Resolvable& burns, Resolvable& speed) {
    if (LIKELY(!s.has_patch())) return false;
    const Patches::Found f = patches().find(s.patch(), component::kCookingFuel);
    if (f.state != Patches::State::kSet) return false;
    proto::Reader in(f.value);
    burns = read_resolvable(in);
    speed = read_resolvable(in);
    return true;
}

bool is_fuel(const ItemStack& s) {
    Resolvable burns, speed;
    return fuel_ticks(s) != 0 || said_fuel(s, burns, speed);
}

// ---------------------------------------------------------------------------- the menus without a block entity
// (item/stations.hpp)

namespace {

namespace reg = proto::reg;
namespace gi = proto::gen::item;
using State = Patches::State;

// put_varint stores eight bytes, whatever the number's length.
struct Number {
    u8 bytes[16];
    usize len;
    explicit Number(u32 v) : len(static_cast<usize>(proto::put_varint(bytes, v) - bytes)) {}
    std::span<const u8> span() const { return {bytes, len}; }
};

u32 varint_at(std::span<const u8> value, usize& at) {
    u32 v = 0;
    at += proto::get_varint_slow(value.data() + at, value.data() + value.size(), v);
    return v;
}

// The stack with what the builder says, and without what its item says anyway (PatchedDataComponentMap).
ItemStack rebuilt(u32 item, u32 count, PatchBuilder& patch) {
    PatchId id = 0;
    if (patch.build(id) != Verdict::kOk) return {};
    return ItemStack(item, count, sanitized(item, id));
}

// ItemEnchantments: levels by enchantment (in a patch: the count, then (enchantment, level) by enchantment).
struct Enchantments {
    base::Few<u8, 128> level{reg::enchantment::count()};
    bool present = false;  // the stack has the component at all
    u32 size() const {
        return static_cast<u32>(std::count_if(std::begin(level), std::end(level), [](u8 l) { return l != 0; }));
    }
};

// EnchantmentHelper.getComponentType: a book stores them, anything else has them.
u32 enchantments_type(const ItemStack& s) {
    return s.item() == gi::kEnchantedBook ? component::kStoredEnchantments : component::kEnchantments;
}

Enchantments enchantments_of(const ItemStack& s, u32 type) {
    Enchantments e;
    if (s.empty()) return e;
    const Patches::Found f = effective(s, type);
    if (f.state != State::kSet) {
        e.present = f.state == State::kInherit && default_of(s.item(), type).has;
        return e;
    }
    e.present = true;
    usize at = 0;
    for (u32 n = varint_at(f.value, at); n > 0 && at < f.value.size(); --n) {
        const u32 id = varint_at(f.value, at), level = varint_at(f.value, at);
        if (id < e.level.size()) e.level[id] = static_cast<u8>(level);
    }
    return e;
}

void set_enchantments(PatchBuilder& patch, u32 type, const Enchantments& e) {
    std::vector<u8> bytes((1 + 2 * e.size()) * proto::kVarIntMaxBytes);
    u8* p = proto::put_varint(bytes.data(), e.size());
    for (u32 id = 0; id < e.level.size(); ++id) {
        if (!e.level[id]) continue;
        p = proto::put_varint(p, id);
        p = proto::put_varint(p, e.level[id]);
    }
    patch.set(type, {bytes.data(), static_cast<usize>(p - bytes.data())});
}

bool is_curse(u32 enchantment) {
    return std::find(std::begin(rc::kCurses), std::end(rc::kCurses), enchantment) != std::end(rc::kCurses);
}

// EnchantmentHelper.hasAnyEnchantments: on it, or stored in it.
bool has_any_enchantments(const ItemStack& s) {
    return enchantments_of(s, component::kEnchantments).size() != 0 ||
           enchantments_of(s, component::kStoredEnchantments).size() != 0;
}

// GrindstoneMenu.removeNonCursesFrom: the curses stay, a book that stores nothing more is a book, and the cost of
// working on it again is what its curses alone would have made it (AnvilMenu.calculateIncreasedRepairCost).
ItemStack without_non_curses(const ItemStack& stack) {
    const u32 type = enchantments_type(stack);
    Enchantments e = enchantments_of(stack, type);
    PatchBuilder patch(stack.patch());
    u32 left = 0;
    if (e.present) {  // updateEnchantments: a stack without the component is left as it is, and has none
        for (u32 id = 0; id < reg::enchantment::count(); ++id)
            if (!is_curse(id)) e.level[id] = 0;
        left = e.size();
        set_enchantments(patch, type, e);
    }
    ItemStack made = rebuilt(stack.item(), stack.count(), patch);
    if (made.empty()) return {};
    u32 item = made.item();
    if (item == gi::kEnchantedBook && left == 0) item = gi::kBook;  // transmuteCopy(Items.BOOK): the same patch
    u64 cost = 0;
    for (u32 i = 0; i < left; ++i) cost = std::min<u64>(cost * 2 + 1, 2147483647);
    PatchBuilder again(made.patch());
    again.set(component::kRepairCost, Number(static_cast<u32>(cost)).span());
    return rebuilt(item, made.count(), again);
}

// "remaining1 + remaining2 + durability * 5 / 100" of GrindstoneMenu and RepairItemRecipe, as Java counts it: a
// max_damage may be any int a stack carries, and where Java's sum wraps C++'s is undefined. (Wrapped, it may be less than
// nought: what is taken from the durability by it wraps as well.)
static i32 repaired(i32 remaining1, i32 remaining2, i32 durability) {
    return java_add(java_add(remaining1, remaining2), java_mul(durability, 5) / 100);
}

// GrindstoneMenu.mergeItems: two of one item - what wears, repaired by what both have left and a twentieth more;
// what does not, two alike as a stack of two - with the curses of the second where the first has none of that curse.
ItemStack merged(const ItemStack& input, const ItemStack& additional) {
    if (input.item() != additional.item()) return {};
    const i32 durability = std::max(max_damage(input), max_damage(additional));
    const i32 remaining =
        repaired(max_damage(input) - damage_value(input), max_damage(additional) - damage_value(additional), durability);
    u32 count = 1;
    if (!input.damageable()) {
        if (input.max_stack() < 2 || !matches(input, additional)) return {};
        count = 2;
    }
    PatchBuilder patch(input.patch());
    if (input.damageable()) {
        patch.set(component::kMaxDamage, Number(static_cast<u32>(durability)).span());
        patch.set(component::kDamage,
                  Number(static_cast<u32>(std::clamp(java_sub(durability, remaining), 0, durability))).span());
    }
    // mergeEnchantsFrom: "if (!isCurse || newEnchantments.getLevel(enchant) == 0) newEnchantments.upgrade(enchant, level)"
    const u32 type = enchantments_type(input);
    if (Enchantments mine = enchantments_of(input, type); mine.present) {
        const Enchantments theirs = enchantments_of(additional, enchantments_type(additional));
        for (u32 id = 0; id < reg::enchantment::count(); ++id) {
            if (!theirs.level[id] || (is_curse(id) && mine.level[id] != 0)) continue;
            mine.level[id] = std::max(mine.level[id], theirs.level[id]);
        }
        set_enchantments(patch, type, mine);
    }
    const ItemStack made = rebuilt(input.item(), count, patch);
    return made.empty() ? ItemStack() : without_non_curses(made);
}

bool has_component(const ItemStack& s, u32 type) {
    const Patches::Found f = effective(s, type);
    return f.state == State::kSet || (f.state == State::kInherit && default_of(s.item(), type).has);
}

}  // namespace

bool stonecut_accepts(const ItemStack& stack, const Recipes* of) { return stonecut_count(stack, of) != 0; }

u32 stonecut_count(const ItemStack& stack, const Recipes* of) {
    return stack.empty() ? 0 : static_cast<u32>(recipe_index(of ? *of : recipes()).stonecutting.rows(stack.item()).size());
}

u32 stonecut_recipe(const ItemStack& stack, u32 index, const Recipes* of) {
    if (stack.empty()) return kNoRecipe;
    const std::span<const u16> rows = recipe_index(of ? *of : recipes()).stonecutting.rows(stack.item());
    return index < rows.size() ? rows[index] : kNoRecipe;
}

ItemStack stonecut(const ItemStack& stack, u32 index, const Recipes* of) {
    const u32 recipe = stonecut_recipe(stack, index, of);
    if (recipe == kNoRecipe) return {};
    const Recipes& t = of ? *of : recipes();
    const rc::Stonecutting& r = t.stonecutting[recipe];
    return created(t, r.result, r.count, r.patch);
}

bool is_banner(const ItemStack& stack) {
    if (stack.empty()) return false;
    const u32 block = stack.info().block;
    return block != proto::gen::kNoBlock && world::block_info(block).kind == proto::gen::block_kind::kBanner;
}

bool is_loom_dye(const ItemStack& stack) {
    return !stack.empty() && own_takes(rc::kLoomDyes, stack.item()) && has_component(stack, component::kDye);
}

bool is_loom_pattern(const ItemStack& stack) {
    return !stack.empty() && own_takes(rc::kLoomPatterns, stack.item()) &&
           has_component(stack, component::kProvidesBannerPatterns);
}

u32 loom_patterns(const ItemStack& pattern_item, u16 out[kMaxLoomPatterns]) {
    const auto of_tag = [&](const rc::PatternTag& tag) {
        const u32 n = std::min<u32>(tag.count, kMaxLoomPatterns);
        std::copy_n(rc::kPatternTagIds + tag.first, n, out);
        return n;
    };
    if (pattern_item.empty()) return of_tag(rc::kPatternTags[rc::kNoItemPatterns]);
    const Patches::Found f = effective(pattern_item, component::kProvidesBannerPatterns);
    if (f.state != State::kSet) return 0;
    // A HolderSet: 0 and a tag's name, or the count + 1 and the patterns.
    usize at = 0;
    const u32 head = varint_at(f.value, at);
    if (head == 0) {
        const u32 len = varint_at(f.value, at);
        const std::string_view name(reinterpret_cast<const char*>(f.value.data()) + at, len);
        for (const rc::PatternTag& tag : rc::kPatternTags)
            if (name == tag.name) return of_tag(tag);
        return 0;
    }
    const u32 n = std::min(head - 1, kMaxLoomPatterns);
    for (u32 i = 0; i < n; ++i) out[i] = static_cast<u16>(varint_at(f.value, at));
    return n;
}

u32 banner_layers(const ItemStack& banner) {
    const Patches::Found f = effective(banner, component::kBannerPatterns);
    if (f.state != State::kSet) return 0;
    usize at = 0;
    return varint_at(f.value, at);
}

ItemStack loom_result(const ItemStack& banner, const ItemStack& dye, u32 pattern) {
    if (banner.empty() || dye.empty()) return {};
    const Patches::Found colour = effective(dye, component::kDye);
    if (colour.state != State::kSet) return {};
    // BannerPatternLayers: the count, then (pattern as a holder: its id + 1, colour), the bottom layer first.
    const Patches::Found layers = effective(banner, component::kBannerPatterns);
    base::ByteBuf value;
    usize at = 0;
    const u32 n = layers.state == State::kSet ? varint_at(layers.value, at) : 0;
    u8* p = value.reserve(32 + (layers.state == State::kSet ? layers.value.size() : 0) + colour.value.size());
    p = proto::put_varint(p, n + 1);
    if (layers.state == State::kSet) {
        std::memcpy(p, layers.value.data() + at, layers.value.size() - at);
        p += layers.value.size() - at;
    }
    p = proto::put_varint(p, pattern + 1);
    std::memcpy(p, colour.value.data(), colour.value.size());
    p += colour.value.size();
    value.commit(p);
    PatchBuilder patch(banner.patch());
    patch.set(component::kBannerPatterns, {value.data, value.len});
    return rebuilt(banner.item(), 1, patch);
}

bool grindable(const ItemStack& stack) { return !stack.empty() && (stack.damageable() || has_any_enchantments(stack)); }

ItemStack grind(const ItemStack& input, const ItemStack& additional) {
    if (input.empty() && additional.empty()) return {};
    if (input.count() > 1 || additional.count() > 1) return {};
    if (input.empty() || additional.empty()) {
        const ItemStack& one = input.empty() ? additional : input;
        return has_any_enchantments(one) ? without_non_curses(one) : ItemStack();
    }
    return merged(input, additional);
}

i32 grind_experience(const ItemStack& stack) {
    const Enchantments e = enchantments_of(stack, enchantments_type(stack));
    i32 amount = 0;
    for (u32 id = 0; id < reg::enchantment::count(); ++id) {
        if (!e.level[id] || is_curse(id)) continue;
        // Enchantment.getMinCost: base + perLevelAboveFirst * (level - 1)
        const auto& [base, per] = rc::kEnchantmentMinCost[id];
        amount = java_add(amount, java_add(base, java_mul(per, e.level[id] - 1)));
    }
    return amount;
}

bool smithing_slot_takes(u32 slot, const ItemStack& stack) {
    return !stack.empty() && RecipeIndex::has(recipe_index().smithing[slot], stack.item());
}

ItemStack smith(const ItemStack& tmpl, const ItemStack& base, const ItemStack& addition, u32* recipe) {
    if (recipe) *recipe = kNoRecipe;
    // Ingredient.testOptionalIngredient: an ingredient the recipe has none of wants its slot empty.
    const Recipes& t = recipes();
    const auto takes = [&](u16 ingredient, const ItemStack& s) {
        return ingredient == rc::kNoIngredient ? s.empty() : !s.empty() && t.takes(ingredient, s.item());
    };
    for (const rc::Smithing& r : t.smithing) {
        ++recipe_steps;
        if (!takes(r.tmpl, tmpl) || !takes(r.base, base) || !takes(r.addition, addition)) continue;
        if (recipe) *recipe = static_cast<u32>(&r - t.smithing.data());
        if (r.kind == rc::kSmithTransform)  // TransmuteRecipe.createWithOriginalComponents: the base's patch on the result
            return applied(t, r.result, r.count, r.patch, base.patch());
        // SmithingTrimRecipe.applyTrim: an ArmorTrim of what the addition provides and the recipe's pattern (both as
        // holders: id + 1) - unless that is the trim the base has.
        const Patches::Found material = effective(addition, component::kProvidesTrimMaterial);
        if (material.state != State::kSet) return {};
        u8 bytes[32];
        usize at = 0;
        u8* p = proto::put_varint(bytes, varint_at(material.value, at));
        p = proto::put_varint(p, r.result + 1u);
        const std::span<const u8> trim(bytes, static_cast<usize>(p - bytes));
        if (const Patches::Found has = effective(base, component::kTrim); has.state == State::kSet &&
                                                                          has.value.size() == trim.size() &&
                                                                          std::equal(trim.begin(), trim.end(), has.value.begin()))
            return {};
        PatchBuilder patch(base.patch());
        patch.set(component::kTrim, trim);
        return rebuilt(base.item(), 1, patch);
    }
    return {};
}

bool is_extendable_map(const ItemStack& stack) { return !stack.empty() && own_takes(rc::kExtendableMaps, stack.item()); }

// ---------------------------------------------------------------------------- the recipes that work out what they make
// The CustomRecipes, DyeRecipe and ImbueRecipe: rows of kCrafting whose kind comes after kTransmute. Each is its
// class's matches and assemble in one - what matches is made at once (getRecipeFor, then assemble on the same grid) -
// and says whether it matched: a recipe that matches and makes nothing ends the search as vanilla's does.

namespace {

// A recipe among its tables and the grid it is held against, with what all of these ask.
struct Work {
    const Recipes& t;
    const rc::Crafting& c;
    const Input& in;
    // Ingredient.test, of the recipe's n-th: an empty stack is no ingredient's.
    bool takes(u32 n, const ItemStack& s) const {
        return c.ing[n] != rc::kNoIngredient && !s.empty() && t.takes(c.ing[n], s.item());
    }
    // TransmuteRecipe.createWithOriginalComponents(result, input, extra); and result.apply(components), result.create()
    ItemStack from(const ItemStack& input, u32 extra = 0) const {
        return applied(t, c.result ? c.result : input.item(), c.count + extra, c.patch, input.patch());
    }
    ItemStack with(u32 type, const base::ByteBuf& value) const {
        PatchBuilder patch;
        patch.set(type, {value.data, value.len});
        PatchId id = 0;
        if (patch.build(id) != Verdict::kOk) return {};
        ItemStack made = applied(t, c.result, c.count, c.patch, id);
        if (id) patches().release(id);
        return made;
    }
    ItemStack create() const { return created(t, c.result, c.count, c.patch); }
};

bool has(const ItemStack& s, u32 type) { return !s.empty() && has_component(s, type); }

// What a dye is: getOrDefault(DataComponents.DYE, DyeColor.WHITE).
u32 dye_color(const ItemStack& s) {
    const Patches::Found f = effective(s, component::kDye);
    if (f.state != State::kSet) return 0;
    usize at = 0;
    return varint_at(f.value, at) & 15;
}

// BannerItem.getColor; 16 for an item that is no BannerItem.
u32 banner_color(u32 item) {
    const rc::BannerColor* at = std::lower_bound(std::begin(rc::kBannerColors), std::end(rc::kBannerColors), item,
                                                 [](const rc::BannerColor& b, u32 i) { return b.item < i; });
    return at != std::end(rc::kBannerColors) && at->item == item ? at->color : 16u;
}

// ItemStack.set(type, value) - a value in its StreamCodec's form; none (nullptr): set(type, null), which takes it away.
ItemStack with(const ItemStack& stack, u32 type, const base::ByteBuf* value) {
    if (stack.empty()) return {};
    PatchBuilder patch(stack.patch());
    if (value)
        patch.set(type, {value->data, value->len});
    else
        patch.remove(type);
    return rebuilt(stack.item(), stack.count(), patch);
}

ItemStack with(const ItemStack& stack, u32 type, std::span<const u8> value) {
    base::ByteBuf v;
    v.append(value.data(), value.size());
    return with(stack, type, &v);
}

// A cast of a float to int in Java: NaN is 0, what lies beyond an int's range its nearest end.
i32 java_int(float f) {
    if (f != f) return 0;
    if (f >= 2147483648.0f) return INT32_MAX;
    if (f < -2147483648.0f) return INT32_MIN;
    return static_cast<i32>(f);
}

void put_varint(base::ByteBuf& b, u32 v) {
    u8* p = b.reserve(8);
    b.commit(proto::put_varint(p, v));
}

void put_int(base::ByteBuf& b, u32 v) {
    u8* p = b.reserve(4);
    b.commit(proto::put_be32(p, v));
}

// `made` in the colour of `target` mixed with the dyes' (DyedItemColor.applyDyes).
ItemStack dyed(const ItemStack& made, const ItemStack& target, std::span<const u8> dyes) {
    // DyedItemColor.applyDyes(currentDye, dyes): the sums of each channel and of each colour's brightest
    // channel; the channels' means in integers, then scaled in float until the brightest is the mean of the brightest.
    i32 red = 0, green = 0, blue = 0, intensity = 0, colors = 0;
    const auto add = [&](u32 rgb) {
        const i32 r = static_cast<i32>(rgb >> 16 & 255), g = static_cast<i32>(rgb >> 8 & 255), b = static_cast<i32>(rgb & 255);
        intensity += std::max(r, std::max(g, b));
        red += r, green += g, blue += b;
        ++colors;
    };
    const Patches::Found current = effective(target, component::kDyedColor);
    if (current.state == State::kSet && current.value.size() == 4) add(load_be32(current.value.data()));
    for (const u8 d : dyes) add(rc::kDyeDiffuse[d & 15]);
    red /= colors, green /= colors, blue /= colors;
    const float mean = static_cast<float>(intensity) / static_cast<float>(colors);
    const float brightest = static_cast<float>(std::max(red, std::max(green, blue)));
    // ARGB.color(0, r, g, b): each & 255
    const auto scaled = [&](i32 v) { return static_cast<u32>(java_int(static_cast<float>(v) * mean / brightest)) & 255; };
    base::ByteBuf rgb;
    put_int(rgb, scaled(red) << 16 | scaled(green) << 8 | scaled(blue));
    return with(made, component::kDyedColor, &rgb);
}

// DyeRecipe: one target and dyes (that have a DYE); the target's colour mixed with the dyes'.
bool dye(const Work& w, ItemStack& out) {
    const Input& in = w.in;
    if (in.count < 2) return false;
    const ItemStack* target = nullptr;
    u32 dyes[9], n = 0;
    for (u32 k = 0; k < in.size(); ++k) {
        const ItemStack& s = *in.cell[k];
        if (s.empty()) continue;
        if (w.takes(0, s)) {
            if (target) return false;
            target = &s;
        } else if (w.takes(1, s) && has(s, component::kDye)) {
            dyes[n++] = dye_color(s);
        } else {
            return false;
        }
    }
    if (!target || !n) return false;
    const ItemStack made = w.from(*target);
    u8 colors[9];
    for (u32 i = 0; i < n; ++i) colors[i] = static_cast<u8>(dyes[i]);
    out = made.empty() ? ItemStack() : dyed(made, *target, {colors, n});
    return true;
}

// ImbueRecipe: the source amid eight of the material, the grid full; the result holds what the source holds.
bool imbue(const Work& w, ItemStack& out) {
    const Input& in = w.in;
    if (in.width != 3 || in.height != 3 || in.count != 9) return false;
    for (u32 k = 0; k < 9; ++k)
        if (!w.takes(k == 4 ? 0 : 1, *in.cell[k])) return false;
    // result.create(), then set(POTION_CONTENTS, source.get(POTION_CONTENTS))
    const Patches::Found p = effective(*in.cell[4], component::kPotionContents);
    base::ByteBuf value;
    if (p.state == State::kSet) value.append(p.value.data(), p.value.size());
    out = with(w.create(), component::kPotionContents, p.state == State::kSet ? &value : nullptr);
    return true;
}

// BannerDuplicateRecipe: two banners of the recipe's, of one colour - one with patterns (six at the most), one with
// none; the copy is of the first. (The first stays in the grid: remaining.)
bool banner_copy(const Work& w, ItemStack& out) {
    const Input& in = w.in;
    if (in.count != 2) return false;
    u32 color = 16;
    const ItemStack* source = nullptr;
    bool target = false;
    for (u32 k = 0; k < in.size(); ++k) {
        const ItemStack& s = *in.cell[k];
        if (s.empty()) continue;
        const u32 col = banner_color(s.item());
        if (!w.takes(0, s) || col == 16) return false;
        if (color == 16)
            color = col;
        else if (color != col)
            return false;
        const u32 layers = banner_layers(s);
        if (layers > 6) return false;
        if (layers > 0) {
            if (source) return false;
            source = &s;
        } else {
            if (target) return false;
            target = true;
        }
    }
    if (!source || !target) return false;
    out = w.from(*source);
    return true;
}

// WrittenBookContent.STREAM_CODEC: the title (a Filterable string), the author, the generation - where the
// generation's varint begins and ends.
bool book_generation(std::span<const u8> v, usize& from, usize& to, u32& generation) {
    usize at = 0;
    const auto skip_string = [&] {
        if (at >= v.size()) return false;
        const u32 len = varint_at(v, at);
        at += len;
        return at <= v.size();
    };
    if (!skip_string() || at >= v.size()) return false;
    if (v[at++] != 0 && !skip_string()) return false;  // the title as a chat filter left it
    if (!skip_string() || at >= v.size()) return false;
    from = at;
    generation = varint_at(v, at);
    to = at;
    return to <= v.size();
}

// BookCloningRecipe: a written book of a generation that may be copied, and books to copy it into: as many copies,
// a generation further from the original (WrittenBookContent.craftCopy). (The original stays in the grid: remaining.)
bool book_copy(const Work& w, ItemStack& out) {
    const Input& in = w.in;
    const rc::Crafting& c = w.c;
    if (in.count < 2) return false;
    const ItemStack* source = nullptr;
    u32 copies = 0;
    usize from = 0, to = 0;
    u32 generation = 0;
    for (u32 k = 0; k < in.size(); ++k) {
        const ItemStack& s = *in.cell[k];
        if (s.empty()) continue;
        if (w.takes(0, s)) {
            const Patches::Found f = effective(s, component::kWrittenBookContent);
            if (f.state != State::kSet || !book_generation(f.value, from, to, generation) || generation < c.a || generation > c.b)
                return false;
            if (source) return false;
            source = &s;
        } else if (w.takes(1, s)) {
            ++copies;
        } else {
            return false;
        }
    }
    if (!source || !copies) return false;
    const Patches::Found f = effective(*source, component::kWrittenBookContent);
    base::ByteBuf value;
    value.append(f.value.data(), from);
    put_varint(value, generation + 1);
    value.append(f.value.data() + to, f.value.size() - to);
    out = with(w.from(*source, copies - 1), component::kWrittenBookContent, &value);
    return true;
}

// FireworkRocketRecipe: paper, one to three gunpowder, stars; a flight as long as the gunpowder, the stars' explosions.
bool rocket(const Work& w, ItemStack& out) {
    const Input& in = w.in;
    if (in.count < 2) return false;
    bool shell = false;
    u32 fuel = 0;
    for (u32 k = 0; k < in.size(); ++k) {
        const ItemStack& s = *in.cell[k];
        if (s.empty()) continue;
        if (w.takes(0, s)) {
            if (shell) return false;
            shell = true;
        } else if (w.takes(1, s)) {
            if (++fuel > 3) return false;
        } else if (!w.takes(2, s)) {
            return false;
        }
    }
    if (!shell || fuel < 1) return false;
    // Fireworks(flight duration, explosions): assemble counts the fuel again, and takes the explosion of each star
    // that has one, in the order of the grid
    u32 flight = 0, explosions = 0;
    base::ByteBuf list;
    for (u32 k = 0; k < in.size(); ++k) {
        const ItemStack& s = *in.cell[k];
        if (w.takes(1, s)) {
            ++flight;
        } else if (w.takes(2, s)) {
            const Patches::Found f = effective(s, component::kFireworkExplosion);
            if (f.state != State::kSet) continue;
            list.append(f.value.data(), f.value.size());
            ++explosions;
        }
    }
    base::ByteBuf value;
    put_varint(value, flight);
    put_varint(value, explosions);
    if (list.len) value.append(list.data, list.len);  // (an empty ByteBuf has no memory to copy from)
    out = w.with(component::kFireworks, value);
    return true;
}

// FireworkStarRecipe: gunpowder and dyes, and one of a shape, a trail, a twinkle at the most. ing: the five shapes by
// FireworkExplosion.Shape id, trail, twinkle, fuel, dye.
bool star(const Work& w, ItemStack& out) {
    const Input& in = w.in;
    if (in.count < 2) return false;
    const auto shape_of = [&](const ItemStack& s) {
        for (u32 i = 0; i < 5; ++i)
            if (w.takes(i, s)) return static_cast<i32>(i);  // (no item is of two shapes: mcgen, and the packs' reader, see to it)
        return -1;
    };
    bool fuel = false, dyed = false, shaped = false, trail = false, twinkle = false;  // (of what matches: hasTrail, ...)
    for (u32 k = 0; k < in.size(); ++k) {
        const ItemStack& s = *in.cell[k];
        if (s.empty()) continue;
        if (w.takes(6, s)) {
            if (twinkle) return false;
            twinkle = true;
        } else if (w.takes(5, s)) {
            if (trail) return false;
            trail = true;
        } else if (w.takes(7, s)) {
            if (fuel) return false;
            fuel = true;
        } else if (w.takes(8, s) && has(s, component::kDye)) {
            dyed = true;
        } else if (shape_of(s) >= 0) {
            if (shaped) return false;
            shaped = true;
        } else {
            return false;
        }
    }
    if (!fuel || !dyed) return false;
    // assemble asks anew, and in its own order: a shape, a twinkle, a trail, a dye's firework colour. (Of a pack, what is a shape
    // and a twinkle is a twinkle there and a shape here.)
    trail = twinkle = false;
    u32 shape = 0, colors[9], n = 0;  // FireworkExplosion.Shape.SMALL_BALL
    for (u32 k = 0; k < in.size(); ++k) {
        const ItemStack& s = *in.cell[k];
        if (s.empty()) continue;
        if (const i32 found = shape_of(s); found >= 0)
            shape = static_cast<u32>(found);
        else if (w.takes(6, s))
            twinkle = true;
        else if (w.takes(5, s))
            trail = true;
        else if (w.takes(8, s))
            colors[n++] = rc::kDyeFirework[dye_color(s)];
    }
    // FireworkExplosion.STREAM_CODEC: shape, colours, fade colours, trail, twinkle
    base::ByteBuf value;
    put_varint(value, shape);
    put_varint(value, n);
    for (u32 i = 0; i < n; ++i) put_int(value, colors[i]);
    put_varint(value, 0);
    u8 flags[2] = {trail, twinkle};
    value.append(flags, 2);
    out = with(w.create(), component::kFireworkExplosion, &value);
    return true;
}

// FireworkStarFadeRecipe: a star and dyes; the star's explosion fades to the dyes' colours.
bool star_fade(const Work& w, ItemStack& out) {
    const Input& in = w.in;
    if (in.count < 2) return false;
    bool dyed = false, target = false;
    for (u32 k = 0; k < in.size(); ++k) {
        const ItemStack& s = *in.cell[k];
        if (s.empty()) continue;
        if (w.takes(1, s) && has(s, component::kDye)) {
            dyed = true;
        } else if (w.takes(0, s)) {
            if (target) return false;
            target = true;
        } else {
            return false;
        }
    }
    if (!dyed || !target) return false;
    u32 colors[9], n = 0;
    const ItemStack* star = nullptr;
    for (u32 k = 0; k < in.size(); ++k) {
        const ItemStack& s = *in.cell[k];
        if (w.takes(1, s))
            colors[n++] = rc::kDyeFirework[dye_color(s)];
        else if (w.takes(0, s))
            star = &s;
    }
    // (assemble asks of a dye less than what matched did: of a pack, one item may be the star there and a dye here)
    if (!star) return out = {}, true;
    const ItemStack made = w.from(*star);
    if (made.empty()) return out = {}, true;
    // update(FIREWORK_EXPLOSION, FireworkExplosion.DEFAULT, colours, withFadeColors): its shape, colours, trail and
    // twinkle - a small ball of none of them where it has none - with these fade colours
    static constexpr u8 kDefault[5] = {0, 0, 0, 0, 0};
    const Patches::Found f = effective(made, component::kFireworkExplosion);
    const std::span<const u8> was = f.state == State::kSet ? f.value : std::span<const u8>(kDefault);
    usize at = 0;
    varint_at(was, at);
    at += 4ull * varint_at(was, at);
    const usize kept = at;
    at += 4ull * varint_at(was, at);
    base::ByteBuf value;
    value.append(was.data(), kept);
    put_varint(value, n);
    for (u32 i = 0; i < n; ++i) put_int(value, colors[i]);
    value.append(was.data() + at, was.size() - at);
    out = with(made, component::kFireworkExplosion, &value);
    return true;
}

// MapExtendingRecipe: a map amid eight paper, of a map the server has data of that is not as large as a map gets; the
// same map, marked to be made larger when it is taken (MapItem.onCraftedPostProcess).
bool map_extend(const Work& w, const CraftWorld* world, ItemStack& out) {
    const Input& in = w.in;
    if (!matches_shaped(w.t, w.c, in)) return false;
    // findFilledMap: the first stack, in the grid's order, that has a MAP_ID
    const ItemStack* map = nullptr;
    for (u32 k = 0; k < in.size() && !map; ++k)
        if (has(*in.cell[k], component::kMapId)) map = in.cell[k];
    u8 scale = 0;
    bool locked = false;
    if (!map || !world || !world->map_facts || !world->map_facts(world->game, *map, scale, locked) || scale >= 4) return false;
    static constexpr u8 kScale[1] = {1};  // MapPostProcessing.SCALE
    out = with(w.from(*map), component::kMapPostProcessing, kScale);
    return true;
}

// RepairItemRecipe: two of one item, one of each, that wear; a new one with what both have left and a twentieth of the
// greater of their durabilities, and of their enchantments the curses alone.
bool repair(const Input& in, ItemStack& out) {
    if (in.count != 2) return false;
    const ItemStack *first = nullptr, *second = nullptr;
    for (u32 k = 0; k < in.size() && !second; ++k) {
        const ItemStack& s = *in.cell[k];
        if (s.empty()) continue;
        (first ? second : first) = &s;
    }
    // canCombine
    if (second->item() != first->item() || first->count() != 1 || second->count() != 1 || !has(*first, component::kMaxDamage) ||
        !has(*second, component::kMaxDamage) || !has(*first, component::kDamage) || !has(*second, component::kDamage))
        return false;
    const i32 durability = std::max(max_damage(*first), max_damage(*second));
    const i32 remaining =
        repaired(max_damage(*first) - damage_value(*first), max_damage(*second) - damage_value(*second), durability);
    // new ItemStack(first's item); MAX_DAMAGE; setDamageValue: clamped to 0 .. that
    const ItemStack fresh(first->item(), 1);
    PatchBuilder patch;
    patch.set(component::kMaxDamage, Number(static_cast<u32>(durability)).span());
    patch.set(component::kDamage, Number(static_cast<u32>(std::clamp(java_sub(durability, remaining), 0, durability))).span());
    // EnchantmentHelper.updateEnchantments: what the new stack has (nothing, or none at all - then it is left so),
    // with each curse of either at the higher of its levels
    const u32 type = enchantments_type(fresh);
    if (Enchantments e = enchantments_of(fresh, type); e.present) {
        const Enchantments a = enchantments_of(*first, enchantments_type(*first));
        const Enchantments b = enchantments_of(*second, enchantments_type(*second));
        for (u32 id = 0; id < reg::enchantment::count(); ++id)
            if (is_curse(id) && (a.level[id] || b.level[id])) e.level[id] = std::max(a.level[id], b.level[id]);
        set_enchantments(patch, type, e);
    }
    out = rebuilt(fresh.item(), 1, patch);
    return true;
}

// ShieldDecorationRecipe: a banner and a shield without patterns; the shield with the banner's patterns and colour.
bool shield(const Work& w, ItemStack& out) {
    const Input& in = w.in;
    if (in.count != 2) return false;
    const ItemStack *banner = nullptr, *target = nullptr;
    for (u32 k = 0; k < in.size(); ++k) {
        const ItemStack& s = *in.cell[k];
        if (s.empty()) continue;
        if (w.takes(0, s) && banner_color(s.item()) < 16) {
            if (banner) return false;
            banner = &s;
        } else if (w.takes(1, s)) {
            if (target || banner_layers(s) != 0) return false;
            target = &s;
        } else {
            return false;
        }
    }
    if (!banner || !target) return false;
    const Patches::Found patterns = effective(*banner, component::kBannerPatterns);
    base::ByteBuf layers, color;
    if (patterns.state == State::kSet) layers.append(patterns.value.data(), patterns.value.size());
    put_varint(color, banner_color(banner->item()));
    const ItemStack made = with(w.from(*target), component::kBannerPatterns, patterns.state == State::kSet ? &layers : nullptr);
    out = with(made, component::kBaseColor, &color);
    return true;
}

// DecoratedPotRecipe: four in a diamond, the grid three by three; each is the side of the pot it lies towards - as a
// template of one, with its components.
bool pot(const Work& w, ItemStack& out) {
    const Input& in = w.in;
    if (in.width != 3 || in.height != 3 || in.count != 4) return false;
    static constexpr u8 kSide[4] = {1, 3, 5, 7};  // back (1, 0), left (0, 1), right (2, 1), front (1, 2)
    for (u32 i = 0; i < 4; ++i)
        if (!w.takes(i, *in.cell[kSide[i]])) return false;
    // PotDecorations.STREAM_CODEC: four optional ItemStackTemplates - item, count, DataComponentPatch.STREAM_CODEC
    base::ByteBuf value;
    for (const u8 side : kSide) {
        const ItemStack& s = *in.cell[side];
        static constexpr u8 kPresent[1] = {1}, kNoPatch[2] = {0, 0};
        value.append(kPresent, 1);
        put_varint(value, s.item());
        put_varint(value, 1);
        if (s.has_patch()) {
            const std::span<const u8> wire = patches().wire(s.patch());
            value.append(wire.data(), wire.size());
        } else {
            value.append(kNoPatch, 2);
        }
    }
    out = w.with(component::kPotDecorations, value);
    return true;
}

bool special(const Work& w, const CraftWorld* world, ItemStack& out) {
    switch (w.c.kind) {
        case rc::kDye: return dye(w, out);
        case rc::kImbue: return imbue(w, out);
        case rc::kBannerDuplicate: return banner_copy(w, out);
        case rc::kBookCloning: return book_copy(w, out);
        case rc::kFireworkRocket: return rocket(w, out);
        case rc::kFireworkStar: return star(w, out);
        case rc::kFireworkStarFade: return star_fade(w, out);
        case rc::kMapExtending: return map_extend(w, world, out);
        case rc::kRepairItem: return repair(w.in, out);
        case rc::kShieldDecoration: return shield(w, out);
        case rc::kDecoratedPot: return pot(w, out);
        default: return false;
    }
}

// CraftingInput.ofPositioned. False: there is nothing in the grid.
bool input_of(const ItemStack* grid, u32 width, u32 height, Input& in) {
    u32 left = width, right = 0, top = height, bottom = 0, count = 0;
    for (u32 y = 0; y < height; ++y) {
        for (u32 x = 0; x < width; ++x) {
            if (grid[x + y * width].empty()) continue;
            left = std::min(left, x), right = std::max(right, x);
            top = std::min(top, y), bottom = std::max(bottom, y);
            ++count;
        }
    }
    if (!count) return false;
    in.width = right - left + 1;
    in.height = bottom - top + 1;
    in.count = count;
    for (u32 y = 0; y < in.height; ++y)
        for (u32 x = 0; x < in.width; ++x) in.cell[x + y * in.width] = &grid[x + left + (y + top) * width];
    return true;
}

// Recipe.matches and assemble of one recipe: false, or what it makes of the grid - which may be nothing.
bool make(const Recipes& t, u32 r, const Input& in, const CraftWorld* world, ItemStack& out) {
    const rc::Crafting& c = t.crafting[r];
    switch (c.kind) {
        case rc::kShaped:
            if (!matches_shaped(t, c, in)) return false;
            break;
        case rc::kShapeless:
            if (!matches_shapeless(t, c, in)) return false;
            break;
        case rc::kTransmute: return transmute(t, c, in, out);
        default: return special({t, c, in}, world, out);
    }
    out = created(t, c.result, c.count, c.patch);
    return true;
}

}  // namespace

ItemStack with_dyes(const ItemStack& stack, std::span<const u8> dyes) {
    return stack.empty() || dyes.empty() ? stack : dyed(stack.with_count(1), stack, dyes);
}

ItemStack craft(const ItemStack* grid, u32 width, u32 height, const CraftWorld* world, u32* recipe, u32 hint) {
    if (recipe) *recipe = kNoRecipe;
    Input in;
    if (!input_of(grid, width, height, in)) return {};  // RecipeMap.getRecipesFor: an empty input matches nothing
    ItemStack out;
    const Recipes& t = recipes();
    if (UNLIKELY(hint < t.crafting.size()) && make(t, hint, in, world, out)) {
        if (recipe) *recipe = hint;
        return out;
    }
    // Any recipe that matches names every item of the grid (or, as repair_item, all items): walk the shortest list.
    const RecipeIndex::ByItem& named = recipe_index().crafting;
    std::span<const u16> fewest;
    bool first = true;
    for (u32 k = 0; k < in.size(); ++k) {
        const ItemStack& s = *in.cell[k];
        if (s.empty()) continue;
        if (const std::span<const u16> rows = named.rows(s.item()); std::exchange(first, false) || rows.size() < fewest.size())
            fewest = rows;
    }
    u32 found = kNoRecipe;
    for (const u16 row : fewest) {
        ++in.steps;
        if (!make(t, row, in, world, out)) continue;
        found = row;
        break;
    }
    recipe_steps += in.steps;
    if (found == kNoRecipe) return {};
    if (recipe) *recipe = found;
    return out;
}

bool crafts(u32 recipe, const ItemStack* grid, u32 width, u32 height, const CraftWorld* world) {
    Input in;
    ItemStack out;
    const Recipes& t = recipes();
    return recipe < t.crafting.size() && input_of(grid, width, height, in) && make(t, recipe, in, world, out);
}

// PlacementInfo.create (of a list: an ingredient a slot) and createFromOptionals (a slot may be without one), of what each
// class's createPlacementInfo hands them.
Placement placement_of(RecipeTable table, u32 row) {
    const Recipes& t = recipes();
    Placement p;
    bool impossible = false;  // "if (ingredient.isEmpty()) return NOT_PLACEABLE": a tag may hold nothing
    const auto slot = [&](u16 ingredient) {
        if (ingredient == rc::kNoIngredient) {
            p.slots[p.slot_count++] = Placement::kEmptySlot;
            return;
        }
        impossible |= t.items_of(ingredient).empty();
        p.slots[p.slot_count++] = static_cast<i8>(p.count);
        p.ingredients[p.count++] = ingredient;
    };
    switch (table) {
        case RecipeTable::kCrafting: {
            const rc::Crafting& c = t.crafting[row];
            switch (c.kind) {
                case rc::kShaped:
                    p.width = c.a, p.height = c.b;
                    for (u32 k = 0; k < static_cast<u32>(c.a) * c.b; ++k) slot(c.ing[k]);
                    break;
                case rc::kShapeless:
                    for (u32 k = 0; k < c.a; ++k) slot(c.ing[k]);
                    break;
                case rc::kTransmute:  // "ingredients.addAll(Collections.nCopies(maxMaterialCount, this.material))"
                    slot(c.ing[0]);
                    for (u32 k = 0; k < c.b; ++k) slot(c.ing[1]);
                    break;
                case rc::kDye:  // "List.of(this.target, this.dye)"
                    slot(c.ing[0]);
                    slot(c.ing[1]);
                    break;
                case rc::kImbue:  // (no ShapedRecipe: nine ingredients, the source the fifth)
                    for (u32 k = 0; k < 9; ++k) slot(c.ing[k == 4 ? 0 : 1]);
                    break;
                default: break;  // CustomRecipe: PlacementInfo.NOT_PLACEABLE
            }
            break;
        }
        case RecipeTable::kCooking: slot(t.cooking[row].ingredient); break;
        case RecipeTable::kStonecutting: slot(t.stonecutting[row].ingredient); break;
        case RecipeTable::kSmithing:
            for (const u16 ingredient : {t.smithing[row].tmpl, t.smithing[row].base, t.smithing[row].addition}) slot(ingredient);
            break;
    }
    return impossible ? Placement{} : p;
}

void remaining(const ItemStack* grid, u32 width, u32 height, u32 recipe, ItemStack* out) {
    const u32 n = width * height;
    const Recipes& t = recipes();
    if (recipe >= t.crafting.size()) {  // ResultSlot.copyAllInputItems
        std::copy_n(grid, n, out);
        return;
    }
    const u8 kind = t.crafting[recipe].kind;
    std::fill_n(out, n, ItemStack());
    for (u32 k = 0; k < n; ++k) {
        const ItemStack& s = grid[k];
        if (s.empty()) continue;
        if (const u32 left = crafting_remainder(s.item())) {  // Item.getCraftingRemainder().create()
            out[k] = ItemStack(left, 1);
            continue;
        }
        if (kind == rc::kBannerDuplicate && banner_layers(s) != 0) {
            out[k] = s.with_count(1);
        } else if (kind == rc::kBookCloning && has(s, component::kWrittenBookContent)) {
            out[k] = s.with_count(1);
            break;  // (BookCloningRecipe.getRemainingItems stops at the book: what lies after it leaves nothing)
        }
    }
}

}  // namespace item
