// SPDX-License-Identifier: GPL-3.0-or-later
// `recipe/`: what is crafted, cooked, cut, forged and brewed (Recipe.DIRECT_CODEC, the 22 serializers of RecipeSerializers),
// into the tables that item/recipes.cpp matches by, the recipe book's displays, and what a client is told
// (item/recipe_tables.hpp) - docs/conventions/data-packs.md, "Recipes".
//
// All of it is read here, the jar's files with the packs', in the order in which vanilla's registry has them: a recipe's number,
// its place in its table and its displays' numbers are its place in that. What the generators make of the jar's files alone
// (tools/mcgen/gen_game.py, gen_recipe_book.py) this makes of them too, to the byte: tests/unit/packs/recipes_test.cpp.
//
// Vanilla's (26.3), read in the jar: each class of net.minecraft.world.item.crafting with its MAP_CODEC, display() and
// createPlacementInfo(); Ingredient, ItemStackTemplate, TransmuteResult, PotionIngredient; RecipeManager
// (finalizeRecipeLoading, unpackRecipeInfo), RecipePropertySet, SelectableRecipe, ClientboundUpdateRecipesPacket.
#include <yyjson.h>

#include <algorithm>
#include <cstdlib>
#include <deque>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/log.hpp"
#include "item/codec.hpp"
#include "item/recipe_tables.hpp"
#include "proto/identifier.hpp"
#include "proto/packets.hpp"
#include "proto/varint.hpp"
#include "server/items/loot_context.hpp"
#include "server/items/predicates.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/record.hpp"
#include "world/block.hpp"

#include PROTO_GEN_EFFECTS_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server::packs {

namespace {

namespace rc = proto::gen::recipe;
namespace rb = proto::gen::recipe_book;
namespace gi = proto::gen::item;
namespace slot = proto::gen::slot_display;
namespace display = proto::gen::recipe_display;
namespace category = proto::gen::recipe_book_category;
using item::Recipes;

// What a client is told of at the most. (Of the jar's 1746 displays the longest has 1.4 KB, all of them have 97, and
// update_recipes has 6.) A frame has two megabytes, and what stands in one display is told again to everybody who learns it.
constexpr usize kMostOfADisplay = 0xFFFF;  // RecipeDisplayEntry; rb::Display::size
constexpr usize kMostShown = 8u << 20;     // all of them
constexpr usize kMostTold = 1u << 20;      // update_recipes
// How many recipes of a grid may name one item, and how many may have one reagent: a grid is held against all of those that name
// the item in it which the fewest name, one after the other. (Of the jar's 112 name a stick; of the packs there are to
// be had, none has more than 506 that name one, and those are a smithing table's.)
constexpr u32 kMostByItem = 2048;
constexpr u32 kMostNamed = 20;  // how many of those that are left out the log has by name

using Bytes = std::vector<u8>;
void put(Bytes& out, u32 v) {
    u8 bytes[16];
    out.insert(out.end(), bytes, proto::put_varint(bytes, v));
}
void put(Bytes& out, std::string_view text) {
    put(out, static_cast<u32>(text.size()));
    out.insert(out.end(), text.begin(), text.end());
}
void put(Bytes& out, const Bytes& more) { out.insert(out.end(), more.begin(), more.end()); }
void put_be32(Bytes& out, u32 v) {
    for (i32 shift = 24; shift >= 0; shift -= 8) out.push_back(static_cast<u8>(v >> shift));
}

// An Ingredient.
struct Asked {
    u16 number = rc::kNoIngredient;  // among Recipes::ingredient_first
    Bytes set;                       // Ingredient.CONTENTS_STREAM_CODEC: 0 and a tag's name, or how many and one, and each
    std::vector<u16> items;          // as they are listed, or as the tag has them (HolderSet.stream)
};

// An ItemStackTemplate, or a TransmuteResult.
struct Made {
    u16 item = 0;           // 0: a TransmuteResult that names none
    u16 patch = 0;          // its components, as they are laid over an input's (ItemStackTemplate.apply)
    u16 created_patch = 0;  // ...and of the stack that create() makes: without those that the item has of its own
    u8 count = 1;
    bool stack = true;  // ItemStackTemplate.create makes one of it
    Bytes components;   // DataComponentPatch.STREAM_CODEC
    // SlotDisplay.ItemStackSlotDisplay
    void show(Bytes& out, u32 as, u32 many) const {
        put(out, slot::kItemStack);
        put(out, as);
        put(out, many);
        put(out, components);
    }
    u8 created() const { return stack ? count : 0; }
};

// The tables of a world, and what they are made of.
struct Whole final : Recipes {
    std::vector<rc::Crafting> crafting_rows;
    std::vector<rc::Cooking> cooking_rows;
    std::vector<rc::Stonecutting> stonecutting_rows;
    std::vector<rc::Smithing> smithing_rows;
    std::vector<rc::Brewing> brewing_rows;
    std::vector<u32> ingredients_at{0}, patches_at{0};
    std::vector<u16> ingredients;
    std::vector<u8> patches;
    std::vector<Test> potion_tests;
    std::vector<rb::Recipe> recipes;
    std::vector<rb::Display> shown;
    std::vector<u8> shown_bytes, told_bytes;
    std::vector<u16> number_of[kTables], places_of_jar, places_in_jar;
    std::deque<std::string> ids;  // (they stay where they are: rb::Recipe has where each begins)
    std::unique_ptr<const item::RecipeIndex> made_index;
    std::unique_ptr<const item::RecipeNames> made_names;

    // The views, when there is nothing to come.
    void close() {
        crafting = crafting_rows, cooking = cooking_rows, stonecutting = stonecutting_rows, smithing = smithing_rows;
        brewing = brewing_rows, ingredient_first = ingredients_at, ingredient_items = ingredients;
        patch_first = patches_at, patch_bytes = patches, tests = potion_tests;
        all = recipes, displays = shown, display_bytes = shown_bytes;
        for (u32 t = 0; t < kTables; ++t) numbers[t] = number_of[t];
    }
};

class RecipeReader {
  public:
    explicit RecipeReader(const Reading& r) : r_(r), may_(r.files.may()) {}

    // One file. False, with `why`: it is wrong.
    bool add(const Element& e, std::string& why);
    std::shared_ptr<const Recipes> whole();  // when all have been added
    u32 of_packs() const { return of_packs_; }

  private:
    // What a recipe comes to, before it is any: only one that is right in every field is entered.
    struct Draft {
        rb::Table table = rb::kCrafting;
        bool special = false;
        bool notify = false;
        u32 category = 0;
        std::string group;
        std::vector<Bytes> shown;        // RecipeDisplay, each
        std::vector<const Asked*> asks;  // PlacementInfo.ingredients
        rc::Crafting crafting{};
        rc::Cooking cooking{};
        rc::Stonecutting stonecutting{};
        rc::Smithing smithing{};
        rc::Brewing brewing{};
        std::vector<Recipes::Test> tests;
        usize told = 0;  // of what is cut: what update_recipes says of it
        Draft() {
            std::ranges::fill(crafting.ing, rc::kNoIngredient);
            cooking.ingredient = stonecutting.ingredient = brewing.input = brewing.reagent = rc::kNoIngredient;
            smithing.tmpl = smithing.base = smithing.addition = rc::kNoIngredient;
        }
    };
    using Read = bool (RecipeReader::*)(Record& in, Draft& d, u8 which);
    struct Serializer {
        std::string_view name;
        Read read;
        u8 which = 0;
    };
    static const Serializer kSerializers[];

    // ---- the parts
    const Asked* ingredient(Record& in, yyjson_val* v);
    const Asked* ingredient(Record& in, std::string_view key) {
        yyjson_val* const v = in.json(key);
        if (!v) in.no("No key " + std::string(key));
        return v ? ingredient(in, v) : nullptr;
    }
    const Asked* list_of(Record& in, std::vector<u16> items, Bytes set);
    bool result(Record& in, std::string_view key, Made& out, bool needs_item = true);
    bool components(Record& in, nbt::Tag tag, Made& out);
    bool range(Record& in, std::string_view key, i32 least, i32 most, u8 (&ends)[2]);
    void book(Record& in, Draft& d, bool cooks);

    // ---- the serializers
    bool shaped(Record& in, Draft& d, u8);
    bool shapeless(Record& in, Draft& d, u8);
    bool transmute(Record& in, Draft& d, u8);
    bool dye(Record& in, Draft& d, u8);
    bool imbue(Record& in, Draft& d, u8);
    bool custom(Record& in, Draft& d, u8 kind);
    bool cooked(Record& in, Draft& d, u8 cooker);
    bool cut(Record& in, Draft& d, u8);
    bool forged(Record& in, Draft& d, u8 kind);
    bool brewed(Record& in, Draft& d, u8);

    // ---- what is shown
    static void show(Bytes& out, const Asked* a) {  // Ingredient.display: "new SlotDisplay.TagSlotDisplay(this.values)"
        put(out, a ? u32{slot::kTag} : u32{slot::kEmpty});
        if (a) put(out, a->set);
    }
    static void show_item(Bytes& out, u32 item) { put(out, slot::kItem), put(out, item); }

    bool enter(const Element& e, Record& in, Draft& d);
    bool count_by_item(const Element& e, Record& in, std::span<const u16> ingredients, std::vector<u16>& by_item);
    bool leave_out(const Element& e, std::string_view why);
    void tell();

    const Reading& r_;
    Allowance& may_;
    std::shared_ptr<Whole> out_ = std::make_shared<Whole>();
    std::unordered_map<std::string, std::unique_ptr<const Asked>> named_;  // by what stands there: an item, or '#' and a tag
    std::deque<Asked> listed_;                                             // of the recipe that is read
    std::unordered_map<std::string, u16> ingredients_, patches_;           // by their bytes
    std::unordered_map<std::string, u32> groups_;                          // RecipeManager.unpackRecipeInfo: recipeGroups
    std::string not_here_;                         // what of a recipe this server does not carry: it is no mistake of the pack's
    usize cuts_told_ = 0;                          // of update_recipes, what is cut
    std::vector<u16> crafted_with_, brewed_with_;  // how many so far, by item
    std::vector<u32> counted_;                     // ...and for which recipe an item was counted last (count_)
    u32 count_ = 0;                                // that were counted, those that were refused as well
    u32 of_packs_ = 0, left_out_ = 0, impossible_ = 0;
};

// ---------------------------------------------------------------------------- the parts of a recipe

// The number of what takes these items: one for each set of them there is.
const Asked* RecipeReader::list_of(Record& in, std::vector<u16> items, Bytes set) {
    if (set.size() > kMostOfADisplay) return in.no("An ingredient lists more than a client can be told of"), nullptr;
    std::vector<u16> sorted = items;
    std::ranges::sort(sorted);
    sorted.erase(std::ranges::unique(sorted).begin(), sorted.end());
    if (!may_.step(1 + items.size())) return in.no("(more than is read)"), nullptr;
    const std::string key(reinterpret_cast<const char*>(sorted.data()), sorted.size() * sizeof(u16));
    auto [at, fresh] = ingredients_.try_emplace(key, static_cast<u16>(ingredients_.size()));
    if (fresh) {
        if (ingredients_.size() > Recipes::kMostRows) {
            ingredients_.erase(at);
            return in.no("There are more different ingredients than a world may have (65534)"), nullptr;
        }
        if (!may_.keep(3 * key.size() + 64)) return in.no("(more than is kept)"), nullptr;
        out_->ingredients.insert(out_->ingredients.end(), sorted.begin(), sorted.end());
        out_->ingredients_at.push_back(static_cast<u32>(out_->ingredients.size()));
    }
    return &listed_.emplace_back(at->second, std::move(set), std::move(items));
}

// Ingredient.CODEC: "#" and a tag of items, an item, or a list of them - none of them air, and no list of none. (A tag may hold
// nothing: then nobody can make it, PlacementInfo.NOT_PLACEABLE.)
const Asked* RecipeReader::ingredient(Record& in, yyjson_val* v) {
    const auto item_of = [&](yyjson_val* one, u16& item) {
        const u32 number = in.entry_of(one, "item");
        if (in.good() && number == gi::kAir) in.no("Item must not be minecraft:air");
        item = static_cast<u16>(number);
        return in.good();
    };
    if (yyjson_is_arr(v)) {
        std::vector<u16> items;
        Bytes set;
        put(set, static_cast<u32>(yyjson_arr_size(v)) + 1);
        usize i, n;
        yyjson_val* one;
        yyjson_arr_foreach(v, i, n, one) {
            if (!item_of(one, items.emplace_back())) return nullptr;
            put(set, u32{items.back()});
        }
        if (items.empty()) return in.no("List must have contents"), nullptr;
        return list_of(in, std::move(items), std::move(set));
    }
    if (!yyjson_is_str(v)) return in.no("Not an ingredient: neither an item, a tag nor a list of items"), nullptr;
    const std::string text(text_of(v));
    if (const auto had = named_.find(text); had != named_.end()) return had->second.get();
    const Asked* made = nullptr;
    if (text.starts_with('#')) {
        proto::Identifier id;
        if (!proto::parse_identifier(std::string_view(text).substr(1), id)) return in.no("Not a tag id: " + text), nullptr;
        const std::string name = std::string(id.ns) + ":" + std::string(id.path);
        const proto::Tags::Tag* const tag = r_.tags().find("minecraft:item", name);
        if (!tag) return in.no("Missing tag: '" + name + "' in 'minecraft:item'"), nullptr;
        Bytes set;
        put(set, 0u);
        put(set, name);
        made = list_of(in, {tag->members.begin(), tag->members.end()}, std::move(set));
    } else {
        u16 item = 0;
        if (!item_of(v, item)) return nullptr;
        Bytes set;
        put(set, 2u);
        put(set, u32{item});
        made = list_of(in, {item}, std::move(set));
    }
    if (!made) return nullptr;
    // (There are as many of these as there are items and tags, however many recipes ask for them.)
    auto kept = std::make_unique<const Asked>(std::move(listed_.back()));
    listed_.pop_back();
    return named_.emplace(text, std::move(kept)).first->second.get();
}

// DataComponentPatch.CODEC, as its STREAM_CODEC writes it.
bool RecipeReader::components(Record& in, nbt::Tag tag, Made& out) {
    item::PatchId patch = 0;
    switch (item::patch_from_nbt(tag, patch)) {
        case item::Verdict::kOk: break;
        case item::Verdict::kUnsupported:
            not_here_ = "what it makes has a component that a stack cannot carry here yet";
            return false;
        default: return in.no("Not item components, in what it makes");
    }
    const auto number_of = [&](item::PatchId of, Bytes& bytes) -> u16 {  // 0: it is none, or there are too many
        if (!of) return 0;
        const std::span<const u8> wire = item::patches().wire(of);
        bytes.assign(wire.begin(), wire.end());
        const std::string key(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        auto [at, fresh] = patches_.try_emplace(key, static_cast<u16>(patches_.size() + 1));
        if (!fresh) return at->second;
        if (patches_.size() > Recipes::kMostRows) {
            patches_.erase(at);
            in.no("There are more different components than results may have (65534)");
            return 0;
        }
        if (!may_.keep(3 * key.size() + 64)) return in.no("(more than is kept)"), 0;
        out_->patches.insert(out_->patches.end(), bytes.begin(), bytes.end());
        out_->patches_at.push_back(static_cast<u32>(out_->patches.size()));
        return at->second;
    };
    out.patch = number_of(patch, out.components);
    Bytes created;
    if (out.item) patch = item::sanitized(out.item, patch);
    out.created_patch = number_of(patch, created);
    if (patch) item::patches().release(patch);
    return in.good();
}

// ItemStackTemplate.CODEC, and TransmuteResult.CODEC, where the item need not be named: {id, count, components}, or an item's
// name.
bool RecipeReader::result(Record& in, std::string_view key, Made& out, bool needs_item) {
    out.components = {0, 0};
    yyjson_val* const v = in.json(key);
    if (!v) return in.no("No key " + std::string(key));
    const auto item_of = [&](Record& of, u32 number) {
        if (of.good() && number == gi::kAir) of.no("Item must not be minecraft:air");
        out.item = static_cast<u16>(number);
    };
    if (yyjson_is_str(v)) {
        item_of(in, in.entry(key, "item"));
    } else {
        in.within(key, [&](Record& its) {
            if (needs_item || its.has("id")) item_of(its, its.entry("id", "item"));
            out.count = static_cast<u8>(its.whole_or("count", 1, 1, 99));
            if (const nbt::Tag said = its.tag("components"); its.good() && said) components(its, said, out);
        });
    }
    if (!in.good() || !not_here_.empty()) return false;
    if (out.item) out.stack = !item::stack_of({0, out.item, out.count, out.components}).empty();
    return true;
}

// MinMaxBounds.Ints.CODEC, within least .. most (validateContainedInRange): a number, or {min, max}. An end that is left out is
// open, and no open end lies within anything.
bool RecipeReader::range(Record& in, std::string_view key, i32 least, i32 most, u8 (&ends)[2]) {
    yyjson_val* const v = in.json(key);
    if (!v) return in.good();
    i32 low = 0, high = 0;
    bool open = false;
    if (yyjson_is_num(v)) {
        low = high = in.whole(key);
    } else {
        in.within(key, [&](Record& its) {
            open = !its.has("min") || !its.has("max");
            low = its.whole_or("min", least), high = its.whole_or("max", most);
        });
    }
    if (!in.good()) return false;
    if (low > high) return in.no("Swapped bounds in range (" + std::string(key) + ")");
    if (open || low < least || high > most)
        return in.no("Range must be within [" + std::to_string(least) + ".." + std::to_string(most) + "] (" + std::string(key) +
                     ")");
    ends[0] = static_cast<u8>(low), ends[1] = static_cast<u8>(high);
    return true;
}

// Recipe.CommonInfo, and Recipe.BookInfo of a crafting recipe or a cooking one.
void RecipeReader::book(Record& in, Draft& d, bool cooks) {
    static constexpr std::string_view kCrafts[] = {"building", "redstone", "equipment", "misc"};
    static constexpr u8 kCraftsIn[] = {category::kCraftingBuildingBlocks, category::kCraftingRedstone,
                                       category::kCraftingEquipment, category::kCraftingMisc};
    static constexpr std::string_view kCooks[] = {"food", "blocks", "misc"};
    d.notify = in.flag_or("show_notification", true);
    d.category = cooks ? in.one_of_or("category", kCooks, 2) : kCraftsIn[in.one_of_or("category", kCrafts, 3)];
    d.group = in.text_or("group", "");
}

// ---------------------------------------------------------------------------- the serializers

// The characters of a text as Java has them: units of UTF-16.
std::u16string units_of(std::string_view utf8) {
    std::u16string out;
    for (usize i = 0; i < utf8.size();) {
        const u8 lead = static_cast<u8>(utf8[i]);
        const usize n = lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
        u32 c = n == 1 ? lead : lead & (0x7Fu >> n);
        for (usize k = 1; k < n && i + k < utf8.size(); ++k) c = c << 6 | (static_cast<u8>(utf8[i + k]) & 0x3Fu);
        i += n;
        if (c < 0x10000) {
            out.push_back(static_cast<char16_t>(c));
        } else {
            out.push_back(static_cast<char16_t>(0xD800 + ((c - 0x10000) >> 10)));
            out.push_back(static_cast<char16_t>(0xDC00 + ((c - 0x10000) & 0x3FF)));
        }
    }
    return out;
}

// ShapedRecipePattern.shrink: without the rows and columns at its edges that hold nothing. Empty: nothing holds anything.
std::vector<std::u16string> shrink(const std::vector<std::u16string>& pattern) {
    i32 left = std::numeric_limits<i32>::max(), right = 0, top = 0, bottom = 0;
    for (usize i = 0; i < pattern.size(); ++i) {
        const std::u16string& line = pattern[i];
        const usize first = line.find_first_not_of(u' ');
        const i32 last = static_cast<i32>(line.find_last_not_of(u' '));  // (npos: -1)
        left = std::min(left, static_cast<i32>(first == line.npos ? line.size() : first));
        right = std::max(right, last);
        if (last < 0) {
            top += top == static_cast<i32>(i);
            ++bottom;
        } else {
            bottom = 0;
        }
    }
    std::vector<std::u16string> out;
    if (static_cast<i32>(pattern.size()) == bottom) return out;
    for (i32 i = top; i < static_cast<i32>(pattern.size()) - bottom; ++i)
        out.push_back(pattern[static_cast<usize>(i)].substr(static_cast<usize>(left), static_cast<usize>(right - left + 1)));
    return out;
}

// ShapedRecipePattern.Data.MAP_CODEC and unpack.
bool RecipeReader::shaped(Record& in, Draft& d, u8) {
    book(in, d, false);
    std::vector<std::u16string> pattern;
    for (const Record::Both& line : in.elements("pattern")) {
        if (!yyjson_is_str(line.json)) return in.no("Not a string, in the pattern");
        if (pattern.size() == 3) return in.no("Invalid pattern: too many rows, 3 is maximum");
        pattern.push_back(units_of(text_of(line.json)));
        if (pattern.back().size() > 3) return in.no("Invalid pattern: too many columns, 3 is maximum");
        if (pattern.back().size() != pattern[0].size()) return in.no("Invalid pattern: each row must be the same width");
    }
    if (!in.good()) return false;
    pattern = shrink(pattern);
    if (pattern.empty()) return in.no("Invalid pattern: empty pattern not allowed");
    yyjson_val* const key = in.json("key");
    if (!yyjson_is_obj(key)) return in.no("No key key");
    // (Nine at the most are used, and one that is not used is a mistake: whatever it says of itself is not looked at.)
    yyjson_obj_iter each = yyjson_obj_iter_with(key);
    while (yyjson_val* const name = yyjson_obj_iter_next(&each)) {
        const std::u16string symbol = units_of(text_of(name));
        if (symbol.size() != 1) return in.no("Invalid key entry: a symbol of the key must be 1 character only");
        if (symbol[0] == u' ') return in.no("Invalid key entry: ' ' is a reserved symbol.");
        const bool named = std::ranges::any_of(pattern, [&](const auto& line) { return line.find(symbol[0]) != line.npos; });
        if (!named) return in.no("Key defines symbols that aren't used in pattern");
    }
    const u32 width = static_cast<u32>(pattern[0].size()), height = static_cast<u32>(pattern.size());
    std::vector<const Asked*> cells;
    for (const std::u16string& line : pattern) {
        for (const char16_t c : line) {
            if (c == u' ') {
                cells.push_back(nullptr);
                continue;
            }
            // (What a pack's JSON calls it, byte for byte: a symbol is one unit, so no half of a pair.)
            std::string name;
            if (c < 0x80) {
                name = {static_cast<char>(c)};
            } else if (c < 0x800) {
                name = {static_cast<char>(0xC0 | c >> 6), static_cast<char>(0x80 | (c & 0x3F))};
            } else {
                name = {static_cast<char>(0xE0 | c >> 12), static_cast<char>(0x80 | (c >> 6 & 0x3F)),
                        static_cast<char>(0x80 | (c & 0x3F))};
            }
            yyjson_val* const its = member(key, name);
            if (!its) return in.no("Pattern references symbol '" + name + "' but it's not defined in the key");
            const Asked* const a = ingredient(in, its);
            if (!a) return false;
            d.crafting.ing[cells.size()] = a->number;
            cells.push_back(a);
            d.asks.push_back(a);
        }
    }
    Made made;
    if (!result(in, "result", made)) return false;
    d.crafting.kind = rc::kShaped, d.crafting.a = static_cast<u8>(width), d.crafting.b = static_cast<u8>(height);
    d.crafting.result = made.item, d.crafting.patch = made.created_patch, d.crafting.count = made.created();
    Bytes& shown = d.shown.emplace_back();
    put(shown, display::kCraftingShaped);
    put(shown, width), put(shown, height);
    put(shown, static_cast<u32>(cells.size()));
    for (const Asked* const a : cells) show(shown, a);
    made.show(shown, made.item, made.count);
    show_item(shown, gi::kCraftingTable);
    return true;
}

bool RecipeReader::shapeless(Record& in, Draft& d, u8) {
    book(in, d, false);
    const std::vector<Record::Both> ingredients = in.elements("ingredients");
    if (!in.good()) return false;
    if (ingredients.empty() || ingredients.size() > 9)  // "Ingredient.CODEC.listOf(1, 9)"
        return in.no("List is too " + std::string(ingredients.empty() ? "short" : "long") + ": " +
                     std::to_string(ingredients.size()) + ", expected range [1-9] (ingredients)");
    for (const Record::Both& one : ingredients) {
        const Asked* const a = ingredient(in, one.json);
        if (!a) return false;
        d.crafting.ing[d.asks.size()] = a->number;
        d.asks.push_back(a);
    }
    Made made;
    if (!result(in, "result", made)) return false;
    d.crafting.kind = rc::kShapeless, d.crafting.a = static_cast<u8>(d.asks.size());
    d.crafting.result = made.item, d.crafting.patch = made.created_patch, d.crafting.count = made.created();
    Bytes& shown = d.shown.emplace_back();
    put(shown, display::kCraftingShapeless);
    put(shown, static_cast<u32>(d.asks.size()));
    for (const Asked* const a : d.asks) show(shown, a);
    made.show(shown, made.item, made.count);
    show_item(shown, gi::kCraftingTable);
    return true;
}

bool RecipeReader::transmute(Record& in, Draft& d, u8) {
    book(in, d, false);
    const Asked* const input = ingredient(in, "input");
    const Asked* const material = input ? ingredient(in, "material") : nullptr;
    u8 count[2] = {1, 1};  // DEFAULT_MATERIAL_COUNT, of FULL_RANGE_MATERIAL_COUNT
    Made made;
    if (!material || !range(in, "material_count", 1, 8, count) || !result(in, "result", made, false)) return false;
    const bool adds = in.flag_or("add_material_count_to_result", false);
    if (!in.good()) return false;
    rc::Crafting& c = d.crafting;
    c.kind = rc::kTransmute, c.a = count[0], c.b = count[1], c.extra = adds;
    c.ing[0] = input->number, c.ing[1] = material->number;
    c.result = made.item, c.patch = made.patch, c.count = made.count;
    d.asks.push_back(input);  // "ingredients.addAll(Collections.nCopies(maxMaterialCount, this.material))"
    d.asks.insert(d.asks.end(), count[1], material);
    // display: one for each number of the material it may take, each with one slot of it more than the last had - the first with
    // one, however many that stands for.
    for (u32 many = count[0]; many <= count[1]; ++many) {
        Bytes& shown = d.shown.emplace_back();
        const u32 slots = many - count[0] + 1;
        put(shown, display::kCraftingShapeless);
        put(shown, 1 + slots);
        show(shown, input);
        for (u32 k = 0; k < slots; ++k) show(shown, material);
        const u32 size = made.count + (adds ? many : 0);  // computeResultSize
        if (made.item) {
            made.show(shown, made.item, size);
        } else {  // resultDisplay: "new SlotDisplay.Composite(this.input.items().map(...))"
            put(shown, slot::kComposite);
            put(shown, static_cast<u32>(input->items.size()));
            for (const u16 item : input->items) {
                made.show(shown, item, size);
                if (shown.size() > kMostOfADisplay) return in.no("It has more to show than a client can be told of");
            }
        }
        show_item(shown, gi::kCraftingTable);
    }
    return true;
}

bool RecipeReader::dye(Record& in, Draft& d, u8) {
    book(in, d, false);
    const Asked* const target = ingredient(in, "target");
    const Asked* const dye = target ? ingredient(in, "dye") : nullptr;
    Made made;
    if (!dye || !result(in, "result", made)) return false;
    d.crafting.kind = rc::kDye, d.crafting.ing[0] = target->number, d.crafting.ing[1] = dye->number;
    d.crafting.result = made.item, d.crafting.patch = made.patch, d.crafting.count = made.count;
    d.asks = {target, dye};
    Bytes dyes, of;  // SlotDisplay.OnlyWithComponent(this.dye.display(), DataComponents.DYE)
    put(dyes, slot::kOnlyWithComponent);
    show(dyes, dye);
    put(dyes, item::component::kDye);
    show(of, target);
    Bytes& shown = d.shown.emplace_back();
    put(shown, display::kCraftingShapeless);
    put(shown, 2u);
    put(shown, of), put(shown, dyes);
    put(shown, slot::kDyed);  // DyedSlotDemo(dye, target)
    put(shown, dyes), put(shown, of);
    show_item(shown, gi::kCraftingTable);
    return true;
}

bool RecipeReader::imbue(Record& in, Draft& d, u8) {
    book(in, d, false);
    const Asked* const source = ingredient(in, "source");
    const Asked* const material = source ? ingredient(in, "material") : nullptr;
    Made made;
    if (!material || !result(in, "result", made)) return false;
    d.crafting.kind = rc::kImbue, d.crafting.ing[0] = source->number, d.crafting.ing[1] = material->number;
    d.crafting.result = made.item, d.crafting.patch = made.created_patch, d.crafting.count = made.created();
    Bytes& shown = d.shown.emplace_back();
    put(shown, display::kCraftingShaped);
    put(shown, 3u), put(shown, 3u), put(shown, 9u);
    for (u32 k = 0; k < 9; ++k) {
        if (k == 4) put(shown, slot::kWithAnyPotion);
        show(shown, k == 4 ? source : material);
        d.asks.push_back(k == 4 ? source : material);
    }
    put(shown, slot::kWithAnyPotion);
    made.show(shown, made.item, made.count);
    show_item(shown, gi::kCraftingTable);
    return true;
}

// The CustomRecipes: no book shows one. `kind`: rc::Kind.
bool RecipeReader::custom(Record& in, Draft& d, u8 kind) {
    static constexpr struct {
        rc::Kind kind;
        std::string_view fields[4];
    } kFields[] = {
        {rc::kBannerDuplicate, {"banner"}},
        {rc::kBookCloning, {"source", "material"}},
        {rc::kFireworkRocket, {"shell", "fuel", "star"}},
        {rc::kFireworkStar, {"trail", "twinkle", "fuel", "dye"}},
        {rc::kFireworkStarFade, {"target", "dye"}},
        {rc::kMapExtending, {"map", "material"}},
        {rc::kRepairItem, {}},
        {rc::kShieldDecoration, {"banner", "target"}},
        {rc::kDecoratedPot, {"back", "left", "right", "front"}},
    };
    d.special = true;
    rc::Crafting& c = d.crafting;
    c.kind = kind;
    if (kind == rc::kRepairItem) {
        // MapCodec.unit(INSTANCE): every file of its kind is one and the same recipe, and a registry has a thing once
        // (MappedRegistry.register: "Adding duplicate value '...' to registry").
        if (std::ranges::any_of(out_->crafting_rows, [](const rc::Crafting& r) { return r.kind == rc::kRepairItem; }))
            return in.no(
                "Adding duplicate value to registry: there is a crafting_special_repairitem already, and all of them are one");
        return c.count = 1, true;
    }
    const Asked* asked[4] = {};
    u32 n = 0;
    for (const std::string_view field : std::ranges::find(kFields, kind, &std::decay_t<decltype(kFields[0])>::kind)->fields) {
        if (field.empty()) break;
        if (!(asked[n++] = ingredient(in, field))) return false;
    }
    if (kind == rc::kFireworkStar) {
        // The shapes by FireworkExplosion.Shape's ids. findShape takes the first, as they stand in the file, that takes the item:
        // here none takes what one ahead of it does.
        static constexpr std::string_view kShapes[] = {"small_ball", "large_ball", "star", "creeper", "burst"};
        yyjson_val* const shapes = in.json("shapes");
        if (!yyjson_is_obj(shapes)) return in.no("No key shapes");
        std::vector<u16> taken;
        u32 seen = 0;
        yyjson_obj_iter each = yyjson_obj_iter_with(shapes);
        while (yyjson_val* const name = yyjson_obj_iter_next(&each)) {
            const auto shape = static_cast<u32>(std::ranges::find(kShapes, text_of(name)) - std::begin(kShapes));
            if (shape == std::size(kShapes)) return in.no("Unknown element name: " + std::string(text_of(name)) + " (shapes)");
            yyjson_val* const its = member(shapes, kShapes[shape]);
            if (seen >> shape & 1 || !its) continue;  // (a name twice is where it stood first, and says what it said last)
            seen |= 1u << shape;
            const Asked* a = ingredient(in, its);
            if (!a) return false;
            std::vector<u16> left;
            std::ranges::copy_if(a->items, std::back_inserter(left),
                                 [&](u16 i) { return !std::ranges::binary_search(taken, i); });
            if (left.size() != a->items.size() && !(a = list_of(in, std::move(left), {}))) return false;
            taken.insert(taken.end(), a->items.begin(), a->items.end());
            std::ranges::sort(taken);
            c.ing[shape] = a->number;
        }
        for (u32 k = 0; k < 4; ++k) c.ing[5 + k] = asked[k]->number;
    } else if (kind == rc::kMapExtending) {  // the constructor's pattern "###", "#x#", "###": # the material, x the map
        for (u32 k = 0; k < 9; ++k) c.ing[k] = asked[k == 4 ? 0 : 1]->number;
        c.a = c.b = 3;
    } else {
        for (u32 k = 0; k < n; ++k) c.ing[k] = asked[k]->number;
    }
    if (kind == rc::kBookCloning) {
        u8 generations[2] = {0, 1};  // DEFAULT_BOOK_GENERATION_RANGES, of ALLOWED_BOOK_GENERATION_RANGES
        if (!range(in, "allowed_generations", 0, 2, generations)) return false;
        c.a = generations[0], c.b = generations[1];
    }
    Made made;
    if (!result(in, "result", made, kind != rc::kMapExtending)) return false;
    const bool creates = kind == rc::kFireworkStar;  // ("this.result.create()"; the others lay it over something: apply)
    c.result = made.item, c.patch = creates ? made.created_patch : made.patch;
    c.count = creates ? made.created() : made.count;
    return true;
}

// AbstractCookingRecipe.cookingMapCodec.
bool RecipeReader::cooked(Record& in, Draft& d, u8 cooker) {
    static constexpr struct {
        u16 icon;  // furnaceIcon()
        u8 food, blocks, misc;
    } kOf[rc::kCookers] = {
        {gi::kFurnace, category::kFurnaceFood, category::kFurnaceBlocks, category::kFurnaceMisc},
        {gi::kSmoker, category::kSmokerFood, category::kSmokerFood, category::kSmokerFood},
        {gi::kBlastFurnace, category::kBlastFurnaceMisc, category::kBlastFurnaceBlocks, category::kBlastFurnaceMisc},
        {gi::kCampfire, category::kCampfire, category::kCampfire, category::kCampfire},
    };
    d.table = rb::kCooking;
    book(in, d, true);
    const auto& of = kOf[cooker];
    d.category = d.category == 0 ? of.food : d.category == 1 ? of.blocks : of.misc;
    const Asked* const a = ingredient(in, "ingredient");
    Made made;
    if (!a || !result(in, "result", made)) return false;
    constexpr float kEnd = std::numeric_limits<float>::infinity();
    const float experience = in.number_or("experience", 0.0f, -kEnd, kEnd);
    const i32 ticks = in.whole("cookingtime");
    if (!in.good()) return false;
    d.cooking = {a->number, made.item, made.created_patch, made.created(), cooker, ticks, experience};
    d.asks.push_back(a);
    Bytes& shown = d.shown.emplace_back();
    put(shown, display::kFurnace);
    show(shown, a);
    put(shown, slot::kAnyFuel);
    made.show(shown, made.item, made.count);
    show_item(shown, of.icon);
    put(shown, static_cast<u32>(ticks));
    put_be32(shown, std::bit_cast<u32>(experience));
    return true;
}

// SingleItemRecipe.simpleMapCodec.
bool RecipeReader::cut(Record& in, Draft& d, u8) {
    d.table = rb::kStonecutting;
    d.notify = in.flag_or("show_notification", true);
    d.category = category::kStonecutter;
    const Asked* const a = ingredient(in, "ingredient");
    Made made;
    if (!a || !result(in, "result", made)) return false;
    d.stonecutting = {a->number, made.item, made.created_patch, made.created()};
    d.asks.push_back(a);
    Bytes option;  // resultDisplay()
    made.show(option, made.item, made.count);
    // update_recipes has it too: what it takes, and what a button of the stonecutter shows. (One that takes nothing it leaves
    // out.)
    if (!a->items.empty()) d.told = a->set.size() + option.size();
    Bytes& shown = d.shown.emplace_back();
    put(shown, display::kStonecutter);
    show(shown, a);
    put(shown, option);
    show_item(shown, gi::kStonecutter);
    return true;
}

bool RecipeReader::forged(Record& in, Draft& d, u8 kind) {
    const bool trims = kind == rc::kSmithTrim;
    d.table = rb::kSmithing;
    d.notify = in.flag_or("show_notification", true);
    d.category = category::kSmithing;
    const Asked* asked[3] = {};
    static constexpr std::string_view kFields[3] = {"template", "base", "addition"};
    for (u32 k = 0; k < 3; ++k) {
        if (k != 1 && !trims && !in.has(kFields[k])) continue;
        if (!(asked[k] = ingredient(in, kFields[k]))) return false;
        d.asks.push_back(asked[k]);
    }
    if (!in.good()) return false;
    const auto number = [&](u32 k) { return asked[k] ? asked[k]->number : u16{rc::kNoIngredient}; };
    d.smithing = {kind, 1, number(0), number(1), number(2), 0, 0};
    Bytes& shown = d.shown.emplace_back();
    put(shown, display::kSmithing);
    for (const Asked* const a : asked) show(shown, a);
    if (trims) {
        if (yyjson_is_obj(in.json("pattern"))) {  // (RegistryCodecs.holder: a TrimPattern may be written out)
            not_here_ = "it writes a trim's pattern out, where this server knows one by its name alone";
            return false;
        }
        const u32 pattern = in.entry("pattern", "trim_pattern");
        if (!in.good()) return false;
        d.smithing.result = static_cast<u16>(pattern);
        put(shown, slot::kSmithingTrim);  // SmithingTrimDemoSlotDisplay(base, material, pattern)
        show(shown, asked[1]), show(shown, asked[2]);
        put(shown, pattern + 1);
    } else {
        Made made;
        if (!result(in, "result", made)) return false;
        d.smithing.result = made.item, d.smithing.patch = made.patch, d.smithing.count = made.count;
        made.show(shown, made.item, made.count);
    }
    show_item(shown, gi::kSmithingTable);
    return true;
}

// ComponentTest::matches of a stack, paid for by whoever asks (item::Brewer).
bool holds_potion(const void* what, const item::ItemStack& stack, i64& left) {
    LootWork work{left};
    const bool holds = static_cast<const ComponentTest*>(what)->matches(StackComponents(stack), &work) && !work.spent;
    left = work.left;
    return holds;
}

bool RecipeReader::brewed(Record& in, Draft& d, u8) {
    static_assert(proto::gen::effect::kPotionCount <= 64);
    d.table = rb::kBrewing;
    d.special = true;
    rc::Brewing& b = d.brewing;
    // PotionIngredient.MAP_CODEC: an ingredient, and a PotionsPredicate.
    const auto side = [&](std::string_view key, u16& number, u8 asked, u8 of_potion, unsigned long long& potions, u16& test) {
        in.within(key, [&](Record& its) {
            const Asked* const a = ingredient(its, "item");
            if (!a) return;
            number = a->number;
            its.within_if_there("potion_contents", [&](Record& contents) {
                b.asks |= asked;
                if (contents.has("potions")) {
                    b.asks |= of_potion;
                    for (const u32 potion : contents.entries("potions", "potion"))
                        if (potion < 64) potions |= 1ull << potion;
                }
                if (!contents.has("effects")) return;
                auto whole = std::make_shared<ComponentTest>();
                std::string why;
                LootReading reading{nullptr, why};
                if (!component_test_named("potion_contents", *whole) ||
                    !read_component_test(reading, its.tag("potion_contents"), *whole)) {
                    contents.no(why);
                    return;
                }
                usize length = 0;
                char* const said = yyjson_val_write(its.json("potion_contents"), YYJSON_WRITE_NOFLAG, &length);
                d.tests.push_back({std::move(whole), &holds_potion, said ? std::string(said, length) : std::string()});
                std::free(said);
                test = static_cast<u16>(d.tests.size());  // (enter() says where they come to stand)
            });
        });
    };
    side("input", b.input, rc::kOfInput, rc::kInputPotion, b.input_potions, b.input_test);
    side("reagent", b.reagent, rc::kOfReagent, rc::kReagentPotion, b.reagent_potions, b.reagent_test);
    Made made;
    if (!in.good() || !result(in, "output", made)) return false;
    b.result = made.item, b.patch = made.created_patch, b.count = made.created();
    return true;
}

constinit const RecipeReader::Serializer RecipeReader::kSerializers[] = {
    // RecipeSerializers.bootstrap
    {"minecraft:crafting_shaped", &RecipeReader::shaped},
    {"minecraft:crafting_shapeless", &RecipeReader::shapeless},
    {"minecraft:crafting_dye", &RecipeReader::dye},
    {"minecraft:crafting_imbue", &RecipeReader::imbue},
    {"minecraft:crafting_transmute", &RecipeReader::transmute},
    {"minecraft:crafting_decorated_pot", &RecipeReader::custom, rc::kDecoratedPot},
    {"minecraft:crafting_special_bookcloning", &RecipeReader::custom, rc::kBookCloning},
    {"minecraft:crafting_special_mapextending", &RecipeReader::custom, rc::kMapExtending},
    {"minecraft:crafting_special_firework_rocket", &RecipeReader::custom, rc::kFireworkRocket},
    {"minecraft:crafting_special_firework_star", &RecipeReader::custom, rc::kFireworkStar},
    {"minecraft:crafting_special_firework_star_fade", &RecipeReader::custom, rc::kFireworkStarFade},
    {"minecraft:crafting_special_bannerduplicate", &RecipeReader::custom, rc::kBannerDuplicate},
    {"minecraft:crafting_special_shielddecoration", &RecipeReader::custom, rc::kShieldDecoration},
    {"minecraft:crafting_special_repairitem", &RecipeReader::custom, rc::kRepairItem},
    {"minecraft:smelting", &RecipeReader::cooked, rc::kSmelting},
    {"minecraft:blasting", &RecipeReader::cooked, rc::kBlasting},
    {"minecraft:smoking", &RecipeReader::cooked, rc::kSmoking},
    {"minecraft:campfire_cooking", &RecipeReader::cooked, rc::kCampfire},
    {"minecraft:stonecutting", &RecipeReader::cut},
    {"minecraft:smithing_transform", &RecipeReader::forged, rc::kSmithTransform},
    {"minecraft:brewing", &RecipeReader::brewed},
    {"minecraft:smithing_trim", &RecipeReader::forged, rc::kSmithTrim},
};

// ---------------------------------------------------------------------------- all of them

// It is no mistake, but something that this server lacks: the recipe is not there, and the log says so - and that the jar's of
// that name, which it was to take the place of, is not there either.
bool RecipeReader::leave_out(const Element& e, std::string_view why) {
    const Recipes& jar = Recipes::the_jars();
    const bool instead = item::recipe_names(jar).find(jar, e.id) != item::kNoRecipe;
    if (++left_out_ <= kMostNamed)
        LOG_WARN("The recipe %s of the data pack %s is left out: %s%s", std::string(e.id).c_str(),
                 r_.files.pack_of(e.file).id.c_str(), std::string(why).c_str(),
                 instead ? " (nor is there the game's own of that name, which it takes the place of)" : "");
    return true;
}

bool RecipeReader::add(const Element& e, std::string& why) {
    listed_.clear();
    not_here_.clear();
    Record in(r_, e, why);
    const std::string type = in.id("type");
    if (!in.good()) return false;
    const Serializer* const how = std::ranges::find(kSerializers, type, &Serializer::name);
    if (how == std::end(kSerializers))
        return in.no("Unknown registry key in ResourceKey[minecraft:root / minecraft:recipe_serializer]: " + type);
    Draft d;
    if ((this->*how->read)(in, d, how->which) && in.good()) return enter(e, in, d);
    if (in.good() && !not_here_.empty()) return leave_out(e, not_here_);
    if (in.good()) return in.no("It cannot be read");
    return false;
}

// (An item that two ingredients of one recipe take is named by it once: item::RecipeIndex. The game's own are counted, and never
// one too many.)
bool RecipeReader::count_by_item(const Element& e, Record& in, std::span<const u16> ingredients, std::vector<u16>& by_item) {
    const Whole& w = *out_;
    ++count_;
    by_item.resize(world::item_count()), counted_.resize(world::item_count());
    for (const u16 ingredient : ingredients) {
        if (ingredient == rc::kNoIngredient) continue;
        for (u32 i = w.ingredients_at[ingredient]; i < w.ingredients_at[ingredient + 1u]; ++i) {
            const u16 item = w.ingredients[i];
            if (std::exchange(counted_[item], count_) == count_) continue;
            if (!e.own && by_item[item] >= kMostByItem)
                return in.no("More recipes name " + std::string(world::item_name(item)) + " than one item may be named by (" +
                             std::to_string(kMostByItem) + ")");
            ++by_item[item];
        }
    }
    return true;
}

bool RecipeReader::enter(const Element& e, Record& in, Draft& d) {
    Whole& w = *out_;
    if (w.recipes.size() >= Recipes::kMostRows || (!e.own && of_packs_ >= Recipes::kMostRows - rb::kCount))
        return in.no("There are more recipes than a world may have (65534, the game's own among them)");
    // RecipeManager.unpackRecipeInfo: a RecipeDisplayEntry for each display - its number, itself, the group, the category, and
    // what it takes to make it (placementInfo: of one that cannot be laid, because a tag it names holds nothing, that is a list
    // of none).
    Bytes behind;
    if (!d.special) {
        const bool impossible = std::ranges::any_of(d.asks, [](const Asked* a) { return a->items.empty(); });
        if (impossible && ++impossible_ <= kMostNamed)
            LOG_WARN("Recipe %s can't be placed due to empty ingredients and will be ignored", std::string(e.id).c_str());
        if (d.group.empty())
            put(behind, 0u);
        else
            put(behind, groups_.try_emplace(d.group, static_cast<u32>(groups_.size())).first->second + 1);
        put(behind, d.category);
        behind.push_back(1);
        put(behind, impossible ? 0u : static_cast<u32>(d.asks.size()));
        if (!impossible)
            for (const Asked* const a : d.asks) put(behind, a->set);
    }
    usize bytes = 0;
    for (const Bytes& shown : d.shown) {
        const usize its = 5 + shown.size() + behind.size();
        if (its > kMostOfADisplay) return in.no("It has more to show than a client can be told of");
        bytes += its;
    }
    // (The game's own are few, and what packs bring beside them never keeps one of them out.)
    if (!e.own && w.shown_bytes.size() + bytes > kMostShown)
        return in.no("There is more of all recipes than clients can be told of (8 MB)");
    if (!e.own && cuts_told_ + d.told > kMostTold)
        return in.no("There are more stonecutting recipes than a client can be told of");
    // What it costs to look it up by each item it takes (RecipeIndex), beside what is kept of itself.
    u64 listed = 0;
    const auto entries_of = [&](u16 ingredient) {
        if (ingredient != rc::kNoIngredient) listed += w.ingredients_at[ingredient + 1u] - w.ingredients_at[ingredient];
    };
    for (const u16 ing : d.crafting.ing) entries_of(ing);
    for (const u16 ing : {d.cooking.ingredient, d.stonecutting.ingredient, d.smithing.tmpl, d.smithing.base, d.smithing.addition,
                          d.brewing.input, d.brewing.reagent})
        entries_of(ing);
    if (!may_.step(4 * listed) || !may_.keep(2 * listed + sizeof(Draft) / 2 + e.id.size() + d.group.size() + bytes))
        return in.no("(more than is kept)");
    if (d.table == rb::kCrafting && !count_by_item(e, in, d.crafting.ing, crafted_with_)) return false;
    if (d.table == rb::kBrewing && !count_by_item(e, in, {&d.brewing.reagent, 1}, brewed_with_)) return false;

    const u16 number = static_cast<u16>(w.recipes.size());
    const u32 first = static_cast<u32>(w.shown.size());
    for (const Bytes& shown : d.shown) {
        const usize at = w.shown_bytes.size();
        put(w.shown_bytes, static_cast<u32>(w.shown.size()));  // RecipeDisplayId
        const usize head = w.shown_bytes.size() - at;
        put(w.shown_bytes, shown), put(w.shown_bytes, behind);
        w.shown.push_back({static_cast<u32>(at), static_cast<u16>(w.shown_bytes.size() - at), static_cast<u16>(head),
                           static_cast<u16>(shown.size()), number});
    }
    const auto row = [&](auto& rows, const auto& its) {
        rows.push_back(its);
        if (d.table < Recipes::kTables) w.number_of[d.table].push_back(number);
        return static_cast<u16>(rows.size() - 1);
    };
    u16 at = 0xFFFF;
    switch (d.table) {
        case rb::kCrafting: at = row(w.crafting_rows, d.crafting); break;
        case rb::kCooking: at = row(w.cooking_rows, d.cooking); break;
        case rb::kStonecutting: at = row(w.stonecutting_rows, d.stonecutting); break;
        case rb::kSmithing: at = row(w.smithing_rows, d.smithing); break;
        case rb::kBrewing: {  // (nobody asks for the row of one)
            const u16 before = static_cast<u16>(w.potion_tests.size());
            if (w.potion_tests.size() + d.tests.size() > Recipes::kMostRows)
                return in.no("There are more predicates of potions than recipes may have (65534)");
            for (u16* const test : {&d.brewing.input_test, &d.brewing.reagent_test})
                if (*test) *test = static_cast<u16>(*test + before);
            for (Recipes::Test& test : d.tests) w.potion_tests.push_back(std::move(test));
            row(w.brewing_rows, d.brewing);
            break;
        }
    }
    const std::string& name = w.ids.emplace_back(e.id);
    w.recipes.push_back({name.c_str(), d.table,
                         static_cast<u8>(d.special  ? rb::kSpecial
                                         : d.notify ? rb::kNotify
                                                    : 0),
                         static_cast<u16>(d.shown.size()), at, first});
    of_packs_ += !e.own;
    cuts_told_ += d.told;
    return true;
}

// ClientboundUpdateRecipesPacket: the property sets by their names - a list of items each -, and what a stonecutter cuts, the
// recipes that can be made at all, in their order (SelectableRecipe.SingleInputSet.noRecipeCodec).
void RecipeReader::tell() {
    const Whole& w = *out_;
    const item::RecipeIndex& index = *w.made_index;
    Bytes& out = out_->told_bytes;
    put(out, proto::ids::play::cb::kUpdateRecipes);
    const u32 items = static_cast<u32>(index.cook[0].size());
    const auto set = [&](std::string_view name, auto&& has) {
        put(out, name);
        u32 n = 0;
        for (u32 i = 0; i < items; ++i) n += has(i);
        put(out, n);
        for (u32 i = 0; i < items; ++i)
            if (has(i)) put(out, i);
    };
    const auto cooks = [&](std::string_view name, rc::Cooker cooker) {
        set(name, [&](u32 i) { return index.cook[cooker][i] != 0; });
    };
    const auto listed = [&](std::string_view name, const std::vector<u64>& of) {
        set(name, [&](u32 i) { return item::RecipeIndex::has(of, i); });
    };
    put(out, 9u);
    cooks("minecraft:blast_furnace_input", rc::kBlasting);
    listed("minecraft:brewing_input", index.brewing_inputs);
    listed("minecraft:brewing_reagent", index.brewing_reagents);
    cooks("minecraft:campfire_input", rc::kCampfire);
    cooks("minecraft:furnace_input", rc::kSmelting);
    listed("minecraft:smithing_addition", index.smithing[2]);
    listed("minecraft:smithing_base", index.smithing[1]);
    listed("minecraft:smithing_template", index.smithing[0]);
    cooks("minecraft:smoker_input", rc::kSmoking);
    u32 cuts = 0;
    for (const rc::Stonecutting& c : w.stonecutting_rows) cuts += !w.items_of(c.ingredient).empty();
    put(out, cuts);
    for (usize i = 0; i < w.stonecutting_rows.size(); ++i) {
        if (w.items_of(w.stonecutting_rows[i].ingredient).empty()) continue;
        // StonecutterRecipeDisplay(input, result, station): what it takes is a TagSlotDisplay of the ingredient there, and stands
        // here without what says so; the result follows, and the station - two numbers - is left away.
        const rb::Display& d = w.shown[w.recipes[w.number_of[rb::kStonecutting][i]].display];
        const u8* const from = w.shown_bytes.data() + d.at + d.shown_at;
        Bytes station;
        show_item(station, gi::kStonecutter);
        out.insert(out.end(), from + 2, from + d.shown_size - station.size());
    }
}

std::shared_ptr<const Recipes> RecipeReader::whole() {
    if (left_out_ > kMostNamed)
        LOG_WARN("...and %u recipes more of data packs are left out for the like", left_out_ - kMostNamed);
    if (impossible_ > kMostNamed) LOG_WARN("...and %u recipes more can't be placed", impossible_ - kMostNamed);
    Whole& w = *out_;
    w.close();
    w.made_index = std::make_unique<const item::RecipeIndex>(w);
    w.made_names = std::make_unique<const item::RecipeNames>(w);
    w.index = w.made_index.get(), w.names = w.made_names.get();
    tell();
    w.told = w.told_bytes;
    // By which place the generated tables know each - an advancement's reward, a criterion.
    const Recipes& jar = Recipes::the_jars();
    const item::RecipeNames& names = item::recipe_names(jar);
    w.places_of_jar.assign(jar.all.size(), 0xFFFF);
    w.places_in_jar.assign(w.recipes.size(), 0xFFFF);
    for (u32 n = 0; n < w.recipes.size(); ++n) {
        const u32 place = names.find(jar, w.recipes[n].id);
        if (place == item::kNoRecipe) continue;
        w.places_of_jar[place] = static_cast<u16>(n);
        w.places_in_jar[n] = static_cast<u16>(place);
    }
    w.of_the_jar = w.places_of_jar, w.in_the_jar = w.places_in_jar;
    return out_;
}

}  // namespace

void read_recipes(const Reading& r, Library& out) {
    if (!r.wants("recipe")) return;  // the program's own hold
    RecipeReader reader(r);
    r.each("recipe", [&](const Element& e, std::string& why) { return reader.add(e, why); });
    if (r.files.may().over()) return;
    std::shared_ptr<const Recipes> made = reader.whole();
    LOG_INFO("Loaded %zu recipes, %u of them of data packs", made->all.size(), reader.of_packs());
    // (What says what the last ones said is handed on: nobody's book is numbered anew, and no client is told.)
    const bool same = r.last && r.last->recipes && item::same_recipes(*r.last->recipes, *made);
    out.recipes = same ? r.last->recipes : std::move(made);
}

}  // namespace server::packs
