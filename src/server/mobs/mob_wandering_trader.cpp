// SPDX-License-Identifier: GPL-3.0-or-later
// The wandering trader (net.minecraft.world.entity.npc.wanderingtrader.WanderingTrader, 26.3), each function by the method it
// follows. That it sells is merchants.cpp's (AbstractVillager; docs/conventions/trading.md), what brings it is
// spawner_trader.cpp's, and what its two llamas do for it mob_llama.cpp's.
//   UseItemGoal                 it drinks: not to be seen by night, and to be seen again by day
//   TradeWithPlayerGoal         it stands still while it trades - and whatever ends that ends the trade
//   LookAtTradingPlayerGoal     ...and looks at whom it trades with
//   InteractGoal                a LookAtPlayerGoal that stands still for it
//   WanderToPositionGoal        it goes where whoever brought it said
//   mobInteract, updateTrades, rewardTradeXp, getAmbientSound, getConsumeSound, maybeDespawn, its tag
#include <algorithm>
#include <cmath>

#include "item/food.hpp"
#include "nbt/nbt.hpp"
#include "server/items/trades.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/save/tag_values.hpp"

#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace it = proto::gen::item;
namespace snd = proto::gen::sound;
namespace equip = item::equip;

namespace {
constexpr u32 kNone = entity::kNone;
constexpr u32 kPotion = 0, kMilk = 1;  // (the row's `n`: which of the two it drinks)
}  // namespace

struct WanderingTrader;
template <>
struct ClassCode<WanderingTrader> {
    using T = Game::MobTick;
    using Row = mobs::GoalRow;

    static WanderingTraderOwn& of(ai::Mind& m) { return own<WanderingTraderOwn>(m, mobs::kClassWanderingTrader); }
    static const WanderingTraderOwn& of(const ai::Mind& m) { return own<WanderingTraderOwn>(m, mobs::kClassWanderingTrader); }

    // ---- UseItemGoal

    // "level().isDarkOutside() && !isInvisible()", "level().isBrightOutside() && isInvisible()" - where time stands still it is
    // neither. (What it drank shows in the next tick, ahead of the entities: ServerEntity.sendChanges, updateDataBeforeSync,
    // LivingEntity.updateDirtyEffects. It takes thirty-two ticks, so what it began as its goals looked is done as they look
    // again: they find it as it was, and it takes another. Vanilla's drinks twice.)
    static bool drink_can_use(T& t, const Row& row, void*) {
        const bool unseen = (t.g.ents_.shared_flags[t.row] >> entity::shared_flag::kInvisible) & 1;
        return row.n == kPotion ? !unseen && t.g.dark_outside() : unseen && t.g.bright_outside();
    }
    static bool drink_can_continue(T& t, const Row&, void*) { return t.g.mob_uses(t.row); }
    static void drink_start(T& t, const Row& row, void*) {
        t.g.equip_in_world(t.row, equip::kMainhand,
                           row.n == kPotion ? item::potion_stack(it::kPotion, mobs::trader::kInvisibilityPotion)
                                            : ItemStack(it::kMilkBucket, 1));
        t.g.mob_start_using(t.row, t.mind, 0);
    }
    // "setItemSlot(MAINHAND, ItemStack.EMPTY); playSound(finishUsingSound, 1.0f, random.nextFloat() * 0.2f + 0.9f)"
    static void drink_stop(T& t, const Row& row, void*) {
        Game& g = t.g;
        g.equip_in_world(t.row, equip::kMainhand, {});
        const float pitch = t.next_float() * 0.2f + 0.9f;
        if (g.silent(t.row)) return;
        g.play_sound(row.n == kPotion ? snd::kEntityWanderingTraderDisappeared : snd::kEntityWanderingTraderReappeared,
                     gen::physics::kEntity[t.mind.type].sound_source, g.ents_.x[t.row], g.ents_.y[t.row], g.ents_.z[t.row], 1.0f,
                     pitch);
    }

    // ---- TradeWithPlayerGoal

    // "isAlive(), !isInWater(), onGround(), !wasHurtRecently()", and whom it trades with within four blocks. (wasHurtRecently:
    // "hurtTime > 0" - which vanilla counts down in the base tick, ahead of the goals, and this server behind the thought,
    // Game::tick_vitals: there is one more of it here.)
    static bool trade_can_use(T& t, const Row&, void*) {
        const Game& g = t.g;
        const u32 pi = g.trading_player(t.row);
        if (LIKELY(pi == kNone)) return false;
        if (!g.alive(t.row) || t.self.in_water || !t.self.on_ground || g.movers_[t.slot].vitals.hurt_time > 1) return false;
        const double dx = t.self.x - g.ents_.x[pi], dy = t.self.y - g.ents_.y[pi], dz = t.self.z - g.ents_.z[pi];
        return !(dx * dx + dy * dy + dz * dz > 16.0);
    }
    static void trade_start(T& t, const Row&, void*) { ai::nav_stop(t.way().nav, t.env.pool); }
    static void trade_stop(T& t, const Row&, void*) { t.g.set_trading_player(t.row, kNone); }

    // ---- LookAtTradingPlayerGoal: "if (isTrading()) { lookAt = getTradingPlayer(); return true; }"

    static bool look_can_use(T& t, const Row&, void* state) {
        const u32 pi = t.g.trading_player(t.row);
        if (LIKELY(pi == kNone)) return false;
        static_cast<LookAtState*>(state)->look_at = t.g.ents_.handle(pi);
        return true;
    }

    // ---- WanderingTrader.WanderToPositionGoal

    // isTooFarAway: "!pos.closerToCenterThan(trader.position(), distance)"
    static bool too_far(const T& t, const WanderingTraderOwn& o, double distance) {
        const double dx = static_cast<double>(o.target[0]) + 0.5 - t.self.x,
                     dy = static_cast<double>(o.target[1]) + 0.5 - t.self.y,
                     dz = static_cast<double>(o.target[2]) + 0.5 - t.self.z;
        return !(dx * dx + dy * dy + dz * dz < distance * distance);
    }
    static bool wander_can_use(T& t, const Row& row, void*) {
        const WanderingTraderOwn& o = of(t.mind);
        return UNLIKELY(o.wanders) && too_far(t, o, static_cast<double>(row.f[0]));
    }
    // (`navigation`, the field: its own, whatever it sits on.)
    static void wander_stop(T& t, const Row&, void*) {
        of(t.mind).wanders = false;
        ai::nav_stop(t.mind.nav, t.env.pool);
    }
    // Ten blocks at a time, whenever the last way is walked, or none was found - and from ten blocks off to the corner of the
    // block itself.
    static void wander_tick(T& t, const Row& row, void*) {
        const WanderingTraderOwn& o = of(t.mind);
        if (!o.wanders || !t.mind.nav.done()) return;
        double to[3] = {static_cast<double>(o.target[0]), static_cast<double>(o.target[1]), static_cast<double>(o.target[2])};
        if (too_far(t, o, 10.0)) {
            const double at[3] = {t.self.x, t.self.y, t.self.z};
            const double dir[3] = {to[0] - at[0], to[1] - at[1], to[2] - at[2]};
            const double length =
                std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);  // (Vec3.normalize: ten and more)
            for (u32 a = 0; a < 3; ++a) to[a] = dir[a] / length * 10.0 + at[a];
        }
        ai::nav_move_to(t.mind, t.self, t.env, to[0], to[1], to[2], 1, row.speed);
    }

    // ---- what else its class says

    // mobInteract: the egg of a villager is AgeableMob's to answer, and so is one that is dead, trades already or is young. With
    // nothing to sell the click is taken all the same.
    static bool interact(Game& g, u32 pi, u32 row, u32 hand, Game::Used& used) {
        const auto& p = g.players_[pi];
        const ItemStack& held = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
        if (!held.empty() && held.item() == it::kVillagerSpawnEgg) return false;
        const entity::Cold* const c = g.ents_.cold(row);
        if (!g.alive(row) || g.is_trading(row) || (c && g.is_small(row, *c))) return false;
        used = Game::Used::kSuccessServer;
        // "if (hand == InteractionHand.MAIN_HAND) player.awardStat(Stats.TALKED_TO_VILLAGER)", whether it sells anything or not
        bool talks;
        const bool ready = g.offers_ready(pi, row, hand, talks);
        if (talks) g.award_stat(pi, stat::gen::kTalkedToVillager);
        if (!ready) return true;
        if (g.offers_of(row)->empty()) {
            used = Game::Used::kConsume;
            return true;
        }
        g.set_trading_player(row, pi);
        g.open_trading_screen(pi, row);
        return true;
    }

    static u32 ambient(Game& g, u32 row, const ai::Mind&, u32 sound) {
        return g.is_trading(row) ? snd::kEntityWanderingTraderTrade : sound;
    }
    static u32 consumes(const Game&, u32, const ItemStack& stack) {
        return stack.item() == it::kMilkBucket ? snd::kEntityWanderingTraderDrinkMilk : snd::kEntityWanderingTraderDrinkPotion;
    }

    // aiStep: "super.aiStep(); maybeDespawn()" - "if (despawnDelay > 0 && !isTrading() && --despawnDelay == 0) discard()".
    static bool after(Game& g, u32 slot, u32 row, ai::Mind& m) {
        WanderingTraderOwn& o = of(m);
        if (o.despawn_delay <= 0 || g.is_trading(row)) return false;
        if (--o.despawn_delay == 0) g.remove_entity(slot);
        return false;
    }
    static bool under_way(const Game&, u32, const ai::Mind& m) {
        return own<WanderingTraderOwn>(m, mobs::kClassWanderingTrader).despawn_delay > 0;
    }
    static void goes_on(T& t) { after(t.g, t.slot, t.row, t.mind); }

    // readAdditionalSaveData, behind AbstractVillager's: "despawnDelay = getIntOr("DespawnDelay", 0); wanderTarget =
    // read("wander_target", BlockPos.CODEC).orElse(null); setAge(Math.max(0, getAge()))".
    static void loaded(Game& g, u32 row, ai::Mind& m, const nbt::Tag& tag) {
        const u32 slot = g.ents_.slot[row];
        above<&ClassHooks::loaded>(m.type, mobs::kClassWanderingTrader)(g, row, m, tag);
        WanderingTraderOwn& o = of(m);
        o.despawn_delay = int_or(tag, "DespawnDelay", 0);
        o.wanders = three_ints(tag.get("wander_target"), o.target);
        if ((row = g.ents_.by_slot(slot)) != kNone && g.age_of(row) < 0) g.set_age(row, 0, true);
    }
    static void write(const Game& g, u32 row, const ai::Mind& m, nbt::Writer& w, bool all) {
        above<&ClassHooks::write>(m.type, mobs::kClassWanderingTrader)(g, row, m, w, all);
        const WanderingTraderOwn& o = of(m);
        if (all || o.despawn_delay != 0) w.put_int("DespawnDelay", o.despawn_delay);
        if (o.wanders) w.put_int_array("wander_target", o.target);
    }
};

constinit const ClassHooks kHooksWanderingTrader = {
    .after = ClassCode<WanderingTrader>::after,
    .under_way = ClassCode<WanderingTrader>::under_way,
    .goes_on = ClassCode<WanderingTrader>::goes_on,
    .ambient = ClassCode<WanderingTrader>::ambient,
    .loaded = ClassCode<WanderingTrader>::loaded,
    .write = ClassCode<WanderingTrader>::write,
    .interact = ClassCode<WanderingTrader>::interact,
    .consumes = ClassCode<WanderingTrader>::consumes,
};

constinit const GoalOps kGoalOpsUseItem = {
    .can_use = ClassCode<WanderingTrader>::drink_can_use,
    .can_continue = ClassCode<WanderingTrader>::drink_can_continue,
    .start = ClassCode<WanderingTrader>::drink_start,
    .stop = ClassCode<WanderingTrader>::drink_stop,
};
constinit const GoalOps kGoalOpsTradeWithPlayer = {
    .can_use = ClassCode<WanderingTrader>::trade_can_use,
    .start = ClassCode<WanderingTrader>::trade_start,
    .stop = ClassCode<WanderingTrader>::trade_stop,
};
constinit const GoalOps kGoalOpsLookAtTradingPlayer = {
    .can_use = ClassCode<WanderingTrader>::look_can_use,
    .can_continue = Goals::look_at_player_can_continue,
    .start = Goals::look_at_player_start,
    .stop = Goals::look_at_player_stop,
    .tick = Goals::look_at_player_tick,
    .state_size = sizeof(LookAtState),
};
constinit const GoalOps kGoalOpsInteract = {
    .can_use = Goals::look_at_player_can_use,
    .can_continue = Goals::look_at_player_can_continue,
    .start = Goals::look_at_player_start,
    .stop = Goals::look_at_player_stop,
    .tick = Goals::look_at_player_tick,
    .state_size = sizeof(LookAtState),
};
constinit const GoalOps kGoalOpsWanderToPosition = {
    .can_use = ClassCode<WanderingTrader>::wander_can_use,
    .stop = ClassCode<WanderingTrader>::wander_stop,
    .tick = ClassCode<WanderingTrader>::wander_tick,
};

// ---------------------------------------------------------------------------- what it is to the others

// getDespawnDelay, of whoever leads one of its llamas (TraderLlama.maybeDespawn).
i32 Game::trader_stays(u32 row) const {
    const ai::Mind* const m = mind_of(ents_.slot[row]);
    return m && is_a(*m, mobs::kClassWanderingTrader) ? own<WanderingTraderOwn>(*m, mobs::kClassWanderingTrader).despawn_delay
                                                      : 0;
}

// "setDespawnDelay(ticks); setWanderTarget(to)", of one that was just brought (WanderingTraderSpawner.spawn).
void Game::trader_sent(u32 row, i32 ticks, BlockPos to) {
    ai::Mind* const m = mind_of(ents_.slot[row]);
    if (!m || !is_a(*m, mobs::kClassWanderingTrader)) return;
    WanderingTraderOwn& o = own<WanderingTraderOwn>(*m, mobs::kClassWanderingTrader);
    o.despawn_delay = ticks;
    o.wanders = true;
    o.target[0] = to.x, o.target[1] = to.y, o.target[2] = to.z;
}

// updateTrades: what it buys, what is rare of what it sells, what is not.
void Game::trader_update_trades(u32 row) {
    for (u32 i = 0; i < trades::kWanderingSets; ++i) add_offers(row, trades::wandering_set(i));
}

// rewardTradeXp: "if (offer.shouldRewardExp()) level().addFreshEntity(new ExperienceOrb(level(), getX(), getY() + 0.5, getZ(), 3
// + random.nextInt(4)))" - for whoever is there to pick it up.
void Game::trader_rewards(u32 row, const item::Offer& offer) {
    if (!offer.reward_exp) return;
    const i32 xp = 3 + static_cast<i32>(random_int(4));
    spawn_orb(ents_.x[row], ents_.y[row] + 0.5, ents_.z[row], xp);
}

}  // namespace server
