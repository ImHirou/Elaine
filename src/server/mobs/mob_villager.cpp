// SPDX-License-Identifier: GPL-3.0-or-later
// The villager (26.3: Villager), but for its Brain (server/mobs/villager_brain*). Read method by method; the name of each
// function is its method's, and villager.hpp says who calls it.
//
// What is another here than in vanilla:
//   * what it has heard is told in the order it was heard in, not in a hash map's (gossips.hpp);
//   * a place it holds in another dimension is not given back (release_poi): that index is another thread's.
//
// NOT here yet, each a method of its class that has its word in tools/mcgen/mobs/villager.py: a hand on it, its trades and its
// levels, what a blow and its death do to what others think, its tag, a bolt, how it is made.
#include "server/mobs/villager.hpp"

#include <algorithm>
#include <utility>

#include "base/among.hpp"
#include "item/codec.hpp"
#include "item/container.hpp"
#include "proto/wire.hpp"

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
constexpr u8 kHearts = 12;                // EntityEvent.VILLAGER_HEARTS
constexpr double kGolemTalkReach = 10.0;  // HOW_FAR_AWAY_TO_TALK_TO_OTHER_VILLAGERS_ABOUT_GOLEMS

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

// ---------------------------------------------------------------------------- its trade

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
        // resetNumberOfRestocks: catchUpDemand - "resetUses" of every offer, then updateDemand as often as it did not restock.
        // (In one step: of an offer that was sold no more each time takes away its maxUses, and a tag may say of `RestocksToday`
        // that two thousand million are missing.)
        if (const i32 missed = java_sub(2, own->restocks_today); missed > 0) {
            for (item::Offer& o : *g.offers_of(row)) o.uses = 0, o.demand = java_sub(o.demand, java_mul(missed, o.max_uses));
            if (const u32 pi = g.trading_player(row); pi != kNone) update_special_prices(g, row, pi);
        }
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
    const ai::Place at = m->v.global;
    if (at.dimension != g.dimension_) return;
    const poi::Types held = memory == mobs::kMemoryHome               ? poi::only(poi::kHome)
                            : memory == mobs::kMemoryJobSite          ? poi::Types{poi::kHeldJobSite[data(g, row).profession]}
                            : memory == mobs::kMemoryPotentialJobSite ? poi::Types{poi::tag::kAcquirableJobSite}
                                                                      : poi::only(poi::kMeeting);
    const BlockPos pos{at.pos[0], at.pos[1], at.pos[2]};
    if (g.poi_.exists(pos, held)) g.poi_.release(pos);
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

// ---------------------------------------------------------------------------- its hooks

// Its constructor: "getNavigation().setCanOpenDoors(true); setCanFloat(true); setRequiredPathLength(48.0f)". (And
// "setCanPickUpLoot(true)", which its tag says otherwise where it has none: with how it is made.)
void Villagers::made(Game& g, ai::Mind& m) {
    m.nav.can_open_doors = true;
    m.nav.can_float = m.steer.floats = true;
    ai::nav_set_required_length(m.nav, 48.0f, static_cast<float>(g.ents_.attrs.value(m.slot, entity::attr::kFollowRange)));
}
void Villagers::ended(ai::Mind& m) {
    VillagerOwn& own = server::own<VillagerOwn>(m, mobs::kClassVillager);
    delete std::exchange(own.gossips, nullptr);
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
    .after = Villagers::after,
    .ambient = Villagers::ambient,
    .made = Villagers::made,
    .ended = Villagers::ended,
    .aged = Villagers::aged,
    .can_breed = Villagers::can_breed,
    .offspring = Villagers::offspring,
    .born = Villagers::born,
    .wants = Villagers::wants,
};

}  // namespace server
