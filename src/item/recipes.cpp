// SPDX-License-Identifier: GPL-3.0-or-later
#include "item/recipes.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "base/buf.hpp"
#include "base/few.hpp"
#include "item/codec.hpp"
#include "item/stations.hpp"
#include "item/tool.hpp"
#include "proto/static_data.hpp"
#include "proto/varint.hpp"
#include "world/block.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_RECIPES_HPP

namespace item {

namespace rc = proto::gen::recipe;

// Ingredient.test: is `item` one of the ingredient's items? The lists are sorted and short
// (one item for most, a few dozen for #planks or #logs).
bool accepts(u32 ingredient, u32 item) {
    const u16* lo = rc::kIngredientItems + rc::kIngredientFirst[ingredient];
    const u16* hi = rc::kIngredientItems + rc::kIngredientFirst[ingredient + 1];
    if (hi - lo == 1) return *lo == item;
    return std::binary_search(lo, hi, static_cast<u16>(item));
}

namespace {

// Everything derived from the generated tables, once for the process: data that is never
// changed, read by every thread. (The results' patches are each store's: result_patch.)
struct Index {
    // Per item: the crafting recipes that name it in some ingredient, ascending - the order
    // RecipeManager tries them in. recipes[first[item] .. first[item + 1]).
    std::vector<u32> first;
    std::vector<u16> recipes;
    std::vector<u16> cook[rc::kCookers];  // per cooker, per item: its recipe + 1, 0 = none

    Index() {
        const u32 items = world::item_count();
        std::vector<std::vector<u16>> by_item(items);
        const auto name = [&](u32 recipe, u32 ingredient) {
            for (u32 k = rc::kIngredientFirst[ingredient]; k < rc::kIngredientFirst[ingredient + 1]; ++k) {
                auto& list = by_item[rc::kIngredientItems[k]];
                if (list.empty() || list.back() != recipe) list.push_back(static_cast<u16>(recipe));
            }
        };
        for (u32 i = 0; i < rc::kCraftingCount; ++i) {
            const rc::Crafting& c = rc::kCrafting[i];
            // RepairItemRecipe takes two of any item that wears (MAX_DAMAGE may come with a patch): it is on every
            // item's list, where its place in id order is kept.
            if (c.kind == rc::kRepairItem) {
                for (auto& list : by_item) list.push_back(static_cast<u16>(i));
                continue;
            }
            for (const u16 ing : c.ing)  // (mcgen fills what a recipe does not use with kNoIngredient)
                if (ing != rc::kNoIngredient) name(i, ing);
        }
        first.assign(items + 1, 0);
        for (u32 item = 0; item < items; ++item) {
            first[item] = static_cast<u32>(recipes.size());
            recipes.insert(recipes.end(), by_item[item].begin(), by_item[item].end());
        }
        first[items] = static_cast<u32>(recipes.size());
        // The first cooking recipe of each type, in id order, that takes the item.
        for (auto& table : cook) table.assign(items, 0);
        for (u32 i = rc::kCookingCount; i-- > 0;) {
            const u32 ing = rc::kCooking[i].ingredient;
            for (u32 k = rc::kIngredientFirst[ing]; k < rc::kIngredientFirst[ing + 1]; ++k)
                cook[rc::kCooking[i].type][rc::kIngredientItems[k]] = static_cast<u16>(i + 1);
        }
    }
};

const Index& index() {
    static const Index idx;
    return idx;
}

// rc::kPatchBytes[i] as a patch of this thread's store, a reference the store holds for as long as it
// lives (Patches::recipe_results). Result components go through the same decoders as a client's
// (which is also what checks the generator's encoding of them).
PatchId result_patch(u32 i) {
    std::vector<PatchId>& held = patches().recipe_results();
    if (UNLIKELY(held.empty())) {
        for (u32 k = 0; k < rc::kPatchCount; ++k) {
            proto::Reader r(rc::kPatchBytes + rc::kPatchFirst[k], rc::kPatchFirst[k + 1] - rc::kPatchFirst[k]);
            PatchId id = 0;
            if (patches().read_untrusted(r, id) != Verdict::kOk || !r.done() || !id) std::abort();
            held.push_back(id);
        }
    }
    return held[i];
}

// CraftingInput: the grid's cells inside the bounding box of what is in it.
struct Input {
    const ItemStack* cell[9];
    u32 width = 0, height = 0, count = 0;  // ingredientCount: the cells that hold something
    u32 size() const { return width * height; }
};

bool matches_shaped(const rc::Crafting& c, const Input& in) {
    if (in.width != c.a || in.height != c.b) return false;
    u32 wanted = 0;
    for (u32 k = 0; k < in.size(); ++k) wanted += c.ing[k] != rc::kNoIngredient;
    if (in.count != wanted) return false;
    // Ingredient.testOptionalIngredient: an empty pattern cell wants an empty grid cell.
    const auto fits = [&](bool flip) {
        for (u32 y = 0; y < c.b; ++y) {
            for (u32 x = 0; x < c.a; ++x) {
                const u32 ing = c.ing[(flip ? c.a - x - 1 : x) + y * c.a];
                const ItemStack& s = *in.cell[x + y * c.a];
                if (ing == rc::kNoIngredient ? !s.empty() : !accepts(ing, s.item())) return false;
            }
        }
        return true;
    };
    return fits(true) || fits(false);
}

// StackedItemContents.canCraft: every ingredient needs a cell of its own. A matching in a graph
// of at most 9 x 9, by augmenting paths.
bool matches_shapeless(const rc::Crafting& c, const Input& in) {
    if (in.count != c.a) return false;
    if (in.size() == 1 && c.a == 1) return accepts(c.ing[0], in.cell[0]->item());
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
            for (u32 cell = 0; cell < n; ++cell) {
                if (from_cell[cell] >= 0 || !accepts(c.ing[ing], items[cell])) continue;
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
bool transmute(const rc::Crafting& c, const Input& in, ItemStack* out) {
    const u32 lo = c.a, hi = c.b;
    if (in.count < lo + 1 || in.count > hi + 1) return false;
    const ItemStack* found = nullptr;
    u32 material = 0;
    for (u32 k = 0; k < in.size(); ++k) {
        const ItemStack& s = *in.cell[k];
        if (s.empty()) continue;
        if (accepts(c.ing[0], s.item())) {
            if (found) return false;
            found = &s;
        } else if (accepts(c.ing[1], s.item())) {
            if (++material > hi) return false;
        } else {
            return false;
        }
    }
    if (!found || material < lo || material > hi) return false;
    // createWithOriginalComponents: the result's item (the input's own when the recipe names
    // none) with the input's component patch.
    const auto make = [&](u32 extra) {
        const u32 item = c.result ? c.result : found->item();
        if (!found->has_patch()) return ItemStack(item, c.count + extra);
        patches().retain(found->patch());
        return ItemStack(item, c.count + extra, found->patch());
    };
    const u32 size = c.extra ? material + c.count : c.count;
    if (size == 1) {  // a recipe that would hand back what went in is no recipe
        const ItemStack same = make(0);
        if (same.empty() || same_item_same_components(*found, same)) return false;
    }
    if (out) *out = make(c.extra ? material : 0);
    return true;
}

}  // namespace

static_assert(static_cast<u32>(Cooker::kSmelting) == rc::kSmelting && static_cast<u32>(Cooker::kSmoking) == rc::kSmoking &&
              static_cast<u32>(Cooker::kBlasting) == rc::kBlasting && static_cast<u32>(Cooker::kCampfire) == rc::kCampfire &&
              rc::kCookers == 4);

Smelting cooking(Cooker type, u32 item) {
    const u16 at = index().cook[static_cast<u32>(type)][item];
    if (!at) return {};
    const rc::Cooking& s = rc::kCooking[at - 1];
    return {s.result, s.count, s.ticks, s.experience, static_cast<u16>(at - 1)};
}

std::string_view cooking_name(u32 recipe) { return rc::kCookingNames[recipe]; }

namespace {

template <usize N>
bool listed(const unsigned short (&items)[N], u32 item) {
    return std::binary_search(std::begin(items), std::end(items), item);
}

}  // namespace

bool brewing(const ItemStack& bottle, const ItemStack& reagent, Brewed& out) {
    if (bottle.empty() || reagent.empty()) return false;
    // PotionContents.STREAM_CODEC: an optional potion first.
    const Patches::Found contents = effective(bottle, component::kPotionContents);
    if (contents.state != Patches::State::kSet) return false;
    proto::Reader r(contents.value);
    if (r.u8v() == 0) return false;
    const u32 potion = r.varint();
    if (!r.ok) return false;
    const auto key = [](const rc::Brewing& b) {
        return static_cast<u64>(b.reagent) << 32 | static_cast<u64>(b.input) << 16 | b.input_potion;
    };
    const u64 want = static_cast<u64>(reagent.item()) << 32 | static_cast<u64>(bottle.item()) << 16 | potion;
    const rc::Brewing* at = std::lower_bound(std::begin(rc::kBrewing), std::end(rc::kBrewing), want,
                                             [&](const rc::Brewing& b, u64 k) { return key(b) < k; });
    if (at == std::end(rc::kBrewing) || key(*at) != want) return false;
    out = {at->output, at->output_potion};
    return true;
}

bool brewing_reagent(const ItemStack& stack) { return !stack.empty() && listed(rc::kBrewingReagents, stack.item()); }

bool potion_input(const ItemStack& stack) {
    return !stack.empty() && (listed(rc::kBrewingInputs, stack.item()) || listed(rc::kPotionInputs, stack.item()));
}

float cooking_experience(std::string_view name) {
    for (u32 i = 0; i < rc::kCookingCount; ++i)
        if (name == rc::kCookingNames[i]) return rc::kCooking[i].experience;
    return -1.0f;
}

u32 fuel_ticks(const ItemStack& s, bool fast) {
    if (s.empty()) return 0;
    if (UNLIKELY(s.has_patch()) && patches().find(s.patch(), component::kCookingFuel).state == Patches::State::kRemoved) return 0;
    return fast ? s.info().fuel_ticks_fast : s.info().fuel_ticks;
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

bool stonecut_accepts(const ItemStack& stack) { return stonecut_count(stack) != 0; }

u32 stonecut_count(const ItemStack& stack) {
    if (stack.empty()) return 0;
    u32 n = 0;
    for (const rc::Stonecutting& r : rc::kStonecutting) n += accepts(r.ingredient, stack.item());
    return n;
}

u32 stonecut_recipe(const ItemStack& stack, u32 index) {
    if (stack.empty()) return kNoRecipe;
    for (const rc::Stonecutting& r : rc::kStonecutting) {
        if (!accepts(r.ingredient, stack.item())) continue;
        if (index-- == 0) return static_cast<u32>(&r - rc::kStonecutting);
    }
    return kNoRecipe;
}

ItemStack stonecut(const ItemStack& stack, u32 index) {
    const u32 recipe = stonecut_recipe(stack, index);
    if (recipe == kNoRecipe) return {};
    return ItemStack(rc::kStonecutting[recipe].result, rc::kStonecutting[recipe].count);
}

bool is_banner(const ItemStack& stack) {
    if (stack.empty()) return false;
    const u32 block = stack.info().block;
    return block != proto::gen::kNoBlock && world::block_info(block).kind == proto::gen::block_kind::kBanner;
}

bool is_loom_dye(const ItemStack& stack) {
    return !stack.empty() && accepts(rc::kLoomDyes, stack.item()) && has_component(stack, component::kDye);
}

bool is_loom_pattern(const ItemStack& stack) {
    return !stack.empty() && accepts(rc::kLoomPatterns, stack.item()) && has_component(stack, component::kProvidesBannerPatterns);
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

u32 grind_experience(const ItemStack& stack) {
    const Enchantments e = enchantments_of(stack, enchantments_type(stack));
    i32 amount = 0;
    for (u32 id = 0; id < reg::enchantment::count(); ++id) {
        if (!e.level[id] || is_curse(id)) continue;
        // Enchantment.getMinCost: base + perLevelAboveFirst * (level - 1)
        amount += rc::kEnchantmentMinCost[id][0] + rc::kEnchantmentMinCost[id][1] * (e.level[id] - 1);
    }
    return static_cast<u32>(std::max(amount, 0));
}

bool smithing_slot_takes(u32 slot, const ItemStack& stack) {
    return !stack.empty() && accepts(rc::kSmithingSlots[slot], stack.item());
}

ItemStack smith(const ItemStack& tmpl, const ItemStack& base, const ItemStack& addition, u32* recipe) {
    if (recipe) *recipe = kNoRecipe;
    // Ingredient.testOptionalIngredient: an ingredient the recipe has none of wants its slot empty.
    const auto takes = [](u16 ingredient, const ItemStack& s) {
        return ingredient == rc::kNoIngredient ? s.empty() : !s.empty() && accepts(ingredient, s.item());
    };
    for (const rc::Smithing& r : rc::kSmithing) {
        if (!takes(r.tmpl, tmpl) || !takes(r.base, base) || !takes(r.addition, addition)) continue;
        if (recipe) *recipe = static_cast<u32>(&r - rc::kSmithing);
        if (r.kind == rc::kSmithTransform) {  // TransmuteRecipe.createWithOriginalComponents: the base's patch on the result
            if (!base.has_patch()) return ItemStack(r.result, r.count);
            patches().retain(base.patch());
            return ItemStack(r.result, r.count, base.patch());
        }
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

bool is_extendable_map(const ItemStack& stack) { return !stack.empty() && accepts(rc::kExtendableMaps, stack.item()); }

// ---------------------------------------------------------------------------- the recipes that work out what they make
// The CustomRecipes, DyeRecipe and ImbueRecipe: rows of kCrafting whose kind comes after kTransmute. Each is its
// class's matches and assemble in one - what matches is made at once (getRecipeFor, then assemble on the same grid) -
// and says whether it matched: a recipe that matches and makes nothing ends the search as vanilla's does.

namespace {

// Ingredient.test: an empty stack is no ingredient's.
bool takes(u16 ingredient, const ItemStack& s) {
    return ingredient != rc::kNoIngredient && !s.empty() && accepts(ingredient, s.item());
}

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

// TransmuteRecipe.createWithOriginalComponents(template, input, extra): the template's item and count with the
// input's patch (over the template's own components, which no recipe of these kinds has: mcgen checks). What equals
// the item's own is no part of a patch (PatchedDataComponentMap.fromPatch).
ItemStack with_components_of(u32 item, u32 count, const ItemStack& input) {
    if (!input.has_patch()) return ItemStack(item, count);
    patches().retain(input.patch());
    return ItemStack(item, count, item == input.item() ? input.patch() : sanitized(item, input.patch()));
}

// ItemStack.set(type, value) - a value in its StreamCodec's form; none (nullptr): set(type, null), which takes it away.
ItemStack with(const ItemStack& stack, u32 type, const base::ByteBuf* value) {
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
bool dye(const rc::Crafting& c, const Input& in, ItemStack& out) {
    if (in.count < 2) return false;
    const ItemStack* target = nullptr;
    u32 dyes[9], n = 0;
    for (u32 k = 0; k < in.size(); ++k) {
        const ItemStack& s = *in.cell[k];
        if (s.empty()) continue;
        if (takes(c.ing[0], s)) {
            if (target) return false;
            target = &s;
        } else if (takes(c.ing[1], s) && has(s, component::kDye)) {
            dyes[n++] = dye_color(s);
        } else {
            return false;
        }
    }
    if (!target || !n) return false;
    const ItemStack made = with_components_of(c.result, c.count, *target);
    u8 colors[9];
    for (u32 i = 0; i < n; ++i) colors[i] = static_cast<u8>(dyes[i]);
    out = dyed(made, *target, {colors, n});
    return true;
}

// ImbueRecipe: the source amid eight of the material, the grid full; the result holds what the source holds.
bool imbue(const rc::Crafting& c, const Input& in, ItemStack& out) {
    if (in.width != 3 || in.height != 3 || in.count != 9) return false;
    for (u32 k = 0; k < 9; ++k)
        if (!takes(k == 4 ? c.ing[0] : c.ing[1], *in.cell[k])) return false;
    // result.create(), then set(POTION_CONTENTS, source.get(POTION_CONTENTS))
    const Patches::Found p = effective(*in.cell[4], component::kPotionContents);
    base::ByteBuf value;
    if (p.state == State::kSet) value.append(p.value.data(), p.value.size());
    out = with(ItemStack(c.result, c.count), component::kPotionContents, p.state == State::kSet ? &value : nullptr);
    return true;
}

// BannerDuplicateRecipe: two banners of the recipe's, of one colour - one with patterns (six at the most), one with
// none; the copy is of the first. (The first stays in the grid: remaining.)
bool banner_copy(const rc::Crafting& c, const Input& in, ItemStack& out) {
    if (in.count != 2) return false;
    u32 color = 16;
    const ItemStack* source = nullptr;
    bool target = false;
    for (u32 k = 0; k < in.size(); ++k) {
        const ItemStack& s = *in.cell[k];
        if (s.empty()) continue;
        const u32 col = banner_color(s.item());
        if (!takes(c.ing[0], s) || col == 16) return false;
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
    out = with_components_of(c.result, c.count, *source);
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
bool book_copy(const rc::Crafting& c, const Input& in, ItemStack& out) {
    if (in.count < 2) return false;
    const ItemStack* source = nullptr;
    u32 copies = 0;
    usize from = 0, to = 0;
    u32 generation = 0;
    for (u32 k = 0; k < in.size(); ++k) {
        const ItemStack& s = *in.cell[k];
        if (s.empty()) continue;
        if (takes(c.ing[0], s)) {
            const Patches::Found f = effective(s, component::kWrittenBookContent);
            if (f.state != State::kSet || !book_generation(f.value, from, to, generation) || generation < c.a || generation > c.b)
                return false;
            if (source) return false;
            source = &s;
        } else if (takes(c.ing[1], s)) {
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
    out = with(with_components_of(c.result, c.count + copies - 1, *source), component::kWrittenBookContent, &value);
    return true;
}

// FireworkRocketRecipe: paper, one to three gunpowder, stars; a flight as long as the gunpowder, the stars' explosions.
bool rocket(const rc::Crafting& c, const Input& in, ItemStack& out) {
    if (in.count < 2) return false;
    bool shell = false;
    u32 fuel = 0;
    for (u32 k = 0; k < in.size(); ++k) {
        const ItemStack& s = *in.cell[k];
        if (s.empty()) continue;
        if (takes(c.ing[0], s)) {
            if (shell) return false;
            shell = true;
        } else if (takes(c.ing[1], s)) {
            if (++fuel > 3) return false;
        } else if (!takes(c.ing[2], s)) {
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
        if (takes(c.ing[1], s)) {
            ++flight;
        } else if (takes(c.ing[2], s)) {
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
    out = with(ItemStack(c.result, c.count), component::kFireworks, &value);
    return true;
}

// FireworkStarRecipe: gunpowder and dyes, and one of a shape, a trail, a twinkle at the most. ing: the five shapes by
// FireworkExplosion.Shape id, trail, twinkle, fuel, dye.
bool star(const rc::Crafting& c, const Input& in, ItemStack& out) {
    if (in.count < 2) return false;
    const auto shape_of = [&](const ItemStack& s) {
        for (u32 i = 0; i < 5; ++i)
            if (takes(c.ing[i], s)) return static_cast<i32>(i);  // (mcgen: no item is of two shapes)
        return -1;
    };
    bool fuel = false, dyed = false, shaped = false, trail = false, twinkle = false;
    for (u32 k = 0; k < in.size(); ++k) {
        const ItemStack& s = *in.cell[k];
        if (s.empty()) continue;
        if (takes(c.ing[6], s)) {
            if (twinkle) return false;
            twinkle = true;
        } else if (takes(c.ing[5], s)) {
            if (trail) return false;
            trail = true;
        } else if (takes(c.ing[7], s)) {
            if (fuel) return false;
            fuel = true;
        } else if (takes(c.ing[8], s) && has(s, component::kDye)) {
            dyed = true;
        } else if (shape_of(s) >= 0) {
            if (shaped) return false;
            shaped = true;
        } else {
            return false;
        }
    }
    if (!fuel || !dyed) return false;
    // assemble asks in its own order: a shape, a twinkle, a trail, a dye's firework colour
    u32 shape = 0, colors[9], n = 0;  // FireworkExplosion.Shape.SMALL_BALL
    for (u32 k = 0; k < in.size(); ++k) {
        const ItemStack& s = *in.cell[k];
        if (s.empty()) continue;
        if (const i32 found = shape_of(s); found >= 0)
            shape = static_cast<u32>(found);
        else if (!takes(c.ing[6], s) && !takes(c.ing[5], s) && takes(c.ing[8], s))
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
    out = with(ItemStack(c.result, c.count), component::kFireworkExplosion, &value);
    return true;
}

// FireworkStarFadeRecipe: a star and dyes; the star's explosion fades to the dyes' colours.
bool star_fade(const rc::Crafting& c, const Input& in, ItemStack& out) {
    if (in.count < 2) return false;
    bool dyed = false, target = false;
    for (u32 k = 0; k < in.size(); ++k) {
        const ItemStack& s = *in.cell[k];
        if (s.empty()) continue;
        if (takes(c.ing[1], s) && has(s, component::kDye)) {
            dyed = true;
        } else if (takes(c.ing[0], s)) {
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
        if (takes(c.ing[1], s))
            colors[n++] = rc::kDyeFirework[dye_color(s)];
        else if (takes(c.ing[0], s))
            star = &s;
    }
    const ItemStack made = with_components_of(c.result, c.count, *star);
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
bool map_extend(const rc::Crafting& c, const Input& in, const CraftWorld* world, ItemStack& out) {
    if (!matches_shaped(c, in)) return false;
    // findFilledMap: the first stack, in the grid's order, that has a MAP_ID
    const ItemStack* map = nullptr;
    for (u32 k = 0; k < in.size() && !map; ++k)
        if (has(*in.cell[k], component::kMapId)) map = in.cell[k];
    u8 scale = 0;
    bool locked = false;
    if (!map || !world || !world->map_facts || !world->map_facts(world->game, *map, scale, locked) || scale >= 4) return false;
    static constexpr u8 kScale[1] = {1};  // MapPostProcessing.SCALE
    out = with(with_components_of(c.result ? c.result : map->item(), c.count, *map), component::kMapPostProcessing, kScale);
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
bool shield(const rc::Crafting& c, const Input& in, ItemStack& out) {
    if (in.count != 2) return false;
    const ItemStack *banner = nullptr, *target = nullptr;
    for (u32 k = 0; k < in.size(); ++k) {
        const ItemStack& s = *in.cell[k];
        if (s.empty()) continue;
        if (takes(c.ing[0], s) && banner_color(s.item()) < 16) {
            if (banner) return false;
            banner = &s;
        } else if (takes(c.ing[1], s)) {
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
    const ItemStack made = with(with_components_of(c.result, c.count, *target), component::kBannerPatterns,
                                patterns.state == State::kSet ? &layers : nullptr);
    out = with(made, component::kBaseColor, &color);
    return true;
}

// DecoratedPotRecipe: four in a diamond, the grid three by three; each is the side of the pot it lies towards - as a
// template of one, with its components.
bool pot(const rc::Crafting& c, const Input& in, ItemStack& out) {
    if (in.width != 3 || in.height != 3 || in.count != 4) return false;
    static constexpr u8 kSide[4] = {1, 3, 5, 7};  // back (1, 0), left (0, 1), right (2, 1), front (1, 2)
    for (u32 i = 0; i < 4; ++i)
        if (!takes(c.ing[i], *in.cell[kSide[i]])) return false;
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
    out = with(ItemStack(c.result, c.count), component::kPotDecorations, &value);
    return true;
}

bool special(const rc::Crafting& c, const Input& in, const CraftWorld* world, ItemStack& out) {
    switch (c.kind) {
        case rc::kDye: return dye(c, in, out);
        case rc::kImbue: return imbue(c, in, out);
        case rc::kBannerDuplicate: return banner_copy(c, in, out);
        case rc::kBookCloning: return book_copy(c, in, out);
        case rc::kFireworkRocket: return rocket(c, in, out);
        case rc::kFireworkStar: return star(c, in, out);
        case rc::kFireworkStarFade: return star_fade(c, in, out);
        case rc::kMapExtending: return map_extend(c, in, world, out);
        case rc::kRepairItem: return repair(in, out);
        case rc::kShieldDecoration: return shield(c, in, out);
        case rc::kDecoratedPot: return pot(c, in, out);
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

// Recipe.matches and assemble of one recipe: false, or what it makes of the grid.
bool make(u32 r, const Input& in, const CraftWorld* world, ItemStack& out) {
    const rc::Crafting& c = rc::kCrafting[r];
    switch (c.kind) {
        case rc::kShaped:
            if (!matches_shaped(c, in)) return false;
            break;
        case rc::kShapeless:
            if (!matches_shapeless(c, in)) return false;
            break;
        case rc::kTransmute: return transmute(c, in, &out);
        default: return special(c, in, world, out);
    }
    if (!c.patch) {
        out = ItemStack(c.result, c.count);
        return true;
    }
    const PatchId patch = result_patch(c.patch - 1);
    patches().retain(patch);
    out = ItemStack(c.result, c.count, patch);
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
    if (UNLIKELY(hint < rc::kCraftingCount) && make(hint, in, world, out)) {
        if (recipe) *recipe = hint;
        return out;
    }
    // Any recipe that matches names every item of the grid (or, as repair_item, all items): walk the shortest list.
    const ItemStack* fewest = nullptr;
    const Index& idx = index();
    u32 fewest_n = ~0u;
    for (u32 k = 0; k < in.size(); ++k) {
        const ItemStack& s = *in.cell[k];
        if (s.empty()) continue;
        const u32 n = idx.first[s.item() + 1] - idx.first[s.item()];
        if (n < fewest_n) fewest_n = n, fewest = &s;
    }
    for (u32 k = idx.first[fewest->item()]; k < idx.first[fewest->item() + 1]; ++k) {
        if (!make(idx.recipes[k], in, world, out)) continue;
        if (recipe) *recipe = idx.recipes[k];
        return out;
    }
    return {};
}

bool crafts(u32 recipe, const ItemStack* grid, u32 width, u32 height, const CraftWorld* world) {
    Input in;
    ItemStack out;
    return recipe < rc::kCraftingCount && input_of(grid, width, height, in) && make(recipe, in, world, out);
}

// PlacementInfo.create (of a list: an ingredient a slot) and createFromOptionals (a slot may be without one), of what each
// class's createPlacementInfo hands them.
Placement placement_of(RecipeTable table, u32 row) {
    Placement p;
    const auto slot = [&](u16 ingredient) {
        if (ingredient == rc::kNoIngredient) {
            p.slots[p.slot_count++] = Placement::kEmptySlot;
            return;
        }
        p.slots[p.slot_count++] = static_cast<i8>(p.count);
        p.ingredients[p.count++] = ingredient;
    };
    switch (table) {
        case RecipeTable::kCrafting: {
            const rc::Crafting& c = rc::kCrafting[row];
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
        case RecipeTable::kCooking: slot(rc::kCooking[row].ingredient); break;
        case RecipeTable::kStonecutting: slot(rc::kStonecutting[row].ingredient); break;
        case RecipeTable::kSmithing:
            for (const u16 ingredient : {rc::kSmithing[row].tmpl, rc::kSmithing[row].base, rc::kSmithing[row].addition})
                slot(ingredient);
            break;
    }
    return p;
}

void remaining(const ItemStack* grid, u32 width, u32 height, u32 recipe, ItemStack* out) {
    const u32 n = width * height;
    if (recipe >= rc::kCraftingCount) {  // ResultSlot.copyAllInputItems
        std::copy_n(grid, n, out);
        return;
    }
    const u8 kind = rc::kCrafting[recipe].kind;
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
