// SPDX-License-Identifier: GPL-3.0-or-later
// The villager (26.3: Villager), but for its Brain (server/mobs/villager_brain*). Read method by method; the name of each
// function is its method's, and villager.hpp says who calls it. How its trades are drawn, shown and paid is AbstractVillager's
// (merchants.cpp: docs/conventions/trading.md), and how a zombie makes another of it, and a golden apple it again,
// mob_zombie_villager.cpp's: what it is goes over as its tag has it (`write`, `loaded`).
//
// What is another here than in vanilla:
//   * what it has heard is told and saved in the order it was heard in, not in a hash map's (gossips.hpp);
//   * a place it holds in another dimension is free a loop later (Game::release_place).
//
// What is NOT here: the statistic TALKED_TO_VILLAGER, and the two lines of vanilla's log, of one that dies and of one that is
// struck by lightning.
#include "server/mobs/villager.hpp"

#include <algorithm>
#include <utility>

#include "base/among.hpp"
#include "item/codec.hpp"
#include "item/container.hpp"
#include "proto/wire.hpp"
#include "server/items/trades.hpp"
#include "server/mobs/raids.hpp"
#include "server/save/tag_values.hpp"

#include PROTO_GEN_EFFECTS_HPP
#include PROTO_GEN_ITEMS_HPP

namespace server {

using namespace proto;
using item::ItemStack;
namespace entity_type = proto::gen::entity_type;
namespace fx = proto::gen::effect;
namespace of_villager = proto::gen::mobs::villager;
namespace poi = world::poi;
namespace snd = proto::gen::sound;

namespace {

constexpr u32 kNone = entity::kNone;
constexpr i32 kBreedingFood = 12;         // BREEDING_FOOD_THRESHOLD
constexpr i64 kGossipCooldown = 1200;     // GOSSIP_COOLDOWN
constexpr i64 kGossipDecay = 24000;       // GOSSIP_DECAY_INTERVAL
constexpr i64 kSleptWithin = 24000;       // TIME_SINCE_SLEEPING_FOR_GOLEM_SPAWNING
constexpr i64 kGolemRemembered = 599;     // GolemSensor.MEMORY_TIME_TO_LIVE
constexpr i32 kParentAge = 6000;          // VillagerMakeLove.breed: "source.setAge(6000); target.setAge(6000)"
constexpr double kGolemTalkReach = 10.0;  // HOW_FAR_AWAY_TO_TALK_TO_OTHER_VILLAGERS_ABOUT_GOLEMS
constexpr i32 kShakesHead = 40;           // setUnhappy: "setUnhappyCounter(40)"
constexpr i32 kLevelUpEffect = 200;       // rewardTradeXp: "new MobEffectInstance(MobEffects.REGENERATION, 200, 0)"
constexpr u32 kSweatsOneIn = 100;         // customServerAiStep: "random.nextInt(100) == 0"
// EntityEvent: what its client shows about it (handleEntityEvent) - LOVE_HEARTS, VILLAGER_ANGRY, VILLAGER_HAPPY, VILLAGER_SWEAT.
constexpr u8 kHearts = 12, kAngry = 13, kHappy = 14, kSweat = 42;

BlockPos block_position(const entity::Store& ents, u32 row) {
    return {floor_int(ents.x[row]), floor_int(ents.y[row]), floor_int(ents.z[row])};
}

// VillagerType.byBiome, of the biome it stands in (Game::finalize_villager_kind asks the same).
u32 kind_of_biome(u32 biome) { return biome < std::size(mobs::kVillagerOf) ? mobs::kVillagerOf[biome] : entity::kPlainsVillager; }

}  // namespace

// ---------------------------------------------------------------------------- what it is

VillagerOwn* Villagers::own_of(const Game& g, u32 row) {
    ai::Mind* const m = g.mind_of(g.ents_.slot[row]);
    return m && is_a(*m, mobs::kClassVillager) ? &own<VillagerOwn>(*m, mobs::kClassVillager) : nullptr;
}

VillagerData Villagers::data(const Game& g, u32 row) {
    const entity::Cold* const c = g.ents_.cold(row);
    if (!c) return {};
    return {c->villager_type, c->villager_profession, std::max(c->villager_level, 1)};
}

void Villagers::set_data(Game& g, u32 row, const VillagerData& to) {
    const VillagerData was = data(g, row);
    if (was.profession != to.profession) g.drop_offers(row);
    if (was == to) return;
    g.ents_.make_cold(row).be_villager(entity_type::kVillager, to.type, to.profession, to.level);
    g.ents_.dirty[row] |= 1u << gen::entity_data::villager::kVillagerData;
}

void Villagers::set_profession(Game& g, u32 row, u32 profession) {
    VillagerData to = data(g, row);
    to.profession = static_cast<u8>(profession);
    set_data(g, row, to);
}

i32 Villagers::xp(const Game& g, u32 row) {
    const VillagerOwn* const own = own_of(g, row);
    return own ? own->xp : 0;
}
void Villagers::set_xp(Game& g, u32 row, i32 xp) {
    if (VillagerOwn* const own = own_of(g, row)) own->xp = xp;
}

std::span<const unsigned short> Villagers::asks_for(u32 profession) {
    const of_villager::Profession& p = of_villager::kProfessions[profession];
    return {of_villager::kAsks + p.asks, p.ask_count};
}
std::span<const unsigned short> Villagers::minds(u32 profession) {
    const of_villager::Profession& p = of_villager::kProfessions[profession];
    return {of_villager::kMinds + p.minds, p.mind_count};
}

void Villagers::refresh_brain(Game& g, u32 row) {
    const u32 brain = villager_brain(data(g, row).profession, Behaviors::is_baby(g, row));
    if (brain != mobs::kNoBrain) g.change_brain(row, brain);
}

void Villagers::play_work_sound(Game& g, u32 row) {
    const u32 sound = of_villager::kProfessions[data(g, row).profession].work_sound;
    if (sound != mobs::kNoSound) g.make_sound(row, sound);  // ("makeSound(null)" says nothing)
}
void Villagers::play_celebrate_sound(Game& g, u32 row) { g.make_sound(row, snd::kEntityVillagerCelebrate); }

// ---------------------------------------------------------------------------- what it carries, and eats

std::span<ItemStack, Merchant::kInventory> Villagers::inventory(Game& g, u32 row) {
    return std::span<ItemStack, Merchant::kInventory>(g.merchant_inventory(row), Merchant::kInventory);
}
std::span<const ItemStack> Villagers::carried(const Game& g, u32 row) {
    const Merchant* const m = g.merchants_.find(g.ents_.slot[row]);
    return m ? std::span<const ItemStack>(m->inventory) : std::span<const ItemStack>{};
}

i32 Villagers::food_of(const ItemStack& stack) {
    if (stack.empty()) return 0;
    const item::Patches::Found f = item::effective(stack, gen::component::kVillagerFood);
    if (LIKELY(f.state != item::Patches::State::kSet || f.value.empty())) return 0;
    Reader r(f.value.data(), f.value.size());  // VillagerFood.STREAM_CODEC: its nutrition
    const u32 nutrition = r.varint();
    return r.ok ? static_cast<i32>(nutrition) : 0;
}

i32 Villagers::food_points(const Game& g, u32 row) {
    i32 points = 0;
    for (const ItemStack& s : carried(g, row)) points = java_add(points, java_mul(static_cast<i32>(s.count()), food_of(s)));
    return points;
}
bool Villagers::wants_more_food(const Game& g, u32 row) { return food_points(g, row) < kBreedingFood; }
bool Villagers::has_excess_food(const Game& g, u32 row) { return food_points(g, row) >= 2 * kBreedingFood; }
bool Villagers::has_farm_seeds(const Game& g, u32 row) {
    return std::ranges::any_of(
        carried(g, row), [](const ItemStack& s) { return !s.empty() && base::among(of_villager::kPlantableSeeds, s.item()); });
}

// InventoryCarrier.pickUpItem, of what it wants and has room for one of (`wants`): as much of it as goes in, and the rest lies
// on.
bool Villagers::pick_up(Game& g, u32 slot, u32 lies) {
    const u32 row = g.ents_.by_slot(slot), at = g.ents_.by_slot(lies);
    const ItemStack found = g.ents_.item[at];
    const u32 taken = found.count() - item::add_to(inventory(g, row), found).count();
    // LivingEntity.take(itemEntity, count - remainder.getCount()): whoever sees the item sees it go to the villager - and takes
    // so many off it by that: nobody is told of what is left.
    g.scratch_.clear();
    write_packet(g.scratch_, g.s_.compression_threshold, cb::TakeItemEntity{g.ents_.net_id(at), g.ents_.net_id(row), taken});
    g.tracker_.broadcast(at, {g.scratch_.data, g.scratch_.len}, g.out_.data());
    g.ents_.item[at].shrink(taken);
    if (g.ents_.item[at].empty()) g.remove_item(lies);
    return true;
}

// "eatUntilFull(); digestFood(12)": stack by stack, one at a time, until it is not hungry any more.
void Villagers::eat_and_digest_food(Game& g, u32 row) {
    VillagerOwn* const own = own_of(g, row);
    if (!own) return;
    if (own->food_level < kBreedingFood)
        for (ItemStack& s : inventory(g, row)) {
            const i32 nutrition = food_of(s);
            if (nutrition == 0) continue;
            const u32 count = s.count();
            u32 eaten = 0;
            while (eaten < count && own->food_level < kBreedingFood)
                own->food_level = java_add(own->food_level, nutrition), ++eaten;
            s.shrink(eaten);
            if (own->food_level >= kBreedingFood) break;
        }
    own->food_level = java_sub(own->food_level, kBreedingFood);
}

// ---------------------------------------------------------------------------- its young

bool Villagers::can_breed(const Game& g, u32 row) {
    const VillagerOwn* const own = own_of(g, row);
    return own && g.age_of(row) == 0 && !g.sleeping(row) && java_add(own->food_level, food_points(g, row)) >= kBreedingFood;
}

// getBreedOffspring: "biomeRoll < 0.5 ? byBiome(level.getBiome(blockPosition())) : biomeRoll < 0.75 ? getVillagerData().type() :
// partner.getVillagerData().type()", of no trade, "setVillagerDataFinalized(true)".
bool Villagers::offspring(Game& g, u32 row, u32 partner, Game::Offspring& young) {
    const double roll = g.random_double();
    const BlockPos at = block_position(g.ents_, row);
    young.of_class[0] = roll < 0.5    ? static_cast<i64>(kind_of_biome(g.biome_at(at.x, at.y, at.z)))
                        : roll < 0.75 ? i64{data(g, row).type}
                                      : i64{data(g, partner).type};
    return true;
}
void Villagers::born(Game& g, u32 row, const Game::Offspring& young) {
    g.settle_villager(row, static_cast<u32>(young.of_class[0]));
}

u32 Villagers::breed(T& t, u32 partner) {
    Game& g = t.g;
    if (g.ents_.room() < 2) return kNone;
    const u32 partner_slot = g.ents_.slot[partner];
    const Game::Offspring young = g.offspring_of(t.row, partner);
    // (Of the six thousand ticks this one's is counted for whichever of the two has its aiStep still before it in this pass:
    // Game::breed.)
    g.set_age(t.row, kParentAge);
    --g.ents_.make_cold(t.row).grows_at;
    g.set_age(partner, kParentAge);
    if (g.movers_[partner_slot].order > g.movers_[t.slot].order) --g.ents_.make_cold(partner).grows_at;
    const u32 child = g.spawn_offspring(entity_type::kVillager, g.ents_.x[t.row], g.ents_.y[t.row], g.ents_.z[t.row], young);
    if (const u32 made = g.ents_.by_slot(child); made != kNone) g.entity_event_of_new(made, kHearts);
    t.row = g.ents_.by_slot(t.slot);
    g.wake(partner_slot);
    return child;
}

// ---------------------------------------------------------------------------- what it thinks of whom

Gossips& Villagers::heard(VillagerOwn& own) {
    if (!own.gossips) own.gossips = new Gossips;
    return *own.gossips;
}
const Gossips& Villagers::gossips(const Game& g, u32 row) {
    static const Gossips kNothing;
    const VillagerOwn* const own = own_of(g, row);
    return own && own->gossips ? *own->gossips : kNothing;
}
i32 Villagers::reputation(const Game& g, u32 row, const Uuid& of) { return gossips(g, row).reputation(of); }

void Villagers::gossip(T& t, u32 target, i64 time) {
    Game& g = t.g;
    VillagerOwn* const mine = own_of(g, t.row);
    VillagerOwn* const theirs = own_of(g, target);
    if (!mine || !theirs) return;
    // "(timestamp < lastGossipTime || timestamp >= lastGossipTime + 1200L) && (timestamp < target.lastGossipTime || ...)"
    const auto may = [&](const VillagerOwn& v) {
        return time < v.last_gossip || time >= java_add(v.last_gossip, kGossipCooldown);
    };
    if (!may(*mine) || !may(*theirs)) return;
    u32 told = 0;
    if (theirs->gossips && !theirs->gossips->empty())
        told = heard(*mine).transfer_from(*theirs->gossips, Gossips::kMostTold, [&](u32 bound) { return g.random_int(bound); });
    mine->last_gossip = theirs->last_gossip = time;
    spawn_golem_if_needed(t, 5);
    if (told == 0 || t.row == kNone) return;
    if (const u32 pi = g.trading_player(t.row); pi != kNone) update_special_prices(g, t.row, pi);
}

void Villagers::on_reputation_event(Game& g, u32 row, ReputationEvent event, const Uuid& of) {
    VillagerOwn* const own = own_of(g, row);
    if (!own) return;
    switch (event) {
        case ReputationEvent::kZombieVillagerCured:
            heard(*own).add(of, of_villager::kGossipMajorPositive, 20);  // REPUTATION_CHANGE_PER_EVERLASTING_MEMORY
            heard(*own).add(of, of_villager::kGossipMinorPositive, 25);  // REPUTATION_CHANGE_PER_EVENT
            break;
        case ReputationEvent::kTrade:
            heard(*own).add(of, of_villager::kGossipTrading, 2);  // REPUTATION_CHANGE_PER_TRADE
            break;
        case ReputationEvent::kVillagerHurt: heard(*own).add(of, of_villager::kGossipMinorNegative, 25); break;
        case ReputationEvent::kVillagerKilled: heard(*own).add(of, of_villager::kGossipMajorNegative, 25); break;
        case ReputationEvent::kGolemKilled: break;  // (nothing of it: nobody says it, either)
    }
    if (const u32 pi = g.trading_player(row); pi != kNone && g.ents_.uuid[pi] == of) update_special_prices(g, row, pi);
}

// Villager.setLastHurtByMob: "onReputationEvent(VILLAGER_HURT, hurtBy, this)", whoever it was; and of a player, if it lives
// still, "broadcastEntityEvent(this, 13)".
void Villagers::hurt_by(Game& g, u32 row, u32 by) {
    on_reputation_event(g, row, ReputationEvent::kVillagerHurt, g.ents_.uuid[by]);
    if (by < g.players_.size() && g.alive(row)) g.entity_event(row, kAngry);
}

// tellWitnessesThatIWasMurdered(murderer): "brain.getMemory(NEAREST_VISIBLE_LIVING_ENTITIES)", and of those each
// ReputationEventHandler - a villager - that it sees: findAll, whose sight is the memory's (Behaviors::visible_at).
void Villagers::tell_witnesses(Game& g, u32 row, u32 murderer) {
    const u32 slot = g.ents_.slot[row];
    ai::Mind* const m = g.mind_of(slot);
    if (!m || !brain_of(*m)) return;
    T t = g.tick_of(slot, row, *m, g.kind_of(slot, row));
    ai::Memory* const near = ai::memory_of(*t.brain, *t.def, mobs::kMemoryNearestVisibleLivingEntities);
    if (!near) return;
    const Uuid who = g.ents_.uuid[murderer];
    ai::EntityList& list = near->v.list;
    for (u32 i = 0; i < list.count; ++i) {
        const u32 witness = g.ents_.resolve(list.items[i]);
        if (witness != kNone && g.ents_.type[witness] == entity_type::kVillager && Behaviors::visible_at(t, list, i, witness))
            on_reputation_event(g, witness, ReputationEvent::kVillagerKilled, who);
    }
}

// ---------------------------------------------------------------------------- a hand on it

// setUnhappy: its head shakes for two seconds, and it says no.
void Villagers::set_unhappy(Game& g, u32 row) {
    g.set_unhappy_counter(row, kShakesHead);
    g.make_sound(row, snd::kEntityVillagerNo);
}

// mobInteract. The egg of a villager, one that trades already and one that sleeps are "super.mobInteract(player, hand)"'s; a
// young one shakes its head, and so does one that sells nothing - for the main hand, and the click is its all the same.
bool Villagers::interact(Game& g, u32 pi, u32 row, u32 hand, Game::Used& used) {
    const Game::Player& p = g.players_[pi];
    const ItemStack& held = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
    if (!held.empty() && held.item() == gen::item::kVillagerSpawnEgg) return false;
    if (!g.alive(row) || g.is_trading(row) || g.sleeping(row)) return false;
    used = Game::Used::kSuccess;
    if (Behaviors::is_baby(g, row)) {
        set_unhappy(g, row);
        return true;
    }
    // (Where one of its first maps leads has to be looked for: it is as if it had opened, and it does when that is known.)
    if (!g.offers_ready(pi, row, hand)) return true;
    const bool no_offers = g.offers_of(row)->empty();
    if (no_offers && hand == 0) set_unhappy(g, row);
    if (no_offers)
        used = Game::Used::kConsume;
    else
        start_trading(g, row, pi);
    return true;
}

// startTrading: "updateSpecialPrices(player); setTradingPlayer(player); openTradingScreen(player, getDisplayName(),
// getVillagerData().level())"
void Villagers::start_trading(Game& g, u32 row, u32 pi) {
    update_special_prices(g, row, pi);
    g.set_trading_player(row, pi);
    g.open_trading_screen(pi, row);
}

// ---------------------------------------------------------------------------- its trade

// updateTrades, down to addOffersFromTradeSet: "profession.getTrades(data.level())" - null of who has no trade, of a nitwit and
// of a level that is none of the five: nothing. What stands behind it in the method comes when its offers are there.
void Villagers::update_trades(Game& g, u32 row) {
    const VillagerData is = data(g, row);
    if (const u32 set = trades::set_of(is.profession, is.level); set != trades::kNoSet) g.add_offers(row, set);
}
// "if (getTradingPlayer() != null) updateSpecialPrices(tradingPlayer)"
void Villagers::trades_updated(Game& g, u32 row) {
    if (const u32 pi = g.trading_player(row); pi != kNone) update_special_prices(g, row, pi);
}

// shouldIncreaseLevel: "VillagerData.canLevelUp(level) && villagerXp >= VillagerData.getMaxXpPerLevel(level)"
bool Villagers::should_increase_level(const Game& g, u32 row) {
    const i32 level = data(g, row).level;
    return level < kMaxVillagerLevel && xp(g, row) >= of_villager::kNextLevelXp[level];
}
// increaseMerchantCareer: "setVillagerData(getVillagerData().withLevel(level + 1)); updateTrades(level)"
void Villagers::increase_merchant_career(Game& g, u32 row) {
    VillagerData to = data(g, row);
    ++to.level;
    set_data(g, row, to);
    g.update_trades(row);
}

// rewardTradeXp(offer), with the trade itself: a level comes at once, and one at the most a trade.
void Villagers::reward_trade_xp(Game& g, u32 row, const item::Offer& sold) {
    i32 pop_xp = 3 + static_cast<i32>(g.random_int(4));
    VillagerOwn* const own = own_of(g, row);
    if (!own) return;
    own->xp = java_add(own->xp, sold.xp);
    const u32 pi = g.trading_player(row);
    own->has_last_traded = pi != kNone;
    if (pi != kNone) own->last_traded = g.ents_.uuid[pi];
    const u32 slot = g.ents_.slot[row];
    if (should_increase_level(g, row)) {
        increase_merchant_career(g, row);
        if ((row = g.ents_.by_slot(slot)) == kNone) return;
        g.add_effect(row, entity::Effect{kLevelUpEffect, static_cast<u8>(fx::kRegeneration), 0});
        pop_xp += 5;
    }
    // "level().addFreshEntity(new ExperienceOrb(level(), getX(), getY() + 0.5d, getZ(), popXp))": one of them, whatever it is
    // worth
    if (sold.reward_exp) g.spawn_orb(g.ents_.x[row], g.ents_.y[row] + 0.5, g.ents_.z[row], pop_xp);
}

// What it says of itself as a merchant (its row of kMerchants: merchants.cpp).
void Game::villager_update_trades(u32 row) { Villagers::update_trades(*this, row); }
void Game::villager_trades_updated(u32 row) { Villagers::trades_updated(*this, row); }
void Game::villager_rewards(u32 row, const item::Offer& sold) { Villagers::reward_trade_xp(*this, row, sold); }
i32 Game::villager_level(u32 row) const { return Villagers::data(*this, row).level; }
i32 Game::villager_xp(u32 row) const { return Villagers::xp(*this, row); }

void Villagers::update_special_prices(Game& g, u32 row, u32 pi) {
    item::Offers& offers = *g.offers_of(row);
    for (item::Offer& o : offers) o.special_price = 0;  // resetSpecialPrices
    const i32 thinks = reputation(g, row, g.ents_.uuid[pi]);
    const i32 hero = g.ents_.effects.amplifier(g.ents_.slot[pi], fx::kHeroOfTheVillage);
    const double off = hero < 0 ? 0.0 : static_cast<double>(0.3f + (0.0625f * static_cast<float>(hero)));
    for (item::Offer& o : offers) {
        if (thinks != 0) o.add_special_price(java_sub(0, floor_int(static_cast<float>(thinks) * o.price_multiplier)));
        if (off > 0.0) o.add_special_price(-std::max(floor_int(off * static_cast<double>(o.a.count)), 1));
    }
    g.show_offers(row);
}

void Villagers::update_demand(Game& g, u32 row) {
    for (item::Offer& o : *g.offers_of(row)) o.update_demand();
}

// catchUpDemand: "missedUpdates = 2 - numberOfRestocksToday; if (missedUpdates > 0) for (offer) offer.resetUses(); for (i <
// missedUpdates) updateDemand()". In one step - of an offer nobody bought of, updateDemand takes away its maxUses each time -,
// for a tag may say of `RestocksToday` that two thousand million were missed.
void Villagers::catch_up_demand(item::Offers& offers, i32 missed) {
    if (missed <= 0) return;
    for (item::Offer& o : offers) o.uses = 0, o.demand = java_sub(o.demand, java_mul(missed, o.max_uses));
}

void Villagers::restock(Game& g, u32 row) {
    VillagerOwn* const own = own_of(g, row);
    if (!own) return;
    update_demand(g, row);
    for (item::Offer& o : *g.offers_of(row)) o.uses = 0;
    if (const u32 pi = g.trading_player(row); pi != kNone) update_special_prices(g, row, pi);
    own->last_restock = static_cast<i64>(g.time_);
    own->restocks_today = java_add(own->restocks_today, 1);
}

// "isNewDay = gameTime > lastRestockGameTime + 12000L || (lastRestockCheckDay > 0 && currentDay > lastRestockCheckDay)", then
// "allowedToRestock() && needsToRestock()".
bool Villagers::should_restock(Game& g, u32 row) {
    VillagerOwn* const own = own_of(g, row);
    if (!own) return false;
    const i64 now = static_cast<i64>(g.time_);
    // Timeline.getPeriodCount of the overworld's day, whichever dimension it is in: "(int)(totalTicks / periodTicks)".
    const i64 day = static_cast<i32>(g.clocks_[reg::world_clock::kOverworld].total_ticks / 24000);
    const bool new_day =
        now > java_add(own->last_restock, i64{12000}) || (own->last_restock_day > 0 && day > own->last_restock_day);
    own->last_restock_day = day;
    if (new_day) {
        own->last_restock = now;
        // resetNumberOfRestocks: "catchUpDemand(); numberOfRestocksToday = 0"
        catch_up_demand(*g.offers_of(row), java_sub(2, own->restocks_today));
        if (const u32 pi = g.trading_player(row); pi != kNone) update_special_prices(g, row, pi);
        own->restocks_today = 0;
    }
    const bool allowed = own->restocks_today == 0 ||
                         (own->restocks_today < 2 && now > java_add(own->last_restock, i64{2400}));  // allowedToRestock
    return allowed && std::ranges::any_of(*g.offers_of(row), [](const item::Offer& o) { return o.needs_restock(); });
}

// ---------------------------------------------------------------------------- its places

// POI_MEMORIES says of each memory what is there while it is held: a bed, the workplace of its trade, any workplace, a bell.
void Villagers::release_poi(Game& g, u32 row, u32 memory) {
    ai::Brain* b = nullptr;
    const ai::BrainDef* d = nullptr;
    if (!Behaviors::brain_at(g, row, b, d)) return;
    const ai::Memory* const m = ai::memory_of(*b, *d, memory);
    if (!m) return;
    const poi::Types held = memory == mobs::kMemoryHome               ? poi::only(poi::kHome)
                            : memory == mobs::kMemoryJobSite          ? poi::Types{poi::kHeldJobSite[data(g, row).profession]}
                            : memory == mobs::kMemoryPotentialJobSite ? poi::Types{poi::tag::kAcquirableJobSite}
                                                                      : poi::only(poi::kMeeting);
    g.release_place(m->v.global, held);
}
void Villagers::release_all_pois(Game& g, u32 row) {
    for (const u32 memory :
         {u32{mobs::kMemoryHome}, u32{mobs::kMemoryJobSite}, u32{mobs::kMemoryPotentialJobSite}, u32{mobs::kMemoryMeetingPoint}})
        release_poi(g, row, memory);
}

// ---------------------------------------------------------------------------- an iron golem

// "golemSpawnConditionsMet(level.getGameTime()) && !brain.hasMemoryValue(GOLEM_DETECTED_RECENTLY)": LAST_SLEPT is there, and less
// than a day ago.
bool Villagers::wants_to_spawn_golem(const Game& g, u32 row) {
    const ai::Mind* const m = g.mind_of(g.ents_.slot[row]);
    const ai::Brain* const b = m ? brain_of(*m) : nullptr;
    if (!b) return false;
    const ai::BrainDef& d = brain_def(b->def);
    const ai::Memory* const slept = ai::memory_of(*b, d, mobs::kMemoryLastSlept);
    return slept && java_sub(static_cast<i64>(g.time_), slept->v.time) < kSleptWithin &&
           !ai::has_memory(*b, d, mobs::kMemoryGolemDetectedRecently);
}

void Villagers::spawn_golem_if_needed(T& t, u32 needed) {
    Game& g = t.g;
    if (!wants_to_spawn_golem(g, t.row)) return;
    // "getEntitiesOfClass(Villager.class, getBoundingBox().inflate(10.0, 10.0, 10.0))", itself among them.
    world::Aabb box = g.box_of(t.row);
    for (u32 k = 0; k < 3; ++k) box.min[k] -= kGolemTalkReach, box.max[k] += kGolemTalkReach;
    const auto each_villager = [&](auto&& fn) {
        const auto look = [&](u32 slot) {
            const u32 row = g.ents_.by_slot(slot);
            if (row != kNone && g.ents_.type[row] == entity_type::kVillager && world::intersects(box, g.box_of(row))) fn(row);
        };
        const double reach = static_cast<double>(std::max(g.push_half_width_, g.still_half_width_));
        const i32 x0 = g.push_cell_of(box.min[0] - reach), z0 = g.push_cell_of(box.min[2] - reach);
        const i32 x1 = g.push_cell_of(box.max[0] + reach), z1 = g.push_cell_of(box.max[2] + reach);
        g.push_grid_.for_each(x0, z0, x1, z1, look);
        g.still_grid_.for_each(x0, z0, x1, z1, look);
    };
    u32 agree = 0;  // ("limit(5L)": five are as many as any caller needs)
    each_villager([&](u32 row) { agree += wants_to_spawn_golem(g, row); });
    if (agree < needed) return;
    const u32 golem = g.try_spawn_mob(entity_type::kIronGolem, SpawnReason::kOther, block_position(g.ents_, t.row), 10, 8, 6,
                                      SpawnStrategy::kLegacyIronGolem, false);
    t.row = g.ents_.by_slot(t.slot);
    if (golem == kNone || t.row == kNone) return;
    each_villager([&](u32 row) { golem_detected(g, row); });
}

void Villagers::golem_detected(Game& g, u32 row) {
    ai::Brain* b = nullptr;
    const ai::BrainDef* d = nullptr;
    if (Behaviors::brain_at(g, row, b, d)) ai::set_flag(*b, *d, mobs::kMemoryGolemDetectedRecently, true, kGolemRemembered);
}

void Villagers::woke(Game& g, u32 row) {
    ai::Brain* b = nullptr;
    const ai::BrainDef* d = nullptr;
    if (Behaviors::brain_at(g, row, b, d)) ai::set_time(*b, *d, mobs::kMemoryLastWoken, static_cast<i64>(g.time_));
}

// ---------------------------------------------------------------------------- how it is made

// Its constructor: "getNavigation().setCanOpenDoors(true); setCanFloat(true); setRequiredPathLength(48.0f);
// setCanPickUpLoot(true)". (The last is Mob's to say again as a tag is read: without `CanPickUpLoot` it takes up nothing.)
void Villagers::made(Game& g, ai::Mind& m) {
    m.nav.can_open_doors = true;
    m.nav.can_float = m.steer.floats = true;
    ai::nav_set_required_length(m.nav, 48.0f, static_cast<float>(g.ents_.attrs.value(m.slot, entity::attr::kFollowRange)));
    g.ents_.make_cold(g.ents_.by_slot(m.slot)).bits |= entity::cold::kPickUpLoot;
}
void Villagers::ended(ai::Mind& m) {
    VillagerOwn& own = server::own<VillagerOwn>(m, mobs::kClassVillager);
    delete std::exchange(own.gossips, nullptr);
}

// finalizeSpawn: "finalizeVillagerType(level, blockPosition())" - its biome's kind, if nobody said another: Game::finalize_shared
// asks that of either class -; and AbstractVillager's: "if (groupData == null) groupData = new AgeableMobGroupData(false)", in
// which nobody is a young one. ("if (spawnReason == BREEDING) setVillagerData(..withProfession(NONE))": nobody in the jar
// finalizes one for that reason - a child is made by getBreedOffspring, and is of no trade there.)
void Villagers::finalize(Game& g, u32 slot, SpawnGroup& group, SpawnReason reason) {
    if (group.kind == SpawnGroup::kNone) group.kind = SpawnGroup::kAgeable, group.baby_chance = -1.0f;
    g.finalize_shared(slot, group, reason);
}

// readAdditionalSaveData, behind AbstractVillager's (its offers, what it carries). What it is - `VillagerData` - is read with all
// else that is seen of it (server/save/entity_tags.cpp), and the end of the method is the end of this one: "refreshBrain(level)",
// for a brain goes by its trade and its age.
void Villagers::loaded(Game& g, u32 row, ai::Mind& m, const nbt::Tag& tag) {
    if (const auto fn = above<&ClassHooks::loaded>(m.type, mobs::kClassVillager)) fn(g, row, m, tag);
    VillagerOwn& own = server::own<VillagerOwn>(m, mobs::kClassVillager);
    own.food_level = byte_or(tag, "FoodLevel", 0);
    if (own.gossips) own.gossips->clear();
    // GossipContainer.CODEC: a list of {Target: a UUID, Type: a GossipType, Value: more than nought}; what is none of those is
    // left out, and the others are read (TagValueInput.read).
    if (const nbt::Tag gossips = tag.get("Gossips"); gossips.type == nbt::kList)
        for (const nbt::Tag e : gossips.elements()) {
            Uuid of;
            const nbt::Tag kind = e.type == nbt::kCompound ? e.get("Type") : nbt::Tag{}, value = e.get("Value");
            if (kind.type != nbt::kString || !value.numeric() || !uuid_of(e.get("Target"), of)) continue;
            for (u32 k = 0; k < Gossips::kKinds; ++k)
                if (kind.str() == Gossips::kind(k).name) heard(own).put(of, k, value.as_int());
        }
    own.xp = int_or(tag, "Xp", 0);
    own.last_restock = long_or(tag, "LastRestock", 0);
    own.last_gossip_decay = long_or(tag, "LastGossipDecay", 0);
    own.restocks_today = int_or(tag, "RestocksToday", 0);
    refresh_brain(g, row);
}

// addAdditionalSaveData, behind AbstractVillager's.
void Villagers::write(const Game& g, u32 row, const ai::Mind& m, nbt::Writer& w, bool all) {
    if (const auto fn = above<&ClassHooks::write>(m.type, mobs::kClassVillager)) fn(g, row, m, w, all);
    const VillagerOwn& own = server::own<VillagerOwn>(m, mobs::kClassVillager);
    const i8 food = static_cast<i8>(own.food_level);  // "(byte) foodLevel"
    if (all || food != 0) w.put_byte("FoodLevel", food);
    u32 said = 0;
    for (const Gossips::Entry& e : gossips(g, row).entries())
        said += static_cast<u32>(std::ranges::count_if(e.value, [](i32 v) { return v > 0; }));
    if (all || said != 0) {
        w.begin_list("Gossips", said ? nbt::kCompound : nbt::kEnd, said);
        for (const Gossips::Entry& e : gossips(g, row).entries())
            for (u32 k = 0; k < Gossips::kKinds; ++k) {
                if (e.value[k] <= 0) continue;
                w.begin_compound();
                put_uuid(w, "Target", e.of);
                w.put_string("Type", Gossips::kind(k).name);
                w.put_int("Value", e.value[k]);
                w.end_compound();
            }
    }
    if (all || own.xp != 0) w.put_int("Xp", own.xp);
    if (all || own.last_restock != 0) w.put_long("LastRestock", own.last_restock);
    if (all || own.last_gossip_decay != 0) w.put_long("LastGossipDecay", own.last_gossip_decay);
    if (all || own.restocks_today != 0) w.put_int("RestocksToday", own.restocks_today);
}

// ---------------------------------------------------------------------------- how it goes

// die: "if (source.getEntity() != null) tellWitnessesThatIWasMurdered(murderer); releaseAllPois(); super.die(source)" - all of it
// before a zombie that did it makes another of it (killedEntity is LivingEntity.die's).
void Villagers::die(Game& g, u32 row, const entity::DamageSource& source) {
    if (source.cause != entity::kNoEntity)
        if (const u32 murderer = g.ents_.by_slot(source.cause); murderer != kNone) tell_witnesses(g, row, murderer);
    release_all_pois(g, row);
    if (const auto fn = above<&ClassHooks::die>(g.ents_.type[row], mobs::kClassVillager)) fn(g, row, source);
}

// thunderHit, where it is not peaceful: "convertTo(EntityTypes.WITCH, ConversionParams.single(this, false, false), w -> {
// w.finalizeSpawn(level, level.getCurrentDifficultyAt(w.blockPosition()), CONVERSION, null); w.setPersistenceRequired();
// releaseAllPois(); })". False - nothing came of it -: "super.thunderHit(level, lightningBolt)".
bool Villagers::struck(Game& g, u32 row, u32) {
    if (g.difficulty_ == Difficulty::kPeaceful || !g.can_spawn(entity_type::kWitch) || g.ents_.full()) return false;
    release_all_pois(g, row);  // (first: there will be a witch, and behind that nobody whose places they are)
    const u32 slot = g.convert_mob(row, entity_type::kWitch, false, false);
    if (slot == kNone) return true;  // (it is gone with what it sat on)
    g.finalize_spawn(slot, nullptr, SpawnReason::kConversion);
    if (const u32 witch = g.ents_.by_slot(slot); witch != kNone)
        g.ents_.make_cold(witch).bits |= static_cast<u16>(entity::cold::kPersistent);
    return true;
}

// ---------------------------------------------------------------------------- its tick

// customServerAiStep, behind its brain's tick: whoever traded with it since is thought the better of, it sweats now and then
// while there is a raid about it, and who trades with one that has nothing to sell any more trades no longer.
void Villagers::step(T& t) {
    Game& g = t.g;
    VillagerOwn& own = server::own<VillagerOwn>(t.mind, mobs::kClassVillager);
    if (UNLIKELY(own.has_last_traded)) {
        on_reputation_event(g, t.row, ReputationEvent::kTrade, own.last_traded);
        g.entity_event(t.row, kHappy);
        own.has_last_traded = false;
    }
    if (UNLIKELY(t.next_int(kSweatsOneIn) == 0)) {
        const Raid* const raid = g.raid_at(block_position(g.ents_, t.row));
        if (raid && raid->active && !raid->over()) g.entity_event(t.row, kSweat);
    }
    // "(offers == null || offers.isEmpty()) && isTrading()": null of one that has another trade now (setVillagerData).
    if (UNLIKELY(g.is_trading(t.row))) {
        const Merchant* const m = g.merchants_.find(t.slot);
        if (!m || !m->has_offers || (m->offers.empty() && m->due.empty())) g.set_trading_player(t.row, kNone);
    }
}

// Villager.tick, behind "super.tick()": its head shakes a tick less - and maybeDecayGossip.
bool Villagers::after(Game& g, u32, u32 row, ai::Mind& m) {
    VillagerOwn& own = server::own<VillagerOwn>(m, mobs::kClassVillager);
    const i64 now = static_cast<i64>(g.time_);
    if (own.last_gossip_decay == 0) {
        own.last_gossip_decay = now;
    } else if (UNLIKELY(now >= java_add(own.last_gossip_decay, kGossipDecay))) {
        if (own.gossips) own.gossips->decay();
        own.last_gossip_decay = now;
    }
    const i32 unhappy = g.unhappy_counter(row);
    if (LIKELY(unhappy <= 0)) return false;
    g.set_unhappy_counter(row, unhappy - 1);
    return true;
}

// "isSleeping() ? null : isTrading() ? VILLAGER_TRADE : VILLAGER_AMBIENT"
u32 Villagers::ambient(Game& g, u32 row, const ai::Mind&, u32 sound) {
    if (g.sleeping(row)) return mobs::kNoSound;
    return g.is_trading(row) ? u32{snd::kEntityVillagerTrade} : sound;
}

// ageBoundaryReached: "super.ageBoundaryReached(); refreshBrain(serverLevel)"
void Villagers::aged(Game& g, u32 row, bool) { refresh_brain(g, row); }

// wantsToPickUp: "(itemStack.is(VILLAGER_PICKS_UP) || itemStack.has(VILLAGER_FOOD) || profession.requestedItems().contains(item))
// && getInventory().canAddItem(itemStack)"
Answer Villagers::wants(const Game& g, u32 row, const ItemStack& stack) {
    if (stack.empty()) return Answer::kNo;
    const u32 item = stack.item();
    const std::span<const unsigned short> asks = asks_for(data(g, row).profession);
    if (!base::among(of_villager::kPicksUp, item) && std::ranges::find(asks, item) == asks.end() && food_of(stack) == 0)
        return Answer::kNo;
    const std::span<const ItemStack> has = carried(g, row);
    return answer(has.empty() || item::can_add_to(has, stack));
}

constinit const ClassHooks kHooksVillager = {
    .step = Villagers::step,
    .after = Villagers::after,
    .ambient = Villagers::ambient,
    .hurt_by = Villagers::hurt_by,
    .die = Villagers::die,
    .struck = Villagers::struck,
    .made = Villagers::made,
    .ended = Villagers::ended,
    .finalize = Villagers::finalize,
    .aged = Villagers::aged,
    .can_breed = Villagers::can_breed,
    .offspring = Villagers::offspring,
    .born = Villagers::born,
    .loaded = Villagers::loaded,
    .write = Villagers::write,
    .interact = Villagers::interact,
    .wants = Villagers::wants,
    .pick_up = Villagers::pick_up,
};

}  // namespace server
