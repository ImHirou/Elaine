// SPDX-License-Identifier: GPL-3.0-or-later
// The allay (net.minecraft.world.entity.animal.allay.Allay, AllayAi, 26.3): it flies about whoever gave it an item, looks for
// more of the same and brings it - to them, or to a note block it has heard. Its brain's rows are tools/mcgen/mobs/allay.py's,
// and most of their kinds are every brain's (behaviors_core.cpp, behaviors_shared.cpp; its stroll is flying.cpp's); how its body
// flies is phys's (docs/conventions/physics.md, "What flies"). What is its own is here, each function named for the method it
// follows:
//   GoAndGiveItemsToTarget, StayCloseToTarget   it brings what it carries, and keeps near whom it brings it to
//   AllayAi (updateActivity, hearNoteblock, getItemDepositPosition, shouldDepositItemsAtLikedNoteblock, getLikedPlayer,
//   throwItem) Allay (mobInteract, wantsToPickUp, pickUpItem, canPickUpLoot, isLikedPlayer, aiStep, tick, setJukeboxPlaying,
//   shouldStopDancing, setDancing, duplicateAllay, dropEquipment, equipmentHasChanged, its tag), Allay.VibrationUser,
//   Allay.JukeboxListener, InventoryCarrier.pickUpItem
//
// It has an item in its hand, which says what it wants, and one stack more, which is what it has found.
//
// What is NOT here:
//   * the game rule mob_griefing (wantsToPickUp, and what lies by a mob: Mob.aiStep): as it is made, on;
//   * the advancement of what it brings to a note block (CriteriaTriggers.ALLAY_DROP_ITEM_ON_BLOCK), and of what it was thrown
//     (onItemPickup): there are none;
//   * that it glows, spins as it dances and holds its item up: its client's.
#include "server/mobs/allay.hpp"

#include <cmath>
#include <span>
#include <utility>

#include "base/among.hpp"
#include "item/codec.hpp"
#include "item/container.hpp"
#include "nbt/nbt.hpp"
#include "server/items/loot.hpp"
#include "server/mobs/behaviors.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/save/tag_values.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_GAME_EVENTS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace ed = proto::gen::entity_data;
namespace eq = item::equip;

namespace {

constexpr u32 kNone = entity::kNone;
constexpr u32 kSourceNeutral = cb::Sound::kSourceNeutral;
constexpr u8 kHearts = 18;  // handleEntityEvent: three of them

ALWAYS_INLINE AllayOwn& state(ai::Mind& m) { return own<AllayOwn>(m, mobs::kClassAllay); }
ALWAYS_INLINE const AllayOwn& state(const ai::Mind& m) { return own<AllayOwn>(m, mobs::kClassAllay); }

// What its brain remembers, of whichever mob; null: nothing.
ALWAYS_INLINE ai::Memory* remembered(ai::Mind& m, u32 memory) {
    ai::Brain& b = *brain_of(m);
    return ai::memory_of(b, brain_def(b.def), memory);
}
ALWAYS_INLINE const ai::Memory* remembered(const ai::Mind& m, u32 memory) { return remembered(const_cast<ai::Mind&>(m), memory); }

ALWAYS_INLINE BlockPos block_of(const ai::Place& p) { return {p.pos[0], p.pos[1], p.pos[2]}; }

// GlobalPos.isCloseEnough(dimension, pos, maxDistance): "this.pos.distChessboard(pos) <= maxDistance" - in longs, for a tag may
// say a place that is further off than an int counts.
bool close_enough(const ai::Place& place, u32 dimension, BlockPos pos, i64 most) {
    if (place.dimension != dimension) return false;
    const auto off = [](i32 a, i32 b) { return std::abs(static_cast<i64>(a) - static_cast<i64>(b)); };
    return std::max({off(place.pos[0], pos.x), off(place.pos[1], pos.y), off(place.pos[2], pos.z)}) <= most;
}

}  // namespace

struct Allay;
template <>
struct ClassCode<Allay> {
    using Row = mobs::BehaviorRow;
    using T = Game::MobTick;

    static const ItemStack& in_hand(const Game& g, u32 row) { return g.equipment(row, eq::kMainhand); }
    static BlockPos block_position(const Game& g, u32 row) {
        return {floor_int(g.ents_.x[row]), floor_int(g.ents_.y[row]), floor_int(g.ents_.z[row])};
    }
    static bool dancing(const Game& g, u32 row) { return g.ents_.shown(row, ed::allay::kDancing) != 0; }

    // ---------------------------------------------------------------------------- AllayAi

    // getLikedPlayer: who gave it what it holds, while they are here, play, and are nearer than 64 blocks. kNone: nobody.
    static u32 liked_player(T& t) {
        Game& g = t.g;
        ai::Memory* m = ai::memory_of(*t.brain, *t.def, mobs::kMemoryLikedPlayer);
        if (!m) return kNone;
        const u32 pi = Behaviors::named(g, m->v.named);
        // "entity instanceof ServerPlayer && (gameMode.isSurvival() || gameMode.isCreative())"
        if (pi == kNone || pi >= g.players_.size() || g.players_[pi].spectator()) return kNone;
        const double dx = g.ents_.x[pi] - t.self.x, dy = g.ents_.y[pi] - t.self.y, dz = g.ents_.z[pi] - t.self.z;
        constexpr double kFar = allay::kLikedPlayerDistance;
        return dx * dx + dy * dy + dz * dz < kFar * kFar ? pi : kNone;
    }

    // shouldDepositItemsAtLikedNoteblock: it is still a note block, and it was heard of late. (Where its chunk is not loaded
    // vanilla loads it to see. Here it is taken for what it was: an allay keeps near it, and it is forgotten half a minute
    // later.)
    static bool deposits_at(T& t, const ai::Place& place) {
        const Game& g = t.g;
        if (!close_enough(place, g.dimension_, block_position(g, t.row), allay::kNoteBlockDistance)) return false;
        const BlockPos at = block_of(place);
        if (g.world_.find(at.x >> 4, at.z >> 4) &&
            world::block_of(g.world_.block(at.x, at.y, at.z)) != world::block_of(gen::block::kNoteBlock))
            return false;
        return ai::has_memory(*t.brain, *t.def, mobs::kMemoryLikedNoteblockCooldownTicks);
    }

    // getItemDepositPosition: over the note block it likes - one that will not do any more is forgotten -, else the eyes of the
    // player it likes. False: there is neither.
    static bool deposit_position(T& t, ai::Tracker& out) {
        if (const ai::Memory* m = ai::memory_of(*t.brain, *t.def, mobs::kMemoryLikedNoteblockPosition)) {
            const ai::Place place = m->v.global;
            if (deposits_at(t, place)) {
                out = Behaviors::block_tracker({place.pos[0], java_add(place.pos[1], 1), place.pos[2]});
                return true;
            }
            ai::erase_memory(*t.brain, *t.def, mobs::kMemoryLikedNoteblockPosition);
        }
        const u32 pi = liked_player(t);
        if (pi == kNone) return false;
        out = Behaviors::entity_tracker(t.g, pi, true);
        return true;
    }

    // throwItem: one of what it carries, to a block over the place - and now and then that is heard.
    static void throw_one(T& t, const double (&target)[3]) {
        Game& g = t.g;
        ItemStack one = state(t.mind).carried.split(1);  // "getInventory().removeItem(0, 1)"
        if (one.empty()) return;
        if (state(t.mind).carried.empty()) state(t.mind).carried = {};
        // THROW_VELOCITY: "new Vec3(0.2f, 0.3f, 0.2f)"
        static constexpr double kSpeed[3] = {0.20000000298023224, 0.30000001192092896, 0.20000000298023224};
        Behaviors::throw_item(g, t.slot, std::move(one), {target[0], target[1] + 1.0, target[2]}, kSpeed, 0.2f);
        if ((t.row = g.ents_.by_slot(t.slot)) == kNone) return;
        if (t.env.game_time % 7 != 0 || !(g.random_double() < 0.9)) return;
        const float pitch = allay::kThrowPitches[t.next_int(std::size(allay::kThrowPitches))];
        g.entity_sound(t.slot, gen::sound::kEntityAllayItemThrown, kSourceNeutral, 1.0f, pitch);
    }

    // hearNoteblock: the first it hears is the one it likes, until it has not heard that for half a minute.
    static void hear_note_block(Game& g, ai::Mind& m, BlockPos pos) {
        ai::Brain& b = *brain_of(m);
        const ai::BrainDef& d = brain_def(b.def);
        const ai::Place place{{pos.x, pos.y, pos.z}, g.dimension_};
        const ai::Memory* liked = ai::memory_of(b, d, mobs::kMemoryLikedNoteblockPosition);
        if (!liked)
            ai::set_global(b, d, mobs::kMemoryLikedNoteblockPosition, place);
        else if (liked->v.global.dimension != place.dimension || block_of(liked->v.global) != pos)
            return;
        ai::set_number(b, d, mobs::kMemoryLikedNoteblockCooldownTicks, allay::kNoteBlockTicks);
    }

    // ---------------------------------------------------------------------------- GoAndGiveItemsToTarget

    // canThrowItemToTarget: checkExtraStartConditions and canStillUse
    static bool give_can(T& t, const Row&, void*) {
        ai::Tracker to;
        return !state(t.mind).carried.empty() && deposit_position(t, to);  // ("hasItemPredicate.test(body)" first)
    }
    static void give_start(T& t, const Row& row, void*) {
        if (ai::Tracker to; deposit_position(t, to)) Behaviors::walk_and_look_at(t, to, row.f[0], 3);
    }
    // tick: nearer than three blocks to its eyes it throws - one in every tick, for as long as it has any - and picks nothing up
    // for a while.
    static void give_tick(T& t, const Row& row, void*) {
        ai::Tracker to;
        if (!deposit_position(t, to)) return;
        double at[3];
        Behaviors::current_position(t.g, to, at);
        const double dx = at[0] - t.self.x, dy = at[1] - t.self.eye_y(), dz = at[2] - t.self.z;
        if (!(std::sqrt(dx * dx + dy * dy + dz * dz) < 3.0)) return;
        throw_one(t, at);
        if (LIKELY(t.row != kNone)) ai::set_number(*t.brain, *t.def, mobs::kMemoryItemPickupCooldownTicks, row.n[0]);
    }

    // ---------------------------------------------------------------------------- StayCloseToTarget

    // Its trigger: too far from where it brings things, and with nothing in sight that it wants, it goes there.
    static bool stay_close(T& t, const Row& row, void*) {
        ai::Tracker to;
        if (!deposit_position(t, to) || ai::has_memory(*t.brain, *t.def, mobs::kMemoryNearestVisibleWantedItem)) return false;
        double at[3];
        Behaviors::current_position(t.g, to, at);
        const double dx = at[0] - t.self.x, dy = at[1] - t.self.y, dz = at[2] - t.self.z, far = static_cast<double>(row.n[1]);
        if (dx * dx + dy * dy + dz * dz < far * far) return false;  // "body.position().closerThan(.., tooFar)"
        Behaviors::walk_and_look_at(t, to, row.f[0], row.n[0]);
        return true;
    }

    // ---------------------------------------------------------------------------- whom it likes

    // isLikedPlayer
    static bool likes(const Game& g, u32 row, u32 other) {
        if (other == kNone || other >= g.players_.size()) return false;
        const ai::Mind* m = g.mind_of(g.ents_.slot[row]);
        const ai::Memory* liked = m ? remembered(*m, mobs::kMemoryLikedPlayer) : nullptr;
        return liked && liked->v.named.id() == g.ents_.uuid[other];
    }
    // hurtServer: "if (isLikedPlayer(source.getEntity())) return false" - nor what they shot
    static bool hurt(Game& g, u32 row, const entity::DamageSource& source, float damage) {
        if (source.cause != entity::kNoEntity && likes(g, row, g.ents_.by_slot(source.cause))) return false;
        return g.hurt_living(row, source, damage);
    }

    // ---------------------------------------------------------------------------- what it holds, and what it takes up

    // canPickUpLoot: "!isOnPickupCooldown() && hasItemInHand()". (setCanPickUpLoot says nothing to it, nor does its tag.)
    static bool picks_up(const Game& g, u32 row) {
        const ai::Mind* m = g.mind_of(g.ents_.slot[row]);
        return m && !in_hand(g, row).empty() && !remembered(*m, mobs::kMemoryItemPickupCooldownTicks);
    }
    // wantsToPickUp: what is the same as what it holds, if it has room for one of it
    static Answer wants(const Game& g, u32 row, const ItemStack& stack) {
        const ItemStack& held = in_hand(g, row);
        const ai::Mind* m = g.mind_of(g.ents_.slot[row]);
        return answer(m && !held.empty() && item::can_add_to({&state(*m).carried, 1}, stack) &&
                      allay::considers_equal(held, stack));
    }
    // InventoryCarrier.pickUpItem: as much of it as goes onto what it carries. (That it wants it, and has room: `wants`.)
    static bool pick_up(Game& g, u32 slot, u32 lies) {
        const ItemStack found = g.ents_.item[g.ents_.by_slot(lies)];
        const u32 left = item::add_to({&state(*g.mind_of(slot)).carried, 1}, found).count();
        if (left == found.count()) return false;
        g.take_item(g.ents_.by_slot(slot), lies, found.count() - left);
        return true;
    }
    static std::span<const ItemStack> inventory(const Game& g, u32 row) {
        const ai::Mind* m = g.mind_of(g.ents_.slot[row]);
        return m ? std::span<const ItemStack>{&state(*m).carried, 1} : std::span<const ItemStack>{};
    }
    // equipmentHasChanged: "!allayConsidersItemEqual(previous, current)"
    static bool other_equipment(const ItemStack& was, const ItemStack& now) { return !allay::considers_equal(was, now); }
    // dropEquipment, behind what it wore: what it carries, then what it holds, whoever killed it - but for what vanishes.
    static void drops(Game& g, u32 row, const entity::DamageSource&) {
        const u32 slot = g.ents_.slot[row];
        const double x = g.ents_.x[row], y = g.ents_.y[row], z = g.ents_.z[row];
        if (ItemStack carried = std::exchange(state(*g.mind_of(slot)).carried, {}); !carried.empty())
            g.spawn_item(std::move(carried), x, y, z, 10);  // spawnAtLocation
        row = g.ents_.by_slot(slot);
        const ItemStack held = in_hand(g, row);
        if (held.empty() || loot::never_drops(held)) return;
        g.spawn_item(held, x, y, z, 10);
        g.equip_in_world(g.ents_.by_slot(slot), eq::kMainhand, {});
    }
    // It goes: the stack is given back, for what a class keeps behind its mind is plain memory. (Its tag is written by then.)
    static void removed(Game& g, u32 slot, bool) {
        if (ai::Mind* const m = g.mind_of(slot)) state(*m).carried = {};
    }

    // ---------------------------------------------------------------------------- a hand on it

    // setDuplicationCooldown: whether there may be two of it is shown
    static void set_cooldown(Game& g, u32 row, i64 ticks) {
        state(*g.mind_of(g.ents_.slot[row])).duplication_cooldown = ticks;
        g.ents_.set_shown(row, ed::allay::kCanDuplicate, ticks == 0);
    }
    // duplicateAllay: another where it is, that stays - and neither can be two again for five minutes. (One that is made of
    // nothing is turned as LivingEntity's constructor turns it: "random.nextFloat() * 6.2831855f".)
    static void duplicate(Game& g, u32 row) {
        if (g.ents_.full()) return;
        const u32 slot = g.ents_.slot[row];
        const u32 made =
            g.summon(entity_type::kAllay, g.ents_.x[row], g.ents_.y[row], g.ents_.z[row], g.random_float() * 6.2831855f);
        const u32 other = g.ents_.by_slot(made);
        g.ents_.make_cold(other).bits |= entity::cold::kPersistent;  // setPersistenceRequired
        set_cooldown(g, other, allay::kDuplicationCooldown);
        set_cooldown(g, g.ents_.by_slot(slot), allay::kDuplicationCooldown);
    }

    // mobInteract: an amethyst shard to one that dances; an item for its empty hand - and from then on it likes whoever gave it;
    // an empty hand takes that back, and what it has found falls.
    static bool interact(Game& g, u32 pi, u32 row, u32 hand, Game::Used& used) {
        const u32 slot = g.ents_.slot[row];
        ai::Mind& m = *g.mind_of(slot);
        Inventory& inv = g.players_[pi].menu.inv;
        const ItemStack given = hand == 0 ? inv.selected_item() : inv.items[inv::kOffhand];  // (a copy: the hand changes)
        const ItemStack held = in_hand(g, row);
        used = Game::Used::kSuccess;
        if (UNLIKELY(dancing(g, row)) && !given.empty() && base::among(mobs::allay::kDuplicatesAllays, given.item()) &&
            g.ents_.shown(row, ed::allay::kCanDuplicate) != 0) {
            duplicate(g, row);
            g.entity_event(g.ents_.by_slot(slot), kHearts);
            // "level().playSound(player, this, ..)": everybody but whose hand it was, whose client has heard it already
            g.entity_sound(slot, gen::sound::kBlockAmethystBlockChime, kSourceNeutral, 2.0f, 1.0f, pi);
            g.consume(pi, hand);
            return true;
        }
        if (held.empty() && !given.empty()) {
            g.equip_in_world(row, eq::kMainhand, given.with_count(1));
            g.consume(pi, hand);
            g.entity_sound(slot, gen::sound::kEntityAllayItemGiven, kSourceNeutral, 2.0f, 1.0f, pi);
            ai::Brain& b = *brain_of(m);
            ai::set_named(b, brain_def(b.def), mobs::kMemoryLikedPlayer, g.ents_.uuid[pi], g.ents_.handle(pi));
            return true;
        }
        if (!held.empty() && hand == cb::SwingAnimation::kMainHand && given.empty()) {
            g.equip_in_world(row, eq::kMainhand, {});
            g.entity_sound(slot, gen::sound::kEntityAllayItemTaken, kSourceNeutral, 2.0f, 1.0f, pi);
            g.swing(row, cb::SwingAnimation::kMainHand, {}, false);  // (getInteractAnimation: every item's is the default)
            if (ItemStack carried = std::exchange(state(m).carried, {}); !carried.empty()) {
                const double at[3] = {g.ents_.x[row], g.ents_.y[row], g.ents_.z[row]};
                Behaviors::throw_item(g, slot, std::move(carried), at);
            }
            ai::Brain& b = *brain_of(m);
            ai::erase_memory(b, brain_def(b.def), mobs::kMemoryLikedPlayer);
            ItemStack back = held;
            g.players_[pi].menu.inv.add(-1, back, g.players_[pi].instabuild());  // (into the hand that took it, if nowhere else)
            g.touch_inventory(pi);
            return true;
        }
        used = Game::Used::kPass;
        return false;
    }

    // ---------------------------------------------------------------------------- what it hears

    static MobEar* ear(ai::Mind& m) { return &state(m).ear; }
    // Allay.VibrationUser.canReceiveVibration: of a note block it likes that is not too far off, that one alone
    static bool can_hear(Game& g, u32 row, ai::Mind& m, const Told& what) {
        if (g.no_ai(row)) return false;
        const ai::Memory* liked = remembered(m, mobs::kMemoryLikedNoteblockPosition);
        if (!liked) return true;
        const ai::Place& place = liked->v.global;
        return close_enough(place, g.dimension_, block_position(g, row), allay::kNoteBlockDistance) && block_of(place) == what.at;
    }
    // ...onReceiveVibration
    static void heard(Game& g, u32, ai::Mind& m, const Heard& what) {
        if (what.event == events::kNoteBlockPlay) hear_note_block(g, m, what.at);
    }
    // Allay.JukeboxListener.handleGameEvent
    static void told(Game& g, u32 row, ai::Mind& m, const Told& what) {
        if (what.event == events::kJukeboxPlay)
            set_jukebox_playing(g, row, m, what.at, true);
        else if (what.event == events::kJukeboxStopPlay)
            set_jukebox_playing(g, row, m, what.at, false);
    }

    // setDancing: "if (level().isClientSide() || !isEffectiveAi() || isDancing && isPanicking()) return"
    static void set_dancing(Game& g, u32 row, const ai::Mind& m, bool on) {
        if (g.no_ai(row) || (on && g.brain_panicking(m))) return;
        g.ents_.set_shown(row, ed::allay::kDancing, on);
    }
    static void set_jukebox_playing(Game& g, u32 row, ai::Mind& m, BlockPos at, bool playing) {
        AllayOwn& s = state(m);
        if (playing) {
            if (dancing(g, row)) return;
            s.jukebox_at = at, s.has_jukebox = true;
            set_dancing(g, row, m, true);
        } else if (!s.has_jukebox || s.jukebox_at == at) {
            s.has_jukebox = false;
            set_dancing(g, row, m, false);
        }
    }
    // shouldStopDancing: it knows of no jukebox, or is too far from it to hear it, or there is none any more
    static bool should_stop_dancing(const Game& g, u32 row, const AllayOwn& s) {
        if (!s.has_jukebox) return true;
        const BlockPos at = s.jukebox_at;
        constexpr double kFar = static_cast<double>(events::kRows[events::kJukeboxPlay].radius);
        return !Behaviors::near_center({at.x, at.y, at.z}, g.ents_.x[row], g.ents_.y[row], g.ents_.z[row], kFar) ||
               world::block_of(g.world_.block(at.x, at.y, at.z)) != world::block_of(gen::block::kJukebox);
    }

    // ---------------------------------------------------------------------------- its tick

    // customServerAiStep, behind its brain's tick: AllayAi.updateActivity
    static void step(T& t) { ai::set_active_to_first_valid(*t.brain, *t.def, {t.def->type->update, t.def->type->update_count}); }
    // Mob.aiStep's looting, further up and down than any other mob's (getPickupReach: ITEM_PICKUP_REACH, (1, 1, 1)); what its own
    // aiStep does behind that; and what its tick() does behind all of super's. (Nothing of it is its body's: one that rests goes
    // on resting.)
    static bool after(Game& g, u32 slot, u32 row, ai::Mind& m) {
        if (UNLIKELY(picks_up(g, row)) && g.alive(row)) {
            g.pick_up_loot(slot, 1.0);
            row = g.ents_.by_slot(slot);
        }
        AllayOwn& s = state(m);
        const u64 ticks = g.tick_count_in_turn(slot);
        if (ticks % 10 == 0) g.heal(row, 1.0f);  // ("isAlive()": Game::heal asks)
        if (UNLIKELY(dancing(g, row)) && ticks % 20 == 0 && should_stop_dancing(g, row, s)) {
            set_dancing(g, row, m, false);
            s.has_jukebox = false;
        }
        if (UNLIKELY(s.duplication_cooldown > 0)) set_cooldown(g, row, s.duplication_cooldown - 1);  // updateDuplicationCooldown
        // ---- tick()
        if (UNLIKELY(!g.tick_mob_ear(slot, row, m))) return false;
        if (UNLIKELY(dancing(g, row)) && g.brain_panicking(m)) set_dancing(g, row, m, false);
        return false;
    }
    // getAmbientSound
    static u32 ambient(Game& g, u32 row, const ai::Mind&, u32 sound) {
        return in_hand(g, row).empty() ? sound : u32{gen::sound::kEntityAllayAmbientWithItem};
    }

    // ---------------------------------------------------------------------------- its tag

    // readAdditionalSaveData. ("readInventoryFromTag": a tag without the list leaves what it carries as it is.)
    static void loaded(Game& g, u32 row, ai::Mind& m, const nbt::Tag& tag) {
        AllayOwn& s = state(m);
        if (const nbt::Tag list = tag.get("Inventory"); list.type == nbt::kList) {
            s.carried = {};
            for (const nbt::Tag e : list.elements()) {
                ItemStack stack;
                if (item::stack_from_nbt(e, stack, true) == item::Verdict::kOk) item::add_to({&s.carried, 1}, std::move(stack));
            }
        }
        s.ear.heard = Game::read_listener(tag);
        set_cooldown(g, row, int_or(tag, "DuplicationCooldown", 0));
        // (Mob.readAdditionalSaveData's setCanPickUpLoot, which its canPickUpLoot never asks.)
        if (const entity::Cold* c = g.ents_.cold(row); c && (c->bits & entity::cold::kPickUpLoot))
            g.ents_.make_cold(row).bits &= static_cast<u16>(~entity::cold::kPickUpLoot);
    }
    static void write(const Game&, u32, const ai::Mind& m, nbt::Writer& w, bool all) {
        const AllayOwn& s = state(m);
        if (all || !s.carried.empty()) {
            w.begin_list("Inventory", s.carried.empty() ? nbt::kEnd : nbt::kCompound, s.carried.empty() ? 0 : 1);
            if (!s.carried.empty()) {
                w.begin_compound();
                item::stack_to_nbt(s.carried, w);
                w.end_compound();
            }
        }
        if (all || s.ear.heard.now.any() || s.ear.heard.next.any()) Game::write_listener(s.ear.heard, w);
        if (all || s.duplication_cooldown != 0) w.put_long("DuplicationCooldown", s.duplication_cooldown);
    }
};

constinit const ClassHooks kHooksAllay = {
    .step = ClassCode<Allay>::step,
    .after = ClassCode<Allay>::after,
    .ambient = ClassCode<Allay>::ambient,
    .ear = ClassCode<Allay>::ear,
    .can_hear = ClassCode<Allay>::can_hear,
    .heard = ClassCode<Allay>::heard,
    .told = ClassCode<Allay>::told,
    .ally = ClassCode<Allay>::likes,
    .hurt = ClassCode<Allay>::hurt,
    .drops = ClassCode<Allay>::drops,
    .removed = ClassCode<Allay>::removed,
    .loaded = ClassCode<Allay>::loaded,
    .write = ClassCode<Allay>::write,
    .interact = ClassCode<Allay>::interact,
    .wants = ClassCode<Allay>::wants,
    .picks_up = ClassCode<Allay>::picks_up,
    .pick_up = ClassCode<Allay>::pick_up,
    .inventory = ClassCode<Allay>::inventory,
    .other_equipment = ClassCode<Allay>::other_equipment,
};

constinit const BehaviorOps kBehaviorOpsGoAndGiveItemsToTarget = {ClassCode<Allay>::give_can,
                                                                  ClassCode<Allay>::give_start,
                                                                  ClassCode<Allay>::give_can,
                                                                  ClassCode<Allay>::give_tick,
                                                                  nullptr,
                                                                  0};
constinit const BehaviorOps kBehaviorOpsStayCloseToTarget = {ClassCode<Allay>::stay_close, nullptr, nullptr, nullptr, nullptr, 0};

}  // namespace server
