// SPDX-License-Identifier: GPL-3.0-or-later
// What a villager does with another, and with a player (server/mobs/villager_brain.hpp): it talks at the bell, shares what it has
// too much of, has a child, plays tag - and follows who trades with it, shows what it would give, and thanks a hero.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows: SocializeAtBell, TradeWithVillager,
// VillagerMakeLove, PlayTagWithOtherKids, LookAndFollowTradingPlayerSink, ShowTradesToPlayer, GiveGiftToHero.
#include <algorithm>
#include <cstdlib>
#include <utility>

#include "item/container.hpp"
#include "server/items/loot.hpp"
#include "server/mobs/villager.hpp"

#include PROTO_GEN_EFFECTS_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_LOOT_HPP

namespace server {

using namespace proto;
using item::ItemStack;
namespace entity_type = proto::gen::entity_type;
namespace poi = world::poi;
namespace profession = proto::gen::villager_profession;

namespace {

constexpr u32 kNone = entity::kNone;
// EntityEvent: what is seen of it - hearts, an angry villager (nowhere to live), hearts as it begins (Animal's IN_LOVE_HEARTS).
constexpr u8 kHearts = 12, kAngry = 13, kLoveBegins = 18;
constexpr float kTowardsEachOther = 0.5f;
constexpr u32 kHand = item::equip::kMainhand;
constexpr float kDropChance = 0.085f;  // DropChances.DEFAULT_EQUIPMENT_DROP_CHANCE

}  // namespace

// ---------------------------------------------------------------------------- SocializeAtBell

// create(), its trigger, one time in a hundred, within four blocks of its bell: it goes to the nearest villager it sees, if that
// is not six blocks off.
bool VillagerMind::socialize(T& t, const Row&, void*) {
    Game& g = t.g;
    if (t.next_int(100) != 0) return false;
    const ai::Memory* const bell = memory(t, mobs::kMemoryMeetingPoint);
    if (!bell || bell->v.global.dimension != g.dimension_ || !Behaviors::near_center(block_of(bell->v.global), t, 4.0))
        return false;
    if (Behaviors::visible_closest(t, [&](u32 row) { return is_villager(g, row); }) == kNone) return false;  // contains
    const u32 who =
        Behaviors::visible_closest(t, [&](u32 row) { return is_villager(g, row) && distance_sqr(g.ents_, row, t.row) <= 32.0; });
    if (who == kNone) return true;
    ai::set_entity(*t.brain, *t.def, mobs::kMemoryInteractionTarget, g.ents_.handle(who));
    Behaviors::set_look_target(t, Behaviors::entity_tracker(g, who, true));
    Behaviors::set_walk_target(t, Behaviors::entity_tracker(g, who, false), 0.3f, 1);
    return true;
}
constinit const BehaviorOps kBehaviorOpsSocializeAtBell = {.can_start = VillagerMind::socialize};

// ---------------------------------------------------------------------------- TradeWithVillager

bool VillagerMind::barter_can_start(T& t, const Row&, void*) {
    return valid_target(t, mobs::kMemoryInteractionTarget, entity_type::kVillager) != kNone;
}
void VillagerMind::barter_start(T& t, const Row&, void* state) {
    BarterState& s = *static_cast<BarterState*>(state);
    const u32 target = entity_in(t, mobs::kMemoryInteractionTarget);
    if (target == kNone) return;
    Behaviors::lock_gaze_and_walk(t, target, kTowardsEachOther, 2);
    // figureOutWhatIAmWillingToTrade: what the other's trade asks for and its own does not
    s.theirs = Villagers::data(t.g, target).profession, s.mine = Villagers::data(t.g, t.row).profession;
    s.any = std::ranges::any_of(Villagers::asks_for(s.theirs), [&](u32 item) {
        const auto own = Villagers::asks_for(s.mine);
        return std::ranges::find(own, item) == own.end();
    });
}

// tick, once they stand together: it is told what the other has heard, and of what it has much half a stack goes to the other -
// food, if that needs any or this is a farmer; a farmer's wheat; and what the other's trade asks for.
void VillagerMind::barter_tick(T& t, const Row&, void* state) {
    const BarterState& s = *static_cast<BarterState*>(state);
    Game& g = t.g;
    u32 target = entity_in(t, mobs::kMemoryInteractionTarget);
    if (target == kNone || distance_sqr(g.ents_, t.row, target) > 5.0) return;
    const u32 its = g.ents_.slot[target];
    Behaviors::lock_gaze_and_walk(t, target, kTowardsEachOther, 2);
    Villagers::gossip(t, target, t.env.game_time);
    target = g.ents_.by_slot(its);
    if (t.row == kNone || target == kNone) return;
    const bool farmer = Villagers::data(g, t.row).profession == profession::kFarmer;
    if (Villagers::has_excess_food(g, t.row) && (farmer || Villagers::wants_more_food(g, target)))
        throw_half(t, its, [](const ItemStack& i) { return Villagers::food_of(i) != 0; });
    if (farmer && t.row != kNone && item::count_of(Villagers::inventory(g, t.row), gen::item::kWheat) > 32)
        throw_half(t, its, [](const ItemStack& i) { return i.item() == gen::item::kWheat; });
    if (s.any && t.row != kNone) {
        const auto theirs = Villagers::asks_for(s.theirs), mine = Villagers::asks_for(s.mine);
        throw_half(t, its, [&](const ItemStack& i) {
            return std::ranges::find(theirs, i.item()) != theirs.end() && std::ranges::find(mine, i.item()) == mine.end();
        });
    }
}
void VillagerMind::barter_stop(T& t, const Row&, void*) { forget(t, mobs::kMemoryInteractionTarget); }
constinit const BehaviorOps kBehaviorOpsTradeWithVillager = {.can_start = VillagerMind::barter_can_start,
                                                             .start = VillagerMind::barter_start,
                                                             .can_still_use = VillagerMind::barter_can_start,
                                                             .tick = VillagerMind::barter_tick,
                                                             .stop = VillagerMind::barter_stop,
                                                             .state_size = sizeof(BarterState)};

// throwHalfStack: of the first stack it is asked about that has more than half of what one may hold the half, else what there is
// beyond twenty-four. (Rows move.)
template <class Pred>
void VillagerMind::throw_half(T& t, u32 target_slot, Pred&& pred) {
    Game& g = t.g;
    const u32 target = g.ents_.by_slot(target_slot);
    if (target == kNone) return;
    for (ItemStack& s : Villagers::inventory(g, t.row)) {
        if (s.empty() || !pred(s)) continue;
        const u32 has = s.count(), of = has > s.max_stack() / 2 ? has / 2 : has > 24 ? has - 24 : 0;
        if (of == 0 && has <= s.max_stack() / 2) continue;
        if (of == 0) return;  // (one that does not stack: half of it is nothing, and further it does not look)
        ItemStack thrown = s.with_count(of);
        s.shrink(of);
        Behaviors::throw_item(g, t.slot, std::move(thrown), {g.ents_.x[target], g.ents_.y[target], g.ents_.z[target]});
        t.row = g.ents_.by_slot(t.slot);
        return;
    }
}

// ---------------------------------------------------------------------------- VillagerMakeLove

bool VillagerMind::breeding_possible(T& t) {  // isBreedingPossible
    const u32 partner = valid_target(t, mobs::kMemoryBreedTarget, entity_type::kVillager);
    return partner != kNone && Villagers::can_breed(t.g, t.row) && Villagers::can_breed(t.g, partner);
}
bool VillagerMind::love_can_start(T& t, const Row&, void*) { return breeding_possible(t); }
void VillagerMind::love_start(T& t, const Row&, void* state) {
    const u32 partner = entity_in(t, mobs::kMemoryBreedTarget);
    if (partner == kNone) return;
    Behaviors::lock_gaze_and_walk(t, partner, kTowardsEachOther, 2);
    t.g.entity_event(partner, kLoveBegins);
    t.g.entity_event(t.row, kLoveBegins);
    static_cast<BirthState*>(state)->at = t.env.game_time + 275 + static_cast<i32>(t.next_int(50));
}
bool VillagerMind::love_can_still_use(T& t, const Row&, void* state) {
    return t.env.game_time <= static_cast<BirthState*>(state)->at && breeding_possible(t);
}
void VillagerMind::love_tick(T& t, const Row&, void* state) {
    Game& g = t.g;
    const u32 partner = entity_in(t, mobs::kMemoryBreedTarget);
    if (partner == kNone || distance_sqr(g.ents_, t.row, partner) > 5.0) return;
    Behaviors::lock_gaze_and_walk(t, partner, kTowardsEachOther, 2);
    if (t.env.game_time >= static_cast<BirthState*>(state)->at) {
        Villagers::eat_and_digest_food(g, t.row);
        Villagers::eat_and_digest_food(g, partner);
        give_birth(t, g.ents_.slot[partner]);
    } else if (t.next_int(35) == 0) {
        g.entity_event(partner, kHearts);
        g.entity_event(t.row, kHearts);
    }
}
void VillagerMind::love_stop(T& t, const Row&, void*) { forget(t, mobs::kMemoryBreedTarget); }
constinit const BehaviorOps kBehaviorOpsVillagerMakeLove = {.can_start = VillagerMind::love_can_start,
                                                            .start = VillagerMind::love_start,
                                                            .can_still_use = VillagerMind::love_can_still_use,
                                                            .tick = VillagerMind::love_tick,
                                                            .stop = VillagerMind::love_stop,
                                                            .state_size = sizeof(BirthState)};

// tryToGiveBirth: a child is born to a bed that nobody has and that this one can get to; it is the child's from then on. With
// none there is none, and they are cross. (Rows move.)
void VillagerMind::give_birth(T& t, u32 target_slot) {
    Game& g = t.g;
    // takeVacantBed: the first the walk comes to, not the nearest
    const auto bed = g.poi_.take(poi::only(poi::kHome), feet(t), 48, [&](u32 type, BlockPos at) {
        ai::Path* const path = ai::nav_create_path(t.way(), t.goer(), t.env, at, poi::kValidRange[type]);
        const bool reached = path && path->reached;
        drop(t, path);
        return reached;
    });
    const u32 partner = g.ents_.by_slot(target_slot);
    if (!bed) {
        g.entity_event(partner, kAngry);
        g.entity_event(t.row, kAngry);
        return;
    }
    const u32 made = partner != kNone ? Villagers::breed(t, partner) : kNone;
    if (made == kNone) {
        g.poi_.release(*bed);
        return;
    }
    const u32 child = g.ents_.by_slot(made);
    ai::Brain* b = nullptr;
    const ai::BrainDef* d = nullptr;
    if (child != kNone && Behaviors::brain_at(g, child, b, d))  // giveBedToChild
        ai::set_global(*b, *d, mobs::kMemoryHome, {{bed->x, bed->y, bed->z}, g.dimension_});
}

// ---------------------------------------------------------------------------- PlayTagWithOtherKids

// whoAreYouChasing: whom that one deals with (a handle); nought: nobody, or it has no brain.
u64 VillagerMind::chases(const Game& g, u32 row) {
    const ai::Mind* const mind = g.mind_of(g.ents_.slot[row]);
    const ai::Brain* const b = mind ? brain_of(*mind) : nullptr;
    const ai::Memory* const m = b ? ai::memory_of(*b, brain_def(b->def), mobs::kMemoryInteractionTarget) : nullptr;
    return m ? m->v.entity : 0;
}

// create(), its trigger, one time in ten, of one that sees other young ones: chased by one of them it runs; else it chases whom
// the fewest of them are after - but not where five are -, or the nearest of them.
bool VillagerMind::play_tag(T& t, const Row&, void*) {
    Game& g = t.g;
    if (t.next_int(10) != 0) return false;
    const ai::Memory* const m = memory(t, mobs::kMemoryVisibleVillagerBabies);
    if (!m) return false;
    const ai::EntityList& friends = m->v.list;
    const u64 me = g.ents_.handle(t.row);
    u32 whom = kNone;
    std::vector<Game::Sensed>& chased = g.sensed_;  // checkHowManyChasersEachFriendHas: who, and by how many (`distance`)
    chased.clear();
    for (u32 i = 0; i < friends.count; ++i) {
        const u32 row = g.ents_.resolve(friends.items[i]);
        if (row == kNone) continue;
        if (whom == kNone) whom = row;
        const u64 after = chases(g, row);
        if (after == me) {
            const ai::PosAsk ask = Goals::pos_ask(t);
            for (u32 j = 0; j < 10; ++j) {
                double pos[3];
                if (!ai::land_random_pos(ask, 20, 8, pos)) continue;
                const BlockPos at{floor_int(pos[0]), floor_int(pos[1]), floor_int(pos[2])};
                if (!g.is_village(at)) continue;
                walk_to(t, at, 0.6f, 0);
                break;
            }
            return true;
        }
        const u32 target = after != 0 ? g.ents_.resolve(after) : kNone;
        if (target == kNone) continue;
        const auto it = std::ranges::find(chased, target, &Game::Sensed::row);
        if (it != chased.end())
            it->distance += 1.0;
        else
            chased.push_back({1.0, target});
    }
    // findSomeoneBeingChased: "sorted(comparingInt(getValue)).filter(count > 0 && count <= MAX_CHASERS_PER_TARGET).findFirst()"
    const auto least = std::ranges::min_element(chased, {}, &Game::Sensed::distance);
    if (least != chased.end() && least->distance <= 5.0) whom = least->row;
    if (whom == kNone) return true;
    ai::set_entity(*t.brain, *t.def, mobs::kMemoryInteractionTarget, g.ents_.handle(whom));  // chaseKid
    Behaviors::set_look_target(t, Behaviors::entity_tracker(g, whom, true));
    Behaviors::set_walk_target(t, Behaviors::entity_tracker(g, whom, false), 0.6f, 1);
    return true;
}
constinit const BehaviorOps kBehaviorOpsPlayTagWithOtherKids = {.can_start = VillagerMind::play_tag};

// ---------------------------------------------------------------------------- LookAndFollowTradingPlayerSink

bool VillagerMind::follow_can_start(T& t, const Row&, void*) {
    const u32 pi = t.g.trading_player(t.row);
    // wasHurtRecently: "hurtTime > 0", which the tick counts down ahead of the brain in vanilla and behind it here
    return pi != kNone && t.g.alive(t.row) && !t.self.in_water && t.g.movers_[t.slot].vitals.hurt_time <= 1 &&
           distance_sqr(t.g.ents_, t.row, pi) <= 16.0;
}
void VillagerMind::follow(T& t, const Row& row, void*) {  // followPlayer
    const u32 pi = t.g.trading_player(t.row);
    if (pi == kNone) return;
    Behaviors::set_walk_target(t, Behaviors::entity_tracker(t.g, pi, false), row.f[0], 2);
    Behaviors::set_look_target(t, Behaviors::entity_tracker(t.g, pi, true));
}
void VillagerMind::follow_stop(T& t, const Row&, void*) {
    forget(t, mobs::kMemoryWalkTarget);
    forget(t, mobs::kMemoryLookTarget);
}
constinit const BehaviorOps kBehaviorOpsLookAndFollowTradingPlayerSink = {.can_start = VillagerMind::follow_can_start,
                                                                          .start = VillagerMind::follow,
                                                                          .can_still_use = VillagerMind::follow_can_start,
                                                                          .tick = VillagerMind::follow,
                                                                          .stop = VillagerMind::follow_stop};

// ---------------------------------------------------------------------------- ShowTradesToPlayer

// displayAsHeldItem, clearHeldItem: "setItemSlot(MAINHAND, stack); setDropChance(MAINHAND, chance)". (It clears it in every tick
// it has nothing to show: what is as it is said to be is not said again.)
void VillagerMind::show(T& t, ItemStack stack, float chance) {
    const entity::Cold* const c = t.g.ents_.cold(t.row);
    if (stack.empty() && (!c || (c->worn[kHand].empty() && c->drop_chance[kHand] == chance))) return;
    t.g.equip_in_world(t.row, kHand, std::move(stack));
    t.g.ents_.make_cold(t.row).drop_chance[kHand] = chance;
}

// findItemsToDisplay: when the player holds something else than when it last looked, what it gives for that. (Vanilla keeps the
// player's stack itself, and one that is used up where it is becomes an empty one without being another: what was shown for it is
// shown on. So it is here, if it is the hand it was and nobody took that stack out of it whole.)
void VillagerMind::look_at_offers(T& t, ShowTradesState& s, u32 target) {
    Game& g = t.g;
    const ItemStack& held = g.equipment(target, kHand);
    const Inventory& inv = g.players_[target].menu.inv;
    const u16 item = held.empty() ? u16{0} : static_cast<u16>(held.item());
    const entity::Handle whose = g.ents_.handle(target);
    if (s.looked && item == 0 && s.whose == whose && s.hand == inv.selected && s.moved == inv.hand_moved) s.held = 0;
    if (s.looked && s.held == item) return;
    s.looked = true, s.held = item, s.whose = whose, s.hand = inv.selected, s.moved = inv.hand_moved;
    s.count = 0;
    if (item == 0) return;
    const item::Offers& offers = *g.offers_of(t.row);
    for (usize i = 0; i < std::min<usize>(offers.size(), 0xFFFF); ++i) {  // updateDisplayItems
        const item::Offer& o = offers[i];
        if (o.out_of_stock() || !(o.a.shown.item() == item || (!o.b.none() && o.b.shown.item() == item))) continue;
        if (s.count == s.cap) {
            s.cap = std::max<u32>(8, s.cap * 2);
            s.shown = static_cast<u16*>(std::realloc(s.shown, s.cap * sizeof(u16)));
            if (!s.shown) std::abort();
        }
        s.shown[s.count++] = static_cast<u16>(i);
    }
    if (s.count == 0) return;
    s.look_time = 900;  // MAX_LOOK_TIME
    show(t, offers[s.shown[0]].result, 0.0f);
}

bool VillagerMind::show_can_start(T& t, const Row&, void*) {
    const u32 target = entity_in(t, mobs::kMemoryInteractionTarget);
    return target != kNone && t.g.ents_.type[target] == entity_type::kPlayer && t.g.alive(t.row) && t.g.alive(target) &&
           !Behaviors::is_baby(t.g, t.row) && distance_sqr(t.g.ents_, t.row, target) <= 17.0;
}
void VillagerMind::show_start(T& t, const Row&, void* state) {
    ShowTradesState& s = *static_cast<ShowTradesState*>(state);
    if (const u32 target = entity_in(t, mobs::kMemoryInteractionTarget); target != kNone)
        Behaviors::set_look_target(t, Behaviors::entity_tracker(t.g, target, true));
    s.cycle = 0, s.index = 0;
    s.look_time = 40;  // STARTING_LOOK_TIME
}
bool VillagerMind::show_can_still_use(T& t, const Row& row, void* state) {
    return static_cast<ShowTradesState*>(state)->look_time > 0 && show_can_start(t, row, state);
}
void VillagerMind::show_tick(T& t, const Row&, void* state) {
    ShowTradesState& s = *static_cast<ShowTradesState*>(state);
    const u32 target = entity_in(t, mobs::kMemoryInteractionTarget);
    if (target == kNone) return;
    Behaviors::set_look_target(t, Behaviors::entity_tracker(t.g, target, true));
    look_at_offers(t, s, target);
    if (s.count == 0) {
        show(t, {}, kDropChance);
        s.look_time = std::min(s.look_time, 40);
    } else if (s.count >= 2 && ++s.cycle >= 40) {  // displayCyclingItems
        s.cycle = 0;
        if (++s.index > static_cast<i32>(s.count) - 1) s.index = 0;
        const item::Offers& offers = *t.g.offers_of(t.row);
        if (const u16 at = s.shown[s.index]; at < offers.size()) show(t, offers[at].result, 0.0f);
    }
    --s.look_time;
}
void VillagerMind::show_stop(T& t, const Row&, void* state) {
    forget(t, mobs::kMemoryInteractionTarget);
    show(t, {}, kDropChance);
    static_cast<ShowTradesState*>(state)->looked = false;
}
void VillagerMind::show_end(void* state) { std::free(static_cast<ShowTradesState*>(state)->shown); }
constinit const BehaviorOps kBehaviorOpsShowTradesToPlayer = {.can_start = VillagerMind::show_can_start,
                                                              .start = VillagerMind::show_start,
                                                              .can_still_use = VillagerMind::show_can_still_use,
                                                              .tick = VillagerMind::show_tick,
                                                              .stop = VillagerMind::show_stop,
                                                              .state_size = sizeof(ShowTradesState),
                                                              .end = VillagerMind::show_end};

// ---------------------------------------------------------------------------- GiveGiftToHero

// getNearestTargetableHero: the player it sees, if that is one.
u32 VillagerMind::hero(T& t) {
    const u32 pi = entity_in(t, mobs::kMemoryNearestVisiblePlayer);
    return pi != kNone && t.g.ents_.effects.has(t.g.ents_.slot[pi], gen::effect::kHeroOfTheVillage) ? pi : kNone;
}
// checkExtraStartConditions: the time until the next gift goes down only while a hero is seen. (MIN_TIME_BETWEEN_GIFTS, 600, is
// what it is made with: GiftState::next_beyond.)
bool VillagerMind::gift_can_start(T& t, const Row&, void* state) {
    GiftState& s = *static_cast<GiftState*>(state);
    if (hero(t) == kNone) return false;
    if (s.next_beyond > -600) {
        --s.next_beyond;
        return false;
    }
    return true;
}
void VillagerMind::gift_start(T& t, const Row&, void* state) {
    GiftState& s = *static_cast<GiftState*>(state);
    s.given = false, s.since = t.env.game_time;
    const u32 pi = hero(t);
    if (pi == kNone) return;
    ai::set_entity(*t.brain, *t.def, mobs::kMemoryInteractionTarget, t.g.ents_.handle(pi));
    Behaviors::set_look_target(t, Behaviors::entity_tracker(t.g, pi, true));
}
bool VillagerMind::gift_can_still_use(T& t, const Row&, void* state) {
    return !static_cast<GiftState*>(state)->given && hero(t) != kNone;
}
void VillagerMind::gift_tick(T& t, const Row&, void* state) {
    GiftState& s = *static_cast<GiftState*>(state);
    Game& g = t.g;
    const u32 pi = hero(t);
    if (pi == kNone) return;
    const ai::Tracker eyes = Behaviors::entity_tracker(g, pi, true);
    const BlockPos there{floor_int(g.ents_.x[pi]), floor_int(g.ents_.y[pi]), floor_int(g.ents_.z[pi])};
    if (!closer(feet(t), there, 5.0)) return Behaviors::walk_and_look_at(t, eyes, 0.5f, 5);  // THROW_GIFT_AT_DISTANCE
    Behaviors::set_look_target(t, eyes);
    if (t.env.game_time - s.since <= 20) return;  // TIME_TO_DELAY_FOR_HEAD_TO_FINISH_TURNING
    s.given = true;
    throw_gift(t, g.ents_.slot[pi]);
}
void VillagerMind::gift_stop(T& t, const Row&, void* state) {
    static_cast<GiftState*>(state)->next_beyond = static_cast<i32>(t.next_int(6001));
    for (const u32 of : {u32{mobs::kMemoryInteractionTarget}, u32{mobs::kMemoryWalkTarget}, u32{mobs::kMemoryLookTarget}})
        forget(t, of);
}
constinit const BehaviorOps kBehaviorOpsGiveGiftToHero = {.can_start = VillagerMind::gift_can_start,
                                                          .start = VillagerMind::gift_start,
                                                          .can_still_use = VillagerMind::gift_can_still_use,
                                                          .tick = VillagerMind::gift_tick,
                                                          .stop = VillagerMind::gift_stop,
                                                          .state_size = sizeof(GiftState)};

// throwGift: what its trade's table gives - a young one's its own (dropFromGiftLootTable) - at the hero's feet. (Rows move.)
void VillagerMind::throw_gift(T& t, u32 target_slot) {
    static constexpr u16 kGifts[] = {
#define VILLAGER_GIFT(who) gen::loot::kGift##who,
        VILLAGER_GIFTS(VILLAGER_GIFT)
#undef VILLAGER_GIFT
    };
    Game& g = t.g;
    const u32 trade = Villagers::data(g, t.row).profession;
    const u32 table = Behaviors::is_baby(g, t.row) ? gen::loot::kGiftBaby
                      : trade < std::size(kGifts)  ? kGifts[trade]
                                                   : gen::loot::kGiftUnemployed;
    loot::Drop drops[loot::kMaxDrops];
    const u32 n = g.mob_loot(t.row, table, nullptr, drops);
    for (u32 i = 0; i < n; ++i) {
        const u32 target = g.ents_.by_slot(target_slot);
        if (drops[i].count <= 0 || target == kNone) continue;
        Behaviors::throw_item(g, t.slot, loot::stack_of(drops[i]).with_count(static_cast<u32>(drops[i].count)),
                              {g.ents_.x[target], g.ents_.y[target], g.ents_.z[target]});
    }
    t.row = g.ents_.by_slot(t.slot);
}

}  // namespace server
