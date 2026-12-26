// SPDX-License-Identifier: GPL-3.0-or-later
// The recipe book (docs/conventions/records.md, "The recipe book"): what a player knows, what its client is told of that, and
// whatever makes somebody know a recipe.
//
// Vanilla's (26.3), read in the jar:
//   ServerRecipeBook (addRecipes, removeRecipes, sendInitialRecipeBook, removeHighlight), RecipeBookSettings
//   ServerPlayer.awardRecipes / resetRecipes / triggerRecipeCrafted, RecipeCraftingHolder (setRecipeUsed, awardUsedRecipes)
//   ServerGamePacketListenerImpl.handlePlaceRecipe / handleRecipeBookSeenRecipePacket / handleRecipeBookChangeSettingsPacket
//   KnowledgeBookItem.use
// What a recipe that is laid into a grid does to the menu is place_recipe.cpp's; the displays and their numbers are
// tools/mcgen/gen_recipe_book.py's.
#include "server/records/recipe_book.hpp"

#include <algorithm>
#include <array>
#include <vector>

#include "base/log.hpp"
#include "item/codec.hpp"
#include "nbt/nbt.hpp"
#include "nbt/snbt.hpp"
#include "proto/frame.hpp"
#include "server/game.hpp"
#include "server/records/criteria.hpp"

#include PROTO_GEN_RECIPE_BOOK_HPP

namespace server {

using namespace proto;
namespace rb = proto::gen::recipe_book;

// ---------------------------------------------------------------------------- the recipes by their numbers

RecipeNumber recipe_number(item::RecipeTable table, u32 row) {
    const auto of = [&](std::span<const unsigned short> numbers) {
        return row < numbers.size() ? RecipeNumber{numbers[row]} : kNoRecipe;
    };
    switch (table) {
        case item::RecipeTable::kCrafting: return of(rb::kCraftingNumbers);
        case item::RecipeTable::kCooking: return of(rb::kCookingNumbers);
        case item::RecipeTable::kStonecutting: return of(rb::kStonecuttingNumbers);
        case item::RecipeTable::kSmithing: return of(rb::kSmithingNumbers);
    }
    return kNoRecipe;
}
static_assert(rb::kCrafting == static_cast<u32>(item::RecipeTable::kCrafting) &&
              rb::kCooking == static_cast<u32>(item::RecipeTable::kCooking) &&
              rb::kStonecutting == static_cast<u32>(item::RecipeTable::kStonecutting) &&
              rb::kSmithing == static_cast<u32>(item::RecipeTable::kSmithing));

u32 recipe_count() { return rb::kCount; }
std::string_view recipe_id(RecipeNumber recipe) { return rb::kRecipes[recipe].id; }

RecipeNumber find_recipe(std::string_view id) {
    const rb::Recipe* at = std::lower_bound(std::begin(rb::kRecipes), std::end(rb::kRecipes), id,
                                            [](const rb::Recipe& r, std::string_view want) { return r.id < want; });
    return at != std::end(rb::kRecipes) && at->id == id ? static_cast<RecipeNumber>(at - rb::kRecipes) : kNoRecipe;
}

bool recipe_special(RecipeNumber recipe) { return (rb::kRecipes[recipe].flags & rb::kSpecial) != 0; }

RecipeNumber recipe_of_display(u32 display) {
    return display < rb::kDisplayCount ? RecipeNumber{rb::kDisplays[display].recipe} : kNoRecipe;
}

namespace {

constexpr u32 kLearnable = [] {
    u32 n = 0;
    for (const rb::Recipe& r : rb::kRecipes) n += !(r.flags & rb::kSpecial);
    return n;
}();
constexpr auto kLearnableRecipes = [] {
    std::array<RecipeNumber, kLearnable> all{};
    u32 n = 0;
    for (u32 i = 0; i < rb::kCount; ++i)
        if (!(rb::kRecipes[i].flags & rb::kSpecial)) all[n++] = static_cast<RecipeNumber>(i);
    return all;
}();

// What a packet says of a recipe that comes into a book, in bytes (its displays lie one behind the other, each with a flag).
u32 bytes_of(const rb::Recipe& r) {
    if (r.displays == 0) return 0;
    const rb::Display& last = rb::kDisplays[r.display + r.displays - 1];
    return last.at + last.size - rb::kDisplays[r.display].at + r.displays;
}

// The bytes of a display's RecipeDisplayEntry, and of its RecipeDisplay alone.
std::span<const u8> entry_of(u32 display) {
    const rb::Display& d = rb::kDisplays[display];
    return {rb::kBytes + d.at, d.size};
}
std::span<const u8> display_bytes(u32 display) {
    const rb::Display& d = rb::kDisplays[display];
    return {rb::kBytes + d.at + d.shown_at, d.shown_size};
}

constexpr u8 kBookVersion = 1;
constexpr u32 kKeptWords = (rb::kCount + 63) / 64;

}  // namespace

std::span<const RecipeNumber> learnable_recipes() { return kLearnableRecipes; }

// ---------------------------------------------------------------------------- on disk

// The version, the settings, how many recipes there are (the numbers are this data version's), then a bit a recipe: known,
// and highlighted. Of a player that has none and has set nothing: nothing.
void RecipeBook::save(base::ByteBuf& out) const {
    static_assert(rb::kCount <= RecipeSet::kWords * 64 && rb::kCount < kNoRecipe);
    if (settings_ == 0 && known_ == RecipeSet{}) return;
    u8* p = out.reserve(4 + 16 * kKeptWords);
    p = put_be16(put_u8(put_u8(p, kBookVersion), settings_), rb::kCount);
    for (const u64* set : {known_.words, highlight_.words})
        for (u32 w = 0; w < kKeptWords; ++w) p = put_be64(p, set[w]);
    out.commit(p);
}

bool RecipeBook::load(std::span<const u8> bytes) {
    *this = {};
    if (bytes.empty()) return true;
    Reader r(bytes);
    if (r.u8v() != kBookVersion) return false;
    const u8 settings = r.u8v();
    if (r.be16() != rb::kCount) return false;  // (another version's recipes: which is which nobody knows)
    RecipeBook got;
    got.settings_ = settings;
    for (u64* set : {got.known_.words, got.highlight_.words})
        for (u32 w = 0; w < kKeptWords; ++w) set[w] = r.be64();
    if (!r.done()) return false;
    if constexpr (rb::kCount % 64 != 0) {
        const u64 beyond = ~0ull << rb::kCount % 64;
        if ((got.known_.words[kKeptWords - 1] | got.highlight_.words[kKeptWords - 1]) & beyond) return false;
    }
    *this = got;
    return true;
}

// ---------------------------------------------------------------------------- the packets that say much

namespace {

void add_entries(std::vector<cb::RecipeBookAdd::Entry>& entries, RecipeNumber recipe, u8 flags) {
    const rb::Recipe& r = rb::kRecipes[recipe];
    for (u32 d = 0; d < r.displays; ++d) entries.push_back({entry_of(r.display + d), flags});
}
void add_displays(std::vector<u32>& displays, RecipeNumber recipe) {
    const rb::Recipe& r = rb::kRecipes[recipe];
    for (u32 d = 0; d < r.displays; ++d) displays.push_back(r.display + d);
}
// addRecipes: as new, with a toast where the recipe asks for one.
u8 flags_of_new(RecipeNumber recipe) {
    return cb::RecipeBookAdd::kHighlight | (rb::kRecipes[recipe].flags & rb::kNotify ? cb::RecipeBookAdd::kNotification : 0);
}

template <class P>
void lay_body(base::ByteBuf& body, const P& packet) {
    body.clear();
    u8* const p = body.reserve(kVarIntMaxBytes + packet.bound());
    body.commit(packet.encode(put_varint(p, P::kId)));
}

}  // namespace

void BookFrames::write(base::ByteBuf& out, i32 threshold, What what, const RecipeSet& recipes, const RecipeSet& as_new) {
    u64 hash = static_cast<u64>(what) + 1;
    for (const RecipeSet* set : {&recipes, &as_new})
        for (const u64 word : set->words) hash = (hash ^ word) * 0x9E3779B97F4A7C15ull, hash ^= hash >> 32;
    ++clock_;
    Kept* kept = nullptr;
    for (Kept& k : kept_)
        if (k.hash == hash && k.what == what && k.threshold == threshold && k.recipes == recipes && k.as_new == as_new) kept = &k;
    if (kept) kept->wanted = clock_;
    if (kept && kept->frame.len != 0) return out.append(kept->frame.data, kept->frame.len);

    if (what == What::kLess) {
        std::vector<u32> displays;
        recipes.each([&](RecipeNumber recipe) { add_displays(displays, recipe); });
        lay_body(body_, cb::RecipeBookRemove{displays});
    } else {
        std::vector<cb::RecipeBookAdd::Entry> entries;
        recipes.each([&](RecipeNumber recipe) {
            const u8 flags = what == What::kMore ? flags_of_new(recipe) : as_new.has(recipe) ? cb::RecipeBookAdd::kHighlight : 0;
            add_entries(entries, recipe, flags);
        });
        lay_body(body_, cb::RecipeBookAdd{entries, what == What::kAll});
    }
    const std::span<const u8> body{body_.data, body_.len};
    if (!kept) {
        if (kept_.size() < kMost) {
            kept = &kept_.emplace_back();
        } else {
            kept = &*std::ranges::min_element(kept_, {}, &Kept::wanted);
            kept->frame.clear();
        }
        kept->what = what, kept->threshold = threshold, kept->hash = hash;
        kept->recipes = recipes, kept->as_new = as_new;
        kept->wanted = clock_;
        if (body.size() > kLong) return frame_raw_stored(out, threshold, body);
    }
    ++deflated;
    [[maybe_unused]] const bool framed = frame_raw(kept->frame, threshold, body);
    DCHECK(framed);  // (all there is comes to 97 KB)
    out.append(kept->frame.data, kept->frame.len);
}

// ---------------------------------------------------------------------------- known, and no longer

// ServerRecipeBook.addRecipes: those it does not know yet, and that can be learnt, it knows and shows as new. What comes of one -
// CriteriaTriggers.RECIPE_UNLOCKED, which may award, and so come here again - is done before its client is told of any. How many
// displays came into its book (not: how many recipes).
i32 Game::award_recipes(u32 pi, std::span<const RecipeNumber> recipes) {
    if (UNLIKELY(!has_.recipe_book)) return 0;  // (nobody learns any, so nobody knows one: reset_recipes, on_place_recipe)
    std::vector<RecipeNumber> added;            // (none for whoever knows them: whatever is crafted asks)
    for (const RecipeNumber recipe : recipes) {
        if (recipe >= rb::kCount || players_[pi].records.recipes.knows(recipe) || recipe_special(recipe)) continue;
        players_[pi].records.recipes.add(recipe);
        if (rb::kRecipes[recipe].displays != 0) added.push_back(recipe);
        Criteria::recipe_unlocked(*this, pi, recipe);
    }
    if (LIKELY(added.empty())) return 0;
    // (A long one goes by its set, in the order of the numbers: what is given in another order is written as it was given.)
    RecipeSet set;
    usize bytes = 0;
    u32 displays = 0;
    for (const RecipeNumber recipe : added) {
        set.put(recipe);
        bytes += bytes_of(rb::kRecipes[recipe]);
        displays += rb::kRecipes[recipe].displays;
    }
    if (bytes >= BookFrames::kWorth && std::ranges::is_sorted(added)) {
        book_frames_.write(out(pi), players_[pi].threshold, BookFrames::What::kMore, set);
        return static_cast<i32>(displays);
    }
    std::vector<cb::RecipeBookAdd::Entry> entries;
    entries.reserve(displays);
    for (const RecipeNumber recipe : added) add_entries(entries, recipe, flags_of_new(recipe));
    send(pi, cb::RecipeBookAdd{entries, false});
    return static_cast<i32>(displays);
}

// ServerRecipeBook.removeRecipes: how many displays went out of its book.
i32 Game::reset_recipes(u32 pi, std::span<const RecipeNumber> recipes) {
    RecipeBook& book = players_[pi].records.recipes;
    RecipeSet set;
    std::vector<u32> removed;
    for (const RecipeNumber recipe : recipes) {
        if (!book.knows(recipe)) continue;
        book.remove(recipe);
        set.put(recipe);
        add_displays(removed, recipe);
    }
    if (removed.empty()) return 0;
    if (removed.size() * 2 >= BookFrames::kWorth && std::ranges::is_sorted(removed))
        book_frames_.write(out(pi), players_[pi].threshold, BookFrames::What::kLess, set);
    else
        send(pi, cb::RecipeBookRemove{removed});
    return static_cast<i32>(removed.size());
}

// ServerRecipeBook.sendInitialRecipeBook: how its books were left, and all it knows, in the place of whatever the client has.
void Game::send_recipe_book(u32 pi) {
    const RecipeBook& book = players_[pi].records.recipes;
    send(pi, cb::RecipeBookSettings{book.settings()});
    usize bytes = 0;
    book.each_known([&](RecipeNumber recipe) { bytes += bytes_of(rb::kRecipes[recipe]); });
    if (bytes >= BookFrames::kWorth)
        return book_frames_.write(out(pi), players_[pi].threshold, BookFrames::What::kAll, book.known(), book.highlights());
    std::vector<cb::RecipeBookAdd::Entry> entries;
    book.each_known(
        [&](RecipeNumber recipe) { add_entries(entries, recipe, book.highlighted(recipe) ? cb::RecipeBookAdd::kHighlight : 0); });
    send(pi, cb::RecipeBookAdd{entries, true});
}

// ---------------------------------------------------------------------------- what is made by a recipe

// RecipeCraftingHolder.setRecipeUsed(player, recipe): "recipe.isSpecial() || !gameRules.get(LIMITED_CRAFTING) || contains(id)"
// - and of a server without recipe books everybody may make everything, or nobody could make anything (the log says so:
// put_game_rule).
bool Game::may_make(u32 pi, RecipeNumber recipe) const {
    return LIKELY(!limited_crafting_) || !has_.recipe_book || recipe_special(recipe) ||
           players_[pi].records.recipes.knows(recipe);
}
bool Game::menu_may_make(void* game, u32 pi, RecipeNumber recipe) { return static_cast<const Game*>(game)->may_make(pi, recipe); }

// RecipeCraftingHolder.awardUsedRecipes: of a crafting grid, a stonecutter, a smithing table.
void Game::recipe_used(u32 pi, RecipeNumber recipe, std::span<const ItemStack> items) {
    Criteria::recipe_crafted(*this, pi, recipe, items);  // ServerPlayer.triggerRecipeCrafted
    if (!recipe_special(recipe)) award_recipes(pi, {&recipe, 1});
}

// AbstractFurnaceBlockEntity.awardUsedRecipesAndPopExperience, of the furnace whose menu is open: something was taken out of it.
void Game::furnace_taken(u32 pi) {
    const u32 furnace = players_[pi].open_data[0];
    if (players_[pi].menu.kind() != Menu::Kind::kFurnace || furnace == kNone) return;
    std::vector<RecipeNumber> used;
    pop_furnace_experience(furnaces_[furnace], ents_.x[pi], ents_.y[pi], ents_.z[pi], &used);
    if (used.empty()) return;
    award_recipes(pi, used);
    for (const RecipeNumber recipe : used)
        Criteria::recipe_crafted(*this, pi, recipe, {furnaces_[furnace].items, Furnace::kSlots});
}

// ---------------------------------------------------------------------------- what a client says of its book

// handlePlaceRecipe: a click on a recipe in the book.
void Game::on_place_recipe(u32 pi, const sb::PlaceRecipe& c) {
    acted(pi);
    Player& p = players_[pi];
    if (p.spectator() || c.container_id != p.menu.container_id() || !menu_still_valid(pi)) return;
    const RecipeNumber recipe = recipe_of_display(c.recipe);
    if (recipe == kNoRecipe || !p.records.recipes.knows(recipe) || !p.menu.has_book()) return;
    // (More of them than a client may have done: nothing is, and it is shown its menu. - Menu::kPlacing)
    if (!count_copy(p, 0)) return owe_menu(pi);
    const rb::Recipe& r = rb::kRecipes[recipe];
    const bool ghost = p.menu.place_recipe(static_cast<item::RecipeTable>(r.table), r.row, c.use_max_items, menu_ctx(pi));
    apply_effects(pi);
    if (p.menu.kind() == Menu::Kind::kFurnace) {  // (as on_container_click)
        world_.mark_dirty(p.open_pos.x, p.open_pos.z);
        container_changed(p.open_pos);
    }
    touch_inventory(pi);  // (what lies where now its client is told with the next broadcastChanges)
    if (ghost) send(pi, cb::PlaceGhostRecipe{p.menu.container_id(), display_bytes(c.recipe)});
}

// handleRecipeBookSeenRecipePacket: it has looked at one that was shown as new.
void Game::on_recipe_seen(u32 pi, const sb::RecipeBookSeenRecipe& c) {
    if (const RecipeNumber recipe = recipe_of_display(c.recipe); recipe != kNoRecipe) players_[pi].records.recipes.seen(recipe);
}

// handleRecipeBookChangeSettingsPacket
void Game::on_recipe_book_settings(u32 pi, const sb::RecipeBookChangeSettings& c) {
    static_assert(sb::RecipeBookChangeSettings::kBooks == RecipeBook::kSmoker + 1);
    players_[pi].records.recipes.set(static_cast<RecipeBook::Type>(c.book), c.open, c.filtering);
}

// ---------------------------------------------------------------------------- the knowledge book

// KnowledgeBookItem.use: it is used up first, whatever it says ("itemStack.consume(1, player)"), and then its recipes are learnt
// - all of them, or none where one of them is none.
Game::Used Game::use_knowledge_book(u32 pi, const ItemStack& held, u32 hand) {
    if (UNLIKELY(!has_.recipe_book)) {  // it would teach nothing: it stays - its client has used it up, and is shown that
        send(pi, cb::SystemChat{kNoRecipeBook, true});
        owe_menu(pi);
        return Used::kFail;
    }
    std::vector<RecipeNumber> recipes;
    bool known = true;
    if (const item::Patches::Found named = item::effective(held, item::component::kRecipes);
        named.state == item::Patches::State::kSet) {
        nbt::Doc doc;  // Recipe.KEY_CODEC.listOf(): a list of ids, whole ones (item/codec.cpp, tag_component)
        if (doc.parse(named.value, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone && doc.root().collection()) {
            for (const nbt::Tag key : doc.root().elements()) {
                const RecipeNumber recipe = key.type == nbt::kString ? find_recipe(nbt::to_utf8(key.str())) : kNoRecipe;
                known &= recipe != kNoRecipe;
                if (!known) break;
                recipes.push_back(recipe);
            }
        }
    }
    const u32 item = held.item();
    consume(pi, hand);
    if (!known) LOG_DEBUG("%s: a knowledge book names a recipe there is not", players_[pi].name.c_str());
    if (!known || recipes.empty()) return Used::kFail;
    award_recipes(pi, recipes);
    award_stat(pi, stat::used(item));
    return Used::kSuccess;
}

}  // namespace server
