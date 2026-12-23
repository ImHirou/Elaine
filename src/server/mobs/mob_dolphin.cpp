// SPDX-License-Identifier: GPL-3.0-or-later
// A dolphin (docs/conventions/mob-ai.md, "A class's hooks"): it plays with what floats by, leaps out of the water, swims beside
// who swims - who is faster for it - and behind who rows, and one that is given a fish shows the way to the nearest wreck or
// ruin. It breathes air, and dries out where there is no water.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   Dolphin (its constructor, finalizeSpawn, tick, mobInteract, pickUpItem, canAttack, playAttackSound,
//   canDispenserEquipIntoSlot,
//     getAmbientSound, closeToNextPos, add / readAdditionalSaveData), its five goals (DolphinSwimToTreasureGoal,
//     DolphinSwimWithPlayerGoal, ItemGoal, MoveToItemGoal, PlayWithItemsGoal), DolphinJumpGoal, FollowPlayerRiddenEntityGoal
// - and elsewhere: its controls (ai/control.hpp), its search for a way and its travel (kNavBreaching, kWaterGlide), its breath
// (Game::breathe: kLungsAtOnce), where it spawns (gen_spawning), its size as a young one (gen_mobs `baby`), its loot.
//
// **Where the treasure is, a worker finds.** Vanilla asks ServerLevel.findNearestMapStructure in the goal's start, and the server
// stands still for it. Here the search waits its turn with those of /locate (Game::queue_search_for), some ticks as a rule, and
// the dolphin where it is, its goal running, until it is told: what it does then - the sparks, and that it sets off - is what
// vanilla has it do at once.
//
// What is NOT here, for nobody on a server is told: its wake and the sparks of event 38 ("addParticle": a client's); and the
// advancement of what it picked up (LivingEntity.onItemPickup).
#include <algorithm>
#include <bit>
#include <cmath>

#include "ai/control.hpp"
#include "phys/mth.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/mobs/own/dolphin.hpp"
#include "server/mobs/pickup.hpp"
#include "server/save/tag_values.hpp"
#include "worldgen/structure.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace entity_type = proto::gen::entity_type;
namespace ed = proto::gen::entity_data;
namespace dmg = proto::gen::damage;
namespace own_tables = proto::gen::mobs::dolphin;

namespace {

constexpr u32 kNone = entity::kNone;
constexpr float kRadians = 0.017453292f;
constexpr i32 kMoist = 2400;          // Dolphin.TOTAL_MOISTNESS_LEVEL
constexpr u8 kLooksForTreasure = 38;  // EntityEvent: addParticlesAroundSelf(HAPPY_VILLAGER)
constexpr i32 kTreasureRadius = 50;   // "findNearestMapStructure(StructureTags.DOLPHIN_LOCATED, dolphinPos, 50, false)"
constexpr double kToItems = 1.2000000476837158;
constexpr double kFlat = 0.029999999329447746;  // ((double) 0.03f: the square of how fast one goes up or down that all but lies)

// Direction.fromYRot (Entity.getDirection, getMotionDirection): the step that way - of its data values: south, west, north, east.
struct Step {
    i32 x, z;
};
Step step_of(float yaw) {
    static constexpr Step kSteps[4] = {{0, 1}, {-1, 0}, {0, -1}, {1, 0}};
    return kSteps[floor_int(static_cast<double>(yaw) / 90.0 + 0.5) & 3];
}

bool in_the_way(world::BlockState s) {  // "is(BlockTags.BLOCKS_DOLPHIN_JUMP)"
    const u32 block = world::block_of(s);
    return block / 64 < std::size(own_tables::kBlocksJump) && (own_tables::kBlocksJump[block / 64] >> (block % 64) & 1) != 0;
}

struct SwimWithState {
    u64 player;  // DolphinSwimWithPlayerGoal.player
};
struct JumpState {
    bool breached;  // DolphinJumpGoal.breached: it was in water in a leap - and is not told apart from one leap to the next
};
struct ToItemState {
    i32 cooldown;  // MoveToItemGoal.cooldown: a tick of its own
};
struct FollowRiddenState {
    u64 following;    // FollowPlayerRiddenEntityGoal.following
    i32 recalculate;  // timeToRecalcPath
    bool goes_ahead;  // currentGoal == GO_IN_ENTITY_DIRECTION, and not GO_TO_ENTITY
};

}  // namespace

struct Dolphin;
template <>
struct ClassCode<Dolphin> {
    using Row = mobs::GoalRow;
    using T = Game::MobTick;

    static DolphinOwn& own_of(ai::Mind& m) { return own<DolphinOwn>(m, mobs::kClassDolphin); }

    // "setCanPickUpLoot(true)" - which a tag that says nothing of it takes away again (Mob.readAdditionalSaveData).
    static void made(Game& g, ai::Mind& m) { g.ents_.make_cold(g.ents_.by_slot(m.slot)).bits |= entity::cold::kPickUpLoot; }

    // Dolphin.finalizeSpawn: all its air, "setXRot(0.0f)", and a herd in which one in ten behind the first is young
    // ("Objects.requireNonNullElseGet(groupData, () -> new AgeableMobGroupData(0.1f))").
    static void finalize(Game& g, u32 slot, SpawnGroup& group, SpawnReason reason) {
        const u32 row = g.ents_.by_slot(slot);
        g.ents_.set_air(row, g.ents_.max_air(row));
        g.ents_.pitch[row] = 0.0f;
        if (group.kind == SpawnGroup::kNone) group.kind = SpawnGroup::kAgeable, group.baby_chance = 0.1f;
        g.finalize_shared(slot, group, reason);
    }

    static u32 ambient(Game& g, u32 row, const ai::Mind&, u32 sound) {
        return g.movers_[g.ents_.slot[row]].body.in_water ? gen::sound::kEntityDolphinAmbientWater : sound;
    }

    // "!isBaby() && super.canAttack(target)"
    static Answer can_attack(const Game& g, u32 row, u32) { return g.age_of(row) < 0 ? Answer::kNo : Answer::kSuper; }

    // Mob.doHurtTarget, which ends a blow that came through with playAttackSound.
    static bool attack(T& t, u32 target) {
        const bool hit = t.g.hurt_target(t, target);
        if (hit && t.row != kNone) t.g.mob_play_sound(t.row, gen::sound::kEntityDolphinAttack, 1.0f, 1.0f);
        return hit;
    }

    // Dolphin.tick, behind all of super's. With NoAI it only has all its air. Out of the water and of the rain it dries: after
    // two minutes it is hurt by a point with every tick (which its cooldown lets through one time in ten); and on the ground it
    // flops.
    static bool after(Game& g, u32 slot, u32 row, ai::Mind&) {
        entity::Store& e = g.ents_;
        if (UNLIKELY(g.no_ai(row))) {
            if (const i32 most = e.max_air(row); e.air(row) != most) e.set_air(row, most);
            return false;
        }
        if (LIKELY(g.in_water_or_rain(row))) {
            e.set_shown(row, ed::dolphin::kMoistnessLevel, kMoist);
            return false;
        }
        const i32 moist = java_sub(static_cast<i32>(e.shown(row, ed::dolphin::kMoistnessLevel)), 1);  // (a tag's is any int)
        e.set_shown(row, ed::dolphin::kMoistnessLevel, moist);
        if (UNLIKELY(moist <= 0)) {
            g.hurt(row, entity::damage_of(dmg::kDryOut), 1.0f);
            if ((row = e.by_slot(slot)) == kNone) return true;
        }
        phys::Body& body = g.movers_[slot].body;
        if (body.on_ground) {
            const double x = static_cast<double>((g.random_float() * 2.0f - 1.0f) * 0.2f);
            const double z = static_cast<double>((g.random_float() * 2.0f - 1.0f) * 0.2f);
            e.vx[row] = e.vx[row] + x, e.vy[row] = e.vy[row] + 0.5, e.vz[row] = e.vz[row] + z;
            e.yaw[row] = g.random_float() * 360.0f;
            body.on_ground = false;
            e.flags[row] = static_cast<u16>((e.flags[row] & ~entity::flag::kOnGround) | entity::flag::kNeedsSync);
        }
        return true;  // (it dries with the next tick too)
    }

    // Dolphin.mobInteract: a fish makes a young one older, and has a grown one - or one that is kept young - look for treasure.
    static bool interact(Game& g, u32 pi, u32 row, u32 hand, Game::Used& used) {
        const Inventory& inv = g.players_[pi].menu.inv;
        const ItemStack& held = hand == 0 ? inv.selected_item() : inv.items[inv::kOffhand];
        if (held.empty() || !listed(own_tables::kFishes, held.item())) return false;
        g.mob_play_sound(row, gen::sound::kEntityDolphinEat, 1.0f, 1.0f);
        if (g.can_age_up(row)) {
            g.consume(pi, hand);
            // "ageUp(getSpeedUpSecondsWhenFeeding(-age), true)": "(int) ((float) (ticksUntilAdult / 20) * 0.1f)"
            g.age_up(row, static_cast<i32>(static_cast<float>(java_sub(0, g.age_of(row)) / 20) * 0.1f), true);
        } else {
            g.ents_.set_shown(row, ed::dolphin::kGotFish, 1);
            g.consume(pi, hand);
        }
        used = Game::Used::kSuccess;
        return true;
    }

    // Dolphin.pickUpItem: what floats by goes into its mouth, all of the stack, while there is nothing in it; it falls whole when
    // it dies. (It is no mob that stays for it: Mob's equipItemIfPossible is not asked.)
    static bool pick_up(Game& g, u32 slot, u32 item) {
        u32 row = g.ents_.by_slot(slot);
        if (!g.equipment(row, item::equip::kMainhand).empty()) return false;
        const ItemStack found = g.ents_.item[g.ents_.by_slot(item)];
        g.equip_in_world(row, item::equip::kMainhand, found);
        row = g.ents_.by_slot(slot);
        g.ents_.make_cold(row).drop_chance[item::equip::kMainhand] = pickup::kGuaranteedDrop;
        // LivingEntity.take(entity, itemStack.getCount()), "entity.discard()"
        const u32 item_row = g.ents_.by_slot(item);
        g.scratch_.clear();
        write_packet(g.scratch_, g.s_.compression_threshold,
                     cb::TakeItemEntity{g.ents_.net_id(item_row), g.ents_.net_id(row), static_cast<u32>(found.count())});
        g.tracker_.broadcast(item_row, {g.scratch_.data, g.scratch_.len}, g.out_.data());
        g.remove_item(item);
        return true;
    }

    // "slot == EquipmentSlot.MAINHAND && canPickUpLoot()": no helmet.
    static Answer dispenser_slot(const Game&, u32, u32 where) {
        return where == item::equip::kMainhand ? Answer::kSuper : Answer::kNo;
    }

    static void loaded(Game& g, u32 row, ai::Mind&, const nbt::Tag& tag) {
        g.ents_.set_shown(row, ed::dolphin::kGotFish, bool_or(tag, "GotFish", false));
        g.ents_.set_shown(row, ed::dolphin::kMoistnessLevel, int_or(tag, "Moistness", kMoist));
    }
    static void write(const Game& g, u32 row, const ai::Mind&, nbt::Writer& w, bool all) {
        const bool fish = g.ents_.shown(row, ed::dolphin::kGotFish) != 0;
        const i32 moist = static_cast<i32>(g.ents_.shown(row, ed::dolphin::kMoistnessLevel));
        if (all || fish) w.put_byte("GotFish", fish);
        if (all || moist != kMoist) w.put_int("Moistness", moist);
    }

    static double distance_sqr(const T& t, u32 other) {
        const entity::Store& e = t.g.ents_;
        const double dx = t.self.x - e.x[other], dy = t.self.y - e.y[other], dz = t.self.z - e.z[other];
        return dx * dx + dy * dy + dz * dz;
    }

    // ---- DolphinSwimToTreasureGoal

    static bool treasure_can_use(T& t, const Row&, void*) {
        return UNLIKELY(t.g.ents_.shown(t.row, ed::dolphin::kGotFish) != 0) && t.g.ents_.air(t.row) >= 100;
    }

    // "BlockPos.containing(treasurePos.getX(), dolphin.getY(), treasurePos.getZ()).closerToCenterThan(dolphin.position(), 4.0)"
    static bool at_treasure(const T& t, const DolphinOwn& o) {
        const double dx = static_cast<double>(o.treasure.x) + 0.5 - t.self.x;
        const double dy = static_cast<double>(floor_int(t.self.y)) + 0.5 - t.self.y;
        const double dz = static_cast<double>(o.treasure.z) + 0.5 - t.self.z;
        return dx * dx + dy * dy + dz * dz < 16.0;
    }

    static bool treasure_can_continue(T& t, const Row&, void*) {
        const DolphinOwn& o = own_of(t.mind);
        const bool breath = t.g.ents_.air(t.row) >= 100;
        if (UNLIKELY(o.search == DolphinOwn::kSearching)) return breath;  // (vanilla knows by now)
        return o.has_treasure && !at_treasure(t, o) && !o.stuck && breath;
    }

    static void treasure_start(T& t, const Row&, void*) {
        DolphinOwn& o = own_of(t.mind);
        o.stuck = false;
        ai::nav_stop(t.way().nav, t.env.pool);
        // (One that is still out for a goal that stopped is this one's where it was asked from here.)
        const BlockPos here{floor_int(t.self.x), floor_int(t.self.y), floor_int(t.self.z)};
        if (o.search == DolphinOwn::kNoSearch || !(o.asked == here)) {
            worldgen::Search search;
            if (!worldgen::structure_tag("dolphin_located", search.wanted)) search.wanted.clear();
            search.x = here.x, search.y = here.y, search.z = here.z;
            search.max_radius = kTreasureRadius;
            if (search.wanted.empty() || !t.g.queue_search_for(t.g.ents_.handle(t.row), std::move(search), treasure_found)) {
                o.stuck = true;  // "if (treasurePos == null) { stuck = true; return; }": a world that starts no structures
                return;
            }
            o.asked = here;
        }
        o.search = DolphinOwn::kSearching;
    }

    // What the rest of `start` does with what was found - for a goal that still waits for it.
    static void treasure_found(Game& g, entity::Handle who, const worldgen::Search& search) {
        const u32 row = g.ents_.resolve(who);
        ai::Mind* const m = row == kNone ? nullptr : g.mind_of(g.ents_.slot[row]);
        if (!m || !is_a(*m, mobs::kClassDolphin)) return;
        DolphinOwn& o = own_of(*m);
        if (!(o.asked == BlockPos{search.x, search.y, search.z})) return;  // (it asked again since, from elsewhere)
        if (std::exchange(o.search, DolphinOwn::kNoSearch) != DolphinOwn::kSearching) return;
        if (!search.found) {
            o.stuck = true;
            return;
        }
        o.treasure = {search.at[0], search.at[1], search.at[2]};
        o.has_treasure = true;
        g.entity_event(row, kLooksForTreasure);
    }

    // Where it is there, or stuck, the fish is spent; one that only went up for air sets off again.
    static void treasure_stop(T& t, const Row&, void*) {
        DolphinOwn& o = own_of(t.mind);
        if (UNLIKELY(o.search == DolphinOwn::kSearching)) {
            o.search = DolphinOwn::kSearchedForNobody;
            return;
        }
        if (!o.has_treasure || at_treasure(t, o) || o.stuck) t.g.ents_.set_shown(t.row, ed::dolphin::kGotFish, 0);
    }

    // Dolphin.closeToNextPos: "target != null && target.closerToCenterThan(position(), 12.0)", of its navigation's
    static bool close_to_next(const T& t) {
        const ai::Nav& nav = t.way().nav;
        if (!nav.has_target) return false;
        const double dx = static_cast<double>(nav.target.x) + 0.5 - t.self.x,
                     dy = static_cast<double>(nav.target.y) + 0.5 - t.self.y;
        const double dz = static_cast<double>(nav.target.z) + 0.5 - t.self.z;
        return dx * dx + dy * dy + dz * dz < 144.0;
    }

    // Towards it by places it draws: sixteen blocks on and all but straight, else eight and anywhere before it - and where the
    // first lies in no water, eight again.
    static void treasure_tick(T& t, const Row&, void*) {
        DolphinOwn& o = own_of(t.mind);
        if (!o.has_treasure || o.search == DolphinOwn::kSearching) return;
        if (!close_to_next(t) && !t.way().nav.done()) return;
        const double to[3] = {static_cast<double>(o.treasure.x) + 0.5, static_cast<double>(o.treasure.y) + 0.5,
                              static_cast<double>(o.treasure.z) + 0.5};
        const ai::PosAsk ask = Goals::pos_ask(t);
        double next[3];
        bool found = ai::default_random_pos_towards(ask, 16, 1, to, 0.39269909262657166, next) ||
                     ai::default_random_pos_towards(ask, 8, 4, to, 1.5707963705062866, next);
        if (found) {
            const world::BlockState there = t.env.blocks.block(floor_int(next[0]), floor_int(next[1]), floor_int(next[2]));
            if (!world::holds_water(there) || !ai::pathfindable_water(there))
                found = ai::default_random_pos_towards(ask, 8, 5, to, 1.5707963705062866, next);
        }
        if (!found) {
            o.stuck = true;
            return;
        }
        ai::set_look_at(t.mind, next[0], next[1], next[2], static_cast<float>(t.self.max_head_y + 20),
                        static_cast<float>(t.self.max_head_x));
        ai::nav_move_to(t.way(), t.goer(), t.env, next[0], next[1], next[2], 1, 1.3);
        if (t.next_int(static_cast<u32>(ai::adjusted_tick_delay(80, false))) == 0) t.g.entity_event(t.row, kLooksForTreasure);
    }

    // ---- DolphinSwimWithPlayerGoal

    // Player.isSwimming: "!abilities.flying && !isSpectator() && super.isSwimming()"
    static bool swims(const Game& g, u32 pi) {
        const Game::Player& p = g.players_[pi];
        return !p.flying && !p.spectator() && (g.ents_.shared_flags[pi] >> entity::shared_flag::kSwimming & 1) != 0;
    }

    // Of the players within ten blocks, seen or not, the nearest - and that one has to swim, and not be who it is after.
    static bool swim_with_can_use(T& t, const Row&, void* state) {
        Game& g = t.g;
        Game::Targeting how;  // forNonCombat().range(10.0).ignoreLineOfSight()
        how.range = 10.0, how.line_of_sight = false;
        const u32 pi = g.nearest_player(t, how, t.self.x, t.self.y, t.self.z, [](u32) { return true; });
        static_cast<SwimWithState*>(state)->player = pi == kNone ? 0 : g.ents_.handle(pi);
        return pi != kNone && swims(g, pi) && g.target_of(t.row, t.mind) != pi;
    }

    static u32 swims_with(const T& t, const void* state) {
        const u64 who = static_cast<const SwimWithState*>(state)->player;
        const u32 pi = who ? t.g.ents_.resolve(who) : kNone;
        return pi < t.g.players_.size() ? pi : kNone;
    }

    static bool swim_with_can_continue(T& t, const Row&, void* state) {
        const u32 pi = swims_with(t, state);
        return pi != kNone && swims(t.g, pi) && distance_sqr(t, pi) < 256.0;
    }

    static void grace(T& t, u32 pi) {  // "new MobEffectInstance(MobEffects.DOLPHINS_GRACE, 100)", from the dolphin
        t.g.add_effect(pi, entity::Effect{100, static_cast<u8>(gen::effect::kDolphinsGrace), 0}, t.slot);
    }

    static void swim_with_start(T& t, const Row&, void* state) {
        if (const u32 pi = swims_with(t, state); pi != kNone) grace(t, pi);
    }

    static void swim_with_stop(T& t, const Row&, void* state) {
        static_cast<SwimWithState*>(state)->player = 0;
        ai::nav_stop(t.way().nav, t.env.pool);
    }

    static void swim_with_tick(T& t, const Row& row, void* state) {
        const u32 pi = swims_with(t, state);
        if (pi == kNone) return;
        Game& g = t.g;
        ai::set_look_at(t.mind, g.ents_.x[pi], g.eye_y(pi), g.ents_.z[pi], static_cast<float>(t.self.max_head_y + 20),
                        static_cast<float>(t.self.max_head_x));
        if (distance_sqr(t, pi) < 6.25)
            ai::nav_stop(t.way().nav, t.env.pool);
        else
            ai::nav_move_to_entity(t.way(), t.goer(), t.env, block_of(g, pi), row.speed);
        if (swims(g, pi) && t.next_int(6) == 0) grace(t, pi);
    }

    static BlockPos block_of(const Game& g, u32 row) {  // Entity.blockPosition
        return {floor_int(g.ents_.x[row]), floor_int(g.ents_.y[row]), floor_int(g.ents_.z[row])};
    }

    // ---- DolphinJumpGoal: ahead of it, where it is and one, four, five, six and seven blocks on, is water that nothing is in,
    // with two blocks of air over it
    static bool jump_can_use(T& t, const Row& row, void*) {
        if (t.next_int(static_cast<u32>(ai::reduced_tick_delay(row.n))) != 0) return false;
        static constexpr i32 kStepsToCheck[] = {0, 1, 4, 5, 6, 7};
        const Step step = step_of(t.self.yaw);
        const i32 x = floor_int(t.self.x), y = floor_int(t.self.y), z = floor_int(t.self.z);
        for (const i32 i : kStepsToCheck) {
            const i32 bx = x + step.x * i, bz = z + step.z * i;
            const world::BlockState wet = t.env.blocks.block(bx, y, bz);
            if (!world::holds_water(wet) || in_the_way(wet)) return false;
            if (!world::is_air(t.env.blocks.block(bx, y + 1, bz)) || !world::is_air(t.env.blocks.block(bx, y + 2, bz)))
                return false;
        }
        return true;
    }

    // Until it is on the ground, or in the water again and all but level.
    static bool jump_can_continue(T& t, const Row&, void*) {
        const double yd = t.g.ents_.vy[t.row];
        const float pitch = t.self.pitch;
        if (yd * yd < kFlat && pitch != 0.0f && std::fabs(pitch) < 10.0f && t.self.in_water) return false;
        return !t.self.on_ground;
    }

    static void jump_start(T& t, const Row&, void*) {
        const Step step = step_of(t.self.yaw);
        entity::Store& e = t.g.ents_;
        e.vx[t.row] = e.vx[t.row] + static_cast<double>(step.x) * 0.6;
        e.vy[t.row] = e.vy[t.row] + 0.7;
        e.vz[t.row] = e.vz[t.row] + static_cast<double>(step.z) * 0.6;
        ai::nav_stop(t.way().nav, t.env.pool);
    }

    static void jump_stop(T& t, const Row&, void*) { t.self.pitch = 0.0f; }

    // Its nose goes the way it does. It is heard once: `breached` is never set back, and a dolphin that has leapt leaps unheard.
    static void jump_tick(T& t, const Row&, void* state) {
        JumpState& s = *static_cast<JumpState*>(state);
        if (!s.breached &&
            world::holds_water(t.env.blocks.block(floor_int(t.self.x), floor_int(t.self.y), floor_int(t.self.z)))) {
            s.breached = true;
            t.g.mob_play_sound(t.row, gen::sound::kEntityDolphinJump, 1.0f, 1.0f);
        }
        const double vx = t.g.ents_.vx[t.row], vy = t.g.ents_.vy[t.row], vz = t.g.ents_.vz[t.row];
        if (vy * vy < kFlat && t.self.pitch != 0.0f) {
            t.self.pitch =
                phys::clamp_pitch(t.self.pitch + 0.2f * ai::wrap_degrees(0.0f - t.self.pitch));  // Mth.rotLerp(0.2f, .., 0)
        } else if (std::sqrt(vx * vx + vy * vy + vz * vz) > 9.999999747378752E-6) {
            const double flat = std::sqrt(vx * vx + vz * vz);
            t.self.pitch = phys::clamp_pitch(static_cast<float>(std::atan2(-vy, flat) * 57.2957763671875));
        }
    }

    // ---- ItemGoal, MoveToItemGoal, PlayWithItemsGoal

    // "getEntitiesOfClass(ItemEntity.class, getBoundingBox().inflate(8.0, 8.0, 8.0), ALLOWED_ITEMS)", and of those the first:
    // "!e.hasPickUpDelay() && e.isAlive() && e.isInWater()". (The first is by entity section, and in one the one that came first:
    // here, the oldest of all.) By slot.
    static u32 first_item(const T& t) {
        const Game& g = t.g;
        if (LIKELY(g.item_slot_.empty())) return kNone;
        const world::Aabb area =
            world::inflated(world::entity_box(t.self.x, t.self.y, t.self.z, t.self.width, t.self.height), 8.0, 8.0, 8.0);
        constexpr double kHalf = 0.125;  // (of an item: a cell is by where it stands)
        u32 found = kNone;
        g.item_grid_.for_each(g.item_cell_of(area.min[0] - kHalf), g.item_cell_of(area.min[2] - kHalf),
                              g.item_cell_of(area.max[0] + kHalf), g.item_cell_of(area.max[2] + kHalf), [&](u32 lies) {
                                  if (!g.movers_[lies].body.in_water) return;
                                  if (found != kNone && g.movers_[found].order < g.movers_[lies].order) return;
                                  if (!world::intersects(area, g.box_of(g.ents_.by_slot(lies)))) return;
                                  // (Its own tick counts its delay down: before the dolphin's in this pass, or after it.)
                                  const u32 k = g.item_of_slot_[lies];
                                  const u64 ticked = g.entity_tick_ + (g.movers_[lies].order < g.movers_[t.slot].order ? 1 : 0);
                                  if (g.item_pickup_[k] > static_cast<i64>(std::max(g.item_born_[k], ticked))) return;
                                  found = lies;
                              });
        return found;
    }

    // ItemGoal.dropItem and drop: what is in its mouth is thrown, ahead and up as it looks. False: there was nothing. (An entity
    // more: its row is asked for again.)
    static bool drop_item(T& t) {
        Game& g = t.g;
        const ItemStack held = g.equipment(t.row, item::equip::kMainhand);
        if (held.empty()) return false;
        const float angle = g.random_float() * 6.2831855f, more = 0.02f * g.random_float();
        const double yaw = static_cast<double>(t.self.yaw * kRadians), pitch = static_cast<double>(t.self.pitch * kRadians);
        const double at = static_cast<double>(angle);
        const double vx = static_cast<double>(0.3f * -phys::mth_sin(yaw) * phys::mth_cos(pitch) + phys::mth_cos(at) * more);
        const double vy = static_cast<double>(0.3f * phys::mth_sin(pitch) * 1.5f);
        const double vz = static_cast<double>(0.3f * phys::mth_cos(yaw) * phys::mth_cos(pitch) + phys::mth_sin(at) * more);
        const u32 slot =
            g.spawn_item(held, t.self.x, t.self.eye_y() - 0.30000001192092896, t.self.z, vx, vy, vz, 40);  // setPickUpDelay(40)
        t.row = g.ents_.by_slot(t.slot);
        if (UNLIKELY(slot == kNone)) return false;  // (no room for an entity more: it keeps it)
        g.set_item_thrower(slot, g.ents_.uuid[t.row]);
        g.equip_in_world(t.row, item::equip::kMainhand, ItemStack());
        return true;
    }

    static void go_to_item(T& t, u32 item) {
        const u32 row = t.g.ents_.by_slot(item);
        ai::nav_move_to_entity(t.way(), t.goer(), t.env, block_of(t.g, row), kToItems);
    }

    static bool to_item_can_use(T& t, const Row&, void* state) {
        return static_cast<const ToItemState*>(state)->cooldown <= t.g.tick_count(t.row) && first_item(t) != kNone;
    }
    static void to_item_start(T& t, const Row&, void* state) {
        if (const u32 item = first_item(t); item != kNone) {
            go_to_item(t, item);
            t.g.mob_play_sound(t.row, gen::sound::kEntityDolphinPlay, 1.0f, 1.0f);
        }
        static_cast<ToItemState*>(state)->cooldown = 0;
    }
    static void to_item_stop(T& t, const Row&, void* state) {
        if (drop_item(t))
            static_cast<ToItemState*>(state)->cooldown = java_add(t.g.tick_count(t.row), static_cast<i32>(t.next_int(100)));
    }
    static void to_item_tick(T& t, const Row&, void*) {
        if (const u32 item = first_item(t); item != kNone) go_to_item(t, item);
    }

    static bool play_can_use(T& t, const Row&, void*) { return !t.g.equipment(t.row, item::equip::kMainhand).empty(); }
    static void play_drop(T& t, const Row&, void*) { drop_item(t); }

    // ---- FollowPlayerRiddenEntityGoal

    // Of the vehicles of the row's class whose boxes touch the mob's, five blocks wider, the first that a player steers - and,
    // where `moved` is asked for, one that has got on since its last tick (Entity.hasMovedHorizontallyRecently): that player.
    // (The first of several is, as with the items, the one that has been here longest.)
    static u32 steers_near(const T& t, const Row& row, bool moved) {
        const Game& g = t.g;
        const std::span<const unsigned short> types{mobs::kTypes + row.types, row.type_count};
        if (LIKELY(g.count_of_types(types) == 0)) return kNone;
        const world::Aabb area =
            world::inflated(world::entity_box(t.self.x, t.self.y, t.self.z, t.self.width, t.self.height), 5.0, 5.0, 5.0);
        u32 found = kNone, order = kNone;
        const auto look = [&](u32 slot) {
            const u32 on = g.ents_.by_slot(slot);
            if (on == kNone || !g.ents_.mounted(on) || !listed(types, g.ents_.type[on]) || !world::intersects(area, g.box_of(on)))
                return;
            const u32 by = g.controlling_passenger(on);
            if (by >= g.players_.size() || (moved && !g.players_[by].went_across)) return;
            if (const u32 its = slot < g.movers_.size() ? g.movers_[slot].order : kNone; found == kNone || its < order)
                found = by, order = its;
        };
        const double reach = static_cast<double>(std::max(g.push_half_width_, g.still_half_width_));
        const i32 x0 = g.push_cell_of(area.min[0] - reach), z0 = g.push_cell_of(area.min[2] - reach);
        const i32 x1 = g.push_cell_of(area.max[0] + reach), z1 = g.push_cell_of(area.max[2] + reach);
        g.push_grid_.for_each(x0, z0, x1, z1, look);
        g.still_grid_.for_each(x0, z0, x1, z1, look);
        return found;
    }

    // ("if (following != null && following.hasMovedHorizontallyRecently()) return true" is asked first: a goal that does not run
    // follows nobody - stop() says so.)
    static bool follow_can_use(T& t, const Row& row, void*) { return steers_near(t, row, true) != kNone; }

    static u32 followed(const T& t, const void* state) {
        const u64 who = static_cast<const FollowRiddenState*>(state)->following;
        const u32 pi = who ? t.g.ents_.resolve(who) : kNone;
        return pi < t.g.players_.size() ? pi : kNone;
    }

    static bool follow_can_continue(T& t, const Row&, void* state) {
        const u32 pi = followed(t, state);
        return pi != kNone && t.g.is_passenger(pi) && t.g.players_[pi].went_across;
    }

    static void follow_start(T& t, const Row& row, void* state) {
        const u32 pi = steers_near(t, row, false);
        *static_cast<FollowRiddenState*>(state) = {pi == kNone ? 0 : t.g.ents_.handle(pi), 0, false};
    }
    static void follow_stop(T&, const Row&, void* state) { static_cast<FollowRiddenState*>(state)->following = 0; }

    // It is pushed on beside its own swimming; and every tenth tick it makes for the block behind whoever it follows, a block
    // down - until it is within four blocks, and then for ten blocks ahead of them, until it is twelve off.
    static void follow_tick(T& t, const Row&, void* state) {
        FollowRiddenState& s = *static_cast<FollowRiddenState*>(state);
        const u32 pi = followed(t, state);
        if (pi == kNone) return;
        Game& g = t.g;
        g.stroke(t, s.goes_ahead ? 0.01f : 0.015f);
        if (--s.recalculate > 0) return;
        s.recalculate = ai::adjusted_tick_delay(10, false);
        const BlockPos at = block_of(g, pi);
        const Step step = step_of(g.ents_.yaw[pi]);
        const i32 far = s.goes_ahead ? 10 : -1;
        ai::nav_move_to(t.way(), t.goer(), t.env, static_cast<double>(at.x + step.x * far), static_cast<double>(at.y - 1),
                        static_cast<double>(at.z + step.z * far), 1, 1.0);
        // Entity.distanceTo, in floats
        const float dx = static_cast<float>(t.self.x - g.ents_.x[pi]), dy = static_cast<float>(t.self.y - g.ents_.y[pi]);
        const float dz = static_cast<float>(t.self.z - g.ents_.z[pi]);
        const float off = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (s.goes_ahead ? off > 12.0f : off < 4.0f) s.recalculate = 0, s.goes_ahead = !s.goes_ahead;
    }

    // HurtByTargetGoal(this, Guardian.class): "ignoreDamageFromType.isAssignableFrom(lastHurtByMob.getClass())"
    static bool no_guardian(const T& t, u32 who) { return !listed(own_tables::kGuardians, t.g.ents_.type[who]); }
};

using DolphinCode = ClassCode<Dolphin>;

constinit const ClassHooks kHooksDolphin = {.after = DolphinCode::after,
                                            .ambient = DolphinCode::ambient,
                                            .can_attack = DolphinCode::can_attack,
                                            .attack = DolphinCode::attack,
                                            .made = DolphinCode::made,
                                            .finalize = DolphinCode::finalize,
                                            .loaded = DolphinCode::loaded,
                                            .write = DolphinCode::write,
                                            .interact = DolphinCode::interact,
                                            .pick_up = DolphinCode::pick_up,
                                            .dispenser_slot = DolphinCode::dispenser_slot};

bool kSelectFnNoGuardian(const Game::MobTick& t, u32 who) { return DolphinCode::no_guardian(t, who); }

constinit const GoalOps kGoalOpsDolphinSwimToTreasure = {.can_use = DolphinCode::treasure_can_use,
                                                         .can_continue = DolphinCode::treasure_can_continue,
                                                         .start = DolphinCode::treasure_start,
                                                         .stop = DolphinCode::treasure_stop,
                                                         .tick = DolphinCode::treasure_tick};
constinit const GoalOps kGoalOpsDolphinSwimWithPlayer = {.can_use = DolphinCode::swim_with_can_use,
                                                         .can_continue = DolphinCode::swim_with_can_continue,
                                                         .start = DolphinCode::swim_with_start,
                                                         .stop = DolphinCode::swim_with_stop,
                                                         .tick = DolphinCode::swim_with_tick,
                                                         .state_size = sizeof(SwimWithState)};
constinit const GoalOps kGoalOpsDolphinJump = {.can_use = DolphinCode::jump_can_use,
                                               .can_continue = DolphinCode::jump_can_continue,
                                               .start = DolphinCode::jump_start,
                                               .stop = DolphinCode::jump_stop,
                                               .tick = DolphinCode::jump_tick,
                                               .state_size = sizeof(JumpState)};
constinit const GoalOps kGoalOpsDolphinMoveToItem = {.can_use = DolphinCode::to_item_can_use,
                                                     .start = DolphinCode::to_item_start,
                                                     .stop = DolphinCode::to_item_stop,
                                                     .tick = DolphinCode::to_item_tick,
                                                     .state_size = sizeof(ToItemState)};
constinit const GoalOps kGoalOpsDolphinPlayWithItems = {
    .can_use = DolphinCode::play_can_use, .stop = DolphinCode::play_drop, .tick = DolphinCode::play_drop};
constinit const GoalOps kGoalOpsFollowPlayerRiddenEntity = {.can_use = DolphinCode::follow_can_use,
                                                            .can_continue = DolphinCode::follow_can_continue,
                                                            .start = DolphinCode::follow_start,
                                                            .stop = DolphinCode::follow_stop,
                                                            .tick = DolphinCode::follow_tick,
                                                            .state_size = sizeof(FollowRiddenState)};

}  // namespace server
