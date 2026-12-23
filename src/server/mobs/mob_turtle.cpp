// SPDX-License-Identifier: GPL-3.0-or-later
// The turtle (net.minecraft.world.entity.animal.turtle.Turtle, 26.3): an animal that has a home - the beach it was hatched or
// spawned on -, travels the sea away from it and goes back there, always, to lay the egg that breeding gives it. Each function
// is named for the method it follows:
//   Turtle.TurtleMoveControl                      how it swims and crawls: slower on land and away from its home
//   its seven goals: TurtlePanicGoal, TurtleBreedGoal, TurtleLayEggGoal, TurtleGoToWaterGoal, TurtleGoHomeGoal,
//     TurtleTravelGoal, TurtleRandomStrollGoal
//   Turtle.getWalkTargetValue, travelInWater (what it asks), aiStep, ageBoundaryReached, canFallInLove, finalizeSpawn,
//     getAmbientSound, getHurtSound, getDeathSound, add / readAdditionalSaveData
// ...and elsewhere: TurtlePathNavigation (ai/navigation.cpp), how it is moved in water (phys: Kind::water_travel), the sounds of
// its steps and strokes (gen_steps.py), a young one's size (gen::mobs::Mob::baby), the eggs in their block
// (server/blocks/eggs.cpp), who hunts a young one on land (goals_target.cpp: kSelectBabyOnLand), where it spawns
// (spawn_rules.cpp), what a bolt does to it (server/lightning.cpp).
//
// What it is at - that it goes home, travels, digs - no tag says, as in vanilla: one that comes back with its chunk begins anew.
#include <algorithm>
#include <cmath>
#include <iterator>

#include "server/mobs/class_hooks.hpp"
#include "server/mobs/goals.hpp"

#include "ai/control.hpp"
#include "ai/navigation.hpp"
#include "ai/random_pos.hpp"
#include "server/items/loot.hpp"
#include "server/records/criteria.hpp"
#include "server/save/tag_values.hpp"
#include "world/block.hpp"

#include PROTO_GEN_LOOT_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace ed = proto::gen::entity_data;

namespace {

constexpr u32 kNone = entity::kNone;
constexpr i32 kLayTicks = 200;      // TurtleLayEggGoal.tick: "layEggCounter > adjustedTickDelay(200)"
constexpr i32 kGiveUpWater = 1200;  // TurtleGoToWaterGoal.GIVE_UP_TICKS
constexpr i32 kGiveUpHome = 600;    // TurtleGoHomeGoal.GIVE_UP_TICKS
constexpr i32 kChunksAbout = 34;    // TurtleTravelGoal.tick: "int r = 34"
constexpr double kQuarter = 1.5707963705062866, kNarrow = 0.3141592741012573;  // (float) Math.PI / 2, (float) Math.PI / 10

// "level.getBlockState(pos).is(Blocks.WATER)": the block of water itself, of any level - and no other that holds some.
bool water(world::BlockState s) {
    return world::block_of(s) == world::block_of(static_cast<world::BlockState>(gen::block::kWater));
}

// TurtleEggBlock.isSand: "level.getBlockState(pos).is(BlockTags.SAND)"
bool sand(world::BlockState s) {
    return std::find(std::begin(gen::attached::kSand), std::end(gen::attached::kSand), world::block_of(s)) !=
           std::end(gen::attached::kSand);
}

// Vec3i.closerToCenterThan(position(), distance)
bool closer(BlockPos to, double x, double y, double z, double distance) {
    const double dx = static_cast<double>(to.x) + 0.5 - x, dy = static_cast<double>(to.y) + 0.5 - y,
                 dz = static_cast<double>(to.z) + 0.5 - z;
    return dx * dx + dy * dy + dz * dz < distance * distance;
}

struct GoHomeState {
    i32 close_ticks;  // closeToHomeTryTicks
    bool stuck;
};
struct TravelState {
    bool stuck;
};

}  // namespace

struct Turtle;
template <>
struct ClassCode<Turtle> {
    using T = Game::MobTick;
    using Row = mobs::GoalRow;

    static TurtleOwn& own_of(ai::Mind& m) { return own<TurtleOwn>(m, mobs::kClassTurtle); }
    static const TurtleOwn& own_of(const ai::Mind& m) { return own<TurtleOwn>(m, mobs::kClassTurtle); }
    static bool has_egg(const Game& g, u32 row) { return g.ents_.shown(row, ed::turtle::kHasEgg) != 0; }
    static bool near_home(const T& t, double distance) {
        return closer(own_of(t.mind).home, t.self.x, t.self.y, t.self.z, distance);
    }
    // "getAge() == 0" as customServerAiStep asks it: before this tick's aiStep takes one off the age (AgeableMob.aiStep), which
    // Game::age_of has counted already.
    static bool age_was_nought(const Game& g, u32 row) {
        const entity::Cold* const c = g.ents_.cold(row);
        return !c || c->age == 0 || (c->age > 0 && c->grows_at <= g.entity_tick_);
    }
    // setLayingEgg: "layEggCounter = on ? 1 : 0; entityData.set(LAYING_EGG, on)"
    static void set_laying(T& t, bool on) {
        own_of(t.mind).lay_egg_counter = on ? 1 : 0;
        t.g.ents_.set_shown(t.row, ed::turtle::kLayingEgg, on);
    }

    // ---------------------------------------------------------------------------- TurtleMoveControl

    // tick, with updateSpeed ahead of it: in water it is lifted by as much as it sinks, and half as fast further than sixteen
    // blocks from its home - a young one is a third as fast anywhere -, on the ground half as fast; then it comes up to its speed
    // by an eighth of the way, turned to where it goes, and rises or sinks by what of the way there is up. It is never at rest by
    // itself (operation stays MOVE_TO): it is, where it has no path.
    static void move_control(T& t) {
        Game& g = t.g;
        ai::Mind& m = t.mind;
        if (t.self.in_water) {
            g.ents_.vx[t.row] = g.ents_.vx[t.row] + 0.0, g.ents_.vy[t.row] = g.ents_.vy[t.row] + 0.005;
            g.ents_.vz[t.row] = g.ents_.vz[t.row] + 0.0;
            // "if (!mob.getHomePos().closerToCenterThan(mob.position(), 16.0))"
            if (!near_home(t, 16.0)) ai::set_speed(m, std::max(m.steer.speed / 2.0f, 0.08f));
            if (g.age_of(t.row) < 0) ai::set_speed(m, std::max(m.steer.speed / 3.0f, 0.06f));
        } else if (t.self.on_ground) {
            ai::set_speed(m, std::max(m.steer.speed / 2.0f, 0.06f));
        }
        if (m.move_op != ai::kMoveTo || t.way().nav.done()) return ai::set_speed(m, 0.0f);
        const double xd = m.wanted[0] - t.self.x, yd = m.wanted[1] - t.self.y, zd = m.wanted[2] - t.self.z;
        const double dd = std::sqrt(xd * xd + yd * yd + zd * zd);
        if (dd < 9.999999747378752E-6) return ai::set_speed(m, 0.0f);
        ai::turn_to(m, t.self, xd, zd);
        ai::ease_speed(m, t.self);
        // "setDeltaMovement(getDeltaMovement().add(0.0, (double) getSpeed() * yd * 0.1, 0.0))", of "yd /= dd"
        g.ents_.vx[t.row] = g.ents_.vx[t.row] + 0.0;
        g.ents_.vy[t.row] = g.ents_.vy[t.row] + static_cast<double>(m.steer.speed) * (yd / dd) * 0.1;
        g.ents_.vz[t.row] = g.ents_.vz[t.row] + 0.0;
    }

    // ---------------------------------------------------------------------------- TurtlePanicGoal, a PanicGoal

    // canUse: whatever hurt it, to water within seven blocks - else anywhere. (Its fields are a stroll's: where it runs to.)
    static bool panic_can_use(T& t, const Row& row, void* state) {
        if (!Goals::should_panic(t, row)) return false;
        double* const to = static_cast<StrollState*>(state)->wanted;
        if (BlockPos at; Goals::look_for_water(t, false, at, 7)) {
            to[0] = static_cast<double>(at.x), to[1] = static_cast<double>(at.y), to[2] = static_cast<double>(at.z);
            return true;
        }
        return ai::default_random_pos(Goals::pos_ask(t), 5, 4, to);  // findRandomPosition
    }

    // ---------------------------------------------------------------------------- TurtleBreedGoal, a BreedGoal

    // canUse: "super.canUse() && !turtle.hasEgg()"
    static bool breed_can_use(T& t, const Row& row, void* state) {
        return Goals::breed_can_use(t, row, state) && !has_egg(t.g, t.row);
    }

    // breed: no young one, but an egg to lay for the one whose goal this is; the two are not to be bred again for five minutes,
    // and there are points for it. (No hearts: it sends no entity event, where Animal's does.)
    static void bred(T& t, u32 partner) {
        Game& g = t.g;
        // "loveCause.awardStat(Stats.ANIMALS_BRED); BRED_ANIMALS.trigger(loveCause, animal, partner, null)"
        if (const u32 by = g.who_bred(t.row, partner); by != kNone) {
            g.award_stat(by, stat::gen::kAnimalsBred);
            Game::Criteria::bred_animals(g, by, t.row, partner, Game::Criteria::kNobody);
        }
        g.ents_.set_shown(t.row, ed::turtle::kHasEgg, 1);
        g.both_bred(t, partner);
        // "if (getGameRules().get(GameRules.MOB_DROPS)) addFreshEntity(new ExperienceOrb(level, animal.getX(), animal.getY(),
        // animal.getZ(), random.nextInt(7) + 1))"
        if (!g.mob_drops_) return;
        g.spawn_orb(t.self.x, t.self.y, t.self.z, static_cast<i32>(t.next_int(7)) + 1);
        t.row = g.ents_.by_slot(t.slot);
    }

    // ---------------------------------------------------------------------------- TurtleLayEggGoal, a MoveToBlockGoal

    // isValidTarget: "level.isEmptyBlock(pos.above()) && TurtleEggBlock.isSand(level, pos)" - and "super(turtle, speedModifier,
    // 16)".
    static bool nothing_above(T& t, BlockPos pos) { return world::is_air(t.g.world_.block(pos.x, pos.y + 1, pos.z)); }
    static constexpr BlockGoal kLay{sand, nothing_above, 16};

    // canUse: with an egg, within nine blocks of its home. (Else nothing is counted towards its next look.)
    static bool lay_can_use(T& t, const Row& row, void* state) {
        return has_egg(t.g, t.row) && near_home(t, 9.0) &&
               Goals::move_to_block_can_use(t, row.n, *static_cast<MoveToBlockState*>(state), kLay);
    }
    static bool lay_can_continue(T& t, const Row&, void* state) {
        return Goals::move_to_block_can_continue(t, *static_cast<MoveToBlockState*>(state), kLay) && has_egg(t.g, t.row) &&
               near_home(t, 9.0);
    }
    static void block_start(T& t, const Row& row, void* state) {
        Goals::move_to_block_start(t, row.speed, *static_cast<MoveToBlockState*>(state));
    }
    // tick: over the block, and out of water, it digs - two hundred ticks, seen by whoever sees it (LAYING_EGG) -, and then one
    // to four eggs lie there. Nothing ends the digging of one that is called away: it goes on with it when it is back, and its
    // sand flies meanwhile if its count stands at a fifth (`after`).
    static void lay_tick(T& t, const Row& row, void* state) {
        Game& g = t.g;
        MoveToBlockState& s = *static_cast<MoveToBlockState*>(state);
        Goals::move_to_block_tick(t, row.speed, s, kLay);
        if (t.self.in_water || !s.reached) return;
        TurtleOwn& o = own_of(t.mind);
        if (o.lay_egg_counter < 1) {
            set_laying(t, true);
        } else if (o.lay_egg_counter > ai::adjusted_tick_delay(kLayTicks, (row.bits & mobs::kRowEveryTick) != 0)) {
            // "level.playSound(null, turtlePos, SoundEvents.TURTLE_LAY_EGG, SoundSource.BLOCKS, 0.3f, 0.9f + nextFloat() * 0.2f)"
            const float pitch = 0.9f + t.next_float() * 0.2f;
            g.play_sound(gen::sound::kEntityTurtleLayEgg, cb::Sound::kSourceBlocks, floor_int(t.self.x) + 0.5,
                         floor_int(t.self.y) + 0.5, floor_int(t.self.z) + 0.5, 0.3f, pitch);
            const BlockPos at{s.at.x, s.at.y + 1, s.at.z};  // "blockPos.above()"
            const u32 eggs = t.next_int(4) + 1;
            const auto laid =
                static_cast<world::BlockState>(gen::block::kTurtleEgg + (eggs - 1) * gen::props::turtle_egg::kEggsStride);
            g.set_block(at, laid);
            // (What a block that is set tells and moves is not to remove its mob, and may: its row again.)
            if ((t.row = g.ents_.by_slot(t.slot)) == kNone) return;
            g.game_event(events::kBlockPlace, at, t.row, laid);
            if ((t.row = g.ents_.by_slot(t.slot)) == kNone) return;
            g.ents_.set_shown(t.row, ed::turtle::kHasEgg, 0);
            set_laying(t, false);
            // "setInLoveTime(600)" - of which this tick's aiStep takes one -, and in this same tick "if (getAge() != 0) inLove =
            // 0" (Animal.customServerAiStep): one that was bred less than five minutes ago is in no love for having laid.
            if (age_was_nought(g, t.row)) g.set_love_time(t.row, 600 - 1);
        }
        // "if (turtle.isLayingEgg()) ++turtle.layEggCounter"
        if (o.lay_egg_counter > 0) ++o.lay_egg_counter;
    }

    // ---------------------------------------------------------------------------- TurtleGoToWaterGoal, a MoveToBlockGoal

    // "super(turtle, ..., 24); verticalSearchStart = -1": and from there its walk of the levels goes to 2, past the one it may go
    // up to - so it looks for water on one level alone, two blocks below its own.
    // "shouldRecalculatePath() { return tryTicks % 160 == 0; }"
    static constexpr BlockGoal kSea{water, nullptr, 24, -1, 1.0, 160};

    // canUse: a young one wherever it is out of water, a grown one unless it goes home or has an egg to lay.
    static bool to_water_can_use(T& t, const Row& row, void* state) {
        if (t.self.in_water) return false;
        if (t.g.age_of(t.row) >= 0 && (own_of(t.mind).going_home || has_egg(t.g, t.row))) return false;
        return Goals::move_to_block_can_use(t, row.n, *static_cast<MoveToBlockState*>(state), kSea);
    }
    // canContinueToUse: "!turtle.isInWater() && tryTicks <= 1200 && isValidTarget(turtle.level(), blockPos)"
    static bool to_water_can_continue(T& t, const Row&, void* state) {
        const MoveToBlockState& s = *static_cast<MoveToBlockState*>(state);
        return !t.self.in_water && s.try_ticks <= kGiveUpWater && Goals::block_goal_valid(t, kSea, s.at);
    }
    static void to_water_tick(T& t, const Row& row, void* state) {
        Goals::move_to_block_tick(t, row.speed, *static_cast<MoveToBlockState*>(state), kSea);
    }

    // ---------------------------------------------------------------------------- TurtleGoHomeGoal, TurtleTravelGoal

    // (Neither holds a flag: they run beside whatever else it does.)
    // canUse: a grown one that has an egg, always; else one look in 350, if it is more than sixty-four blocks off.
    static bool home_can_use(T& t, const Row&, void*) {
        if (t.g.age_of(t.row) < 0) return false;
        if (has_egg(t.g, t.row)) return true;
        if (t.next_int(static_cast<u32>(ai::reduced_tick_delay(700))) != 0) return false;
        return !near_home(t, 64.0);
    }
    static void home_start(T& t, const Row&, void* state) {
        own_of(t.mind).going_home = true;
        *static_cast<GoHomeState*>(state) = {};
    }
    static void home_stop(T& t, const Row&, void*) { own_of(t.mind).going_home = false; }
    static bool home_can_continue(T& t, const Row& row, void* state) {
        const GoHomeState& s = *static_cast<GoHomeState*>(state);
        return !near_home(t, 7.0) && !s.stuck &&
               s.close_ticks <= ai::adjusted_tick_delay(kGiveUpHome, (row.bits & mobs::kRowEveryTick) != 0);
    }
    // tick: a place at a time, each towards its home: within a tenth of a half turn of the way there, sixteen blocks off or less;
    // else within a quarter turn and eight - and one that is no water while the home is far is drawn again.
    static void home_tick(T& t, const Row& row, void* state) {
        GoHomeState& s = *static_cast<GoHomeState*>(state);
        const bool close = near_home(t, 16.0);
        if (close) ++s.close_ticks;
        if (!t.way().nav.done()) return;
        const BlockPos home = own_of(t.mind).home;
        const double to[3] = {static_cast<double>(home.x) + 0.5, static_cast<double>(home.y), static_cast<double>(home.z) + 0.5};
        double next[3];
        bool found = towards(t, to, next);
        if (found && !close && !water(t.g.world_.block(floor_int(next[0]), floor_int(next[1]), floor_int(next[2]))))
            found = ai::default_random_pos_towards(Goals::pos_ask(t), 16, 5, to, kQuarter, next);
        if (!found) {
            s.stuck = true;
            return;
        }
        ai::nav_move_to(t.way(), t.goer(), t.env, next[0], next[1], next[2], 1, row.speed);
    }
    // "nextPos = DefaultRandomPos.getPosTowards(turtle, 16, 3, pos, (float) Math.PI / 10); if (nextPos == null) nextPos =
    // DefaultRandomPos.getPosTowards(turtle, 8, 7, pos, (float) Math.PI / 2)"
    static bool towards(T& t, const double to[3], double next[3]) {
        const ai::PosAsk ask = Goals::pos_ask(t);
        return ai::default_random_pos_towards(ask, 16, 3, to, kNarrow, next) ||
               ai::default_random_pos_towards(ask, 8, 7, to, kQuarter, next);
    }

    // canUse: "!turtle.goingHome && !turtle.hasEgg() && turtle.isInWater()"
    static bool travel_can_use(T& t, const Row&, void*) {
        return t.self.in_water && !own_of(t.mind).going_home && !has_egg(t.g, t.row);
    }
    // start: a place up to 512 blocks off each way and four up or down, but not over the sea. While it has one its navigation
    // stops nowhere but in water (Turtle.TurtlePathNavigation.isStableDestination).
    static void travel_start(T& t, const Row&, void* state) {
        const i32 xt = static_cast<i32>(t.next_int(1025)) - 512;
        i32 yt = static_cast<i32>(t.next_int(9)) - 4;
        const i32 zt = static_cast<i32>(t.next_int(1025)) - 512;
        if (static_cast<double>(yt) + t.self.y > static_cast<double>(t.g.sea_level_ - 1)) yt = 0;
        own_of(t.mind).travel = {floor_int(static_cast<double>(xt) + t.self.x), floor_int(static_cast<double>(yt) + t.self.y),
                                 floor_int(static_cast<double>(zt) + t.self.z)};
        t.mind.nav.only_water = true;
        static_cast<TravelState*>(state)->stuck = false;
    }
    static void travel_stop(T& t, const Row&, void*) { t.mind.nav.only_water = false; }  // "travelPos = null"
    static bool travel_can_continue(T& t, const Row&, void* state) {
        return !t.way().nav.done() && !static_cast<TravelState*>(state)->stuck && !own_of(t.mind).going_home &&
               !t.g.in_love(t.row) && !has_egg(t.g, t.row);
    }
    // tick: likewise a place at a time - and none where the world about it is not there: "hasChunksAt(xc - 34, zc - 34, xc + 34,
    // zc + 34)". ("if (turtle.travelPos == null) stuck = true": it has one for as long as this runs.)
    static void travel_tick(T& t, const Row& row, void* state) {
        if (!t.way().nav.done()) return;
        const BlockPos far = own_of(t.mind).travel;
        const double to[3] = {static_cast<double>(far.x) + 0.5, static_cast<double>(far.y), static_cast<double>(far.z) + 0.5};
        double next[3];
        if (!towards(t, to, next) || !t.g.chunks_about(floor_int(next[0]), floor_int(next[2]), kChunksAbout)) {
            static_cast<TravelState*>(state)->stuck = true;
            return;
        }
        ai::nav_move_to(t.way(), t.goer(), t.env, next[0], next[1], next[2], 1, row.speed);
    }

    // TurtleRandomStrollGoal.canUse: "!mob.isInWater() && !turtle.goingHome && !turtle.hasEgg() && super.canUse()"
    static bool stroll_can_use(T& t, const Row& row, void* state) {
        return !t.self.in_water && !own_of(t.mind).going_home && !has_egg(t.g, t.row) &&
               Goals::random_stroll_can_use(t, row, state);
    }

    // ---------------------------------------------------------------------------- what its class does beside

    // getWalkTargetValue: water is ten, unless it goes home; so is what lies over sand; else the light.
    static float walk_value(const T& t, BlockPos pos) {
        const Game& g = t.g;
        if (!own_of(t.mind).going_home && world::holds_water(g.world_.block(pos.x, pos.y, pos.z))) return 10.0f;
        if (sand(g.world_.block(pos.x, pos.y - 1, pos.z))) return 10.0f;
        return g.light_magic(pos) - 0.5f;  // "level.getPathfindingCostFromLightLevels(pos)"
    }

    // travelInWater: "if (getTarget() == null && (!goingHome || !homePos.closerToCenterThan(position(), 20.0)))" it sinks.
    static void swims(const Game&, u32, const ai::Mind& m, phys::Body& b) {
        const TurtleOwn& o = own_of(m);
        b.has_berth = o.going_home;
        b.berth[0] = o.home.x, b.berth[1] = o.home.y, b.berth[2] = o.home.z;
    }

    // aiStep, behind Animal's: "if (isAlive() && isLayingEgg() && layEggCounter >= 1 && layEggCounter % 5 == 0)", over sand: it
    // flies, and is heard. (The count is above nought while it is laying, and then alone.)
    static bool after(Game& g, u32, u32 row, ai::Mind& m) {
        const i32 count = own_of(m).lay_egg_counter;
        if (LIKELY(count < 1) || count % 5 != 0 || g.dead_or_dying(row)) return false;
        const BlockPos pos{floor_int(g.ents_.x[row]), floor_int(g.ents_.y[row]), floor_int(g.ents_.z[row])};
        const world::BlockState below = g.world_.block(pos.x, pos.y - 1, pos.z);
        if (!sand(below)) return false;
        g.level_event(Game::kLevelEventDestroyBlock, pos, below);
        g.game_event_of(events::kEntityAction, row);
        return false;  // (what goes on with it is its goal, which runs at rest too)
    }

    // ageBoundaryReached: one that has grown up leaves a scute, by the game rule mob_drops ("dropFromGiftLootTable(level,
    // BuiltInLootTables.TURTLE_GROW, this::spawnAtLocation)").
    static void aged(Game& g, u32 row, bool was_baby) {
        if (!was_baby || !g.mob_drops_) return;
        const double x = g.ents_.x[row], y = g.ents_.y[row], z = g.ents_.z[row];
        loot::Drop drops[loot::kMaxDrops];
        const u32 n = g.mob_loot(row, gen::loot::kTurtleGrow, nullptr, drops);
        for (u32 i = 0; i < n; ++i) {
            if (drops[i].count <= 0) continue;
            const ItemStack stack = loot::stack_of(drops[i]);
            g.spawn_item(stack.with_count(static_cast<u32>(drops[i].count)), x, y, z, 10);
        }
    }

    // canFallInLove: "super.canFallInLove() && !hasEgg()"
    static bool may_love(const Game& g, u32 row) { return !has_egg(g, row); }

    // finalizeSpawn: "setHomePos(blockPosition())", then AgeableMob's.
    static void finalize(Game& g, u32 slot, SpawnGroup& group, SpawnReason reason) {
        const u32 row = g.ents_.by_slot(slot);
        if (ai::Mind* m = g.mind_of(slot))
            own_of(*m).home = {floor_int(g.ents_.x[row]), floor_int(g.ents_.y[row]), floor_int(g.ents_.z[row])};
        g.finalize_shared(slot, group, reason);
    }

    // getAmbientSound: "!isInWater() && onGround() && !isBaby() ? SoundEvents.TURTLE_AMBIENT_LAND : super.getAmbientSound()",
    // which is none.
    static u32 ambient(Game& g, u32 row, const ai::Mind& m, u32 sound) {
        const phys::Body& body = g.movers_[m.slot].body;
        return !body.in_water && body.on_ground && g.age_of(row) >= 0 ? sound : u32{mobs::kNoSound};
    }
    // getHurtSound, getDeathSound: "isBaby() ? SoundEvents.TURTLE_HURT_BABY : SoundEvents.TURTLE_HURT"
    static u32 hurt_sound(const Game& g, u32 row, const entity::DamageSource&, bool death, u32 sound) {
        if (g.age_of(row) >= 0) return sound;
        return death ? gen::sound::kEntityTurtleDeathBaby : gen::sound::kEntityTurtleHurtBaby;
    }

    // readAdditionalSaveData: "setHomePos(input.read("home_pos", BlockPos.CODEC).orElse(blockPosition()))" - where its tag puts
    // it, that is: one that a command makes of a tag is put in its place behind that (SummonCommand: "e.snapTo(..)"), and has its
    // home at (0, 0, 0) unless the tag says something.
    static void loaded(Game& g, u32 row, ai::Mind& m, const nbt::Tag& tag) {
        if (i32 at[3]; three_ints(tag.get("home_pos"), at)) {
            own_of(m).home = {at[0], at[1], at[2]};
        } else {
            double pos[3] = {0.0, 0.0, 0.0};
            Game::place_in_tag(tag, pos);
            own_of(m).home = {floor_int(pos[0]), floor_int(pos[1]), floor_int(pos[2])};
        }
        g.ents_.set_shown(row, ed::turtle::kHasEgg, bool_or(tag, "has_egg", false));
    }
    // addAdditionalSaveData. (Its home always: what a tag without it has is not where a new one's is.)
    static void write(const Game& g, u32 row, const ai::Mind& m, nbt::Writer& w, bool all) {
        const BlockPos home = own_of(m).home;
        const i32 at[3] = {home.x, home.y, home.z};
        w.put_int_array("home_pos", at);  // BlockPos.CODEC
        if (all || has_egg(g, row)) w.put_byte("has_egg", has_egg(g, row));
    }
};

using Code = ClassCode<Turtle>;

constinit const GoalOps kGoalOpsTurtlePanic = {.can_use = Code::panic_can_use,
                                               .can_continue = Goals::panic_can_continue,
                                               .start = Goals::stroll_start,
                                               .state_size = sizeof(StrollState)};
constinit const GoalOps kGoalOpsTurtleBreed = {.can_use = Code::breed_can_use,
                                               .can_continue = Goals::breed_can_continue,
                                               .stop = Goals::breed_stop,
                                               .tick = Goals::breed_tick,
                                               .state_size = sizeof(BreedState)};
constinit const GoalOps kGoalOpsTurtleLayEgg = {.can_use = Code::lay_can_use,
                                                .can_continue = Code::lay_can_continue,
                                                .start = Code::block_start,
                                                .tick = Code::lay_tick,
                                                .state_size = sizeof(MoveToBlockState)};
constinit const GoalOps kGoalOpsTurtleGoToWater = {.can_use = Code::to_water_can_use,
                                                   .can_continue = Code::to_water_can_continue,
                                                   .start = Code::block_start,
                                                   .tick = Code::to_water_tick,
                                                   .state_size = sizeof(MoveToBlockState)};
constinit const GoalOps kGoalOpsTurtleGoHome = {.can_use = Code::home_can_use,
                                                .can_continue = Code::home_can_continue,
                                                .start = Code::home_start,
                                                .stop = Code::home_stop,
                                                .tick = Code::home_tick,
                                                .state_size = sizeof(GoHomeState)};
constinit const GoalOps kGoalOpsTurtleTravel = {.can_use = Code::travel_can_use,
                                                .can_continue = Code::travel_can_continue,
                                                .start = Code::travel_start,
                                                .stop = Code::travel_stop,
                                                .tick = Code::travel_tick,
                                                .state_size = sizeof(TravelState)};
constinit const GoalOps kGoalOpsTurtleRandomStroll = {.can_use = Code::stroll_can_use,
                                                      .can_continue = Goals::stroll_can_continue,
                                                      .start = Goals::stroll_start,
                                                      .stop = Goals::stroll_stop,
                                                      .state_size = sizeof(StrollState)};

constinit const ClassHooks kHooksTurtle = {.move_control = Code::move_control,
                                           .after = Code::after,
                                           .swims = Code::swims,
                                           .ambient = Code::ambient,
                                           .hurt_sound = Code::hurt_sound,
                                           .walk_value = Code::walk_value,
                                           .finalize = Code::finalize,
                                           .aged = Code::aged,
                                           .may_love = Code::may_love,
                                           .bred = Code::bred,
                                           .loaded = Code::loaded,
                                           .write = Code::write};

}  // namespace server
