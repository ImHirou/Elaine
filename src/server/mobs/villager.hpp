// SPDX-License-Identifier: GPL-3.0-or-later
// A villager, as its Brain and the rest of the game ask it (26.3: Villager, VillagerData, VillagerProfession, InventoryCarrier,
// ReputationEventHandler): one function a method of the class, under its name. What it thinks - its behaviours, its sensors,
// which activity it is at - is server/mobs/villager_brain*'s, which call these; what it sells is server/mobs/merchants.hpp's
// (`Game::offers_of(row)`, `trading_player(row)`), whose places are the index's (`Game::poi_`, docs/conventions/villages.md).
//
//   Villagers::restock(g, row);
//
// `row` is a villager's. One that has no mind answers as one of which nothing was said (nothing eaten, nothing heard).
//
// Those that are given a MobTick may make an entity (an iron golem, a child): `t.row` is asked for again behind them, and every
// other row their caller holds has to be asked for again by its slot. The others make and remove none.
//
// Where vanilla has it elsewhere already: isSleeping is `g.sleeping(row)`, getAge `g.age_of(row)` (setAge `g.set_age`), isBaby
// `Behaviors::is_baby`, level.getGameTime() `t.env.game_time` (`g.time_`), broadcastEntityEvent `g.entity_event(row, id)`.
#pragma once

#include <span>

#include "server/mobs/class_hooks.hpp"
#include "server/mobs/gossips.hpp"
#include "server/mobs/merchants.hpp"

// u32 villager_brain(u32 profession, bool baby): which brain of its class's (mobs::kBrainVillager and those behind it) one of
// this trade and age has - what Villager.registerBrainGoals and the packages it is made of go by. Its Brain's file.
#if __has_include("server/mobs/villager_brain.hpp")
#include "server/mobs/villager_brain.hpp"
#else
namespace server {
inline u32 villager_brain(u32, bool) { return proto::gen::mobs::kNoBrain; }  // (no brain yet: no villager has a mind)
}  // namespace server
#endif

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

// VillagerData: which kind of villager (gen::villager_type), of which trade (gen::villager_profession), how far in it. The level
// is one at least and may be any int above that: a tag says it.
struct VillagerData {
    u8 type = entity::kPlainsVillager, profession = proto::gen::villager_profession::kNone;
    i32 level = 1;
    bool operator==(const VillagerData&) const = default;
};
inline constexpr i32 kMaxVillagerLevel = 5;  // VillagerData.MAX_VILLAGER_LEVEL

// ReputationEventType: what somebody did, to the villager that hears of it.
enum class ReputationEvent : u8 { kZombieVillagerCured, kGolemKilled, kVillagerHurt, kVillagerKilled, kTrade };

struct Villager;
template <>
struct ClassCode<Villager> {
    using T = Game::MobTick;

    // ---- what it is
    static VillagerData data(const Game& g, u32 row);  // getVillagerData
    // setVillagerData. Another trade: "offers = null" - the next who asks for them has new ones made. (Whoever changes it as the
    // jar does asks for its brain anew behind it: refresh_brain.)
    static void set_data(Game& g, u32 row, const VillagerData& to);
    // "setVillagerData(getVillagerData().withProfession(..))"
    static void set_profession(Game& g, u32 row, u32 profession);
    static i32 xp(const Game& g, u32 row);  // getVillagerXp, setVillagerXp
    static void set_xp(Game& g, u32 row, i32 xp);
    // VillagerProfession.requestedItems: the items its trade asks others for; secondaryPoi: the blocks about its workplace it
    // minds; by the profession. heldJobSite and acquirableJobSite: poi::kHeldJobSite[p], poi::kAcquirableJobSite[p].
    static std::span<const unsigned short> asks_for(u32 profession);
    static std::span<const unsigned short> minds(u32 profession);
    // refreshBrain: the brain of its trade and age (villager_brain above), made anew, with what a tag keeps of the old one. In
    // its own brain's tick it waits for the end of that (Game::change_brain).
    static void refresh_brain(Game& g, u32 row);

    // ---- what is heard of it: playWorkSound (its trade's; nothing of none and of a nitwit), playCelebrateSound
    static void play_work_sound(Game& g, u32 row);
    static void play_celebrate_sound(Game& g, u32 row);

    // ---- what it carries: getInventory, eight stacks. SimpleContainer's methods are item/container.hpp's functions over them.
    // Good until anything is made. (What it took up is added by its `pick_up` hook, what it wants by `wants`.)
    static std::span<item::ItemStack, Merchant::kInventory> inventory(Game& g, u32 row);
    static i32 food_of(const item::ItemStack& stack);  // "get(DataComponents.VILLAGER_FOOD)": its nutrition; nought: it has none
    static i32 food_points(const Game& g, u32 row);    // countFoodPointsInInventory
    static bool wants_more_food(const Game& g, u32 row);
    static bool has_excess_food(const Game& g, u32 row);
    static bool has_farm_seeds(const Game& g, u32 row);
    static void eat_and_digest_food(Game& g, u32 row);

    // ---- its young
    static bool can_breed(const Game& g, u32 row);  // canBreed: fed, awake, of an age of nought
    // getBreedOffspring(level, partner), and what VillagerMakeLove.breed does with it: both parents wait five minutes, and the
    // child is in the level where this one stands, a day from grown, of no trade, of its biome's kind or of one of theirs, with
    // event 12 on it. Its slot; kNone: there is no room for one. (Its bed is its brain's to give: giveBedToChild.)
    static u32 breed(T& t, u32 partner);

    // ---- what it thinks of whom
    static i32 reputation(const Game& g, u32 row, const Uuid& of);  // getPlayerReputation, of whoever has that UUID
    static const Gossips& gossips(const Game& g, u32 row);          // getGossips
    // gossip(level, target, timestamp): what the other has heard is told on, once a minute for either - and the two of them may
    // see to an iron golem.
    static void gossip(T& t, u32 target, i64 time);
    // ServerLevel.onReputationEvent(type, source, this): onReputationEventFrom. `of`: the source's UUID.
    static void on_reputation_event(Game& g, u32 row, ReputationEvent event, const Uuid& of);
    static void tell_witnesses(Game& g, u32 row, u32 murderer);  // tellWitnessesThatIWasMurdered

    // ---- a hand on it: setUnhappy, startTrading (docs/conventions/trading.md)
    static void set_unhappy(Game& g, u32 row);
    static void start_trading(Game& g, u32 row, u32 pi);

    // ---- its trade, beside its offers. updateTrades - what it comes to sell on its level, and what is behind that once it is
    // there -, rewardTradeXp with shouldIncreaseLevel and increaseMerchantCareer: its row of kMerchants calls them
    // (merchants.cpp).
    static void update_trades(Game& g, u32 row);
    static void trades_updated(Game& g, u32 row);
    static void reward_trade_xp(Game& g, u32 row, const item::Offer& sold);
    static bool should_increase_level(const Game& g, u32 row);
    static void increase_merchant_career(Game& g, u32 row);
    // shouldRestock(level), to be asked by WorkAtPoi.start and by nobody else: it counts the day it is asked on.
    static bool should_restock(Game& g, u32 row);
    static void restock(Game& g, u32 row);
    static void catch_up_demand(item::Offers& offers, i32 missed);  // what it did not restock yesterday, as it is asked today
    // updateSpecialPrices(player): what it lets them off for what it thinks of them, and a hero of its village; whoever trades is
    // shown it.
    static void update_special_prices(Game& g, u32 row, u32 pi);

    // ---- its places: releasePoi(memory type) - mobs::kMemoryHome, kMemoryJobSite, kMemoryPotentialJobSite, kMemoryMeetingPoint:
    // the ticket its memory stands for is given back, if what is there is still what it held - in whichever dimension that is, in
    // another a loop later (Game::release_place). The memory stays: whoever calls it erases it. And all four of them.
    static void release_poi(Game& g, u32 row, u32 memory);
    static void release_all_pois(Game& g, u32 row);

    // ---- an iron golem
    // wantsToSpawnGolem: it has slept within a day, and seen no golem of late.
    static bool wants_to_spawn_golem(const Game& g, u32 row);
    // spawnGolemIfNeeded(level, timestamp, villagersNeededToAgree): so many of those about it have to want one too
    static void spawn_golem_if_needed(T& t, u32 needed);
    static void golem_detected(Game& g, u32 row);  // GolemSensor.golemDetected

    // stopSleeping, what it does behind LivingEntity's: it remembers when it woke. Whoever wakes one calls it (its Brain's, and
    // AbstractBedBlock.kickVillagerOutOfBed).
    static void woke(Game& g, u32 row);

    // ---- its hooks (kHooksVillager, mob_villager.cpp), in the order of ClassHooks
    static void step(T& t);                                                 // customServerAiStep
    static bool after(Game& g, u32 slot, u32 row, ai::Mind& m);             // tick
    static u32 ambient(Game& g, u32 row, const ai::Mind& m, u32 sound);     // getAmbientSound
    static void hurt_by(Game& g, u32 row, u32 by);                          // setLastHurtByMob
    static void die(Game& g, u32 row, const entity::DamageSource& source);  // die
    static bool struck(Game& g, u32 row, u32 bolt);                         // thunderHit
    static void made(Game& g, ai::Mind& m);                                 // its constructor
    static void ended(ai::Mind& m);
    static void finalize(Game& g, u32 slot, SpawnGroup& group, SpawnReason reason);  // finalizeSpawn
    static void aged(Game& g, u32 row, bool was_baby);                               // ageBoundaryReached
    static bool offspring(Game& g, u32 row, u32 partner, Game::Offspring& young);    // getBreedOffspring
    static void born(Game& g, u32 row, const Game::Offspring& young);
    static void loaded(Game& g, u32 row, ai::Mind& m, const nbt::Tag& tag);                  // readAdditionalSaveData
    static void write(const Game& g, u32 row, const ai::Mind& m, nbt::Writer& w, bool all);  // addAdditionalSaveData
    static bool interact(Game& g, u32 pi, u32 row, u32 hand, Game::Used& used);              // mobInteract
    static Answer wants(const Game& g, u32 row, const item::ItemStack& stack);               // wantsToPickUp
    static bool pick_up(Game& g, u32 slot, u32 lies);                                        // pickUpItem

    static std::span<const item::ItemStack> carried(const Game& g, u32 row);  // its eight - or none, of one that never had any

  private:
    static VillagerOwn* own_of(const Game& g, u32 row);  // null: it has no mind
    static Gossips& heard(VillagerOwn& own);
    static void update_demand(Game& g, u32 row);
};
using Villagers = ClassCode<Villager>;

}  // namespace server
