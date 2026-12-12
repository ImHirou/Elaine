// SPDX-License-Identifier: GPL-3.0-or-later
#include "item/recipes.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "base/buf.hpp"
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

namespace {

// Ingredient.test: is `item` one of the ingredient's items? The lists are sorted and short
// (one item for most, a few dozen for #planks or #logs).
bool accepts(u32 ingredient, u32 item) {
    const u16* lo = rc::kIngredientItems + rc::kIngredientFirst[ingredient];
    const u16* hi = rc::kIngredientItems + rc::kIngredientFirst[ingredient + 1];
    if (hi - lo == 1) return *lo == item;
    return std::binary_search(lo, hi, static_cast<u16>(item));
}

// Everything derived from the generated tables, once.
struct Index {
    // Per item: the crafting recipes that name it in some ingredient, ascending - the order
    // RecipeManager tries them in. recipes[first[item] .. first[item + 1]).
    std::vector<u32> first;
    std::vector<u16> recipes;
    std::vector<u16> cook[rc::kCookers];  // per cooker, per item: its recipe + 1, 0 = none
    std::vector<PatchId> result_patch;    // rc::kPatchBytes, interned; held for the life of the process

    Index() {
        const u32 items = world::item_count();
        // Result components go through the same decoders as a client's (which is also what
        // checks the generator's encoding of them).
        for (u32 i = 0; i < rc::kPatchCount; ++i) {
            proto::Reader r(rc::kPatchBytes + rc::kPatchFirst[i], rc::kPatchFirst[i + 1] - rc::kPatchFirst[i]);
            PatchId id = 0;
            if (patches().read_untrusted(r, id) != Verdict::kOk || !r.done() || !id) std::abort();
            result_patch.push_back(id);
        }
        std::vector<std::vector<u16>> by_item(items);
        const auto name = [&](u32 recipe, u32 ingredient) {
            for (u32 k = rc::kIngredientFirst[ingredient]; k < rc::kIngredientFirst[ingredient + 1]; ++k) {
                auto& list = by_item[rc::kIngredientItems[k]];
                if (list.empty() || list.back() != recipe) list.push_back(static_cast<u16>(recipe));
            }
        };
        for (u32 i = 0; i < rc::kCraftingCount; ++i) {
            const rc::Crafting& c = rc::kCrafting[i];
            const u32 n = c.kind == rc::kShaped ? c.a * c.b : c.kind == rc::kShapeless ? c.a : 2u;
            for (u32 k = 0; k < n; ++k)
                if (c.ing[k] != rc::kNoIngredient) name(i, c.ing[k]);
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
    ~Index() {
        for (const PatchId id : result_patch) patches().release(id);
    }
};

const Index& index() {
    static const Index idx;
    return idx;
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

ItemStack craft(const ItemStack* grid, u32 width, u32 height) {
    // CraftingInput.ofPositioned
    u32 left = width, right = 0, top = height, bottom = 0, count = 0;
    for (u32 y = 0; y < height; ++y) {
        for (u32 x = 0; x < width; ++x) {
            if (grid[x + y * width].empty()) continue;
            left = std::min(left, x), right = std::max(right, x);
            top = std::min(top, y), bottom = std::max(bottom, y);
            ++count;
        }
    }
    if (!count) return {};  // RecipeMap.getRecipesFor: an empty input matches nothing
    Input in;
    in.width = right - left + 1;
    in.height = bottom - top + 1;
    in.count = count;
    const ItemStack* fewest = nullptr;
    const Index& idx = index();
    u32 fewest_n = ~0u;
    for (u32 y = 0; y < in.height; ++y) {
        for (u32 x = 0; x < in.width; ++x) {
            const ItemStack& s = grid[x + left + (y + top) * width];
            in.cell[x + y * in.width] = &s;
            if (s.empty()) continue;
            // Any recipe that matches names every item of the grid: walk the shortest list.
            const u32 n = idx.first[s.item() + 1] - idx.first[s.item()];
            if (n < fewest_n) fewest_n = n, fewest = &s;
        }
    }
    for (u32 k = idx.first[fewest->item()]; k < idx.first[fewest->item() + 1]; ++k) {
        const rc::Crafting& c = rc::kCrafting[idx.recipes[k]];
        ItemStack out;
        switch (c.kind) {
            case rc::kShaped:
                if (!matches_shaped(c, in)) continue;
                break;
            case rc::kShapeless:
                if (!matches_shapeless(c, in)) continue;
                break;
            default:
                if (!transmute(c, in, &out)) continue;
                return out;
        }
        if (!c.patch) return ItemStack(c.result, c.count);
        patches().retain(idx.result_patch[c.patch - 1]);
        return ItemStack(c.result, c.count, idx.result_patch[c.patch - 1]);
    }
    return {};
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
    u8 level[reg::enchantment::kCount] = {};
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
        if (id < reg::enchantment::kCount) e.level[id] = static_cast<u8>(level);
    }
    return e;
}

void set_enchantments(PatchBuilder& patch, u32 type, const Enchantments& e) {
    u8 bytes[16 + reg::enchantment::kCount * 4];
    u8* p = proto::put_varint(bytes, e.size());
    for (u32 id = 0; id < reg::enchantment::kCount; ++id) {
        if (!e.level[id]) continue;
        p = proto::put_varint(p, id);
        p = proto::put_varint(p, e.level[id]);
    }
    patch.set(type, {bytes, static_cast<usize>(p - bytes)});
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
        for (u32 id = 0; id < reg::enchantment::kCount; ++id)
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

// GrindstoneMenu.mergeItems: two of one item - what wears, repaired by what both have left and a twentieth more;
// what does not, two alike as a stack of two - with the curses of the second where the first has none of that curse.
ItemStack merged(const ItemStack& input, const ItemStack& additional) {
    if (input.item() != additional.item()) return {};
    const i32 durability = std::max(max_damage(input), max_damage(additional));
    const i32 remaining =
        (max_damage(input) - damage_value(input)) + (max_damage(additional) - damage_value(additional)) + durability * 5 / 100;
    u32 count = 1;
    if (!input.damageable()) {
        if (input.max_stack() < 2 || !matches(input, additional)) return {};
        count = 2;
    }
    PatchBuilder patch(input.patch());
    if (input.damageable()) {
        patch.set(component::kMaxDamage, Number(static_cast<u32>(durability)).span());
        patch.set(component::kDamage, Number(static_cast<u32>(std::clamp(durability - remaining, 0, durability))).span());
    }
    // mergeEnchantsFrom: "if (!isCurse || newEnchantments.getLevel(enchant) == 0) newEnchantments.upgrade(enchant, level)"
    const u32 type = enchantments_type(input);
    if (Enchantments mine = enchantments_of(input, type); mine.present) {
        const Enchantments theirs = enchantments_of(additional, enchantments_type(additional));
        for (u32 id = 0; id < reg::enchantment::kCount; ++id) {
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

ItemStack stonecut(const ItemStack& stack, u32 index) {
    if (stack.empty()) return {};
    for (const rc::Stonecutting& r : rc::kStonecutting) {
        if (!accepts(r.ingredient, stack.item())) continue;
        if (index-- == 0) return ItemStack(r.result, r.count);
    }
    return {};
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
    for (u32 id = 0; id < reg::enchantment::kCount; ++id) {
        if (!e.level[id] || is_curse(id)) continue;
        // Enchantment.getMinCost: base + perLevelAboveFirst * (level - 1)
        amount += rc::kEnchantmentMinCost[id][0] + rc::kEnchantmentMinCost[id][1] * (e.level[id] - 1);
    }
    return static_cast<u32>(std::max(amount, 0));
}

bool smithing_slot_takes(u32 slot, const ItemStack& stack) {
    return !stack.empty() && accepts(rc::kSmithingSlots[slot], stack.item());
}

ItemStack smith(const ItemStack& tmpl, const ItemStack& base, const ItemStack& addition) {
    // Ingredient.testOptionalIngredient: an ingredient the recipe has none of wants its slot empty.
    const auto takes = [](u16 ingredient, const ItemStack& s) {
        return ingredient == rc::kNoIngredient ? s.empty() : !s.empty() && accepts(ingredient, s.item());
    };
    for (const rc::Smithing& r : rc::kSmithing) {
        if (!takes(r.tmpl, tmpl) || !takes(r.base, base) || !takes(r.addition, addition)) continue;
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

}  // namespace item
