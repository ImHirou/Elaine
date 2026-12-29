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
// tools/mcgen/gen_recipe_book.py's, or of a world whose packs say something of recipes server/packs/read/recipes.cpp's.
#include "server/records/recipe_book.hpp"

#include <algorithm>
#include <utility>
#include <vector>

#include "base/log.hpp"
#include "item/codec.hpp"
#include "item/recipe_tables.hpp"
#include "nbt/nbt.hpp"
#include "nbt/snbt.hpp"
#include "proto/frame.hpp"
#include "server/game.hpp"
#include "server/records/criteria.hpp"
#include "world/older.hpp"

namespace server {

using namespace proto;
namespace rb = proto::gen::recipe_book;

// ---------------------------------------------------------------------------- the recipes by their numbers

static_assert(kNoRecipe == item::Recipes::kMostRows + 1 && static_cast<RecipeNumber>(item::kNoRecipe) == kNoRecipe);

RecipeNumber recipe_number(item::RecipeTable table, u32 row) {
    const std::span<const u16> of = item::recipes().numbers[static_cast<u32>(table)];
    return row < of.size() ? of[row] : kNoRecipe;
}

u32 recipe_count() { return static_cast<u32>(item::recipes().all.size()); }
std::string_view recipe_id(RecipeNumber recipe) { return item::recipes().all[recipe].id; }

RecipeNumber recipe_of_the_jar(u32 place) {
    const item::Recipes& t = item::recipes();
    if (place >= rb::kCount) return kNoRecipe;
    return LIKELY(t.of_the_jar.empty()) ? static_cast<RecipeNumber>(place) : t.of_the_jar[place];
}
RecipeNumber place_in_the_jar(RecipeNumber recipe) {
    const std::span<const u16> places = item::recipes().in_the_jar;
    if (LIKELY(places.empty())) return recipe < rb::kCount ? recipe : kNoRecipe;
    return recipe < places.size() ? places[recipe] : kNoRecipe;
}

RecipeNumber find_recipe(std::string_view id) {
    const item::Recipes& t = item::recipes();
    return static_cast<RecipeNumber>(item::recipe_names(t).find(t, id));
}

bool recipe_special(RecipeNumber recipe) { return (item::recipes().all[recipe].flags & rb::kSpecial) != 0; }

RecipeNumber recipe_of_display(u32 display) {
    const std::span<const rb::Display> all = item::recipes().displays;
    return display < all.size() ? RecipeNumber{all[display].recipe} : kNoRecipe;
}

namespace {

// What a packet says of a recipe that comes into a book, in bytes (its displays lie one behind the other, each with a flag).
u32 bytes_of(const item::Recipes& t, RecipeNumber recipe) {
    const rb::Recipe& r = t.all[recipe];
    if (r.displays == 0) return 0;
    const rb::Display& last = t.displays[r.display + r.displays - 1];
    return last.at + last.size - t.displays[r.display].at + r.displays;
}

// The bytes of a display's RecipeDisplayEntry, and of its RecipeDisplay alone.
std::span<const u8> entry_of(const item::Recipes& t, u32 display) {
    const rb::Display& d = t.displays[display];
    return t.display_bytes.subspan(d.at, d.size);
}
std::span<const u8> display_bytes(u32 display) {
    const item::Recipes& t = item::recipes();
    const rb::Display& d = t.displays[display];
    return t.display_bytes.subspan(d.at + d.shown_at, d.shown_size);
}

constexpr u8 kBookVersion = 2, kBookOfBits = 1;
constexpr usize kKeyBytes = 8;

}  // namespace

std::span<const RecipeNumber> learnable_recipes() { return item::recipe_names(item::recipes()).learnable; }

// ---------------------------------------------------------------------------- whose numbers a book has

using item::tables_of;

Renumbering::Renumbering(std::shared_ptr<const item::Recipes> of, std::shared_ptr<const item::Recipes> by)
    : from(std::move(of)), to(std::move(by)) {
    const item::RecipeNames& was = item::recipe_names(tables_of(from));
    const item::RecipeNames& is = item::recipe_names(tables_of(to));
    number.reserve(was.keys.size());
    for (const u64 key : was.keys) number.push_back(static_cast<RecipeNumber>(is.find(key)));
}

u32 Renumbering::row(item::RecipeTable table, u32 old) const {
    const std::span<const u16> was = tables_of(from).numbers[static_cast<u32>(table)];
    if (old >= was.size()) return item::kNoRecipe;
    const RecipeNumber now = number[was[old]];
    if (now == kNoRecipe) return item::kNoRecipe;
    const rb::Recipe& r = tables_of(to).all[now];
    return r.table == static_cast<u32>(table) ? r.row : item::kNoRecipe;  // (a pack may make another kind of it)
}

u16 Renumbering::last_cooked(u16 last) const {
    const u32 now = last ? row(item::RecipeTable::kCooking, last - 1u) : item::kNoRecipe;
    return now == item::kNoRecipe ? 0 : static_cast<u16>(now + 1);
}
u16 Renumbering::last_brewed(u16 last) const {
    const std::vector<u16>& was = item::recipe_index(tables_of(from)).brewing_numbers;
    const std::vector<u16>& is = item::recipe_index(tables_of(to)).brewing_numbers;
    if (last == 0 || last > was.size()) return 0;
    const auto at = std::ranges::lower_bound(is, number[was[last - 1u]]);
    return at != is.end() && *at == number[was[last - 1u]] ? static_cast<u16>(at - is.begin() + 1) : 0;
}

const item::Recipes& RecipeBook::mine() const { return tables_of(of_); }

void RecipeBook::enter(u64 key, bool highlighted) {
    const u32 n = item::recipe_names(mine()).find(key);
    if (n == item::kNoRecipe) {
        gone_.push_back({key, highlighted});
        return;
    }
    known_.put(static_cast<RecipeNumber>(n));
    if (highlighted) highlight_.put(static_cast<RecipeNumber>(n));
}

void RecipeBook::follow(const Renumbering& to) {
    if (LIKELY(of_ == to.to)) return;
    DCHECK(of_ == to.from);
    const item::RecipeNames& was = item::recipe_names(mine());
    const RecipeSet known = std::exchange(known_, {}), highlight = std::exchange(highlight_, {});
    const std::vector<Gone> gone = std::exchange(gone_, {});
    of_ = to.to;
    for (RecipeNumber& n : owed_) n = to.number[n];
    std::erase(owed_, kNoRecipe);
    for (const Gone& g : gone) enter(g.key, g.highlighted);
    known.each([&](RecipeNumber old) {
        const RecipeNumber now = to.number[old];
        if (now == kNoRecipe) {
            gone_.push_back({was.keys[old], highlight.has(old)});
            return;
        }
        known_.put(now);
        if (highlight.has(old)) highlight_.put(now);
    });
}

u32 RecipeBook::display_of_client(u32 display) const {
    const item::Recipes& theirs = tables_of(client_of_);
    if (display >= theirs.displays.size()) return kNoDisplay;
    if (LIKELY(!client_waits())) return display;
    const u32 was = theirs.displays[display].recipe, which = display - theirs.all[was].display;
    const u32 now = item::recipe_names(mine()).find(item::recipe_names(theirs).keys[was]);
    if (now == item::kNoRecipe || which >= mine().all[now].displays) return kNoDisplay;
    return mine().all[now].display + which;
}

// ---------------------------------------------------------------------------- on disk

// The version, the settings, how many recipes it knows and how many of them are highlighted, then the key of each: those that are
// highlighted first. Of a player that knows none and has set nothing: nothing.
void RecipeBook::save(base::ByteBuf& out) const {
    if (settings_ == 0 && known_.none() && gone_.empty()) return;
    const item::RecipeNames& names = item::recipe_names(mine());
    u32 known = static_cast<u32>(gone_.size()), highlighted = 0;
    known_.each([&](RecipeNumber) { ++known; });
    highlight_.each([&](RecipeNumber) { ++highlighted; });
    for (const Gone& g : gone_) highlighted += g.highlighted;
    u8* p = out.reserve(2 + 8 + known * kKeyBytes);
    p = put_be32(put_be32(put_u8(put_u8(p, kBookVersion), settings_), known), highlighted);
    for (const bool first : {true, false}) {
        known_.each([&](RecipeNumber n) {
            if (highlight_.has(n) == first) p = put_be64(p, names.keys[n]);
        });
        for (const Gone& g : gone_)
            if (g.highlighted == first) p = put_be64(p, g.key);
    }
    out.commit(p);
}

bool RecipeBook::load(std::span<const u8> bytes) {
    known_ = {}, highlight_ = {}, gone_ = {}, settings_ = 0;
    if (bytes.empty()) return true;
    Reader r(bytes);
    const u8 version = r.u8v();
    RecipeBook got;
    got.of_ = of_, got.client_of_ = client_of_;
    got.settings_ = r.u8v();
    if (version == kBookOfBits) {
        // Until 2026-12-27 a bit for each of the jar's recipes, known and highlighted, behind how many the jar had: 26.3's.
        const item::RecipeNames& jar = item::recipe_names(item::Recipes::the_jars());
        const std::vector<u16> then = world::older::recipes_26_3(jar.keys);
        const usize words = (then.size() + 63) / 64;
        if (then.empty() || r.be16() != then.size() || r.remaining() != 2 * words * sizeof(u64)) return false;
        std::vector<u64> known(words), highlighted(words);
        for (u64& word : known) word = r.be64();
        for (u64& word : highlighted) word = r.be64();
        for (u32 n = 0; n < words * 64; ++n) {
            const bool bright = highlighted[n / 64] >> n % 64 & 1;
            if (!(known[n / 64] >> n % 64 & 1)) {
                if (bright) return false;
                continue;
            }
            if (n >= then.size()) return false;
            got.enter(jar.keys[then[n]], bright);
        }
    } else if (version == kBookVersion) {
        const u32 known = r.be32(), highlighted = r.be32();
        if (!r.ok || highlighted > known || r.remaining() != u64{known} * kKeyBytes) return false;
        for (u32 i = 0; i < known; ++i) got.enter(r.be64(), i < highlighted);
    } else {
        return false;
    }
    if (!r.done()) return false;
    // loadUntrusted: "Tried to load unrecognized recipe: {} removed now."
    if (!got.gone_.empty()) LOG_WARN("%zu recipes that a player knew are no longer any: they are left out", got.gone_.size());
    got.gone_.clear();
    *this = std::move(got);
    return true;
}

// ---------------------------------------------------------------------------- the packets that say much

namespace {

void add_entries(const item::Recipes& t, std::vector<cb::RecipeBookAdd::Entry>& entries, RecipeNumber recipe, u8 flags) {
    const rb::Recipe& r = t.all[recipe];
    for (u32 d = 0; d < r.displays; ++d) entries.push_back({entry_of(t, r.display + d), flags});
}
void add_displays(const item::Recipes& t, std::vector<u32>& displays, RecipeNumber recipe) {
    const rb::Recipe& r = t.all[recipe];
    for (u32 d = 0; d < r.displays; ++d) displays.push_back(r.display + d);
}
// addRecipes: as new, with a toast where the recipe asks for one.
u8 flags_of_new(const item::Recipes& t, RecipeNumber recipe) {
    return cb::RecipeBookAdd::kHighlight | (t.all[recipe].flags & rb::kNotify ? cb::RecipeBookAdd::kNotification : 0);
}

// What one packet has of a book at the most. (A frame has two megabytes, and the packs of a world may bring more recipes than
// that: the jar's come to 97 KB.) The rest follows in others: what an `add` says comes to what is there, and only the first takes
// the place of it.
constexpr usize kMostOfAPacket = 1u << 20;
template <class F>
void in_packets(std::span<const cb::RecipeBookAdd::Entry> entries, bool replace, F&& f) {
    for (usize first = 0;;) {
        usize end = first, bytes = 0;
        while (end < entries.size() && (end == first || bytes + entries[end].display.size() + 1 <= kMostOfAPacket))
            bytes += entries[end++].display.size() + 1;
        f(cb::RecipeBookAdd{entries.subspan(first, end - first), replace});
        if ((first = end) == entries.size()) return;
        replace = false;
    }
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
    for (const RecipeSet* set : {&recipes, &as_new}) {
        for (const u64 word : set->words()) hash = (hash ^ word) * 0x9E3779B97F4A7C15ull, hash ^= hash >> 32;
        hash ^= set->words().size();
    }
    ++clock_;
    Kept* kept = nullptr;
    for (Kept& k : kept_)
        if (k.hash == hash && k.what == what && k.threshold == threshold && k.recipes == recipes && k.as_new == as_new) kept = &k;
    if (kept) kept->wanted = clock_;
    if (kept && kept->frame.len != 0) return out.append(kept->frame.data, kept->frame.len);

    const item::Recipes& t = item::recipes();
    const bool first = !kept;
    if (first) {
        if (kept_.size() < kMost) {
            kept = &kept_.emplace_back();
        } else {
            kept = &*std::ranges::min_element(kept_, {}, &Kept::wanted);
            kept->frame.clear();
        }
        kept->what = what, kept->threshold = threshold, kept->hash = hash;
        kept->recipes = recipes, kept->as_new = as_new;
        kept->wanted = clock_;
    }
    // A packet for whoever wants it now - stored, of a long one that nobody has wanted before -, and into what is kept.
    bool all = true;
    const auto say = [&](const auto& packet) {
        lay_body(body_, packet);
        const std::span<const u8> body{body_.data, body_.len};
        if (first && (body.size() > kLong || !all)) {
            all = false;
            return frame_raw_stored(out, threshold, body);
        }
        const u32 from = kept->frame.len;
        [[maybe_unused]] const bool framed = frame_raw(kept->frame, threshold, body);
        DCHECK(framed);  // (kMostOfAPacket; and so many displays as there may be are less in numbers)
        out.append(kept->frame.data + from, kept->frame.len - from);
    };
    if (what == What::kLess) {
        std::vector<u32> displays;
        recipes.each([&](RecipeNumber recipe) { add_displays(t, displays, recipe); });
        say(cb::RecipeBookRemove{displays});
    } else {
        std::vector<cb::RecipeBookAdd::Entry> entries;
        recipes.each([&](RecipeNumber recipe) {
            const u8 flags = what == What::kMore  ? flags_of_new(t, recipe)
                             : as_new.has(recipe) ? cb::RecipeBookAdd::kHighlight
                                                  : 0;
            add_entries(t, entries, recipe, flags);
        });
        in_packets(entries, what == What::kAll, say);
    }
    if (all)
        ++deflated;
    else
        kept->frame.clear();
}

// ---------------------------------------------------------------------------- known, and no longer

// ServerRecipeBook.addRecipes: those it does not know yet, and that can be learnt, it knows and shows as new. What comes of one -
// CriteriaTriggers.RECIPE_UNLOCKED, which may award, and so come here again - is done before its client is told of any. How many
// displays came into its book (not: how many recipes).
i32 Game::award_recipes(u32 pi, std::span<const RecipeNumber> recipes) {
    if (UNLIKELY(!has_.recipe_book)) return 0;  // (nobody learns any, so nobody knows one: reset_recipes, on_place_recipe)
    std::vector<RecipeNumber> added;            // (none for whoever knows them: whatever is crafted asks)
    const item::Recipes& t = item::recipes();
    for (const RecipeNumber recipe : recipes) {
        if (recipe >= t.all.size() || players_[pi].records.recipes.knows(recipe) || recipe_special(recipe)) continue;
        players_[pi].records.recipes.add(recipe);
        if (t.all[recipe].displays != 0) added.push_back(recipe);
        Criteria::recipe_unlocked(*this, pi, recipe);
    }
    if (LIKELY(added.empty())) return 0;
    u32 displays = 0;
    for (const RecipeNumber recipe : added) displays += t.all[recipe].displays;
    // Whoever waits to be told that the recipes are others is told of these behind that: a pack that teaches everybody as it
    // is loaded tells nobody out of turn (Packs::tell_some).
    if (RecipeBook& book = players_[pi].records.recipes; UNLIKELY(book.client_waits()))
        book.owe(added);
    else
        tell_learnt(pi, added);
    return static_cast<i32>(displays);
}

// ClientboundRecipeBookAddPacket: as new, and with a toast where the recipe asks for one.
void Game::tell_learnt(u32 pi, std::span<const RecipeNumber> learnt) {
    const item::Recipes& t = item::recipes();
    // (A long one goes by its set, in the order of the numbers: what is given in another order is written as it was given.)
    RecipeSet set;
    usize bytes = 0;
    for (const RecipeNumber recipe : learnt) {
        set.put(recipe);
        bytes += bytes_of(t, recipe);
    }
    if (bytes >= BookFrames::kWorth && std::ranges::is_sorted(learnt))
        return book_frames_.write(out(pi), players_[pi].threshold, BookFrames::What::kMore, set);
    std::vector<cb::RecipeBookAdd::Entry> entries;
    for (const RecipeNumber recipe : learnt) add_entries(t, entries, recipe, flags_of_new(t, recipe));
    in_packets(entries, false, [&](const cb::RecipeBookAdd& packet) { send(pi, packet); });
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
        add_displays(item::recipes(), removed, recipe);
    }
    if (removed.empty()) return 0;
    if (UNLIKELY(book.client_waits())) {  // (its book comes without these)
        book.forgive(set);
        return static_cast<i32>(removed.size());
    }
    if (removed.size() * 2 >= BookFrames::kWorth && std::ranges::is_sorted(removed))
        book_frames_.write(out(pi), players_[pi].threshold, BookFrames::What::kLess, set);
    else
        send(pi, cb::RecipeBookRemove{removed});
    return static_cast<i32>(removed.size());
}

// ServerRecipeBook.sendInitialRecipeBook: how its books were left, and all it knows, in the place of whatever the client has.
// What it has learnt since the recipes are others comes behind that, as it would have if it had been told at once.
void Game::send_recipe_book(u32 pi) {
    RecipeBook& book = players_[pi].records.recipes;
    const item::Recipes& t = item::recipes();
    DCHECK(book.of() == library_->recipes);
    const std::vector<RecipeNumber> owed = book.client_told();
    RecipeSet known = book.known(), as_new = book.highlights();
    for (const RecipeNumber recipe : owed) known.drop(recipe), as_new.drop(recipe);
    send(pi, cb::RecipeBookSettings{book.settings()});
    usize bytes = 0;
    known.each([&](RecipeNumber recipe) { bytes += bytes_of(t, recipe); });
    if (bytes >= BookFrames::kWorth) {
        book_frames_.write(out(pi), players_[pi].threshold, BookFrames::What::kAll, known, as_new);
    } else {
        std::vector<cb::RecipeBookAdd::Entry> entries;
        known.each([&](RecipeNumber recipe) {
            add_entries(t, entries, recipe, as_new.has(recipe) ? cb::RecipeBookAdd::kHighlight : 0);
        });
        send(pi, cb::RecipeBookAdd{entries, true});
    }
    if (UNLIKELY(!owed.empty())) tell_learnt(pi, owed);
}

// ---------------------------------------------------------------------------- the recipes are others

void Game::follow_recipes(const std::shared_ptr<const item::Recipes>& was) {
    if (LIKELY(library_->recipes == was)) return;
    frame_recipes();
    book_frames_.forget();
    const Renumbering to(was, library_->recipes);
    for (Player& p : players_) {
        p.records.recipes.follow(to);
        p.menu.follow_recipes(to);
    }
    // What cooks and brews has the recipe that it found last.
    for (Furnace& f : furnaces_) f.last_recipe = to.last_cooked(f.last_recipe);
    for (const u32 id : tickers_) {
        if (id == kNone) continue;
        Chest& c = chests_[id];
        c.last_recipe = c.ticker == Chest::kBrewingTicker ? to.last_brewed(c.last_recipe) : to.last_cooked(c.last_recipe);
        c.brewable.reset();
    }
}
void Game::follow_recipes(Player& p) {
    const Renumbering to(p.records.recipes.of(), library_->recipes);
    p.records.recipes.follow(to);
    p.menu.follow_recipes(to);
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
    // (A click that was on its way as its client was told of a `/reload` may mean another recipe than it says, as in vanilla:
    // only what it knows is laid.)
    const u32 display = p.records.recipes.display_of_client(c.recipe);
    const RecipeNumber recipe = recipe_of_display(display);
    if (recipe == kNoRecipe || !p.records.recipes.knows(recipe) || !p.menu.has_book()) return;
    // (More of them than a client may have done: nothing is, and it is shown its menu. - Menu::kPlacing)
    if (!count_copy(p, 0)) return owe_menu(pi);
    const rb::Recipe& r = item::recipes().all[recipe];
    const bool ghost = p.menu.place_recipe(static_cast<item::RecipeTable>(r.table), r.row, c.use_max_items, menu_ctx(pi));
    apply_effects(pi);
    if (p.menu.kind() == Menu::Kind::kFurnace) {  // (as on_container_click)
        world_.mark_dirty(p.open_pos.x, p.open_pos.z);
        container_changed(p.open_pos);
    }
    touch_inventory(pi);  // (what lies where now its client is told with the next broadcastChanges)
    if (ghost) send(pi, cb::PlaceGhostRecipe{p.menu.container_id(), display_bytes(display)});
}

// handleRecipeBookSeenRecipePacket: it has looked at one that was shown as new.
void Game::on_recipe_seen(u32 pi, const sb::RecipeBookSeenRecipe& c) {
    RecipeBook& book = players_[pi].records.recipes;
    if (const RecipeNumber recipe = recipe_of_display(book.display_of_client(c.recipe)); recipe != kNoRecipe) book.seen(recipe);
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
