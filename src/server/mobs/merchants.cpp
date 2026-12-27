// SPDX-License-Identifier: GPL-3.0-or-later
// Who sells (26.3): AbstractVillager, and Merchant.openTradingScreen - what a villager and a wandering trader have in common.
// docs/conventions/trading.md says who calls what.
//
// What is another here than in vanilla: an offer may be a map, and where it leads is looked for by a worker
// (server/items/maps.cpp, server/commands/locate.cpp), as a chest's is. A trade set is drawn dry first, by a copy of its random
// sequence; if that comes to a map whose place is not known, nothing of it is kept, the place is looked for, and it is drawn
// anew. So a set comes whole, in one tick, and by the numbers vanilla draws it by - some ticks after it was asked for.
#include "server/mobs/merchants.hpp"

#include <algorithm>

#include "item/codec.hpp"
#include "item/container.hpp"
#include "server/game.hpp"
#include "server/items/loot_level.hpp"
#include "server/items/trade_stock.hpp"
#include "server/items/trades.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/mobs/pickup.hpp"
#include "server/records/criteria.hpp"
#include "server/save/tag_values.hpp"

#include PROTO_GEN_LOOT_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace entity_type = proto::gen::entity_type;
namespace ed = proto::gen::entity_data;
namespace snd = proto::gen::sound;

namespace {
constexpr u32 kNone = entity::kNone;
}

const MerchantClass* Game::merchant_class(u32 type) {
    static constexpr MerchantClass kMerchants[] = {
        // (server/mobs/mob_villager.cpp.) showProgressBar is AbstractVillager's, "return true". (There is no stopTrading of its
        // own: the prices it let the last one off for stay in its offers.)
        {entity_type::kVillager, true, true, snd::kEntityVillagerYes, snd::kEntityVillagerNo, &Game::villager_update_trades,
         &Game::villager_trades_updated, &Game::villager_rewards, &Game::villager_level, &Game::villager_xp},
        // (server/mobs/mob_wandering_trader.cpp)
        {entity_type::kWanderingTrader, false, false, snd::kEntityWanderingTraderYes, snd::kEntityWanderingTraderNo,
         &Game::trader_update_trades, nullptr, &Game::trader_rewards, nullptr, nullptr},
    };
    for (const MerchantClass& c : kMerchants)
        if (c.type == type) return &c;
    return nullptr;
}

// ---------------------------------------------------------------------------- offers

// AbstractVillager.getOffers: "if (offers == null) { offers = new MerchantOffers(); updateTrades(serverLevel); }".
item::Offers* Game::offers_of(u32 row) {
    const u32 slot = ents_.slot[row];
    Merchant* m = merchants_.find(slot);
    if (UNLIKELY(!m || !m->has_offers)) {
        merchants_.make(slot).has_offers = true;
        update_trades(row);
        m = merchants_.find(slot);
    } else if (UNLIKELY(!m->due.empty()) && !m->searching) {
        draw_due_offers(slot);  // (of one that was loaded so, or that had to wait: MapThrottle)
        m = merchants_.find(slot);
    }
    return &m->offers;
}

bool Game::offers_due(u32 row) const {
    const Merchant* m = merchants_.find(ents_.slot[row]);
    return m && !m->due.empty();
}

// Whose click waits for its offers, if it could be made now still: they are there, alive and beside it, look into nothing - whose
// client has a screen open clicks on nobody -, have the same in that hand - another thing is another click: a name tag, an egg -,
// and it was not long ago. (A search may have to wait for its turn, and begins with whoever asks next: MapThrottle.)
u32 Game::merchant_asker(u32 row) const {
    const Merchant* const m = merchants_.find(ents_.slot[row]);
    if (!m || !m->asker.stands(tick_)) return kNone;
    const u32 pi = ents_.resolve(m->asker.who);
    if (pi == kNone || pi >= players_.size() || players_[pi].dead || players_[pi].menu.kind() != Menu::Kind::kInventory ||
        !within_entity_reach(pi, row, 3.0))
        return kNone;
    const u32 in = m->asker.hand == 0 ? item::equip::kMainhand : item::equip::kOffhand;
    return item::same_item_same_components(equipment(pi, in), m->asker.held) ? pi : kNone;
}

// (What is there already is sold: only who has nothing yet lets one wait. And the first who clicked has it, as in vanilla, where
// it trades with that one by the time another clicks: mobInteract, "!isTrading()". So it is that one who talks to it, and in the
// click that has to wait: there the screen would be open, and there would be no second one.)
bool Game::offers_ready(u32 pi, u32 row, u32 hand, bool& talks) {
    const u32 slot = ents_.slot[row];
    Merchant& asked = merchants_.make(slot);
    asked.payer = ents_.handle(pi);
    const bool own = asked.asker.who == ents_.handle(pi), counted = asked.again || (own && asked.asker.stands(tick_));
    talks = false;
    if (own) asked.asker = {};  // (this click is in the place of that)
    const item::Offers* const offers = offers_of(row);
    // (What this one asked for came at once - and somebody waited for it, and trades by now.)
    if (const u32 with = trading_player(row); with != kNone && with != pi) return false;
    Merchant* const m = merchants_.find(slot);
    const bool ready = !offers->empty() || m->due.empty();
    if (!ready && merchant_asker(row) != kNone) return false;
    talks = hand == 0 && !counted;
    if (ready) return true;
    m->asker = {ents_.handle(pi), static_cast<u8>(hand),
                equipment(pi, hand == 0 ? item::equip::kMainhand : item::equip::kOffhand), tick_};
    return false;
}

void Game::update_trades(u32 row) {
    const MerchantClass* const c = merchant_class(ents_.type[row]);
    if (!c || !c->update_trades) return;
    const u32 slot = ents_.slot[row];
    Merchant& m = merchants_.make(slot);
    m.has_offers = true;
    const bool outer = !m.collecting;
    m.collecting = true;  // (its sets are drawn when it has named all of them: what is behind them comes once)
    (this->*c->update_trades)(row);
    if (!outer) return;
    if (Merchant* const now = merchants_.find(slot)) now->collecting = false;
    draw_due_offers(slot);
}

void Game::add_offers(u32 row, u32 set) {
    if (set >= trades::set_count()) return;
    const u32 slot = ents_.slot[row];
    Merchant& m = merchants_.make(slot);
    m.has_offers = true;
    m.due.push_back({static_cast<u8>(set), 0});
    if (!m.collecting) draw_due_offers(slot);
}

void Game::set_offers(u32 row, item::Offers offers) {
    drop_offers(row);
    Merchant& m = merchants_.make(ents_.slot[row]);
    m.has_offers = true;
    m.offers = std::move(offers);
}

void Game::drop_offers(u32 row) {
    Merchant* const m = merchants_.find(ents_.slot[row]);
    if (!m) return;
    if (m->searching) end_merchant_map(ents_.handle(row));
    // Who trades has the result of an offer before it that is none any more, and which offer that was is a number in a list.
    // (Vanilla goes on selling it - `activeOffer` is the offer itself -, whatever its merchant sells by now: here its screen has
    // nothing to take until somebody pays anew, or it is shown the others - show_offers.)
    if (const u32 pi = trading_player(row); pi != kNone && players_[pi].open_entity == ents_.handle(row)) {
        players_[pi].menu.forget_trade();
        dirty_[pi] |= kMenuDirty;
    }
    m->has_offers = m->searching = m->waits = false;
    m->offers.clear(), m->due.clear(), m->maps.clear();
    m->places.reset();
    m->asker = {};
    m->payer = 0;
}

// "for (offer : getOffers()) offer.updateDemand()", so many times, of those that are still to be drawn.
void Game::miss_due_offers(u32 row, i32 times) {
    if (Merchant* const m = merchants_.find(ents_.slot[row]))
        for (Merchant::Due& d : m->due) d.missed = java_add(d.missed, times);
}

// The sets that are due, one after the other, for as long as nothing has to be looked for.
void Game::draw_due_offers(u32 slot) {
    bool drew = false;
    for (;;) {
        const u32 row = ents_.by_slot(slot);
        Merchant* m = row == kNone ? nullptr : merchants_.find(slot);
        if (!m || m->searching) return;
        if (m->due.empty()) break;
        // Whose the maps are (MapThrottle: each is a search, and there for good): who trades, who asks, or nobody's.
        u32 by = trading_player(row);
        if (by == kNone && m->payer) by = ents_.resolve(m->payer);
        const bool player = by != kNone && by < players_.size();
        MapThrottle& made = player ? players_[by].maps_made : chest_maps_;
        if (m->waits && made.spent(tick_)) return;  // (the next who asks for its offers tries again)
        m->waits = false;
        const usize had = m->offers.size();
        const u32 missing = draw_offers(row, m->due.front().set);
        m = merchants_.find(slot);
        if (missing != kNone) {
            if (!made.take(tick_, player ? MapThrottle::kPlayer : MapThrottle::kWorld)) {
                m->waits = true;
                return;
            }
            m->searching = true;
            begin_merchant_map(ents_.handle(row), {floor_int(ents_.x[row]), floor_int(ents_.y[row]), floor_int(ents_.z[row])},
                               missing);
            return;
        }
        // (MerchantOffer.updateDemand, of one that nobody has bought of: its maxUses less, each time.)
        for (usize i = had; i < m->offers.size(); ++i)
            m->offers[i].demand = java_sub(m->offers[i].demand, java_mul(m->due.front().missed, m->offers[i].max_uses));
        m->due.erase(m->due.begin());
        drew = true;
    }
    if (!drew) return;
    const u32 row = ents_.by_slot(slot);
    Merchant& m = *merchants_.find(slot);
    m.maps.clear();
    m.payer = 0;
    if (const MerchantClass* const c = merchant_class(ents_.type[row]); c && c->trades_updated) (this->*c->trades_updated)(row);
    // Who clicked and had to wait: the same click, if it is one still. (What it did the first time - its arm - is not done
    // again.)
    const u32 now = ents_.by_slot(slot);
    Merchant* const with = now == kNone ? nullptr : merchants_.find(slot);
    if (!with || !with->asker.who) return;
    const u32 pi = merchant_asker(now), hand = with->asker.hand;
    with->asker = {};
    if (pi == kNone) return;
    with->again = true;
    interact_on(pi, now, hand, 0.0);
    if (Merchant* const still = merchants_.find(slot)) still->again = false;
}

// AbstractVillager.addOffersFromTradeSet, of a row of gen::trades::kSets. kNone: its offers are there; else the map (of
// gen::loot::kMaps) that has to be looked for first, and nothing was drawn. The set is the first that is due.
u32 Game::draw_offers(u32 row, u32 set) {
    if (const std::shared_ptr<const trades::Stock> stock = library_->trades; UNLIKELY(stock != nullptr)) {
        const u32 its = ents_.slot[row];
        Merchant& before = *merchants_.find(its);
        i64& seed = before.due.front().seed;
        if (seed == 0) seed = static_cast<i64>(random() | 1);
        std::shared_ptr<MerchantPlaces> places = before.places;
        if (places && !places->all.empty() && !places->all.back().done) places->all.pop_back();  // (none was begun: MapThrottle)
        item::Offers made;
        const bool there = Tables::sell(*this, row, *stock, set, seed, places, made);
        Merchant& m = *merchants_.find(its);  // (a predicate may have looked at what another of them carries)
        m.places = std::move(places);
        if (!there) return Merchant::kWritten;
        for (item::Offer& o : made) m.offers.push_back(std::move(o));
        return kNone;
    }
    struct Drawing {
        Game* game;
        const Merchant* merchant;
        worldgen::XoroshiroRandom random;
        bool leads;  // "if (!generateStructures) return null": a map leads nowhere, and nothing is looked for
        bool dry;
        u32 missing = kNone;
    };
    const u32 slot = ents_.slot[row];
    const std::string_view name = trades::set_name(set);
    static const ItemStack kNoTool;
    // The world's sequence of the set's name (LootContext.Builder.create(randomSequence)), held from the first look to the last.
    Shared::Held held(shared_);
    const auto draw = [&](Drawing& run, item::Offers& out) {
        loot::Context ctx{world::kAir,
                          &kNoTool,
                          false,
                          &run,
                          [](void*, i32) { return world::kAir; },
                          [](void* user) { return static_cast<Drawing*>(user)->random.next_float(); },
                          [](void* user, u32 bound) {
                              return static_cast<u32>(static_cast<Drawing*>(user)->random.next_int(static_cast<i32>(bound)));
                          }};
        ctx.next_bool = [](void* user) { return static_cast<Drawing*>(user)->random.next_boolean(); };
        ctx.biome = biome_at(floor_int(ents_.x[row]), floor_int(ents_.y[row]), floor_int(ents_.z[row]));
        ctx.make_map = [](void* user, u32 map, const ItemStack& stack) {
            Drawing& r = *static_cast<Drawing*>(user);
            if (!r.leads || r.missing != kNone) return stack;
            for (const Merchant::Found& f : r.merchant->maps) {
                if (f.map != map) continue;
                if (!f.found) return stack;
                if (!r.dry) return r.game->found_map(stack, map, f.at, f.watery);
                // (A dry run only has to know that it is one: a number, and no map is made.)
                const u8 number = 0;
                item::PatchBuilder patch(stack.patch());
                patch.set(item::component::kMapId, {&number, 1});
                item::PatchId id = 0;
                return patch.build(id) == item::Verdict::kOk ? ItemStack(stack.item(), stack.count(), id) : stack;
            }
            r.missing = map;
            return stack;
        };
        const entity::Cold* const c = ents_.cold(row);
        const u8 kind = ents_.type[row] != entity_type::kVillager ? trades::kNoKind
                        : c                                       ? c->villager_type
                                                                  : entity::kPlainsVillager;
        trades::add_offers(ctx, set, kind, out);
    };
    const bool leads = noise_generator_ && noise_generator_->has_starts() && !locating_.stopped;
    const worldgen::Seed128 at = held.peek_sequence(name);
    item::Offers made;
    Drawing dry{this, merchants_.find(slot), worldgen::XoroshiroRandom(at.lo, at.hi), leads, true};
    draw(dry, made);
    if (dry.missing != kNone) return dry.missing;
    if (!dry.merchant->maps.empty()) {
        made.clear();
        Drawing real{this, dry.merchant, worldgen::XoroshiroRandom(at.lo, at.hi), leads, false};
        draw(real, made);
    }
    RandomSequence& kept = held.sequence(name);
    kept.lo = dry.random.lo, kept.hi = dry.random.hi;
    Merchant& m = *merchants_.find(slot);
    for (item::Offer& o : made) m.offers.push_back(std::move(o));
    return kNone;
}

// ---------------------------------------------------------------------------- who trades

u32 Game::trading_player(u32 row) const {
    const Merchant* const m = merchants_.find(ents_.slot[row]);
    if (LIKELY(!m || !m->trading)) return kNone;
    const u32 pi = ents_.resolve(m->trading);
    return pi < players_.size() ? pi : kNone;
}

void Game::set_trading_player(u32 row, u32 pi) {
    const u32 slot = ents_.slot[row];
    if (pi != kNone) {
        merchants_.make(slot).trading = ents_.handle(pi);
        return;
    }
    Merchant* const m = merchants_.find(slot);
    if (!m || !m->trading) return;
    m->trading = 0;
}

// Merchant.openTradingScreen: "player.openMenu(new SimpleMenuProvider((id, inv, p) -> new MerchantMenu(id, inv, this), title))",
// and what it sells behind it - "if (!offers.isEmpty())".
void Game::open_trading_screen(u32 pi, u32 row) {
    const entity::Handle self = ents_.handle(row);
    // (Offers may be as large as a tag makes them, and each screen shows them all: more than its client may be told of late, and
    // none opens.)
    if (UNLIKELY(!menu_in_time(players_[pi]))) return set_trading_player(row, kNone);
    base::ByteBuf title;
    display_name(row).encode(title);
    open_menu(pi, Menu::Kind::kMerchant, gen::menu::kMerchant, {title.data, title.len}, 0);
    if ((row = ents_.resolve(self)) == kNone) return;  // (what was open closed first)
    players_[pi].open_entity = self;
    send_menu(pi);
    if (!offers_of(row)->empty()) send_offers(pi, row);
}

// ServerPlayer.sendMerchantOffers, for the menu that is open.
void Game::send_offers(u32 pi, u32 row) {
    const Merchant* const m = merchants_.find(ents_.slot[row]);
    const MerchantClass* const c = merchant_class(ents_.type[row]);
    if (!m || !c) return;
    Player& p = players_[pi];
    base::ByteBuf offers;
    item::offers_to_wire(m->offers, offers);
    p.menu.tell_bytes(offers.len);  // (as the slots of a menu are: Menu::told)
    send(pi, cb::MerchantOffers{p.menu.container_id(),
                                {offers.data, offers.len},
                                c->level ? (this->*c->level)(row) : 1,
                                c->xp ? (this->*c->xp)(row) : 0,
                                c->shows_progress,
                                c->restocks});
}

// Villager.updateSpecialPrices, its end: "if (tradingPlayer != null && !offers.isEmpty()) { if (tradingPlayer.containerMenu
// instanceof MerchantMenu menu) menu.updateSellItem(); tradingPlayer.sendMerchantOffers(...) }".
void Game::show_offers(u32 row) {
    const u32 pi = trading_player(row);
    if (pi == kNone || offers_of(row)->empty()) return;
    Player& p = players_[pi];
    const entity::Handle self = ents_.handle(row);
    if (p.menu.kind() != Menu::Kind::kMerchant || p.open_entity != self) return;  // (startTrading: its screen is still to open)
    // (With a list of its own: this may be reached from a click's, which is being gone through - apply_effects.)
    const Menu::Ctx of = menu_ctx(pi);
    Effects heard;
    p.menu.update_trade(Menu::Ctx{of.creative, heard, of.c, of.level, of.w, of.shelves});
    for (const Effect& e : heard)
        if (e.kind == Effect::kTradeUpdated) merchant_heard(pi, e.value != 0);
    if ((row = ents_.resolve(self)) != kNone) send_offers(pi, row);
}

// What a MerchantMenu reads of its merchant: that is there for as long as the screen is (merchant_gone).
void Game::merchant_containers(const Player& p, Containers& c) {
    const u32 row = ents_.resolve(p.open_entity);
    if (Merchant* const m = row == kNone ? nullptr : merchants_.find(ents_.slot[row])) c.offers = &m->offers;
}

// AbstractVillager.stillValid: "getTradingPlayer() == player && isAlive() && player.isWithinEntityInteractionRange(this, 4.0)".
bool Game::merchant_menu_valid(u32 pi) const {
    const u32 row = ents_.resolve(players_[pi].open_entity);
    return row != kNone && trading_player(row) == pi && alive(row) && within_entity_reach(pi, row, 4.0);
}

// MerchantMenu.removed: "trader.setTradingPlayer(null)", whoever it was that traded.
void Game::merchant_menu_closed(entity::Handle of, u32) {
    if (const u32 row = ents_.resolve(of); row != kNone) set_trading_player(row, kNone);
}

// handleSelectTrade: "if (!menu.stillValid(player)) return; menu.setSelectionHint(selection); menu.tryMoveItems(selection)". What
// moved goes out with the next look at the menu.
void Game::on_select_trade(u32 pi, i32 selection) {
    Player& p = players_[pi];
    if (p.menu.kind() != Menu::Kind::kMerchant || !merchant_menu_valid(pi)) return;
    if (!may_work(p, -1)) return owe_menu(pi);  // (MerchantScreen.postButtonClick: its client has moved the stacks already)
    p.menu.select_trade(selection, menu_ctx(pi));
    apply_effects(pi);
    dirty_[pi] |= kEquipDirty;  // (what it held in its hand may lie on the counter now)
}

// AbstractVillager.notifyTrade, behind "offer.increaseUses()" (Menu::trade_taken): "ambientSoundTime =
// -getAmbientSoundInterval(); rewardTradeXp(offer); if (tradingPlayer instanceof ServerPlayer) TRADE.trigger(tradingPlayer, this,
// offer.getResult())".
void Game::merchant_traded(u32 pi, u32 offer) {
    const entity::Handle self = players_[pi].open_entity;
    const u32 row = ents_.resolve(self);
    const Merchant* const m = row == kNone ? nullptr : merchants_.find(ents_.slot[row]);
    if (!m || offer >= m->offers.size()) return;
    if (ai::Mind* const mind = mind_of(ents_.slot[row])) reset_ambient_sound(row, *mind);
    const item::Offer sold = m->offers[offer];
    if (const MerchantClass* const c = merchant_class(ents_.type[row]); c && c->reward_trade_xp)
        (this->*c->reward_trade_xp)(row, sold);
    Criteria::villager_trade(*this, pi, ents_.resolve(self), sold.result);
}

// AbstractVillager.notifyTradeUpdated: "if (ambientSoundTime > -getAmbientSoundInterval() + 20)" - once a second at the most.
void Game::merchant_heard(u32 pi, bool valid) {
    const u32 row = ents_.resolve(players_[pi].open_entity);
    const MerchantClass* const c = row == kNone ? nullptr : merchant_class(ents_.type[row]);
    ai::Mind* const mind = c ? mind_of(ents_.slot[row]) : nullptr;
    if (!mind) return;
    if (mind->ambient_sound_time <= -ambient_interval(row, *mind) + 20) return;
    reset_ambient_sound(row, *mind);
    make_sound(row, valid ? c->yes : c->no);
}

// ---------------------------------------------------------------------------- what else it keeps

// (DATA_UNHAPPY_COUNTER is where it is kept, as in vanilla: whoever sees it is told of every tick of it.)
i32 Game::unhappy_counter(u32 row) const { return static_cast<i32>(ents_.shown(row, ed::abstract_villager::kUnhappyCounter)); }
void Game::set_unhappy_counter(u32 row, i32 ticks) { ents_.set_shown(row, ed::abstract_villager::kUnhappyCounter, ticks); }

ItemStack* Game::merchant_inventory(u32 row) { return merchants_.make(ents_.slot[row]).inventory; }

// It is to be removed: whoever trades is shown what changed one last time, and its screen shuts.
void Game::merchant_gone(u32 slot) {
    const entity::Handle self = ents_.handle(ents_.by_slot(slot));
    for (u32 pi = 0; pi < players_.size(); ++pi) {
        if (players_[pi].menu.kind() != Menu::Kind::kMerchant || players_[pi].open_entity != self) continue;
        tell_menu(pi);
        close_menu(pi, true);
    }
    if (const Merchant* const m = merchants_.find(slot); m && m->searching) end_merchant_map(self);
    merchants_.drop(slot);
}

// ---------------------------------------------------------------------------- tags

bool MerchantTag::any() const {
    return has_offers || !due.empty() || std::ranges::any_of(inventory, [](const ItemStack& s) { return !s.empty(); });
}

// AbstractVillager.readAdditionalSaveData: "offers = input.read("Offers", MerchantOffers.CODEC).orElse(null);
// readInventoryFromTag(input)".
void read_merchant_tag(nbt::Tag tag, MerchantTag& out) {
    if (const nbt::Tag offers = tag.get("Offers"); offers.type == nbt::kCompound)
        out.has_offers = true, out.offers = item::offers_from_nbt(offers);
    if (const nbt::Tag due = tag.get("DueTrades"); due.type == nbt::kList)
        for (const nbt::Tag e : due.elements())
            if (const u32 set = e.type == nbt::kString ? trades::find_set(e.str()) : trades::kNoSet;
                set != trades::kNoSet && out.due.size() < trades::set_count())
                out.has_offers = true, out.due.push_back({static_cast<u8>(set), 0});
    pickup::read_inventory(tag, out.inventory);
}

void Game::take_merchant_tag(u32 row, MerchantTag&& tag) {
    if (!tag.any() && !merchants_.find(ents_.slot[row])) return;
    drop_offers(row);
    Merchant& m = merchants_.make(ents_.slot[row]);
    m.has_offers = tag.has_offers;
    m.offers = std::move(tag.offers);
    m.due = std::move(tag.due);
    std::ranges::move(tag.inventory, m.inventory);
}

// addAdditionalSaveData: `Offers` if it was asked for them, and `Inventory` whatever it holds (`all`) - else if it holds
// anything.
void Game::write_merchant_tag(u32 row, nbt::Writer& w, bool all) const {
    static const Merchant kNothing;
    const Merchant* m = merchants_.find(ents_.slot[row]);
    if (!m) m = &kNothing;
    if (m->has_offers) item::offers_to_nbt(m->offers, w, "Offers");
    if (!m->due.empty()) {
        w.begin_list("DueTrades", nbt::kString, static_cast<u32>(m->due.size()));
        for (const Merchant::Due& d : m->due) w.put_string(trades::set_name(d.set));
    }
    pickup::write_inventory(m->inventory, w, all);
}

// ---------------------------------------------------------------------------- the class's hooks

struct AbstractVillager;
template <>
struct ClassCode<AbstractVillager> {
    static void loaded(Game& g, u32 row, ai::Mind&, const nbt::Tag& tag) {
        MerchantTag said;
        read_merchant_tag(tag, said);
        g.take_merchant_tag(row, std::move(said));
    }
    static void write(const Game& g, u32 row, const ai::Mind&, nbt::Writer& w, bool all) { g.write_merchant_tag(row, w, all); }
    // die: "super.die(source); stopTrading()"; teleport: "stopTrading(); return super.teleport(transition)".
    static void died(Game& g, u32 row, const entity::DamageSource&) { g.set_trading_player(row, kNone); }
    static void teleports(Game& g, u32 row) { g.set_trading_player(row, kNone); }
    static std::span<ItemStack> slots(Game& g, u32 row) { return {g.merchant_inventory(row), Merchant::kInventory}; }  // getSlot
};
constinit const ClassHooks kHooksAbstractVillager = {
    .die = ClassCode<AbstractVillager>::died,
    .teleports = ClassCode<AbstractVillager>::teleports,
    .loaded = ClassCode<AbstractVillager>::loaded,
    .write = ClassCode<AbstractVillager>::write,
    .slots = ClassCode<AbstractVillager>::slots,
};

}  // namespace server
