// SPDX-License-Identifier: GPL-3.0-or-later
// PiglinAi and PiglinBruteAi (net.minecraft.world.entity.monster.piglin, 26.3): what a piglin and a brute remember, ask and do,
// for the two files that are theirs - mob_piglins.cpp, which has their classes and most of this, and behaviors_piglins.cpp,
// their sensors and the behaviours nobody else has. The rest of the game knows piglins.hpp.
//
// A function here is over a tick of whichever of them it is about (Game::MobTick): its own, or that of another one which is told
// something - `told` makes it. What makes an item or removes somebody moves rows: `t.row` is asked for again behind it, and who
// else is meant goes by their handle.
#pragma once

#include <span>

#include "item/stack.hpp"
#include "server/mobs/behaviors.hpp"
#include "server/mobs/class_hooks.hpp"

namespace server {

struct Piglin;
template <>
struct ClassCode<Piglin> {
    using Row = mobs::BehaviorRow;
    using T = Game::MobTick;
    using ItemStack = item::ItemStack;

    // ---- what is asked
    static bool has(const T& t, u32 memory) { return ai::has_memory(*t.brain, *t.def, memory); }
    static u32 remembered(const T& t, u32 memory);    // whom a memory of an entity is of; kNone: nobody, or gone
    static i32 between(T& t, const i32 (&range)[2]);  // UniformInt.sample
    static bool adult(const Game& g, u32 row) { return !Behaviors::is_baby(g, row); }
    static bool can_hunt(const Game& g, u32 row);
    static bool can_be_hunted(const Game& g, u32 row);  // Hoglin.canBeHunted
    static bool zombified(u32 type);
    static bool near_zombified(const T& t);
    static bool dances(const Game& g, u32 row);
    static bool rides(const T& t) { return t.g.is_passenger(t.row); }
    static bool has_crossbow(const T& t);  // PiglinAi.hasCrossbow: "body.isHolding(Items.CROSSBOW)"
    static bool safe_armor(const Game& g, u32 row);
    static bool holds_loved(const Game& g, u32 who);    // isPlayerHoldingLovedItem
    static bool off_hand_free(const Game& g, u32 row);  // isNotHoldingLovedItemInOffHand
    static bool converting(const Game& g, u32 row);
    static bool hoglins_outnumber(const T& t);
    static bool wants_to_dance(const T& t, u32 killed);
    static bool wants_to_stop_fleeing(const T& t);
    static bool wants_to_stop_riding(const T& t, u32 ridden);
    static u32 find_target(T& t);        // PiglinAi.findNearestValidAttackTarget
    static u32 find_brute_target(T& t);  // PiglinBruteAi's

    // ---- whom it is angry at, and whom it flees from
    static T told(Game& g, u32 row, ai::Mind& m);
    static constexpr i32 kTimeBetweenHunts[2] = {600, 2400};  // PiglinAi.TIME_BETWEEN_HUNTS: TimeUtil.rangeOfSeconds(30, 120)
    // dontKillAnyMoreHoglinsForAWhile: of itself, or of another whose brain that is
    static void dont_hunt_for_a_while(T& t, ai::Brain& b, const ai::BrainDef& d);
    static void dont_hunt_for_a_while(T& t) { dont_hunt_for_a_while(t, *t.brain, *t.def); }
    static void set_anger_target(T& t, u32 target);
    static void set_anger_target_if_closer(T& t, u32 target);
    static void set_anger_target_to_nearest_player(T& t, u32 otherwise);
    static void broadcast_anger_target(T& t, u32 target);
    static void broadcast_universal_anger(T& t);
    static void flee_from(T& t, const ai::Remembered& whom, i64 ttl);
    static void avoid_and_dont_hunt(T& t, const ai::Remembered& whom);
    static void broadcast_retreat(T& t, u32 from);
    static void maybe_retaliate(T& t, u32 attacker);
    static void was_hurt_by(T& t, entity::Handle by);
    static void anger_nearby(Game& g, u32 pi, bool only_if_they_see);

    // ---- what it holds, carries and gives
    static void stop_walking(T& t);
    static void get_off(T& t);  // Entity.stopRiding, of itself in the middle of its thought
    static void admire(T& t);
    static void take_in_off_hand(T& t, ItemStack stack);
    static void stop_holding_off_hand(T& t, bool bartering);
    static void cancel_admiring(T& t);
    static void put_in_inventory(T& t, ItemStack stack);
    static void throw_items(T& t, std::span<const ItemStack> stacks);
    static void throw_somewhere(T& t, std::span<const ItemStack> stacks);
    static void throw_to(T& t, std::span<const ItemStack> stacks, const double (&at)[3]);
    static void pick_up_item(T& t, u32 lies);
    static bool wants_item(const Game& g, u32 row, const ai::Mind& m, const ItemStack& stack);
    static bool can_admire(const T& t, const ItemStack& held);
    static void spill_inventory(Game& g, u32 row, ai::Mind& m);

    // ---- its classes' own (AbstractPiglin's and Piglin's hooks)
    static void set_baby(Game& g, u32 row, bool baby);
    static u32 sound_of_activity(const Game& g, u32 row, const ai::Mind& m);
    static void converts(T& t);  // AbstractPiglin.customServerAiStep
    static void step(T& t);
    static void made(Game& g, ai::Mind& m);
    static u32 ambient_of_any(Game& g, u32 row, const ai::Mind& m, u32 sound);
    static u32 ambient(Game& g, u32 row, const ai::Mind& m, u32 sound);
    static bool hurt(Game& g, u32 row, const entity::DamageSource& source, float damage);
    static void drops(Game& g, u32 row, const entity::DamageSource& source);
    static void finalize(Game& g, u32 slot, SpawnGroup& group, SpawnReason reason);
    static bool equip(Game& g, u32 slot, float special);
    static void any_loaded(Game& g, u32 row, ai::Mind& m, const nbt::Tag& tag);
    static void any_write(const Game& g, u32 row, const ai::Mind& m, nbt::Writer& w, bool all);
    static void loaded(Game& g, u32 row, ai::Mind& m, const nbt::Tag& tag);
    static void write(const Game& g, u32 row, const ai::Mind& m, nbt::Writer& w, bool all);
    static bool interact(Game& g, u32 pi, u32 row, u32 hand, Game::Used& used);
    static Answer wants(const Game& g, u32 row, const ItemStack& stack);
    static Answer replaces(const Game& g, u32 row, const ItemStack& found, const ItemStack& current, u32 slot);
    static std::optional<proto::gen::tag::Item> preferred_weapon(const Game& g, u32 row);
    static bool pick_up(Game& g, u32 slot, u32 lies);
    static std::span<const ItemStack> inventory(const Game& g, u32 row);
    static std::span<ItemStack> slots(Game& g, u32 row);
    static void ranged(T& t, u32 target, float power);
    static bool non_melee(const Game& g, u32 row, const ItemStack& stack);
    static void charging(Game& g, u32 row, bool charging);

    // ---- behaviors_piglins.cpp: its sensors...
    static bool repels(world::BlockState s);
    static void remember_nearby_adults(T& t);
    static void sense(T& t);
    static void sense_as_a_brute(T& t);
    // ...and its behaviours
    static bool start_admiring(T& t, const Row& row, void* state);
    static bool stop_holding(T& t, const Row& row, void* state);
    static bool stop_admiring_far(T& t, const Row& row, void* state);
    static bool stop_admiring_tired(T& t, const Row& row, void* state);
    static bool start_hunting(T& t, const Row& row, void* state);
    static bool remember_hoglin_killed(T& t, const Row& row, void* state);
    static bool start_celebrating(T& t, const Row& row, void* state);
    static bool copy_memory(T& t, const Row& row, void* state);
    static bool back_up(T& t, const Row& row, void* state);
    static bool mount(T& t, const Row& row, void* state);
    static bool dismount(T& t, const Row& row, void* state);
};

}  // namespace server
